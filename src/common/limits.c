/*
 * holywisp/limits.h implementation.
 */
#include "holywisp/limits.h"

#include "holywisp/hw.h"
#include "holywisp/smap.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define LIMIT_SHARDS      16u
#define LIMIT_MAP_MIN_CAP 16u

static char LIM_TOMB_STORAGE;
#define LIM_TOMB (&LIM_TOMB_STORAGE)

static inline size_t shard_idx(uint32_t h) {
	return (size_t)(h & (LIMIT_SHARDS - 1u));
}

// Inline small keys inside map slots so IPv4/IPv6 rate-limit keys never call malloc/free.
// Key encoding in a slot:
//   hash == 0 && key == NULL       -> empty
//   hash == 0 && key == LIM_TOMB   -> tombstone
//   hash != 0 && key == NULL       -> live, string is in kbuf[]
//   hash != 0 && key != NULL       -> live, string is heap-allocated in key
static inline const char *slot_key_str(const char *key, const char *kbuf) {
	return key ? key : kbuf;
}

static inline int slot_is_live(uint32_t hash) {
	return hash != 0;
}

static inline void slot_free_key(char *key) {
	if (key && key != LIM_TOMB) free(key);
}

static inline char *alloc_key_if_needed(const char *key, size_t klen, char *kbuf, size_t kbuf_cap) {
	if (klen < kbuf_cap) {
		memcpy(kbuf, key, klen + 1);
		return NULL;
	}
	char *copy = malloc(klen + 1);
	if (copy) memcpy(copy, key, klen + 1);
	return copy;
}

// ---------------------------------------------------------------------------------- window

typedef struct win_slot {
	uint64_t start;
	char *key;
	uint32_t hash;
	int count;
	char kbuf[16]; // fits all IPv4 addresses (15 chars + NUL) in a 40-byte slot; longer keys use heap
} win_slot;

typedef struct win_shard {
	pthread_mutex_t lock;
	win_slot *slots;
	size_t cap;
	size_t count;
	size_t used;
	_Atomic size_t pub_count;
	uint8_t pad[48];
} win_shard;

struct hw_window {
	int limit;
	uint64_t window_ms;
	win_shard shards[LIMIT_SHARDS];
};

static int win_rehash(win_shard *sh, size_t new_cap) {
	win_slot *slots = calloc(new_cap, sizeof(*slots));
	if (!slots) return -1;
	size_t mask = new_cap - 1;
	for (size_t i = 0; i < sh->cap; i++) {
		win_slot *s = &sh->slots[i];
		if (!slot_is_live(s->hash)) continue;
		size_t idx = s->hash & mask;
		while (slot_is_live(slots[idx].hash)) idx = (idx + 1) & mask;
		slots[idx] = *s;
	}
	free(sh->slots);
	sh->slots = slots;
	sh->cap = new_cap;
	sh->used = sh->count;
	return 0;
}

hw_window *hw_window_new(int limit, uint64_t window_ms) {
	hw_window *w = calloc(1, sizeof(*w));
	if (!w) return NULL;
	w->limit = limit;
	w->window_ms = window_ms ? window_ms : 1000;
	for (size_t i = 0; i < LIMIT_SHARDS; i++) pthread_mutex_init(&w->shards[i].lock, NULL);
	return w;
}

void hw_window_free(hw_window *w) {
	if (!w) return;
	for (size_t si = 0; si < LIMIT_SHARDS; si++) {
		win_shard *sh = &w->shards[si];
		for (size_t i = 0; i < sh->cap; i++) {
			if (slot_is_live(sh->slots[i].hash)) slot_free_key(sh->slots[i].key);
		}
		free(sh->slots);
		pthread_mutex_destroy(&sh->lock);
	}
	free(w);
}

