/*
 * server/tls_tcp.h implementation: non-blocking OpenSSL 3.5 TCP TLS 1.2/1.3 listener context
 * with thread-safe LRU per-SNI SSL_CTX cache backed by Redis / hw_cert_cache, plus client TLS.
 */
#include "tls_tcp.h"

#ifdef HW_HAVE_OPENSSL

#include "holywisp/cert.h"
#include "holywisp/ecc.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/smap.h"
#include "holywisp/sys.h"
#include "holywisp/tls13_tcp.h"

#include "acme_client.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#define TLS_TCP_TAG "tls-tcp"

typedef struct sni_ctx_entry {
	char sni[256];
	SSL_CTX *ssl_ctx;            // NULL for negative-cache entry
	hw_cached_cert *cached_cert; // optional parsed P-256 cert for QUIC/H3 SNI cache seeding
	uint64_t expires_at_ms;
	struct sni_ctx_entry *lru_prev;
	struct sni_ctx_entry *lru_next;
	struct sni_ctx_entry *hash_next;
} sni_ctx_entry;

struct hw_tls_tcp_ctx {
	SSL_CTX *default_ctx;
	SSL_CTX *client_ctx;
	hw_cached_cert *default_cached_cert; // P-256 cert/key for zero-OpenSSL native TLS 1.3 fast path
	hw_cert_cache *cert_cache;
	hw_redis *redis;
	hw_acme_client *acme;
	hw_tls_tcp_sni_seed_cb on_sni_seed;
	void *on_sni_seed_ud;
	char redis_key_pattern[128];
	size_t sni_cache_max;
	uint32_t sni_cache_ttl_s;
	uint32_t sni_neg_ttl_s;
	int min_proto_version;
	int client_verify;
	int disable_native_tls13;

	uint8_t alpn_wire[128];
	size_t alpn_wire_len;
	char alpn_storage[128];
	const char *alpn_list[16];
	size_t alpn_count;

	pthread_mutex_t mu;
	sni_ctx_entry **buckets;
	size_t bucket_count;
	sni_ctx_entry *lru_head;
	sni_ctx_entry *lru_tail;
	size_t count;
	_Atomic size_t atomic_count;
	_Atomic int acme_set;
};

struct hw_tls_tcp_conn {
	hw_tls_tcp_ctx *ctx;         // non-owning, kept alive while server conn is active
	hw_tls13_tcp *native;        // non-NULL when running on zero-OpenSSL pure-ASM TLS 1.3 engine
	hw_cached_cert *native_cert; // refcounted P-256 cert held for native handshake lifetime
	size_t native_wpend_pt;      // plaintext bytes queued in native tx_wire awaiting flush
	int native_shutdown_sent;
	SSL *ssl; // non-NULL for OpenSSL fallback and client connections
	int fd;
	int is_client;
	int handshake_done;
	int fatal_err;
	int want_read;
	int want_write;
	int read_want_write;
	int write_want_read;
	int ktls_tx_counted;
	char sni[256];
};

static _Atomic uint64_t g_ktls_tx_active = 0;
static _Atomic uint64_t g_native_handshakes = 0;
static _Atomic uint64_t g_openssl_fallbacks = 0;
static _Atomic int g_ktls_logged_state = 0;   // 0 = unlogged, 1 = unavailable, 2 = active
static _Atomic int g_native_logged_state = 0; // 0 = unlogged, 1 = logged
static _Atomic int g_ktls_rx_err_logged = 0;  // 0 = unlogged, 1 = logged real TLS_RX error
static _Atomic int g_ktls_available = -1;     // -1 = unprobed, 0 = unavailable, 1 = available

int hw_tls_tcp_ktls_available(void) {
	int cached = atomic_load_explicit(&g_ktls_available, memory_order_relaxed);
	if (cached >= 0) return cached;
	int avail = 0;
#if defined(SSL_OP_ENABLE_KTLS) && !defined(OPENSSL_NO_KTLS) && defined(TCP_ULP)
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd >= 0) {
		int rc = setsockopt(fd, IPPROTO_TCP, TCP_ULP, "tls", sizeof("tls"));
		// On Linux, tcp_set_ulp() looks up the "tls" ULP (returning ENOENT when tls.ko is
		// unloaded) before tls_init() checks TCP_ESTABLISHED (returning ENOTCONN on an
		// unconnected socket). Either 0 or ENOTCONN confirms kernel TLS is loaded.
		if (rc == 0 || errno == ENOTCONN) avail = 1;
		close(fd);
	}
#endif
	int expected = -1;
	if (atomic_compare_exchange_strong_explicit(&g_ktls_available, &expected, avail, memory_order_relaxed,
	                                            memory_order_relaxed)) {
		HW_INFO(TLS_TCP_TAG, "kTLS runtime probe: %s (%s)", avail ? "available" : "unavailable",
		        avail ? "SSL_sendfile enabled when negotiated" : "userspace OpenSSL fallback");
	}
	return avail;
}

uint64_t hw_tls_tcp_ktls_tx_active(void) {
	return atomic_load_explicit(&g_ktls_tx_active, memory_order_relaxed);
}

uint64_t hw_tls_tcp_native_handshakes(void) {
	return atomic_load_explicit(&g_native_handshakes, memory_order_relaxed);
}

uint64_t hw_tls_tcp_openssl_fallbacks(void) {
	return atomic_load_explicit(&g_openssl_fallbacks, memory_order_relaxed);
}

// ---- Helpers ---------------------------------------------------------------------------------

static uint64_t sni_hash(const char *s) {
	return hw_hash_bytes(s, strlen(s));
}

static size_t next_pow2(size_t n) {
	size_t p = 16;
	while (p < n && p < (1u << 20)) p <<= 1;
	return p;
}

// Strict RFC 1035/6066 DNS hostname normalization to prevent Redis keyspace injection.
static int normalize_sni(const char *in, char out[256]) {
	if (!in || !*in) return -1;
	size_t n = strlen(in);
	while (n > 0 && in[n - 1] == '.') n--;
	if (n == 0 || n >= 254) return -1;
	size_t label_len = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)in[i];
		if (ch == '.') {
			if (label_len == 0 || out[i - 1] == '-') return -1;
			out[i] = '.';
			label_len = 0;
		} else if (isalnum(ch) || ch == '-') {
			if (label_len == 0 && ch == '-') return -1;
			if (++label_len > 63) return -1;
			out[i] = (char)tolower(ch);
		} else {
			return -1;
		}
	}
	if (label_len == 0 || out[n - 1] == '-') return -1;
	out[n] = '\0';
	return 0;
}

static int format_redis_key(const char *pattern, const char *sni, char *out, size_t cap) {
	const char *pct = strstr(pattern, "%s");
	int n;
	if (pct) {
		size_t pre = (size_t)(pct - pattern);
		n = snprintf(out, cap, "%.*s%s%s", (int)pre, pattern, sni, pct + 2);
	} else {
		n = snprintf(out, cap, "%s%s", pattern, sni);
	}
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

// Encode a comma-separated ALPN protocol list (e.g. "h2,http/1.1") into TLS wire format.
static size_t encode_alpn_wire(const char *csv, uint8_t *out, size_t cap) {
	if (!csv || !*csv) return 0;
	size_t pos = 0;
	const char *p = csv;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;
		size_t plen = (size_t)(p - start);
		if (plen == 0 || plen > 255) continue;
		if (pos + 1 + plen > cap) break;
		out[pos++] = (uint8_t)plen;
		memcpy(out + pos, start, plen);
		pos += plen;
	}
	return pos;
}

static size_t parse_alpn_list(const char *csv, char storage[128], const char *out[16]) {
	if (!csv || !*csv) return 0;
	size_t count = 0;
	size_t off = 0;
	const char *p = csv;
	while (*p && count < 16) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;
		size_t plen = (size_t)(p - start);
		if (plen == 0 || plen > 255) continue;
		if (off + plen + 1 > 128) break;
		memcpy(storage + off, start, plen);
		storage[off + plen] = '\0';
		out[count++] = storage + off;
		off += plen + 1;
	}
	return count;
}

static char *read_pem_file_all(const char *path, size_t *out_len) {
	if (!path || !*path) return NULL;
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	size_t cap = 4096;
	size_t len = 0;
	char *buf = malloc(cap + 1);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	for (;;) {
		if (len == cap) {
			if (cap >= (1u << 20)) {
				free(buf);
				fclose(f);
				return NULL;
			}
			cap *= 2;
			char *nb = realloc(buf, cap + 1);
			if (!nb) {
				free(buf);
				fclose(f);
				return NULL;
			}
			buf = nb;
		}
		size_t nr = fread(buf + len, 1, cap - len, f);
		len += nr;
		if (nr == 0) break;
	}
	int err = ferror(f);
	fclose(f);
	if (err || len == 0) {
		free(buf);
		return NULL;
	}
	buf[len] = '\0';
	*out_len = len;
	return buf;
}

// Parse a P-256 cert chain + matching private key from PEM into a refcounted hw_cached_cert
// (zero OpenSSL). Returns NULL if not P-256, malformed, or key mismatches leaf cert.
static hw_cached_cert *parse_p256_cached_cert_pem(const char *cert_pem, size_t cert_len, const char *key_pem,
                                                  size_t key_len) {
	if (!cert_pem || !cert_len || !key_pem || !key_len) return NULL;
	hw_cached_cert *cc = calloc(1, sizeof *cc);
	if (!cc) return NULL;
	atomic_init(&cc->refs, 1);

	if (hw_cert_load_chain(cert_pem, cert_len, cc->chain, HW_CERT_CHAIN_MAX, &cc->chain_len) != 0 ||
	    cc->chain_len == 0) {
		hw_cached_cert_unref(cc);
		return NULL;
	}
	if (hw_cert_load_p256_key(key_pem, key_len, cc->priv_key) != 0) {
		hw_cached_cert_unref(cc);
		return NULL;
	}
	uint8_t cert_pub[HW_P256_PUB_LEN];
	uint8_t key_pub[HW_P256_PUB_LEN];
	if (hw_cert_p256_pubkey(cc->chain[0].der, cc->chain[0].len, cert_pub) != 0 ||
	    hw_p256_public(cc->priv_key, key_pub) != 0 || memcmp(cert_pub, key_pub, HW_P256_PUB_LEN) != 0) {
		hw_cached_cert_unref(cc);
		return NULL;
	}
	(void)hw_cert_not_after(cc->chain[0].der, cc->chain[0].len, &cc->not_after);
	return cc;
}

