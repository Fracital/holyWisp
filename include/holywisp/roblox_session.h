/*
 * holywisp/roblox_session.h - Shared Roblox account session spine for the Roblox app modules.
 *
 * `roblox_accounts` owns the identity. `roblox_catalog`, `roblox_market`, `rcc_rooms` and
 * `roblox_web` read it through the lookup callback below. One session table, one cookie,
 * one source of truth.
 *
 * The Roblox credential itself (the operator supplied .ROBLOSECURITY value) never reaches a
 * browser, never reaches a URL, and never reaches an upstream other than the one the operator
 * configured. Browsers hold only the opaque session id in the `hw_roblox_sid` cookie; the
 * Postgres row is keyed by the SHA-256 of that value, so the stored value is not the cookie.
 */
#ifndef HOLYWISP_ROBLOX_SESSION_H
#define HOLYWISP_ROBLOX_SESSION_H

#include "holywisp/app.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Cookie carrying the opaque session id in the browser. HttpOnly, SameSite=Lax, Secure.
#define HW_ROBLOX_SESSION_COOKIE "hw_roblox_sid"

// One authenticated Roblox account.
#ifndef HW_ROBLOX_ACCOUNT_SESSION_DEFINED
#define HW_ROBLOX_ACCOUNT_SESSION_DEFINED
typedef struct hw_roblox_account_session {
	int64_t account_id;    // Roblox user id.
	char username[64];     // Roblox username.
	char display_name[64]; // Display name, empty when unknown.
	char thumbnail[512];   // Headshot URL, empty when unknown.
	char session_id[128];  // Opaque session id as issued to the browser.
	int64_t created_at;    // Unix seconds.
	int64_t expires_at;    // Unix seconds.
	int is_admin;          // Non-zero when the account holds the admin role.
	int is_guest;          // Non-zero when the account is an unclaimed Guest account.
	int guest_gender;      // 0=classic, 1=boy, 2=girl.
} hw_roblox_account_session;
#endif

// Resolve the session for a request.
// Returns 1 when an active, non expired, non revoked session was found and `out` was filled,
// 0 when the caller is unauthenticated, -1 on an internal error with `err` written.
typedef int (*hw_roblox_session_lookup_fn)(const hw_app_http_req *req, hw_app_pg_pool *pg,
                                           hw_roblox_account_session *out, char *err, size_t err_cap);

// Direct lookup implemented by `roblox_accounts` (src/apps/roblox_accounts.c).
int hw_roblox_accounts_lookup_session(const hw_app_http_req *req, hw_app_pg_pool *pg, hw_roblox_account_session *out,
                                      char *err, size_t err_cap);

// Provider implemented by `roblox_accounts` (src/apps/roblox_accounts.c).
// Consumers call hw_roblox_account_session_lookup()(req, host->pg, &s, err, sizeof(err)).
hw_roblox_session_lookup_fn hw_roblox_account_session_lookup(void);

#ifdef __cplusplus
}
#endif

#endif