static int win_insert_slow(hw_window *w, win_shard *sh, const char *key, uint32_t hash, uint64_t now,
                           win_slot *dst) {
	if (sh->cap == 0) {
		if (win_rehash(sh, LIMIT_MAP_MIN_CAP) != 0) return 1; // OOM: fail open
		dst = NULL;
	} else if ((sh->used + 1) * 10 > sh->cap * 7) {
		size_t new_cap = sh->count * 2 > sh->cap ? sh->cap * 2 : sh->cap;
		if (win_rehash(sh, new_cap) != 0) return 1;
		dst = NULL;
	}
	if (!dst) {
		size_t mask = sh->cap - 1;
		size_t idx = hash & mask;
		while (slot_is_live(sh->slots[idx].hash) || sh->slots[idx].key != NULL) idx = (idx + 1) & mask;
		dst = &sh->slots[idx];
	}
	size_t klen = strlen(key);
	char *hkey = NULL;
	if (klen >= sizeof(dst->kbuf)) {
		hkey = alloc_key_if_needed(key, klen, dst->kbuf, sizeof(dst->kbuf));
		if (!hkey) return 1;
	} else {
		memcpy(dst->kbuf, key, klen + 1);
	}
	if (dst->key == NULL) sh->used++;
	dst->key = hkey;
	dst->hash = hash;
	dst->start = now;
	dst->count = 1;
	sh->count++;
	atomic_store_explicit(&sh->pub_count, sh->count, memory_order_release);
	return 1 <= w->limit;
}

int hw_window_allow(hw_window *w, const char *key) {
	if (!w || w->limit <= 0) return 1;
	uint64_t now = hw_now_ms();
	uint32_t hash = hw_str_hash(key);
	win_shard *sh = &w->shards[shard_idx(hash)];
	pthread_mutex_lock(&sh->lock);

	win_slot *dst = NULL;
	if (sh->cap > 0) {
		size_t mask = sh->cap - 1;
		size_t idx = hash & mask;
		win_slot *tomb = NULL;
		for (;;) {
			win_slot *s = &sh->slots[idx];
			if (s->hash == hash && strcmp(s->key ? s->key : s->kbuf, key) == 0) {
				if (now - s->start >= w->window_ms) {
					s->start = now;
					s->count = 0;
				}
				int allowed = (++s->count) <= w->limit;
				pthread_mutex_unlock(&sh->lock);
				return allowed;
			}
			if (s->hash == 0) {
				if (s->key == NULL) {
					dst = tomb ? tomb : s;
					break;
				}
				if (!tomb) tomb = s;
			}
			idx = (idx + 1) & mask;
		}
	}

	int allowed = win_insert_slow(w, sh, key, hash, now, dst);
	pthread_mutex_unlock(&sh->lock);
	return allowed;
}

static void win_clear_slot(win_shard *sh, win_slot *s) {
	slot_free_key(s->key);
	s->hash = 0;
	s->count = 0;
	s->start = 0;
	sh->count--;
	size_t mask = sh->cap - 1;
	size_t idx = (size_t)(s - sh->slots);
	if (!slot_is_live(sh->slots[(idx + 1) & mask].hash) && sh->slots[(idx + 1) & mask].key == NULL) {
		s->key = NULL;
		sh->used--;
		size_t prev = (idx - 1) & mask;
		while (prev != idx && !slot_is_live(sh->slots[prev].hash) && sh->slots[prev].key == LIM_TOMB) {
			sh->slots[prev].key = NULL;
			sh->used--;
			prev = (prev - 1) & mask;
		}
	} else {
		s->key = LIM_TOMB;
	}
}

void hw_window_evict(hw_window *w, uint64_t idle_ms) {
	if (!w) return;
	uint64_t now = hw_now_ms();
	uint64_t cutoff = now > idle_ms ? now - idle_ms : 0;
	for (size_t si = 0; si < LIMIT_SHARDS; si++) {
		win_shard *sh = &w->shards[si];
		if (atomic_load_explicit(&sh->pub_count, memory_order_acquire) == 0) continue;
		pthread_mutex_lock(&sh->lock);
		size_t before = sh->count;
		for (size_t i = 0; i < sh->cap; i++) {
			win_slot *s = &sh->slots[i];
			if (!slot_is_live(s->hash)) continue;
			if (s->start < cutoff) win_clear_slot(sh, s);
		}
		if (sh->count != before) atomic_store_explicit(&sh->pub_count, sh->count, memory_order_release);
		pthread_mutex_unlock(&sh->lock);
	}
}

size_t hw_window_count(hw_window *w) {
	if (!w) return 0;
	size_t total = 0;
	for (size_t si = 0; si < LIMIT_SHARDS; si++) {
		total += atomic_load_explicit(&w->shards[si].pub_count, memory_order_acquire);
	}
	return total;
}

// ---------------------------------------------------------------------------------- gauge

typedef struct gauge_slot {
	char *key;
	uint32_t hash;
	int count;
	char kbuf[16]; // fits all IPv4 addresses (15 chars + NUL) in a 32-byte slot; longer keys use heap
} gauge_slot;

