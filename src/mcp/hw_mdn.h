/*
 * src/mcp/hw_mdn.h - Pure C11 MDN Web Docs & Browser Compatibility Data client, disk cache,
 * MCP tool backend, and `holywisp mdn` CLI dispatcher.
 *
 * Uses runtime dlopen(libcurl) (no link-time third-party dependency), SHA-256 keyed disk cache
 * with TTL and corruption detection, and per-feature/per-API BCD lookups (never fetches the
 * full 20 MB data.json bundle).
 */
#ifndef HOLYWISP_HW_MDN_H
#define HOLYWISP_HW_MDN_H

#include "holywisp/buf.h"

#include <stddef.h>
#include <stdint.h>

#define HW_MDN_DEFAULT_TTL_S      86400U
#define HW_MDN_DEFAULT_TIMEOUT_MS 15000L
#define HW_MDN_DEFAULT_LIMIT      10
#define HW_MDN_MAX_LIMIT          50
#define HW_MDN_CACHE_KEY_LEN      80

typedef struct hw_mdn_opts {
	const char *cache_dir; // NULL -> $HOLYWISP_MDN_CACHE_DIR or $HOME/.cache/holywisp/mdn
	uint64_t ttl_s;        // 0 -> default (86400s); UINT64_MAX -> never expire
	int no_cache;          // non-zero -> bypass cache read (still refreshes cache on fetch)
	long timeout_ms;       // <= 0 -> default (15000ms)
} hw_mdn_opts;

// Populate default options.
void hw_mdn_opts_defaults(hw_mdn_opts *opts);

// Pure URL construction helpers (tested without network).
// All return 0 on success and -1 on invalid input or buffer overflow.
int hw_mdn_build_search_url(const char *query, int limit, const char *locale, char *out, size_t cap);
int hw_mdn_build_doc_url(const char *url_or_slug, const char *locale, char *out, size_t cap);
int hw_mdn_build_interface_url(const char *api_name, const char *locale, char *out, size_t cap);

// Build primary (bcd.developer.mozilla.org) and raw GitHub per-API/per-feature fallback URLs
// for a BCD query (api level, feature level, or member level). Also outputs the normalized
// dotted BCD key (e.g. "Response.json" -> "api.Response.json") and optional member path within
// the raw GitHub JSON file. Never produces the monolithic data.json URL.
int hw_mdn_build_bcd_urls(const char *feature, char *norm_key, size_t norm_cap, char *primary_url, size_t primary_cap,
                          char *raw_url, size_t raw_cap, char *member_path, size_t member_cap);

// Derive a safe, traversal-free cache filename (<prefix>_<sha256_hex>.cache) for a request key.
int hw_mdn_cache_key(const char *prefix, const char *key, char *out, size_t cap);

// Resolve the effective cache directory into `out`.
int hw_mdn_resolve_cache_dir(const hw_mdn_opts *opts, char *out, size_t cap);

// Disk cache primitives (atomic write, TTL expiry, and SHA-256 integrity verification).
// hw_mdn_cache_read returns 1 on hit, 0 on miss/expired/corrupt, -1 on invalid args.
int hw_mdn_cache_write(const char *cache_dir, const char *filename, const char *data, size_t len, uint64_t now_s);
int hw_mdn_cache_read(const char *cache_dir, const char *filename, uint64_t ttl_s, uint64_t now_s, hw_buf *out);

// Pure JSON fixture parsers (tested without network).
// When as_json != 0, writes compact JSON to `out`; otherwise writes human-readable text.
int hw_mdn_parse_search_json(const char *json, int limit, int as_json, hw_buf *out, char *err, size_t err_cap);
int hw_mdn_parse_doc_json(const char *json, int as_json, hw_buf *out, char *err, size_t err_cap);
int hw_mdn_parse_compat_json(const char *json, const char *query, const char *member_path, int as_json, hw_buf *out,
                             char *err, size_t err_cap);
int hw_mdn_parse_interface_json(const char *json, const char *api_name, int as_json, hw_buf *out, char *err,
                                size_t err_cap);

// High-level operations (check cache, fetch via dlopen(libcurl), update cache, parse).
// Return 0 on success, -1 on error (with message in `err`).
int hw_mdn_search(const hw_mdn_opts *opts, const char *query, int limit, const char *locale, int as_json, hw_buf *out,
                  char *err, size_t err_cap);
int hw_mdn_doc(const hw_mdn_opts *opts, const char *url_or_slug, const char *locale, int as_json, hw_buf *out,
               char *err, size_t err_cap);
int hw_mdn_compat(const hw_mdn_opts *opts, const char *feature, int as_json, hw_buf *out, char *err, size_t err_cap);
int hw_mdn_interface(const hw_mdn_opts *opts, const char *api_name, const char *locale, int as_json, hw_buf *out,
                     char *err, size_t err_cap);

// CLI dispatcher for `holywisp mdn <search|doc|compat|interface> ...`.
// Returns >= 0 (process exit code) when argv[1] is "mdn", or -1 otherwise.
int hw_mdn_dispatch(int argc, char **argv);

#endif
