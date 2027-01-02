/*
 * holywisp/reputation.h implementation. The store is a JSON object of our own shape:
 *   {"sources":{"<ip>":{"score":N,"firstSeen":MS,"lastSeen":MS,"events":{"<name>":N}}},
 *    "destinations":{"<ip:port>":{...,"distinctSources":N,"seenSources":["<ip>",...]}}}
 * Timestamps are unix milliseconds. The parser below understands exactly that and nothing more.
 */
#include "holywisp/reputation.h"

#include "holywisp/buf.h"
#include "holywisp/hw.h"
#include "holywisp/smap.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#define REP_SHARDS      16u
#define REP_MAP_MIN_CAP 16u

static char REP_TOMB_STORAGE;
#define REP_TOMB (&REP_TOMB_STORAGE)

typedef struct rep_entry {
	int score;
	int64_t first_seen;
	int64_t last_seen;
	uint32_t events[HW_REP_EVENT_COUNT];
	int distinct_sources; // destinations only
	hw_smap seen_sources; // destinations only; value unused
} rep_entry;

typedef struct rep_slot {
	char *key; // NULL = empty, REP_TOMB = deleted
	uint32_t hash;
	rep_entry *val;
} rep_slot;

typedef struct rep_map {
	rep_slot *slots;
	size_t cap;
	size_t count;
	size_t used;
} rep_map;

// Padded so adjacent shards do not share a cache line under multi-worker load.
typedef struct rep_shard {
	pthread_mutex_t lock;
	rep_map map;
	_Atomic size_t count;
	_Atomic uint64_t bloom;
	uint8_t pad[40];
} rep_shard;

struct hw_reputation {
	hw_reputation_config cfg;
	pthread_mutex_t decay_lock;
	uint64_t last_decay_ms;
	_Atomic uint64_t last_decay_pub;
	_Atomic size_t source_count;
	_Atomic size_t dest_count;
	rep_shard src_shards[REP_SHARDS];
	rep_shard dest_shards[REP_SHARDS];
};

static const char *const EVENT_NAMES[HW_REP_EVENT_COUNT] = {
    "privateEgress",    "synSignature",        "twispNoAuth", "burstRate",
    "successfulStream", "requestKnownBadDest", "authFailure", "protocolViolation",
};

static inline uint64_t rep_bloom_mask(uint32_t h) {
	return (1ULL << ((h >> 4) & 63u)) | (1ULL << ((h >> 10) & 63u));
}

static inline size_t rep_shard_idx(uint32_t h) {
	return (size_t)(h & (REP_SHARDS - 1u));
}

static int64_t wall_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void entry_free(rep_entry *e) {
	hw_smap_free(&e->seen_sources);
	free(e);
}

// ---------------------------------------------------------------------------------- rep_map

static void rep_map_free(rep_map *m) {
	for (size_t i = 0; i < m->cap; i++) {
		if (m->slots[i].key && m->slots[i].key != REP_TOMB) {
			free(m->slots[i].key);
			entry_free(m->slots[i].val);
		}
	}
	free(m->slots);
	memset(m, 0, sizeof(*m));
}

static int rep_map_rehash(rep_map *m, size_t new_cap) {
	rep_slot *slots = calloc(new_cap, sizeof(*slots));
	if (!slots) return -1;
	rep_map old = *m;
	m->slots = slots;
	m->cap = new_cap;
	m->count = 0;
	m->used = 0;
	size_t mask = new_cap - 1;
	for (size_t i = 0; i < old.cap; i++) {
		rep_slot *s = &old.slots[i];
		if (!s->key || s->key == REP_TOMB) continue;
		size_t idx = s->hash & mask;
		while (m->slots[idx].key) idx = (idx + 1) & mask;
		m->slots[idx] = *s;
		m->count++;
		m->used++;
	}
	free(old.slots);
	return 0;
}

static rep_entry *rep_map_get(const rep_map *m, const char *key, uint32_t hash) {
	if (m->count == 0) return NULL;
	size_t mask = m->cap - 1;
	size_t idx = hash & mask;
	for (;;) {
		const rep_slot *s = &m->slots[idx];
		if (!s->key) return NULL;
		if (s->hash == hash && strcmp(s->key, key) == 0) return s->val;
		idx = (idx + 1) & mask;
	}
}