typedef struct gauge_shard {
	pthread_mutex_t lock;
	gauge_slot *slots;
	size_t cap;
	size_t count;
	size_t used;
	_Atomic size_t pub_count;
	uint8_t pad[48];
} gauge_shard;

struct hw_gauge {
	int limit;
	gauge_shard shards[LIMIT_SHARDS];
};

static int gauge_rehash(gauge_shard *sh, size_t new_cap) {
	gauge_slot *slots = calloc(new_cap, sizeof(*slots));
	if (!slots) return -1;
	size_t mask = new_cap - 1;
	for (size_t i = 0; i < sh->cap; i++) {
		gauge_slot *s = &sh->slots[i];
		if (!slot_is_live(s->hash)) continue;
		size_t idx = s->hash & mask;
		while (slot_is_live(slots[idx].hash)) idx = (idx + 1) & mask;
		slots[idx] = *s;
	}
	free(sh->slots);
	sh->slots = slots;
	sh->cap = new_cap;
	sh->used = sh->count;
	return 0;
}

static void gauge_clear_slot(gauge_shard *sh, gauge_slot *s) {
	slot_free_key(s->key);
	s->hash = 0;
	s->count = 0;
	sh->count--;
	size_t mask = sh->cap - 1;
	size_t idx = (size_t)(s - sh->slots);
	if (!slot_is_live(sh->slots[(idx + 1) & mask].hash) && sh->slots[(idx + 1) & mask].key == NULL) {
		s->key = NULL;
		sh->used--;
		size_t prev = (idx - 1) & mask;
		while (prev != idx && !slot_is_live(sh->slots[prev].hash) && sh->slots[prev].key == LIM_TOMB) {
			sh->slots[prev].key = NULL;
			sh->used--;
			prev = (prev - 1) & mask;
		}
	} else {
		s->key = LIM_TOMB;
	}
}

hw_gauge *hw_gauge_new(int limit) {
	hw_gauge *g = calloc(1, sizeof(*g));
	if (!g) return NULL;
	g->limit = limit;
	for (size_t i = 0; i < LIMIT_SHARDS; i++) pthread_mutex_init(&g->shards[i].lock, NULL);
	return g;
}

void hw_gauge_free(hw_gauge *g) {
	if (!g) return;
	for (size_t si = 0; si < LIMIT_SHARDS; si++) {
		gauge_shard *sh = &g->shards[si];
		for (size_t i = 0; i < sh->cap; i++) {
			if (slot_is_live(sh->slots[i].hash)) slot_free_key(sh->slots[i].key);
		}
		free(sh->slots);
		pthread_mutex_destroy(&sh->lock);
	}
	free(g);
}

int hw_gauge_acquire(hw_gauge *g, const char *key) {
	if (!g || g->limit <= 0) return -1;
	uint32_t hash = hw_str_hash(key);
	gauge_shard *sh = &g->shards[shard_idx(hash)];
	pthread_mutex_lock(&sh->lock);

	gauge_slot *dst = NULL;
	if (sh->cap > 0) {
		size_t mask = sh->cap - 1;
		size_t idx = hash & mask;
		gauge_slot *tomb = NULL;
		for (;;) {
			gauge_slot *s = &sh->slots[idx];
			if (!slot_is_live(s->hash)) {
				if (s->key == NULL) {
					dst = tomb ? tomb : s;
					break;
				}
				if (!tomb) tomb = s;
			} else if (s->hash == hash && strcmp(slot_key_str(s->key, s->kbuf), key) == 0) {
				int r;
				if (s->count >= g->limit) {
					r = 0;
				} else {
					s->count++;
					r = 1;
				}
				pthread_mutex_unlock(&sh->lock);
				return r;
			}
			idx = (idx + 1) & mask;
		}
	}

	if (sh->cap == 0) {
		if (gauge_rehash(sh, LIMIT_MAP_MIN_CAP) != 0) {
			pthread_mutex_unlock(&sh->lock);
			return -1;
		}
		dst = NULL;
	} else if ((sh->used + 1) * 10 > sh->cap * 7) {
		size_t new_cap = sh->count * 2 > sh->cap ? sh->cap * 2 : sh->cap;
		if (gauge_rehash(sh, new_cap) != 0) {
			pthread_mutex_unlock(&sh->lock);
			return -1;
		}
		dst = NULL;
	}
	if (!dst) {
		size_t mask = sh->cap - 1;
		size_t idx = hash & mask;
		while (slot_is_live(sh->slots[idx].hash) || sh->slots[idx].key != NULL) idx = (idx + 1) & mask;
		dst = &sh->slots[idx];
	}
	size_t klen = strlen(key);
	char *hkey = NULL;
	if (klen >= sizeof(dst->kbuf)) {
		hkey = alloc_key_if_needed(key, klen, dst->kbuf, sizeof(dst->kbuf));
		if (!hkey) {
			pthread_mutex_unlock(&sh->lock);
			return -1;
		}
	} else {
		memcpy(dst->kbuf, key, klen + 1);
	}
	if (dst->key == NULL) sh->used++;
	dst->key = hkey;
	dst->hash = hash;
	dst->count = 1;
	sh->count++;
	atomic_store_explicit(&sh->pub_count, sh->count, memory_order_release);
	pthread_mutex_unlock(&sh->lock);
	return 1;
}

