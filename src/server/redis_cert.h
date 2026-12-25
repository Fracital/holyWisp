/*
 * server/redis_cert.h - pure C11 RESP2/RESP3 Redis client (TCP & UNIX sockets, pipelining,
 * auto-reconnect with backoff, distributed locks, pub/sub) plus thread-safe LRU SNI certificate
 * cache and ACME HTTP-01 challenge store.
 */
#ifndef HOLYWISP_SERVER_REDIS_CERT_H
#define HOLYWISP_SERVER_REDIS_CERT_H

#include "holywisp/buf.h"
#include "holywisp/cert.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

// ---- RESP2 / RESP3 wire codec ----------------------------------------------------------------

enum hw_resp_type {
	HW_RESP_NULL = 0,
	HW_RESP_SIMPLE_STRING, // +
	HW_RESP_ERROR,         // - or !
	HW_RESP_INTEGER,       // :
	HW_RESP_BULK_STRING,   // $
	HW_RESP_VERBATIM,      // = (RESP3: str holds payload, verbatim_fmt holds 3-char encoding)
	HW_RESP_BOOL,          // # (RESP3: integer is 0 or 1)
	HW_RESP_DOUBLE,        // , (RESP3: str holds raw decimal text, number holds parsed double)
	HW_RESP_ARRAY,         // * or ~ (set) or > (push)
	HW_RESP_MAP            // % (RESP3: count pairs stored as 2*count elements: k0, v0, k1, v1, ...)
};

typedef struct hw_resp_value hw_resp_value;

struct hw_resp_value {
	enum hw_resp_type type;
	int64_t integer;
	double number;
	char *str;
	size_t len;
	char verbatim_fmt[4]; // 3-byte encoding tag + NUL for HW_RESP_VERBATIM
	hw_resp_value *elems;
	size_t count; // element count for ARRAY; pair count (elems has 2*count entries) for MAP
};

// Encode a Redis command as a RESP array of bulk strings into `out`.
// If `argv_len` is NULL, strlen(argv[i]) is used for each argument.
// Returns 0 on success, -1 on invalid arguments or OOM.
int hw_resp_encode_cmd(hw_buf *out, int argc, const char *const *argv, const size_t *argv_len);

// Parse one RESP2/RESP3 value from buf[0..len).
// Returns:
//   1  complete value parsed into *out (*consumed set to bytes consumed)
//   0  incomplete frame (need more bytes)
//  -1  protocol error or OOM.
int hw_resp_parse(const uint8_t *buf, size_t len, hw_resp_value *out, size_t *consumed);

void hw_resp_value_free(hw_resp_value *v);

// ---- Redis client ----------------------------------------------------------------------------

typedef struct hw_redis_config {
	// Either set `url` ("redis://[user:pass@]host[:port][/db]", "host:port", "unix:///path")
	// or populate host/port/unix_path directly. `url` takes precedence when non-empty.
	char url[256];
	char host[128];
	uint16_t port;
	char unix_path[256];
	char username[64];
	char password[128];
	int db;
	int connect_timeout_ms; // default 2000
	int io_timeout_ms;      // default 2000
	int backoff_min_ms;     // default 100
	int backoff_max_ms;     // default 5000
} hw_redis_config;

typedef struct hw_redis_cmd_spec {
	int argc;
	const char *const *argv;
	const size_t *argv_len; // optional; NULL uses strlen
} hw_redis_cmd_spec;

typedef struct hw_redis hw_redis;

void hw_redis_config_defaults(hw_redis_config *cfg);
// Parse a Redis endpoint URL into `cfg`. Returns 0 on success, -1 on malformed URL.
int hw_redis_parse_url(const char *url, hw_redis_config *cfg);

hw_redis *hw_redis_new(const hw_redis_config *cfg);
void hw_redis_free(hw_redis *r);

// Execute a single Redis command. Thread-safe. Auto-reconnects on dropped connection.
// Returns 0 on success (caller frees `out` with hw_resp_value_free), -1 on I/O or protocol error.
int hw_redis_cmd(hw_redis *r, int argc, const char *const *argv, const size_t *argv_len, hw_resp_value *out);

// Execute `count` commands in a single pipelined burst. Thread-safe.
// Returns 0 on success (caller frees each outs[i] with hw_resp_value_free), -1 on error.
int hw_redis_pipeline(hw_redis *r, const hw_redis_cmd_spec *cmds, size_t count, hw_resp_value *outs);

// Convenience commands.
// GET: returns 1 if found (malloc'd NUL-terminated buffer in *val_out, byte count in *len_out),
// 0 if key does not exist, -1 on error.
int hw_redis_get(hw_redis *r, const char *key, char **val_out, size_t *len_out);

// MGET: fills vals_out[i] (malloc'd NUL-terminated or NULL if missing) and lens_out[i].
// Returns 0 on success, -1 on error.
int hw_redis_mget(hw_redis *r, const char *const *keys, size_t count, char **vals_out, size_t *lens_out);

// SET key val [PX ttl_ms]. Pass ttl_ms == 0 for no expiry. Returns 0 on success, -1 on error.
int hw_redis_set(hw_redis *r, const char *key, const void *val, size_t len, uint64_t ttl_ms);

// DEL key. Returns number of deleted keys (>= 0), or -1 on error.
int hw_redis_del(hw_redis *r, const char *key);

// Distributed lock: SET <key> <token> NX PX <ttl_ms>.
// Returns 1 if acquired, 0 if already held by another node, -1 on error.
int hw_redis_lock_acquire(hw_redis *r, const char *key, const char *token, uint64_t ttl_ms);

