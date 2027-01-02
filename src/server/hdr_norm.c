/*
 * server/hdr_norm.h implementation: response header canonicalizer, deduplicator, and RFC 9110
 * HTTP date and conditional request helpers.
 */
#if !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "hdr_norm.h"

#include <string.h>
#include <time.h>

typedef struct hdr_lit {
	const char *str;
	size_t len;
} hdr_lit;

#define HDR_LIT(s) {s, sizeof(s) - 1}

// Keep order in sync with find_singleton_canonical_idx() indices (0..27).
static const hdr_lit SINGLETON_HEADERS[] = {
    HDR_LIT("Content-Type"),                      // 0
    HDR_LIT("Content-Length"),                    // 1
    HDR_LIT("Content-Encoding"),                  // 2
    HDR_LIT("Content-Range"),                     // 3
    HDR_LIT("Accept-Ranges"),                     // 4
    HDR_LIT("Cache-Control"),                     // 5
    HDR_LIT("ETag"),                              // 6
    HDR_LIT("Last-Modified"),                     // 7
    HDR_LIT("Expires"),                           // 8
    HDR_LIT("Age"),                               // 9
    HDR_LIT("Date"),                              // 10
    HDR_LIT("Location"),                          // 11
    HDR_LIT("Access-Control-Allow-Origin"),       // 12
    HDR_LIT("Access-Control-Allow-Credentials"),  // 13
    HDR_LIT("Access-Control-Allow-Methods"),      // 14
    HDR_LIT("Access-Control-Allow-Headers"),      // 15
    HDR_LIT("Access-Control-Expose-Headers"),     // 16
    HDR_LIT("Access-Control-Max-Age"),            // 17
    HDR_LIT("Cross-Origin-Opener-Policy"),        // 18
    HDR_LIT("Cross-Origin-Embedder-Policy"),      // 19
    HDR_LIT("Cross-Origin-Resource-Policy"),      // 20
    HDR_LIT("Strict-Transport-Security"),         // 21
    HDR_LIT("X-Content-Type-Options"),            // 22
    HDR_LIT("X-Frame-Options"),                   // 23
    HDR_LIT("Referrer-Policy"),                   // 24
    HDR_LIT("Content-Security-Policy"),           // 25
    HDR_LIT("Origin-Agent-Cluster"),              // 26
    HDR_LIT("X-Cache-Status"),                    // 27
};

