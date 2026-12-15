/*
 * server/cdn_cache.c - Thread-safe LRU CDN cache with Vary-aware keying, inverted surrogate-key
 * tag index, ETag/Last-Modified conditional validation, stale-while-revalidate, and zero-copy
 * HTTP 206 byte-range slicing.
 */
#if !defined(_GNU_SOURCE) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "cdn_cache.h"

#include <ctype.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CDN_KEY_BUCKETS 1024u
#define CDN_TAG_BUCKETS 512u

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

// Owned exclusively by hw_cdn_cache under c->lock; entry itself is immutable and refcounted.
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

struct hw_cdn_cache {
	pthread_mutex_t lock;
	cdn_slot **buckets;
	size_t nbuckets;
	cdn_tag_bucket **tag_buckets;
	size_t ntag_buckets;
	cdn_slot *lru_head; // most recently used
	cdn_slot *lru_tail; // least recently used
	size_t max_bytes;
	size_t max_entries;
	size_t bytes_used;
	size_t entries;
	uint64_t hits;
	uint64_t misses;
	uint64_t stale_hits;
	uint64_t revalidations;
	uint64_t evictions;
	uint64_t tag_purges;
	uint64_t (*now_ms_fn)(void *ctx);
	void *now_ms_ctx;
};

static uint64_t monotonic_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

static uint64_t cache_now_ms(const hw_cdn_cache *c) {
	if (c->now_ms_fn) return c->now_ms_fn(c->now_ms_ctx);
	return monotonic_ms();
}

static uint64_t fnv1a_init(void) {
	return UINT64_C(14695981039346656037);
}

static uint64_t fnv1a_bytes(uint64_t h, const void *data, size_t len) {
	const unsigned char *p = (const unsigned char *)data;
	for (size_t i = 0; i < len; i++) {
		h ^= p[i];
		h *= UINT64_C(1099511628211);
	}
	return h;
}

static uint64_t fnv1a_str(const char *s) {
	return fnv1a_bytes(fnv1a_init(), s, strlen(s));
}

