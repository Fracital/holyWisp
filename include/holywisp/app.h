/*
 * holywisp/app.h - First-party one-line App Integration ABI (v1).
 *
 * Allows first-party C11 services (Holt, KrunkNative, BYOD router, Rev.IQ, etc.) to run
 * directly inside holyWisp sharing one event loop, one Redis RESP2/RESP3 client, one
 * Postgres pool, and verified client IPs, enabled with a single `use <app>;` line.
 *
 * Compatible with Holt's hw_redis_ops, hw_pg_pool_ops, and hw_app_ctx layout.
 */
#ifndef HOLYWISP_APP_H
#define HOLYWISP_APP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_APP_ABI_VERSION  1U
#define HW_APP_MAX_MODULES  32
#define HW_APP_MAX_MOUNTS   16
#define HW_APP_MAX_HEADERS  32
#define HW_APP_MAX_HDR_LINE 1024

// ---- Shared Redis vtable (mirrors holt.h hw_redis_ops) ----------------------------------------

typedef void (*hw_app_redis_pubsub_cb)(const char *channel, const char *msg, size_t msg_len, void *ud);

typedef struct hw_app_redis_ops {
	int (*hmget)(void *impl, const char *key, const char *const *fields, size_t field_count, char **vals_out,
	             size_t *lens_out);
	int (*get)(void *impl, const char *key, char **val_out, size_t *len_out);
	int (*set)(void *impl, const char *key, const void *val, size_t len, uint64_t ttl_ms);
	int (*del)(void *impl, const char *key);
	int (*publish)(void *impl, const char *channel, const void *msg, size_t len);
	int (*subscribe)(void *impl, const char *channel, hw_app_redis_pubsub_cb cb, void *ud, void **sub_out);
	void (*unsubscribe)(void *impl, void *sub);
	void (*destroy)(void *impl);
	// Optional generic RESP command returning JSON-encoded reply (EVAL, GETDEL, SET NX, MGET, SCAN, INCR, EXPIRE, TTL).
	int (*cmd_json)(void *impl, int argc, const char *const *argv, const size_t *lens, char *out_json, size_t out_cap,
	                size_t *out_len);
} hw_app_redis_ops;

typedef struct hw_app_redis {
	void *impl;
	const hw_app_redis_ops *ops;
	int owns_impl;
} hw_app_redis;

// ---- Shared Postgres pool vtable (mirrors holt.h hw_pg_pool_ops) ------------------------------

typedef struct hw_app_pg_row {
	char **cols;
	size_t col_count;
} hw_app_pg_row;

typedef struct hw_app_pg_result {
	hw_app_pg_row *rows;
	size_t row_count;
	size_t col_count;
	char err[256];
} hw_app_pg_result;

typedef struct hw_app_pg_ops {
	int (*exec_params)(void *impl, const char *sql, int nparams, const char *const *params, hw_app_pg_result *out);
	void (*stats)(void *impl, size_t *active_out, size_t *idle_out, size_t *max_out);
	void (*destroy)(void *impl);
	// Optional pinned-connection ops for multi-statement ACID transactions (BEGIN / SAVEPOINT / COMMIT).
	void *(*acquire_conn)(void *impl);
	int (*exec_params_conn)(void *impl, void *conn, const char *sql, int nparams, const char *const *params,
	                        hw_app_pg_result *out);
	void (*release_conn)(void *impl, void *conn);
} hw_app_pg_ops;

typedef struct hw_app_pg_pool {
	void *impl;
	const hw_app_pg_ops *ops;
	int owns_impl;
} hw_app_pg_pool;

// ---- HTTP / WebSocket request & response carrier ----------------------------------------------

typedef struct hw_app_header {
	const char *name;
	const char *value;
} hw_app_header;

typedef struct hw_app_http_req {
	const char *method;
	const char *path;
	const char *query;
	const char *host;
	const char *client_ip; // Verified peer IP (Cloudflare/trusted-proxy aware)
	const hw_app_header *headers;
	size_t header_count;
	const uint8_t *body;
	size_t body_len;
} hw_app_http_req;

