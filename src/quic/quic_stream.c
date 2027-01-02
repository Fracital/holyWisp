/*
 * src/quic/quic_stream.c - the containers under QUIC streams (quic_internal.h): range sets,
 * the send buffer that keeps bytes until they are acknowledged, the receive reassembly that
 * copies only what arrives out of order, and the stream id map.
 */
#include "quic_internal.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

// ---- Thread-local power-of-2 slab pool (64 B .. 256 KiB) -----------------------------------
// Pools range arrays (64..512 B), send/recv ring buffers (128 B..256 KiB), and small stream
// maps (128 B..4 KiB). Covering 128 KiB and 256 KiB keeps bulk WebTransport send rings off
// glibc's mmap/munmap threshold. Drained cleanly on thread/process exit.
#define QS_SLAB_MIN_SHIFT 6  // 64 B
#define QS_SLAB_MAX_SHIFT 18 // 256 KiB
#define QS_SLAB_CLASSES   (QS_SLAB_MAX_SHIFT - QS_SLAB_MIN_SHIFT + 1)

static const uint8_t QS_SLAB_LIMITS[QS_SLAB_CLASSES] = {
    16, // 64 B (hw_qc_range[4])
    16, // 128 B
    16, // 256 B
    16, // 512 B
    8,  // 1 KiB
    8,  // 2 KiB
    8,  // 4 KiB
    4,  // 8 KiB
    4,  // 16 KiB
    2,  // 32 KiB
    2,  // 64 KiB
    2,  // 128 KiB
    2,  // 256 KiB
};

typedef struct qs_slab_node {
	struct qs_slab_node *next;
} qs_slab_node;

typedef struct qs_tls_cache {
	qs_slab_node *head[QS_SLAB_CLASSES];
	uint8_t count[QS_SLAB_CLASSES];
	uint8_t registered; // 0: unregistered, 1: active, 2: tearing down
} qs_tls_cache;

static _Thread_local qs_tls_cache g_qs_tls;
static pthread_once_t g_qs_tls_once = PTHREAD_ONCE_INIT;
static pthread_key_t g_qs_tls_key;

static void qs_tls_drain(qs_tls_cache *c) {
	c->registered = 2;
	for (int i = 0; i < QS_SLAB_CLASSES; i++) {
		qs_slab_node *n = c->head[i];
		while (n) {
			qs_slab_node *next = n->next;
			free(n);
			n = next;
		}
		c->head[i] = NULL;
		c->count[i] = 0;
	}
}

static void qs_tls_destroy(void *p) {
	qs_tls_drain((qs_tls_cache *)p);
}

static void qs_tls_atexit(void) {
	qs_tls_drain(&g_qs_tls);
}

static void qs_tls_key_init(void) {
	(void)pthread_key_create(&g_qs_tls_key, qs_tls_destroy);
	(void)atexit(qs_tls_atexit);
}

static inline int qs_slab_class(size_t sz) {
	if (sz < ((size_t)1 << QS_SLAB_MIN_SHIFT) || sz > ((size_t)1 << QS_SLAB_MAX_SHIFT)) return -1;
	if ((sz & (sz - 1)) != 0) return -1;
	return __builtin_ctzll((unsigned long long)sz) - QS_SLAB_MIN_SHIFT;
}

static void *qs_slab_alloc(size_t sz) {
	int cls = qs_slab_class(sz);
	if (cls >= 0 && g_qs_tls.head[cls]) {
		qs_slab_node *n = g_qs_tls.head[cls];
		g_qs_tls.head[cls] = n->next;
		g_qs_tls.count[cls]--;
		return n;
	}
	return malloc(sz);
}

static void qs_slab_free(void *p, size_t sz) {
	if (!p) return;
	int cls = qs_slab_class(sz);
	if (cls >= 0 && g_qs_tls.registered != 2 && g_qs_tls.count[cls] < QS_SLAB_LIMITS[cls]) {
		if (g_qs_tls.registered == 0) {
			pthread_once(&g_qs_tls_once, qs_tls_key_init);
			(void)pthread_setspecific(g_qs_tls_key, &g_qs_tls);
			g_qs_tls.registered = 1;
		}
		qs_slab_node *n = (qs_slab_node *)p;
		n->next = g_qs_tls.head[cls];
		g_qs_tls.head[cls] = n;
		g_qs_tls.count[cls]++;
		return;
	}
	free(p);
}

