/*
 * src/quic/tls13_tcp.c - Zero-OpenSSL TLS 1.3 TCP record layer (RFC 8446) backed by hw_tls
 * (src/quic/tls13.c) and holyWisp's ASM-accelerated crypto primitives (x25519, p256, aes128gcm
 * VAES-512, chacha20-poly1305, sha256 SHA-NI), with a zero-alloc standard RFC 8446 server
 * handshake path and optional Linux kTLS handoff.
 */
#include "holywisp/tls13_tcp.h"

#include "holywisp/buf.h"
#include "holywisp/ecc.h"
#include "holywisp/hw.h"
#include "holywisp/net.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#if defined(__linux__)
#include <linux/tls.h>
#include <sys/sendfile.h>
#ifndef SOL_TLS
#define SOL_TLS 282
#endif
#ifndef TCP_ULP
#define TCP_ULP 31
#endif
#endif

#define TLS13_VER            0x0304
#define TLS13_LEGACY_VER_CH  0x0301
#define TLS13_LEGACY_VER_REC 0x0303
#define TLS13_GROUP_X25519   0x001d
#define TLS13_SIG_ECDSA_P256 0x0403

#define TLS13_HS_CLIENT_HELLO         1
#define TLS13_HS_SERVER_HELLO         2
#define TLS13_HS_NEW_SESSION_TICKET   4
#define TLS13_HS_ENCRYPTED_EXTENSIONS 8
#define TLS13_HS_CERTIFICATE          11
#define TLS13_HS_CERTIFICATE_VERIFY   15
#define TLS13_HS_FINISHED             20

#define TLS13_EXT_SERVER_NAME        0
#define TLS13_EXT_SUPPORTED_GROUPS   10
#define TLS13_EXT_SIGNATURE_ALGS     13
#define TLS13_EXT_ALPN               16
#define TLS13_EXT_PRE_SHARED_KEY     41
#define TLS13_EXT_EARLY_DATA         42
#define TLS13_EXT_SUPPORTED_VERSIONS 43
#define TLS13_EXT_PSK_MODES          45
#define TLS13_EXT_KEY_SHARE          51
#define TLS13_EXT_QUIC_TP            57

#define TLS13_STD_CH_MAX    4096
#define TLS13_TX_BATCH_MAX  (4u * HW_TLS13_TCP_MAX_PLAINTEXT)
#define TLS13_STD_WAIT_CH   0
#define TLS13_STD_WAIT_FIN  1
#define TLS13_STD_DONE      2
#define TLS13_STD_ALPN_MAX  16

struct hw_tls13_tcp {
	int fd;
	int is_server;
	int enable_ktls;
	int standard_tcp;
	int allow_no_alpn;
	int fallback_on_unsupported;
	int started;
	int done;
	int peer_eof;
	int fatal;
	int want_fallback;
	int sent_close_notify;
	int last_errno;
	int want_write;
	int want_read;
	uint8_t local_alert;

	hw_tls *tls; // NULL in standard_tcp mode

	hw_tls_level tx_level;
	hw_tls_level rx_level;
	int sent_first_ch;

	hw_tls13_keys hs_tx;
	hw_tls13_keys hs_rx;
	hw_tls13_keys app_tx;
	hw_tls13_keys app_rx;

	hw_tls13_tcp_ktls_info ktls;
	int ktls_attempted;

	hw_buf rx_wire;  // raw TLS records read from fd
	hw_buf rx_plain; // decrypted application plaintext ready for hw_tls13_tcp_read
	hw_buf tx_wire;  // framed/encrypted TLS records waiting to be sent to fd
	uint8_t rx_bulk; // 1 once a >=4 KiB app record is seen (promotes rx_wire to 128 KiB slab)

	// Standard RFC 8446 server mode state (zero heap allocations for the handshake).
	int std_state;
	uint16_t std_cipher;
	char std_alpn_sel[256];
	int std_has_alpn;
	char std_sni[256];
	int std_has_sni;
	const hw_der *std_chain;
	size_t std_chain_len;
	const uint8_t *std_key;
	int (*std_cert_for)(void *cert_ud, const char *server_name, const hw_der **chain, size_t *chain_len,
	                    const uint8_t **key);
	void *std_cert_ud;
	const char *std_alpn_list[TLS13_STD_ALPN_MAX];
	size_t std_alpn_count;
	uint8_t std_peer_fin[HW_SHA256_LEN];
	hw_sha256_ctx std_th;
};

static _Atomic int g_ktls_ulp_ok = -1; // -1 = unprobed, 0 = unavailable, 1 = available
static _Atomic int g_ktls_ulp_errno = 0;

static void wipe_bytes(void *p, size_t n) {
	volatile uint8_t *v = p;
	while (n--) *v++ = 0;
}

static inline void wipe12(uint8_t p[12]) {
	volatile uint64_t *q = (volatile uint64_t *)p;
	volatile uint32_t *d = (volatile uint32_t *)(p + 8);
	*q = 0;
	*d = 0;
}

static inline void be64_put(uint8_t out[8], uint64_t v) {
	out[0] = (uint8_t)(v >> 56);
	out[1] = (uint8_t)(v >> 48);
	out[2] = (uint8_t)(v >> 40);
	out[3] = (uint8_t)(v >> 32);
	out[4] = (uint8_t)(v >> 24);
	out[5] = (uint8_t)(v >> 16);
	out[6] = (uint8_t)(v >> 8);
	out[7] = (uint8_t)v;
}

static inline void build_nonce(const uint8_t iv[HW_AEAD_NONCE], uint64_t seq, uint8_t out[HW_AEAD_NONCE]) {
	memcpy(out, iv, HW_AEAD_NONCE);
	out[4] ^= (uint8_t)(seq >> 56);
	out[5] ^= (uint8_t)(seq >> 48);
	out[6] ^= (uint8_t)(seq >> 40);
	out[7] ^= (uint8_t)(seq >> 32);
	out[8] ^= (uint8_t)(seq >> 24);
	out[9] ^= (uint8_t)(seq >> 16);
	out[10] ^= (uint8_t)(seq >> 8);
	out[11] ^= (uint8_t)seq;
}

static inline int ranges_overlap(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen) {
	if (alen == 0 || blen == 0) return 0;
	uintptr_t sa = (uintptr_t)a, ea = sa + alen;
	uintptr_t sb = (uintptr_t)b, eb = sb + blen;
	return sa < eb && sb < ea;
}

// ---- RFC 8446 record-layer crypto -----------------------------------------------------------

int hw_tls13_keys_init(hw_tls13_keys *k, uint16_t cipher, const uint8_t secret[32]) {
	if (!k || !secret) return -1;
	hw_tls13_keys_wipe(k);
	size_t key_len = 0;
	if (cipher == HW_TLS_CIPHER_AES128GCM) {
		key_len = 16;
	} else if (cipher == HW_TLS_CIPHER_CHACHA20) {
		key_len = 32;
	} else {
		return -1;
	}
	if (hw_hkdf_expand_label(secret, "key", NULL, 0, k->key, key_len) != 0) {
		hw_tls13_keys_wipe(k);
		return -1;
	}
	if (hw_hkdf_expand_label(secret, "iv", NULL, 0, k->iv, HW_AEAD_NONCE) != 0) {
		hw_tls13_keys_wipe(k);
		return -1;
	}
	if (cipher == HW_TLS_CIPHER_AES128GCM) hw_aes128gcm_init(&k->gcm, k->key);
	k->cipher = cipher;
	k->key_len = key_len;
	k->seq = 0;
	k->ready = 1;
	return 0;
}

void hw_tls13_keys_wipe(hw_tls13_keys *k) {
	if (!k) return;
	wipe_bytes(k, sizeof *k);
}

int hw_tls13_record_seal(hw_tls13_keys *k, uint8_t inner_type, const uint8_t *pt, size_t pt_len, uint8_t *out,
                         size_t out_cap, size_t *out_len) {
	if (!k || !k->ready || !out || !out_len) return -1;
	if (pt_len > HW_TLS13_TCP_MAX_PLAINTEXT || (pt_len > 0 && !pt)) return -1;
	if (k->seq == UINT64_MAX) return -1;

	size_t inner_len = pt_len + 1;
	size_t ct_len = inner_len + HW_AEAD_TAG;
	size_t total = HW_TLS13_TCP_HEADER_LEN + ct_len;
	if (out_cap < total) return -1;

	out[0] = HW_TLS13_CT_APP;
	out[1] = (uint8_t)(TLS13_LEGACY_VER_REC >> 8);
	out[2] = (uint8_t)(TLS13_LEGACY_VER_REC & 0xff);
	out[3] = (uint8_t)(ct_len >> 8);
	out[4] = (uint8_t)(ct_len & 0xff);

	uint8_t *dst = out + HW_TLS13_TCP_HEADER_LEN;
	dst[pt_len] = inner_type;

	uint8_t nonce[HW_AEAD_NONCE];
	build_nonce(k->iv, k->seq, nonce);

	if (pt_len > 0 && !ranges_overlap(pt, pt_len, out, total)) {
		// Zero-copy scatter seal: encrypt straight from pt + inner_type trailer into out (VAES-512
		// ASM on x86-64, avoiding a 16 KiB memmove pass before encrypting).
		hw_aead_piece piece = {.at = 0, .len = pt_len, .src = pt};
		if (k->cipher == HW_TLS_CIPHER_AES128GCM) {
			hw_aes128gcm_seal_pieces(&k->gcm, nonce, out, HW_TLS13_TCP_HEADER_LEN, dst, inner_len, &piece, 1);
		} else if (k->cipher == HW_TLS_CIPHER_CHACHA20) {
			hw_chacha20poly1305_seal_pieces(k->key, nonce, out, HW_TLS13_TCP_HEADER_LEN, dst, inner_len, &piece, 1);
		} else {
			wipe12(nonce);
			return -1;
		}
	} else {
		if (pt_len > 0 && pt != dst) memmove(dst, pt, pt_len);
		if (k->cipher == HW_TLS_CIPHER_AES128GCM) {
			hw_aes128gcm_seal(&k->gcm, nonce, out, HW_TLS13_TCP_HEADER_LEN, dst, inner_len, dst);
		} else if (k->cipher == HW_TLS_CIPHER_CHACHA20) {
			hw_chacha20poly1305_seal(k->key, nonce, out, HW_TLS13_TCP_HEADER_LEN, dst, inner_len, dst);
		} else {
			wipe12(nonce);
			return -1;
		}
	}
	wipe12(nonce);
	k->seq++;
	*out_len = total;
	return 0;
}

