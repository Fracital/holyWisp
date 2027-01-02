/*
 * src/server/ext_runtime.c - Pure C11 Chrome extension host registry, manifest/DNR JSON loader,
 * storage.{local,sync,session,managed}, virtual alarms, and pluggable JS engine bridge.
 */
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include "ext_internal.h"

#include <ctype.h>
#ifndef _WIN32
#include <dlfcn.h>
#endif
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HW_EXT_MAX_ALARMS_PER_EXT   64
#define HW_EXT_MAX_ALARM_FIRES_STEP 1024
#define HW_EXT_RW_STRIPES           32u
#define HW_EXT_DNR_IDX_MIN_STATIC   16u
#define HW_EXT_DNR_IDX_MIN_MUTABLE  32u
#define HW_EXT_DNR_LIT_MAX          31u

static const unsigned char EXT_LOWER[256] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
    0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,
    0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f,
    0x40, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',
    'p',  'q',  'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x5b, 0x5c, 0x5d, 0x5e, 0x5f,
    0x60, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',
    'p',  'q',  'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x7b, 0x7c, 0x7d, 0x7e, 0x7f,
    0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f,
    0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f,
    0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf,
    0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf,
    0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xcb, 0xcc, 0xcd, 0xce, 0xcf,
    0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf,
    0xe0, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xed, 0xee, 0xef,
    0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
};

static const unsigned char EXT_WS[256] = {
    [' '] = 1, ['\t'] = 1, ['\r'] = 1, ['\n'] = 1,
};

static const int8_t EXT_HEX[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  -1, -1, -1, -1, -1, -1,
    -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static inline uint64_t ext_fnv1a(const void *data, size_t len) {
	const unsigned char *p = data;
	uint64_t h = 14695981039346656037ULL;
	for (size_t i = 0; i < len; i++) {
		h ^= p[i];
		h *= 1099511628211ULL;
	}
	return h;
}

static inline uint64_t dnr_hash_rev(const char *s, size_t len) {
	uint64_t h = 14695981039346656037ULL;
	for (size_t i = len; i > 0; i--) {
		h ^= (unsigned char)s[i - 1];
		h *= 1099511628211ULL;
	}
	return h;
}

static void copy_str(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src || !src[0]) {
		dst[0] = '\0';
		return;
	}
	size_t len = strlen(src);
	if (len >= cap) len = cap - 1u;
	memcpy(dst, src, len);
	dst[len] = '\0';
}

// ---- Minimal self-contained C11 arena JSON parser (zero third-party deps) -----------------------

typedef struct jchunk {
	struct jchunk *next;
	size_t used;
	size_t cap;
	uint8_t data[];
} jchunk;

typedef struct jarena {
	jchunk *head;
	size_t default_cap;
} jarena;

static void jarena_init(jarena *a, size_t hint_len) {
	a->head = NULL;
	size_t dc = hint_len > 65536u ? 65536u : (hint_len > 4096u ? hint_len : 4096u);
	a->default_cap = dc;
}

static void jarena_free(jarena *a) {
	jchunk *c = a->head;
	while (c) {
		jchunk *next = c->next;
		free(c);
		c = next;
	}
	a->head = NULL;
}

static void *jarena_alloc(jarena *a, size_t size, size_t align) {
	jchunk *c = a->head;
	if (c) {
		size_t mask = align - 1u;
		size_t off = (c->used + mask) & ~mask;
		if (off + size <= c->cap) {
			c->used = off + size;
			return c->data + off;
		}
	}
	size_t cap = a->default_cap;
	if (size + align > cap) cap = size + align;
	jchunk *nc = malloc(sizeof(*nc) + cap);
	if (!nc) return NULL;
	nc->next = a->head;
	nc->cap = cap;
	size_t mask = align - 1u;
	size_t off = (0u + mask) & ~mask;
	nc->used = off + size;
	a->head = nc;
	return nc->data + off;
}

enum jtype {
	J_NULL = 0,
	J_BOOL,
	J_NUM,
	J_STR,
	J_ARR,
	J_OBJ
};

typedef struct jval jval;

typedef struct jpair {
	char *key;
	jval *val;
} jpair;

struct jval {
	enum jtype type;
	int bval;
	double nval;
	char *sval;
	jval **items;
	size_t count;
	jpair *pairs;
	size_t pair_count;
};

typedef struct jdoc {
	jarena arena;
	jval *root;
} jdoc;

static void jdoc_free(jdoc *d) {
	if (!d) return;
	jarena_free(&d->arena);
	d->root = NULL;
}

typedef struct jparser {
	const char *s;
	size_t len;
	size_t pos;
	int depth;
	jarena *arena;
} jparser;

static inline void jskip_ws(jparser *p) {
	const char *s = p->s;
	size_t pos = p->pos;
	size_t len = p->len;
	while (pos < len && EXT_WS[(unsigned char)s[pos]]) pos++;
	p->pos = pos;
}

static char *jparse_string_raw(jparser *p) {
	if (p->pos >= p->len || p->s[p->pos] != '"') return NULL;
	const char *s = p->s;
	size_t len = p->len;
	size_t start = ++p->pos;

	// Fast path: scan for closing quote without escapes and copy directly into arena.
	size_t scan = start;
	while (scan < len) {
		unsigned char c = (unsigned char)s[scan];
		if (c == '"') {
			size_t slen = scan - start;
			char *out = jarena_alloc(p->arena, slen + 1u, 1u);
			if (!out) return NULL;
			if (slen > 0) memcpy(out, s + start, slen);
			out[slen] = '\0';
			p->pos = scan + 1u;
			return out;
		}
		if (c == '\\') break;
		scan++;
	}
	if (scan >= len) return NULL;

	// Escaped string path: decode into stack buffer first, growing on heap only if > 255 bytes.
	char stack_buf[256];
	char *buf = stack_buf;
	size_t cap = sizeof(stack_buf);
	size_t out_len = scan - start;
	if (out_len + 2u > cap) {
		cap = out_len * 2u + 32u;
		buf = malloc(cap);
		if (!buf) return NULL;
	}
	if (out_len > 0) memcpy(buf, s + start, out_len);
	p->pos = scan;

	while (p->pos < len) {
		char c = s[p->pos++];
		if (c == '"') {
			char *out = jarena_alloc(p->arena, out_len + 1u, 1u);
			if (out) {
				memcpy(out, buf, out_len);
				out[out_len] = '\0';
			}
			if (buf != stack_buf) free(buf);
			return out;
		}
		if (c == '\\') {
			if (p->pos >= len) break;
			char e = s[p->pos++];
			switch (e) {
			case '"':
				c = '"';
				break;
			case '\\':
				c = '\\';
				break;
			case '/':
				c = '/';
				break;
			case 'b':
				c = '\b';
				break;
			case 'f':
				c = '\f';
				break;
			case 'n':
				c = '\n';
				break;
			case 'r':
				c = '\r';
				break;
			case 't':
				c = '\t';
				break;
			case 'u': {
				if (p->pos + 4 > len) {
					if (buf != stack_buf) free(buf);
					return NULL;
				}
				int h0 = EXT_HEX[(unsigned char)s[p->pos]];
				int h1 = EXT_HEX[(unsigned char)s[p->pos + 1]];
				int h2 = EXT_HEX[(unsigned char)s[p->pos + 2]];
				int h3 = EXT_HEX[(unsigned char)s[p->pos + 3]];
				p->pos += 4;
				if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) {
					c = '\0';
				} else {
					unsigned cp = (unsigned)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
					c = (cp < 0x80u) ? (char)cp : '?';
				}
				break;
			}
			default:
				c = e;
				break;
			}
		}
		if (out_len + 2u > cap) {
			size_t ncap = cap * 2u;
			char *nb = malloc(ncap);
			if (!nb) {
				if (buf != stack_buf) free(buf);
				return NULL;
			}
			memcpy(nb, buf, out_len);
			if (buf != stack_buf) free(buf);
			buf = nb;
			cap = ncap;
		}
		buf[out_len++] = c;
	}
	if (buf != stack_buf) free(buf);
	return NULL;
}

static inline jval *jalloc_val(jarena *a, enum jtype type) {
	jval *v = jarena_alloc(a, sizeof(*v), _Alignof(jval));
	if (!v) return NULL;
	v->type = type;
	v->bval = 0;
	v->nval = 0.0;
	v->sval = NULL;
	v->items = NULL;
	v->count = 0;
	v->pairs = NULL;
	v->pair_count = 0;
	return v;
}

static jval *jparse_value(jparser *p);

static jval *jparse_array(jparser *p) {
	p->pos++; // skip '['
	jval *v = jalloc_val(p->arena, J_ARR);
	if (!v) return NULL;
	jskip_ws(p);
	if (p->pos < p->len && p->s[p->pos] == ']') {
		p->pos++;
		return v;
	}

	jval *stack_items[16];
	jval **tmp = stack_items;
	size_t cap = 16;
	size_t count = 0;
	for (;;) {
		jskip_ws(p);
		jval *item = jparse_value(p);
		if (!item) {
			if (tmp != stack_items) free(tmp);
			return NULL;
		}
		if (count == cap) {
			size_t ncap = cap * 2u;
			jval **ni = malloc(ncap * sizeof(*ni));
			if (!ni) {
				if (tmp != stack_items) free(tmp);
				return NULL;
			}
			memcpy(ni, tmp, count * sizeof(*ni));
			if (tmp != stack_items) free(tmp);
			tmp = ni;
			cap = ncap;
		}
		tmp[count++] = item;
		jskip_ws(p);
		if (p->pos < p->len && p->s[p->pos] == ',') {
			p->pos++;
			continue;
		}
		if (p->pos < p->len && p->s[p->pos] == ']') {
			p->pos++;
			jval **arena_items = jarena_alloc(p->arena, count * sizeof(*arena_items), _Alignof(jval *));
			if (!arena_items) {
				if (tmp != stack_items) free(tmp);
				return NULL;
			}
			memcpy(arena_items, tmp, count * sizeof(*arena_items));
			if (tmp != stack_items) free(tmp);
			v->items = arena_items;
			v->count = count;
			return v;
		}
		if (tmp != stack_items) free(tmp);
		return NULL;
	}
}

static jval *jparse_object(jparser *p) {
	p->pos++; // skip '{'
	jval *v = jalloc_val(p->arena, J_OBJ);
	if (!v) return NULL;
	jskip_ws(p);
	if (p->pos < p->len && p->s[p->pos] == '}') {
		p->pos++;
		return v;
	}

	jpair stack_pairs[16];
	jpair *tmp = stack_pairs;
	size_t cap = 16;
	size_t count = 0;
	for (;;) {
		jskip_ws(p);
		char *key = jparse_string_raw(p);
		if (!key) {
			if (tmp != stack_pairs) free(tmp);
			return NULL;
		}
		jskip_ws(p);
		if (p->pos >= p->len || p->s[p->pos] != ':') {
			if (tmp != stack_pairs) free(tmp);
			return NULL;
		}
		p->pos++;
		jskip_ws(p);
		jval *val = jparse_value(p);
		if (!val) {
			if (tmp != stack_pairs) free(tmp);
			return NULL;
		}
		if (count == cap) {
			size_t ncap = cap * 2u;
			jpair *np = malloc(ncap * sizeof(*np));
			if (!np) {
				if (tmp != stack_pairs) free(tmp);
				return NULL;
			}
			memcpy(np, tmp, count * sizeof(*np));
			if (tmp != stack_pairs) free(tmp);
			tmp = np;
			cap = ncap;
		}
		tmp[count].key = key;
		tmp[count].val = val;
		count++;
		jskip_ws(p);
		if (p->pos < p->len && p->s[p->pos] == ',') {
			p->pos++;
			continue;
		}
		if (p->pos < p->len && p->s[p->pos] == '}') {
			p->pos++;
			jpair *arena_pairs = jarena_alloc(p->arena, count * sizeof(*arena_pairs), _Alignof(jpair));
			if (!arena_pairs) {
				if (tmp != stack_pairs) free(tmp);
				return NULL;
			}
			memcpy(arena_pairs, tmp, count * sizeof(*arena_pairs));
			if (tmp != stack_pairs) free(tmp);
			v->pairs = arena_pairs;
			v->pair_count = count;
			return v;
		}
		if (tmp != stack_pairs) free(tmp);
		return NULL;
	}
}

static jval *jparse_value(jparser *p) {
	if (++p->depth > 64) {
		p->depth--;
		return NULL;
	}
	jskip_ws(p);
	if (p->pos >= p->len) {
		p->depth--;
		return NULL;
	}
	char c = p->s[p->pos];
	jval *v = NULL;
	if (c == '{')
		v = jparse_object(p);
	else if (c == '[')
		v = jparse_array(p);
	else if (c == '"') {
		char *str = jparse_string_raw(p);
		if (str) {
			v = jalloc_val(p->arena, J_STR);
			if (v) v->sval = str;
		}
	} else if (c == 't' && p->pos + 4 <= p->len && memcmp(p->s + p->pos, "true", 4) == 0) {
		p->pos += 4;
		v = jalloc_val(p->arena, J_BOOL);
		if (v) v->bval = 1;
	} else if (c == 'f' && p->pos + 5 <= p->len && memcmp(p->s + p->pos, "false", 5) == 0) {
		p->pos += 5;
		v = jalloc_val(p->arena, J_BOOL);
		if (v) v->bval = 0;
	} else if (c == 'n' && p->pos + 4 <= p->len && memcmp(p->s + p->pos, "null", 4) == 0) {
		p->pos += 4;
		v = jalloc_val(p->arena, J_NULL);
	} else if ((unsigned char)(c - '0') <= 9u) {
		// Fast path for non-negative JSON integers (covers DNR ids, priorities, manifest_version).
		size_t q = p->pos;
		uint64_t uval = 0;
		size_t digits = 0;
		while (q < p->len && (unsigned char)(p->s[q] - '0') <= 9u && digits < 15u) {
			uval = uval * 10u + (uint64_t)(unsigned char)(p->s[q] - '0');
			q++;
			digits++;
		}
		if (digits > 0 && (q >= p->len || (p->s[q] != '.' && p->s[q] != 'e' && p->s[q] != 'E' &&
		                                    (unsigned char)(p->s[q] - '0') > 9u))) {
			p->pos = q;
			v = jalloc_val(p->arena, J_NUM);
			if (v) v->nval = (double)uval;
		} else {
			char *end = NULL;
			double d = strtod(p->s + p->pos, &end);
			if (end && end > p->s + p->pos) {
				p->pos = (size_t)(end - p->s);
				v = jalloc_val(p->arena, J_NUM);
				if (v) v->nval = d;
			}
		}
	} else if (c == '-') {
		char *end = NULL;
		double d = strtod(p->s + p->pos, &end);
		if (end && end > p->s + p->pos) {
			p->pos = (size_t)(end - p->s);
			v = jalloc_val(p->arena, J_NUM);
			if (v) v->nval = d;
		}
	}
	p->depth--;
	return v;
}

