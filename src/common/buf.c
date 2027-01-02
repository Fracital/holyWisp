/*
 * holywisp/buf.h implementation.
 */
#include "holywisp/buf.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define BUF_MIN_CAP        256
#define BUF_SLAB_MIN_SHIFT 8
#define BUF_SLAB_MAX_SHIFT 19
#define BUF_SLAB_CLASSES   (BUF_SLAB_MAX_SHIFT - BUF_SLAB_MIN_SHIFT + 1)

// Per-thread power-of-2 freelist limits (256 B .. 512 KiB). Bounded to ~2.81 MiB worst-case per
// thread when all classes saturate simultaneously; eliminates malloc/free on steady-state relay
// (incl. 32 KiB rproxy chunks and 64 KiB stream/ws buffers) even when drained buffers shrink to 0.
static const uint8_t BUF_SLAB_LIMITS[BUF_SLAB_CLASSES] = {
    16, // 256 B
    16, // 512 B
    16, // 1 KiB
    16, // 2 KiB
    16, // 4 KiB
    8,  // 8 KiB
    16, // 16 KiB
    12, // 32 KiB
    8,  // 64 KiB
    4,  // 128 KiB
    2,  // 256 KiB
    1   // 512 KiB
};

typedef struct buf_slab_node {
	struct buf_slab_node *next;
} buf_slab_node;

typedef struct buf_tls_cache {
	buf_slab_node *head[BUF_SLAB_CLASSES];
	uint8_t count[BUF_SLAB_CLASSES];
	uint8_t registered; // 0: unregistered, 1: active, 2: tearing down
} buf_tls_cache;

static _Thread_local buf_tls_cache g_buf_tls;
static pthread_once_t g_buf_tls_once = PTHREAD_ONCE_INIT;
static pthread_key_t g_buf_tls_key;

static void buf_tls_drain(buf_tls_cache *c) {
	c->registered = 2;
	for (int i = 0; i < BUF_SLAB_CLASSES; i++) {
		buf_slab_node *n = c->head[i];
		while (n) {
			buf_slab_node *next = n->next;
			free(n);
			n = next;
		}
		c->head[i] = NULL;
		c->count[i] = 0;
	}
}

static void buf_tls_destroy(void *p) {
	buf_tls_drain((buf_tls_cache *)p);
}

static void buf_tls_atexit(void) {
	buf_tls_drain(&g_buf_tls);
}

static void buf_tls_key_init(void) {
	(void)pthread_key_create(&g_buf_tls_key, buf_tls_destroy);
	(void)atexit(buf_tls_atexit);
}

static inline size_t buf_pow2_ceil(size_t n) {
	if (n <= BUF_MIN_CAP) return BUF_MIN_CAP;
	if (n > ((size_t)1 << (sizeof(size_t) * 8 - 1))) return n;
	return (size_t)1 << (sizeof(size_t) * 8 - (unsigned)__builtin_clzll((unsigned long long)(n - 1)));
}

static inline int buf_slab_class(size_t cap) {
	// Single unsigned range check rejects < BUF_MIN_CAP (incl. 0 via wraparound) and > 512 KiB;
	// power-of-2 check rejects arbitrary non-slab sizes (e.g. non-pow2 keep in hw_buf_shrink).
	if (cap - BUF_MIN_CAP > ((size_t)1 << BUF_SLAB_MAX_SHIFT) - BUF_MIN_CAP || (cap & (cap - 1)) != 0) return -1;
	return (int)((unsigned)__builtin_ctzll((unsigned long long)cap) - BUF_SLAB_MIN_SHIFT);
}

static inline uint8_t *buf_block_alloc_cls(size_t cap, int cls) {
	if (cls >= 0 && g_buf_tls.head[cls]) {
		buf_slab_node *n = g_buf_tls.head[cls];
		g_buf_tls.head[cls] = n->next;
		g_buf_tls.count[cls]--;
		return (uint8_t *)n;
	}
	return malloc(cap);
}

static uint8_t *buf_block_alloc(size_t cap) {
	return buf_block_alloc_cls(cap, buf_slab_class(cap));
}

static inline void buf_block_free_cls(uint8_t *p, int cls) {
	if (!p) return;
	if (cls >= 0 && g_buf_tls.registered != 2 && g_buf_tls.count[cls] < BUF_SLAB_LIMITS[cls]) {
		if (g_buf_tls.registered == 0) {
			pthread_once(&g_buf_tls_once, buf_tls_key_init);
			(void)pthread_setspecific(g_buf_tls_key, &g_buf_tls);
			g_buf_tls.registered = 1;
		}
		buf_slab_node *n = (buf_slab_node *)(void *)p;
		n->next = g_buf_tls.head[cls];
		g_buf_tls.head[cls] = n;
		g_buf_tls.count[cls]++;
		return;
	}
	free(p);
}

