/*
 * hw_wasm_zstd.c - compact freestanding RFC 8878 Zstandard (Zstd) streaming & one-shot decoder.
 *
 * Pure ISO C11, zero host imports. Supports Raw, RLE, and Compressed blocks; FSE and Huffman
 * literals (1-stream and 4-stream, treeless reuse); LZ77 sequences with repeat offsets and
 * predefined/RLE/compressed/repeat FSE tables; skippable frames; multi-frame concatenation;
 * Frame_Content_Size checks; and xxHash64 content checksum verification.
 */
#include "hw_wasm_zstd.h"

#include <stddef.h>
#include <stdint.h>

#include "hw_wasm_mem.h"

#define ZSTD_MAGIC          0xFD2FB528u
#define ZSTD_SKIP_MASK      0xFFFFFFF0u
#define ZSTD_SKIP_MAGIC     0x184D2A50u

#define ZSTD_BLK_MAX        131072u
#define ZSTD_STREAM_MAX     8u
#define ZSTD_IN_INIT        65536u
#define ZSTD_IN_MAX         (16u * 1024u * 1024u + 65536u)
#define ZSTD_WIN_MIN        131072u

#define ZSTD_LL_MAX_LOG     9u
#define ZSTD_ML_MAX_LOG     9u
#define ZSTD_OF_MAX_LOG     8u
#define ZSTD_HF_MAX_LOG     6u
#define ZSTD_HUF_MAX_BITS   11u

#define ZSTD_LL_MAX_SYM     35u
#define ZSTD_ML_MAX_SYM     52u
#define ZSTD_OF_MAX_SYM     31u

#define XXH64_P1            0x9E3779B185EBCA87ULL
#define XXH64_P2            0xC2B2AE3D27D4EB4FULL
#define XXH64_P3            0x165667B19E3779F9ULL
#define XXH64_P4            0x85EBCA77C2B2AE63ULL
#define XXH64_P5            0x27D4EB2F165667C5ULL

// ===========================================================================
// 1. Little-endian & xxHash64 helpers
// ===========================================================================

static inline uint32_t z_le24(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
}

static inline uint64_t z_le64(const uint8_t *p) {
	return (uint64_t)hw_wasm_le32(p) | ((uint64_t)hw_wasm_le32(p + 4) << 32);
}

static inline uint64_t z_rotl64(uint64_t x, unsigned r) {
	return (x << r) | (x >> (64u - r));
}

typedef struct {
	uint64_t v[4];
	uint64_t total;
	uint32_t buf_len;
	uint8_t buf[32];
} xxh64_ctx;

static inline uint64_t xxh64_round(uint64_t acc, uint64_t in) {
	acc += in * XXH64_P2;
	acc = z_rotl64(acc, 31u);
	return acc * XXH64_P1;
}

static inline uint64_t xxh64_merge(uint64_t acc, uint64_t val) {
	acc ^= xxh64_round(0ULL, val);
	return acc * XXH64_P1 + XXH64_P4;
}

static void xxh64_init(xxh64_ctx *c) {
	c->v[0] = XXH64_P1 + XXH64_P2;
	c->v[1] = XXH64_P2;
	c->v[2] = 0ULL;
	c->v[3] = 0ULL - XXH64_P1;
	c->total = 0ULL;
	c->buf_len = 0u;
}

static void xxh64_update(xxh64_ctx *c, const uint8_t *data, uint32_t len) {
	if (len == 0u) return;
	c->total += len;
	if (c->buf_len > 0u) {
		uint32_t take = 32u - c->buf_len;
		if (take > len) {
			__builtin_memcpy(c->buf + c->buf_len, data, len);
			c->buf_len += len;
			return;
		}
		__builtin_memcpy(c->buf + c->buf_len, data, take);
		for (int i = 0; i < 4; i++) c->v[i] = xxh64_round(c->v[i], z_le64(c->buf + (i * 8)));
		data += take;
		len -= take;
		c->buf_len = 0u;
	}
	while (len >= 32u) {
		for (int i = 0; i < 4; i++) c->v[i] = xxh64_round(c->v[i], z_le64(data + (i * 8)));
		data += 32u;
		len -= 32u;
	}
	if (len > 0u) {
		__builtin_memcpy(c->buf, data, len);
		c->buf_len = len;
	}
}

static uint32_t xxh64_digest32(const xxh64_ctx *c) {
	uint64_t h;
	if (c->total >= 32ULL) {
		h = z_rotl64(c->v[0], 1u) + z_rotl64(c->v[1], 7u) + z_rotl64(c->v[2], 12u) + z_rotl64(c->v[3], 18u);
		for (int i = 0; i < 4; i++) h = xxh64_merge(h, c->v[i]);
	} else {
		h = XXH64_P5;
	}
	h += c->total;
	const uint8_t *p = c->buf;
	uint32_t rem = c->buf_len;
	while (rem >= 8u) {
		h ^= xxh64_round(0ULL, z_le64(p));
		h = z_rotl64(h, 27u) * XXH64_P1 + XXH64_P4;
		p += 8u;
		rem -= 8u;
	}
	if (rem >= 4u) {
		h ^= (uint64_t)hw_wasm_le32(p) * XXH64_P1;
		h = z_rotl64(h, 23u) * XXH64_P2 + XXH64_P3;
		p += 4u;
		rem -= 4u;
	}
	while (rem > 0u) {
		h ^= (uint64_t)(*p++) * XXH64_P5;
		h = z_rotl64(h, 11u) * XXH64_P1;
		rem--;
	}
	h ^= h >> 33;
	h *= XXH64_P2;
	h ^= h >> 29;
	h *= XXH64_P3;
	h ^= h >> 32;
	return (uint32_t)h;
}

// ===========================================================================
// 2. Forward LSB-first (FSE headers) and Reverse MSB-first (data) bitstreams
// ===========================================================================

typedef struct {
	const uint8_t *src;
	uint32_t len;
	uint32_t bit_pos;
} z_fbit;

static uint32_t fbit_peek(const z_fbit *fb, uint32_t n) {
	uint32_t byte_pos = fb->bit_pos >> 3;
	uint32_t bit_off = fb->bit_pos & 7u;
	uint32_t w = 0u;
	for (uint32_t i = 0; i < 4u && byte_pos + i < fb->len; i++) {
		w |= (uint32_t)fb->src[byte_pos + i] << (i * 8u);
	}
	return (w >> bit_off) & ((1u << n) - 1u);
}

static uint32_t fbit_read(z_fbit *fb, uint32_t n) {
	uint32_t v = fbit_peek(fb, n);
	fb->bit_pos += n;
	return v;
}

typedef struct {
	const uint8_t *src;
	uint32_t ptr;
	uint64_t buf;
	uint32_t in_buf;
	int64_t bits_left;
} z_rbit;

