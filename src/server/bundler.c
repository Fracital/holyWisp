/*
 * server/bundler.c - Native C11 frontend build, watch/HMR, and preview engine.
 */
#include "bundler.h"

#include "holywisp/log.h"
#include "holywisp/server.h"
#include "holywisp/sha256.h"

#include "dev_hmr.h"
#include "site.h"
#include "tsx.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

#ifdef __linux__
#include <sys/inotify.h>
#endif

#define BUNDLE_MAX_FILES 2048

typedef struct bundle_map_entry {
	char orig[256];
	char hashed[288];
	char sha256_hex[65];
	size_t size;
	int is_hashed;
} bundle_map_entry;

void hw_bundle_opts_defaults(hw_bundle_opts *opts) {
	if (!opts) return;
	memset(opts, 0, sizeof(*opts));
	opts->src_dir = ".";
	opts->out_dir = "dist";
	opts->minify = 1;
	opts->hash_assets = 1;
	opts->precompress = 1;
	opts->port = 0;
}

static const uint8_t BND_LOWER[256] = {
    0,   1,   2,   3,   4,   5,   6,   7,   8,   9,   10,  11,  12,  13,  14,  15,  16,  17,  18,  19,  20,  21,
    22,  23,  24,  25,  26,  27,  28,  29,  30,  31,  32,  33,  34,  35,  36,  37,  38,  39,  40,  41,  42,  43,
    44,  45,  46,  47,  48,  49,  50,  51,  52,  53,  54,  55,  56,  57,  58,  59,  60,  61,  62,  63,  64,  'a',
    'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o', 'p', 'q', 'r', 's', 't', 'u', 'v', 'w',
    'x', 'y', 'z', 91,  92,  93,  94,  95,  96,  97,  98,  99,  100, 101, 102, 103, 104, 105, 106, 107, 108, 109,
    110, 111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 126, 127, 128, 129, 130, 131,
    132, 133, 134, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148, 149, 150, 151, 152, 153,
    154, 155, 156, 157, 158, 159, 160, 161, 162, 163, 164, 165, 166, 167, 168, 169, 170, 171, 172, 173, 174, 175,
    176, 177, 178, 179, 180, 181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192, 193, 194, 195, 196, 197,
    198, 199, 200, 201, 202, 203, 204, 205, 206, 207, 208, 209, 210, 211, 212, 213, 214, 215, 216, 217, 218, 219,
    220, 221, 222, 223, 224, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234, 235, 236, 237, 238, 239, 240, 241,
    242, 243, 244, 245, 246, 247, 248, 249, 250, 251, 252, 253, 254, 255};

// CSS byte class bitmask: 1=ws, 2=punct({}:;,>), 4=quote/slash
static const uint8_t BND_CSS_CLS[256] = {
    [' '] = 1, ['\t'] = 1, ['\n'] = 1, ['\r'] = 1, ['\f'] = 1, ['\v'] = 1, ['{'] = 2, ['}'] = 2,
    [':'] = 2, [';'] = 2,  [','] = 2,  ['>'] = 2,  ['"'] = 4,  ['\''] = 4, ['/'] = 4,
};

// JS ident byte mask: [a-zA-Z0-9_$]
static const uint8_t BND_JS_IDENT[256] = {
    ['$'] = 1, ['_'] = 1, ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1,
    ['8'] = 1, ['9'] = 1, ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1,
    ['I'] = 1, ['J'] = 1, ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1,
    ['S'] = 1, ['T'] = 1, ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1, ['a'] = 1, ['b'] = 1,
    ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1, ['l'] = 1,
    ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1,
    ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
};

static const uint8_t BND_JS_STOP[256] = {
    ['"'] = 1, ['\''] = 1, ['`'] = 1, ['/'] = 1, ['\r'] = 1, ['\n'] = 1,
};

static const uint8_t BND_HTML_WS[256] = {
    [' '] = 1, ['\t'] = 1, ['\r'] = 1, ['\n'] = 1, ['\f'] = 1,
};

static const uint8_t BND_HTML_TEXT_STOP[256] = {
    ['<'] = 1, [' '] = 1, ['\t'] = 1, ['\r'] = 1, ['\n'] = 1, ['\f'] = 1,
};

static const uint8_t BND_JS_REWRITE_STOP[256] = {
    ['\''] = 1, ['"'] = 1, ['i'] = 1,
};

static inline uint32_t bnd_fnv1a(const char *s, size_t len) {
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < len; i++) {
		h ^= (uint8_t)s[i];
		h *= 16777619u;
	}
	return h;
}

int hw_minify_css(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len) {
	if (!in || !out || !out_len) return -1;
	size_t o = 0;
	int prev_space = 0;
	size_t i = 0;
	while (i < in_len) {
		uint8_t c = in[i];
		uint8_t cls = BND_CSS_CLS[c];
		if (cls == 0) {
			if (prev_space && o > 0 && !(BND_CSS_CLS[out[o - 1]] & 2)) {
				if (o >= out_cap) return -1;
				out[o++] = ' ';
			}
			prev_space = 0;
			size_t s = i;
			i++;
			while (i < in_len && BND_CSS_CLS[in[i]] == 0) i++;
			size_t rlen = i - s;
			if (o + rlen > out_cap) return -1;
			memcpy(out + o, in + s, rlen);
			o += rlen;
			continue;
		}
		if (cls == 1) {
			prev_space = 1;
			i++;
			while (i < in_len && BND_CSS_CLS[in[i]] == 1) i++;
			continue;
		}
		if (cls == 2) {
			prev_space = 0;
			if (o >= out_cap) return -1;
			out[o++] = c;
			i++;
			continue;
		}
		if (c == '"' || c == '\'') {
			uint8_t q = c;
			if (prev_space && o > 0 && !(BND_CSS_CLS[out[o - 1]] & 2)) {
				if (o >= out_cap) return -1;
				out[o++] = ' ';
			}
			prev_space = 0;
			size_t s = i++;
			while (i < in_len) {
				uint8_t sc = in[i++];
				if (sc == '\\' && i < in_len) {
					i++;
				} else if (sc == q) {
					break;
				}
			}
			size_t slen = i - s;
			if (o + slen > out_cap) return -1;
			memcpy(out + o, in + s, slen);
			o += slen;
			continue;
		}
		if (i + 1 < in_len && in[i + 1] == '*') {
			i += 2;
			while (i + 1 < in_len) {
				const uint8_t *star = memchr(in + i, '*', in_len - 1 - i);
				if (!star) {
					i = in_len;
					break;
				}
				i = (size_t)(star - in);
				if (in[i + 1] == '/') {
					i += 2;
					break;
				}
				i++;
			}
			continue;
		}
		// Plain '/' (not starting a block comment)
		if (prev_space && o > 0 && !(BND_CSS_CLS[out[o - 1]] & 2)) {
			if (o >= out_cap) return -1;
			out[o++] = ' ';
		}
		prev_space = 0;
		if (o >= out_cap) return -1;
		out[o++] = c;
		i++;
	}
	*out_len = o;
	return 0;
}

static inline int js_is_ident_char(uint8_t c) {
	return BND_JS_IDENT[c];
}

static int js_prev_allows_regex(const uint8_t *out, size_t o) {
	size_t k = o;
	while (k > 0 && (out[k - 1] == ' ' || out[k - 1] == '\t' || out[k - 1] == '\n' || out[k - 1] == '\r')) k--;
	if (k == 0) return 1;
	uint8_t last = out[k - 1];
	if (last == '(' || last == '[' || last == '{' || last == '}' || last == ',' || last == ';' || last == ':' ||
	    last == '=' || last == '!' || last == '?' || last == '&' || last == '|' || last == '^' || last == '~' ||
	    last == '*' || last == '%' || last == '<' || last == '>') {
		return 1;
	}
	if (last == '+' || last == '-') {
		// ++ / -- are postfix or prefix; treat doubled operator as non-regex to avoid misparsing x++ / 2.
		if (k >= 2 && out[k - 2] == last) return 0;
		return 1;
	}
	if (BND_JS_IDENT[last]) {
		size_t start = k - 1;
		while (start > 0 && BND_JS_IDENT[out[start - 1]]) start--;
		size_t len = k - start;
		const char *tok = (const char *)(out + start);
		switch (len) {
		case 2:
			return memcmp(tok, "in", 2) == 0 || memcmp(tok, "of", 2) == 0 || memcmp(tok, "do", 2) == 0;
		case 3:
			return memcmp(tok, "new", 3) == 0;
		case 4:
			return memcmp(tok, "case", 4) == 0 || memcmp(tok, "void", 4) == 0 || memcmp(tok, "else", 4) == 0;
		case 5:
			return memcmp(tok, "throw", 5) == 0 || memcmp(tok, "yield", 5) == 0 || memcmp(tok, "await", 5) == 0;
		case 6:
			return memcmp(tok, "return", 6) == 0 || memcmp(tok, "typeof", 6) == 0 || memcmp(tok, "delete", 6) == 0;
		default:
			return 0;
		}
	}
	return 0;
}