void hw_gauge_release(hw_gauge *g, const char *key) {
	if (!g) return;
	uint32_t hash = hw_str_hash(key);
	gauge_shard *sh = &g->shards[shard_idx(hash)];
	pthread_mutex_lock(&sh->lock);
	if (sh->count > 0) {
		size_t mask = sh->cap - 1;
		size_t idx = hash & mask;
		for (;;) {
			gauge_slot *s = &sh->slots[idx];
			if (!slot_is_live(s->hash)) {
				if (s->key == NULL) break;
			} else if (s->hash == hash && strcmp(slot_key_str(s->key, s->kbuf), key) == 0) {
				if (--s->count <= 0) {
					gauge_clear_slot(sh, s);
					atomic_store_explicit(&sh->pub_count, sh->count, memory_order_release);
				}
				break;
			}
			idx = (idx + 1) & mask;
		}
	}
	pthread_mutex_unlock(&sh->lock);
}

int hw_gauge_value(hw_gauge *g, const char *key) {
	if (!g) return 0;
	uint32_t hash = hw_str_hash(key);
	gauge_shard *sh = &g->shards[shard_idx(hash)];
	if (atomic_load_explicit(&sh->pub_count, memory_order_acquire) == 0) return 0;
	pthread_mutex_lock(&sh->lock);
	int v = 0;
	if (sh->count > 0) {
		size_t mask = sh->cap - 1;
		size_t idx = hash & mask;
		for (;;) {
			gauge_slot *s = &sh->slots[idx];
			if (!slot_is_live(s->hash)) {
				if (s->key == NULL) break;
			} else if (s->hash == hash && strcmp(slot_key_str(s->key, s->kbuf), key) == 0) {
				v = s->count;
				break;
			}
			idx = (idx + 1) & mask;
		}
	}
	pthread_mutex_unlock(&sh->lock);
	return v;
}

// ---------------------------------------------------------------------------------- budget

typedef struct budget_slot {
	uint64_t held;
	char *key;
	uint32_t hash;
	uint32_t pad;
	char kbuf[16]; // fits all IPv4 addresses (15 chars + NUL) in a 40-byte slot; longer keys use heap
} budget_slot;

typedef struct budget_shard {
	pthread_mutex_t lock;
	budget_slot *slots;
	size_t cap;
	size_t count;
	size_t used;
	_Atomic size_t pub_count;
	uint8_t pad[48];
} budget_shard;

struct hw_budget {
	uint64_t total, per_key;
	uint8_t pad_ro[48];
	_Atomic uint64_t held; // own cache line so global updates do not false-share with total/shards[0]
	uint8_t pad_held[56];
	budget_shard shards[LIMIT_SHARDS];
};

static int budget_rehash(budget_shard *sh, size_t new_cap) {
	budget_slot *slots = calloc(new_cap, sizeof(*slots));
	if (!slots) return -1;
	size_t mask = new_cap - 1;
	for (size_t i = 0; i < sh->cap; i++) {
		budget_slot *s = &sh->slots[i];
		if (!slot_is_live(s->hash)) continue;
		size_t idx = s->hash & mask;
		while (slot_is_live(slots[idx].hash)) idx = (idx + 1) & mask;
		slots[idx] = *s;
	}
	free(sh->slots);
	sh->slots = slots;
	sh->cap = new_cap;
	sh->used = sh->count;
	return 0;
}

