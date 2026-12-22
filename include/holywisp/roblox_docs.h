/*
 * holywisp/roblox_docs.h - Pure C11 Roblox Creator Docs, Engine API-Dump, and Community Wiki
 * client, disk cache, MCP tool backend, and `holywisp roblox` CLI dispatcher.
 *
 * Uses runtime dlopen(libcurl) (no link-time third-party dependency), SHA-256 keyed atomic disk
 * cache with TTL and integrity verification, pinned Roblox-Client-Tracker API-Dump.json,
 * create.roblox.com/docs Markdown endpoints and sitemap, and roblox.fandom.com MediaWiki API.
 */
#ifndef HOLYWISP_ROBLOX_DOCS_H
#define HOLYWISP_ROBLOX_DOCS_H

#include "holywisp/buf.h"

#include <stddef.h>
#include <stdint.h>

#define HW_RBX_DOCS_API_DUMP_COMMIT  "b044d34a6e6a5e39fc524ae7ced86f0786fc6311"
#define HW_RBX_DOCS_API_DUMP_VERSION "0.751.0.7511598"
#define HW_RBX_DOCS_API_DUMP_URL \
	"https://raw.githubusercontent.com/MaximumADHD/Roblox-Client-Tracker/" HW_RBX_DOCS_API_DUMP_COMMIT "/API-Dump.json"
#define HW_RBX_DOCS_SITEMAP_URL "https://create.roblox.com/docs/sitemap.1.xml"
#define HW_RBX_DOCS_BASE_URL    "https://create.roblox.com/docs"
#define HW_RBX_DOCS_WIKI_API    "https://roblox.fandom.com/api.php"

#define HW_RBX_DOCS_TTL_API_DUMP_S 604800U
#define HW_RBX_DOCS_TTL_CREATOR_S  86400U
#define HW_RBX_DOCS_TTL_WIKI_S     21600U
#define HW_RBX_DOCS_TIMEOUT_MS     20000L
#define HW_RBX_DOCS_DUMP_TIMEOUT   45000L
#define HW_RBX_DOCS_DEFAULT_LIMIT  10
#define HW_RBX_DOCS_MAX_LIMIT      50
#define HW_RBX_DOCS_CACHE_KEY_LEN  96

typedef struct hw_rbx_docs_opts {
	const char *cache_dir;    // NULL -> $HOLYWISP_ROBLOX_DOCS_CACHE_DIR or $HOME/.cache/holywisp/roblox-docs
	const char *api_dump_url; // NULL -> $HOLYWISP_ROBLOX_API_DUMP_URL or HW_RBX_DOCS_API_DUMP_URL
	uint64_t ttl_s;           // 0 -> per-source default; UINT64_MAX -> never expire
	int no_cache;             // non-zero -> bypass cache read (still updates cache on fetch)
	long timeout_ms;          // <= 0 -> default timeout
} hw_rbx_docs_opts;

// Populate default options.
void hw_rbx_docs_opts_defaults(hw_rbx_docs_opts *opts);

// Pure URL construction helpers (tested without network).
// All return 0 on success and -1 on invalid input or buffer overflow.
int hw_rbx_docs_build_doc_url(const char *url_or_slug, char *out, size_t cap);
int hw_rbx_docs_build_class_doc_url(const char *class_name, char *out, size_t cap);
int hw_rbx_docs_build_datatype_doc_url(const char *type_name, char *out, size_t cap);
int hw_rbx_docs_build_enum_doc_url(const char *enum_name, char *out, size_t cap);
int hw_rbx_docs_build_wiki_search_url(const char *query, int limit, char *out, size_t cap);
int hw_rbx_docs_build_wiki_parse_url(const char *title, char *out, size_t cap);

// Derive a safe, traversal-free cache filename (<prefix>_<sha256_hex>.cache) for a request key.
int hw_rbx_docs_cache_key(const char *prefix, const char *key, char *out, size_t cap);

// Resolve the effective cache directory into `out`.
int hw_rbx_docs_resolve_cache_dir(const hw_rbx_docs_opts *opts, char *out, size_t cap);

// Disk cache primitives (atomic rename write, TTL expiry, and SHA-256 integrity verification).
// hw_rbx_docs_cache_read returns 1 on hit, 0 on miss/expired/corrupt, -1 on invalid args.
int hw_rbx_docs_cache_write(const char *cache_dir, const char *filename, const char *data, size_t len, uint64_t now_s);
int hw_rbx_docs_cache_read(const char *cache_dir, const char *filename, uint64_t ttl_s, uint64_t now_s, hw_buf *out);

// Pure fixture parsers (tested without network).
// When as_json != 0, writes compact JSON to `out`; otherwise writes human-readable text.
int hw_rbx_docs_parse_sitemap_search(const char *xml, const char *query, int limit, int as_json, hw_buf *out, char *err,
                                     size_t err_cap);
int hw_rbx_docs_parse_class_dump(const char *dump_json, const char *class_name, const char *doc_md,
                                 int include_inherited, int as_json, hw_buf *out, char *err, size_t err_cap);
int hw_rbx_docs_parse_enum_dump(const char *dump_json, const char *enum_name, const char *doc_md, int as_json,
                                hw_buf *out, char *err, size_t err_cap);
int hw_rbx_docs_parse_doc_md(const char *md, const char *url, int as_json, hw_buf *out, char *err, size_t err_cap);
int hw_rbx_docs_parse_wiki_search(const char *json, int limit, int as_json, hw_buf *out, char *err, size_t err_cap);
int hw_rbx_docs_parse_wiki_page(const char *json, int include_raw, int as_json, hw_buf *out, char *err, size_t err_cap);

// High-level operations (check cache, fetch via dlopen(libcurl), update cache, parse).
// Return 0 on success, -1 on error (with message in `err`).
int hw_rbx_docs_search(const hw_rbx_docs_opts *opts, const char *query, const char *source, int limit, int as_json,
                       hw_buf *out, char *err, size_t err_cap);
int hw_rbx_docs_class(const hw_rbx_docs_opts *opts, const char *class_name, int include_inherited, int as_json,
                      hw_buf *out, char *err, size_t err_cap);
int hw_rbx_docs_doc(const hw_rbx_docs_opts *opts, const char *url_or_slug, int as_json, hw_buf *out, char *err,
                    size_t err_cap);
int hw_rbx_docs_wiki(const hw_rbx_docs_opts *opts, const char *topic, int include_raw, int limit, int as_json,
                     hw_buf *out, char *err, size_t err_cap);
int hw_rbx_docs_enum(const hw_rbx_docs_opts *opts, const char *enum_name, int as_json, hw_buf *out, char *err,
                     size_t err_cap);

// CLI dispatcher for `holywisp roblox <search|class|doc|wiki|enum> ...`.
// Returns >= 0 (process exit code) when argv[1] is "roblox", or -1 otherwise.
int hw_rbx_docs_dispatch(int argc, char **argv);

#endif
