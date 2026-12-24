/*
 * server/asset_cache.h - Two-tier content-addressed asset & prebake cache:
 *   L1: In-memory zero-copy LRU/LFU slab with configurable memory cap, pre-built HTTP/1.1
 *       response headers, ETag, and precompressed (.br/.gz/.zst) buffers (zero disk I/O).
 *   L2: Persistent SHA-256 content-addressed cache directory (/var/cache/holywisp/) with
 *       single-flight key coalescing and rotation keys (daily | on_deploy | manual).
 *   Query normalization: strips cache-busting query strings on static/hashed assets so
 *       "?rand=123" cannot bypass L1 cache or trigger cache-fill DoS.
 */
#ifndef HOLYWISP_SERVER_ASSET_CACHE_H
#define HOLYWISP_SERVER_ASSET_CACHE_H

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

enum hw_obf_rotate {
	HW_OBF_ROTATE_MANUAL = 0,
	HW_OBF_ROTATE_DAILY,
	HW_OBF_ROTATE_ON_DEPLOY
};

typedef struct hw_asset_entry {
	_Atomic int refs;
	_Atomic uint8_t stale;
	char key[512]; // "<site_name>:<clean_path>:<enc>"
	uint8_t *data;
	size_t len;
	uint8_t *wire_ka; // optional contiguous HTTP/1.1 200 keep-alive wire buffer (headers + body)
	size_t wire_ka_len;
	char etag[80];
	char last_modified[40];
	char content_type[96];
	char content_encoding[16]; // "", "br", "gzip", "zstd"
	char cache_control[128];
	int64_t mtime;
	uint64_t expires_ms;
	uint64_t hits;
	struct hw_asset_entry *prev, *next; // LRU doubly-linked list
	struct hw_asset_entry *hnext;       // hash bucket chain
} hw_asset_entry;

typedef struct hw_asset_cache {
	pthread_mutex_t lock;
	hw_asset_entry **buckets;
	size_t nbuckets;
	hw_asset_entry *lru_head; // most recently used
	hw_asset_entry *lru_tail; // least recently used
	size_t bytes_used;
	size_t bytes_max;
	uint64_t ttl_ms;
	uint32_t hash_seed;
	_Atomic uint64_t hits;
	_Atomic uint64_t misses;
	_Atomic uint64_t evictions;
} hw_asset_cache;

// Create an L1 in-memory asset cache capped at `max_bytes` (default 64 MiB if 0) and entry TTL.
hw_asset_cache *hw_asset_cache_new(size_t max_bytes, uint64_t ttl_ms);
void hw_asset_cache_free(hw_asset_cache *c);

// Normalize a static asset request target by stripping junk cache-busting query strings.
// Returns length written into `out`, or 0 on overflow.
size_t hw_asset_normalize_key(const char *site_name, const char *clean_path, const char *encoding, char *out,
                              size_t cap);

// Look up an entry by normalized key. Returns a refcounted entry (caller calls hw_asset_entry_unref)
// or NULL on miss / expiration.
hw_asset_entry *hw_asset_cache_get(hw_asset_cache *c, const char *key, uint64_t now_ms);

// Insert or replace an entry in L1 (copies `data[0..len)`). Evicts LRU entries if over bytes_max.
// Entries larger than bytes_max / 4 are skipped (served via sendfile instead of thrashing L1).
// Returns 0 if cached, 1 if skipped (too large), -1 on OOM.
int hw_asset_cache_put(hw_asset_cache *c, const char *key, const uint8_t *data, size_t len, const char *etag,
                       const char *content_type, const char *content_encoding, const char *cache_control, int64_t mtime,
                       uint64_t now_ms);

int hw_asset_cache_put_wire(hw_asset_cache *c, const char *key, const uint8_t *data, size_t len, const char *etag,
                            const char *content_type, const char *content_encoding, const char *cache_control,
                            int64_t mtime, uint64_t now_ms, const uint8_t *wire_hdr, size_t wire_hdr_len);

void hw_asset_entry_unref(hw_asset_entry *e);

// Invalidate all entries for a given site prefix (e.g. after prebake swap or SIGHUP).
void hw_asset_cache_purge_site(hw_asset_cache *c, const char *site_name);

// Compute a deterministic SHA-256 hex digest (64 hex chars + NUL) for L2 prebake content addressing:
// hashes tree_hash + config_text + tool_version + rotation_salt (UTC YYYY-MM-DD for daily, deploy_id
// for on_deploy, or empty for manual).
void hw_prebake_cache_key(const char *tree_hash, const char *config_text, const char *tool_version,
                          enum hw_obf_rotate rotate, const char *deploy_id, char hex_out[65]);

#endif
