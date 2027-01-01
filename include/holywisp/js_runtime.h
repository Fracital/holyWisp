/*
 * holywisp/js_runtime.h - Pluggable JS Runtime ABI (v1) for native Next.js SSR & API routes.
 *
 * Core holyWisp stays pure C11 without statically linking V8. Out of the box, a lightweight
 * built-in C11 evaluator handles static/ISR/template SSR and JSON API routes with zero Node
 * processes. Heavy apps that require full V8 JIT execution can plug in a shared library
 * (e.g. libhw_v8.so) exporting `hw_js_runtime_v1_entry()` via dlopen.
 */
#ifndef HOLYWISP_JS_RUNTIME_H
#define HOLYWISP_JS_RUNTIME_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_JS_RUNTIME_ABI_VERSION  1U
#define HW_JS_RUNTIME_ENTRY_SYMBOL "hw_js_runtime_v1_entry"

#define HW_JS_MAX_HEADERS     64
#define HW_JS_MAX_PARAMS      16
#define HW_JS_INLINE_BODY_CAP 512

typedef struct hw_js_kv {
	const char *key;
	const char *value;
} hw_js_kv;

typedef struct hw_js_hdr {
	char name[64];
	char value[4096];
} hw_js_hdr;

typedef struct hw_js_request {
	const char *method;        // HTTP method (GET, POST, ...)
	const char *path;          // Decoded request path (e.g. "/blog/hello")
	const char *query;         // Raw query string without '?', or NULL
	const char *route_pattern; // Matched route pattern (e.g. "/blog/[slug]")
	const char *module_path;   // Path to .next/server/... module file (may be NULL)
	const char *build_id;      // Active .next/BUILD_ID string (may be NULL)
	const char *host;          // Host header value (may be NULL)
	const char *client_ip;     // Verified client IP (may be NULL)
	const hw_js_kv *headers;
	size_t header_count;
	const hw_js_kv *params; // Captured dynamic route parameters
	size_t param_count;
	const uint8_t *body;
	size_t body_len;
	int is_rsc; // 1 when RSC: 1 header or _rsc query is present

	// Optional per-request execution timeout (0 = runtime default).
	uint32_t timeout_ms;
	// Optional streaming HTTP response callbacks (SSE / chunked / ReadableStream).
	// Runtime calls stream_head() once, stream_write() zero or more times, and stream_end() once.
	// Returning non-zero from stream_head() or stream_write() signals client disconnect / abort.
	int (*stream_head)(void *stream_ud, int status, const char *content_type, const hw_js_hdr *headers,
	                   size_t header_count);
	int (*stream_write)(void *stream_ud, const uint8_t *chunk, size_t len);
	void (*stream_end)(void *stream_ud, int ok);
	void *stream_ud;
} hw_js_request;

typedef struct hw_js_response {
	int status;
	char content_type[128];
	char cache_control[128];
	hw_js_hdr extra_headers[HW_JS_MAX_HEADERS];
	size_t extra_header_count;
	uint8_t *body;
	size_t body_len;
	size_t body_cap;
	uint8_t inline_body[HW_JS_INLINE_BODY_CAP];
} hw_js_response;

/*
 * Pluggable JS runtime vtable (ABI v1).
 *
 * All callbacks except `invalidate_module` are required for a runtime to be valid.
 * `render_ssr` and `exec_api` return:
 *   1  if the runtime produced a response in `resp`,
 *   0  to decline and let the caller fall back (e.g. to static/404),
 *  -1  on internal error (message written to `err`).
 */
typedef struct hw_js_fetch_req {
	const char *method; // "GET", "POST", "PUT", ...
	const char *url;    // "https://..." or "http://..."
	const hw_js_kv *headers;
	size_t header_count;
	const uint8_t *body;
	size_t body_len;
	uint32_t timeout_ms; // 0 = default (15000 ms)
} hw_js_fetch_req;

// Direct same-address-space KrunkNative C callback registered by libkrunknative_hw.so.
typedef int (*hw_krunk_host_fn)(const char *op, const uint8_t *arg, size_t arg_len, uint8_t *out, size_t out_cap,
                                size_t *out_len, char *err, size_t err_cap, void *ud);

/*
 * Host services vtable (v1) provided by holyWisp to pluggable V8/JS runtimes (libhw_v8.so).
 * Powers Web APIs (fetch, XMLHttpRequest, crypto.subtle, WebSocket) plus zero-copy shared
 * Redis/Postgres pools and direct in-memory KrunkNative calls in the same address space.
 */