int hw_tls13_record_open(hw_tls13_keys *k, const uint8_t *rec, size_t rec_len, uint8_t *inner_type, uint8_t *out,
                         size_t out_cap, size_t *out_len) {
	if (!k || !k->ready || !rec || !inner_type || !out || !out_len) return -1;
	if (k->seq == UINT64_MAX) return -1;
	if (rec_len < HW_TLS13_TCP_HEADER_LEN + 1 + HW_AEAD_TAG) return -1;
	if (rec[0] != HW_TLS13_CT_APP) return -1;

	size_t payload_len = ((size_t)rec[3] << 8) | (size_t)rec[4];
	if (payload_len != rec_len - HW_TLS13_TCP_HEADER_LEN || payload_len > HW_TLS13_TCP_MAX_CIPHERTEXT) return -1;
	if (payload_len < 1 + HW_AEAD_TAG) return -1;

	size_t inner_len = payload_len - HW_AEAD_TAG;
	if (out_cap < inner_len) return -1;

	uint8_t nonce[HW_AEAD_NONCE];
	build_nonce(k->iv, k->seq, nonce);
	int rc = -1;
	if (k->cipher == HW_TLS_CIPHER_AES128GCM) {
		rc = hw_aes128gcm_open(&k->gcm, nonce, rec, HW_TLS13_TCP_HEADER_LEN, rec + HW_TLS13_TCP_HEADER_LEN,
		                       payload_len, out);
	} else if (k->cipher == HW_TLS_CIPHER_CHACHA20) {
		rc = hw_chacha20poly1305_open(k->key, nonce, rec, HW_TLS13_TCP_HEADER_LEN, rec + HW_TLS13_TCP_HEADER_LEN,
		                              payload_len, out);
	}
	wipe12(nonce);
	if (rc != 0) return -1;

	// RFC 8446 section 5.4: remove trailing zero padding bytes to locate the inner content type.
	size_t i = inner_len;
	while (i > 0 && out[i - 1] == 0) i--;
	if (i == 0) return -1;

	uint8_t ct = out[i - 1];
	size_t pt_len = i - 1;
	if (pt_len > HW_TLS13_TCP_MAX_PLAINTEXT) return -1;

	k->seq++;
	*inner_type = ct;
	*out_len = pt_len;
	return 0;
}

// ---- Wire framing helpers -------------------------------------------------------------------

static int queue_plaintext_record(hw_tls13_tcp *s, uint8_t content_type, uint16_t legacy_ver, const uint8_t *data,
                                  size_t len) {
	size_t off = 0;
	while (off < len || (len == 0 && off == 0)) {
		size_t chunk = HW_MIN(len - off, (size_t)HW_TLS13_TCP_MAX_PLAINTEXT);
		if (hw_buf_reserve(&s->tx_wire, HW_TLS13_TCP_HEADER_LEN + chunk) != 0) return -1;
		uint8_t *hdr = hw_buf_tail(&s->tx_wire);
		hdr[0] = content_type;
		hdr[1] = (uint8_t)(legacy_ver >> 8);
		hdr[2] = (uint8_t)(legacy_ver & 0xff);
		hdr[3] = (uint8_t)(chunk >> 8);
		hdr[4] = (uint8_t)(chunk & 0xff);
		if (chunk > 0) memcpy(hdr + HW_TLS13_TCP_HEADER_LEN, data + off, chunk);
		hw_buf_commit(&s->tx_wire, HW_TLS13_TCP_HEADER_LEN + chunk);
		off += chunk;
		if (len == 0) break;
	}
	return 0;
}

static int queue_encrypted_record(hw_tls13_tcp *s, hw_tls13_keys *k, uint8_t inner_type, const uint8_t *data,
                                  size_t len) {
	size_t off = 0;
	while (off < len || (len == 0 && off == 0)) {
		size_t chunk = HW_MIN(len - off, (size_t)HW_TLS13_TCP_MAX_PLAINTEXT);
		size_t need = HW_TLS13_TCP_HEADER_LEN + chunk + 1 + HW_AEAD_TAG;
		if (hw_buf_reserve(&s->tx_wire, need) != 0) return -1;
		size_t out_len = 0;
		if (hw_tls13_record_seal(k, inner_type, data + off, chunk, hw_buf_tail(&s->tx_wire), hw_buf_room(&s->tx_wire),
		                         &out_len) != 0) {
			return -1;
		}
		hw_buf_commit(&s->tx_wire, out_len);
		off += chunk;
		if (len == 0) break;
	}
	return 0;
}

// ---- Standard RFC 8446 zero-alloc ClientHello parser + server handshake ---------------------

typedef struct {
	const uint8_t *p;
	size_t n;
} rd_cur;

static inline int rdc_u8(rd_cur *r, uint8_t *v) {
	if (r->n < 1) return -1;
	*v = *r->p++;
	r->n--;
	return 0;
}

static inline int rdc_u16(rd_cur *r, uint16_t *v) {
	if (r->n < 2) return -1;
	*v = (uint16_t)(((uint16_t)r->p[0] << 8) | (uint16_t)r->p[1]);
	r->p += 2;
	r->n -= 2;
	return 0;
}

static inline int rdc_take(rd_cur *r, size_t n, rd_cur *out) {
	if (r->n < n) return -1;
	out->p = r->p;
	out->n = n;
	r->p += n;
	r->n -= n;
	return 0;
}

static inline int rdc_vec(rd_cur *r, size_t lb, rd_cur *out) {
	if (r->n < lb) return -1;
	size_t n = 0;
	for (size_t i = 0; i < lb; i++) n = (n << 8) | r->p[i];
	r->p += lb;
	r->n -= lb;
	return rdc_take(r, n, out);
}

// Tiny stack-allocated open-addressed set for duplicate extension detection (zero heap alloc).
#define EXT_SET_CAP 64
typedef struct {
	uint32_t slots[EXT_SET_CAP]; // type + 1; 0 = empty
} ext_set;

static int ext_set_add(ext_set *s, uint16_t type) {
	uint32_t key = (uint32_t)type + 1u;
	size_t idx = ((size_t)key * 2654435761u) & (EXT_SET_CAP - 1);
	for (size_t i = 0; i < EXT_SET_CAP; i++) {
		size_t pos = (idx + i) & (EXT_SET_CAP - 1);
		if (s->slots[pos] == 0) {
			s->slots[pos] = key;
			return 0;
		}
		if (s->slots[pos] == key) return -1;
	}
	return -2; // table full (>64 extensions) -> fallback to OpenSSL
}

typedef struct {
	rd_cur session_id;
	int has_aes128;
	int has_chacha;
	uint16_t chosen_cipher;
	int has_tls13;
	int has_x25519_group;
	int has_ecdsa_p256;
	const uint8_t *x25519_share;
	int has_sni;
	rd_cur sni;
	int has_alpn;
	rd_cur alpn;
	char alpn_sel[256];
	int alpn_matched;
	int has_quic_tp;
	int has_early_data;
	int has_psk;
	int has_psk_modes;
	size_t record_len;
	const uint8_t *hs_msg;
	size_t hs_msg_len;
} std_ch;

static int std_sni_valid(const rd_cur *name) {
	if (name->n == 0 || name->n > 253) return 0;
	for (size_t i = 0; i < name->n; i++) {
		if (name->p[i] <= 0x20 || name->p[i] >= 0x7f) return 0;
	}
	return 1;
}

// Parse a full TLS record holding one ClientHello. Returns:
//   1  eligible for native standard_tcp TLS 1.3 (*out populated)
//   0  incomplete record (need more bytes)
//  -1  not eligible (fallback to OpenSSL)
static int std_ch_parse(const uint8_t *buf, size_t len, const char *const *alpn_list, size_t alpn_count,
                        int allow_no_alpn, std_ch *out) {
	memset(out, 0, sizeof *out);
	if (len < HW_TLS13_TCP_HEADER_LEN) return 0;
	if (buf[0] != HW_TLS13_CT_HANDSHAKE) return -1;
	size_t body_len = ((size_t)buf[3] << 8) | (size_t)buf[4];
	if (body_len < 4 || body_len > TLS13_STD_CH_MAX) return -1;
	size_t total = HW_TLS13_TCP_HEADER_LEN + body_len;
	if (len < total) return 0;

	const uint8_t *hs = buf + HW_TLS13_TCP_HEADER_LEN;
	if (hs[0] != TLS13_HS_CLIENT_HELLO) return -1;
	size_t hs_body_len = ((size_t)hs[1] << 16) | ((size_t)hs[2] << 8) | (size_t)hs[3];
	if (hs_body_len + 4 != body_len) return -1; // coalesced handshake messages -> fallback

	out->record_len = total;
	out->hs_msg = hs;
	out->hs_msg_len = body_len;

	rd_cur r = {hs + 4, hs_body_len}, rnd, cs, comp, exts;
	uint16_t legacy_ver = 0, x = 0;
	if (rdc_u16(&r, &legacy_ver) || rdc_take(&r, 32, &rnd)) return -1;
	if (legacy_ver != TLS13_LEGACY_VER_REC) return -1;
	if (rdc_vec(&r, 1, &out->session_id) || out->session_id.n > 32) return -1;
	if (rdc_vec(&r, 2, &cs) || cs.n < 2 || (cs.n & 1)) return -1;
	while (!rdc_u16(&cs, &x)) {
		if (x == HW_TLS_CIPHER_AES128GCM) out->has_aes128 = 1;
		else if (x == HW_TLS_CIPHER_CHACHA20) out->has_chacha = 1;
	}
	if (rdc_vec(&r, 1, &comp) || comp.n != 1 || comp.p[0] != 0) return -1;
	if (r.n == 0) return -1; // no extensions -> TLS 1.2
	if (rdc_vec(&r, 2, &exts) || r.n != 0) return -1;

	ext_set seen;
	memset(&seen, 0, sizeof seen);
	while (exts.n > 0) {
		rd_cur body, v;
		if (rdc_u16(&exts, &x) || rdc_vec(&exts, 2, &body)) return -1;
		if (ext_set_add(&seen, x) != 0) return -1;
		if (x == TLS13_EXT_PRE_SHARED_KEY && exts.n != 0) return -1;
		switch (x) {
		case TLS13_EXT_SERVER_NAME:
			if (rdc_vec(&body, 2, &v) || body.n != 0 || v.n == 0) return -1;
			while (v.n > 0) {
				uint8_t nt = 0;
				rd_cur name;
				if (rdc_u8(&v, &nt) || rdc_vec(&v, 2, &name) || name.n == 0) return -1;
				if (nt != 0) continue;
				if (out->has_sni || !std_sni_valid(&name)) return -1;
				out->has_sni = 1;
				out->sni = name;
			}
			break;
		case TLS13_EXT_SUPPORTED_VERSIONS:
			if (rdc_vec(&body, 1, &v) || body.n != 0 || v.n < 2 || (v.n & 1)) return -1;
			while (!rdc_u16(&v, &x)) {
				if (x == TLS13_VER) out->has_tls13 = 1;
			}
			break;
		case TLS13_EXT_SUPPORTED_GROUPS:
			if (rdc_vec(&body, 2, &v) || body.n != 0 || v.n < 2 || (v.n & 1)) return -1;
			while (!rdc_u16(&v, &x)) {
				if (x == TLS13_GROUP_X25519) out->has_x25519_group = 1;
			}
			break;
		case TLS13_EXT_SIGNATURE_ALGS:
			if (rdc_vec(&body, 2, &v) || body.n != 0 || v.n < 2 || (v.n & 1)) return -1;
			while (!rdc_u16(&v, &x)) {
				if (x == TLS13_SIG_ECDSA_P256) out->has_ecdsa_p256 = 1;
			}
			break;
		case TLS13_EXT_KEY_SHARE:
			if (rdc_vec(&body, 2, &v) || body.n != 0) return -1;
			while (v.n > 0) {
				rd_cur ke;
				if (rdc_u16(&v, &x) || rdc_vec(&v, 2, &ke) || ke.n == 0) return -1;
				if (x == TLS13_GROUP_X25519) {
					if (out->x25519_share || ke.n != HW_X25519_LEN) return -1;
					out->x25519_share = ke.p;
				}
			}
			break;
		case TLS13_EXT_ALPN:
			if (rdc_vec(&body, 2, &v) || body.n != 0 || v.n < 2) return -1;
			out->has_alpn = 1;
			out->alpn = v;
			while (v.n > 0) {
				rd_cur name;
				if (rdc_vec(&v, 1, &name) || name.n == 0) return -1;
			}
			break;
		case TLS13_EXT_EARLY_DATA:
			out->has_early_data = 1;
			break;
		case TLS13_EXT_PSK_MODES:
			if (rdc_vec(&body, 1, &v) || body.n != 0 || v.n == 0) return -1;
			out->has_psk_modes = 1;
			break;
		case TLS13_EXT_PRE_SHARED_KEY: {
			rd_cur ids, binders;
			if (rdc_vec(&body, 2, &ids) || rdc_vec(&body, 2, &binders) || body.n != 0 || ids.n < 7 ||
			    binders.n < 33) {
				return -1;
			}
			out->has_psk = 1;
			break;
		}
		case TLS13_EXT_QUIC_TP:
			out->has_quic_tp = 1;
			break;
		default:
			break;
		}
	}

	if (!out->has_tls13 || !out->has_x25519_group || !out->x25519_share || !out->has_ecdsa_p256) return -1;
	if (out->has_early_data) return -1; // fallback so OpenSSL handles/rejects 0-RTT safely
	if (out->has_psk && !out->has_psk_modes) return -1;

	// Match tls_tcp.c's server cipher preference: AES-128-GCM on HW first, then ChaCha20-Poly1305.
	if (out->has_aes128 && hw_aes128gcm_hw()) {
		out->chosen_cipher = HW_TLS_CIPHER_AES128GCM;
	} else if (out->has_chacha) {
		out->chosen_cipher = HW_TLS_CIPHER_CHACHA20;
	} else {
		return -1; // e.g. AES-256-GCM-only -> fallback to OpenSSL
	}

	if (out->has_alpn) {
		if (alpn_list && alpn_count > 0) {
			for (size_t i = 0; i < alpn_count && !out->alpn_matched; i++) {
				if (!alpn_list[i]) continue;
				size_t slen = strlen(alpn_list[i]);
				if (slen == 0 || slen > 255) continue;
				rd_cur v = out->alpn, name;
				while (!rdc_vec(&v, 1, &name)) {
					if (name.n == slen && memcmp(name.p, alpn_list[i], slen) == 0) {
						memcpy(out->alpn_sel, name.p, slen);
						out->alpn_sel[slen] = '\0';
						out->alpn_matched = 1;
						break;
					}
				}
			}
			if (!out->alpn_matched) return -1; // let OpenSSL handle ALPN NOACK identically
		} else if (!allow_no_alpn) {
			return -1;
		}
	} else if (!allow_no_alpn) {
		return -1;
	}
	return 1;
}

