/*
 * holywisp/smap.h implementation.
 */
#include "holywisp/smap.h"

#include "holywisp/hw.h"
#include "holywisp/sys.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SMAP_MIN_CAP 16
static char TOMB_STORAGE;
#define HW_SMAP_TOMB (&TOMB_STORAGE)

// The hash is keyed. Keys here are chosen by clients (addresses, "ip:port" strings), and with a
// hash anyone can compute, a client picks keys that all land in one probe chain and every lookup
// of a limiter walks it. SipHash-1-3 under a key drawn once per process from the kernel leaves
// nothing to aim at: which keys collide is different in every process and cannot be worked out
// from outside it.
static pthread_once_t g_key_once = PTHREAD_ONCE_INIT;
static _Atomic int g_key_ready;
static uint64_t g_key[2];

static uint64_t mix64(uint64_t x) {
	x += 0x9E3779B97F4A7C15u;
	x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9u;
	x = (x ^ (x >> 27)) * 0x94D049BB133111EBu;
	return x ^ (x >> 31);
}

static void key_init(void) {
	if (hw_sys_random(g_key, sizeof(g_key)) != 0) {
		// No random source: what is left is the clocks, the pid and where the loader put us. Guessable
		// with effort, but still not the same in any two processes.
		g_key[0] = mix64((uint64_t)time(NULL) ^ ((uint64_t)getpid() << 32) ^ hw_now_ms());
		g_key[1] = mix64(g_key[0] ^ (uint64_t)(uintptr_t)&g_key);
	}
	atomic_store_explicit(&g_key_ready, 1, memory_order_release);
}

static inline uint64_t rotl64(uint64_t x, int b) {
	return x << b | x >> (64 - b);
}

#define SIP_ROUND(v0, v1, v2, v3) \
	do {                          \
		(v0) += (v1);             \
		(v1) = rotl64((v1), 13);  \
		(v1) ^= (v0);             \
		(v0) = rotl64((v0), 32);  \
		(v2) += (v3);             \
		(v3) = rotl64((v3), 16);  \
		(v3) ^= (v2);             \
		(v0) += (v3);             \
		(v3) = rotl64((v3), 21);  \
		(v3) ^= (v0);             \
		(v2) += (v1);             \
		(v1) = rotl64((v1), 17);  \
		(v1) ^= (v2);             \
		(v2) = rotl64((v2), 32);  \
	} while (0)

// SipHash-1-3 (one round per word, three to finish) of len bytes under the key k0, k1.
static inline uint64_t siphash13(const uint8_t *in, size_t len, uint64_t k0, uint64_t k1) {
	uint64_t v0 = k0 ^ 0x736f6d6570736575u;
	uint64_t v1 = k1 ^ 0x646f72616e646f6du;
	uint64_t v2 = k0 ^ 0x6c7967656e657261u;
	uint64_t v3 = k1 ^ 0x7465646279746573u;
	size_t whole = len & ~(size_t)7;
	if (whole) {
		for (size_t i = 0; i < whole; i += 8) {
			uint64_t m;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
			memcpy(&m, in + i, 8);
#else
			m = 0;
			for (int k = 7; k >= 0; k--) m = m << 8 | in[i + (size_t)k];
#endif
			v3 ^= m;
			SIP_ROUND(v0, v1, v2, v3);
			v0 ^= m;
		}
	}
	uint64_t last = (uint64_t)len << 56;
	const uint8_t *tail = in + whole;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	if (len & 4) {
		uint32_t t;
		memcpy(&t, tail, 4);
		last |= t;
		tail += 4;
	}
	if (len & 2) {
		uint16_t t;
		memcpy(&t, tail, 2);
		last |= (uint64_t)t << ((len & 4) * 8);
		tail += 2;
	}
	if (len & 1) {
		last |= (uint64_t)tail[0] << ((len & 6) * 8);
	}
#else
	switch (len & 7) {
	case 7:
		last |= (uint64_t)tail[6] << 48;
		// fall through
	case 6:
		last |= (uint64_t)tail[5] << 40;
		// fall through
	case 5:
		last |= (uint64_t)tail[4] << 32;
		// fall through
	case 4:
		last |= (uint64_t)tail[3] << 24;
		// fall through
	case 3:
		last |= (uint64_t)tail[2] << 16;
		// fall through
	case 2:
		last |= (uint64_t)tail[1] << 8;
		// fall through
	case 1:
		last |= (uint64_t)tail[0];
		break;
	default:
		break;
	}
#endif
	v3 ^= last;
	SIP_ROUND(v0, v1, v2, v3);
	v0 ^= last;
	v2 ^= 0xff;
	SIP_ROUND(v0, v1, v2, v3);
	SIP_ROUND(v0, v1, v2, v3);
	SIP_ROUND(v0, v1, v2, v3);
	return v0 ^ v1 ^ v2 ^ v3;
}

uint64_t hw_hash_bytes(const void *data, size_t len) {
	if (__builtin_expect(!atomic_load_explicit(&g_key_ready, memory_order_acquire), 0)) {
		pthread_once(&g_key_once, key_init);
	}
	return siphash13((const uint8_t *)data, len, g_key[0], g_key[1]);
}

static inline uint32_t str_hash_len(const char *s, size_t len) {
	if (__builtin_expect(!atomic_load_explicit(&g_key_ready, memory_order_acquire), 0)) {
		pthread_once(&g_key_once, key_init);
	}
	uint64_t h = siphash13((const uint8_t *)s, len, g_key[0], g_key[1]);
	uint32_t folded = (uint32_t)(h ^ (h >> 32));
	return folded ? folded : 1u;
}