typedef struct hw_js_host_v1 {
	uint32_t abi_version; // Must equal HW_JS_RUNTIME_ABI_VERSION
	void *host_ctx;

	// Outbound HTTP/1.1+H2+H3 fetch (powers JS fetch() and XMLHttpRequest).
	// Returns 0 on success (resp_out populated), -1 on network/policy error.
	int (*http_fetch)(void *host_ctx, const hw_js_fetch_req *req, hw_js_response *resp_out, char *err, size_t err_cap);

	// Shared holyWisp Redis pool operations.
	int (*redis_get)(void *host_ctx, const char *key, char **val_out, size_t *len_out);
	int (*redis_set)(void *host_ctx, const char *key, const void *val, size_t len, uint64_t ttl_ms);
	int (*redis_del)(void *host_ctx, const char *key);
	int (*redis_publish)(void *host_ctx, const char *channel, const void *msg, size_t len);
	int (*redis_subscribe)(void *host_ctx, const char *channel,
	                       void (*cb)(const char *channel, const char *msg, size_t msg_len, void *ud), void *ud,
	                       void **sub_out);
	void (*redis_unsubscribe)(void *host_ctx, void *sub);
	// Extended Redis commands (EVAL Lua, GETDEL, SET NX PX, MGET, SCAN, INCR, EXPIRE, TTL) -> JSON reply.
	int (*redis_cmd_json)(void *host_ctx, int argc, const char *const *argv, const size_t *lens, char *out_json,
	                      size_t out_cap, size_t *out_len);
	int (*redis_eval)(void *host_ctx, const char *script, int nkeys, const char *const *keys, int nargs,
	                  const char *const *args, char *out_json, size_t out_cap, size_t *out_len);
	int (*redis_getdel)(void *host_ctx, const char *key, char *out_json, size_t out_cap, size_t *out_len);
	int (*redis_set_nx)(void *host_ctx, const char *key, const void *val, size_t len, uint64_t ttl_ms);
	int (*redis_mget)(void *host_ctx, int nkeys, const char *const *keys, char *out_json, size_t out_cap,
	                  size_t *out_len);
	int (*redis_scan)(void *host_ctx, const char *cursor, const char *pattern, int count, char *out_json,
	                  size_t out_cap, size_t *out_len);
	int (*redis_incr)(void *host_ctx, const char *key, int64_t *val_out);
	int (*redis_expire)(void *host_ctx, const char *key, uint64_t ttl_s);
	int (*redis_ttl)(void *host_ctx, const char *key, int64_t *ttl_out);

	// Shared holyWisp Postgres pool query (returns JSON array of row arrays; BIGINTs as JSON strings).
	int (*pg_query_json)(void *host_ctx, const char *sql, int nparams, const char *const *params, char *out_json,
	                     size_t out_cap, size_t *out_len, char *err, size_t err_cap);
	// Role-isolated named PG pool query ("api" | "fairness" | "payment_authority" | "gateway" | "payout_intake" |
	// "realtime").
	int (*pg_query_role_json)(void *host_ctx, const char *role, const char *sql, int nparams, const char *const *params,
	                          char *out_json, size_t out_cap, size_t *out_len, char *err, size_t err_cap);
	// Pinned Postgres transaction lifecycle (supports SAVEPOINT, SET LOCAL timeouts, advisory locks, FOR UPDATE).
	int (*pg_tx_begin)(void *host_ctx, const char *role, const char *isolation_level, uint64_t *tx_id_out, char *err,
	                   size_t err_cap);
	int (*pg_tx_query_json)(void *host_ctx, uint64_t tx_id, const char *sql, int nparams, const char *const *params,
	                        char *out_json, size_t out_cap, size_t *out_len, char *err, size_t err_cap);
	int (*pg_tx_commit)(void *host_ctx, uint64_t tx_id, char *err, size_t err_cap);
	int (*pg_tx_rollback)(void *host_ctx, uint64_t tx_id, char *err, size_t err_cap);

	// Native C11 crypto primitives (CSPRNG, SHA-256/512, HMAC-SHA1/256/512, AES-256-GCM, timing-safe equal).
	int (*crypto_random)(void *buf, size_t len);
	void (*crypto_sha256)(const void *in, size_t len, uint8_t out32[32]);
	void (*crypto_hmac_sha256)(const void *key, size_t klen, const void *msg, size_t mlen, uint8_t out32[32]);
	void (*crypto_hmac_sha1)(const void *key, size_t klen, const void *msg, size_t mlen, uint8_t out20[20]);
	int (*crypto_sha512)(const void *in, size_t len, uint8_t out64[64]);
	int (*crypto_hmac_sha512)(const void *key, size_t klen, const void *msg, size_t mlen, uint8_t out64[64]);
	int (*crypto_aes_256_gcm_encrypt)(const uint8_t key32[32], const uint8_t iv12[12], const uint8_t *aad,
	                                  size_t aad_len, const uint8_t *pt, size_t pt_len, uint8_t *ct_out,
	                                  uint8_t tag16_out[16]);
	int (*crypto_aes_256_gcm_decrypt)(const uint8_t key32[32], const uint8_t iv12[12], const uint8_t *aad,
	                                  size_t aad_len, const uint8_t *ct, size_t ct_len, const uint8_t tag16[16],
	                                  uint8_t *pt_out);
	int (*crypto_timing_safe_equal)(const void *a, const void *b, size_t len);
	// Argon2id password hashing via runtime dlopen("libargon2.so.1") (zero hard build dep).
	int (*crypto_argon2_hash)(const char *password, size_t pw_len, uint32_t t_cost, uint32_t m_cost_kib,
	                          uint32_t parallelism, char *encoded_out, size_t encoded_cap);
	int (*crypto_argon2_verify)(const char *encoded, const char *password, size_t pw_len);

	// Outbound RFC 6455 WebSocket client (ws:// and wss://, SSRF-hardened, for gateway chain subscriptions).
	int (*ws_connect)(void *host_ctx, const char *url, const hw_js_kv *headers, size_t header_count,
	                  void (*on_msg)(uint64_t ws_id, int is_binary, const uint8_t *data, size_t len, void *ud),
	                  void *ud, uint64_t *ws_id_out, char *err, size_t err_cap);
	int (*ws_send)(void *host_ctx, uint64_t ws_id, int is_binary, const uint8_t *data, size_t len);
	void (*ws_close)(void *host_ctx, uint64_t ws_id, uint16_t code);

	// Direct same-address-space call into in-process KrunkNative (globalThis.__krunk).
	int (*krunk_call)(void *host_ctx, const char *op, const uint8_t *arg, size_t arg_len, uint8_t *out, size_t out_cap,
	                  size_t *out_len, char *err, size_t err_cap);

	// Per-site isolated environment / secrets lookup (returns 0 if found, -1 otherwise).
	int (*env_get)(void *host_ctx, const char *key, char *val_out, size_t val_cap);

	// Incoming RFC 6455 server WebSocket push/close (paired with hw_js_runtime_v1::on_ws_*).
	int (*ws_server_send)(void *host_ctx, uint64_t conn_id, int is_binary, const uint8_t *data, size_t len);
	void (*ws_server_close)(void *host_ctx, uint64_t conn_id, uint16_t code, const char *reason);
} hw_js_host_v1;

