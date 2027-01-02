/*
 * holywisp/tls13_tcp.h - Zero-OpenSSL TLS 1.3 TCP record layer (RFC 8446) backed by holyWisp's
 * in-tree handshake engine (holywisp/tls13.h) and AEAD primitives (holywisp/aead.h), with
 * optional Linux kTLS handoff (TCP_ULP "tls", TLS_TX / TLS_RX) and graceful fallback to the
 * userspace record layer when the kernel module is unavailable.
 *
 * Relationship to src/quic/tls13.c:
 * - src/quic/tls13.c implements the QUIC-mode TLS 1.3 handshake (RFC 9001) without a record layer:
 *   it requires the quic_transport_parameters extension (0x39), requires an empty
 *   legacy_session_id, emits raw handshake messages per encryption level (HW_TLS_INITIAL,
 *   HW_TLS_HANDSHAKE, HW_TLS_APP), and installs HW_TLS_HANDSHAKE / HW_TLS_APP traffic secrets via
 *   callbacks.
 * - Without modifying src/quic/tls13.c, this module adapts it to TCP by:
 *   1. Supplying a default 1-byte marker for transport_params when cfg->transport_params is NULL
 *      (so both tls13_tcp peers satisfy hw_tls cleanly).
 *   2. Framing HW_TLS_INITIAL messages as plaintext TLSPlaintext records (type 22, legacy version
 *      0x0301 for the initial ClientHello, 0x0303 thereafter) and skipping incoming RFC 8446
 *      middlebox compatibility change_cipher_spec records (type 20).
 *   3. Encrypting/decrypting HW_TLS_HANDSHAKE and HW_TLS_APP records as RFC 8446 TLSCiphertext
 *      records (opaque type 23, version 0x0303, 16-byte AEAD tag, inner content type byte,
 *      trailing zero-padding stripped on receive) using HKDF-Expand-Label("key"/"iv") and the
 *      per-record XORed 64-bit sequence nonce.
 *   4. Honoring hw_tls's exact callback order: messages emitted inside server_flight() and
 *      client_on_finished() are sealed with the handshake write key before switching TX to the
 *      application write key; the server keeps RX on the handshake read key until hw_tls_done()
 *      returns 1 after verifying the client's Finished.
 *   5. Optionally handing off the established application keys to Linux kTLS once TX wire bytes
 *      are flushed (and RX wire bytes are empty for TLS_RX), recording any setsockopt errno and
 *      staying on the userspace record layer on failure.
 */
#ifndef HOLYWISP_TLS13_TCP_H
#define HOLYWISP_TLS13_TCP_H

#include "holywisp/aead.h"
#include "holywisp/tls13.h"

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define HW_TLS13_TCP_HEADER_LEN     5
#define HW_TLS13_TCP_MAX_PLAINTEXT  16384
#define HW_TLS13_TCP_MAX_CIPHERTEXT (HW_TLS13_TCP_MAX_PLAINTEXT + 256)
#define HW_TLS13_TCP_RECORD_OVERHEAD (HW_TLS13_TCP_HEADER_LEN + 1 + HW_AEAD_TAG)

// TLS 1.3 content types (RFC 8446 section 5.1).
#define HW_TLS13_CT_CCS       20
#define HW_TLS13_CT_ALERT     21
#define HW_TLS13_CT_HANDSHAKE 22
#define HW_TLS13_CT_APP       23

// Return value indicating a non-blocking socket needs another poll cycle.
#define HW_TLS13_TCP_AGAIN    (-2)
// Return value indicating a ClientHello requires fallback to OpenSSL (TLS 1.2, unsupported
// suite/group/sigalg, early_data, or non-matching ALPN when fallback_on_unsupported is set).
#define HW_TLS13_TCP_FALLBACK (-3)

// kTLS offload state bitmask.
#define HW_TLS13_MODE_USERSPACE 0u
#define HW_TLS13_MODE_KTLS_TX   (1u << 0)
#define HW_TLS13_MODE_KTLS_RX   (1u << 1)
#define HW_TLS13_MODE_KTLS_BOTH (HW_TLS13_MODE_KTLS_TX | HW_TLS13_MODE_KTLS_RX)

#ifndef HW_TLS_CIPHER_AES256GCM
#define HW_TLS_CIPHER_AES256GCM 0x1302
#endif

