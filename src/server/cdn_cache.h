/*
 * server/cdn_cache.h - First-party CDN cache engine with Vary-aware keying, surrogate-key
 * (X-Tags / Cache-Tag / Surrogate-Key) inverted indexing and instant purge, ETag / Last-Modified
 * conditional validation, stale-while-revalidate, and zero-copy 206 Partial Content slicing.
 *
 * Thread safety: all hw_cdn_cache_* functions are safe to call concurrently from any worker thread.
 * Returned hw_cdn_entry pointers are immutable after insertion and refcounted; callers read them
 * without holding the cache mutex and release them with hw_cdn_entry_unref().
 */
#ifndef HOLYWISP_SERVER_CDN_CACHE_H
#define HOLYWISP_SERVER_CDN_CACHE_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#define HW_CDN_MAX_TAGS        16
#define HW_CDN_TAG_MAX         64
#define HW_CDN_DEFAULT_BYTES   (64u * 1024u * 1024u)
#define HW_CDN_DEFAULT_ENTRIES 4096u

enum hw_cdn_status {
	HW_CDN_MISS = 0,
	HW_CDN_HIT,
	HW_CDN_STALE,
	HW_CDN_REVALIDATED,
	HW_CDN_BYPASS
};

typedef struct hw_cdn_key {
	const char *host;
	const char *path;
	const char *encoding;        // NULL or "" -> "identity"; else "identity", "gzip", "br", "zstd"
	const char *vary_origin_val; // NULL or "" when response does not vary on Origin
} hw_cdn_key;

typedef struct hw_cdn_entry {
	_Atomic int refs;
	uint8_t *body;
	size_t body_len;
	int status;
	char content_type[128];
	char content_encoding[16];
	char etag[96];
	int64_t last_modified; // Unix epoch seconds
	char cache_control[192];
	char vary[128];
	char tags[HW_CDN_MAX_TAGS][HW_CDN_TAG_MAX];
	int tag_count;
	uint64_t expires_ms;
	uint64_t stale_until_ms;
} hw_cdn_entry;

typedef struct hw_cdn_put_opts {
	const uint8_t *body;
	size_t body_len;
	int status;
	const char *content_type;
	const char *content_encoding;
	const char *etag;
	int64_t last_modified;
	const char *cache_control;
	const char *vary;
	const char *tags_hdr; // comma/space-separated tags from X-Tags / Cache-Tag / Surrogate-Key
	uint64_t ttl_ms;
	uint64_t swr_ms; // stale-while-revalidate window after ttl_ms (0 = none)
} hw_cdn_put_opts;

typedef struct hw_cdn_stats {
	uint64_t hits;
	uint64_t misses;
	uint64_t stale_hits;
	uint64_t revalidations;
	uint64_t evictions;
	uint64_t tag_purges;
	size_t bytes_used;
	size_t entries;
} hw_cdn_stats;

typedef struct hw_cdn_cache hw_cdn_cache;

// Create a bounded-memory LRU CDN cache. Passing 0 uses HW_CDN_DEFAULT_BYTES / HW_CDN_DEFAULT_ENTRIES.
hw_cdn_cache *hw_cdn_cache_new(size_t max_bytes, size_t max_entries);
void hw_cdn_cache_free(hw_cdn_cache *c);

// Override the monotonic clock (milliseconds) for deterministic testing. NULL restores CLOCK_MONOTONIC.
void hw_cdn_cache_set_clock(hw_cdn_cache *c, uint64_t (*now_ms_fn)(void *ctx), void *ctx);

// Insert or replace an entry. Copies body and metadata into a new immutable hw_cdn_entry.
// Returns 0 if cached, 1 if skipped (body_len > max_bytes), -1 on invalid arguments or OOM.
int hw_cdn_cache_put(hw_cdn_cache *c, const hw_cdn_key *key, const hw_cdn_put_opts *opts);

// Look up an entry by Vary-aware key. Sets *status_out to HW_CDN_HIT, HW_CDN_STALE, or HW_CDN_MISS.
// Returns a refcounted entry on HIT or STALE (caller calls hw_cdn_entry_unref), or NULL on MISS.
hw_cdn_entry *hw_cdn_cache_get(hw_cdn_cache *c, const hw_cdn_key *key, enum hw_cdn_status *status_out);

hw_cdn_entry *hw_cdn_entry_ref(hw_cdn_entry *e);
void hw_cdn_entry_unref(hw_cdn_entry *e);

// Refresh an existing cached entry after an upstream 304 Not Modified response.
// Returns 0 on success, 1 if the key is absent, -1 on invalid arguments or OOM.
int hw_cdn_cache_revalidate(hw_cdn_cache *c, const hw_cdn_key *key, uint64_t ttl_ms, uint64_t swr_ms,
                            const char *new_etag, int64_t new_last_modified);

// Instant purge APIs. Each returns the number of entries evicted.
size_t hw_cdn_cache_purge_tag(hw_cdn_cache *c, const char *tag);
size_t hw_cdn_cache_purge_host(hw_cdn_cache *c, const char *host);
size_t hw_cdn_cache_purge_prefix(hw_cdn_cache *c, const char *host, const char *path_prefix);

// Parse comma/whitespace-separated tags from X-Tags / Cache-Tag / Surrogate-Key headers.
// Deduplicates tokens and returns the number of unique tags written into out[0..max_tags).
int hw_cdn_parse_tags(const char *header_val, char out[][HW_CDN_TAG_MAX], int max_tags);

// Evaluate RFC 9110 If-None-Match (weak ETag match) and If-Modified-Since against a cached entry.
// Returns 1 if the client's cached copy is still valid (304 Not Modified), 0 otherwise.
int hw_cdn_check_conditional(const hw_cdn_entry *e, const char *if_none_match, int64_t if_modified_since);

// Slice a byte range from a cached entry without copying. Supports bytes=start-end, bytes=start-,
// bytes=-suffix, and If-Range strong ETag validation. Sets *status_out to 206, 200, or 416.
// Returns 0 on success, -1 on invalid arguments.
int hw_cdn_slice_range(const hw_cdn_entry *e, const char *range_hdr, const char *if_range_hdr, uint64_t *off_out,
                       uint64_t *len_out, int *status_out);

// Map a cache status enum to its X-Cache-Status header value.
const char *hw_cdn_status_str(enum hw_cdn_status st);

// Snapshot cache counters and memory usage.
void hw_cdn_cache_stats(hw_cdn_cache *c, hw_cdn_stats *out);

#endif