int hw_minify_js(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len) {
	if (!in || !out || !out_len) return -1;
	size_t o = 0;
	int line_start = 1;
	size_t i = 0;
	while (i < in_len) {
		if (line_start) {
			while (i < in_len && (in[i] == ' ' || in[i] == '\t' || in[i] == '\r' || in[i] == '\n')) i++;
			if (i >= in_len) break;
		}
		uint8_t c = in[i];
		if (!BND_JS_STOP[c]) {
			size_t s = i++;
			while (i < in_len && !BND_JS_STOP[in[i]]) i++;
			size_t rlen = i - s;
			if (o + rlen > out_cap) return -1;
			memcpy(out + o, in + s, rlen);
			o += rlen;
			line_start = 0;
			continue;
		}
		if (c == '"' || c == '\'' || c == '`') {
			uint8_t q = c;
			size_t s = i++;
			while (i < in_len) {
				uint8_t sc = in[i++];
				if (sc == '\\' && i < in_len) {
					i++;
				} else if (sc == q) {
					break;
				}
			}
			size_t slen = i - s;
			if (o + slen > out_cap) return -1;
			memcpy(out + o, in + s, slen);
			o += slen;
			line_start = 0;
			continue;
		}
		if (c == '/') {
			// Block comment /* ... */
			if (i + 1 < in_len && in[i + 1] == '*') {
				i += 2;
				while (i + 1 < in_len) {
					const uint8_t *star = memchr(in + i, '*', in_len - 1 - i);
					if (!star) {
						i = in_len;
						break;
					}
					i = (size_t)(star - in);
					if (in[i + 1] == '/') {
						i += 2;
						break;
					}
					i++;
				}
				if (o > 0 && out[o - 1] != ' ' && out[o - 1] != '\t' && out[o - 1] != '\n' && out[o - 1] != '\r' &&
				    o < out_cap) {
					out[o++] = ' ';
				}
				continue;
			}
			// Line comment // ... (avoid stripping inside URLs like https://)
			if (i + 1 < in_len && in[i + 1] == '/' && (o == 0 || out[o - 1] != ':')) {
				i += 2;
				const uint8_t *nl = memchr(in + i, '\n', in_len - i);
				if (nl) {
					i = (size_t)(nl - in) + 1;
					if (!line_start) {
						if (o >= out_cap) return -1;
						out[o++] = '\n';
						line_start = 1;
					}
				} else {
					i = in_len;
				}
				continue;
			}
			// Regex literal /pattern/flags (preserve verbatim, including escaped \/ and [...] classes).
			if (js_prev_allows_regex(out, o)) {
				size_t j = i + 1;
				int in_class = 0;
				int closed = 0;
				while (j < in_len && in[j] != '\n' && in[j] != '\r') {
					if (in[j] == '\\' && j + 1 < in_len) {
						j += 2;
						continue;
					}
					if (in[j] == '[') {
						in_class = 1;
					} else if (in[j] == ']') {
						in_class = 0;
					} else if (in[j] == '/' && !in_class) {
						closed = 1;
						j++;
						break;
					}
					j++;
				}
				if (closed) {
					while (j < in_len && ((in[j] >= 'a' && in[j] <= 'z') || (in[j] >= 'A' && in[j] <= 'Z'))) j++;
					size_t rlen = j - i;
					if (o + rlen > out_cap) return -1;
					memcpy(out + o, in + i, rlen);
					o += rlen;
					i = j;
					line_start = 0;
					continue;
				}
			}
			if (o >= out_cap) return -1;
			out[o++] = '/';
			i++;
			line_start = 0;
			continue;
		}
		if (c == '\r') {
			i++;
			continue;
		}
		// c == '\n'
		i++;
		if (!line_start) {
			while (o > 0 && (out[o - 1] == ' ' || out[o - 1] == '\t')) o--;
			if (o >= out_cap) return -1;
			out[o++] = '\n';
			line_start = 1;
		}
	}
	*out_len = o;
	return 0;
}

static inline int html_is_ws(uint8_t c) {
	return BND_HTML_WS[c];
}

static inline uint8_t ascii_lower(uint8_t c) {
	return BND_LOWER[c];
}

static inline int html_tag_eq_n(const uint8_t *p, size_t len, const char *name, size_t nlen) {
	if (len != nlen) return 0;
	for (size_t i = 0; i < len; i++) {
		if (BND_LOWER[p[i]] != (uint8_t)name[i]) return 0;
	}
	return 1;
}

static int html_find_close_tag(const uint8_t *in, size_t in_len, size_t start, const char *tag_name, size_t tlen,
                               size_t *close_start, size_t *close_end) {
	size_t i = start;
	while (i + 2 + tlen < in_len) {
		const uint8_t *lt = memchr(in + i, '<', in_len - 2 - tlen - i);
		if (!lt) return 0;
		i = (size_t)(lt - in);
		if (in[i + 1] == '/' && html_tag_eq_n(in + i + 2, tlen, tag_name, tlen)) {
			size_t j = i + 2 + tlen;
			while (j < in_len && BND_HTML_WS[in[j]]) j++;
			if (j < in_len && in[j] == '>') {
				*close_start = i;
				*close_end = j + 1;
				return 1;
			}
		}
		i++;
	}
	return 0;
}

static int html_script_is_js(const uint8_t *tag, size_t tag_len) {
	// Search for a type= attribute (case-insensitive); absent means classic JS.
	for (size_t i = 0; i + 5 < tag_len; i++) {
		if ((i == 0 || BND_HTML_WS[tag[i - 1]]) && BND_LOWER[tag[i]] == 't' && BND_LOWER[tag[i + 1]] == 'y' &&
		    BND_LOWER[tag[i + 2]] == 'p' && BND_LOWER[tag[i + 3]] == 'e') {
			size_t j = i + 4;
			while (j < tag_len && BND_HTML_WS[tag[j]]) j++;
			if (j >= tag_len || tag[j] != '=') continue;
			j++;
			while (j < tag_len && BND_HTML_WS[tag[j]]) j++;
			uint8_t quote = 0;
			if (j < tag_len && (tag[j] == '"' || tag[j] == '\'')) quote = tag[j++];
			size_t vstart = j;
			while (j < tag_len && (quote ? tag[j] != quote : (!BND_HTML_WS[tag[j]] && tag[j] != '>'))) j++;
			size_t vlen = j - vstart;
			if (vlen == 0) return 1;
			if (html_tag_eq_n(tag + vstart, vlen, "module", 6) ||
			    html_tag_eq_n(tag + vstart, vlen, "text/javascript", 15) ||
			    html_tag_eq_n(tag + vstart, vlen, "application/javascript", 22) ||
			    html_tag_eq_n(tag + vstart, vlen, "text/ecmascript", 15) ||
			    html_tag_eq_n(tag + vstart, vlen, "application/ecmascript", 22)) {
				return 1;
			}
			return 0;
		}
	}
	return 1;
}