static int alpn_select_cb(SSL *ssl, const unsigned char **out, unsigned char *outlen, const unsigned char *in,
                          unsigned int inlen, void *arg) {
	(void)ssl;
	hw_tls_tcp_ctx *ctx = (hw_tls_tcp_ctx *)arg;
	if (!ctx || ctx->alpn_wire_len == 0) return SSL_TLSEXT_ERR_NOACK;
	unsigned char *selected = NULL;
	unsigned char selected_len = 0;
	int rc = SSL_select_next_proto(&selected, &selected_len, ctx->alpn_wire, (unsigned int)ctx->alpn_wire_len, in,
	                               inlen);
	if (rc != OPENSSL_NPN_NEGOTIATED) return SSL_TLSEXT_ERR_NOACK;
	*out = selected;
	*outlen = selected_len;
	return SSL_TLSEXT_ERR_OK;
}

// ---- Minimal JSON string extractor for auto-ssl:<domain>:latest ------------------------------

static int hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

// Extract a top-level string field `key` from a JSON object, unescaping standard JSON escapes.
// Returns a malloc'd NUL-terminated string (length in *out_len) or NULL if not found.
static char *json_extract_string(const char *json, size_t len, const char *key, size_t *out_len) {
	size_t key_len = strlen(key);
	size_t i = 0;
	while (i < len) {
		if (json[i] != '"') {
			i++;
			continue;
		}
		size_t kstart = i + 1;
		size_t k = kstart;
		while (k < len && json[k] != '"') {
			if (json[k] == '\\' && k + 1 < len) {
				k += 2;
			} else {
				k++;
			}
		}
		if (k >= len) return NULL;
		size_t klen = k - kstart;
		i = k + 1;
		while (i < len && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) i++;
		if (i >= len || json[i] != ':') continue;
		i++;
		while (i < len && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) i++;
		if (i >= len) return NULL;

		if (klen == key_len && memcmp(json + kstart, key, key_len) == 0) {
			if (json[i] != '"') return NULL;
			i++;
			size_t cap = 256;
			char *buf = malloc(cap);
			if (!buf) return NULL;
			size_t n = 0;
			while (i < len && json[i] != '"') {
				if (n + 4 >= cap) {
					if (cap > (1u << 20)) {
						free(buf);
						return NULL;
					}
					cap *= 2;
					char *nb = realloc(buf, cap);
					if (!nb) {
						free(buf);
						return NULL;
					}
					buf = nb;
				}
				if (json[i] == '\\') {
					i++;
					if (i >= len) {
						free(buf);
						return NULL;
					}
					char esc = json[i++];
					switch (esc) {
					case '"':
						buf[n++] = '"';
						break;
					case '\\':
						buf[n++] = '\\';
						break;
					case '/':
						buf[n++] = '/';
						break;
					case 'b':
						buf[n++] = '\b';
						break;
					case 'f':
						buf[n++] = '\f';
						break;
					case 'n':
						buf[n++] = '\n';
						break;
					case 'r':
						buf[n++] = '\r';
						break;
					case 't':
						buf[n++] = '\t';
						break;
					case 'u': {
						if (i + 4 > len) {
							free(buf);
							return NULL;
						}
						int h0 = hex_val(json[i]);
						int h1 = hex_val(json[i + 1]);
						int h2 = hex_val(json[i + 2]);
						int h3 = hex_val(json[i + 3]);
						if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) {
							free(buf);
							return NULL;
						}
						unsigned cp = (unsigned)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
						i += 4;
						if (cp < 0x80) {
							buf[n++] = (char)cp;
						} else {
							buf[n++] = '?';
						}
						break;
					}
					default:
						free(buf);
						return NULL;
					}
				} else {
					buf[n++] = json[i++];
				}
			}
			if (i >= len || json[i] != '"') {
				free(buf);
				return NULL;
			}
			buf[n] = '\0';
			*out_len = n;
			return buf;
		}

		// Skip non-matching string value cleanly so keys inside strings do not confuse the scan.
		if (json[i] == '"') {
			i++;
			while (i < len && json[i] != '"') {
				if (json[i] == '\\' && i + 1 < len) {
					i += 2;
				} else {
					i++;
				}
			}
			if (i < len) i++;
		}
	}
	return NULL;
}

// ---- SSL_CTX construction helpers ------------------------------------------------------------

static int configure_server_ssl_ctx(hw_tls_tcp_ctx *ctx, SSL_CTX *sctx) {
	int min_ver = ctx->min_proto_version ? ctx->min_proto_version : TLS1_2_VERSION;
	if (!SSL_CTX_set_min_proto_version(sctx, min_ver)) return -1;
	if (!SSL_CTX_set_cipher_list(
	        sctx, "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-RSA-AES128-GCM-SHA256:ECDHE-ECDSA-AES256-GCM-SHA384:"
	              "ECDHE-RSA-AES256-GCM-SHA384:ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-CHACHA20-POLY1305")) {
		return -1;
	}
	if (!SSL_CTX_set_ciphersuites(sctx, "TLS_AES_128_GCM_SHA256:TLS_CHACHA20_POLY1305_SHA256:TLS_AES_256_GCM_SHA384")) {
		return -1;
	}
	uint64_t opts = SSL_OP_NO_COMPRESSION | SSL_OP_CIPHER_SERVER_PREFERENCE | SSL_OP_NO_RENEGOTIATION;
#ifdef SSL_OP_ENABLE_KTLS
	if (hw_tls_tcp_ktls_available()) opts |= SSL_OP_ENABLE_KTLS;
#endif
	SSL_CTX_set_options(sctx, opts);
	SSL_CTX_set_mode(sctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
	SSL_CTX_set_read_ahead(sctx, 1);
	SSL_CTX_set_session_cache_mode(sctx, SSL_SESS_CACHE_SERVER | SSL_SESS_CACHE_NO_INTERNAL);
	(void)SSL_CTX_set_num_tickets(sctx, 1);
	if (ctx->alpn_wire_len > 0) {
		SSL_CTX_set_alpn_select_cb(sctx, alpn_select_cb, ctx);
	}
	return 0;
}

static hw_cached_cert *generate_selfsigned_p256_cached(const char *cn) {
	if (!cn || !*cn) cn = "localhost";
	hw_cached_cert *cc = calloc(1, sizeof *cc);
	if (!cc) return NULL;
	atomic_init(&cc->refs, 1);

	uint8_t pub[HW_P256_PUB_LEN];
	if (hw_p256_keygen(cc->priv_key, pub) != 0) {
		hw_cached_cert_unref(cc);
		return NULL;
	}
	int64_t now = (int64_t)time(NULL);
	if (hw_cert_selfsigned(cc->priv_key, pub, cn, now - 3600, now + 365LL * 24LL * 3600LL, &cc->chain[0]) != 0) {
		hw_cached_cert_unref(cc);
		return NULL;
	}
	cc->chain_len = 1;
	cc->not_after = now + 365LL * 24LL * 3600LL;
	return cc;
}

static int install_selfsigned_fallback(SSL_CTX *sctx, const char *cn) {
	if (!cn || !*cn) cn = "localhost";
	EVP_PKEY *pkey = EVP_EC_gen("P-256");
	if (!pkey) pkey = EVP_RSA_gen(2048);
	if (!pkey) return -1;

	X509 *x = X509_new();
	if (!x) {
		EVP_PKEY_free(pkey);
		return -1;
	}

	int ok = 0;
	if (X509_set_version(x, 2) && ASN1_INTEGER_set(X509_get_serialNumber(x), 1) &&
	    X509_gmtime_adj(X509_getm_notBefore(x), -3600) && X509_gmtime_adj(X509_getm_notAfter(x), 365L * 24L * 3600L) &&
	    X509_set_pubkey(x, pkey)) {
		X509_NAME *name = X509_NAME_new();
		if (name && X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char *)cn, -1, -1, 0) &&
		    X509_set_subject_name(x, name) && X509_set_issuer_name(x, name) && X509_sign(x, pkey, EVP_sha256()) > 0 &&
		    SSL_CTX_use_certificate(sctx, x) == 1 && SSL_CTX_use_PrivateKey(sctx, pkey) == 1 &&
		    SSL_CTX_check_private_key(sctx) == 1) {
			ok = 1;
		}
		X509_NAME_free(name);
	}

	X509_free(x);
	EVP_PKEY_free(pkey);
	ERR_clear_error();
	return ok ? 0 : -1;
}

