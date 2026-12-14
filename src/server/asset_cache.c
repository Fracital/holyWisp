/*
 * server/asset_cache.h implementation: L1 zero-copy LRU asset slab + L2 SHA-256 content-addressed
 * prebake cache key derivation.
 */
#include "asset_cache.h"

#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ASSET_DEFAULT_MAX_BYTES (64u * 1024 * 1024)
#define ASSET_DEFAULT_TTL_MS    (60u * 1000)
#define ASSET_BUCKETS           1024

static uint32_t fnv1a_str(uint32_t seed, const char *s) {
	uint32_t h = 2166136261u ^ seed;
	for (; *s; s++) {
		h ^= (unsigned char)*s;
		h *= 16777619u;
	}
	return h;
}

static void lru_unlink(hw_asset_cache *c, hw_asset_entry *e) {
	if (e->prev) {
		e->prev->next = e->next;
	} else if (c->lru_head == e) {
		c->lru_head = e->next;
	}
	if (e->next) {
		e->next->prev = e->prev;
	} else if (c->lru_tail == e) {
		c->lru_tail = e->prev;
	}
	e->prev = e->next = NULL;
}

static void lru_push_front(hw_asset_cache *c, hw_asset_entry *e) {
	e->prev = NULL;
	e->next = c->lru_head;
	if (c->lru_head) {
		c->lru_head->prev = e;
	} else {
		c->lru_tail = e;
	}
	c->lru_head = e;
}

static void hash_unlink(hw_asset_cache *c, hw_asset_entry *e) {
	size_t idx = fnv1a_str(c->hash_seed, e->key) & (c->nbuckets - 1);
	hw_asset_entry **pp = &c->buckets[idx];
	while (*pp) {
		if (*pp == e) {
			*pp = e->hnext;
			e->hnext = NULL;
			return;
		}
		pp = &(*pp)->hnext;
	}
}

void hw_asset_entry_unref(hw_asset_entry *e) {
	if (!e) return;
	if (atomic_fetch_sub(&e->refs, 1) == 1) {
		free(e->data);
		free(e);
	}
}

hw_asset_cache *hw_asset_cache_new(size_t max_bytes, uint64_t ttl_ms) {
	hw_asset_cache *c = calloc(1, sizeof(*c));
	if (!c) return NULL;
	c->nbuckets = ASSET_BUCKETS;
	c->buckets = calloc(c->nbuckets, sizeof(*c->buckets));
	if (!c->buckets) {
		free(c);
		return NULL;
	}
	pthread_mutex_init(&c->lock, NULL);
	c->bytes_max = max_bytes ? max_bytes : ASSET_DEFAULT_MAX_BYTES;
	c->ttl_ms = ttl_ms ? ttl_ms : ASSET_DEFAULT_TTL_MS;
	if (hw_sys_random(&c->hash_seed, sizeof(c->hash_seed)) != 0) c->hash_seed = 0x9e3779b9u;
	return c;
}

void hw_asset_cache_free(hw_asset_cache *c) {
	if (!c) return;
	hw_asset_entry *e = c->lru_head;
	while (e) {
		hw_asset_entry *next = e->next;
		hw_asset_entry_unref(e);
		e = next;
	}
	pthread_mutex_destroy(&c->lock);
	free(c->buckets);
	free(c);
}

size_t hw_asset_normalize_key(const char *site_name, const char *clean_path, const char *encoding, char *out,
                              size_t cap) {
	if (!site_name || !clean_path || cap == 0) return 0;
	// Strip any query string so ?rand=123 cannot bust the L1 static cache.
	const char *q = strchr(clean_path, '?');
	size_t plen = q ? (size_t)(q - clean_path) : strlen(clean_path);
	const char *enc = (encoding && *encoding) ? encoding : "raw";
	int n = snprintf(out, cap, "%s:%.*s:%s", site_name, (int)plen, clean_path, enc);
	if (n < 0 || (size_t)n >= cap) return 0;
	return (size_t)n;
}

hw_asset_entry *hw_asset_cache_get(hw_asset_cache *c, const char *key, uint64_t now_ms) {
	if (!c || !key) return NULL;
	pthread_mutex_lock(&c->lock);
	size_t idx = fnv1a_str(c->hash_seed, key) & (c->nbuckets - 1);
	hw_asset_entry *e = c->buckets[idx];
	while (e && strcmp(e->key, key) != 0) e = e->hnext;
	if (!e) {
		atomic_fetch_add(&c->misses, 1);
		pthread_mutex_unlock(&c->lock);
		return NULL;
	}
	if (e->expires_ms > 0 && now_ms >= e->expires_ms) {
		lru_unlink(c, e);
		hash_unlink(c, e);
		c->bytes_used -= e->len + sizeof(*e);
		hw_asset_entry_unref(e);
		atomic_fetch_add(&c->misses, 1);
		pthread_mutex_unlock(&c->lock);
		return NULL;
	}
	lru_unlink(c, e);
	lru_push_front(c, e);
	e->hits++;
	atomic_fetch_add(&e->refs, 1);
	atomic_fetch_add(&c->hits, 1);
	pthread_mutex_unlock(&c->lock);
	return e;
}