static int rbit_init(z_rbit *rb, const uint8_t *src, uint32_t len) {
	if (len == 0u || src[len - 1u] == 0u) return -1;
	uint8_t last = src[len - 1u];
	uint32_t hb = 31u - (uint32_t)__builtin_clz((uint32_t)last);
	rb->src = src;
	rb->ptr = len - 1u;
	rb->buf = (uint64_t)(last & ((1u << hb) - 1u));
	rb->in_buf = hb;
	rb->bits_left = (int64_t)hb + (int64_t)rb->ptr * 8;
	return 0;
}

static inline void rbit_refill(z_rbit *rb) {
	while (rb->in_buf <= 56u && rb->ptr > 0u) {
		rb->ptr--;
		rb->buf = (rb->buf << 8) | (uint64_t)rb->src[rb->ptr];
		rb->in_buf += 8u;
	}
}

static inline uint32_t rbit_read(z_rbit *rb, uint32_t n) {
	if (n == 0u) return 0u;
	rbit_refill(rb);
	rb->bits_left -= (int64_t)n;
	if (rb->in_buf >= n) {
		rb->in_buf -= n;
		uint32_t mask = (n == 32u) ? 0xFFFFFFFFu : ((1u << n) - 1u);
		return (uint32_t)(rb->buf >> rb->in_buf) & mask;
	}
	uint32_t rem = rb->in_buf;
	uint32_t mask = rem ? ((1u << rem) - 1u) : 0u;
	rb->in_buf = 0u;
	return (uint32_t)(rb->buf & mask) << (n - rem);
}

static inline uint32_t rbit_peek(z_rbit *rb, uint32_t n) {
	rbit_refill(rb);
	if (rb->in_buf >= n) {
		return (uint32_t)(rb->buf >> (rb->in_buf - n)) & ((1u << n) - 1u);
	}
	uint32_t rem = rb->in_buf;
	uint32_t mask = rem ? ((1u << rem) - 1u) : 0u;
	return (uint32_t)(rb->buf & mask) << (n - rem);
}

static inline void rbit_consume(z_rbit *rb, uint32_t n) {
	rb->bits_left -= (int64_t)n;
	rb->in_buf = (rb->in_buf >= n) ? (rb->in_buf - n) : 0u;
}

// ===========================================================================
// 3. FSE tables & Huffman literals decoder
// ===========================================================================

typedef struct {
	uint16_t base;
	uint8_t nbits;
	uint8_t sym;
} fse_ent;

typedef struct {
	fse_ent *tab;
	uint8_t alog;
	uint8_t rle;
	uint8_t rle_sym;
	uint8_t valid;
} fse_tbl;

static const int8_t Z_LL_DEF[36] = {4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2,  2,
                                    2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1};
static const int8_t Z_ML_DEF[53] = {1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1};
static const int8_t Z_OF_DEF[29] = {1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1,
                                    1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1};