int hw_tls13_tcp_inspect_ch(const uint8_t *buf, size_t len, const char *const *alpn, size_t alpn_count,
                            int allow_no_alpn, hw_tls13_tcp_ch_info *out) {
	if (!buf || !out) return -1;
	std_ch ch;
	int rc = std_ch_parse(buf, len, alpn, alpn_count, allow_no_alpn, &ch);
	if (rc <= 0) return rc;
	memset(out, 0, sizeof *out);
	out->chosen_cipher = ch.chosen_cipher;
	out->has_quic_tp = ch.has_quic_tp;
	out->has_early_data = ch.has_early_data;
	out->record_len = ch.record_len;
	if (ch.has_sni) {
		out->has_sni = 1;
		memcpy(out->sni, ch.sni.p, ch.sni.n);
		out->sni[ch.sni.n] = '\0';
	}
	if (ch.alpn_matched) {
		out->has_alpn = 1;
		size_t alen = strlen(ch.alpn_sel);
		memcpy(out->alpn, ch.alpn_sel, alen + 1);
	}
	return 1;
}

static void std_th_peek(const hw_sha256_ctx *c, uint8_t out[HW_SHA256_LEN]) {
	hw_sha256_ctx copy = *c;
	hw_sha256_final(&copy, out);
	wipe_bytes(&copy, sizeof copy);
}

static void std_derive_secret(const uint8_t secret[32], const char *label, const uint8_t th[32], uint8_t out[32]) {
	(void)hw_hkdf_expand_label(secret, label, th, HW_SHA256_LEN, out, HW_SHA256_LEN);
}

static void std_verify_data(const uint8_t traffic[32], const uint8_t th[32], uint8_t out[32]) {
	uint8_t fk[32];
	(void)hw_hkdf_expand_label(traffic, "finished", NULL, 0, fk, HW_SHA256_LEN);
	hw_hmac_sha256(fk, sizeof fk, th, HW_SHA256_LEN, out);
	wipe_bytes(fk, sizeof fk);
}

static void std_cv_digest(const uint8_t th[32], uint8_t out[32]) {
	static const char ctx[] = "TLS 1.3, server CertificateVerify";
	uint8_t pad[64];
	memset(pad, 0x20, sizeof pad);
	hw_sha256_ctx c;
	hw_sha256_init(&c);
	hw_sha256_update(&c, pad, sizeof pad);
	hw_sha256_update(&c, ctx, sizeof ctx);
	hw_sha256_update(&c, th, HW_SHA256_LEN);
	hw_sha256_final(&c, out);
}

static int std_seal_into_tx(hw_tls13_tcp *s, hw_tls13_keys *k, uint8_t inner_type, const uint8_t *msg, size_t len) {
	hw_sha256_update(&s->std_th, msg, len);
	return queue_encrypted_record(s, k, inner_type, msg, len);
}

// Seal a single plaintext handshake message directly in-place inside tx_wire (used for the
// Certificate message so we never allocate or copy the DER chain twice).
static int std_seal_cert_msg(hw_tls13_tcp *s, const hw_der *chain, size_t chain_len) {
	size_t entries_len = 0;
	for (size_t i = 0; i < chain_len; i++) entries_len += 3 + chain[i].len + 2;
	size_t msg_len = 4 + 1 + 3 + entries_len;

	if (msg_len <= HW_TLS13_TCP_MAX_PLAINTEXT) {
		size_t need = HW_TLS13_TCP_HEADER_LEN + msg_len + 1 + HW_AEAD_TAG;
		if (hw_buf_reserve(&s->tx_wire, need) != 0) return -1;
		uint8_t *rec = hw_buf_tail(&s->tx_wire);
		uint8_t *m = rec + HW_TLS13_TCP_HEADER_LEN;
		size_t p = 0;
		size_t hs_body = msg_len - 4;
		m[p++] = TLS13_HS_CERTIFICATE;
		m[p++] = (uint8_t)(hs_body >> 16);
		m[p++] = (uint8_t)(hs_body >> 8);
		m[p++] = (uint8_t)hs_body;
		m[p++] = 0; // certificate_request_context
		m[p++] = (uint8_t)(entries_len >> 16);
		m[p++] = (uint8_t)(entries_len >> 8);
		m[p++] = (uint8_t)entries_len;
		for (size_t i = 0; i < chain_len; i++) {
			size_t cl = chain[i].len;
			m[p++] = (uint8_t)(cl >> 16);
			m[p++] = (uint8_t)(cl >> 8);
			m[p++] = (uint8_t)cl;
			memcpy(m + p, chain[i].der, cl);
			p += cl;
			m[p++] = 0;
			m[p++] = 0;
		}
		hw_sha256_update(&s->std_th, m, msg_len);
		size_t out_len = 0;
		if (hw_tls13_record_seal(&s->hs_tx, HW_TLS13_CT_HANDSHAKE, m, msg_len, rec, hw_buf_room(&s->tx_wire),
		                         &out_len) != 0) {
			return -1;
		}
		hw_buf_commit(&s->tx_wire, out_len);
		return 0;
	}

	uint8_t *tmp = malloc(msg_len);
	if (!tmp) return -1;
	size_t p = 0;
	size_t hs_body = msg_len - 4;
	tmp[p++] = TLS13_HS_CERTIFICATE;
	tmp[p++] = (uint8_t)(hs_body >> 16);
	tmp[p++] = (uint8_t)(hs_body >> 8);
	tmp[p++] = (uint8_t)hs_body;
	tmp[p++] = 0;
	tmp[p++] = (uint8_t)(entries_len >> 16);
	tmp[p++] = (uint8_t)(entries_len >> 8);
	tmp[p++] = (uint8_t)entries_len;
	for (size_t i = 0; i < chain_len; i++) {
		size_t cl = chain[i].len;
		tmp[p++] = (uint8_t)(cl >> 16);
		tmp[p++] = (uint8_t)(cl >> 8);
		tmp[p++] = (uint8_t)cl;
		memcpy(tmp + p, chain[i].der, cl);
		p += cl;
		tmp[p++] = 0;
		tmp[p++] = 0;
	}
	int rc = std_seal_into_tx(s, &s->hs_tx, HW_TLS13_CT_HANDSHAKE, tmp, msg_len);
	free(tmp);
	return rc;
}