static void budget_clear_slot(budget_shard *sh, budget_slot *s) {
	slot_free_key(s->key);
	s->hash = 0;
	s->held = 0;
	sh->count--;
	size_t mask = sh->cap - 1;
	size_t idx = (size_t)(s - sh->slots);
	if (!slot_is_live(sh->slots[(idx + 1) & mask].hash) && sh->slots[(idx + 1) & mask].key == NULL) {
		s->key = NULL;
		sh->used--;
		size_t prev = (idx - 1) & mask;
		while (prev != idx && !slot_is_live(sh->slots[prev].hash) && sh->slots[prev].key == LIM_TOMB) {
			sh->slots[prev].key = NULL;
			sh->used--;
			prev = (prev - 1) & mask;
		}
	} else {
		s->key = LIM_TOMB;
	}
}

static inline int atomic_try_add_u64(_Atomic uint64_t *target, uint64_t limit, uint64_t n) {
	if (limit == 0) {
		atomic_fetch_add_explicit(target, n, memory_order_release);
		return 1;
	}
	uint64_t cur = atomic_load_explicit(target, memory_order_relaxed);
	for (;;) {
		if (n > limit - (cur < limit ? cur : limit)) return 0;
		if (atomic_compare_exchange_weak_explicit(target, &cur, cur + n, memory_order_acq_rel, memory_order_relaxed)) {
			return 1;
		}
	}
}

hw_budget *hw_budget_new(uint64_t total, uint64_t per_key) {
	hw_budget *b = calloc(1, sizeof(*b));
	if (!b) return NULL;
	b->total = total;
	b->per_key = per_key;
	for (size_t i = 0; i < LIMIT_SHARDS; i++) pthread_mutex_init(&b->shards[i].lock, NULL);
	return b;
}

void hw_budget_free(hw_budget *b) {
	if (!b) return;
	for (size_t si = 0; si < LIMIT_SHARDS; si++) {
		budget_shard *sh = &b->shards[si];
		for (size_t i = 0; i < sh->cap; i++) {
			if (slot_is_live(sh->slots[i].hash)) slot_free_key(sh->slots[i].key);
		}
		free(sh->slots);
		pthread_mutex_destroy(&sh->lock);
	}
	free(b);
}

int hw_budget_take(hw_budget *b, const char *key, uint64_t n) {
	if (!b) return -1;
	uint32_t hash = hw_str_hash(key);
	budget_shard *sh = &b->shards[shard_idx(hash)];
	pthread_mutex_lock(&sh->lock);

	budget_slot *dst = NULL;
	if (sh->cap > 0) {
		size_t mask = sh->cap - 1;
		size_t idx = hash & mask;
		budget_slot *tomb = NULL;
		for (;;) {
			budget_slot *s = &sh->slots[idx];
			if (!slot_is_live(s->hash)) {
				if (s->key == NULL) {
					dst = tomb ? tomb : s;
					break;
				}
				if (!tomb) tomb = s;
			} else if (s->hash == hash && strcmp(slot_key_str(s->key, s->kbuf), key) == 0) {
				if (b->per_key && n > b->per_key - (s->held < b->per_key ? s->held : b->per_key)) {
					pthread_mutex_unlock(&sh->lock);
					return 0;
				}
				if (!atomic_try_add_u64(&b->held, b->total, n)) {
					pthread_mutex_unlock(&sh->lock);
					return 0;
				}
				s->held += n;
				pthread_mutex_unlock(&sh->lock);
				return 1;
			}
			idx = (idx + 1) & mask;
		}
	}

	if (b->per_key && n > b->per_key) {
		pthread_mutex_unlock(&sh->lock);
		return 0;
	}
	if (sh->cap == 0) {
		if (budget_rehash(sh, LIMIT_MAP_MIN_CAP) != 0) {
			pthread_mutex_unlock(&sh->lock);
			return -1;
		}
		dst = NULL;
	} else if ((sh->used + 1) * 10 > sh->cap * 7) {
		size_t new_cap = sh->count * 2 > sh->cap ? sh->cap * 2 : sh->cap;
		if (budget_rehash(sh, new_cap) != 0) {
			pthread_mutex_unlock(&sh->lock);
			return -1;
		}
		dst = NULL;
	}
	if (!dst) {
		size_t mask = sh->cap - 1;
		size_t idx = hash & mask;
		while (slot_is_live(sh->slots[idx].hash) || sh->slots[idx].key != NULL) idx = (idx + 1) & mask;
		dst = &sh->slots[idx];
	}
	size_t klen = strlen(key);
	char *hkey = NULL;
	if (klen >= sizeof(dst->kbuf)) {
		hkey = alloc_key_if_needed(key, klen, dst->kbuf, sizeof(dst->kbuf));
		if (!hkey) {
			pthread_mutex_unlock(&sh->lock);
			return -1;
		}
	}
	if (!atomic_try_add_u64(&b->held, b->total, n)) {
		free(hkey);
		pthread_mutex_unlock(&sh->lock);
		return 0;
	}
	if (!hkey) memcpy(dst->kbuf, key, klen + 1);
	if (dst->key == NULL) sh->used++;
	dst->key = hkey;
	dst->hash = hash;
	dst->held = n;
	sh->count++;
	atomic_store_explicit(&sh->pub_count, sh->count, memory_order_release);
	pthread_mutex_unlock(&sh->lock);
	return 1;
}

