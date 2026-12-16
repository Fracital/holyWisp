/*
 * holywisp/js_runtime.h - Pluggable JS Runtime ABI (v1) for native Next.js SSR & API routes.
 *
 * Core holyWisp stays pure C11 without statically linking V8. Out of the box, a lightweight
 * built-in C11 evaluator handles static/ISR/template SSR and JSON API routes with zero Node
 * processes. Heavy apps that require full V8 JIT execution can plug in a shared library
 * (e.g. libhw_v8.so) exporting `hw_js_runtime_v1_entry()` via dlopen.
 */
#ifndef HOLYWISP_JS_RUNTIME_H
#define HOLYWISP_JS_RUNTIME_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_JS_RUNTIME_ABI_VERSION  1U
#define HW_JS_RUNTIME_ENTRY_SYMBOL "hw_js_runtime_v1_entry"

#define HW_JS_MAX_HEADERS     32
#define HW_JS_MAX_PARAMS      16
#define HW_JS_INLINE_BODY_CAP 512

typedef struct hw_js_kv {
	const char *key;
	const char *value;
} hw_js_kv;

typedef struct hw_js_hdr {
	char name[64];
	char value[512];
} hw_js_hdr;

typedef struct hw_js_request {
	const char *method;        // HTTP method (GET, POST, ...)
	const char *path;          // Decoded request path (e.g. "/blog/hello")
	const char *query;         // Raw query string without '?', or NULL
	const char *route_pattern; // Matched route pattern (e.g. "/blog/[slug]")
	const char *module_path;   // Path to .next/server/... module file (may be NULL)
	const char *build_id;      // Active .next/BUILD_ID string (may be NULL)
	const char *host;          // Host header value (may be NULL)
	const char *client_ip;     // Verified client IP (may be NULL)
	const hw_js_kv *headers;
	size_t header_count;
	const hw_js_kv *params;    // Captured dynamic route parameters
	size_t param_count;
	const uint8_t *body;
	size_t body_len;
	int is_rsc;                // 1 when RSC: 1 header or _rsc query is present
} hw_js_request;

typedef struct hw_js_response {
	int status;
	char content_type[128];
	char cache_control[128];
	hw_js_hdr extra_headers[HW_JS_MAX_HEADERS];
	size_t extra_header_count;
	uint8_t *body;
	size_t body_len;
	size_t body_cap;
	uint8_t inline_body[HW_JS_INLINE_BODY_CAP];
} hw_js_response;

/*
 * Pluggable JS runtime vtable (ABI v1).
 *
 * All callbacks except `invalidate_module` are required for a runtime to be valid.
 * `render_ssr` and `exec_api` return:
 *   1  if the runtime produced a response in `resp`,
 *   0  to decline and let the caller fall back (e.g. to static/404),
 *  -1  on internal error (message written to `err`).
 */
typedef struct hw_js_runtime_v1 {
	uint32_t abi_version; // Must equal HW_JS_RUNTIME_ABI_VERSION
	const char *name;     // Runtime identifier, e.g. "builtin-c11", "v8"

	void *(*create)(const char *site_root, const char *config_json, char *err, size_t err_cap);
	void (*destroy)(void *ctx);

	int (*render_ssr)(void *ctx, const hw_js_request *req, hw_js_response *resp, char *err, size_t err_cap);
	int (*exec_api)(void *ctx, const hw_js_request *req, hw_js_response *resp, char *err, size_t err_cap);

	// Optional: invalidate a compiled module on HMR or reload.
	// When `module_path` is NULL, invalidate all cached modules for `generation`.
	int (*invalidate_module)(void *ctx, const char *module_path, uint64_t generation);
} hw_js_runtime_v1;

// Dynamic plugin (.so) entry point signature:
//   const hw_js_runtime_v1 *hw_js_runtime_v1_entry(void);
typedef const hw_js_runtime_v1 *(*hw_js_runtime_entry_fn)(void);

// ---- Response helpers -------------------------------------------------------------------------

void hw_js_response_init(hw_js_response *resp);
void hw_js_response_free(hw_js_response *resp);
int hw_js_response_set_body(hw_js_response *resp, const void *data, size_t len);
int hw_js_response_add_header(hw_js_response *resp, const char *name, const char *value);

// ---- Built-in runtime, in-process registry, and dlopen plugin loader --------------------------

// Return the built-in zero-Node C11 SSR/API runtime vtable.
const hw_js_runtime_v1 *hw_js_runtime_builtin(void);

// Register a compiled-in or mock runtime vtable by name (thread-safe).
// Returns 0 on success, -1 if invalid ABI version, duplicate, or registry full.
int hw_js_runtime_register(const hw_js_runtime_v1 *rt);

// Unregister a previously registered runtime by name (for tests/teardown).
void hw_js_runtime_unregister(const char *name);

// Look up a registered runtime by name ("builtin" / "builtin-c11" returns the built-in runtime).
const hw_js_runtime_v1 *hw_js_runtime_find(const char *name);

// Dynamic plugin handle wrapping a dlopen'd shared library (e.g. libhw_v8.so).
typedef struct hw_js_plugin hw_js_plugin;

hw_js_plugin *hw_js_plugin_load(const char *so_path, char *err, size_t err_cap);
const hw_js_runtime_v1 *hw_js_plugin_vtable(const hw_js_plugin *p);
void hw_js_plugin_unload(hw_js_plugin *p);

#ifdef __cplusplus
}
#endif

#endif