static void buf_block_free(uint8_t *p, size_t cap) {
	buf_block_free_cls(p, buf_slab_class(cap));
}

void hw_buf_init(hw_buf *b) {
	b->data = NULL;
	b->off = 0;
	b->len = 0;
	b->cap = 0;
}

void hw_buf_free(hw_buf *b) {
	buf_block_free(b->data, b->cap);
	hw_buf_init(b);
}

void hw_buf_clear(hw_buf *b) {
	b->off = 0;
	b->len = 0;
}

// Compaction is amortised: the readable bytes are moved to the front only when at least as many
// consumed bytes sit in front of them, so a buffer that holds a large backlog while being drained
// in small pieces is never shuffled once per piece. Otherwise the allocation grows geometrically.
int hw_buf_reserve(hw_buf *b, size_t extra) {
	if (b->cap - b->len >= extra) return 0;
	size_t used = b->len - b->off;
	int dead_quarter = b->off > 0 && b->off >= b->cap / 4;
	if (b->off > 0 && (used <= b->off || used <= 4096 || (dead_quarter && extra <= b->cap && used <= b->cap - extra))) {
		memmove(b->data, b->data + b->off, used);
		b->len = used;
		b->off = 0;
		if (b->cap - b->len >= extra) return 0;
	}
	size_t base = dead_quarter ? used : b->len;
	if (extra > SIZE_MAX - base) {
		errno = ENOMEM;
		return -1;
	}
	size_t need = base + extra;
	size_t cap = b->cap ? b->cap : BUF_MIN_CAP;
	if (cap < need) {
		cap = buf_pow2_ceil(need);
	}
	// An empty buffer has nothing worth carrying over: a slab/fresh block spares realloc's copy.
	uint8_t *p;
	if (b->len == 0) {
		p = buf_block_alloc(cap);
		if (p && b->data) buf_block_free(b->data, b->cap);
	} else {
		int cls = buf_slab_class(cap);
		if ((cls >= 0 && g_buf_tls.head[cls]) || dead_quarter) {
			// Reuse a cached slab or avoid realloc copying a >=25% dead prefix; live bytes
			// compact to offset 0 in the same pass without inflating cap for consumed bytes.
			p = buf_block_alloc_cls(cap, cls);
			if (p) {
				memcpy(p, b->data + b->off, used);
				buf_block_free(b->data, b->cap);
				b->off = 0;
				b->len = used;
			}
		} else {
			p = realloc(b->data, cap);
		}
	}
	if (!p) {
		errno = ENOMEM;
		return -1;
	}
	b->data = p;
	b->cap = cap;
	return 0;
}

int hw_buf_append(hw_buf *b, const void *data, size_t n) {
	if (n == 0) return 0;
	if (hw_buf_reserve(b, n) != 0) return -1;
	memcpy(b->data + b->len, data, n);
	b->len += n;
	return 0;
}

int hw_buf_append_u8(hw_buf *b, uint8_t v) {
	if (b->len < b->cap) {
		b->data[b->len++] = v;
		return 0;
	}
	if (hw_buf_reserve(b, 1) != 0) return -1;
	b->data[b->len++] = v;
	return 0;
}

void hw_buf_consume(hw_buf *b, size_t n) {
	b->off += n;
	if (b->off < b->len) return;
	b->off = 0;
	b->len = 0;
}

void hw_buf_shrink(hw_buf *b, size_t keep) {
	if (b->len != b->off || b->cap <= keep) return;
	b->off = 0;
	b->len = 0;
	if (keep == 0) {
		buf_block_free(b->data, b->cap);
		b->data = NULL;
		b->cap = 0;
		return;
	}
	uint8_t *p = buf_block_alloc(keep); // empty, so nothing to copy
	if (p) {
		buf_block_free(b->data, b->cap);
		b->data = p;
		b->cap = keep;
	}
}

void hw_buf_trim(hw_buf *b, size_t min_cap) {
	size_t avail = hw_buf_avail(b);
	if (avail == 0) {
		hw_buf_shrink(b, min_cap);
		return;
	}
	if (avail > SIZE_MAX / 2) return;
	size_t want = avail * 2;
	if (want < min_cap) want = min_cap;
	if (want < BUF_MIN_CAP) want = BUF_MIN_CAP;
	if (want <= ((size_t)1 << BUF_SLAB_MAX_SHIFT)) {
		size_t p2 = buf_pow2_ceil(want);
		if (p2 < b->cap) want = p2;
	}
	if (want > SIZE_MAX / 4 || b->cap <= want * 4) return;
	uint8_t *p = buf_block_alloc(want);
	if (!p) return;
	memcpy(p, b->data + b->off, avail);
	buf_block_free(b->data, b->cap);
	b->data = p;
	b->off = 0;
	b->len = avail;
	b->cap = want;
}
