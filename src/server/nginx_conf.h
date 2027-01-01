/*
 * server/nginx_conf.h - OpenResty / Nginx config tokenizer, recursive-descent parser,
 * first-class holyWisp site/wisp/redis_ssl directives, and compiler into hw_site_table +
 * hw_upstream_table.
 */
#ifndef HOLYWISP_SERVER_NGINX_CONF_H
#define HOLYWISP_SERVER_NGINX_CONF_H

#include "site.h"
#include "upstream.h"
#include "worktree_watch.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define HW_NGINX_MAX_INCLUDE_DEPTH 8
#define HW_NGINX_MAX_LISTENS       16
#define HW_NGINX_MAX_SERVER_NAMES  HW_MAX_FILTER_HOSTS
#define HW_NGINX_MAX_ERROR_PAGES   16
#define HW_NGINX_MAX_REWRITES      16
#define HW_NGINX_MAX_TRY_FILES     8
#define HW_NGINX_MAX_MAP_ENTRIES   64
#define HW_NGINX_MAX_MAPS          32
#define HW_NGINX_MAX_LIMIT_ZONES   32
#define HW_NGINX_MAX_LUA_HOOKS     64
#define HW_NGINX_MAX_WISP_MOUNTS   16

enum hw_lua_hook_flags {
	HW_LUA_HOOK_NONE = 0,
	HW_LUA_HOOK_AUTO_SSL = 1u << 0,
	HW_LUA_HOOK_BYOD = 1u << 1,
	HW_LUA_HOOK_RATE_LIMIT = 1u << 2,
	HW_LUA_HOOK_CONTENT = 1u << 3,
	HW_LUA_HOOK_ACCESS = 1u << 4,
	HW_LUA_HOOK_HEADER = 1u << 5,
	HW_LUA_HOOK_BODY = 1u << 6,
	HW_LUA_HOOK_LOG = 1u << 7,
	HW_LUA_HOOK_INIT = 1u << 8,
	HW_LUA_HOOK_REWRITE = 1u << 9,
	HW_LUA_HOOK_BALANCER = 1u << 10
};

typedef struct hw_lua_hook_record {
	char directive[64];
	char context[64];
	int line;
	unsigned flags; // bitmask of enum hw_lua_hook_flags
} hw_lua_hook_record;

typedef struct hw_nginx_listen {
	char addr[128];
	uint16_t port;
	int ssl;
	int http2;
	int quic;
	int reuseport;
	int default_server;
} hw_nginx_listen;

enum hw_nginx_name_kind {
	HW_SNAME_EXACT = 0,
	HW_SNAME_WILD_PREFIX, // *.example.com or .example.com
	HW_SNAME_WILD_SUFFIX, // example.*
	HW_SNAME_REGEX,       // ~pattern
	HW_SNAME_REGEX_ICASE, // ~*pattern
	HW_SNAME_CATCH_ALL    // _ or *
};

typedef struct hw_nginx_server_name {
	enum hw_nginx_name_kind kind;
	char raw[256];
	char pattern[256];
} hw_nginx_server_name;

typedef struct hw_nginx_header {
	char name[64];
	char value[512];
	int always;
} hw_nginx_header;

typedef struct hw_nginx_error_page {
	int code;
	char uri[256];
} hw_nginx_error_page;

enum hw_nginx_rewrite_flag {
	HW_REWRITE_NONE = 0,
	HW_REWRITE_LAST,
	HW_REWRITE_BREAK,
	HW_REWRITE_REDIRECT,
	HW_REWRITE_PERMANENT
};

typedef struct hw_nginx_rewrite {
	char regex[256];
	char replacement[256];
	enum hw_nginx_rewrite_flag flag;
} hw_nginx_rewrite;

typedef struct hw_nginx_limit_zone {
	char key[64];
	char name[64];
	uint64_t size_bytes;
	double rate_per_sec;
	char rate_raw[32];
} hw_nginx_limit_zone;

typedef struct hw_nginx_limit_req {
	char zone[64];
	int burst;
	int nodelay;
	int delay;
} hw_nginx_limit_req;

typedef struct hw_nginx_map_entry {
	char key[256];
	char value[256];
	int is_regex;
	int caseless;
} hw_nginx_map_entry;

typedef struct hw_nginx_map {
	char src_var[64];
	char dst_var[64];
	char default_val[256];
	hw_nginx_map_entry entries[HW_NGINX_MAX_MAP_ENTRIES];
	int entry_count;
} hw_nginx_map;