// ---- Range sets ----------------------------------------------------------------------------

void hw_qc_ranges_init(hw_qc_ranges *s, size_t max, int drop) {
	s->r = NULL;
	s->n = 0;
	s->cap = 0;
	s->max = max;
	s->drop = drop;
	s->floor = 0;
}

void hw_qc_ranges_clear(hw_qc_ranges *s) {
	qs_slab_free(s->r, s->cap * sizeof(*s->r));
	s->r = NULL;
	s->n = s->cap = 0;
}

static int ranges_grow(hw_qc_ranges *s) {
	if (s->n < s->cap) return 0;
	size_t cap = s->cap ? s->cap * 2 : 4;
	size_t bytes = cap * sizeof(*s->r);
	hw_qc_range *r;
	if (bytes <= ((size_t)1 << QS_SLAB_MAX_SHIFT)) {
		r = qs_slab_alloc(bytes);
		if (!r) return -1;
		if (s->n) memcpy(r, s->r, s->n * sizeof(*r));
		qs_slab_free(s->r, s->cap * sizeof(*s->r));
	} else {
		r = realloc(s->r, bytes);
		if (!r) return -1;
	}
	s->r = r;
	s->cap = cap;
	return 0;
}

// The first range whose hi is >= v (one that ends before v cannot touch it).
static size_t ranges_find(const hw_qc_ranges *s, uint64_t v) {
	if (s->n <= 8) {
		for (size_t i = 0; i < s->n; i++) {
			if (s->r[i].hi >= v) return i;
		}
		return s->n;
	}
	size_t lo = 0, hi = s->n;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		if (s->r[mid].hi < v) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	return lo;
}

int hw_qc_ranges_add(hw_qc_ranges *s, uint64_t lo, uint64_t hi) {
	if (s->drop && lo < s->floor) lo = s->floor;
	if (lo >= hi) return 0;
	if (!s->n) {
		if (s->max && s->n >= s->max) {
			if (!s->drop) return -1;
			if (s->floor < hi) s->floor = hi;
			return 0;
		}
		if (ranges_grow(s) < 0) return -1;
		s->r[0].lo = lo;
		s->r[0].hi = hi;
		s->n = 1;
		return 0;
	}
	hw_qc_range *last = &s->r[s->n - 1];
	// The common case: extending the last range.
	if (last->hi >= lo && last->lo <= lo) {
		if (hi > last->hi) last->hi = hi;
		return 0;
	}
	// Strictly past the last range: append without searching or shifting.
	if (lo > last->hi) {
		if (s->max && s->n >= s->max) {
			if (!s->drop) return -1;
			if (s->floor < s->r[0].hi) s->floor = s->r[0].hi;
			if (s->n > 1) memmove(&s->r[0], &s->r[1], (s->n - 1) * sizeof(s->r[0]));
			s->r[s->n - 1].lo = lo;
			s->r[s->n - 1].hi = hi;
			return 0;
		}
		if (ranges_grow(s) < 0) return -1;
		s->r[s->n].lo = lo;
		s->r[s->n].hi = hi;
		s->n++;
		return 0;
	}
	size_t i = ranges_find(s, lo);
	size_t j = i;
	while (j < s->n && s->r[j].lo <= hi) j++;
	if (i == j) {
		if (s->max && s->n >= s->max) {
			if (!s->drop) return -1;
			if (i == 0) {
				// Lower than everything kept: it would be the one forgotten.
				if (s->floor < hi) s->floor = hi;
				return 0;
			}
			if (s->floor < s->r[0].hi) s->floor = s->r[0].hi;
			memmove(&s->r[0], &s->r[1], (s->n - 1) * sizeof(s->r[0]));
			s->n--;
			i--;
		}
		if (ranges_grow(s) < 0 || s->n >= s->cap || i > s->n) return -1;
		memmove(&s->r[i + 1], &s->r[i], (s->n - i) * sizeof(s->r[0]));
		s->r[i].lo = lo;
		s->r[i].hi = hi;
		s->n++;
		return 0;
	}
	if (lo < s->r[i].lo) s->r[i].lo = lo;
	s->r[i].hi = HW_MAX(hi, s->r[j - 1].hi);
	if (j - i > 1) {
		memmove(&s->r[i + 1], &s->r[j], (s->n - j) * sizeof(s->r[0]));
		s->n -= j - i - 1;
	}
	return 0;
}

