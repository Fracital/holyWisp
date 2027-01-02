/*
 * holywisp/npm_core.h - CRC-32, RFC 1951 inflate/deflate, RFC 1952 gzip member writer/reader
 * with zip-bomb caps, and eStargz-style concatenated tar.gz footer index.
 */
#include "holywisp/npm_core.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GZ_DEFAULT_MAX_OUT     (64U * 1024U * 1024U)
#define GZ_DEFAULT_MAX_RATIO   1024U
#define HW_ESTARGZ_MAX_ENTRIES 50000U

#define HUFF_MAXBITS 15
#define HUFF_MAXLCOD 288
#define HUFF_MAXDCOD 30

static const uint8_t ESTARGZ_MAGIC[8] = {'H', 'W', 'S', 'G', 'Z', '1', 0, 0};

/* ---- Byte helpers ---- */

static uint16_t load_le16(const uint8_t *p) {
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t load_le32(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t load_le64(const uint8_t *p) {
	return (uint64_t)load_le32(p) | ((uint64_t)load_le32(p + 4) << 32);
}

static void store_le16(uint8_t *p, uint16_t v) {
	p[0] = (uint8_t)(v & 0xff);
	p[1] = (uint8_t)((v >> 8) & 0xff);
}

static void store_le32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v & 0xff);
	p[1] = (uint8_t)((v >> 8) & 0xff);
	p[2] = (uint8_t)((v >> 16) & 0xff);
	p[3] = (uint8_t)((v >> 24) & 0xff);
}

static void store_le64(uint8_t *p, uint64_t v) {
	store_le32(p, (uint32_t)(v & 0xffffffffULL));
	store_le32(p + 4, (uint32_t)(v >> 32));
}

/* ---- Dynamic byte buffer ---- */

typedef struct {
	uint8_t *data;
	size_t len;
	size_t cap;
} dy_buf;

static int dy_reserve(dy_buf *b, size_t add) {
	if (add > SIZE_MAX - b->len) return -1;
	size_t need = b->len + add;
	if (need <= b->cap) return 0;
	size_t ncap = b->cap ? b->cap : 256;
	while (ncap < need) {
		if (ncap > SIZE_MAX / 2) {
			ncap = need;
			break;
		}
		ncap *= 2;
	}
	uint8_t *p = (uint8_t *)realloc(b->data, ncap);
	if (!p) return -1;
	b->data = p;
	b->cap = ncap;
	return 0;
}

static int dy_append(dy_buf *b, const uint8_t *src, size_t n) {
	if (n == 0) return 0;
	if (dy_reserve(b, n) != 0) return -1;
	memcpy(b->data + b->len, src, n);
	b->len += n;
	return 0;
}

static int dy_push(dy_buf *b, uint8_t byte) {
	if (dy_reserve(b, 1) != 0) return -1;
	b->data[b->len++] = byte;
	return 0;
}

static void dy_free(dy_buf *b) {
	free(b->data);
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

/* ---- CRC-32 (IEEE 802.3, reflected polynomial 0xEDB88320, slicing-by-4) ---- */

static uint32_t g_crc32_tab[4][256];
static _Atomic int g_crc32_state = 0; // 0=uninit, 1=initing, 2=ready

static void crc32_ensure_tables(void) {
	if (atomic_load_explicit(&g_crc32_state, memory_order_acquire) == 2) return;
	int expected = 0;
	if (atomic_compare_exchange_strong_explicit(&g_crc32_state, &expected, 1, memory_order_acq_rel,
	                                            memory_order_acquire)) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int b = 0; b < 8; b++) {
				uint32_t mask = (uint32_t)(-(int32_t)(c & 1U));
				c = (c >> 1) ^ (0xedb88320U & mask);
			}
			g_crc32_tab[0][i] = c;
		}
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c0 = g_crc32_tab[0][i];
			uint32_t c1 = (c0 >> 8) ^ g_crc32_tab[0][c0 & 0xffU];
			uint32_t c2 = (c1 >> 8) ^ g_crc32_tab[0][c1 & 0xffU];
			uint32_t c3 = (c2 >> 8) ^ g_crc32_tab[0][c2 & 0xffU];
			g_crc32_tab[1][i] = c1;
			g_crc32_tab[2][i] = c2;
			g_crc32_tab[3][i] = c3;
		}
		atomic_store_explicit(&g_crc32_state, 2, memory_order_release);
	} else {
		while (atomic_load_explicit(&g_crc32_state, memory_order_acquire) != 2) {
		}
	}
}

uint32_t hw_crc32_update(uint32_t crc, const void *data, size_t len) {
	if (len == 0) return crc;
	crc32_ensure_tables();
	const uint8_t *p = (const uint8_t *)data;
	crc = ~crc;
	while (len >= 4) {
		crc ^= load_le32(p);
		crc = g_crc32_tab[3][crc & 0xffU] ^ g_crc32_tab[2][(crc >> 8) & 0xffU] ^
		      g_crc32_tab[1][(crc >> 16) & 0xffU] ^ g_crc32_tab[0][(crc >> 24) & 0xffU];
		p += 4;
		len -= 4;
	}
	while (len-- > 0) {
		crc = (crc >> 8) ^ g_crc32_tab[0][(crc ^ *p++) & 0xffU];
	}
	return ~crc;
}