static int std_handle_client_hello(hw_tls13_tcp *s, const uint8_t *rec, size_t avail) {
	std_ch ch;
	int pr = std_ch_parse(rec, avail, s->std_alpn_list, s->std_alpn_count, s->allow_no_alpn, &ch);
	if (pr == 0) return 0; // need more wire bytes
	if (pr < 0) {
		if (s->fallback_on_unsupported) {
			s->want_fallback = 1;
			return HW_TLS13_TCP_FALLBACK;
		}
		s->local_alert = HW_TLS_ALERT_HANDSHAKE_FAILURE;
		s->fatal = 1;
		return -1;
	}

	s->std_cipher = ch.chosen_cipher;
	if (ch.has_sni) {
		s->std_has_sni = 1;
		memcpy(s->std_sni, ch.sni.p, ch.sni.n);
		s->std_sni[ch.sni.n] = '\0';
	}
	if (ch.alpn_matched) {
		s->std_has_alpn = 1;
		memcpy(s->std_alpn_sel, ch.alpn_sel, strlen(ch.alpn_sel) + 1);
	}

	const hw_der *chain = s->std_chain;
	size_t chain_len = s->std_chain_len;
	const uint8_t *priv_key = s->std_key;
	if (s->std_cert_for) {
		const hw_der *sc = NULL;
		size_t sn = 0;
		const uint8_t *sk = NULL;
		if (s->std_cert_for(s->std_cert_ud, s->std_has_sni ? s->std_sni : NULL, &sc, &sn, &sk) == 1) {
			chain = sc;
			chain_len = sn;
			priv_key = sk;
		}
	}
	if (!chain || chain_len == 0 || chain_len > HW_CERT_CHAIN_MAX || !priv_key) {
		if (s->fallback_on_unsupported) {
			s->want_fallback = 1;
			return HW_TLS13_TCP_FALLBACK;
		}
		s->local_alert = HW_TLS_ALERT_INTERNAL_ERROR;
		s->fatal = 1;
		return -1;
	}

	// Ephemeral X25519 keygen + ECDHE (x25519_x64.S ASM).
	uint8_t srv_rnd[32], eph_priv[HW_X25519_LEN], eph_pub[HW_X25519_LEN], ecdhe[HW_X25519_LEN];
	if (hw_sys_random(srv_rnd, sizeof srv_rnd) != 0 || hw_x25519_keygen(eph_priv, eph_pub) != 0) {
		s->local_alert = HW_TLS_ALERT_INTERNAL_ERROR;
		s->fatal = 1;
		return -1;
	}
	if (hw_x25519(ecdhe, eph_priv, ch.x25519_share) != 0) {
		wipe_bytes(eph_priv, sizeof eph_priv);
		wipe_bytes(ecdhe, sizeof ecdhe);
		s->local_alert = HW_TLS_ALERT_ILLEGAL_PARAMETER;
		s->fatal = 1;
		return -1;
	}
	wipe_bytes(eph_priv, sizeof eph_priv);

	// Copy session_id before consuming rx_wire.
	uint8_t sid[32];
	size_t sid_len = ch.session_id.n;
	if (sid_len > 0) memcpy(sid, ch.session_id.p, sid_len);

	// Update transcript with ClientHello and consume the record from rx_wire.
	hw_sha256_init(&s->std_th);
	hw_sha256_update(&s->std_th, ch.hs_msg, ch.hs_msg_len);
	hw_buf_consume(&s->rx_wire, ch.record_len);

	// Build ServerHello on stack and frame into tx_wire.
	uint8_t sh[192];
	size_t p = 0;
	sh[p++] = TLS13_HS_SERVER_HELLO;
	size_t sh_len_pos = p;
	p += 3;
	sh[p++] = 0x03;
	sh[p++] = 0x03; // legacy_version
	memcpy(sh + p, srv_rnd, 32);
	p += 32;
	sh[p++] = (uint8_t)sid_len;
	if (sid_len > 0) {
		memcpy(sh + p, sid, sid_len);
		p += sid_len;
	}
	sh[p++] = (uint8_t)(s->std_cipher >> 8);
	sh[p++] = (uint8_t)(s->std_cipher & 0xff);
	sh[p++] = 0; // legacy_compression_method
	// Extensions: supported_versions (6 B) + key_share (40 B) = 46 B.
	sh[p++] = 0x00;
	sh[p++] = 46;
	sh[p++] = 0x00;
	sh[p++] = TLS13_EXT_SUPPORTED_VERSIONS;
	sh[p++] = 0x00;
	sh[p++] = 0x02;
	sh[p++] = 0x03;
	sh[p++] = 0x04;
	sh[p++] = 0x00;
	sh[p++] = TLS13_EXT_KEY_SHARE;
	sh[p++] = 0x00;
	sh[p++] = 36;
	sh[p++] = 0x00;
	sh[p++] = TLS13_GROUP_X25519;
	sh[p++] = 0x00;
	sh[p++] = HW_X25519_LEN;
	memcpy(sh + p, eph_pub, HW_X25519_LEN);
	p += HW_X25519_LEN;
	size_t sh_body = p - 4;
	sh[sh_len_pos] = (uint8_t)(sh_body >> 16);
	sh[sh_len_pos + 1] = (uint8_t)(sh_body >> 8);
	sh[sh_len_pos + 2] = (uint8_t)sh_body;

	hw_sha256_update(&s->std_th, sh, p);
	if (queue_plaintext_record(s, HW_TLS13_CT_HANDSHAKE, TLS13_LEGACY_VER_REC, sh, p) != 0) {
		wipe_bytes(ecdhe, sizeof ecdhe);
		s->last_errno = ENOMEM;
		s->fatal = 1;
		return -1;
	}

	// RFC 8446 Appendix D.4: middlebox compatibility dummy CCS when client sent session_id.
	if (sid_len > 0) {
		static const uint8_t ccs[1] = {0x01};
		if (queue_plaintext_record(s, HW_TLS13_CT_CCS, TLS13_LEGACY_VER_REC, ccs, 1) != 0) {
			wipe_bytes(ecdhe, sizeof ecdhe);
			s->last_errno = ENOMEM;
			s->fatal = 1;
			return -1;
		}
	}

	// Handshake key schedule (sha256_shani_x64.S ASM).
	uint8_t th[HW_SHA256_LEN], zero[HW_SHA256_LEN] = {0}, empty[HW_SHA256_LEN];
	uint8_t early[HW_SHA256_LEN], derived[HW_SHA256_LEN], hs_sec[HW_SHA256_LEN];
	uint8_t c_hs[HW_SHA256_LEN], s_hs[HW_SHA256_LEN];
	std_th_peek(&s->std_th, th);
	hw_sha256("", 0, empty);
	hw_hkdf_extract(NULL, 0, zero, sizeof zero, early);
	std_derive_secret(early, "derived", empty, derived);
	hw_hkdf_extract(derived, sizeof derived, ecdhe, sizeof ecdhe, hs_sec);
	std_derive_secret(hs_sec, "c hs traffic", th, c_hs);
	std_derive_secret(hs_sec, "s hs traffic", th, s_hs);
	wipe_bytes(ecdhe, sizeof ecdhe);
	wipe_bytes(early, sizeof early);
	wipe_bytes(derived, sizeof derived);

	if (hw_tls13_keys_init(&s->hs_rx, s->std_cipher, c_hs) != 0 ||
	    hw_tls13_keys_init(&s->hs_tx, s->std_cipher, s_hs) != 0) {
		wipe_bytes(hs_sec, sizeof hs_sec);
		wipe_bytes(c_hs, sizeof c_hs);
		wipe_bytes(s_hs, sizeof s_hs);
		s->fatal = 1;
		return -1;
	}
	s->rx_level = HW_TLS_HANDSHAKE;
	s->tx_level = HW_TLS_HANDSHAKE;

	// EncryptedExtensions (ALPN only if negotiated; no quic_transport_parameters).
	uint8_t ee[280];
	size_t ep = 0;
	ee[ep++] = TLS13_HS_ENCRYPTED_EXTENSIONS;
	size_t ee_len_pos = ep;
	ep += 3;
	size_t ee_exts_pos = ep;
	ep += 2;
	if (s->std_has_alpn) {
		size_t alen = strlen(s->std_alpn_sel);
		size_t list_len = 1 + alen;
		size_t ext_len = 2 + list_len;
		ee[ep++] = 0x00;
		ee[ep++] = TLS13_EXT_ALPN;
		ee[ep++] = (uint8_t)(ext_len >> 8);
		ee[ep++] = (uint8_t)(ext_len & 0xff);
		ee[ep++] = (uint8_t)(list_len >> 8);
		ee[ep++] = (uint8_t)(list_len & 0xff);
		ee[ep++] = (uint8_t)alen;
		memcpy(ee + ep, s->std_alpn_sel, alen);
		ep += alen;
	}
	size_t ee_exts_len = ep - ee_exts_pos - 2;
	ee[ee_exts_pos] = (uint8_t)(ee_exts_len >> 8);
	ee[ee_exts_pos + 1] = (uint8_t)(ee_exts_len & 0xff);
	size_t ee_body = ep - 4;
	ee[ee_len_pos] = (uint8_t)(ee_body >> 16);
	ee[ee_len_pos + 1] = (uint8_t)(ee_body >> 8);
	ee[ee_len_pos + 2] = (uint8_t)ee_body;

	if (std_seal_into_tx(s, &s->hs_tx, HW_TLS13_CT_HANDSHAKE, ee, ep) != 0) goto fail_keys;

	// Certificate (sealed in place inside tx_wire when <= 16 KiB).
	if (std_seal_cert_msg(s, chain, chain_len) != 0) goto fail_keys;

	// CertificateVerify (p256_x64.S ASM).
	uint8_t digest[HW_SHA256_LEN], sig[HW_P256_SIG_DER_MAX];
	std_th_peek(&s->std_th, th);
	std_cv_digest(th, digest);
	int sig_len = hw_p256_sign(priv_key, digest, sig);
	if (sig_len < 0) goto fail_keys;
	uint8_t cv[8 + HW_P256_SIG_DER_MAX];
	size_t cv_body = 4 + (size_t)sig_len;
	cv[0] = TLS13_HS_CERTIFICATE_VERIFY;
	cv[1] = (uint8_t)(cv_body >> 16);
	cv[2] = (uint8_t)(cv_body >> 8);
	cv[3] = (uint8_t)cv_body;
	cv[4] = (uint8_t)(TLS13_SIG_ECDSA_P256 >> 8);
	cv[5] = (uint8_t)(TLS13_SIG_ECDSA_P256 & 0xff);
	cv[6] = (uint8_t)((size_t)sig_len >> 8);
	cv[7] = (uint8_t)((size_t)sig_len & 0xff);
	memcpy(cv + 8, sig, (size_t)sig_len);
	if (std_seal_into_tx(s, &s->hs_tx, HW_TLS13_CT_HANDSHAKE, cv, 8 + (size_t)sig_len) != 0) goto fail_keys;

	// Server Finished.
	uint8_t fin[4 + HW_SHA256_LEN];
	std_th_peek(&s->std_th, th);
	fin[0] = TLS13_HS_FINISHED;
	fin[1] = 0;
	fin[2] = 0;
	fin[3] = HW_SHA256_LEN;
	std_verify_data(s_hs, th, fin + 4);
	if (std_seal_into_tx(s, &s->hs_tx, HW_TLS13_CT_HANDSHAKE, fin, sizeof fin) != 0) goto fail_keys;

	// Expected client Finished verify_data + application traffic secrets.
	std_th_peek(&s->std_th, th);
	std_verify_data(c_hs, th, s->std_peer_fin);
	wipe_bytes(c_hs, sizeof c_hs);
	wipe_bytes(s_hs, sizeof s_hs);
	hw_tls13_keys_wipe(&s->hs_tx); // done sending handshake messages

	uint8_t master[HW_SHA256_LEN], c_ap[HW_SHA256_LEN], s_ap[HW_SHA256_LEN];
	std_derive_secret(hs_sec, "derived", empty, derived);
	hw_hkdf_extract(derived, sizeof derived, zero, sizeof zero, master);
	std_derive_secret(master, "c ap traffic", th, c_ap);
	std_derive_secret(master, "s ap traffic", th, s_ap);
	wipe_bytes(hs_sec, sizeof hs_sec);
	wipe_bytes(derived, sizeof derived);
	wipe_bytes(master, sizeof master);

	if (hw_tls13_keys_init(&s->app_tx, s->std_cipher, s_ap) != 0 ||
	    hw_tls13_keys_init(&s->app_rx, s->std_cipher, c_ap) != 0) {
		wipe_bytes(c_ap, sizeof c_ap);
		wipe_bytes(s_ap, sizeof s_ap);
		s->fatal = 1;
		return -1;
	}
	wipe_bytes(c_ap, sizeof c_ap);
	wipe_bytes(s_ap, sizeof s_ap);

	s->tx_level = HW_TLS_APP;
	s->std_state = TLS13_STD_WAIT_FIN;
	return 1;

fail_keys:
	wipe_bytes(hs_sec, sizeof hs_sec);
	wipe_bytes(c_hs, sizeof c_hs);
	wipe_bytes(s_hs, sizeof s_hs);
	s->fatal = 1;
	return -1;
}