int hw_qc_ranges_remove(hw_qc_ranges *s, uint64_t lo, uint64_t hi) {
	if (lo >= hi || !s->n) return 0;
	if (hi <= s->r[0].lo || lo >= s->r[s->n - 1].hi) return 0;
	size_t i = (lo == 0) ? 0 : ranges_find(s, lo + 1);
	if (i >= s->n || s->r[i].lo >= hi) return 0;
	// Fast path: erase all fully-contained ranges in one memmove instead of one shift per range.
	size_t erase_start = i;
	size_t erase_end = i;
	while (erase_end < s->n && s->r[erase_end].lo >= lo && s->r[erase_end].hi <= hi) erase_end++;
	if (erase_end > erase_start) {
		if (erase_end < s->n) {
			memmove(&s->r[erase_start], &s->r[erase_end], (s->n - erase_end) * sizeof(s->r[0]));
		}
		s->n -= erase_end - erase_start;
		if (i < s->n && s->r[i].lo < hi) s->r[i].lo = hi;
		return 0;
	}
	hw_qc_range *r = &s->r[i];
	if (r->lo < lo && r->hi > hi) {
		if (ranges_grow(s) < 0) return -1;
		memmove(&s->r[i + 1], &s->r[i], (s->n - i) * sizeof(s->r[0]));
		s->n++;
		s->r[i].hi = lo;
		s->r[i + 1].lo = hi;
		return 0;
	}
	if (r->lo < lo) {
		r->hi = lo;
		erase_start = i + 1;
		erase_end = erase_start;
		while (erase_end < s->n && s->r[erase_end].hi <= hi) erase_end++;
		if (erase_end > erase_start) {
			if (erase_end < s->n) {
				memmove(&s->r[erase_start], &s->r[erase_end], (s->n - erase_end) * sizeof(s->r[0]));
			}
			s->n -= erase_end - erase_start;
		}
		if (erase_start < s->n && s->r[erase_start].lo < hi) s->r[erase_start].lo = hi;
	} else {
		r->lo = hi;
	}
	return 0;
}

int hw_qc_ranges_contains(const hw_qc_ranges *s, uint64_t v) {
	if (s->drop && v < s->floor) return 1;
	if (!s->n || v < s->r[0].lo || v >= s->r[s->n - 1].hi) return 0;
	size_t i = ranges_find(s, v + 1);
	return i < s->n && s->r[i].lo <= v;
}

void hw_qc_ranges_forget_below(hw_qc_ranges *s, uint64_t v) {
	size_t k = 0;
	while (k < s->n && s->r[k].hi <= v) k++;
	if (k) {
		memmove(&s->r[0], &s->r[k], (s->n - k) * sizeof(s->r[0]));
		s->n -= k;
	}
}

void hw_qc_ranges_prune_below(hw_qc_ranges *s, uint64_t v) {
	hw_qc_ranges_forget_below(s, v);
	if (s->floor < v) s->floor = v;
}

// ---- Ring helpers --------------------------------------------------------------------------

static void ring_put(uint8_t *buf, size_t cap, uint64_t off, const uint8_t *src, size_t len) {
	size_t pos = (size_t)(off & (cap - 1));
	size_t first = HW_MIN(len, cap - pos);
	memcpy(buf + pos, src, first);
	if (len > first) memcpy(buf, src + first, len - first);
}

static void ring_get(const uint8_t *buf, size_t cap, uint64_t off, uint8_t *dst, size_t len) {
	size_t pos = (size_t)(off & (cap - 1));
	size_t first = HW_MIN(len, cap - pos);
	memcpy(dst, buf + pos, first);
	if (len > first) memcpy(dst + first, buf, len - first);
}