static int jparse_doc(const char *src, size_t len, jdoc *out) {
	jarena_init(&out->arena, len * 4u);
	jparser p = {.s = src, .len = len, .pos = 0, .depth = 0, .arena = &out->arena};
	out->root = jparse_value(&p);
	if (!out->root) {
		jarena_free(&out->arena);
		return -1;
	}
	return 0;
}

static const jval *jobj_get(const jval *obj, const char *key) {
	if (!obj || obj->type != J_OBJ || !key) return NULL;
	char k0 = key[0];
	for (size_t i = 0; i < obj->pair_count; i++) {
		if (obj->pairs[i].key[0] == k0 && strcmp(obj->pairs[i].key, key) == 0) return obj->pairs[i].val;
	}
	return NULL;
}

static const char *jstr(const jval *v) {
	return (v && v->type == J_STR) ? v->sval : NULL;
}

// ---- Fast host extraction (returns host length inline) ----------------------------------------

static int ext_extract_host_len(const char *url, char *out, size_t cap, size_t *len_out) {
	if (!url || !out || cap == 0) return -1;
	const char *sep = NULL;
	if (memcmp(url, "https://", 8) == 0) {
		sep = url + 5;
	} else if (memcmp(url, "http://", 7) == 0) {
		sep = url + 4;
	} else if (EXT_LOWER[(unsigned char)url[0]] == 'h' && EXT_LOWER[(unsigned char)url[1]] == 't' &&
	           EXT_LOWER[(unsigned char)url[2]] == 't' && EXT_LOWER[(unsigned char)url[3]] == 'p') {
		if (url[4] == ':' && url[5] == '/' && url[6] == '/')
			sep = url + 4;
		else if (EXT_LOWER[(unsigned char)url[4]] == 's' && url[5] == ':' && url[6] == '/' && url[7] == '/')
			sep = url + 5;
	}
	if (!sep) {
		sep = strstr(url, "://");
		if (!sep) return -1;
	}
	const char *p = sep + 3;
	const char *scan = p;
	const char *colon = NULL;
	for (;;) {
		unsigned char c = (unsigned char)*scan;
		if (c == '\0' || c == '/' || c == '?' || c == '#') break;
		if (c == '@') {
			p = scan + 1;
			colon = NULL;
		} else if (c == ':' && !colon) {
			colon = scan;
		}
		scan++;
	}
	if (p == scan) return -1;
	const char *end = scan;
	if (*p == '[') {
		const char *rb = memchr(p, ']', (size_t)(end - p));
		if (!rb) return -1;
		end = rb + 1;
	} else if (colon && colon >= p) {
		end = colon;
	}
	size_t hlen = (size_t)(end - p);
	while (hlen > 0 && p[hlen - 1] == '.') hlen--;
	if (hlen == 0 || hlen + 1u > cap) return -1;
	for (size_t i = 0; i < hlen; i++) {
		out[i] = (char)EXT_LOWER[(unsigned char)p[i]];
	}
	out[hlen] = '\0';
	*len_out = hlen;
	return 0;
}

// ---- Per-bucket DNR hash index (domain suffix hash + required literal prefilter) --------------

typedef struct dnr_hash_slot {
	uint64_t hash;
	const char *key;
	uint32_t head; // 1-based index into entries[]
	uint16_t key_len;
	uint8_t used;
} dnr_hash_slot;

typedef struct dnr_idx_entry {
	uint32_t rule_idx;
	uint32_t next; // 1-based index into entries[]
	uint32_t resource_types_mask;
	uint32_t excluded_resource_types_mask;
	uint32_t request_methods_mask;
	uint8_t is_pure_fast;
} dnr_idx_entry;

typedef struct dnr_other_entry {
	uint32_t rule_idx;
	uint8_t lit_len;
	char lit[HW_EXT_DNR_LIT_MAX + 1];
} dnr_other_entry;

typedef struct dnr_index {
	dnr_hash_slot *slots;
	size_t slot_mask;
	dnr_idx_entry *entries;
	size_t entry_count;
	dnr_other_entry *others;
	size_t other_count;
	char *dom_pool;
	size_t rule_count;
	uint64_t dot_mask;
	uint16_t min_dom_len;
	uint16_t max_dom_len;
	uint8_t dot_mask_overflow;
} dnr_index;

static void dnr_index_free(dnr_index *idx) {
	if (!idx) return;
	free(idx->slots);
	free(idx->entries);
	free(idx->others);
	free(idx->dom_pool);
	free(idx);
}

static inline int is_domain_ch(unsigned char ch) {
	return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-';
}

// Strictly match `^https?://([a-zA-Z0-9-]+\.)*<domain>(/|$)` (and equivalent anchored forms)
// so matching can hash-index regex domain rules and run regexec() only on candidate hits.
static int extract_regex_domain(const char *re, char out[HW_EXT_MAX_DOMAIN_LEN], size_t *len_out) {
	if (!re || re[0] != '^') return 0;
	const char *p = re + 1;
	if (EXT_LOWER[(unsigned char)p[0]] != 'h' || EXT_LOWER[(unsigned char)p[1]] != 't' ||
	    EXT_LOWER[(unsigned char)p[2]] != 't' || EXT_LOWER[(unsigned char)p[3]] != 'p') {
		return 0;
	}
	p += 4;
	if (EXT_LOWER[(unsigned char)*p] == 's') p++;
	if (*p == '?') p++;
	if (p[0] != ':' || p[1] != '/' || p[2] != '/') return 0;
	p += 3;

	// Require exact optional subdomain prefix `([a-z0-9-]+\.)*` (or with A-Z).
	static const char sub1[] = "([a-z0-9-]+\\.)*";
	static const char sub2[] = "([a-zA-Z0-9-]+\\.)*";
	static const char sub3[] = "([A-Za-z0-9-]+\\.)*";
	if (memcmp(p, sub1, sizeof(sub1) - 1u) == 0)
		p += sizeof(sub1) - 1u;
	else if (memcmp(p, sub2, sizeof(sub2) - 1u) == 0)
		p += sizeof(sub2) - 1u;
	else if (memcmp(p, sub3, sizeof(sub3) - 1u) == 0)
		p += sizeof(sub3) - 1u;
	else
		return 0;

	size_t len = 0;
	unsigned char prev = 0;
	while (*p) {
		if (*p == '\\' && p[1] == '.') {
			if (len == 0 || prev == '.' || len + 1u >= HW_EXT_MAX_DOMAIN_LEN) return 0;
			out[len++] = '.';
			prev = '.';
			p += 2;
		} else if (is_domain_ch((unsigned char)*p)) {
			if (len + 1u >= HW_EXT_MAX_DOMAIN_LEN) return 0;
			out[len++] = (char)EXT_LOWER[(unsigned char)*p];
			prev = (unsigned char)*p;
			p++;
		} else {
			break;
		}
	}
	if (len == 0 || prev == '.') return 0;
	if (strcmp(p, "(/|$)") != 0 && strcmp(p, "($|/)") != 0 && strcmp(p, "([^A-Za-z0-9_.%-]|$)") != 0 &&
	    strcmp(p, "$") != 0) {
		return 0;
	}
	out[len] = '\0';
	*len_out = len;
	return 1;
}

// Extract the longest guaranteed literal substring (len >= 3, lowercased) from a regex without
// top-level alternation. Zero false negatives: if absent in URL, regexec() cannot match.
static uint8_t extract_regex_literal(const char *re, char out[HW_EXT_DNR_LIT_MAX + 1]) {
	if (!re || !*re) return 0;
	int pdepth = 0;
	int in_class = 0;
	char cur[HW_EXT_DNR_LIT_MAX + 1];
	size_t cur_len = 0;
	char best[HW_EXT_DNR_LIT_MAX + 1];
	size_t best_len = 0;

	for (const char *p = re; *p; p++) {
		char c = *p;
		if (in_class) {
			if (c == '\\' && p[1])
				p++;
			else if (c == ']')
				in_class = 0;
			continue;
		}
		if (c == '\\' && p[1]) {
			char n = p[1];
			p++;
			if (pdepth == 0) {
				int is_lit = (n == '.' || n == '/' || n == ':' || n == '?' || n == '&' || n == '=' || n == '_' ||
				              n == '-' || n == '+' || n == '*' || n == '^' || n == '$' || n == '(' || n == ')' ||
				              n == '[' || n == ']' || n == '|');
				if (is_lit) {
					char next = p[1];
					if (next == '*' || next == '?' || (next == '{' && p[2] == '0')) {
						if (cur_len > best_len) {
							memcpy(best, cur, cur_len);
							best_len = cur_len;
						}
						cur_len = 0;
					} else if (cur_len < HW_EXT_DNR_LIT_MAX) {
						cur[cur_len++] = (char)EXT_LOWER[(unsigned char)n];
					}
					continue;
				}
				if (cur_len > best_len) {
					memcpy(best, cur, cur_len);
					best_len = cur_len;
				}
				cur_len = 0;
			}
			continue;
		}
		if (c == '[') {
			in_class = 1;
			if (pdepth == 0) {
				if (cur_len > best_len) {
					memcpy(best, cur, cur_len);
					best_len = cur_len;
				}
				cur_len = 0;
			}
			continue;
		}
		if (c == '(') {
			if (pdepth == 0) {
				if (cur_len > best_len) {
					memcpy(best, cur, cur_len);
					best_len = cur_len;
				}
				cur_len = 0;
			}
			pdepth++;
			continue;
		}
		if (c == ')') {
			if (pdepth > 0) pdepth--;
			continue;
		}
		if (pdepth > 0) continue;
		if (c == '|') return 0; // Top-level alternation: bail out to avoid false negatives.
		if (c == '.' || c == '^' || c == '$' || c == '*' || c == '+' || c == '?' || c == '{' || c == '}') {
			if (cur_len > best_len) {
				memcpy(best, cur, cur_len);
				best_len = cur_len;
			}
			cur_len = 0;
			continue;
		}
		char next = p[1];
		if (next == '*' || next == '?' || (next == '{' && p[2] == '0')) {
			if (cur_len > best_len) {
				memcpy(best, cur, cur_len);
				best_len = cur_len;
			}
			cur_len = 0;
			continue;
		}
		if (cur_len < HW_EXT_DNR_LIT_MAX) cur[cur_len++] = (char)EXT_LOWER[(unsigned char)c];
	}
	if (cur_len > best_len) {
		memcpy(best, cur, cur_len);
		best_len = cur_len;
	}
	if (best_len < 3u) return 0;
	memcpy(out, best, best_len);
	out[best_len] = '\0';
	return (uint8_t)best_len;
}

static inline int url_icontains(const char *url, const char *lit_low, size_t lit_len) {
	unsigned char f_lo = (unsigned char)lit_low[0];
	unsigned char f_hi = (f_lo >= 'a' && f_lo <= 'z') ? (unsigned char)(f_lo - ('a' - 'A')) : f_lo;
	for (const char *p = url; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c != f_lo && c != f_hi) continue;
		size_t j = 1;
		while (j < lit_len && p[j] && EXT_LOWER[(unsigned char)p[j]] == (unsigned char)lit_low[j]) j++;
		if (j == lit_len) return 1;
	}
	return 0;
}

static inline int rule_is_pure_fast(const hw_ext_compiled_rule *cr) {
	const hw_ext_dnr_rule *r = &cr->spec;
	return cr->has_fast_domain && !cr->has_regex_re && r->request_domain_count == 0 &&
	       r->excluded_request_domain_count == 0 && r->initiator_domain_count == 0 &&
	       r->excluded_initiator_domain_count == 0;
}