static int std_handle_hs_payload(hw_tls13_tcp *s, const uint8_t *p, size_t n) {
	if (s->std_state == TLS13_STD_WAIT_FIN) {
		if (n != 4 + HW_SHA256_LEN || p[0] != TLS13_HS_FINISHED || p[1] != 0 || p[2] != 0 || p[3] != HW_SHA256_LEN) {
			s->local_alert = HW_TLS_ALERT_DECODE_ERROR;
			s->fatal = 1;
			return -1;
		}
		if (!hw_ct_equal(p + 4, s->std_peer_fin, HW_SHA256_LEN)) {
			s->local_alert = HW_TLS_ALERT_DECRYPT_ERROR;
			s->fatal = 1;
			return -1;
		}
		wipe_bytes(s->std_peer_fin, sizeof s->std_peer_fin);
		hw_tls13_keys_wipe(&s->hs_rx);
		s->std_state = TLS13_STD_DONE;
		s->done = 1;
		s->rx_level = HW_TLS_APP;
		s->tx_level = HW_TLS_APP;
		return 0;
	}
	s->local_alert = HW_TLS_ALERT_UNEXPECTED_MESSAGE;
	s->fatal = 1;
	return -1;
}

// ---- hw_tls callbacks (QUIC-adapted mode) ---------------------------------------------------

static int tls_emit_cb(void *ud, hw_tls_level level, const uint8_t *data, size_t len) {
	hw_tls13_tcp *s = ud;
	if (level == HW_TLS_INITIAL) {
		uint16_t ver = (!s->is_server && !s->sent_first_ch) ? TLS13_LEGACY_VER_CH : TLS13_LEGACY_VER_REC;
		if (!s->is_server) s->sent_first_ch = 1;
		return queue_plaintext_record(s, HW_TLS13_CT_HANDSHAKE, ver, data, len);
	}
	if (level == HW_TLS_HANDSHAKE) {
		if (!s->hs_tx.ready) return -1;
		return queue_encrypted_record(s, &s->hs_tx, HW_TLS13_CT_HANDSHAKE, data, len);
	}
	if (level == HW_TLS_APP) {
		if (!s->app_tx.ready) return -1;
		return queue_encrypted_record(s, &s->app_tx, HW_TLS13_CT_HANDSHAKE, data, len);
	}
	return -1;
}

static int tls_secret_cb(void *ud, hw_tls_level level, int write, uint16_t cipher, const uint8_t secret[32]) {
	hw_tls13_tcp *s = ud;
	if (level == HW_TLS_HANDSHAKE) {
		hw_tls13_keys *dst = write ? &s->hs_tx : &s->hs_rx;
		return hw_tls13_keys_init(dst, cipher, secret);
	}
	if (level == HW_TLS_APP) {
		hw_tls13_keys *dst = write ? &s->app_tx : &s->app_rx;
		if (hw_tls13_keys_init(dst, cipher, secret) != 0) return -1;
		if (write) s->tx_level = HW_TLS_APP;
		return 0;
	}
	return -1;
}

// ---- Linux kTLS handoff ---------------------------------------------------------------------

#if defined(__linux__)
static int ktls_ulp_cached(void) {
	int cached = atomic_load_explicit(&g_ktls_ulp_ok, memory_order_relaxed);
	if (cached >= 0) return cached;
	int avail = 0;
	int err = 0;
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd >= 0) {
		int rc = setsockopt(fd, IPPROTO_TCP, TCP_ULP, "tls", sizeof("tls"));
		if (rc == 0 || errno == ENOTCONN) {
			avail = 1;
		} else {
			err = errno;
		}
		close(fd);
	} else {
		err = errno;
	}
	int expected = -1;
	if (atomic_compare_exchange_strong_explicit(&g_ktls_ulp_ok, &expected, avail, memory_order_relaxed,
	                                            memory_order_relaxed)) {
		atomic_store_explicit(&g_ktls_ulp_errno, err, memory_order_relaxed);
	}
	return avail;
}

static int fill_ktls_crypto_info(const hw_tls13_keys *k, struct tls12_crypto_info_aes_gcm_128 *gcm,
                                 struct tls12_crypto_info_chacha20_poly1305 *chacha, const void **ptr_out,
                                 socklen_t *len_out) {
	if (!k || !k->ready) return -1;
	if (k->cipher == HW_TLS_CIPHER_AES128GCM) {
		memset(gcm, 0, sizeof *gcm);
		gcm->info.version = TLS_1_3_VERSION;
		gcm->info.cipher_type = TLS_CIPHER_AES_GCM_128;
		memcpy(gcm->salt, k->iv, TLS_CIPHER_AES_GCM_128_SALT_SIZE);
		memcpy(gcm->iv, k->iv + TLS_CIPHER_AES_GCM_128_SALT_SIZE, TLS_CIPHER_AES_GCM_128_IV_SIZE);
		memcpy(gcm->key, k->key, TLS_CIPHER_AES_GCM_128_KEY_SIZE);
		be64_put(gcm->rec_seq, k->seq);
		*ptr_out = gcm;
		*len_out = (socklen_t)sizeof *gcm;
		return 0;
	}
	if (k->cipher == HW_TLS_CIPHER_CHACHA20) {
		memset(chacha, 0, sizeof *chacha);
		chacha->info.version = TLS_1_3_VERSION;
		chacha->info.cipher_type = TLS_CIPHER_CHACHA20_POLY1305;
		memcpy(chacha->iv, k->iv, TLS_CIPHER_CHACHA20_POLY1305_IV_SIZE);
		memcpy(chacha->key, k->key, TLS_CIPHER_CHACHA20_POLY1305_KEY_SIZE);
		be64_put(chacha->rec_seq, k->seq);
		*ptr_out = chacha;
		*len_out = (socklen_t)sizeof *chacha;
		return 0;
	}
	return -1;
}

static void try_enable_ktls(hw_tls13_tcp *s) {
	if (!s->enable_ktls || s->ktls_attempted) return;
	if (hw_buf_avail(&s->tx_wire) > 0) return; // must flush all userspace handshake records first
	s->ktls_attempted = 1;

	if (!ktls_ulp_cached()) {
		int err = atomic_load_explicit(&g_ktls_ulp_errno, memory_order_relaxed);
		if (err == 0) err = ENOENT;
		s->ktls.tx_errno = err;
		s->ktls.rx_errno = err;
		return;
	}

	if (setsockopt(s->fd, SOL_TCP, TCP_ULP, "tls", sizeof("tls")) != 0) {
		int err = errno;
		s->ktls.tx_errno = err;
		s->ktls.rx_errno = err;
		return;
	}

	struct tls12_crypto_info_aes_gcm_128 gcm;
	struct tls12_crypto_info_chacha20_poly1305 chacha;
	const void *ci = NULL;
	socklen_t ci_len = 0;

	if (fill_ktls_crypto_info(&s->app_tx, &gcm, &chacha, &ci, &ci_len) == 0) {
		if (setsockopt(s->fd, SOL_TLS, TLS_TX, ci, ci_len) == 0) {
			s->ktls.tx_enabled = 1;
			s->ktls.tx_errno = 0;
			s->ktls.mode |= HW_TLS13_MODE_KTLS_TX;
			hw_tls13_keys_wipe(&s->app_tx);
			hw_buf_free(&s->tx_wire);
		} else {
			s->ktls.tx_errno = errno;
		}
	} else {
		s->ktls.tx_errno = EPROTONOSUPPORT;
	}

	// Only hand off RX when there are no unread ciphertext records left in rx_wire.
	if (hw_buf_avail(&s->rx_wire) == 0 && fill_ktls_crypto_info(&s->app_rx, &gcm, &chacha, &ci, &ci_len) == 0) {
		if (setsockopt(s->fd, SOL_TLS, TLS_RX, ci, ci_len) == 0) {
			s->ktls.rx_enabled = 1;
			s->ktls.rx_errno = 0;
			s->ktls.mode |= HW_TLS13_MODE_KTLS_RX;
			hw_tls13_keys_wipe(&s->app_rx);
			hw_buf_free(&s->rx_wire);
		} else {
			s->ktls.rx_errno = errno;
		}
	} else if (hw_buf_avail(&s->rx_wire) > 0) {
		s->ktls.rx_errno = EAGAIN;
	} else {
		s->ktls.rx_errno = EPROTONOSUPPORT;
	}

	wipe_bytes(&gcm, sizeof gcm);
	wipe_bytes(&chacha, sizeof chacha);
}
#else
static void try_enable_ktls(hw_tls13_tcp *s) {
	if (!s->enable_ktls || s->ktls_attempted) return;
	s->ktls_attempted = 1;
	s->ktls.tx_errno = ENOTSUP;
	s->ktls.rx_errno = ENOTSUP;
}
#endif

