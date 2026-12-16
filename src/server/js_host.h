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

// Register a named role-isolated Postgres pool ("api", "fairness", "payment_authority", "gateway",
// "payout_intake", "realtime"). Returns 0 on success, -1 if full or invalid.
int hw_js_host_add_pg_pool(hw_js_host_ctx *ctx, const char *role, hw_app_pg_pool *pool);

// Pin this host context to a single allowed DB role (hard role isolation for V8 isolates).
// When set, queries or transactions targeting any other role fail closed with an error.
void hw_js_host_set_allowed_pg_role(hw_js_host_ctx *ctx, const char *role);

// Return the populated hw_js_host_v1 vtable for passing to a JS runtime plugin's `set_host()`.
const hw_js_host_v1 *hw_js_host_vtable(const hw_js_host_ctx *ctx);

// Register / unregister an in-process KrunkNative RPC handler (e.g. prefix "lobby.", "player.",
// "knet.", or "*" catch-all). Thread-safe; called by libkrunknative_hw.so on init/destroy.
int hw_krunk_host_register(const char *op_prefix, hw_krunk_host_fn fn, void *ud);
int hw_krunk_host_unregister(const char *op_prefix, hw_krunk_host_fn fn);
int hw_krunk_host_call(const char *op, const uint8_t *arg, size_t arg_len, uint8_t *out, size_t out_cap,
                       size_t *out_len, char *err, size_t err_cap);

#endif
