/*
 * server/site.h - declarative site/app mount ABI, vhost + route table, security header rules,
 * and native static / Astro / Vite SPA file host with precompressed sidecars (.zst/.br/.gz).
 */
#ifndef HOLYWISP_SERVER_SITE_H
#define HOLYWISP_SERVER_SITE_H

#include "holywisp/app.h"
#include "holywisp/filter.h"
#include "holywisp/server.h"

#include "upstream.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#define HW_SITE_MAX_ROUTES    64
#define HW_SITE_MAX_HEADERS   32
#define HW_SITE_MAX_DENY      16
#define HW_SITE_MAX_IP_ALLOWS 16

typedef struct hw_site_cidr {
	int family; // AF_INET or AF_INET6
	uint8_t addr[16];
	uint8_t prefix;
} hw_site_cidr;

struct sockaddr;

enum hw_site_mode {
	HW_SITE_AUTO = 0,
	HW_SITE_ASTRO,
	HW_SITE_SPA,
	HW_SITE_STATIC,
	HW_SITE_NEXTJS
};

struct hw_nextjs_app;
struct hw_dev_hmr;
struct hw_git_sync;
struct hw_worktree_watch;
struct hw_js_host_ctx;
struct hw_asset_cache;

enum hw_route_match {
	HW_ROUTE_PREFIX = 0,
	HW_ROUTE_EXACT,
	HW_ROUTE_GLOB
};

enum hw_route_action {
	HW_ACTION_STATIC = 0,
	HW_ACTION_WISP,
	HW_ACTION_PROXY,
	HW_ACTION_REDIRECT,
	HW_ACTION_STATUS,
	HW_ACTION_KRUNK_RAW_UDP
};

typedef struct hw_site_header {
	char name[64];
	char value[512];
} hw_site_header;

typedef struct hw_site_route {
	enum hw_route_match match;
	enum hw_route_action action;
	int status_code;
	char pattern[256];
	size_t pattern_len;
	char target[256];
	char proxy_path[256]; // optional URI prefix from `proxy_pass http://up/prefix/;`
	char cache_control[128];
	hw_site_header *headers; // heap-allocated location-level add_header entries (non-Cache-Control)
	int header_count;
	int etag_sha256; // 1 when `etag_sha256 on;` emits strong SHA-256 ETag instead of weak size-mtime
	int proxy_tls;
	char proxy_sni[256];
	hw_proxy_header proxy_headers[HW_UPSTREAM_MAX_HEADERS];
	int proxy_header_count;
	uint16_t raw_port_lo;
	uint16_t raw_port_hi;
	uint64_t client_max_body_size;
	int has_client_max_body_size;
} hw_site_route;

typedef struct hw_site {
	char name[64];
	hw_hostlist hosts;
	int catch_all; // 1 when "host = *" is set
	char root[512];
	int root_fd;         // open O_RDONLY | O_DIRECTORY | O_CLOEXEC fd for `root` when has_root_fd == 1
	uint8_t has_root_fd; // 1 when root_fd is owned by this hw_site (safe against zero-initialized structs)
	enum hw_site_mode mode_cfg;
	enum hw_site_mode mode; // resolved: NEXTJS, ASTRO, SPA or STATIC
	hw_site_route routes[HW_SITE_MAX_ROUTES];
	int route_count;
	// First-party security and CORS response header rules.
	char coop[64];
	char coep[64];
	char corp[64];
	char cors_origin[128];
	char cors_methods[128];
	char cors_headers[256];
	char hsts[128];
	char csp[512];
	char referrer_policy[64];
	char x_frame_options[64];
	char x_content_type_options[64];
	hw_site_header headers[HW_SITE_MAX_HEADERS];
	int header_count;
	char error_404[256];
	char cloaks_dir[512]; // optional per-host decoy directory (<cloaks_dir>/<host>/dist)
	char deny_globs[HW_SITE_MAX_DENY][128];
	int deny_glob_count;
	// Optional server-level IP CIDR ACL (`allow <cidr|all>;` / `deny all;`).
	hw_site_cidr ip_allows[HW_SITE_MAX_IP_ALLOWS];
	int ip_allow_count;
	int ip_deny_all;
	// Optional per-server `client_max_body_size` (0 = global HW_APP_MAX_BODY cap).
	uint64_t client_max_body_size;
	int has_client_max_body_size;
	// Optional native Holt client guard (`_cv` cookie v0x03, cover/gate) and Wisp /s/<ticket>.
	int holt_guard;
	char holt_guard_mount[128];
	char holt_guard_secret[256];
	int holt_wisp_ticket;
	int holt_wisp_check_ip;
	// Optional in-process Holt server-side content filter enforcement (`holt_filter on;`).
	int holt_filter;
	char holt_filter_vendor[64];
	// Optional transparent HTTP domains declared by this app manifest.
	hw_hostlist transparent_domains;
	// Declarative prebake pipeline fields (consumed by `holywisp bake`).
	char prebake_src[256];
	char prebake_cmd[512];
	char prebake_out[256];
	int prebake_lightningcss;
	int prebake_estrogen;
	int prebake_minify;
	int prebake_compress;
	// Mounted in-process C11 app modules (`use wispbaby;`, `use powermouse;`, `use estrogen_gate;`).
	hw_app_registry *apps;
	// Next.js backend runtime (`mode = nextjs` or auto-detected `.next/`), full-site HMR, and CI git-sync.
	char js_runtime[256];
	char pg_role[64];
	char pg_dsn[512];
	char secrets_file[512];
	uint32_t js_exec_timeout_ms;
	char js_ws_routes[8][128];
	int js_ws_route_count;
	int hmr_enabled;
	char git_sync_url[512];
	char git_sync_branch[128];
	char git_sync_secret[256];
	uint32_t git_sync_poll_s;
	struct hw_js_host_ctx *js_host;
	struct hw_nextjs_app *nextjs;
	struct hw_dev_hmr *hmr;
	struct hw_git_sync *git_sync;
} hw_site;

