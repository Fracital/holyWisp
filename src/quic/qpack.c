/*
 * src/quic/qpack.c - QPACK field sections without a dynamic table (RFC 9204), and the HPACK
 * Huffman code they use (RFC 7541 appendix B). See src/quic/h3.h.
 *
 * The Huffman code tables (canonical encode table and 4-bit nibble DFA decode table) and the
 * precomputed lengths of the QPACK static table are initialized once via pthread_once. Because
 * the shortest RFC 7541 code is 5 bits, every 4-bit nibble transition emits at most one symbol.
 */
#include "holywisp/hw.h"

#include "h3.h"

#include <pthread.h>
#include <string.h>

// ---- Static table (RFC 9204 appendix A) -------------------------------------------------------

typedef struct {
	const char *name;
	const char *value;
	uint8_t name_len;
	uint8_t value_len;
} qpack_static_entry;

#define QS(n, v) {(n), (v), (uint8_t)(sizeof(n) - 1), (uint8_t)(sizeof(v) - 1)}

static const qpack_static_entry QPACK_STATIC[HW_QPACK_STATIC_COUNT] = {
    QS(":authority", ""),
    QS(":path", "/"),
    QS("age", "0"),
    QS("content-disposition", ""),
    QS("content-length", "0"),
    QS("cookie", ""),
    QS("date", ""),
    QS("etag", ""),
    QS("if-modified-since", ""),
    QS("if-none-match", ""),
    QS("last-modified", ""),
    QS("link", ""),
    QS("location", ""),
    QS("referer", ""),
    QS("set-cookie", ""),
    QS(":method", "CONNECT"),
    QS(":method", "DELETE"),
    QS(":method", "GET"),
    QS(":method", "HEAD"),
    QS(":method", "OPTIONS"),
    QS(":method", "POST"),
    QS(":method", "PUT"),
    QS(":scheme", "http"),
    QS(":scheme", "https"),
    QS(":status", "103"),
    QS(":status", "200"),
    QS(":status", "304"),
    QS(":status", "404"),
    QS(":status", "503"),
    QS("accept", "*/*"),
    QS("accept", "application/dns-message"),
    QS("accept-encoding", "gzip, deflate, br"),
    QS("accept-ranges", "bytes"),
    QS("access-control-allow-headers", "cache-control"),
    QS("access-control-allow-headers", "content-type"),
    QS("access-control-allow-origin", "*"),
    QS("cache-control", "max-age=0"),
    QS("cache-control", "max-age=2592000"),
    QS("cache-control", "max-age=604800"),
    QS("cache-control", "no-cache"),
    QS("cache-control", "no-store"),
    QS("cache-control", "public, max-age=31536000"),
    QS("content-encoding", "br"),
    QS("content-encoding", "gzip"),
    QS("content-type", "application/dns-message"),
    QS("content-type", "application/javascript"),
    QS("content-type", "application/json"),
    QS("content-type", "application/x-www-form-urlencoded"),
    QS("content-type", "image/gif"),
    QS("content-type", "image/jpeg"),
    QS("content-type", "image/png"),
    QS("content-type", "text/css"),
    QS("content-type", "text/html; charset=utf-8"),
    QS("content-type", "text/plain"),
    QS("content-type", "text/plain;charset=utf-8"),
    QS("range", "bytes=0-"),
    QS("strict-transport-security", "max-age=31536000"),
    QS("strict-transport-security", "max-age=31536000; includesubdomains"),
    QS("strict-transport-security", "max-age=31536000; includesubdomains; preload"),
    QS("vary", "accept-encoding"),
    QS("vary", "origin"),
    QS("x-content-type-options", "nosniff"),
    QS("x-xss-protection", "1; mode=block"),
    QS(":status", "100"),
    QS(":status", "204"),
    QS(":status", "206"),
    QS(":status", "302"),
    QS(":status", "400"),
    QS(":status", "403"),
    QS(":status", "421"),
    QS(":status", "425"),
    QS(":status", "500"),
    QS("accept-language", ""),
    QS("access-control-allow-credentials", "FALSE"),
    QS("access-control-allow-credentials", "TRUE"),
    QS("access-control-allow-headers", "*"),
    QS("access-control-allow-methods", "get"),
    QS("access-control-allow-methods", "get, post, options"),
    QS("access-control-allow-methods", "options"),
    QS("access-control-expose-headers", "content-length"),
    QS("access-control-request-headers", "content-type"),
    QS("access-control-request-method", "get"),
    QS("access-control-request-method", "post"),
    QS("alt-svc", "clear"),
    QS("authorization", ""),
    QS("content-security-policy", "script-src 'none'; object-src 'none'; base-uri 'none'"),
    QS("early-data", "1"),
    QS("expect-ct", ""),
    QS("forwarded", ""),
    QS("if-range", ""),
    QS("origin", ""),
    QS("purpose", "prefetch"),
    QS("server", ""),
    QS("timing-allow-origin", "*"),
    QS("upgrade-insecure-requests", "1"),
    QS("user-agent", ""),
    QS("x-forwarded-for", ""),
    QS("x-frame-options", "deny"),
    QS("x-frame-options", "sameorigin"),
};

