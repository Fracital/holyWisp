/*
 * server/nginx_conf.h implementation: OpenResty / Nginx tokenizer, recursive-descent parser,
 * bounded portable regex engine, first-class holyWisp site/wisp/redis_ssl directives,
 * hw_site / hw_upstream_pool compilation, and effective config dump.
 */
#include "nginx_conf.h"

#include "holywisp/app.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/loop.h"
#include "holywisp/smap.h"
#include "holywisp/sys.h"
#include "holywisp/warp.h"

#include "app_pools.h"
#include "asset_cache.h"
#include "bake.h"
#include "dev_hmr.h"
#include "git_sync.h"
#include "js_host.h"
#include "knet_bridge.h"
#include "nextjs.h"
#include "reviq.h"
#include "stomp_edge.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <sys/stat.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static uint64_t app_host_now_ms(void *ud) {
	(void)ud;
	return hw_now_us() / 1000u;
}

static int app_host_warp_mark_socket(void *ud, int fd, int v6, const char *host) {
	(void)ud;
	return hw_warp_mark_socket(fd, v6, host);
}

static int64_t app_host_wall_sec(void *ud) {
	(void)ud;
	return (int64_t)time(NULL);
}

static void copy_str_n(char *dst, size_t cap, const char *src, size_t n) {
	if (!dst || cap == 0) return;
	if (!src || n == 0) {
		dst[0] = '\0';
		return;
	}
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static void copy_str(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	copy_str_n(dst, cap, src, strlen(src));
}

// ASCII lowercase LUT (matches C-locale tolower for all 256 byte values).
static const unsigned char g_lower_lut[256] = {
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

enum {
	RX_CT_DIGIT = 1u << 0,
	RX_CT_WORD = 1u << 1,
	RX_CT_SPACE = 1u << 2,
};

static const unsigned char g_rx_ctype[256] = {
    ['\t'] = RX_CT_SPACE,
    ['\n'] = RX_CT_SPACE,
    ['\v'] = RX_CT_SPACE,
    ['\f'] = RX_CT_SPACE,
    ['\r'] = RX_CT_SPACE,
    [' '] = RX_CT_SPACE,
    ['0'] = RX_CT_DIGIT | RX_CT_WORD,
    ['1'] = RX_CT_DIGIT | RX_CT_WORD,
    ['2'] = RX_CT_DIGIT | RX_CT_WORD,
    ['3'] = RX_CT_DIGIT | RX_CT_WORD,
    ['4'] = RX_CT_DIGIT | RX_CT_WORD,
    ['5'] = RX_CT_DIGIT | RX_CT_WORD,
    ['6'] = RX_CT_DIGIT | RX_CT_WORD,
    ['7'] = RX_CT_DIGIT | RX_CT_WORD,
    ['8'] = RX_CT_DIGIT | RX_CT_WORD,
    ['9'] = RX_CT_DIGIT | RX_CT_WORD,
    ['A'] = RX_CT_WORD,
    ['B'] = RX_CT_WORD,
    ['C'] = RX_CT_WORD,
    ['D'] = RX_CT_WORD,
    ['E'] = RX_CT_WORD,
    ['F'] = RX_CT_WORD,
    ['G'] = RX_CT_WORD,
    ['H'] = RX_CT_WORD,
    ['I'] = RX_CT_WORD,
    ['J'] = RX_CT_WORD,
    ['K'] = RX_CT_WORD,
    ['L'] = RX_CT_WORD,
    ['M'] = RX_CT_WORD,
    ['N'] = RX_CT_WORD,
    ['O'] = RX_CT_WORD,
    ['P'] = RX_CT_WORD,
    ['Q'] = RX_CT_WORD,
    ['R'] = RX_CT_WORD,
    ['S'] = RX_CT_WORD,
    ['T'] = RX_CT_WORD,
    ['U'] = RX_CT_WORD,
    ['V'] = RX_CT_WORD,
    ['W'] = RX_CT_WORD,
    ['X'] = RX_CT_WORD,
    ['Y'] = RX_CT_WORD,
    ['Z'] = RX_CT_WORD,
    ['_'] = RX_CT_WORD,
    ['a'] = RX_CT_WORD,
    ['b'] = RX_CT_WORD,
    ['c'] = RX_CT_WORD,
    ['d'] = RX_CT_WORD,
    ['e'] = RX_CT_WORD,
    ['f'] = RX_CT_WORD,
    ['g'] = RX_CT_WORD,
    ['h'] = RX_CT_WORD,
    ['i'] = RX_CT_WORD,
    ['j'] = RX_CT_WORD,
    ['k'] = RX_CT_WORD,
    ['l'] = RX_CT_WORD,
    ['m'] = RX_CT_WORD,
    ['n'] = RX_CT_WORD,
    ['o'] = RX_CT_WORD,
    ['p'] = RX_CT_WORD,
    ['q'] = RX_CT_WORD,
    ['r'] = RX_CT_WORD,
    ['s'] = RX_CT_WORD,
    ['t'] = RX_CT_WORD,
    ['u'] = RX_CT_WORD,
    ['v'] = RX_CT_WORD,
    ['w'] = RX_CT_WORD,
    ['x'] = RX_CT_WORD,
    ['y'] = RX_CT_WORD,
    ['z'] = RX_CT_WORD,
};

// Stop-byte LUT for unquoted lexer words (whitespace, delimiters, quotes, escapes).
static const unsigned char g_lx_word_stop[256] = {
    [' '] = 1, ['\t'] = 1, ['\r'] = 1, ['\n'] = 1, ['{'] = 1, ['}'] = 1,
    [';'] = 1, ['"'] = 1,  ['\''] = 1, ['\\'] = 1,
};

// ---- Portable bounded regex matcher -----------------------------------------------------------

typedef struct rx_ctx {
	const char *text;
	size_t text_len;
	int caseless;
	int budget;
	int depth;
} rx_ctx;

static inline int rx_char_eq(unsigned char a, unsigned char b, int caseless) {
	return caseless ? (g_lower_lut[a] == g_lower_lut[b]) : (a == b);
}

static inline int rx_match_escape(char esc, unsigned char ch, int caseless) {
	switch (esc) {
	case 'd':
		return (g_rx_ctype[ch] & RX_CT_DIGIT) != 0;
	case 'D':
		return (g_rx_ctype[ch] & RX_CT_DIGIT) == 0;
	case 'w':
		return (g_rx_ctype[ch] & RX_CT_WORD) != 0;
	case 'W':
		return (g_rx_ctype[ch] & RX_CT_WORD) == 0;
	case 's':
		return (g_rx_ctype[ch] & RX_CT_SPACE) != 0;
	case 'S':
		return (g_rx_ctype[ch] & RX_CT_SPACE) == 0;
	default:
		return rx_char_eq((unsigned char)esc, ch, caseless);
	}
}

// Parse end of [...] class starting at p (p[0] == '['). Returns pointer past ']'.
static const char *rx_class_end(const char *p, const char *pend) {
	p++; // skip '['
	if (p < pend && *p == '^') p++;
	if (p < pend && *p == ']') p++;
	while (p < pend && *p != ']') {
		if (*p == '\\' && p + 1 < pend) p++;
		p++;
	}
	return (p < pend && *p == ']') ? p + 1 : pend;
}

static int rx_match_class(const char *p, const char *cend, unsigned char ch, int caseless) {
	p++; // skip '['
	int neg = 0;
	if (p < cend && *p == '^') {
		neg = 1;
		p++;
	}
	if (cend > p && cend[-1] == ']') cend--;
	unsigned char c = caseless ? g_lower_lut[ch] : ch;
	int matched = 0;
	while (p < cend) {
		if (*p == '\\' && p + 1 < cend) {
			if (rx_match_escape(p[1], ch, caseless)) matched = 1;
			p += 2;
			continue;
		}
		unsigned char lo = (unsigned char)*p++;
		if (p + 1 < cend && *p == '-') {
			p++; // skip '-'
			unsigned char hi = (unsigned char)*p++;
			if (caseless) {
				lo = g_lower_lut[lo];
				hi = g_lower_lut[hi];
			}
			if (c >= lo && c <= hi) matched = 1;
		} else {
			if ((caseless ? g_lower_lut[lo] : lo) == c) matched = 1;
		}
	}
	return neg ? !matched : matched;
}

// Find matching ')' for '(' at p.
static const char *rx_group_end(const char *p, const char *pend) {
	int depth = 0;
	while (p < pend) {
		if (*p == '\\' && p + 1 < pend) {
			p += 2;
			continue;
		}
		if (*p == '[') {
			p = rx_class_end(p, pend);
			continue;
		}
		if (*p == '(') {
			depth++;
		} else if (*p == ')') {
			depth--;
			if (depth == 0) return p + 1;
		}
		p++;
	}
	return pend;
}

static int rx_match_alt(rx_ctx *ctx, const char *pat, const char *pend, size_t tpos, size_t *out_pos);

static inline int rx_match_atom_once(rx_ctx *ctx, const char *atom, const char *aend, size_t tpos, size_t *out_pos) {
	if (atom >= aend) return 0;
	if (*atom == '(') {
		const char *inner = atom + 1;
		const char *iend = (aend > inner && aend[-1] == ')') ? aend - 1 : aend;
		if (inner + 2 <= iend && inner[0] == '?' && inner[1] == ':') inner += 2;
		return rx_match_alt(ctx, inner, iend, tpos, out_pos);
	}
	if (tpos >= ctx->text_len) return 0;
	unsigned char ch = (unsigned char)ctx->text[tpos];
	int ok = 0;
	if (*atom == '.') {
		ok = 1;
	} else if (*atom == '[') {
		ok = rx_match_class(atom, aend, ch, ctx->caseless);
	} else if (*atom == '\\' && atom + 1 < aend) {
		ok = rx_match_escape(atom[1], ch, ctx->caseless);
	} else {
		ok = rx_char_eq((unsigned char)*atom, ch, ctx->caseless);
	}
	if (ok) {
		*out_pos = tpos + 1;
		return 1;
	}
	return 0;
}

static int rx_match_seq(rx_ctx *ctx, const char *p, const char *pend, size_t tpos, size_t *out_pos) {
	// Consume anchors and unquantified single-char atoms iteratively (no recursion per literal byte).
	for (;;) {
		if (ctx->budget-- <= 0 || ctx->depth > 32) return 0;
		while (p < pend && (*p == '^' || *p == '$')) {
			if (*p == '^' && tpos != 0) return 0;
			if (*p == '$' && tpos != ctx->text_len) return 0;
			p++;
		}
		if (p >= pend) {
			*out_pos = tpos;
			return 1;
		}

		// Identify next atom [atom, aend).
		const char *atom = p;
		const char *aend;
		if (*p == '(') {
			aend = rx_group_end(p, pend);
		} else if (*p == '[') {
			aend = rx_class_end(p, pend);
		} else if (*p == '\\' && p + 1 < pend) {
			aend = p + 2;
		} else {
			aend = p + 1;
		}

		const char *next = aend;
		char quant = 0;
		int lazy = 0;
		if (next < pend && (*next == '*' || *next == '+' || *next == '?')) {
			quant = *next++;
			if (next < pend && *next == '?') {
				lazy = 1;
				next++;
			}
		}

		if (!quant) {
			if (*atom != '(') {
				if (tpos >= ctx->text_len) return 0;
				unsigned char ch = (unsigned char)ctx->text[tpos];
				int ok;
				if (*atom == '.') {
					ok = 1;
				} else if (*atom == '[') {
					ok = rx_match_class(atom, aend, ch, ctx->caseless);
				} else if (*atom == '\\' && atom + 1 < aend) {
					ok = rx_match_escape(atom[1], ch, ctx->caseless);
				} else {
					ok = rx_char_eq((unsigned char)*atom, ch, ctx->caseless);
				}
				if (!ok) return 0;
				tpos++;
				p = next;
				continue;
			}
			size_t after = tpos;
			ctx->depth++;
			int ok = rx_match_atom_once(ctx, atom, aend, tpos, &after) && rx_match_seq(ctx, next, pend, after, out_pos);
			ctx->depth--;
			return ok;
		}

		if (quant == '?') {
			ctx->depth++;
			int ok = 0;
			if (lazy) {
				if (rx_match_seq(ctx, next, pend, tpos, out_pos)) {
					ok = 1;
				} else {
					size_t after = tpos;
					ok = rx_match_atom_once(ctx, atom, aend, tpos, &after) && rx_match_seq(ctx, next, pend, after, out_pos);
				}
			} else {
				size_t after = tpos;
				if (rx_match_atom_once(ctx, atom, aend, tpos, &after) && rx_match_seq(ctx, next, pend, after, out_pos)) {
					ok = 1;
				} else {
					ok = rx_match_seq(ctx, next, pend, tpos, out_pos);
				}
			}
			ctx->depth--;
			return ok;
		}

		// '*' or '+': collect matched positions up to a bounded cap.
		size_t positions[256];
		int npos = 0;
		size_t cur = tpos;
		if (quant == '*') positions[npos++] = cur;
		ctx->depth++;
		while (npos < (int)HW_ARRAY_LEN(positions) && ctx->budget > 0) {
			size_t after = cur;
			if (!rx_match_atom_once(ctx, atom, aend, cur, &after) || after == cur) break;
			cur = after;
			positions[npos++] = cur;
		}
		int ok = 0;
		if (lazy) {
			for (int i = 0; i < npos; i++) {
				if (rx_match_seq(ctx, next, pend, positions[i], out_pos)) {
					ok = 1;
					break;
				}
			}
		} else {
			for (int i = npos - 1; i >= 0; i--) {
				if (rx_match_seq(ctx, next, pend, positions[i], out_pos)) {
					ok = 1;
					break;
				}
			}
		}
		ctx->depth--;
		return ok;
	}
}

static int rx_match_alt(rx_ctx *ctx, const char *pat, const char *pend, size_t tpos, size_t *out_pos) {
	if (ctx->budget-- <= 0 || ctx->depth > 32) return 0;
	const char *branch = pat;
	const char *p = pat;
	int depth = 0;
	while (p <= pend) {
		if (p < pend && *p == '\\' && p + 1 < pend) {
			p += 2;
			continue;
		}
		if (p < pend && *p == '[') {
			p = rx_class_end(p, pend);
			continue;
		}
		if (p < pend && *p == '(') {
			depth++;
			p++;
			continue;
		}
		if (p < pend && *p == ')') {
			if (depth > 0) depth--;
			p++;
			continue;
		}
		if (p == pend || (*p == '|' && depth == 0)) {
			ctx->depth++;
			int ok = rx_match_seq(ctx, branch, p, tpos, out_pos);
			ctx->depth--;
			if (ok) return 1;
			if (p == pend) break;
			branch = p + 1;
		}
		p++;
	}
	return 0;
}

static int rx_extract_first_lit(const char *pat, size_t plen, unsigned char *out_lit) {
	if (plen == 0) return 0;
	// If there is any top-level '|', different branches can start with different bytes.
	int depth = 0;
	for (size_t i = 0; i < plen; i++) {
		char c = pat[i];
		if (c == '\\' && i + 1 < plen) {
			i++;
			continue;
		}
		if (c == '[') {
			const char *ce = rx_class_end(pat + i, pat + plen);
			i = (size_t)(ce - pat);
			if (i > 0) i--;
			continue;
		}
		if (c == '(') {
			depth++;
		} else if (c == ')') {
			if (depth > 0) depth--;
		} else if (c == '|' && depth == 0) {
			return 0;
		}
	}
	size_t after = 0;
	unsigned char ch = 0;
	if (pat[0] == '\\') {
		if (plen < 2) return 0;
		char esc = pat[1];
		if (esc == 'd' || esc == 'D' || esc == 'w' || esc == 'W' || esc == 's' || esc == 'S') return 0;
		ch = (unsigned char)esc;
		after = 2;
	} else {
		unsigned char c0 = (unsigned char)pat[0];
		if (c0 == '^' || c0 == '$' || c0 == '.' || c0 == '[' || c0 == '(' || c0 == '|' || c0 == '*' || c0 == '+' ||
		    c0 == '?') {
			return 0;
		}
		ch = c0;
		after = 1;
	}
	if (after < plen && (pat[after] == '*' || pat[after] == '?')) return 0;
	*out_lit = ch;
	return 1;
}

// Compute conservative [min_len, max_len] (max_len = -1 if unbounded) of a regex branch/pattern.
// Returns 1 if the pattern has a valid bound; never fails fatally on weird syntax.
static void rx_calc_alt_bounds(const char *pat, const char *pend, int depth, int *out_min, int *out_max);

static void rx_calc_seq_bounds(const char *p, const char *pend, int depth, int *out_min, int *out_max) {
	int min_sum = 0;
	int max_sum = 0;
	while (p < pend) {
		if (*p == '^' || *p == '$') {
			p++;
			continue;
		}
		int amin = 1, amax = 1;
		const char *aend;
		if (*p == '(') {
			aend = rx_group_end(p, pend);
			if (depth < 16 && aend > p + 1 && aend[-1] == ')') {
				const char *inner = p + 1;
				const char *iend = aend - 1;
				if (inner + 2 <= iend && inner[0] == '?' && inner[1] == ':') inner += 2;
				rx_calc_alt_bounds(inner, iend, depth + 1, &amin, &amax);
			} else {
				amin = 0;
				amax = -1;
			}
		} else if (*p == '[') {
			aend = rx_class_end(p, pend);
			amin = 1;
			amax = 1;
		} else if (*p == '\\' && p + 1 < pend) {
			aend = p + 2;
			amin = 1;
			amax = 1;
		} else {
			aend = p + 1;
			amin = 1;
			amax = 1;
		}
		p = aend;
		if (p < pend && (*p == '*' || *p == '+' || *p == '?')) {
			char q = *p++;
			if (p < pend && *p == '?') p++;
			if (q == '*') {
				amin = 0;
				amax = -1;
			} else if (q == '+') {
				amax = -1;
			} else {
				amin = 0;
			}
		}
		min_sum += amin;
		if (max_sum < 0 || amax < 0) {
			max_sum = -1;
		} else {
			max_sum += amax;
		}
	}
	*out_min = min_sum;
	*out_max = max_sum;
}

static void rx_calc_alt_bounds(const char *pat, const char *pend, int depth, int *out_min, int *out_max) {
	const char *branch = pat;
	const char *p = pat;
	int gdepth = 0;
	int first = 1;
	int rmin = 0, rmax = 0;
	while (p <= pend) {
		if (p < pend && *p == '\\' && p + 1 < pend) {
			p += 2;
			continue;
		}
		if (p < pend && *p == '[') {
			p = rx_class_end(p, pend);
			continue;
		}
		if (p < pend && *p == '(') {
			gdepth++;
			p++;
			continue;
		}
		if (p < pend && *p == ')') {
			if (gdepth > 0) gdepth--;
			p++;
			continue;
		}
		if (p == pend || (*p == '|' && gdepth == 0)) {
			int bmin = 0, bmax = 0;
			rx_calc_seq_bounds(branch, p, depth, &bmin, &bmax);
			if (first) {
				rmin = bmin;
				rmax = bmax;
				first = 0;
			} else {
				if (bmin < rmin) rmin = bmin;
				if (rmax < 0 || bmax < 0) {
					rmax = -1;
				} else if (bmax > rmax) {
					rmax = bmax;
				}
			}
			if (p == pend) break;
			branch = p + 1;
		}
		p++;
	}
	*out_min = rmin;
	*out_max = rmax;
}

// Returns 1 if `pat[0..plen)` has no top-level '|' and ends with an unescaped '$'.
static int rx_has_top_end_anchor(const char *pat, size_t plen) {
	if (plen == 0 || pat[plen - 1] != '$') return 0;
	// Count preceding backslashes to ensure '$' is not escaped.
	size_t bs = 0;
	for (size_t i = plen - 1; i > 0 && pat[i - 1] == '\\'; i--) bs++;
	if ((bs & 1) != 0) return 0;
	int gdepth = 0;
	for (size_t i = 0; i < plen; i++) {
		char c = pat[i];
		if (c == '\\' && i + 1 < plen) {
			i++;
			continue;
		}
		if (c == '[') {
			const char *ce = rx_class_end(pat + i, pat + plen);
			i = (size_t)(ce - pat);
			if (i > 0) i--;
			continue;
		}
		if (c == '(') {
			gdepth++;
		} else if (c == ')') {
			if (gdepth > 0) gdepth--;
		} else if (c == '|' && gdepth == 0) {
			return 0;
		}
	}
	return 1;
}

int hw_nginx_regex_match(const char *pattern, const char *text, int caseless) {
	if (!pattern || !text) return 0;
	size_t plen = strlen(pattern);
	size_t tlen = strlen(text);
	rx_ctx ctx;
	ctx.text = text;
	ctx.text_len = tlen;
	ctx.caseless = caseless ? 1 : 0;
	ctx.budget = 100000;
	ctx.depth = 0;

	size_t end_pos = 0;
	if (plen > 0 && pattern[0] == '^') {
		return rx_match_alt(&ctx, pattern, pattern + plen, 0, &end_pos);
	}

	size_t start_min = 0;
	size_t start_max = tlen;
	if (plen > 0 && pattern[plen - 1] == '$' && rx_has_top_end_anchor(pattern, plen)) {
		int min_len = 0, max_len = -1;
		rx_calc_alt_bounds(pattern, pattern + plen, 0, &min_len, &max_len);
		if (min_len > 0 && tlen < (size_t)min_len) return 0;
		if (min_len > 0) start_max = tlen - (size_t)min_len;
		if (max_len >= 0 && tlen > (size_t)max_len) start_min = tlen - (size_t)max_len;
		if (start_min > start_max) return 0;
		if (start_max - start_min <= 8) {
			for (size_t start = start_min; start <= start_max && ctx.budget > 0; start++) {
				if (rx_match_alt(&ctx, pattern, pattern + plen, start, &end_pos)) return 1;
			}
			return 0;
		}
	}

	unsigned char first_lit = 0;
	if (rx_extract_first_lit(pattern, plen, &first_lit)) {
		if (!ctx.caseless) {
			const char *p = text + start_min;
			const char *limit = text + (start_max < tlen ? start_max + 1 : tlen);
			while (p < limit && ctx.budget > 0) {
				const char *hit = memchr(p, (int)first_lit, (size_t)(limit - p));
				if (!hit) return 0;
				size_t start = (size_t)(hit - text);
				if (rx_match_alt(&ctx, pattern, pattern + plen, start, &end_pos)) return 1;
				p = hit + 1;
			}
			return 0;
		}
		unsigned char low_lit = g_lower_lut[first_lit];
		for (size_t start = start_min; start <= start_max && start < tlen && ctx.budget > 0; start++) {
			if (g_lower_lut[(unsigned char)text[start]] != low_lit) continue;
			if (rx_match_alt(&ctx, pattern, pattern + plen, start, &end_pos)) return 1;
		}
		return 0;
	}
	for (size_t start = start_min; start <= start_max && ctx.budget > 0; start++) {
		if (rx_match_alt(&ctx, pattern, pattern + plen, start, &end_pos)) return 1;
	}
	return 0;
}

// ---- Tokenizer / Lexer ------------------------------------------------------------------------

enum nx_tok_kind {
	NX_EOF = 0,
	NX_LBRACE,
	NX_RBRACE,
	NX_SEMI,
	NX_WORD,
	NX_ERR
};

typedef struct nx_tok {
	enum nx_tok_kind kind;
	size_t len;
	int line;
	int quoted;
	char val[1024];
} nx_tok;

typedef struct nx_lexer {
	const char *file;
	const char *src;
	size_t len;
	size_t pos;
	int line;
} nx_lexer;

static void lx_init(nx_lexer *lx, const char *file, const char *src, size_t len) {
	lx->file = file ? file : "<string>";
	lx->src = src;
	lx->len = len;
	lx->pos = 0;
	lx->line = 1;
}

static inline void lx_skip_ws_and_comments(nx_lexer *lx) {
	const char *src = lx->src;
	size_t pos = lx->pos;
	size_t len = lx->len;
	int line = lx->line;
	while (pos < len) {
		unsigned char c = (unsigned char)src[pos];
		if (c == ' ' || c == '\t' || c == '\r') {
			pos++;
		} else if (c == '\n') {
			pos++;
			line++;
		} else if (c == '#') {
			const char *nl = memchr(src + pos + 1, '\n', len - pos - 1);
			pos = nl ? (size_t)(nl - src) : len;
		} else {
			break;
		}
	}
	lx->pos = pos;
	lx->line = line;
}

static int lx_next(nx_lexer *lx, nx_tok *out, char *err, size_t err_cap) {
	lx_skip_ws_and_comments(lx);
	out->quoted = 0;
	out->len = 0;
	out->line = lx->line;
	if (lx->pos >= lx->len) {
		out->kind = NX_EOF;
		out->val[0] = '\0';
		return 0;
	}
	const char *src = lx->src;
	size_t pos = lx->pos;
	size_t len = lx->len;
	char c = src[pos];
	if (c == '{') {
		lx->pos = pos + 1;
		out->kind = NX_LBRACE;
		out->len = 1;
		out->val[0] = '{';
		out->val[1] = '\0';
		return 0;
	}
	if (c == '}') {
		lx->pos = pos + 1;
		out->kind = NX_RBRACE;
		out->len = 1;
		out->val[0] = '}';
		out->val[1] = '\0';
		return 0;
	}
	if (c == ';') {
		lx->pos = pos + 1;
		out->kind = NX_SEMI;
		out->len = 1;
		out->val[0] = ';';
		out->val[1] = '\0';
		return 0;
	}

	out->kind = NX_WORD;
	size_t o = 0;
	int line = lx->line;
	if (c == '"' || c == '\'') {
		char quote = c;
		out->quoted = 1;
		pos++;
		while (pos < len) {
			size_t span_start = pos;
			while (pos < len) {
				char ch = src[pos];
				if (ch == quote || ch == '\\') break;
				if (ch == '\n') line++;
				pos++;
			}
			if (pos > span_start && o + 1 < sizeof(out->val)) {
				size_t copy_n = pos - span_start;
				size_t room = sizeof(out->val) - 1 - o;
				if (copy_n > room) copy_n = room;
				memcpy(out->val + o, src + span_start, copy_n);
				o += copy_n;
			}
			if (pos >= len) break;
			char ch = src[pos++];
			if (ch == quote) {
				out->val[o] = '\0';
				out->len = o;
				lx->pos = pos;
				lx->line = line;
				return 0;
			}
			// ch == '\\'
			if (pos < len) {
				char esc = src[pos++];
				if (esc == '\n') line++;
				if (quote == '"') {
					if (esc == 'n') {
						ch = '\n';
					} else if (esc == 'r') {
						ch = '\r';
					} else if (esc == 't') {
						ch = '\t';
					} else {
						ch = esc;
					}
				} else {
					ch = esc;
				}
			}
			if (o + 1 < sizeof(out->val)) out->val[o++] = ch;
		}
		lx->pos = pos;
		lx->line = line;
		snprintf(err, err_cap, "%s:%d: unterminated quoted string", lx->file, out->line);
		out->kind = NX_ERR;
		return -1;
	}

	// Unquoted word: stop at whitespace or structural delimiters '{', '}', ';'.
	// Supports embedded quoted spans such as build="npm run build" or env_file="/etc/holywisp/app.env".
	while (pos < len) {
		size_t span_start = pos;
		while (pos < len && !g_lx_word_stop[(unsigned char)src[pos]]) pos++;
		if (pos > span_start && o + 1 < sizeof(out->val)) {
			size_t copy_n = pos - span_start;
			size_t room = sizeof(out->val) - 1 - o;
			if (copy_n > room) copy_n = room;
			memcpy(out->val + o, src + span_start, copy_n);
			o += copy_n;
		}
		if (pos >= len) break;
		char ch = src[pos];
		if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '{' || ch == '}' || ch == ';') break;
		if (ch == '"' || ch == '\'') {
			char quote = ch;
			int qline = line;
			pos++;
			int closed = 0;
			while (pos < len) {
				size_t qspan = pos;
				while (pos < len) {
					char qc = src[pos];
					if (qc == quote || qc == '\\') break;
					if (qc == '\n') line++;
					pos++;
				}
				if (pos > qspan && o + 1 < sizeof(out->val)) {
					size_t copy_n = pos - qspan;
					size_t room = sizeof(out->val) - 1 - o;
					if (copy_n > room) copy_n = room;
					memcpy(out->val + o, src + qspan, copy_n);
					o += copy_n;
				}
				if (pos >= len) break;
				char qc = src[pos++];
				if (qc == quote) {
					closed = 1;
					break;
				}
				if (pos < len) {
					char esc = src[pos++];
					if (esc == '\n') line++;
					if (quote == '"') {
						if (esc == 'n') {
							qc = '\n';
						} else if (esc == 'r') {
							qc = '\r';
						} else if (esc == 't') {
							qc = '\t';
						} else {
							qc = esc;
						}
					} else {
						qc = esc;
					}
				}
				if (o + 1 < sizeof(out->val)) out->val[o++] = qc;
			}
			if (!closed) {
				lx->pos = pos;
				lx->line = line;
				snprintf(err, err_cap, "%s:%d: unterminated quoted string", lx->file, qline);
				out->kind = NX_ERR;
				return -1;
			}
			continue;
		}
		if (ch == '\\' && pos + 1 < len) {
			pos++;
			char esc = src[pos++];
			if (esc == '\n') line++;
			if (o + 1 < sizeof(out->val)) out->val[o++] = esc;
			continue;
		}
		pos++;
		if (o + 1 < sizeof(out->val)) out->val[o++] = ch;
	}
	lx->pos = pos;
	lx->line = line;
	out->val[o] = '\0';
	out->len = o;
	return 0;
}

// Skip raw Lua code inside `*_by_lua_block { ... }` after the opening '{' has been consumed.
static int lx_skip_lua_block(nx_lexer *lx, int start_line, char *snippet, size_t snippet_cap, char *err,
                             size_t err_cap) {
	int depth = 1;
	size_t s = 0;
	const char *src = lx->src;
	size_t pos = lx->pos;
	size_t len = lx->len;
	int line = lx->line;
	if (snippet && snippet_cap > 0) snippet[0] = '\0';

	while (pos < len && depth > 0) {
		char c = src[pos++];
		if (c == '\n') line++;

		// Lua line or long comment: -- ... or --[[ ... ]]
		if (c == '-' && pos < len && src[pos] == '-') {
			pos++;
			if (pos + 1 < len && src[pos] == '[' && src[pos + 1] == '[') {
				pos += 2;
				while (pos + 1 < len) {
					if (src[pos] == '\n') line++;
					if (src[pos] == ']' && src[pos + 1] == ']') {
						pos += 2;
						break;
					}
					pos++;
				}
			} else {
				const char *nl = memchr(src + pos, '\n', len - pos);
				pos = nl ? (size_t)(nl - src) : len;
			}
			continue;
		}
		// Lua long string: [[ ... ]]
		if (c == '[' && pos < len && src[pos] == '[') {
			pos++;
			while (pos + 1 < len) {
				if (src[pos] == '\n') line++;
				if (src[pos] == ']' && src[pos + 1] == ']') {
					pos += 2;
					break;
				}
				pos++;
			}
			continue;
		}
		// Lua quoted strings
		if (c == '"' || c == '\'') {
			char q = c;
			if (snippet && s + 1 < snippet_cap) snippet[s++] = c;
			while (pos < len) {
				char sc = src[pos++];
				if (sc == '\n') line++;
				if (snippet && s + 1 < snippet_cap) snippet[s++] = sc;
				if (sc == '\\' && pos < len) {
					char esc = src[pos++];
					if (esc == '\n') line++;
					if (snippet && s + 1 < snippet_cap) snippet[s++] = esc;
					continue;
				}
				if (sc == q) break;
			}
			continue;
		}
		if (c == '{') {
			depth++;
		} else if (c == '}') {
			depth--;
			if (depth == 0) break;
		}
		if (snippet && s + 1 < snippet_cap) snippet[s++] = c;
	}
	lx->pos = pos;
	lx->line = line;
	if (snippet && snippet_cap > 0) snippet[s] = '\0';
	if (depth != 0) {
		snprintf(err, err_cap, "%s:%d: unterminated Lua block", lx->file, start_line);
		return -1;
	}
	return 0;
}

// ---- Parsing helpers --------------------------------------------------------------------------

static int parse_on_off(const char *v, int *out) {
	if (strcasecmp(v, "on") == 0 || strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0) {
		*out = 1;
		return 0;
	}
	if (strcasecmp(v, "off") == 0 || strcmp(v, "0") == 0 || strcasecmp(v, "false") == 0) {
		*out = 0;
		return 0;
	}
	return -1;
}

static int parse_size_bytes(const char *s, uint64_t *out) {
	if (!s || !*s) return -1;
	char *end = NULL;
	unsigned long long v = strtoull(s, &end, 10);
	if (end == s) return -1;
	uint64_t mult = 1;
	if (*end != '\0') {
		if (end[1] != '\0') return -1;
		if (*end == 'k' || *end == 'K') {
			mult = 1024ULL;
		} else if (*end == 'm' || *end == 'M') {
			mult = 1024ULL * 1024ULL;
		} else if (*end == 'g' || *end == 'G') {
			mult = 1024ULL * 1024ULL * 1024ULL;
		} else {
			return -1;
		}
	}
	*out = (uint64_t)v * mult;
	return 0;
}

static int parse_duration_s(const char *s, int *out) {
	if (!s || !*s) return -1;
	char *end = NULL;
	long v = strtol(s, &end, 10);
	if (end == s || v < 0) return -1;
	long mult = 1;
	if (*end != '\0') {
		if (strcmp(end, "s") == 0) {
			mult = 1;
		} else if (strcmp(end, "m") == 0) {
			mult = 60;
		} else if (strcmp(end, "h") == 0) {
			mult = 3600;
		} else if (strcmp(end, "d") == 0) {
			mult = 86400;
		} else if (strcmp(end, "ms") == 0) {
			*out = (int)(v / 1000);
			if (*out < 1 && v > 0) *out = 1;
			return 0;
		} else {
			return -1;
		}
	}
	*out = (int)(v * mult);
	return 0;
}

static int parse_host_port(const char *spec, uint16_t default_port, char *host_out, size_t host_cap,
                           uint16_t *port_out) {
	if (!spec || !*spec) return -1;
	const char *host_start = spec;
	size_t host_len = 0;
	const char *port_str = NULL;

	if (spec[0] == '[') {
		const char *rb = strchr(spec, ']');
		if (!rb) return -1;
		host_start = spec + 1;
		host_len = (size_t)(rb - host_start);
		if (rb[1] == ':') {
			port_str = rb + 2;
		} else if (rb[1] != '\0') {
			return -1;
		}
	} else {
		const char *colon = strrchr(spec, ':');
		if (colon && strchr(spec, ':') == colon) {
			host_len = (size_t)(colon - spec);
			port_str = colon + 1;
		} else {
			host_len = strlen(spec);
		}
	}
	if (host_len == 0 || host_len >= host_cap) return -1;
	memcpy(host_out, host_start, host_len);
	host_out[host_len] = '\0';

	if (port_str && *port_str) {
		char *end = NULL;
		long p = strtol(port_str, &end, 10);
		if (end == port_str || *end != '\0' || p < 1 || p > 65535) return -1;
		*port_out = (uint16_t)p;
	} else {
		*port_out = default_port;
	}
	return 0;
}

static int ends_with(const char *s, const char *suffix) {
	size_t sl = strlen(s);
	size_t su = strlen(suffix);
	return sl >= su && strcmp(s + sl - su, suffix) == 0;
}

static int str_contains_icase(const char *hay, const char *needle) {
	if (!hay || !needle || !*needle) return 0;
	size_t nlen = strlen(needle);
	unsigned char n0 = g_lower_lut[(unsigned char)needle[0]];
	for (const char *p = hay; *p; p++) {
		if (g_lower_lut[(unsigned char)*p] != n0) continue;
		size_t i = 1;
		while (i < nlen && p[i] && g_lower_lut[(unsigned char)p[i]] == g_lower_lut[(unsigned char)needle[i]]) i++;
		if (i == nlen) return 1;
	}
	return 0;
}

static inline int is_lua_directive(const char *name, size_t len) {
	if (len < 4) return 0;
	if (name[0] == 'l' && memcmp(name, "lua_", 4) == 0) return 1;
	if (len < 7 || !memchr(name, 'b', len)) return 0;
	return strstr(name, "_by_lua") != NULL;
}

static unsigned classify_lua_hook(const char *directive, const char *body_snippet) {
	unsigned flags = HW_LUA_HOOK_NONE;
	if (strncmp(directive, "ssl_certificate_by_lua", 22) == 0 ||
	    strncmp(directive, "ssl_client_hello_by_lua", 23) == 0 || strncmp(directive, "ssl_session_", 12) == 0) {
		flags |= HW_LUA_HOOK_AUTO_SSL;
	} else if (strncmp(directive, "content_by_lua", 14) == 0) {
		flags |= HW_LUA_HOOK_CONTENT;
	} else if (strncmp(directive, "access_by_lua", 13) == 0) {
		flags |= HW_LUA_HOOK_ACCESS;
	} else if (strncmp(directive, "rewrite_by_lua", 14) == 0) {
		flags |= HW_LUA_HOOK_REWRITE;
	} else if (strncmp(directive, "header_filter_by_lua", 20) == 0) {
		flags |= HW_LUA_HOOK_HEADER;
	} else if (strncmp(directive, "body_filter_by_lua", 18) == 0) {
		flags |= HW_LUA_HOOK_BODY;
	} else if (strncmp(directive, "log_by_lua", 10) == 0) {
		flags |= HW_LUA_HOOK_LOG;
	} else if (strncmp(directive, "init_by_lua", 11) == 0 || strncmp(directive, "init_worker_by_lua", 18) == 0 ||
	           strncmp(directive, "lua_", 4) == 0) {
		flags |= HW_LUA_HOOK_INIT;
	} else if (strncmp(directive, "balancer_by_lua", 15) == 0) {
		flags |= HW_LUA_HOOK_BALANCER;
	}

	if (body_snippet && *body_snippet) {
		if (str_contains_icase(body_snippet, "auto-ssl") || str_contains_icase(body_snippet, "auto_ssl") ||
		    str_contains_icase(body_snippet, "acme")) {
			flags |= HW_LUA_HOOK_AUTO_SSL;
		}
		if (str_contains_icase(body_snippet, "byod") || str_contains_icase(body_snippet, "custom_domain") ||
		    str_contains_icase(body_snippet, "redis")) {
			flags |= HW_LUA_HOOK_BYOD;
		}
		if (str_contains_icase(body_snippet, "limit.req") || str_contains_icase(body_snippet, "rate_limit") ||
		    str_contains_icase(body_snippet, "ratelimit")) {
			flags |= HW_LUA_HOOK_RATE_LIMIT;
		}
	}
	return flags;
}

// ---- Recursive-descent parser context ---------------------------------------------------------

enum nx_scope {
	NX_SCOPE_MAIN = 0,
	NX_SCOPE_HTTP,
	NX_SCOPE_SERVER,
	NX_SCOPE_LOCATION
};

typedef struct nx_server_git_opts {
	int auto_bake;
	int explicit_dir;
	char repo_dir[512];
	char bake_out_dir[512];
	char build_cmd[512];
	char env_file[512];
} nx_server_git_opts;

typedef struct nx_parse_ctx {
	hw_nginx_config *cfg;
	nx_server_git_opts *server_git_opts;
	hw_upstream_pool *upstreams;
	int upstream_count;
	int upstream_cap;
	int include_depth;
	int check_only;
	const char *base_dir;
	char *err;
	size_t err_cap;
} nx_parse_ctx;

static void record_watched_path(hw_nginx_config *cfg, const char *path) {
	if (!cfg || !path || !path[0]) return;
	for (int i = 0; i < cfg->watched_path_count; i++) {
		if (strcmp(cfg->watched_paths[i], path) == 0) return;
	}
	if (cfg->watched_path_count >= cfg->watched_path_cap) {
		int ncap = cfg->watched_path_cap ? cfg->watched_path_cap * 2 : 16;
		char **np = realloc(cfg->watched_paths, (size_t)ncap * sizeof(*np));
		if (!np) return;
		cfg->watched_paths = np;
		cfg->watched_path_cap = ncap;
	}
	char *dup = strdup(path);
	if (dup) cfg->watched_paths[cfg->watched_path_count++] = dup;
}

static void record_lua_hook(nx_parse_ctx *ctx, const char *directive, const char *context, int line, unsigned flags,
                            hw_nginx_server *srv, hw_nginx_location *loc) {
	ctx->cfg->lua_hook_mask |= flags;
	if (srv) srv->lua_hooks |= flags;
	if (loc) loc->lua_hooks |= flags;
	if (ctx->cfg->lua_hook_count < HW_NGINX_MAX_LUA_HOOKS) {
		hw_lua_hook_record *r = &ctx->cfg->lua_hooks[ctx->cfg->lua_hook_count++];
		memset(r, 0, sizeof(*r));
		copy_str(r->directive, sizeof(r->directive), directive);
		copy_str(r->context, sizeof(r->context), context);
		r->line = line;
		r->flags = flags;
	}
}

static void init_server_fields(hw_nginx_server *s) {
	s->listen_count = 0;
	s->default_server = 0;
	s->names = NULL;
	s->name_count = 0;
	s->name_cap = 0;
	s->root[0] = '\0';
	s->ssl_certificate[0] = '\0';
	s->ssl_certificate_key[0] = '\0';
	s->error_page_count = 0;
	s->client_max_body_size = 0;
	s->has_client_max_body_size = 0;
	s->add_header_count = 0;
	s->has_return = 0;
	s->return_code = 0;
	s->return_body[0] = '\0';
	s->rewrite_count = 0;
	s->locations = NULL;
	s->location_count = 0;
	s->location_cap = 0;
	s->redis_ssl.enabled = 0;
	s->redis_ssl.url[0] = '\0';
	s->redis_ssl.key_prefix[0] = '\0';
	s->redis_ssl.pubsub[0] = '\0';
	s->redis_ssl.acme = 0;
	s->redis_ssl.acme_directory[0] = '\0';
	s->redis_ssl.acme_email[0] = '\0';
	s->site_spec.configured = 0;
	s->site_spec.root[0] = '\0';
	s->site_spec.preset[0] = '\0';
	s->site_spec.git_url[0] = '\0';
	s->site_spec.git_branch[0] = '\0';
	s->site_spec.git_webhook_secret[0] = '\0';
	s->site_spec.git_interval_s = 0;
	s->site_spec.prebake_astro = 0;
	s->site_spec.prebake_lightningcss = 0;
	s->site_spec.prebake_minify = 0;
	s->site_spec.prebake_estrogen[0] = '\0';
	s->site_spec.prebake_precompress[0] = '\0';
	s->site_spec.safari_compat = 0;
	s->wisp_count = 0;
	s->use_count = 0;
	s->watch_count = 0;
	s->krunk_raw_udp.enabled = 0;
	s->krunk_raw_udp.path[0] = '\0';
	s->krunk_raw_udp.host[0] = '\0';
	s->krunk_raw_udp.port_lo = 0;
	s->krunk_raw_udp.port_hi = 0;
	s->coop_coep = 0;
	s->cors_enabled = 0;
	s->cors_origin[0] = '\0';
	s->safari_compat = 0;
	s->reviq = 0;
	s->js_runtime[0] = '\0';
	s->pg_role[0] = '\0';
	s->pg_dsn[0] = '\0';
	s->secrets_file[0] = '\0';
	s->js_exec_timeout_ms = 0;
	s->js_ws_route_count = 0;
	s->stomp_edge_so[0] = '\0';
	s->lua_hooks = 0;
	s->ip_allow_count = 0;
	s->ip_deny_all = 0;
	s->holt_guard = 0;
	copy_str_n(s->holt_guard_mount, sizeof(s->holt_guard_mount), "/_holt/api/t", 12);
	s->holt_guard_secret[0] = '\0';
	s->holt_wisp_ticket = 0;
	s->holt_wisp_check_ip = 1;
	s->holt_filter = 0;
	copy_str_n(s->holt_filter_vendor, sizeof(s->holt_filter_vendor), "cloudflare", 10);
}

static void init_location_fields(hw_nginx_location *loc) {
	loc->match = HW_LOC_PREFIX;
	loc->pattern[0] = '\0';
	loc->proxy_pass[0] = '\0';
	loc->proxy_upstream[0] = '\0';
	loc->proxy_path[0] = '\0';
	loc->proxy_ssl_name[0] = '\0';
	loc->proxy_http_version[0] = '1';
	loc->proxy_http_version[1] = '.';
	loc->proxy_http_version[2] = '1';
	loc->proxy_http_version[3] = '\0';
	loc->proxy_buffering = 1;
	loc->proxy_header_count = 0;
	loc->add_header_count = 0;
	loc->has_return = 0;
	loc->return_code = 0;
	loc->return_body[0] = '\0';
	loc->rewrite_count = 0;
	loc->try_file_count = 0;
	loc->root[0] = '\0';
	loc->alias[0] = '\0';
	loc->has_limit_req = 0;
	loc->limit_req.zone[0] = '\0';
	loc->limit_req.burst = 0;
	loc->limit_req.nodelay = 0;
	loc->limit_req.delay = 0;
	loc->client_max_body_size = 0;
	loc->has_client_max_body_size = 0;
	loc->is_wisp = 0;
	loc->wisp.path[0] = '\0';
	loc->wisp.protocols[0] = '\0';
	loc->wisp.webrtc_fallback = 0;
	loc->wisp.x_real_ip = 0;
	loc->wisp.egress[0] = '\0';
	loc->wisp.transparent_http = 0;
	loc->wisp.domains[0] = '\0';
	loc->wisp.backend[0] = '\0';
	loc->wisp.flood_opts[0] = '\0';
	loc->wisp.reputation_opts[0] = '\0';
	loc->wisp.bandwidth_per_ip = 0;
	loc->wisp.krunk_udp[0] = '\0';
	loc->lua_hooks = 0;
	loc->etag_sha256 = 0;
}

static hw_nginx_server *add_server(nx_parse_ctx *ctx) {
	hw_nginx_config *cfg = ctx->cfg;
	if (cfg->server_count >= cfg->server_cap) {
		int ncap = cfg->server_cap ? cfg->server_cap * 2 : 8;
		hw_nginx_server *ns = realloc(cfg->servers, (size_t)ncap * sizeof(*ns));
		if (!ns) return NULL;
		cfg->servers = ns;
		nx_server_git_opts *ng = realloc(ctx->server_git_opts, (size_t)ncap * sizeof(*ng));
		if (!ng) {
			return NULL;
		}
		ctx->server_git_opts = ng;
		cfg->server_cap = ncap;
	}
	int idx = cfg->server_count++;
	hw_nginx_server *s = &cfg->servers[idx];
	init_server_fields(s);
	ctx->server_git_opts[idx].auto_bake = 0;
	ctx->server_git_opts[idx].explicit_dir = 0;
	ctx->server_git_opts[idx].repo_dir[0] = '\0';
	ctx->server_git_opts[idx].bake_out_dir[0] = '\0';
	ctx->server_git_opts[idx].build_cmd[0] = '\0';
	ctx->server_git_opts[idx].env_file[0] = '\0';
	return s;
}

static nx_server_git_opts *server_git_opts_for(nx_parse_ctx *ctx, const hw_nginx_server *srv) {
	if (!ctx || !ctx->cfg || !ctx->server_git_opts || !srv || !ctx->cfg->servers) return NULL;
	ptrdiff_t idx = srv - ctx->cfg->servers;
	if (idx < 0 || idx >= ctx->cfg->server_count) return NULL;
	return &ctx->server_git_opts[idx];
}

static hw_nginx_location *add_location(hw_nginx_server *srv) {
	if (srv->location_count >= srv->location_cap) {
		int ncap = srv->location_cap ? srv->location_cap * 2 : 16;
		hw_nginx_location *nl = realloc(srv->locations, (size_t)ncap * sizeof(*nl));
		if (!nl) return NULL;
		srv->locations = nl;
		srv->location_cap = ncap;
	}
	hw_nginx_location *loc = &srv->locations[srv->location_count++];
	init_location_fields(loc);
	return loc;
}

static hw_upstream_pool *add_upstream(nx_parse_ctx *ctx, const char *name) {
	if (ctx->upstream_count >= ctx->upstream_cap) {
		int ncap = ctx->upstream_cap ? ctx->upstream_cap * 2 : 8;
		hw_upstream_pool *nu = realloc(ctx->upstreams, (size_t)ncap * sizeof(*nu));
		if (!nu) return NULL;
		ctx->upstreams = nu;
		ctx->upstream_cap = ncap;
	}
	hw_upstream_pool *p = &ctx->upstreams[ctx->upstream_count++];
	hw_upstream_pool_init(p, name);
	return p;
}

// Read directive arguments up to ';' or '{'. Sets *ended_brace = 1 if '{' was consumed.
static int read_args(nx_lexer *lx, char args[][512], int max_args, int *argc_out, int *ended_brace, char *err,
                     size_t err_cap) {
	int argc = 0;
	*ended_brace = 0;
	for (;;) {
		nx_tok t;
		if (lx_next(lx, &t, err, err_cap) != 0) return -1;
		if (t.kind == NX_SEMI) {
			*argc_out = argc;
			return 0;
		}
		if (t.kind == NX_LBRACE) {
			*ended_brace = 1;
			*argc_out = argc;
			return 0;
		}
		if (t.kind == NX_EOF || t.kind == NX_RBRACE) {
			snprintf(err, err_cap, "%s:%d: unexpected '%s' in directive", lx->file, t.line,
			         t.kind == NX_EOF ? "EOF" : "}");
			return -1;
		}
		if (argc >= max_args) {
			snprintf(err, err_cap, "%s:%d: too many arguments in directive (max %d)", lx->file, t.line, max_args);
			return -1;
		}
		copy_str_n(args[argc], 512, t.val, t.len);
		argc++;
	}
}

static int skip_block(nx_lexer *lx, int start_line, char *err, size_t err_cap) {
	int depth = 1;
	while (depth > 0) {
		nx_tok t;
		if (lx_next(lx, &t, err, err_cap) != 0) return -1;
		if (t.kind == NX_EOF) {
			snprintf(err, err_cap, "%s:%d: unterminated block", lx->file, start_line);
			return -1;
		}
		if (t.kind == NX_LBRACE) {
			depth++;
		} else if (t.kind == NX_RBRACE) {
			depth--;
		}
	}
	return 0;
}

static int handle_lua_directive(nx_parse_ctx *ctx, nx_lexer *lx, const char *name, int line, const char *scope_name,
                                hw_nginx_server *srv, hw_nginx_location *loc) {
	char args[16][512];
	int argc = 0;
	int ended_brace = 0;
	if (read_args(lx, args, 16, &argc, &ended_brace, ctx->err, ctx->err_cap) != 0) return -1;
	char snippet[1024];
	snippet[0] = '\0';
	if (ended_brace) {
		if (ends_with(name, "_by_lua_block")) {
			if (lx_skip_lua_block(lx, line, snippet, sizeof(snippet), ctx->err, ctx->err_cap) != 0) return -1;
		} else {
			if (skip_block(lx, line, ctx->err, ctx->err_cap) != 0) return -1;
		}
	} else if (argc > 0) {
		copy_str(snippet, sizeof(snippet), args[0]);
	}
	unsigned flags = classify_lua_hook(name, snippet);
	record_lua_hook(ctx, name, scope_name, line, flags, srv, loc);
	return 0;
}

// Parse `redis_ssl { url "..."; key_prefix "..."; pubsub "..."; acme on|off; }`.
static int parse_redis_ssl_block(nx_parse_ctx *ctx, nx_lexer *lx, hw_nginx_redis_ssl *out) {
	out->enabled = 1;
	for (;;) {
		nx_tok t;
		if (lx_next(lx, &t, ctx->err, ctx->err_cap) != 0) return -1;
		if (t.kind == NX_RBRACE) return 0;
		if (t.kind != NX_WORD) {
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected token in redis_ssl block", lx->file, t.line);
			return -1;
		}
		char args[8][512];
		int argc = 0, brace = 0;
		if (read_args(lx, args, 8, &argc, &brace, ctx->err, ctx->err_cap) != 0) return -1;
		if (brace) {
			if (skip_block(lx, t.line, ctx->err, ctx->err_cap) != 0) return -1;
			continue;
		}
		if (strcmp(t.val, "url") == 0 && argc >= 1) {
			copy_str(out->url, sizeof(out->url), args[0]);
		} else if (strcmp(t.val, "key_prefix") == 0 && argc >= 1) {
			copy_str(out->key_prefix, sizeof(out->key_prefix), args[0]);
		} else if (strcmp(t.val, "pubsub") == 0 && argc >= 1) {
			copy_str(out->pubsub, sizeof(out->pubsub), args[0]);
		} else if (strcmp(t.val, "acme") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &out->acme) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: redis_ssl acme expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "acme_directory") == 0 && argc >= 1) {
			copy_str(out->acme_directory, sizeof(out->acme_directory), args[0]);
		} else if (strcmp(t.val, "acme_email") == 0 && argc >= 1) {
			copy_str(out->acme_email, sizeof(out->acme_email), args[0]);
		}
	}
}

