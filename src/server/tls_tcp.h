/*
 * server/tls_tcp.h - non-blocking OpenSSL 3.5 TCP TLS 1.2/1.3 listener context (with dynamic
 * per-SNI certificate loading from Redis / hw_cert_cache) and client TLS helper for HTTPS upstreams.
 */
#ifndef HOLYWISP_SERVER_TLS_TCP_H
#define HOLYWISP_SERVER_TLS_TCP_H

#include "redis_cert.h"

#ifdef HW_HAVE_OPENSSL
#include <openssl/ssl.h>
#endif
#include <stddef.h>
#include <stdint.h>

#include <sys/types.h>

typedef struct hw_acme_client hw_acme_client;

typedef struct hw_tls_tcp_config {
	const char *cert_file;         // optional PEM cert chain for default SSL_CTX
	const char *key_file;          // optional PEM private key for default SSL_CTX
	const char *fallback_cn;       // CN for generated self-signed fallback (default "localhost")
	hw_cert_cache *cert_cache;     // optional non-owning SNI cert cache (P-256)
	hw_redis *redis;               // optional non-owning Redis client for raw auto-ssl PEM/JSON blobs
	hw_acme_client *acme;          // optional non-owning ACME client for missing/expiring SNIs
	const char *redis_key_pattern; // Redis key pattern (default "auto-ssl:%s:latest")
	size_t sni_cache_max;          // max cached per-SNI SSL_CTX entries (default 1024)
	uint32_t sni_cache_ttl_s;      // positive SNI SSL_CTX cache TTL in seconds (default 300)
	uint32_t sni_neg_ttl_s;        // negative SNI cache TTL in seconds (default 30)
	int min_proto_version;         // minimum TLS version (0 = TLS1_2_VERSION)
	const char *alpn_protos;       // optional comma-separated ALPN list (default "http/1.1")
	int client_verify;             // 1 to verify upstream peer cert + hostname, 0 to skip (default 0)
	int disable_native_tls13;      // 1 to force OpenSSL for all connections (0 = native ASM TLS 1.3 fast path)
} hw_tls_tcp_config;

typedef struct hw_tls_tcp_ctx hw_tls_tcp_ctx;
typedef struct hw_tls_tcp_conn hw_tls_tcp_conn;

// Fill `cfg` with defaults.
void hw_tls_tcp_config_defaults(hw_tls_tcp_config *cfg);

// Create a TCP TLS context. If `cfg` is NULL, defaults are used with a generated self-signed
// P-256 fallback certificate. Returns NULL on error.
hw_tls_tcp_ctx *hw_tls_tcp_ctx_new(const hw_tls_tcp_config *cfg);

// Free a TCP TLS context and all cached per-SNI SSL_CTX objects.
// Safe to call after all active connections have been freed (OpenSSL refcounts keep active
// SSL_CTX objects alive if any connection still holds a reference).
void hw_tls_tcp_ctx_free(hw_tls_tcp_ctx *ctx);

// Insert or replace a per-SNI certificate chain + private key (PEM) directly in the LRU cache.
// Returns 0 on success, -1 on invalid SNI or malformed PEM / mismatched key.
int hw_tls_tcp_ctx_add_sni_pem(hw_tls_tcp_ctx *ctx, const char *sni, const char *cert_pem, size_t cert_len,
                               const char *key_pem, size_t key_len);

// Load a per-SNI certificate fullchain + private key from PEM files and pin it in the cache
// (non-expiring). Returns 0 on success, -1 on invalid SNI, unreadable files, or mismatched key.
int hw_tls_tcp_ctx_add_sni_cert_file(hw_tls_tcp_ctx *ctx, const char *sni, const char *cert_path, const char *key_path);

// Invalidate a cached SNI entry (or all entries if `sni` is NULL or "*").
void hw_tls_tcp_ctx_invalidate_sni(hw_tls_tcp_ctx *ctx, const char *sni);

// Attach or detach a non-owning ACME client for non-blocking ClientHello issuance/renewal.
void hw_tls_tcp_ctx_set_acme(hw_tls_tcp_ctx *ctx, hw_acme_client *acme);

typedef void (*hw_tls_tcp_sni_seed_cb)(void *ud, const char *sni, hw_cached_cert *cert);

// Register an optional callback invoked with a parsed P-256 hw_cached_cert whenever a TCP TLS
// SNI lookup resolves a certificate (e.g. to warm the QUIC/H3 SNI cache on cold start).
void hw_tls_tcp_ctx_set_sni_seed_cb(hw_tls_tcp_ctx *ctx, hw_tls_tcp_sni_seed_cb cb, void *ud);