// Cold insert path separated from lookup so hits stay compact without spilling registers.
static rep_entry *rep_map_insert_slow(rep_map *m, const char *key, uint32_t hash, int64_t now_wall, rep_slot *dst) {
	rep_entry *e = calloc(1, sizeof(*e));
	if (!e) return NULL;
	hw_smap_init(&e->seen_sources);
	e->first_seen = now_wall;

	size_t klen = strlen(key);
	char *copy = malloc(klen + 1);
	if (!copy) {
		entry_free(e);
		return NULL;
	}
	memcpy(copy, key, klen + 1);

	if (m->cap == 0) {
		if (rep_map_rehash(m, REP_MAP_MIN_CAP) != 0) {
			free(copy);
			entry_free(e);
			return NULL;
		}
		dst = NULL;
	} else if ((m->used + 1) * 10 > m->cap * 7) {
		size_t new_cap = m->count * 2 > m->cap ? m->cap * 2 : m->cap;
		if (rep_map_rehash(m, new_cap) != 0) {
			free(copy);
			entry_free(e);
			return NULL;
		}
		dst = NULL;
	}

	if (!dst) {
		size_t mask = m->cap - 1;
		size_t idx = hash & mask;
		while (m->slots[idx].key) idx = (idx + 1) & mask;
		dst = &m->slots[idx];
	}
	if (!dst->key) m->used++;
	dst->key = copy;
	dst->hash = hash;
	dst->val = e;
	m->count++;
	return e;
}

// Lookup or insert with a precomputed hash (avoids hashing twice on create).
// Returns existing entry, or newly created entry (*created = 1), or NULL on ENOMEM.
static inline rep_entry *rep_map_get_or_create(rep_map *m, const char *key, uint32_t hash, int64_t now_wall,
                                               int *created) {
	*created = 0;
	rep_slot *dst = NULL;
	if (m->cap > 0) {
		size_t mask = m->cap - 1;
		size_t idx = hash & mask;
		rep_slot *tomb = NULL;
		for (;;) {
			rep_slot *s = &m->slots[idx];
			if (!s->key) {
				dst = tomb ? tomb : s;
				break;
			}
			if (s->hash == hash && strcmp(s->key, key) == 0) return s->val;
			if (s->key == REP_TOMB && !tomb) tomb = s;
			idx = (idx + 1) & mask;
		}
	}
	rep_entry *e = rep_map_insert_slow(m, key, hash, now_wall, dst);
	if (e) *created = 1;
	return e;
}

static void rep_map_clear_slot(rep_map *m, rep_slot *s) {
	free(s->key);
	entry_free(s->val);
	s->hash = 0;
	s->val = NULL;
	m->count--;
	size_t mask = m->cap - 1;
	size_t idx = (size_t)(s - m->slots);
	if (m->slots[(idx + 1) & mask].key == NULL) {
		s->key = NULL;
		m->used--;
		size_t prev = (idx - 1) & mask;
		while (prev != idx && m->slots[prev].key == REP_TOMB) {
			m->slots[prev].key = NULL;
			m->slots[prev].hash = 0;
			m->used--;
			prev = (prev - 1) & mask;
		}
	} else {
		s->key = REP_TOMB;
	}
}

// Recompute the shard bloom mask from live slots after removals (lock held).
static void rep_shard_rebuild_bloom(rep_shard *sh) {
	uint64_t b = 0;
	for (size_t i = 0; i < sh->map.cap; i++) {
		rep_slot *s = &sh->map.slots[i];
		if (!s->key || s->key == REP_TOMB) continue;
		b |= rep_bloom_mask(s->hash);
	}
	atomic_store_explicit(&sh->bloom, b, memory_order_release);
}

// ---------------------------------------------------------------------------------- config/names