static SSL_CTX *build_ssl_ctx_from_pem(hw_tls_tcp_ctx *ctx, const char *cert_pem, size_t cert_len, const char *key_pem,
                                       size_t key_len) {
	if (!cert_pem || cert_len == 0 || cert_len > (size_t)INT_MAX) return NULL;
	if (!key_pem || key_len == 0 || key_len > (size_t)INT_MAX) return NULL;

	SSL_CTX *sctx = SSL_CTX_new(TLS_server_method());
	if (!sctx) return NULL;
	if (configure_server_ssl_ctx(ctx, sctx) != 0) {
		SSL_CTX_free(sctx);
		return NULL;
	}

	BIO *cbio = BIO_new_mem_buf(cert_pem, (int)cert_len);
	BIO *kbio = BIO_new_mem_buf(key_pem, (int)key_len);
	if (!cbio || !kbio) {
		BIO_free(cbio);
		BIO_free(kbio);
		SSL_CTX_free(sctx);
		return NULL;
	}

	X509 *leaf = PEM_read_bio_X509(cbio, NULL, NULL, NULL);
	if (!leaf || SSL_CTX_use_certificate(sctx, leaf) != 1) {
		X509_free(leaf);
		BIO_free(cbio);
		BIO_free(kbio);
		SSL_CTX_free(sctx);
		ERR_clear_error();
		return NULL;
	}
	X509_free(leaf);

	// Load any intermediate CA certs in the chain.
	for (;;) {
		X509 *extra = PEM_read_bio_X509(cbio, NULL, NULL, NULL);
		if (!extra) break;
		if (SSL_CTX_add_extra_chain_cert(sctx, extra) != 1) {
			X509_free(extra);
			BIO_free(cbio);
			BIO_free(kbio);
			SSL_CTX_free(sctx);
			ERR_clear_error();
			return NULL;
		}
	}
	ERR_clear_error();

	EVP_PKEY *pkey = PEM_read_bio_PrivateKey(kbio, NULL, NULL, NULL);
	BIO_free(cbio);
	BIO_free(kbio);
	if (!pkey || SSL_CTX_use_PrivateKey(sctx, pkey) != 1 || SSL_CTX_check_private_key(sctx) != 1) {
		EVP_PKEY_free(pkey);
		SSL_CTX_free(sctx);
		ERR_clear_error();
		return NULL;
	}
	EVP_PKEY_free(pkey);
	ERR_clear_error();
	return sctx;
}

static SSL_CTX *build_ssl_ctx_from_blob(hw_tls_tcp_ctx *ctx, const char *blob, size_t len) {
	if (!blob || len == 0) return NULL;
	size_t off = 0;
	while (off < len && (blob[off] == ' ' || blob[off] == '\t' || blob[off] == '\r' || blob[off] == '\n')) off++;
	if (off < len && blob[off] == '{') {
		static const char *const cert_keys[] = {"fullchain_pem", "cert_pem", "cert", "certificate"};
		static const char *const key_keys[] = {"privkey_pem", "key_pem", "key", "private_key"};
		char *cert_pem = NULL;
		size_t cert_len = 0;
		char *key_pem = NULL;
		size_t key_len = 0;

		for (size_t i = 0; i < HW_ARRAY_LEN(cert_keys) && !cert_pem; i++) {
			cert_pem = json_extract_string(blob + off, len - off, cert_keys[i], &cert_len);
		}
		for (size_t i = 0; i < HW_ARRAY_LEN(key_keys) && !key_pem; i++) {
			key_pem = json_extract_string(blob + off, len - off, key_keys[i], &key_len);
		}

		SSL_CTX *sctx = NULL;
		if (cert_pem && key_pem) sctx = build_ssl_ctx_from_pem(ctx, cert_pem, cert_len, key_pem, key_len);
		free(cert_pem);
		free(key_pem);
		return sctx;
	}
	return build_ssl_ctx_from_pem(ctx, blob, len, blob, len);
}

static SSL_CTX *build_ssl_ctx_from_cached_cert(hw_tls_tcp_ctx *ctx, const hw_cached_cert *cc) {
	if (!cc || cc->chain_len == 0) return NULL;

	SSL_CTX *sctx = SSL_CTX_new(TLS_server_method());
	if (!sctx) return NULL;
	if (configure_server_ssl_ctx(ctx, sctx) != 0) {
		SSL_CTX_free(sctx);
		return NULL;
	}

	const unsigned char *p = cc->chain[0].der;
	X509 *leaf = d2i_X509(NULL, &p, (long)cc->chain[0].len);
	if (!leaf || SSL_CTX_use_certificate(sctx, leaf) != 1) {
		X509_free(leaf);
		SSL_CTX_free(sctx);
		ERR_clear_error();
		return NULL;
	}
	X509_free(leaf);

	for (size_t i = 1; i < cc->chain_len; i++) {
		const unsigned char *ep = cc->chain[i].der;
		X509 *extra = d2i_X509(NULL, &ep, (long)cc->chain[i].len);
		if (!extra || SSL_CTX_add_extra_chain_cert(sctx, extra) != 1) {
			X509_free(extra);
			SSL_CTX_free(sctx);
			ERR_clear_error();
			return NULL;
		}
	}

	uint8_t pub[HW_P256_PUB_LEN];
	if (hw_p256_public(cc->priv_key, pub) != 0) {
		SSL_CTX_free(sctx);
		return NULL;
	}

	BIGNUM *bn_priv = BN_bin2bn(cc->priv_key, HW_P256_PRIV_LEN, NULL);
	OSSL_PARAM_BLD *bld = OSSL_PARAM_BLD_new();
	OSSL_PARAM *params = NULL;
	EVP_PKEY_CTX *pctx = NULL;
	EVP_PKEY *pkey = NULL;

	if (bn_priv && bld && OSSL_PARAM_BLD_push_utf8_string(bld, OSSL_PKEY_PARAM_GROUP_NAME, "prime256v1", 0) &&
	    OSSL_PARAM_BLD_push_BN(bld, OSSL_PKEY_PARAM_PRIV_KEY, bn_priv) &&
	    OSSL_PARAM_BLD_push_octet_string(bld, OSSL_PKEY_PARAM_PUB_KEY, pub, sizeof(pub))) {
		params = OSSL_PARAM_BLD_to_param(bld);
		pctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
		if (params && pctx && EVP_PKEY_fromdata_init(pctx) > 0) {
			(void)EVP_PKEY_fromdata(pctx, &pkey, EVP_PKEY_KEYPAIR, params);
		}
	}

	EVP_PKEY_CTX_free(pctx);
	OSSL_PARAM_free(params);
	OSSL_PARAM_BLD_free(bld);
	BN_clear_free(bn_priv);

	if (!pkey || SSL_CTX_use_PrivateKey(sctx, pkey) != 1 || SSL_CTX_check_private_key(sctx) != 1) {
		EVP_PKEY_free(pkey);
		SSL_CTX_free(sctx);
		ERR_clear_error();
		return NULL;
	}
	EVP_PKEY_free(pkey);
	ERR_clear_error();
	return sctx;
}

// ---- Thread-safe LRU per-SNI SSL_CTX cache ---------------------------------------------------

static void sni_lru_unlink(hw_tls_tcp_ctx *ctx, sni_ctx_entry *e) {
	if (e == ctx->lru_head) {
		ctx->lru_head = e->lru_next;
	} else if (e->lru_prev) {
		e->lru_prev->lru_next = e->lru_next;
	}
	if (e == ctx->lru_tail) {
		ctx->lru_tail = e->lru_prev;
	} else if (e->lru_next) {
		e->lru_next->lru_prev = e->lru_prev;
	}
	e->lru_prev = NULL;
	e->lru_next = NULL;
}

static void sni_lru_push_front(hw_tls_tcp_ctx *ctx, sni_ctx_entry *e) {
	e->lru_prev = NULL;
	e->lru_next = ctx->lru_head;
	if (ctx->lru_head) {
		ctx->lru_head->lru_prev = e;
	} else {
		ctx->lru_tail = e;
	}
	ctx->lru_head = e;
}

static void sni_entry_remove_locked(hw_tls_tcp_ctx *ctx, sni_ctx_entry *e) {
	sni_lru_unlink(ctx, e);
	size_t idx = (size_t)(sni_hash(e->sni) & (ctx->bucket_count - 1));
	sni_ctx_entry **pp = &ctx->buckets[idx];
	while (*pp) {
		if (*pp == e) {
			*pp = e->hash_next;
			break;
		}
		pp = &(*pp)->hash_next;
	}
	if (e->ssl_ctx) SSL_CTX_free(e->ssl_ctx);
	hw_cached_cert_unref(e->cached_cert);
	free(e);
	ctx->count--;
	atomic_store_explicit(&ctx->atomic_count, ctx->count, memory_order_relaxed);
}

static sni_ctx_entry *sni_entry_find_locked(hw_tls_tcp_ctx *ctx, const char *sni) {
	size_t idx = (size_t)(sni_hash(sni) & (ctx->bucket_count - 1));
	for (sni_ctx_entry *e = ctx->buckets[idx]; e; e = e->hash_next) {
		if (strcmp(e->sni, sni) == 0) return e;
	}
	return NULL;
}

static void sni_cache_put_locked(hw_tls_tcp_ctx *ctx, const char *norm_sni, SSL_CTX *sctx, hw_cached_cert *cc,
                                 uint64_t expires_at_ms) {
	sni_ctx_entry *existing = sni_entry_find_locked(ctx, norm_sni);
	if (existing) sni_entry_remove_locked(ctx, existing);

	while (ctx->count >= ctx->sni_cache_max && ctx->lru_tail) {
		// Prefer evicting non-pinned dynamic entries (expires_at_ms != 0) so static per-vhost
		// SNI certs (expires_at_ms == 0) are never pushed out by dynamic SNI/BYOD churn.
		sni_ctx_entry *victim = ctx->lru_tail;
		for (sni_ctx_entry *cur = ctx->lru_tail; cur; cur = cur->lru_prev) {
			if (cur->expires_at_ms != 0) {
				victim = cur;
				break;
			}
		}
		sni_entry_remove_locked(ctx, victim);
	}

	sni_ctx_entry *ne = calloc(1, sizeof(*ne));
	if (!ne) {
		if (sctx) SSL_CTX_free(sctx);
		return;
	}
	snprintf(ne->sni, sizeof(ne->sni), "%s", norm_sni);
	ne->ssl_ctx = sctx; // cache takes ownership of sctx's ref
	if (cc) {
		hw_cached_cert_ref(cc);
		ne->cached_cert = cc;
	}
	ne->expires_at_ms = expires_at_ms;
	size_t idx = (size_t)(sni_hash(ne->sni) & (ctx->bucket_count - 1));
	ne->hash_next = ctx->buckets[idx];
	ctx->buckets[idx] = ne;
	sni_lru_push_front(ctx, ne);
	ctx->count++;
	atomic_store_explicit(&ctx->atomic_count, ctx->count, memory_order_relaxed);
}