#undef QS

const char *hw_qpack_static_name(size_t i) {
	return i < HW_QPACK_STATIC_COUNT ? QPACK_STATIC[i].name : NULL;
}

const char *hw_qpack_static_value(size_t i) {
	return i < HW_QPACK_STATIC_COUNT ? QPACK_STATIC[i].value : NULL;
}

// ---- Huffman (RFC 7541 appendix B) ------------------------------------------------------------

#define HUFF_SYMS    257 // 256 octets and EOS
#define HUFF_EOS     256
#define HUFF_MAX_LEN 30
#define HUFF_STATES  (HUFF_SYMS - 1) // 256 internal nodes in a full 257-leaf binary trie

#define HUFF_EMIT   (1u << 0)
#define HUFF_FAIL   (1u << 1)
#define HUFF_ACCEPT (1u << 2)

// The code length of each symbol, appendix B's "len in bits" column.
static const uint8_t HUFF_LEN[HUFF_SYMS] = {
    13, 23, 28, 28, 28, 28, 28, 28, 28, 24, 30, 28, 28, 30, 28, 28, // 0x00
    28, 28, 28, 28, 28, 28, 30, 28, 28, 28, 28, 28, 28, 28, 28, 28, // 0x10
    6,  10, 10, 12, 13, 6,  8,  11, 10, 10, 8,  11, 8,  6,  6,  6,  // ' ' to '/'
    5,  5,  5,  6,  6,  6,  6,  6,  6,  6,  7,  8,  15, 6,  12, 10, // '0' to '?'
    13, 6,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  // '@' to 'O'
    7,  7,  7,  7,  7,  7,  7,  7,  8,  7,  8,  13, 19, 13, 14, 6,  // 'P' to '_'
    15, 5,  6,  5,  6,  5,  6,  6,  6,  5,  7,  7,  6,  6,  6,  5,  // '`' to 'o'
    6,  7,  6,  5,  5,  6,  7,  7,  7,  7,  7,  15, 11, 14, 13, 28, // 'p' to 0x7f
    20, 22, 20, 20, 22, 22, 22, 23, 22, 23, 23, 23, 23, 23, 24, 23, // 0x80
    24, 24, 22, 23, 24, 23, 23, 23, 23, 21, 22, 23, 22, 23, 23, 24, // 0x90
    22, 21, 20, 22, 22, 23, 23, 21, 23, 22, 22, 24, 21, 22, 23, 23, // 0xa0
    21, 21, 22, 21, 23, 22, 23, 23, 20, 22, 22, 22, 23, 22, 22, 23, // 0xb0
    26, 26, 20, 19, 22, 23, 22, 25, 26, 26, 26, 27, 27, 26, 24, 25, // 0xc0
    19, 21, 26, 27, 27, 26, 27, 24, 21, 21, 26, 26, 28, 27, 27, 27, // 0xd0
    20, 24, 20, 21, 22, 21, 21, 23, 22, 22, 25, 25, 24, 24, 26, 23, // 0xe0
    26, 27, 26, 26, 27, 27, 27, 27, 27, 28, 27, 27, 27, 27, 27, 26, // 0xf0
    30,                                                             // EOS
};

typedef struct {
	uint8_t next;
	uint8_t sym;
	uint8_t flags;
} huff_nib;

typedef struct {
	uint32_t code[HUFF_SYMS];
	huff_nib dec[HUFF_STATES][16];
} huff_tables;

static pthread_once_t g_huff_once = PTHREAD_ONCE_INIT;
static huff_tables g_huff;

