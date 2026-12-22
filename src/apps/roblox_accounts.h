/*
 * apps/roblox_accounts.h - Roblox account session module (`use roblox_accounts;`).
 *
 * Mounts account routes under `/roblox/account/` (absent from the exempt list in
 * `src/apps/estrogen_gate.c:164-178`, so `estrogen_gate` covers login, profile reads,
 * refresh, and logout when registered first in the vhost). The operator supplies
 * `.ROBLOSECURITY` via a server-side file (default `/home/dev/src/roblox/.roblosecurity`);
 * browsers hold only the opaque `hw_roblox_sid` session cookie backed by Postgres.
 *
 * Shared cross-module session lookup declarations live in `include/holywisp/roblox_session.h`.
 */
#ifndef HOLYWISP_APPS_ROBLOX_ACCOUNTS_H
#define HOLYWISP_APPS_ROBLOX_ACCOUNTS_H

#include "holywisp/app.h"
#include "holywisp/roblox_session.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_ROBLOX_DEFAULT_COOKIE_PATH "/home/dev/src/roblox/.roblosecurity"
#define HW_ROBLOX_DEFAULT_SESSION_TTL 2592000 /* 30 days */
#define HW_ROBLOX_MAX_BODY_BYTES      4096

typedef struct hw_roblox_profile {
	int64_t user_id;
	char username[64];
	char display_name[64];
	char avatar_url[512];
} hw_roblox_profile;

// Optional upstream profile fetcher hook (default uses runtime hw_sys_dlopen(libcurl) against
// fixed Roblox endpoints users.roblox.com and thumbnails.roblox.com). Returns 0 on success,
// -1 on failure with `err` populated.
typedef int (*hw_roblox_fetch_profile_fn)(const char *cookie, size_t cookie_len, hw_roblox_profile *out, void *ud,
                                          char *err, size_t err_cap);

// Register the compiled-in `roblox_accounts` app module (`use roblox_accounts;`).
const hw_app_module *hw_app_roblox_accounts_v1(void);

// Override the upstream Roblox profile fetcher on an initialized module state (for tests).
void hw_roblox_accounts_set_fetcher(void *state, hw_roblox_fetch_profile_fn fn, void *ud);

#ifdef __cplusplus
}
#endif

#endif