uint32_t hw_str_hash(const char *s) {
	return str_hash_len(s, strlen(s));
}

void hw_smap_init(hw_smap *m) {
	memset(m, 0, sizeof(*m));
}

void hw_smap_free(hw_smap *m) {
	for (size_t i = 0; i < m->cap; i++) {
		if (m->slots[i].key && m->slots[i].key != HW_SMAP_TOMB) free(m->slots[i].key);
	}
	free(m->slots);
	hw_smap_init(m);
}

static int rehash(hw_smap *m, size_t new_cap) {
	hw_smap_slot *slots = calloc(new_cap, sizeof(*slots));
	if (!slots) {
		errno = ENOMEM;
		return -1;
	}
	hw_smap_slot *old_slots = m->slots;
	size_t old_cap = m->cap;
	size_t count = m->count;
	size_t mask = new_cap - 1;
	for (size_t i = 0; i < old_cap; i++) {
		hw_smap_slot *s = &old_slots[i];
		if (s->hash == 0) continue; // empty (NULL) and tombstones both keep hash == 0
		size_t idx = s->hash & mask;
		while (slots[idx].key) idx = (idx + 1) & mask;
		slots[idx] = *s;
	}
	free(old_slots);
	m->slots = slots;
	m->cap = new_cap;
	m->count = count;
	m->used = count;
	return 0;
}

static inline hw_smap_slot *find(const hw_smap *m, const char *key, uint32_t hash) {
	if (__builtin_expect(m->count == 0, 0)) return NULL;
	hw_smap_slot *slots = m->slots;
	size_t mask = m->cap - 1;
	size_t idx = hash & mask;
	for (;;) {
		hw_smap_slot *s = &slots[idx];
		// Empty slots and tombstones both keep hash == 0, while str_hash_len never returns 0.
		if (s->hash == hash && strcmp(s->key, key) == 0) return s;
		if (!s->key) return NULL;
		idx = (idx + 1) & mask;
	}
}

int hw_smap_put(hw_smap *m, const char *key, void *value) {
	size_t klen = strlen(key);
	uint32_t hash = str_hash_len(key, klen);
	hw_smap_slot *dst = NULL;

	if (__builtin_expect(m->cap > 0, 1)) {
		hw_smap_slot *slots = m->slots;
		size_t mask = m->cap - 1;
		size_t idx = hash & mask;
		if (m->used == 0) {
			dst = &slots[idx];
		} else {
			hw_smap_slot *tomb = NULL;
			for (;;) {
				hw_smap_slot *s = &slots[idx];
				uint32_t sh = s->hash;
				if (sh == hash && strcmp(s->key, key) == 0) return 1;
				if (sh == 0) {
					if (!s->key) {
						dst = tomb ? tomb : s;
						break;
					}
					if (!tomb) tomb = s;
				}
				idx = (idx + 1) & mask;
			}
		}
	}

	if (__builtin_expect(m->cap == 0, 0)) {
		if (rehash(m, SMAP_MIN_CAP) != 0) return -1;
		dst = NULL;
	} else if (__builtin_expect((m->used + 1) * 10 > m->cap * 7, 0)) {
		size_t new_cap = m->count * 2 > m->cap ? m->cap * 2 : m->cap;
		if (rehash(m, new_cap) != 0) return -1;
		dst = NULL;
	}

	char *copy = malloc(klen + 1);
	if (__builtin_expect(!copy, 0)) {
		errno = ENOMEM;
		return -1;
	}
	memcpy(copy, key, klen + 1);

	if (!dst) {
		hw_smap_slot *slots = m->slots;
		size_t mask = m->cap - 1;
		size_t idx = hash & mask;
		while (slots[idx].key) idx = (idx + 1) & mask;
		dst = &slots[idx];
	}
	if (!dst->key) m->used++;
	dst->key = copy;
	dst->hash = hash;
	dst->value = value;
	m->count++;
	return 0;
}

void *hw_smap_get(const hw_smap *m, const char *key) {
	if (__builtin_expect(m->count == 0, 0)) return NULL;
	hw_smap_slot *s = find(m, key, str_hash_len(key, strlen(key)));
	return s ? s->value : NULL;
}

void *hw_smap_remove(hw_smap *m, const char *key) {
	if (__builtin_expect(m->count == 0, 0)) return NULL;
	hw_smap_slot *s = find(m, key, str_hash_len(key, strlen(key)));
	if (!s) return NULL;
	void *v = s->value;
	free(s->key);
	s->hash = 0;
	s->value = NULL;
	m->count--;

	hw_smap_slot *slots = m->slots;
	size_t mask = m->cap - 1;
	size_t idx = (size_t)(s - slots);
	if (slots[(idx + 1) & mask].key == NULL) {
		// Clearing a slot immediately followed by NULL and any contiguous trailing tombstones
		// never moves live entries, so hw_smap_each remains safe while probe chains stay short.
		s->key = NULL;
		m->used--;
		size_t prev = (idx - 1) & mask;
		while (prev != idx && slots[prev].key == HW_SMAP_TOMB) {
			slots[prev].key = NULL;
			slots[prev].hash = 0;
			m->used--;
			prev = (prev - 1) & mask;
		}
	} else {
		s->key = HW_SMAP_TOMB;
	}
	return v;
}

void hw_smap_each(hw_smap *m, hw_smap_visit cb, void *ud) {
	for (size_t i = 0; i < m->cap; i++) {
		hw_smap_slot *s = &m->slots[i];
		if (!s->key || s->key == HW_SMAP_TOMB) continue;
		if (cb(s->key, s->value, ud) != 0) return;
	}
}
