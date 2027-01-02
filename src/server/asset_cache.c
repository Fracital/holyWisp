/*
 * server/asset_cache.h implementation: L1 zero-copy LRU asset slab + L2 SHA-256 content-addressed
 * prebake cache key derivation.
 */
#include "asset_cache.h"

#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include "hdr_norm.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ASSET_DEFAULT_MAX_BYTES (64u * 1024 * 1024)
#define ASSET_DEFAULT_TTL_MS    (60u * 1000)
#define ASSET_SHARDS            64u
#define ASSET_SHARD_BUCKETS     32u

static const char ASSET_DIGITS2[201] = "0001020304050607080910111213141516171819"
                                       "2021222324252627282930313233343536373839"
                                       "4041424344454647484950515253545556575859"
                                       "6061626364656667686970717273747576777879"
                                       "8081828384858687888990919293949596979899";

typedef struct asset_shard {
	_Alignas(64) pthread_mutex_t lock;
	hw_asset_entry *buckets[ASSET_SHARD_BUCKETS];
	hw_asset_entry *lru_head;
	hw_asset_entry *lru_tail;
	size_t bytes_used;
	size_t bytes_max;
} asset_shard;

typedef struct hw_asset_cache_impl {
	hw_asset_cache pub; // must stay first so hw_asset_cache* casts cleanly
	asset_shard shards[ASSET_SHARDS];
} hw_asset_cache_impl;

static inline size_t asset_entry_cost(const hw_asset_entry *e) {
	return sizeof(*e) + (e->wire_ka ? e->wire_ka_len : e->len);
}

static inline uint32_t fnv1a_str(uint32_t seed, const char *s) {
	uint32_t h = 2166136261u ^ seed;
	for (; *s; s++) {
		h ^= (unsigned char)*s;
		h *= 16777619u;
	}
	return h;
}

static inline uint32_t fnv1a_str_bounded(uint32_t seed, const char *s, size_t max_len, size_t *len_out) {
	uint32_t h = 2166136261u ^ seed;
	size_t i = 0;
	while (i < max_len && s[i] != '\0') {
		h ^= (unsigned char)s[i];
		h *= 16777619u;
		i++;
	}
	*len_out = i;
	return h;
}

