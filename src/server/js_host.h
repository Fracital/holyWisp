/*
 * server/js_host.h - holyWisp C11 host services bridge (hw_js_host_v1) for pluggable V8/JS
 * runtimes and in-process KrunkNative same-address-space RPC registration.
 */
#ifndef HOLYWISP_SERVER_JS_HOST_H
#define HOLYWISP_SERVER_JS_HOST_H

#include "holywisp/app.h"
#include "holywisp/js_runtime.h"

#include <stddef.h>
#include <stdint.h>

typedef struct hw_js_host_ctx hw_js_host_ctx;

// Create a host services context backed by holyWisp's shared Redis and Postgres pools
// (either may be NULL if unconfigured). `allow_loopback_fetch` enables local HTTP fetch in tests/dev.
hw_js_host_ctx *hw_js_host_new(hw_app_redis *shared_redis, hw_app_pg_pool *shared_pg, int allow_loopback_fetch);
void hw_js_host_free(hw_js_host_ctx *ctx);

// Sanitize a site name/slug to `[a-zA-Z0-9._-]` (max 48 chars) for Redis prefixes and secret paths.
void hw_js_host_sanitize_slug(const char *slug, char *out, size_t out_cap);

// Set a deterministic per-site Redis key/channel prefix `hw:site:<sanitized_slug>:`.
void hw_js_host_set_redis_prefix(hw_js_host_ctx *ctx, const char *site_slug);

// Register a named role-isolated Postgres pool ("api", "fairness", "payment_authority", "gateway",
// "payout_intake", "realtime"). Returns 0 on success, -1 if full or invalid.
int hw_js_host_add_pg_pool(hw_js_host_ctx *ctx, const char *role, hw_app_pg_pool *pool);

// Same as hw_js_host_add_pg_pool(), except hw_js_host_free() takes ownership and frees the pool.
int hw_js_host_add_owned_pg_pool(hw_js_host_ctx *ctx, const char *role, hw_app_pg_pool *pool);

// Pin this host context to a single allowed DB role (hard role isolation for V8 isolates).
// When set, queries or transactions targeting any other role fail closed with an error.
void hw_js_host_set_allowed_pg_role(hw_js_host_ctx *ctx, const char *role);

// Per-site isolated environment / secrets store (never logged, wiped before free).
int hw_js_host_set_env(hw_js_host_ctx *ctx, const char *key, const char *val);
int hw_js_host_get_env(const hw_js_host_ctx *ctx, const char *key, char *val_out, size_t val_cap);
int hw_js_host_load_env_file(hw_js_host_ctx *ctx, const char *path, int enforce_perms, char *err, size_t err_cap);
int hw_js_host_format_config_json(const hw_js_host_ctx *ctx, const char *site_name, uint32_t exec_timeout_ms,
                                  char **out_json, size_t *out_len);

// Incoming RFC 6455 server WebSocket connection registry backing ws_server_send/ws_server_close.
typedef int (*hw_js_server_ws_send_fn)(void *conn_ud, int is_binary, const uint8_t *data, size_t len);
typedef void (*hw_js_server_ws_close_fn)(void *conn_ud, uint16_t code, const char *reason);
int hw_js_host_register_server_ws(hw_js_host_ctx *ctx, uint64_t conn_id, hw_js_server_ws_send_fn send_fn,
                                  hw_js_server_ws_close_fn close_fn, void *conn_ud);
void hw_js_host_unregister_server_ws(hw_js_host_ctx *ctx, uint64_t conn_id);

// Return the populated hw_js_host_v1 vtable for passing to a JS runtime plugin's `set_host()`.
const hw_js_host_v1 *hw_js_host_vtable(const hw_js_host_ctx *ctx);

// Register / unregister an in-process KrunkNative RPC handler (e.g. prefix "lobby.", "player.",
// "knet.", or "*" catch-all). Thread-safe; called by libkrunknative_hw.so on init/destroy.
int hw_krunk_host_register(const char *op_prefix, hw_krunk_host_fn fn, void *ud);
int hw_krunk_host_unregister(const char *op_prefix, hw_krunk_host_fn fn);
int hw_krunk_host_call(const char *op, const uint8_t *arg, size_t arg_len, uint8_t *out, size_t out_cap,
                       size_t *out_len, char *err, size_t err_cap);

#endif