int hw_minify_html(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len) {
	if (!in || !out || !out_len) return -1;
	size_t o = 0;
	size_t i = 0;
	while (i < in_len) {
		uint8_t ch = in[i];
		if (!BND_HTML_TEXT_STOP[ch]) {
			size_t s = i++;
			while (i < in_len && !BND_HTML_TEXT_STOP[in[i]]) i++;
			size_t rlen = i - s;
			if (o + rlen > out_cap) return -1;
			memcpy(out + o, in + s, rlen);
			o += rlen;
			continue;
		}
		// Whitespace run outside tags.
		if (BND_HTML_WS[ch]) {
			int had_nl = 0;
			while (i < in_len && BND_HTML_WS[in[i]]) {
				if (in[i] == '\n' || in[i] == '\r') had_nl = 1;
				i++;
			}
			if (o == 0 || i >= in_len) continue;
			if (had_nl && out[o - 1] == '>' && in[i] == '<') continue;
			if (o >= out_cap) return -1;
			out[o++] = ' ';
			continue;
		}
		// HTML comments <!-- ... --> (keep conditional comments <!--[if ...)
		if (i + 4 <= in_len && memcmp(in + i, "<!--", 4) == 0) {
			int is_cond = (i + 7 <= in_len && memcmp(in + i + 4, "[if", 3) == 0);
			size_t end = i + 4;
			int found_end = 0;
			while (end + 3 <= in_len) {
				const uint8_t *dash = memchr(in + end, '-', in_len - 2 - end);
				if (!dash) break;
				end = (size_t)(dash - in);
				if (in[end + 1] == '-' && in[end + 2] == '>') {
					end += 3;
					found_end = 1;
					break;
				}
				end++;
			}
			if (!found_end) end = in_len;
			if (is_cond) {
				size_t clen = end - i;
				if (o + clen > out_cap) return -1;
				memcpy(out + o, in + i, clen);
				o += clen;
			}
			i = end;
			continue;
		}
		// HTML tag <...>
		size_t tag_start = i;
		size_t j = i + 1;
		uint8_t quote = 0;
		int need_norm = 0;
		uint8_t prev_c = '<';
		while (j < in_len) {
			uint8_t tc = in[j];
			if (quote) {
				if (tc == quote) quote = 0;
			} else if (tc == '"' || tc == '\'') {
				quote = tc;
			} else if (tc == '>') {
				break;
			} else if (BND_HTML_WS[tc]) {
				if (tc != ' ' || BND_HTML_WS[prev_c] || prev_c == '<' || prev_c == '=') need_norm = 1;
			} else if (BND_HTML_WS[prev_c] && tc == '/' && j + 1 < in_len && in[j + 1] == '>') {
				need_norm = 1;
			}
			prev_c = tc;
			j++;
		}
		if (j >= in_len) {
			size_t rem = in_len - i;
			if (o + rem > out_cap) return -1;
			memcpy(out + o, in + i, rem);
			o += rem;
			break;
		}
		size_t tag_end = j + 1;
		size_t ns = tag_start + 1;
		int is_close = 0;
		if (ns < tag_end && in[ns] == '/') {
			is_close = 1;
			ns++;
		}
		size_t ne = ns;
		while (ne < tag_end - 1 && !BND_HTML_WS[in[ne]] && in[ne] != '/' && in[ne] != '>') ne++;
		int self_close = (j > tag_start + 1 && in[j - 1] == '/');

		if (!need_norm && !BND_HTML_WS[prev_c]) {
			size_t tlen_all = tag_end - tag_start;
			if (o + tlen_all > out_cap) return -1;
			memcpy(out + o, in + tag_start, tlen_all);
			o += tlen_all;
		} else {
			// Emit tag with normalized whitespace outside quoted attributes.
			quote = 0;
			int prev_ws = 0;
			for (size_t k = tag_start; k < tag_end; k++) {
				uint8_t c = in[k];
				if (quote) {
					size_t qs = k;
					while (k < tag_end && in[k] != quote) k++;
					if (k < tag_end) {
						quote = 0;
						k++;
					}
					size_t qlen = k - qs;
					if (o + qlen > out_cap) return -1;
					memcpy(out + o, in + qs, qlen);
					o += qlen;
					k--;
					continue;
				}
				if (c == '"' || c == '\'') {
					if (prev_ws && o > 0 && out[o - 1] != '=' && out[o - 1] != '<') {
						if (o >= out_cap) return -1;
						out[o++] = ' ';
					}
					prev_ws = 0;
					quote = c;
					if (o >= out_cap) return -1;
					out[o++] = c;
					continue;
				}
				if (BND_HTML_WS[c]) {
					prev_ws = 1;
					continue;
				}
				if (prev_ws && c != '>' && !(c == '/' && k + 1 < tag_end && in[k + 1] == '>') && o > 0 &&
				    out[o - 1] != '<' && out[o - 1] != '=') {
					if (o >= out_cap) return -1;
					out[o++] = ' ';
				}
				prev_ws = 0;
				size_t rs = k;
				k++;
				while (k < tag_end && !BND_HTML_WS[in[k]] && in[k] != '"' && in[k] != '\'') k++;
				size_t rlen = k - rs;
				if (o + rlen > out_cap) return -1;
				memcpy(out + o, in + rs, rlen);
				o += rlen;
				k--;
			}
		}
		i = tag_end;

		if (!is_close && !self_close && ne > ns) {
			const uint8_t *tname = in + ns;
			size_t tlen = ne - ns;
			const char *raw_tag = NULL;
			size_t raw_tlen = 0;
			int mode = 0; // 1 = verbatim, 2 = css, 3 = js
			if (tlen == 3 && html_tag_eq_n(tname, tlen, "pre", 3)) {
				raw_tag = "pre";
				raw_tlen = 3;
				mode = 1;
			} else if (tlen == 8 && html_tag_eq_n(tname, tlen, "textarea", 8)) {
				raw_tag = "textarea";
				raw_tlen = 8;
				mode = 1;
			} else if (tlen == 4 && html_tag_eq_n(tname, tlen, "code", 4)) {
				raw_tag = "code";
				raw_tlen = 4;
				mode = 1;
			} else if (tlen == 5 && html_tag_eq_n(tname, tlen, "style", 5)) {
				raw_tag = "style";
				raw_tlen = 5;
				mode = 2;
			} else if (tlen == 6 && html_tag_eq_n(tname, tlen, "script", 6)) {
				raw_tag = "script";
				raw_tlen = 6;
				mode = html_script_is_js(in + tag_start, tag_end - tag_start) ? 3 : 1;
			}
			if (raw_tag) {
				size_t cs = 0, ce = 0;
				if (html_find_close_tag(in, in_len, i, raw_tag, raw_tlen, &cs, &ce)) {
					size_t inner_len = cs - i;
					if (mode == 2 && inner_len > 0) {
						size_t ml = 0;
						if (hw_minify_css(in + i, inner_len, out + o, out_cap - o, &ml) == 0) {
							o += ml;
						} else {
							if (o + inner_len > out_cap) return -1;
							memcpy(out + o, in + i, inner_len);
							o += inner_len;
						}
					} else if (mode == 3 && inner_len > 0) {
						size_t ml = 0;
						if (hw_minify_js(in + i, inner_len, out + o, out_cap - o, &ml) == 0) {
							o += ml;
						} else {
							if (o + inner_len > out_cap) return -1;
							memcpy(out + o, in + i, inner_len);
							o += inner_len;
						}
					} else if (inner_len > 0) {
						if (o + inner_len > out_cap) return -1;
						memcpy(out + o, in + i, inner_len);
						o += inner_len;
					}
					size_t clen = ce - cs;
					if (o + clen > out_cap) return -1;
					memcpy(out + o, in + cs, clen);
					o += clen;
					i = ce;
				}
			}
		}
	}
	*out_len = o;
	return 0;
}

static int mkdir_p(const char *path) {
	char tmp[1024];
	int n = snprintf(tmp, sizeof(tmp), "%s", path);
	if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0755);
			*p = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int has_ext(const char *name, const char *ext) {
	size_t nl = strlen(name), el = strlen(ext);
	return nl > el && strcasecmp(name + nl - el, ext) == 0;
}

static int should_skip_name(const char *name) {
	if (name[0] == '.') return 1;
	if (strcmp(name, "node_modules") == 0 || strcmp(name, "dist") == 0) return 1;
	if (has_ext(name, ".map") || has_ext(name, ".d.ts")) return 1;
	return 0;
}

static int should_hash_file(const char *rel) {
	if (strcmp(rel, "sw.js") == 0 || strstr(rel, "/sw.js") != NULL) return 0;
	return has_ext(rel, ".js") || has_ext(rel, ".mjs") || has_ext(rel, ".jsx") || has_ext(rel, ".ts") ||
	       has_ext(rel, ".tsx") || has_ext(rel, ".css") || has_ext(rel, ".wasm");
}

static void sha256_hex(const uint8_t *data, size_t len, char out65[65]) {
	static const char hex[] = "0123456789abcdef";
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(data, len, digest);
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		out65[i * 2] = hex[digest[i] >> 4];
		out65[i * 2 + 1] = hex[digest[i] & 0x0f];
	}
	out65[64] = '\0';
}

static int read_entire_file(const char *path, uint8_t **buf_out, size_t *len_out) {
	int flags = O_RDONLY;
#ifdef O_CLOEXEC
	flags |= O_CLOEXEC;
#endif
	int fd = open(path, flags);
	if (fd < 0) return -1;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > 64L * 1024L * 1024L) {
		close(fd);
		return -1;
	}
	size_t sz = (size_t)st.st_size;
	uint8_t *buf = malloc(sz + 1);
	if (!buf) {
		close(fd);
		return -1;
	}
	size_t off = 0;
	while (off < sz) {
		ssize_t n = read(fd, buf + off, sz - off);
		if (n < 0) {
			if (errno == EINTR) continue;
			free(buf);
			close(fd);
			return -1;
		}
		if (n == 0) break;
		off += (size_t)n;
	}
	close(fd);
	buf[off] = '\0';
	*buf_out = buf;
	*len_out = off;
	return 0;
}

