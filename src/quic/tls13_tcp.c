/*
 * src/quic/tls13_tcp.c - Zero-OpenSSL TLS 1.3 TCP record layer (RFC 8446) backed by hw_tls
 * (src/quic/tls13.c) and hw_aead (src/common/aead.c), with optional Linux kTLS handoff.
 */
#include "holywisp/tls13_tcp.h"

#include "holywisp/buf.h"
#include "holywisp/hw.h"
#include "holywisp/net.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#if defined(__linux__)
#include <linux/tls.h>
#ifndef SOL_TLS
#define SOL_TLS 282
#endif
#ifndef TCP_ULP
#define TCP_ULP 31
#endif
#endif

#define TLS13_LEGACY_VER_CH  0x0301
#define TLS13_LEGACY_VER_REC 0x0303

struct hw_tls13_tcp {
	int fd;
	int is_server;
	int enable_ktls;
	int started;
	int done;
	int peer_eof;
	int fatal;
	int sent_close_notify;
	int last_errno;
	uint8_t local_alert;

	hw_tls *tls;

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
	uint8_t scratch[HW_TLS13_TCP_MAX_CIPHERTEXT];
};

static void wipe_bytes(void *p, size_t n) {
	volatile uint8_t *v = p;
	while (n--) *v++ = 0;
}

static void be64_put(uint8_t out[8], uint64_t v) {
	for (int i = 0; i < 8; i++) out[7 - i] = (uint8_t)(v >> (8 * i));
}

static void build_nonce(const uint8_t iv[HW_AEAD_NONCE], uint64_t seq, uint8_t out[HW_AEAD_NONCE]) {
	memcpy(out, iv, HW_AEAD_NONCE);
	for (int i = 0; i < 8; i++) out[11 - i] ^= (uint8_t)(seq >> (8 * i));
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

	if (pt_len > 0 && pt != out + HW_TLS13_TCP_HEADER_LEN) memmove(out + HW_TLS13_TCP_HEADER_LEN, pt, pt_len);
	out[HW_TLS13_TCP_HEADER_LEN + pt_len] = inner_type;

	uint8_t nonce[HW_AEAD_NONCE];
	build_nonce(k->iv, k->seq, nonce);
	if (k->cipher == HW_TLS_CIPHER_AES128GCM) {
		hw_aes128gcm_seal(&k->gcm, nonce, out, HW_TLS13_TCP_HEADER_LEN, out + HW_TLS13_TCP_HEADER_LEN, inner_len,
		                  out + HW_TLS13_TCP_HEADER_LEN);
	} else if (k->cipher == HW_TLS_CIPHER_CHACHA20) {
		hw_chacha20poly1305_seal(k->key, nonce, out, HW_TLS13_TCP_HEADER_LEN, out + HW_TLS13_TCP_HEADER_LEN, inner_len,
		                         out + HW_TLS13_TCP_HEADER_LEN);
	} else {
		wipe_bytes(nonce, sizeof nonce);
		return -1;
	}
	wipe_bytes(nonce, sizeof nonce);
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
	wipe_bytes(nonce, sizeof nonce);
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
		uint8_t hdr[HW_TLS13_TCP_HEADER_LEN];
		hdr[0] = content_type;
		hdr[1] = (uint8_t)(legacy_ver >> 8);
		hdr[2] = (uint8_t)(legacy_ver & 0xff);
		hdr[3] = (uint8_t)(chunk >> 8);
		hdr[4] = (uint8_t)(chunk & 0xff);
		if (hw_buf_append(&s->tx_wire, hdr, sizeof hdr) != 0) return -1;
		if (chunk > 0 && hw_buf_append(&s->tx_wire, data + off, chunk) != 0) return -1;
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

// ---- hw_tls callbacks -----------------------------------------------------------------------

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
		if (hw_tls13_keys_init(dst, cipher, secret) != 0) return -1;
		return 0;
	}
	if (level == HW_TLS_APP) {
		hw_tls13_keys *dst = write ? &s->app_tx : &s->app_rx;
		if (hw_tls13_keys_init(dst, cipher, secret) != 0) return -1;
		// Keep rx_level on HW_TLS_HANDSHAKE until hw_tls_done() so the server can still verify
		// the client's Finished message. tx_level switches to HW_TLS_APP immediately once installed
		// because hw_tls only installs the app write secret after emitting all handshake flights.
		if (write) s->tx_level = HW_TLS_APP;
		return 0;
	}
	return -1;
}

// ---- Linux kTLS handoff ---------------------------------------------------------------------