// Fetch a per-SNI cached_cert and/or SSL_CTX (caller unrefs *out_cc and SSL_CTX_frees *out_sctx).
// Returns 1 if an entry was found (positive hit), 0 if missing / negative cache hit.
static int sni_lookup_cert_and_ctx(hw_tls_tcp_ctx *ctx, const char *raw_sni, hw_cached_cert **out_cc,
                                   SSL_CTX **out_sctx) {
	if (out_cc) *out_cc = NULL;
	if (out_sctx) *out_sctx = NULL;
	if (!ctx->redis && !ctx->cert_cache && atomic_load_explicit(&ctx->acme_set, memory_order_relaxed) == 0 &&
	    atomic_load_explicit(&ctx->atomic_count, memory_order_relaxed) == 0) {
		return 0;
	}
	char norm[256];
	if (normalize_sni(raw_sni, norm) != 0) return 0;

	uint64_t now = hw_now_ms();
	pthread_mutex_lock(&ctx->mu);
	hw_acme_client *acme = ctx->acme;
	hw_tls_tcp_sni_seed_cb seed_cb = ctx->on_sni_seed;
	void *seed_ud = ctx->on_sni_seed_ud;
	sni_ctx_entry *e = sni_entry_find_locked(ctx, norm);
	if (!e) {
		const char *dot = strchr(norm, '.');
		if (dot && dot != norm && strchr(dot + 1, '.') != NULL) {
			char wild[260];
			int wn = snprintf(wild, sizeof(wild), "*%s", dot);
			if (wn > 0 && (size_t)wn < sizeof(wild)) {
				e = sni_entry_find_locked(ctx, wild);
			}
		}
	}
	if (e) {
		if (e->expires_at_ms == 0 || now < e->expires_at_ms) {
			sni_lru_unlink(ctx, e);
			sni_lru_push_front(ctx, e);
			SSL_CTX *hit = e->ssl_ctx;
			if (hit && out_sctx) SSL_CTX_up_ref(hit);
			hw_cached_cert *hit_cc = e->cached_cert;
			if (hit_cc && (out_cc || seed_cb)) hw_cached_cert_ref(hit_cc);
			pthread_mutex_unlock(&ctx->mu);
			if (seed_cb && hit_cc) seed_cb(seed_ud, norm, hit_cc);
			if (out_cc) {
				*out_cc = hit_cc;
			} else if (hit_cc) {
				hw_cached_cert_unref(hit_cc);
			}
			if (out_sctx) *out_sctx = hit;
			return (hit || hit_cc) ? 1 : 0;
		}
		sni_entry_remove_locked(ctx, e);
	}
	pthread_mutex_unlock(&ctx->mu);

	// Cache miss: query Redis / hw_cert_cache outside the mutex.
	if (!ctx->redis && !ctx->cert_cache) {
		if (acme) (void)hw_acme_client_enqueue(acme, norm);
		return 0;
	}

	SSL_CTX *fetched = NULL;
	hw_cached_cert *parsed_cc = NULL;
	int transient_err = 0;

	if (ctx->redis) {
		char key[384];
		if (format_redis_key(ctx->redis_key_pattern, norm, key, sizeof(key)) == 0) {
			char *blob = NULL;
			size_t blen = 0;
			int rc = hw_redis_get(ctx->redis, key, &blob, &blen);
			if (rc == 1 && blob) {
				fetched = build_ssl_ctx_from_blob(ctx, blob, blen);
				if (fetched) parsed_cc = hw_cert_parse_blob(blob, blen);
				free(blob);
			} else if (rc < 0) {
				transient_err = 1;
			}
		}
	}

	if (!fetched && ctx->cert_cache) {
		hw_cached_cert *cc = NULL;
		int rc = hw_cert_cache_get(ctx->cert_cache, norm, &cc);
		if (rc == 1 && cc) {
			fetched = build_ssl_ctx_from_cached_cert(ctx, cc);
			if (fetched) {
				parsed_cc = cc;
			} else {
				hw_cached_cert_unref(cc);
			}
		} else if (rc < 0) {
			transient_err = 1;
		}
	}

	if (!fetched && transient_err) {
		hw_cached_cert_unref(parsed_cc);
		return 0;
	}

	// Single-label wildcard fallback (e.g. foo.int.eli.gift -> *.int.eli.gift) so new subdomains
	// get instant trusted TLS without burning per-subdomain ACME rate limits.
	int used_wildcard = 0;
	if (!fetched && ctx->redis) {
		const char *dot = strchr(norm, '.');
		if (dot && dot[1] && strchr(dot + 1, '.')) {
			char wild[256];
			char wkey[384];
			int wn = snprintf(wild, sizeof(wild), "*.%s", dot + 1);
			if (wn > 0 && (size_t)wn < sizeof(wild) &&
			    format_redis_key(ctx->redis_key_pattern, wild, wkey, sizeof(wkey)) == 0) {
				char *blob = NULL;
				size_t blen = 0;
				int rc = hw_redis_get(ctx->redis, wkey, &blob, &blen);
				if (rc == 1 && blob) {
					fetched = build_ssl_ctx_from_blob(ctx, blob, blen);
					if (fetched) {
						used_wildcard = 1;
						parsed_cc = hw_cert_parse_blob(blob, blen);
					}
					free(blob);
				}
			}
		}
	}

	if (acme && !used_wildcard) {
		if (!fetched) {
			(void)hw_acme_client_enqueue(acme, norm);
		} else {
			const X509 *leaf = SSL_CTX_get0_certificate(fetched);
			const ASN1_TIME *na = leaf ? X509_get0_notAfter(leaf) : NULL;
			int days = 0, secs = 0;
			if (na && ASN1_TIME_diff(&days, &secs, NULL, na) == 1) {
				int64_t rem = (int64_t)days * 86400LL + (int64_t)secs;
				if (rem <= HW_ACME_RENEW_WINDOW_S) (void)hw_acme_client_enqueue(acme, norm);
			}
		}
	}

	now = hw_now_ms();
	uint64_t ttl_ms = (uint64_t)(fetched ? ctx->sni_cache_ttl_s : ctx->sni_neg_ttl_s) * 1000ULL;

	if (fetched && out_sctx) SSL_CTX_up_ref(fetched);
	if (parsed_cc && out_cc) hw_cached_cert_ref(parsed_cc);

	pthread_mutex_lock(&ctx->mu);
	sni_cache_put_locked(ctx, norm, fetched, parsed_cc, now + ttl_ms);
	pthread_mutex_unlock(&ctx->mu);

	if (seed_cb && parsed_cc) seed_cb(seed_ud, norm, parsed_cc);
	if (out_cc) *out_cc = parsed_cc;
	else hw_cached_cert_unref(parsed_cc);
	if (out_sctx) *out_sctx = fetched;
	return (fetched || parsed_cc) ? 1 : 0;
}

static SSL_CTX *sni_lookup_ctx(hw_tls_tcp_ctx *ctx, const char *raw_sni) {
	SSL_CTX *sctx = NULL;
	(void)sni_lookup_cert_and_ctx(ctx, raw_sni, NULL, &sctx);
	return sctx;
}

// NOLINTNEXTLINE(readability-non-const-parameter) -- OpenSSL servername callback requires int *
static int sni_servername_cb(SSL *ssl, int *al, void *arg) {
	(void)al;
	hw_tls_tcp_ctx *ctx = (hw_tls_tcp_ctx *)arg;
	if (!ctx) return SSL_TLSEXT_ERR_OK;
	const char *sni = SSL_get_servername(ssl, TLSEXT_NAMETYPE_host_name);
	if (!sni || !*sni) return SSL_TLSEXT_ERR_OK;

	SSL_CTX *sctx = sni_lookup_ctx(ctx, sni);
	if (sctx) {
		SSL_set_SSL_CTX(ssl, sctx);
		SSL_CTX_free(sctx);
	}
	return SSL_TLSEXT_ERR_OK;
}

// ---- Public context API ----------------------------------------------------------------------

void hw_tls_tcp_config_defaults(hw_tls_tcp_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	cfg->fallback_cn = "localhost";
	cfg->redis_key_pattern = "auto-ssl:%s:latest";
	cfg->sni_cache_max = 2048;
	cfg->sni_cache_ttl_s = 1800;
	cfg->sni_neg_ttl_s = 10;
	cfg->min_proto_version = TLS1_2_VERSION;
	cfg->alpn_protos = "http/1.1";
	cfg->client_verify = 1;
}