static size_t pow2_at_least(size_t n) {
	if (n <= 128) return 128;
	if (n > ((size_t)1 << (sizeof(size_t) * 8 - 1))) return n;
	return (size_t)1 << (sizeof(size_t) * 8 - (unsigned)__builtin_clzll((unsigned long long)(n - 1)));
}

// ---- Send buffer ---------------------------------------------------------------------------

void hw_qc_sendbuf_init(hw_qc_sendbuf *b) {
	b->buf = NULL;
	b->cap = 0;
	b->base = 0;
	b->end = 0;
	b->sent = 0;
	hw_qc_ranges_init(&b->acked, 0, 0);
	hw_qc_ranges_init(&b->lost, 0, 0);
	b->fin = 0;
	b->fin_sent = 0;
	b->fin_acked = 0;
	b->fin_lost = 0;
}

void hw_qc_sendbuf_clear(hw_qc_sendbuf *b) {
	qs_slab_free(b->buf, b->cap);
	hw_qc_ranges_clear(&b->acked);
	hw_qc_ranges_clear(&b->lost);
	b->buf = NULL;
	b->cap = 0;
}

int hw_qc_sendbuf_write(hw_qc_sendbuf *b, const uint8_t *data, size_t len) {
	if (!len) return 0;
	size_t held = (size_t)(b->end - b->base);
	if (held + len > b->cap) {
		size_t cap = pow2_at_least(held + len);
		uint8_t *nb = qs_slab_alloc(cap);
		if (!nb) return -1;
		// Re-lay the held bytes at their positions in the bigger ring.
		if (b->buf) {
			for (uint64_t off = b->base; off < b->end;) {
				size_t pos = (size_t)(off & (b->cap - 1));
				size_t n = (size_t)HW_MIN(b->end - off, (uint64_t)(b->cap - pos));
				ring_put(nb, cap, off, b->buf + pos, n);
				off += n;
			}
			qs_slab_free(b->buf, b->cap);
		}
		b->buf = nb;
		b->cap = cap;
	}
	ring_put(b->buf, b->cap, b->end, data, len);
	b->end += len;
	return 0;
}

int hw_qc_sendbuf_pending(const hw_qc_sendbuf *b) {
	if (b->lost.n || b->sent < b->end) return 1;
	if (b->fin && (!b->fin_sent || b->fin_lost) && !b->fin_acked) return 1;
	return 0;
}

int hw_qc_sendbuf_next(const hw_qc_sendbuf *b, size_t max, uint64_t *off, size_t *len, int *fin) {
	if (b->lost.n) {
		const hw_qc_range *r = &b->lost.r[0];
		uint64_t n = HW_MIN(r->hi - r->lo, (uint64_t)max);
		*off = r->lo;
		*len = (size_t)n;
		*fin = b->fin && r->lo + n == b->end && b->sent == b->end && (b->fin_lost || !b->fin_sent) && !b->fin_acked;
		return n > 0 || *fin;
	}
	if (b->sent < b->end) {
		uint64_t n = HW_MIN(b->end - b->sent, (uint64_t)max);
		*off = b->sent;
		*len = (size_t)n;
		*fin = b->fin && b->sent + n == b->end && !b->fin_acked;
		return n > 0 || *fin;
	}
	if (b->fin && (!b->fin_sent || b->fin_lost) && !b->fin_acked) {
		*off = b->end;
		*len = 0;
		*fin = 1;
		return 1;
	}
	return 0;
}

void hw_qc_sendbuf_copy(const hw_qc_sendbuf *b, uint64_t off, size_t len, uint8_t *dst) {
	if (len) ring_get(b->buf, b->cap, off, dst, len);
}

void hw_qc_sendbuf_runs(const hw_qc_sendbuf *b, uint64_t off, size_t len, const uint8_t **p1, size_t *len1,
                        const uint8_t **p2, size_t *len2) {
	size_t pos = b->cap ? (size_t)(off & (b->cap - 1)) : 0;
	size_t first = HW_MIN(len, b->cap - pos);
	*p1 = b->buf + pos;
	*len1 = first;
	*p2 = b->buf;
	*len2 = len - first;
}

void hw_qc_sendbuf_sent(hw_qc_sendbuf *b, uint64_t off, size_t len, int fin) {
	if (b->lost.n) hw_qc_ranges_remove(&b->lost, off, off + len);
	if (off + len > b->sent) b->sent = off + len;
	if (fin) {
		b->fin_sent = 1;
		b->fin_lost = 0;
	}
}