static const char *const DOW_NAMES[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char *const MON_NAMES[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

static const char DIGITS2[201] = "0001020304050607080910111213141516171819"
                                 "2021222324252627282930313233343536373839"
                                 "4041424344454647484950515253545556575859"
                                 "6061626364656667686970717273747576777879"
                                 "8081828384858687888990919293949596979899";

static const uint8_t ASCII_LOWER_LUT[256] = {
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

// RFC 9110 Section 5.6.2 token character (tchar) lookup table. Rejects CTLs, whitespace, NUL, CR, LF, and ':'.
static const uint8_t TCHAR_LUT[256] = {
    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1,  ['8'] = 1, ['9'] = 1,
    ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1,  ['I'] = 1, ['J'] = 1,
    ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1,  ['S'] = 1, ['T'] = 1,
    ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1, ['a'] = 1, ['b'] = 1,  ['c'] = 1, ['d'] = 1,
    ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1, ['l'] = 1,  ['m'] = 1, ['n'] = 1,
    ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1,  ['w'] = 1, ['x'] = 1,
    ['y'] = 1, ['z'] = 1, ['!'] = 1, ['#'] = 1, ['$'] = 1, ['%'] = 1, ['&'] = 1, ['\''] = 1, ['*'] = 1, ['+'] = 1,
    ['-'] = 1, ['.'] = 1, ['^'] = 1, ['_'] = 1, ['`'] = 1, ['|'] = 1, ['~'] = 1,
};

// Safe field value bytes: HTAB, 0x20..0x7E, and obs-text 0x80..0xFF. Rejects NUL, CR, LF, DEL, and other CTLs.
static const uint8_t SAFE_VAL_LUT[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
};

static inline unsigned char ascii_lower(unsigned char c) {
	return ASCII_LOWER_LUT[c];
}

static inline int ascii_eq_ci_n(const char *a, size_t a_len, const char *b, size_t b_len) {
	if (a_len != b_len) return 0;
	for (size_t i = 0; i < a_len; i++) {
		if (ASCII_LOWER_LUT[(unsigned char)a[i]] != ASCII_LOWER_LUT[(unsigned char)b[i]]) return 0;
	}
	return 1;
}

// Caller must have validated a[0..len) with TCHAR_LUT; no non-letter tchar folds onto [a-z-] under | 0x20.
static inline int ascii_eq_ci_tchar_lc(const char *a, const char *lit_lc, size_t len) {
	for (size_t i = 0; i < len; i++) {
		if (((unsigned char)a[i] | 0x20u) != (unsigned char)lit_lc[i]) return 0;
	}
	return 1;
}

static inline int ascii_eq_ci_lit_lc(const char *a, const char *lit_lc, size_t len) {
	for (size_t i = 0; i < len; i++) {
		if (ASCII_LOWER_LUT[(unsigned char)a[i]] != (unsigned char)lit_lc[i]) return 0;
	}
	return 1;
}

static inline int ascii_eq_ci_n_cstr(const char *a, size_t a_len, const char *b) {
	for (size_t i = 0; i < a_len; i++) {
		unsigned char bc = (unsigned char)b[i];
		if (bc == '\0' || ASCII_LOWER_LUT[(unsigned char)a[i]] != ASCII_LOWER_LUT[bc]) return 0;
	}
	return b[a_len] == '\0';
}

static inline int is_tchar(unsigned char c) {
	return TCHAR_LUT[c];
}

// Reject NUL, CR, LF, DEL, and non-HTAB control characters in field values.
static inline int value_is_safe(const char *val, size_t len) {
	uint8_t ok = 1;
	for (size_t i = 0; i < len; i++) ok &= SAFE_VAL_LUT[(unsigned char)val[i]];
	return ok;
}

static inline void trim_ows(const char **p, size_t *len) {
	const char *s = *p;
	size_t n = *len;
	while (n > 0 && (s[0] == ' ' || s[0] == '\t')) {
		s++;
		n--;
	}
	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
	*p = s;
	*len = n;
}

static int is_strip_header(const char *name, size_t name_len) {
	switch (name_len) {
	case 6:
		return ascii_eq_ci_tchar_lc(name, "server", 6);
	case 9:
		return ascii_eq_ci_tchar_lc(name, "x-runtime", 9);
	case 11:
		return ascii_eq_ci_tchar_lc(name, "x-generator", 11);
	case 12:
		return ascii_eq_ci_tchar_lc(name, "x-powered-by", 12);
	case 16:
		return ascii_eq_ci_tchar_lc(name, "x-aspnet-version", 16);
	case 19:
		return ascii_eq_ci_tchar_lc(name, "x-aspnetmvc-version", 19);
	default:
		return 0;
	}
}

static const hdr_lit *find_singleton_canonical_idx(const char *name, size_t name_len, int *idx_out) {
	int idx = -1;
	switch (name_len) {
	case 3:
		if (ascii_eq_ci_tchar_lc(name, "age", 3)) idx = 9;
		break;
	case 4: {
		unsigned char c0 = (unsigned char)name[0] | 0x20u;
		if (c0 == 'd' && ascii_eq_ci_tchar_lc(name, "date", 4)) {
			idx = 10;
		} else if (c0 == 'e' && ascii_eq_ci_tchar_lc(name, "etag", 4)) {
			idx = 6;
		}
		break;
	}
	case 7:
		if (ascii_eq_ci_tchar_lc(name, "expires", 7)) idx = 8;
		break;
	case 8:
		if (ascii_eq_ci_tchar_lc(name, "location", 8)) idx = 11;
		break;
	case 12:
		if (ascii_eq_ci_tchar_lc(name, "content-type", 12)) idx = 0;
		break;
	case 13: {
		unsigned char c0 = (unsigned char)name[0] | 0x20u;
		if (c0 == 'a' && ascii_eq_ci_tchar_lc(name, "accept-ranges", 13)) {
			idx = 4;
		} else if (c0 == 'l' && ascii_eq_ci_tchar_lc(name, "last-modified", 13)) {
			idx = 7;
		} else if (c0 == 'c') {
			unsigned char c1 = (unsigned char)name[1] | 0x20u;
			if (c1 == 'a' && ascii_eq_ci_tchar_lc(name, "cache-control", 13)) {
				idx = 5;
			} else if (c1 == 'o' && ascii_eq_ci_tchar_lc(name, "content-range", 13)) {
				idx = 3;
			}
		}
		break;
	}
	case 14: {
		unsigned char c0 = (unsigned char)name[0] | 0x20u;
		if (c0 == 'c' && ascii_eq_ci_tchar_lc(name, "content-length", 14)) {
			idx = 1;
		} else if (c0 == 'x' && ascii_eq_ci_tchar_lc(name, "x-cache-status", 14)) {
			idx = 27;
		}
		break;
	}
	case 15: {
		unsigned char c0 = (unsigned char)name[0] | 0x20u;
		if (c0 == 'r' && ascii_eq_ci_tchar_lc(name, "referrer-policy", 15)) {
			idx = 24;
		} else if (c0 == 'x' && ascii_eq_ci_tchar_lc(name, "x-frame-options", 15)) {
			idx = 23;
		}
		break;
	}
	case 16:
		if (ascii_eq_ci_tchar_lc(name, "content-encoding", 16)) idx = 2;
		break;
	case 20:
		if (ascii_eq_ci_tchar_lc(name, "origin-agent-cluster", 20)) idx = 26;
		break;
	case 22: {
		unsigned char c0 = (unsigned char)name[0] | 0x20u;
		if (c0 == 'a' && ascii_eq_ci_tchar_lc(name, "access-control-max-age", 22)) {
			idx = 17;
		} else if (c0 == 'x' && ascii_eq_ci_tchar_lc(name, "x-content-type-options", 22)) {
			idx = 22;
		}
		break;
	}
	case 23:
		if (ascii_eq_ci_tchar_lc(name, "content-security-policy", 23)) idx = 25;
		break;
	case 25:
		if (ascii_eq_ci_tchar_lc(name, "strict-transport-security", 25)) idx = 21;
		break;
	case 26:
		if (ascii_eq_ci_tchar_lc(name, "cross-origin-opener-policy", 26)) idx = 18;
		break;
	case 27:
		if (ascii_eq_ci_tchar_lc(name, "access-control-allow-origin", 27)) idx = 12;
		break;
	case 28: {
		unsigned char c0 = (unsigned char)name[0] | 0x20u;
		if (c0 == 'a') {
			unsigned char c21 = (unsigned char)name[21] | 0x20u;
			if (c21 == 'm' && ascii_eq_ci_tchar_lc(name, "access-control-allow-methods", 28)) {
				idx = 14;
			} else if (c21 == 'h' && ascii_eq_ci_tchar_lc(name, "access-control-allow-headers", 28)) {
				idx = 15;
			}
		} else if (c0 == 'c') {
			unsigned char c13 = (unsigned char)name[13] | 0x20u;
			if (c13 == 'e' && ascii_eq_ci_tchar_lc(name, "cross-origin-embedder-policy", 28)) {
				idx = 19;
			} else if (c13 == 'r' && ascii_eq_ci_tchar_lc(name, "cross-origin-resource-policy", 28)) {
				idx = 20;
			}
		}
		break;
	}
	case 29:
		if (ascii_eq_ci_tchar_lc(name, "access-control-expose-headers", 29)) idx = 16;
		break;
	case 32:
		if (ascii_eq_ci_tchar_lc(name, "access-control-allow-credentials", 32)) idx = 13;
		break;
	default:
		return NULL;
	}
	if (idx < 0) return NULL;
	if (idx_out) *idx_out = idx;
	return &SINGLETON_HEADERS[idx];
}

static inline const hdr_lit *find_singleton_canonical(const char *name, size_t name_len) {
	return find_singleton_canonical_idx(name, name_len, NULL);
}

static int hdr_list_find(const hw_hdr_list *hl, const char *name, size_t name_len) {
	for (size_t i = 0; i < hl->count; i++) {
		if (ascii_eq_ci_n_cstr(name, name_len, hl->items[i].name)) return (int)i;
	}
	return -1;
}

static int vary_has_token_n(const char *existing, size_t existing_len, const char *tok, size_t tok_len) {
	size_t pos = 0;
	while (pos < existing_len) {
		const char *comma = memchr(existing + pos, ',', existing_len - pos);
		size_t seg_end = comma ? (size_t)(comma - existing) : existing_len;
		const char *seg = existing + pos;
		size_t seg_len = seg_end - pos;
		trim_ows(&seg, &seg_len);
		if (ascii_eq_ci_n(seg, seg_len, tok, tok_len)) return 1;
		if (!comma) break;
		pos = seg_end + 1;
	}
	return 0;
}

static int hdr_list_merge_vary(hw_hdr_list *hl, const char *val, size_t val_len) {
	int idx = hdr_list_find(hl, "Vary", 4);
	size_t cur_len = (idx >= 0) ? strlen(hl->items[idx].value) : 0;
	size_t pos = 0;

	while (pos < val_len) {
		size_t start = pos;
		const char *comma = memchr(val + pos, ',', val_len - pos);
		pos = comma ? (size_t)(comma - val) : val_len;
		const char *tok = val + start;
		size_t tok_len = pos - start;
		if (comma) pos++;

		trim_ows(&tok, &tok_len);
		if (tok_len == 0) continue;

		if (tok_len == 1 && tok[0] == '*') {
			if (idx < 0) {
				if (hl->count >= HW_HDR_LIST_MAX) return -1;
				idx = (int)hl->count++;
				memcpy(hl->items[idx].name, "Vary", 5);
			}
			memcpy(hl->items[idx].value, "*", 2);
			return 0;
		}

		if (idx >= 0 && cur_len == 1 && hl->items[idx].value[0] == '*') return 0;

		if (idx < 0) {
			if (hl->count >= HW_HDR_LIST_MAX || tok_len >= HW_HDR_VAL_MAX) return -1;
			idx = (int)hl->count++;
			memcpy(hl->items[idx].name, "Vary", 5);
			memcpy(hl->items[idx].value, tok, tok_len);
			hl->items[idx].value[tok_len] = '\0';
			cur_len = tok_len;
			continue;
		}

		if (vary_has_token_n(hl->items[idx].value, cur_len, tok, tok_len)) continue;

		size_t sep_len = cur_len > 0 ? 2 : 0;
		if (cur_len + sep_len + tok_len >= HW_HDR_VAL_MAX) return -1;
		if (sep_len > 0) {
			hl->items[idx].value[cur_len] = ',';
			hl->items[idx].value[cur_len + 1] = ' ';
		}
		memcpy(hl->items[idx].value + cur_len + sep_len, tok, tok_len);
		cur_len += sep_len + tok_len;
		hl->items[idx].value[cur_len] = '\0';
	}
	return 0;
}

static int hdr_list_add_n(hw_hdr_list *hl, const char *name, size_t name_len, const char *value, size_t val_len) {
	if (!hl || !name || !value) return -1;
	if (name_len == 0 || name_len >= HW_HDR_NAME_MAX) return -1;

	for (size_t i = 0; i < name_len; i++) {
		if (!is_tchar((unsigned char)name[i])) return -1;
	}
	// Validate raw value bytes before trimming so trailing CR/LF injection is rejected.
	if (!value_is_safe(value, val_len)) return -1;

	trim_ows(&value, &val_len);
	if (val_len >= HW_HDR_VAL_MAX) return -1;

	if (is_strip_header(name, name_len)) return 0;

	if (name_len == 4 && ascii_eq_ci_tchar_lc(name, "vary", 4)) return hdr_list_merge_vary(hl, value, val_len);

	const hdr_lit *canon = find_singleton_canonical(name, name_len);
	if (canon) {
		size_t clen = canon->len;
		int idx = hdr_list_find(hl, canon->str, clen);
		if (idx >= 0) {
			memcpy(hl->items[idx].name, canon->str, clen + 1);
			memcpy(hl->items[idx].value, value, val_len);
			hl->items[idx].value[val_len] = '\0';
			return 0;
		}
		if (hl->count >= HW_HDR_LIST_MAX) return -1;
		hw_hdr_entry *e = &hl->items[hl->count++];
		memcpy(e->name, canon->str, clen + 1);
		memcpy(e->value, value, val_len);
		e->value[val_len] = '\0';
		return 0;
	}

	if (hl->count >= HW_HDR_LIST_MAX) return -1;
	hw_hdr_entry *e = &hl->items[hl->count++];
	memcpy(e->name, name, name_len);
	e->name[name_len] = '\0';
	memcpy(e->value, value, val_len);
	e->value[val_len] = '\0';
	return 0;
}

void hw_hdr_list_init(hw_hdr_list *hl) {
	if (!hl) return;
	hl->count = 0;
}

int hw_hdr_list_add(hw_hdr_list *hl, const char *name, const char *value) {
	if (!hl || !name || !value) return -1;
	return hdr_list_add_n(hl, name, strlen(name), value, strlen(value));
}

int hw_hdr_list_format(const hw_hdr_list *hl, char *out, size_t cap, size_t *len_out) {
	if (!hl || !out || cap == 0) return -1;

	size_t pos = 0;
	for (size_t i = 0; i < hl->count; i++) {
		size_t nlen = strlen(hl->items[i].name);
		size_t vlen = strlen(hl->items[i].value);
		size_t need = nlen + 2 + vlen + 2;
		if (need >= cap - pos) return -1;
		memcpy(out + pos, hl->items[i].name, nlen);
		pos += nlen;
		out[pos++] = ':';
		out[pos++] = ' ';
		memcpy(out + pos, hl->items[i].value, vlen);
		pos += vlen;
		out[pos++] = '\r';
		out[pos++] = '\n';
	}
	out[pos] = '\0';
	if (len_out) *len_out = pos;
	return 0;
}

static int find_crlf_line(const uint8_t *buf, size_t len, size_t start, size_t *line_end) {
	size_t i = start;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	while (i + 8 <= len) {
		uint64_t w;
		memcpy(&w, buf + i, 8);
		uint64_t m0 = (w - 0x0101010101010101ULL) & ~w;
		uint64_t x0a = w ^ 0x0a0a0a0a0a0a0a0aULL;
		uint64_t m0a = (x0a - 0x0101010101010101ULL) & ~x0a;
		uint64_t x0d = w ^ 0x0d0d0d0d0d0d0d0dULL;
		uint64_t m0d = (x0d - 0x0101010101010101ULL) & ~x0d;
		uint64_t m = (m0 | m0a | m0d) & 0x8080808080808080ULL;
		if (m) {
			i += (size_t)(__builtin_ctzll(m) >> 3);
			if (buf[i] == '\r' && i + 1 < len && buf[i + 1] == '\n') {
				*line_end = i;
				return 0;
			}
			return -1;
		}
		i += 8;
	}
#endif
	for (; i < len; i++) {
		uint8_t c = buf[i];
		if (c == '\0' || c == '\n') return -1;
		if (c == '\r') {
			if (i + 1 >= len || buf[i + 1] != '\n') return -1;
			*line_end = i;
			return 0;
		}
	}
	return -1;
}

// Single-pass HTTP/1.1 header line parser: finds CRLF, rejects NUL/bare LF/obs-fold, validates
// name tchars, locates ':', validates value bytes (recording non-CRLF CTL/DEL via *val_safe),
// and trims OWS from value.
// Returns:
//   0  parsed header line, *next_pos points past "\r\n"
//   1  empty line ("\r\n" terminator), *next_pos points past "\r\n"
//  -1  malformed framing, obs-fold, invalid name token, or overflow
static inline int parse_hdr_line(const uint8_t *buf, size_t len, size_t pos, const char **name_out, size_t *nlen_out,
                                 const char **val_out, size_t *vlen_out, int *val_safe_out, size_t *next_pos_out) {
	if (pos >= len) return -1;
	uint8_t c0 = buf[pos];
	if (c0 == '\r') {
		if (pos + 1 >= len || buf[pos + 1] != '\n') return -1;
		*next_pos_out = pos + 2;
		return 1;
	}
	if (c0 == ' ' || c0 == '\t') return -1;

	size_t i = pos;
	while (i < len) {
		uint8_t c = buf[i];
		if (TCHAR_LUT[c]) {
			i++;
			continue;
		}
		if (c == ':') break;
		return -1;
	}
	if (i >= len) return -1;
	size_t nlen = i - pos;
	if (nlen == 0 || nlen >= HW_HDR_NAME_MAX) return -1;

	size_t vstart = i + 1;
	i = vstart;
	int val_safe = 1;
	while (i < len) {
		uint8_t c = buf[i];
		if ((uint8_t)(c - 0x20u) < 0x5fu || SAFE_VAL_LUT[c]) {
			i++;
			continue;
		}
		if (c == '\r') {
			if (i + 1 >= len || buf[i + 1] != '\n') return -1;
			size_t vend = i;
			while (vstart < vend && (buf[vstart] == ' ' || buf[vstart] == '\t')) vstart++;
			while (vend > vstart && (buf[vend - 1] == ' ' || buf[vend - 1] == '\t')) vend--;
			size_t vlen = vend - vstart;
			if (vlen >= HW_HDR_VAL_MAX) return -1;
			*name_out = (const char *)(buf + pos);
			*nlen_out = nlen;
			*val_out = (const char *)(buf + vstart);
			*vlen_out = vlen;
			*val_safe_out = val_safe;
			*next_pos_out = i + 2;
			return 0;
		}
		if (c == '\0' || c == '\n') return -1;
		val_safe = 0;
		i++;
	}
	return -1;
}

static int status_line_valid(const uint8_t *line, size_t len) {
	// Minimum status line: "HTTP/1.x NNN" (12 bytes).
	if (len < 12) return 0;
	if (memcmp(line, "HTTP/1.", 7) != 0) return 0;
	if (line[7] < '0' || line[7] > '9') return 0;
	if (line[8] != ' ') return 0;
	if (line[9] < '0' || line[9] > '9' || line[10] < '0' || line[10] > '9' || line[11] < '0' || line[11] > '9') {
		return 0;
	}
	if (len > 12) {
		if (line[12] != ' ') return 0;
		for (size_t i = 13; i < len; i++) {
			if (!SAFE_VAL_LUT[line[i]]) return 0;
		}
	}
	return 1;
}

typedef struct hdr_slice {
	const char *name;
	size_t nlen;
	const char *val;
	size_t vlen;
} hdr_slice;

static int slice_merge_vary(hdr_slice *slices, size_t *count, int *vary_idx, char *vary_buf, size_t *vary_len,
                            const char *val, size_t val_len) {
	size_t pos = 0;
	while (pos < val_len) {
		size_t start = pos;
		const char *comma = memchr(val + pos, ',', val_len - pos);
		pos = comma ? (size_t)(comma - val) : val_len;
		const char *tok = val + start;
		size_t tok_len = pos - start;
		if (comma) pos++;

		trim_ows(&tok, &tok_len);
		if (tok_len == 0) continue;

		if (tok_len == 1 && tok[0] == '*') {
			if (*vary_idx < 0) {
				if (*count >= HW_HDR_LIST_MAX) return -1;
				*vary_idx = (int)(*count)++;
				slices[*vary_idx].name = "Vary";
				slices[*vary_idx].nlen = 4;
				slices[*vary_idx].val = vary_buf;
			}
			vary_buf[0] = '*';
			vary_buf[1] = '\0';
			*vary_len = 1;
			slices[*vary_idx].vlen = 1;
			return 0;
		}

		if (*vary_idx >= 0 && *vary_len == 1 && vary_buf[0] == '*') return 0;

		if (*vary_idx < 0) {
			if (*count >= HW_HDR_LIST_MAX || tok_len >= HW_HDR_VAL_MAX) return -1;
			*vary_idx = (int)(*count)++;
			memcpy(vary_buf, tok, tok_len);
			vary_buf[tok_len] = '\0';
			*vary_len = tok_len;
			slices[*vary_idx].name = "Vary";
			slices[*vary_idx].nlen = 4;
			slices[*vary_idx].val = vary_buf;
			slices[*vary_idx].vlen = tok_len;
			continue;
		}

		if (vary_has_token_n(vary_buf, *vary_len, tok, tok_len)) continue;

		size_t cur_len = *vary_len;
		size_t sep_len = cur_len > 0 ? 2 : 0;
		if (cur_len + sep_len + tok_len >= HW_HDR_VAL_MAX) return -1;
		if (sep_len > 0) {
			vary_buf[cur_len] = ',';
			vary_buf[cur_len + 1] = ' ';
		}
		memcpy(vary_buf + cur_len + sep_len, tok, tok_len);
		*vary_len = cur_len + sep_len + tok_len;
		vary_buf[*vary_len] = '\0';
		slices[*vary_idx].vlen = *vary_len;
	}
	return 0;
}

static int token_list_has_n(const char *val, size_t len, const char *tok, size_t tlen) {
	size_t i = 0;
	while (i < len) {
		while (i < len && (val[i] == ' ' || val[i] == '\t' || val[i] == ',')) i++;
		size_t start = i;
		while (i < len && val[i] != ',') i++;
		size_t end = i;
		while (end > start && (val[end - 1] == ' ' || val[end - 1] == '\t')) end--;
		if (end - start == tlen && ascii_eq_ci_lit_lc(val + start, tok, tlen)) return 1;
	}
	return 0;
}

static int parse_u64_strict_n(const char *s, size_t len, uint64_t *out) {
	if (len == 0) return -1;
	uint64_t v = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < '0' || c > '9') return -1;
		uint64_t d = (uint64_t)(c - '0');
		if (v > (UINT64_MAX - d) / 10ULL) return -1;
		v = v * 10ULL + d;
	}
	*out = v;
	return 0;
}

static inline int slice_append_validated(hdr_slice *slices, size_t *count, uint32_t *seen_singletons,
                                         int8_t singleton_pos[32], int *vary_idx, char *vary_buf, size_t *vary_len,
                                         const char *name, size_t name_len, const char *value, size_t val_len) {
	if (is_strip_header(name, name_len)) return 0;

	if (name_len == 4 && ascii_eq_ci_tchar_lc(name, "vary", 4)) {
		return slice_merge_vary(slices, count, vary_idx, vary_buf, vary_len, value, val_len);
	}

	int sidx = -1;
	const hdr_lit *canon = find_singleton_canonical_idx(name, name_len, &sidx);
	if (canon) {
		uint32_t bit = 1u << (unsigned)sidx;
		if (*seen_singletons & bit) {
			int idx = singleton_pos[sidx];
			slices[idx].val = value;
			slices[idx].vlen = val_len;
			return 0;
		}
		if (*count >= HW_HDR_LIST_MAX) return -1;
		int idx = (int)(*count)++;
		slices[idx].name = canon->str;
		slices[idx].nlen = canon->len;
		slices[idx].val = value;
		slices[idx].vlen = val_len;
		singleton_pos[sidx] = (int8_t)idx;
		*seen_singletons |= bit;
		return 0;
	}

	if (*count >= HW_HDR_LIST_MAX) return -1;
	size_t idx = (*count)++;
	slices[idx].name = name;
	slices[idx].nlen = name_len;
	slices[idx].val = value;
	slices[idx].vlen = val_len;
	return 0;
}

static int slices_emit_http1_head(const uint8_t *status_line, size_t status_len, const hdr_slice *slices, size_t count,
                                  const char *extra_conn_line, size_t extra_conn_len, uint8_t *out, size_t out_cap,
                                  size_t *out_len) {
	size_t written = 0;
	if (status_len + 2 > out_cap) return -1;
	memcpy(out, status_line, status_len);
	written += status_len;
	out[written++] = '\r';
	out[written++] = '\n';

	for (size_t i = 0; i < count; i++) {
		size_t nlen = slices[i].nlen;
		size_t vlen = slices[i].vlen;
		size_t need = nlen + 2 + vlen + 2;
		if (need > out_cap - written) return -1;
		memcpy(out + written, slices[i].name, nlen);
		written += nlen;
		out[written++] = ':';
		out[written++] = ' ';
		memcpy(out + written, slices[i].val, vlen);
		written += vlen;
		out[written++] = '\r';
		out[written++] = '\n';
	}

	if (extra_conn_len > 0) {
		if (extra_conn_len > out_cap - written) return -1;
		memcpy(out + written, extra_conn_line, extra_conn_len);
		written += extra_conn_len;
	}

	if (2 > out_cap - written) return -1;
	out[written++] = '\r';
	out[written++] = '\n';
	if (written < out_cap) out[written] = '\0';
	if (out_len) *out_len = written;
	return 0;
}

int hw_hdr_normalize_http1_head(const uint8_t *raw_head, size_t raw_len, uint8_t *out, size_t out_cap,
                                size_t *out_len) {
	if (!raw_head || raw_len == 0 || !out || out_cap == 0) return -1;

	size_t line_end = 0;
	if (find_crlf_line(raw_head, raw_len, 0, &line_end) != 0) return -1;
	if (!status_line_valid(raw_head, line_end)) return -1;

	size_t status_len = line_end;
	size_t pos = line_end + 2;

	hdr_slice slices[HW_HDR_LIST_MAX];
	int8_t singleton_pos[32];
	size_t count = 0;
	char vary_buf[HW_HDR_VAL_MAX];
	size_t vary_len = 0;
	int vary_idx = -1;
	uint32_t seen_singletons = 0;

	int found_end = 0;
	while (pos < raw_len) {
		const char *name = NULL;
		const char *value = NULL;
		size_t name_len = 0, val_len = 0, next_pos = 0;
		int val_safe = 0;
		int prc = parse_hdr_line(raw_head, raw_len, pos, &name, &name_len, &value, &val_len, &val_safe, &next_pos);
		if (prc < 0) return -1;
		if (prc == 1) {
			found_end = 1;
			break;
		}
		if (!val_safe) return -1;
		if (slice_append_validated(slices, &count, &seen_singletons, singleton_pos, &vary_idx, vary_buf, &vary_len,
		                           name, name_len, value, val_len) != 0) {
			return -1;
		}
		pos = next_pos;
	}

	if (!found_end) return -1;
	return slices_emit_http1_head(raw_head, status_len, slices, count, NULL, 0, out, out_cap, out_len);
}

int hw_hdr_rewrite_rproxy_head(const uint8_t *raw_head, size_t raw_len, const char *extra_hdrs, int req_is_head,
                               int req_is_upgrade, int client_keepalive_ok, uint8_t *out, size_t out_cap,
                               size_t *out_len, hw_rproxy_head_meta *meta, int *bad_framing) {
	if (bad_framing) *bad_framing = 0;
	if (!raw_head || raw_len == 0 || !out || out_cap == 0 || !meta) return -1;
	memset(meta, 0, sizeof(*meta));

	size_t line_end = 0;
	if (find_crlf_line(raw_head, raw_len, 0, &line_end) != 0) {
		if (bad_framing) *bad_framing = 1;
		return -1;
	}
	if (!status_line_valid(raw_head, line_end) || (raw_head[7] != '0' && raw_head[7] != '1')) {
		if (bad_framing) *bad_framing = 1;
		return -1;
	}
	size_t status_len = line_end;
	int is_http11 = (raw_head[7] == '1');
	int status = (raw_head[9] - '0') * 100 + (raw_head[10] - '0') * 10 + (raw_head[11] - '0');
	meta->status = status;

	if ((status == 101 && req_is_upgrade) || (status >= 100 && status < 200)) {
		meta->is_1xx_or_101 = 1;
		return 1;
	}

	hdr_slice slices[HW_HDR_LIST_MAX];
	int8_t singleton_pos[32];
	size_t count = 0;
	char vary_buf[HW_HDR_VAL_MAX];
	size_t vary_len = 0;
	int vary_idx = -1;
	uint32_t seen_singletons = 0;

	int conn_close = 0, conn_ka = 0;
	int found_end = 0;
	size_t pos = line_end + 2;
	while (pos < raw_len) {
		const char *name = NULL;
		const char *value = NULL;
		size_t name_len = 0, val_len = 0, next_pos = 0;
		int val_safe = 0;
		int prc = parse_hdr_line(raw_head, raw_len, pos, &name, &name_len, &value, &val_len, &val_safe, &next_pos);
		if (prc < 0) return -1;
		if (prc == 1) {
			found_end = 1;
			break;
		}
		pos = next_pos;

		if (name_len == 10) {
			unsigned char c0 = (unsigned char)name[0] | 0x20u;
			if (c0 == 'c' && ascii_eq_ci_tchar_lc(name, "connection", 10)) {
				if (val_safe) {
					if (token_list_has_n(value, val_len, "close", 5)) conn_close = 1;
					if (token_list_has_n(value, val_len, "keep-alive", 10)) conn_ka = 1;
				}
				continue;
			}
			if (c0 == 'k' && ascii_eq_ci_tchar_lc(name, "keep-alive", 10)) {
				continue;
			}
		} else if (name_len == 17 && ascii_eq_ci_tchar_lc(name, "transfer-encoding", 17)) {
			if (!val_safe) return -1;
			meta->has_te = 1;
			if (token_list_has_n(value, val_len, "chunked", 7)) meta->te_chunked = 1;
		} else if (name_len == 14 && ascii_eq_ci_tchar_lc(name, "content-length", 14)) {
			uint64_t parsed = 0;
			if (!val_safe || parse_u64_strict_n(value, val_len, &parsed) != 0 || meta->has_cl) {
				if (bad_framing) *bad_framing = 1;
				return -1;
			}
			meta->has_cl = 1;
			meta->cl = parsed;
		} else if (!val_safe) {
			return -1;
		}

		if (slice_append_validated(slices, &count, &seen_singletons, singleton_pos, &vary_idx, vary_buf, &vary_len,
		                           name, name_len, value, val_len) != 0) {
			return -1;
		}
	}

	if (!found_end) return -1;
	if (meta->has_te && meta->has_cl) {
		if (bad_framing) *bad_framing = 1;
		return -1;
	}

	meta->up_keepalive = is_http11 ? !conn_close : conn_ka;
	int is_body_eof = (!req_is_head && status != 204 && status != 304 && !meta->te_chunked && !meta->has_cl);
	if (is_body_eof) meta->up_keepalive = 0;

	if (extra_hdrs && extra_hdrs[0]) {
		const uint8_t *ep = (const uint8_t *)extra_hdrs;
		size_t elen = strlen(extra_hdrs);
		size_t epos = 0;
		while (epos < elen) {
			const char *ename = NULL;
			const char *eval = NULL;
			size_t enlen = 0, evlen = 0, next_epos = 0;
			int eval_safe = 0;
			int prc = parse_hdr_line(ep, elen, epos, &ename, &enlen, &eval, &evlen, &eval_safe, &next_epos);
			if (prc < 0) return -1;
			epos = next_epos;
			if (prc == 1) continue;
			if (enlen == 10 &&
			    (ascii_eq_ci_tchar_lc(ename, "connection", 10) || ascii_eq_ci_tchar_lc(ename, "keep-alive", 10))) {
				continue;
			}
			if (!eval_safe) return -1;
			if (slice_append_validated(slices, &count, &seen_singletons, singleton_pos, &vary_idx, vary_buf, &vary_len,
			                           ename, enlen, eval, evlen) != 0) {
				return -1;
			}
		}
	}

	int keep_client = (client_keepalive_ok && !is_body_eof) ? 1 : 0;
	meta->client_keepalive = keep_client;
	static const char ka_line[] = "Connection: keep-alive\r\n";
	static const char close_line[] = "Connection: close\r\n";
	const char *conn_line = keep_client ? ka_line : close_line;
	size_t conn_len = keep_client ? (sizeof(ka_line) - 1) : (sizeof(close_line) - 1);

	return slices_emit_http1_head(raw_head, status_len, slices, count, conn_line, conn_len, out, out_cap, out_len);
}

static int parse_digits(const char *s, size_t n, int *out) {
	int v = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < '0' || c > '9') return -1;
		v = v * 10 + (int)(c - '0');
	}
	*out = v;
	return 0;
}