hw_tls_tcp_ctx *hw_tls_tcp_ctx_new(const hw_tls_tcp_config *cfg_in) {
	hw_tls_tcp_config cfg;
	if (cfg_in) {
		cfg = *cfg_in;
	} else {
		hw_tls_tcp_config_defaults(&cfg);
	}

	hw_tls_tcp_ctx *ctx = calloc(1, sizeof(*ctx));
	if (!ctx) return NULL;

	ctx->cert_cache = cfg.cert_cache;
	ctx->redis = cfg.redis;
	ctx->acme = cfg.acme;
	atomic_store_explicit(&ctx->acme_set, cfg.acme != NULL ? 1 : 0, memory_order_relaxed);
	const char *pat = (cfg.redis_key_pattern && cfg.redis_key_pattern[0]) ? cfg.redis_key_pattern
	                                                                      : "auto-ssl:%s:latest";
	snprintf(ctx->redis_key_pattern, sizeof(ctx->redis_key_pattern), "%s", pat);
	ctx->sni_cache_max = cfg.sni_cache_max ? cfg.sni_cache_max : 1024;
	ctx->sni_cache_ttl_s = cfg.sni_cache_ttl_s ? cfg.sni_cache_ttl_s : 300;
	ctx->sni_neg_ttl_s = cfg.sni_neg_ttl_s ? cfg.sni_neg_ttl_s : 30;
	ctx->min_proto_version = cfg.min_proto_version ? cfg.min_proto_version : TLS1_2_VERSION;
	ctx->client_verify = cfg.client_verify;
	ctx->disable_native_tls13 = cfg.disable_native_tls13 ? 1 : 0;

	const char *alpn = cfg.alpn_protos ? cfg.alpn_protos : "http/1.1";
	ctx->alpn_wire_len = encode_alpn_wire(alpn, ctx->alpn_wire, sizeof(ctx->alpn_wire));
	ctx->alpn_count = parse_alpn_list(alpn, ctx->alpn_storage, ctx->alpn_list);

	ctx->bucket_count = next_pow2(ctx->sni_cache_max * 2);
	ctx->buckets = calloc(ctx->bucket_count, sizeof(*ctx->buckets));
	if (!ctx->buckets) {
		free(ctx);
		return NULL;
	}
	pthread_mutex_init(&ctx->mu, NULL);

	if (cfg.cert_file && cfg.cert_file[0] && cfg.key_file && cfg.key_file[0]) {
		ctx->default_ctx = SSL_CTX_new(TLS_server_method());
		if (!ctx->default_ctx || configure_server_ssl_ctx(ctx, ctx->default_ctx) != 0) {
			hw_tls_tcp_ctx_free(ctx);
			return NULL;
		}
		if (SSL_CTX_use_certificate_chain_file(ctx->default_ctx, cfg.cert_file) != 1 ||
		    SSL_CTX_use_PrivateKey_file(ctx->default_ctx, cfg.key_file, SSL_FILETYPE_PEM) != 1 ||
		    SSL_CTX_check_private_key(ctx->default_ctx) != 1) {
			HW_WARN(TLS_TCP_TAG, "failed to load default cert/key (%s, %s)", cfg.cert_file, cfg.key_file);
			ERR_clear_error();
			hw_tls_tcp_ctx_free(ctx);
			return NULL;
		}
		size_t c_len = 0, k_len = 0;
		char *c_pem = read_pem_file_all(cfg.cert_file, &c_len);
		char *k_pem = (strcmp(cfg.cert_file, cfg.key_file) == 0) ? c_pem : read_pem_file_all(cfg.key_file, &k_len);
		if (strcmp(cfg.cert_file, cfg.key_file) == 0) k_len = c_len;
		if (c_pem && k_pem) ctx->default_cached_cert = parse_p256_cached_cert_pem(c_pem, c_len, k_pem, k_len);
		if (k_pem != c_pem) free(k_pem);
		free(c_pem);
	} else {
		ctx->default_cached_cert = generate_selfsigned_p256_cached(cfg.fallback_cn);
		if (ctx->default_cached_cert) {
			ctx->default_ctx = build_ssl_ctx_from_cached_cert(ctx, ctx->default_cached_cert);
		}
		if (!ctx->default_ctx) {
			hw_cached_cert_unref(ctx->default_cached_cert);
			ctx->default_cached_cert = NULL;
			ctx->default_ctx = SSL_CTX_new(TLS_server_method());
			if (!ctx->default_ctx || configure_server_ssl_ctx(ctx, ctx->default_ctx) != 0 ||
			    install_selfsigned_fallback(ctx->default_ctx, cfg.fallback_cn) != 0) {
				HW_WARN(TLS_TCP_TAG, "failed to generate self-signed fallback certificate");
				hw_tls_tcp_ctx_free(ctx);
				return NULL;
			}
		}
	}

	SSL_CTX_set_tlsext_servername_callback(ctx->default_ctx, sni_servername_cb);
	SSL_CTX_set_tlsext_servername_arg(ctx->default_ctx, ctx);

	ctx->client_ctx = SSL_CTX_new(TLS_client_method());
	if (!ctx->client_ctx) {
		hw_tls_tcp_ctx_free(ctx);
		return NULL;
	}
	(void)SSL_CTX_set_min_proto_version(ctx->client_ctx, ctx->min_proto_version);
	SSL_CTX_set_mode(ctx->client_ctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
	if (ctx->client_verify) {
		(void)SSL_CTX_set_default_verify_paths(ctx->client_ctx);
		SSL_CTX_set_verify(ctx->client_ctx, SSL_VERIFY_PEER, NULL);
	} else {
		SSL_CTX_set_verify(ctx->client_ctx, SSL_VERIFY_NONE, NULL);
	}

	return ctx;
}

void hw_tls_tcp_ctx_free(hw_tls_tcp_ctx *ctx) {
	if (!ctx) return;
	pthread_mutex_lock(&ctx->mu);
	while (ctx->lru_head) sni_entry_remove_locked(ctx, ctx->lru_head);
	pthread_mutex_unlock(&ctx->mu);
	pthread_mutex_destroy(&ctx->mu);
	free(ctx->buckets);
	hw_cached_cert_unref(ctx->default_cached_cert);
	if (ctx->default_ctx) SSL_CTX_free(ctx->default_ctx);
	if (ctx->client_ctx) SSL_CTX_free(ctx->client_ctx);
	free(ctx);
}

int hw_tls_tcp_ctx_add_sni_pem(hw_tls_tcp_ctx *ctx, const char *sni, const char *cert_pem, size_t cert_len,
                               const char *key_pem, size_t key_len) {
	if (!ctx || !sni) return -1;
	char norm[256];
	if (normalize_sni(sni, norm) != 0) return -1;

	SSL_CTX *sctx = build_ssl_ctx_from_pem(ctx, cert_pem, cert_len, key_pem, key_len);
	if (!sctx) return -1;
	hw_cached_cert *cc = parse_p256_cached_cert_pem(cert_pem, cert_len, key_pem, key_len);

	pthread_mutex_lock(&ctx->mu);
	// expires_at_ms == 0 marks a pinned static/injected SNI entry that does not expire on TTL.
	sni_cache_put_locked(ctx, norm, sctx, cc, 0);
	pthread_mutex_unlock(&ctx->mu);
	hw_cached_cert_unref(cc);
	return 0;
}

int hw_tls_tcp_ctx_add_sni_cert_file(hw_tls_tcp_ctx *ctx, const char *sni, const char *cert_path,
                                     const char *key_path) {
	if (!ctx || !sni || !cert_path || !cert_path[0] || !key_path || !key_path[0]) return -1;
	char norm[256];
	if (normalize_sni(sni, norm) != 0) return -1;

	SSL_CTX *sctx = SSL_CTX_new(TLS_server_method());
	if (!sctx) return -1;
	if (configure_server_ssl_ctx(ctx, sctx) != 0) {
		SSL_CTX_free(sctx);
		return -1;
	}
	if (SSL_CTX_use_certificate_chain_file(sctx, cert_path) != 1 ||
	    SSL_CTX_use_PrivateKey_file(sctx, key_path, SSL_FILETYPE_PEM) != 1 || SSL_CTX_check_private_key(sctx) != 1) {
		HW_WARN(TLS_TCP_TAG, "failed to load SNI cert/key for %s (%s, %s)", norm, cert_path, key_path);
		ERR_clear_error();
		SSL_CTX_free(sctx);
		return -1;
	}
	ERR_clear_error();

	size_t c_len = 0, k_len = 0;
	char *c_pem = read_pem_file_all(cert_path, &c_len);
	char *k_pem = (strcmp(cert_path, key_path) == 0) ? c_pem : read_pem_file_all(key_path, &k_len);
	if (strcmp(cert_path, key_path) == 0) k_len = c_len;
	hw_cached_cert *cc = (c_pem && k_pem) ? parse_p256_cached_cert_pem(c_pem, c_len, k_pem, k_len) : NULL;
	if (k_pem != c_pem) free(k_pem);
	free(c_pem);

	pthread_mutex_lock(&ctx->mu);
	// expires_at_ms == 0 marks a pinned static SNI entry that does not expire on TTL.
	sni_cache_put_locked(ctx, norm, sctx, cc, 0);
	pthread_mutex_unlock(&ctx->mu);
	hw_cached_cert_unref(cc);
	return 0;
}

void hw_tls_tcp_ctx_invalidate_sni(hw_tls_tcp_ctx *ctx, const char *sni) {
	if (!ctx) return;
	pthread_mutex_lock(&ctx->mu);
	if (!sni || strcmp(sni, "*") == 0) {
		while (ctx->lru_head) sni_entry_remove_locked(ctx, ctx->lru_head);
	} else {
		char norm[256];
		if (normalize_sni(sni, norm) == 0) {
			sni_ctx_entry *e = sni_entry_find_locked(ctx, norm);
			if (e) sni_entry_remove_locked(ctx, e);
		}
	}
	pthread_mutex_unlock(&ctx->mu);
}

void hw_tls_tcp_ctx_set_acme(hw_tls_tcp_ctx *ctx, hw_acme_client *acme) {
	if (!ctx) return;
	pthread_mutex_lock(&ctx->mu);
	ctx->acme = acme;
	atomic_store_explicit(&ctx->acme_set, acme != NULL ? 1 : 0, memory_order_release);
	pthread_mutex_unlock(&ctx->mu);
}

void hw_tls_tcp_ctx_set_sni_seed_cb(hw_tls_tcp_ctx *ctx, hw_tls_tcp_sni_seed_cb cb, void *ud) {
	if (!ctx) return;
	pthread_mutex_lock(&ctx->mu);
	ctx->on_sni_seed = cb;
	ctx->on_sni_seed_ud = ud;
	pthread_mutex_unlock(&ctx->mu);
}

SSL_CTX *hw_tls_tcp_ctx_default_ssl_ctx(hw_tls_tcp_ctx *ctx) {
	return ctx ? ctx->default_ctx : NULL;
}

// ---- Non-blocking connection API -------------------------------------------------------------

static int attach_openssl_server(hw_tls_tcp_conn *c, SSL_CTX *override_sctx) {
	if (c->ssl) return 0;
	SSL_CTX *base = override_sctx ? override_sctx : c->ctx->default_ctx;
	c->ssl = SSL_new(base);
	if (!c->ssl) return -1;
	if (SSL_set_fd(c->ssl, c->fd) != 1) {
		SSL_free(c->ssl);
		c->ssl = NULL;
		return -1;
	}
	SSL_set_accept_state(c->ssl);
	atomic_fetch_add_explicit(&g_openssl_fallbacks, 1, memory_order_relaxed);
	return 0;
}

static int drive_native_handshake(hw_tls_tcp_conn *c) {
	int rc = hw_tls13_tcp_handshake(c->native);
	if (rc == 0) {
		c->handshake_done = 1;
		const char *peer_sni = hw_tls13_tcp_server_name(c->native);
		if (peer_sni && *peer_sni) snprintf(c->sni, sizeof(c->sni), "%s", peer_sni);
		atomic_fetch_add_explicit(&g_native_handshakes, 1, memory_order_relaxed);
		int ktx = hw_tls13_tcp_ktls_tx_enabled(c->native);
		int krx = hw_tls13_tcp_ktls_rx_enabled(c->native);
		hw_tls13_tcp_ktls_info ki;
		memset(&ki, 0, sizeof ki);
		(void)hw_tls13_tcp_get_ktls_info(c->native, &ki);
		uint16_t cipher = hw_tls13_tcp_cipher(c->native);
		int expected = 0;
		if (atomic_compare_exchange_strong_explicit(&g_native_logged_state, &expected, 1, memory_order_relaxed,
		                                            memory_order_relaxed)) {
			if (ktx && krx) {
				HW_INFO(TLS_TCP_TAG, "native pure-ASM TLS 1.3 active (cipher=%#x, ktls_tx=1, ktls_rx=1)", cipher);
			} else {
				HW_INFO(TLS_TCP_TAG,
				        "native pure-ASM TLS 1.3 active (cipher=%#x, ktls_tx=%d [%d: %s], ktls_rx=%d [%d: %s])", cipher,
				        ktx, ki.tx_errno, strerror(ki.tx_errno), krx, ki.rx_errno, strerror(ki.rx_errno));
			}
		}
		if (ktx && !krx && ki.rx_errno != 0 && ki.rx_errno != EAGAIN) {
			int rx_expected = 0;
			if (atomic_compare_exchange_strong_explicit(&g_ktls_rx_err_logged, &rx_expected, 1, memory_order_relaxed,
			                                            memory_order_relaxed)) {
				HW_WARN(TLS_TCP_TAG, "kTLS RX unavailable on native TLS 1.3 (cipher=%#x, rx_errno=%d: %s)", cipher,
				        ki.rx_errno, strerror(ki.rx_errno));
			}
		}
		if (ktx) {
			c->ktls_tx_counted = 1;
			uint64_t active = atomic_fetch_add_explicit(&g_ktls_tx_active, 1, memory_order_relaxed) + 1;
			if (atomic_exchange_explicit(&g_ktls_logged_state, 2, memory_order_relaxed) != 2) {
				HW_INFO(TLS_TCP_TAG, "kTLS TX offload active via native TLS 1.3 (cipher=%#x, active=%llu)",
				        hw_tls13_tcp_cipher(c->native), (unsigned long long)active);
			}
		}
		return 1;
	}
	if (rc == HW_TLS13_TCP_AGAIN) {
		c->want_write = hw_tls13_tcp_want_write(c->native);
		c->want_read = !c->want_write;
		return 0;
	}
	c->fatal_err = 1;
	return -1;
}

static int select_server_engine(hw_tls_tcp_conn *c) {
	if (!c->ctx || c->ctx->disable_native_tls13) {
		return attach_openssl_server(c, NULL);
	}
	uint8_t peek[4096];
	ssize_t pn = hw_sys_recv(c->fd, peek, sizeof peek, MSG_PEEK);
	if (pn < 0) {
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
			c->want_read = 1;
			return 0; // wait for ClientHello bytes
		}
		c->fatal_err = 1;
		return -1;
	}
	if (pn == 0) {
		c->fatal_err = 1;
		return -1;
	}

	hw_tls13_tcp_ch_info info;
	int ir = hw_tls13_tcp_inspect_ch(peek, (size_t)pn, c->ctx->alpn_list, c->ctx->alpn_count, 1, &info);
	if (ir == 0) {
		if ((size_t)pn >= sizeof peek) {
			// ClientHello exceeds peek window -> fall back cleanly to OpenSSL untouched.
			return attach_openssl_server(c, NULL);
		}
		c->want_read = 1;
		return 0;
	}
	if (ir < 0) {
		// TLS 1.2, unsupported suite/group/sigalg, early_data, or unmatched ALPN -> OpenSSL.
		return attach_openssl_server(c, NULL);
	}

	hw_cached_cert *cc = NULL;
	SSL_CTX *sni_sctx = NULL;
	if (info.has_sni) {
		(void)sni_lookup_cert_and_ctx(c->ctx, info.sni, &cc, &sni_sctx);
		if (!cc && sni_sctx) {
			// Per-SNI cert is OpenSSL-only (e.g. RSA) -> route straight to OpenSSL with that SSL_CTX.
			int rc = attach_openssl_server(c, sni_sctx);
			SSL_CTX_free(sni_sctx);
			return rc;
		}
		if (sni_sctx) SSL_CTX_free(sni_sctx);
	}
	if (!cc && c->ctx->default_cached_cert) {
		cc = c->ctx->default_cached_cert;
		hw_cached_cert_ref(cc);
	}
	if (!cc) {
		// Default cert is OpenSSL-only (e.g. RSA) -> fall back to OpenSSL.
		return attach_openssl_server(c, NULL);
	}

	hw_tls13_tcp_config tcfg;
	memset(&tcfg, 0, sizeof tcfg);
	tcfg.is_server = 1;
	tcfg.standard_tcp = 1;
	tcfg.allow_no_alpn = 1;
	tcfg.fallback_on_unsupported = 1;
	tcfg.enable_ktls = 1;
	tcfg.chain = cc->chain;
	tcfg.chain_len = cc->chain_len;
	tcfg.key = cc->priv_key;
	tcfg.alpn = c->ctx->alpn_count ? c->ctx->alpn_list : NULL;
	tcfg.alpn_count = c->ctx->alpn_count;

	c->native = hw_tls13_tcp_new(c->fd, &tcfg);
	if (!c->native) {
		hw_cached_cert_unref(cc);
		return attach_openssl_server(c, NULL);
	}
	c->native_cert = cc;
	if (info.has_sni) snprintf(c->sni, sizeof(c->sni), "%s", info.sni);
	return 1; // native selected
}