static void join_args(char args[][512], int argc, char *dst, size_t cap) {
	if (cap == 0) return;
	size_t pos = 0;
	dst[0] = '\0';
	for (int i = 0; i < argc && pos + 1 < cap; i++) {
		if (i > 0) dst[pos++] = ' ';
		size_t n = strlen(args[i]);
		if (n >= cap - pos) n = cap - 1 - pos;
		if (n > 0) {
			memcpy(dst + pos, args[i], n);
			pos += n;
		}
		dst[pos] = '\0';
	}
}

// Parse nested key/value block like `flood { ... }` or `reputation { ... }` into a summary string.
static int parse_kv_summary_block(nx_parse_ctx *ctx, nx_lexer *lx, char *out, size_t cap) {
	size_t pos = 0;
	out[0] = '\0';
	for (;;) {
		nx_tok t;
		if (lx_next(lx, &t, ctx->err, ctx->err_cap) != 0) return -1;
		if (t.kind == NX_RBRACE) return 0;
		if (t.kind != NX_WORD) {
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected token in nested block", lx->file, t.line);
			return -1;
		}
		char args[8][512];
		int argc = 0, brace = 0;
		if (read_args(lx, args, 8, &argc, &brace, ctx->err, ctx->err_cap) != 0) return -1;
		if (brace) {
			if (skip_block(lx, t.line, ctx->err, ctx->err_cap) != 0) return -1;
			continue;
		}
		int n = snprintf(out + pos, cap - pos, "%s%s=%s", pos ? " " : "", t.val, argc > 0 ? args[0] : "on");
		if (n > 0 && (size_t)n < cap - pos) pos += (size_t)n;
	}
}