#define HW_APP_INLINE_BODY 512

// ---- Server-Sent Events (SSE) persistent streaming (appended to preserve v1 ABI) --------------

typedef struct hw_app_sse_stream hw_app_sse_stream;

// Thread-safe SSE write/close callbacks provided by the host server once the stream starts.
typedef int (*hw_app_sse_send_fn)(hw_app_sse_stream *stream, const void *data, size_t len);
typedef void (*hw_app_sse_close_fn)(hw_app_sse_stream *stream);

struct hw_app_sse_stream {
	hw_app_sse_send_fn send;
	hw_app_sse_close_fn close;
	void *transport_ud;
	void *app_ud;
};

// App callbacks invoked when the server attaches a live SSE stream and when it disconnects.
// `sse_open` runs on the worker loop right after HTTP 200 text/event-stream headers (and any
// initial resp->body) are queued/flushed. Return 0 to keep the stream open, -1 to close it.
// `sse_close` runs once when the client disconnects, the connection closes, or shutdown runs.
typedef int (*hw_app_sse_open_fn)(void *app_ud, hw_app_sse_stream *stream);
typedef void (*hw_app_sse_close_cb)(void *app_ud, hw_app_sse_stream *stream);

typedef struct hw_app_http_resp {
	int status;
	char content_type[128];
	char extra_headers[HW_APP_MAX_HEADERS][HW_APP_MAX_HDR_LINE];
	size_t extra_header_count;
	uint8_t *body;
	size_t body_len;
	size_t body_cap;
	// Inline small-buffer storage (zero malloc/free for responses < HW_APP_INLINE_BODY).
	// Appended at the end of the struct to preserve v1 ABI field offsets.
	uint8_t inline_body[HW_APP_INLINE_BODY];
	// Optional open file descriptor to stream via sendfile (file_fd >= 0 transfers ownership to server).
	// Appended at the end of the struct to preserve v1 ABI field offsets.
	int file_fd;
	uint64_t file_size;
	// Optional Content-Length override for HEAD responses with body_len == 0.
	// Appended at the end of the struct to preserve v1 ABI field offsets.
	uint64_t head_content_length;
	uint8_t has_head_len;
	// Optional persistent SSE streaming hook (sse_open != NULL keeps the HTTP connection open,
	// flushes status + text/event-stream headers + optional initial body immediately, emits
	// periodic `: keepalive\n\n` frames, and invokes sse_open / sse_close).
	// Appended at the end of the struct to preserve v1 ABI field offsets.
	hw_app_sse_open_fn sse_open;
	hw_app_sse_close_cb sse_close;
	void *sse_ud;
	uint32_t sse_keepalive_ms; // 0 = server default (15000 ms)
} hw_app_http_resp;

enum hw_app_ws_opcode {
	HW_APP_WS_OPEN = 0,
	HW_APP_WS_TEXT = 1,
	HW_APP_WS_BINARY = 2,
	HW_APP_WS_CLOSE = 8,
	// Declared wire opcode constants; reserved and never delivered to on_ws (host transport handles PING/PONG).
	HW_APP_WS_PING = 9,
	HW_APP_WS_PONG = 10
};

typedef struct hw_app_ws_frame {
	enum hw_app_ws_opcode opcode;
	const uint8_t *data;
	size_t len;
} hw_app_ws_frame;

typedef struct hw_app_ws_conn hw_app_ws_conn;

typedef int (*hw_app_ws_send_fn)(hw_app_ws_conn *conn, enum hw_app_ws_opcode opcode, const uint8_t *data, size_t len);
typedef void (*hw_app_ws_close_fn)(hw_app_ws_conn *conn, uint16_t code, const char *reason);

struct hw_app_ws_conn {
	uint64_t conn_id;
	const char *path;
	const char *query;
	const char *client_ip;
	const char *bearer_token;
	const char *license_hdr;
	hw_app_ws_send_fn send;
	hw_app_ws_close_fn close;
	void *transport_ud;
	void *app_ud;
};

