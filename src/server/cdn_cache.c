/*
 * server/cdn_cache.c - Thread-safe LRU CDN cache with Vary-aware keying, inverted surrogate-key
 * tag index, ETag/Last-Modified conditional validation, stale-while-revalidate, and zero-copy
 * HTTP 206 byte-range slicing.
 */
#if !defined(_GNU_SOURCE) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "cdn_cache.h"

#include "holywisp/smap.h"

#include <ctype.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CDN_KEY_BUCKETS 1024u
#define CDN_TAG_BUCKETS 512u
#define CDN_SHARDS      32u
#define CDN_SHARD_MIN_B (64u * 1024u)
#define CDN_SHARD_MIN_E 128u

typedef struct cdn_slot cdn_slot;
typedef struct cdn_tag_bucket cdn_tag_bucket;

typedef struct cdn_tag_link {
	cdn_slot *slot;
	cdn_tag_bucket *bucket;
	struct cdn_tag_link *prev;
	struct cdn_tag_link *next;
} cdn_tag_link;

struct cdn_tag_bucket {
	char tag[HW_CDN_TAG_MAX];
	uint64_t hash;
	cdn_tag_link *head;
	struct cdn_tag_bucket *hnext;
};

// Owned exclusively by its cdn_shard under sh->lock; entry itself is immutable and refcounted.
struct cdn_slot {
	char *host;
	char *path;
	char encoding[16];
	char *origin;
	uint64_t hash;
	hw_cdn_entry *entry;
	struct cdn_slot *lru_prev;
	struct cdn_slot *lru_next;
	struct cdn_slot *hnext;
	cdn_tag_link tag_links[HW_CDN_MAX_TAGS];
	int tag_link_count;
};

typedef struct cdn_shard {
	_Alignas(64) pthread_mutex_t lock;
	cdn_slot **buckets;
	size_t nbuckets;
	cdn_tag_bucket **tag_buckets;
	size_t ntag_buckets;
	cdn_slot *lru_head; // most recently used
	cdn_slot *lru_tail; // least recently used
	size_t bytes_used;
	size_t bytes_max;
	size_t entries;
	size_t entries_max;
} cdn_shard;

struct hw_cdn_cache {
	cdn_shard *shards;
	size_t nshards;
	size_t max_bytes;
	size_t max_entries;
	_Atomic size_t bytes_used;
	_Atomic size_t entries;
	_Atomic uint64_t hits;
	_Atomic uint64_t misses;
	_Atomic uint64_t stale_hits;
	_Atomic uint64_t revalidations;
	_Atomic uint64_t evictions;
	_Atomic uint64_t tag_purges;
	_Atomic(uint64_t (*)(void *ctx)) now_ms_fn;
	_Atomic(void *) now_ms_ctx;
};

static uint64_t monotonic_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

static uint64_t cache_now_ms(const hw_cdn_cache *c) {
	uint64_t (*fn)(void *) = atomic_load_explicit(&c->now_ms_fn, memory_order_acquire);
	if (fn) return fn(atomic_load_explicit(&c->now_ms_ctx, memory_order_relaxed));
	return monotonic_ms();
}

static inline size_t shard_index(const hw_cdn_cache *c, uint64_t h) {
	return (size_t)((h >> 32) & (c->nshards - 1u));
}

static uint64_t hash_str(const char *s) {
	return hw_hash_bytes(s, strlen(s));
}

static uint64_t hash_lower_str(const char *s) {
	size_t n = strlen(s);
	if (n <= 256) {
		char tmp[256];
		for (size_t i = 0; i < n; i++) {
			unsigned char ch = (unsigned char)s[i];
			if (ch >= 'A' && ch <= 'Z') ch = (unsigned char)(ch + ('a' - 'A'));
			tmp[i] = (char)ch;
		}
		return hw_hash_bytes(tmp, n);
	}
	char *tmp = malloc(n);
	if (!tmp) return hw_hash_bytes(s, n);
	for (size_t i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)s[i];
		if (ch >= 'A' && ch <= 'Z') ch = (unsigned char)(ch + ('a' - 'A'));
		tmp[i] = (char)ch;
	}
	uint64_t h = hw_hash_bytes(tmp, n);
	free(tmp);
	return h;
}

static int str_eq_lower(const char *lower_a, const char *b) {
	while (*lower_a && *b) {
		unsigned char cb = (unsigned char)*b;
		if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
		if ((unsigned char)*lower_a != cb) return 0;
		lower_a++;
		b++;
	}
	return *lower_a == '\0' && *b == '\0';
}

static char *dup_str(const char *s) {
	size_t n = strlen(s);
	char *out = malloc(n + 1);
	if (!out) return NULL;
	memcpy(out, s, n + 1);
	return out;
}