static dnr_index *dnr_index_build(const hw_ext_compiled_rule *rules, size_t count, size_t min_count) {
	if (!rules || count < min_count) return NULL;

	dnr_index *idx = calloc(1, sizeof(*idx));
	if (!idx) return NULL;
	idx->rule_count = count;
	idx->min_dom_len = UINT16_MAX;

	// First pass: count indexed domain entries, other entries, and regex-domain pool bytes.
	size_t dom_count = 0;
	size_t other_count = 0;
	size_t pool_need = 0;
	char tmp_dom[HW_EXT_MAX_DOMAIN_LEN];
	size_t tmp_len = 0;

	for (size_t i = 0; i < count; i++) {
		const hw_ext_compiled_rule *cr = &rules[i];
		if (cr->has_fast_domain) {
			dom_count++;
		} else if (!cr->has_url_re && cr->has_regex_re &&
		           extract_regex_domain(cr->spec.regex_filter, tmp_dom, &tmp_len)) {
			dom_count++;
			pool_need += tmp_len + 1u;
		} else {
			other_count++;
		}
	}

	if (dom_count > 0) {
		size_t slot_cap = 16u;
		while (slot_cap < dom_count * 2u) slot_cap *= 2u;
		idx->slots = calloc(slot_cap, sizeof(*idx->slots));
		idx->entries = malloc(dom_count * sizeof(*idx->entries));
		if (pool_need > 0) idx->dom_pool = malloc(pool_need);
		if (!idx->slots || !idx->entries || (pool_need > 0 && !idx->dom_pool)) {
			dnr_index_free(idx);
			return NULL;
		}
		idx->slot_mask = slot_cap - 1u;
	}
	if (other_count > 0) {
		idx->others = malloc(other_count * sizeof(*idx->others));
		if (!idx->others) {
			dnr_index_free(idx);
			return NULL;
		}
	}

	// Build others in ascending rule_idx order.
	size_t oi = 0;
	for (size_t i = 0; i < count; i++) {
		const hw_ext_compiled_rule *cr = &rules[i];
		if (cr->has_fast_domain) continue;
		if (!cr->has_url_re && cr->has_regex_re && extract_regex_domain(cr->spec.regex_filter, tmp_dom, &tmp_len)) {
			continue;
		}
		idx->others[oi].rule_idx = (uint32_t)i;
		idx->others[oi].lit_len = 0;
		idx->others[oi].lit[0] = '\0';
		if (!cr->has_url_re && cr->has_regex_re) {
			idx->others[oi].lit_len = extract_regex_literal(cr->spec.regex_filter, idx->others[oi].lit);
		}
		oi++;
	}
	idx->other_count = oi;

	// Insert domain rules in DESCENDING rule_idx order so each slot's chain is ASCENDING.
	size_t ei = 0;
	size_t pool_off = 0;
	for (size_t i = count; i-- > 0;) {
		const hw_ext_compiled_rule *cr = &rules[i];
		const char *key = NULL;
		size_t klen = 0;
		uint8_t pure = 0;
		if (cr->has_fast_domain) {
			key = cr->fast_domain;
			klen = cr->fast_domain_len;
			pure = (uint8_t)rule_is_pure_fast(cr);
		} else if (!cr->has_url_re && cr->has_regex_re &&
		           extract_regex_domain(cr->spec.regex_filter, tmp_dom, &tmp_len)) {
			memcpy(idx->dom_pool + pool_off, tmp_dom, tmp_len + 1u);
			key = idx->dom_pool + pool_off;
			klen = tmp_len;
			pool_off += tmp_len + 1u;
		} else {
			continue;
		}

		unsigned dots = 0;
		for (size_t k = 0; k < klen; k++) {
			if (key[k] == '.') dots++;
		}
		if (dots < 64u)
			idx->dot_mask |= (1ULL << dots);
		else
			idx->dot_mask_overflow = 1;
		if (klen < idx->min_dom_len) idx->min_dom_len = (uint16_t)klen;
		if (klen > idx->max_dom_len) idx->max_dom_len = (uint16_t)klen;

		uint64_t h = dnr_hash_rev(key, klen);
		size_t pos = (size_t)h & idx->slot_mask;
		for (;;) {
			dnr_hash_slot *s = &idx->slots[pos];
			if (!s->used) {
				s->used = 1;
				s->hash = h;
				s->key = key;
				s->key_len = (uint16_t)klen;
				s->head = 0;
				break;
			}
			if (s->hash == h && s->key_len == klen && memcmp(s->key, key, klen) == 0) break;
			pos = (pos + 1u) & idx->slot_mask;
		}
		idx->entries[ei].rule_idx = (uint32_t)i;
		idx->entries[ei].next = idx->slots[pos].head;
		idx->entries[ei].resource_types_mask = cr->spec.resource_types_mask;
		idx->entries[ei].excluded_resource_types_mask = cr->spec.excluded_resource_types_mask;
		idx->entries[ei].request_methods_mask = cr->spec.request_methods_mask;
		idx->entries[ei].is_pure_fast = pure;
		idx->slots[pos].head = (uint32_t)(ei + 1u);
		ei++;
	}
	idx->entry_count = ei;
	return idx;
}

static inline void dnr_probe_slot(const dnr_index *idx, const hw_ext_compiled_rule *rules, const char *sub, size_t slen,
                                  uint64_t h, const char *url, const char *host, const char *initiator_host,
                                  uint32_t method_mask, uint32_t resource_type, size_t *best_idx) {
	size_t pos = (size_t)h & idx->slot_mask;
	for (;;) {
		const dnr_hash_slot *s = &idx->slots[pos];
		if (!s->used) return;
		if (s->hash == h && s->key_len == slen && memcmp(s->key, sub, slen) == 0) {
			uint32_t cur = s->head;
			while (cur != 0) {
				const dnr_idx_entry *e = &idx->entries[cur - 1u];
				if (e->rule_idx >= *best_idx) return; // Chain is sorted ascending by rule_idx.
				if ((e->resource_types_mask == 0 || (resource_type & e->resource_types_mask) != 0) &&
				    (e->excluded_resource_types_mask == 0 || (resource_type & e->excluded_resource_types_mask) == 0) &&
				    (e->request_methods_mask == 0 || (method_mask & e->request_methods_mask) != 0)) {
					if (e->is_pure_fast || hw_ext_dnr_rule_matches_ex(&rules[e->rule_idx], url, host, initiator_host,
					                                                  method_mask, resource_type)) {
						*best_idx = e->rule_idx;
						return;
					}
				}
				cur = e->next;
			}
			return;
		}
		pos = (pos + 1u) & idx->slot_mask;
	}
}

static const hw_ext_dnr_rule *eval_dnr_bucket(const hw_ext_compiled_rule *rules, size_t count, const dnr_index *idx,
                                              const char *url, const char *host, size_t host_len,
                                              const char *initiator_host, uint32_t method_mask, uint32_t resource_type,
                                              const hw_ext_dnr_rule *ceil_spec) {
	if (count == 0) return NULL;
	if (!idx) {
		for (size_t i = 0; i < count; i++) {
			const hw_ext_dnr_rule *cand = &rules[i].spec;
			if (ceil_spec && hw_ext_dnr_rule_cmp(cand, ceil_spec) >= 0) break;
			if (hw_ext_dnr_rule_matches_ex(&rules[i], url, host, initiator_host, method_mask, resource_type)) {
				return cand;
			}
		}
		return NULL;
	}

	size_t best_idx = count;
	// If a higher-precedence winner already exists from an earlier bucket, clamp search ceiling.
	if (ceil_spec && hw_ext_dnr_rule_cmp(&rules[0].spec, ceil_spec) >= 0) return NULL;

	// Probe suffix labels of lowercased host in a single backward hash pass,
	// skipping lengths and dot counts absent from this bucket's domain index.
	if (idx->slots && host_len >= idx->min_dom_len) {
		uint64_t h = 14695981039346656037ULL;
		unsigned dots = 0;
		size_t min_len = idx->min_dom_len;
		size_t max_len = idx->max_dom_len;
		uint64_t dmask = idx->dot_mask;
		int overflow = idx->dot_mask_overflow;
		int check_full = 1;
		for (size_t i = host_len; i > 0; i--) {
			unsigned char c = (unsigned char)host[i - 1u];
			if (c == '.') {
				size_t slen = host_len - i;
				if (slen > max_len) {
					check_full = 0;
					break;
				}
				if (slen >= min_len && (overflow || dots >= 64u || (dmask & (1ULL << dots)))) {
					dnr_probe_slot(idx, rules, host + i, slen, h, url, host, initiator_host, method_mask,
					               resource_type, &best_idx);
					if (best_idx == 0) return &rules[0].spec;
				}
				if (slen == max_len) {
					check_full = 0;
					break;
				}
				dots++;
			}
			h ^= c;
			h *= 1099511628211ULL;
		}
		if (check_full && host_len <= max_len && (overflow || dots >= 64u || (dmask & (1ULL << dots)))) {
			dnr_probe_slot(idx, rules, host, host_len, h, url, host, initiator_host, method_mask, resource_type,
			               &best_idx);
			if (best_idx == 0) return &rules[0].spec;
		}
	}

	// Scan non-domain rules strictly ahead of current best_idx.
	for (size_t i = 0; i < idx->other_count; i++) {
		const dnr_other_entry *oe = &idx->others[i];
		if (oe->rule_idx >= best_idx) break;
		const hw_ext_dnr_rule *cand = &rules[oe->rule_idx].spec;
		if (ceil_spec && hw_ext_dnr_rule_cmp(cand, ceil_spec) >= 0) break;
		if (oe->lit_len > 0 && !url_icontains(url, oe->lit, oe->lit_len)) continue;
		if (hw_ext_dnr_rule_matches_ex(&rules[oe->rule_idx], url, host, initiator_host, method_mask, resource_type)) {
			best_idx = oe->rule_idx;
			break;
		}
	}

	if (best_idx < count) {
		const hw_ext_dnr_rule *cand = &rules[best_idx].spec;
		if (ceil_spec && hw_ext_dnr_rule_cmp(cand, ceil_spec) >= 0) return NULL;
		return cand;
	}
	return NULL;
}

// ---- Storage / alarm / extension structs ------------------------------------------------------

typedef struct kv_entry {
	uint64_t hash;
	size_t klen;
	size_t vlen;
	char key[HW_EXT_MAX_STORAGE_KEY];
	char *val;
} kv_entry;

typedef struct storage_bag {
	kv_entry *entries;
	size_t count;
	size_t cap;
} storage_bag;

static void storage_bag_free(storage_bag *b) {
	for (size_t i = 0; i < b->count; i++) free(b->entries[i].val);
	free(b->entries);
	b->entries = NULL;
	b->count = 0;
	b->cap = 0;
}

static int storage_bag_set_prev(storage_bag *b, const char *key, const char *val, char **old_out, int *changed_out) {
	if (old_out) *old_out = NULL;
	if (changed_out) *changed_out = 0;
	if (!key || !*key || !val) return -1;
	size_t klen = strlen(key);
	if (klen >= HW_EXT_MAX_STORAGE_KEY) return -1;
	size_t vlen = strlen(val);
	uint64_t h = ext_fnv1a(key, klen);
	for (size_t i = 0; i < b->count; i++) {
		if (b->entries[i].hash == h && b->entries[i].klen == klen && memcmp(b->entries[i].key, key, klen) == 0) {
			if (b->entries[i].vlen == vlen && memcmp(b->entries[i].val, val, vlen) == 0) {
				return 0;
			}
			char *copy = malloc(vlen + 1u);
			if (!copy) return -1;
			memcpy(copy, val, vlen + 1u);
			if (old_out)
				*old_out = b->entries[i].val;
			else
				free(b->entries[i].val);
			b->entries[i].val = copy;
			b->entries[i].vlen = vlen;
			if (changed_out) *changed_out = 1;
			return 0;
		}
	}
	char *copy = malloc(vlen + 1u);
	if (!copy) return -1;
	memcpy(copy, val, vlen + 1u);
	if (b->count == b->cap) {
		size_t ncap = b->cap ? b->cap * 2u : 8u;
		kv_entry *ne = realloc(b->entries, ncap * sizeof(*ne));
		if (!ne) {
			free(copy);
			return -1;
		}
		b->entries = ne;
		b->cap = ncap;
	}
	b->entries[b->count].hash = h;
	b->entries[b->count].klen = klen;
	b->entries[b->count].vlen = vlen;
	memcpy(b->entries[b->count].key, key, klen + 1u);
	b->entries[b->count].val = copy;
	b->count++;
	if (changed_out) *changed_out = 1;
	return 0;
}

static int storage_bag_get(const storage_bag *b, const char *key, char *out, size_t cap) {
	if (!key || !out || cap == 0) return -1;
	size_t klen = strlen(key);
	uint64_t h = ext_fnv1a(key, klen);
	for (size_t i = 0; i < b->count; i++) {
		if (b->entries[i].hash == h && b->entries[i].klen == klen && memcmp(b->entries[i].key, key, klen) == 0) {
			size_t len = b->entries[i].vlen;
			if (len + 1u > cap) return -1;
			memcpy(out, b->entries[i].val, len + 1u);
			return 1;
		}
	}
	return 0;
}

static int storage_bag_remove_prev(storage_bag *b, const char *key, char **old_out) {
	if (old_out) *old_out = NULL;
	if (!key) return -1;
	size_t klen = strlen(key);
	uint64_t h = ext_fnv1a(key, klen);
	for (size_t i = 0; i < b->count; i++) {
		if (b->entries[i].hash == h && b->entries[i].klen == klen && memcmp(b->entries[i].key, key, klen) == 0) {
			if (old_out)
				*old_out = b->entries[i].val;
			else
				free(b->entries[i].val);
			b->entries[i] = b->entries[--b->count];
			return 0;
		}
	}
	return 0;
}

typedef struct hw_ext_entry {
	hw_ext_manifest manifest;
	size_t id_len;
	size_t name_len;
	hw_ext_compiled_rule *static_rules;
	size_t static_count;
	size_t static_cap;
	dnr_index *static_idx;
	hw_ext_compiled_rule *dynamic_rules;
	size_t dynamic_count;
	size_t dynamic_cap;
	dnr_index *dynamic_idx;
	hw_ext_compiled_rule *session_rules;
	size_t session_count;
	size_t session_cap;
	dnr_index *session_idx;
	storage_bag storage[4]; // local, sync, session, managed
	hw_ext_alarm alarms[HW_EXT_MAX_ALARMS_PER_EXT];
	size_t alarm_count;
	uint64_t virtual_now_ms;
	void *js_ctx;
	_Atomic int refcount;
	int uninstalled;
} hw_ext_entry;