static int is_leap_year(int year) {
	return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

static int days_in_month(int year, int month) {
	static const int days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (month == 2 && is_leap_year(year)) return 29;
	return days[month - 1];
}

// Civil date (proleptic Gregorian) to days since 1970-01-01 (Howard Hinnant's algorithm).
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
	y -= (m <= 2);
	int64_t era = (y >= 0 ? y : y - 399) / 400;
	unsigned yoe = (unsigned)(y - era * 400);
	unsigned mp = m > 2 ? m - 3 : m + 9;
	unsigned doy = (153 * mp + 2) / 5 + d - 1;
	unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + (int64_t)doe - 719468;
}

// Days since 1970-01-01 to proleptic Gregorian (Howard Hinnant's inverse algorithm).
static void civil_from_days(int64_t z, int64_t *y_out, unsigned *m_out, unsigned *d_out) {
	z += 719468;
	int64_t era = (z >= 0 ? z : z - 146096) / 146097;
	unsigned doe = (unsigned)(z - era * 146097);
	unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	int64_t y = (int64_t)yoe + era * 400;
	unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	unsigned mp = (5 * doy + 2) / 153;
	unsigned d = doy - (153 * mp + 2) / 5 + 1;
	unsigned m = mp < 10 ? mp + 3 : mp - 9;
	*y_out = y + (m <= 2);
	*m_out = m;
	*d_out = d;
}