static int write_entire_file(const char *path, const uint8_t *data, size_t len) {
	int flags = O_WRONLY | O_CREAT | O_TRUNC;
#ifdef O_CLOEXEC
	flags |= O_CLOEXEC;
#endif
	int fd = open(path, flags, 0644);
	if (fd < 0 && errno == ENOENT) {
		char dir[1024];
		snprintf(dir, sizeof(dir), "%s", path);
		char *slash = strrchr(dir, '/');
		if (slash && slash > dir) {
			*slash = '\0';
			(void)mkdir_p(dir);
		}
		fd = open(path, flags, 0644);
	}
	if (fd < 0) return -1;
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, data + off, len - off);
		if (n < 0) {
			if (errno == EINTR) continue;
			close(fd);
			return -1;
		}
		off += (size_t)n;
	}
	return close(fd) == 0 ? 0 : -1;
}

static int walk_build(const hw_bundle_opts *opts, const char *rel_dir, bundle_map_entry *entries, size_t *entry_count,
                      hw_bundle_result *res) {
	char full_dir[1024];
	if (rel_dir[0]) {
		snprintf(full_dir, sizeof(full_dir), "%s/%s", opts->src_dir, rel_dir);
	} else {
		snprintf(full_dir, sizeof(full_dir), "%s", opts->src_dir);
	}
	DIR *d = opendir(full_dir);
	if (!d) return -1;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (should_skip_name(de->d_name)) continue;
		char rel[512];
		int rn = rel_dir[0] ? snprintf(rel, sizeof(rel), "%s/%s", rel_dir, de->d_name)
		                    : snprintf(rel, sizeof(rel), "%s", de->d_name);
		if (rn <= 0 || (size_t)rn >= sizeof(entries[0].orig)) continue;
		char src_path[1024];
		snprintf(src_path, sizeof(src_path), "%s/%s", opts->src_dir, rel);
		int is_dir = -1;
		int is_reg = -1;
#ifdef DT_DIR
		if (de->d_type == DT_DIR) {
			is_dir = 1;
			is_reg = 0;
		} else if (de->d_type == DT_REG) {
			is_dir = 0;
			is_reg = 1;
		}
#endif
		if (is_dir < 0) {
			struct stat st;
			if (stat(src_path, &st) != 0) continue;
			is_dir = S_ISDIR(st.st_mode);
			is_reg = S_ISREG(st.st_mode);
		}
		if (is_dir) {
			(void)walk_build(opts, rel, entries, entry_count, res);
			continue;
		}
		if (!is_reg || *entry_count >= BUNDLE_MAX_FILES) continue;
		uint8_t *raw = NULL;
		size_t raw_len = 0;
		if (read_entire_file(src_path, &raw, &raw_len) != 0) continue;

		uint8_t *final_buf = raw;
		size_t final_len = raw_len;
		uint8_t *xform_buf = NULL;
		uint8_t *min_buf = NULL;
		int emit_as_js = 0;

		int is_tsx = has_ext(rel, ".tsx");
		int is_jsx = has_ext(rel, ".jsx");
		int is_ts = has_ext(rel, ".ts") && !has_ext(rel, ".d.ts");
		int is_css_mod = has_ext(rel, ".module.css");

		if (is_tsx || is_jsx || is_ts) {
			hw_tsx_opts topts;
			hw_tsx_opts_defaults(&topts);
			topts.is_ts = (is_tsx || is_ts) ? 1 : 0;
			topts.is_jsx = (is_tsx || is_jsx) ? 1 : 0;
			topts.dev_mode = 0;
			topts.filename = rel;
			char *js_out = NULL;
			size_t js_len = 0;
			char terr[256] = "";
			if (hw_tsx_transform((const char *)raw, raw_len, &topts, &js_out, &js_len, terr, sizeof(terr)) == 0 &&
			    js_out) {
				xform_buf = (uint8_t *)js_out;
				final_buf = xform_buf;
				final_len = js_len;
				emit_as_js = 1;
			}
		} else if (is_css_mod) {
			char *scoped_css = NULL;
			size_t scoped_css_len = 0;
			char *js_out = NULL;
			size_t js_len = 0;
			if (hw_css_module_compile(rel, (const char *)raw, raw_len, &scoped_css, &scoped_css_len, &js_out,
			                          &js_len) == 0 &&
			    js_out) {
				free(scoped_css);
				xform_buf = (uint8_t *)js_out;
				final_buf = xform_buf;
				final_len = js_len;
				emit_as_js = 1;
			}
		}

		if (opts->minify && (emit_as_js || has_ext(rel, ".css") || has_ext(rel, ".js") || has_ext(rel, ".mjs") ||
		                     has_ext(rel, ".cjs") || has_ext(rel, ".html") || has_ext(rel, ".htm"))) {
			min_buf = malloc(final_len + 16);
			if (min_buf) {
				size_t ml = 0;
				int mrc = -1;
				if (!emit_as_js && has_ext(rel, ".css")) {
					mrc = hw_minify_css(final_buf, final_len, min_buf, final_len + 16, &ml);
				} else if (!emit_as_js && (has_ext(rel, ".html") || has_ext(rel, ".htm"))) {
					mrc = hw_minify_html(final_buf, final_len, min_buf, final_len + 16, &ml);
				} else {
					mrc = hw_minify_js(final_buf, final_len, min_buf, final_len + 16, &ml);
				}
				if (mrc == 0 && ml <= final_len) {
					final_buf = min_buf;
					final_len = ml;
				}
			}
		}

		bundle_map_entry *e = &entries[(*entry_count)++];
		memset(e, 0, sizeof(*e));
		memcpy(e->orig, rel, (size_t)rn + 1);
		sha256_hex(final_buf, final_len, e->sha256_hex);
		e->size = final_len;
		if (opts->hash_assets && should_hash_file(rel)) {
			const char *dot = strrchr(rel, '.');
			size_t stem = dot ? (size_t)(dot - rel) : strlen(rel);
			const char *out_ext = emit_as_js ? ".js" : (dot ? dot : "");
			if (is_css_mod) {
				snprintf(e->hashed, sizeof(e->hashed), "%.*s.%.8s.js", (int)(sizeof(e->hashed) - 16), rel,
				         e->sha256_hex);
			} else {
				snprintf(e->hashed, sizeof(e->hashed), "%.*s.%.8s%s", (int)stem, rel, e->sha256_hex, out_ext);
			}
			e->is_hashed = 1;
			res->files_hashed++;
		} else if (emit_as_js) {
			if (is_css_mod) {
				snprintf(e->hashed, sizeof(e->hashed), "%.*s.js", (int)(sizeof(e->hashed) - 4), rel);
			} else {
				const char *dot = strrchr(rel, '.');
				size_t stem = dot ? (size_t)(dot - rel) : strlen(rel);
				snprintf(e->hashed, sizeof(e->hashed), "%.*s.js", (int)stem, rel);
			}
			e->is_hashed = 1;
		} else {
			memcpy(e->hashed, rel, (size_t)rn + 1);
		}

		char out_path[1024];
		snprintf(out_path, sizeof(out_path), "%s/%s", opts->out_dir, e->hashed);
		(void)write_entire_file(out_path, final_buf, final_len);

		res->files_processed++;
		res->bytes_in += raw_len;
		res->bytes_out += final_len;
		free(min_buf);
		free(xform_buf);
		free(raw);
	}
	closedir(d);
	return 0;
}

// Normalize a relative path `base_dir` + `spec` into `out[0..cap)` (POSIX slash-separated,
// resolving `.` and `..` segments). Returns 0 on success, -1 if it escapes root or overflows.
static int resolve_rel_path(const char *base_dir, const char *spec, char *out, size_t cap) {
	char combined[1024];
	int n;
	if (spec[0] == '/') {
		n = snprintf(combined, sizeof(combined), "%s", spec + 1);
	} else if (base_dir && base_dir[0]) {
		n = snprintf(combined, sizeof(combined), "%s/%s", base_dir, spec);
	} else {
		n = snprintf(combined, sizeof(combined), "%s", spec);
	}
	if (n <= 0 || (size_t)n >= sizeof(combined)) return -1;

	const char *segs[64];
	size_t seg_lens[64];
	size_t depth = 0;
	const char *p = combined;
	while (*p) {
		while (*p == '/') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != '/') p++;
		size_t slen = (size_t)(p - start);
		if (slen == 1 && start[0] == '.') continue;
		if (slen == 2 && start[0] == '.' && start[1] == '.') {
			if (depth == 0) return -1;
			depth--;
			continue;
		}
		if (depth >= 64) return -1;
		segs[depth] = start;
		seg_lens[depth] = slen;
		depth++;
	}
	if (depth == 0) return -1;
	size_t off = 0;
	for (size_t i = 0; i < depth; i++) {
		if (i > 0) {
			if (off + 1 >= cap) return -1;
			out[off++] = '/';
		}
		if (off + seg_lens[i] >= cap) return -1;
		memcpy(out + off, segs[i], seg_lens[i]);
		off += seg_lens[i];
	}
	out[off] = '\0';
	return 0;
}

#define BUNDLE_HT_CAP 4096 // power-of-2, >= 2 * BUNDLE_MAX_FILES

