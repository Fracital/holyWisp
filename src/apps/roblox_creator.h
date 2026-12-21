/*
 * apps/roblox_creator.h - First-party Roblox Creator Hub app module (`use roblox_creator;`).
 *
 * Mounts `/roblox/creator` and `/uploads/assets` and provides:
 *   GET    /roblox/creator/health
 *   GET    /roblox/creator/dashboard
 *   GET    /roblox/creator/assets
 *   POST   /roblox/creator/assets
 *   PATCH  /roblox/creator/assets/<id>
 *   GET    /roblox/creator/experiences
 *   POST   /roblox/creator/experiences
 *   PATCH  /roblox/creator/experiences/<placeId>
 *   POST   /roblox/creator/experiences/<placeId>/upload
 *   GET    /roblox/creator/experiences/<placeId>/passes
 *   POST   /roblox/creator/experiences/<placeId>/passes
 *   PATCH  /roblox/creator/experiences/<placeId>/passes/<passId>
 *   DELETE /roblox/creator/experiences/<placeId>/passes/<passId>
 *   GET    /roblox/creator/experiences/<placeId>/dev-products
 *   POST   /roblox/creator/experiences/<placeId>/dev-products
 *   PATCH  /roblox/creator/experiences/<placeId>/dev-products/<productId>
 *   DELETE /roblox/creator/experiences/<placeId>/dev-products/<productId>
 *   GET    /roblox/creator/experiences/<placeId>/badges
 *   POST   /roblox/creator/experiences/<placeId>/badges
 *   PATCH  /roblox/creator/experiences/<placeId>/badges/<badgeId>
 *   DELETE /roblox/creator/experiences/<placeId>/badges/<badgeId>
 *   GET    /uploads/assets/<filename>
 *
 * Threading: `hw_roblox_creator_set_session_lookup()` must be called during server startup
 * before worker threads dispatch HTTP requests. All HTTP handlers are thread-safe and share
 * the host Postgres pool (`host->pg`).
 */
#ifndef HOLYWISP_ROBLOX_CREATOR_H
#define HOLYWISP_ROBLOX_CREATOR_H

#include "holywisp/app.h"
#include "holywisp/roblox_session.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_ROBLOX_CREATOR_MAX_IMAGE_BYTES (8u * 1024u * 1024u)
#define HW_ROBLOX_CREATOR_MAX_ASSET_BYTES (16u * 1024u * 1024u)
#define HW_ROBLOX_CREATOR_MAX_PLACE_BYTES (32u * 1024u * 1024u)

// Register a custom session lookup callback (optional; defaults to `hw_roblox_market_default_session_lookup`).
void hw_roblox_creator_set_session_lookup(hw_roblox_session_lookup_fn fn);

// Validate uploaded asset bytes against strict magic-byte rules for `asset_type`.
// On success returns 0 and writes canonical extension (`png`, `jpg`, `ogg`, `mp3`, `rbxm`, `obj`)
// and safe MIME type into `ext_out` and `mime_out`. Returns -1 on invalid/disallowed content.
int hw_roblox_creator_validate_asset(const char *asset_type, const uint8_t *data, size_t len, char *ext_out,
                                     size_t ext_cap, char *mime_out, size_t mime_cap, char *err_out, size_t err_cap);

// Validate uploaded place bytes (`.rbxl` binary or `.rbxlx` XML).
// On success returns 0 and writes `"rbxl"` or `"rbxlx"` into `ext_out`. Returns -1 on invalid content.
int hw_roblox_creator_validate_place(const uint8_t *data, size_t len, char *ext_out, size_t ext_cap, char *err_out,
                                     size_t err_cap);

// Module entry point for `include/holywisp/app.h` and `src/server/nginx_conf.c`.
const hw_app_module *hw_app_roblox_creator_v1(void);

#ifdef __cplusplus
}
#endif

#endif