int hw_http_format_date(int64_t unix_sec, char *out, size_t cap) {
	if (!out || cap < 30) return -1;

	time_t t = (time_t)unix_sec;
	if ((int64_t)t != unix_sec) return -1;

	int64_t days = unix_sec / 86400;
	int64_t sod = unix_sec % 86400;
	if (sod < 0) {
		days--;
		sod += 86400;
	}

	int64_t year = 0;
	unsigned month = 0, day = 0;
	civil_from_days(days, &year, &month, &day);
	if (year < 0 || year > 9999) return -1;

	int wday = (int)((days + 4) % 7);
	if (wday < 0) wday += 7;

	unsigned hour = (unsigned)(sod / 3600);
	unsigned rem = (unsigned)(sod % 3600);
	unsigned min = rem / 60;
	unsigned sec = rem % 60;

	memcpy(out, DOW_NAMES[wday], 3);
	out[3] = ',';
	out[4] = ' ';
	memcpy(out + 5, DIGITS2 + day * 2, 2);
	out[7] = ' ';
	memcpy(out + 8, MON_NAMES[month - 1], 3);
	out[11] = ' ';
	memcpy(out + 12, DIGITS2 + (unsigned)(year / 100) * 2, 2);
	memcpy(out + 14, DIGITS2 + (unsigned)(year % 100) * 2, 2);
	out[16] = ' ';
	memcpy(out + 17, DIGITS2 + hour * 2, 2);
	out[19] = ':';
	memcpy(out + 20, DIGITS2 + min * 2, 2);
	out[22] = ':';
	memcpy(out + 23, DIGITS2 + sec * 2, 2);
	memcpy(out + 25, " GMT", 4);
	out[29] = '\0';
	return 0;
}

