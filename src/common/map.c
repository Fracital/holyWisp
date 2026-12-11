/*
 * holywisp/map.h implementation: 16-byte SIMD SwissTable (SSE2 on x86_64, NEON on AArch64, SWAR
 * fallback elsewhere) with Fibonacci hashing and 87.5% max load factor.
 */
#include "holywisp/map.h"

#include "holywisp/hw.h"
#include "holywisp/sys.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#if defined(__x86_64__)
#include <emmintrin.h>
#elif defined(__aarch64__)
#include <arm_neon.h>
#endif

#define CTRL_EMPTY  0x80u
#define CTRL_DEL    0xFEu
#define MAP_GROUP   16u
#define MAP_MIN_CAP 16u

// Stream ids are the client's to choose, so the hash is keyed (AGENTS.md, "The tables are keyed
// by what clients choose"): unkeyed, ids picked to share a home group made every lookup probe up
// to cap/16 groups. The key is drawn in map_rehash, which every map runs before it hashes
// anything, so no map ever sees two keys; pthread_once orders it for every thread.
static pthread_once_t g_map_key_once = PTHREAD_ONCE_INIT;
static uint64_t g_map_k0, g_map_k1;

static void map_key_init(void) {
	uint64_t k[2];
	if (hw_sys_random(k, sizeof(k)) != 0) {
		// No random source: the clocks, the pid and where the loader put us still differ per process.
		k[0] = (uint64_t)time(NULL) ^ ((uint64_t)getpid() << 32) ^ hw_now_ms();
		k[1] = k[0] * 0x9E3779B97F4A7C15ull ^ (uint64_t)(uintptr_t)&g_map_k0;
	}
	g_map_k0 = k[0];
	g_map_k1 = k[1] | 1u; // odd: multiplying stays a bijection
}

static inline uint64_t map_hash(uint32_t key) {
	uint64_t h = ((uint64_t)key ^ g_map_k0) * g_map_k1;
	h ^= h >> 29;
	return h * 0x9E3779B97F4A7C15ull;
}

static inline uint8_t map_h2(uint64_t h) {
	return (uint8_t)((h >> 25) & 0x7Fu);
}

static inline void ctrl_set(hw_map *m, size_t idx, uint8_t tag) {
	m->ctrl[idx] = tag;
	if (idx < MAP_GROUP) m->ctrl[m->cap + idx] = tag;
}

#if defined(__x86_64__)
static inline uint32_t group_match(const uint8_t *ctrl, uint8_t tag) {
	__m128i g = _mm_loadu_si128((const __m128i *)ctrl);
	return (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(g, _mm_set1_epi8((char)tag)));
}