// Cache-line-padded striped rwlocks eliminate reader cache-line bouncing on multi-core lookups.
typedef struct ext_rw_stripe {
	_Alignas(64) pthread_rwlock_t lock;
} ext_rw_stripe;

struct hw_ext_registry {
	ext_rw_stripe stripes[HW_EXT_RW_STRIPES];
	hw_ext_entry *exts[HW_EXT_MAX_EXTENSIONS];
	size_t count;
	hw_ext_js_backend js;
	int has_js;
	hw_ext_webrequest_hook wr_hook;
	void *wr_ud;
	hw_ext_alarm_cb alarm_cb;
	void *alarm_ud;
	hw_ext_storage_on_changed_cb storage_cb;
	void *storage_ud;
};

static _Atomic unsigned g_ext_stripe_gen = 0;
static _Thread_local unsigned t_ext_stripe_idx = HW_EXT_RW_STRIPES;

static inline unsigned ext_stripe_id(void) {
	unsigned s = t_ext_stripe_idx;
	if (s >= HW_EXT_RW_STRIPES) {
		s = atomic_fetch_add_explicit(&g_ext_stripe_gen, 1u, memory_order_relaxed) & (HW_EXT_RW_STRIPES - 1u);
		t_ext_stripe_idx = s;
	}
	return s;
}

static inline void ext_rdlock(const hw_ext_registry *reg) {
	pthread_rwlock_rdlock(&((hw_ext_registry *)reg)->stripes[ext_stripe_id()].lock);
}

static inline void ext_rdunlock(const hw_ext_registry *reg) {
	pthread_rwlock_unlock(&((hw_ext_registry *)reg)->stripes[ext_stripe_id()].lock);
}

static inline void ext_wrlock(hw_ext_registry *reg) {
	for (unsigned i = 0; i < HW_EXT_RW_STRIPES; i++) {
		pthread_rwlock_wrlock(&reg->stripes[i].lock);
	}
}

static inline void ext_wrunlock(hw_ext_registry *reg) {
	for (unsigned i = HW_EXT_RW_STRIPES; i-- > 0;) {
		pthread_rwlock_unlock(&reg->stripes[i].lock);
	}
}

static pthread_mutex_t g_ext_reg_mu = PTHREAD_MUTEX_INITIALIZER;
static hw_ext_registry *g_ext_reg = NULL;

static int read_file_all(const char *path, uint8_t **out, size_t *len_out) {
	FILE *fp = fopen(path, "rb");
	if (!fp) return -1;
	if (fseek(fp, 0, SEEK_END) != 0) {
		fclose(fp);
		return -1;
	}
	long sz = ftell(fp);
	if (sz < 0 || sz > 16 * 1024 * 1024) {
		fclose(fp);
		return -1;
	}
	if (fseek(fp, 0, SEEK_SET) != 0) {
		fclose(fp);
		return -1;
	}
	uint8_t *buf = malloc((size_t)sz + 1u);
	if (!buf) {
		fclose(fp);
		return -1;
	}
	size_t n = sz > 0 ? fread(buf, 1, (size_t)sz, fp) : 0;
	fclose(fp);
	if (n != (size_t)sz) {
		free(buf);
		return -1;
	}
	buf[n] = '\0';
	*out = buf;
	*len_out = n;
	return 0;
}

static int safe_join_path(const char *root, const char *rel, char *out, size_t cap) {
	if (!root || !rel || !*rel || rel[0] == '/') return -1;
	// Reject any '..' path component to keep extension resource reads sandboxed.
	const char *p = rel;
	while (*p) {
		const char *slash = strchr(p, '/');
		size_t seglen = slash ? (size_t)(slash - p) : strlen(p);
		if (seglen == 2 && p[0] == '.' && p[1] == '.') return -1;
		if (!slash) break;
		p = slash + 1;
	}
	int n = snprintf(out, cap, "%s/%s", root, rel);
	if (n < 0 || (size_t)n >= cap) return -1;
	return 0;
}

static void ext_entry_free(hw_ext_entry *e, const hw_ext_js_backend *js, int has_js) {
	if (!e) return;
	if (has_js && js->destroy_ext && e->js_ctx) {
		js->destroy_ext(e->js_ctx, js->backend_ud);
		e->js_ctx = NULL;
	}
	dnr_index_free(e->static_idx);
	dnr_index_free(e->dynamic_idx);
	dnr_index_free(e->session_idx);
	for (size_t i = 0; i < e->static_count; i++) hw_ext_dnr_free_compiled_rule(&e->static_rules[i]);
	free(e->static_rules);
	for (size_t i = 0; i < e->dynamic_count; i++) hw_ext_dnr_free_compiled_rule(&e->dynamic_rules[i]);
	free(e->dynamic_rules);
	for (size_t i = 0; i < e->session_count; i++) hw_ext_dnr_free_compiled_rule(&e->session_rules[i]);
	free(e->session_rules);
	for (int a = 0; a < 4; a++) storage_bag_free(&e->storage[a]);
	free(e);
}

static void ext_entry_release(hw_ext_entry *e, const hw_ext_js_backend *js, int has_js) {
	if (!e) return;
	if (atomic_fetch_sub_explicit(&e->refcount, 1, memory_order_acq_rel) == 1) {
		ext_entry_free(e, js, has_js);
	}
}

static inline hw_ext_entry *find_entry_locked(const hw_ext_registry *reg, const char *ext_id) {
	if (!ext_id || reg->count == 0) return NULL;
	char c0 = ext_id[0];
	if (reg->count == 1) {
		hw_ext_entry *e = reg->exts[0];
		return (e->manifest.id[0] == c0 && strcmp(e->manifest.id, ext_id) == 0) ? e : NULL;
	}
	for (size_t i = 0; i < reg->count; i++) {
		hw_ext_entry *e = reg->exts[i];
		if (e->manifest.id[0] == c0 && strcmp(e->manifest.id, ext_id) == 0) return e;
	}
	return NULL;
}

static enum hw_ext_dnr_action_type parse_action_type(const char *s) {
	if (!s) return HW_EXT_DNR_NONE;
	switch (s[0]) {
	case 'a':
		if (strcmp(s, "allow") == 0) return HW_EXT_DNR_ALLOW;
		if (strcmp(s, "allowAllRequests") == 0) return HW_EXT_DNR_ALLOW_ALL_REQUESTS;
		return HW_EXT_DNR_NONE;
	case 'b':
		return strcmp(s, "block") == 0 ? HW_EXT_DNR_BLOCK : HW_EXT_DNR_NONE;
	case 'u':
		return strcmp(s, "upgradeScheme") == 0 ? HW_EXT_DNR_UPGRADE_SCHEME : HW_EXT_DNR_NONE;
	case 'r':
		return strcmp(s, "redirect") == 0 ? HW_EXT_DNR_REDIRECT : HW_EXT_DNR_NONE;
	case 'm':
		return strcmp(s, "modifyHeaders") == 0 ? HW_EXT_DNR_MODIFY_HEADERS : HW_EXT_DNR_NONE;
	default:
		return HW_EXT_DNR_NONE;
	}
}

static int compiled_rule_qsort_cmp(const void *pa, const void *pb) {
	const hw_ext_compiled_rule *a = pa;
	const hw_ext_compiled_rule *b = pb;
	int c = hw_ext_dnr_rule_cmp(&a->spec, &b->spec);
	if (c != 0) return c;
	if (a->spec.id != b->spec.id) return (a->spec.id < b->spec.id) ? -1 : 1;
	return 0;
}

static int push_compiled_rule(hw_ext_compiled_rule **arr, size_t *count, size_t *cap, const hw_ext_dnr_rule *spec,
                              char *err, size_t err_cap) {
	hw_ext_compiled_rule cr;
	if (hw_ext_dnr_compile_rule(spec, &cr, err, err_cap) != 0) return -1;
	if (*count == *cap) {
		size_t ncap = *cap ? (*cap * 2u) : 16u;
		hw_ext_compiled_rule *na = realloc(*arr, ncap * sizeof(*na));
		if (!na) {
			hw_ext_dnr_free_compiled_rule(&cr);
			if (err && err_cap) snprintf(err, err_cap, "out of memory");
			return -1;
		}
		*arr = na;
		*cap = ncap;
	}
	(*arr)[(*count)++] = cr;
	return 0;
}

static int insert_compiled_rule_sorted(hw_ext_compiled_rule **arr, size_t *count, size_t *cap,
                                       const hw_ext_compiled_rule *cr, char *err, size_t err_cap) {
	if (*count == *cap) {
		size_t ncap = *cap ? (*cap * 2u) : 16u;
		hw_ext_compiled_rule *na = realloc(*arr, ncap * sizeof(*na));
		if (!na) {
			if (err && err_cap) snprintf(err, err_cap, "out of memory");
			return -1;
		}
		*arr = na;
		*cap = ncap;
	}
	size_t lo = 0, hi = *count;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2u;
		// Place after equal-precedence rules so same-priority appends avoid shifting.
		if (hw_ext_dnr_rule_cmp(&(*arr)[mid].spec, &cr->spec) <= 0)
			lo = mid + 1u;
		else
			hi = mid;
	}
	if (lo < *count) {
		memmove(&(*arr)[lo + 1u], &(*arr)[lo], (*count - lo) * sizeof(**arr));
	}
	(*arr)[lo] = *cr;
	(*count)++;
	return 0;
}

static int remove_compiled_rule_sorted(hw_ext_compiled_rule *arr, size_t *count, int32_t rule_id) {
	for (size_t i = 0; i < *count; i++) {
		if (arr[i].spec.id == rule_id) {
			hw_ext_dnr_free_compiled_rule(&arr[i]);
			if (i + 1u < *count) {
				memmove(&arr[i], &arr[i + 1u], (*count - i - 1u) * sizeof(*arr));
			}
			(*count)--;
			return 0;
		}
	}
	return -1;
}

static void rebuild_mutable_index(dnr_index **idx_slot, const hw_ext_compiled_rule *rules, size_t count) {
	dnr_index_free(*idx_slot);
	*idx_slot = dnr_index_build(rules, count, HW_EXT_DNR_IDX_MIN_MUTABLE);
}

static int load_dnr_ruleset_file(hw_ext_entry *e, const char *rel_path, char *err, size_t err_cap) {
	char full[HW_EXT_MAX_PATH * 2];
	if (safe_join_path(e->manifest.root_dir, rel_path, full, sizeof(full)) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "invalid DNR rule path: %s", rel_path);
		return -1;
	}
	uint8_t *raw = NULL;
	size_t raw_len = 0;
	if (read_file_all(full, &raw, &raw_len) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "failed reading DNR rule file: %s", rel_path);
		return -1;
	}
	jdoc doc;
	int prc = jparse_doc((const char *)raw, raw_len, &doc);
	free(raw);
	if (prc != 0 || !doc.root || doc.root->type != J_ARR) {
		if (prc == 0) jdoc_free(&doc);
		if (err && err_cap) snprintf(err, err_cap, "DNR rule file must be a JSON array: %s", rel_path);
		return -1;
	}

	const jval *root = doc.root;
	for (size_t i = 0; i < root->count; i++) {
		const jval *rj = root->items[i];
		if (!rj || rj->type != J_OBJ) continue;
		hw_ext_dnr_rule spec;
		memset(&spec, 0, sizeof(spec));
		spec.priority = 1;

		const jval *idv = jobj_get(rj, "id");
		if (idv && idv->type == J_NUM) spec.id = (int32_t)idv->nval;
		const jval *pv = jobj_get(rj, "priority");
		if (pv && pv->type == J_NUM && pv->nval >= 1.0) spec.priority = (int32_t)pv->nval;

		const jval *act = jobj_get(rj, "action");
		if (act && act->type == J_OBJ) {
			spec.action = parse_action_type(jstr(jobj_get(act, "type")));
			const jval *redir = jobj_get(act, "redirect");
			if (redir && redir->type == J_OBJ) {
				copy_str(spec.redirect_url, sizeof(spec.redirect_url), jstr(jobj_get(redir, "url")));
			}
		}
		if (spec.action == HW_EXT_DNR_NONE) continue;

		const jval *cond = jobj_get(rj, "condition");
		if (cond && cond->type == J_OBJ) {
			copy_str(spec.url_filter, sizeof(spec.url_filter), jstr(jobj_get(cond, "urlFilter")));
			copy_str(spec.regex_filter, sizeof(spec.regex_filter), jstr(jobj_get(cond, "regexFilter")));
			const jval *cs = jobj_get(cond, "isUrlFilterCaseSensitive");
			if (cs && cs->type == J_BOOL) spec.is_case_sensitive = cs->bval;

			const jval *rd = jobj_get(cond, "requestDomains");
			if (rd && rd->type == J_ARR) {
				for (size_t j = 0; j < rd->count && spec.request_domain_count < HW_EXT_MAX_RULE_DOMAINS; j++) {
					const char *ds = jstr(rd->items[j]);
					if (ds) copy_str(spec.request_domains[spec.request_domain_count++], HW_EXT_MAX_DOMAIN_LEN, ds);
				}
			}
			const jval *erd = jobj_get(cond, "excludedRequestDomains");
			if (erd && erd->type == J_ARR) {
				for (size_t j = 0; j < erd->count && spec.excluded_request_domain_count < HW_EXT_MAX_RULE_DOMAINS;
				     j++) {
					const char *ds = jstr(erd->items[j]);
					if (ds)
						copy_str(spec.excluded_request_domains[spec.excluded_request_domain_count++],
						         HW_EXT_MAX_DOMAIN_LEN, ds);
				}
			}
			const jval *id = jobj_get(cond, "initiatorDomains");
			if (id && id->type == J_ARR) {
				for (size_t j = 0; j < id->count && spec.initiator_domain_count < HW_EXT_MAX_RULE_DOMAINS; j++) {
					const char *ds = jstr(id->items[j]);
					if (ds) copy_str(spec.initiator_domains[spec.initiator_domain_count++], HW_EXT_MAX_DOMAIN_LEN, ds);
				}
			}
			const jval *eid = jobj_get(cond, "excludedInitiatorDomains");
			if (eid && eid->type == J_ARR) {
				for (size_t j = 0; j < eid->count && spec.excluded_initiator_domain_count < HW_EXT_MAX_RULE_DOMAINS;
				     j++) {
					const char *ds = jstr(eid->items[j]);
					if (ds)
						copy_str(spec.excluded_initiator_domains[spec.excluded_initiator_domain_count++],
						         HW_EXT_MAX_DOMAIN_LEN, ds);
				}
			}
			const jval *rm = jobj_get(cond, "requestMethods");
			if (rm && rm->type == J_ARR) {
				uint32_t mask = 0;
				for (size_t j = 0; j < rm->count; j++) mask |= hw_ext_request_method_from_str(jstr(rm->items[j]));
				spec.request_methods_mask = mask;
			}
			const jval *rt = jobj_get(cond, "resourceTypes");
			if (rt && rt->type == J_ARR) {
				uint32_t mask = 0;
				for (size_t j = 0; j < rt->count; j++) mask |= hw_ext_resource_type_from_str(jstr(rt->items[j]));
				spec.resource_types_mask = mask;
			}
			const jval *ert = jobj_get(cond, "excludedResourceTypes");
			if (ert && ert->type == J_ARR) {
				uint32_t mask = 0;
				for (size_t j = 0; j < ert->count; j++) mask |= hw_ext_resource_type_from_str(jstr(ert->items[j]));
				spec.excluded_resource_types_mask = mask;
			}
		}

		if (push_compiled_rule(&e->static_rules, &e->static_count, &e->static_cap, &spec, err, err_cap) != 0) {
			jdoc_free(&doc);
			return -1;
		}
	}
	jdoc_free(&doc);
	return 0;
}