static uint64_t fnv1a_lower_str(uint64_t h, const char *s) {
	for (; *s; s++) {
		unsigned char ch = (unsigned char)*s;
		if (ch >= 'A' && ch <= 'Z') ch = (unsigned char)(ch + ('a' - 'A'));
		h ^= ch;
		h *= UINT64_C(1099511628211);
	}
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
	static const unsigned char sep = 0xff;
	uint64_t h = fnv1a_init();
	h = fnv1a_lower_str(h, host);
	h = fnv1a_bytes(h, &sep, 1);
	h = fnv1a_bytes(h, path, strlen(path));
	h = fnv1a_bytes(h, &sep, 1);
	h = fnv1a_lower_str(h, encoding);
	h = fnv1a_bytes(h, &sep, 1);
	h = fnv1a_bytes(h, origin, strlen(origin));
	return h;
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

static void lru_unlink(hw_cdn_cache *c, cdn_slot *s) {
	if (s->lru_prev) {
		s->lru_prev->lru_next = s->lru_next;
	} else if (c->lru_head == s) {
		c->lru_head = s->lru_next;
	}
	if (s->lru_next) {
		s->lru_next->lru_prev = s->lru_prev;
	} else if (c->lru_tail == s) {
		c->lru_tail = s->lru_prev;
	}
	s->lru_prev = NULL;
	s->lru_next = NULL;
}

static void lru_push_front(hw_cdn_cache *c, cdn_slot *s) {
	s->lru_prev = NULL;
	s->lru_next = c->lru_head;
	if (c->lru_head) {
		c->lru_head->lru_prev = s;
	} else {
		c->lru_tail = s;
	}
	c->lru_head = s;
}

static void hash_unlink(hw_cdn_cache *c, cdn_slot *s) {
	size_t idx = (size_t)(s->hash & (c->nbuckets - 1));
	cdn_slot **pp = &c->buckets[idx];
	while (*pp) {
		if (*pp == s) {
			*pp = s->hnext;
			s->hnext = NULL;
			return;
		}
		pp = &(*pp)->hnext;
	}
}

static cdn_tag_bucket *tag_bucket_find(hw_cdn_cache *c, const char *tag, uint64_t h) {
	size_t idx = (size_t)(h & (c->ntag_buckets - 1));
	cdn_tag_bucket *b = c->tag_buckets[idx];
	while (b) {
		if (b->hash == h && strcmp(b->tag, tag) == 0) return b;
		b = b->hnext;
	}
	return NULL;
}

static cdn_tag_bucket *tag_bucket_get_or_create(hw_cdn_cache *c, const char *tag) {
	uint64_t h = fnv1a_str(tag);
	cdn_tag_bucket *b = tag_bucket_find(c, tag, h);
	if (b) return b;
	b = calloc(1, sizeof(*b));
	if (!b) return NULL;
	snprintf(b->tag, sizeof(b->tag), "%s", tag);
	b->hash = h;
	size_t idx = (size_t)(h & (c->ntag_buckets - 1));
	b->hnext = c->tag_buckets[idx];
	c->tag_buckets[idx] = b;
	return b;
}

static void tag_bucket_free_if_empty(hw_cdn_cache *c, cdn_tag_bucket *b) {
	if (b->head != NULL) return;
	size_t idx = (size_t)(b->hash & (c->ntag_buckets - 1));
	cdn_tag_bucket **pp = &c->tag_buckets[idx];
	while (*pp) {
		if (*pp == b) {
			*pp = b->hnext;
			free(b);
			return;
		}
		pp = &(*pp)->hnext;
	}
}

static int slot_index_tags(hw_cdn_cache *c, cdn_slot *s) {
	s->tag_link_count = 0;
	for (int i = 0; i < s->entry->tag_count; i++) {
		cdn_tag_bucket *b = tag_bucket_get_or_create(c, s->entry->tags[i]);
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
				tag_bucket_free_if_empty(c, ob);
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

static void slot_unindex_tags(hw_cdn_cache *c, cdn_slot *s, cdn_tag_bucket *keep_bucket) {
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
		if (b != keep_bucket) tag_bucket_free_if_empty(c, b);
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

static void cache_remove_slot(hw_cdn_cache *c, cdn_slot *s, cdn_tag_bucket *keep_bucket) {
	lru_unlink(c, s);
	hash_unlink(c, s);
	slot_unindex_tags(c, s, keep_bucket);
	c->bytes_used -= s->entry->body_len;
	c->entries--;
	slot_free(s);
}

static cdn_slot *cache_find_slot(hw_cdn_cache *c, const hw_cdn_key *key, char enc_out[16], uint64_t *hash_out) {
	const char *origin = key->vary_origin_val ? key->vary_origin_val : "";
	normalize_encoding(key->encoding, enc_out);
	uint64_t h = key_hash(key->host, key->path, enc_out, origin);
	if (hash_out) *hash_out = h;
	size_t idx = (size_t)(h & (c->nbuckets - 1));
	cdn_slot *s = c->buckets[idx];
	while (s) {
		if (slot_matches_key(s, key->host, key->path, enc_out, origin, h)) return s;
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
	c->nbuckets = CDN_KEY_BUCKETS;
	c->ntag_buckets = CDN_TAG_BUCKETS;
	c->buckets = calloc(c->nbuckets, sizeof(*c->buckets));
	c->tag_buckets = calloc(c->ntag_buckets, sizeof(*c->tag_buckets));
	if (!c->buckets || !c->tag_buckets) goto fail;
	if (pthread_mutex_init(&c->lock, NULL) != 0) goto fail;
	c->max_bytes = max_bytes ? max_bytes : HW_CDN_DEFAULT_BYTES;
	c->max_entries = max_entries ? max_entries : HW_CDN_DEFAULT_ENTRIES;
	return c;

fail:
	free(c->buckets);
	free(c->tag_buckets);
	free(c);
	return NULL;
}

void hw_cdn_cache_free(hw_cdn_cache *c) {
	if (!c) return;
	cdn_slot *s = c->lru_head;
	while (s) {
		cdn_slot *next = s->lru_next;
		slot_unindex_tags(c, s, NULL);
		slot_free(s);
		s = next;
	}
	for (size_t i = 0; i < c->ntag_buckets; i++) {
		cdn_tag_bucket *b = c->tag_buckets[i];
		while (b) {
			cdn_tag_bucket *next = b->hnext;
			free(b);
			b = next;
		}
	}
	pthread_mutex_destroy(&c->lock);
	free(c->buckets);
	free(c->tag_buckets);
	free(c);
}

void hw_cdn_cache_set_clock(hw_cdn_cache *c, uint64_t (*now_ms_fn)(void *ctx), void *ctx) {
	if (!c) return;
	pthread_mutex_lock(&c->lock);
	c->now_ms_fn = now_ms_fn;
	c->now_ms_ctx = ctx;
	pthread_mutex_unlock(&c->lock);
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

	pthread_mutex_lock(&c->lock);
	uint64_t now = cache_now_ms(c);
	if (opts->ttl_ms > 0) {
		e->expires_ms = now + opts->ttl_ms;
		e->stale_until_ms = opts->swr_ms > 0 ? e->expires_ms + opts->swr_ms : e->expires_ms;
	} else if (opts->swr_ms > 0) {
		e->expires_ms = now;
		e->stale_until_ms = now + opts->swr_ms;
	}

	if (slot_index_tags(c, s) != 0) {
		pthread_mutex_unlock(&c->lock);
		slot_free(s);
		return -1;
	}

	// Replace existing slot with the same Vary-aware key before checking eviction budgets.
	char enc_tmp[16];
	cdn_slot *old = cache_find_slot(c, key, enc_tmp, NULL);
	if (old) cache_remove_slot(c, old, NULL);

	while ((c->bytes_used + e->body_len > c->max_bytes || c->entries >= c->max_entries) && c->lru_tail) {
		cache_remove_slot(c, c->lru_tail, NULL);
		c->evictions++;
	}

	size_t idx = (size_t)(s->hash & (c->nbuckets - 1));
	s->hnext = c->buckets[idx];
	c->buckets[idx] = s;
	lru_push_front(c, s);
	c->bytes_used += e->body_len;
	c->entries++;
	pthread_mutex_unlock(&c->lock);
	return 0;
}

hw_cdn_entry *hw_cdn_cache_get(hw_cdn_cache *c, const hw_cdn_key *key, enum hw_cdn_status *status_out) {
	if (status_out) *status_out = HW_CDN_MISS;
	if (!c || !key || !key->host || !*key->host || !key->path || !*key->path) return NULL;

	pthread_mutex_lock(&c->lock);
	char enc_tmp[16];
	cdn_slot *s = cache_find_slot(c, key, enc_tmp, NULL);
	if (!s) {
		c->misses++;
		pthread_mutex_unlock(&c->lock);
		return NULL;
	}

	uint64_t now = cache_now_ms(c);
	hw_cdn_entry *e = s->entry;
	if (e->expires_ms == 0 || now < e->expires_ms) {
		lru_unlink(c, s);
		lru_push_front(c, s);
		hw_cdn_entry_ref(e);
		c->hits++;
		if (status_out) *status_out = HW_CDN_HIT;
		pthread_mutex_unlock(&c->lock);
		return e;
	}
	if (now < e->stale_until_ms) {
		lru_unlink(c, s);
		lru_push_front(c, s);
		hw_cdn_entry_ref(e);
		c->stale_hits++;
		if (status_out) *status_out = HW_CDN_STALE;
		pthread_mutex_unlock(&c->lock);
		return e;
	}

	// Past stale_until_ms: evict expired slot and report MISS.
	cache_remove_slot(c, s, NULL);
	c->misses++;
	pthread_mutex_unlock(&c->lock);
	return NULL;
}

int hw_cdn_cache_revalidate(hw_cdn_cache *c, const hw_cdn_key *key, uint64_t ttl_ms, uint64_t swr_ms,
                            const char *new_etag, int64_t new_last_modified) {
	if (!c || !key || !key->host || !*key->host || !key->path || !*key->path) return -1;

	pthread_mutex_lock(&c->lock);
	char enc_tmp[16];
	cdn_slot *s = cache_find_slot(c, key, enc_tmp, NULL);
	if (!s) {
		pthread_mutex_unlock(&c->lock);
		return 1;
	}

	hw_cdn_entry *old = s->entry;
	hw_cdn_entry *ne = calloc(1, sizeof(*ne));
	if (!ne) {
		pthread_mutex_unlock(&c->lock);
		return -1;
	}
	atomic_init(&ne->refs, 1);
	if (old->body_len > 0) {
		ne->body = malloc(old->body_len);
		if (!ne->body) {
			free(ne);
			pthread_mutex_unlock(&c->lock);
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

	uint64_t now = cache_now_ms(c);
	if (ttl_ms > 0) {
		ne->expires_ms = now + ttl_ms;
		ne->stale_until_ms = swr_ms > 0 ? ne->expires_ms + swr_ms : ne->expires_ms;
	} else if (swr_ms > 0) {
		ne->expires_ms = now;
		ne->stale_until_ms = now + swr_ms;
	}

	s->entry = ne;
	lru_unlink(c, s);
	lru_push_front(c, s);
	c->revalidations++;
	hw_cdn_entry_unref(old);
	pthread_mutex_unlock(&c->lock);
	return 0;
}

size_t hw_cdn_cache_purge_tag(hw_cdn_cache *c, const char *tag) {
	if (!c || !tag || !*tag) return 0;

	pthread_mutex_lock(&c->lock);
	uint64_t h = fnv1a_str(tag);
	cdn_tag_bucket *b = tag_bucket_find(c, tag, h);
	if (!b) {
		pthread_mutex_unlock(&c->lock);
		return 0;
	}

	size_t purged = 0;
	while (b->head) {
		cdn_slot *s = b->head->slot;
		// NOLINTNEXTLINE(clang-analyzer-unix.Malloc) -- slot_unindex_tags unlinks b->head before slot_free(s)
		cache_remove_slot(c, s, b);
		purged++;
	}
	tag_bucket_free_if_empty(c, b);
	c->tag_purges += purged;
	pthread_mutex_unlock(&c->lock);
	return purged;
}

size_t hw_cdn_cache_purge_host(hw_cdn_cache *c, const char *host) {
	if (!c || !host || !*host) return 0;

	pthread_mutex_lock(&c->lock);
	size_t purged = 0;
	cdn_slot *s = c->lru_head;
	while (s) {
		cdn_slot *next = s->lru_next;
		if (str_eq_lower(s->host, host)) {
			cache_remove_slot(c, s, NULL);
			purged++;
		}
		s = next;
	}
	pthread_mutex_unlock(&c->lock);
	return purged;
}

size_t hw_cdn_cache_purge_prefix(hw_cdn_cache *c, const char *host, const char *path_prefix) {
	if (!c || !host || !*host || !path_prefix) return 0;

	size_t plen = strlen(path_prefix);
	pthread_mutex_lock(&c->lock);
	size_t purged = 0;
	cdn_slot *s = c->lru_head;
	while (s) {
		cdn_slot *next = s->lru_next;
		if (str_eq_lower(s->host, host) && strncmp(s->path, path_prefix, plen) == 0) {
			cache_remove_slot(c, s, NULL);
			purged++;
		}
		s = next;
	}
	pthread_mutex_unlock(&c->lock);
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
	pthread_mutex_lock(&c->lock);
	out->hits = c->hits;
	out->misses = c->misses;
	out->stale_hits = c->stale_hits;
	out->revalidations = c->revalidations;
	out->evictions = c->evictions;
	out->tag_purges = c->tag_purges;
	out->bytes_used = c->bytes_used;
	out->entries = c->entries;
	pthread_mutex_unlock(&c->lock);
}