// Parse `wisp <path> { ... }` block.
static int parse_wisp_block(nx_parse_ctx *ctx, nx_lexer *lx, const char *path, hw_nginx_wisp *out) {
	memset(out, 0, sizeof(*out));
	copy_str(out->path, sizeof(out->path), path && *path ? path : "/wisp/");
	for (;;) {
		nx_tok t;
		if (lx_next(lx, &t, ctx->err, ctx->err_cap) != 0) return -1;
		if (t.kind == NX_RBRACE) return 0;
		if (t.kind != NX_WORD) {
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected token in wisp block", lx->file, t.line);
			return -1;
		}
		char args[16][512];
		int argc = 0, brace = 0;
		if (read_args(lx, args, 16, &argc, &brace, ctx->err, ctx->err_cap) != 0) return -1;
		if (brace) {
			if (strcmp(t.val, "flood") == 0) {
				if (parse_kv_summary_block(ctx, lx, out->flood_opts, sizeof(out->flood_opts)) != 0) return -1;
			} else if (strcmp(t.val, "reputation") == 0) {
				if (parse_kv_summary_block(ctx, lx, out->reputation_opts, sizeof(out->reputation_opts)) != 0) return -1;
			} else {
				if (skip_block(lx, t.line, ctx->err, ctx->err_cap) != 0) return -1;
			}
			continue;
		}
		if (strcmp(t.val, "protocols") == 0) {
			join_args(args, argc, out->protocols, sizeof(out->protocols));
		} else if (strcmp(t.val, "webrtc_fallback") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &out->webrtc_fallback) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: wisp webrtc_fallback expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "x_real_ip") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &out->x_real_ip) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: wisp x_real_ip expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "egress") == 0) {
			join_args(args, argc, out->egress, sizeof(out->egress));
		} else if (strcmp(t.val, "transparent_http") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &out->transparent_http) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: wisp transparent_http expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "domains") == 0) {
			join_args(args, argc, out->domains, sizeof(out->domains));
		} else if (strcmp(t.val, "backend") == 0 && argc >= 1) {
			copy_str(out->backend, sizeof(out->backend), args[0]);
		} else if (strcmp(t.val, "bandwidth_per_ip") == 0 && argc >= 1) {
			if (parse_size_bytes(args[0], &out->bandwidth_per_ip) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid bandwidth_per_ip '%s'", lx->file, t.line, args[0]);
				return -1;
			}
		} else if (strcmp(t.val, "krunk_udp") == 0 && argc >= 1) {
			copy_str(out->krunk_udp, sizeof(out->krunk_udp), args[0]);
		}
	}
}

// Check whether a `site` argument is a Git repository URL (for 1-line GitHub/Git integration).
static int is_git_repo_url(const char *s) {
	if (!s || !*s) return 0;
	if (strncmp(s, "https://", 8) == 0 || strncmp(s, "http://", 7) == 0 || strncmp(s, "git@", 4) == 0 ||
	    strncmp(s, "ssh://", 6) == 0 || strncmp(s, "git://", 6) == 0 || strncmp(s, "file://", 7) == 0) {
		return 1;
	}
	if (s[0] != '/' && s[0] != '-') {
		const char *colon = strchr(s, ':');
		const char *slash = strchr(s, '/');
		const char *at = strchr(s, '@');
		if (colon && at && at < colon && (!slash || colon < slash)) return 1;
	}
	return 0;
}

static void derive_repo_slug(const char *url, char *slug, size_t slug_cap) {
	size_t ulen = strlen(url);
	while (ulen > 0 && url[ulen - 1] == '/') ulen--;
	if (ulen > 4 && memcmp(url + ulen - 4, ".git", 4) == 0) ulen -= 4;

	// Extract up to the last two path segments ("owner/repo") for collision-free slugs.
	const char *end = url + ulen;
	const char *seg2 = end;
	while (seg2 > url && seg2[-1] != '/' && seg2[-1] != ':') seg2--;
	const char *seg1 = seg2;
	if (seg1 > url && (seg1[-1] == '/' || seg1[-1] == ':')) {
		seg1--;
		while (seg1 > url && seg1[-1] != '/' && seg1[-1] != ':') seg1--;
	}

	size_t sl = 0;
	for (const char *p = seg1; p < end && sl + 1 < slug_cap; p++) {
		unsigned char c = (unsigned char)*p;
		if (isalnum(c) || c == '-' || c == '_' || c == '.') {
			slug[sl++] = (char)c;
		} else if (c == '/' || c == ':') {
			if (sl > 0 && slug[sl - 1] != '-') slug[sl++] = '-';
		}
	}
	if (sl == 0) {
		snprintf(slug, slug_cap, "repo");
	} else {
		slug[sl] = '\0';
	}
}

// Derive a deterministic local cache directory from a Git URL:
//   "https://github.com/Fracital/snootyrecords" ->
//   "${HOLYWISP_REPO_CACHE_DIR:-/var/cache/holywisp/repos}/Fracital-snootyrecords"
static void derive_repo_cache_dir(const char *url, char *out, size_t cap) {
	const char *base = getenv("HOLYWISP_REPO_CACHE_DIR");
	if (!base || base[0] != '/') base = "/var/cache/holywisp/repos";
	char slug[128];
	derive_repo_slug(url, slug, sizeof(slug));
	snprintf(out, cap, "%s/%s", base, slug);
}

// Derive a deterministic versioned bake output directory from a Git URL:
//   "git@github.com:abstractsvg/abstract.git" ->
//   "${HOLYWISP_SITE_CACHE_DIR:-/var/cache/holywisp/sites}/abstractsvg-abstract"
static void derive_site_bake_dir(const char *url, char *out, size_t cap) {
	char slug[128];
	derive_repo_slug(url, slug, sizeof(slug));
	const char *site_base = getenv("HOLYWISP_SITE_CACHE_DIR");
	if (site_base && site_base[0] == '/') {
		snprintf(out, cap, "%s/%s", site_base, slug);
		return;
	}
	const char *repo_base = getenv("HOLYWISP_REPO_CACHE_DIR");
	if (repo_base && repo_base[0] == '/') {
		snprintf(out, cap, "%s-sites/%s", repo_base, slug);
		return;
	}
	snprintf(out, cap, "/var/cache/holywisp/sites/%s", slug);
}

static void expand_env_token(const char *val, char *dst, size_t cap) {
	size_t vlen = strlen(val);
	if (vlen > 3 && val[0] == '$' && val[1] == '{' && val[vlen - 1] == '}') {
		char ename[128];
		size_t elen = vlen - 3;
		if (elen < sizeof(ename)) {
			memcpy(ename, val + 2, elen);
			ename[elen] = '\0';
			const char *ev = getenv(ename);
			copy_str(dst, cap, ev ? ev : "");
			return;
		}
	}
	copy_str(dst, cap, val);
}

static int validate_site_build_cmd(const char *cmd) {
	if (!cmd || !*cmd) return 0;
	size_t len = strlen(cmd);
	if (len >= 512) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)cmd[i];
		if ((c < 0x20 && c != '\t') || c == 0x7f) return 0;
	}
	return 1;
}

static void finalize_site_spec_paths(hw_nginx_server *srv, nx_server_git_opts *gopts) {
	if (srv->site_spec.git_url[0] && gopts) {
		if (!gopts->repo_dir[0]) {
			derive_repo_cache_dir(srv->site_spec.git_url, gopts->repo_dir, sizeof(gopts->repo_dir));
		}
		if (gopts->auto_bake) {
			if (!gopts->bake_out_dir[0]) {
				if (gopts->explicit_dir) {
					snprintf(gopts->bake_out_dir, sizeof(gopts->bake_out_dir), "%.*s/.hw-baked",
					         (int)(sizeof(gopts->bake_out_dir) - 11), gopts->repo_dir);
				} else {
					derive_site_bake_dir(srv->site_spec.git_url, gopts->bake_out_dir, sizeof(gopts->bake_out_dir));
				}
			}
			snprintf(srv->site_spec.root, sizeof(srv->site_spec.root), "%.*s/current",
			         (int)(sizeof(srv->site_spec.root) - 9), gopts->bake_out_dir);
		} else {
			copy_str(srv->site_spec.root, sizeof(srv->site_spec.root), gopts->repo_dir);
		}
	}
	copy_str(srv->root, sizeof(srv->root), srv->site_spec.root);
	if (srv->site_spec.safari_compat) srv->safari_compat = 1;
}

static int parse_site_directive_args(nx_parse_ctx *ctx, const char *file, int line, hw_nginx_server *srv,
                                     char args[][512], int argc) {
	nx_server_git_opts *gopts = server_git_opts_for(ctx, srv);
	if (gopts) memset(gopts, 0, sizeof(*gopts));

	memset(&srv->site_spec, 0, sizeof(srv->site_spec));
	srv->site_spec.configured = 1;
	memcpy(srv->site_spec.preset, "auto", sizeof("auto"));
	srv->site_spec.prebake_lightningcss = 1;
	srv->site_spec.prebake_minify = 1;
	srv->site_spec.safari_compat = 1;
	srv->safari_compat = 1;

	if (is_git_repo_url(args[0])) {
		if (!hw_git_validate_url(args[0])) {
			snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid git repository URL '%s'", file, line, args[0]);
			return -1;
		}
		copy_str(srv->site_spec.git_url, sizeof(srv->site_spec.git_url), args[0]);
		memcpy(srv->site_spec.git_branch, "main", sizeof("main"));
		srv->site_spec.git_interval_s = 30;
		if (gopts) derive_repo_cache_dir(args[0], gopts->repo_dir, sizeof(gopts->repo_dir));

		for (int si = 1; si < argc; si++) {
			if (strncmp(args[si], "branch=", 7) == 0) {
				if (!hw_git_validate_branch(args[si] + 7)) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid git branch '%s'", file, line, args[si] + 7);
					return -1;
				}
				copy_str(srv->site_spec.git_branch, sizeof(srv->site_spec.git_branch), args[si] + 7);
			} else if (strncmp(args[si], "interval=", 9) == 0) {
				int iv_s = 0;
				if (parse_duration_s(args[si] + 9, &iv_s) == 0 && iv_s > 0 && iv_s <= 86400) {
					srv->site_spec.git_interval_s = (uint32_t)iv_s;
				}
			} else if (strncmp(args[si], "webhook_secret=", 15) == 0) {
				expand_env_token(args[si] + 15, srv->site_spec.git_webhook_secret,
				                 sizeof(srv->site_spec.git_webhook_secret));
			} else if (strncmp(args[si], "dir=", 4) == 0) {
				if (!hw_git_validate_path(args[si] + 4)) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid site dir '%s'", file, line, args[si] + 4);
					return -1;
				}
				if (gopts) {
					copy_str(gopts->repo_dir, sizeof(gopts->repo_dir), args[si] + 4);
					gopts->explicit_dir = 1;
				}
			} else if (strncmp(args[si], "bake_dir=", 9) == 0 || strncmp(args[si], "out_dir=", 8) == 0) {
				const char *bd = args[si] + (args[si][0] == 'b' ? 9 : 8);
				if (!hw_git_validate_path(bd)) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid site bake_dir '%s'", file, line, bd);
					return -1;
				}
				if (gopts) {
					copy_str(gopts->bake_out_dir, sizeof(gopts->bake_out_dir), bd);
					gopts->auto_bake = 1;
				}
			} else if (strcmp(args[si], "auto_bake") == 0) {
				if (gopts) gopts->auto_bake = 1;
			} else if (strncmp(args[si], "auto_bake=", 10) == 0) {
				int ab = 0;
				if (parse_on_off(args[si] + 10, &ab) != 0) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: auto_bake expects on|off", file, line);
					return -1;
				}
				if (gopts) gopts->auto_bake = ab;
			} else if (strncmp(args[si], "build=", 6) == 0) {
				if (!validate_site_build_cmd(args[si] + 6)) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid site build command", file, line);
					return -1;
				}
				if (gopts) {
					copy_str(gopts->build_cmd, sizeof(gopts->build_cmd), args[si] + 6);
					gopts->auto_bake = 1;
				}
			} else if (strncmp(args[si], "env_file=", 9) == 0) {
				char ef[512];
				expand_env_token(args[si] + 9, ef, sizeof(ef));
				if (ef[0] != '\0' && !hw_git_validate_path(ef)) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid site env_file '%s'", file, line, ef);
					return -1;
				}
				if (gopts) copy_str(gopts->env_file, sizeof(gopts->env_file), ef);
			} else {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: unknown site option '%s'", file, line, args[si]);
				return -1;
			}
		}
	} else {
		copy_str(srv->site_spec.root, sizeof(srv->site_spec.root), args[0]);
	}

	finalize_site_spec_paths(srv, gopts);
	return 0;
}