void hw_reputation_config_defaults(hw_reputation_config *cfg) {
	memset(cfg, 0, sizeof(*cfg));
	cfg->save_interval_s = 30;
	cfg->decay_per_hour = 1;
	cfg->evict_after_days = 7;
	cfg->warn = 21;
	cfg->throttle = 51;
	cfg->strict = 81;
	// A CONNECT to a private address is refused and costs the server nothing, and it is what a
	// client sends for every page that names localhost or a router: a client is not scored for it
	// by default (it was 15, and half a dozen subresources of somebody else's page got the client
	// that loaded it refused for hours). reputation-weight privateEgress:N brings it back.
	cfg->source_weights[HW_REP_PRIVATE_EGRESS] = 0;
	cfg->source_weights[HW_REP_SYN_SIGNATURE] = 25;
	cfg->source_weights[HW_REP_TWISP_NO_AUTH] = 40;
	cfg->source_weights[HW_REP_BURST_RATE] = 5;
	cfg->source_weights[HW_REP_SUCCESSFUL_STREAM] = -2;
	// Asking for a destination that is already STRICT (raised where it is refused, as in wispurr).
	// Weighed 0 by default for privateEgress's reason: any web page can make its visitor's browser
	// ask for any destination. reputation-weight requestKnownBadDest:N scores it.
	cfg->source_weights[HW_REP_KNOWN_BAD_DEST] = 0;
	cfg->source_weights[HW_REP_AUTH_FAILURE] = 10;
	cfg->source_weights[HW_REP_PROTOCOL_VIOLATION] = 5;
	cfg->dest_weights[HW_REP_PRIVATE_EGRESS] = 20;
	cfg->dest_weights[HW_REP_SYN_SIGNATURE] = 30;
	cfg->dest_weights[HW_REP_BURST_RATE] = 5;
	cfg->dest_distinct_sources_escalation = 1;
}

const char *hw_rep_event_name(enum hw_rep_event e) {
	return e >= 0 && e < HW_REP_EVENT_COUNT ? EVENT_NAMES[e] : "?";
}

int hw_rep_event_parse(const char *name) {
	for (int i = 0; i < HW_REP_EVENT_COUNT; i++) {
		if (strcmp(name, EVENT_NAMES[i]) == 0) return i;
	}
	return -1;
}

const char *hw_rep_tier_name(enum hw_rep_tier t) {
	switch (t) {
	case HW_TIER_NORMAL:
		return "normal";
	case HW_TIER_WARN:
		return "warn";
	case HW_TIER_THROTTLE:
		return "throttle";
	case HW_TIER_STRICT:
		return "strict";
	}
	return "?";
}

// ---------------------------------------------------------------------------------- lifecycle

hw_reputation *hw_reputation_new(const hw_reputation_config *cfg) {
	hw_reputation *r = calloc(1, sizeof(*r));
	if (!r) return NULL;
	r->cfg = *cfg;
	pthread_mutex_init(&r->decay_lock, NULL);
	for (size_t i = 0; i < REP_SHARDS; i++) {
		pthread_mutex_init(&r->src_shards[i].lock, NULL);
		pthread_mutex_init(&r->dest_shards[i].lock, NULL);
	}
	uint64_t now = hw_now_ms();
	r->last_decay_ms = now;
	atomic_store_explicit(&r->last_decay_pub, now, memory_order_relaxed);
	return r;
}

void hw_reputation_free(hw_reputation *r) {
	if (!r) return;
	for (size_t i = 0; i < REP_SHARDS; i++) {
		rep_map_free(&r->src_shards[i].map);
		rep_map_free(&r->dest_shards[i].map);
		pthread_mutex_destroy(&r->src_shards[i].lock);
		pthread_mutex_destroy(&r->dest_shards[i].lock);
	}
	pthread_mutex_destroy(&r->decay_lock);
	free(r);
}

// ---------------------------------------------------------------------------------- scoring

static int clamp(int v) {
	return v < 0 ? 0 : v > 100 ? 100 : v;
}

// The tier an entry went to from a score of `before`: HW_TIER_NORMAL unless it rose.
static enum hw_rep_tier tier_rise(const hw_reputation *r, int before, int after) {
	enum hw_rep_tier was = hw_reputation_tier(r, before), now = hw_reputation_tier(r, after);
	return now > was ? now : HW_TIER_NORMAL;
}

// Publish bloom bit before inserting/counting so a concurrent lock-free reader that observes a
// cleared bit happens-before the insert becomes visible.
static void rep_shard_publish_insert(rep_shard *sh, _Atomic size_t *total, uint32_t h) {
	uint64_t mask = rep_bloom_mask(h);
	uint64_t cur = atomic_load_explicit(&sh->bloom, memory_order_relaxed);
	if ((cur & mask) != mask) atomic_store_explicit(&sh->bloom, cur | mask, memory_order_release);
	atomic_store_explicit(&sh->count, sh->map.count, memory_order_release);
	atomic_fetch_add_explicit(total, 1, memory_order_release);
}

