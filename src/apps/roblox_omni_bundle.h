/*
 * apps/roblox_omni_bundle.h - Single-round-trip Omni-Bundle & telemetry blackhole app.
 *
 * Implements:
 *   - `GET /roblox/omni-bundle`: pre-cached mega-bundle JSON matching Roblox's
 *     `omni-recommendations` shape (`sorts`, `contentMetadata.Game` map, `activeRooms`,
 *     `user` summary) in a single round-trip, backed by `roblox_trending` with a
 *     thread-safe cache, ETag / `If-None-Match` (304), and `Cache-Control`.
 *   - `POST /perf-collect/device`: returns `204 No Content` to blackhole client telemetry.
 *
 * Enable with `use roblox_omni_bundle;` in nginx.conf.
 */
#ifndef HOLYWISP_ROBLOX_OMNI_BUNDLE_H
#define HOLYWISP_ROBLOX_OMNI_BUNDLE_H

#include "holywisp/app.h"
#include "holywisp/roblox_session.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hw_roblox_omni_room {
	char id[64];
	int64_t place_id;
	char place[64];
	char title[128];
	int players;
	int max_players;
	int is_private;
} hw_roblox_omni_room;

// Optional callback returning currently active rooms across all experiences.
// Returns the number of rooms written into `out` (<= max_out).
typedef size_t (*hw_roblox_omni_rooms_fn)(void *ud, hw_roblox_omni_room *out, size_t max_out);

const hw_app_module *hw_app_roblox_omni_bundle_v1(void);

// Register or clear the optional live rooms provider (thread-safe).
void hw_roblox_omni_bundle_set_rooms_provider(hw_roblox_omni_rooms_fn fn, void *ud);

// Register or clear the optional session lookup hook (thread-safe).
void hw_roblox_omni_bundle_set_session_lookup(hw_roblox_session_lookup_fn fn);

// Invalidate the cached omni-bundle snapshot (thread-safe).
void hw_roblox_omni_bundle_invalidate_cache(void);

#ifdef __cplusplus
}
#endif

#endif