void hw_budget_give(hw_budget *b, const char *key, uint64_t n) {
	if (!b) return;
	uint32_t hash = hw_str_hash(key);
	budget_shard *sh = &b->shards[shard_idx(hash)];
	pthread_mutex_lock(&sh->lock);
	if (sh->count > 0) {
		size_t mask = sh->cap - 1;
		size_t idx = hash & mask;
		for (;;) {
			budget_slot *s = &sh->slots[idx];
			if (!slot_is_live(s->hash)) {
				if (s->key == NULL) break;
			} else if (s->hash == hash && strcmp(slot_key_str(s->key, s->kbuf), key) == 0) {
				if (n > s->held) n = s->held;
				s->held -= n;
				atomic_fetch_sub_explicit(&b->held, n, memory_order_release);
				if (s->held == 0) {
					budget_clear_slot(sh, s);
					atomic_store_explicit(&sh->pub_count, sh->count, memory_order_release);
				}
				break;
			}
			idx = (idx + 1) & mask;
		}
	}
	pthread_mutex_unlock(&sh->lock);
}

uint64_t hw_budget_held(hw_budget *b, const char *key) {
	if (!b) return 0;
	if (!key) return atomic_load_explicit(&b->held, memory_order_acquire);
	uint32_t hash = hw_str_hash(key);
	budget_shard *sh = &b->shards[shard_idx(hash)];
	if (atomic_load_explicit(&sh->pub_count, memory_order_acquire) == 0) return 0;
	pthread_mutex_lock(&sh->lock);
	uint64_t v = 0;
	if (sh->count > 0) {
		size_t mask = sh->cap - 1;
		size_t idx = hash & mask;
		for (;;) {
			budget_slot *s = &sh->slots[idx];
			if (!slot_is_live(s->hash)) {
				if (s->key == NULL) break;
			} else if (s->hash == hash && strcmp(slot_key_str(s->key, s->kbuf), key) == 0) {
				v = s->held;
				break;
			}
			idx = (idx + 1) & mask;
		}
	}
	pthread_mutex_unlock(&sh->lock);
	return v;
}

// ---------------------------------------------------------------------------------- semaphore

void hw_semaphore_init(hw_semaphore *s, int64_t max) {
	atomic_store_explicit(&s->current, 0, memory_order_relaxed);
	s->max = max;
}

int hw_semaphore_try(hw_semaphore *s) {
	if (s->max <= 0) return 1;
	int64_t cur = atomic_load_explicit(&s->current, memory_order_relaxed);
	for (;;) {
		if (cur >= s->max) return 0;
		if (atomic_compare_exchange_weak_explicit(&s->current, &cur, cur + 1, memory_order_acquire,
		                                          memory_order_relaxed)) {
			return 1;
		}
	}
}

void hw_semaphore_release(hw_semaphore *s) {
	if (s->max <= 0) return;
	atomic_fetch_sub_explicit(&s->current, 1, memory_order_release);
}

int64_t hw_semaphore_value(const hw_semaphore *s) {
	return atomic_load_explicit(&s->current, memory_order_acquire);
}

// ---------------------------------------------------------------------------------- bandwidth

typedef struct bw_slot {
	uint64_t next_us;   // when the key's virtual clock lets the next byte through
	uint64_t last_seen; // ms
	char *key;
	uint32_t hash;
	uint32_t pad;
	char kbuf[16]; // fits all IPv4 addresses (15 chars + NUL) in a 48-byte slot; longer keys use heap
} bw_slot;

