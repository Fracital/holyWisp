/*
 * apps/roblox_krunk.h - KrunkNative web client hosting and bounded relay URL rewriter
 * (`use roblox_krunk [key=value ...];`), implementing HW_APP_ABI_VERSION 1 (include/holywisp/app.h).
 *
 * Serves the KrunkNative web client in place (default `/home/dev/src/KrunkNative/dist/web`,
 * never copying the ~85 MiB asset tree) with sendfile, weak ETag + 304, precompressed
 * `.br`/`.gz` sidecars, immutable asset caching, SPA fallback to `index.html`, and a bounded
 * explicit host->path rewrite table applied to HTML/JS text responses only (never binary).
 */
#ifndef HOLYWISP_APPS_ROBLOX_KRUNK_H
#define HOLYWISP_APPS_ROBLOX_KRUNK_H

#include "holywisp/app.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_ROBLOX_KRUNK_MAX_REWRITE_BODY (4U * 1024U * 1024U)
#define HW_ROBLOX_KRUNK_MAX_RULES        16U
#define HW_ROBLOX_KRUNK_DEFAULT_REVIQ    "fracit.al"

typedef struct hw_roblox_krunk_rule {
	const char *name;            // Short rule identifier (e.g. "wisp", "native", "knet", "rtc")
	const char *upstream_prefix; // Exact upstream URL prefix matched in HTML/JS text
	const char *relay_suffix;    // Path suffix appended to relay_url (NULL for reviq_host rules)
	int is_ws;                   // Nonzero for WebSocket (wss://) upstream endpoints
} hw_roblox_krunk_rule;

// Return the static bounded Krunk endpoint rewrite table and its entry count.
const hw_roblox_krunk_rule *hw_roblox_krunk_rules(size_t *count_out);

// Built-in holyWisp app module entry point.
const hw_app_module *hw_app_roblox_krunk_v1(void);

#ifdef __cplusplus
}
#endif

#endif