static char *dup_lower_str(const char *s) {
	size_t n = strlen(s);
	char *out = malloc(n + 1);
	if (!out) return NULL;
	for (size_t i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)s[i];
		if (ch >= 'A' && ch <= 'Z') ch = (unsigned char)(ch + ('a' - 'A'));
		out[i] = (char)ch;
	}
	out[n] = '\0';
	return out;
}

static void normalize_encoding(const char *enc, char out[16]) {
	if (!enc || !*enc) {
		memcpy(out, "identity", 9);
		return;
	}
	size_t i = 0;
	for (; enc[i] && i + 1 < 16; i++) {
		unsigned char ch = (unsigned char)enc[i];
		if (ch >= 'A' && ch <= 'Z') ch = (unsigned char)(ch + ('a' - 'A'));
		out[i] = (char)ch;
	}
	out[i] = '\0';
}

static uint64_t key_hash(const char *host, const char *path, const char *encoding, const char *origin) {
	uint64_t parts[4] = {
	    hash_lower_str(host),
	    hash_str(path),
	    hash_lower_str(encoding),
	    hash_str(origin),
	};
	return hw_hash_bytes(parts, sizeof(parts));
}

static int slot_matches_key(const cdn_slot *s, const char *host, const char *path, const char *encoding,
                            const char *origin, uint64_t hash) {
	if (s->hash != hash) return 0;
	if (!str_eq_lower(s->host, host)) return 0;
	if (strcmp(s->path, path) != 0) return 0;
	if (strcmp(s->encoding, encoding) != 0) return 0;
	if (strcmp(s->origin, origin) != 0) return 0;
	return 1;
}

static void lru_unlink(cdn_shard *sh, cdn_slot *s) {
	if (s->lru_prev) {
		s->lru_prev->lru_next = s->lru_next;
	} else if (sh->lru_head == s) {
		sh->lru_head = s->lru_next;
	}
	if (s->lru_next) {
		s->lru_next->lru_prev = s->lru_prev;
	} else if (sh->lru_tail == s) {
		sh->lru_tail = s->lru_prev;
	}
	s->lru_prev = NULL;
	s->lru_next = NULL;
}

static void lru_push_front(cdn_shard *sh, cdn_slot *s) {
	s->lru_prev = NULL;
	s->lru_next = sh->lru_head;
	if (sh->lru_head) {
		sh->lru_head->lru_prev = s;
	} else {
		sh->lru_tail = s;
	}
	sh->lru_head = s;
}

static void hash_unlink(cdn_shard *sh, cdn_slot *s) {
	size_t idx = (size_t)(s->hash & (sh->nbuckets - 1));
	cdn_slot **pp = &sh->buckets[idx];
	while (*pp) {
		if (*pp == s) {
			*pp = s->hnext;
			s->hnext = NULL;
			return;
		}
		pp = &(*pp)->hnext;
	}
}

static cdn_tag_bucket *tag_bucket_find(cdn_shard *sh, const char *tag, uint64_t h) {
	size_t idx = (size_t)(h & (sh->ntag_buckets - 1));
	cdn_tag_bucket *b = sh->tag_buckets[idx];
	while (b) {
		if (b->hash == h && strcmp(b->tag, tag) == 0) return b;
		b = b->hnext;
	}
	return NULL;
}

static cdn_tag_bucket *tag_bucket_get_or_create(cdn_shard *sh, const char *tag) {
	uint64_t h = hash_str(tag);
	cdn_tag_bucket *b = tag_bucket_find(sh, tag, h);
	if (b) return b;
	b = calloc(1, sizeof(*b));
	if (!b) return NULL;
	snprintf(b->tag, sizeof(b->tag), "%s", tag);
	b->hash = h;
	size_t idx = (size_t)(h & (sh->ntag_buckets - 1));
	b->hnext = sh->tag_buckets[idx];
	sh->tag_buckets[idx] = b;
	return b;
}

static void tag_bucket_free_if_empty(cdn_shard *sh, cdn_tag_bucket *b) {
	if (b->head != NULL) return;
	size_t idx = (size_t)(b->hash & (sh->ntag_buckets - 1));
	cdn_tag_bucket **pp = &sh->tag_buckets[idx];
	while (*pp) {
		if (*pp == b) {
			*pp = b->hnext;
			free(b);
			return;
		}
		pp = &(*pp)->hnext;
	}
}