#if defined(__linux__)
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
		ok = 1;
		struct tls12_crypto_info_aes_gcm_128 gcm;
		memset(&gcm, 0, sizeof gcm);
		gcm.info.version = TLS_1_3_VERSION;
		gcm.info.cipher_type = TLS_CIPHER_AES_GCM_128;
		int tx_e = (setsockopt(cfd, SOL_TLS, TLS_TX, &gcm, sizeof gcm) == 0) ? 0 : errno;
		int rx_e = (setsockopt(cfd, SOL_TLS, TLS_RX, &gcm, sizeof gcm) == 0) ? 0 : errno;
		if (tx_errno_out) *tx_errno_out = tx_e;
		if (rx_errno_out) *rx_errno_out = rx_e;
		ok = (tx_e == 0 && rx_e == 0) ? 1 : 0;
	} else {
		err = errno;
		if (tx_errno_out) *tx_errno_out = err;
		if (rx_errno_out) *rx_errno_out = err;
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
	s->tx_level = HW_TLS_INITIAL;
	s->rx_level = HW_TLS_INITIAL;
	hw_buf_init(&s->rx_wire);
	hw_buf_init(&s->rx_plain);
	hw_buf_init(&s->tx_wire);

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
	tcfg.transport_params = (cfg->transport_params && cfg->transport_params_len > 0) ? cfg->transport_params : default_tp;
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
	hw_tls_free(s->tls);
	hw_tls13_keys_wipe(&s->hs_tx);
	hw_tls13_keys_wipe(&s->hs_rx);
	hw_tls13_keys_wipe(&s->app_tx);
	hw_tls13_keys_wipe(&s->app_rx);
	hw_buf_free(&s->rx_wire);
	hw_buf_free(&s->rx_plain);
	hw_buf_free(&s->tx_wire);
	wipe_bytes(s->scratch, sizeof s->scratch);
	free(s);
}

// ---- Wire I/O -------------------------------------------------------------------------------