static int parse_site_block(nx_parse_ctx *ctx, nx_lexer *lx, hw_nginx_server *srv) {
	hw_nginx_site_spec *out = &srv->site_spec;
	nx_server_git_opts *gopts = server_git_opts_for(ctx, srv);
	for (;;) {
		nx_tok t;
		if (lx_next(lx, &t, ctx->err, ctx->err_cap) != 0) return -1;
		if (t.kind == NX_RBRACE) {
			finalize_site_spec_paths(srv, gopts);
			return 0;
		}
		if (t.kind != NX_WORD) {
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected token in site block", lx->file, t.line);
			return -1;
		}
		char args[8][512];
		int argc = 0, brace = 0;
		if (read_args(lx, args, 8, &argc, &brace, ctx->err, ctx->err_cap) != 0) return -1;
		if (brace) {
			if (strcmp(t.val, "prebake") == 0) {
				for (;;) {
					nx_tok pt;
					if (lx_next(lx, &pt, ctx->err, ctx->err_cap) != 0) return -1;
					if (pt.kind == NX_RBRACE) break;
					if (pt.kind != NX_WORD) {
						snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected token in prebake block", lx->file, pt.line);
						return -1;
					}
					char pargs[8][512];
					int pargc = 0, pbrace = 0;
					if (read_args(lx, pargs, 8, &pargc, &pbrace, ctx->err, ctx->err_cap) != 0) return -1;
					if (pbrace) {
						if (skip_block(lx, pt.line, ctx->err, ctx->err_cap) != 0) return -1;
						continue;
					}
					if (strcmp(pt.val, "astro") == 0 && pargc >= 1) {
						if (parse_on_off(pargs[0], &out->prebake_astro) != 0) {
							snprintf(ctx->err, ctx->err_cap, "%s:%d: prebake astro expects on|off", lx->file, pt.line);
							return -1;
						}
					} else if (strcmp(pt.val, "lightningcss") == 0 && pargc >= 1) {
						if (parse_on_off(pargs[0], &out->prebake_lightningcss) != 0) {
							snprintf(ctx->err, ctx->err_cap, "%s:%d: prebake lightningcss expects on|off", lx->file,
							         pt.line);
							return -1;
						}
					} else if (strcmp(pt.val, "minify") == 0 && pargc >= 1) {
						if (parse_on_off(pargs[0], &out->prebake_minify) != 0) {
							snprintf(ctx->err, ctx->err_cap, "%s:%d: prebake minify expects on|off", lx->file, pt.line);
							return -1;
						}
					} else if (strcmp(pt.val, "estrogen") == 0 && pargc >= 1) {
						copy_str(out->prebake_estrogen, sizeof(out->prebake_estrogen), pargs[0]);
					} else if (strcmp(pt.val, "precompress") == 0) {
						join_args(pargs, pargc, out->prebake_precompress, sizeof(out->prebake_precompress));
					}
				}
			} else {
				if (skip_block(lx, t.line, ctx->err, ctx->err_cap) != 0) return -1;
			}
			continue;
		}
		if (strcmp(t.val, "preset") == 0 && argc >= 1) {
			if (strcmp(args[0], "auto") != 0 && strcmp(args[0], "astro") != 0 && strcmp(args[0], "vite-spa") != 0 &&
			    strcmp(args[0], "static") != 0 && strcmp(args[0], "singlefile") != 0 &&
			    strcmp(args[0], "nextjs") != 0 && strcmp(args[0], "next") != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: unknown site preset '%s'", lx->file, t.line, args[0]);
				return -1;
			}
			copy_str(out->preset, sizeof(out->preset), args[0]);
		} else if (strcmp(t.val, "minify") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &out->prebake_minify) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: site minify expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "safari_compat") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &out->safari_compat) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: site safari_compat expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "branch") == 0 && argc >= 1) {
			if (!hw_git_validate_branch(args[0])) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid git branch '%s'", lx->file, t.line, args[0]);
				return -1;
			}
			copy_str(out->git_branch, sizeof(out->git_branch), args[0]);
		} else if (strcmp(t.val, "auto_bake") == 0 && argc >= 1) {
			int ab = 0;
			if (parse_on_off(args[0], &ab) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: site auto_bake expects on|off", lx->file, t.line);
				return -1;
			}
			if (gopts) gopts->auto_bake = ab;
		} else if (strcmp(t.val, "build") == 0 && argc >= 1) {
			char bcmd[512];
			join_args(args, argc, bcmd, sizeof(bcmd));
			if (!validate_site_build_cmd(bcmd)) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid site build command", lx->file, t.line);
				return -1;
			}
			if (gopts) {
				copy_str(gopts->build_cmd, sizeof(gopts->build_cmd), bcmd);
				gopts->auto_bake = 1;
			}
		} else if (strcmp(t.val, "env_file") == 0 && argc >= 1) {
			char ef[512];
			expand_env_token(args[0], ef, sizeof(ef));
			if (ef[0] != '\0' && !hw_git_validate_path(ef)) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid site env_file '%s'", lx->file, t.line, ef);
				return -1;
			}
			if (gopts) copy_str(gopts->env_file, sizeof(gopts->env_file), ef);
		}
	}
}

static int parse_upstream_block(nx_parse_ctx *ctx, nx_lexer *lx, const char *name) {
	hw_upstream_pool *pool = add_upstream(ctx, name);
	if (!pool) {
		snprintf(ctx->err, ctx->err_cap, "out of memory allocating upstream '%s'", name);
		return -1;
	}
	for (;;) {
		nx_tok t;
		if (lx_next(lx, &t, ctx->err, ctx->err_cap) != 0) return -1;
		if (t.kind == NX_RBRACE) return 0;
		if (t.kind != NX_WORD) {
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected token in upstream '%s'", lx->file, t.line, name);
			return -1;
		}
		if (is_lua_directive(t.val, t.len)) {
			if (handle_lua_directive(ctx, lx, t.val, t.line, "upstream", NULL, NULL) != 0) return -1;
			continue;
		}
		char args[16][512];
		int argc = 0, brace = 0;
		if (read_args(lx, args, 16, &argc, &brace, ctx->err, ctx->err_cap) != 0) return -1;
		if (brace) {
			if (skip_block(lx, t.line, ctx->err, ctx->err_cap) != 0) return -1;
			continue;
		}
		if (strcmp(t.val, "server") == 0) {
			if (argc < 1) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: upstream server requires host[:port]", lx->file, t.line);
				return -1;
			}
			char host[256];
			uint16_t port = 80;
			if (parse_host_port(args[0], 80, host, sizeof(host), &port) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid upstream server '%s'", lx->file, t.line, args[0]);
				return -1;
			}
			int weight = 1, max_fails = 1, fail_timeout_s = 10, backup = 0;
			for (int i = 1; i < argc; i++) {
				if (strncmp(args[i], "weight=", 7) == 0) {
					weight = (int)strtol(args[i] + 7, NULL, 10);
					if (weight < 1) {
						snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid weight '%s'", lx->file, t.line, args[i]);
						return -1;
					}
				} else if (strncmp(args[i], "max_fails=", 10) == 0) {
					max_fails = (int)strtol(args[i] + 10, NULL, 10);
					if (max_fails < 0) {
						snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid max_fails '%s'", lx->file, t.line, args[i]);
						return -1;
					}
				} else if (strncmp(args[i], "fail_timeout=", 13) == 0) {
					if (parse_duration_s(args[i] + 13, &fail_timeout_s) != 0) {
						snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid fail_timeout '%s'", lx->file, t.line, args[i]);
						return -1;
					}
				} else if (strcmp(args[i], "backup") == 0) {
					backup = 1;
				}
			}
			if (hw_upstream_pool_add_backend(pool, host, port, weight, max_fails, fail_timeout_s, backup) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: too many backends in upstream '%s'", lx->file, t.line, name);
				return -1;
			}
		} else if (strcmp(t.val, "keepalive") == 0 && argc >= 1) {
			int ka = (int)strtol(args[0], NULL, 10);
			if (ka < 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid keepalive '%s'", lx->file, t.line, args[0]);
				return -1;
			}
			pool->keepalive_max = ka;
		} else if (strcmp(t.val, "least_conn") == 0) {
			pool->lb_mode = HW_LB_LEAST_CONN;
		} else if (strcmp(t.val, "ip_hash") == 0) {
			pool->lb_mode = HW_LB_IP_HASH;
		}
	}
}

static int parse_map_block(nx_parse_ctx *ctx, nx_lexer *lx, const char *src_var, const char *dst_var) {
	if (ctx->cfg->map_count >= HW_NGINX_MAX_MAPS) {
		snprintf(ctx->err, ctx->err_cap, "%s:%d: too many map blocks (max %d)", lx->file, lx->line, HW_NGINX_MAX_MAPS);
		return -1;
	}
	hw_nginx_map *m = &ctx->cfg->maps[ctx->cfg->map_count++];
	memset(m, 0, sizeof(*m));
	copy_str(m->src_var, sizeof(m->src_var), src_var);
	copy_str(m->dst_var, sizeof(m->dst_var), dst_var);

	for (;;) {
		nx_tok t;
		if (lx_next(lx, &t, ctx->err, ctx->err_cap) != 0) return -1;
		if (t.kind == NX_RBRACE) return 0;
		if (t.kind != NX_WORD) {
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected token in map block", lx->file, t.line);
			return -1;
		}
		char args[4][512];
		int argc = 0, brace = 0;
		if (read_args(lx, args, 4, &argc, &brace, ctx->err, ctx->err_cap) != 0) return -1;
		if (brace) {
			if (skip_block(lx, t.line, ctx->err, ctx->err_cap) != 0) return -1;
			continue;
		}
		if (strcmp(t.val, "default") == 0) {
			if (argc >= 1) copy_str(m->default_val, sizeof(m->default_val), args[0]);
			continue;
		}
		if (strcmp(t.val, "hostnames") == 0 || strcmp(t.val, "volatile") == 0) continue;
		if (m->entry_count >= HW_NGINX_MAX_MAP_ENTRIES) continue;
		hw_nginx_map_entry *e = &m->entries[m->entry_count++];
		memset(e, 0, sizeof(*e));
		const char *key = t.val;
		if (strncmp(key, "~*", 2) == 0) {
			e->is_regex = 1;
			e->caseless = 1;
			key += 2;
		} else if (key[0] == '~') {
			e->is_regex = 1;
			key += 1;
		}
		copy_str(e->key, sizeof(e->key), key);
		if (argc >= 1) copy_str(e->value, sizeof(e->value), args[0]);
	}
}

static int parse_limit_req_zone(nx_parse_ctx *ctx, nx_lexer *lx, int line, char args[][512], int argc) {
	if (argc < 3) {
		snprintf(ctx->err, ctx->err_cap, "%s:%d: limit_req_zone expects '<key> zone=<name>:<size> rate=<rate>'",
		         lx->file, line);
		return -1;
	}
	if (ctx->cfg->limit_zone_count >= HW_NGINX_MAX_LIMIT_ZONES) {
		snprintf(ctx->err, ctx->err_cap, "%s:%d: too many limit_req_zone directives", lx->file, line);
		return -1;
	}
	hw_nginx_limit_zone *z = &ctx->cfg->limit_zones[ctx->cfg->limit_zone_count++];
	memset(z, 0, sizeof(*z));
	copy_str(z->key, sizeof(z->key), args[0]);

	for (int i = 1; i < argc; i++) {
		if (strncmp(args[i], "zone=", 5) == 0) {
			const char *p = args[i] + 5;
			const char *colon = strchr(p, ':');
			if (!colon || colon == p) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid limit_req_zone '%s'", lx->file, line, args[i]);
				return -1;
			}
			size_t nlen = (size_t)(colon - p);
			if (nlen >= sizeof(z->name)) nlen = sizeof(z->name) - 1;
			memcpy(z->name, p, nlen);
			z->name[nlen] = '\0';
			if (parse_size_bytes(colon + 1, &z->size_bytes) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid zone size '%s'", lx->file, line, colon + 1);
				return -1;
			}
		} else if (strncmp(args[i], "rate=", 5) == 0) {
			const char *r = args[i] + 5;
			copy_str(z->rate_raw, sizeof(z->rate_raw), r);
			char *end = NULL;
			double val = strtod(r, &end);
			if (end == r || val <= 0.0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid rate '%s'", lx->file, line, r);
				return -1;
			}
			if (strcmp(end, "r/s") == 0) {
				z->rate_per_sec = val;
			} else if (strcmp(end, "r/m") == 0) {
				z->rate_per_sec = val / 60.0;
			} else {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: unsupported rate unit '%s' (expected r/s or r/m)", lx->file,
				         line, end);
				return -1;
			}
		}
	}
	if (!z->name[0]) {
		snprintf(ctx->err, ctx->err_cap, "%s:%d: limit_req_zone missing zone=<name>:<size>", lx->file, line);
		return -1;
	}
	return 0;
}

static int parse_add_header_args(hw_nginx_header *dst, int *count, int cap, char args[][512], int argc,
                                 const char *file, int line, char *err, size_t err_cap) {
	if (argc < 2) {
		snprintf(err, err_cap, "%s:%d: add_header expects '<Name> <Value> [always]'", file, line);
		return -1;
	}
	if (*count >= cap) {
		snprintf(err, err_cap, "%s:%d: too many add_header directives (max %d)", file, line, cap);
		return -1;
	}
	hw_nginx_header *h = &dst[(*count)++];
	memset(h, 0, sizeof(*h));
	copy_str(h->name, sizeof(h->name), args[0]);
	copy_str(h->value, sizeof(h->value), args[1]);
	if (argc >= 3 && strcmp(args[2], "always") == 0) h->always = 1;
	return 0;
}

static int parse_rewrite_args(hw_nginx_rewrite *dst, int *count, int cap, char args[][512], int argc, const char *file,
                              int line, char *err, size_t err_cap) {
	if (argc < 2) {
		snprintf(err, err_cap, "%s:%d: rewrite expects '<regex> <replacement> [flag]'", file, line);
		return -1;
	}
	if (*count >= cap) {
		snprintf(err, err_cap, "%s:%d: too many rewrite directives", file, line);
		return -1;
	}
	hw_nginx_rewrite *rw = &dst[(*count)++];
	memset(rw, 0, sizeof(*rw));
	copy_str(rw->regex, sizeof(rw->regex), args[0]);
	copy_str(rw->replacement, sizeof(rw->replacement), args[1]);
	if (argc >= 3) {
		if (strcmp(args[2], "last") == 0) {
			rw->flag = HW_REWRITE_LAST;
		} else if (strcmp(args[2], "break") == 0) {
			rw->flag = HW_REWRITE_BREAK;
		} else if (strcmp(args[2], "redirect") == 0) {
			rw->flag = HW_REWRITE_REDIRECT;
		} else if (strcmp(args[2], "permanent") == 0) {
			rw->flag = HW_REWRITE_PERMANENT;
		} else {
			snprintf(err, err_cap, "%s:%d: unknown rewrite flag '%s'", file, line, args[2]);
			return -1;
		}
	}
	return 0;
}

static void extract_proxy_pass(const char *url, char *upstream_out, size_t up_cap, char *path_out, size_t path_cap) {
	if (!url || !upstream_out || up_cap == 0 || !path_out || path_cap == 0) return;
	upstream_out[0] = '\0';
	path_out[0] = '\0';
	const char *p = url;
	const char *scheme = strstr(p, "://");
	if (scheme) p = scheme + 3;
	const char *slash = strchr(p, '/');
	size_t ulen = slash ? (size_t)(slash - p) : strlen(p);
	if (ulen >= up_cap) ulen = up_cap - 1;
	memcpy(upstream_out, p, ulen);
	upstream_out[ulen] = '\0';
	if (slash) copy_str(path_out, path_cap, slash);
}

static int parse_include_directive(nx_parse_ctx *ctx, const char *cur_file, int line, const char *pattern,
                                   enum nx_scope scope, hw_nginx_server *srv, hw_nginx_location *loc);

static int parse_location_body(nx_parse_ctx *ctx, nx_lexer *lx, hw_nginx_server *srv, hw_nginx_location *loc,
                               int expect_rbrace) {
	for (;;) {
		nx_tok t;
		if (lx_next(lx, &t, ctx->err, ctx->err_cap) != 0) return -1;
		if (t.kind == NX_EOF) {
			if (!expect_rbrace) return 0;
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unterminated location block", lx->file, t.line);
			return -1;
		}
		if (t.kind == NX_RBRACE) {
			if (expect_rbrace) return 0;
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected '}'", lx->file, t.line);
			return -1;
		}
		if (t.kind != NX_WORD) {
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected token in location block", lx->file, t.line);
			return -1;
		}
		if (is_lua_directive(t.val, t.len)) {
			if (handle_lua_directive(ctx, lx, t.val, t.line, "location", srv, loc) != 0) return -1;
			continue;
		}

		char args[16][512];
		int argc = 0, brace = 0;
		if (read_args(lx, args, 16, &argc, &brace, ctx->err, ctx->err_cap) != 0) return -1;
		if (brace) {
			if (strcmp(t.val, "wisp") == 0) {
				const char *wpath = argc >= 1 ? args[0] : loc->pattern;
				loc->is_wisp = 1;
				if (parse_wisp_block(ctx, lx, wpath, &loc->wisp) != 0) return -1;
			} else if (strcmp(t.val, "site") == 0 && srv) {
				if (argc < 1) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: site requires a root path or git URL", lx->file, t.line);
					return -1;
				}
				if (parse_site_directive_args(ctx, lx->file, t.line, srv, args, argc) != 0) return -1;
				if (parse_site_block(ctx, lx, srv) != 0) return -1;
			} else {
				if (skip_block(lx, t.line, ctx->err, ctx->err_cap) != 0) return -1;
			}
			continue;
		}

		if (strcmp(t.val, "proxy_pass") == 0 && argc >= 1) {
			copy_str(loc->proxy_pass, sizeof(loc->proxy_pass), args[0]);
			extract_proxy_pass(args[0], loc->proxy_upstream, sizeof(loc->proxy_upstream), loc->proxy_path,
			                   sizeof(loc->proxy_path));
		} else if (strcmp(t.val, "proxy_set_header") == 0 && argc >= 2) {
			if (loc->proxy_header_count < HW_UPSTREAM_MAX_HEADERS) {
				hw_proxy_header *ph = &loc->proxy_headers[loc->proxy_header_count++];
				copy_str(ph->name, sizeof(ph->name), args[0]);
				copy_str(ph->value, sizeof(ph->value), args[1]);
			}
		} else if (strcmp(t.val, "proxy_http_version") == 0 && argc >= 1) {
			copy_str(loc->proxy_http_version, sizeof(loc->proxy_http_version), args[0]);
		} else if (strcmp(t.val, "proxy_ssl_name") == 0 && argc >= 1) {
			copy_str(loc->proxy_ssl_name, sizeof(loc->proxy_ssl_name), args[0]);
		} else if (strcmp(t.val, "proxy_ssl_server_name") == 0) {
			// Accepted for Nginx compatibility; SNI is sent whenever proxy_ssl_name is set.
		} else if (strcmp(t.val, "proxy_buffering") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &loc->proxy_buffering) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: proxy_buffering expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "add_header") == 0) {
			if (parse_add_header_args(loc->add_headers, &loc->add_header_count, HW_SITE_MAX_HEADERS, args, argc,
			                          lx->file, t.line, ctx->err, ctx->err_cap) != 0) {
				return -1;
			}
		} else if (strcmp(t.val, "etag_sha256") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &loc->etag_sha256) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: etag_sha256 expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "return") == 0 && argc >= 1) {
			char *end = NULL;
			long code = strtol(args[0], &end, 10);
			if (end == args[0] || *end != '\0' || code < 100 || code > 599) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid return status '%s'", lx->file, t.line, args[0]);
				return -1;
			}
			loc->has_return = 1;
			loc->return_code = (int)code;
			if (argc >= 2) copy_str(loc->return_body, sizeof(loc->return_body), args[1]);
		} else if (strcmp(t.val, "rewrite") == 0) {
			if (parse_rewrite_args(loc->rewrites, &loc->rewrite_count, HW_NGINX_MAX_REWRITES, args, argc, lx->file,
			                       t.line, ctx->err, ctx->err_cap) != 0) {
				return -1;
			}
		} else if (strcmp(t.val, "try_files") == 0) {
			loc->try_file_count = 0;
			for (int i = 0; i < argc && loc->try_file_count < HW_NGINX_MAX_TRY_FILES; i++) {
				copy_str(loc->try_files[loc->try_file_count++], sizeof(loc->try_files[0]), args[i]);
			}
		} else if (strcmp(t.val, "site") == 0 && argc >= 1 && srv) {
			if (parse_site_directive_args(ctx, lx->file, t.line, srv, args, argc) != 0) return -1;
		} else if (strcmp(t.val, "watch_worktree") == 0 && argc >= 1) {
			if (srv->watch_count >= HW_NGINX_MAX_WATCHES) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: too many watch_worktree directives in server", lx->file,
				         t.line);
				return -1;
			}
			hw_watch_target_cfg wc;
			if (hw_watch_parse_spec(args[0], &wc) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid watch_worktree target '%s'", lx->file, t.line,
				         args[0]);
				return -1;
			}
			for (int wi = 1; wi < argc; wi++) {
				if (strncmp(args[wi], "to=", 3) == 0) {
					if (!hw_watch_validate_path(args[wi] + 3)) {
						snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid watch_worktree destination '%s'", lx->file,
						         t.line, args[wi] + 3);
						return -1;
					}
					copy_str(wc.local_dest, sizeof(wc.local_dest), args[wi] + 3);
				} else if (strncmp(args[wi], "debounce=", 9) == 0) {
					long v = strtol(args[wi] + 9, NULL, 10);
					if (v > 0 && v <= 60000) wc.debounce_ms = (uint32_t)v;
				} else if (strncmp(args[wi], "interval=", 9) == 0) {
					const char *iv = args[wi] + 9;
					char *ep = NULL;
					long v = strtol(iv, &ep, 10);
					if (v > 0) {
						if (ep && (*ep == 's' || *ep == 'S') && ep[1] == '\0') v *= 1000;
						if (v <= 3600000) wc.interval_ms = (uint32_t)v;
					}
				}
			}
			srv->watches[srv->watch_count++] = wc;
		} else if (strcmp(t.val, "js_runtime") == 0 && argc >= 1) {
			copy_str(srv->js_runtime, sizeof(srv->js_runtime), args[0]);
		} else if (strcmp(t.val, "js_pg_role") == 0 && argc >= 1) {
			copy_str(srv->pg_role, sizeof(srv->pg_role), args[0]);
		} else if (strcmp(t.val, "js_pg_dsn") == 0 && argc >= 1) {
			copy_str(srv->pg_dsn, sizeof(srv->pg_dsn), args[0]);
		} else if (strcmp(t.val, "js_secrets_file") == 0 && argc >= 1) {
			copy_str(srv->secrets_file, sizeof(srv->secrets_file), args[0]);
		} else if (strcmp(t.val, "js_exec_timeout_ms") == 0 && argc >= 1) {
			char *end = NULL;
			unsigned long ms = strtoul(args[0], &end, 10);
			if (end != args[0] && *end == '\0' && (ms == 0 || (ms >= 500UL && ms <= 300000UL))) {
				srv->js_exec_timeout_ms = (uint32_t)ms;
			}
		} else if (strcmp(t.val, "js_ws_route") == 0 && argc >= 1 && srv->js_ws_route_count < 8) {
			copy_str(srv->js_ws_routes[srv->js_ws_route_count++], sizeof(srv->js_ws_routes[0]), args[0]);
		} else if (strcmp(t.val, "stomp_edge") == 0 && argc >= 1) {
			copy_str(srv->stomp_edge_so, sizeof(srv->stomp_edge_so), args[0]);
		} else if (strcmp(t.val, "root") == 0 && argc >= 1) {
			copy_str(loc->root, sizeof(loc->root), args[0]);
		} else if (strcmp(t.val, "alias") == 0 && argc >= 1) {
			copy_str(loc->alias, sizeof(loc->alias), args[0]);
		} else if (strcmp(t.val, "limit_req") == 0 && argc >= 1) {
			loc->has_limit_req = 1;
			for (int i = 0; i < argc; i++) {
				if (strncmp(args[i], "zone=", 5) == 0) {
					copy_str(loc->limit_req.zone, sizeof(loc->limit_req.zone), args[i] + 5);
				} else if (strncmp(args[i], "burst=", 6) == 0) {
					loc->limit_req.burst = (int)strtol(args[i] + 6, NULL, 10);
				} else if (strcmp(args[i], "nodelay") == 0) {
					loc->limit_req.nodelay = 1;
				} else if (strncmp(args[i], "delay=", 6) == 0) {
					loc->limit_req.delay = (int)strtol(args[i] + 6, NULL, 10);
				}
			}
		} else if (strcmp(t.val, "pg_dsn") == 0 && argc >= 1) {
			copy_str(ctx->cfg->pg_dsn, sizeof(ctx->cfg->pg_dsn), args[0]);
		} else if (strcmp(t.val, "redis_url") == 0 && argc >= 1) {
			copy_str(ctx->cfg->redis_url, sizeof(ctx->cfg->redis_url), args[0]);
		} else if (strcmp(t.val, "client_max_body_size") == 0 && argc >= 1) {
			if (parse_size_bytes(args[0], &loc->client_max_body_size) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid client_max_body_size '%s'", lx->file, t.line, args[0]);
				return -1;
			}
			loc->has_client_max_body_size = 1;
		} else if (strcmp(t.val, "include") == 0 && argc >= 1) {
			if (parse_include_directive(ctx, lx->file, t.line, args[0], NX_SCOPE_LOCATION, srv, loc) != 0) return -1;
		}
	}
}