#define TAG3(a, b, c) (((uint32_t)(uint8_t)(a) << 16) | ((uint32_t)(uint8_t)(b) << 8) | (uint32_t)(uint8_t)(c))

static int parse_dow3(const char *s) {
	switch (TAG3(s[0], s[1], s[2])) {
	case TAG3('S', 'u', 'n'):
	case TAG3('M', 'o', 'n'):
	case TAG3('T', 'u', 'e'):
	case TAG3('W', 'e', 'd'):
	case TAG3('T', 'h', 'u'):
	case TAG3('F', 'r', 'i'):
	case TAG3('S', 'a', 't'):
		return 1;
	default:
		return 0;
	}
}

static int parse_mon3(const char *s) {
	switch (TAG3(s[0], s[1], s[2])) {
	case TAG3('J', 'a', 'n'):
		return 1;
	case TAG3('F', 'e', 'b'):
		return 2;
	case TAG3('M', 'a', 'r'):
		return 3;
	case TAG3('A', 'p', 'r'):
		return 4;
	case TAG3('M', 'a', 'y'):
		return 5;
	case TAG3('J', 'u', 'n'):
		return 6;
	case TAG3('J', 'u', 'l'):
		return 7;
	case TAG3('A', 'u', 'g'):
		return 8;
	case TAG3('S', 'e', 'p'):
		return 9;
	case TAG3('O', 'c', 't'):
		return 10;
	case TAG3('N', 'o', 'v'):
		return 11;
	case TAG3('D', 'e', 'c'):
		return 12;
	default:
		return 0;
	}
}