size_t hw_qc_sendbuf_ack(hw_qc_sendbuf *b, uint64_t off, size_t len, int fin) {
	if (fin) b->fin_acked = 1;
	uint64_t lo = HW_MAX(off, b->base), hi = off + len;
	if (lo >= hi) return 0;
	if (b->lost.n) hw_qc_ranges_remove(&b->lost, lo, hi);
	if (lo == b->base && (!b->acked.n || b->acked.r[0].lo > hi)) {
		// In-order acknowledgment, the usual case: no range to keep.
		b->base = hi;
		if (b->base == b->end && !b->acked.n && !b->lost.n && b->cap > 16384) {
			qs_slab_free(b->buf, b->cap);
			b->buf = NULL;
			b->cap = 0;
		}
		return (size_t)(hi - lo);
	}
	if (hw_qc_ranges_add(&b->acked, lo, hi) < 0) return 0; // forgotten, sent again if lost: harmless
	if (b->acked.r[0].lo != b->base) return 0;
	uint64_t nb = b->acked.r[0].hi;
	size_t freed = (size_t)(nb - b->base);
	b->base = nb;
	if (b->acked.n > 1) {
		memmove(&b->acked.r[0], &b->acked.r[1], (b->acked.n - 1) * sizeof(b->acked.r[0]));
	}
	b->acked.n--;
	if (b->base == b->end && !b->acked.n && !b->lost.n && b->cap > 16384) {
		qs_slab_free(b->buf, b->cap);
		b->buf = NULL;
		b->cap = 0;
	}
	return freed;
}

void hw_qc_sendbuf_lost(hw_qc_sendbuf *b, uint64_t off, size_t len, int fin) {
	if (fin && !b->fin_acked) b->fin_lost = 1;
	uint64_t lo = HW_MAX(off, b->base), hi = off + len;
	if (hi > b->sent) hi = b->sent;
	if (lo >= hi) return;
	// Add [lo, hi) minus the acknowledged ranges.
	size_t i = (b->acked.n > 8) ? ranges_find(&b->acked, lo + 1) : 0;
	while (i < b->acked.n && b->acked.r[i].hi <= lo) i++;
	uint64_t at = lo;
	for (; i < b->acked.n && b->acked.r[i].lo < hi; i++) {
		if (b->acked.r[i].lo > at) hw_qc_ranges_add(&b->lost, at, b->acked.r[i].lo);
		at = HW_MAX(at, b->acked.r[i].hi);
	}
	if (at < hi) hw_qc_ranges_add(&b->lost, at, hi);
}

// ---- Receive reassembly --------------------------------------------------------------------

void hw_qc_recvbuf_init(hw_qc_recvbuf *b, size_t max_ranges) {
	b->buf = NULL;
	b->cap = 0;
	b->off = 0;
	b->highest = 0;
	b->final = HW_QC_NONE;
	hw_qc_ranges_init(&b->have, max_ranges, 0);
}

void hw_qc_recvbuf_clear(hw_qc_recvbuf *b) {
	qs_slab_free(b->buf, b->cap);
	b->buf = NULL;
	b->cap = 0;
	hw_qc_ranges_clear(&b->have);
}

static int recvbuf_fit(hw_qc_recvbuf *b, uint64_t hi) {
	size_t need = (size_t)(hi - b->off);
	if (need <= b->cap) return 0;
	size_t cap = pow2_at_least(need);
	uint8_t *nb = qs_slab_alloc(cap);
	if (!nb) return -1;
	if (b->buf) {
		for (size_t i = 0; i < b->have.n; i++) {
			for (uint64_t off = b->have.r[i].lo; off < b->have.r[i].hi;) {
				size_t pos = (size_t)(off & (b->cap - 1));
				size_t n = (size_t)HW_MIN(b->have.r[i].hi - off, (uint64_t)(b->cap - pos));
				ring_put(nb, cap, off, b->buf + pos, n);
				off += n;
			}
		}
		qs_slab_free(b->buf, b->cap);
	}
	b->buf = nb;
	b->cap = cap;
	return 0;
}

