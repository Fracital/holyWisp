/*
 * apps/roblox_market.h - First-party Roblox market app module (`use roblox_market;`).
 *
 * Manages listings, balances, immutable double-entry trade ledger rows, and item ownership
 * in Postgres. Also defines the shared session lookup interface used by both `roblox_market`
 * and `roblox_catalog` to bind authenticated requests to `roblox_accounts` sessions.
 *
 * Threading: `hw_roblox_market_set_session_lookup()` must be called during server startup
 * before worker threads dispatch HTTP requests. All HTTP handlers are thread-safe and share
 * the host Postgres pool (`host->pg`).
 */
#ifndef HOLYWISP_ROBLOX_MARKET_H
#define HOLYWISP_ROBLOX_MARKET_H

#include "holywisp/app.h"
#include "holywisp/roblox_session.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_ROBLOX_MARKET_DEFAULT_LIMIT   20
#define HW_ROBLOX_MARKET_MAX_LIMIT       100
#define HW_ROBLOX_MARKET_MAX_BODY        (64u * 1024u)
#define HW_ROBLOX_MARKET_MAX_IDEMPOTENCY 128
#define HW_ROBLOX_MARKET_SESSION_COOKIE  HW_ROBLOX_SESSION_COOKIE

// Register a custom session lookup callback (called by `roblox_accounts` at init if present).
void hw_roblox_market_set_session_lookup(hw_roblox_session_lookup_fn fn);

// Built-in fallback session lookup: hashes cookie `hw_roblox_sid` (or `Authorization: Bearer`)
// with SHA-256 and queries Postgres table `roblox_sessions`.
int hw_roblox_market_default_session_lookup(const hw_app_http_req *req, hw_app_pg_pool *pg,
                                            hw_roblox_account_session *out, char *err, size_t err_cap);

// Module entry point for `include/holywisp/app.h` and `src/server/nginx_conf.c`.
const hw_app_module *hw_app_roblox_market_v1(void);

#ifdef __cplusplus
}
#endif

#endif