// Immutable, reference-counted table of loaded sites shared across workers without locks.
typedef struct hw_site_table {
	_Atomic int refs;
	hw_site *sites;
	int count;
	// Shared host Redis and Postgres pools borrowed by all mounted `site->apps` modules;
	// freed in hw_site_table_unref() AFTER every module's destroy() has run.
	hw_app_redis *shared_redis;
	hw_app_pg_pool *shared_pg;
	// Background worktree/bind-mount watcher owned by this table; stopped BEFORE site->nextjs/hmr free.
	struct hw_worktree_watch *watcher;
	// Shared JS host services context (fetch, Redis, PG, crypto, KrunkNative RPC).
	struct hw_js_host_ctx *js_host;
	// Sharded L1 in-memory static asset cache shared across workers (lazily created on first static hit).
	_Atomic(struct hw_asset_cache *) asset_cache;
} hw_site_table;

typedef struct hw_static_target {
	int status; // 200 or 404
	int fd;     // open read-only fd on success, -1 if no file body
	uint64_t size;
	int64_t mtime;
	char etag[80];
	char plain_path[4096]; // uncompressed file path when a precompressed sidecar (.zst/.br/.gz) is served
	const char *content_type;
	const char *content_encoding; // "zstd", "br", "gzip", or NULL
	const char *cache_control;
	int vary_encoding;
} hw_static_target;

// Detect Next.js vs Astro vs Vite/SPA vs plain static from a site root directory.
enum hw_site_mode hw_site_detect_mode(const char *root);

// Load all configured site-config files and site-dir/*.conf manifests. Returns an empty table when
// none are configured, or NULL with a message in err on parse/validation failure.
hw_site_table *hw_site_table_load(const hw_server_config *cfg, char *err, size_t err_cap);
// Load a single site manifest file into `out`. 0 on success, -1 with message in err.
int hw_site_load_file(const char *path, hw_site *out, char *err, size_t err_cap);
// Like hw_site_load_file, optionally allowing a missing `root` directory (used by `holywisp bake`
// before `prebake-cmd` creates `<prebake-out>/current`).
int hw_site_load_file_ex(const char *path, hw_site *out, int allow_missing_root, char *err, size_t err_cap);

// Initialize a site's isolated hw_js_host_ctx (Redis prefix, secrets file, PG role/DSN) and hw_nextjs_app.
int hw_site_init_nextjs(hw_site *site, hw_site_table *st, char *err, size_t err_cap);
void hw_site_table_unref(hw_site_table *t);
// Non-blocking unref for worker event-loop threads: offloads blocking teardown
// (app module destroy, watchers, DB pools) to a detached reaper thread when refs hit 0.
void hw_site_table_unref_async(hw_site_table *t);
// Lazily initialize and return the sharded L1 static asset cache owned by `t`.
struct hw_asset_cache *hw_site_table_asset_cache(hw_site_table *t);
// Canonical Accept-Encoding preference tag ("zbg", "bg", "g", "raw", ...) for L1 cache keys.
const char *hw_site_enc_pref(const char *accept_encoding);
// Start / stop background git_sync pollers and worktree watchers owned by a loaded site table.
void hw_site_table_start_watchers(hw_site_table *t);
void hw_site_table_stop_watchers(hw_site_table *t);