#ifdef HW_HAVE_OPENSSL
// Return the underlying default server SSL_CTX (non-owning).
SSL_CTX *hw_tls_tcp_ctx_default_ssl_ctx(hw_tls_tcp_ctx *ctx);
#endif

// ---- Non-blocking TLS connection API ---------------------------------------------------------
// Connections do NOT own `fd`: the caller closes `fd` after hw_tls_tcp_free().

// Create a server-side non-blocking TLS connection wrapping `fd`. Returns NULL on error.
hw_tls_tcp_conn *hw_tls_tcp_conn_new(hw_tls_tcp_ctx *ctx, int fd);

// Create a client-side non-blocking TLS connection wrapping `fd` for `proxy_pass https://...`.
// Sets SNI to `sni` when non-empty. `ctx` may be non-NULL (reuses shared client SSL_CTX) or NULL.
// Returns NULL on error.
hw_tls_tcp_conn *hw_tls_tcp_client_connect(hw_tls_tcp_ctx *ctx, int fd, const char *sni);

// Drive the TLS handshake (server or client).
// Returns:
//   1  handshake complete
//   0  needs more I/O (check hw_tls_tcp_want_write() for EPOLLOUT vs EPOLLIN)
//  -1  fatal TLS or socket error.
int hw_tls_tcp_handshake(hw_tls_tcp_conn *c);

// Non-blocking TLS read into buf[0..len).
// Returns:
//  >0  bytes read
//   0  clean TLS/socket EOF
//  -1  error (errno == EAGAIN when more I/O is needed; check hw_tls_tcp_want_write()).
ssize_t hw_tls_tcp_read(hw_tls_tcp_conn *c, void *buf, size_t len);

// Non-blocking TLS write from buf[0..len).
// Returns:
//  >0  bytes written
//  -1  error (errno == EAGAIN when more I/O is needed; check hw_tls_tcp_want_write()).
ssize_t hw_tls_tcp_write(hw_tls_tcp_conn *c, const void *buf, size_t len);

// Runtime probe for kernel TLS (kTLS) TX offload availability (SOL_TCP / TCP_ULP "tls"
// plus OpenSSL kTLS support). Cached after the first call; returns 1 when available, 0 otherwise.
int hw_tls_tcp_ktls_available(void);

// Number of currently open server TLS connections with kernel TLS TX offload active.
uint64_t hw_tls_tcp_ktls_tx_active(void);

// Returns 1 if kernel TLS (kTLS) TX offload is active on this connection, else 0.
int hw_tls_tcp_ktls_send(const hw_tls_tcp_conn *tc);

// Returns 1 if this connection uses the native pure-ASM TLS 1.3 engine, 0 if OpenSSL fallback.
int hw_tls_tcp_is_native(const hw_tls_tcp_conn *c);

// Global counters of completed native TLS 1.3 server handshakes and OpenSSL fallbacks.
uint64_t hw_tls_tcp_native_handshakes(void);
uint64_t hw_tls_tcp_openssl_fallbacks(void);

// Non-blocking zero-copy file send over kTLS via SSL_sendfile().
// Advances *off only by the bytes actually transferred (>0).
// Returns:
//  >0  bytes sent
//   0  EOF on file_fd
//  -1  error (errno == EAGAIN when more I/O is needed; errno == EOPNOTSUPP when kTLS TX is
//      unavailable so the caller can fall back to pread + hw_tls_tcp_write()).
ssize_t hw_tls_tcp_sendfile(hw_tls_tcp_conn *tc, int file_fd, off_t *off, size_t len);

// Returns 1 if the last TLS operation returned SSL_ERROR_WANT_WRITE, else 0.
int hw_tls_tcp_want_write(const hw_tls_tcp_conn *c);

// Returns 1 if the last TLS operation returned SSL_ERROR_WANT_READ, else 0.
int hw_tls_tcp_want_read(const hw_tls_tcp_conn *c);

// Separate steady-state read/write cross-direction interest flags and pending read buffer check.
int hw_tls_tcp_read_want_write(const hw_tls_tcp_conn *c);
int hw_tls_tcp_write_want_read(const hw_tls_tcp_conn *c);
int hw_tls_tcp_has_pending(const hw_tls_tcp_conn *c);

// Returns 1 if the handshake has completed, else 0.
int hw_tls_tcp_is_handshake_done(const hw_tls_tcp_conn *c);

// Return the peer's SNI hostname (server-side) or configured SNI (client-side), or NULL.
const char *hw_tls_tcp_sni(const hw_tls_tcp_conn *c);

// Send a non-blocking TLS close_notify. Returns 1 done, 0 want I/O, -1 error.
int hw_tls_tcp_shutdown(hw_tls_tcp_conn *c);

// Free the TLS connection state (does NOT close the underlying socket fd).
void hw_tls_tcp_free(hw_tls_tcp_conn *c);

#endif