enum hw_rep_tier hw_reputation_add_source(hw_reputation *r, const char *ip, enum hw_rep_event e) {
	if (!r || e < 0 || e >= HW_REP_EVENT_COUNT) return HW_TIER_NORMAL;
	int delta = r->cfg.source_weights[e];
	if (delta <= 0 && atomic_load_explicit(&r->source_count, memory_order_acquire) == 0) return HW_TIER_NORMAL;
	uint32_t h = hw_str_hash(ip);
	rep_shard *sh = &r->src_shards[rep_shard_idx(h)];
	if (delta <= 0) {
		if (atomic_load_explicit(&sh->count, memory_order_acquire) == 0) return HW_TIER_NORMAL;
		uint64_t mask = rep_bloom_mask(h);
		if ((atomic_load_explicit(&sh->bloom, memory_order_acquire) & mask) != mask) return HW_TIER_NORMAL;
	}

	int64_t now = wall_ms();
	enum hw_rep_tier rose = HW_TIER_NORMAL;
	pthread_mutex_lock(&sh->lock);
	// L1: negative-weight events (e.g. HW_REP_SUCCESSFUL_STREAM) clamp at 0 and must not create
	// unbounded source entries for clean clients.
	int created = 0;
	rep_entry *en = delta <= 0 ? rep_map_get(&sh->map, ip, h) : rep_map_get_or_create(&sh->map, ip, h, now, &created);
	if (en) {
		if (created) rep_shard_publish_insert(sh, &r->source_count, h);
		int before = en->score;
		en->last_seen = now;
		en->events[e]++;
		en->score = clamp(en->score + delta);
		rose = tier_rise(r, before, en->score);
	}
	pthread_mutex_unlock(&sh->lock);
	return rose;
}

enum hw_rep_tier hw_reputation_add_dest(hw_reputation *r, const char *dest, enum hw_rep_event e, const char *src_ip) {
	if (!r || e < 0 || e >= HW_REP_EVENT_COUNT) return HW_TIER_NORMAL;
	uint32_t h = hw_str_hash(dest);
	rep_shard *sh = &r->dest_shards[rep_shard_idx(h)];
	int64_t now = wall_ms();
	enum hw_rep_tier rose = HW_TIER_NORMAL;
	pthread_mutex_lock(&sh->lock);
	int created = 0;
	rep_entry *en = rep_map_get_or_create(&sh->map, dest, h, now, &created);
	if (en) {
		if (created) rep_shard_publish_insert(sh, &r->dest_count, h);
		int before = en->score;
		en->last_seen = now;
		en->events[e]++;
		en->score = clamp(en->score + r->cfg.dest_weights[e]);
		if (src_ip && hw_smap_put(&en->seen_sources, src_ip, en) == 0) {
			en->distinct_sources++;
			en->score = clamp(en->score + r->cfg.dest_distinct_sources_escalation);
		}
		rose = tier_rise(r, before, en->score);
	}
	pthread_mutex_unlock(&sh->lock);
	return rose;
}

static inline int shard_score(rep_shard *shards, _Atomic size_t *total, const char *key) {
	if (atomic_load_explicit(total, memory_order_acquire) == 0) return 0;
	uint32_t h = hw_str_hash(key);
	rep_shard *sh = &shards[rep_shard_idx(h)];
	if (atomic_load_explicit(&sh->count, memory_order_acquire) == 0) return 0;
	uint64_t mask = rep_bloom_mask(h);
	if ((atomic_load_explicit(&sh->bloom, memory_order_acquire) & mask) != mask) return 0;
	pthread_mutex_lock(&sh->lock);
	rep_entry *e = rep_map_get(&sh->map, key, h);
	int s = e ? e->score : 0;
	pthread_mutex_unlock(&sh->lock);
	return s;
}

int hw_reputation_source_score(hw_reputation *r, const char *ip) {
	if (!r) return 0;
	return shard_score(r->src_shards, &r->source_count, ip);
}

int hw_reputation_dest_score(hw_reputation *r, const char *dest) {
	if (!r) return 0;
	return shard_score(r->dest_shards, &r->dest_count, dest);
}

enum hw_rep_tier hw_reputation_tier(const hw_reputation *r, int score) {
	if (!r) return HW_TIER_NORMAL;
	if (r->cfg.strict > 0 && score >= r->cfg.strict) return HW_TIER_STRICT;
	if (r->cfg.throttle > 0 && score >= r->cfg.throttle) return HW_TIER_THROTTLE;
	if (r->cfg.warn > 0 && score >= r->cfg.warn) return HW_TIER_WARN;
	return HW_TIER_NORMAL;
}

