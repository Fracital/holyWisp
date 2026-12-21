/*
 * apps/roblox_api_compat.h - Pure-C11 Roblox v1/v2 Web API compatibility router
 * (`use roblox_api_compat;`), implementing HW_APP_ABI_VERSION 1 (include/holywisp/app.h).
 *
 * Serves authentic Roblox v1/v2 JSON envelopes across Users & Social, Games & Omni, Avatar,
 * Catalog & Groups, Presence, Thumbnails, Badges, Virtual Events, Trades, Chat, Notifications,
 * and Auth paths so standard Roblox frontends, clients, and game scripts receive valid data
 * backed by `roblox_trending`, `rcc_rooms` live room providers / `roblox_health` metrics,
 * `roblox_accounts` sessions, and live module state with zero 404s.
 *
 * Threading: all HTTP handlers and provider registration hooks are thread-safe across all
 * holyWisp worker threads (`pthread_rwlock_t` for provider/session state).
 */
#ifndef HOLYWISP_ROBLOX_API_COMPAT_H
#define HOLYWISP_ROBLOX_API_COMPAT_H

#include "holywisp/app.h"
#include "holywisp/roblox_session.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_ROBLOX_API_COMPAT_MAX_ROOMS_RESP 64u
#define HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES (64u * 1024u)

// Snapshot of one live public game server (e.g. from `rcc_rooms`).
typedef struct hw_roblox_compat_room {
	char id[64];
	int64_t place_id;
	int max_players;
	int playing;
	double fps;
	int ping;
} hw_roblox_compat_room;

// Optional live room provider callback for `/v1/games/<id>/servers/Public`.
// Fills up to `max_out` rooms matching `place_id` (or all active rooms when `place_id <= 0`)
// and returns the number of entries written.
typedef size_t (*hw_roblox_compat_rooms_fn)(void *ud, int64_t place_id, hw_roblox_compat_room *out, size_t max_out);

// Module entry point for `use roblox_api_compat;`.
const hw_app_module *hw_app_roblox_api_compat_v1(void);

// Register or clear (pass NULL) an optional live `rcc_rooms` provider callback.
void hw_roblox_api_compat_set_rooms_provider(hw_roblox_compat_rooms_fn fn, void *ud);

// Register or clear (pass NULL) a custom session lookup callback for `/v1/users/authenticated`.
void hw_roblox_api_compat_set_session_lookup(hw_roblox_session_lookup_fn fn);

#ifdef __cplusplus
}
#endif

#endif