// ---- Public API -------------------------------------------------------------------------------

void hw_ext_derive_id(const void *seed, size_t seed_len, char id_out[HW_EXT_ID_LEN + 1]) {
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(seed, seed_len, digest);
	// Chrome encodes the first 16 bytes of SHA-256 as lowercase letters 'a'..'p'.
	for (size_t i = 0; i < 16; i++) {
		id_out[i * 2] = (char)('a' + ((digest[i] >> 4) & 0x0Fu));
		id_out[i * 2 + 1] = (char)('a' + (digest[i] & 0x0Fu));
	}
	id_out[HW_EXT_ID_LEN] = '\0';
}

// Decodes one Base64 character. Returns -1 for anything outside the alphabet.
static int ext_b64_value(char c) {
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

// Decodes a Base64 string into a malloc'ed buffer. Returns NULL on malformed input.
static uint8_t *ext_b64_decode(const char *s, size_t n, size_t *out_len) {
	uint8_t *out = malloc(n / 4 * 3 + 4);
	if (!out) return NULL;
	size_t o = 0;
	uint32_t acc = 0;
	unsigned k = 0;
	int pad = 0;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
		if (c == '=') {
			if (k < 2) goto fail;
			pad++;
			acc <<= 6;
			if (++k == 4) {
				out[o++] = (uint8_t)(acc >> 16);
				if (pad == 1) out[o++] = (uint8_t)(acc >> 8);
				k = 0;
			}
			continue;
		}
		int v = ext_b64_value(c);
		if (v < 0 || pad) goto fail;
		acc = acc << 6 | (uint32_t)v;
		if (++k == 4) {
			out[o++] = (uint8_t)(acc >> 16);
			out[o++] = (uint8_t)(acc >> 8);
			out[o++] = (uint8_t)acc;
			k = 0;
			acc = 0;
		}
	}
	if (k != 0) goto fail;
	if (out_len) *out_len = o;
	return out;
fail:
	free(out);
	return NULL;
}

// Chrome derives an unpacked extension's id from the manifest "key" when the manifest carries
// one, and from the absolute install path otherwise. A vendor's webstore id only matches the
// runtime id when the key is present, so the key has to win over the path.
static int ext_derive_id_from_manifest(const jval *root, char id_out[HW_EXT_ID_LEN + 1]) {
	const char *key = jstr(jobj_get(root, "key"));
	if (!key || !*key) return -1;
	size_t der_len = 0;
	uint8_t *der = ext_b64_decode(key, strlen(key), &der_len);
	if (!der || der_len == 0) {
		free(der);
		return -1;
	}
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(der, der_len, digest);
	free(der);
	for (size_t i = 0; i < 16; i++) {
		id_out[i * 2] = (char)('a' + ((digest[i] >> 4) & 0x0Fu));
		id_out[i * 2 + 1] = (char)('a' + (digest[i] & 0x0Fu));
	}
	id_out[HW_EXT_ID_LEN] = '\0';
	return 0;
}

hw_ext_registry *hw_ext_registry_new(void) {
	hw_ext_registry *reg = calloc(1, sizeof(*reg));
	if (!reg) return NULL;
	for (unsigned i = 0; i < HW_EXT_RW_STRIPES; i++) {
		if (pthread_rwlock_init(&reg->stripes[i].lock, NULL) != 0) {
			while (i-- > 0) pthread_rwlock_destroy(&reg->stripes[i].lock);
			free(reg);
			return NULL;
		}
	}
	return reg;
}

void hw_ext_registry_free(hw_ext_registry *reg) {
	if (!reg) return;
	hw_ext_entry *entries[HW_EXT_MAX_EXTENSIONS];
	size_t n = 0;
	hw_ext_js_backend js_snap;
	int has_js = 0;
	ext_wrlock(reg);
	n = reg->count;
	js_snap = reg->js;
	has_js = reg->has_js;
	for (size_t i = 0; i < n; i++) {
		entries[i] = reg->exts[i];
		entries[i]->uninstalled = 1;
		reg->exts[i] = NULL;
	}
	reg->count = 0;
	ext_wrunlock(reg);
	for (size_t i = 0; i < n; i++) {
		ext_entry_release(entries[i], &js_snap, has_js);
	}
	for (unsigned i = 0; i < HW_EXT_RW_STRIPES; i++) {
		pthread_rwlock_destroy(&reg->stripes[i].lock);
	}
	free(reg);
}

int hw_ext_registry_try_attach_v8(hw_ext_registry *reg, const char *so_path) {
	if (!reg) return -1;
#ifdef _WIN32
	(void)so_path;
	return -1;
#else
	typedef const hw_ext_js_backend *(*hw_ext_js_backend_entry_fn)(void);
	void *sym = dlsym(RTLD_DEFAULT, "hw_ext_js_backend_v1");
	if (!sym) {
		const char *path = (so_path && *so_path) ? so_path : getenv("HW_EXT_V8_SO");
		if (!path || !*path) path = "/usr/lib/holywisp/apps/libhw_v8.so";
		void *dl = dlopen(path, RTLD_NOW | RTLD_GLOBAL);
		if (!dl) return -1;
		hw_sys_crash_refresh_modules();
		sym = dlsym(dl, "hw_ext_js_backend_v1");
		if (!sym) return -1;
	}
	hw_ext_js_backend_entry_fn entry = NULL;
	memcpy(&entry, &sym, sizeof(entry));
	if (!entry) return -1;
	const hw_ext_js_backend *be = entry();
	if (!be) return -1;
	hw_ext_registry_set_js_backend(reg, be);
	return 0;
#endif
}

hw_ext_registry *hw_ext_global_registry(void) {
	pthread_mutex_lock(&g_ext_reg_mu);
	if (!g_ext_reg) {
		g_ext_reg = hw_ext_registry_new();
		if (g_ext_reg) {
			const char *auto_v8 = getenv("HW_EXT_AUTO_V8");
			if (!auto_v8 || strcmp(auto_v8, "0") != 0) {
				(void)hw_ext_registry_try_attach_v8(g_ext_reg, NULL);
			}
		}
	}
	hw_ext_registry *reg = g_ext_reg;
	pthread_mutex_unlock(&g_ext_reg_mu);
	return reg;
}

void hw_ext_global_registry_shutdown(void) {
	pthread_mutex_lock(&g_ext_reg_mu);
	hw_ext_registry *reg = g_ext_reg;
	g_ext_reg = NULL;
	pthread_mutex_unlock(&g_ext_reg_mu);
	hw_ext_registry_free(reg);
}

void hw_ext_registry_set_js_backend(hw_ext_registry *reg, const hw_ext_js_backend *backend) {
	if (!reg) return;
	ext_wrlock(reg);
	if (backend) {
		reg->js = *backend;
		reg->has_js = 1;
	} else {
		memset(&reg->js, 0, sizeof(reg->js));
		reg->has_js = 0;
	}
	ext_wrunlock(reg);
}

void hw_ext_registry_set_webrequest_hook(hw_ext_registry *reg, hw_ext_webrequest_hook hook, void *ud) {
	if (!reg) return;
	ext_wrlock(reg);
	reg->wr_hook = hook;
	reg->wr_ud = ud;
	ext_wrunlock(reg);
}

void hw_ext_registry_set_alarm_cb(hw_ext_registry *reg, hw_ext_alarm_cb cb, void *ud) {
	if (!reg) return;
	ext_wrlock(reg);
	reg->alarm_cb = cb;
	reg->alarm_ud = ud;
	ext_wrunlock(reg);
}

void hw_ext_storage_set_on_changed_cb(hw_ext_registry *reg, hw_ext_storage_on_changed_cb cb, void *ud) {
	if (!reg) return;
	ext_wrlock(reg);
	reg->storage_cb = cb;
	reg->storage_ud = ud;
	ext_wrunlock(reg);
}

static int is_ident_char(unsigned char c) {
	return isalnum(c) || c == '_';
}

static int is_attr_name_char(unsigned char c) {
	return isalnum(c) || c == '_' || c == '-';
}

static int extract_src_attr(const char *attrs, size_t attrs_len, const char **val_out, size_t *len_out) {
	size_t i = 0;
	while (i + 4 <= attrs_len) {
		if ((i == 0 || !is_attr_name_char((unsigned char)attrs[i - 1])) &&
		    EXT_LOWER[(unsigned char)attrs[i]] == 's' && EXT_LOWER[(unsigned char)attrs[i + 1]] == 'r' &&
		    EXT_LOWER[(unsigned char)attrs[i + 2]] == 'c' &&
		    (attrs[i + 3] == '=' || isspace((unsigned char)attrs[i + 3]))) {
			size_t j = i + 3;
			while (j < attrs_len && isspace((unsigned char)attrs[j])) j++;
			if (j < attrs_len && attrs[j] == '=') {
				j++;
				while (j < attrs_len && isspace((unsigned char)attrs[j])) j++;
				if (j < attrs_len && (attrs[j] == '"' || attrs[j] == '\'')) {
					char q = attrs[j++];
					size_t vstart = j;
					while (j < attrs_len && attrs[j] != q) j++;
					if (j < attrs_len && j > vstart) {
						if (attrs[vstart] == '/') {
							vstart++;
						}
						if (j > vstart) {
							*val_out = attrs + vstart;
							*len_out = j - vstart;
							return 1;
						}
					}
					return 0;
				}
			}
		}
		i++;
	}
	return 0;
}

static char *dup_slice(const char *s, size_t len) {
	char *buf = malloc(len + 1u);
	if (!buf) return NULL;
	if (len > 0) memcpy(buf, s, len);
	buf[len] = '\0';
	return buf;
}

size_t hw_ext_extract_page_scripts(const char *html, hw_ext_page_script *out, size_t cap) {
	if (!html) return 0;
	const char *p = html;
	size_t html_len = strlen(html);
	const char *html_end = html + html_len;
	size_t found = 0;
	while (p < html_end) {
		const char *lt = memchr(p, '<', (size_t)(html_end - p));
		if (!lt) break;
		if ((size_t)(html_end - lt) >= 4 && memcmp(lt, "<!--", 4) == 0) {
			const char *cend = strstr(lt + 4, "-->");
			if (!cend) break;
			p = cend + 3;
			continue;
		}
		if ((size_t)(html_end - lt) < 8 || ((unsigned char)lt[1] | 0x20u) != 's' || strncasecmp(lt + 1, "script", 6) != 0 ||
		    is_ident_char((unsigned char)lt[7])) {
			p = lt + 1;
			continue;
		}
		const char *attrs = lt + 7;
		const char *gt = attrs;
		char quote = '\0';
		while (gt < html_end) {
			if (quote) {
				if (*gt == quote) quote = '\0';
			} else if (*gt == '"' || *gt == '\'') {
				quote = *gt;
			} else if (*gt == '>') {
				break;
			}
			gt++;
		}
		if (gt >= html_end) break;

		size_t attrs_len = (size_t)(gt - attrs);
		const char *body = gt + 1;
		const char *close_lt = NULL;
		const char *scan = body;
		while (scan < html_end) {
			const char *cand = memchr(scan, '<', (size_t)(html_end - scan));
			if (!cand) break;
			if ((size_t)(html_end - cand) >= 9 && cand[1] == '/' && ((unsigned char)cand[2] | 0x20u) == 's' &&
			    strncasecmp(cand + 2, "script", 6) == 0) {
				const char *end = cand + 8;
				while (end < html_end && isspace((unsigned char)*end)) end++;
				if (end < html_end && *end == '>') {
					close_lt = cand;
					p = end + 1;
					break;
				}
			}
			scan = cand + 1;
		}
		if (!close_lt) break;

		const char *src = NULL;
		size_t src_len = 0;
		if (extract_src_attr(attrs, attrs_len, &src, &src_len)) {
			if (out && found < cap) {
				char *val = dup_slice(src, src_len);
				out[found].is_inline = 0;
				out[found].value = val;
				out[found].len = val ? src_len : 0;
			}
			found++;
		} else {
			size_t body_len = (size_t)(close_lt - body);
			int non_ws = 0;
			for (size_t i = 0; i < body_len; i++) {
				if (!isspace((unsigned char)body[i])) {
					non_ws = 1;
					break;
				}
			}
			if (non_ws) {
				if (out && found < cap) {
					char *val = dup_slice(body, body_len);
					out[found].is_inline = 1;
					out[found].value = val;
					out[found].len = val ? body_len : 0;
				}
				found++;
			}
		}
	}
	return found;
}