// Match a Host header value (optional :port stripped, case-insensitive) against the table.
// Exact/wildcard matches take priority over catch-all ("*") sites. NULL when no site matches.
const hw_site *hw_site_match_host(const hw_site_table *t, const char *host_hdr);
// Match a bare hostname (no port) against explicit non-catch-all site server_names only.
const hw_site *hw_site_match_explicit_host(const hw_site_table *t, const char *host, size_t host_len);

// Match a request target (query string stripped) against a site's ordered route list.
// NULL when no explicit route matches.
const hw_site_route *hw_site_match_route(const hw_site *site, const char *req_target);

// Portable O(N*M) bounded glob matcher supporting '*' and '?'. Returns 1 on match, 0 otherwise.
int hw_site_glob_match(const char *pattern, const char *str);

// Parse an IPv4/IPv6 address or CIDR block (e.g. "172.16.8.0/24", "fd4a::/64"). 0 on success.
int hw_site_parse_cidr(const char *s, hw_site_cidr *out);
// Return 1 if `peer` is permitted by `site`'s allow/deny ACL, 0 if denied.
int hw_site_ip_allowed(const hw_site *site, const struct sockaddr *peer);

// MIME type for a filename or path based on its extension.
const char *hw_mime_type(const char *path);

// Resolve a static/Astro/SPA file under `site->root` (or `subroot` if non-empty), negotiating
// precompressed .zst/.br/.gz sidecars from `accept_encoding`. Returns 0 with `out->fd` opened
// (or -1 for a plain 404 with no 404.html), or -1 on invalid path (400 Bad Request).
int hw_site_resolve_file(const hw_site *site, const char *subroot, const char *req_target, const char *accept_encoding,
                         const char *cache_override, hw_static_target *out);
// Compute (and cache by dev/ino/size/mtime) a strong SHA-256 ETag `"<64-hex>"` for an open static target.
void hw_static_apply_sha256_etag(hw_static_target *target);

// Check whether an If-None-Match header value matches `etag` (weak comparison per RFC 9110).
int hw_etag_matches(const char *if_none_match, const char *etag);

// Parse a single HTTP "Range: bytes=..." header against a file of `total` bytes.
// Returns 1 on a valid satisfiable range (filling *start and *end inclusive), 0 when the header
// is absent/ignored (non-bytes or multi-range), or -1 when unsatisfiable (416).
int hw_parse_byte_range(const char *range_hdr, uint64_t total, uint64_t *start, uint64_t *end);

// Resolve Access-Control-Allow-Origin for `req_origin` against `site->cors_origin`
// ("reflect", space-separated origin allowlist, or single literal). Sets *need_vary = 1
// when the value depends on the request Origin.
const char *hw_site_resolve_cors_origin(const hw_site *site, const char *req_origin, int *need_vary);

// Returns 1 when `site->cors_origin` varies by request Origin ("reflect" or multi-origin allowlist).
int hw_site_cors_varies(const hw_site *site);

// Format a site's configured security, CORS and custom response headers into `buf`.
// Returns bytes written (always NUL-terminated when cap > 0).
size_t hw_site_format_headers(const hw_site *site, const char *req_origin, int is_preflight, char *buf, size_t cap);

// Format a site's headers merged with optional route-level add_header entries.
// Route-level entries supplement and override site-level headers of the same name.
size_t hw_site_format_headers_for_route(const hw_site *site, const hw_site_route *route, const char *req_origin,
                                        int is_preflight, char *buf, size_t cap);

// Returns 1 when `route` defines a non-empty location-level add_header matching `name` (case-insensitive).
int hw_site_route_has_header(const hw_site_route *route, const char *name);

// Expand Nginx-style variables ($host, $http_host, $request_uri, $uri, $args, $is_args, $scheme)
// in a redirect target template. Returns 0 on success, -1 on overflow, invalid args, or CR/LF.
int hw_site_expand_redirect(const char *tmpl, const char *host, const char *request_uri, const char *scheme, char *out,
                            size_t out_cap);

#endif