typedef struct bundle_ht {
	int32_t slots[BUNDLE_HT_CAP]; // -1 empty, else index into entries[]
	uint32_t hashes[BUNDLE_HT_CAP];
} bundle_ht;

static void bundle_ht_build(bundle_ht *ht, const bundle_map_entry *entries, size_t count) {
	memset(ht->slots, 0xff, sizeof(ht->slots));
	const uint32_t mask = BUNDLE_HT_CAP - 1;
	for (size_t i = 0; i < count; i++) {
		size_t len = strlen(entries[i].orig);
		uint32_t h = bnd_fnv1a(entries[i].orig, len);
		uint32_t idx = h & mask;
		while (ht->slots[idx] >= 0) idx = (idx + 1) & mask;
		ht->slots[idx] = (int32_t)i;
		ht->hashes[idx] = h;
	}
}

static const bundle_map_entry *bundle_ht_find(const bundle_ht *ht, const bundle_map_entry *entries, const char *rel,
                                              size_t rlen) {
	uint32_t h = bnd_fnv1a(rel, rlen);
	const uint32_t mask = BUNDLE_HT_CAP - 1;
	uint32_t idx = h & mask;
	for (;;) {
		int32_t ei = ht->slots[idx];
		if (ei < 0) return NULL;
		if (ht->hashes[idx] == h && memcmp(entries[ei].orig, rel, rlen + 1) == 0) return &entries[ei];
		idx = (idx + 1) & mask;
	}
}

static const bundle_map_entry *find_any_entry(const bundle_ht *ht, const bundle_map_entry *entries, const char *rel,
                                              size_t rlen) {
	return bundle_ht_find(ht, entries, rel, rlen);
}

static const bundle_map_entry *find_hashed_entry(const bundle_ht *ht, const bundle_map_entry *entries, const char *rel,
                                                 size_t rlen) {
	const bundle_map_entry *hit = bundle_ht_find(ht, entries, rel, rlen);
	if (hit && hit->is_hashed) return hit;
	// Extensionless TypeScript/React import fallback (e.g. `./App` -> `App.tsx`, `App.ts`, `App.jsx`, `App.js`)
	static const struct {
		const char *ext;
		size_t len;
	} exts[] = {
	    {".tsx", 4},       {".ts", 3},       {".jsx", 4},       {".js", 3}, {".mjs", 4},
	    {"/index.tsx", 10}, {"/index.ts", 9}, {"/index.jsx", 10}, {"/index.js", 9},
	};
	char cand[600];
	if (rlen >= sizeof(cand) - 12) return NULL;
	memcpy(cand, rel, rlen);
	for (size_t k = 0; k < sizeof(exts) / sizeof(exts[0]); k++) {
		size_t clen = rlen + exts[k].len;
		memcpy(cand + rlen, exts[k].ext, exts[k].len + 1);
		hit = bundle_ht_find(ht, entries, cand, clen);
		if (hit && hit->is_hashed) return hit;
	}
	return NULL;
}