// ---- Module descriptor & host context ---------------------------------------------------------

typedef struct hw_app_host_ctx {
	uint32_t abi_version;
	hw_app_redis *redis;
	hw_app_pg_pool *pg;
	uint64_t (*now_ms)(void *clock_ud);
	int64_t (*wall_sec)(void *clock_ud);
	void *clock_ud;
	const char *arg; // Optional one-line argument from `use <name> <arg>;`
	// Optional WARP egress hook backed by holyWisp's live hw_warp_state and rendezvous hashing.
	// Returns the applied SO_MARK (>0), 0 when no healthy tunnel is active, or -1 on error.
	// Appended at the end to preserve v1 ABI field offsets.
	int (*warp_mark_socket)(void *warp_ud, int fd, int v6, const char *host);
	void *warp_ud;
} hw_app_host_ctx;

typedef struct hw_app_module {
	uint32_t abi_version; // Must be HW_APP_ABI_VERSION
	const char *name;     // e.g. "holt", "krunk", "reviq", "vendor"
	const char *default_mounts[HW_APP_MAX_MOUNTS];
	size_t default_mount_count;
	// Initialize module state using shared host Redis/PG pools. Returns state pointer or NULL on failure.
	void *(*init)(const hw_app_host_ctx *host, char *err, size_t err_cap);
	// Handle an HTTP request. Returns 1 if handled, 0 to pass through, -1 on internal error.
	int (*on_http)(void *state, const hw_app_http_req *req, hw_app_http_resp *resp);
	// Handle a WebSocket lifecycle/frame event. Returns 1 if handled, 0 to pass through, -1 on error.
	int (*on_ws)(void *state, hw_app_ws_conn *conn, const hw_app_ws_frame *frame);
	// Optional on-demand TLS domain approval hook (e.g. Holt /ask). Returns 1 allow, 0 deny, -1 skip.
	int (*allow_domain)(void *state, const char *domain);
	// Optional live reload hook invoked on SIGHUP.
	int (*on_reload)(void *state, char *err, size_t err_cap);
	// Tear down module state (never destroys borrowed host->redis or host->pg).
	void (*destroy)(void *state);
} hw_app_module;

// Dynamic `.so` modules export a single symbol with this exact signature:
//   const hw_app_module *hw_app_module_v1(void);
typedef const hw_app_module *(*hw_app_module_entry_fn)(void);

// Optional dynamic health probe exported by `.so` modules alongside hw_app_module_v1:
//   int hw_app_health_v1(void *state, char *detail, size_t detail_cap);
// Return 0 = healthy, 1 = degraded, -1 = unhealthy.
typedef int (*hw_app_health_fn)(void *state, char *detail, size_t detail_cap);

// Optional in-process URL/host content filter check exported by `.so` modules (e.g. libhw_holt.so):
//   int hw_app_filter_check_v1(void *state, const char *url, const char *vendor_slug,
//                              char *category_out, size_t category_cap);
// Return 1 = block, 0 = allow, -1 = error/unavailable (callers must fail open).
typedef int (*hw_app_filter_check_fn)(void *state, const char *url, const char *vendor_slug, char *category_out,
                                      size_t category_cap);

// ---- Registry API -----------------------------------------------------------------------------

typedef struct hw_app_registry hw_app_registry;

hw_app_registry *hw_app_registry_new(void);
void hw_app_registry_free(hw_app_registry *reg);

// Register and initialize a compiled-in module (e.g. libholt.a). Returns 0 on success, -1 on error.
int hw_app_registry_register(hw_app_registry *reg, const hw_app_module *mod, const hw_app_host_ctx *host, char *err,
                             size_t err_cap);

// Load a dynamic `.so` module from `module_dir/<name>.so` (strictly validated name: [a-z0-9_-]).
int hw_app_registry_load_so(hw_app_registry *reg, const char *module_dir, const char *name, const hw_app_host_ctx *host,
                            char *err, size_t err_cap);