uint32_t hw_crc32(const void *data, size_t len) {
	if (len > 0 && !data) return 0;
	return hw_crc32_update(0, data, len);
}

/* ---- RFC 1951 Inflate ---- */

typedef struct {
	const uint8_t *in;
	size_t in_len;
	size_t pos;
	uint64_t bitbuf;
	int bitcnt;

	dy_buf out;
	size_t member_start_out;
	size_t max_out;
	size_t max_ratio;
} inf_state;

typedef struct {
	int count[HUFF_MAXBITS + 1];
	int symbol[HUFF_MAXLCOD];
} huff_table;

static int inf_bits(inf_state *s, int need, uint32_t *val) {
	while (s->bitcnt < need) {
		if (s->pos >= s->in_len) return -1;
		s->bitbuf |= (uint64_t)s->in[s->pos++] << s->bitcnt;
		s->bitcnt += 8;
	}
	*val = (uint32_t)(s->bitbuf & ((1ULL << need) - 1ULL));
	s->bitbuf >>= need;
	s->bitcnt -= need;
	return 0;
}

static void inf_align_byte(inf_state *s) {
	int drop = s->bitcnt & 7;
	s->bitbuf >>= drop;
	s->bitcnt -= drop;
}

static int huff_build(huff_table *t, const int *lengths, int n) {
	int offs[HUFF_MAXBITS + 1];
	for (int i = 0; i <= HUFF_MAXBITS; i++) {
		t->count[i] = 0;
	}
	for (int i = 0; i < n; i++) {
		if (lengths[i] < 0 || lengths[i] > HUFF_MAXBITS) return -1;
		t->count[lengths[i]]++;
	}
	if (t->count[0] == n) return 0;

	int left = 1;
	for (int len = 1; len <= HUFF_MAXBITS; len++) {
		left <<= 1;
		left -= t->count[len];
		if (left < 0) return -1; // oversubscribed
	}

	offs[1] = 0;
	for (int len = 1; len < HUFF_MAXBITS; len++) {
		offs[len + 1] = offs[len] + t->count[len];
	}
	for (int sym = 0; sym < n; sym++) {
		if (lengths[sym] != 0) {
			t->symbol[offs[lengths[sym]]++] = sym;
		}
	}
	return left == 0 ? 0 : 1; // 1 = incomplete tree (allowed for single-symbol distance trees)
}

static int inf_decode_sym(inf_state *s, const huff_table *t, int *out_sym) {
	int code = 0;
	int first = 0;
	int index = 0;
	for (int len = 1; len <= HUFF_MAXBITS; len++) {
		uint32_t bit = 0;
		if (inf_bits(s, 1, &bit) != 0) return -1;
		code |= (int)bit;
		int cnt = t->count[len];
		if (code - cnt < first) {
			*out_sym = t->symbol[index + (code - first)];
			return 0;
		}
		index += cnt;
		first += cnt;
		first <<= 1;
		code <<= 1;
	}
	return -1;
}

static int inf_check_cap(inf_state *s, size_t add) {
	if (add > SIZE_MAX - s->out.len) return -1;
	size_t next = s->out.len + add;
	if (next > s->max_out) return -1;
	// Enforce zip-bomb ratio once output exceeds 4 KiB to avoid false positives on tiny headers.
	if (next > 4096 && s->max_ratio > 0) {
		size_t denom = s->in_len ? s->in_len : 1;
		if (next / denom > s->max_ratio) return -1;
	}
	return 0;
}

static int inf_stored(inf_state *s) {
	inf_align_byte(s);
	uint32_t len = 0;
	uint32_t nlen = 0;
	if (inf_bits(s, 16, &len) != 0 || inf_bits(s, 16, &nlen) != 0) return -1;
	if ((len & 0xffffU) != ((~nlen) & 0xffffU)) return -1;
	if (inf_check_cap(s, len) != 0) return -1;
	if (len > s->in_len - s->pos) return -1;
	if (dy_append(&s->out, s->in + s->pos, len) != 0) return -1;
	s->pos += len;
	return 0;
}