static int slot_index_tags(cdn_shard *sh, cdn_slot *s) {
	s->tag_link_count = 0;
	for (int i = 0; i < s->entry->tag_count; i++) {
		cdn_tag_bucket *b = tag_bucket_get_or_create(sh, s->entry->tags[i]);
		if (!b) {
			// Roll back already linked tags on OOM.
			for (int j = 0; j < s->tag_link_count; j++) {
				cdn_tag_link *lnk = &s->tag_links[j];
				cdn_tag_bucket *ob = lnk->bucket;
				if (lnk->prev) {
					lnk->prev->next = lnk->next;
				} else {
					ob->head = lnk->next;
				}
				if (lnk->next) lnk->next->prev = lnk->prev;
				tag_bucket_free_if_empty(sh, ob);
			}
			s->tag_link_count = 0;
			return -1;
		}
		cdn_tag_link *lnk = &s->tag_links[s->tag_link_count++];
		lnk->slot = s;
		lnk->bucket = b;
		lnk->prev = NULL;
		lnk->next = b->head;
		if (b->head) b->head->prev = lnk;
		b->head = lnk;
	}
	return 0;
}

static void slot_unindex_tags(cdn_shard *sh, cdn_slot *s, cdn_tag_bucket *keep_bucket) {
	for (int i = 0; i < s->tag_link_count; i++) {
		cdn_tag_link *lnk = &s->tag_links[i];
		cdn_tag_bucket *b = lnk->bucket;
		if (lnk->prev) {
			lnk->prev->next = lnk->next;
		} else {
			b->head = lnk->next;
		}
		if (lnk->next) lnk->next->prev = lnk->prev;
		lnk->prev = NULL;
		lnk->next = NULL;
		lnk->bucket = NULL;
		if (b != keep_bucket) tag_bucket_free_if_empty(sh, b);
	}
	s->tag_link_count = 0;
}

static void slot_free(cdn_slot *s) {
	if (!s) return;
	hw_cdn_entry_unref(s->entry);
	free(s->host);
	free(s->path);
	free(s->origin);
	free(s);
}

static void slot_free_list(cdn_slot *head) {
	while (head) {
		cdn_slot *next = head->lru_next;
		head->lru_next = NULL;
		slot_free(head);
		head = next;
	}
}

static void shard_detach_slot(hw_cdn_cache *c, cdn_shard *sh, cdn_slot *s, cdn_tag_bucket *keep_bucket,
                              cdn_slot **deferred) {
	lru_unlink(sh, s);
	hash_unlink(sh, s);
	slot_unindex_tags(sh, s, keep_bucket);
	size_t blen = s->entry->body_len;
	sh->bytes_used -= blen;
	sh->entries--;
	atomic_fetch_sub_explicit(&c->bytes_used, blen, memory_order_relaxed);
	atomic_fetch_sub_explicit(&c->entries, 1, memory_order_relaxed);
	s->lru_next = *deferred;
	*deferred = s;
}

static cdn_slot *shard_find_slot(cdn_shard *sh, const char *host, const char *path, const char *enc, const char *origin,
                                 uint64_t h) {
	size_t idx = (size_t)(h & (sh->nbuckets - 1));
	cdn_slot *s = sh->buckets[idx];
	while (s) {
		if (slot_matches_key(s, host, path, enc, origin, h)) return s;
		s = s->hnext;
	}
	return NULL;
}

hw_cdn_entry *hw_cdn_entry_ref(hw_cdn_entry *e) {
	if (!e) return NULL;
	atomic_fetch_add_explicit(&e->refs, 1, memory_order_relaxed);
	return e;
}

void hw_cdn_entry_unref(hw_cdn_entry *e) {
	if (!e) return;
	if (atomic_fetch_sub_explicit(&e->refs, 1, memory_order_acq_rel) == 1) {
		free(e->body);
		free(e);
	}
}

hw_cdn_cache *hw_cdn_cache_new(size_t max_bytes, size_t max_entries) {
	hw_cdn_cache *c = calloc(1, sizeof(*c));
	if (!c) return NULL;
	c->max_bytes = max_bytes ? max_bytes : HW_CDN_DEFAULT_BYTES;
	c->max_entries = max_entries ? max_entries : HW_CDN_DEFAULT_ENTRIES;
	// Keep tiny unit-test caches single-shard for exact global LRU ordering; shard real caches
	// across CDN_SHARDS cache-line-aligned mutexes to eliminate 28-core lock contention.
	c->nshards = (c->max_bytes >= CDN_SHARD_MIN_B && c->max_entries >= CDN_SHARD_MIN_E) ? CDN_SHARDS : 1u;
	c->shards = calloc(c->nshards, sizeof(*c->shards));
	if (!c->shards) {
		free(c);
		return NULL;
	}
	size_t nb = c->nshards == 1u ? CDN_KEY_BUCKETS : 64u;
	size_t ntb = c->nshards == 1u ? CDN_TAG_BUCKETS : 32u;
	size_t per_b = c->max_bytes / c->nshards;
	size_t per_e = c->max_entries / c->nshards;
	if (per_b == 0) per_b = 1;
	if (per_e == 0) per_e = 1;

	size_t init_done = 0;
	for (size_t i = 0; i < c->nshards; i++) {
		cdn_shard *sh = &c->shards[i];
		sh->nbuckets = nb;
		sh->ntag_buckets = ntb;
		sh->bytes_max = per_b;
		sh->entries_max = per_e;
		sh->buckets = calloc(nb, sizeof(*sh->buckets));
		sh->tag_buckets = calloc(ntb, sizeof(*sh->tag_buckets));
		if (!sh->buckets || !sh->tag_buckets || pthread_mutex_init(&sh->lock, NULL) != 0) {
			free(sh->buckets);
			free(sh->tag_buckets);
			goto fail;
		}
		init_done = i + 1;
	}
	return c;

fail:
	for (size_t i = 0; i < init_done; i++) {
		pthread_mutex_destroy(&c->shards[i].lock);
		free(c->shards[i].buckets);
		free(c->shards[i].tag_buckets);
	}
	free(c->shards);
	free(c);
	return NULL;
}