int hw_tls13_tcp_flush(hw_tls13_tcp *s) {
	if (!s) return -1;
	while (hw_buf_avail(&s->tx_wire) > 0) {
		ssize_t n = hw_sys_send(s->fd, hw_buf_head(&s->tx_wire), hw_buf_avail(&s->tx_wire), HW_MSG_NOSIGNAL);
		if (n > 0) {
			hw_buf_consume(&s->tx_wire, (size_t)n);
			continue;
		}
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return HW_TLS13_TCP_AGAIN;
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
	if (hw_buf_reserve(&s->rx_wire, 16384) != 0) {
		s->last_errno = ENOMEM;
		s->fatal = 1;
		return -1;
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
		if (errno == EAGAIN || errno == EWOULDBLOCK) return HW_TLS13_TCP_AGAIN;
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

// Process one complete TLS record from rx_wire if available.
// Returns 1 if a record was processed, 0 if more wire bytes are needed, -1 on fatal error.
static int process_one_record(hw_tls13_tcp *s) {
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
	if (avail < total) return 0;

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
		// Advance RX to handshake keys as soon as hw_tls installs them (non-HRR ServerHello / CH).
		if (s->hs_rx.ready) {
			s->rx_level = HW_TLS_HANDSHAKE;
			if (!s->is_server) s->tx_level = HW_TLS_HANDSHAKE;
		}
		return 1;
	}

	// Encrypted record (HW_TLS_HANDSHAKE or HW_TLS_APP).
	if (outer_ct != HW_TLS13_CT_APP) {
		s->fatal = 1;
		s->local_alert = HW_TLS_ALERT_UNEXPECTED_MESSAGE;
		return -1;
	}

	hw_tls13_keys *rxk = (s->rx_level == HW_TLS_HANDSHAKE) ? &s->hs_rx : &s->app_rx;
	uint8_t inner_ct = 0;
	size_t pt_len = 0;
	if (hw_tls13_record_open(rxk, rec, total, &inner_ct, s->scratch, sizeof s->scratch, &pt_len) != 0) {
		s->local_alert = HW_TLS_ALERT_DECRYPT_ERROR;
		s->fatal = 1;
		return -1;
	}
	hw_buf_consume(&s->rx_wire, total);

	if (inner_ct == HW_TLS13_CT_ALERT) {
		int rc = handle_alert_payload(s, s->scratch, pt_len);
		wipe_bytes(s->scratch, pt_len);
		return (rc == 0) ? 1 : -1;
	}

	if (inner_ct == HW_TLS13_CT_HANDSHAKE) {
		int rc = hw_tls_input(s->tls, s->rx_level, s->scratch, pt_len);
		wipe_bytes(s->scratch, pt_len);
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

	if (inner_ct == HW_TLS13_CT_APP) {
		if (!s->done) {
			wipe_bytes(s->scratch, pt_len);
			s->local_alert = HW_TLS_ALERT_UNEXPECTED_MESSAGE;
			s->fatal = 1;
			return -1;
		}
		if (pt_len > 0 && hw_buf_append(&s->rx_plain, s->scratch, pt_len) != 0) {
			wipe_bytes(s->scratch, pt_len);
			s->last_errno = ENOMEM;
			s->fatal = 1;
			return -1;
		}
		wipe_bytes(s->scratch, pt_len);
		return 1;
	}

	wipe_bytes(s->scratch, pt_len);
	s->local_alert = HW_TLS_ALERT_UNEXPECTED_MESSAGE;
	s->fatal = 1;
	return -1;
}

// ---- Public I/O API -------------------------------------------------------------------------

int hw_tls13_tcp_handshake(hw_tls13_tcp *s) {
	if (!s || s->fatal) return -1;
	if (s->done) {
		int frc = hw_tls13_tcp_flush(s);
		if (frc != 0) return frc;
		try_enable_ktls(s);
		return 0;
	}

	if (!s->started) {
		s->started = 1;
		if (hw_tls_start(s->tls) != 0) {
			s->local_alert = hw_tls_alert(s->tls);
			s->fatal = 1;
			return -1;
		}
	}

	for (;;) {
		int frc = hw_tls13_tcp_flush(s);
		if (frc != 0) return frc;

		// Process any already-buffered records before reading again.
		int prog = 0;
		while (!s->done) {
			int r = process_one_record(s);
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
			if (errno == EAGAIN || errno == EWOULDBLOCK) return HW_TLS13_TCP_AGAIN;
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

	if (hw_buf_avail(&s->rx_plain) > 0) {
		size_t take = HW_MIN(len, hw_buf_avail(&s->rx_plain));
		memcpy(buf, hw_buf_head(&s->rx_plain), take);
		hw_buf_consume(&s->rx_plain, take);
		return (ssize_t)take;
	}
	if (s->peer_eof) return 0;

#if defined(__linux__)
	if (s->ktls.rx_enabled) return ktls_recv_app(s, buf, len);
#endif

	for (;;) {
		int r = process_one_record(s);
		if (r < 0) return -1;
		if (hw_buf_avail(&s->rx_plain) > 0) {
			size_t take = HW_MIN(len, hw_buf_avail(&s->rx_plain));
			memcpy(buf, hw_buf_head(&s->rx_plain), take);
			hw_buf_consume(&s->rx_plain, take);
			return (ssize_t)take;
		}
		if (s->peer_eof) return 0;
		if (r > 0) continue;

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
		for (;;) {
			ssize_t n = hw_sys_send(s->fd, buf, len, HW_MSG_NOSIGNAL);
			if (n >= 0) return n;
			if (errno == EINTR) continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK) return HW_TLS13_TCP_AGAIN;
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
		size_t chunk = HW_MIN(len - sent, (size_t)HW_TLS13_TCP_MAX_PLAINTEXT);
		if (queue_encrypted_record(s, &s->app_tx, HW_TLS13_CT_APP, p + sent, chunk) != 0) {
			if (sent > 0) return (ssize_t)sent;
			s->last_errno = ENOMEM;
			s->fatal = 1;
			return -1;
		}
		sent += chunk;
		int frc = hw_tls13_tcp_flush(s);
		if (frc == HW_TLS13_TCP_AGAIN) return (ssize_t)sent;
		if (frc < 0) return -1;
	}
	return (ssize_t)sent;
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
			if (errno == EAGAIN || errno == EWOULDBLOCK) return HW_TLS13_TCP_AGAIN;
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

int hw_tls13_tcp_done(const hw_tls13_tcp *s) {
	return s ? (s->done && !s->fatal) : 0;
}

uint8_t hw_tls13_tcp_alert(const hw_tls13_tcp *s) {
	return s ? s->local_alert : 0;
}

uint16_t hw_tls13_tcp_cipher(const hw_tls13_tcp *s) {
	return s ? hw_tls_cipher(s->tls) : 0;
}

const char *hw_tls13_tcp_alpn(const hw_tls13_tcp *s) {
	return s ? hw_tls_alpn(s->tls) : NULL;
}

const char *hw_tls13_tcp_server_name(const hw_tls13_tcp *s) {
	return s ? hw_tls_server_name(s->tls) : NULL;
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