// ---------------------------------------------------------------------------------- maintenance

static void decay_shard(rep_shard *sh, int delta) {
	if (atomic_load_explicit(&sh->count, memory_order_acquire) == 0) return;
	pthread_mutex_lock(&sh->lock);
	for (size_t i = 0; i < sh->map.cap; i++) {
		rep_slot *s = &sh->map.slots[i];
		if (!s->key || s->key == REP_TOMB) continue;
		s->val->score = clamp(s->val->score - delta);
	}
	pthread_mutex_unlock(&sh->lock);
}

void hw_reputation_decay(hw_reputation *r) {
	if (!r || r->cfg.decay_per_hour <= 0) return;
	uint64_t now = hw_now_ms();
	uint64_t pub = atomic_load_explicit(&r->last_decay_pub, memory_order_relaxed);
	if ((uint64_t)r->cfg.decay_per_hour * (now - pub) < 3600000u) return;

	pthread_mutex_lock(&r->decay_lock);
	uint64_t elapsed = now - r->last_decay_ms;
	int delta = (int)((uint64_t)r->cfg.decay_per_hour * elapsed / 3600000u);
	if (delta > 0) {
		for (size_t i = 0; i < REP_SHARDS; i++) decay_shard(&r->src_shards[i], delta);
		for (size_t i = 0; i < REP_SHARDS; i++) decay_shard(&r->dest_shards[i], delta);
		// Keep the remainder so slow decay still happens when called often.
		uint64_t next = now - (elapsed - (uint64_t)delta * 3600000u / (uint64_t)r->cfg.decay_per_hour);
		r->last_decay_ms = next;
		atomic_store_explicit(&r->last_decay_pub, next, memory_order_relaxed);
	}
	pthread_mutex_unlock(&r->decay_lock);
}

static void evict_shard(rep_shard *sh, _Atomic size_t *total, int64_t cutoff) {
	if (atomic_load_explicit(&sh->count, memory_order_acquire) == 0) return;
	pthread_mutex_lock(&sh->lock);
	size_t removed = 0;
	for (size_t i = 0; i < sh->map.cap; i++) {
		rep_slot *s = &sh->map.slots[i];
		if (!s->key || s->key == REP_TOMB) continue;
		if (s->val->score < 5 && s->val->last_seen < cutoff) {
			rep_map_clear_slot(&sh->map, s);
			removed++;
		}
	}
	if (removed > 0) {
		atomic_store_explicit(&sh->count, sh->map.count, memory_order_release);
		atomic_fetch_sub_explicit(total, removed, memory_order_release);
		rep_shard_rebuild_bloom(sh);
	}
	pthread_mutex_unlock(&sh->lock);
}

void hw_reputation_evict(hw_reputation *r) {
	if (!r || r->cfg.evict_after_days <= 0) return;
	int64_t cutoff = wall_ms() - (int64_t)r->cfg.evict_after_days * 86400000LL;
	for (size_t i = 0; i < REP_SHARDS; i++) evict_shard(&r->src_shards[i], &r->source_count, cutoff);
	for (size_t i = 0; i < REP_SHARDS; i++) evict_shard(&r->dest_shards[i], &r->dest_count, cutoff);
}

void hw_reputation_counts(hw_reputation *r, size_t *sources, size_t *dests) {
	if (!r) {
		*sources = *dests = 0;
		return;
	}
	*sources = atomic_load_explicit(&r->source_count, memory_order_acquire);
	*dests = atomic_load_explicit(&r->dest_count, memory_order_acquire);
}

// ---------------------------------------------------------------------------------- JSON out

// The store is formatted into memory (see hw_reputation_save), so the writer is a buffer.
typedef struct writer {
	hw_buf buf;
	int failed; // an append could not allocate
} writer;

static void out_put(writer *o, const char *data, size_t n) {
	if (hw_buf_append(&o->buf, data, n) != 0) o->failed = 1;
}

static void out_str(writer *o, const char *s) {
	out_put(o, s, strlen(s));
}

static void out_fmt(writer *o, const char *fmt, ...) HW_PRINTF(2, 3);
static void out_fmt(writer *o, const char *fmt, ...) {
	char tmp[256];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= sizeof(tmp)) {
		o->failed = 1;
		return;
	}
	out_put(o, tmp, (size_t)n);
}