static const uint8_t Z_LL_BITS[20] = {1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const uint8_t Z_ML_BITS[21] = {1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

static void z_ll_info(uint32_t sym, uint32_t *base, uint32_t *bits) {
	if (sym < 16u) {
		*base = sym;
		*bits = 0u;
		return;
	}
	uint32_t b = 16u;
	for (uint32_t i = 16u; i < sym; i++) b += 1u << Z_LL_BITS[i - 16u];
	*base = b;
	*bits = Z_LL_BITS[sym - 16u];
}

static void z_ml_info(uint32_t sym, uint32_t *base, uint32_t *bits) {
	if (sym < 32u) {
		*base = sym + 3u;
		*bits = 0u;
		return;
	}
	uint32_t b = 35u;
	for (uint32_t i = 32u; i < sym; i++) b += 1u << Z_ML_BITS[i - 32u];
	*base = b;
	*bits = Z_ML_BITS[sym - 32u];
}

static int fse_read_ncount(const uint8_t *src, uint32_t len, int16_t *norm, uint32_t max_sym, uint32_t max_log,
                           uint32_t *out_alog, uint32_t *out_nsym, uint32_t *out_used) {
	if (len == 0u) return -1;
	z_fbit fb = {src, len, 0u};
	uint32_t alog = fbit_read(&fb, 4u) + 5u;
	if (alog > max_log || fb.bit_pos > len * 8u) return -1;
	int32_t remaining = (int32_t)(1u << alog) + 1;
	uint32_t threshold = 1u << alog;
	uint32_t nb_bits = alog + 1u;
	uint32_t sym = 0u;
	int prev0 = 0;

	while (sym <= max_sym && remaining > 1) {
		if (prev0) {
			uint32_t n0 = sym;
			while (fbit_peek(&fb, 2u) == 3u) {
				fb.bit_pos += 2u;
				if (fb.bit_pos > len * 8u) return -1;
				n0 += 3u;
				if (n0 > max_sym) return -1;
			}
			uint32_t extra = fbit_read(&fb, 2u);
			if (fb.bit_pos > len * 8u) return -1;
			n0 += extra;
			if (n0 > max_sym) return -1;
			while (sym < n0) norm[sym++] = 0;
			goto read_count;
		}
	read_count:
		if (sym > max_sym) return -1;
		int32_t max_val = (int32_t)(2u * threshold - 1u) - remaining;
		uint32_t peek = fbit_peek(&fb, nb_bits);
		uint32_t low = peek & (threshold - 1u);
		int32_t count;
		if ((int32_t)low < max_val) {
			count = (int32_t)low;
			fb.bit_pos += nb_bits - 1u;
		} else {
			count = (int32_t)peek;
			if (count >= (int32_t)threshold) count -= max_val;
			fb.bit_pos += nb_bits;
		}
		if (fb.bit_pos > len * 8u) return -1;
		count--;
		remaining -= (count == -1) ? 1 : count;
		norm[sym++] = (int16_t)count;
		prev0 = (count == 0);
		if (remaining < 1) return -1;
		while (remaining < (int32_t)threshold) {
			nb_bits--;
			threshold >>= 1;
		}
	}
	if (remaining != 1) return -1;
	uint32_t used = (fb.bit_pos + 7u) >> 3;
	if (used > len) return -1;
	*out_alog = alog;
	*out_nsym = sym;
	*out_used = used;
	return 0;
}

static int fse_build_table(fse_tbl *t, const int16_t *norm, uint32_t nsym, uint32_t alog) {
	uint32_t tsz = 1u << alog;
	uint32_t high = tsz - 1u;
	uint8_t sym_of[512];
	uint16_t next_s[64];
	if (tsz > 512u || nsym > 64u) return -1;

	for (uint32_t s = 0u; s < nsym; s++) {
		if (norm[s] == -1) {
			if (high == 0u && s + 1u < nsym) return -1;
			sym_of[high--] = (uint8_t)s;
			next_s[s] = 1u;
		} else if (norm[s] >= 0) {
			next_s[s] = (uint16_t)norm[s];
		} else {
			return -1;
		}
	}

	uint32_t pos = 0u;
	uint32_t step = (tsz >> 1) + (tsz >> 3) + 3u;
	uint32_t mask = tsz - 1u;
	for (uint32_t s = 0u; s < nsym; s++) {
		for (int32_t i = 0; i < norm[s]; i++) {
			sym_of[pos] = (uint8_t)s;
			do {
				pos = (pos + step) & mask;
			} while (pos > high);
		}
	}
	if (pos != 0u) return -1;

	for (uint32_t u = 0u; u < tsz; u++) {
		uint8_t s = sym_of[u];
		uint16_t nx = next_s[s]++;
		uint32_t nb = alog - (31u - (uint32_t)__builtin_clz((uint32_t)nx));
		t->tab[u].sym = s;
		t->tab[u].nbits = (uint8_t)nb;
		t->tab[u].base = (uint16_t)(((uint32_t)nx << nb) - tsz);
	}
	t->alog = (uint8_t)alog;
	t->rle = 0u;
	t->valid = 1u;
	return 0;
}

static int fse_build_default(fse_tbl *t, const int8_t *def, uint32_t nsym, uint32_t alog) {
	int16_t norm[64];
	for (uint32_t i = 0u; i < nsym; i++) norm[i] = def[i];
	return fse_build_table(t, norm, nsym, alog);
}

static int fse_load_mode(fse_tbl *t, uint32_t mode, const uint8_t *src, uint32_t rem, const int8_t *def,
                         uint32_t def_nsym, uint32_t def_alog, uint32_t max_sym, uint32_t max_log, uint32_t *out_used) {
	*out_used = 0u;
	if (mode == 0u) {
		return fse_build_default(t, def, def_nsym, def_alog);
	}
	if (mode == 1u) {
		if (rem < 1u || src[0] > max_sym) return -1;
		t->rle = 1u;
		t->rle_sym = src[0];
		t->alog = 0u;
		t->valid = 1u;
		*out_used = 1u;
		return 0;
	}
	if (mode == 2u) {
		int16_t norm[64];
		uint32_t alog = 0u, nsym = 0u, used = 0u;
		if (fse_read_ncount(src, rem, norm, max_sym, max_log, &alog, &nsym, &used) != 0) return -1;
		if (fse_build_table(t, norm, nsym, alog) != 0) return -1;
		*out_used = used;
		return 0;
	}
	// mode == 3: repeat previous table
	return t->valid ? 0 : -1;
}

static int huf_build_table(const uint8_t *src, uint32_t len, fse_ent *hf_tmp, uint16_t *huf_tab, uint32_t *out_bits,
                           uint32_t *out_hdr_used) {
	if (len == 0u) return -1;
	uint8_t hb = src[0];
	uint8_t weights[256];
	uint32_t nw = 0u;
	uint32_t hdr_used = 0u;

	if (hb < 128u) {
		uint32_t csz = hb;
		if (csz == 0u || 1u + csz > len) return -1;
		hdr_used = 1u + csz;
		int16_t norm[16];
		uint32_t alog = 0u, nsym = 0u, nused = 0u;
		if (fse_read_ncount(src + 1u, csz, norm, 12u, ZSTD_HF_MAX_LOG, &alog, &nsym, &nused) != 0) return -1;
		if (nused >= csz) return -1;
		fse_tbl ht = {hf_tmp, 0u, 0u, 0u, 0u};
		if (fse_build_table(&ht, norm, nsym, alog) != 0) return -1;
		z_rbit rb;
		if (rbit_init(&rb, src + 1u + nused, csz - nused) != 0) return -1;
		uint32_t s1 = rbit_read(&rb, alog);
		uint32_t s2 = rbit_read(&rb, alog);
		if (rb.bits_left < 0) return -1;
		for (;;) {
			if (nw >= 255u) return -1;
			weights[nw++] = ht.tab[s1].sym;
			uint32_t nb1 = ht.tab[s1].nbits;
			uint32_t ex1 = rbit_read(&rb, nb1);
			if (rb.bits_left < 0) {
				if (nw >= 255u) return -1;
				weights[nw++] = ht.tab[s2].sym;
				break;
			}
			s1 = (uint32_t)ht.tab[s1].base + ex1;
			if (s1 >= (1u << alog)) return -1;

			if (nw >= 255u) return -1;
			weights[nw++] = ht.tab[s2].sym;
			uint32_t nb2 = ht.tab[s2].nbits;
			uint32_t ex2 = rbit_read(&rb, nb2);
			if (rb.bits_left < 0) {
				if (nw >= 255u) return -1;
				weights[nw++] = ht.tab[s1].sym;
				break;
			}
			s2 = (uint32_t)ht.tab[s2].base + ex2;
			if (s2 >= (1u << alog)) return -1;
		}
	} else {
		nw = (uint32_t)hb - 127u;
		uint32_t nbytes = (nw + 1u) >> 1;
		if (1u + nbytes > len) return -1;
		hdr_used = 1u + nbytes;
		for (uint32_t i = 0u; i < nw; i++) {
			uint8_t b = src[1u + (i >> 1)];
			weights[i] = (i & 1u) ? (b & 0xFu) : (b >> 4);
		}
	}

	if (nw == 0u || nw > 255u) return -1;
	uint32_t sum = 0u;
	for (uint32_t i = 0u; i < nw; i++) {
		if (weights[i] > ZSTD_HUF_MAX_BITS) return -1;
		if (weights[i] > 0u) sum += 1u << (weights[i] - 1u);
	}
	if (sum == 0u || sum >= (1u << ZSTD_HUF_MAX_BITS)) return -1;
	uint32_t tlog = 32u - (uint32_t)__builtin_clz(sum);
	if (tlog > ZSTD_HUF_MAX_BITS) return -1;
	uint32_t left = (1u << tlog) - sum;
	if (left == 0u || (left & (left - 1u)) != 0u) return -1;
	weights[nw++] = (uint8_t)(1u + (uint32_t)__builtin_ctz(left));

	uint32_t rank_cnt[ZSTD_HUF_MAX_BITS + 2u];
	uint32_t rank_pos[ZSTD_HUF_MAX_BITS + 2u];
	__builtin_memset(rank_cnt, 0, sizeof(rank_cnt));
	for (uint32_t i = 0u; i < nw; i++) {
		if (weights[i] > 0u) rank_cnt[weights[i]]++;
	}
	uint32_t off = 0u;
	for (uint32_t w = 1u; w <= tlog; w++) {
		rank_pos[w] = off;
		off += rank_cnt[w] << (w - 1u);
	}
	if (off != (1u << tlog)) return -1;

	for (uint32_t s = 0u; s < nw; s++) {
		uint32_t w = weights[s];
		if (w == 0u) continue;
		uint32_t nb = tlog + 1u - w;
		uint32_t span = 1u << (w - 1u);
		uint16_t ent = (uint16_t)((s << 8) | nb);
		uint32_t idx = rank_pos[w];
		for (uint32_t k = 0u; k < span; k++) huf_tab[idx + k] = ent;
		rank_pos[w] += span;
	}
	*out_bits = tlog;
	*out_hdr_used = hdr_used;
	return 0;
}

static int huf_decode_1stream(const uint8_t *src, uint32_t len, uint8_t *dst, uint32_t out_n, const uint16_t *tab,
                              uint32_t tlog) {
	z_rbit rb;
	if (rbit_init(&rb, src, len) != 0) return -1;
	for (uint32_t i = 0u; i < out_n; i++) {
		uint16_t ent = tab[rbit_peek(&rb, tlog)];
		rbit_consume(&rb, ent & 0xFFu);
		dst[i] = (uint8_t)(ent >> 8);
	}
	return rb.bits_left == 0 ? 0 : -1;
}

// ===========================================================================
// 4. Streaming state & 8-slot reusable pool
// ===========================================================================

enum {
	ZSS_MAGIC = 0,
	ZSS_SKIP_SZ = 1,
	ZSS_SKIP_DATA = 2,
	ZSS_FHDR = 3,
	ZSS_BHDR = 4,
	ZSS_BLK_RAW = 5,
	ZSS_BLK_RLE = 6,
	ZSS_BLK_COMP = 7,
	ZSS_DRAIN = 8,
	ZSS_CKSUM = 9,
	ZSS_ERR = 10,
};

typedef struct {
	int used;
	int state;
	uint8_t *in_buf;
	uint32_t in_cap;
	uint32_t in_pos;
	uint32_t in_len;

	uint8_t *win;
	uint32_t win_cap;
	uint32_t win_mask;
	uint64_t win_pos;

	uint8_t *lit_buf;
	fse_ent *ll_mem;
	fse_ent *ml_mem;
	fse_ent *of_mem;
	fse_ent *hf_mem;
	uint16_t *huf_tab;
	uint32_t huf_bits;
	int huf_valid;

	fse_tbl ll_tbl;
	fse_tbl ml_tbl;
	fse_tbl of_tbl;

	uint32_t rep[3];
	uint32_t frame_win;
	uint32_t blk_max;
	uint32_t has_fcs;
	uint64_t fcs;
	uint64_t frame_out;
	uint32_t has_cksum;
	xxh64_ctx xxh;

	uint32_t fhd_len;
	uint32_t skip_rem;
	uint32_t last_blk;
	uint32_t blk_size;
	uint32_t blk_rem;
	uint64_t drain_pos;
	uint32_t drain_rem;
} hw_zstd_stream;

static hw_zstd_stream *g_zstd_streams[ZSTD_STREAM_MAX];

void hw_wasm_zstd_reset_pool(void) {
	for (uint32_t i = 0u; i < ZSTD_STREAM_MAX; i++) g_zstd_streams[i] = NULL;
}

static int z_inbuf_feed(hw_zstd_stream *s, const uint8_t *in, uint32_t in_len) {
	uint32_t rem = s->in_len - s->in_pos;
	if (s->in_pos > 0u) {
		if (rem > 0u) __builtin_memmove(s->in_buf, s->in_buf + s->in_pos, rem);
		s->in_pos = 0u;
		s->in_len = rem;
	}
	if (in_len == 0u) return 0;
	if (in_len > ZSTD_IN_MAX - rem) return -1;
	uint32_t need = rem + in_len;
	if (need > s->in_cap) {
		uint32_t ncap = s->in_cap ? s->in_cap : ZSTD_IN_INIT;
		while (ncap < need) ncap = ncap > (ZSTD_IN_MAX >> 1) ? ZSTD_IN_MAX : (ncap << 1);
		uint8_t *nbuf = (uint8_t *)(uintptr_t)wasm_alloc((int32_t)ncap);
		if (!nbuf) return -1;
		if (rem > 0u) __builtin_memcpy(nbuf, s->in_buf, rem);
		s->in_buf = nbuf;
		s->in_cap = ncap;
	}
	__builtin_memcpy(s->in_buf + rem, in, in_len);
	s->in_len = need;
	return 0;
}

static int z_ensure_win(hw_zstd_stream *s, uint32_t need) {
	if (need < ZSTD_WIN_MIN) need = ZSTD_WIN_MIN;
	uint32_t cap = ZSTD_WIN_MIN;
	while (cap < need) {
		if (cap >= HW_ZSTD_MAX_WIN) return -1;
		cap <<= 1;
	}
	if (cap <= s->win_cap) return 0;
	uint8_t *nw = (uint8_t *)(uintptr_t)wasm_alloc((int32_t)cap);
	if (!nw) return -1;
	s->win = nw;
	s->win_cap = cap;
	s->win_mask = cap - 1u;
	return 0;
}

static int z_magic_prefix_ok(const uint8_t *p, uint32_t rem) {
	if (rem == 0u) return 1;
	int z = (p[0] == 0x28u);
	int k = ((p[0] & 0xF0u) == 0x50u);
	if (rem >= 2u) {
		z = z && (p[1] == 0xB5u);
		k = k && (p[1] == 0x2Au);
	}
	if (rem >= 3u) {
		z = z && (p[2] == 0x2Fu);
		k = k && (p[2] == 0x4Du);
	}
	return z || k;
}

static int z_decode_comp_block(hw_zstd_stream *s, const uint8_t *blk, uint32_t blk_len, uint32_t *out_len) {
	if (blk_len < 1u) return -1;
	const uint8_t *p = blk;
	uint32_t rem = blk_len;

	// --- Literals section ---
	uint8_t lhdr = p[0];
	uint32_t ltype = lhdr & 3u;
	uint32_t lfmt = (lhdr >> 2) & 3u;
	uint32_t regen = 0u, comp = 0u, hsz = 0u;
	const uint8_t *lits = NULL;

	if (ltype == 0u || ltype == 1u) {
		if (lfmt == 0u || lfmt == 2u) {
			hsz = 1u;
			regen = lhdr >> 3;
		} else if (lfmt == 1u) {
			if (rem < 2u) return -1;
			hsz = 2u;
			regen = ((uint32_t)lhdr >> 4) | ((uint32_t)p[1] << 4);
		} else {
			if (rem < 3u) return -1;
			hsz = 3u;
			regen = ((uint32_t)lhdr >> 4) | ((uint32_t)p[1] << 4) | ((uint32_t)p[2] << 12);
		}
		if (regen > ZSTD_BLK_MAX || regen > s->blk_max) return -1;
		p += hsz;
		rem -= hsz;
		if (ltype == 0u) {
			if (rem < regen) return -1;
			lits = p;
			p += regen;
			rem -= regen;
		} else {
			if (rem < 1u) return -1;
			__builtin_memset(s->lit_buf, p[0], regen);
			lits = s->lit_buf;
			p++;
			rem--;
		}
	} else {
		uint32_t nstr = 4u;
		if (lfmt == 0u || lfmt == 1u) {
			if (rem < 3u) return -1;
			hsz = 3u;
			if (lfmt == 0u) nstr = 1u;
			uint32_t v = z_le24(p);
			regen = (v >> 4) & 0x3FFu;
			comp = (v >> 14) & 0x3FFu;
		} else if (lfmt == 2u) {
			if (rem < 4u) return -1;
			hsz = 4u;
			uint32_t v = hw_wasm_le32(p);
			regen = (v >> 4) & 0x3FFFu;
			comp = (v >> 18) & 0x3FFFu;
		} else {
			if (rem < 5u) return -1;
			hsz = 5u;
			uint64_t v = (uint64_t)hw_wasm_le32(p) | ((uint64_t)p[4] << 32);
			regen = (uint32_t)((v >> 4) & 0x3FFFFu);
			comp = (uint32_t)((v >> 22) & 0x3FFFFu);
		}
		if (regen == 0u || regen > ZSTD_BLK_MAX || regen > s->blk_max) return -1;
		p += hsz;
		rem -= hsz;
		if (rem < comp) return -1;
		const uint8_t *lp = p;
		uint32_t lrem = comp;
		p += comp;
		rem -= comp;

		if (ltype == 2u) {
			uint32_t th = 0u;
			if (huf_build_table(lp, lrem, s->hf_mem, s->huf_tab, &s->huf_bits, &th) != 0) return -1;
			s->huf_valid = 1;
			lp += th;
			lrem -= th;
		} else if (!s->huf_valid) {
			return -1;
		}

		if (nstr == 1u) {
			if (huf_decode_1stream(lp, lrem, s->lit_buf, regen, s->huf_tab, s->huf_bits) != 0) return -1;
		} else {
			if (lrem < 6u) return -1;
			uint32_t s1 = hw_wasm_le16(lp);
			uint32_t s2 = hw_wasm_le16(lp + 2u);
			uint32_t s3 = hw_wasm_le16(lp + 4u);
			lp += 6u;
			lrem -= 6u;
			if (s1 + s2 + s3 > lrem) return -1;
			uint32_t s4 = lrem - s1 - s2 - s3;
			uint32_t q = (regen + 3u) >> 2;
			if (3u * q > regen) return -1;
			if (huf_decode_1stream(lp, s1, s->lit_buf, q, s->huf_tab, s->huf_bits) != 0) return -1;
			if (huf_decode_1stream(lp + s1, s2, s->lit_buf + q, q, s->huf_tab, s->huf_bits) != 0) return -1;
			if (huf_decode_1stream(lp + s1 + s2, s3, s->lit_buf + 2u * q, q, s->huf_tab, s->huf_bits) != 0) return -1;
			if (huf_decode_1stream(lp + s1 + s2 + s3, s4, s->lit_buf + 3u * q, regen - 3u * q, s->huf_tab,
			                       s->huf_bits) != 0)
				return -1;
		}
		lits = s->lit_buf;
	}

	// --- Sequences section ---
	if (rem < 1u) return -1;
	uint32_t nseq = p[0];
	p++;
	rem--;
	uint32_t produced = 0u;
	uint32_t lpos = 0u;
	uint64_t wp = s->win_pos;
	uint32_t wmask = s->win_mask;

	if (nseq == 0u) {
		if (rem != 0u) return -1;
	} else {
		if (nseq >= 128u && nseq < 255u) {
			if (rem < 1u) return -1;
			nseq = ((nseq - 128u) << 8) + p[0];
			p++;
			rem--;
		} else if (nseq == 255u) {
			if (rem < 2u) return -1;
			nseq = (uint32_t)hw_wasm_le16(p) + 0x7F00u;
			p += 2u;
			rem -= 2u;
		}
		if (rem < 1u) return -1;
		uint8_t mode = p[0];
		p++;
		rem--;
		if ((mode & 3u) != 0u) return -1;

		uint32_t used = 0u;
		if (fse_load_mode(&s->ll_tbl, (mode >> 6) & 3u, p, rem, Z_LL_DEF, 36u, 6u, ZSTD_LL_MAX_SYM, ZSTD_LL_MAX_LOG,
		                  &used) != 0)
			return -1;
		p += used;
		rem -= used;
		if (fse_load_mode(&s->of_tbl, (mode >> 4) & 3u, p, rem, Z_OF_DEF, 29u, 5u, ZSTD_OF_MAX_SYM, ZSTD_OF_MAX_LOG,
		                  &used) != 0)
			return -1;
		p += used;
		rem -= used;
		if (fse_load_mode(&s->ml_tbl, (mode >> 2) & 3u, p, rem, Z_ML_DEF, 53u, 6u, ZSTD_ML_MAX_SYM, ZSTD_ML_MAX_LOG,
		                  &used) != 0)
			return -1;
		p += used;
		rem -= used;

		z_rbit rb;
		if (rbit_init(&rb, p, rem) != 0) return -1;
		uint32_t ll_st = s->ll_tbl.rle ? 0u : rbit_read(&rb, s->ll_tbl.alog);
		uint32_t of_st = s->of_tbl.rle ? 0u : rbit_read(&rb, s->of_tbl.alog);
		uint32_t ml_st = s->ml_tbl.rle ? 0u : rbit_read(&rb, s->ml_tbl.alog);
		if (rb.bits_left < 0) return -1;

		for (uint32_t i = 0u; i < nseq; i++) {
			uint32_t ll_sym = s->ll_tbl.rle ? s->ll_tbl.rle_sym : s->ll_tbl.tab[ll_st].sym;
			uint32_t of_sym = s->of_tbl.rle ? s->of_tbl.rle_sym : s->of_tbl.tab[of_st].sym;
			uint32_t ml_sym = s->ml_tbl.rle ? s->ml_tbl.rle_sym : s->ml_tbl.tab[ml_st].sym;
			if (ll_sym > ZSTD_LL_MAX_SYM || of_sym > ZSTD_OF_MAX_SYM || ml_sym > ZSTD_ML_MAX_SYM) return -1;

			uint32_t ll_base, ll_nb, ml_base, ml_nb;
			z_ll_info(ll_sym, &ll_base, &ll_nb);
			z_ml_info(ml_sym, &ml_base, &ml_nb);

			uint64_t off_val = (1ULL << of_sym) + (uint64_t)rbit_read(&rb, of_sym);
			uint32_t ml = ml_base + rbit_read(&rb, ml_nb);
			uint32_t ll = ll_base + rbit_read(&rb, ll_nb);
			if (rb.bits_left < 0) return -1;

			uint32_t offset;
			if (off_val > 3ULL) {
				if (off_val - 3ULL > (uint64_t)s->frame_win) return -1;
				offset = (uint32_t)(off_val - 3ULL);
				s->rep[2] = s->rep[1];
				s->rep[1] = s->rep[0];
				s->rep[0] = offset;
			} else {
				uint32_t ridx = (uint32_t)off_val - 1u;
				if (ll == 0u) ridx++;
				if (ridx == 0u) {
					offset = s->rep[0];
				} else if (ridx == 1u) {
					offset = s->rep[1];
					s->rep[1] = s->rep[0];
					s->rep[0] = offset;
				} else if (ridx == 2u) {
					offset = s->rep[2];
					s->rep[2] = s->rep[1];
					s->rep[1] = s->rep[0];
					s->rep[0] = offset;
				} else {
					offset = s->rep[0] - 1u;
					if (offset == 0u) return -1;
					s->rep[2] = s->rep[1];
					s->rep[1] = s->rep[0];
					s->rep[0] = offset;
				}
			}

			if (ll > regen - lpos) return -1;
			if (produced + ll > s->blk_max || ml > s->blk_max - produced - ll) return -1;
			for (uint32_t k = 0u; k < ll; k++) s->win[(wp++) & wmask] = lits[lpos++];
			produced += ll;

			if (offset == 0u || offset > s->frame_win || (uint64_t)offset > s->frame_out + produced) return -1;
			for (uint32_t k = 0u; k < ml; k++) {
				uint8_t b = s->win[(wp - offset) & wmask];
				s->win[(wp++) & wmask] = b;
			}
			produced += ml;

			if (i + 1u < nseq) {
				if (!s->ll_tbl.rle) {
					ll_st = (uint32_t)s->ll_tbl.tab[ll_st].base + rbit_read(&rb, s->ll_tbl.tab[ll_st].nbits);
					if (ll_st >= (1u << s->ll_tbl.alog)) return -1;
				}
				if (!s->ml_tbl.rle) {
					ml_st = (uint32_t)s->ml_tbl.tab[ml_st].base + rbit_read(&rb, s->ml_tbl.tab[ml_st].nbits);
					if (ml_st >= (1u << s->ml_tbl.alog)) return -1;
				}
				if (!s->of_tbl.rle) {
					of_st = (uint32_t)s->of_tbl.tab[of_st].base + rbit_read(&rb, s->of_tbl.tab[of_st].nbits);
					if (of_st >= (1u << s->of_tbl.alog)) return -1;
				}
				if (rb.bits_left < 0) return -1;
			}
		}
		if (rb.bits_left != 0) return -1;
	}

	uint32_t lrem = regen - lpos;
	if (lrem > s->blk_max - produced) return -1;
	for (uint32_t k = 0u; k < lrem; k++) s->win[(wp++) & wmask] = lits[lpos++];
	produced += lrem;

	s->win_pos = wp;
	*out_len = produced;
	return 0;
}

static void z_stream_init_frame(hw_zstd_stream *s) {
	s->rep[0] = 1u;
	s->rep[1] = 4u;
	s->rep[2] = 8u;
	s->huf_valid = 0;
	s->ll_tbl.valid = 0u;
	s->ml_tbl.valid = 0u;
	s->of_tbl.valid = 0u;
	s->frame_out = 0ULL;
	s->win_pos = 0ULL;
	s->drain_pos = 0ULL;
	s->drain_rem = 0u;
	xxh64_init(&s->xxh);
}

static hw_zstd_stream *z_alloc_slot(void) {
	hw_zstd_stream *s = (hw_zstd_stream *)(uintptr_t)wasm_alloc((int32_t)sizeof(*s));
	s->in_buf = (uint8_t *)(uintptr_t)wasm_alloc((int32_t)ZSTD_IN_INIT);
	s->in_cap = ZSTD_IN_INIT;
	s->win = (uint8_t *)(uintptr_t)wasm_alloc((int32_t)ZSTD_WIN_MIN);
	s->win_cap = ZSTD_WIN_MIN;
	s->win_mask = ZSTD_WIN_MIN - 1u;
	s->lit_buf = (uint8_t *)(uintptr_t)wasm_alloc((int32_t)ZSTD_BLK_MAX);
	s->ll_mem = (fse_ent *)(uintptr_t)wasm_alloc((int32_t)((1u << ZSTD_LL_MAX_LOG) * sizeof(fse_ent)));
	s->ml_mem = (fse_ent *)(uintptr_t)wasm_alloc((int32_t)((1u << ZSTD_ML_MAX_LOG) * sizeof(fse_ent)));
	s->of_mem = (fse_ent *)(uintptr_t)wasm_alloc((int32_t)((1u << ZSTD_OF_MAX_LOG) * sizeof(fse_ent)));
	s->hf_mem = (fse_ent *)(uintptr_t)wasm_alloc((int32_t)((1u << ZSTD_HF_MAX_LOG) * sizeof(fse_ent)));
	s->huf_tab = (uint16_t *)(uintptr_t)wasm_alloc((int32_t)((1u << ZSTD_HUF_MAX_BITS) * sizeof(uint16_t)));
	s->ll_tbl.tab = s->ll_mem;
	s->ml_tbl.tab = s->ml_mem;
	s->of_tbl.tab = s->of_mem;
	return s;
}

static void z_reset_stream(hw_zstd_stream *s) {
	s->used = 1;
	s->state = ZSS_MAGIC;
	s->in_pos = 0u;
	s->in_len = 0u;
	s->fhd_len = 0u;
	s->skip_rem = 0u;
	s->last_blk = 0u;
	s->blk_size = 0u;
	s->blk_rem = 0u;
	s->frame_win = 0u;
	s->blk_max = ZSTD_BLK_MAX;
	s->has_fcs = 0u;
	s->fcs = 0ULL;
	s->has_cksum = 0u;
	z_stream_init_frame(s);
}

HW_WASM_EXPORT("hw_zstd_stream_new")
uint32_t hw_zstd_stream_new(void) {
	uint32_t slot = 0u;
	for (uint32_t i = 0u; i < ZSTD_STREAM_MAX; i++) {
		if (!g_zstd_streams[i] || !g_zstd_streams[i]->used) {
			slot = i + 1u;
			break;
		}
	}
	if (!slot) return 0u;
	if (!g_zstd_streams[slot - 1u]) g_zstd_streams[slot - 1u] = z_alloc_slot();
	z_reset_stream(g_zstd_streams[slot - 1u]);
	return slot;
}

HW_WASM_EXPORT("hw_zstd_stream_feed")
int32_t hw_zstd_stream_feed(uint32_t id, uint32_t in_ptr, uint32_t in_len) {
	if (id == 0u || id > ZSTD_STREAM_MAX) return HW_ZSTD_STREAM_ERR;
	hw_zstd_stream *s = g_zstd_streams[id - 1u];
	if (!s || !s->used || s->state == ZSS_ERR) return HW_ZSTD_STREAM_ERR;
	if (!hw_wasm_in_bounds(in_ptr, in_len)) return HW_ZSTD_STREAM_ERR;
	if (z_inbuf_feed(s, (const uint8_t *)(uintptr_t)in_ptr, in_len) != 0) {
		s->state = ZSS_ERR;
		return HW_ZSTD_STREAM_ERR;
	}
	return (int32_t)in_len;
}

static int z_parse_frame_header(hw_zstd_stream *s, const uint8_t *p, uint32_t rem) {
	if (rem < 1u) return 0;
	uint8_t fhd = p[0];
	if (fhd & 0x18u) return -1; // unused or reserved bits must be 0
	uint32_t fcs_flag = (fhd >> 6) & 3u;
	uint32_t single_seg = (fhd >> 5) & 1u;
	uint32_t cksum = (fhd >> 2) & 1u;
	uint32_t did_flag = fhd & 3u;
	uint32_t did_sz = (did_flag == 3u) ? 4u : did_flag;
	uint32_t fcs_sz = (fcs_flag == 0u) ? single_seg : (1u << fcs_flag);
	uint32_t need = 1u + (single_seg ? 0u : 1u) + did_sz + fcs_sz;
	if (rem < need) return 0;

	uint32_t off = 1u;
	uint64_t win_sz = 0ULL;
	if (!single_seg) {
		uint8_t wd = p[off++];
		uint32_t wlog = 10u + (wd >> 3);
		uint32_t mant = wd & 7u;
		if (wlog > 24u) return -1;
		uint64_t base = 1ULL << wlog;
		win_sz = base + (base >> 3) * (uint64_t)mant;
		if (win_sz > (uint64_t)HW_ZSTD_MAX_WIN) return -1;
	}
	uint32_t dict_id = 0u;
	for (uint32_t i = 0u; i < did_sz; i++) dict_id |= (uint32_t)p[off + i] << (i * 8u);
	off += did_sz;
	if (dict_id != 0u) return -1; // no external dictionaries

	uint64_t fcs = 0ULL;
	if (fcs_sz > 0u) {
		for (uint32_t i = 0u; i < fcs_sz; i++) fcs |= (uint64_t)p[off + i] << (i * 8u);
		if (fcs_flag == 1u) fcs += 256ULL;
	}
	if (single_seg) {
		win_sz = (fcs > (uint64_t)HW_ZSTD_MAX_WIN) ? (uint64_t)HW_ZSTD_MAX_WIN : fcs;
	}
	if (z_ensure_win(s, (uint32_t)win_sz) != 0) return -1;

	z_stream_init_frame(s);
	s->frame_win = (uint32_t)win_sz;
	s->blk_max = (s->frame_win < ZSTD_BLK_MAX) ? s->frame_win : ZSTD_BLK_MAX;
	s->has_fcs = (fcs_sz > 0u);
	s->fcs = fcs;
	s->has_cksum = cksum;
	return (int)need;
}

static void z_after_block(hw_zstd_stream *s) {
	if (s->last_blk) {
		if (s->has_fcs && s->frame_out != s->fcs) {
			s->state = ZSS_ERR;
			return;
		}
		s->state = s->has_cksum ? ZSS_CKSUM : ZSS_MAGIC;
	} else {
		s->state = ZSS_BHDR;
	}
}

HW_WASM_EXPORT("hw_zstd_stream_pull")
int32_t hw_zstd_stream_pull(uint32_t id, uint32_t dst_ptr, uint32_t dst_cap) {
	if (id == 0u || id > ZSTD_STREAM_MAX) return HW_ZSTD_STREAM_ERR;
	hw_zstd_stream *s = g_zstd_streams[id - 1u];
	if (!s || !s->used || s->state == ZSS_ERR) return HW_ZSTD_STREAM_ERR;
	if (dst_cap > 0u && !hw_wasm_ensure_range(dst_ptr, dst_cap)) return HW_ZSTD_STREAM_ERR;

	uint8_t *dst = (uint8_t *)(uintptr_t)dst_ptr;
	uint32_t out = 0u;

	for (;;) {
		const uint8_t *in = s->in_buf + s->in_pos;
		uint32_t rem = s->in_len - s->in_pos;

		if (s->state == ZSS_MAGIC) {
			if (!z_magic_prefix_ok(in, rem)) {
				s->state = ZSS_ERR;
				return HW_ZSTD_STREAM_ERR;
			}
			if (rem < 4u) break;
			uint32_t m = hw_wasm_le32(in);
			s->in_pos += 4u;
			if (m == ZSTD_MAGIC) {
				s->state = ZSS_FHDR;
			} else if ((m & ZSTD_SKIP_MASK) == ZSTD_SKIP_MAGIC) {
				s->state = ZSS_SKIP_SZ;
			} else {
				s->state = ZSS_ERR;
				return HW_ZSTD_STREAM_ERR;
			}
		} else if (s->state == ZSS_SKIP_SZ) {
			if (rem < 4u) break;
			s->skip_rem = hw_wasm_le32(in);
			s->in_pos += 4u;
			s->state = s->skip_rem ? ZSS_SKIP_DATA : ZSS_MAGIC;
		} else if (s->state == ZSS_SKIP_DATA) {
			if (rem == 0u) break;
			uint32_t take = rem < s->skip_rem ? rem : s->skip_rem;
			s->in_pos += take;
			s->skip_rem -= take;
			if (s->skip_rem == 0u) s->state = ZSS_MAGIC;
		} else if (s->state == ZSS_FHDR) {
			int rc = z_parse_frame_header(s, in, rem);
			if (rc < 0) {
				s->state = ZSS_ERR;
				return HW_ZSTD_STREAM_ERR;
			}
			if (rc == 0) break;
			s->in_pos += (uint32_t)rc;
			s->state = ZSS_BHDR;
		} else if (s->state == ZSS_BHDR) {
			if (rem < 3u) break;
			uint32_t bh = z_le24(in);
			s->in_pos += 3u;
			s->last_blk = bh & 1u;
			uint32_t btype = (bh >> 1) & 3u;
			s->blk_size = bh >> 3;
			s->blk_rem = s->blk_size;
			if (btype == 3u || s->blk_size > s->blk_max) {
				s->state = ZSS_ERR;
				return HW_ZSTD_STREAM_ERR;
			}
			if (btype == 0u) {
				s->state = s->blk_size ? ZSS_BLK_RAW : (s->last_blk ? (s->has_cksum ? ZSS_CKSUM : ZSS_MAGIC) : ZSS_BHDR);
				if (btype == 0u && s->blk_size == 0u && s->last_blk && s->has_fcs && s->frame_out != s->fcs) {
					s->state = ZSS_ERR;
					return HW_ZSTD_STREAM_ERR;
				}
			} else if (btype == 1u) {
				s->state = ZSS_BLK_RLE;
			} else {
				s->state = ZSS_BLK_COMP;
			}
		} else if (s->state == ZSS_BLK_RAW) {
			if (rem == 0u || out >= dst_cap) break;
			uint32_t take = s->blk_rem;
			if (take > rem) take = rem;
			if (take > dst_cap - out) take = dst_cap - out;
			for (uint32_t i = 0u; i < take; i++) {
				uint8_t b = in[i];
				s->win[(s->win_pos++) & s->win_mask] = b;
				dst[out++] = b;
			}
			if (s->has_cksum) xxh64_update(&s->xxh, in, take);
			s->frame_out += take;
			s->in_pos += take;
			s->blk_rem -= take;
			if (s->has_fcs && s->frame_out > s->fcs) {
				s->state = ZSS_ERR;
				return HW_ZSTD_STREAM_ERR;
			}
			if (s->blk_rem == 0u) z_after_block(s);
		} else if (s->state == ZSS_BLK_RLE) {
			if (rem < 1u) break;
			uint8_t val = in[0];
			s->in_pos++;
			if (s->blk_size == 0u) {
				z_after_block(s);
				continue;
			}
			for (uint32_t i = 0u; i < s->blk_size; i++) s->win[(s->win_pos + i) & s->win_mask] = val;
			s->drain_pos = s->win_pos;
			s->win_pos += s->blk_size;
			s->drain_rem = s->blk_size;
			s->frame_out += s->blk_size;
			if (s->has_fcs && s->frame_out > s->fcs) {
				s->state = ZSS_ERR;
				return HW_ZSTD_STREAM_ERR;
			}
			s->state = ZSS_DRAIN;
		} else if (s->state == ZSS_BLK_COMP) {
			if (rem < s->blk_size) break;
			uint32_t produced = 0u;
			s->drain_pos = s->win_pos;
			if (z_decode_comp_block(s, in, s->blk_size, &produced) != 0) {
				s->state = ZSS_ERR;
				return HW_ZSTD_STREAM_ERR;
			}
			s->in_pos += s->blk_size;
			s->drain_rem = produced;
			s->frame_out += produced;
			if (s->has_fcs && s->frame_out > s->fcs) {
				s->state = ZSS_ERR;
				return HW_ZSTD_STREAM_ERR;
			}
			s->state = produced ? ZSS_DRAIN : (s->last_blk ? (s->has_cksum ? ZSS_CKSUM : ZSS_MAGIC) : ZSS_BHDR);
			if (produced == 0u && s->last_blk && s->has_fcs && s->frame_out != s->fcs) {
				s->state = ZSS_ERR;
				return HW_ZSTD_STREAM_ERR;
			}
		} else if (s->state == ZSS_DRAIN) {
			if (out >= dst_cap) break;
			uint32_t take = s->drain_rem;
			if (take > dst_cap - out) take = dst_cap - out;
			for (uint32_t i = 0u; i < take; i++) {
				dst[out + i] = s->win[(s->drain_pos + i) & s->win_mask];
			}
			if (s->has_cksum) xxh64_update(&s->xxh, dst + out, take);
			out += take;
			s->drain_pos += take;
			s->drain_rem -= take;
			if (s->drain_rem == 0u) z_after_block(s);
		} else if (s->state == ZSS_CKSUM) {
			if (rem < 4u) break;
			uint32_t want = hw_wasm_le32(in);
			s->in_pos += 4u;
			if (xxh64_digest32(&s->xxh) != want) {
				s->state = ZSS_ERR;
				return HW_ZSTD_STREAM_ERR;
			}
			s->state = ZSS_MAGIC;
		} else {
			return HW_ZSTD_STREAM_ERR;
		}
		if (s->state == ZSS_ERR) return HW_ZSTD_STREAM_ERR;
	}
	return (int32_t)out;
}

HW_WASM_EXPORT("hw_zstd_stream_free")
void hw_zstd_stream_free(uint32_t id) {
	if (id == 0u || id > ZSTD_STREAM_MAX) return;
	if (g_zstd_streams[id - 1u]) g_zstd_streams[id - 1u]->used = 0;
}

// ===========================================================================
// 5. One-shot capped helper (<= 65536 B, zero trailing bytes)
// ===========================================================================

int hw_zstd_decompress(const uint8_t *src, uint32_t src_len, uint8_t *dst, uint32_t dst_cap, uint32_t *out_len) {
	if (!src || !out_len || src_len == 0u) return HW_ZSTD_ERR_LEN;
	if (dst_cap > HW_ZSTD_MAX_OUT || (dst_cap > 0u && !dst)) return HW_ZSTD_ERR_CAP;
	uint32_t id = hw_zstd_stream_new();
	if (!id) return HW_ZSTD_ERR;
	hw_zstd_stream *s = g_zstd_streams[id - 1u];
	int rc = HW_ZSTD_ERR;
	if (hw_zstd_stream_feed(id, (uint32_t)(uintptr_t)src, src_len) < 0) goto done;
	uint32_t total = 0u;
	for (;;) {
		int32_t n = hw_zstd_stream_pull(id, (uint32_t)(uintptr_t)(dst + total), dst_cap - total);
		if (n < 0) goto done;
		if (n == 0) break;
		total += (uint32_t)n;
		if (total == dst_cap && (s->state == ZSS_DRAIN || s->state == ZSS_BLK_RAW)) {
			rc = HW_ZSTD_ERR_CAP;
			goto done;
		}
	}
	// Require clean frame boundary with zero trailing bytes consumed or left behind.
	if (s->state != ZSS_MAGIC || s->in_pos != s->in_len) goto done;
	*out_len = total;
	rc = HW_ZSTD_OK;
done:
	hw_zstd_stream_free(id);
	return rc;
}

HW_WASM_EXPORT("hw_inflate_zstd")
int32_t hw_inflate_zstd(uint32_t src_ptr, uint32_t src_len, uint32_t dst_ptr, uint32_t dst_cap) {
	if (!hw_wasm_in_bounds(src_ptr, src_len) || dst_cap > HW_ZSTD_MAX_OUT || !hw_wasm_ensure_range(dst_ptr, dst_cap)) {
		return HW_ZSTD_ERR_CAP;
	}
	uint32_t out = 0u;
	int rc = hw_zstd_decompress((const uint8_t *)(uintptr_t)src_ptr, src_len, (uint8_t *)(uintptr_t)dst_ptr, dst_cap,
	                            &out);
	return rc == HW_ZSTD_OK ? (int32_t)out : rc;
}