int hw_tls13_tcp_probe_ktls(int *tx_errno_out, int *rx_errno_out) {
#if defined(__linux__)
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 1, NULL);
	if (lfd < 0) {
		int e = errno;
		if (tx_errno_out) *tx_errno_out = e;
		if (rx_errno_out) *rx_errno_out = e;
		return 0;
	}
	struct sockaddr_storage ss;
	socklen_t slen = sizeof ss;
	if (getsockname(lfd, (struct sockaddr *)&ss, &slen) != 0) {
		int e = errno;
		close(lfd);
		if (tx_errno_out) *tx_errno_out = e;
		if (rx_errno_out) *rx_errno_out = e;
		return 0;
	}
	uint16_t port = hw_addr_port((const struct sockaddr *)&ss);
	int cfd = hw_connect_tcp("127.0.0.1", port, 2000);
	int sfd = -1;
	if (cfd >= 0) {
		struct pollfd pfd = {.fd = lfd, .events = POLLIN, .revents = 0};
		if (poll(&pfd, 1, 2000) > 0) sfd = accept(lfd, NULL, NULL);
	}
	close(lfd);
	if (cfd < 0 || sfd < 0) {
		int e = errno;
		if (cfd >= 0) close(cfd);
		if (sfd >= 0) close(sfd);
		if (tx_errno_out) *tx_errno_out = e;
		if (rx_errno_out) *rx_errno_out = e;
		return 0;
	}
	int ok = 0;
	int err = 0;
	if (setsockopt(cfd, SOL_TCP, TCP_ULP, "tls", sizeof("tls")) == 0) {
		struct tls12_crypto_info_aes_gcm_128 gcm;
		memset(&gcm, 0, sizeof gcm);
		gcm.info.version = TLS_1_3_VERSION;
		gcm.info.cipher_type = TLS_CIPHER_AES_GCM_128;
		int tx_e = (setsockopt(cfd, SOL_TLS, TLS_TX, &gcm, sizeof gcm) == 0) ? 0 : errno;
		int rx_e = (setsockopt(cfd, SOL_TLS, TLS_RX, &gcm, sizeof gcm) == 0) ? 0 : errno;
		if (tx_errno_out) *tx_errno_out = tx_e;
		if (rx_errno_out) *rx_errno_out = rx_e;
		ok = (tx_e == 0 && rx_e == 0) ? 1 : 0;
		atomic_store_explicit(&g_ktls_ulp_ok, 1, memory_order_relaxed);
		atomic_store_explicit(&g_ktls_ulp_errno, 0, memory_order_relaxed);
	} else {
		err = errno;
		if (tx_errno_out) *tx_errno_out = err;
		if (rx_errno_out) *rx_errno_out = err;
		atomic_store_explicit(&g_ktls_ulp_ok, 0, memory_order_relaxed);
		atomic_store_explicit(&g_ktls_ulp_errno, err, memory_order_relaxed);
	}
	close(cfd);
	close(sfd);
	return ok;
#else
	if (tx_errno_out) *tx_errno_out = ENOTSUP;
	if (rx_errno_out) *rx_errno_out = ENOTSUP;
	return 0;
#endif
}

// ---- Lifecycle ------------------------------------------------------------------------------

hw_tls13_tcp *hw_tls13_tcp_new(int fd, const hw_tls13_tcp_config *cfg) {
	if (fd < 0 || !cfg) return NULL;

	static const char *const default_alpn[] = {"wisp-v2"};
	static const uint8_t default_tp[] = {0x00};

	hw_tls13_tcp *s = calloc(1, sizeof *s);
	if (!s) return NULL;
	s->fd = fd;
	s->is_server = cfg->is_server ? 1 : 0;
	s->enable_ktls = cfg->enable_ktls ? 1 : 0;
	s->standard_tcp = (cfg->standard_tcp && s->is_server) ? 1 : 0;
	s->allow_no_alpn = cfg->allow_no_alpn ? 1 : 0;
	s->fallback_on_unsupported = cfg->fallback_on_unsupported ? 1 : 0;
	s->tx_level = HW_TLS_INITIAL;
	s->rx_level = HW_TLS_INITIAL;
	hw_buf_init(&s->rx_wire);
	hw_buf_init(&s->rx_plain);
	hw_buf_init(&s->tx_wire);

	if (s->standard_tcp) {
		s->std_state = TLS13_STD_WAIT_CH;
		s->std_chain = cfg->chain;
		s->std_chain_len = cfg->chain_len;
		s->std_key = cfg->key;
		s->std_cert_for = cfg->cert_for;
		s->std_cert_ud = cfg->cert_ud;
		if (cfg->alpn && cfg->alpn_count > 0) {
			size_t n = HW_MIN(cfg->alpn_count, (size_t)TLS13_STD_ALPN_MAX);
			for (size_t i = 0; i < n; i++) s->std_alpn_list[i] = cfg->alpn[i];
			s->std_alpn_count = n;
		}
		return s;
	}

	hw_tls_config tcfg;
	memset(&tcfg, 0, sizeof tcfg);
	tcfg.is_server = s->is_server;
	tcfg.chain = cfg->chain;
	tcfg.chain_len = cfg->chain_len;
	tcfg.key = cfg->key;
	tcfg.cert_for = cfg->cert_for;
	tcfg.cert_ud = cfg->cert_ud;
	tcfg.alpn = (cfg->alpn && cfg->alpn_count > 0) ? cfg->alpn : default_alpn;
	tcfg.alpn_count = (cfg->alpn && cfg->alpn_count > 0) ? cfg->alpn_count : 1;
	tcfg.transport_params =
	    (cfg->transport_params && cfg->transport_params_len > 0) ? cfg->transport_params : default_tp;
	tcfg.transport_params_len = (cfg->transport_params && cfg->transport_params_len > 0) ? cfg->transport_params_len : 1;
	tcfg.server_name = cfg->server_name;
	tcfg.pin_sha256 = cfg->pin_sha256;
	tcfg.key_pins_sha256 = cfg->key_pins_sha256;
	tcfg.key_pin_count = cfg->key_pin_count;

	hw_tls_callbacks cb;
	cb.ud = s;
	cb.emit = tls_emit_cb;
	cb.secret = tls_secret_cb;

	s->tls = hw_tls_new(&tcfg, &cb);
	if (!s->tls) {
		free(s);
		return NULL;
	}
	return s;
}

void hw_tls13_tcp_free(hw_tls13_tcp *s) {
	if (!s) return;
	if (s->tls) hw_tls_free(s->tls);
	hw_tls13_keys_wipe(&s->hs_tx);
	hw_tls13_keys_wipe(&s->hs_rx);
	hw_tls13_keys_wipe(&s->app_tx);
	hw_tls13_keys_wipe(&s->app_rx);
	wipe_bytes(s->std_peer_fin, sizeof s->std_peer_fin);
	wipe_bytes(&s->std_th, sizeof s->std_th);
	hw_buf_free(&s->rx_wire);
	hw_buf_free(&s->rx_plain);
	hw_buf_free(&s->tx_wire);
	free(s);
}

// ---- Wire I/O -------------------------------------------------------------------------------

int hw_tls13_tcp_flush(hw_tls13_tcp *s) {
	if (!s) return -1;
	s->want_write = 0;
	while (hw_buf_avail(&s->tx_wire) > 0) {
		ssize_t n = hw_sys_send(s->fd, hw_buf_head(&s->tx_wire), hw_buf_avail(&s->tx_wire), HW_MSG_NOSIGNAL);
		if (n > 0) {
			hw_buf_consume(&s->tx_wire, (size_t)n);
			continue;
		}
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			s->want_write = 1;
			return HW_TLS13_TCP_AGAIN;
		}
		if (n < 0 && errno == EINTR) continue;
		s->last_errno = (n < 0) ? errno : EPIPE;
		s->fatal = 1;
		return -1;
	}
	return 0;
}

// Reads bytes from fd into rx_wire. Returns >0 on progress, 0 on EOF, HW_TLS13_TCP_AGAIN on
// EAGAIN/EWOULDBLOCK, -1 on fatal error.
static ssize_t read_more_wire(hw_tls13_tcp *s) {
	s->want_read = 0;
	// Keep handshake connections small (4 KiB slab). Once established, start at 64 KiB and
	// promote once to a single 128 KiB slab on bulk records (>=4 KiB), compacting in-place only
	// when tail room drops below one full TLS 1.3 record (16645 B). That avoids geometric
	// growth to 256/512 KiB, slashes memmove traffic, and keeps recv() capped at 64 KiB.
	size_t avail = hw_buf_avail(&s->rx_wire);
	size_t target_cap = !s->done ? (size_t)4096 : (s->rx_bulk ? (size_t)131072 : (size_t)65536);
	size_t min_room = s->done ? (size_t)(HW_TLS13_TCP_HEADER_LEN + HW_TLS13_TCP_MAX_CIPHERTEXT) : (size_t)4096;
	if (s->rx_wire.cap < target_cap) {
		size_t need = (target_cap > avail) ? (target_cap - avail) : min_room;
		if (hw_buf_reserve(&s->rx_wire, need) != 0) {
			s->last_errno = ENOMEM;
			s->fatal = 1;
			return -1;
		}
	} else if (hw_buf_room(&s->rx_wire) < min_room) {
		if (s->rx_wire.off > 0) {
			if (avail > 0) memmove(s->rx_wire.data, s->rx_wire.data + s->rx_wire.off, avail);
			s->rx_wire.off = 0;
			s->rx_wire.len = avail;
		}
		if (hw_buf_room(&s->rx_wire) < min_room && hw_buf_reserve(&s->rx_wire, min_room) != 0) {
			s->last_errno = ENOMEM;
			s->fatal = 1;
			return -1;
		}
	}
	size_t room = HW_MIN(hw_buf_room(&s->rx_wire), (size_t)65536);
	for (;;) {
		ssize_t n = hw_sys_recv(s->fd, hw_buf_tail(&s->rx_wire), room, 0);
		if (n > 0) {
			hw_buf_commit(&s->rx_wire, (size_t)n);
			return n;
		}
		if (n == 0) {
			s->peer_eof = 1;
			return 0;
		}
		if (errno == EINTR) continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK) {
			s->want_read = 1;
			return HW_TLS13_TCP_AGAIN;
		}
		s->last_errno = errno;
		s->fatal = 1;
		return -1;
	}
}

static int handle_alert_payload(hw_tls13_tcp *s, const uint8_t *p, size_t n) {
	if (n < 2) {
		s->fatal = 1;
		s->local_alert = HW_TLS_ALERT_DECODE_ERROR;
		return -1;
	}
	uint8_t level = p[0];
	uint8_t desc = p[1];
	if (desc == 0) { // close_notify
		s->peer_eof = 1;
		return 0;
	}
	if (level == 2) { // fatal alert
		s->local_alert = desc;
		s->fatal = 1;
		return -1;
	}
	return 0;
}