static void json_string(writer *o, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	out_put(o, "\"", 1);
	const char *run = s;
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\' || c < 0x20) {
			if (s > run) out_put(o, run, (size_t)(s - run));
			if (c == '"' || c == '\\') {
				char esc[2] = {'\\', (char)c};
				out_put(o, esc, 2);
			} else {
				char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
				out_put(o, esc, 6);
			}
			run = s + 1;
		}
	}
	if (s > run) out_put(o, run, (size_t)(s - run));
	out_put(o, "\"", 1);
}

typedef struct write_ctx {
	writer *o;
	int first;
	int with_sources;
} write_ctx;

static int seen_visit(const char *key, void *value, void *ud) {
	write_ctx *w = ud;
	if (!w->first) out_put(w->o, ",", 1);
	w->first = 0;
	json_string(w->o, key);
	return 0;
}

static void write_entry(write_ctx *w, const char *key, rep_entry *e) {
	if (!w->first) out_str(w->o, ",\n");
	w->first = 0;
	out_str(w->o, "    ");
	json_string(w->o, key);
	out_fmt(w->o, ": {\"score\": %d, \"firstSeen\": %lld, \"lastSeen\": %lld, \"events\": {", e->score,
	        (long long)e->first_seen, (long long)e->last_seen);
	int first = 1;
	for (int i = 0; i < HW_REP_EVENT_COUNT; i++) {
		if (!e->events[i]) continue;
		out_fmt(w->o, "%s\"%s\": %u", first ? "" : ", ", EVENT_NAMES[i], e->events[i]);
		first = 0;
	}
	out_put(w->o, "}", 1);
	if (w->with_sources) {
		out_fmt(w->o, ", \"distinctSources\": %d, \"seenSources\": [", e->distinct_sources);
		write_ctx inner = {.o = w->o, .first = 1};
		hw_smap_each(&e->seen_sources, seen_visit, &inner);
		out_put(w->o, "]", 1);
	}
	out_put(w->o, "}", 1);
}

static void write_shards(writer *o, rep_shard *shards, int with_sources) {
	write_ctx w = {.o = o, .first = 1, .with_sources = with_sources};
	for (size_t sidx = 0; sidx < REP_SHARDS; sidx++) {
		rep_shard *sh = &shards[sidx];
		if (atomic_load_explicit(&sh->count, memory_order_acquire) == 0) continue;
		pthread_mutex_lock(&sh->lock);
		for (size_t i = 0; i < sh->map.cap; i++) {
			rep_slot *s = &sh->map.slots[i];
			if (!s->key || s->key == REP_TOMB) continue;
			write_entry(&w, s->key, s->val);
		}
		pthread_mutex_unlock(&sh->lock);
	}
}

// Each shard is formatted into memory under its own lock and written to disk after releasing it:
// a slow or stalled disk never blocks workers, and formatting one shard leaves the others free.
int hw_reputation_save(hw_reputation *r) {
	if (!r || !r->cfg.store_path[0]) return 0;
	char dir[512];
	snprintf(dir, sizeof(dir), "%s", r->cfg.store_path);
	char *d = dirname(dir);
	if (d && strcmp(d, ".") != 0 && mkdir(d, 0755) != 0 && errno != EEXIST) return -1;

	writer o = {.failed = 0};
	hw_buf_init(&o.buf);
	out_str(&o, "{\n  \"sources\": {\n");
	write_shards(&o, r->src_shards, 0);
	out_str(&o, "\n  },\n  \"destinations\": {\n");
	write_shards(&o, r->dest_shards, 1);
	out_str(&o, "\n  }\n}\n");
	if (o.failed) {
		hw_buf_free(&o.buf);
		errno = ENOMEM;
		return -1;
	}

	// The temporary file is made here and by nobody else: whatever stands at its name (the rest
	// of a save that was cut short, or a link someone put there to have this process write
	// through it) is removed, and O_EXCL then refuses to open anything that is not a new file,
	// a symbolic link included. It is 0600 from the first byte, not after a chmod.
	char tmp[600];
	snprintf(tmp, sizeof(tmp), "%s.tmp", r->cfg.store_path);
	unlink(tmp);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0) {
		hw_buf_free(&o.buf);
		return -1;
	}
	(void)hw_set_cloexec(fd); // a Twisp child has no business with it
	FILE *f = fdopen(fd, "w");
	if (!f) {
		int saved = errno;
		close(fd);
		unlink(tmp);
		hw_buf_free(&o.buf);
		errno = saved;
		return -1;
	}
	size_t len = hw_buf_avail(&o.buf);
	size_t wrote = fwrite(hw_buf_head(&o.buf), 1, len, f);
	hw_buf_free(&o.buf);
	if (fclose(f) != 0 || wrote != len) {
		unlink(tmp);
		return -1;
	}
	return rename(tmp, r->cfg.store_path);
}