void hw_ext_free_page_scripts(hw_ext_page_script *scripts, size_t count) {
	if (!scripts) return;
	for (size_t i = 0; i < count; i++) {
		free(scripts[i].value);
		scripts[i].value = NULL;
		scripts[i].len = 0;
	}
}

int hw_ext_install_dir_seeded(hw_ext_registry *reg, const char *dir_path, const char *override_id,
                              const hw_ext_storage_seed *seeds, size_t seed_count, char id_out[HW_EXT_ID_LEN + 1],
                              char *err, size_t err_cap) {
	if (!reg || !dir_path || !*dir_path) {
		if (err && err_cap) snprintf(err, err_cap, "invalid registry or dir_path");
		return -1;
	}
	if (override_id && strlen(override_id) != HW_EXT_ID_LEN) {
		if (err && err_cap) snprintf(err, err_cap, "override_id must be 32 characters");
		return -1;
	}

	char manifest_path[HW_EXT_MAX_PATH * 2];
	if (safe_join_path(dir_path, "manifest.json", manifest_path, sizeof(manifest_path)) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "dir_path too long");
		return -1;
	}
	uint8_t *raw = NULL;
	size_t raw_len = 0;
	if (read_file_all(manifest_path, &raw, &raw_len) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "cannot read manifest.json in %s", dir_path);
		return -1;
	}
	jdoc doc;
	int prc = jparse_doc((const char *)raw, raw_len, &doc);
	free(raw);
	if (prc != 0 || !doc.root || doc.root->type != J_OBJ) {
		if (prc == 0) jdoc_free(&doc);
		if (err && err_cap) snprintf(err, err_cap, "manifest.json is not a valid JSON object");
		return -1;
	}

	const jval *root = doc.root;
	const jval *mv = jobj_get(root, "manifest_version");
	int mver = (mv && mv->type == J_NUM) ? (int)mv->nval : 0;
	const char *name = jstr(jobj_get(root, "name"));
	const char *ver = jstr(jobj_get(root, "version"));
	if ((mver != HW_EXT_MV2 && mver != HW_EXT_MV3) || !name || !*name || !ver || !*ver) {
		jdoc_free(&doc);
		if (err && err_cap) snprintf(err, err_cap, "manifest.json requires manifest_version (2|3), name, and version");
		return -1;
	}

	hw_ext_entry *e = calloc(1, sizeof(*e));
	if (!e) {
		jdoc_free(&doc);
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return -1;
	}
	atomic_init(&e->refcount, 1);
	e->manifest.manifest_version = mver;
	copy_str(e->manifest.name, sizeof(e->manifest.name), name);
	copy_str(e->manifest.version, sizeof(e->manifest.version), ver);
	copy_str(e->manifest.root_dir, sizeof(e->manifest.root_dir), dir_path);
	if (override_id)
		copy_str(e->manifest.id, sizeof(e->manifest.id), override_id);
	else if (ext_derive_id_from_manifest(root, e->manifest.id) != 0) {
		hw_ext_derive_id(dir_path, strlen(dir_path), e->manifest.id);
	}
	e->id_len = strlen(e->manifest.id);
	e->name_len = strlen(e->manifest.name);

	const jval *bg = jobj_get(root, "background");
	if (bg && bg->type == J_OBJ) {
		copy_str(e->manifest.service_worker, sizeof(e->manifest.service_worker), jstr(jobj_get(bg, "service_worker")));
		copy_str(e->manifest.bg_page, sizeof(e->manifest.bg_page), jstr(jobj_get(bg, "page")));
		const jval *sc = jobj_get(bg, "scripts");
		if (sc && sc->type == J_ARR) {
			for (size_t i = 0; i < sc->count && e->manifest.bg_script_count < HW_EXT_MAX_SCRIPTS; i++) {
				const char *s = jstr(sc->items[i]);
				if (s) copy_str(e->manifest.bg_scripts[e->manifest.bg_script_count++], HW_EXT_MAX_PATH, s);
			}
		}
	} else {
		// Legacy Chrome Packaged Apps (e.g. LanSchool Student) use app.background.scripts.
		const jval *app = jobj_get(root, "app");
		const jval *app_bg = (app && app->type == J_OBJ) ? jobj_get(app, "background") : NULL;
		const jval *sc = (app_bg && app_bg->type == J_OBJ) ? jobj_get(app_bg, "scripts") : NULL;
		if (sc && sc->type == J_ARR) {
			for (size_t i = 0; i < sc->count && e->manifest.bg_script_count < HW_EXT_MAX_SCRIPTS; i++) {
				const char *s = jstr(sc->items[i]);
				if (s) copy_str(e->manifest.bg_scripts[e->manifest.bg_script_count++], HW_EXT_MAX_PATH, s);
			}
		}
	}
	if (e->manifest.service_worker[0] == '\0' && e->manifest.bg_script_count == 0 && e->manifest.bg_page[0] != '\0') {
		char page_path[HW_EXT_MAX_PATH * 2];
		if (safe_join_path(e->manifest.root_dir, e->manifest.bg_page, page_path, sizeof(page_path)) == 0) {
			uint8_t *html = NULL;
			size_t html_len = 0;
			if (read_file_all(page_path, &html, &html_len) == 0) {
				hw_ext_page_script scripts[HW_EXT_MAX_SCRIPTS];
				size_t found = hw_ext_extract_page_scripts((const char *)html, scripts, HW_EXT_MAX_SCRIPTS);
				size_t stored = found < HW_EXT_MAX_SCRIPTS ? found : HW_EXT_MAX_SCRIPTS;
				for (size_t i = 0; i < stored && e->manifest.bg_script_count < HW_EXT_MAX_SCRIPTS; i++) {
					if (!scripts[i].is_inline && scripts[i].value && scripts[i].value[0] != '\0') {
						copy_str(e->manifest.bg_scripts[e->manifest.bg_script_count++], HW_EXT_MAX_PATH,
						         scripts[i].value);
					}
				}
				hw_ext_free_page_scripts(scripts, stored);
				free(html);
			}
		}
	}

	const jval *perms = jobj_get(root, "permissions");
	if (perms && perms->type == J_ARR) {
		for (size_t i = 0; i < perms->count && e->manifest.permission_count < HW_EXT_MAX_PERMS; i++) {
			const char *s = jstr(perms->items[i]);
			if (s) copy_str(e->manifest.permissions[e->manifest.permission_count++], HW_EXT_MAX_PERM_LEN, s);
		}
	}
	const jval *hperms = jobj_get(root, "host_permissions");
	if (hperms && hperms->type == J_ARR) {
		for (size_t i = 0; i < hperms->count && e->manifest.host_permission_count < HW_EXT_MAX_PERMS; i++) {
			const char *s = jstr(hperms->items[i]);
			if (s) copy_str(e->manifest.host_permissions[e->manifest.host_permission_count++], HW_EXT_MAX_PERM_LEN, s);
		}
	}

	// The Chrome manifest key is "declarativeNetRequest". The extnav staging copies rename it to
	// "declarative_net_request", so both spellings have to be read or those bundles load no rules.
	const jval *dnr = jobj_get(root, "declarativeNetRequest");
	if (!dnr || dnr->type != J_OBJ) dnr = jobj_get(root, "declarative_net_request");
	if (dnr && dnr->type == J_OBJ) {
		const jval *res = jobj_get(dnr, "rule_resources");
		if (res && res->type == J_ARR) {
			for (size_t i = 0; i < res->count && e->manifest.dnr_rule_file_count < HW_EXT_MAX_RULE_FILES; i++) {
				const jval *item = res->items[i];
				if (!item || item->type != J_OBJ) continue;
				const jval *en = jobj_get(item, "enabled");
				if (en && en->type == J_BOOL && !en->bval) continue;
				const char *rpath = jstr(jobj_get(item, "path"));
				if (!rpath || !*rpath) continue;
				copy_str(e->manifest.dnr_rule_files[e->manifest.dnr_rule_file_count++], HW_EXT_MAX_PATH, rpath);
				if (load_dnr_ruleset_file(e, rpath, err, err_cap) != 0) {
					jdoc_free(&doc);
					ext_entry_free(e, NULL, 0);
					return -1;
				}
			}
		}
	}
	if (e->static_count > 1) {
		qsort(e->static_rules, e->static_count, sizeof(*e->static_rules), compiled_rule_qsort_cmp);
	}
	e->static_idx = dnr_index_build(e->static_rules, e->static_count, HW_EXT_DNR_IDX_MIN_STATIC);
	jdoc_free(&doc);

	hw_ext_js_backend js_snap;
	memset(&js_snap, 0, sizeof(js_snap));
	int run_init = 0;
	hw_ext_manifest manifest_copy;

	ext_wrlock(reg);
	if (reg->count >= HW_EXT_MAX_EXTENSIONS) {
		ext_wrunlock(reg);
		ext_entry_free(e, NULL, 0);
		if (err && err_cap) snprintf(err, err_cap, "extension registry full");
		return -1;
	}
	if (find_entry_locked(reg, e->manifest.id)) {
		ext_wrunlock(reg);
		ext_entry_free(e, NULL, 0);
		if (err && err_cap) snprintf(err, err_cap, "extension already installed");
		return -1;
	}
	reg->exts[reg->count++] = e;
	if (id_out) {
		memcpy(id_out, e->manifest.id, e->id_len + 1u);
	}
	if (reg->has_js && reg->js.init_ext) {
		js_snap = reg->js;
		manifest_copy = e->manifest;
		atomic_fetch_add_explicit(&e->refcount, 1, memory_order_relaxed);
		run_init = 1;
	}
	ext_wrunlock(reg);

	// Seed storage before invoking JS startup so cold-start storage.get() calls observe policy.
	if (seeds && seed_count > 0) {
		for (size_t i = 0; i < seed_count; i++) {
			if (!seeds[i].key || !seeds[i].value_json) continue;
			if (seeds[i].area == HW_EXT_STORAGE_MANAGED) {
				(void)hw_ext_storage_seed_managed(reg, e->manifest.id, seeds[i].key, seeds[i].value_json);
			} else {
				(void)hw_ext_storage_set(reg, e->manifest.id, seeds[i].area, seeds[i].key, seeds[i].value_json);
			}
		}
	}

	// Invoke JS init_ext outside the registry lock so startup code may access storage/DNR/alarms.
	if (run_init) {
		void *ctx = js_snap.init_ext(reg, &manifest_copy, js_snap.backend_ud, err, err_cap);
		void *orphan_ctx = NULL;
		ext_wrlock(reg);
		if (!e->uninstalled) {
			e->js_ctx = ctx;
		} else {
			orphan_ctx = ctx;
		}
		ext_wrunlock(reg);
		if (orphan_ctx && js_snap.destroy_ext) {
			js_snap.destroy_ext(orphan_ctx, js_snap.backend_ud);
		}
		ext_entry_release(e, &js_snap, 1);
	}
	return 0;
}

int hw_ext_install_dir(hw_ext_registry *reg, const char *dir_path, const char *override_id,
                       char id_out[HW_EXT_ID_LEN + 1], char *err, size_t err_cap) {
	return hw_ext_install_dir_seeded(reg, dir_path, override_id, NULL, 0, id_out, err, err_cap);
}

int hw_ext_uninstall(hw_ext_registry *reg, const char *ext_id) {
	if (!reg || !ext_id) return -1;
	hw_ext_entry *target = NULL;
	hw_ext_js_backend js_snap;
	int has_js = 0;
	ext_wrlock(reg);
	for (size_t i = 0; i < reg->count; i++) {
		if (strcmp(reg->exts[i]->manifest.id, ext_id) == 0) {
			target = reg->exts[i];
			target->uninstalled = 1;
			js_snap = reg->js;
			has_js = reg->has_js;
			reg->exts[i] = reg->exts[--reg->count];
			reg->exts[reg->count] = NULL;
			break;
		}
	}
	ext_wrunlock(reg);
	if (!target) return -1;
	ext_entry_release(target, &js_snap, has_js);
	return 0;
}

static void fill_info(const hw_ext_entry *e, hw_ext_info *out) {
	memset(out, 0, sizeof(*out));
	memcpy(out->id, e->manifest.id, e->id_len + 1u);
	memcpy(out->name, e->manifest.name, e->name_len + 1u);
	copy_str(out->version, sizeof(out->version), e->manifest.version);
	copy_str(out->root_dir, sizeof(out->root_dir), e->manifest.root_dir);
	out->manifest_version = e->manifest.manifest_version;
	out->has_service_worker = e->manifest.service_worker[0] != '\0';
	out->has_bg_page = e->manifest.bg_page[0] != '\0';
	out->bg_script_count = e->manifest.bg_script_count;
	out->static_rule_count = e->static_count;
	out->dynamic_rule_count = e->dynamic_count;
	out->session_rule_count = e->session_count;
	out->virtual_now_ms = e->virtual_now_ms;
}