static void huff_init_once(void) {
	uint32_t first[HUFF_MAX_LEN + 2] = {0};
	uint16_t count[HUFF_MAX_LEN + 2] = {0};
	uint16_t fill[HUFF_MAX_LEN + 2] = {0};
	for (size_t s = 0; s < HUFF_SYMS; s++) count[HUFF_LEN[s]]++;
	uint32_t code = 0;
	for (size_t l = 1; l <= HUFF_MAX_LEN; l++) {
		first[l] = code;
		code = (code + count[l]) << 1;
	}
	for (size_t s = 0; s < HUFF_SYMS; s++) {
		size_t l = HUFF_LEN[s];
		g_huff.code[s] = first[l] + fill[l]++;
	}

	// Build internal trie nodes (0..255). child[node][bit] >= 0 is an internal node index;
	// -(sym + 1) encodes a leaf symbol (so EOS 256 is -257), and -999 marks an unused edge.
	int16_t child[HUFF_STATES][2];
	uint8_t depth[HUFF_STATES];
	uint8_t all_ones[HUFF_STATES];
	for (size_t i = 0; i < HUFF_STATES; i++) {
		child[i][0] = -999;
		child[i][1] = -999;
	}
	depth[0] = 0;
	all_ones[0] = 1;
	int16_t next_node = 1;

	for (size_t s = 0; s < HUFF_SYMS; s++) {
		unsigned l = HUFF_LEN[s];
		uint32_t c = g_huff.code[s];
		int cur = 0;
		for (unsigned b = l; b > 1; b--) {
			int bit = (int)((c >> (b - 1)) & 1u);
			if (child[cur][bit] == -999) {
				int16_t nn = next_node++;
				child[cur][bit] = nn;
				depth[nn] = (uint8_t)(depth[cur] + 1);
				all_ones[nn] = (uint8_t)(all_ones[cur] && bit == 1);
			}
			cur = child[cur][bit];
		}
		int last_bit = (int)(c & 1u);
		child[cur][last_bit] = (int16_t)(-((int)s + 1));
	}

	// Expand trie into 4-bit nibble transitions. Shortest code is 5 bits, so at most 1 symbol
	// completes per nibble.
	for (size_t st = 0; st < HUFF_STATES; st++) {
		for (unsigned nib = 0; nib < 16; nib++) {
			int cur = (int)st;
			int emit = -1;
			int fail = 0;
			for (int b = 3; b >= 0; b--) {
				int bit = (int)((nib >> b) & 1u);
				int16_t e = child[cur][bit];
				if (e == -999 || e == -((int)HUFF_EOS + 1)) {
					fail = 1;
					break;
				}
				if (e < 0) {
					emit = -(e + 1);
					cur = 0;
				} else {
					cur = e;
				}
			}
			uint8_t flags = 0;
			if (emit >= 0) flags |= HUFF_EMIT;
			if (fail) {
				flags |= HUFF_FAIL;
			} else if (depth[cur] <= 7 && all_ones[cur]) {
				flags |= HUFF_ACCEPT;
			}
			g_huff.dec[st][nib].next = fail ? 0 : (uint8_t)cur;
			g_huff.dec[st][nib].sym = emit >= 0 ? (uint8_t)emit : 0;
			g_huff.dec[st][nib].flags = flags;
		}
	}
}

static const huff_tables *huff_get(void) {
	pthread_once(&g_huff_once, huff_init_once);
	return &g_huff;
}

size_t hw_huffman_len(const uint8_t *s, size_t n) {
	uint64_t bits = 0;
	for (size_t i = 0; i < n; i++) bits += HUFF_LEN[s[i]];
	return (size_t)((bits + 7) / 8);
}

static size_t huff_encode(const huff_tables *t, const uint8_t *s, size_t n, uint8_t *out, size_t cap) {
	size_t need = hw_huffman_len(s, n);
	if (need > cap) return 0;
	uint64_t acc = 0;
	unsigned bits = 0;
	size_t o = 0;
	for (size_t i = 0; i < n; i++) {
		acc = (acc << HUFF_LEN[s[i]]) | t->code[s[i]];
		bits += HUFF_LEN[s[i]];
		while (bits >= 8) {
			bits -= 8;
			out[o++] = (uint8_t)(acc >> bits);
		}
	}
	// Padding is the most significant bits of EOS: all ones.
	if (bits) out[o++] = (uint8_t)((acc << (8 - bits)) | (0xffu >> bits));
	return o;
}

size_t hw_huffman_encode(const uint8_t *s, size_t n, uint8_t *out, size_t cap) {
	return huff_encode(huff_get(), s, n, out, cap);
}