// Lua-free safe distributed lock release via WATCH + GET + compare + MULTI/DEL/EXEC.
// Returns 1 if released, 0 if not owned or modified concurrently, -1 on error.
int hw_redis_lock_release(hw_redis *r, const char *key, const char *token);

// ---- Pub/Sub subscriber ----------------------------------------------------------------------

typedef void (*hw_redis_sub_cb)(const char *channel, const char *msg, size_t msg_len, void *ud);

typedef struct hw_redis_sub hw_redis_sub;

// Start a background subscriber thread listening on `channel`.
// Reconnects automatically with backoff if the connection drops.
hw_redis_sub *hw_redis_sub_start(const hw_redis_config *cfg, const char *channel, hw_redis_sub_cb cb, void *ud);
void hw_redis_sub_stop(hw_redis_sub *sub);

// ---- SNI certificate cache + ACME HTTP-01 store ----------------------------------------------

typedef struct hw_cached_cert {
	_Atomic int refs;
	hw_der chain[HW_CERT_CHAIN_MAX];
	size_t chain_len;
	uint8_t priv_key[HW_P256_PRIV_LEN];
	int64_t not_after;
	uint64_t expires_at_ms;
} hw_cached_cert;

void hw_cached_cert_ref(hw_cached_cert *cert);
void hw_cached_cert_unref(hw_cached_cert *cert);

typedef struct hw_cert_cache_config {
	hw_redis_config redis;
	size_t max_entries;             // LRU capacity (default 1024)
	uint32_t ttl_s;                 // positive cache TTL in seconds (default 300)
	uint32_t negative_ttl_s;        // negative cache TTL for unknown SNIs (default 30)
	char key_pattern[128];          // primary Redis key pattern (default "holywisp:cert:%s")
	char fallback_key_pattern[128]; // optional secondary pattern (e.g. "ssl:%s:latest")
	char acme_key_pattern[128];     // ACME HTTP-01 key pattern (default "holywisp:acme:%s")
	char lock_key_pattern[128];     // ACME renewal lock pattern (default "holywisp:acme:lock:%s")
	char invalidation_channel[128]; // pub/sub channel for instant invalidation ("" = off)
} hw_cert_cache_config;

typedef struct hw_cert_cache hw_cert_cache;

typedef void (*hw_cert_cache_invalidate_cb)(void *ud, const char *sni);

void hw_cert_cache_config_defaults(hw_cert_cache_config *cfg);
hw_cert_cache *hw_cert_cache_new(const hw_cert_cache_config *cfg);
void hw_cert_cache_free(hw_cert_cache *c);
void hw_cert_cache_set_invalidate_cb(hw_cert_cache *c, hw_cert_cache_invalidate_cb cb, void *ud);

// Lookup SNI certificate chain + P-256 private key.
// Checks LRU cache first; on miss, fetches from Redis and parses PEM bundle or JSON.
// Returns:
//   1  found (*out receives a ref-counted cert; caller must call hw_cached_cert_unref)
//   0  not found (negative-cached)
//  -1  invalid SNI or Redis error.
int hw_cert_cache_get(hw_cert_cache *c, const char *sni, hw_cached_cert **out);

// Non-blocking in-memory lookup in the LRU cache (never performs Redis I/O).
// Returns:
//   1  positive cache hit (*out receives a ref-counted cert; caller must call hw_cached_cert_unref)
//   0  miss, expired, or negative-cached
//  -1  invalid arguments or invalid SNI.
int hw_cert_cache_peek(hw_cert_cache *c, const char *sni, hw_cached_cert **out);

// Immediately invalidate `sni` (or all entries if `sni` is NULL or "*").
void hw_cert_cache_invalidate(hw_cert_cache *c, const char *sni);

// Invalidate `sni` locally and publish an invalidation message on cfg->invalidation_channel if set.
// Returns 0 on success (or if no channel is configured), -1 on Redis publish error.
int hw_cert_cache_publish_invalidation(hw_cert_cache *c, const char *sni);

// Return the underlying non-owning Redis client for `c` (or NULL).
hw_redis *hw_cert_cache_redis(hw_cert_cache *c);

// Return the number of entries currently stored in the LRU cache (positive + negative).
size_t hw_cert_cache_size(hw_cert_cache *c);

// Parse a PEM bundle or JSON object (e.g. {"cert":"...","key":"..."} or
// {"fullchain_pem":"...","privkey_pem":"..."}) into a new ref-counted hw_cached_cert.
// Returns NULL if parsing or key-to-leaf-cert matching fails.
hw_cached_cert *hw_cert_parse_blob(const char *blob, size_t len);

// ACME HTTP-01 challenge token store (backed by Redis + local short-lived cache).
// Set token -> key_auth with ttl_ms (0 = default 300000 ms). Returns 0 on success, -1 on error.
int hw_cert_cache_acme_set(hw_cert_cache *c, const char *token, const char *key_auth, uint64_t ttl_ms);
// Lookup token -> key_auth into out[0..out_cap). Returns 1 if found, 0 if not found, -1 on error.
int hw_cert_cache_acme_get(hw_cert_cache *c, const char *token, char *out, size_t out_cap);
// Delete token from local cache and Redis. Returns 0 on success, -1 on error.
int hw_cert_cache_acme_del(hw_cert_cache *c, const char *token);

// Distributed ACME renewal lock helpers using cfg->lock_key_pattern.
int hw_cert_cache_lock_acquire(hw_cert_cache *c, const char *domain, const char *token, uint64_t ttl_ms);
int hw_cert_cache_lock_release(hw_cert_cache *c, const char *domain, const char *token);

#endif