static int parse_listen_directive(hw_nginx_server *srv, char args[][512], int argc, const char *file, int line,
                                  char *err, size_t err_cap) {
	if (argc < 1) {
		snprintf(err, err_cap, "%s:%d: listen requires an address or port", file, line);
		return -1;
	}
	if (srv->listen_count >= HW_NGINX_MAX_LISTENS) {
		snprintf(err, err_cap, "%s:%d: too many listen directives", file, line);
		return -1;
	}
	hw_nginx_listen *ls = &srv->listens[srv->listen_count++];
	memset(ls, 0, sizeof(*ls));
	// Modern defaults: SO_REUSEPORT is on by default for every listener, and port 443 enables
	// TLS + HTTP/2 + HTTP/3 (QUIC) automatically unless opted out with `plain` / `no_ssl`.
	ls->reuseport = 1;

	// Pure numeric port or host:port / [::]:port
	char *end = NULL;
	long bare_port = strtol(args[0], &end, 10);
	if (end != args[0] && *end == '\0' && bare_port >= 1 && bare_port <= 65535) {
		memcpy(ls->addr, "0.0.0.0", sizeof("0.0.0.0"));
		ls->port = (uint16_t)bare_port;
	} else {
		if (parse_host_port(args[0], 80, ls->addr, sizeof(ls->addr), &ls->port) != 0) {
			snprintf(err, err_cap, "%s:%d: invalid listen address '%s'", file, line, args[0]);
			return -1;
		}
	}
	if (ls->port == 443) {
		ls->ssl = 1;
		ls->http2 = 1;
		ls->quic = 1;
	}

	for (int i = 1; i < argc; i++) {
		if (strcmp(args[i], "ssl") == 0) {
			ls->ssl = 1;
		} else if (strcmp(args[i], "plain") == 0 || strcmp(args[i], "no_ssl") == 0) {
			ls->ssl = 0;
			ls->quic = 0;
		} else if (strcmp(args[i], "http2") == 0) {
			ls->http2 = 1;
		} else if (strcmp(args[i], "quic") == 0 || strcmp(args[i], "http3") == 0) {
			ls->quic = 1;
		} else if (strcmp(args[i], "reuseport") == 0) {
			ls->reuseport = 1;
		} else if (strcmp(args[i], "default_server") == 0 || strcmp(args[i], "default") == 0) {
			ls->default_server = 1;
			srv->default_server = 1;
		}
	}
	return 0;
}

static int add_server_name_entry(nx_parse_ctx *ctx, const char *file, int line, hw_nginx_server *srv,
                                 const char *raw) {
	if (!raw || !raw[0]) return 0;
	if (strlen(raw) >= sizeof(srv->names[0].raw)) {
		snprintf(ctx->err, ctx->err_cap, "%s:%d: server_name '%.*s...' exceeds maximum length (%zu bytes)", file, line,
		         48, raw, sizeof(srv->names[0].raw) - 1);
		return -1;
	}
	if (srv->name_count >= HW_NGINX_MAX_SERVER_NAMES) {
		snprintf(ctx->err, ctx->err_cap, "%s:%d: too many server_name entries in server block (max %d)", file, line,
		         HW_NGINX_MAX_SERVER_NAMES);
		return -1;
	}
	if (srv->name_count >= srv->name_cap) {
		int ncap = srv->name_cap ? srv->name_cap * 2 : 8;
		if (ncap > HW_NGINX_MAX_SERVER_NAMES) ncap = HW_NGINX_MAX_SERVER_NAMES;
		hw_nginx_server_name *nn = realloc(srv->names, (size_t)ncap * sizeof(*nn));
		if (!nn) {
			snprintf(ctx->err, ctx->err_cap, "out of memory allocating server_name entries");
			return -1;
		}
		srv->names = nn;
		srv->name_cap = ncap;
	}
	hw_nginx_server_name *sn = &srv->names[srv->name_count++];
	memset(sn, 0, sizeof(*sn));
	copy_str(sn->raw, sizeof(sn->raw), raw);

	if (strcmp(raw, "_") == 0 || strcmp(raw, "*") == 0) {
		sn->kind = HW_SNAME_CATCH_ALL;
		copy_str(sn->pattern, sizeof(sn->pattern), raw);
	} else if (strncmp(raw, "~*", 2) == 0) {
		sn->kind = HW_SNAME_REGEX_ICASE;
		copy_str(sn->pattern, sizeof(sn->pattern), raw + 2);
	} else if (raw[0] == '~') {
		sn->kind = HW_SNAME_REGEX;
		copy_str(sn->pattern, sizeof(sn->pattern), raw + 1);
	} else if (strncmp(raw, "*.", 2) == 0) {
		sn->kind = HW_SNAME_WILD_PREFIX;
		size_t n = strlen(raw + 1);
		if (n >= sizeof(sn->pattern)) n = sizeof(sn->pattern) - 1;
		for (size_t i = 0; i < n; i++) sn->pattern[i] = (char)g_lower_lut[(unsigned char)raw[1 + i]];
		sn->pattern[n] = '\0'; // ".example.com"
	} else if (raw[0] == '.' && raw[1] != '\0') {
		sn->kind = HW_SNAME_WILD_PREFIX;
		size_t n = strlen(raw);
		if (n >= sizeof(sn->pattern)) n = sizeof(sn->pattern) - 1;
		for (size_t i = 0; i < n; i++) sn->pattern[i] = (char)g_lower_lut[(unsigned char)raw[i]];
		sn->pattern[n] = '\0';
	} else if (ends_with(raw, ".*") && strlen(raw) > 2) {
		sn->kind = HW_SNAME_WILD_SUFFIX;
		size_t n = strlen(raw) - 1; // keep trailing '.' e.g. "example."
		if (n >= sizeof(sn->pattern)) n = sizeof(sn->pattern) - 1;
		for (size_t i = 0; i < n; i++) sn->pattern[i] = (char)g_lower_lut[(unsigned char)raw[i]];
		sn->pattern[n] = '\0';
	} else {
		sn->kind = HW_SNAME_EXACT;
		size_t n = strlen(raw);
		if (n >= sizeof(sn->pattern)) n = sizeof(sn->pattern) - 1;
		for (size_t i = 0; i < n; i++) sn->pattern[i] = (char)g_lower_lut[(unsigned char)raw[i]];
		sn->pattern[n] = '\0';
	}
	return 0;
}

static int parse_server_name_directive(nx_parse_ctx *ctx, nx_lexer *lx, hw_nginx_server *srv, int line) {
	int count = 0;
	for (;;) {
		nx_tok arg;
		if (lx_next(lx, &arg, ctx->err, ctx->err_cap) != 0) return -1;
		if (arg.kind == NX_SEMI) {
			if (count == 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: server_name requires at least one hostname", lx->file, line);
				return -1;
			}
			return 0;
		}
		if (arg.kind != NX_WORD) {
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected token in server_name directive", lx->file, arg.line);
			return -1;
		}
		if (add_server_name_entry(ctx, lx->file, arg.line, srv, arg.val) != 0) return -1;
		count++;
	}
}

static int parse_server_body(nx_parse_ctx *ctx, nx_lexer *lx, hw_nginx_server *srv, int expect_rbrace) {
	for (;;) {
		nx_tok t;
		if (lx_next(lx, &t, ctx->err, ctx->err_cap) != 0) return -1;
		if (t.kind == NX_EOF) {
			if (!expect_rbrace) return 0;
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unterminated server block", lx->file, t.line);
			return -1;
		}
		if (t.kind == NX_RBRACE) {
			if (expect_rbrace) return 0;
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected '}'", lx->file, t.line);
			return -1;
		}
		if (t.kind != NX_WORD) {
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected token in server block", lx->file, t.line);
			return -1;
		}
		if (is_lua_directive(t.val, t.len)) {
			if (handle_lua_directive(ctx, lx, t.val, t.line, "server", srv, NULL) != 0) return -1;
			continue;
		}
		if (strcmp(t.val, "server_name") == 0) {
			if (parse_server_name_directive(ctx, lx, srv, t.line) != 0) return -1;
			continue;
		}

		char args[32][512];
		int argc = 0, brace = 0;
		if (read_args(lx, args, 32, &argc, &brace, ctx->err, ctx->err_cap) != 0) return -1;

		if (brace) {
			if (strcmp(t.val, "location") == 0) {
				hw_nginx_location *loc = add_location(srv);
				if (!loc) {
					snprintf(ctx->err, ctx->err_cap, "out of memory allocating location");
					return -1;
				}
				if (argc == 1) {
					loc->match = HW_LOC_PREFIX;
					copy_str(loc->pattern, sizeof(loc->pattern), args[0]);
				} else if (argc >= 2) {
					if (strcmp(args[0], "=") == 0) {
						loc->match = HW_LOC_EXACT;
					} else if (strcmp(args[0], "^~") == 0) {
						loc->match = HW_LOC_PREFIX_STOP;
					} else if (strcmp(args[0], "~") == 0) {
						loc->match = HW_LOC_REGEX;
					} else if (strcmp(args[0], "~*") == 0) {
						loc->match = HW_LOC_REGEX_ICASE;
					} else {
						snprintf(ctx->err, ctx->err_cap, "%s:%d: unknown location modifier '%s'", lx->file, t.line,
						         args[0]);
						return -1;
					}
					copy_str(loc->pattern, sizeof(loc->pattern), args[1]);
				} else {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: location requires a pattern", lx->file, t.line);
					return -1;
				}
				if (parse_location_body(ctx, lx, srv, loc, 1) != 0) return -1;
			} else if (strcmp(t.val, "redis_ssl") == 0) {
				if (parse_redis_ssl_block(ctx, lx, &srv->redis_ssl) != 0) return -1;
			} else if (strcmp(t.val, "wisp") == 0) {
				if (argc < 1) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: wisp requires a mount path", lx->file, t.line);
					return -1;
				}
				if (srv->wisp_count >= HW_NGINX_MAX_WISP_MOUNTS) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: too many wisp blocks in server", lx->file, t.line);
					return -1;
				}
				hw_nginx_wisp *wm = &srv->wisps[srv->wisp_count++];
				if (parse_wisp_block(ctx, lx, args[0], wm) != 0) return -1;
				// Also create a corresponding location so location matching sees this wisp mount.
				hw_nginx_location *loc = add_location(srv);
				if (!loc) {
					snprintf(ctx->err, ctx->err_cap, "out of memory allocating wisp location");
					return -1;
				}
				loc->match = HW_LOC_PREFIX_STOP;
				copy_str(loc->pattern, sizeof(loc->pattern), wm->path);
				loc->is_wisp = 1;
				loc->wisp = *wm;
			} else if (strcmp(t.val, "site") == 0) {
				if (argc < 1) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: site requires a root path or git URL", lx->file, t.line);
					return -1;
				}
				if (parse_site_directive_args(ctx, lx->file, t.line, srv, args, argc) != 0) return -1;
				if (parse_site_block(ctx, lx, srv) != 0) return -1;
			} else {
				if (skip_block(lx, t.line, ctx->err, ctx->err_cap) != 0) return -1;
			}
			continue;
		}

		if (strcmp(t.val, "listen") == 0) {
			if (parse_listen_directive(srv, args, argc, lx->file, t.line, ctx->err, ctx->err_cap) != 0) return -1;
		} else if (strcmp(t.val, "site") == 0 && argc >= 1) {
			if (parse_site_directive_args(ctx, lx->file, t.line, srv, args, argc) != 0) return -1;
		} else if (strcmp(t.val, "watch_worktree") == 0 && argc >= 1) {
			if (srv->watch_count >= HW_NGINX_MAX_WATCHES) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: too many watch_worktree directives in server", lx->file,
				         t.line);
				return -1;
			}
			hw_watch_target_cfg wc;
			if (hw_watch_parse_spec(args[0], &wc) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid watch_worktree target '%s'", lx->file, t.line,
				         args[0]);
				return -1;
			}
			for (int wi = 1; wi < argc; wi++) {
				if (strncmp(args[wi], "to=", 3) == 0) {
					if (!hw_watch_validate_path(args[wi] + 3)) {
						snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid watch_worktree destination '%s'", lx->file,
						         t.line, args[wi] + 3);
						return -1;
					}
					copy_str(wc.local_dest, sizeof(wc.local_dest), args[wi] + 3);
				} else if (strncmp(args[wi], "debounce=", 9) == 0) {
					long v = strtol(args[wi] + 9, NULL, 10);
					if (v > 0 && v <= 60000) wc.debounce_ms = (uint32_t)v;
				} else if (strncmp(args[wi], "interval=", 9) == 0) {
					const char *iv = args[wi] + 9;
					char *ep = NULL;
					long v = strtol(iv, &ep, 10);
					if (v > 0) {
						if (ep && (*ep == 's' || *ep == 'S') && ep[1] == '\0') v *= 1000;
						if (v <= 3600000) wc.interval_ms = (uint32_t)v;
					}
				}
			}
			srv->watches[srv->watch_count++] = wc;
		} else if (strcmp(t.val, "js_runtime") == 0 && argc >= 1) {
			copy_str(srv->js_runtime, sizeof(srv->js_runtime), args[0]);
		} else if (strcmp(t.val, "js_pg_role") == 0 && argc >= 1) {
			copy_str(srv->pg_role, sizeof(srv->pg_role), args[0]);
		} else if (strcmp(t.val, "js_pg_dsn") == 0 && argc >= 1) {
			copy_str(srv->pg_dsn, sizeof(srv->pg_dsn), args[0]);
		} else if (strcmp(t.val, "js_secrets_file") == 0 && argc >= 1) {
			copy_str(srv->secrets_file, sizeof(srv->secrets_file), args[0]);
		} else if (strcmp(t.val, "js_exec_timeout_ms") == 0 && argc >= 1) {
			char *end = NULL;
			unsigned long ms = strtoul(args[0], &end, 10);
			if (end != args[0] && *end == '\0' && (ms == 0 || (ms >= 500UL && ms <= 300000UL))) {
				srv->js_exec_timeout_ms = (uint32_t)ms;
			}
		} else if (strcmp(t.val, "js_ws_route") == 0 && argc >= 1 && srv->js_ws_route_count < 8) {
			copy_str(srv->js_ws_routes[srv->js_ws_route_count++], sizeof(srv->js_ws_routes[0]), args[0]);
		} else if (strcmp(t.val, "stomp_edge") == 0 && argc >= 1) {
			copy_str(srv->stomp_edge_so, sizeof(srv->stomp_edge_so), args[0]);
		} else if (strcmp(t.val, "root") == 0 && argc >= 1) {
			copy_str(srv->root, sizeof(srv->root), args[0]);
		} else if (strcmp(t.val, "ssl_certificate") == 0 && argc >= 1) {
			copy_str(srv->ssl_certificate, sizeof(srv->ssl_certificate), args[0]);
		} else if (strcmp(t.val, "ssl_certificate_key") == 0 && argc >= 1) {
			copy_str(srv->ssl_certificate_key, sizeof(srv->ssl_certificate_key), args[0]);
		} else if (strcmp(t.val, "error_page") == 0 && argc >= 2) {
			const char *uri = args[argc - 1];
			for (int i = 0; i < argc - 1 && srv->error_page_count < HW_NGINX_MAX_ERROR_PAGES; i++) {
				if (args[i][0] == '=') continue;
				int code = (int)strtol(args[i], NULL, 10);
				if (code >= 300 && code <= 599) {
					hw_nginx_error_page *ep = &srv->error_pages[srv->error_page_count++];
					ep->code = code;
					copy_str(ep->uri, sizeof(ep->uri), uri);
				}
			}
		} else if (strcmp(t.val, "pg_dsn") == 0 && argc >= 1) {
			copy_str(ctx->cfg->pg_dsn, sizeof(ctx->cfg->pg_dsn), args[0]);
		} else if (strcmp(t.val, "redis_url") == 0 && argc >= 1) {
			copy_str(ctx->cfg->redis_url, sizeof(ctx->cfg->redis_url), args[0]);
		} else if (strcmp(t.val, "client_max_body_size") == 0 && argc >= 1) {
			if (parse_size_bytes(args[0], &srv->client_max_body_size) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid client_max_body_size '%s'", lx->file, t.line, args[0]);
				return -1;
			}
			srv->has_client_max_body_size = 1;
		} else if (strcmp(t.val, "add_header") == 0) {
			if (parse_add_header_args(srv->add_headers, &srv->add_header_count, HW_SITE_MAX_HEADERS, args, argc,
			                          lx->file, t.line, ctx->err, ctx->err_cap) != 0) {
				return -1;
			}
		} else if (strcmp(t.val, "return") == 0 && argc >= 1) {
			char *end = NULL;
			long code = strtol(args[0], &end, 10);
			if (end == args[0] || *end != '\0' || code < 100 || code > 599) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid return status '%s'", lx->file, t.line, args[0]);
				return -1;
			}
			srv->has_return = 1;
			srv->return_code = (int)code;
			if (argc >= 2) copy_str(srv->return_body, sizeof(srv->return_body), args[1]);
		} else if (strcmp(t.val, "rewrite") == 0) {
			if (parse_rewrite_args(srv->rewrites, &srv->rewrite_count, HW_NGINX_MAX_REWRITES, args, argc, lx->file,
			                       t.line, ctx->err, ctx->err_cap) != 0) {
				return -1;
			}
		} else if (strcmp(t.val, "krunk_raw_udp") == 0) {
			if (argc < 2 || args[0][0] != '/') {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: krunk_raw_udp expects '<path> <host:port_lo-port_hi>'",
				         lx->file, t.line);
				return -1;
			}
			const char *colon = strrchr(args[1], ':');
			if (!colon || colon == args[1] || !colon[1]) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid krunk_raw_udp target '%s'", lx->file, t.line, args[1]);
				return -1;
			}
			hw_knet_port_range pr;
			if (hw_knet_parse_port_range(colon + 1, &pr) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid krunk_raw_udp port range '%s'", lx->file, t.line,
				         colon + 1);
				return -1;
			}
			size_t hlen = (size_t)(colon - args[1]);
			if (hlen >= sizeof(srv->krunk_raw_udp.host)) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: krunk_raw_udp host too long", lx->file, t.line);
				return -1;
			}
			srv->krunk_raw_udp.enabled = 1;
			copy_str(srv->krunk_raw_udp.path, sizeof(srv->krunk_raw_udp.path), args[0]);
			memcpy(srv->krunk_raw_udp.host, args[1], hlen);
			srv->krunk_raw_udp.host[hlen] = '\0';
			srv->krunk_raw_udp.port_lo = pr.lo;
			srv->krunk_raw_udp.port_hi = pr.hi;
		} else if (strcmp(t.val, "use") == 0) {
			if (argc < 1) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: use expects '<module> [arg]'", lx->file, t.line);
				return -1;
			}
			if (srv->use_count >= HW_NGINX_MAX_USES) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: too many use directives", lx->file, t.line);
				return -1;
			}
			hw_nginx_use *u = &srv->uses[srv->use_count++];
			memset(u, 0, sizeof(*u));
			copy_str(u->name, sizeof(u->name), args[0]);
			if (argc >= 2) join_args(args + 1, argc - 1, u->arg, sizeof(u->arg));
		} else if (strcmp(t.val, "captcha_app") == 0) {
			if (argc < 1) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: captcha_app expects 'on|off [arg]'", lx->file, t.line);
				return -1;
			}
			int on = 0;
			if (parse_on_off(args[0], &on) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: captcha_app expects on|off", lx->file, t.line);
				return -1;
			}
			if (on) {
				if (srv->use_count >= HW_NGINX_MAX_USES) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: too many use directives", lx->file, t.line);
					return -1;
				}
				hw_nginx_use *u = &srv->uses[srv->use_count++];
				memset(u, 0, sizeof(*u));
				copy_str(u->name, sizeof(u->name), "captcha_app");
				if (argc >= 2) join_args(args + 1, argc - 1, u->arg, sizeof(u->arg));
			}
		} else if (strcmp(t.val, "roblox_hwpk") == 0) {
			if (argc < 1) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: roblox_hwpk expects 'on|off [arg]'", lx->file, t.line);
				return -1;
			}
			int on = 0;
			if (parse_on_off(args[0], &on) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: roblox_hwpk expects on|off", lx->file, t.line);
				return -1;
			}
			if (on) {
				if (srv->use_count >= HW_NGINX_MAX_USES) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: too many use directives", lx->file, t.line);
					return -1;
				}
				hw_nginx_use *u = &srv->uses[srv->use_count++];
				memset(u, 0, sizeof(*u));
				copy_str(u->name, sizeof(u->name), "roblox_hwpk");
				if (argc >= 2) join_args(args + 1, argc - 1, u->arg, sizeof(u->arg));
			}
		} else if (strcmp(t.val, "allow") == 0 && argc >= 1) {
			if (strcmp(args[0], "all") == 0) {
				srv->ip_deny_all = 0;
				srv->ip_allow_count = 0;
			} else if (srv->ip_allow_count >= HW_SITE_MAX_IP_ALLOWS) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: too many allow directives", lx->file, t.line);
				return -1;
			} else if (hw_site_parse_cidr(args[0], &srv->ip_allows[srv->ip_allow_count]) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid allow address/CIDR '%s'", lx->file, t.line, args[0]);
				return -1;
			} else {
				srv->ip_allow_count++;
			}
		} else if (strcmp(t.val, "deny") == 0 && argc >= 1) {
			if (strcmp(args[0], "all") == 0) {
				srv->ip_deny_all = 1;
			} else {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: deny only supports 'all'", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "holt_guard") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &srv->holt_guard) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: holt_guard expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "holt_guard_mount") == 0 && argc >= 1) {
			copy_str(srv->holt_guard_mount, sizeof(srv->holt_guard_mount), args[0]);
		} else if (strcmp(t.val, "holt_guard_secret") == 0 && argc >= 1) {
			copy_str(srv->holt_guard_secret, sizeof(srv->holt_guard_secret), args[0]);
		} else if (strcmp(t.val, "holt_wisp_ticket") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &srv->holt_wisp_ticket) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: holt_wisp_ticket expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "holt_wisp_check_ip") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &srv->holt_wisp_check_ip) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: holt_wisp_check_ip expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "holt_filter") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &srv->holt_filter) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: holt_filter expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "holt_filter_vendor") == 0 && argc >= 1) {
			copy_str(srv->holt_filter_vendor, sizeof(srv->holt_filter_vendor), args[0]);
		} else if (strcmp(t.val, "coop_coep") == 0 && argc >= 1) {
			if (strcmp(args[0], "credentialless") == 0) {
				srv->coop_coep = 2;
			} else if (parse_on_off(args[0], &srv->coop_coep) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: coop_coep expects on|off|credentialless", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "cors") == 0 && argc >= 1) {
			int on = 0;
			if (argc == 1 && parse_on_off(args[0], &on) == 0) {
				srv->cors_enabled = on;
				if (on) {
					copy_str(srv->cors_origin, sizeof(srv->cors_origin), "*");
				} else {
					srv->cors_origin[0] = '\0';
				}
			} else {
				srv->cors_enabled = 1;
				size_t off = 0;
				srv->cors_origin[0] = '\0';
				for (int ai = 0; ai < argc; ai++) {
					int w = snprintf(srv->cors_origin + off, sizeof(srv->cors_origin) - off, "%s%s", ai > 0 ? " " : "",
					                 args[ai]);
					if (w <= 0 || off + (size_t)w >= sizeof(srv->cors_origin)) break;
					off += (size_t)w;
				}
			}
		} else if (strcmp(t.val, "minify") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &srv->site_spec.prebake_minify) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: minify expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "safari_compat") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &srv->safari_compat) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: safari_compat expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "reviq") == 0 && argc >= 1) {
			if (parse_on_off(args[0], &srv->reviq) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: reviq expects on|off", lx->file, t.line);
				return -1;
			}
		} else if (strcmp(t.val, "wisp_upstream") == 0 || strcmp(t.val, "bare_server") == 0) {
			if (argc < 2) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: %s expects '<path> <target>'", lx->file, t.line, t.val);
				return -1;
			}
			hw_nginx_location *loc = add_location(srv);
			if (!loc) {
				snprintf(ctx->err, ctx->err_cap, "out of memory allocating location");
				return -1;
			}
			loc->match = HW_LOC_PREFIX_STOP;
			copy_str(loc->pattern, sizeof(loc->pattern), args[0]);
			copy_str(loc->proxy_pass, sizeof(loc->proxy_pass), args[1]);
			extract_proxy_pass(args[1], loc->proxy_upstream, sizeof(loc->proxy_upstream), loc->proxy_path,
			                   sizeof(loc->proxy_path));
			if (strcmp(t.val, "wisp_upstream") == 0) {
				loc->is_wisp = 1;
				copy_str(loc->wisp.path, sizeof(loc->wisp.path), args[0]);
				copy_str(loc->wisp.backend, sizeof(loc->wisp.backend), args[1]);
			}
		} else if (strcmp(t.val, "scramjet_assets") == 0 || strcmp(t.val, "epoxy_assets") == 0) {
			if (argc < 2) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: %s expects '<path> <dir>'", lx->file, t.line, t.val);
				return -1;
			}
			hw_nginx_location *loc = add_location(srv);
			if (!loc) {
				snprintf(ctx->err, ctx->err_cap, "out of memory allocating location");
				return -1;
			}
			loc->match = HW_LOC_PREFIX_STOP;
			copy_str(loc->pattern, sizeof(loc->pattern), args[0]);
			copy_str(loc->alias, sizeof(loc->alias), args[1]);
		} else if (strcmp(t.val, "include") == 0 && argc >= 1) {
			if (parse_include_directive(ctx, lx->file, t.line, args[0], NX_SCOPE_SERVER, srv, NULL) != 0) return -1;
		}
	}
}