size_t hw_ext_list(const hw_ext_registry *reg, hw_ext_info *out, size_t cap) {
	if (!reg) return 0;
	ext_rdlock(reg);
	size_t n = reg->count;
	if (out && cap > 0) {
		size_t lim = n < cap ? n : cap;
		for (size_t i = 0; i < lim; i++) fill_info(reg->exts[i], &out[i]);
	}
	ext_rdunlock(reg);
	return n;
}

int hw_ext_get_info(const hw_ext_registry *reg, const char *ext_id, hw_ext_info *out) {
	if (!reg || !ext_id || !out) return -1;
	ext_rdlock(reg);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (e) fill_info(e, out);
	ext_rdunlock(reg);
	return e ? 0 : -1;
}

int hw_ext_get_manifest(const hw_ext_registry *reg, const char *ext_id, hw_ext_manifest *out) {
	if (!reg || !ext_id || !out) return -1;
	ext_rdlock(reg);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (e) *out = e->manifest;
	ext_rdunlock(reg);
	return e ? 0 : -1;
}

int hw_ext_read_resource(const hw_ext_registry *reg, const char *ext_id, const char *rel_path, uint8_t **data_out,
                         size_t *len_out) {
	if (!reg || !ext_id || !rel_path || !data_out || !len_out) return -1;
	char full[HW_EXT_MAX_PATH * 2];
	ext_rdlock(reg);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	int ok = e && safe_join_path(e->manifest.root_dir, rel_path, full, sizeof(full)) == 0;
	ext_rdunlock(reg);
	if (!ok) return -1;
	return read_file_all(full, data_out, len_out);
}

static int add_scoped_rule(hw_ext_registry *reg, const char *ext_id, const hw_ext_dnr_rule *rule, int is_session,
                           char *err, size_t err_cap) {
	if (!reg || !ext_id || !rule || rule->action == HW_EXT_DNR_NONE) return -1;
	hw_ext_dnr_rule copy = *rule;
	copy.is_dynamic = is_session ? 0 : 1;
	copy.is_session = is_session ? 1 : 0;

	hw_ext_compiled_rule cr;
	if (hw_ext_dnr_compile_rule(&copy, &cr, err, err_cap) != 0) return -1;

	ext_wrlock(reg);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		ext_wrunlock(reg);
		hw_ext_dnr_free_compiled_rule(&cr);
		if (err && err_cap) snprintf(err, err_cap, "unknown extension");
		return -1;
	}
	if (e->dynamic_count + e->session_count >= HW_EXT_DNR_MAX_DYNAMIC_AND_SESSION) {
		ext_wrunlock(reg);
		hw_ext_dnr_free_compiled_rule(&cr);
		if (err && err_cap) {
			snprintf(err, err_cap, "dynamic and session rule limit (%d) reached", HW_EXT_DNR_MAX_DYNAMIC_AND_SESSION);
		}
		return -1;
	}
	hw_ext_compiled_rule **arr = is_session ? &e->session_rules : &e->dynamic_rules;
	dnr_index **idx_slot = is_session ? &e->session_idx : &e->dynamic_idx;
	size_t *cnt = is_session ? &e->session_count : &e->dynamic_count;
	size_t *cap = is_session ? &e->session_cap : &e->dynamic_cap;
	for (size_t i = 0; i < *cnt; i++) {
		if ((*arr)[i].spec.id == rule->id) {
			ext_wrunlock(reg);
			hw_ext_dnr_free_compiled_rule(&cr);
			if (err && err_cap) snprintf(err, err_cap, "rule id %d already exists", rule->id);
			return -1;
		}
	}
	int rc = insert_compiled_rule_sorted(arr, cnt, cap, &cr, err, err_cap);
	if (rc == 0 && *cnt >= HW_EXT_DNR_IDX_MIN_MUTABLE) {
		rebuild_mutable_index(idx_slot, *arr, *cnt);
	}
	ext_wrunlock(reg);
	if (rc != 0) hw_ext_dnr_free_compiled_rule(&cr);
	return rc;
}

int hw_ext_dnr_add_dynamic_rule(hw_ext_registry *reg, const char *ext_id, const hw_ext_dnr_rule *rule, char *err,
                                size_t err_cap) {
	return add_scoped_rule(reg, ext_id, rule, 0, err, err_cap);
}

int hw_ext_dnr_remove_dynamic_rule(hw_ext_registry *reg, const char *ext_id, int32_t rule_id) {
	if (!reg || !ext_id) return -1;
	ext_wrlock(reg);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	int rc = -1;
	if (e) {
		rc = remove_compiled_rule_sorted(e->dynamic_rules, &e->dynamic_count, rule_id);
		if (rc == 0 && (e->dynamic_idx || e->dynamic_count >= HW_EXT_DNR_IDX_MIN_MUTABLE)) {
			rebuild_mutable_index(&e->dynamic_idx, e->dynamic_rules, e->dynamic_count);
		}
	}
	ext_wrunlock(reg);
	return rc;
}

int hw_ext_dnr_clear_dynamic_rules(hw_ext_registry *reg, const char *ext_id) {
	if (!reg || !ext_id) return -1;
	ext_wrlock(reg);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		ext_wrunlock(reg);
		return -1;
	}
	dnr_index_free(e->dynamic_idx);
	e->dynamic_idx = NULL;
	for (size_t i = 0; i < e->dynamic_count; i++) hw_ext_dnr_free_compiled_rule(&e->dynamic_rules[i]);
	e->dynamic_count = 0;
	ext_wrunlock(reg);
	return 0;
}

int hw_ext_dnr_add_session_rule(hw_ext_registry *reg, const char *ext_id, const hw_ext_dnr_rule *rule, char *err,
                                size_t err_cap) {
	return add_scoped_rule(reg, ext_id, rule, 1, err, err_cap);
}

int hw_ext_dnr_remove_session_rule(hw_ext_registry *reg, const char *ext_id, int32_t rule_id) {
	if (!reg || !ext_id) return -1;
	ext_wrlock(reg);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	int rc = -1;
	if (e) {
		rc = remove_compiled_rule_sorted(e->session_rules, &e->session_count, rule_id);
		if (rc == 0 && (e->session_idx || e->session_count >= HW_EXT_DNR_IDX_MIN_MUTABLE)) {
			rebuild_mutable_index(&e->session_idx, e->session_rules, e->session_count);
		}
	}
	ext_wrunlock(reg);
	return rc;
}

int hw_ext_dnr_clear_session_rules(hw_ext_registry *reg, const char *ext_id) {
	if (!reg || !ext_id) return -1;
	ext_wrlock(reg);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		ext_wrunlock(reg);
		return -1;
	}
	dnr_index_free(e->session_idx);
	e->session_idx = NULL;
	for (size_t i = 0; i < e->session_count; i++) hw_ext_dnr_free_compiled_rule(&e->session_rules[i]);
	e->session_count = 0;
	ext_wrunlock(reg);
	return 0;
}

size_t hw_ext_dnr_rule_count(const hw_ext_registry *reg, const char *ext_id) {
	if (!reg || !ext_id) return 0;
	ext_rdlock(reg);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	size_t total = e ? (e->static_count + e->dynamic_count + e->session_count) : 0;
	ext_rdunlock(reg);
	return total;
}

static void extract_initiator_host(const char *initiator, char out[256]) {
	size_t len = 0;
	if (ext_extract_host_len(initiator, out, 256, &len) == 0) return;
	out[0] = '\0';
	// Accept a bare hostname (no scheme, path, query, fragment, or whitespace).
	if (strstr(initiator, "://") != NULL || strpbrk(initiator, "/?# \t\r\n") != NULL) return;
	len = strlen(initiator);
	while (len > 0 && initiator[len - 1] == '.') len--;
	if (len == 0 || len >= 256) return;
	for (size_t i = 0; i < len; i++) {
		out[i] = (char)EXT_LOWER[(unsigned char)initiator[i]];
	}
	out[len] = '\0';
}

static int eval_dnr_locked(const hw_ext_entry *e, const char *url, const char *host, size_t host_len,
                           const char *initiator_host, uint32_t method_mask, uint32_t resource_type,
                           hw_ext_match_result *out) {
	memcpy(out->ext_id, e->manifest.id, e->id_len + 1u);
	memcpy(out->ext_name, e->manifest.name, e->name_len + 1u);

	const hw_ext_dnr_rule *best = eval_dnr_bucket(e->static_rules, e->static_count, e->static_idx, url, host, host_len,
	                                              initiator_host, method_mask, resource_type, NULL);
	const hw_ext_dnr_rule *dyn = eval_dnr_bucket(e->dynamic_rules, e->dynamic_count, e->dynamic_idx, url, host,
	                                             host_len, initiator_host, method_mask, resource_type, best);
	if (dyn) best = dyn;
	const hw_ext_dnr_rule *ses = eval_dnr_bucket(e->session_rules, e->session_count, e->session_idx, url, host,
	                                             host_len, initiator_host, method_mask, resource_type, best);
	if (ses) best = ses;

	if (best) {
		out->action = best->action;
		out->matched_rule_id = best->id;
		out->priority = best->priority;
		out->is_dynamic = best->is_dynamic;
		out->is_session = best->is_session;
		if (best->redirect_url[0]) {
			copy_str(out->redirect_url, sizeof(out->redirect_url), best->redirect_url);
		} else {
			out->redirect_url[0] = '\0';
		}
		return 1;
	}
	out->action = HW_EXT_DNR_NONE;
	out->matched_rule_id = 0;
	out->priority = 0;
	out->is_dynamic = 0;
	out->is_session = 0;
	out->redirect_url[0] = '\0';
	return 0;
}

typedef struct match_hook_snap {
	hw_ext_entry *entry;
	void *js_ctx;
	hw_ext_js_backend js;
	int has_js;
	hw_ext_webrequest_hook wr_hook;
	void *wr_ud;
} match_hook_snap;

static int apply_hooks_unlocked(const match_hook_snap *hs, const char *url, uint32_t resource_type, int dnr_matched,
                                hw_ext_match_result *out) {
	if (hs->has_js && hs->js.on_before_request && hs->js_ctx) {
		enum hw_ext_dnr_action_type js_act = HW_EXT_DNR_NONE;
		char redir[HW_EXT_MAX_REDIRECT_LEN];
		redir[0] = '\0';
		if (hs->js.on_before_request(hs->js_ctx, url, resource_type, &js_act, redir, sizeof(redir),
		                             hs->js.backend_ud) == 0 &&
		    (js_act == HW_EXT_DNR_BLOCK || js_act == HW_EXT_DNR_REDIRECT || js_act == HW_EXT_DNR_ALLOW)) {
			out->action = js_act;
			if (redir[0]) copy_str(out->redirect_url, sizeof(out->redirect_url), redir);
			return 1;
		}
	}
	if (hs->wr_hook) {
		char redir[HW_EXT_MAX_REDIRECT_LEN];
		redir[0] = '\0';
		enum hw_ext_dnr_action_type hact = hs->wr_hook(out->ext_id, url, resource_type, redir, sizeof(redir),
		                                               hs->wr_ud);
		if (hact == HW_EXT_DNR_BLOCK || hact == HW_EXT_DNR_REDIRECT || hact == HW_EXT_DNR_ALLOW) {
			out->action = hact;
			if (redir[0]) copy_str(out->redirect_url, sizeof(out->redirect_url), redir);
			return 1;
		}
	}
	return dnr_matched;
}

int hw_ext_match_url_ex(const hw_ext_registry *reg, const char *ext_id, const char *url, const char *initiator,
                        const char *method, uint32_t resource_type, hw_ext_match_result *out) {
	if (!reg || !ext_id || !url || !out) return -1;
	char host[256];
	size_t host_len = 0;
	if (ext_extract_host_len(url, host, sizeof(host), &host_len) != 0) {
		host[0] = '\0';
		host_len = 0;
	}
	char init_host[256];
	const char *init_ptr = NULL;
	if (initiator && *initiator) {
		extract_initiator_host(initiator, init_host);
		if (init_host[0]) init_ptr = init_host;
	}
	uint32_t method_mask = (method && *method) ? hw_ext_request_method_from_str(method) : 0;

	match_hook_snap hs;
	int need_hooks = 0;
	ext_rdlock(reg);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		ext_rdunlock(reg);
		return -1;
	}
	int matched = eval_dnr_locked(e, url, host, host_len, init_ptr, method_mask, resource_type, out);
	int call_js = reg->has_js && reg->js.on_before_request && e->js_ctx != NULL;
	int call_wr = reg->wr_hook != NULL;
	if (call_js || call_wr) {
		// Only take a ref when a callback runs outside the lock, keeping DNR-only reads contention-free.
		hs.entry = e;
		hs.js_ctx = e->js_ctx;
		hs.js = reg->js;
		hs.has_js = call_js;
		hs.wr_hook = reg->wr_hook;
		hs.wr_ud = reg->wr_ud;
		atomic_fetch_add_explicit(&e->refcount, 1, memory_order_relaxed);
		need_hooks = 1;
	}
	ext_rdunlock(reg);

	if (need_hooks) {
		matched = apply_hooks_unlocked(&hs, url, resource_type, matched, out);
		ext_entry_release(hs.entry, &hs.js, hs.has_js);
	}
	return matched;
}

int hw_ext_match_url(const hw_ext_registry *reg, const char *ext_id, const char *url, uint32_t resource_type,
                     hw_ext_match_result *out) {
	return hw_ext_match_url_ex(reg, ext_id, url, NULL, NULL, resource_type, out);
}