// Compute a relative path from `base_dir` to `target` (preserving `./` when in same dir,
// `../` when ascending, or `/` when `keep_leading_slash` is set).
static int format_rewritten_spec(const char *base_dir, const char *target, int keep_leading_slash, char *out,
                                 size_t cap) {
	if (keep_leading_slash) {
		int n = snprintf(out, cap, "/%s", target);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	if (!base_dir || !base_dir[0]) {
		int n = snprintf(out, cap, "./%s", target);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	// Split base_dir and target into segments to find common prefix.
	const char *bsegs[64], *tsegs[64];
	size_t blens[64], tlens[64];
	size_t bn = 0, tn = 0;
	for (const char *p = base_dir; *p && bn < 64;) {
		while (*p == '/') p++;
		if (!*p) break;
		const char *s = p;
		while (*p && *p != '/') p++;
		bsegs[bn] = s;
		blens[bn] = (size_t)(p - s);
		bn++;
	}
	for (const char *p = target; *p && tn < 64;) {
		while (*p == '/') p++;
		if (!*p) break;
		const char *s = p;
		while (*p && *p != '/') p++;
		tsegs[tn] = s;
		tlens[tn] = (size_t)(p - s);
		tn++;
	}
	size_t common = 0;
	while (common < bn && common < tn && blens[common] == tlens[common] &&
	       memcmp(bsegs[common], tsegs[common], blens[common]) == 0) {
		common++;
	}
	size_t off = 0;
	if (common == bn) {
		if (off + 2 >= cap) return -1;
		out[off++] = '.';
		out[off++] = '/';
	} else {
		for (size_t i = common; i < bn; i++) {
			if (off + 3 >= cap) return -1;
			memcpy(out + off, "../", 3);
			off += 3;
		}
	}
	for (size_t i = common; i < tn; i++) {
		if (i > common) {
			if (off + 1 >= cap) return -1;
			out[off++] = '/';
		}
		if (off + tlens[i] >= cap) return -1;
		memcpy(out + off, tsegs[i], tlens[i]);
		off += tlens[i];
	}
	out[off] = '\0';
	return 0;
}

#define BUNDLE_MAX_BARE_SPECS 128

typedef struct bare_spec_list {
	char items[BUNDLE_MAX_BARE_SPECS][128];
	uint32_t hashes[BUNDLE_MAX_BARE_SPECS];
	uint8_t lens[BUNDLE_MAX_BARE_SPECS];
	size_t count;
} bare_spec_list;

static int is_bare_npm_spec(const char *s, size_t len) {
	if (len == 0 || len >= 128) return 0;
	if (s[0] == '.' || s[0] == '/' || s[0] == '#') return 0;
	if ((len >= 5 && memcmp(s, "http:", 5) == 0) || (len >= 6 && memcmp(s, "https:", 6) == 0) ||
	    (len >= 5 && memcmp(s, "data:", 5) == 0) || (len >= 5 && memcmp(s, "blob:", 5) == 0) ||
	    (len >= 5 && memcmp(s, "node:", 5) == 0) || (len >= 5 && memcmp(s, "file:", 5) == 0)) {
		return 0;
	}
	if (!(s[0] == '@' || (s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z'))) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '@' || c == '/' ||
		      c == '-' || c == '_' || c == '.')) {
			return 0;
		}
	}
	return 1;
}

static void bare_spec_add(bare_spec_list *list, const char *s, size_t len) {
	if (!list || !is_bare_npm_spec(s, len)) return;
	uint32_t h = bnd_fnv1a(s, len);
	for (size_t i = 0; i < list->count; i++) {
		if (list->hashes[i] == h && list->lens[i] == len && memcmp(list->items[i], s, len) == 0) return;
	}
	if (list->count < BUNDLE_MAX_BARE_SPECS) {
		memcpy(list->items[list->count], s, len);
		list->items[list->count][len] = '\0';
		list->hashes[list->count] = h;
		list->lens[list->count] = (uint8_t)len;
		list->count++;
	}
}

static int out_ensure(char **out, size_t *cap, size_t need) {
	if (need <= *cap) return 0;
	size_t ncap = (*cap > 0 ? *cap : 256) * 2;
	while (ncap < need) ncap *= 2;
	char *nb = realloc(*out, ncap);
	if (!nb) return -1;
	*out = nb;
	*cap = ncap;
	return 0;
}

// Check if `src[0..pos)` ends with keyword `kw` (of length `kwlen`) at a word boundary.
static int preceded_by_kw(const char *src, size_t pos, const char *kw, size_t kwlen) {
	size_t k = pos;
	while (k > 0 && (src[k - 1] == ' ' || src[k - 1] == '\t' || src[k - 1] == '\r' || src[k - 1] == '\n')) k--;
	if (k < kwlen || memcmp(src + k - kwlen, kw, kwlen) != 0) return 0;
	if (k > kwlen) {
		unsigned char prev = (unsigned char)src[k - kwlen - 1];
		if (BND_JS_IDENT[prev] || prev == '.') return 0;
	}
	return 1;
}

// Rewrite quoted relative/root-relative ES module specifiers ('./x.js', '../y.mjs', '/z.js'),
// side-effect CSS ESM imports (`import './foo.css'`), and record bare npm specifiers.
static char *rewrite_js_imports(const char *src, size_t src_len, const char *base_dir, const bundle_ht *ht,
                                const bundle_map_entry *entries, bare_spec_list *bare, size_t *css_rewritten_out,
                                size_t *out_len) {
	size_t cap = src_len + 256;
	char *out = malloc(cap);
	if (!out) return NULL;
	size_t o = 0;
	size_t i = 0;
	while (i < src_len) {
		char c = src[i];
		if (!BND_JS_REWRITE_STOP[(uint8_t)c]) {
			size_t s = i++;
			while (i < src_len && !BND_JS_REWRITE_STOP[(uint8_t)src[i]]) i++;
			size_t rlen = i - s;
			if (out_ensure(&out, &cap, o + rlen + 1) != 0) {
				free(out);
				return NULL;
			}
			memcpy(out + o, src + s, rlen);
			o += rlen;
			continue;
		}
		// Side-effect CSS ESM import: `import './foo.css'` (not `.module.css`)
		if (c == 'i' && i + 6 <= src_len && memcmp(src + i, "import", 6) == 0 &&
		    (i == 0 || (!BND_JS_IDENT[(uint8_t)src[i - 1]] && src[i - 1] != '.'))) {
			size_t k = i + 6;
			if (k < src_len && !BND_JS_IDENT[(uint8_t)src[k]]) {
				while (k < src_len && (src[k] == ' ' || src[k] == '\t')) k++;
				if (k < src_len && (src[k] == '\'' || src[k] == '"')) {
					char q = src[k];
					size_t sstart = k + 1;
					size_t send = sstart;
					while (send < src_len && src[send] != q && src[send] != '\n' && src[send] != '\r') send++;
					if (send < src_len && src[send] == q) {
						size_t slen = send - sstart;
						if (slen >= 5 && slen < 512 &&
						    (src[sstart] == '/' || (src[sstart] == '.' && src[sstart + 1] == '/') ||
						     (src[sstart] == '.' && src[sstart + 1] == '.' && src[sstart + 2] == '/'))) {
							char spec[512];
							memcpy(spec, src + sstart, slen);
							spec[slen] = '\0';
							char *qmark = strpbrk(spec, "?#");
							char suffix[256] = "";
							if (qmark) {
								snprintf(suffix, sizeof(suffix), "%s", qmark);
								*qmark = '\0';
							}
							if (has_ext(spec, ".css") && !has_ext(spec, ".module.css")) {
								char resolved[1024];
								if (resolve_rel_path(base_dir, spec, resolved, sizeof(resolved)) == 0) {
									const bundle_map_entry *hit =
									    find_any_entry(ht, entries, resolved, strlen(resolved));
									char rewritten[1024];
									const char *target = hit ? hit->hashed : resolved;
									if (format_rewritten_spec(base_dir, target, spec[0] == '/', rewritten,
									                          sizeof(rewritten)) == 0) {
										char inject[1536];
										int in = snprintf(
										    inject, sizeof(inject),
										    "((u)=>{if(typeof document!==\"undefined\"&&"
										    "!document.querySelector('link[rel=\"stylesheet\"][href=\"'+u+'\"]')){"
										    "const l=document.createElement(\"link\");l.rel=\"stylesheet\";"
										    "l.href=u;document.head.appendChild(l);}})"
										    "(new URL(\"%s%s\",import.meta.url).href);",
										    rewritten, suffix);
										if (in > 0 && (size_t)in < sizeof(inject)) {
											if (out_ensure(&out, &cap, o + (size_t)in + 2) != 0) {
												free(out);
												return NULL;
											}
											memcpy(out + o, inject, (size_t)in);
											o += (size_t)in;
											i = send + 1;
											if (i < src_len && src[i] == ';') i++;
											if (css_rewritten_out) (*css_rewritten_out)++;
											continue;
										}
									}
								}
							}
						} else if (is_bare_npm_spec(src + sstart, slen)) {
							bare_spec_add(bare, src + sstart, slen);
						}
					}
				}
			}
		}
		if (c == '\'' || c == '"') {
			char q = c;
			size_t start = i + 1;
			size_t j = start;
			while (j < src_len && src[j] != q && src[j] != '\n' && src[j] != '\r') {
				if (src[j] == '\\' && j + 1 < src_len) {
					j += 2;
					continue;
				}
				j++;
			}
			if (j < src_len && src[j] == q) {
				size_t slen = j - start;
				if (bare && is_bare_npm_spec(src + start, slen) &&
				    (preceded_by_kw(src, i, "from", 4) || preceded_by_kw(src, i, "import", 6))) {
					bare_spec_add(bare, src + start, slen);
				}
				if (slen >= 3 && slen < 512 &&
				    (src[start] == '/' || (src[start] == '.' && src[start + 1] == '/') ||
				     (src[start] == '.' && src[start + 1] == '.' && src[start + 2] == '/'))) {
					char spec[512];
					memcpy(spec, src + start, slen);
					spec[slen] = '\0';
					// Separate optional ?query or #hash suffix.
					char *qmark = strpbrk(spec, "?#");
					char suffix[256] = "";
					if (qmark) {
						snprintf(suffix, sizeof(suffix), "%s", qmark);
						*qmark = '\0';
					}
					char resolved[1024];
					if (resolve_rel_path(base_dir, spec, resolved, sizeof(resolved)) == 0) {
						const bundle_map_entry *hit =
						    find_hashed_entry(ht, entries, resolved, strlen(resolved));
						if (hit) {
							char rewritten[1024];
							if (format_rewritten_spec(base_dir, hit->hashed, spec[0] == '/', rewritten,
							                          sizeof(rewritten)) == 0) {
								size_t rlen = strlen(rewritten);
								size_t suflen = strlen(suffix);
								size_t need = o + 1 + rlen + suflen + 1 + 1;
								if (out_ensure(&out, &cap, need) != 0) {
									free(out);
									return NULL;
								}
								out[o++] = q;
								memcpy(out + o, rewritten, rlen);
								o += rlen;
								if (suflen > 0) {
									memcpy(out + o, suffix, suflen);
									o += suflen;
								}
								out[o++] = q;
								i = j + 1;
								continue;
							}
						}
					}
				}
				// Copy quoted literal verbatim.
				size_t lit_len = (j + 1) - i;
				if (out_ensure(&out, &cap, o + lit_len + 2) != 0) {
					free(out);
					return NULL;
				}
				memcpy(out + o, src + i, lit_len);
				o += lit_len;
				i = j + 1;
				continue;
			}
		}
		if (out_ensure(&out, &cap, o + 2) != 0) {
			free(out);
			return NULL;
		}
		out[o++] = src[i++];
	}
	out[o] = '\0';
	*out_len = o;
	return out;
}

static char *inject_html_importmap(char *html, const char *importmap_json, size_t importmap_len, int *injected_out) {
	if (!html || !importmap_json || importmap_len == 0) return html;
	if (strstr(html, "type=\"importmap\"") || strstr(html, "type='importmap'")) return html;
	// Insert right after <head ...> or before first <script
	size_t hlen = strlen(html);
	size_t pos = 0;
	int found = 0;
	for (size_t i = 0; i + 5 < hlen; i++) {
		if (html[i] == '<' && ascii_lower((uint8_t)html[i + 1]) == 'h' && ascii_lower((uint8_t)html[i + 2]) == 'e' &&
		    ascii_lower((uint8_t)html[i + 3]) == 'a' && ascii_lower((uint8_t)html[i + 4]) == 'd' &&
		    (html[i + 5] == '>' || html_is_ws((uint8_t)html[i + 5]))) {
			size_t j = i + 5;
			while (j < hlen && html[j] != '>') j++;
			if (j < hlen) {
				pos = j + 1;
				found = 1;
				break;
			}
		}
	}
	if (!found) {
		const char *sc = strstr(html, "<script");
		if (sc) {
			pos = (size_t)(sc - html);
			found = 1;
		}
	}
	if (!found) return html;
	static const char pre[] = "<script type=\"importmap\">";
	static const char suf[] = "</script>";
	size_t pre_len = sizeof(pre) - 1;
	size_t suf_len = sizeof(suf) - 1;
	char *next = calloc(hlen + pre_len + importmap_len + suf_len + 1, 1);
	if (!next) return html;
	memcpy(next, html, pos);
	memcpy(next + pos, pre, pre_len);
	memcpy(next + pos + pre_len, importmap_json, importmap_len);
	memcpy(next + pos + pre_len + importmap_len, suf, suf_len);
	memcpy(next + pos + pre_len + importmap_len + suf_len, html + pos, hlen - pos + 1);
	free(html);
	if (injected_out) *injected_out = 1;
	return next;
}

static void rewrite_hashed_refs(const char *out_dir, bundle_map_entry *entries, size_t count,
                                const char *importmap_json, size_t importmap_len, bare_spec_list *bare,
                                hw_bundle_result *res) {
	bundle_ht *ht = malloc(sizeof(*ht));
	if (!ht) return;
	bundle_ht_build(ht, entries, count);

	for (size_t i = 0; i < count; i++) {
		int is_html = has_ext(entries[i].hashed, ".html") || has_ext(entries[i].hashed, ".htm");
		int is_js = has_ext(entries[i].hashed, ".js") || has_ext(entries[i].hashed, ".mjs") ||
		            has_ext(entries[i].hashed, ".cjs");
		if (!is_html && !is_js) continue;

		char path[1024];
		snprintf(path, sizeof(path), "%s/%s", out_dir, entries[i].hashed);
		uint8_t *buf = NULL;
		size_t len = 0;
		if (read_entire_file(path, &buf, &len) != 0) continue;

		if (is_js) {
			char base_dir[512] = "";
			const char *slash = strrchr(entries[i].orig, '/');
			if (slash && (size_t)(slash - entries[i].orig) < sizeof(base_dir)) {
				size_t dlen = (size_t)(slash - entries[i].orig);
				memcpy(base_dir, entries[i].orig, dlen);
				base_dir[dlen] = '\0';
			}
			size_t new_len = 0;
			size_t css_rew = 0;
			char *rewritten = rewrite_js_imports((const char *)buf, len, base_dir, ht, entries, bare, &css_rew,
			                                     &new_len);
			if (res) res->css_imports_rewritten += css_rew;
			if (rewritten) {
				if (new_len != len || memcmp(rewritten, buf, len) != 0) {
					(void)write_entire_file(path, (const uint8_t *)rewritten, new_len);
					entries[i].size = new_len;
					sha256_hex((const uint8_t *)rewritten, new_len, entries[i].sha256_hex);
				}
				free(rewritten);
			}
			free(buf);
			continue;
		}

		// HTML: replace all occurrences of each hashed asset path using a single reusable double buffer.
		char *cur = (char *)buf;
		size_t cur_len = len;
		size_t cur_cap = len + 1;
		char *scratch = NULL;
		size_t scratch_cap = 0;
		int changed = 0;
		for (size_t j = 0; j < count; j++) {
			if (!entries[j].is_hashed) continue;
			const char *needle = entries[j].orig;
			const char *repl = entries[j].hashed;
			size_t nlen = strlen(needle);
			size_t rlen = strlen(repl);
			if (nlen == rlen && memcmp(needle, repl, nlen) == 0) continue;
			const char *hit = strstr(cur, needle);
			if (!hit) continue;
			changed = 1;
			size_t out_o = 0;
			const char *pos = cur;
			int ok = 1;
			for (;;) {
				size_t pre = (size_t)(hit - pos);
				size_t need = out_o + pre + rlen + (cur_len - (size_t)(hit - cur) - nlen) + 1;
				if (out_ensure(&scratch, &scratch_cap, need) != 0) {
					ok = 0;
					break;
				}
				if (pre > 0) memcpy(scratch + out_o, pos, pre);
				out_o += pre;
				memcpy(scratch + out_o, repl, rlen);
				out_o += rlen;
				pos = hit + nlen;
				hit = strstr(pos, needle);
				if (!hit) {
					size_t tail = (size_t)((cur + cur_len) - pos);
					if (tail > 0) memcpy(scratch + out_o, pos, tail);
					out_o += tail;
					scratch[out_o] = '\0';
					break;
				}
			}
			if (!ok) break;
			char *tmp = cur;
			size_t tmp_cap = cur_cap;
			cur = scratch;
			cur_cap = scratch_cap;
			scratch = tmp;
			scratch_cap = tmp_cap;
			cur_len = out_o;
		}
		free(scratch);
		if (importmap_json && importmap_len > 0) {
			int inj = 0;
			cur = inject_html_importmap(cur, importmap_json, importmap_len, &inj);
			if (inj) {
				changed = 1;
				cur_len = strlen(cur);
				if (res) res->importmap_injected = 1;
			}
		}
		if (changed) {
			(void)write_entire_file(path, (const uint8_t *)cur, cur_len);
			entries[i].size = cur_len;
			sha256_hex((const uint8_t *)cur, cur_len, entries[i].sha256_hex);
		}
		free(cur);
	}
	free(ht);
}

int hw_bundle_build(const hw_bundle_opts *opts_in, hw_bundle_result *res_out, char *err, size_t err_cap) {
	hw_bundle_opts opts;
	if (opts_in) {
		opts = *opts_in;
	} else {
		hw_bundle_opts_defaults(&opts);
	}
	if (!opts.src_dir || !opts.src_dir[0]) opts.src_dir = ".";
	if (!opts.out_dir || !opts.out_dir[0]) opts.out_dir = "dist";
	if (mkdir_p(opts.out_dir) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "cannot create out_dir '%s'", opts.out_dir);
		return -1;
	}
	bundle_map_entry *entries = calloc(BUNDLE_MAX_FILES, sizeof(*entries));
	if (!entries) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return -1;
	}
	size_t count = 0;
	hw_bundle_result res;
	memset(&res, 0, sizeof(res));
	if (walk_build(&opts, "", entries, &count, &res) != 0) {
		free(entries);
		if (err && err_cap) snprintf(err, err_cap, "cannot read src_dir '%s'", opts.src_dir);
		return -1;
	}
	// Optional <src_dir>/importmap.json injected into HTML entrypoints.
	uint8_t *importmap_buf = NULL;
	size_t importmap_len = 0;
	char im_path[1024];
	snprintf(im_path, sizeof(im_path), "%s/importmap.json", opts.src_dir);
	(void)read_entire_file(im_path, &importmap_buf, &importmap_len);

	bare_spec_list bare;
	memset(&bare, 0, sizeof(bare));
	rewrite_hashed_refs(opts.out_dir, entries, count, (const char *)importmap_buf, importmap_len, &bare, &res);
	res.bare_specifiers = bare.count;
	free(importmap_buf);

	// Emit deterministic manifest.json.
	char mpath[1024];
	snprintf(mpath, sizeof(mpath), "%s/manifest.json", opts.out_dir);
	FILE *mf = fopen(mpath, "wb");
	if (mf) {
		fprintf(mf, "{\"version\":1,\"files\":{");
		for (size_t i = 0; i < count; i++) {
			fprintf(mf, "%s\"%s\":\"%s\"", i ? "," : "", entries[i].orig, entries[i].hashed);
		}
		fprintf(mf, "},\"assets\":{");
		for (size_t i = 0; i < count; i++) {
			fprintf(mf, "%s\"%s\":{\"sha256\":\"%s\",\"size\":%zu,\"immutable\":%s}", i ? "," : "", entries[i].hashed,
			        entries[i].sha256_hex, entries[i].size, entries[i].is_hashed ? "true" : "false");
		}
		fprintf(mf, "}");
		if (bare.count > 0) {
			fprintf(mf, ",\"bare_specifiers\":[");
			for (size_t i = 0; i < bare.count; i++) {
				fprintf(mf, "%s\"%s\"", i ? "," : "", bare.items[i]);
			}
			fprintf(mf, "]");
		}
		fprintf(mf, "}\n");
		fclose(mf);
	}
	free(entries);
	if (res_out) *res_out = res;
	return 0;
}

