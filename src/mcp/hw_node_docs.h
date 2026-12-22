/*
 * src/mcp/hw_node_docs.h - Pure C11 version-aware Node.js documentation client,
 * SHA-256 keyed per-version disk cache, search indexer, API section extractor,
 * cross-version diff engine, MCP backend, and `holywisp node-docs` CLI dispatcher.
 *
 * Fetches on demand from official nodejs.org release and per-version doc endpoints
 * using runtime dlopen(libcurl) with zero link-time third-party dependencies.
 */
#ifndef HOLYWISP_HW_NODE_DOCS_H
#define HOLYWISP_HW_NODE_DOCS_H

#include "holywisp/buf.h"

#include <stddef.h>
#include <stdint.h>

#define HW_NODE_DOCS_DEFAULT_TTL_S      86400U
#define HW_NODE_DOCS_INDEX_TTL_S        21600U
#define HW_NODE_DOCS_DEFAULT_TIMEOUT_MS 15000L
#define HW_NODE_DOCS_DEFAULT_LIMIT      10
#define HW_NODE_DOCS_MAX_LIMIT          50
#define HW_NODE_DOCS_DEFAULT_MAX_PAGES  12
#define HW_NODE_DOCS_MAX_PAGES          30
#define HW_NODE_DOCS_DEFAULT_MAX_CHARS  16000
#define HW_NODE_DOCS_MAX_CHARS          65536
#define HW_NODE_DOCS_CACHE_KEY_LEN      80

typedef struct hw_node_docs_opts {
	const char *cache_dir; // NULL -> $HOLYWISP_NODE_DOCS_CACHE_DIR or $HOME/.cache/holywisp/node-docs
	uint64_t ttl_s;        // 0 -> default (86400s for docs, 21600s for dist index); UINT64_MAX -> never expire
	int no_cache;          // non-zero -> bypass cache read (still refreshes cache on fetch)
	long timeout_ms;       // <= 0 -> default (15000ms)
} hw_node_docs_opts;

typedef struct hw_node_release {
	char version[48];
	char date[24];
	char lts[48];
	char v8[32];
	char npm[32];
	int is_lts;
	int is_prerelease;
	int security;
	int major;
	int minor;
	int patch;
} hw_node_release;

// Populate default options.
void hw_node_docs_opts_defaults(hw_node_docs_opts *opts);

// Derive a safe, traversal-free cache filename (<prefix>_<sha256_hex>.cache) for a request key.
int hw_node_docs_cache_key(const char *prefix, const char *key, char *out, size_t cap);

// Resolve the effective root cache directory (or per-version subdirectory when version != NULL).
int hw_node_docs_resolve_cache_dir(const hw_node_docs_opts *opts, const char *version, char *out, size_t cap);

// Disk cache primitives (atomic write, TTL expiry, and SHA-256 integrity verification).
// hw_node_docs_cache_read returns 1 on hit, 0 on miss/expired/corrupt, -1 on invalid args.
int hw_node_docs_cache_write(const char *cache_dir, const char *filename, const char *data, size_t len, uint64_t now_s);
int hw_node_docs_cache_read(const char *cache_dir, const char *filename, uint64_t ttl_s, uint64_t now_s, hw_buf *out);

// Pure URL and path normalization helpers (tested without network).
int hw_node_docs_normalize_path(const char *raw_path, char *out, size_t cap);
int hw_node_docs_normalize_module(const char *raw_module, char *out, size_t cap);
int hw_node_docs_build_doc_url(const char *concrete_version, const char *norm_path, char *out, size_t cap);
int hw_node_docs_build_api_json_url(const char *concrete_version, const char *module_name, char *out, size_t cap);

// Pure parsers and offline helpers (tested without network).
int hw_node_docs_parse_dist_index(const char *json, hw_node_release *out, size_t max_items, size_t *count_out);
int hw_node_docs_resolve_version_from_list(const hw_node_release *list, size_t count, const char *spec,
                                           hw_node_release *matched, char *err, size_t err_cap);
int hw_node_docs_extract_html_text(const char *html, char *title_out, size_t title_cap, hw_buf *text_out);
int hw_node_docs_parse_api_json_summary(const char *json, const char *version, const char *module_name, const char *url,
                                        int cached, int as_json, hw_buf *out, char *err, size_t err_cap);
int hw_node_docs_diff_api_json(const char *json_a, const char *ver_a, const char *json_b, const char *ver_b,
                               const char *module_name, int as_json, hw_buf *out, char *err, size_t err_cap);

// High-level operations (check cache, fetch via dlopen(libcurl), update cache, parse).
// Return 0 on success, -1 on error (with message in `err`).
int hw_node_docs_versions(const hw_node_docs_opts *opts, int major_filter, int lts_only, int limit, int as_json,
                          hw_buf *out, char *err, size_t err_cap);
int hw_node_docs_get(const hw_node_docs_opts *opts, const char *version_spec, const char *path, int max_chars,
                     int as_json, hw_buf *out, char *err, size_t err_cap);
int hw_node_docs_api_section(const hw_node_docs_opts *opts, const char *version_spec, const char *module_name,
                             int as_json, hw_buf *out, char *err, size_t err_cap);
int hw_node_docs_diff(const hw_node_docs_opts *opts, const char *version_a, const char *version_b, const char *path,
                      int as_json, hw_buf *out, char *err, size_t err_cap);
int hw_node_docs_search(const hw_node_docs_opts *opts, const char *query, const char *version_spec, int limit,
                        int max_pages, int as_json, hw_buf *out, char *err, size_t err_cap);

// CLI dispatcher for `holywisp node-docs <search|get|versions|api-section|diff> ...`.
// Returns >= 0 (process exit code) when argv[1] is "node-docs", or -1 otherwise.
int hw_node_docs_dispatch(int argc, char **argv);

#endif
