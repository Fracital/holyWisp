/*
 * server/nextjs.h - Native Next.js `.next/` build-output loader, router, and atomic hot-reloader.
 *
 * Serves Next.js App Router and Pages Router builds directly in C11 without a Node.js process:
 *  - Loads .next/BUILD_ID, routes-manifest.json, prerender-manifest.json,
 *    app-path-routes-manifest.json, .next/server/app, .next/server/pages, and .next/static.
 *  - Serves /_next/static/ assets with immutable caching and strict path-traversal containment.
 *  - Serves /_next/data/<BUILD_ID>/<route>.json for Pages Router data requests.
 *  - Matches dynamic routes ([id], [...slug], [[...slug]]) and dispatches SSR/API routes
 *    through the pluggable hw_js_runtime_v1 ABI (built-in C11 evaluator or dlopen V8 plugin).
 *  - Supports atomic generation swaps via hw_nextjs_reload() with zero dropped requests.
 */
#ifndef HOLYWISP_SERVER_NEXTJS_H
#define HOLYWISP_SERVER_NEXTJS_H

#include "holywisp/js_runtime.h"

#include <stddef.h>
#include <stdint.h>

struct hw_dev_hmr;
struct hw_static_target;

typedef struct hw_nextjs_param {
	char key[64];
	char value[256];
} hw_nextjs_param;

typedef struct hw_nextjs_match {
	hw_nextjs_param params[HW_JS_MAX_PARAMS];
	size_t param_count;
	int priority; // 3 = exact, 2 = [param], 1 = [...catchall], 0 = [[...opt]]
} hw_nextjs_match;

enum hw_nextjs_result {
	HW_NEXTJS_BAD_PATH = -2,
	HW_NEXTJS_ERROR = -1,
	HW_NEXTJS_NOT_FOUND = 0,
	HW_NEXTJS_STATIC = 1,
	HW_NEXTJS_DYNAMIC = 2
};

typedef struct hw_nextjs_app hw_nextjs_app;

// Detect whether `root` contains a Next.js `.next/` build directory (either `<root>/.next`
// or `<root>` itself when `BUILD_ID` + manifest/server/static exist).
// Returns 1 on detection (writing the resolved `.next` path into `next_dir_out` if non-NULL), 0 otherwise.
int hw_nextjs_detect_dir(const char *root, char *next_dir_out, size_t out_cap);

// Match a clean URL path (e.g. "/blog/hello") against a Next.js route pattern
// (e.g. "/blog/[slug]", "/docs/[...path]", "/shop/[[...cats]]").
// Returns 1 on match (filling `out` if non-NULL), 0 on mismatch.
int hw_nextjs_match_pattern(const char *pattern, const char *path, hw_nextjs_match *out);

// Create a Next.js app instance for `site_root`.
// `runtime_spec` may be NULL or "builtin" for the built-in C11 evaluator, a registered runtime
// name (via hw_js_runtime_register), or a `.so` path loaded via dlopen.
hw_nextjs_app *hw_nextjs_new(const char *site_root, const char *runtime_spec, char *err, size_t err_cap);
hw_nextjs_app *hw_nextjs_new_with_config(const char *site_root, const char *runtime_spec, const char *config_json,
                                         char *err, size_t err_cap);

// Create a Next.js app instance with an explicit hw_js_runtime_v1 vtable (e.g. mock or embedded plugin).
hw_nextjs_app *hw_nextjs_new_with_runtime(const char *site_root, const hw_js_runtime_v1 *rt, char *err, size_t err_cap);

void hw_nextjs_free(hw_nextjs_app *app);

// Attach holyWisp's C11 host services vtable (fetch, Redis, PG, crypto, KrunkNative RPC) to the runtime.
void hw_nextjs_set_host(hw_nextjs_app *app, const hw_js_host_v1 *host);

// Attach an HMR hub so atomic reloads broadcast full-site / module invalidation events.
void hw_nextjs_attach_hmr(hw_nextjs_app *app, struct hw_dev_hmr *hmr, const char *site_name);

// Atomically reload `.next/` manifests and BUILD_ID into a new refcounted generation snapshot.
// In-flight requests finish on the previous snapshot; new requests immediately see the new build.
// Returns 0 on success, -1 on error (keeping the previous snapshot active).
int hw_nextjs_reload(hw_nextjs_app *app, char *err, size_t err_cap);

// Notify the attached JS runtime to invalidate a single module (or NULL for all) on HMR.
int hw_nextjs_invalidate_module(hw_nextjs_app *app, const char *module_path);
int hw_nextjs_reload_bundles(hw_nextjs_app *app);

// Inspect current snapshot generation and BUILD_ID (thread-safe).
uint64_t hw_nextjs_generation(const hw_nextjs_app *app);
int hw_nextjs_build_id(const hw_nextjs_app *app, char *out, size_t cap);
const char *hw_nextjs_runtime_name(const hw_nextjs_app *app);

// Dispatch an HTTP request against the active Next.js snapshot.
// On HW_NEXTJS_STATIC, `static_out->fd` is opened and the caller must close it.
// On HW_NEXTJS_DYNAMIC, `resp_out` holds the rendered response (caller must hw_js_response_free()).
int hw_nextjs_handle_http(hw_nextjs_app *app, const hw_js_request *req, const char *accept_encoding,
                          struct hw_static_target *static_out, hw_js_response *resp_out, char *err, size_t err_cap);

// Incoming RFC 6455 server WebSocket dispatch into the JS runtime plugin.
int hw_nextjs_has_ws_support(const hw_nextjs_app *app);
int hw_nextjs_ws_open(hw_nextjs_app *app, uint64_t conn_id, const char *path, const char *query, const char *client_ip,
                      const hw_js_kv *headers, size_t header_count, char *err, size_t err_cap);
int hw_nextjs_ws_message(hw_nextjs_app *app, uint64_t conn_id, int is_binary, const uint8_t *data, size_t len,
                         char *err, size_t err_cap);
void hw_nextjs_ws_close(hw_nextjs_app *app, uint64_t conn_id, uint16_t code, const char *reason);

#endif