// Process one complete TLS record from rx_wire.
// When direct_buf != NULL and the record fits inside direct_cap, application plaintext is
// decrypted straight into direct_buf (zero intermediate copy, no per-connection scratch buffer).
// Returns 1 if a record was processed, 0 if more wire bytes are needed, -1 on fatal error,
// or HW_TLS13_TCP_FALLBACK when standard_tcp requests OpenSSL fallback.
static int process_one_record_to(hw_tls13_tcp *s, uint8_t *direct_buf, size_t direct_cap, size_t *direct_got) {
	if (direct_got) *direct_got = 0;
	size_t avail = hw_buf_avail(&s->rx_wire);
	if (avail < HW_TLS13_TCP_HEADER_LEN) return 0;

	const uint8_t *hdr = hw_buf_head(&s->rx_wire);
	uint8_t outer_ct = hdr[0];
	size_t body_len = ((size_t)hdr[3] << 8) | (size_t)hdr[4];
	if (body_len > HW_TLS13_TCP_MAX_CIPHERTEXT) {
		s->fatal = 1;
		s->local_alert = HW_TLS_ALERT_DECODE_ERROR;
		return -1;
	}
	size_t total = HW_TLS13_TCP_HEADER_LEN + body_len;
	if (avail < total) {
		// In standard_tcp WAIT_CH, bail early to OpenSSL if the first record is not a small CH.
		if (s->standard_tcp && s->std_state == TLS13_STD_WAIT_CH && s->fallback_on_unsupported &&
		    (outer_ct != HW_TLS13_CT_HANDSHAKE || body_len > TLS13_STD_CH_MAX)) {
			s->want_fallback = 1;
			return HW_TLS13_TCP_FALLBACK;
		}
		return 0;
	}

	const uint8_t *rec = hdr;

	// RFC 8446 section 5: middlebox compatibility change_cipher_spec is ignored during handshake.
	if (outer_ct == HW_TLS13_CT_CCS) {
		if (body_len != 1 || rec[5] != 0x01 || s->done) {
			s->fatal = 1;
			s->local_alert = HW_TLS_ALERT_UNEXPECTED_MESSAGE;
			return -1;
		}
		hw_buf_consume(&s->rx_wire, total);
		return 1;
	}

	if (s->rx_level == HW_TLS_INITIAL) {
		if (outer_ct == HW_TLS13_CT_ALERT) {
			int rc = handle_alert_payload(s, rec + HW_TLS13_TCP_HEADER_LEN, body_len);
			hw_buf_consume(&s->rx_wire, total);
			return (rc == 0) ? 1 : -1;
		}
		if (s->standard_tcp) {
			return std_handle_client_hello(s, rec, avail);
		}
		if (outer_ct != HW_TLS13_CT_HANDSHAKE) {
			s->fatal = 1;
			s->local_alert = HW_TLS_ALERT_UNEXPECTED_MESSAGE;
			return -1;
		}
		int rc = hw_tls_input(s->tls, HW_TLS_INITIAL, rec + HW_TLS13_TCP_HEADER_LEN, body_len);
		hw_buf_consume(&s->rx_wire, total);
		if (rc != 0) {
			s->local_alert = hw_tls_alert(s->tls);
			s->fatal = 1;
			return -1;
		}
		if (s->hs_rx.ready) {
			s->rx_level = HW_TLS_HANDSHAKE;
			if (!s->is_server) s->tx_level = HW_TLS_HANDSHAKE;
		}
		return 1;
	}

	// Encrypted record (HW_TLS_HANDSHAKE or HW_TLS_APP).
	if (outer_ct != HW_TLS13_CT_APP || body_len < 1 + HW_AEAD_TAG) {
		s->local_alert = (outer_ct != HW_TLS13_CT_APP) ? HW_TLS_ALERT_UNEXPECTED_MESSAGE : HW_TLS_ALERT_DECODE_ERROR;
		s->fatal = 1;
		return -1;
	}

	hw_tls13_keys *rxk = (s->rx_level == HW_TLS_HANDSHAKE) ? &s->hs_rx : &s->app_rx;
	size_t inner_len = body_len - HW_AEAD_TAG;
	uint8_t *dst = NULL;
	int used_direct = 0;

	if (direct_buf && s->done && hw_buf_avail(&s->rx_plain) == 0 && direct_cap >= inner_len) {
		dst = direct_buf;
		used_direct = 1;
	} else {
		if (hw_buf_reserve(&s->rx_plain, inner_len) != 0) {
			s->last_errno = ENOMEM;
			s->fatal = 1;
			return -1;
		}
		dst = hw_buf_tail(&s->rx_plain);
	}

	uint8_t inner_ct = 0;
	size_t pt_len = 0;
	if (hw_tls13_record_open(rxk, rec, total, &inner_ct, dst, inner_len, &pt_len) != 0) {
		if (used_direct) wipe_bytes(dst, inner_len);
		s->local_alert = HW_TLS_ALERT_DECRYPT_ERROR;
		s->fatal = 1;
		return -1;
	}
	hw_buf_consume(&s->rx_wire, total);

	if (inner_ct == HW_TLS13_CT_APP) {
		if (!s->done) {
			wipe_bytes(dst, pt_len);
			s->local_alert = HW_TLS_ALERT_UNEXPECTED_MESSAGE;
			s->fatal = 1;
			return -1;
		}
		if (pt_len >= 4096) s->rx_bulk = 1;
		if (used_direct) {
			if (direct_got) *direct_got = pt_len;
		} else if (pt_len > 0) {
			hw_buf_commit(&s->rx_plain, pt_len);
		}
		return 1;
	}

	if (inner_ct == HW_TLS13_CT_ALERT) {
		int rc = handle_alert_payload(s, dst, pt_len);
		wipe_bytes(dst, pt_len);
		return (rc == 0) ? 1 : -1;
	}

	if (inner_ct == HW_TLS13_CT_HANDSHAKE) {
		int rc = 0;
		if (s->standard_tcp) {
			rc = std_handle_hs_payload(s, dst, pt_len);
			wipe_bytes(dst, pt_len);
			return (rc == 0) ? 1 : -1;
		}
		rc = hw_tls_input(s->tls, s->rx_level, dst, pt_len);
		wipe_bytes(dst, pt_len);
		if (rc != 0) {
			s->local_alert = hw_tls_alert(s->tls);
			s->fatal = 1;
			return -1;
		}
		if (!s->done && hw_tls_done(s->tls)) {
			s->done = 1;
			s->rx_level = HW_TLS_APP;
			s->tx_level = HW_TLS_APP;
			hw_tls13_keys_wipe(&s->hs_tx);
			hw_tls13_keys_wipe(&s->hs_rx);
		}
		return 1;
	}

	wipe_bytes(dst, pt_len);
	s->local_alert = HW_TLS_ALERT_UNEXPECTED_MESSAGE;
	s->fatal = 1;
	return -1;
}

// ---- Public I/O API -------------------------------------------------------------------------

int hw_tls13_tcp_handshake(hw_tls13_tcp *s) {
	if (!s || s->fatal) return -1;
	if (s->want_fallback) return HW_TLS13_TCP_FALLBACK;
	if (s->done) {
		int frc = hw_tls13_tcp_flush(s);
		if (frc != 0) return frc;
		try_enable_ktls(s);
		return 0;
	}

	if (!s->started) {
		s->started = 1;
		if (!s->standard_tcp && hw_tls_start(s->tls) != 0) {
			s->local_alert = hw_tls_alert(s->tls);
			s->fatal = 1;
			return -1;
		}
	}

	for (;;) {
		int frc = hw_tls13_tcp_flush(s);
		if (frc != 0) return frc;

		int prog = 0;
		while (!s->done) {
			int r = process_one_record_to(s, NULL, 0, NULL);
			if (r == HW_TLS13_TCP_FALLBACK) return HW_TLS13_TCP_FALLBACK;
			if (r < 0) return -1;
			if (r == 0) break;
			prog = 1;
			if (hw_buf_avail(&s->tx_wire) > 0) {
				frc = hw_tls13_tcp_flush(s);
				if (frc != 0) return frc;
			}
		}

		if (s->done) {
			frc = hw_tls13_tcp_flush(s);
			if (frc != 0) return frc;
			try_enable_ktls(s);
			return 0;
		}

		if (s->peer_eof) {
			s->last_errno = ECONNRESET;
			s->fatal = 1;
			return -1;
		}

		ssize_t rn = read_more_wire(s);
		if (rn == HW_TLS13_TCP_AGAIN) {
			if (!prog) return HW_TLS13_TCP_AGAIN;
			continue;
		}
		if (rn < 0) return -1;
		if (rn == 0 && !prog) {
			s->last_errno = ECONNRESET;
			s->fatal = 1;
			return -1;
		}
	}
}

#if defined(__linux__)
static ssize_t ktls_recv_app(hw_tls13_tcp *s, void *buf, size_t len) {
	s->want_read = 0;
	for (;;) {
		uint8_t cbuf[CMSG_SPACE(sizeof(uint8_t))];
		struct iovec iov;
		iov.iov_base = buf;
		iov.iov_len = len;
		struct msghdr msg;
		memset(&msg, 0, sizeof msg);
		msg.msg_iov = &iov;
		msg.msg_iovlen = 1;
		msg.msg_control = cbuf;
		msg.msg_controllen = sizeof cbuf;

		ssize_t n = recvmsg(s->fd, &msg, 0);
		if (n < 0) {
			if (errno == EINTR) continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				s->want_read = 1;
				return HW_TLS13_TCP_AGAIN;
			}
			s->last_errno = errno;
			s->fatal = 1;
			return -1;
		}
		if (n == 0) {
			s->peer_eof = 1;
			return 0;
		}

		uint8_t rec_type = HW_TLS13_CT_APP;
		for (struct cmsghdr *cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
			if (cm->cmsg_level == SOL_TLS && cm->cmsg_type == TLS_GET_RECORD_TYPE &&
			    cm->cmsg_len >= CMSG_LEN(sizeof(uint8_t))) {
				memcpy(&rec_type, CMSG_DATA(cm), 1);
				break;
			}
		}

		if (rec_type == HW_TLS13_CT_APP) return n;
		if (rec_type == HW_TLS13_CT_ALERT) {
			if (handle_alert_payload(s, buf, (size_t)n) < 0) return -1;
			if (s->peer_eof) return 0;
			continue;
		}
		if (rec_type == HW_TLS13_CT_HANDSHAKE) {
			if (s->standard_tcp) {
				if (std_handle_hs_payload(s, buf, (size_t)n) != 0) return -1;
				continue;
			}
			if (hw_tls_input(s->tls, HW_TLS_APP, buf, (size_t)n) != 0) {
				s->local_alert = hw_tls_alert(s->tls);
				s->fatal = 1;
				return -1;
			}
			continue;
		}
		s->local_alert = HW_TLS_ALERT_UNEXPECTED_MESSAGE;
		s->fatal = 1;
		return -1;
	}
}
#endif