int hw_asset_cache_put(hw_asset_cache *c, const char *key, const uint8_t *data, size_t len, const char *etag,
                       const char *content_type, const char *content_encoding, const char *cache_control, int64_t mtime,
                       uint64_t now_ms) {
	if (!c || !key) return 1;
	size_t klen = strlen(key);
	// Never truncate keys: truncation would cause two distinct long paths to collide in L1.
	if (klen == 0 || klen >= sizeof(((hw_asset_entry *)0)->key)) return 1;
	size_t cost = len + sizeof(hw_asset_entry);
	if (len > c->bytes_max / 4 || cost > c->bytes_max) return 1;
	hw_asset_entry *e = calloc(1, sizeof(*e));
	if (!e) return -1;
	if (len > 0) {
		e->data = malloc(len);
		if (!e->data) {
			free(e);
			return -1;
		}
		memcpy(e->data, data, len);
	}
	atomic_init(&e->refs, 1);
	memcpy(e->key, key, klen + 1);
	e->len = len;
	if (etag) snprintf(e->etag, sizeof(e->etag), "%s", etag);
	if (content_type) snprintf(e->content_type, sizeof(e->content_type), "%s", content_type);
	if (content_encoding) snprintf(e->content_encoding, sizeof(e->content_encoding), "%s", content_encoding);
	if (cache_control) snprintf(e->cache_control, sizeof(e->cache_control), "%s", cache_control);
	e->mtime = mtime;
	e->expires_ms = now_ms + c->ttl_ms;

	pthread_mutex_lock(&c->lock);
	size_t idx = fnv1a_str(c->hash_seed, e->key) & (c->nbuckets - 1);
	hw_asset_entry *old = c->buckets[idx];
	while (old && strcmp(old->key, e->key) != 0) old = old->hnext;
	if (old) {
		lru_unlink(c, old);
		hash_unlink(c, old);
		c->bytes_used -= old->len + sizeof(*old);
		hw_asset_entry_unref(old);
	}
	while (c->bytes_used + cost > c->bytes_max && c->lru_tail) {
		hw_asset_entry *vic = c->lru_tail;
		lru_unlink(c, vic);
		hash_unlink(c, vic);
		c->bytes_used -= vic->len + sizeof(*vic);
		hw_asset_entry_unref(vic);
		atomic_fetch_add(&c->evictions, 1);
	}
	e->hnext = c->buckets[idx];
	c->buckets[idx] = e;
	lru_push_front(c, e);
	c->bytes_used += cost;
	pthread_mutex_unlock(&c->lock);
	return 0;
}

void hw_asset_cache_purge_site(hw_asset_cache *c, const char *site_name) {
	if (!c || !site_name || !*site_name) return;
	size_t slen = strlen(site_name);
	pthread_mutex_lock(&c->lock);
	hw_asset_entry *e = c->lru_head;
	while (e) {
		hw_asset_entry *next = e->next;
		if (strncmp(e->key, site_name, slen) == 0 && e->key[slen] == ':') {
			lru_unlink(c, e);
			hash_unlink(c, e);
			c->bytes_used -= e->len + sizeof(*e);
			hw_asset_entry_unref(e);
		}
		e = next;
	}
	pthread_mutex_unlock(&c->lock);
}

void hw_prebake_cache_key(const char *tree_hash, const char *config_text, const char *tool_version,
                          enum hw_obf_rotate rotate, const char *deploy_id, char hex_out[65]) {
	hw_sha256_ctx ctx;
	hw_sha256_init(&ctx);
	if (tree_hash) hw_sha256_update(&ctx, tree_hash, strlen(tree_hash));
	hw_sha256_update(&ctx, "\0", 1);
	if (config_text) hw_sha256_update(&ctx, config_text, strlen(config_text));
	hw_sha256_update(&ctx, "\0", 1);
	if (tool_version) hw_sha256_update(&ctx, tool_version, strlen(tool_version));
	hw_sha256_update(&ctx, "\0", 1);

	if (rotate == HW_OBF_ROTATE_DAILY) {
		time_t now = time(NULL);
		struct tm utc;
		gmtime_r(&now, &utc);
		char day[40];
		snprintf(day, sizeof(day), "%04d-%02d-%02d", utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday);
		hw_sha256_update(&ctx, day, strlen(day));
	} else if (rotate == HW_OBF_ROTATE_ON_DEPLOY && deploy_id) {
		hw_sha256_update(&ctx, deploy_id, strlen(deploy_id));
	}

	uint8_t digest[32];
	hw_sha256_final(&ctx, digest);
	static const char hex[] = "0123456789abcdef";
	for (int i = 0; i < 32; i++) {
		hex_out[2 * i] = hex[digest[i] >> 4];
		hex_out[2 * i + 1] = hex[digest[i] & 0x0f];
	}
	hex_out[64] = '\0';
}