// First-class `redis_ssl { ... }` directive.
typedef struct hw_nginx_redis_ssl {
	int enabled;
	char url[256];
	char key_prefix[128];
	char pubsub[128];
	int acme;
	char acme_directory[256];
	char acme_email[128];
} hw_nginx_redis_ssl;

// First-class `wisp <path> { ... }` directive.
typedef struct hw_nginx_wisp {
	char path[256];
	char protocols[128];
	int webrtc_fallback;
	int x_real_ip;
	char egress[128];
	int transparent_http;
	char domains[512];
	char backend[256];
	char flood_opts[256];
	char reputation_opts[256];
	uint64_t bandwidth_per_ip;
	char krunk_udp[128];
} hw_nginx_wisp;

// First-class `site <root_path_or_git_url> [options...] { ... }` directive.
typedef struct hw_nginx_site_spec {
	int configured;
	char root[512];
	char preset[32]; // auto, astro, vite-spa, static, singlefile, nextjs
	char git_url[512];
	char git_branch[128];
	char git_webhook_secret[256];
	uint32_t git_interval_s;
	int prebake_astro;
	int prebake_lightningcss;
	int prebake_minify;
	char prebake_estrogen[256];
	char prebake_precompress[128];
	int safari_compat;
} hw_nginx_site_spec;

enum hw_nginx_loc_match {
	HW_LOC_PREFIX = 0,  // location /foo
	HW_LOC_EXACT,       // location = /foo
	HW_LOC_PREFIX_STOP, // location ^~ /foo
	HW_LOC_REGEX,       // location ~ pat
	HW_LOC_REGEX_ICASE  // location ~* pat
};

typedef struct hw_nginx_location {
	enum hw_nginx_loc_match match;
	char pattern[256];
	char proxy_pass[256];
	char proxy_upstream[128]; // extracted upstream name or host:port from proxy_pass
	char proxy_path[256];     // optional path suffix from proxy_pass
	char proxy_ssl_name[256]; // optional SNI hostname for https:// upstreams
	char proxy_http_version[16];
	int proxy_buffering; // 1 = on (default), 0 = off
	hw_proxy_header proxy_headers[HW_UPSTREAM_MAX_HEADERS];
	int proxy_header_count;
	hw_nginx_header add_headers[HW_SITE_MAX_HEADERS];
	int add_header_count;
	int has_return;
	int return_code;
	char return_body[512];
	hw_nginx_rewrite rewrites[HW_NGINX_MAX_REWRITES];
	int rewrite_count;
	char try_files[HW_NGINX_MAX_TRY_FILES][256];
	int try_file_count;
	char root[512];
	char alias[512];
	int has_limit_req;
	hw_nginx_limit_req limit_req;
	uint64_t client_max_body_size;
	int has_client_max_body_size;
	int is_wisp;
	hw_nginx_wisp wisp;
	unsigned lua_hooks;
	int etag_sha256; // 1 when `etag_sha256 on;` is set in this location block
} hw_nginx_location;

typedef struct hw_nginx_use {
	char name[64];
	char arg[1024];
} hw_nginx_use;

typedef struct hw_nginx_krunk_raw_udp {
	int enabled;
	char path[128];
	char host[64];
	uint16_t port_lo;
	uint16_t port_hi;
} hw_nginx_krunk_raw_udp;

#define HW_NGINX_MAX_USES    16
#define HW_NGINX_MAX_WATCHES 8

typedef struct hw_nginx_server {
	hw_nginx_listen listens[HW_NGINX_MAX_LISTENS];
	int listen_count;
	int default_server;
	hw_nginx_server_name *names;
	int name_count;
	int name_cap;
	char root[512];
	char ssl_certificate[512];
	char ssl_certificate_key[512];
	hw_nginx_error_page error_pages[HW_NGINX_MAX_ERROR_PAGES];
	int error_page_count;
	uint64_t client_max_body_size;
	int has_client_max_body_size;
	hw_nginx_header add_headers[HW_SITE_MAX_HEADERS];
	int add_header_count;
	int has_return;
	int return_code;
	char return_body[512];
	hw_nginx_rewrite rewrites[HW_NGINX_MAX_REWRITES];
	int rewrite_count;
	hw_nginx_location *locations;
	int location_count;
	int location_cap;
	// First-class holyWisp extensions inside server {}.
	hw_nginx_redis_ssl redis_ssl;
	hw_nginx_site_spec site_spec;
	hw_nginx_wisp wisps[HW_NGINX_MAX_WISP_MOUNTS];
	int wisp_count;
	hw_nginx_use uses[HW_NGINX_MAX_USES];
	int use_count;
	hw_watch_target_cfg watches[HW_NGINX_MAX_WATCHES];
	int watch_count;
	hw_nginx_krunk_raw_udp krunk_raw_udp;
	int coop_coep;
	int cors_enabled;
	char cors_origin[128];
	int safari_compat;
	int reviq;
	char js_runtime[256];
	char pg_role[64];
	char pg_dsn[512];
	char secrets_file[512];
	uint32_t js_exec_timeout_ms;
	char js_ws_routes[8][128];
	int js_ws_route_count;
	char stomp_edge_so[256];
	unsigned lua_hooks;
	hw_site_cidr ip_allows[HW_SITE_MAX_IP_ALLOWS];
	int ip_allow_count;
	int ip_deny_all;
	int holt_guard;
	char holt_guard_mount[128];
	char holt_guard_secret[256];
	int holt_wisp_ticket;
	int holt_wisp_check_ip;
	int holt_filter;
	char holt_filter_vendor[64];
} hw_nginx_server;