ssize_t hw_tls13_tcp_read(hw_tls13_tcp *s, void *buf, size_t len) {
	if (!s || !buf || s->fatal) return -1;
	if (!s->done) {
		int hr = hw_tls13_tcp_handshake(s);
		if (hr != 0) return hr;
	}
	if (len == 0) return 0;

	uint8_t *out = buf;
	size_t total_got = 0;

	if (hw_buf_avail(&s->rx_plain) > 0) {
		size_t take = HW_MIN(len, hw_buf_avail(&s->rx_plain));
		memcpy(out, hw_buf_head(&s->rx_plain), take);
		hw_buf_consume(&s->rx_plain, take);
		total_got += take;
		if (total_got == len || hw_buf_avail(&s->rx_plain) > 0) return (ssize_t)total_got;
	}
	if (s->peer_eof) return (ssize_t)total_got;

#if defined(__linux__)
	if (s->ktls.rx_enabled) {
		if (total_got > 0) return (ssize_t)total_got;
		return ktls_recv_app(s, out, len);
	}
#endif

	for (;;) {
		// Drain all complete buffered records directly into caller's buffer (zero rx_plain copy)
		// before issuing another recv() syscall.
		size_t avail = hw_buf_avail(&s->rx_wire);
		if (total_got > 0 && avail >= HW_TLS13_TCP_HEADER_LEN) {
			const uint8_t *h = hw_buf_head(&s->rx_wire);
			size_t body = ((size_t)h[3] << 8) | (size_t)h[4];
			if (h[0] != HW_TLS13_CT_APP || body < 1 + HW_AEAD_TAG) {
				// Return already-decrypted plaintext before processing alert/handshake/error.
				return (ssize_t)total_got;
			}
			if (avail < HW_TLS13_TCP_HEADER_LEN + body) return (ssize_t)total_got;
			size_t inner_len = body - HW_AEAD_TAG;
			if (len - total_got < inner_len) return (ssize_t)total_got;
		} else if (total_got > 0) {
			return (ssize_t)total_got;
		}

		size_t direct_got = 0;
		int r = process_one_record_to(s, out + total_got, len - total_got, &direct_got);
		if (r < 0) return (total_got > 0) ? (ssize_t)total_got : -1;
		if (direct_got > 0) {
			total_got += direct_got;
			if (total_got < len && hw_buf_avail(&s->rx_wire) >= HW_TLS13_TCP_HEADER_LEN) continue;
			return (ssize_t)total_got;
		}
		if (hw_buf_avail(&s->rx_plain) > 0) {
			size_t take = HW_MIN(len - total_got, hw_buf_avail(&s->rx_plain));
			memcpy(out + total_got, hw_buf_head(&s->rx_plain), take);
			hw_buf_consume(&s->rx_plain, take);
			total_got += take;
			return (ssize_t)total_got;
		}
		if (s->peer_eof) return (ssize_t)total_got;
		if (r > 0) continue;

		if (total_got > 0) return (ssize_t)total_got;
		ssize_t rn = read_more_wire(s);
		if (rn == HW_TLS13_TCP_AGAIN) return HW_TLS13_TCP_AGAIN;
		if (rn < 0) return -1;
		if (rn == 0) return 0;
	}
}

ssize_t hw_tls13_tcp_write(hw_tls13_tcp *s, const void *buf, size_t len) {
	if (!s || (!buf && len > 0) || s->fatal) return -1;
	if (!s->done) {
		int hr = hw_tls13_tcp_handshake(s);
		if (hr != 0) return hr;
	}
	if (len == 0) return 0;

#if defined(__linux__)
	if (s->ktls.tx_enabled) {
		s->want_write = 0;
		for (;;) {
			ssize_t n = hw_sys_send(s->fd, buf, len, HW_MSG_NOSIGNAL);
			if (n >= 0) return n;
			if (errno == EINTR) continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				s->want_write = 1;
				return HW_TLS13_TCP_AGAIN;
			}
			s->last_errno = errno;
			s->fatal = 1;
			return -1;
		}
	}
#endif

	if (hw_buf_avail(&s->tx_wire) > 0) {
		int frc = hw_tls13_tcp_flush(s);
		if (frc != 0) return frc;
	}

	const uint8_t *p = buf;
	size_t sent = 0;
	while (sent < len) {
		// Coalesce up to 4 records (64 KiB plaintext) into tx_wire per send() syscall.
		size_t batch = HW_MIN(len - sent, (size_t)TLS13_TX_BATCH_MAX);
		if (queue_encrypted_record(s, &s->app_tx, HW_TLS13_CT_APP, p + sent, batch) != 0) {
			if (sent > 0) return (ssize_t)sent;
			s->last_errno = ENOMEM;
			s->fatal = 1;
			return -1;
		}
		sent += batch;
		int frc = hw_tls13_tcp_flush(s);
		if (frc == HW_TLS13_TCP_AGAIN) return (ssize_t)sent;
		if (frc < 0) return -1;
	}
	return (ssize_t)sent;
}

ssize_t hw_tls13_tcp_sendfile(hw_tls13_tcp *s, int file_fd, off_t *off, size_t len) {
#if defined(__linux__)
	if (!s || file_fd < 0 || !off || *off < 0) {
		errno = EINVAL;
		return -1;
	}
	if (len == 0) return 0;
	if (!s->done || !s->ktls.tx_enabled) {
		errno = EOPNOTSUPP;
		return -1;
	}
	s->want_write = 0;
	size_t chunk = len > 0x7ffff000u ? 0x7ffff000u : len;
	for (;;) {
		ssize_t n = sendfile(s->fd, file_fd, off, chunk);
		if (n >= 0) return n;
		if (errno == EINTR) continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK) {
			s->want_write = 1;
			return HW_TLS13_TCP_AGAIN;
		}
		if (errno == EOPNOTSUPP || errno == ENOSYS) return -1;
		s->last_errno = errno;
		s->fatal = 1;
		return -1;
	}
#else
	(void)s;
	(void)file_fd;
	(void)off;
	(void)len;
	errno = EOPNOTSUPP;
	return -1;
#endif
}

int hw_tls13_tcp_shutdown(hw_tls13_tcp *s) {
	if (!s || s->fatal) return -1;
	if (s->sent_close_notify) return hw_tls13_tcp_flush(s);
	s->sent_close_notify = 1;

	static const uint8_t alert[2] = {1, 0}; // warning, close_notify
	if (!s->done) {
		if (s->tx_level == HW_TLS_HANDSHAKE && s->hs_tx.ready) {
			(void)queue_encrypted_record(s, &s->hs_tx, HW_TLS13_CT_ALERT, alert, sizeof alert);
		} else {
			(void)queue_plaintext_record(s, HW_TLS13_CT_ALERT, TLS13_LEGACY_VER_REC, alert, sizeof alert);
		}
		return hw_tls13_tcp_flush(s);
	}

#if defined(__linux__)
	if (s->ktls.tx_enabled) {
		uint8_t cbuf[CMSG_SPACE(sizeof(uint8_t))];
		memset(cbuf, 0, sizeof cbuf);
		struct iovec iov;
		iov.iov_base = (void *)alert;
		iov.iov_len = sizeof alert;
		struct msghdr msg;
		memset(&msg, 0, sizeof msg);
		msg.msg_iov = &iov;
		msg.msg_iovlen = 1;
		msg.msg_control = cbuf;
		msg.msg_controllen = sizeof cbuf;
		struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
		cm->cmsg_level = SOL_TLS;
		cm->cmsg_type = TLS_SET_RECORD_TYPE;
		cm->cmsg_len = CMSG_LEN(sizeof(uint8_t));
		uint8_t rt = HW_TLS13_CT_ALERT;
		memcpy(CMSG_DATA(cm), &rt, 1);
		if (sendmsg(s->fd, &msg, HW_MSG_NOSIGNAL) < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				s->want_write = 1;
				return HW_TLS13_TCP_AGAIN;
			}
			return -1;
		}
		return 0;
	}
#endif

	if (queue_encrypted_record(s, &s->app_tx, HW_TLS13_CT_ALERT, alert, sizeof alert) != 0) return -1;
	return hw_tls13_tcp_flush(s);
}

// ---- Accessors ------------------------------------------------------------------------------

int hw_tls13_tcp_get_ktls_info(const hw_tls13_tcp *s, hw_tls13_tcp_ktls_info *out) {
	if (!s || !out) return -1;
	*out = s->ktls;
	return 0;
}

int hw_tls13_tcp_ktls_tx_enabled(const hw_tls13_tcp *s) {
	return s ? s->ktls.tx_enabled : 0;
}

int hw_tls13_tcp_ktls_rx_enabled(const hw_tls13_tcp *s) {
	return s ? s->ktls.rx_enabled : 0;
}

int hw_tls13_tcp_want_write(const hw_tls13_tcp *s) {
	return s ? (s->want_write || hw_buf_avail(&s->tx_wire) > 0) : 0;
}

int hw_tls13_tcp_want_read(const hw_tls13_tcp *s) {
	return s ? s->want_read : 0;
}

int hw_tls13_tcp_has_pending_rx(const hw_tls13_tcp *s) {
	if (!s) return 0;
	if (hw_buf_avail(&s->rx_plain) > 0) return 1;
	size_t avail = hw_buf_avail(&s->rx_wire);
	if (avail >= HW_TLS13_TCP_HEADER_LEN) {
		const uint8_t *h = hw_buf_head(&s->rx_wire);
		size_t body = ((size_t)h[3] << 8) | (size_t)h[4];
		if (avail >= HW_TLS13_TCP_HEADER_LEN + body) return 1;
	}
	return 0;
}

int hw_tls13_tcp_is_standard_tcp(const hw_tls13_tcp *s) {
	return s ? s->standard_tcp : 0;
}

int hw_tls13_tcp_done(const hw_tls13_tcp *s) {
	return s ? (s->done && !s->fatal) : 0;
}

uint8_t hw_tls13_tcp_alert(const hw_tls13_tcp *s) {
	return s ? s->local_alert : 0;
}

uint16_t hw_tls13_tcp_cipher(const hw_tls13_tcp *s) {
	if (!s) return 0;
	return s->standard_tcp ? s->std_cipher : hw_tls_cipher(s->tls);
}

const char *hw_tls13_tcp_alpn(const hw_tls13_tcp *s) {
	if (!s) return NULL;
	if (s->standard_tcp) return s->std_has_alpn ? s->std_alpn_sel : NULL;
	return hw_tls_alpn(s->tls);
}

const char *hw_tls13_tcp_server_name(const hw_tls13_tcp *s) {
	if (!s) return NULL;
	if (s->standard_tcp) return s->std_has_sni ? s->std_sni : NULL;
	return hw_tls_server_name(s->tls);
}

int hw_tls13_tcp_last_errno(const hw_tls13_tcp *s) {
	return s ? s->last_errno : EINVAL;
}

size_t hw_tls13_tcp_pending_rx(const hw_tls13_tcp *s) {
	return s ? hw_buf_avail(&s->rx_plain) : 0;
}

size_t hw_tls13_tcp_pending_tx(const hw_tls13_tcp *s) {
	return s ? hw_buf_avail(&s->tx_wire) : 0;
}