static int nm_mkdir_p(const char *dir) {
	char tmp[512];
	size_t len = strlen(dir);
	if (len == 0 || len >= sizeof(tmp)) return -1;
	memcpy(tmp, dir, len + 1);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0755);
			*p = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int nm_hash_file_hex16(const char *path, char out[17]) {
	FILE *f = fopen(path, "rb");
	if (!f) return -1;
	hw_sha256_ctx ctx;
	hw_sha256_init(&ctx);
	uint8_t buf[8192];
	for (;;) {
		size_t n = fread(buf, 1, sizeof(buf), f);
		if (n > 0) hw_sha256_update(&ctx, buf, n);
		if (n < sizeof(buf)) break;
	}
	fclose(f);
	uint8_t dig[32];
	hw_sha256_final(&ctx, dig);
	static const char hex[] = "0123456789abcdef";
	for (int i = 0; i < 8; i++) {
		out[i * 2] = hex[(dig[i] >> 4) & 0xf];
		out[i * 2 + 1] = hex[dig[i] & 0xf];
	}
	out[16] = '\0';
	return 0;
}

int hw_nm_cache_ensure(const char *project_dir, const char *cache_root, int allow_install, char *key_out,
                       size_t key_cap, int *cache_hit_out, char *err, size_t err_cap) {
	if (cache_hit_out) *cache_hit_out = 0;
	if (key_out && key_cap) key_out[0] = '\0';
	if (!project_dir || !*project_dir) return 0;

	static const char *const lockfiles[] = {"package-lock.json", "pnpm-lock.yaml", "yarn.lock", "bun.lock",
	                                        "package.json"};
	char lock_path[600] = "";
	int has_lock = 0;
	for (size_t i = 0; i < sizeof(lockfiles) / sizeof(lockfiles[0]); i++) {
		int n = snprintf(lock_path, sizeof(lock_path), "%s/%s", project_dir, lockfiles[i]);
		if (n > 0 && (size_t)n < sizeof(lock_path)) {
			struct stat st;
			if (stat(lock_path, &st) == 0 && S_ISREG(st.st_mode)) {
				has_lock = (i < 4);
				break;
			}
		}
		lock_path[0] = '\0';
	}
	if (!lock_path[0]) return 0; // Not a JS/Node project.

	char key[17];
	if (nm_hash_file_hex16(lock_path, key) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "cannot hash %s", lock_path);
		return -1;
	}
	if (key_out && key_cap) snprintf(key_out, key_cap, "%s", key);

	char root_buf[512];
	const char *croot = cache_root;
	if (!croot || !*croot) {
		croot = getenv("HOLYWISP_NM_CACHE_DIR");
		if (!croot || !*croot) {
			const char *home = getenv("HOME");
			snprintf(root_buf, sizeof(root_buf), "%s/.cache/holywisp/nm", (home && *home) ? home : "/tmp");
			croot = root_buf;
		}
	}

	char slot_dir[640], cached_nm[700], proj_nm[640], tmp_link[700];
	if (snprintf(slot_dir, sizeof(slot_dir), "%s/%s", croot, key) >= (int)sizeof(slot_dir) ||
	    snprintf(cached_nm, sizeof(cached_nm), "%s/node_modules", slot_dir) >= (int)sizeof(cached_nm) ||
	    snprintf(proj_nm, sizeof(proj_nm), "%s/node_modules", project_dir) >= (int)sizeof(proj_nm) ||
	    snprintf(tmp_link, sizeof(tmp_link), "%s/.node_modules.hw.%d", project_dir, (int)getpid()) >=
	        (int)sizeof(tmp_link)) {
		if (err && err_cap) snprintf(err, err_cap, "node_modules cache path too long");
		return -1;
	}

	struct stat cst, pst;
	int cache_ready = (stat(cached_nm, &cst) == 0 && S_ISDIR(cst.st_mode));
	int proj_exists = (lstat(proj_nm, &pst) == 0);

	// Fast path: cache slot exists -> atomically symlink project_dir/node_modules if missing or stale symlink.
	if (cache_ready) {
		if (proj_exists && S_ISLNK(pst.st_mode)) {
			char cur[700];
			ssize_t rl = readlink(proj_nm, cur, sizeof(cur) - 1);
			if (rl > 0) {
				cur[rl] = '\0';
				if (strcmp(cur, cached_nm) == 0) {
					if (cache_hit_out) *cache_hit_out = 1;
					return 0;
				}
			}
		}
		if (!proj_exists || S_ISLNK(pst.st_mode)) {
			(void)unlink(tmp_link);
			if (symlink(cached_nm, tmp_link) == 0 && rename(tmp_link, proj_nm) == 0) {
				if (cache_hit_out) *cache_hit_out = 1;
				return 0;
			}
			(void)unlink(tmp_link);
		} else if (S_ISDIR(pst.st_mode)) {
			// Real local node_modules already present; keep it intact.
			if (cache_hit_out) *cache_hit_out = 1;
			return 0;
		}
	}

	// If project already has a real node_modules directory, keep it (and seed cache slot symlink if empty).
	if (proj_exists && S_ISDIR(pst.st_mode)) {
		if (cache_hit_out) *cache_hit_out = 1;
		return 0;
	}

	if (!allow_install) return 0;

	// Cache miss: install dependencies via fork/execvp (no shell) and promote into cache slot.
	if (nm_mkdir_p(slot_dir) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "cannot create node_modules cache dir %s", slot_dir);
		return -1;
	}
	pid_t pid = fork();
	if (pid < 0) {
		if (err && err_cap) snprintf(err, err_cap, "fork failed for npm install");
		return -1;
	}
	if (pid == 0) {
		if (chdir(project_dir) != 0) _exit(126);
		char *argv_ci[] = {(char *)"npm", (char *)"ci", (char *)"--no-audit", (char *)"--no-fund", NULL};
		char *argv_in[] = {(char *)"npm", (char *)"install", (char *)"--no-audit", (char *)"--no-fund", NULL};
		execvp("npm", has_lock ? argv_ci : argv_in);
		_exit(127);
	}
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "npm %s failed", has_lock ? "ci" : "install");
		return -1;
	}
	// Promote freshly installed node_modules into the shared cache and symlink back for instant reuse.
	if (rename(proj_nm, cached_nm) == 0) {
		if (symlink(cached_nm, proj_nm) != 0) {
			(void)rename(cached_nm, proj_nm);
		}
	}
	return 0;
}