// ---------------------------------------------------------------------------------- JSON in

// How deep a value we do not understand may nest before the file is called malformed. Our own
// shape is four levels deep; skip_value recurses once per level, and a file of nothing but "["
// would otherwise take the stack with it.
#define JSON_MAX_DEPTH 32

typedef struct parser {
	const char *p;
	const char *end;
	int err;
	int depth; // of the values skip_value is inside
} parser;

static void skip_ws(parser *ps) {
	while (ps->p < ps->end && isspace((unsigned char)*ps->p)) ps->p++;
}

static int expect(parser *ps, char c) {
	skip_ws(ps);
	if (ps->p < ps->end && *ps->p == c) {
		ps->p++;
		return 1;
	}
	ps->err = 1;
	return 0;
}

static int peek(parser *ps, char c) {
	skip_ws(ps);
	return ps->p < ps->end && *ps->p == c;
}

// Reads a JSON string into out (truncating); \uXXXX is decoded only for ASCII.
static int parse_string(parser *ps, char *out, size_t cap) {
	if (!expect(ps, '"')) return 0;
	size_t n = 0;
	while (ps->p < ps->end && *ps->p != '"') {
		char c = *ps->p++;
		if (c == '\\') {
			if (ps->p >= ps->end) break;
			char e = *ps->p++;
			if (e == 'u') {
				if (ps->end - ps->p < 4) break;
				char hex[5] = {ps->p[0], ps->p[1], ps->p[2], ps->p[3], 0};
				c = (char)strtol(hex, NULL, 16);
				ps->p += 4;
			} else if (e == 'n') {
				c = '\n';
			} else if (e == 't') {
				c = '\t';
			} else {
				c = e;
			}
		}
		if (n + 1 < cap) out[n++] = c;
	}
	out[n] = '\0';
	return expect(ps, '"');
}

static int parse_number(parser *ps, long long *out) {
	skip_ws(ps);
	char *end;
	long long v = strtoll(ps->p, &end, 10);
	if (end == ps->p) {
		ps->err = 1;
		return 0;
	}
	ps->p = end;
	*out = v;
	return 1;
}

// Skip any JSON value we do not understand.
static void skip_value(parser *ps) {
	skip_ws(ps);
	if (ps->p >= ps->end) return;
	char c = *ps->p;
	if (c == '"') {
		char tmp[8];
		parse_string(ps, tmp, sizeof(tmp));
	} else if (c == '{' || c == '[') {
		if (ps->depth >= JSON_MAX_DEPTH) {
			ps->err = 1;
			return;
		}
		ps->depth++;
		char close = c == '{' ? '}' : ']';
		ps->p++;
		while (!ps->err && !peek(ps, close)) {
			if (c == '{') {
				char tmp[8];
				parse_string(ps, tmp, sizeof(tmp));
				expect(ps, ':');
			}
			skip_value(ps);
			if (!peek(ps, ',')) break;
			ps->p++;
		}
		expect(ps, close);
		ps->depth--;
	} else {
		while (ps->p < ps->end && !strchr(",}] \n\r\t", *ps->p)) ps->p++;
	}
}