// Per-direction RFC 8446 record protection state.
typedef struct {
	uint16_t cipher; // HW_TLS_CIPHER_AES128GCM, HW_TLS_CIPHER_AES256GCM or HW_TLS_CIPHER_CHACHA20
	uint8_t key[32];
	size_t key_len; // 16 for AES-128-GCM, 32 for AES-256-GCM / ChaCha20-Poly1305
	uint8_t iv[HW_AEAD_NONCE];
	uint64_t seq;
	int ready;
	hw_aes128gcm gcm;
	hw_aes256gcm gcm256;
} hw_tls13_keys;

// Derive TLS 1.3 record key and IV from a 32-byte traffic secret (0x1301/0x1303, SHA-256).
// Returns 0 on success, -1 on unsupported cipher.
int hw_tls13_keys_init(hw_tls13_keys *k, uint16_t cipher, const uint8_t secret[32]);

// Derive TLS 1.3 record key and IV from a secret of hash_len bytes (32 for SHA-256 ciphers,
// 48 for TLS_AES_256_GCM_SHA384). Returns 0 on success, -1 on unsupported cipher or length.
int hw_tls13_keys_init_len(hw_tls13_keys *k, uint16_t cipher, const uint8_t *secret, size_t secret_len);

// Wipe all secret material from k.
void hw_tls13_keys_wipe(hw_tls13_keys *k);

// Seal one RFC 8446 TLSCiphertext record into out[0..out_cap). pt and out + 5 may overlap
// identically (in place). Increments k->seq on success. Returns 0 or -1.
int hw_tls13_record_seal(hw_tls13_keys *k, uint8_t inner_type, const uint8_t *pt, size_t pt_len, uint8_t *out,
                         size_t out_cap, size_t *out_len);

// Open one complete RFC 8446 TLSCiphertext record (header included) into out[0..out_cap).
// Strips trailing zero padding bytes (RFC 8446 section 5.4) and stores the recovered inner content
// type in *inner_type. Increments k->seq only on successful tag verification. Returns 0 or -1.
int hw_tls13_record_open(hw_tls13_keys *k, const uint8_t *rec, size_t rec_len, uint8_t *inner_type, uint8_t *out,
                         size_t out_cap, size_t *out_len);

typedef struct {
	int is_server;
	int enable_ktls; // 1 = try Linux kTLS handoff after handshake, fall back to userspace on error
	// Server certificate chain (leaf first) and P-256 private key.
	const hw_der *chain;
	size_t chain_len;
	const uint8_t *key;
	int (*cert_for)(void *cert_ud, const char *server_name, const hw_der **chain, size_t *chain_len,
	                const uint8_t **key);
	void *cert_ud;
	// Optional ALPN list (defaults to {"wisp-v2"} when NULL or alpn_count == 0).
	const char *const *alpn;
	size_t alpn_count;
	// Optional transport_params body for hw_tls (defaults to a 1-byte marker {0x00}).
	const uint8_t *transport_params;
	size_t transport_params_len;
	// Client SNI and certificate/key pinning.
	const char *server_name;
	const uint8_t *pin_sha256;
	const uint8_t *key_pins_sha256;
	size_t key_pin_count;
	// Standard RFC 8446 TCP TLS 1.3 mode (server-side): no quic_transport_parameters required or
	// emitted, accepts non-empty legacy_session_id (with RFC 8446 Appendix D.4 middlebox CCS),
	// zero heap allocations for the handshake, and optional ALPN / OpenSSL fallback signaling.
	int standard_tcp;
	int allow_no_alpn;
	int fallback_on_unsupported;
} hw_tls13_tcp_config;

typedef struct {
	int has_sni;
	char sni[256];
	int has_alpn;
	char alpn[256];
	uint16_t chosen_cipher; // HW_TLS_CIPHER_AES128GCM, HW_TLS_CIPHER_AES256GCM or HW_TLS_CIPHER_CHACHA20
	uint16_t chosen_group;  // 0x001d (X25519) or 0x0017 (secp256r1/P-256)
	int has_quic_tp;
	int has_early_data;
	size_t record_len;
} hw_tls13_tcp_ch_info;

// Zero-alloc inspector for a peeked initial TLS record. Returns:
//   1  complete ClientHello eligible for native pure-ASM standard_tcp TLS 1.3 (*out populated)
//   0  incomplete record (need more bytes from the socket)
//  -1  not eligible (TLS 1.2, non-TLS, unsupported cipher/group/sigalg, early_data, malformed)
int hw_tls13_tcp_inspect_ch(const uint8_t *buf, size_t len, const char *const *alpn, size_t alpn_count,
                            int allow_no_alpn, hw_tls13_tcp_ch_info *out);