static int inf_codes(inf_state *s, const huff_table *lencode, const huff_table *distcode) {
	static const uint16_t LENS[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
	                                  31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
	static const uint8_t LEXT[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
	                                 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
	static const uint16_t DISTS[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
	                                   33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
	                                   1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
	static const uint8_t DEXT[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
	                                 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

	for (;;) {
		int sym = 0;
		if (inf_decode_sym(s, lencode, &sym) != 0) return -1;
		if (sym < 0) return -1;
		if (sym < 256) {
			if (inf_check_cap(s, 1) != 0) return -1;
			if (dy_push(&s->out, (uint8_t)sym) != 0) return -1;
		} else if (sym == 256) {
			return 0;
		} else {
			sym -= 257;
			if (sym >= 29) return -1;
			uint32_t extra = 0;
			if (LEXT[sym] > 0 && inf_bits(s, LEXT[sym], &extra) != 0) return -1;
			size_t len = (size_t)LENS[sym] + extra;

			int dsym = 0;
			if (inf_decode_sym(s, distcode, &dsym) != 0) return -1;
			if (dsym < 0 || dsym >= 30) return -1;
			uint32_t dextra = 0;
			if (DEXT[dsym] > 0 && inf_bits(s, DEXT[dsym], &dextra) != 0) return -1;
			size_t dist = (size_t)DISTS[dsym] + dextra;

			size_t member_out = s->out.len - s->member_start_out;
			if (dist == 0 || dist > member_out) return -1;
			if (inf_check_cap(s, len) != 0) return -1;
			if (dy_reserve(&s->out, len) != 0) return -1;
			uint8_t *dst = s->out.data + s->out.len;
			if (dist == 1) {
				memset(dst, dst[-1], len);
			} else if (dist >= len) {
				memcpy(dst, dst - dist, len);
			} else {
				// Overlapping match: seed `dist` bytes then double non-overlapping chunks.
				size_t copied = dist;
				memcpy(dst, dst - dist, dist);
				while (copied < len) {
					size_t chunk = (len - copied < copied) ? (len - copied) : copied;
					memcpy(dst + copied, dst, chunk);
					copied += chunk;
				}
			}
			s->out.len += len;
		}
	}
}

static int inf_fixed(inf_state *s) {
	int lengths[288];
	int i = 0;
	for (; i < 144; i++) lengths[i] = 8;
	for (; i < 256; i++) lengths[i] = 9;
	for (; i < 280; i++) lengths[i] = 7;
	for (; i < 288; i++) lengths[i] = 8;
	huff_table lencode;
	if (huff_build(&lencode, lengths, 288) < 0) return -1;

	for (i = 0; i < 30; i++) lengths[i] = 5;
	huff_table distcode;
	if (huff_build(&distcode, lengths, 30) < 0) return -1;

	return inf_codes(s, &lencode, &distcode);
}

static int inf_dynamic(inf_state *s) {
	static const int ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
	uint32_t hlit_r = 0, hdist_r = 0, hclen_r = 0;
	if (inf_bits(s, 5, &hlit_r) != 0 || inf_bits(s, 5, &hdist_r) != 0 || inf_bits(s, 4, &hclen_r) != 0) {
		return -1;
	}
	int nlen = (int)hlit_r + 257;
	int ndist = (int)hdist_r + 1;
	int ncode = (int)hclen_r + 4;
	if (nlen > HUFF_MAXLCOD || ndist > HUFF_MAXDCOD) return -1;

	int clens[19] = {0};
	for (int i = 0; i < ncode; i++) {
		uint32_t v = 0;
		if (inf_bits(s, 3, &v) != 0) return -1;
		clens[ORDER[i]] = (int)v;
	}
	huff_table code_tab;
	if (huff_build(&code_tab, clens, 19) < 0) return -1;

	int lengths[HUFF_MAXLCOD + HUFF_MAXDCOD];
	int idx = 0;
	while (idx < nlen + ndist) {
		int sym = 0;
		if (inf_decode_sym(s, &code_tab, &sym) != 0) return -1;
		if (sym < 16) {
			lengths[idx++] = sym;
		} else {
			int val = 0;
			uint32_t rep = 0;
			if (sym == 16) {
				if (idx == 0) return -1;
				val = lengths[idx - 1];
				if (inf_bits(s, 2, &rep) != 0) return -1;
				rep += 3;
			} else if (sym == 17) {
				if (inf_bits(s, 3, &rep) != 0) return -1;
				rep += 3;
			} else if (sym == 18) {
				if (inf_bits(s, 7, &rep) != 0) return -1;
				rep += 11;
			} else {
				return -1;
			}
			if (idx + (int)rep > nlen + ndist) return -1;
			for (uint32_t r = 0; r < rep; r++) {
				lengths[idx++] = val;
			}
		}
	}

	if (lengths[256] == 0) return -1;
	huff_table lencode;
	huff_table distcode;
	if (huff_build(&lencode, lengths, nlen) < 0) return -1;
	if (huff_build(&distcode, lengths + nlen, ndist) < 0) return -1;
	return inf_codes(s, &lencode, &distcode);
}

static int inf_gzip_member(inf_state *s) {
	size_t hdr_start = s->pos;
	if (s->in_len - s->pos < 10) return -1;
	if (s->in[s->pos] != 0x1f || s->in[s->pos + 1] != 0x8b || s->in[s->pos + 2] != 8) return -1;
	uint8_t flg = s->in[s->pos + 3];
	if (flg & 0xe0U) return -1; // reserved flags
	s->pos += 10;

	if (flg & 0x04U) { // FEXTRA
		if (s->in_len - s->pos < 2) return -1;
		uint16_t xlen = load_le16(s->in + s->pos);
		s->pos += 2;
		if (xlen > s->in_len - s->pos) return -1;
		s->pos += xlen;
	}
	if (flg & 0x08U) { // FNAME
		while (s->pos < s->in_len && s->in[s->pos] != 0) s->pos++;
		if (s->pos >= s->in_len) return -1;
		s->pos++;
	}
	if (flg & 0x10U) { // FCOMMENT
		while (s->pos < s->in_len && s->in[s->pos] != 0) s->pos++;
		if (s->pos >= s->in_len) return -1;
		s->pos++;
	}
	if (flg & 0x02U) { // FHCRC
		if (s->in_len - s->pos < 2) return -1;
		uint16_t expected_hcrc = load_le16(s->in + s->pos);
		uint16_t actual_hcrc = (uint16_t)(hw_crc32(s->in + hdr_start, s->pos - hdr_start) & 0xffffU);
		if (expected_hcrc != actual_hcrc) return -1;
		s->pos += 2;
	}

	s->bitbuf = 0;
	s->bitcnt = 0;
	s->member_start_out = s->out.len;

	uint32_t bfinal = 0;
	do {
		uint32_t btype = 0;
		if (inf_bits(s, 1, &bfinal) != 0 || inf_bits(s, 2, &btype) != 0) return -1;
		int rc = -1;
		if (btype == 0) {
			rc = inf_stored(s);
		} else if (btype == 1) {
			rc = inf_fixed(s);
		} else if (btype == 2) {
			rc = inf_dynamic(s);
		}
		if (rc != 0) return -1;
	} while (!bfinal);

	inf_align_byte(s);
	// Consume any full unread bytes still buffered in bitbuf.
	while (s->bitcnt >= 8) {
		s->pos--;
		s->bitcnt -= 8;
	}
	s->bitbuf = 0;
	s->bitcnt = 0;

	if (s->in_len - s->pos < 8) return -1;
	uint32_t expect_crc = load_le32(s->in + s->pos);
	uint32_t expect_isize = load_le32(s->in + s->pos + 4);
	s->pos += 8;

	size_t mlen = s->out.len - s->member_start_out;
	uint32_t actual_crc = hw_crc32(s->out.data + s->member_start_out, mlen);
	uint32_t actual_isize = (uint32_t)(mlen & 0xffffffffU);
	if (actual_crc != expect_crc || actual_isize != expect_isize) return -1;
	return 0;
}

int hw_gz_inflate(const uint8_t *in, size_t in_len, const hw_gz_limits *limits, uint8_t **out, size_t *out_len) {
	if (!in || in_len == 0 || !out || !out_len) return -1;
	inf_state s;
	memset(&s, 0, sizeof(s));
	s.in = in;
	s.in_len = in_len;
	s.max_out = (limits && limits->max_output_bytes > 0) ? limits->max_output_bytes : GZ_DEFAULT_MAX_OUT;
	s.max_ratio = (limits && limits->max_ratio > 0) ? limits->max_ratio : GZ_DEFAULT_MAX_RATIO;

	while (s.pos < s.in_len) {
		if (inf_gzip_member(&s) != 0) {
			dy_free(&s.out);
			return -1;
		}
	}

	if (!s.out.data) {
		s.out.data = (uint8_t *)malloc(1);
		if (!s.out.data) return -1;
		s.out.data[0] = 0;
	}
	*out = s.out.data;
	*out_len = s.out.len;
	return 0;
}

/* ---- RFC 1952 Gzip member writer (stored or fixed-Huffman deflate) ---- */

typedef struct {
	dy_buf out;
	uint64_t bitbuf;
	int bitcnt;
} bit_writer;

static int bw_put(bit_writer *bw, uint32_t code, int nbits) {
	bw->bitbuf |= ((uint64_t)code << bw->bitcnt);
	bw->bitcnt += nbits;
	while (bw->bitcnt >= 8) {
		if (dy_push(&bw->out, (uint8_t)(bw->bitbuf & 0xffU)) != 0) return -1;
		bw->bitbuf >>= 8;
		bw->bitcnt -= 8;
	}
	return 0;
}

static int bw_flush(bit_writer *bw) {
	if (bw->bitcnt > 0) {
		if (dy_push(&bw->out, (uint8_t)(bw->bitbuf & 0xffU)) != 0) return -1;
		bw->bitbuf = 0;
		bw->bitcnt = 0;
	}
	return 0;
}

static uint32_t rev_bits(uint32_t code, int nbits) {
	uint32_t r = 0;
	for (int i = 0; i < nbits; i++) {
		r = (r << 1) | (code & 1U);
		code >>= 1;
	}
	return r;
}

static int bw_put_fixed_lit(bit_writer *bw, int sym) {
	uint32_t code = 0;
	int bits = 0;
	if (sym < 144) {
		code = (uint32_t)(0x30 + sym);
		bits = 8;
	} else if (sym < 256) {
		code = (uint32_t)(0x190 + (sym - 144));
		bits = 9;
	} else if (sym < 280) {
		code = (uint32_t)(sym - 256);
		bits = 7;
	} else {
		code = (uint32_t)(0xc0 + (sym - 280));
		bits = 8;
	}
	return bw_put(bw, rev_bits(code, bits), bits);
}

static int bw_put_match(bit_writer *bw, size_t len, size_t dist) {
	static const uint16_t LENS[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
	                                  31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
	static const uint8_t LEXT[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
	                                 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
	static const uint16_t DISTS[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
	                                   33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
	                                   1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
	static const uint8_t DEXT[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
	                                 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

	int li = 0;
	for (int i = 28; i >= 0; i--) {
		if (len >= LENS[i]) {
			li = i;
			break;
		}
	}
	if (bw_put_fixed_lit(bw, 257 + li) != 0) return -1;
	if (LEXT[li] > 0 && bw_put(bw, (uint32_t)(len - LENS[li]), LEXT[li]) != 0) return -1;

	int di = 0;
	for (int i = 29; i >= 0; i--) {
		if (dist >= DISTS[i]) {
			di = i;
			break;
		}
	}
	static const uint8_t REV5[32] = {0,  16, 8,  24, 4,  20, 12, 28, 2,  18, 10, 26, 6,  22, 14, 30,
	                                 1,  17, 9,  25, 5,  21, 13, 29, 3,  19, 11, 27, 7,  23, 15, 31};
	if (bw_put(bw, REV5[di], 5) != 0) return -1;
	if (DEXT[di] > 0 && bw_put(bw, (uint32_t)(dist - DISTS[di]), DEXT[di]) != 0) return -1;
	return 0;
}

static int write_gz_header(dy_buf *b) {
	static const uint8_t HDR[10] = {0x1f, 0x8b, 0x08, 0x00, 0, 0, 0, 0, 0x00, 0x03};
	return dy_append(b, HDR, sizeof(HDR));
}

static int write_gz_trailer(dy_buf *b, const uint8_t *in, size_t in_len) {
	uint8_t tr[8];
	store_le32(tr, hw_crc32(in, in_len));
	store_le32(tr + 4, (uint32_t)(in_len & 0xffffffffU));
	return dy_append(b, tr, sizeof(tr));
}

static int write_stored_blocks(dy_buf *b, const uint8_t *in, size_t in_len) {
	size_t off = 0;
	do {
		size_t chunk = in_len - off;
		if (chunk > 65535U) chunk = 65535U;
		int final = (off + chunk == in_len) ? 1 : 0;
		uint8_t hdr[5];
		hdr[0] = (uint8_t) final; // BTYPE=00
		store_le16(hdr + 1, (uint16_t)chunk);
		store_le16(hdr + 3, (uint16_t)(~chunk & 0xffffU));
		if (dy_append(b, hdr, sizeof(hdr)) != 0) return -1;
		if (chunk > 0 && dy_append(b, in + off, chunk) != 0) return -1;
		off += chunk;
	} while (off < in_len);
	return 0;
}

int hw_gz_write_member(const uint8_t *in, size_t in_len, int use_fixed_huffman, uint8_t **out, size_t *out_len) {
	if (!out || !out_len) return -1;
	if (in_len > 0 && !in) return -1;

	bit_writer bw;
	memset(&bw, 0, sizeof(bw));

	if (write_gz_header(&bw.out) != 0) goto fail;

	if (!use_fixed_huffman) {
		if (write_stored_blocks(&bw.out, in, in_len) != 0) goto fail;
	} else {
		// BFINAL=1, BTYPE=01 (fixed Huffman).
		if (bw_put(&bw, 1 | (1 << 1), 3) != 0) goto fail;

		// Simple 3-byte hash table for LZ77 matches within 32 KiB window.
		int32_t *head = (int32_t *)malloc(4096 * sizeof(int32_t));
		if (!head) goto fail;
		for (int i = 0; i < 4096; i++) head[i] = -1;

		size_t pos = 0;
		while (pos < in_len) {
			size_t best_len = 0;
			size_t best_dist = 0;
			if (pos + 3 <= in_len) {
				uint32_t h = (((uint32_t)in[pos] << 16) | ((uint32_t)in[pos + 1] << 8) | in[pos + 2]) * 2654435761U;
				size_t slot = (h >> 20) & 4095U;
				int32_t cand = head[slot];
				head[slot] = (int32_t)pos;
				if (cand >= 0 && pos - (size_t)cand <= 32768U) {
					size_t d = pos - (size_t)cand;
					size_t max_l = in_len - pos;
					if (max_l > 258) max_l = 258;
					size_t l = 0;
					while (l < max_l && in[(size_t)cand + l] == in[pos + l]) l++;
					if (l >= 3) {
						best_len = l;
						best_dist = d;
					}
				}
			}

			if (best_len >= 3) {
				if (bw_put_match(&bw, best_len, best_dist) != 0) {
					free(head);
					goto fail;
				}
				pos += best_len;
			} else {
				if (bw_put_fixed_lit(&bw, in[pos]) != 0) {
					free(head);
					goto fail;
				}
				pos++;
			}
		}
		free(head);
		if (bw_put_fixed_lit(&bw, 256) != 0) goto fail;
		if (bw_flush(&bw) != 0) goto fail;
	}

	if (write_gz_trailer(&bw.out, in, in_len) != 0) goto fail;

	*out = bw.out.data;
	*out_len = bw.out.len;
	return 0;

fail:
	dy_free(&bw.out);
	return -1;
}

/* ---- eStargz-style concatenated tar.gz footer index ---- */

static void tar_write_octal(char *dst, size_t n, uint64_t val) {
	if (n == 0) return;
	for (size_t i = n - 1; i > 0; i--) {
		dst[i - 1] = (char)('0' + (val & 7U));
		val >>= 3;
	}
	dst[n - 1] = '\0';
}

static void tar_build_header(uint8_t hdr[512], const char *path, size_t size) {
	memset(hdr, 0, 512);
	size_t plen = strlen(path);
	if (plen > 100) plen = 100;
	memcpy(hdr, path, plen);
	tar_write_octal((char *)(hdr + 100), 8, 0644);
	tar_write_octal((char *)(hdr + 108), 8, 0);
	tar_write_octal((char *)(hdr + 116), 8, 0);
	tar_write_octal((char *)(hdr + 124), 12, size);
	tar_write_octal((char *)(hdr + 136), 12, 0);
	memset(hdr + 148, ' ', 8);
	hdr[156] = '0'; // regular file
	memcpy(hdr + 257, "ustar", 5);
	hdr[263] = '0';
	hdr[264] = '0';

	uint32_t sum = 0;
	for (size_t i = 0; i < 512; i++) {
		sum += hdr[i];
	}
	tar_write_octal((char *)(hdr + 148), 7, sum);
	hdr[155] = ' ';
}

static int tar_build_member_raw(const char *path, const uint8_t *content, size_t size, dy_buf *raw) {
	uint8_t hdr[512];
	tar_build_header(hdr, path, size);
	if (dy_append(raw, hdr, 512) != 0) return -1;
	if (size > 0 && dy_append(raw, content, size) != 0) return -1;
	size_t pad = (512 - (size % 512)) % 512;
	if (pad > 0) {
		uint8_t zeros[512] = {0};
		if (dy_append(raw, zeros, pad) != 0) return -1;
	}
	return 0;
}

static int estargz_path_safe(const char *path) {
	if (!path || path[0] == '\0' || path[0] == '/') return 0;
	if (strpbrk(path, "\r\n\\") != NULL) return 0;
	const char *p = path;
	while (*p) {
		const char *slash = strchr(p, '/');
		size_t seg_len = slash ? (size_t)(slash - p) : strlen(p);
		if (seg_len == 0) return 0; // reject double slashes and trailing slash
		if (seg_len == 2 && p[0] == '.' && p[1] == '.') return 0;
		if (!slash) break;
		p = slash + 1;
	}
	return 1;
}

static uint64_t fnv1a_path(const char *s, size_t len) {
	uint64_t h = 14695981039346656037ULL;
	for (size_t i = 0; i < len; i++) {
		h ^= (uint64_t)(unsigned char)s[i];
		h *= 1099511628211ULL;
	}
	return h;
}

static size_t next_pow2_min16(size_t n) {
	size_t p = 16;
	while (p < n) {
		if (p > SIZE_MAX / 2) return 0;
		p *= 2;
	}
	return p;
}

// Open-addressing duplicate-path set backed by `entries[0..count-1]`.
// Returns 0 if inserted (unique), 1 if duplicate, -1 on error.
static int path_set_insert(uint32_t *buckets, size_t mask, const hw_estargz_entry *entries, uint32_t idx,
                           const char *path, size_t plen) {
	uint64_t h = fnv1a_path(path, plen);
	size_t slot = (size_t)h & mask;
	for (;;) {
		uint32_t cur = buckets[slot];
		if (cur == 0) {
			buckets[slot] = idx + 1;
			return 0;
		}
		if (strcmp(entries[cur - 1].path, path) == 0) return 1;
		slot = (slot + 1) & mask;
	}
}

int hw_estargz_build_tar_gz(const char *const *paths, const uint8_t *const *contents, const size_t *sizes, size_t count,
                            uint8_t **out, size_t *out_len, hw_estargz_index *out_index) {
	if (!out || !out_len || !out_index) return -1;
	if (count > 0 && (!paths || !contents || !sizes)) return -1;
	if (count > HW_ESTARGZ_MAX_ENTRIES) return -1;
	memset(out_index, 0, sizeof(*out_index));

	dy_buf archive;
	memset(&archive, 0, sizeof(archive));
	dy_buf footer_raw;
	memset(&footer_raw, 0, sizeof(footer_raw));

	hw_estargz_entry *entries = NULL;
	uint32_t *seen_buckets = NULL;
	size_t seen_mask = 0;
	if (count > 0) {
		entries = (hw_estargz_entry *)calloc(count, sizeof(hw_estargz_entry));
		if (!entries) goto fail;
		size_t nbuckets = next_pow2_min16(count * 2);
		if (nbuckets == 0) goto fail;
		seen_buckets = (uint32_t *)calloc(nbuckets, sizeof(uint32_t));
		if (!seen_buckets) goto fail;
		seen_mask = nbuckets - 1;
	}

	// Build footer index header placeholder.
	uint8_t fhdr[12];
	memcpy(fhdr, ESTARGZ_MAGIC, 8);
	store_le32(fhdr + 8, (uint32_t)count);
	if (dy_append(&footer_raw, fhdr, sizeof(fhdr)) != 0) goto fail;

	for (size_t i = 0; i < count; i++) {
		if (!paths[i]) goto fail;
		size_t plen = strlen(paths[i]);
		if (plen == 0 || plen >= HW_ESTARGZ_PATH_MAX || !estargz_path_safe(paths[i])) goto fail;
		if (path_set_insert(seen_buckets, seen_mask, entries, (uint32_t)i, paths[i], plen) != 0) goto fail;
		if (sizes[i] > 0 && !contents[i]) goto fail;

		dy_buf tar_raw;
		memset(&tar_raw, 0, sizeof(tar_raw));
		if (tar_build_member_raw(paths[i], contents[i], sizes[i], &tar_raw) != 0) {
			dy_free(&tar_raw);
			goto fail;
		}
		uint8_t *gz = NULL;
		size_t gz_len = 0;
		if (hw_gz_write_member(tar_raw.data, tar_raw.len, 1, &gz, &gz_len) != 0) {
			dy_free(&tar_raw);
			goto fail;
		}
		dy_free(&tar_raw);

		uint64_t comp_off = (uint64_t)archive.len;
		if (dy_append(&archive, gz, gz_len) != 0) {
			free(gz);
			goto fail;
		}
		free(gz);

		memcpy(entries[i].path, paths[i], plen + 1);
		entries[i].comp_offset = comp_off;
		entries[i].comp_size = (uint64_t)gz_len;
		entries[i].raw_size = (uint64_t)sizes[i];
		hw_sha512(contents[i], sizes[i], entries[i].sha512);

		uint8_t len_b[2];
		store_le16(len_b, (uint16_t)plen);
		if (dy_append(&footer_raw, len_b, 2) != 0) goto fail;
		if (dy_append(&footer_raw, (const uint8_t *)paths[i], plen) != 0) goto fail;
		uint8_t meta[24];
		store_le64(meta + 0, entries[i].comp_offset);
		store_le64(meta + 8, entries[i].comp_size);
		store_le64(meta + 16, entries[i].raw_size);
		if (dy_append(&footer_raw, meta, sizeof(meta)) != 0) goto fail;
		if (dy_append(&footer_raw, entries[i].sha512, HW_SHA512_LEN) != 0) goto fail;
	}

	// Standard tar end-of-archive: two 512-byte zero blocks as its own gzip member.
	{
		uint8_t zeros[1024] = {0};
		uint8_t *end_gz = NULL;
		size_t end_gz_len = 0;
		if (hw_gz_write_member(zeros, sizeof(zeros), 1, &end_gz, &end_gz_len) != 0) goto fail;
		if (dy_append(&archive, end_gz, end_gz_len) != 0) {
			free(end_gz);
			goto fail;
		}
		free(end_gz);
	}

	// Footer index gzip member.
	uint64_t footer_off = (uint64_t)archive.len;
	uint8_t *footer_gz = NULL;
	size_t footer_gz_len = 0;
	if (hw_gz_write_member(footer_raw.data, footer_raw.len, 0, &footer_gz, &footer_gz_len) != 0) goto fail;
	if (dy_append(&archive, footer_gz, footer_gz_len) != 0) {
		free(footer_gz);
		goto fail;
	}
	free(footer_gz);
	dy_free(&footer_raw);

	// Fixed 47-byte stored-block gzip trailer member pointing to the footer member.
	uint8_t trailer_payload[24];
	memcpy(trailer_payload, ESTARGZ_MAGIC, 8);
	store_le64(trailer_payload + 8, footer_off);
	store_le64(trailer_payload + 16, (uint64_t)footer_gz_len);
	uint8_t *trailer_gz = NULL;
	size_t trailer_gz_len = 0;
	if (hw_gz_write_member(trailer_payload, sizeof(trailer_payload), 0, &trailer_gz, &trailer_gz_len) != 0) {
		goto fail;
	}
	if (trailer_gz_len != HW_ESTARGZ_TRAILER_LEN) {
		free(trailer_gz);
		goto fail;
	}
	if (dy_append(&archive, trailer_gz, trailer_gz_len) != 0) {
		free(trailer_gz);
		goto fail;
	}
	free(trailer_gz);

	free(seen_buckets);
	out_index->entries = entries;
	out_index->count = count;
	out_index->footer_offset = footer_off;
	out_index->footer_size = (uint64_t)footer_gz_len;
	*out = archive.data;
	*out_len = archive.len;
	return 0;

fail:
	free(seen_buckets);
	free(entries);
	dy_free(&footer_raw);
	dy_free(&archive);
	return -1;
}

int hw_estargz_read_trailer(const uint8_t *tail, size_t tail_len, uint64_t *footer_offset, uint64_t *footer_size) {
	if (!tail || tail_len < HW_ESTARGZ_TRAILER_LEN || !footer_offset || !footer_size) return -1;
	const uint8_t *tr = tail + (tail_len - HW_ESTARGZ_TRAILER_LEN);
	uint8_t *raw = NULL;
	size_t raw_len = 0;
	if (hw_gz_inflate(tr, HW_ESTARGZ_TRAILER_LEN, NULL, &raw, &raw_len) != 0) return -1;
	if (raw_len != 24 || memcmp(raw, ESTARGZ_MAGIC, 8) != 0) {
		free(raw);
		return -1;
	}
	*footer_offset = load_le64(raw + 8);
	*footer_size = load_le64(raw + 16);
	free(raw);
	return 0;
}

int hw_estargz_parse_footer(const uint8_t *footer_gz, size_t footer_gz_len, hw_estargz_index *out_index) {
	if (!footer_gz || footer_gz_len == 0 || !out_index) return -1;
	memset(out_index, 0, sizeof(*out_index));

	uint8_t *raw = NULL;
	size_t raw_len = 0;
	if (hw_gz_inflate(footer_gz, footer_gz_len, NULL, &raw, &raw_len) != 0) return -1;
	if (raw_len < 12 || memcmp(raw, ESTARGZ_MAGIC, 8) != 0) {
		free(raw);
		return -1;
	}

	uint32_t count = load_le32(raw + 8);
	if (count > HW_ESTARGZ_MAX_ENTRIES) {
		free(raw);
		return -1;
	}
	hw_estargz_entry *entries = NULL;
	uint32_t *seen_buckets = NULL;
	size_t seen_mask = 0;
	if (count > 0) {
		// Each entry is at least 2 + 1 + 24 + 64 = 91 bytes.
		if ((size_t)count > (raw_len - 12) / 91U) {
			free(raw);
			return -1;
		}
		entries = (hw_estargz_entry *)calloc(count, sizeof(hw_estargz_entry));
		if (!entries) {
			free(raw);
			return -1;
		}
		size_t nbuckets = next_pow2_min16((size_t)count * 2);
		if (nbuckets == 0) {
			free(entries);
			free(raw);
			return -1;
		}
		seen_buckets = (uint32_t *)calloc(nbuckets, sizeof(uint32_t));
		if (!seen_buckets) {
			free(entries);
			free(raw);
			return -1;
		}
		seen_mask = nbuckets - 1;
	}

	size_t pos = 12;
	for (uint32_t i = 0; i < count; i++) {
		if (raw_len - pos < 2) goto fail;
		uint16_t plen = load_le16(raw + pos);
		pos += 2;
		if (plen == 0 || plen >= HW_ESTARGZ_PATH_MAX) goto fail;
		if (raw_len - pos < (size_t)plen + 24 + HW_SHA512_LEN) goto fail;
		memcpy(entries[i].path, raw + pos, plen);
		entries[i].path[plen] = '\0';
		if (!estargz_path_safe(entries[i].path)) goto fail;
		if (path_set_insert(seen_buckets, seen_mask, entries, i, entries[i].path, plen) != 0) goto fail;
		pos += plen;
		entries[i].comp_offset = load_le64(raw + pos + 0);
		entries[i].comp_size = load_le64(raw + pos + 8);
		entries[i].raw_size = load_le64(raw + pos + 16);
		pos += 24;
		memcpy(entries[i].sha512, raw + pos, HW_SHA512_LEN);
		pos += HW_SHA512_LEN;
	}

	free(seen_buckets);
	free(raw);
	out_index->entries = entries;
	out_index->count = count;
	out_index->footer_size = (uint64_t)footer_gz_len;
	return 0;

fail:
	free(seen_buckets);
	free(entries);
	free(raw);
	return -1;
}

int hw_estargz_extract_entry(const uint8_t *member_gz, size_t member_gz_len, const hw_estargz_entry *entry,
                             const hw_gz_limits *limits, uint8_t **out, size_t *out_len) {
	if (!member_gz || member_gz_len == 0 || !entry || !estargz_path_safe(entry->path) || !out || !out_len) {
		return -1;
	}
	uint8_t *raw = NULL;
	size_t raw_len = 0;
	if (hw_gz_inflate(member_gz, member_gz_len, limits, &raw, &raw_len) != 0) return -1;
	if (raw_len < 512 || (uint64_t)(raw_len - 512) < entry->raw_size) {
		free(raw);
		return -1;
	}
	// Reject non-regular tar members (symlinks, hardlinks, devices, FIFOs).
	if (raw[156] != '0' && raw[156] != '\0') {
		free(raw);
		return -1;
	}

	size_t fsize = (size_t)entry->raw_size;
	uint8_t actual[HW_SHA512_LEN];
	hw_sha512(raw + 512, fsize, actual);
	if (!hw_sri_digest_eq(actual, entry->sha512)) {
		free(raw);
		return -1;
	}

	uint8_t *file_buf = (uint8_t *)malloc(fsize ? fsize : 1);
	if (!file_buf) {
		free(raw);
		return -1;
	}
	if (fsize > 0) memcpy(file_buf, raw + 512, fsize);
	free(raw);
	*out = file_buf;
	*out_len = fsize;
	return 0;
}

void hw_estargz_index_clear(hw_estargz_index *idx) {
	if (!idx) return;
	free(idx->entries);
	memset(idx, 0, sizeof(*idx));
}