// Validate a dynamic `.so` module's presence, entry symbol, name, and ABI version without calling
// `mod->init()` (safe for `--check-config` / `-t` run as root: creates no runtime DB files).
int hw_app_registry_check_so(const char *module_dir, const char *name, char *err, size_t err_cap);

// Serialize health and ABI metadata for every loaded module into a JSON array.
// Returns bytes written (excluding NUL), or -1 on buffer error.
int hw_app_registry_health_json(const hw_app_registry *reg, char *out, size_t cap);

// Dispatch HTTP / WebSocket / domain-approval across mounted modules.
// Returns 1 if a module handled the request, 0 if none matched, -1 on error.
int hw_app_registry_dispatch_http(const hw_app_registry *reg, const hw_app_http_req *req, hw_app_http_resp *resp);
int hw_app_registry_dispatch_ws(const hw_app_registry *reg, hw_app_ws_conn *conn, const hw_app_ws_frame *frame);
// Returns 1 if any registered module handles WebSocket upgrades (has on_ws) on `path`, 0 otherwise.
int hw_app_registry_has_ws_mount(const hw_app_registry *reg, const char *path);
int hw_app_registry_allow_domain(const hw_app_registry *reg, const char *domain);
// Attach or invoke an in-process content filter callback (`hw_app_filter_check_v1`).
// Returns 1 = block, 0 = allow, -1 = error/unavailable (caller must fail open).
int hw_app_registry_set_filter_check(hw_app_registry *reg, const char *name, hw_app_filter_check_fn fn);
int hw_app_registry_filter_check(const hw_app_registry *reg, const char *url, const char *vendor_slug,
                                 char *category_out, size_t category_cap);
int hw_app_registry_reload_all(hw_app_registry *reg, char *err, size_t err_cap);
size_t hw_app_registry_count(const hw_app_registry *reg);

// Response helpers.
void hw_app_http_resp_init(hw_app_http_resp *resp);
void hw_app_http_resp_free(hw_app_http_resp *resp);
int hw_app_http_resp_set_body(hw_app_http_resp *resp, const void *data, size_t len);
int hw_app_http_resp_set_json(hw_app_http_resp *resp, int status, const char *json);

// Built-in compiled-in app modules.
const hw_app_module *hw_app_ci_v1(void);
const hw_app_module *hw_app_powermouse_v1(void);
const hw_app_module *hw_app_estrogen_gate_v1(void);
const hw_app_module *hw_app_estrogen_email_v1(void);
const hw_app_module *hw_app_almond_proxy_v1(void);
const hw_app_module *hw_app_captcha_v1(void);
const hw_app_module *hw_app_wispbaby_v1(void);
const hw_app_module *hw_app_stomp_v1(void);
const hw_app_module *hw_app_holyunblocker_v1(void);
const hw_app_module *hw_app_vault_v1(void);
const hw_app_module *hw_app_npm_registry_v1(void);
const hw_app_module *hw_app_rcc_rooms_v1(void);
const hw_app_module *hw_app_roblox_accounts_v1(void);
const hw_app_module *hw_app_roblox_admin_v1(void);
const hw_app_module *hw_app_roblox_archive_v1(void);
const hw_app_module *hw_app_roblox_catalog_v1(void);
const hw_app_module *hw_app_roblox_market_v1(void);
const hw_app_module *hw_app_roblox_tix_v1(void);
const hw_app_module *hw_app_roblox_toolbox_v1(void);
const hw_app_module *hw_app_roblox_web_v1(void);
const hw_app_module *hw_app_roblox_portal_v1(void);
const hw_app_module *hw_app_roblox_krunk_v1(void);
const hw_app_module *hw_app_roblox_hwpk_serve_v1(void);
const hw_app_module *hw_app_roblox_health_v1(void);
const hw_app_module *hw_app_roblox_api_compat_v1(void);
const hw_app_module *hw_app_roblox_omni_bundle_v1(void);
const hw_app_module *hw_app_roblox_creator_v1(void);
const hw_app_module *hw_app_roblox_blkstream_v1(void);

#ifdef __cplusplus
}
#endif

#endif