size_t hw_ext_match_all(const hw_ext_registry *reg, const char *url, uint32_t resource_type, hw_ext_match_result *out,
                        size_t cap) {
	if (!reg || !url) return 0;
	char host[256];
	size_t host_len = 0;
	if (ext_extract_host_len(url, host, sizeof(host), &host_len) != 0) {
		host[0] = '\0';
		host_len = 0;
	}

	match_hook_snap hooks[HW_EXT_MAX_EXTENSIONS];
	int matched[HW_EXT_MAX_EXTENSIONS];
	size_t hook_idx[HW_EXT_MAX_EXTENSIONS];
	size_t hook_count = 0;

	ext_rdlock(reg);
	size_t n = reg->count;
	size_t lim = (out && cap > 0) ? (n < cap ? n : cap) : 0;
	int reg_call_js = reg->has_js && reg->js.on_before_request != NULL;
	int reg_call_wr = reg->wr_hook != NULL;
	for (size_t i = 0; i < lim; i++) {
		hw_ext_entry *e = reg->exts[i];
		matched[i] = eval_dnr_locked(e, url, host, host_len, NULL, 0, resource_type, &out[i]);
		int call_js = reg_call_js && e->js_ctx != NULL;
		if ((call_js || reg_call_wr) && hook_count < HW_EXT_MAX_EXTENSIONS) {
			hooks[hook_count].entry = e;
			hooks[hook_count].js_ctx = e->js_ctx;
			hooks[hook_count].js = reg->js;
			hooks[hook_count].has_js = call_js;
			hooks[hook_count].wr_hook = reg->wr_hook;
			hooks[hook_count].wr_ud = reg->wr_ud;
			hook_idx[hook_count] = i;
			atomic_fetch_add_explicit(&e->refcount, 1, memory_order_relaxed);
			hook_count++;
		}
	}
	ext_rdunlock(reg);

	for (size_t h = 0; h < hook_count; h++) {
		size_t i = hook_idx[h];
		(void)apply_hooks_unlocked(&hooks[h], url, resource_type, matched[i], &out[i]);
		ext_entry_release(hooks[h].entry, &hooks[h].js, hooks[h].has_js);
	}
	return n;
}

static int storage_set_area(hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area, const char *key,
                            const char *value_json) {
	char *old_val = NULL;
	int changed = 0;
	hw_ext_storage_on_changed_cb cb = NULL;
	void *cb_ud = NULL;

	ext_wrlock(reg);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	int rc = e ? storage_bag_set_prev(&e->storage[area], key, value_json, &old_val, &changed) : -1;
	if (rc == 0 && changed) {
		cb = reg->storage_cb;
		cb_ud = reg->storage_ud;
	}
	ext_wrunlock(reg);

	if (cb) cb(ext_id, area, key, old_val, value_json, cb_ud);
	free(old_val);
	return rc;
}

int hw_ext_storage_set(hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area, const char *key,
                       const char *value_json) {
	if (!reg || !ext_id || area == HW_EXT_STORAGE_MANAGED || (int)area < 0 || (int)area > 3) return -1;
	return storage_set_area(reg, ext_id, area, key, value_json);
}

int hw_ext_storage_seed_managed(hw_ext_registry *reg, const char *ext_id, const char *key, const char *value_json) {
	if (!reg || !ext_id) return -1;
	return storage_set_area(reg, ext_id, HW_EXT_STORAGE_MANAGED, key, value_json);
}

int hw_ext_storage_get(const hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area, const char *key,
                       char *out, size_t cap) {
	if (!reg || !ext_id || (int)area < 0 || (int)area > 3) return -1;
	ext_rdlock(reg);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	int rc = e ? storage_bag_get(&e->storage[area], key, out, cap) : -1;
	ext_rdunlock(reg);
	return rc;
}

static int json_append_escaped_str(char *out, size_t cap, size_t *pos, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	if (*pos + 1 >= cap) return -1;
	out[(*pos)++] = '"';
	const unsigned char *p = (const unsigned char *)s;
	while (p && *p) {
		const unsigned char *run = p;
		while (*p >= 0x20u && *p != '"' && *p != '\\') p++;
		if (p > run) {
			size_t rlen = (size_t)(p - run);
			if (*pos + rlen >= cap) return -1;
			memcpy(out + *pos, run, rlen);
			*pos += rlen;
		}
		if (!*p) break;
		unsigned char c = *p++;
		const char *rep = NULL;
		switch (c) {
		case '"':
			rep = "\\\"";
			break;
		case '\\':
			rep = "\\\\";
			break;
		case '\b':
			rep = "\\b";
			break;
		case '\f':
			rep = "\\f";
			break;
		case '\n':
			rep = "\\n";
			break;
		case '\r':
			rep = "\\r";
			break;
		case '\t':
			rep = "\\t";
			break;
		default:
			if (*pos + 6 >= cap) return -1;
			out[*pos] = '\\';
			out[*pos + 1] = 'u';
			out[*pos + 2] = '0';
			out[*pos + 3] = '0';
			out[*pos + 4] = HEX[(c >> 4) & 0x0fu];
			out[*pos + 5] = HEX[c & 0x0fu];
			*pos += 6;
			continue;
		}
		if (*pos + 2 >= cap) return -1;
		memcpy(out + *pos, rep, 2);
		*pos += 2;
	}
	if (*pos + 1 >= cap) return -1;
	out[(*pos)++] = '"';
	return 0;
}

int hw_ext_storage_get_all_json(const hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area,
                                char *out, size_t cap);

int hw_ext_storage_get_all_json(const hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area,
                                char *out, size_t cap) {
	if (!reg || !ext_id || !out || cap < 3 || (int)area < 0 || (int)area > 3) return -1;
	ext_rdlock(reg);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		ext_rdunlock(reg);
		return -1;
	}
	const storage_bag *bag = &e->storage[area];
	size_t pos = 0;
	out[pos++] = '{';
	int rc = 1;
	for (size_t i = 0; i < bag->count; i++) {
		if (i > 0) {
			if (pos + 1 >= cap) {
				rc = -1;
				break;
			}
			out[pos++] = ',';
		}
		if (json_append_escaped_str(out, cap, &pos, bag->entries[i].key) != 0) {
			rc = -1;
			break;
		}
		if (pos + 1 >= cap) {
			rc = -1;
			break;
		}
		out[pos++] = ':';
		if (json_append_escaped_str(out, cap, &pos, bag->entries[i].val ? bag->entries[i].val : "null") != 0) {
			rc = -1;
			break;
		}
	}
	if (rc > 0) {
		if (pos + 2 > cap) {
			rc = -1;
		} else {
			out[pos++] = '}';
			out[pos] = '\0';
		}
	}
	ext_rdunlock(reg);
	return rc;
}

int hw_ext_storage_remove(hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area, const char *key) {
	if (!reg || !ext_id || area == HW_EXT_STORAGE_MANAGED || (int)area < 0 || (int)area > 3) return -1;
	char *old_val = NULL;
	hw_ext_storage_on_changed_cb cb = NULL;
	void *cb_ud = NULL;

	ext_wrlock(reg);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	int rc = e ? storage_bag_remove_prev(&e->storage[area], key, &old_val) : -1;
	if (rc == 0 && old_val) {
		cb = reg->storage_cb;
		cb_ud = reg->storage_ud;
	}
	ext_wrunlock(reg);

	if (cb) cb(ext_id, area, key, old_val, NULL, cb_ud);
	free(old_val);
	return rc;
}

int hw_ext_storage_clear(hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area) {
	if (!reg || !ext_id || area == HW_EXT_STORAGE_MANAGED || (int)area < 0 || (int)area > 3) return -1;
	kv_entry *snap = NULL;
	size_t snap_count = 0;
	hw_ext_storage_on_changed_cb cb = NULL;
	void *cb_ud = NULL;

	ext_wrlock(reg);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		ext_wrunlock(reg);
		return -1;
	}
	if (reg->storage_cb && e->storage[area].count > 0) {
		snap = e->storage[area].entries;
		snap_count = e->storage[area].count;
		e->storage[area].entries = NULL;
		e->storage[area].count = 0;
		e->storage[area].cap = 0;
		cb = reg->storage_cb;
		cb_ud = reg->storage_ud;
	} else {
		storage_bag_free(&e->storage[area]);
	}
	ext_wrunlock(reg);

	if (snap) {
		for (size_t i = 0; i < snap_count; i++) {
			cb(ext_id, area, snap[i].key, snap[i].val, NULL, cb_ud);
			free(snap[i].val);
		}
		free(snap);
	}
	return 0;
}

int hw_ext_alarms_create(hw_ext_registry *reg, const char *ext_id, const char *name, double delay_minutes,
                         double period_minutes) {
	if (!reg || !ext_id) return -1;
	const char *aname = name ? name : "";
	size_t alen = strlen(aname);
	if (alen >= HW_EXT_MAX_ALARM_NAME) return -1;
	ext_wrlock(reg);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		ext_wrunlock(reg);
		return -1;
	}

	double delay = delay_minutes > 0.0 ? delay_minutes : (period_minutes > 0.0 ? period_minutes : 0.0);
	uint64_t when = e->virtual_now_ms + (uint64_t)(delay * 60000.0);
	for (size_t i = 0; i < e->alarm_count; i++) {
		if (strcmp(e->alarms[i].name, aname) == 0) {
			e->alarms[i].scheduled_time_ms = when;
			e->alarms[i].period_minutes = period_minutes > 0.0 ? period_minutes : 0.0;
			ext_wrunlock(reg);
			return 0;
		}
	}
	if (e->alarm_count >= HW_EXT_MAX_ALARMS_PER_EXT) {
		ext_wrunlock(reg);
		return -1;
	}
	hw_ext_alarm *a = &e->alarms[e->alarm_count++];
	memcpy(a->name, aname, alen + 1u);
	a->scheduled_time_ms = when;
	a->period_minutes = period_minutes > 0.0 ? period_minutes : 0.0;
	ext_wrunlock(reg);
	return 0;
}

int hw_ext_alarms_get(const hw_ext_registry *reg, const char *ext_id, const char *name, hw_ext_alarm *out) {
	if (!reg || !ext_id || !out) return -1;
	const char *aname = name ? name : "";
	ext_rdlock(reg);
	const hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		ext_rdunlock(reg);
		return -1;
	}
	for (size_t i = 0; i < e->alarm_count; i++) {
		if (strcmp(e->alarms[i].name, aname) == 0) {
			*out = e->alarms[i];
			ext_rdunlock(reg);
			return 1;
		}
	}
	ext_rdunlock(reg);
	return 0;
}

int hw_ext_alarms_clear(hw_ext_registry *reg, const char *ext_id, const char *name) {
	if (!reg || !ext_id) return -1;
	const char *aname = name ? name : "";
	ext_wrlock(reg);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		ext_wrunlock(reg);
		return -1;
	}
	for (size_t i = 0; i < e->alarm_count; i++) {
		if (strcmp(e->alarms[i].name, aname) == 0) {
			e->alarms[i] = e->alarms[--e->alarm_count];
			ext_wrunlock(reg);
			return 1;
		}
	}
	ext_wrunlock(reg);
	return 0;
}

int hw_ext_alarms_clear_all(hw_ext_registry *reg, const char *ext_id) {
	if (!reg || !ext_id) return -1;
	ext_wrlock(reg);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		ext_wrunlock(reg);
		return -1;
	}
	e->alarm_count = 0;
	ext_wrunlock(reg);
	return 0;
}

size_t hw_ext_alarms_advance_ms(hw_ext_registry *reg, const char *ext_id, uint64_t delta_ms) {
	if (!reg || !ext_id) return 0;
	hw_ext_alarm fired[HW_EXT_MAX_ALARM_FIRES_STEP];
	size_t fire_count = 0;
	hw_ext_alarm_cb cb = NULL;
	void *cb_ud = NULL;
	void *js_ctx = NULL;
	int (*js_on_alarm)(void *, const hw_ext_alarm *, void *) = NULL;
	void *js_ud = NULL;

	ext_wrlock(reg);
	hw_ext_entry *e = find_entry_locked(reg, ext_id);
	if (!e) {
		ext_wrunlock(reg);
		return 0;
	}
	e->virtual_now_ms += delta_ms;
	uint64_t target = e->virtual_now_ms;
	cb = reg->alarm_cb;
	cb_ud = reg->alarm_ud;
	if (reg->has_js && reg->js.on_alarm && e->js_ctx) {
		js_on_alarm = reg->js.on_alarm;
		js_ctx = e->js_ctx;
		js_ud = reg->js.backend_ud;
	}

	while (fire_count < HW_EXT_MAX_ALARM_FIRES_STEP) {
		size_t best_idx = e->alarm_count;
		for (size_t i = 0; i < e->alarm_count; i++) {
			if (e->alarms[i].scheduled_time_ms <= target) {
				if (best_idx == e->alarm_count ||
				    e->alarms[i].scheduled_time_ms < e->alarms[best_idx].scheduled_time_ms) {
					best_idx = i;
				}
			}
		}
		if (best_idx == e->alarm_count) break;
		hw_ext_alarm snap = e->alarms[best_idx];
		fired[fire_count++] = snap;
		if (snap.period_minutes > 0.0) {
			uint64_t period_ms = (uint64_t)(snap.period_minutes * 60000.0);
			if (period_ms == 0) period_ms = 1;
			e->alarms[best_idx].scheduled_time_ms += period_ms;
		} else {
			e->alarms[best_idx] = e->alarms[--e->alarm_count];
		}
	}
	ext_wrunlock(reg);

	for (size_t i = 0; i < fire_count; i++) {
		if (js_on_alarm) (void)js_on_alarm(js_ctx, &fired[i], js_ud);
		if (cb) cb(ext_id, &fired[i], cb_ud);
	}
	return fire_count;
}