static inline uint32_t group_match_empty_or_del(const uint8_t *ctrl) {
	// Both CTRL_EMPTY (0x80) and CTRL_DEL (0xFE) have bit 7 set; FULL tags (0x00..0x7F) have bit 7 clear.
	__m128i g = _mm_loadu_si128((const __m128i *)ctrl);
	return (uint32_t)_mm_movemask_epi8(g);
}
#elif defined(__aarch64__)
static inline uint32_t neon_mask16(uint8x16_t cmp) {
	static const uint8_t bits[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
	uint8x16_t m = vandq_u8(cmp, vld1q_u8(bits));
	uint32_t lo = vaddv_u8(vget_low_u8(m));
	uint32_t hi = vaddv_u8(vget_high_u8(m));
	return lo | (hi << 8);
}

static inline uint32_t group_match(const uint8_t *ctrl, uint8_t tag) {
	return neon_mask16(vceqq_u8(vld1q_u8(ctrl), vdupq_n_u8(tag)));
}

static inline uint32_t group_match_empty_or_del(const uint8_t *ctrl) {
	return neon_mask16(vcgeq_u8(vld1q_u8(ctrl), vdupq_n_u8(0x80u)));
}
#else
static inline uint32_t group_match(const uint8_t *ctrl, uint8_t tag) {
	uint32_t mask = 0;
	for (size_t i = 0; i < MAP_GROUP; i++) {
		if (ctrl[i] == tag) mask |= 1u << i;
	}
	return mask;
}

static inline uint32_t group_match_empty_or_del(const uint8_t *ctrl) {
	uint32_t mask = 0;
	for (size_t i = 0; i < MAP_GROUP; i++) {
		if (ctrl[i] & 0x80u) mask |= 1u << i;
	}
	return mask;
}
#endif

void hw_map_init(hw_map *m) {
	m->ctrl = NULL;
	m->keys = NULL;
	m->vals = NULL;
	m->cap = 0;
	m->count = 0;
	m->used = 0;
}

void hw_map_free(hw_map *m) {
	free(m->ctrl);
	hw_map_init(m);
}

static int map_rehash(hw_map *m, size_t new_cap) {
	pthread_once(&g_map_key_once, map_key_init);
	// Single allocation: [ctrl: new_cap + 16][pad to 8][keys: new_cap * 4][pad to 8][vals: new_cap * 8].
	size_t ctrl_bytes = (new_cap + MAP_GROUP + 7u) & ~7u;
	size_t keys_bytes = (new_cap * sizeof(uint32_t) + 7u) & ~7u;
	size_t vals_bytes = new_cap * sizeof(void *);
	uint8_t *mem = malloc(ctrl_bytes + keys_bytes + vals_bytes);
	if (!mem) {
		errno = ENOMEM;
		return -1;
	}
	memset(mem, CTRL_EMPTY, new_cap + MAP_GROUP);
	hw_map old = *m;
	uintptr_t base = (uintptr_t)mem;
	m->ctrl = mem;
	m->keys = (uint32_t *)(base + ctrl_bytes);
	m->vals = (void **)(base + ctrl_bytes + keys_bytes);
	m->cap = new_cap;
	m->count = 0;
	m->used = 0;
	size_t mask = new_cap - 1;
	for (size_t i = 0; i < old.cap; i++) {
		if (old.ctrl[i] & 0x80u) continue;
		uint32_t k = old.keys[i];
		uint64_t h = map_hash(k);
		uint8_t h2 = map_h2(h);
		size_t pos = (size_t)(h >> 32) & mask;
		for (;;) {
			uint32_t em = group_match(m->ctrl + pos, CTRL_EMPTY);
			if (em) {
				size_t idx = (pos + (size_t)__builtin_ctz(em)) & mask;
				ctrl_set(m, idx, h2);
				m->keys[idx] = k;
				m->vals[idx] = old.vals[i];
				m->count++;
				m->used++;
				break;
			}
			pos = (pos + MAP_GROUP) & mask;
		}
	}
	free(old.ctrl);
	return 0;
}

int hw_map_put(hw_map *m, uint32_t key, void *value) {
	if (m->cap == 0 && map_rehash(m, MAP_MIN_CAP) != 0) return -1;
	// Grow or clean tombstones at 87.5% (7/8) load so every group probe stays fast.
	if ((m->used + 1) * 8 > m->cap * 7) {
		size_t new_cap = (m->count + 1) * 8 > m->cap * 5 ? m->cap * 2 : m->cap;
		if (new_cap < MAP_MIN_CAP) new_cap = MAP_MIN_CAP;
		if (map_rehash(m, new_cap) != 0) return -1;
	}
	uint64_t h = map_hash(key);
	uint8_t h2 = map_h2(h);
	size_t mask = m->cap - 1;
	size_t pos = (size_t)(h >> 32) & mask;
	size_t first_del = SIZE_MAX;
	for (;;) {
		uint32_t match = group_match(m->ctrl + pos, h2);
		while (match) {
			size_t idx = (pos + (size_t)__builtin_ctz(match)) & mask;
			if (m->keys[idx] == key) return 1;
			match &= match - 1u;
		}
		if (first_del == SIZE_MAX) {
			uint32_t avail = group_match_empty_or_del(m->ctrl + pos);
			if (avail) first_del = (pos + (size_t)__builtin_ctz(avail)) & mask;
		}
		uint32_t em = group_match(m->ctrl + pos, CTRL_EMPTY);
		if (em) {
			size_t idx = first_del != SIZE_MAX ? first_del : ((pos + (size_t)__builtin_ctz(em)) & mask);
			if (m->ctrl[idx] == CTRL_EMPTY) m->used++;
			ctrl_set(m, idx, h2);
			m->keys[idx] = key;
			m->vals[idx] = value;
			m->count++;
			return 0;
		}
		pos = (pos + MAP_GROUP) & mask;
	}
}

static size_t map_find_idx(const hw_map *m, uint32_t key) {
	if (m->cap == 0) return SIZE_MAX;
	uint64_t h = map_hash(key);
	uint8_t h2 = map_h2(h);
	size_t mask = m->cap - 1;
	size_t pos = (size_t)(h >> 32) & mask;
	for (;;) {
		uint32_t match = group_match(m->ctrl + pos, h2);
		while (match) {
			size_t idx = (pos + (size_t)__builtin_ctz(match)) & mask;
			if (m->keys[idx] == key) return idx;
			match &= match - 1u;
		}
		if (group_match(m->ctrl + pos, CTRL_EMPTY)) return SIZE_MAX;
		pos = (pos + MAP_GROUP) & mask;
	}
}

void *hw_map_get(const hw_map *m, uint32_t key) {
	size_t idx = map_find_idx(m, key);
	return idx != SIZE_MAX ? m->vals[idx] : NULL;
}

void *hw_map_remove(hw_map *m, uint32_t key) {
	size_t idx = map_find_idx(m, key);
	if (idx == SIZE_MAX) return NULL;
	void *v = m->vals[idx];
	// If the group around idx has an EMPTY slot, no probe chain can pass through idx, so mark
	// EMPTY directly (zero tombstones in steady-state churn); otherwise mark CTRL_DEL.
	size_t mask = m->cap - 1;
	size_t prev = (idx - MAP_GROUP) & mask;
	uint32_t em_after = group_match(m->ctrl + idx, CTRL_EMPTY);
	uint32_t em_before = group_match(m->ctrl + prev, CTRL_EMPTY);
	if (em_after && em_before && (__builtin_ctz(em_after) + __builtin_clz(em_before) - 16u < MAP_GROUP)) {
		ctrl_set(m, idx, CTRL_EMPTY);
		m->used--;
	} else {
		ctrl_set(m, idx, CTRL_DEL);
	}
	m->vals[idx] = NULL;
	m->count--;
	return v;
}

void hw_map_each(hw_map *m, hw_map_visit cb, void *ud) {
	if (m->cap == 0 || m->count == 0) return;
	for (size_t base = 0; base < m->cap; base += MAP_GROUP) {
		uint32_t full = (~group_match_empty_or_del(m->ctrl + base)) & 0xFFFFu;
		while (full) {
			size_t idx = base + (size_t)__builtin_ctz(full);
			if (cb(m->keys[idx], m->vals[idx], ud) != 0) return;
			full &= full - 1u;
		}
	}
}