typedef struct {
	int tx_enabled;
	int rx_enabled;
	int tx_errno; // 0 if enabled or disabled by config, otherwise setsockopt errno
	int rx_errno;
	unsigned int mode; // HW_TLS13_MODE_* bitmask
} hw_tls13_tcp_ktls_info;

typedef struct hw_tls13_tcp hw_tls13_tcp;

// Allocate a TLS 1.3 TCP session around an already-connected socket fd (not owned by hw_tls13_tcp;
// the caller closes fd). Returns NULL on invalid config or allocation failure.
hw_tls13_tcp *hw_tls13_tcp_new(int fd, const hw_tls13_tcp_config *cfg);
void hw_tls13_tcp_free(hw_tls13_tcp *s);

// Advance the TLS 1.3 handshake. Returns 0 when complete, HW_TLS13_TCP_AGAIN on non-blocking
// EAGAIN/EWOULDBLOCK, or -1 on fatal error / TLS alert / unexpected EOF.
int hw_tls13_tcp_handshake(hw_tls13_tcp *s);

// Flush any pending userspace wire bytes to fd. Returns 0 when empty, HW_TLS13_TCP_AGAIN on
// EAGAIN/EWOULDBLOCK, or -1 on error.
int hw_tls13_tcp_flush(hw_tls13_tcp *s);

// Read up to len decrypted application bytes. Returns >0 bytes read, 0 on clean EOF or
// close_notify alert, HW_TLS13_TCP_AGAIN if no plaintext is ready on a non-blocking fd, or -1 on
// fatal error.
ssize_t hw_tls13_tcp_read(hw_tls13_tcp *s, void *buf, size_t len);

// Write up to len plaintext application bytes, splitting into RFC 8446 records <= 16384 bytes in
// userspace mode or sending directly in kTLS TX mode. Returns >0 plaintext bytes accepted/sent,
// HW_TLS13_TCP_AGAIN when nothing could be accepted on a non-blocking fd, or -1 on fatal error.
ssize_t hw_tls13_tcp_write(hw_tls13_tcp *s, const void *buf, size_t len);

// Non-blocking zero-copy file send over Linux kTLS TX. Returns >0 bytes sent, 0 on EOF,
// HW_TLS13_TCP_AGAIN on EAGAIN/EWOULDBLOCK, or -1 (errno == EOPNOTSUPP when kTLS TX is off).
ssize_t hw_tls13_tcp_sendfile(hw_tls13_tcp *s, int file_fd, off_t *off, size_t len);

// Send a TLS 1.3 close_notify alert and flush pending wire bytes. Returns 0 on completion,
// HW_TLS13_TCP_AGAIN if flush needs another call, or -1 on error.
int hw_tls13_tcp_shutdown(hw_tls13_tcp *s);

// Probe whether the running kernel supports TCP_ULP "tls" on a loopback TCP socketpair.
// Returns 1 if supported, 0 otherwise (populating errno outputs when non-NULL).
int hw_tls13_tcp_probe_ktls(int *tx_errno_out, int *rx_errno_out);

int hw_tls13_tcp_get_ktls_info(const hw_tls13_tcp *s, hw_tls13_tcp_ktls_info *out);
int hw_tls13_tcp_ktls_tx_enabled(const hw_tls13_tcp *s);
int hw_tls13_tcp_ktls_rx_enabled(const hw_tls13_tcp *s);
int hw_tls13_tcp_want_write(const hw_tls13_tcp *s);
int hw_tls13_tcp_want_read(const hw_tls13_tcp *s);
int hw_tls13_tcp_has_pending_rx(const hw_tls13_tcp *s);
int hw_tls13_tcp_is_standard_tcp(const hw_tls13_tcp *s);
int hw_tls13_tcp_done(const hw_tls13_tcp *s);
uint8_t hw_tls13_tcp_alert(const hw_tls13_tcp *s);
uint16_t hw_tls13_tcp_cipher(const hw_tls13_tcp *s);
const char *hw_tls13_tcp_alpn(const hw_tls13_tcp *s);
const char *hw_tls13_tcp_server_name(const hw_tls13_tcp *s);
int hw_tls13_tcp_last_errno(const hw_tls13_tcp *s);
size_t hw_tls13_tcp_pending_rx(const hw_tls13_tcp *s);
size_t hw_tls13_tcp_pending_tx(const hw_tls13_tcp *s);

#endif