typedef struct bw_shard {
	pthread_mutex_t lock;
	bw_slot *slots;
	size_t cap;
	size_t count;
	size_t used;
	_Atomic size_t pub_count;
	uint8_t pad[48];
} bw_shard;

struct hw_bandwidth {
	uint64_t bytes_per_second;
	bw_shard shards[LIMIT_SHARDS];
};

static int bw_rehash(bw_shard *sh, size_t new_cap) {
	bw_slot *slots = calloc(new_cap, sizeof(*slots));
	if (!slots) return -1;
	size_t mask = new_cap - 1;
	for (size_t i = 0; i < sh->cap; i++) {
		bw_slot *s = &sh->slots[i];
		if (!slot_is_live(s->hash)) continue;
		size_t idx = s->hash & mask;
		while (slot_is_live(slots[idx].hash)) idx = (idx + 1) & mask;
		slots[idx] = *s;
	}
	free(sh->slots);
	sh->slots = slots;
	sh->cap = new_cap;
	sh->used = sh->count;
	return 0;
}

static void bw_clear_slot(bw_shard *sh, bw_slot *s) {
	slot_free_key(s->key);
	s->hash = 0;
	s->next_us = 0;
	s->last_seen = 0;
	sh->count--;
	size_t mask = sh->cap - 1;
	size_t idx = (size_t)(s - sh->slots);
	if (!slot_is_live(sh->slots[(idx + 1) & mask].hash) && sh->slots[(idx + 1) & mask].key == NULL) {
		s->key = NULL;
		sh->used--;
		size_t prev = (idx - 1) & mask;
		while (prev != idx && !slot_is_live(sh->slots[prev].hash) && sh->slots[prev].key == LIM_TOMB) {
			sh->slots[prev].key = NULL;
			sh->used--;
			prev = (prev - 1) & mask;
		}
	} else {
		s->key = LIM_TOMB;
	}
}

hw_bandwidth *hw_bandwidth_new(uint64_t bytes_per_second) {
	if (bytes_per_second == 0) return NULL;
	hw_bandwidth *b = calloc(1, sizeof(*b));
	if (!b) return NULL;
	b->bytes_per_second = bytes_per_second;
	for (size_t i = 0; i < LIMIT_SHARDS; i++) pthread_mutex_init(&b->shards[i].lock, NULL);
	return b;
}

void hw_bandwidth_free(hw_bandwidth *b) {
	if (!b) return;
	for (size_t si = 0; si < LIMIT_SHARDS; si++) {
		bw_shard *sh = &b->shards[si];
		for (size_t i = 0; i < sh->cap; i++) {
			if (slot_is_live(sh->slots[i].hash)) slot_free_key(sh->slots[i].key);
		}
		free(sh->slots);
		pthread_mutex_destroy(&sh->lock);
	}
	free(b);
}

static uint64_t bw_insert_slow(bw_shard *sh, const char *key, uint32_t hash, uint64_t now_ms, uint64_t now_us,
                               uint64_t earliest, uint64_t cost_us, bw_slot *dst) {
	if (sh->cap == 0) {
		if (bw_rehash(sh, LIMIT_MAP_MIN_CAP) != 0) return 0;
		dst = NULL;
	} else if ((sh->used + 1) * 10 > sh->cap * 7) {
		size_t new_cap = sh->count * 2 > sh->cap ? sh->cap * 2 : sh->cap;
		if (bw_rehash(sh, new_cap) != 0) return 0;
		dst = NULL;
	}
	if (!dst) {
		size_t mask = sh->cap - 1;
		size_t idx = hash & mask;
		while (slot_is_live(sh->slots[idx].hash) || sh->slots[idx].key != NULL) idx = (idx + 1) & mask;
		dst = &sh->slots[idx];
	}
	size_t klen = strlen(key);
	char *hkey = NULL;
	if (klen >= sizeof(dst->kbuf)) {
		hkey = alloc_key_if_needed(key, klen, dst->kbuf, sizeof(dst->kbuf));
		if (!hkey) return 0;
	} else {
		memcpy(dst->kbuf, key, klen + 1);
	}
	if (dst->key == NULL) sh->used++;
	dst->key = hkey;
	dst->hash = hash;
	uint64_t finish = earliest + cost_us;
	dst->next_us = finish;
	dst->last_seen = now_ms;
	sh->count++;
	atomic_store_explicit(&sh->pub_count, sh->count, memory_order_release);
	if (finish <= now_us) return 0;
	return (finish - now_us + 999) / 1000;
}