typedef struct hw_js_runtime_v1 {
	uint32_t abi_version; // Must equal HW_JS_RUNTIME_ABI_VERSION
	const char *name;     // Runtime identifier, e.g. "builtin-c11", "v8"

	void *(*create)(const char *site_root, const char *config_json, char *err, size_t err_cap);
	void (*destroy)(void *ctx);

	int (*render_ssr)(void *ctx, const hw_js_request *req, hw_js_response *resp, char *err, size_t err_cap);
	int (*exec_api)(void *ctx, const hw_js_request *req, hw_js_response *resp, char *err, size_t err_cap);

	// Optional: invalidate a compiled module on HMR or reload.
	// When `module_path` is NULL, invalidate all cached modules for `generation`.
	int (*invalidate_module)(void *ctx, const char *module_path, uint64_t generation);

	// Optional: receive holyWisp's C11 host services vtable (fetch, Redis, Postgres, crypto, KrunkNative).
	void (*set_host)(void *ctx, const hw_js_host_v1 *host);

	// Optional: incoming RFC 6455 server WebSocket callbacks routed from conn.c.
	// Return 0 on success (or accept open), -1 to reject/close the connection.
	int (*on_ws_open)(void *ctx, uint64_t conn_id, const char *path, const char *query, const char *client_ip,
	                  const hw_js_kv *headers, size_t header_count, char *err, size_t err_cap);
	int (*on_ws_message)(void *ctx, uint64_t conn_id, int is_binary, const uint8_t *data, size_t len, char *err,
	                     size_t err_cap);
	void (*on_ws_close)(void *ctx, uint64_t conn_id, uint16_t code, const char *reason);
} hw_js_runtime_v1;

// Dynamic plugin (.so) entry point signature:
//   const hw_js_runtime_v1 *hw_js_runtime_v1_entry(void);
typedef const hw_js_runtime_v1 *(*hw_js_runtime_entry_fn)(void);

// ---- Response helpers -------------------------------------------------------------------------

void hw_js_response_init(hw_js_response *resp);
void hw_js_response_free(hw_js_response *resp);
int hw_js_response_set_body(hw_js_response *resp, const void *data, size_t len);
int hw_js_response_add_header(hw_js_response *resp, const char *name, const char *value);

// ---- Built-in runtime, in-process registry, and dlopen plugin loader --------------------------

// Return the built-in zero-Node C11 SSR/API runtime vtable.
const hw_js_runtime_v1 *hw_js_runtime_builtin(void);

// Register a compiled-in or mock runtime vtable by name (thread-safe).
// Returns 0 on success, -1 if invalid ABI version, duplicate, or registry full.
int hw_js_runtime_register(const hw_js_runtime_v1 *rt);

// Unregister a previously registered runtime by name (for tests/teardown).
void hw_js_runtime_unregister(const char *name);

// Look up a registered runtime by name ("builtin" / "builtin-c11" returns the built-in runtime).
const hw_js_runtime_v1 *hw_js_runtime_find(const char *name);

// Dynamic plugin handle wrapping a dlopen'd shared library (e.g. libhw_v8.so).
typedef struct hw_js_plugin hw_js_plugin;

hw_js_plugin *hw_js_plugin_load(const char *so_path, char *err, size_t err_cap);
const hw_js_runtime_v1 *hw_js_plugin_vtable(const hw_js_plugin *p);
void hw_js_plugin_unload(hw_js_plugin *p);

#ifdef __cplusplus
}
#endif

#endif