static int parse_http_or_main(nx_parse_ctx *ctx, nx_lexer *lx, enum nx_scope scope, int expect_rbrace) {
	const char *scope_name = (scope == NX_SCOPE_HTTP) ? "http" : "main";
	for (;;) {
		nx_tok t;
		if (lx_next(lx, &t, ctx->err, ctx->err_cap) != 0) return -1;
		if (t.kind == NX_EOF) {
			if (!expect_rbrace) return 0;
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unterminated %s block", lx->file, t.line, scope_name);
			return -1;
		}
		if (t.kind == NX_RBRACE) {
			if (expect_rbrace) return 0;
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected '}'", lx->file, t.line);
			return -1;
		}
		if (t.kind != NX_WORD) {
			snprintf(ctx->err, ctx->err_cap, "%s:%d: unexpected token in %s context", lx->file, t.line, scope_name);
			return -1;
		}
		if (is_lua_directive(t.val, t.len)) {
			if (handle_lua_directive(ctx, lx, t.val, t.line, scope_name, NULL, NULL) != 0) return -1;
			continue;
		}

		char args[16][512];
		int argc = 0, brace = 0;
		if (read_args(lx, args, 16, &argc, &brace, ctx->err, ctx->err_cap) != 0) return -1;

		if (brace) {
			if (strcmp(t.val, "http") == 0) {
				if (scope != NX_SCOPE_MAIN) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: nested http {} block is not allowed", lx->file, t.line);
					return -1;
				}
				if (parse_http_or_main(ctx, lx, NX_SCOPE_HTTP, 1) != 0) return -1;
			} else if (strcmp(t.val, "upstream") == 0) {
				if (argc < 1) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: upstream requires a name", lx->file, t.line);
					return -1;
				}
				if (parse_upstream_block(ctx, lx, args[0]) != 0) return -1;
			} else if (strcmp(t.val, "server") == 0) {
				hw_nginx_server *srv = add_server(ctx);
				if (!srv) {
					snprintf(ctx->err, ctx->err_cap, "out of memory allocating server");
					return -1;
				}
				if (parse_server_body(ctx, lx, srv, 1) != 0) return -1;
			} else if (strcmp(t.val, "map") == 0) {
				if (argc < 2) {
					snprintf(ctx->err, ctx->err_cap, "%s:%d: map requires '<$src> <$dst>'", lx->file, t.line);
					return -1;
				}
				if (parse_map_block(ctx, lx, args[0], args[1]) != 0) return -1;
			} else if (strcmp(t.val, "redis_ssl") == 0) {
				if (parse_redis_ssl_block(ctx, lx, &ctx->cfg->redis_ssl) != 0) return -1;
			} else {
				if (skip_block(lx, t.line, ctx->err, ctx->err_cap) != 0) return -1;
			}
			continue;
		}

		if (strcmp(t.val, "limit_req_zone") == 0) {
			if (parse_limit_req_zone(ctx, lx, t.line, args, argc) != 0) return -1;
		} else if (strcmp(t.val, "pg_dsn") == 0 && argc >= 1) {
			copy_str(ctx->cfg->pg_dsn, sizeof(ctx->cfg->pg_dsn), args[0]);
		} else if (strcmp(t.val, "redis_url") == 0 && argc >= 1) {
			copy_str(ctx->cfg->redis_url, sizeof(ctx->cfg->redis_url), args[0]);
		} else if (strcmp(t.val, "client_max_body_size") == 0 && argc >= 1) {
			if (parse_size_bytes(args[0], &ctx->cfg->client_max_body_size) != 0) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: invalid client_max_body_size '%s'", lx->file, t.line, args[0]);
				return -1;
			}
			ctx->cfg->has_client_max_body_size = 1;
		} else if (strcmp(t.val, "add_header") == 0) {
			if (parse_add_header_args(ctx->cfg->http_headers, &ctx->cfg->http_header_count, HW_SITE_MAX_HEADERS, args,
			                          argc, lx->file, t.line, ctx->err, ctx->err_cap) != 0) {
				return -1;
			}
		} else if (strcmp(t.val, "include") == 0 && argc >= 1) {
			if (parse_include_directive(ctx, lx->file, t.line, args[0], scope, NULL, NULL) != 0) return -1;
		}
	}
}

static char *read_entire_file(const char *path, size_t *len_out, char *err, size_t err_cap) {
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(err, err_cap, "%s: %s", path, strerror(errno));
		return NULL;
	}
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		snprintf(err, err_cap, "%s: fseek failed", path);
		return NULL;
	}
	long sz = ftell(f);
	if (sz < 0 || sz > 16 * 1024 * 1024) {
		fclose(f);
		snprintf(err, err_cap, "%s: config file too large or unreadable", path);
		return NULL;
	}
	if (fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		snprintf(err, err_cap, "%s: fseek failed", path);
		return NULL;
	}
	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(f);
		snprintf(err, err_cap, "out of memory reading %s", path);
		return NULL;
	}
	size_t nread = fread(buf, 1, (size_t)sz, f);
	int ferr = ferror(f);
	fclose(f);
	if (ferr || nread != (size_t)sz) {
		free(buf);
		snprintf(err, err_cap, "%s: read error", path);
		return NULL;
	}
	buf[nread] = '\0';
	*len_out = nread;
	return buf;
}

static int parse_file_in_scope(nx_parse_ctx *ctx, const char *path, enum nx_scope scope, hw_nginx_server *srv,
                               hw_nginx_location *loc) {
	size_t len = 0;
	char *buf = read_entire_file(path, &len, ctx->err, ctx->err_cap);
	if (!buf) return -1;
	nx_lexer lx;
	lx_init(&lx, path, buf, len);
	int rc;
	if (scope == NX_SCOPE_LOCATION) {
		rc = parse_location_body(ctx, &lx, srv, loc, 0);
	} else if (scope == NX_SCOPE_SERVER) {
		rc = parse_server_body(ctx, &lx, srv, 0);
	} else {
		rc = parse_http_or_main(ctx, &lx, scope, 0);
	}
	free(buf);
	return rc;
}

static int cmp_str_ptr(const void *a, const void *b) {
	const char *const *sa = a;
	const char *const *sb = b;
	return strcmp(*sa, *sb);
}

static int parse_include_directive(nx_parse_ctx *ctx, const char *cur_file, int line, const char *pattern,
                                   enum nx_scope scope, hw_nginx_server *srv, hw_nginx_location *loc) {
	if (ctx->include_depth >= HW_NGINX_MAX_INCLUDE_DEPTH) {
		snprintf(ctx->err, ctx->err_cap, "%s:%d: include depth exceeds max (%d)", cur_file, line,
		         HW_NGINX_MAX_INCLUDE_DEPTH);
		return -1;
	}

	char resolved[PATH_MAX];
	if (pattern[0] == '/') {
		copy_str(resolved, sizeof(resolved), pattern);
	} else {
		const char *dir = ctx->base_dir;
		char cur_dir[PATH_MAX];
		const char *slash = cur_file ? strrchr(cur_file, '/') : NULL;
		if (slash && slash != cur_file) {
			size_t dlen = (size_t)(slash - cur_file);
			if (dlen >= sizeof(cur_dir)) dlen = sizeof(cur_dir) - 1;
			memcpy(cur_dir, cur_file, dlen);
			cur_dir[dlen] = '\0';
			dir = cur_dir;
		}
		if (dir && *dir) {
			int rn = snprintf(resolved, sizeof(resolved), "%s/%s", dir, pattern);
			if (rn <= 0 || (size_t)rn >= sizeof(resolved)) {
				snprintf(ctx->err, ctx->err_cap, "%s:%d: include path too long", cur_file, line);
				return -1;
			}
		} else {
			copy_str(resolved, sizeof(resolved), pattern);
		}
	}

	ctx->include_depth++;
	int rc = 0;

	if (strchr(resolved, '*') || strchr(resolved, '?')) {
		const char *slash = strrchr(resolved, '/');
		char dir_part[PATH_MAX];
		const char *glob_part;
		if (slash) {
			size_t dlen = (size_t)(slash - resolved);
			if (dlen == 0) {
				snprintf(dir_part, sizeof(dir_part), "/");
			} else {
				if (dlen >= sizeof(dir_part)) dlen = sizeof(dir_part) - 1;
				memcpy(dir_part, resolved, dlen);
				dir_part[dlen] = '\0';
			}
			glob_part = slash + 1;
		} else {
			snprintf(dir_part, sizeof(dir_part), ".");
			glob_part = resolved;
		}

		record_watched_path(ctx->cfg, dir_part);
		DIR *d = opendir(dir_part);
		if (d) {
			size_t match_offs[256];
			const char *matches[256];
			int nmatches = 0;
			char *pool = NULL;
			size_t pool_len = 0, pool_cap = 0;
			struct dirent *ent;
			while ((ent = readdir(d)) != NULL) {
				if (ent->d_name[0] == '.') continue;
				if (!hw_site_glob_match(glob_part, ent->d_name)) continue;
				if (nmatches >= (int)HW_ARRAY_LEN(match_offs)) break;
				char full[PATH_MAX];
				int fn = snprintf(full, sizeof(full), "%s/%s", dir_part, ent->d_name);
				if (fn <= 0 || (size_t)fn >= sizeof(full)) continue;
				struct stat st;
				if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
				size_t need = (size_t)fn + 1;
				if (pool_len + need > pool_cap) {
					size_t ncap = pool_cap ? pool_cap * 2 : 4096;
					while (ncap < pool_len + need) ncap *= 2;
					char *np = realloc(pool, ncap);
					if (!np) {
						rc = -1;
						snprintf(ctx->err, ctx->err_cap, "out of memory expanding include");
						break;
					}
					pool = np;
					pool_cap = ncap;
				}
				match_offs[nmatches++] = pool_len;
				memcpy(pool + pool_len, full, need);
				pool_len += need;
			}
			closedir(d);
			for (int i = 0; i < nmatches; i++) matches[i] = pool + match_offs[i];
			qsort(matches, (size_t)nmatches, sizeof(matches[0]), cmp_str_ptr);
			for (int i = 0; i < nmatches && rc == 0; i++) {
				record_watched_path(ctx->cfg, matches[i]);
				rc = parse_file_in_scope(ctx, matches[i], scope, srv, loc);
			}
			free(pool);
		}
	} else {
		record_watched_path(ctx->cfg, resolved);
		rc = parse_file_in_scope(ctx, resolved, scope, srv, loc);
	}

	ctx->include_depth--;
	return rc;
}

// ---- Compile parsed Nginx config into hw_site_table + hw_upstream_table -----------------------

static void apply_header_to_site(hw_site *site, const hw_nginx_header *h) {
	if (!h->name[0]) return;
	switch ((unsigned char)h->name[0] | 0x20u) {
	case 's':
		if (strcasecmp(h->name, "Strict-Transport-Security") == 0) {
			copy_str(site->hsts, sizeof(site->hsts), h->value);
			return;
		}
		break;
	case 'c':
		if (strcasecmp(h->name, "Content-Security-Policy") == 0) {
			copy_str(site->csp, sizeof(site->csp), h->value);
			return;
		}
		if (strcasecmp(h->name, "Cross-Origin-Opener-Policy") == 0) {
			copy_str(site->coop, sizeof(site->coop), h->value);
			return;
		}
		if (strcasecmp(h->name, "Cross-Origin-Embedder-Policy") == 0) {
			copy_str(site->coep, sizeof(site->coep), h->value);
			return;
		}
		if (strcasecmp(h->name, "Cross-Origin-Resource-Policy") == 0) {
			copy_str(site->corp, sizeof(site->corp), h->value);
			return;
		}
		break;
	case 'x':
		if (strcasecmp(h->name, "X-Frame-Options") == 0) {
			copy_str(site->x_frame_options, sizeof(site->x_frame_options), h->value);
			return;
		}
		if (strcasecmp(h->name, "X-Content-Type-Options") == 0) {
			copy_str(site->x_content_type_options, sizeof(site->x_content_type_options), h->value);
			return;
		}
		break;
	case 'r':
		if (strcasecmp(h->name, "Referrer-Policy") == 0) {
			copy_str(site->referrer_policy, sizeof(site->referrer_policy), h->value);
			return;
		}
		break;
	case 'a':
		if (strcasecmp(h->name, "Access-Control-Allow-Origin") == 0) {
			copy_str(site->cors_origin, sizeof(site->cors_origin), h->value);
			return;
		}
		break;
	default:
		break;
	}
	if (site->header_count < HW_SITE_MAX_HEADERS) {
		hw_site_header *dst = &site->headers[site->header_count++];
		copy_str(dst->name, sizeof(dst->name), h->name);
		copy_str(dst->value, sizeof(dst->value), h->value);
	}
}

static int compile_location_to_route(hw_site *site, const hw_nginx_location *loc) {
	if (site->route_count >= HW_SITE_MAX_ROUTES) return 0;
	// Only compile path-based locations (=, ^~, prefix) into hw_site_route; regex locations
	// stay on hw_nginx_server for hw_nginx_match_location().
	if (loc->match == HW_LOC_REGEX || loc->match == HW_LOC_REGEX_ICASE) return 0;

	hw_site_route *rt = &site->routes[site->route_count++];
	// site->routes lives inside freshly calloc()'d st->sites, so skip redundant 19 KiB memset.
	rt->match = (loc->match == HW_LOC_EXACT) ? HW_ROUTE_EXACT : HW_ROUTE_PREFIX;
	copy_str(rt->pattern, sizeof(rt->pattern), loc->pattern);
	int extra_hdr_count = 0;
	for (int h = 0; h < loc->add_header_count; h++) {
		if (((unsigned char)loc->add_headers[h].name[0] | 0x20u) == 'c' &&
		    strcasecmp(loc->add_headers[h].name, "Cache-Control") == 0) {
			copy_str(rt->cache_control, sizeof(rt->cache_control), loc->add_headers[h].value);
		} else if (extra_hdr_count < HW_SITE_MAX_HEADERS) {
			extra_hdr_count++;
		}
	}
	if (extra_hdr_count > 0) {
		rt->headers = calloc((size_t)extra_hdr_count, sizeof(*rt->headers));
		if (!rt->headers) return -1;
		for (int h = 0; h < loc->add_header_count && rt->header_count < extra_hdr_count; h++) {
			if (((unsigned char)loc->add_headers[h].name[0] | 0x20u) == 'c' &&
			    strcasecmp(loc->add_headers[h].name, "Cache-Control") == 0) {
				continue;
			}
			hw_site_header *dst = &rt->headers[rt->header_count++];
			copy_str(dst->name, sizeof(dst->name), loc->add_headers[h].name);
			copy_str(dst->value, sizeof(dst->value), loc->add_headers[h].value);
		}
	}
	rt->etag_sha256 = loc->etag_sha256;
	rt->client_max_body_size = loc->client_max_body_size;
	rt->has_client_max_body_size = loc->has_client_max_body_size;

	if (loc->is_wisp) {
		rt->action = HW_ACTION_WISP;
		if (loc->proxy_upstream[0]) {
			copy_str(rt->target, sizeof(rt->target), loc->proxy_upstream);
		} else if (loc->wisp.backend[0]) {
			copy_str(rt->target, sizeof(rt->target), loc->wisp.backend);
		}
	} else if (loc->proxy_pass[0]) {
		rt->action = HW_ACTION_PROXY;
		copy_str(rt->target, sizeof(rt->target), loc->proxy_upstream[0] ? loc->proxy_upstream : loc->proxy_pass);
		if (loc->proxy_path[0]) {
			copy_str(rt->proxy_path, sizeof(rt->proxy_path), loc->proxy_path);
		}
		rt->proxy_tls = (strncmp(loc->proxy_pass, "https://", 8) == 0);
		if (loc->proxy_ssl_name[0]) {
			copy_str(rt->proxy_sni, sizeof(rt->proxy_sni), loc->proxy_ssl_name);
		}
		rt->proxy_header_count = loc->proxy_header_count;
		if (rt->proxy_header_count > HW_UPSTREAM_MAX_HEADERS) rt->proxy_header_count = HW_UPSTREAM_MAX_HEADERS;
		for (int h = 0; h < rt->proxy_header_count; h++) {
			rt->proxy_headers[h] = loc->proxy_headers[h];
		}
	} else if (loc->has_return) {
		if (loc->return_code == 301 || loc->return_code == 302 || loc->return_code == 307 || loc->return_code == 308) {
			rt->action = HW_ACTION_REDIRECT;
		} else {
			rt->action = HW_ACTION_STATUS;
		}
		rt->status_code = loc->return_code;
		copy_str(rt->target, sizeof(rt->target), loc->return_body);
	} else {
		rt->action = HW_ACTION_STATIC;
		if (loc->alias[0]) {
			copy_str(rt->target, sizeof(rt->target), loc->alias);
		} else if (loc->root[0]) {
			copy_str(rt->target, sizeof(rt->target), loc->root);
		}
	}
	return 0;
}