int hw_http_parse_date(const char *s, int64_t *unix_sec_out) {
	if (!s || !unix_sec_out) return -1;

	size_t len = strlen(s);
	trim_ows(&s, &len);
	// IMF-fixdate is always 29 bytes: "Mon, 14 Dec 2026 22:57:06 GMT".
	if (len != 29) return -1;
	if (!parse_dow3(s)) return -1;

	if (s[3] != ',' || s[4] != ' ' || s[7] != ' ' || s[11] != ' ' || s[16] != ' ' || s[19] != ':' || s[22] != ':') {
		return -1;
	}
	if (memcmp(s + 25, " GMT", 4) != 0) return -1;

	int month = parse_mon3(s + 8);
	if (month == 0) return -1;

	int day = 0, year = 0, hour = 0, min = 0, sec = 0;
	if (parse_digits(s + 5, 2, &day) != 0 || parse_digits(s + 12, 4, &year) != 0 ||
	    parse_digits(s + 17, 2, &hour) != 0 || parse_digits(s + 20, 2, &min) != 0 ||
	    parse_digits(s + 23, 2, &sec) != 0) {
		return -1;
	}

	if (day < 1 || day > days_in_month(year, month)) return -1;
	if (hour > 23 || min > 59 || sec > 59) return -1;

	int64_t days = days_from_civil(year, (unsigned)month, (unsigned)day);
	*unix_sec_out = days * 86400 + (int64_t)hour * 3600 + (int64_t)min * 60 + sec;
	return 0;
}