int hw_bundle_preview(const hw_bundle_opts *opts_in, char *err, size_t err_cap) {
	hw_bundle_opts opts;
	if (opts_in) {
		opts = *opts_in;
	} else {
		hw_bundle_opts_defaults(&opts);
	}
	const char *root = (opts.src_dir && opts.src_dir[0]) ? opts.src_dir : "dist";
	uint16_t port = opts.port ? opts.port : 4173;
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = port;
	cfg.workers = 2;
	char tmp_conf[256];
	snprintf(tmp_conf, sizeof(tmp_conf), "/tmp/holywisp-preview-%d.conf", (int)getpid());
	FILE *f = fopen(tmp_conf, "wb");
	if (!f) {
		if (err && err_cap) snprintf(err, err_cap, "cannot write temp preview config");
		return -1;
	}
	fprintf(
	    f,
	    "server {\n  listen %u;\n  server_name _;\n  site %s { preset auto; }\n  watch_worktree %s debounce=150;\n}\n",
	    (unsigned)port, root, root);
	fclose(f);
	snprintf(cfg.nginx_config, sizeof(cfg.nginx_config), "%s", tmp_conf);
	hw_server *srv = hw_server_new(&cfg);
	(void)unlink(tmp_conf);
	if (!srv) {
		if (err && err_cap) snprintf(err, err_cap, "failed to bind preview server on 127.0.0.1:%u", (unsigned)port);
		return -1;
	}
	HW_INFO("preview", "serving %s at http://127.0.0.1:%u/", root, (unsigned)hw_server_port(srv));
	int rc = hw_server_run(srv);
	hw_server_free(srv);
	return rc;
}

typedef struct dev_watch_ctx {
	char dir[512];
	hw_dev_hmr *hmr;
	_Atomic int stop;
} dev_watch_ctx;

static void *dev_watch_thread(void *arg) {
	dev_watch_ctx *ctx = arg;
#ifdef __linux__
	int ifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (ifd >= 0) {
		(void)inotify_add_watch(ifd, ctx->dir, IN_MODIFY | IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE);
		uint8_t buf[4096];
		while (!atomic_load_explicit(&ctx->stop, memory_order_relaxed)) {
			ssize_t n = read(ifd, buf, sizeof(buf));
			if (n > 0) {
				int css_only = 1;
				size_t off = 0;
				while (off + sizeof(struct inotify_event) <= (size_t)n) {
					const struct inotify_event *ev = (const struct inotify_event *)(buf + off);
					if (ev->len > 0 && !has_ext(ev->name, ".css")) css_only = 0;
					off += sizeof(struct inotify_event) + ev->len;
				}
				uint64_t gen = hw_dev_hmr_bump(ctx->hmr, "dev", css_only ? "css" : "full");
				HW_INFO("dev", "change detected -> HMR gen %llu (%s)", (unsigned long long)gen,
				        css_only ? "css-hot-swap" : "reload");
			}
			usleep(50000);
		}
		close(ifd);
	}
#else
	(void)ctx;
#endif
	return NULL;
}

int hw_bundle_dev(const hw_bundle_opts *opts_in, char *err, size_t err_cap) {
	hw_bundle_opts opts;
	if (opts_in) {
		opts = *opts_in;
	} else {
		hw_bundle_opts_defaults(&opts);
	}
	const char *root = (opts.src_dir && opts.src_dir[0]) ? opts.src_dir : ".";
	uint16_t port = opts.port ? opts.port : 5173;
	char nm_key[17] = "";
	int nm_hit = 0;
	char nm_err[256] = "";
	if (hw_nm_cache_ensure(root, NULL, 1, nm_key, sizeof(nm_key), &nm_hit, nm_err, sizeof(nm_err)) == 0 && nm_key[0]) {
		HW_INFO("dev", "node_modules cache %s (key %s)", nm_hit ? "HIT (<1ms)" : "populated", nm_key);
	} else if (nm_err[0]) {
		HW_WARN("dev", "node_modules cache: %s", nm_err);
	}
	hw_dev_hmr *hmr = hw_dev_hmr_new();
	dev_watch_ctx wctx;
	memset(&wctx, 0, sizeof(wctx));
	snprintf(wctx.dir, sizeof(wctx.dir), "%s", root);
	wctx.hmr = hmr;
	pthread_t wt;
	int wt_started = (hmr && pthread_create(&wt, NULL, dev_watch_thread, &wctx) == 0);
	opts.src_dir = root;
	opts.port = port;
	HW_INFO("dev", "watching %s with live HMR at http://127.0.0.1:%u/", root, (unsigned)port);
	int rc = hw_bundle_preview(&opts, err, err_cap);
	atomic_store_explicit(&wctx.stop, 1, memory_order_release);
	if (wt_started) pthread_join(wt, NULL);
	hw_dev_hmr_free(hmr);
	return rc;
}
