/*
 * apps/roblox_framework.h - Pure-C11 Roblox SSR <meta> injector, bundle manifest generator,
 * and per-page window.__ROBLOX_BOOTSTRAP__ serializer.
 *
 * Replaces Roblox's ASP.NET/Node.js SSR head-injection pipeline and 113-131 bundle WebApps
 * manifest with a zero-dependency C11 renderer running in < 50 us per request.
 *
 * Thread-safety: all rendering functions are pure (no mutable globals) and safe to call from
 * any worker thread concurrently.
 */
#ifndef HOLYWISP_ROBLOX_FRAMEWORK_H
#define HOLYWISP_ROBLOX_FRAMEWORK_H

#include "holywisp/app.h"
#include "holywisp/buf.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_RBX_MAX_BUNDLE_DEPS  8
#define HW_RBX_MAX_PAGE_BUNDLES 16

typedef struct hw_rbx_user_meta {
	uint64_t user_id;
	const char *name;
	const char *display_name;
	const char *created_iso;
	bool is_authenticated;
	bool is_under13;
	bool is_premium;
	bool is_admin;
} hw_rbx_user_meta;

typedef struct hw_rbx_env_meta {
	const char *domain;
	const char *api_base;
	const char *cdn_base;
	const char *ws_base;
	const char *locale;
	const char *country_code;
	bool is_testing_site;
} hw_rbx_env_meta;

typedef struct hw_rbx_page_meta {
	const char *internal_page_name;
	const char *route_path;
	const char *title;
	const char *app_mode;
	bool retry_header_enabled;
} hw_rbx_page_meta;

typedef struct hw_rbx_device_meta {
	const char *device_type;
	const char *os_name;
	bool is_in_app;
	bool is_desktop;
	bool is_phone;
	bool is_tablet;
	bool is_console;
	bool is_touch;
} hw_rbx_device_meta;

typedef struct hw_rbx_bundle_dep {
	const char *name;
	const char *src;
	const char *type; // "js" or "css"
	const char *integrity;
	const char *deps[HW_RBX_MAX_BUNDLE_DEPS];
	size_t dep_count;
	bool critical;
	bool lazy;
} hw_rbx_bundle_dep;

typedef struct hw_rbx_ssr_ctx {
	hw_rbx_user_meta user;
	hw_rbx_env_meta env;
	hw_rbx_page_meta page;
	hw_rbx_device_meta device;
	const char *csrf_token;
	const hw_rbx_bundle_dep *bundles;
	size_t bundle_count;
	uint64_t request_id;
	bool emit_bundle_tags;
} hw_rbx_ssr_ctx;

// Initialize `ctx` with production-safe defaults (guest user, desktop computer, en_us, /roblox).
void hw_rbx_ssr_ctx_init(hw_rbx_ssr_ctx *ctx);

// Classify a User-Agent header into Roblox's `device-meta` attributes (zero allocations).
void hw_rbx_detect_device(const char *user_agent, hw_rbx_device_meta *out);

// Append HTML-escaped text (&, <, >, ", ') to `out`. Returns 0 on success, -1 on ENOMEM.
int hw_rbx_html_escape(hw_buf *out, const char *s, size_t len);

// Append JSON-string-escaped text (without surrounding quotes) safe for inline <script>
// tags: escapes ", \, control chars, <, >, /, and U+2028/U+2029 so </script> breakout is
// impossible. Returns 0 on success, -1 on ENOMEM.
int hw_rbx_json_escape(hw_buf *out, const char *s, size_t len);

// Render Roblox-compatible <meta> hydration tags (user-data, environment-meta, page-meta,
// device-meta, locale-data, core-content-data, csrf-token) into `out`.
int hw_rbx_render_meta_tags(const hw_rbx_ssr_ctx *ctx, hw_buf *out);

// Render the JSON bundle dependency manifest + environmentUrls object into `out`.
int hw_rbx_render_bundle_manifest_json(const hw_rbx_ssr_ctx *ctx, hw_buf *out);

// Render `<script id="rbx-bootstrap">window.__ROBLOX_BOOTSTRAP__=...;</script>` into `out`.
int hw_rbx_render_bootstrap_script(const hw_rbx_ssr_ctx *ctx, hw_buf *out);

// Single-pass SSR injector: splices <meta> tags, optional <link>/<script> bundle tags, and
// window.__ROBLOX_BOOTSTRAP__ before `</head>` in `html` (or prepends if absent).
int hw_rbx_inject_head(const char *html, size_t html_len, const hw_rbx_ssr_ctx *ctx, hw_buf *out);

// Populate the lean default bundle dependency graph for a page (e.g. "Home", "GameCarousel",
// "Catalog", "GameDetail", "Profile", "Avatar", "Communities", "Admin"). Returns count written.
size_t hw_rbx_default_page_bundles(const char *internal_page_name, hw_rbx_bundle_dep *out, size_t max_out);

// Optional holyWisp app module exposing:
//   GET /roblox/framework/manifest?page=<InternalPageName>
//   GET /roblox/framework/bootstrap?page=<InternalPageName>&route=<Path>
const hw_app_module *hw_app_roblox_framework_v1(void);

#ifdef __cplusplus
}
#endif

#endif
