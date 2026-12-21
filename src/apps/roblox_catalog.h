/*
 * apps/roblox_catalog.h - First-party Roblox catalog app module (`use roblox_catalog;`).
 *
 * Serves a public JSON browse and search API over Roblox places and games stored in Postgres,
 * backed by partial B-tree indexes for curated/popular/updated keyset pagination and a GIN +
 * prefix search side table (`roblox_catalog_search`) for fast name and tag lookup.
 *
 * Threading: `hw_roblox_catalog_set_session_lookup()` must be called during server startup
 * before worker threads dispatch HTTP requests. All HTTP handlers are thread-safe and share
 * the host Postgres pool (`host->pg`).
 */
#ifndef HOLYWISP_ROBLOX_CATALOG_H
#define HOLYWISP_ROBLOX_CATALOG_H

#include "holywisp/app.h"

#include "roblox_market.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_ROBLOX_CATALOG_DEFAULT_LIMIT  20
#define HW_ROBLOX_CATALOG_MAX_LIMIT      100
#define HW_ROBLOX_CATALOG_MAX_BODY       (64u * 1024u)
#define HW_ROBLOX_CATALOG_MAX_QUERY_LEN  128
#define HW_ROBLOX_CATALOG_MAX_SEARCH_OFF 1000
#define HW_ROBLOX_CATALOG_MAX_TAGS       16
#define HW_ROBLOX_CATALOG_MAX_TAG_LEN    32

// Register a custom session lookup callback for authenticated write routes (POST/PATCH entries).
void hw_roblox_catalog_set_session_lookup(hw_roblox_session_lookup_fn fn);

// Sync live `rcc_rooms` active player and room counts into `roblox_catalog_entries`.
// Returns 0 on success (updated or no matching entry), -1 on Postgres error.
int hw_roblox_catalog_sync_presence(hw_app_pg_pool *pg, int64_t place_id, int active_players, int active_rooms);

// Module entry point for `include/holywisp/app.h` and `src/server/nginx_conf.c`.
const hw_app_module *hw_app_roblox_catalog_v1(void);

#ifdef __cplusplus
}
#endif

#endif