void hw_cdn_cache_free(hw_cdn_cache *c) {
	if (!c) return;
	for (size_t i = 0; i < c->nshards; i++) {
		cdn_shard *sh = &c->shards[i];
		cdn_slot *s = sh->lru_head;
		while (s) {
			cdn_slot *next = s->lru_next;
			slot_unindex_tags(sh, s, NULL);
			slot_free(s);
			s = next;
		}
		for (size_t j = 0; j < sh->ntag_buckets; j++) {
			cdn_tag_bucket *b = sh->tag_buckets[j];
			while (b) {
				cdn_tag_bucket *next = b->hnext;
				free(b);
				b = next;
			}
		}
		pthread_mutex_destroy(&sh->lock);
		free(sh->buckets);
		free(sh->tag_buckets);
	}
	free(c->shards);
	free(c);
}

void hw_cdn_cache_set_clock(hw_cdn_cache *c, uint64_t (*now_ms_fn)(void *ctx), void *ctx) {
	if (!c) return;
	atomic_store_explicit(&c->now_ms_ctx, ctx, memory_order_relaxed);
	atomic_store_explicit(&c->now_ms_fn, now_ms_fn, memory_order_release);
}

int hw_cdn_parse_tags(const char *header_val, char out[][HW_CDN_TAG_MAX], int max_tags) {
	if (!header_val || !out || max_tags <= 0) return 0;
	int count = 0;
	const char *p = header_val;
	while (*p && count < max_tags) {
		while (*p && (*p == ',' || *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
		size_t len = (size_t)(p - start);
		if (len == 0) continue;
		if (len >= HW_CDN_TAG_MAX) len = HW_CDN_TAG_MAX - 1;
		int dup = 0;
		for (int i = 0; i < count; i++) {
			if (strlen(out[i]) == len && memcmp(out[i], start, len) == 0) {
				dup = 1;
				break;
			}
		}
		if (dup) continue;
		memcpy(out[count], start, len);
		out[count][len] = '\0';
		count++;
	}
	return count;
}

static void cache_enforce_global_cap(hw_cdn_cache *c, size_t skip_si, cdn_slot **deferred, uint64_t *evicted) {
	if (c->nshards <= 1u) return;
	for (int pass = 0; pass < 2; pass++) {
		if (atomic_load_explicit(&c->bytes_used, memory_order_relaxed) <= c->max_bytes &&
		    atomic_load_explicit(&c->entries, memory_order_relaxed) <= c->max_entries) {
			break;
		}
		for (size_t k = 1; k < c->nshards; k++) {
			if (atomic_load_explicit(&c->bytes_used, memory_order_relaxed) <= c->max_bytes &&
			    atomic_load_explicit(&c->entries, memory_order_relaxed) <= c->max_entries) {
				break;
			}
			cdn_shard *os = &c->shards[(skip_si + k) & (c->nshards - 1u)];
			if (pass == 0) {
				if (pthread_mutex_trylock(&os->lock) != 0) continue;
			} else {
				pthread_mutex_lock(&os->lock);
			}
			while ((atomic_load_explicit(&c->bytes_used, memory_order_relaxed) > c->max_bytes ||
			        atomic_load_explicit(&c->entries, memory_order_relaxed) > c->max_entries) &&
			       os->lru_tail) {
				shard_detach_slot(c, os, os->lru_tail, NULL, deferred);
				(*evicted)++;
			}
			pthread_mutex_unlock(&os->lock);
		}
	}
}

int hw_cdn_cache_put(hw_cdn_cache *c, const hw_cdn_key *key, const hw_cdn_put_opts *opts) {
	if (!c || !key || !key->host || !*key->host || !key->path || !*key->path || !opts) return -1;
	if (opts->body_len > 0 && !opts->body) return -1;
	if (opts->body_len > c->max_bytes) return 1;

	hw_cdn_entry *e = calloc(1, sizeof(*e));
	if (!e) return -1;
	atomic_init(&e->refs, 1);

	if (opts->body_len > 0) {
		e->body = malloc(opts->body_len);
		if (!e->body) {
			free(e);
			return -1;
		}
		memcpy(e->body, opts->body, opts->body_len);
	}
	e->body_len = opts->body_len;
	e->status = opts->status ? opts->status : 200;
	if (opts->content_type) snprintf(e->content_type, sizeof(e->content_type), "%s", opts->content_type);
	if (opts->content_encoding) {
		snprintf(e->content_encoding, sizeof(e->content_encoding), "%s", opts->content_encoding);
	} else {
		normalize_encoding(key->encoding, e->content_encoding);
	}
	if (opts->etag) snprintf(e->etag, sizeof(e->etag), "%s", opts->etag);
	e->last_modified = opts->last_modified;
	if (opts->cache_control) snprintf(e->cache_control, sizeof(e->cache_control), "%s", opts->cache_control);
	if (opts->vary) snprintf(e->vary, sizeof(e->vary), "%s", opts->vary);
	if (opts->tags_hdr) e->tag_count = hw_cdn_parse_tags(opts->tags_hdr, e->tags, HW_CDN_MAX_TAGS);

	cdn_slot *s = calloc(1, sizeof(*s));
	if (!s) {
		hw_cdn_entry_unref(e);
		return -1;
	}
	const char *origin = key->vary_origin_val ? key->vary_origin_val : "";
	s->host = dup_lower_str(key->host);
	s->path = dup_str(key->path);
	s->origin = dup_str(origin);
	normalize_encoding(key->encoding, s->encoding);
	s->entry = e;
	if (!s->host || !s->path || !s->origin) {
		slot_free(s);
		return -1;
	}
	s->hash = key_hash(s->host, s->path, s->encoding, s->origin);

	uint64_t now = cache_now_ms(c);
	if (opts->ttl_ms > 0) {
		e->expires_ms = now + opts->ttl_ms;
		e->stale_until_ms = opts->swr_ms > 0 ? e->expires_ms + opts->swr_ms : e->expires_ms;
	} else if (opts->swr_ms > 0) {
		e->expires_ms = now;
		e->stale_until_ms = now + opts->swr_ms;
	}

	size_t si = shard_index(c, s->hash);
	cdn_shard *sh = &c->shards[si];
	cdn_slot *deferred = NULL;
	uint64_t evicted = 0;

	pthread_mutex_lock(&sh->lock);
	if (slot_index_tags(sh, s) != 0) {
		pthread_mutex_unlock(&sh->lock);
		slot_free(s);
		return -1;
	}

	// Replace existing slot with the same Vary-aware key before checking eviction budgets.
	cdn_slot *old = shard_find_slot(sh, s->host, s->path, s->encoding, s->origin, s->hash);
	if (old) shard_detach_slot(c, sh, old, NULL, &deferred);

	while ((sh->bytes_used + e->body_len > sh->bytes_max || sh->entries >= sh->entries_max) && sh->lru_tail) {
		shard_detach_slot(c, sh, sh->lru_tail, NULL, &deferred);
		evicted++;
	}

	size_t idx = (size_t)(s->hash & (sh->nbuckets - 1));
	s->hnext = sh->buckets[idx];
	sh->buckets[idx] = s;
	lru_push_front(sh, s);
	sh->bytes_used += e->body_len;
	sh->entries++;
	size_t total_b = atomic_fetch_add_explicit(&c->bytes_used, e->body_len, memory_order_relaxed) + e->body_len;
	size_t total_e = atomic_fetch_add_explicit(&c->entries, 1, memory_order_relaxed) + 1;
	pthread_mutex_unlock(&sh->lock);

	if (total_b > c->max_bytes || total_e > c->max_entries) {
		cache_enforce_global_cap(c, si, &deferred, &evicted);
	}
	if (evicted > 0) atomic_fetch_add_explicit(&c->evictions, evicted, memory_order_relaxed);
	slot_free_list(deferred);
	return 0;
}

hw_cdn_entry *hw_cdn_cache_get(hw_cdn_cache *c, const hw_cdn_key *key, enum hw_cdn_status *status_out) {
	if (status_out) *status_out = HW_CDN_MISS;
	if (!c || !key || !key->host || !*key->host || !key->path || !*key->path) return NULL;

	const char *origin = key->vary_origin_val ? key->vary_origin_val : "";
	char enc_tmp[16];
	normalize_encoding(key->encoding, enc_tmp);
	uint64_t h = key_hash(key->host, key->path, enc_tmp, origin);
	uint64_t now = cache_now_ms(c);
	cdn_shard *sh = &c->shards[shard_index(c, h)];
	cdn_slot *deferred = NULL;

	pthread_mutex_lock(&sh->lock);
	cdn_slot *s = shard_find_slot(sh, key->host, key->path, enc_tmp, origin, h);
	if (!s) {
		pthread_mutex_unlock(&sh->lock);
		atomic_fetch_add_explicit(&c->misses, 1, memory_order_relaxed);
		return NULL;
	}

	hw_cdn_entry *e = s->entry;
	if (e->expires_ms > 0 && now < e->expires_ms) {
		if (sh->lru_head != s) {
			lru_unlink(sh, s);
			lru_push_front(sh, s);
		}
		hw_cdn_entry_ref(e);
		pthread_mutex_unlock(&sh->lock);
		atomic_fetch_add_explicit(&c->hits, 1, memory_order_relaxed);
		if (status_out) *status_out = HW_CDN_HIT;
		return e;
	}
	if (now < e->stale_until_ms) {
		if (sh->lru_head != s) {
			lru_unlink(sh, s);
			lru_push_front(sh, s);
		}
		hw_cdn_entry_ref(e);
		pthread_mutex_unlock(&sh->lock);
		atomic_fetch_add_explicit(&c->stale_hits, 1, memory_order_relaxed);
		if (status_out) *status_out = HW_CDN_STALE;
		return e;
	}

	// Past stale_until_ms: evict expired slot and report MISS.
	shard_detach_slot(c, sh, s, NULL, &deferred);
	pthread_mutex_unlock(&sh->lock);
	slot_free_list(deferred);
	atomic_fetch_add_explicit(&c->misses, 1, memory_order_relaxed);
	return NULL;
}

int hw_cdn_cache_revalidate(hw_cdn_cache *c, const hw_cdn_key *key, uint64_t ttl_ms, uint64_t swr_ms,
                            const char *new_etag, int64_t new_last_modified) {
	if (!c || !key || !key->host || !*key->host || !key->path || !*key->path) return -1;

	const char *origin = key->vary_origin_val ? key->vary_origin_val : "";
	char enc_tmp[16];
	normalize_encoding(key->encoding, enc_tmp);
	uint64_t h = key_hash(key->host, key->path, enc_tmp, origin);
	uint64_t now = cache_now_ms(c);
	cdn_shard *sh = &c->shards[shard_index(c, h)];

	pthread_mutex_lock(&sh->lock);
	cdn_slot *s = shard_find_slot(sh, key->host, key->path, enc_tmp, origin, h);
	if (!s) {
		pthread_mutex_unlock(&sh->lock);
		return 1;
	}

	hw_cdn_entry *old = s->entry;
	hw_cdn_entry *ne = calloc(1, sizeof(*ne));
	if (!ne) {
		pthread_mutex_unlock(&sh->lock);
		return -1;
	}
	atomic_init(&ne->refs, 1);
	if (old->body_len > 0) {
		ne->body = malloc(old->body_len);
		if (!ne->body) {
			free(ne);
			pthread_mutex_unlock(&sh->lock);
			return -1;
		}
		memcpy(ne->body, old->body, old->body_len);
	}
	ne->body_len = old->body_len;
	ne->status = old->status;
	memcpy(ne->content_type, old->content_type, sizeof(ne->content_type));
	memcpy(ne->content_encoding, old->content_encoding, sizeof(ne->content_encoding));
	if (new_etag && *new_etag) {
		snprintf(ne->etag, sizeof(ne->etag), "%s", new_etag);
	} else {
		memcpy(ne->etag, old->etag, sizeof(ne->etag));
	}
	ne->last_modified = new_last_modified > 0 ? new_last_modified : old->last_modified;
	memcpy(ne->cache_control, old->cache_control, sizeof(ne->cache_control));
	memcpy(ne->vary, old->vary, sizeof(ne->vary));
	memcpy(ne->tags, old->tags, sizeof(ne->tags));
	ne->tag_count = old->tag_count;

	if (ttl_ms > 0) {
		ne->expires_ms = now + ttl_ms;
		ne->stale_until_ms = swr_ms > 0 ? ne->expires_ms + swr_ms : ne->expires_ms;
	} else if (swr_ms > 0) {
		ne->expires_ms = now;
		ne->stale_until_ms = now + swr_ms;
	}

	s->entry = ne;
	if (sh->lru_head != s) {
		lru_unlink(sh, s);
		lru_push_front(sh, s);
	}
	pthread_mutex_unlock(&sh->lock);
	atomic_fetch_add_explicit(&c->revalidations, 1, memory_order_relaxed);
	hw_cdn_entry_unref(old);
	return 0;
}

size_t hw_cdn_cache_purge_tag(hw_cdn_cache *c, const char *tag) {
	if (!c || !tag || !*tag) return 0;

	uint64_t h = hash_str(tag);
	size_t purged = 0;
	cdn_slot *deferred = NULL;

	for (size_t i = 0; i < c->nshards; i++) {
		cdn_shard *sh = &c->shards[i];
		pthread_mutex_lock(&sh->lock);
		cdn_tag_bucket *b = tag_bucket_find(sh, tag, h);
		if (b) {
			while (b->head) {
				cdn_slot *s = b->head->slot;
				// NOLINTNEXTLINE(clang-analyzer-unix.Malloc) -- slot_unindex_tags unlinks b->head before free
				shard_detach_slot(c, sh, s, b, &deferred);
				purged++;
			}
			tag_bucket_free_if_empty(sh, b);
		}
		pthread_mutex_unlock(&sh->lock);
	}
	if (purged > 0) atomic_fetch_add_explicit(&c->tag_purges, purged, memory_order_relaxed);
	slot_free_list(deferred);
	return purged;
}

size_t hw_cdn_cache_purge_host(hw_cdn_cache *c, const char *host) {
	if (!c || !host || !*host) return 0;

	size_t purged = 0;
	cdn_slot *deferred = NULL;
	for (size_t i = 0; i < c->nshards; i++) {
		cdn_shard *sh = &c->shards[i];
		pthread_mutex_lock(&sh->lock);
		cdn_slot *s = sh->lru_head;
		while (s) {
			cdn_slot *next = s->lru_next;
			if (str_eq_lower(s->host, host)) {
				shard_detach_slot(c, sh, s, NULL, &deferred);
				purged++;
			}
			s = next;
		}
		pthread_mutex_unlock(&sh->lock);
	}
	slot_free_list(deferred);
	return purged;
}

size_t hw_cdn_cache_purge_prefix(hw_cdn_cache *c, const char *host, const char *path_prefix) {
	if (!c || !host || !*host || !path_prefix) return 0;

	size_t plen = strlen(path_prefix);
	size_t purged = 0;
	cdn_slot *deferred = NULL;
	for (size_t i = 0; i < c->nshards; i++) {
		cdn_shard *sh = &c->shards[i];
		pthread_mutex_lock(&sh->lock);
		cdn_slot *s = sh->lru_head;
		while (s) {
			cdn_slot *next = s->lru_next;
			if (str_eq_lower(s->host, host) && strncmp(s->path, path_prefix, plen) == 0) {
				shard_detach_slot(c, sh, s, NULL, &deferred);
				purged++;
			}
			s = next;
		}
		pthread_mutex_unlock(&sh->lock);
	}
	slot_free_list(deferred);
	return purged;
}

static const char *etag_weak_body(const char *s, size_t len, size_t *out_len) {
	if (len >= 2 && s[0] == 'W' && s[1] == '/') {
		s += 2;
		len -= 2;
	}
	*out_len = len;
	return s;
}

int hw_cdn_check_conditional(const hw_cdn_entry *e, const char *if_none_match, int64_t if_modified_since) {
	if (!e) return 0;

	if (if_none_match) {
		const char *p = if_none_match;
		while (*p == ' ' || *p == '\t') p++;
		if (*p != '\0') {
			size_t entry_len = 0;
			const char *entry_body = etag_weak_body(e->etag, strlen(e->etag), &entry_len);
			while (*p) {
				while (*p == ' ' || *p == '\t' || *p == ',') p++;
				if (!*p) break;
				const char *tok = p;
				int in_quote = 0;
				while (*p) {
					if (*p == '"') {
						in_quote = !in_quote;
					} else if (*p == ',' && !in_quote) {
						break;
					}
					p++;
				}
				const char *end = p;
				while (end > tok && (end[-1] == ' ' || end[-1] == '\t')) end--;
				size_t tlen = (size_t)(end - tok);
				if (tlen == 1 && tok[0] == '*') return 1;
				if (entry_len > 0) {
					size_t wb_len = 0;
					const char *wb = etag_weak_body(tok, tlen, &wb_len);
					if (wb_len == entry_len && memcmp(wb, entry_body, entry_len) == 0) return 1;
				}
			}
			// RFC 9110 Section 13.1.3: ignore If-Modified-Since when If-None-Match is present.
			return 0;
		}
	}

	if (if_modified_since > 0 && e->last_modified > 0 && e->last_modified <= if_modified_since) return 1;
	return 0;
}

static int parse_u64_digits(const char **pp, uint64_t *out) {
	const char *p = *pp;
	if (!isdigit((unsigned char)*p)) return -1;
	uint64_t val = 0;
	while (isdigit((unsigned char)*p)) {
		uint64_t d = (uint64_t)(*p - '0');
		if (val > (UINT64_MAX - d) / 10u) return -1;
		val = val * 10u + d;
		p++;
	}
	*pp = p;
	*out = val;
	return 0;
}

static int if_range_matches(const hw_cdn_entry *e, const char *if_range_hdr) {
	const char *p = if_range_hdr;
	while (*p == ' ' || *p == '\t') p++;
	if (!*p) return 1;
	const char *end = p + strlen(p);
	while (end > p && (end[-1] == ' ' || end[-1] == '\t')) end--;
	size_t len = (size_t)(end - p);
	// RFC 9110 Section 13.1.5: If-Range requires strong ETag comparison (W/ never matches).
	if (len < 2 || p[0] != '"' || p[len - 1] != '"') return 0;
	if (e->etag[0] != '"') return 0;
	return strlen(e->etag) == len && memcmp(e->etag, p, len) == 0;
}

static int is_bytes_prefix(const char *p) {
	static const char target[] = "bytes=";
	for (size_t i = 0; i < 6; i++) {
		unsigned char ch = (unsigned char)p[i];
		if (ch >= 'A' && ch <= 'Z') ch = (unsigned char)(ch + ('a' - 'A'));
		if (ch != (unsigned char)target[i]) return 0;
	}
	return 1;
}

int hw_cdn_slice_range(const hw_cdn_entry *e, const char *range_hdr, const char *if_range_hdr, uint64_t *off_out,
                       uint64_t *len_out, int *status_out) {
	if (!e || !off_out || !len_out || !status_out) return -1;

	*off_out = 0;
	*len_out = (uint64_t)e->body_len;
	*status_out = 200;

	if (!range_hdr || !*range_hdr) return 0;
	if (if_range_hdr && *if_range_hdr && !if_range_matches(e, if_range_hdr)) return 0;

	const char *p = range_hdr;
	while (*p == ' ' || *p == '\t') p++;
	if (!is_bytes_prefix(p)) return 0;
	p += 6;
	while (*p == ' ' || *p == '\t') p++;

	// Multi-range requests fall back to 200 full body to preserve single-slice zero-copy serving.
	if (strchr(p, ',') != NULL) return 0;

	uint64_t total = (uint64_t)e->body_len;

	if (*p == '-') {
		p++;
		uint64_t suffix = 0;
		if (parse_u64_digits(&p, &suffix) != 0) return 0;
		while (*p == ' ' || *p == '\t') p++;
		if (*p != '\0') return 0;
		if (total == 0 || suffix == 0) {
			*off_out = 0;
			*len_out = 0;
			*status_out = 416;
			return 0;
		}
		if (suffix >= total) {
			*off_out = 0;
			*len_out = total;
		} else {
			*off_out = total - suffix;
			*len_out = suffix;
		}
		*status_out = 206;
		return 0;
	}

	uint64_t start = 0;
	if (parse_u64_digits(&p, &start) != 0) return 0;
	if (*p != '-') return 0;
	p++;

	if (*p == '\0' || *p == ' ' || *p == '\t') {
		while (*p == ' ' || *p == '\t') p++;
		if (*p != '\0') return 0;
		if (start >= total) {
			*off_out = 0;
			*len_out = 0;
			*status_out = 416;
			return 0;
		}
		*off_out = start;
		*len_out = total - start;
		*status_out = 206;
		return 0;
	}

	uint64_t end = 0;
	if (parse_u64_digits(&p, &end) != 0) return 0;
	while (*p == ' ' || *p == '\t') p++;
	if (*p != '\0') return 0;

	if (start > end || start >= total) {
		*off_out = 0;
		*len_out = 0;
		*status_out = 416;
		return 0;
	}
	if (end >= total) end = total - 1;
	*off_out = start;
	*len_out = end - start + 1;
	*status_out = 206;
	return 0;
}

const char *hw_cdn_status_str(enum hw_cdn_status st) {
	switch (st) {
	case HW_CDN_HIT:
		return "HIT";
	case HW_CDN_MISS:
		return "MISS";
	case HW_CDN_STALE:
		return "STALE";
	case HW_CDN_REVALIDATED:
		return "REVALIDATED";
	case HW_CDN_BYPASS:
		return "BYPASS";
	}
	return "MISS";
}

void hw_cdn_cache_stats(hw_cdn_cache *c, hw_cdn_stats *out) {
	if (!out) return;
	memset(out, 0, sizeof(*out));
	if (!c) return;
	out->hits = atomic_load_explicit(&c->hits, memory_order_relaxed);
	out->misses = atomic_load_explicit(&c->misses, memory_order_relaxed);
	out->stale_hits = atomic_load_explicit(&c->stale_hits, memory_order_relaxed);
	out->revalidations = atomic_load_explicit(&c->revalidations, memory_order_relaxed);
	out->evictions = atomic_load_explicit(&c->evictions, memory_order_relaxed);
	out->tag_purges = atomic_load_explicit(&c->tag_purges, memory_order_relaxed);
	out->bytes_used = atomic_load_explicit(&c->bytes_used, memory_order_relaxed);
	out->entries = atomic_load_explicit(&c->entries, memory_order_relaxed);
}