static long long huff_decode(const huff_tables *t, const uint8_t *p, size_t n, uint8_t *out, size_t cap) {
	size_t o = 0;
	uint8_t state = 0;
	uint8_t flags = HUFF_ACCEPT; // empty input ends at root, which is valid
	for (size_t i = 0; i < n; i++) {
		uint8_t byte = p[i];
		const huff_nib *e = &t->dec[state][byte >> 4];
		flags = e->flags;
		if (flags & HUFF_FAIL) return -1;
		if (flags & HUFF_EMIT) {
			if (o >= cap) return -2;
			out[o++] = e->sym;
		}
		state = e->next;

		e = &t->dec[state][byte & 0x0fu];
		flags = e->flags;
		if (flags & HUFF_FAIL) return -1;
		if (flags & HUFF_EMIT) {
			if (o >= cap) return -2;
			out[o++] = e->sym;
		}
		state = e->next;
	}
	// What is left must be padding: under 8 bits, all ones (RFC 7541 section 5.2).
	if (!(flags & HUFF_ACCEPT)) return -1;
	return (long long)o;
}

long long hw_huffman_decode(const uint8_t *p, size_t n, uint8_t *out, size_t cap) {
	return huff_decode(huff_get(), p, n, out, cap);
}

// ---- Field section decoding ---------------------------------------------------------------------

// The prefix integers of RFC 9204 section 4.1.1 (RFC 7541 section 5.1). Values are capped well
// below anything that could overflow: nothing here is longer than a header block.
#define QPACK_INT_MAX 0x0fffffffu

static int qint_get(const uint8_t *p, size_t len, size_t *off, unsigned prefix, uint32_t *v) {
	if (*off >= len) return -1;
	uint32_t mask = (1u << prefix) - 1;
	uint32_t x = p[*off] & mask;
	(*off)++;
	if (x < mask) {
		*v = x;
		return 0;
	}
	unsigned shift = 0;
	for (;;) {
		if (*off >= len || shift > 21) return -1;
		uint8_t b = p[(*off)++];
		x += (uint32_t)(b & 0x7f) << shift;
		if (x > QPACK_INT_MAX) return -1;
		shift += 7;
		if (!(b & 0x80)) break;
	}
	*v = x;
	return 0;
}

typedef struct {
	const huff_tables *t;
	char *arena;
	size_t cap, used;
	int too_big;
} qpack_out;

// Copies a string literal (H bit at hbit, length with prefix bits) into the arena.
static const char *qstr_get(qpack_out *o, const uint8_t *p, size_t len, size_t *off, uint8_t hbit, unsigned prefix,
                            size_t *out_len) {
	if (*off >= len) return NULL;
	int huff = (p[*off] & hbit) != 0;
	uint32_t n;
	if (qint_get(p, len, off, prefix, &n) < 0 || n > len - *off) return NULL;
	char *dst = o->arena + o->used;
	size_t room = o->cap - o->used;
	size_t dlen;
	if (huff) {
		long long r = huff_decode(o->t, p + *off, n, (uint8_t *)dst, room ? room - 1 : 0);
		if (r < 0) {
			if (r == -2) o->too_big = 1;
			return NULL;
		}
		dlen = (size_t)r;
	} else {
		if ((size_t)n + 1 > room) {
			o->too_big = 1;
			return NULL;
		}
		memcpy(dst, p + *off, n);
		dlen = n;
	}
	*off += n;
	if (memchr(dst, '\0', dlen)) return NULL;
	dst[dlen] = '\0';
	o->used += dlen + 1;
	*out_len = dlen;
	return dst;
}

static const char *qstatic_copy(qpack_out *o, const char *s, size_t n, size_t *out_len) {
	if (n + 1 > o->cap - o->used) {
		o->too_big = 1;
		return NULL;
	}
	char *dst = o->arena + o->used;
	memcpy(dst, s, n + 1);
	o->used += n + 1;
	*out_len = n;
	return dst;
}