static int recvbuf_push_ooo(hw_qc_recvbuf *b, uint64_t off, uint64_t hi, const uint8_t *data, size_t len) {
	if (!b->have.n) {
		if (recvbuf_fit(b, hi) < 0) return -1;
		if (ranges_grow(&b->have) < 0) return -1;
		ring_put(b->buf, b->cap, off, data, len);
		b->have.r[0].lo = off;
		b->have.r[0].hi = hi;
		b->have.n = 1;
		return 0;
	}
	hw_qc_range *last = &b->have.r[b->have.n - 1];
	if (off >= last->hi) {
		if (off == last->hi) {
			if (recvbuf_fit(b, hi) < 0) return -1;
			ring_put(b->buf, b->cap, off, data, len);
			last->hi = hi;
			return 0;
		}
		if (b->have.max && b->have.n >= b->have.max) return -1;
		if (recvbuf_fit(b, hi) < 0) return -1;
		if (ranges_grow(&b->have) < 0) return -1;
		ring_put(b->buf, b->cap, off, data, len);
		b->have.r[b->have.n].lo = off;
		b->have.r[b->have.n].hi = hi;
		b->have.n++;
		return 0;
	}
	size_t i = ranges_find(&b->have, off);
	size_t j = i;
	while (j < b->have.n && b->have.r[j].lo <= hi) j++;
	if (i == j) {
		if (b->have.max && b->have.n >= b->have.max) return -1;
		if (recvbuf_fit(b, hi) < 0) return -1;
		if (ranges_grow(&b->have) < 0) return -1;
		ring_put(b->buf, b->cap, off, data, len);
		memmove(&b->have.r[i + 1], &b->have.r[i], (b->have.n - i) * sizeof(b->have.r[0]));
		b->have.r[i].lo = off;
		b->have.r[i].hi = hi;
		b->have.n++;
		return 0;
	}
	if (recvbuf_fit(b, hi) < 0) return -1;
	uint64_t at = off;
	for (size_t k = i; k < j; k++) {
		if (b->have.r[k].lo > at) ring_put(b->buf, b->cap, at, data + (at - off), (size_t)(b->have.r[k].lo - at));
		at = HW_MAX(at, b->have.r[k].hi);
	}
	if (at < hi) ring_put(b->buf, b->cap, at, data + (at - off), (size_t)(hi - at));
	if (off < b->have.r[i].lo) b->have.r[i].lo = off;
	b->have.r[i].hi = HW_MAX(hi, b->have.r[j - 1].hi);
	if (j - i > 1) {
		memmove(&b->have.r[i + 1], &b->have.r[j], (b->have.n - j) * sizeof(b->have.r[0]));
		b->have.n -= j - i - 1;
	}
	return 0;
}

int hw_qc_recvbuf_push(hw_qc_recvbuf *b, uint64_t off, const uint8_t *data, size_t len, const uint8_t **direct,
                       size_t *direct_len) {
	*direct = NULL;
	*direct_len = 0;
	uint64_t hi = off + len;
	if (hi > b->highest) b->highest = hi;
	if (HW_UNLIKELY(hi <= b->off)) return 0;
	if (HW_LIKELY(off <= b->off)) {
		// At the delivered offset: hand it over as it is.
		*direct = data + (b->off - off);
		*direct_len = (size_t)(hi - b->off);
		return 0;
	}
	return recvbuf_push_ooo(b, off, hi, data, len);
}

static void recvbuf_trim_below(hw_qc_recvbuf *b) {
	if (b->have.r[0].hi <= b->off) {
		size_t k = 1;
		while (k < b->have.n && b->have.r[k].hi <= b->off) k++;
		if (k < b->have.n) {
			memmove(&b->have.r[0], &b->have.r[k], (b->have.n - k) * sizeof(b->have.r[0]));
			b->have.n -= k;
			if (b->have.r[0].lo < b->off) b->have.r[0].lo = b->off;
		} else {
			b->have.n = 0;
		}
	} else {
		b->have.r[0].lo = b->off;
	}
}

void hw_qc_recvbuf_advance(hw_qc_recvbuf *b, size_t n) {
	b->off += n;
	if (HW_UNLIKELY(b->have.n && b->have.r[0].lo < b->off)) recvbuf_trim_below(b);
}