static inline void copy_cstr(char *dst, size_t cap, const char *src) {
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strlen(src);
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static inline size_t shard_index(uint32_t h) {
	return h & (ASSET_SHARDS - 1u);
}

static inline size_t bucket_index(uint32_t h) {
	return (h >> 6) & (ASSET_SHARD_BUCKETS - 1u);
}

static inline void lru_unlink(asset_shard *s, hw_asset_entry *e) {
	if (e->prev) {
		e->prev->next = e->next;
	} else if (s->lru_head == e) {
		s->lru_head = e->next;
	}
	if (e->next) {
		e->next->prev = e->prev;
	} else if (s->lru_tail == e) {
		s->lru_tail = e->prev;
	}
	e->prev = e->next = NULL;
}

static inline void lru_push_front(asset_shard *s, hw_asset_entry *e) {
	e->prev = NULL;
	e->next = s->lru_head;
	if (s->lru_head) {
		s->lru_head->prev = e;
	} else {
		s->lru_tail = e;
	}
	s->lru_head = e;
}

static void hash_unlink_at(asset_shard *s, size_t bi, hw_asset_entry *e) {
	hw_asset_entry **pp = &s->buckets[bi];
	while (*pp) {
		if (*pp == e) {
			*pp = e->hnext;
			e->hnext = NULL;
			return;
		}
		pp = &(*pp)->hnext;
	}
}

static void hash_unlink(asset_shard *s, uint32_t hash_seed, hw_asset_entry *e) {
	hash_unlink_at(s, bucket_index(fnv1a_str(hash_seed, e->key)), e);
}

static void unref_list(hw_asset_entry *head) {
	while (head) {
		hw_asset_entry *next = head->next;
		head->next = NULL;
		hw_asset_entry_unref(head);
		head = next;
	}
}

void hw_asset_entry_unref(hw_asset_entry *e) {
	if (!e) return;
	if (atomic_fetch_sub_explicit(&e->refs, 1, memory_order_acq_rel) == 1) {
		// Entries created by hw_asset_cache_put_wire pack header/body right after *e in one malloc.
		uint8_t *inline_buf = (uint8_t *)(e + 1);
		if (e->wire_ka) {
			if (e->wire_ka != inline_buf) free(e->wire_ka);
		} else if (e->data && e->data != inline_buf) {
			free(e->data);
		}
		free(e);
	}
}

hw_asset_cache *hw_asset_cache_new(size_t max_bytes, uint64_t ttl_ms) {
	hw_asset_cache_impl *impl = calloc(1, sizeof(*impl));
	if (!impl) return NULL;
	hw_asset_cache *c = &impl->pub;
	c->nbuckets = ASSET_SHARDS * ASSET_SHARD_BUCKETS;
	c->bytes_max = max_bytes ? max_bytes : ASSET_DEFAULT_MAX_BYTES;
	c->ttl_ms = ttl_ms ? ttl_ms : ASSET_DEFAULT_TTL_MS;
	if (hw_sys_random(&c->hash_seed, sizeof(c->hash_seed)) != 0) c->hash_seed = 0x9e3779b9u;
	size_t per_shard = c->bytes_max / ASSET_SHARDS;
	if (per_shard == 0) per_shard = 1;
	for (size_t i = 0; i < ASSET_SHARDS; i++) {
		pthread_mutex_init(&impl->shards[i].lock, NULL);
		impl->shards[i].bytes_max = per_shard;
	}
	return c;
}

void hw_asset_cache_free(hw_asset_cache *c) {
	if (!c) return;
	hw_asset_cache_impl *impl = (hw_asset_cache_impl *)c;
	for (size_t i = 0; i < ASSET_SHARDS; i++) {
		asset_shard *s = &impl->shards[i];
		hw_asset_entry *e = s->lru_head;
		while (e) {
			hw_asset_entry *next = e->next;
			hw_asset_entry_unref(e);
			e = next;
		}
		pthread_mutex_destroy(&s->lock);
	}
	free(impl);
}

size_t hw_asset_normalize_key(const char *site_name, const char *clean_path, const char *encoding, char *out,
                              size_t cap) {
	if (!site_name || !clean_path || cap == 0) return 0;
	// Strip any query string so ?rand=123 cannot bust the L1 static cache.
	size_t slen = strlen(site_name);
	const char *q = strchr(clean_path, '?');
	size_t plen = q ? (size_t)(q - clean_path) : strlen(clean_path);
	const char *enc = (encoding && *encoding) ? encoding : "raw";
	size_t elen = strlen(enc);
	if (slen >= cap || plen >= cap - slen - 1 || elen >= cap - slen - 1 - plen - 1) return 0;
	size_t total = slen + 1 + plen + 1 + elen;
	memcpy(out, site_name, slen);
	out[slen] = ':';
	memcpy(out + slen + 1, clean_path, plen);
	out[slen + 1 + plen] = ':';
	memcpy(out + slen + 1 + plen + 1, enc, elen + 1);
	return total;
}

hw_asset_entry *hw_asset_cache_get(hw_asset_cache *c, const char *key, uint64_t now_ms) {
	if (!c || !key) return NULL;
	hw_asset_cache_impl *impl = (hw_asset_cache_impl *)c;
	uint32_t h = fnv1a_str(c->hash_seed, key);
	asset_shard *s = &impl->shards[shard_index(h)];
	size_t bi = bucket_index(h);
	hw_asset_entry *expired = NULL;

	pthread_mutex_lock(&s->lock);
	hw_asset_entry *e = s->buckets[bi];
	while (e && strcmp(e->key, key) != 0) e = e->hnext;
	if (!e) {
		pthread_mutex_unlock(&s->lock);
		atomic_fetch_add_explicit(&c->misses, 1, memory_order_relaxed);
		return NULL;
	}
	if (atomic_load_explicit(&e->stale, memory_order_relaxed) || (e->expires_ms > 0 && now_ms >= e->expires_ms)) {
		size_t ecost = asset_entry_cost(e);
		lru_unlink(s, e);
		hash_unlink_at(s, bi, e);
		s->bytes_used -= ecost;
		__atomic_sub_fetch(&c->bytes_used, ecost, __ATOMIC_RELAXED);
		expired = e;
		pthread_mutex_unlock(&s->lock);
		hw_asset_entry_unref(expired);
		atomic_fetch_add_explicit(&c->misses, 1, memory_order_relaxed);
		return NULL;
	}
	if (s->lru_head != e) {
		lru_unlink(s, e);
		lru_push_front(s, e);
	}
	e->hits++;
	atomic_fetch_add_explicit(&e->refs, 1, memory_order_relaxed);
	pthread_mutex_unlock(&s->lock);
	atomic_fetch_add_explicit(&c->hits, 1, memory_order_relaxed);
	return e;
}

int hw_asset_cache_put_wire(hw_asset_cache *c, const char *key, const uint8_t *data, size_t len, const char *etag,
                            const char *content_type, const char *content_encoding, const char *cache_control,
                            int64_t mtime, uint64_t now_ms, const uint8_t *wire_hdr, size_t wire_hdr_len) {
	if (!c || !key) return 1;
	size_t klen = 0;
	const size_t kmax = sizeof(((hw_asset_entry *)0)->key);
	uint32_t h = fnv1a_str_bounded(c->hash_seed, key, kmax, &klen);
	// Never truncate keys: truncation would cause two distinct long paths to collide in L1.
	if (klen == 0 || klen >= kmax) return 1;
	size_t hdr_extra = (wire_hdr && wire_hdr_len > 0) ? wire_hdr_len : 0;
	if (len > c->bytes_max / 4 || len > SIZE_MAX - sizeof(hw_asset_entry) - hdr_extra) return 1;
	size_t payload = hdr_extra + len;
	size_t cost = sizeof(hw_asset_entry) + payload;
	if (cost > c->bytes_max) return 1;

	// Single allocation for entry metadata + optional wire headers + body; skips zeroing key/string buffers.
	hw_asset_entry *e = malloc(cost);
	if (!e) return -1;
	uint8_t *inline_buf = (uint8_t *)(e + 1);
	if (hdr_extra > 0) {
		e->wire_ka = inline_buf;
		memcpy(e->wire_ka, wire_hdr, wire_hdr_len);
		if (len > 0 && data) memcpy(e->wire_ka + wire_hdr_len, data, len);
		e->wire_ka_len = payload;
		e->data = e->wire_ka + wire_hdr_len;
	} else if (len > 0) {
		e->wire_ka = NULL;
		e->wire_ka_len = 0;
		e->data = inline_buf;
		if (data) memcpy(e->data, data, len);
	} else {
		e->wire_ka = NULL;
		e->wire_ka_len = 0;
		e->data = NULL;
	}
	atomic_init(&e->refs, 1);
	atomic_init(&e->stale, 0);
	memcpy(e->key, key, klen + 1);
	e->len = len;
	copy_cstr(e->etag, sizeof(e->etag), etag);
	if (mtime <= 0 || hw_http_format_date(mtime, e->last_modified, sizeof(e->last_modified)) != 0) {
		e->last_modified[0] = '\0';
	}
	copy_cstr(e->content_type, sizeof(e->content_type), content_type);
	copy_cstr(e->content_encoding, sizeof(e->content_encoding), content_encoding);
	copy_cstr(e->cache_control, sizeof(e->cache_control), cache_control);
	e->mtime = mtime;
	e->expires_ms = now_ms + c->ttl_ms;
	e->hits = 0;
	e->prev = e->next = e->hnext = NULL;

	hw_asset_cache_impl *impl = (hw_asset_cache_impl *)c;
	size_t si = shard_index(h);
	size_t bi = bucket_index(h);
	asset_shard *s = &impl->shards[si];
	hw_asset_entry *deferred = NULL;
	uint64_t evicted = 0;

	pthread_mutex_lock(&s->lock);
	hw_asset_entry *old = s->buckets[bi];
	while (old && strcmp(old->key, e->key) != 0) old = old->hnext;
	if (old) {
		size_t ocost = asset_entry_cost(old);
		atomic_store_explicit(&old->stale, 1, memory_order_release);
		lru_unlink(s, old);
		hash_unlink_at(s, bi, old);
		s->bytes_used -= ocost;
		__atomic_sub_fetch(&c->bytes_used, ocost, __ATOMIC_RELAXED);
		old->next = deferred;
		deferred = old;
	}
	while (s->bytes_used + cost > s->bytes_max && s->lru_tail) {
		hw_asset_entry *vic = s->lru_tail;
		size_t vcost = asset_entry_cost(vic);
		atomic_store_explicit(&vic->stale, 1, memory_order_release);
		lru_unlink(s, vic);
		hash_unlink(s, c->hash_seed, vic);
		s->bytes_used -= vcost;
		__atomic_sub_fetch(&c->bytes_used, vcost, __ATOMIC_RELAXED);
		vic->next = deferred;
		deferred = vic;
		evicted++;
	}
	e->hnext = s->buckets[bi];
	s->buckets[bi] = e;
	lru_push_front(s, e);
	s->bytes_used += cost;
	size_t total = __atomic_add_fetch(&c->bytes_used, cost, __ATOMIC_RELAXED);
	pthread_mutex_unlock(&s->lock);

	// Enforce the global bytes_max cap when shard budgets are smaller than a single entry (e.g.
	// tiny test caches) or skewed hash distributions temporarily push total past bytes_max.
	// Sweep with trylock first to avoid blocking behind contended shards; fall back to locking
	// only if the cache is still above bytes_max.
	if (total > c->bytes_max) {
		for (int pass = 0; pass < 2; pass++) {
			if (__atomic_load_n(&c->bytes_used, __ATOMIC_RELAXED) <= c->bytes_max) break;
			for (size_t k = 1; k < ASSET_SHARDS; k++) {
				if (__atomic_load_n(&c->bytes_used, __ATOMIC_RELAXED) <= c->bytes_max) break;
				asset_shard *os = &impl->shards[(si + k) & (ASSET_SHARDS - 1u)];
				if (pass == 0) {
					if (pthread_mutex_trylock(&os->lock) != 0) continue;
				} else {
					pthread_mutex_lock(&os->lock);
				}
				while (__atomic_load_n(&c->bytes_used, __ATOMIC_RELAXED) > c->bytes_max && os->lru_tail) {
					hw_asset_entry *vic = os->lru_tail;
					size_t vcost = asset_entry_cost(vic);
					atomic_store_explicit(&vic->stale, 1, memory_order_release);
					lru_unlink(os, vic);
					hash_unlink(os, c->hash_seed, vic);
					os->bytes_used -= vcost;
					__atomic_sub_fetch(&c->bytes_used, vcost, __ATOMIC_RELAXED);
					vic->next = deferred;
					deferred = vic;
					evicted++;
				}
				pthread_mutex_unlock(&os->lock);
			}
		}
	}
	if (evicted > 0) atomic_fetch_add_explicit(&c->evictions, evicted, memory_order_relaxed);
	unref_list(deferred);
	return 0;
}

int hw_asset_cache_put(hw_asset_cache *c, const char *key, const uint8_t *data, size_t len, const char *etag,
                       const char *content_type, const char *content_encoding, const char *cache_control, int64_t mtime,
                       uint64_t now_ms) {
	return hw_asset_cache_put_wire(c, key, data, len, etag, content_type, content_encoding, cache_control, mtime,
	                               now_ms, NULL, 0);
}

void hw_asset_cache_purge_site(hw_asset_cache *c, const char *site_name) {
	if (!c || !site_name || !*site_name) return;
	size_t slen = strlen(site_name);
	if (slen >= sizeof(((hw_asset_entry *)0)->key) - 1) return;
	hw_asset_cache_impl *impl = (hw_asset_cache_impl *)c;
	hw_asset_entry *deferred = NULL;
	for (size_t i = 0; i < ASSET_SHARDS; i++) {
		asset_shard *s = &impl->shards[i];
		pthread_mutex_lock(&s->lock);
		hw_asset_entry *e = s->lru_head;
		while (e) {
			hw_asset_entry *next = e->next;
			if (memcmp(e->key, site_name, slen) == 0 && e->key[slen] == ':') {
				atomic_store_explicit(&e->stale, 1, memory_order_release);
				size_t ecost = asset_entry_cost(e);
				lru_unlink(s, e);
				hash_unlink(s, c->hash_seed, e);
				s->bytes_used -= ecost;
				__atomic_sub_fetch(&c->bytes_used, ecost, __ATOMIC_RELAXED);
				e->next = deferred;
				deferred = e;
			}
			e = next;
		}
		pthread_mutex_unlock(&s->lock);
	}
	unref_list(deferred);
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
		int64_t now = (int64_t)time(NULL);
		int64_t z = now / 86400;
		if (now % 86400 < 0) z--;
		// Howard Hinnant's civil_from_days: avoids gmtime_r timezone/locale overhead.
		z += 719468;
		int64_t era = (z >= 0 ? z : z - 146096) / 146097;
		unsigned doe = (unsigned)(z - era * 146097);
		unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
		int64_t year = (int64_t)yoe + era * 400;
		unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
		unsigned mp = (5 * doy + 2) / 153;
		unsigned mday = doy - (153 * mp + 2) / 5 + 1;
		unsigned month = mp < 10 ? mp + 3 : mp - 9;
		year += (month <= 2);
		if (year >= 0 && year <= 9999) {
			char day[10];
			memcpy(day, ASSET_DIGITS2 + (unsigned)(year / 100) * 2, 2);
			memcpy(day + 2, ASSET_DIGITS2 + (unsigned)(year % 100) * 2, 2);
			day[4] = '-';
			memcpy(day + 5, ASSET_DIGITS2 + month * 2, 2);
			day[7] = '-';
			memcpy(day + 8, ASSET_DIGITS2 + mday * 2, 2);
			hw_sha256_update(&ctx, day, 10);
		}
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