static int compile_tables(nx_parse_ctx *ctx) {
	hw_nginx_config *cfg = ctx->cfg;

	// 0. Auto-synthesize single-backend pools for inline `proxy_pass http://host:port` targets
	// that do not name an explicit `upstream {}` block (O(1) hash table check instead of O(S*L*U)).
	{
		size_t hcap = 64;
		while (hcap < (size_t)(ctx->upstream_count * 2 + 16)) hcap <<= 1;
		int *ht = malloc(hcap * sizeof(*ht));
		if (ht) {
			for (size_t b = 0; b < hcap; b++) ht[b] = -1;
			for (int k = 0; ctx->upstreams && k < ctx->upstream_count; k++) {
				uint64_t h = hw_hash_bytes(ctx->upstreams[k].name, strlen(ctx->upstreams[k].name));
				size_t slot = (size_t)(h & (hcap - 1));
				while (ht[slot] >= 0) slot = (slot + 1) & (hcap - 1);
				ht[slot] = k;
			}
			for (int i = 0; i < cfg->server_count; i++) {
				const hw_nginx_server *srv = &cfg->servers[i];
				for (int j = 0; j < srv->location_count; j++) {
					const hw_nginx_location *loc = &srv->locations[j];
					if (!loc->proxy_pass[0] || !loc->proxy_upstream[0]) continue;
					size_t ulen = strlen(loc->proxy_upstream);
					uint64_t h = hw_hash_bytes(loc->proxy_upstream, ulen);
					size_t slot = (size_t)(h & (hcap - 1));
					int exists = 0;
					while (ht[slot] >= 0) {
						if (strcmp(ctx->upstreams[ht[slot]].name, loc->proxy_upstream) == 0) {
							exists = 1;
							break;
						}
						slot = (slot + 1) & (hcap - 1);
					}
					if (exists) continue;
					char host[256];
					uint16_t port = (strncmp(loc->proxy_pass, "https://", 8) == 0) ? 443 : 80;
					if (parse_host_port(loc->proxy_upstream, port, host, sizeof(host), &port) == 0 &&
					    ctx->upstream_count < HW_UPSTREAM_MAX_POOLS) {
						int idx = ctx->upstream_count;
						hw_upstream_pool *pool = add_upstream(ctx, loc->proxy_upstream);
						if (pool) {
							(void)hw_upstream_pool_add_backend(pool, host, port, 1, 1, 10, 0);
							if ((size_t)(ctx->upstream_count * 2) >= hcap) {
								size_t nhcap = hcap << 1;
								int *nht = malloc(nhcap * sizeof(*nht));
								if (nht) {
									for (size_t b = 0; b < nhcap; b++) nht[b] = -1;
									for (int k = 0; k < ctx->upstream_count; k++) {
										uint64_t kh =
										    hw_hash_bytes(ctx->upstreams[k].name, strlen(ctx->upstreams[k].name));
										size_t ns = (size_t)(kh & (nhcap - 1));
										while (nht[ns] >= 0) ns = (ns + 1) & (nhcap - 1);
										nht[ns] = k;
									}
									free(ht);
									ht = nht;
									hcap = nhcap;
								}
							} else {
								ht[slot] = idx;
							}
						}
					}
				}
			}
			free(ht);
		} else {
			for (int i = 0; i < cfg->server_count; i++) {
				const hw_nginx_server *srv = &cfg->servers[i];
				for (int j = 0; j < srv->location_count; j++) {
					const hw_nginx_location *loc = &srv->locations[j];
					if (!loc->proxy_pass[0] || !loc->proxy_upstream[0]) continue;
					int exists = 0;
					for (int k = 0; ctx->upstreams && k < ctx->upstream_count; k++) {
						if (strcmp(ctx->upstreams[k].name, loc->proxy_upstream) == 0) {
							exists = 1;
							break;
						}
					}
					if (exists) continue;
					char host[256];
					uint16_t port = (strncmp(loc->proxy_pass, "https://", 8) == 0) ? 443 : 80;
					if (parse_host_port(loc->proxy_upstream, port, host, sizeof(host), &port) == 0 &&
					    ctx->upstream_count < HW_UPSTREAM_MAX_POOLS) {
						hw_upstream_pool *pool = add_upstream(ctx, loc->proxy_upstream);
						if (pool) (void)hw_upstream_pool_add_backend(pool, host, port, 1, 1, 10, 0);
					}
				}
			}
		}
	}

	// 1. Compile upstreams into refcounted hw_upstream_table.
	cfg->upstreams = hw_upstream_table_new(ctx->upstream_count);
	if (!cfg->upstreams) {
		snprintf(ctx->err, ctx->err_cap, "out of memory compiling upstream table");
		return -1;
	}
	for (int i = 0; ctx->upstreams && i < ctx->upstream_count; i++) {
		cfg->upstreams->pools[i] = ctx->upstreams[i];
	}

	// 2. Compile servers into refcounted hw_site_table.
	hw_site_table *st = calloc(1, sizeof(*st));
	if (!st) {
		snprintf(ctx->err, ctx->err_cap, "out of memory compiling site table");
		return -1;
	}
	atomic_init(&st->refs, 1);

	// Initialize shared host Redis & Postgres pools once for all mounted `use <app>;` modules
	// (skipped in check_only mode so `--check-config` / `-t` has zero runtime side effects).
	int any_apps = 0;
	for (int i = 0; i < cfg->server_count; i++) {
		if (cfg->servers[i].use_count > 0) {
			any_apps = 1;
			break;
		}
	}
	if (any_apps && !ctx->check_only) {
		const char *rurl = cfg->redis_url[0] ? cfg->redis_url : (cfg->redis_ssl.url[0] ? cfg->redis_ssl.url : NULL);
		if (!rurl) rurl = getenv("HOLYWISP_REDIS_URL");
		if (!rurl || !rurl[0]) rurl = getenv("REDIS_URL");
		if (rurl && rurl[0]) st->shared_redis = hw_app_redis_adapter_new(rurl);

		const char *pdsn = cfg->pg_dsn[0] ? cfg->pg_dsn : getenv("HOLYWISP_PG_DSN");
		if (!pdsn || !pdsn[0]) pdsn = getenv("DATABASE_URL");
		if (pdsn && pdsn[0]) {
			const char *mc_env = getenv("HOLYWISP_PG_MAX_CONNS");
			size_t max_c = (mc_env && mc_env[0]) ? (size_t)strtoul(mc_env, NULL, 10) : 8;
			st->shared_pg = hw_app_pg_pool_new(pdsn, max_c);
		}
	}
	if (cfg->server_count > 0) {
		st->sites = calloc((size_t)cfg->server_count, sizeof(*st->sites));
		if (!st->sites) {
			hw_site_table_unref(st);
			snprintf(ctx->err, ctx->err_cap, "out of memory compiling sites");
			return -1;
		}
		st->count = cfg->server_count;
	}

	for (int i = 0; i < cfg->server_count; i++) {
		const hw_nginx_server *srv = &cfg->servers[i];
		hw_site *site = &st->sites[i];
		site->root_fd = -1;
		memcpy(site->error_404, "404.html", sizeof("404.html"));
		memcpy(site->x_content_type_options, "nosniff", sizeof("nosniff"));
		site->prebake_lightningcss = 1;
		site->prebake_minify = 1;
		site->prebake_compress = 1;

		if (srv->ssl_certificate[0]) record_watched_path(cfg, srv->ssl_certificate);
		if (srv->ssl_certificate_key[0]) record_watched_path(cfg, srv->ssl_certificate_key);

		// Site name + hosts
		for (int j = 0; j < srv->name_count; j++) {
			const hw_nginx_server_name *sn = &srv->names[j];
			if (!site->name[0] && sn->kind != HW_SNAME_CATCH_ALL && sn->kind != HW_SNAME_REGEX &&
			    sn->kind != HW_SNAME_REGEX_ICASE) {
				copy_str(site->name, sizeof(site->name), sn->raw);
			}
			if (sn->kind == HW_SNAME_CATCH_ALL) {
				site->catch_all = 1;
			} else if (sn->kind == HW_SNAME_EXACT || sn->kind == HW_SNAME_WILD_PREFIX) {
				if (hw_hostlist_add(&site->hosts, sn->raw) != 0) {
					snprintf(ctx->err, ctx->err_cap, "site '%s': server_name list overflow adding '%s'",
					         site->name[0] ? site->name : "(unnamed)", sn->raw);
					hw_site_table_unref(st);
					return -1;
				}
			}
		}
		if (srv->default_server) site->catch_all = 1;
		if (!site->name[0]) snprintf(site->name, sizeof(site->name), "server_%d", i);
		site->ip_deny_all = srv->ip_deny_all;
		if (srv->has_client_max_body_size) {
			site->client_max_body_size = srv->client_max_body_size;
			site->has_client_max_body_size = 1;
		} else if (cfg->has_client_max_body_size) {
			site->client_max_body_size = cfg->client_max_body_size;
			site->has_client_max_body_size = 1;
		}
		site->ip_allow_count = srv->ip_allow_count;
		if (srv->ip_allow_count > 0) {
			memcpy(site->ip_allows, srv->ip_allows, (size_t)srv->ip_allow_count * sizeof(site->ip_allows[0]));
		}
		site->holt_guard = srv->holt_guard;
		copy_str(site->holt_guard_mount, sizeof(site->holt_guard_mount),
		         srv->holt_guard_mount[0] ? srv->holt_guard_mount : "/_holt/api/t");
		copy_str(site->holt_guard_secret, sizeof(site->holt_guard_secret), srv->holt_guard_secret);
		site->holt_wisp_ticket = srv->holt_wisp_ticket;
		site->holt_wisp_check_ip = srv->holt_wisp_check_ip;
		site->holt_filter = srv->holt_filter;
		copy_str(site->holt_filter_vendor, sizeof(site->holt_filter_vendor),
		         srv->holt_filter_vendor[0] ? srv->holt_filter_vendor : "cloudflare");

		if (srv->root[0]) {
			copy_str(site->root, sizeof(site->root), srv->root);
			char resolved_root[PATH_MAX];
			if (hw_sys_realpath(site->root, resolved_root, sizeof(resolved_root)) &&
			    strlen(resolved_root) < sizeof(site->root)) {
				copy_str(site->root, sizeof(site->root), resolved_root);
			}
#if defined(O_DIRECTORY)
			int dflags = O_RDONLY | O_DIRECTORY;
#ifdef O_CLOEXEC
			dflags |= O_CLOEXEC;
#endif
			int rfd = open(site->root, dflags);
			if (rfd >= 0) {
				site->root_fd = rfd;
				site->has_root_fd = 1;
			}
#endif
		}

		// Mode from site_spec preset, SPA try_files heuristic, or automatic directory detection.
		site->mode = HW_SITE_STATIC;
		site->mode_cfg = HW_SITE_STATIC;
		if (srv->site_spec.configured) {
			if (strcmp(srv->site_spec.preset, "astro") == 0) {
				site->mode = HW_SITE_ASTRO;
				site->mode_cfg = HW_SITE_ASTRO;
			} else if (strcmp(srv->site_spec.preset, "nextjs") == 0 || strcmp(srv->site_spec.preset, "next") == 0) {
				site->mode = HW_SITE_NEXTJS;
				site->mode_cfg = HW_SITE_NEXTJS;
			} else if (strcmp(srv->site_spec.preset, "vite-spa") == 0) {
				site->mode = HW_SITE_SPA;
				site->mode_cfg = HW_SITE_SPA;
			} else if (strcmp(srv->site_spec.preset, "auto") == 0) {
				site->mode_cfg = HW_SITE_AUTO;
				if (site->root[0]) site->mode = hw_site_detect_mode(site->root);
			}
			site->prebake_lightningcss = srv->site_spec.prebake_lightningcss;
			site->prebake_minify = srv->site_spec.prebake_minify;
			site->prebake_estrogen = srv->site_spec.prebake_estrogen[0] ? 1 : 0;
		} else {
			int explicit_spa = 0;
			for (int j = 0; j < srv->location_count; j++) {
				const hw_nginx_location *loc = &srv->locations[j];
				for (int k = 0; k < loc->try_file_count; k++) {
					if (strcmp(loc->try_files[k], "/index.html") == 0) {
						site->mode = HW_SITE_SPA;
						site->mode_cfg = HW_SITE_SPA;
						explicit_spa = 1;
					}
				}
			}
			if (!explicit_spa && site->root[0]) {
				site->mode_cfg = HW_SITE_AUTO;
				site->mode = hw_site_detect_mode(site->root);
			}
		}
		// Wire wisp { transparent_http on; domains ...; } into site->transparent_domains with default ad networks.
		for (int wi = 0; wi < srv->wisp_count; wi++) {
			const hw_nginx_wisp *ws = &srv->wisps[wi];
			if (!ws->transparent_http && !ws->domains[0]) continue;
			if (ws->transparent_http) (void)hw_reviq_apply_default_domains(&site->transparent_domains);
			if (ws->domains[0]) {
				char dbuf[sizeof(ws->domains)];
				copy_str(dbuf, sizeof(dbuf), ws->domains);
				char *tok = dbuf;
				while (*tok) {
					while (*tok == ' ' || *tok == '\t' || *tok == ',') tok++;
					if (!*tok) break;
					char *end = tok;
					while (*end && *end != ' ' && *end != '\t' && *end != ',') end++;
					char saved = *end;
					*end = '\0';
					(void)hw_hostlist_add(&site->transparent_domains, tok);
					if (!saved) break;
					tok = end + 1;
				}
			}
		}

		if (!ctx->check_only && srv->stomp_edge_so[0]) {
			hw_stomp_edge_mgr *pb = hw_stomp_edge_global();
			if (!pb) {
				pb = hw_stomp_edge_new(st->shared_redis, 4);
				if (pb) hw_stomp_edge_set_global(pb);
			} else {
				hw_stomp_edge_set_redis(pb, st->shared_redis);
			}
			if (pb) {
				char pb_err[256] = "";
				if (hw_stomp_edge_load(pb, srv->stomp_edge_so, "{}", pb_err, sizeof(pb_err)) != 0) {
					HW_WARN("nginx", "stomp_edge load '%s' failed: %s", srv->stomp_edge_so, pb_err);
				}
			}
		}
		if (srv->js_runtime[0]) copy_str(site->js_runtime, sizeof(site->js_runtime), srv->js_runtime);
		if (srv->pg_role[0]) copy_str(site->pg_role, sizeof(site->pg_role), srv->pg_role);
		if (srv->pg_dsn[0]) copy_str(site->pg_dsn, sizeof(site->pg_dsn), srv->pg_dsn);
		if (srv->secrets_file[0]) copy_str(site->secrets_file, sizeof(site->secrets_file), srv->secrets_file);
		site->js_exec_timeout_ms = srv->js_exec_timeout_ms;
		for (int wi = 0; wi < srv->js_ws_route_count && wi < 8; wi++) {
			copy_str(site->js_ws_routes[wi], sizeof(site->js_ws_routes[0]), srv->js_ws_routes[wi]);
		}
		site->js_ws_route_count = srv->js_ws_route_count;
		if (!ctx->check_only && site->mode == HW_SITE_NEXTJS && site->root[0]) {
			char nj_err[256] = "";
			if (hw_site_init_nextjs(site, st, nj_err, sizeof(nj_err)) != 0) {
				HW_WARN("nginx", "nextjs init failed for %s: %s", site->root, nj_err);
			}
		}

		// Wire 1-line GitHub/Git repo sync (`site https://github.com/org/repo;`) + auto-bake + real-time watcher.
		if (!ctx->check_only && srv->site_spec.git_url[0]) {
			const nx_server_git_opts *gopts = server_git_opts_for(ctx, srv);
			const char *checkout_dir = (gopts && gopts->repo_dir[0]) ? gopts->repo_dir : site->root;

			if (gopts && gopts->auto_bake && gopts->bake_out_dir[0]) {
				(void)hw_bake_ensure_bootstrap(gopts->bake_out_dir, NULL, 0);
				if (site->mode_cfg == HW_SITE_AUTO && site->root[0]) {
					site->mode = hw_site_detect_mode(site->root);
				}
			}

			copy_str(site->git_sync_url, sizeof(site->git_sync_url), srv->site_spec.git_url);
			copy_str(site->git_sync_branch, sizeof(site->git_sync_branch),
			         srv->site_spec.git_branch[0] ? srv->site_spec.git_branch : "main");
			copy_str(site->git_sync_secret, sizeof(site->git_sync_secret), srv->site_spec.git_webhook_secret);
			site->git_sync_poll_s = srv->site_spec.git_interval_s ? srv->site_spec.git_interval_s : 30;

			hw_git_repo_config gcfg;
			hw_git_repo_config_defaults(&gcfg);
			copy_str(gcfg.url, sizeof(gcfg.url), site->git_sync_url);
			copy_str(gcfg.branch, sizeof(gcfg.branch), site->git_sync_branch);
			copy_str(gcfg.local_dir, sizeof(gcfg.local_dir), checkout_dir);
			copy_str(gcfg.webhook_secret, sizeof(gcfg.webhook_secret), site->git_sync_secret);
			gcfg.poll_interval_s = site->git_sync_poll_s;
			if (gopts) {
				gcfg.auto_bake = gopts->auto_bake;
				copy_str(gcfg.bake_out_dir, sizeof(gcfg.bake_out_dir), gopts->bake_out_dir);
				copy_str(gcfg.build_cmd, sizeof(gcfg.build_cmd), gopts->build_cmd);
				copy_str(gcfg.env_file, sizeof(gcfg.env_file), gopts->env_file);
			}
			site->git_sync = hw_git_sync_new(&gcfg);
			if (site->git_sync) {
				hw_git_sync_attach_hot_update(site->git_sync, site->nextjs, site->hmr, site->name, NULL, NULL);
			}
			// Also attach a local inotify watch on the checkout directory for instant local/CI rebuilds.
			if (!st->watcher) st->watcher = hw_worktree_watch_new();
			if (st->watcher && checkout_dir[0]) {
				hw_watch_target_cfg wc;
				if (hw_watch_parse_spec(checkout_dir, &wc) == 0) {
					copy_str(wc.name, sizeof(wc.name), site->name);
					(void)hw_worktree_watch_add(st->watcher, &wc, site->nextjs, site->hmr, NULL, NULL);
				}
			}
		}
		// Wire explicit `watch_worktree` directives into this table's shared watcher.
		if (!ctx->check_only && srv->watch_count > 0) {
			if (!st->watcher) st->watcher = hw_worktree_watch_new();
			if (st->watcher) {
				for (int wi = 0; wi < srv->watch_count; wi++) {
					hw_watch_target_cfg wc = srv->watches[wi];
					if (!wc.name[0]) copy_str(wc.name, sizeof(wc.name), site->name);
					(void)hw_worktree_watch_add(st->watcher, &wc, site->nextjs, site->hmr, NULL, NULL);
				}
			}
		}

		// COOP/COEP shorthand (1 = require-corp, 2 = credentialless)
		if (srv->coop_coep) {
			memcpy(site->coop, "same-origin", sizeof("same-origin"));
			snprintf(site->coep, sizeof(site->coep), "%s", srv->coop_coep == 2 ? "credentialless" : "require-corp");
		}
		// Simple CORS toggle (`cors on;` or `cors <origin>;`)
		if (srv->cors_enabled && srv->cors_origin[0]) {
			copy_str(site->cors_origin, sizeof(site->cors_origin), srv->cors_origin);
			copy_str(site->cors_methods, sizeof(site->cors_methods), "GET, POST, PUT, PATCH, DELETE, OPTIONS");
			copy_str(site->cors_headers, sizeof(site->cors_headers), "*");
		}

		// Apply http-level then server-level add_header rules.
		for (int j = 0; j < cfg->http_header_count; j++) apply_header_to_site(site, &cfg->http_headers[j]);
		for (int j = 0; j < srv->add_header_count; j++) apply_header_to_site(site, &srv->add_headers[j]);

		// Error 404 page
		for (int j = 0; j < srv->error_page_count; j++) {
			if (srv->error_pages[j].code == 404) {
				const char *u = srv->error_pages[j].uri;
				while (*u == '/') u++;
				if (*u && !strstr(u, "..")) copy_str(site->error_404, sizeof(site->error_404), u);
			}
		}

		// Compile locations into ordered hw_site_route entries: exact first, then krunk_raw_udp, then longest prefix.
		for (int j = 0; j < srv->location_count; j++) {
			if (srv->locations[j].match == HW_LOC_EXACT) {
				if (compile_location_to_route(site, &srv->locations[j]) != 0) {
					hw_site_table_unref(st);
					snprintf(ctx->err, ctx->err_cap, "out of memory compiling route headers");
					return -1;
				}
			}
		}
		if (srv->krunk_raw_udp.enabled && site->route_count < HW_SITE_MAX_ROUTES) {
			hw_site_route *rt = &site->routes[site->route_count++];
			memset(rt, 0, sizeof(*rt));
			rt->match = HW_ROUTE_PREFIX;
			rt->action = HW_ACTION_KRUNK_RAW_UDP;
			copy_str(rt->pattern, sizeof(rt->pattern), srv->krunk_raw_udp.path);
			copy_str(rt->target, sizeof(rt->target), srv->krunk_raw_udp.host);
			rt->raw_port_lo = srv->krunk_raw_udp.port_lo;
			rt->raw_port_hi = srv->krunk_raw_udp.port_hi;
		}
		// Prefix / ^~ locations sorted longest-pattern-first (stable insertion sort, cached lengths).
		int p_idx[256];
		size_t p_len[256];
		int p_count = 0;
		for (int j = 0; j < srv->location_count && j < (int)HW_ARRAY_LEN(p_idx); j++) {
			const hw_nginx_location *loc = &srv->locations[j];
			if (loc->match != HW_LOC_PREFIX && loc->match != HW_LOC_PREFIX_STOP) continue;
			size_t plen = strlen(loc->pattern);
			int pos = p_count++;
			while (pos > 0 && p_len[pos - 1] < plen) {
				p_idx[pos] = p_idx[pos - 1];
				p_len[pos] = p_len[pos - 1];
				pos--;
			}
			p_idx[pos] = j;
			p_len[pos] = plen;
		}
		for (int k = 0; k < p_count; k++) {
			if (compile_location_to_route(site, &srv->locations[p_idx[k]]) != 0) {
				hw_site_table_unref(st);
				snprintf(ctx->err, ctx->err_cap, "out of memory compiling route headers");
				return -1;
			}
		}
		if (srv->reviq && site->route_count < HW_SITE_MAX_ROUTES) {
			int has_ads = 0;
			for (int j = 0; j < site->route_count; j++) {
				if (site->routes[j].match == HW_ROUTE_EXACT && strcmp(site->routes[j].pattern, "/ads.txt") == 0) {
					has_ads = 1;
					break;
				}
			}
			if (!has_ads) {
				// Shift existing routes by 1 so exact /ads.txt wins over prefix routes, or place after existing exacts.
				int insert_at = 0;
				while (insert_at < site->route_count && site->routes[insert_at].match == HW_ROUTE_EXACT) insert_at++;
				for (int j = site->route_count; j > insert_at; j--) {
					site->routes[j] = site->routes[j - 1];
				}
				site->route_count++;
				hw_site_route *rt = &site->routes[insert_at];
				memset(rt, 0, sizeof(*rt));
				rt->match = HW_ROUTE_EXACT;
				rt->action = HW_ACTION_REDIRECT;
				rt->status_code = 302;
				copy_str(rt->pattern, sizeof(rt->pattern), "/ads.txt");
				copy_str(rt->target, sizeof(rt->target), "https://rev.iq/$host/ads.txt");
			}
		}

		// Mount in-process C11 app modules declared with `use <name> [arg];`.
		if (srv->use_count > 0) {
			site->apps = hw_app_registry_new();
			if (site->apps) {
				for (int j = 0; j < srv->use_count; j++) {
					const hw_nginx_use *u = &srv->uses[j];
					hw_app_host_ctx host;
					memset(&host, 0, sizeof(host));
					host.abi_version = HW_APP_ABI_VERSION;
					host.redis = st->shared_redis;
					host.pg = st->shared_pg;
					host.now_ms = app_host_now_ms;
					host.wall_sec = app_host_wall_sec;
					host.arg = u->arg[0] ? u->arg : NULL;
					host.warp_mark_socket = app_host_warp_mark_socket;
					host.warp_ud = NULL;
					char aerr[256] = "";
					const hw_app_module *mod = NULL;
					switch (u->name[0]) {
					case 'a':
						if (strcmp(u->name, "almond_proxy") == 0) mod = hw_app_almond_proxy_v1();
						break;
					case 'c':
						if (strcmp(u->name, "ci") == 0) {
							mod = hw_app_ci_v1();
						} else if (strcmp(u->name, "captcha_app") == 0 || strcmp(u->name, "captcha") == 0) {
							mod = hw_app_captcha_v1();
						}
						break;
					case 'e':
						if (strcmp(u->name, "estrogen_gate") == 0) {
							mod = hw_app_estrogen_gate_v1();
						} else if (strcmp(u->name, "estrogen_email") == 0) {
							mod = hw_app_estrogen_email_v1();
						}
						break;
					case 'h':
						if (strcmp(u->name, "holyunblocker") == 0) mod = hw_app_holyunblocker_v1();
						break;
					case 'n':
						if (strcmp(u->name, "npm_registry") == 0 || strcmp(u->name, "npm") == 0) {
							mod = hw_app_npm_registry_v1();
						}
						break;
					case 'p':
						if (strcmp(u->name, "powermouse") == 0) mod = hw_app_powermouse_v1();
						break;
					case 'r':
						if (strcmp(u->name, "rcc_rooms") == 0) {
							mod = hw_app_rcc_rooms_v1();
						} else if (strcmp(u->name, "roblox_accounts") == 0) {
							mod = hw_app_roblox_accounts_v1();
						} else if (strcmp(u->name, "roblox_admin") == 0) {
							mod = hw_app_roblox_admin_v1();
						} else if (strcmp(u->name, "roblox_archive") == 0) {
							mod = hw_app_roblox_archive_v1();
						} else if (strcmp(u->name, "roblox_catalog") == 0) {
							mod = hw_app_roblox_catalog_v1();
						} else if (strcmp(u->name, "roblox_market") == 0) {
							mod = hw_app_roblox_market_v1();
						} else if (strcmp(u->name, "roblox_tix") == 0) {
							mod = hw_app_roblox_tix_v1();
						} else if (strcmp(u->name, "roblox_toolbox") == 0) {
							mod = hw_app_roblox_toolbox_v1();
						} else if (strcmp(u->name, "roblox_web") == 0) {
							mod = hw_app_roblox_web_v1();
						} else if (strcmp(u->name, "roblox_portal") == 0) {
							mod = hw_app_roblox_portal_v1();
						} else if (strcmp(u->name, "roblox_krunk") == 0) {
							mod = hw_app_roblox_krunk_v1();
						} else if (strcmp(u->name, "roblox_hwpk") == 0 || strcmp(u->name, "roblox_hwpk_serve") == 0) {
							mod = hw_app_roblox_hwpk_serve_v1();
						} else if (strcmp(u->name, "roblox_health") == 0) {
							mod = hw_app_roblox_health_v1();
						} else if (strcmp(u->name, "roblox_api_compat") == 0) {
							mod = hw_app_roblox_api_compat_v1();
						} else if (strcmp(u->name, "roblox_omni_bundle") == 0) {
							mod = hw_app_roblox_omni_bundle_v1();
						} else if (strcmp(u->name, "roblox_creator") == 0) {
							mod = hw_app_roblox_creator_v1();
						} else if (strcmp(u->name, "roblox_blkstream") == 0) {
							mod = hw_app_roblox_blkstream_v1();
						}
						break;
					case 's':
						if (strcmp(u->name, "stomp") == 0) mod = hw_app_stomp_v1();
						break;
					case 'v':
						if (strcmp(u->name, "vault") == 0) mod = hw_app_vault_v1();
						break;
					case 'w':
						if (strcmp(u->name, "wispbaby") == 0) mod = hw_app_wispbaby_v1();
						break;
					default:
						break;
					}
					if (mod) {
						if (!ctx->check_only &&
						    hw_app_registry_register(site->apps, mod, &host, aerr, sizeof(aerr)) != 0) {
							HW_WARN("app", "use %s: %s", u->name, aerr[0] ? aerr : "register failed");
						}
					} else {
						const char *app_dir = getenv("HOLYWISP_APP_DIR");
						if (!app_dir || !app_dir[0]) app_dir = "/usr/lib/holywisp/apps";
						if (ctx->check_only) {
							if (hw_app_registry_check_so(app_dir, u->name, aerr, sizeof(aerr)) != 0) {
								HW_WARN("app", "use %s (dir %s): %s", u->name, app_dir,
								        aerr[0] ? aerr : "check failed");
							}
						} else if (hw_app_registry_load_so(site->apps, app_dir, u->name, &host, aerr, sizeof(aerr)) !=
						           0) {
							HW_WARN("app", "use %s (dir %s): %s", u->name, app_dir, aerr[0] ? aerr : "load failed");
						}
					}
				}
			}
		}
	}

	cfg->sites = st;
	return 0;
}