uint64_t hw_bandwidth_charge(hw_bandwidth *b, const char *key, size_t bytes) {
	if (!b || bytes == 0) return 0;
	uint64_t now_ms = hw_now_ms();
	uint64_t now_us = now_ms * 1000;
	uint64_t cost_us = (uint64_t)bytes * 1000000u / b->bytes_per_second;
	// A burst of one second is always free: the clock never lags more than that behind now.
	uint64_t earliest = now_us > 1000000u ? now_us - 1000000u : 0;
	uint32_t hash = hw_str_hash(key);
	bw_shard *sh = &b->shards[shard_idx(hash)];
	pthread_mutex_lock(&sh->lock);

	bw_slot *dst = NULL;
	if (sh->cap > 0) {
		size_t mask = sh->cap - 1;
		size_t idx = hash & mask;
		bw_slot *tomb = NULL;
		for (;;) {
			bw_slot *s = &sh->slots[idx];
			if (s->hash == hash && strcmp(s->key ? s->key : s->kbuf, key) == 0) {
				uint64_t start = s->next_us > earliest ? s->next_us : earliest;
				uint64_t finish = start + cost_us;
				s->next_us = finish;
				s->last_seen = now_ms;
				pthread_mutex_unlock(&sh->lock);
				if (finish <= now_us) return 0;
				return (finish - now_us + 999) / 1000;
			}
			if (s->hash == 0) {
				if (s->key == NULL) {
					dst = tomb ? tomb : s;
					break;
				}
				if (!tomb) tomb = s;
			}
			idx = (idx + 1) & mask;
		}
	}

	uint64_t wait_ms = bw_insert_slow(sh, key, hash, now_ms, now_us, earliest, cost_us, dst);
	pthread_mutex_unlock(&sh->lock);
	return wait_ms;
}

void hw_bandwidth_evict(hw_bandwidth *b, uint64_t idle_ms) {
	if (!b) return;
	uint64_t now = hw_now_ms();
	uint64_t cutoff = now > idle_ms ? now - idle_ms : 0;
	for (size_t si = 0; si < LIMIT_SHARDS; si++) {
		bw_shard *sh = &b->shards[si];
		if (atomic_load_explicit(&sh->pub_count, memory_order_acquire) == 0) continue;
		pthread_mutex_lock(&sh->lock);
		size_t before = sh->count;
		for (size_t i = 0; i < sh->cap; i++) {
			bw_slot *s = &sh->slots[i];
			if (!slot_is_live(s->hash)) continue;
			if (s->last_seen < cutoff) bw_clear_slot(sh, s);
		}
		if (sh->count != before) atomic_store_explicit(&sh->pub_count, sh->count, memory_order_release);
		pthread_mutex_unlock(&sh->lock);
	}
}

// ---------------------------------------------------------------------------------- signature

_Static_assert((HW_SIGDET_RING & (HW_SIGDET_RING - 1)) == 0, "HW_SIGDET_RING must be power of two");

void hw_sigdet_record(hw_sigdet *d, int ok, uint64_t now_ms, uint64_t window_ms) {
	d->at[d->head] = now_ms;
	d->ok[d->head] = ok ? 1 : 0;
	d->head = (d->head + 1) & (HW_SIGDET_RING - 1);
	if (d->count < HW_SIGDET_RING) d->count++;
	// Age out samples older than the window from the tail.
	uint64_t cutoff = now_ms > window_ms ? now_ms - window_ms : 0;
	while (d->count > 0) {
		int tail = (d->head - d->count) & (HW_SIGDET_RING - 1);
		if (d->at[tail] >= cutoff) break;
		d->count--;
	}
}

uint64_t hw_sigdet_last(const hw_sigdet *d) {
	return d->at[(d->head - 1) & (HW_SIGDET_RING - 1)];
}

int hw_sigdet_match(const hw_sigdet *d, int min_samples, double failed_ratio) {
	if (min_samples <= 0 || d->count < min_samples) return 0;
	int count = d->count;
	int start = (d->head - count) & (HW_SIGDET_RING - 1);
	int first = HW_SIGDET_RING - start;
	if (first > count) first = count;
	int second = count - first;
	int ok_sum = 0;
	for (int i = 0; i < first; i++) ok_sum += d->ok[start + i];
	for (int i = 0; i < second; i++) ok_sum += d->ok[i];
	int failed = count - ok_sum;
	return (double)failed / (double)count >= failed_ratio;
}