int hw_qpack_decode(const uint8_t *p, size_t len, char *arena, size_t arena_cap, hw_qpack_field *fields,
                    size_t max_fields) {
	qpack_out o = {huff_get(), arena, arena_cap, 0, 0};
	size_t off = 0;
	uint32_t ric, base;
	// Required Insert Count: anything but 0 needs the dynamic table we said we do not have.
	if (qint_get(p, len, &off, 8, &ric) < 0 || ric != 0) return HW_ERR_INVALID;
	if (qint_get(p, len, &off, 7, &base) < 0) return HW_ERR_INVALID;
	size_t n = 0;
	while (off < len) {
		if (n == max_fields) return HW_ERR_TOOBIG;
		hw_qpack_field *f = &fields[n];
		uint8_t b = p[off];
		uint32_t idx;
		if (b & 0x80) {
			// Indexed field line: 1 T index(6). T = 0 is the dynamic table.
			if (!(b & 0x40)) return HW_ERR_INVALID;
			if (qint_get(p, len, &off, 6, &idx) < 0 || idx >= HW_QPACK_STATIC_COUNT) return HW_ERR_INVALID;
			f->name = qstatic_copy(&o, QPACK_STATIC[idx].name, QPACK_STATIC[idx].name_len, &f->name_len);
			f->value = f->name ? qstatic_copy(&o, QPACK_STATIC[idx].value, QPACK_STATIC[idx].value_len, &f->value_len)
			                   : NULL;
		} else if (b & 0x40) {
			// Literal with name reference: 0 1 N T index(4), then the value.
			if (!(b & 0x10)) return HW_ERR_INVALID;
			if (qint_get(p, len, &off, 4, &idx) < 0 || idx >= HW_QPACK_STATIC_COUNT) return HW_ERR_INVALID;
			f->name = qstatic_copy(&o, QPACK_STATIC[idx].name, QPACK_STATIC[idx].name_len, &f->name_len);
			f->value = f->name ? qstr_get(&o, p, len, &off, 0x80, 7, &f->value_len) : NULL;
		} else if (b & 0x20) {
			// Literal with literal name: 0 0 1 N H namelen(3), the name, then the value.
			f->name = qstr_get(&o, p, len, &off, 0x08, 3, &f->name_len);
			f->value = f->name ? qstr_get(&o, p, len, &off, 0x80, 7, &f->value_len) : NULL;
		} else {
			// Indexed with post-base index (0001) or literal with post-base name reference
			// (0000): both the dynamic table.
			return HW_ERR_INVALID;
		}
		if (!f->name || !f->value) return o.too_big ? HW_ERR_TOOBIG : HW_ERR_INVALID;
		n++;
	}
	return (int)n;
}

// ---- Field line encoding ------------------------------------------------------------------------

static size_t qint_put(uint8_t *out, size_t cap, uint8_t first, unsigned prefix, size_t v) {
	size_t mask = ((size_t)1 << prefix) - 1;
	if (cap < 1) return 0;
	if (v < mask) {
		out[0] = (uint8_t)(first | v);
		return 1;
	}
	out[0] = (uint8_t)(first | mask);
	v -= mask;
	size_t n = 1;
	while (v >= 0x80) {
		if (n >= cap) return 0;
		out[n++] = (uint8_t)(0x80 | (v & 0x7f));
		v >>= 7;
	}
	if (n >= cap) return 0;
	out[n++] = (uint8_t)v;
	return n;
}

static size_t qstr_put(const huff_tables *t, uint8_t *out, size_t cap, uint8_t first, uint8_t hbit, unsigned prefix,
                       const char *s, size_t n) {
	size_t hl = hw_huffman_len((const uint8_t *)s, n);
	int huff = hl < n;
	size_t slen = huff ? hl : n;
	size_t h = qint_put(out, cap, (uint8_t)(first | (huff ? hbit : 0)), prefix, slen);
	if (!h || cap - h < slen) return 0;
	if (huff) {
		huff_encode(t, (const uint8_t *)s, n, out + h, cap - h);
	} else if (n) {
		memcpy(out + h, s, n);
	}
	return h + slen;
}

size_t hw_qpack_prefix_put(uint8_t *out, size_t cap) {
	if (cap < 2) return 0;
	out[0] = 0;
	out[1] = 0;
	return 2;
}

size_t hw_qpack_field_put(uint8_t *out, size_t cap, const char *name, size_t name_len, const char *value,
                          size_t value_len) {
	const huff_tables *t = huff_get();
	long name_idx = -1;
	for (size_t i = 0; i < HW_QPACK_STATIC_COUNT; i++) {
		if (QPACK_STATIC[i].name_len != name_len || memcmp(QPACK_STATIC[i].name, name, name_len) != 0) continue;
		if (QPACK_STATIC[i].value_len == value_len && memcmp(QPACK_STATIC[i].value, value, value_len) == 0) {
			return qint_put(out, cap, 0xc0, 6, i); // indexed, static
		}
		if (name_idx < 0) name_idx = (long)i;
	}
	if (name_idx >= 0) {
		size_t h = qint_put(out, cap, 0x50, 4, (size_t)name_idx); // literal, static name reference
		if (!h) return 0;
		size_t v = qstr_put(t, out + h, cap - h, 0x00, 0x80, 7, value, value_len);
		return v ? h + v : 0;
	}
	size_t h = qstr_put(t, out, cap, 0x20, 0x08, 3, name, name_len); // literal name
	if (!h) return 0;
	size_t v = qstr_put(t, out + h, cap - h, 0x00, 0x80, 7, value, value_len);
	return v ? h + v : 0;
}
