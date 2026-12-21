/*
 * apps/roblox_portal.h - Astro static site server for the 1:1 Roblox Web rebuild
 * (`use roblox_portal [key=value ...];`), implementing HW_APP_ABI_VERSION 1 (include/holywisp/app.h).
 *
 * Serves the Astro build (`tools/roblox-astro/dist` by default) with zero-copy sendfile
 * (`resp->file_fd`, backed by kTLS `SSL_sendfile` over TLS), weak ETag + `If-None-Match` 304,
 * precompressed `.br`/`.gz` sidecars, immutable caching for `/_astro/` and `/fonts/`,
 * `no-cache` for the SPA shell, and strict canonical path containment.
 */
#ifndef HOLYWISP_APPS_ROBLOX_PORTAL_H
#define HOLYWISP_APPS_ROBLOX_PORTAL_H

#include "holywisp/app.h"

#ifdef __cplusplus
extern "C" {
#endif

// Built-in holyWisp app module entry point.
const hw_app_module *hw_app_roblox_portal_v1(void);

#ifdef __cplusplus
}
#endif

#endif
