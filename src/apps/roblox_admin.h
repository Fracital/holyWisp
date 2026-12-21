/*
 * apps/roblox_admin.h - Roblox CS / Moderation Admin Panel module (`use roblox_admin;`).
 *
 * Implements the Customer Service & Moderation Workbench API mounted at `/roblox/admin`:
 *   - User lookup & moderation (warn, 1d/3d/7d/14d ban, poison/terminate, unban, mod notes)
 *   - Asset / catalog moderation queue (approve, reject, delete + note)
 *   - Live game server (`rcc_rooms`) inspector (list rooms/players, kick player, shutdown room)
 *   - Economy / Robux grant & rollback (mandatory reason, strict integer bounds)
 *   - Site-wide alert banner & feature kill-switches (signups, uploads, market, play)
 *   - Immutable append-only admin audit log (in-memory ring + optional JSONL file)
 *
 * Security: strict RBAC (`401`/`403`) via `hw_roblox_account_session.is_admin` or constant-time
 * admin token comparison, plus Same-Origin/CSRF checks on every state-mutating request.
 *
 * Threading: all HTTP handlers are thread-safe and guarded by an internal mutex.
 */
#ifndef HOLYWISP_ROBLOX_ADMIN_H
#define HOLYWISP_ROBLOX_ADMIN_H

#include "holywisp/app.h"
#include "holywisp/roblox_session.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_ROBLOX_ADMIN_MAX_BODY        (64u * 1024u)
#define HW_ROBLOX_ADMIN_MAX_ROBUX_DELTA 10000000LL
#define HW_ROBLOX_ADMIN_AUDIT_RING_CAP  1024u
#define HW_ROBLOX_ADMIN_MAX_USERS       256u
#define HW_ROBLOX_ADMIN_MAX_ASSETS      256u
#define HW_ROBLOX_ADMIN_MAX_ROOMS       64u
#define HW_ROBLOX_ADMIN_MAX_ROOM_PLR    32u
#define HW_ROBLOX_ADMIN_MAX_NOTES       32u
#define HW_ROBLOX_ADMIN_MAX_HISTORY     64u
#define HW_ROBLOX_ADMIN_MAX_LEDGER      512u

// Optional callback hooks for delegating live room kick/shutdown to `rcc_rooms`.
typedef int (*hw_roblox_admin_room_kick_fn)(const char *room_id, int64_t user_id, const char *reason, void *ud);
typedef int (*hw_roblox_admin_room_shutdown_fn)(const char *room_id, const char *reason, void *ud);

// Constant-time byte comparison for admin tokens and CSRF secrets.
// Returns 1 if equal (same length and identical bytes), 0 otherwise.
int hw_roblox_admin_const_time_eq(const char *a, size_t a_len, const char *b, size_t b_len);

// Register a custom session lookup callback (for tests or server startup wiring).
void hw_roblox_admin_set_session_lookup(hw_roblox_session_lookup_fn fn);

// Register optional live room control hooks on an initialized module state.
void hw_roblox_admin_set_room_hooks(void *state, hw_roblox_admin_room_kick_fn kick_fn,
                                    hw_roblox_admin_room_shutdown_fn shutdown_fn, void *ud);

// Configure admin bearer/header token at runtime on an initialized state (for tests).
void hw_roblox_admin_set_token(void *state, const char *token);

// Configure append-only JSONL audit log path on an initialized state (for tests).
void hw_roblox_admin_set_audit_path(void *state, const char *path);

// Module entry point for `include/holywisp/app.h` and `src/server/nginx_conf.c`.
const hw_app_module *hw_app_roblox_admin_v1(void);

#ifdef __cplusplus
}
#endif

#endif