int hw_http_if_modified_since_304(const char *ims_hdr, int64_t mtime_sec) {
	if (!ims_hdr) return 0;
	int64_t ims_sec = 0;
	if (hw_http_parse_date(ims_hdr, &ims_sec) != 0) return 0;
	return mtime_sec <= ims_sec ? 1 : 0;
}

static int is_strong_etag(const char *s, size_t len) {
	if (len < 2 || s[0] != '"' || s[len - 1] != '"') return 0;
	for (size_t i = 1; i + 1 < len; i++) {
		if (s[i] == '"') return 0;
	}
	return 1;
}

int hw_http_if_range_matches(const char *if_range_hdr, const char *etag, int64_t mtime_sec) {
	if (!if_range_hdr) return 0;

	size_t len = strlen(if_range_hdr);
	trim_ows(&if_range_hdr, &len);
	if (len == 0) return 0;

	// Weak entity-tags never match If-Range (RFC 9110 Section 13.1.5).
	if (len >= 2 && (if_range_hdr[0] == 'W' || if_range_hdr[0] == 'w') && if_range_hdr[1] == '/') return 0;

	if (if_range_hdr[0] == '"') {
		if (!etag || !is_strong_etag(if_range_hdr, len)) return 0;
		size_t etag_len = strlen(etag);
		trim_ows(&etag, &etag_len);
		if (!is_strong_etag(etag, etag_len)) return 0;
		return len == etag_len && memcmp(if_range_hdr, etag, len) == 0 ? 1 : 0;
	}

	int64_t ir_sec = 0;
	if (hw_http_parse_date(if_range_hdr, &ir_sec) != 0) return 0;
	return ir_sec == mtime_sec ? 1 : 0;
}