typedef struct hw_nginx_config {
	hw_nginx_server *servers;
	int server_count;
	int server_cap;
	hw_nginx_map maps[HW_NGINX_MAX_MAPS];
	int map_count;
	hw_nginx_limit_zone limit_zones[HW_NGINX_MAX_LIMIT_ZONES];
	int limit_zone_count;
	hw_lua_hook_record lua_hooks[HW_NGINX_MAX_LUA_HOOKS];
	int lua_hook_count;
	unsigned lua_hook_mask;
	hw_nginx_redis_ssl redis_ssl;
	char pg_dsn[512];
	char redis_url[512];
	uint64_t client_max_body_size;
	int has_client_max_body_size;
	hw_nginx_header http_headers[HW_SITE_MAX_HEADERS];
	int http_header_count;
	// Compiled runtime tables compatible with site.h and upstream.h.
	hw_site_table *sites;
	hw_upstream_table *upstreams;
	// Paths watched for SIGHUP reload change detection (main config, includes, glob dirs, TLS certs).
	char **watched_paths;
	int watched_path_count;
	int watched_path_cap;
} hw_nginx_config;

// Load and parse an OpenResty/Nginx config file (resolving includes up to depth 8) and compile
// server {} blocks into `sites` and upstream {} blocks into `upstreams`.
// Returns NULL with a file:line message in `err` on failure.
hw_nginx_config *hw_nginx_config_load_file(const char *path, char *err, size_t err_cap);
// Like hw_nginx_config_load_file, but when `check_only` is non-zero skips runtime side effects
// (Redis/PG pools, watchers, Next.js, and app module init()) while still validating syntax,
// routes, and `.so` app module ABI headers.
hw_nginx_config *hw_nginx_config_load_file_ex(const char *path, int check_only, char *err, size_t err_cap);

// Parse an OpenResty/Nginx config directly from a NUL-terminated string. `base_dir` is used to
// resolve relative `include` paths (may be NULL for current directory).
hw_nginx_config *hw_nginx_config_parse_str(const char *src, const char *virtual_path, const char *base_dir, char *err,
                                           size_t err_cap);
hw_nginx_config *hw_nginx_config_parse_str_ex(const char *src, const char *virtual_path, const char *base_dir,
                                              int check_only, char *err, size_t err_cap);

void hw_nginx_config_free(hw_nginx_config *cfg);

// Match a Host header (optional :port stripped) and optional listener port (0 = any) against
// parsed servers using Nginx server_name precedence: exact > *.wild > wild.* > ~regex > default_server.
const hw_nginx_server *hw_nginx_match_server(const hw_nginx_config *cfg, const char *host_hdr, uint16_t port);

// Match a request target (query string stripped) against a server's locations using Nginx priority:
// = exact > longest prefix (^~ stops regex) > first ~ / ~* regex in config order > longest prefix.
const hw_nginx_location *hw_nginx_match_location(const hw_nginx_server *srv, const char *req_target);

// Evaluate a parsed `map` block against `input`. Returns the matched value or `m->default_val`.
const char *hw_nginx_map_eval(const hw_nginx_map *m, const char *input);

// Portable bounded regex match (supports ^, $, ., *, +, ?, character classes, (a|b), \d/\w/\s).
int hw_nginx_regex_match(const char *pattern, const char *text, int caseless);

// Dump the effective merged configuration (for `holywisp -T`).
void hw_nginx_dump(const hw_nginx_config *cfg, FILE *out);

#endif