static int parse_entry(parser *ps, rep_entry *e) {
	if (!expect(ps, '{')) return 0;
	while (!ps->err && !peek(ps, '}')) {
		char name[32];
		if (!parse_string(ps, name, sizeof(name)) || !expect(ps, ':')) return 0;
		long long v;
		if (!strcmp(name, "score")) {
			if (!parse_number(ps, &v)) return 0;
			e->score = clamp((int)v);
		} else if (!strcmp(name, "firstSeen")) {
			if (!parse_number(ps, &v)) return 0;
			e->first_seen = v;
		} else if (!strcmp(name, "lastSeen")) {
			if (!parse_number(ps, &v)) return 0;
			e->last_seen = v;
		} else if (!strcmp(name, "distinctSources")) {
			if (!parse_number(ps, &v)) return 0;
			e->distinct_sources = (int)v;
		} else if (!strcmp(name, "events")) {
			if (!expect(ps, '{')) return 0;
			while (!ps->err && !peek(ps, '}')) {
				char ev[32];
				if (!parse_string(ps, ev, sizeof(ev)) || !expect(ps, ':') || !parse_number(ps, &v)) return 0;
				int idx = hw_rep_event_parse(ev);
				if (idx >= 0 && idx < HW_REP_EVENT_COUNT) e->events[idx] = (uint32_t)v;
				if (!peek(ps, ',')) break;
				ps->p++;
			}
			if (!expect(ps, '}')) return 0;
		} else if (!strcmp(name, "seenSources")) {
			if (!expect(ps, '[')) return 0;
			while (!ps->err && !peek(ps, ']')) {
				char ip[64];
				if (!parse_string(ps, ip, sizeof(ip))) return 0;
				hw_smap_put(&e->seen_sources, ip, e);
				if (!peek(ps, ',')) break;
				ps->p++;
			}
			if (!expect(ps, ']')) return 0;
		} else {
			skip_value(ps);
		}
		if (!peek(ps, ',')) break;
		ps->p++;
	}
	return expect(ps, '}');
}

static int parse_table(parser *ps, rep_shard *shards, _Atomic size_t *total) {
	if (!expect(ps, '{')) return 0;
	while (!ps->err && !peek(ps, '}')) {
		char key[128];
		if (!parse_string(ps, key, sizeof(key)) || !expect(ps, ':')) return 0;
		rep_entry tmp;
		memset(&tmp, 0, sizeof(tmp));
		hw_smap_init(&tmp.seen_sources);
		if (!parse_entry(ps, &tmp)) {
			hw_smap_free(&tmp.seen_sources);
			return 0;
		}
		uint32_t h = hw_str_hash(key);
		rep_shard *sh = &shards[rep_shard_idx(h)];
		pthread_mutex_lock(&sh->lock);
		int created = 0;
		rep_entry *dst = rep_map_get_or_create(&sh->map, key, h, tmp.first_seen, &created);
		if (dst && created) {
			*dst = tmp;
			rep_shard_publish_insert(sh, total, h);
		} else {
			hw_smap_free(&tmp.seen_sources);
		}
		pthread_mutex_unlock(&sh->lock);
		if (!peek(ps, ',')) break;
		ps->p++;
	}
	return expect(ps, '}');
}

int hw_reputation_load(hw_reputation *r) {
	if (!r || !r->cfg.store_path[0]) return 0;
	FILE *f = fopen(r->cfg.store_path, "r");
	if (!f) return errno == ENOENT ? 0 : -1;
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len < 0 || len > 256L * 1024 * 1024) {
		fclose(f);
		errno = EFBIG;
		return -1;
	}
	size_t cap = (size_t)len + 1;
	char *data = malloc(cap);
	if (!data) {
		fclose(f);
		return -1;
	}
	size_t got = fread(data, 1, cap - 1, f);
	fclose(f);
	if (got >= cap) got = cap - 1; // fread never exceeds cap-1; makes the bound explicit for analysis
	// len is range-checked to [0,256MiB] above, so cap = len+1 never overflows and got <= cap-1; the
	// analyzer cannot follow that constraint through ftell(), so suppress its false positive here.
	data[got] = '\0'; // NOLINT(clang-analyzer-security.ArrayBound)
	parser ps = {.p = data, .end = data + got, .err = 0};
	int ok = 0;
	if (expect(&ps, '{')) {
		ok = 1;
		while (ok && !ps.err && !peek(&ps, '}')) {
			char name[32];
			if (!parse_string(&ps, name, sizeof(name)) || !expect(&ps, ':')) {
				ok = 0;
				break;
			}
			if (!strcmp(name, "sources")) {
				ok = parse_table(&ps, r->src_shards, &r->source_count);
			} else if (!strcmp(name, "destinations")) {
				ok = parse_table(&ps, r->dest_shards, &r->dest_count);
			} else {
				skip_value(&ps);
			}
			if (!peek(&ps, ',')) break;
			ps.p++;
		}
		if (ok) ok = expect(&ps, '}');
	}
	free(data);
	if (!ok || ps.err) {
		errno = EINVAL;
		return -1;
	}
	return 0;
}