size_t hw_qc_recvbuf_peek(const hw_qc_recvbuf *b, const uint8_t **p) {
	if (!b->have.n || b->have.r[0].lo > b->off) return 0;
	size_t pos = (size_t)(b->off & (b->cap - 1));
	size_t n = (size_t)HW_MIN(b->have.r[0].hi - b->off, (uint64_t)(b->cap - pos));
	*p = b->buf + pos;
	return n;
}

// ---- Stream map ----------------------------------------------------------------------------

void hw_qc_smap_init(hw_qc_smap *m) {
	m->slot = NULL;
	m->cap = 0;
	m->count = 0;
}

void hw_qc_smap_clear(hw_qc_smap *m) {
	size_t bytes = m->cap * sizeof(*m->slot);
	if (bytes <= 4096) {
		qs_slab_free(m->slot, bytes);
	} else {
		free(m->slot);
	}
	m->slot = NULL;
	m->cap = 0;
	m->count = 0;
}

// Stream ids are bounded by the stream limits the endpoint grants, so the peer cannot pick them
// to collide; a multiplicative hash is enough.
static inline size_t smap_hash_mask(uint64_t id, size_t mask) {
	return (size_t)((id * 0x9e3779b97f4a7c15ull) >> 32) & mask;
}

hw_qc_stream *hw_qc_smap_get(const hw_qc_smap *m, uint64_t id) {
	if (HW_UNLIKELY(!m->cap)) return NULL;
	size_t mask = m->cap - 1;
	hw_qc_stream *const *slots = m->slot;
	for (size_t i = smap_hash_mask(id, mask);; i = (i + 1) & mask) {
		hw_qc_stream *s = slots[i];
		if (!s) return NULL;
		if (s->id == id) return s;
	}
}

static inline int smap_insert(hw_qc_stream **slot, size_t mask, hw_qc_stream *s) {
	size_t i = smap_hash_mask(s->id, mask);
	while (slot[i]) {
		if (slot[i]->id == s->id) return 1;
		i = (i + 1) & mask;
	}
	slot[i] = s;
	return 0;
}

int hw_qc_smap_put(hw_qc_smap *m, hw_qc_stream *s) {
	if ((m->count + 1) * 2 > m->cap) {
		size_t cap = m->cap ? m->cap * 2 : 16;
		size_t bytes = cap * sizeof(*m->slot);
		hw_qc_stream **slot;
		if (bytes <= 4096) {
			slot = qs_slab_alloc(bytes);
			if (!slot) return -1;
			memset(slot, 0, bytes);
		} else {
			slot = calloc(cap, sizeof(*slot));
			if (!slot) return -1;
		}
		size_t new_mask = cap - 1;
		for (size_t i = 0; i < m->cap; i++) {
			if (m->slot[i]) smap_insert(slot, new_mask, m->slot[i]);
		}
		size_t old_bytes = m->cap * sizeof(*m->slot);
		if (old_bytes <= 4096) {
			qs_slab_free(m->slot, old_bytes);
		} else {
			free(m->slot);
		}
		m->slot = slot;
		m->cap = cap;
	}
	if (smap_insert(m->slot, m->cap - 1, s) == 0) m->count++;
	return 0;
}

void hw_qc_smap_remove(hw_qc_smap *m, uint64_t id) {
	if (!m->cap) return;
	size_t mask = m->cap - 1;
	hw_qc_stream **slots = m->slot;
	size_t i = smap_hash_mask(id, mask);
	while (slots[i] && slots[i]->id != id) i = (i + 1) & mask;
	if (!slots[i]) return;
	slots[i] = NULL;
	m->count--;
	// Backward shift: pull later entries of the run into the hole when their home allows.
	for (size_t j = (i + 1) & mask; slots[j]; j = (j + 1) & mask) {
		size_t home = smap_hash_mask(slots[j]->id, mask);
		// The entry at j may move to i when i lies cyclically in [home, j).
		int movable = (j > i) ? (home <= i || home > j) : (home <= i && home > j);
		if (movable) {
			slots[i] = slots[j];
			slots[j] = NULL;
			i = j;
		}
	}
}