// ---- Public load / parse / free API -----------------------------------------------------------

hw_nginx_config *hw_nginx_config_parse_str_ex(const char *src, const char *virtual_path, const char *base_dir,
                                              int check_only, char *err, size_t err_cap) {
	if (!src) {
		snprintf(err, err_cap, "NULL config source");
		return NULL;
	}
	hw_nginx_config *cfg = calloc(1, sizeof(*cfg));
	if (!cfg) {
		snprintf(err, err_cap, "out of memory allocating nginx config");
		return NULL;
	}
	nx_parse_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.cfg = cfg;
	ctx.base_dir = base_dir;
	ctx.check_only = check_only ? 1 : 0;
	ctx.err = err;
	ctx.err_cap = err_cap;

	nx_lexer lx;
	lx_init(&lx, virtual_path ? virtual_path : "<string>", src, strlen(src));

	int rc = parse_http_or_main(&ctx, &lx, NX_SCOPE_MAIN, 0);
	if (rc == 0) rc = compile_tables(&ctx);
	free(ctx.server_git_opts);
	free(ctx.upstreams);
	if (rc != 0) {
		hw_nginx_config_free(cfg);
		return NULL;
	}
	return cfg;
}

hw_nginx_config *hw_nginx_config_parse_str(const char *src, const char *virtual_path, const char *base_dir, char *err,
                                           size_t err_cap) {
	return hw_nginx_config_parse_str_ex(src, virtual_path, base_dir, 0, err, err_cap);
}

hw_nginx_config *hw_nginx_config_load_file_ex(const char *path, int check_only, char *err, size_t err_cap) {
	if (!path || !*path) {
		snprintf(err, err_cap, "empty nginx config path");
		return NULL;
	}
	size_t len = 0;
	char *buf = read_entire_file(path, &len, err, err_cap);
	if (!buf) return NULL;

	char base_dir[PATH_MAX];
	base_dir[0] = '\0';
	const char *slash = strrchr(path, '/');
	if (slash) {
		size_t dlen = (size_t)(slash - path);
		if (dlen == 0) {
			snprintf(base_dir, sizeof(base_dir), "/");
		} else {
			if (dlen >= sizeof(base_dir)) dlen = sizeof(base_dir) - 1;
			memcpy(base_dir, path, dlen);
			base_dir[dlen] = '\0';
		}
	}

	hw_nginx_config *cfg =
	    hw_nginx_config_parse_str_ex(buf, path, base_dir[0] ? base_dir : NULL, check_only, err, err_cap);
	free(buf);
	if (cfg) record_watched_path(cfg, path);
	return cfg;
}

hw_nginx_config *hw_nginx_config_load_file(const char *path, char *err, size_t err_cap) {
	return hw_nginx_config_load_file_ex(path, 0, err, err_cap);
}

void hw_nginx_config_free(hw_nginx_config *cfg) {
	if (!cfg) return;
	for (int i = 0; i < cfg->server_count; i++) {
		free(cfg->servers[i].names);
		free(cfg->servers[i].locations);
	}
	free(cfg->servers);
	for (int i = 0; i < cfg->watched_path_count; i++) free(cfg->watched_paths[i]);
	free(cfg->watched_paths);
	hw_site_table_unref(cfg->sites);
	hw_upstream_table_unref(cfg->upstreams);
	free(cfg);
}

// ---- Runtime matching: server_name, location priority, map evaluation -------------------------

static int server_matches_port(const hw_nginx_server *srv, uint16_t port) {
	if (port == 0 || srv->listen_count == 0) return 1;
	for (int i = 0; i < srv->listen_count; i++) {
		if (srv->listens[i].port == port) return 1;
	}
	return 0;
}

const hw_nginx_server *hw_nginx_match_server(const hw_nginx_config *cfg, const char *host_hdr, uint16_t port) {
	if (!cfg || cfg->server_count == 0) return NULL;

	char host[256];
	size_t hlen = 0;
	if (host_hdr && *host_hdr) {
		if (host_hdr[0] == '[') {
			const char *rb = strchr(host_hdr, ']');
			hlen = rb ? (size_t)(rb - host_hdr + 1) : strlen(host_hdr);
		} else {
			const char *colon = strchr(host_hdr, ':');
			hlen = colon ? (size_t)(colon - host_hdr) : strlen(host_hdr);
		}
		if (hlen >= sizeof(host)) hlen = sizeof(host) - 1;
		for (size_t i = 0; i < hlen; i++) host[i] = (char)g_lower_lut[(unsigned char)host_hdr[i]];
	}
	host[hlen] = '\0';
	while (hlen > 0 && host[hlen - 1] == '.') host[--hlen] = '\0';

	// Single pass over servers: return immediately on exact match, while recording best
	// leading/trailing wildcards, first regex server index, default_server, catch-all, and first_on_port.
	const hw_nginx_server *best_wpre = NULL;
	size_t best_wpre_len = 0;
	const hw_nginx_server *best_wsuf = NULL;
	size_t best_wsuf_len = 0;
	const hw_nginx_server *first_default = NULL;
	const hw_nginx_server *catch_all = NULL;
	const hw_nginx_server *first_on_port = NULL;
	int first_regex_srv = -1;

	for (int i = 0; i < cfg->server_count; i++) {
		const hw_nginx_server *s = &cfg->servers[i];
		if (!server_matches_port(s, port)) continue;
		if (!first_on_port) first_on_port = s;
		if (!first_default && s->default_server) first_default = s;

		for (int j = 0; j < s->name_count; j++) {
			const hw_nginx_server_name *sn = &s->names[j];
			switch (sn->kind) {
			case HW_SNAME_EXACT:
				if (hlen > 0 && sn->pattern[0] == host[0] && strcmp(host, sn->pattern) == 0) return s;
				break;
			case HW_SNAME_WILD_PREFIX:
				if (hlen > 0) {
					const char *suf = sn->pattern; // ".example.com"
					size_t slen = strlen(suf);
					if (slen > best_wpre_len) {
						if ((hlen > slen && host[hlen - 1] == suf[slen - 1] &&
						     memcmp(host + hlen - slen, suf, slen) == 0) ||
						    (sn->raw[0] == '.' && hlen == slen - 1 && memcmp(host, suf + 1, hlen) == 0)) {
							best_wpre_len = slen;
							best_wpre = s;
						}
					}
				}
				break;
			case HW_SNAME_WILD_SUFFIX:
				if (hlen > 0) {
					const char *pre = sn->pattern; // "example."
					size_t plen = strlen(pre);
					if (plen > best_wsuf_len && hlen > plen && pre[0] == host[0] &&
					    memcmp(host, pre, plen) == 0) {
						best_wsuf_len = plen;
						best_wsuf = s;
					}
				}
				break;
			case HW_SNAME_REGEX:
			case HW_SNAME_REGEX_ICASE:
				if (first_regex_srv < 0) first_regex_srv = i;
				break;
			case HW_SNAME_CATCH_ALL:
				if (!catch_all) catch_all = s;
				break;
			}
		}
	}

	if (best_wpre) return best_wpre;
	if (best_wsuf) return best_wsuf;

	if (hlen > 0 && first_regex_srv >= 0) {
		for (int i = first_regex_srv; i < cfg->server_count; i++) {
			const hw_nginx_server *s = &cfg->servers[i];
			if (!server_matches_port(s, port)) continue;
			for (int j = 0; j < s->name_count; j++) {
				if (s->names[j].kind == HW_SNAME_REGEX || s->names[j].kind == HW_SNAME_REGEX_ICASE) {
					int ci = (s->names[j].kind == HW_SNAME_REGEX_ICASE);
					if (hw_nginx_regex_match(s->names[j].pattern, host, ci)) return s;
				}
			}
		}
	}

	if (first_default) return first_default;
	return catch_all ? catch_all : first_on_port;
}

const hw_nginx_location *hw_nginx_match_location(const hw_nginx_server *srv, const char *req_target) {
	if (!srv || !req_target || srv->location_count == 0) return NULL;
	char path_buf[512];
	const char *q = strchr(req_target, '?');
	size_t plen = q ? (size_t)(q - req_target) : strlen(req_target);
	const char *path;
	if (!q && plen < sizeof(path_buf)) {
		path = req_target;
	} else {
		if (plen >= sizeof(path_buf)) plen = sizeof(path_buf) - 1;
		memcpy(path_buf, req_target, plen);
		path_buf[plen] = '\0';
		path = path_buf;
	}

	// Single pass for exact (=) and longest prefix (plain and ^~), while tracking first regex.
	const hw_nginx_location *best_prefix = NULL;
	size_t best_plen = 0;
	int first_regex = -1;
	for (int i = 0; i < srv->location_count; i++) {
		const hw_nginx_location *loc = &srv->locations[i];
		switch (loc->match) {
		case HW_LOC_EXACT:
			if (loc->pattern[0] == path[0] && strcmp(path, loc->pattern) == 0) return loc;
			break;
		case HW_LOC_PREFIX:
		case HW_LOC_PREFIX_STOP: {
			if (loc->pattern[0] != path[0] && loc->pattern[0] != '\0') break;
			size_t n = strlen(loc->pattern);
			if (n > best_plen && n <= plen && memcmp(path, loc->pattern, n) == 0) {
				best_plen = n;
				best_prefix = loc;
			}
			break;
		}
		case HW_LOC_REGEX:
		case HW_LOC_REGEX_ICASE:
			if (first_regex < 0) first_regex = i;
			break;
		}
	}

	// If longest prefix is ^~, stop and skip regex evaluation.
	if (best_prefix && best_prefix->match == HW_LOC_PREFIX_STOP) return best_prefix;

	// Regex locations (~ and ~*) in config order; first match wins.
	if (first_regex >= 0) {
		for (int i = first_regex; i < srv->location_count; i++) {
			const hw_nginx_location *loc = &srv->locations[i];
			if (loc->match == HW_LOC_REGEX || loc->match == HW_LOC_REGEX_ICASE) {
				int ci = (loc->match == HW_LOC_REGEX_ICASE);
				if (hw_nginx_regex_match(loc->pattern, path, ci)) return loc;
			}
		}
	}

	// Fallback to longest prefix match.
	return best_prefix;
}

const char *hw_nginx_map_eval(const hw_nginx_map *m, const char *input) {
	if (!m) return "";
	const char *in = input ? input : "";
	for (int i = 0; i < m->entry_count; i++) {
		const hw_nginx_map_entry *e = &m->entries[i];
		if (e->is_regex) {
			if (hw_nginx_regex_match(e->key, in, e->caseless)) return e->value;
		} else {
			if (strcasecmp(e->key, in) == 0) return e->value;
		}
	}
	return m->default_val;
}

// ---- Effective merged config dump (`holywisp -T`) ---------------------------------------------

static const char *lb_mode_str(enum hw_upstream_lb m) {
	switch (m) {
	case HW_LB_LEAST_CONN:
		return "least_conn";
	case HW_LB_IP_HASH:
		return "ip_hash";
	default:
		return "round_robin";
	}
}

static const char *loc_mod_str(enum hw_nginx_loc_match m) {
	switch (m) {
	case HW_LOC_EXACT:
		return "= ";
	case HW_LOC_PREFIX_STOP:
		return "^~ ";
	case HW_LOC_REGEX:
		return "~ ";
	case HW_LOC_REGEX_ICASE:
		return "~* ";
	default:
		return "";
	}
}

void hw_nginx_dump(const hw_nginx_config *cfg, FILE *out) {
	if (!cfg || !out) return;
	fprintf(out, "# holyWisp effective nginx configuration\n");

	if (cfg->redis_ssl.enabled) {
		fprintf(out, "redis_ssl {\n");
		if (cfg->redis_ssl.url[0]) fprintf(out, "    url \"%s\";\n", cfg->redis_ssl.url);
		if (cfg->redis_ssl.key_prefix[0]) fprintf(out, "    key_prefix \"%s\";\n", cfg->redis_ssl.key_prefix);
		if (cfg->redis_ssl.pubsub[0]) fprintf(out, "    pubsub \"%s\";\n", cfg->redis_ssl.pubsub);
		fprintf(out, "    acme %s;\n", cfg->redis_ssl.acme ? "on" : "off");
		if (cfg->redis_ssl.acme_directory[0]) {
			fprintf(out, "    acme_directory \"%s\";\n", cfg->redis_ssl.acme_directory);
		}
		if (cfg->redis_ssl.acme_email[0]) fprintf(out, "    acme_email \"%s\";\n", cfg->redis_ssl.acme_email);
		fprintf(out, "}\n\n");
	}

	fprintf(out, "http {\n");
	if (cfg->has_client_max_body_size) {
		fprintf(out, "    client_max_body_size %llu;\n", (unsigned long long)cfg->client_max_body_size);
	}
	for (int i = 0; i < cfg->limit_zone_count; i++) {
		const hw_nginx_limit_zone *z = &cfg->limit_zones[i];
		fprintf(out, "    limit_req_zone %s zone=%s:%llu rate=%s;\n", z->key, z->name,
		        (unsigned long long)z->size_bytes, z->rate_raw);
	}
	for (int i = 0; i < cfg->map_count; i++) {
		const hw_nginx_map *m = &cfg->maps[i];
		fprintf(out, "    map %s %s {\n", m->src_var, m->dst_var);
		if (m->default_val[0]) fprintf(out, "        default %s;\n", m->default_val);
		for (int j = 0; j < m->entry_count; j++) {
			const hw_nginx_map_entry *e = &m->entries[j];
			fprintf(out, "        %s%s %s;\n", e->is_regex ? (e->caseless ? "~*" : "~") : "", e->key, e->value);
		}
		fprintf(out, "    }\n");
	}

	if (cfg->upstreams) {
		for (int i = 0; i < cfg->upstreams->count; i++) {
			const hw_upstream_pool *p = &cfg->upstreams->pools[i];
			fprintf(out, "    upstream %s {\n", p->name);
			if (p->lb_mode != HW_LB_RR) fprintf(out, "        %s;\n", lb_mode_str(p->lb_mode));
			if (p->keepalive_max > 0) fprintf(out, "        keepalive %d;\n", p->keepalive_max);
			for (int j = 0; j < p->backend_count; j++) {
				const hw_upstream_backend *b = &p->backends[j];
				fprintf(out, "        server %s:%u weight=%d max_fails=%d fail_timeout=%ds%s;\n", b->host,
				        (unsigned)b->port, b->weight, b->max_fails, b->fail_timeout_s, b->backup ? " backup" : "");
			}
			fprintf(out, "    }\n");
		}
	}

	for (int i = 0; i < cfg->server_count; i++) {
		const hw_nginx_server *s = &cfg->servers[i];
		fprintf(out, "    server {\n");
		for (int j = 0; j < s->listen_count; j++) {
			const hw_nginx_listen *l = &s->listens[j];
			fprintf(out, "        listen %s:%u%s%s%s%s%s;\n", l->addr, (unsigned)l->port, l->ssl ? " ssl" : "",
			        l->http2 ? " http2" : "", l->quic ? " quic" : "", l->reuseport ? " reuseport" : "",
			        l->default_server ? " default_server" : "");
		}
		if (s->name_count > 0) {
			fprintf(out, "        server_name");
			for (int j = 0; j < s->name_count; j++) fprintf(out, " %s", s->names[j].raw);
			fprintf(out, ";\n");
		}
		if (s->root[0]) fprintf(out, "        root %s;\n", s->root);
		if (s->coop_coep) {
			fprintf(out, "        coop_coep %s;\n", s->coop_coep == 2 ? "credentialless" : "on");
		}
		if (s->safari_compat) fprintf(out, "        safari_compat on;\n");
		if (s->reviq) fprintf(out, "        reviq on;\n");
		if (s->site_spec.configured) {
			fprintf(out, "        site %s { preset %s; safari_compat %s; }\n", s->site_spec.root, s->site_spec.preset,
			        s->site_spec.safari_compat ? "on" : "off");
		}
		for (int j = 0; j < s->add_header_count; j++) {
			fprintf(out, "        add_header %s \"%s\"%s;\n", s->add_headers[j].name, s->add_headers[j].value,
			        s->add_headers[j].always ? " always" : "");
		}
		for (int j = 0; j < s->location_count; j++) {
			const hw_nginx_location *loc = &s->locations[j];
			fprintf(out, "        location %s%s {\n", loc_mod_str(loc->match), loc->pattern);
			if (loc->is_wisp) {
				fprintf(out, "            # native wisp mount (protocols=%s)\n",
				        loc->wisp.protocols[0] ? loc->wisp.protocols : "default");
			}
			if (loc->proxy_pass[0]) fprintf(out, "            proxy_pass %s;\n", loc->proxy_pass);
			if (loc->alias[0]) fprintf(out, "            alias %s;\n", loc->alias);
			if (loc->root[0]) fprintf(out, "            root %s;\n", loc->root);
			for (int k = 0; k < loc->add_header_count; k++) {
				fprintf(out, "            add_header %s \"%s\"%s;\n", loc->add_headers[k].name,
				        loc->add_headers[k].value, loc->add_headers[k].always ? " always" : "");
			}
			if (loc->has_return) fprintf(out, "            return %d %s;\n", loc->return_code, loc->return_body);
			if (loc->has_limit_req) {
				fprintf(out, "            limit_req zone=%s burst=%d%s;\n", loc->limit_req.zone, loc->limit_req.burst,
				        loc->limit_req.nodelay ? " nodelay" : "");
			}
			fprintf(out, "        }\n");
		}
		fprintf(out, "    }\n");
	}
	fprintf(out, "}\n");

	if (cfg->lua_hook_count > 0) {
		fprintf(out, "# Lua hooks replaced natively (%d):\n", cfg->lua_hook_count);
		for (int i = 0; i < cfg->lua_hook_count; i++) {
			const hw_lua_hook_record *r = &cfg->lua_hooks[i];
			fprintf(out, "#   line %d [%s]: %s -> flags=0x%x\n", r->line, r->context, r->directive, r->flags);
		}
	}
}