hw_tls_tcp_conn *hw_tls_tcp_conn_new(hw_tls_tcp_ctx *ctx, int fd) {
	if (!ctx || !ctx->default_ctx || fd < 0) return NULL;
	hw_tls_tcp_conn *c = calloc(1, sizeof(*c));
	if (!c) return NULL;
	c->ctx = ctx;
	c->fd = fd;
	c->is_client = 0;
	if (ctx->disable_native_tls13) {
		if (attach_openssl_server(c, NULL) != 0) {
			free(c);
			return NULL;
		}
	}
	return c;
}

hw_tls_tcp_conn *hw_tls_tcp_client_connect(hw_tls_tcp_ctx *ctx, int fd, const char *sni) {
	if (fd < 0) return NULL;
	SSL_CTX *cctx = NULL;
	int own_cctx = 0;
	int verify_peer = 1;
	if (ctx && ctx->client_ctx) {
		cctx = ctx->client_ctx;
		verify_peer = ctx->client_verify;
	} else {
		cctx = SSL_CTX_new(TLS_client_method());
		if (!cctx) return NULL;
		(void)SSL_CTX_set_min_proto_version(cctx, TLS1_2_VERSION);
		SSL_CTX_set_mode(cctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
		(void)SSL_CTX_set_default_verify_paths(cctx);
		SSL_CTX_set_verify(cctx, SSL_VERIFY_PEER, NULL);
		own_cctx = 1;
		verify_peer = 1;
	}

	hw_tls_tcp_conn *c = calloc(1, sizeof(*c));
	if (!c) {
		if (own_cctx) SSL_CTX_free(cctx);
		return NULL;
	}
	c->ssl = SSL_new(cctx);
	if (own_cctx) SSL_CTX_free(cctx); // SSL_new holds its own ref to cctx
	if (!c->ssl) {
		free(c);
		return NULL;
	}
	if (SSL_set_fd(c->ssl, fd) != 1) {
		SSL_free(c->ssl);
		free(c);
		return NULL;
	}
	if (sni && *sni) {
		struct in_addr v4;
		struct in6_addr v6;
		int is_ip = (inet_pton(AF_INET, sni, &v4) == 1 || inet_pton(AF_INET6, sni, &v6) == 1);
		if (!is_ip && SSL_set_tlsext_host_name(c->ssl, sni) != 1) {
			SSL_free(c->ssl);
			free(c);
			return NULL;
		}
		if (verify_peer) {
			X509_VERIFY_PARAM *vp = SSL_get0_param(c->ssl);
			if (vp) {
				if (is_ip) {
					(void)X509_VERIFY_PARAM_set1_ip_asc(vp, sni);
				} else {
					(void)X509_VERIFY_PARAM_set1_host(vp, sni, 0);
				}
			}
		}
		snprintf(c->sni, sizeof(c->sni), "%s", sni);
	}
	SSL_set_connect_state(c->ssl);
	c->fd = fd;
	c->is_client = 1;
	return c;
}

int hw_tls_tcp_handshake(hw_tls_tcp_conn *c) {
	if (!c || c->fatal_err) return -1;
	if (c->handshake_done) return 1;

	c->want_read = 0;
	c->want_write = 0;
	c->read_want_write = 0;
	c->write_want_read = 0;

	if (!c->is_client && !c->native && !c->ssl) {
		int sel = select_server_engine(c);
		if (sel < 0) return -1;
		if (!c->native && !c->ssl) return 0; // waiting for more ClientHello bytes
	}
	if (c->native) {
		return drive_native_handshake(c);
	}
	if (!c->ssl) return -1;

	ERR_clear_error();

	int rc = SSL_do_handshake(c->ssl);
	if (rc == 1) {
		c->handshake_done = 1;
		if (!c->is_client) {
			const char *peer_sni = SSL_get_servername(c->ssl, TLSEXT_NAMETYPE_host_name);
			if (peer_sni && *peer_sni) snprintf(c->sni, sizeof(c->sni), "%s", peer_sni);
			if (hw_tls_tcp_ktls_send(c)) {
				c->ktls_tx_counted = 1;
				uint64_t active = atomic_fetch_add_explicit(&g_ktls_tx_active, 1, memory_order_relaxed) + 1;
				if (atomic_exchange_explicit(&g_ktls_logged_state, 2, memory_order_relaxed) != 2) {
					HW_INFO(TLS_TCP_TAG, "kTLS TX offload active (SSL_sendfile enabled, cipher=%s, active=%llu)",
					        SSL_get_cipher_name(c->ssl), (unsigned long long)active);
				} else {
					HW_DEBUG(TLS_TCP_TAG, "kTLS TX active on fd=%d (active=%llu)", c->fd, (unsigned long long)active);
				}
			} else {
				int expected = 0;
				if (atomic_compare_exchange_strong_explicit(&g_ktls_logged_state, &expected, 1, memory_order_relaxed,
				                                            memory_order_relaxed)) {
					HW_INFO(TLS_TCP_TAG, "kTLS TX offload unavailable (using userspace TLS, cipher=%s)",
					        SSL_get_cipher_name(c->ssl));
				}
			}
		}
		return 1;
	}

	int err = SSL_get_error(c->ssl, rc);
	if (err == SSL_ERROR_WANT_READ) {
		c->want_read = 1;
		return 0;
	}
	if (err == SSL_ERROR_WANT_WRITE) {
		c->want_write = 1;
		return 0;
	}
	c->fatal_err = 1;
	ERR_clear_error();
	return -1;
}

ssize_t hw_tls_tcp_read(hw_tls_tcp_conn *c, void *buf, size_t len) {
	if (!c || (!buf && len > 0)) {
		errno = EINVAL;
		return -1;
	}
	if (len == 0) return 0;

	c->want_read = 0;
	c->read_want_write = 0;

	if (c->native) {
		ssize_t rn = hw_tls13_tcp_read(c->native, buf, len);
		if (rn >= 0) return rn;
		if (rn == HW_TLS13_TCP_AGAIN) {
			c->want_read = 1;
			errno = EAGAIN;
			return -1;
		}
		int err = hw_tls13_tcp_last_errno(c->native);
		errno = err ? err : EIO;
		c->fatal_err = 1;
		return -1;
	}
	if (!c->ssl) {
		errno = EINVAL;
		return -1;
	}

	int n = (len > (size_t)INT_MAX) ? INT_MAX : (int)len;
	int rc = SSL_read(c->ssl, buf, n);
	if (rc > 0) return (ssize_t)rc;

	int err = SSL_get_error(c->ssl, rc);
	if (err == SSL_ERROR_ZERO_RETURN) return 0;
	if (err == SSL_ERROR_WANT_READ) {
		c->want_read = 1;
		errno = EAGAIN;
		return -1;
	}
	if (err == SSL_ERROR_WANT_WRITE) {
		c->read_want_write = 1;
		errno = EAGAIN;
		return -1;
	}
	if (err == SSL_ERROR_SYSCALL && rc == 0 && errno == 0) return 0;
	if (err != SSL_ERROR_SYSCALL || errno == 0) errno = EIO;
	c->fatal_err = 1;
	ERR_clear_error();
	return -1;
}

ssize_t hw_tls_tcp_write(hw_tls_tcp_conn *c, const void *buf, size_t len) {
	if (!c || (!buf && len > 0)) {
		errno = EINVAL;
		return -1;
	}
	if (len == 0) return 0;

	c->write_want_read = 0;
	c->want_write = 0;

	if (c->native) {
		// Preserve OpenSSL SSL_MODE_ENABLE_PARTIAL_WRITE retry semantics required by conn.c:
		// never return >0 while encrypted bytes remain unsent in native tx_wire.
		if (c->native_wpend_pt > 0) {
			int frc = hw_tls13_tcp_flush(c->native);
			if (frc == HW_TLS13_TCP_AGAIN) {
				c->want_write = 1;
				errno = EAGAIN;
				return -1;
			}
			if (frc < 0) {
				int err = hw_tls13_tcp_last_errno(c->native);
				errno = err ? err : EIO;
				c->fatal_err = 1;
				return -1;
			}
			ssize_t done = (ssize_t)c->native_wpend_pt;
			c->native_wpend_pt = 0;
			return done;
		}
		if (hw_tls13_tcp_pending_tx(c->native) > 0) {
			int frc = hw_tls13_tcp_flush(c->native);
			if (frc == HW_TLS13_TCP_AGAIN) {
				c->want_write = 1;
				errno = EAGAIN;
				return -1;
			}
			if (frc < 0) {
				int err = hw_tls13_tcp_last_errno(c->native);
				errno = err ? err : EIO;
				c->fatal_err = 1;
				return -1;
			}
		}
		ssize_t wn = hw_tls13_tcp_write(c->native, buf, len);
		if (wn > 0) {
			if (hw_tls13_tcp_pending_tx(c->native) > 0) {
				c->native_wpend_pt = (size_t)wn;
				c->want_write = 1;
				errno = EAGAIN;
				return -1;
			}
			return wn;
		}
		if (wn == HW_TLS13_TCP_AGAIN) {
			c->want_write = 1;
			errno = EAGAIN;
			return -1;
		}
		int err = hw_tls13_tcp_last_errno(c->native);
		errno = err ? err : EIO;
		c->fatal_err = 1;
		return -1;
	}
	if (!c->ssl) {
		errno = EINVAL;
		return -1;
	}

	int n = (len > (size_t)INT_MAX) ? INT_MAX : (int)len;
	int rc = SSL_write(c->ssl, buf, n);
	if (rc > 0) return (ssize_t)rc;

	int err = SSL_get_error(c->ssl, rc);
	if (err == SSL_ERROR_WANT_READ) {
		c->write_want_read = 1;
		errno = EAGAIN;
		return -1;
	}
	if (err == SSL_ERROR_WANT_WRITE) {
		c->want_write = 1;
		errno = EAGAIN;
		return -1;
	}
	if (err != SSL_ERROR_SYSCALL || errno == 0) errno = EIO;
	c->fatal_err = 1;
	ERR_clear_error();
	return -1;
}

int hw_tls_tcp_ktls_send(const hw_tls_tcp_conn *tc) {
	if (tc && tc->native) return hw_tls13_tcp_ktls_tx_enabled(tc->native);
#if defined(SSL_OP_ENABLE_KTLS) && !defined(OPENSSL_NO_KTLS)
	if (!tc || !tc->ssl || !tc->handshake_done || !hw_tls_tcp_ktls_available()) return 0;
	BIO *wbio = SSL_get_wbio(tc->ssl);
	return (wbio && BIO_get_ktls_send(wbio) == 1) ? 1 : 0;
#else
	(void)tc;
	return 0;
#endif
}

int hw_tls_tcp_is_native(const hw_tls_tcp_conn *c) {
	return (c && c->native != NULL) ? 1 : 0;
}

ssize_t hw_tls_tcp_sendfile(hw_tls_tcp_conn *tc, int file_fd, off_t *off, size_t len) {
	if (tc && tc->native) {
		if (file_fd < 0 || !off || *off < 0) {
			errno = EINVAL;
			return -1;
		}
		if (len == 0) return 0;
		tc->write_want_read = 0;
		tc->want_write = 0;
		ssize_t sn = hw_tls13_tcp_sendfile(tc->native, file_fd, off, len);
		if (sn >= 0) return sn;
		if (sn == HW_TLS13_TCP_AGAIN) {
			tc->want_write = 1;
			errno = EAGAIN;
			return -1;
		}
		if (errno == EOPNOTSUPP || errno == ENOSYS) return -1;
		tc->fatal_err = 1;
		return -1;
	}
#if defined(SSL_OP_ENABLE_KTLS) && !defined(OPENSSL_NO_KTLS)
	if (!tc || !tc->ssl || file_fd < 0 || !off || *off < 0) {
		errno = EINVAL;
		return -1;
	}
	if (len == 0) return 0;
	if (!hw_tls_tcp_ktls_send(tc)) {
		errno = EOPNOTSUPP;
		return -1;
	}

	tc->write_want_read = 0;
	tc->want_write = 0;

	size_t chunk = len > 0x7ffff000u ? 0x7ffff000u : len;
	ossl_ssize_t rc = SSL_sendfile(tc->ssl, file_fd, *off, chunk, 0);
	if (rc > 0) {
		*off += (off_t)rc;
		return (ssize_t)rc;
	}
	if (rc == 0) return 0;

	int err = SSL_get_error(tc->ssl, (int)rc);
	if (err == SSL_ERROR_WANT_WRITE) {
		tc->want_write = 1;
		errno = EAGAIN;
		return -1;
	}
	if (err == SSL_ERROR_WANT_READ) {
		tc->write_want_read = 1;
		errno = EAGAIN;
		return -1;
	}
	if (err == SSL_ERROR_SYSCALL) {
		if (errno == EAGAIN || errno == EWOULDBLOCK) {
			tc->want_write = 1;
			errno = EAGAIN;
			return -1;
		}
		if (errno == EINTR) return -1;
		if (errno == EOPNOTSUPP || errno == ENOSYS) {
			ERR_clear_error();
			return -1;
		}
		if (errno == 0) errno = EIO;
	} else {
		if (!hw_tls_tcp_ktls_send(tc)) {
			ERR_clear_error();
			errno = EOPNOTSUPP;
			return -1;
		}
		errno = EIO;
	}
	tc->fatal_err = 1;
	ERR_clear_error();
	return -1;
#else
	(void)tc;
	(void)file_fd;
	(void)off;
	(void)len;
	errno = EOPNOTSUPP;
	return -1;
#endif
}

int hw_tls_tcp_want_write(const hw_tls_tcp_conn *c) {
	if (!c) return 0;
	if (c->native) return c->want_write || hw_tls13_tcp_want_write(c->native);
	return c->want_write || c->read_want_write;
}

int hw_tls_tcp_want_read(const hw_tls_tcp_conn *c) {
	if (!c) return 0;
	if (c->native) return c->want_read || hw_tls13_tcp_want_read(c->native);
	return c->want_read || c->write_want_read;
}

int hw_tls_tcp_read_want_write(const hw_tls_tcp_conn *c) {
	if (!c || c->native) return 0;
	return c->read_want_write;
}

int hw_tls_tcp_write_want_read(const hw_tls_tcp_conn *c) {
	if (!c || c->native) return 0;
	return c->write_want_read;
}

int hw_tls_tcp_has_pending(const hw_tls_tcp_conn *c) {
	if (!c) return 0;
	if (c->native) return hw_tls13_tcp_has_pending_rx(c->native);
	return c->ssl ? (SSL_has_pending(c->ssl) > 0) : 0;
}

int hw_tls_tcp_is_handshake_done(const hw_tls_tcp_conn *c) {
	return c ? c->handshake_done : 0;
}

const char *hw_tls_tcp_sni(const hw_tls_tcp_conn *c) {
	if (!c || !c->sni[0]) return NULL;
	return c->sni;
}

int hw_tls_tcp_shutdown(hw_tls_tcp_conn *c) {
	if (!c || !c->handshake_done || c->fatal_err) return -1;
	c->want_read = 0;
	c->want_write = 0;
	c->read_want_write = 0;
	c->write_want_read = 0;
	if (c->native) {
		int rc = hw_tls13_tcp_shutdown(c->native);
		c->native_shutdown_sent = 1;
		if (rc == 0) return 1;
		if (rc == HW_TLS13_TCP_AGAIN) {
			c->want_write = 1;
			return 0;
		}
		c->fatal_err = 1;
		return -1;
	}
	if (!c->ssl) return -1;
	ERR_clear_error();
	int rc = SSL_shutdown(c->ssl);
	if (rc == 1) return 1;
	if (rc == 0) return 0;
	int err = SSL_get_error(c->ssl, rc);
	if (err == SSL_ERROR_WANT_READ) {
		c->want_read = 1;
		return 0;
	}
	if (err == SSL_ERROR_WANT_WRITE) {
		c->want_write = 1;
		return 0;
	}
	c->fatal_err = 1;
	ERR_clear_error();
	return -1;
}

void hw_tls_tcp_free(hw_tls_tcp_conn *c) {
	if (!c) return;
	if (c->ktls_tx_counted) {
		atomic_fetch_sub_explicit(&g_ktls_tx_active, 1, memory_order_relaxed);
		c->ktls_tx_counted = 0;
	}
	if (c->native) {
		if (c->handshake_done && !c->fatal_err && !c->native_shutdown_sent) {
			(void)hw_tls13_tcp_shutdown(c->native);
		}
		hw_tls13_tcp_free(c->native);
		c->native = NULL;
	}
	hw_cached_cert_unref(c->native_cert);
	c->native_cert = NULL;
	if (c->ssl) {
		if (c->handshake_done && !c->fatal_err && !(SSL_get_shutdown(c->ssl) & SSL_SENT_SHUTDOWN)) {
			(void)SSL_shutdown(c->ssl);
			ERR_clear_error();
		}
		SSL_free(c->ssl);
	}
	free(c);
}

#else // !HW_HAVE_OPENSSL

#include <errno.h>
#include <string.h>

void hw_tls_tcp_config_defaults(hw_tls_tcp_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	cfg->client_verify = 1;
}

hw_tls_tcp_ctx *hw_tls_tcp_ctx_new(const hw_tls_tcp_config *cfg) {
	(void)cfg;
	errno = ENOSYS;
	return NULL;
}

void hw_tls_tcp_ctx_free(hw_tls_tcp_ctx *ctx) {
	(void)ctx;
}

int hw_tls_tcp_ctx_add_sni_pem(hw_tls_tcp_ctx *ctx, const char *sni, const char *cert_pem, size_t cert_len,
                               const char *key_pem, size_t key_len) {
	(void)ctx;
	(void)sni;
	(void)cert_pem;
	(void)cert_len;
	(void)key_pem;
	(void)key_len;
	errno = ENOSYS;
	return -1;
}

int hw_tls_tcp_ctx_add_sni_cert_file(hw_tls_tcp_ctx *ctx, const char *sni, const char *cert_path,
                                     const char *key_path) {
	(void)ctx;
	(void)sni;
	(void)cert_path;
	(void)key_path;
	errno = ENOSYS;
	return -1;
}

void hw_tls_tcp_ctx_invalidate_sni(hw_tls_tcp_ctx *ctx, const char *sni) {
	(void)ctx;
	(void)sni;
}

void hw_tls_tcp_ctx_set_acme(hw_tls_tcp_ctx *ctx, struct hw_acme_client *acme) {
	(void)ctx;
	(void)acme;
}

void hw_tls_tcp_ctx_set_sni_seed_cb(hw_tls_tcp_ctx *ctx, hw_tls_tcp_sni_seed_cb cb, void *ud) {
	(void)ctx;
	(void)cb;
	(void)ud;
}

hw_tls_tcp_conn *hw_tls_tcp_conn_new(hw_tls_tcp_ctx *ctx, int fd) {
	(void)ctx;
	(void)fd;
	errno = ENOSYS;
	return NULL;
}

hw_tls_tcp_conn *hw_tls_tcp_client_connect(hw_tls_tcp_ctx *ctx, int fd, const char *sni) {
	(void)ctx;
	(void)fd;
	(void)sni;
	errno = ENOSYS;
	return NULL;
}

int hw_tls_tcp_handshake(hw_tls_tcp_conn *c) {
	(void)c;
	errno = ENOSYS;
	return -1;
}

ssize_t hw_tls_tcp_read(hw_tls_tcp_conn *c, void *buf, size_t len) {
	(void)c;
	(void)buf;
	(void)len;
	errno = ENOSYS;
	return -1;
}

ssize_t hw_tls_tcp_write(hw_tls_tcp_conn *c, const void *buf, size_t len) {
	(void)c;
	(void)buf;
	(void)len;
	errno = ENOSYS;
	return -1;
}

int hw_tls_tcp_ktls_available(void) {
	return 0;
}

uint64_t hw_tls_tcp_ktls_tx_active(void) {
	return 0;
}

int hw_tls_tcp_ktls_send(const hw_tls_tcp_conn *tc) {
	(void)tc;
	return 0;
}

int hw_tls_tcp_is_native(const hw_tls_tcp_conn *c) {
	(void)c;
	return 0;
}

uint64_t hw_tls_tcp_native_handshakes(void) {
	return 0;
}

uint64_t hw_tls_tcp_openssl_fallbacks(void) {
	return 0;
}

ssize_t hw_tls_tcp_sendfile(hw_tls_tcp_conn *tc, int file_fd, off_t *off, size_t len) {
	(void)tc;
	(void)file_fd;
	(void)off;
	(void)len;
	errno = EOPNOTSUPP;
	return -1;
}

int hw_tls_tcp_want_write(const hw_tls_tcp_conn *c) {
	(void)c;
	return 0;
}

int hw_tls_tcp_want_read(const hw_tls_tcp_conn *c) {
	(void)c;
	return 0;
}

int hw_tls_tcp_read_want_write(const hw_tls_tcp_conn *c) {
	(void)c;
	return 0;
}

int hw_tls_tcp_write_want_read(const hw_tls_tcp_conn *c) {
	(void)c;
	return 0;
}

int hw_tls_tcp_has_pending(const hw_tls_tcp_conn *c) {
	(void)c;
	return 0;
}

int hw_tls_tcp_is_handshake_done(const hw_tls_tcp_conn *c) {
	(void)c;
	return 0;
}

const char *hw_tls_tcp_sni(const hw_tls_tcp_conn *c) {
	(void)c;
	return NULL;
}

int hw_tls_tcp_shutdown(hw_tls_tcp_conn *c) {
	(void)c;
	return -1;
}

void hw_tls_tcp_free(hw_tls_tcp_conn *c) {
	(void)c;
}

#endif // HW_HAVE_OPENSSL
