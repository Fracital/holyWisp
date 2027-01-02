/*
 * server/tsx.h implementation: zero-dependency C11 TypeScript, JSX/TSX, CSS Modules,
 * and React Fast Refresh compiler.
 */
#include "tsx.h"

#include "holywisp/sha256.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Growable string buffer (optional stack-backed inline storage) ---------------------------

typedef struct tsx_sb {
	char *data;
	size_t len;
	size_t cap;
	int heap;
	int oom;
} tsx_sb;

static void sb_init_buf(tsx_sb *sb, char *inline_buf, size_t inline_cap) {
	sb->data = inline_buf;
	sb->data[0] = '\0';
	sb->len = 0;
	sb->cap = inline_cap;
	sb->heap = 0;
	sb->oom = 0;
}

static void sb_init(tsx_sb *sb, size_t initial_cap) {
	sb->cap = initial_cap > 64 ? initial_cap : 256;
	sb->data = malloc(sb->cap);
	sb->len = 0;
	sb->heap = 1;
	sb->oom = (sb->data == NULL);
	if (sb->data) sb->data[0] = '\0';
}

static void sb_free(tsx_sb *sb) {
	if (sb->heap) free(sb->data);
	sb->data = NULL;
	sb->len = 0;
	sb->cap = 0;
	sb->heap = 0;
}

static int sb_reserve(tsx_sb *sb, size_t extra) {
	if (sb->oom) return -1;
	if (sb->len + extra + 1 <= sb->cap) return 0;
	size_t ncap = sb->cap ? sb->cap * 2 : 256;
	while (ncap < sb->len + extra + 1) ncap *= 2;
	char *nb;
	if (sb->heap) {
		nb = realloc(sb->data, ncap);
	} else {
		nb = malloc(ncap);
		if (nb && sb->data) memcpy(nb, sb->data, sb->len + 1);
	}
	if (!nb) {
		sb->oom = 1;
		return -1;
	}
	sb->data = nb;
	sb->cap = ncap;
	sb->heap = 1;
	return 0;
}

static inline void sb_append(tsx_sb *sb, const char *s, size_t n) {
	if (n == 0 || sb_reserve(sb, n) != 0) return;
	memcpy(sb->data + sb->len, s, n);
	sb->len += n;
	sb->data[sb->len] = '\0';
}

static inline void sb_puts(tsx_sb *sb, const char *s) {
	sb_append(sb, s, strlen(s));
}

static inline void sb_putc(tsx_sb *sb, char c) {
	if (sb_reserve(sb, 1) != 0) return;
	sb->data[sb->len++] = c;
	sb->data[sb->len] = '\0';
}

static const uint8_t TSX_JS_STR_ESC[256] = {
    ['\\'] = 1, ['"'] = 1, ['\n'] = 1, ['\r'] = 1, ['\t'] = 1,
};

// Bitmask: 1=ws, 2=ident_start([a-zA-Z_$]), 4=digit([0-9]), 8=upper([A-Z]), 16=jsx_extra('-' or ':')
static const uint8_t TSX_CHAR_CLS[256] = {
    [' '] = 1, ['\t'] = 1, ['\r'] = 1, ['\n'] = 1, ['\f'] = 1, ['\v'] = 1,
    ['$'] = 2, ['_'] = 2,  ['-'] = 16, [':'] = 16,
    ['0'] = 4, ['1'] = 4,  ['2'] = 4,  ['3'] = 4,  ['4'] = 4,  ['5'] = 4,  ['6'] = 4,  ['7'] = 4,  ['8'] = 4,  ['9'] = 4,
    ['A'] = 10, ['B'] = 10, ['C'] = 10, ['D'] = 10, ['E'] = 10, ['F'] = 10, ['G'] = 10, ['H'] = 10, ['I'] = 10,
    ['J'] = 10, ['K'] = 10, ['L'] = 10, ['M'] = 10, ['N'] = 10, ['O'] = 10, ['P'] = 10, ['Q'] = 10, ['R'] = 10,
    ['S'] = 10, ['T'] = 10, ['U'] = 10, ['V'] = 10, ['W'] = 10, ['X'] = 10, ['Y'] = 10, ['Z'] = 10,
    ['a'] = 2,  ['b'] = 2,  ['c'] = 2,  ['d'] = 2,  ['e'] = 2,  ['f'] = 2,  ['g'] = 2,  ['h'] = 2,  ['i'] = 2,
    ['j'] = 2,  ['k'] = 2,  ['l'] = 2,  ['m'] = 2,  ['n'] = 2,  ['o'] = 2,  ['p'] = 2,  ['q'] = 2,  ['r'] = 2,
    ['s'] = 2,  ['t'] = 2,  ['u'] = 2,  ['v'] = 2,  ['w'] = 2,  ['x'] = 2,  ['y'] = 2,  ['z'] = 2,
};

static inline uint32_t tsx_fnv1a(const char *s, size_t len) {
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < len; i++) {
		h ^= (uint8_t)s[i];
		h *= 16777619u;
	}
	return h;
}

static void sb_append_js_str(tsx_sb *sb, const char *s, size_t n) {
	sb_putc(sb, '"');
	size_t i = 0;
	while (i < n) {
		size_t run = i;
		while (i < n && !TSX_JS_STR_ESC[(uint8_t)s[i]]) i++;
		if (i > run) sb_append(sb, s + run, i - run);
		if (i >= n) break;
		unsigned char c = (unsigned char)s[i++];
		if (c == '\\') {
			sb_append(sb, "\\\\", 2);
		} else if (c == '"') {
			sb_append(sb, "\\\"", 2);
		} else if (c == '\n') {
			sb_append(sb, "\\n", 2);
		} else if (c == '\r') {
			sb_append(sb, "\\r", 2);
		} else if (c == '\t') {
			sb_append(sb, "\\t", 2);
		}
	}
	sb_putc(sb, '"');
}

// ---- ASCII character helpers (locale-independent, LUT-backed) --------------------------------

static inline int is_ws(char c) {
	return TSX_CHAR_CLS[(uint8_t)c] & 1;
}

static inline int is_ident_start(char c) {
	return TSX_CHAR_CLS[(uint8_t)c] & 2;
}

static inline int is_ident_cont(char c) {
	return TSX_CHAR_CLS[(uint8_t)c] & 6;
}

static inline int is_jsx_ident_cont(char c) {
	return TSX_CHAR_CLS[(uint8_t)c] & 22;
}

static inline int is_upper(char c) {
	return TSX_CHAR_CLS[(uint8_t)c] & 8;
}

static inline int is_digit(char c) {
	return TSX_CHAR_CLS[(uint8_t)c] & 4;
}

static inline int tok_eq(const char *s, size_t n, const char *kw) {
	return strlen(kw) == n && memcmp(s, kw, n) == 0;
}

// ---- Compiler state --------------------------------------------------------------------------

#define TSX_MAX_COMPONENTS  64
#define TSX_MAX_PARAM_PROPS 16

typedef struct tsx_ctx {
	const char *src;
	size_t len;
	size_t pos;
	int line;

	int is_ts;
	int is_jsx;
	int dev_mode;
	int classic_runtime;
	char filename[256];
	char jsx_source[128];
	char jsx_pragma[128];
	char frag_pragma[128];

	int used_jsx;
	int used_jsxs;
	int used_frag;
	int used_jsxdev;

	// Fast Refresh component tracking (dev_mode)
	char components[TSX_MAX_COMPONENTS][96];
	int comp_count;
	int has_hooks;

	// Constructor parameter properties pending injection into next `{` body
	char ctor_props[TSX_MAX_PARAM_PROPS][96];
	int ctor_prop_count;

	char *err;
	size_t err_cap;
	int failed;
} tsx_ctx;

void hw_tsx_opts_defaults(hw_tsx_opts *opts) {
	if (!opts) return;
	memset(opts, 0, sizeof(*opts));
	opts->is_ts = 1;
	opts->is_jsx = 1;
	opts->jsx_source = "react";
	opts->jsx_pragma = "React.createElement";
	opts->frag_pragma = "React.Fragment";
}

static void tsx_error(tsx_ctx *c, const char *fmt, ...) {
	if (c->failed) return;
	c->failed = 1;
	if (!c->err || c->err_cap == 0) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(c->err, c->err_cap, fmt, ap);
	va_end(ap);
}

static void record_component(tsx_ctx *c, const char *name, size_t n) {
	if (!c->dev_mode || n == 0 || n >= 96 || !is_upper(name[0])) return;
	for (int i = 0; i < c->comp_count; i++) {
		if (strlen(c->components[i]) == n && memcmp(c->components[i], name, n) == 0) return;
	}
	if (c->comp_count < TSX_MAX_COMPONENTS) {
		memcpy(c->components[c->comp_count], name, n);
		c->components[c->comp_count][n] = '\0';
		c->comp_count++;
	}
}

static void skip_ws_and_comments(tsx_ctx *c, tsx_sb *copy_to) {
	while (c->pos < c->len) {
		char ch = c->src[c->pos];
		if (is_ws(ch)) {
			size_t s = c->pos;
			while (c->pos < c->len && is_ws(c->src[c->pos])) {
				if (c->src[c->pos] == '\n') c->line++;
				c->pos++;
			}
			if (copy_to) sb_append(copy_to, c->src + s, c->pos - s);
			continue;
		}
		if (ch == '/' && c->pos + 1 < c->len && c->src[c->pos + 1] == '/') {
			size_t start = c->pos;
			c->pos += 2;
			const char *nl = memchr(c->src + c->pos, '\n', c->len - c->pos);
			c->pos = nl ? (size_t)(nl - c->src) : c->len;
			if (copy_to) sb_append(copy_to, c->src + start, c->pos - start);
			continue;
		}
		if (ch == '/' && c->pos + 1 < c->len && c->src[c->pos + 1] == '*') {
			size_t start = c->pos;
			c->pos += 2;
			while (c->pos + 1 < c->len && !(c->src[c->pos] == '*' && c->src[c->pos + 1] == '/')) {
				if (c->src[c->pos] == '\n') c->line++;
				c->pos++;
			}
			if (c->pos + 1 < c->len) c->pos += 2;
			if (copy_to) sb_append(copy_to, c->src + start, c->pos - start);
			continue;
		}
		break;
	}
}

// Peek past whitespace and comments without mutating c->pos.
static size_t peek_ws(const tsx_ctx *c, size_t p) {
	while (p < c->len) {
		if (is_ws(c->src[p])) {
			p++;
			continue;
		}
		if (c->src[p] == '/' && p + 1 < c->len && c->src[p + 1] == '/') {
			p += 2;
			const char *nl = memchr(c->src + p, '\n', c->len - p);
			p = nl ? (size_t)(nl - c->src) : c->len;
			continue;
		}
		if (c->src[p] == '/' && p + 1 < c->len && c->src[p + 1] == '*') {
			p += 2;
			while (p + 1 < c->len) {
				const char *star = memchr(c->src + p, '*', c->len - 1 - p);
				if (!star) {
					p = c->len;
					break;
				}
				p = (size_t)(star - c->src);
				if (c->src[p + 1] == '/') {
					p += 2;
					break;
				}
				p++;
			}
			continue;
		}
		break;
	}
	return p;
}

// Scan string literal ('...', "...", or `...`), optionally copying verbatim.
static void copy_string_or_template(tsx_ctx *c, tsx_sb *out);

// Forward declarations for recursive JSX <-> JS expression transformation.
static void transform_code(tsx_ctx *c, tsx_sb *out, char stop_ch, int brace_depth_stop);
static void parse_jsx_element(tsx_ctx *c, tsx_sb *out);

static void copy_string_or_template(tsx_ctx *c, tsx_sb *out) {
	char q = c->src[c->pos++];
	size_t run = c->pos - 1;
	int is_tpl = (q == '`');
	while (c->pos < c->len) {
		char ch = c->src[c->pos];
		if (ch == '\n') {
			c->line++;
			c->pos++;
			continue;
		}
		if (ch == '\\' && c->pos + 1 < c->len) {
			c->pos++;
			if (c->src[c->pos] == '\n') c->line++;
			c->pos++;
			continue;
		}
		if (is_tpl && ch == '$' && c->pos + 1 < c->len && c->src[c->pos + 1] == '{') {
			c->pos += 2;
			if (out) sb_append(out, c->src + run, c->pos - run);
			transform_code(c, out, '}', 1);
			if (c->pos < c->len && c->src[c->pos] == '}') {
				c->pos++;
				if (out) sb_putc(out, '}');
			}
			run = c->pos;
			continue;
		}
		c->pos++;
		if (ch == q) break;
	}
	if (out && c->pos > run) sb_append(out, c->src + run, c->pos - run);
}

static size_t prev_skip_ws_and_comments(const char *buf, size_t len) {
	size_t k = len;
	for (;;) {
		while (k > 0 && is_ws(buf[k - 1])) k--;
		if (k == 0) return 0;
		if (k >= 2 && buf[k - 2] == '*' && buf[k - 1] == '/') {
			size_t j = k - 2;
			while (j >= 2 && !(buf[j - 2] == '/' && buf[j - 1] == '*')) j--;
			if (j >= 2) {
				k = j - 2;
				continue;
			}
		}
		size_t ls = k;
		while (ls > 0 && buf[ls - 1] != '\n') ls--;
		size_t comment_pos = k;
		char in_str = 0;
		for (size_t p = ls; p < k; p++) {
			char ch = buf[p];
			if (in_str) {
				if (ch == '\\' && p + 1 < k) {
					p++;
				} else if (ch == in_str) {
					in_str = 0;
				}
				continue;
			}
			if (ch == '\'' || ch == '"' || ch == '`') {
				in_str = ch;
			} else if (ch == '/' && p + 1 < k && buf[p + 1] == '/') {
				comment_pos = p;
				break;
			} else if (ch == '/' && p + 1 < k && buf[p + 1] == '*') {
				p += 2;
				while (p + 1 < k && !(buf[p] == '*' && buf[p + 1] == '/')) p++;
				if (p + 1 < k) p++;
			}
		}
		if (comment_pos < k) {
			k = comment_pos;
			continue;
		}
		return k;
	}
}

static int prev_allows_expr(const tsx_sb *out) {
	size_t k = prev_skip_ws_and_comments(out->data, out->len);
	if (k == 0) return 1;
	char last = out->data[k - 1];
	if (last == '(' || last == '[' || last == '{' || last == ',' || last == ';' || last == ':' || last == '=' ||
	    last == '!' || last == '?' || last == '&' || last == '|' || last == '^' || last == '~' || last == '*' ||
	    last == '%' || last == '<' || last == '>') {
		return 1;
	}
	if (last == '+' || last == '-') {
		if (k >= 2 && out->data[k - 2] == last) return 0;
		return 1;
	}
	if (is_ident_cont(last)) {
		size_t start = k - 1;
		while (start > 0 && is_ident_cont(out->data[start - 1])) start--;
		const char *tok = out->data + start;
		size_t n = k - start;
		switch (n) {
		case 2:
			return memcmp(tok, "in", 2) == 0 || memcmp(tok, "of", 2) == 0 || memcmp(tok, "do", 2) == 0;
		case 3:
			return memcmp(tok, "new", 3) == 0;
		case 4:
			return memcmp(tok, "case", 4) == 0 || memcmp(tok, "void", 4) == 0 || memcmp(tok, "else", 4) == 0;
		case 5:
			return memcmp(tok, "throw", 5) == 0 || memcmp(tok, "yield", 5) == 0 || memcmp(tok, "await", 5) == 0 ||
			       memcmp(tok, "async", 5) == 0;
		case 6:
			return memcmp(tok, "return", 6) == 0 || memcmp(tok, "typeof", 6) == 0 || memcmp(tok, "delete", 6) == 0;
		case 7:
			return memcmp(tok, "default", 7) == 0;
		default:
			return 0;
		}
	}
	return 0;
}

// ---- Pragma scanner (@jsx, @jsxFrag, @jsxRuntime, @jsxImportSource) --------------------------

static void scan_pragmas(tsx_ctx *c) {
	size_t p = 0;
	while (p < c->len) {
		if (is_ws(c->src[p])) {
			p++;
			continue;
		}
		if (c->src[p] == '/' && p + 1 < c->len && (c->src[p + 1] == '/' || c->src[p + 1] == '*')) {
			int block = (c->src[p + 1] == '*');
			size_t start = p + 2;
			p += 2;
			if (block) {
				while (p + 1 < c->len && !(c->src[p] == '*' && c->src[p + 1] == '/')) p++;
				size_t end = p;
				if (p + 1 < c->len) p += 2;
				for (size_t i = start; i < end; i++) {
					if (c->src[i] == '@') {
						size_t k = i + 1;
						while (k < end && is_ident_cont(c->src[k])) k++;
						const char *pname = c->src + i + 1;
						size_t plen = k - (i + 1);
						while (k < end && (c->src[k] == ' ' || c->src[k] == '\t')) k++;
						size_t vs = k;
						while (k < end && !is_ws(c->src[k]) && c->src[k] != '*') k++;
						size_t vlen = k - vs;
						if (vlen > 0) {
							if (tok_eq(pname, plen, "jsx") && vlen < sizeof(c->jsx_pragma)) {
								memcpy(c->jsx_pragma, c->src + vs, vlen);
								c->jsx_pragma[vlen] = '\0';
								c->classic_runtime = 1;
							} else if (tok_eq(pname, plen, "jsxFrag") && vlen < sizeof(c->frag_pragma)) {
								memcpy(c->frag_pragma, c->src + vs, vlen);
								c->frag_pragma[vlen] = '\0';
							} else if (tok_eq(pname, plen, "jsxImportSource") && vlen < sizeof(c->jsx_source)) {
								memcpy(c->jsx_source, c->src + vs, vlen);
								c->jsx_source[vlen] = '\0';
							} else if (tok_eq(pname, plen, "jsxRuntime")) {
								if (tok_eq(c->src + vs, vlen, "classic")) {
									c->classic_runtime = 1;
								} else if (tok_eq(c->src + vs, vlen, "automatic")) {
									c->classic_runtime = 0;
								}
							}
						}
					}
				}
			} else {
				while (p < c->len && c->src[p] != '\n') p++;
			}
			continue;
		}
		break;
	}
}

// ---- TypeScript type-expression skipper ------------------------------------------------------

static void skip_balanced(tsx_ctx *c, char open_ch, char close_ch) {
	if (c->pos >= c->len || c->src[c->pos] != open_ch) return;
	int depth = 0;
	while (c->pos < c->len) {
		char ch = c->src[c->pos];
		if (ch == '\'' || ch == '"' || ch == '`') {
			copy_string_or_template(c, NULL);
			continue;
		}
		if (ch == '/' && c->pos + 1 < c->len && (c->src[c->pos + 1] == '/' || c->src[c->pos + 1] == '*')) {
			skip_ws_and_comments(c, NULL);
			continue;
		}
		if (ch == '\n') c->line++;
		c->pos++;
		if (ch == open_ch) {
			depth++;
		} else if (ch == close_ch) {
			depth--;
			if (depth <= 0) return;
		}
	}
}

// Skip a balanced `<...>` generic type list if valid; returns 1 if consumed, 0 if not a valid generic list.
static int try_skip_angle_type(tsx_ctx *c) {
	if (c->pos >= c->len || c->src[c->pos] != '<') return 0;
	size_t saved_pos = c->pos;
	int saved_line = c->line;
	int depth = 0;
	while (c->pos < c->len) {
		char ch = c->src[c->pos];
		if (ch == '\'' || ch == '"' || ch == '`') {
			copy_string_or_template(c, NULL);
			continue;
		}
		if (ch == '(') {
			skip_balanced(c, '(', ')');
			continue;
		}
		if (ch == '[') {
			skip_balanced(c, '[', ']');
			continue;
		}
		if (ch == '{') {
			skip_balanced(c, '{', '}');
			continue;
		}
		if (ch == ';') {
			c->pos = saved_pos;
			c->line = saved_line;
			return 0;
		}
		if (ch == '=' && c->pos + 1 < c->len && c->src[c->pos + 1] == '>') {
			// Arrow function type inside generic: `<T extends (x: number) => void>`
			c->pos += 2;
			continue;
		}
		if (ch == '\n') c->line++;
		c->pos++;
		if (ch == '<') {
			depth++;
		} else if (ch == '>') {
			depth--;
			if (depth <= 0) return 1;
		}
	}
	c->pos = saved_pos;
	c->line = saved_line;
	return 0;
}

// Check if `<...>` at current position is a TS generic arrow function parameter list
// (e.g. `<T extends U>(x: T) => ...`, `<T,>(x: T) => ...`, `<T, U>(...)`, `<const T>(...)`).
static int is_ts_generic_arrow(const tsx_ctx *c, size_t start) {
	if (!c->is_ts || start >= c->len || c->src[start] != '<') return 0;
	size_t p = start + 1;
	int depth = 1;
	int saw_ts_hint = 0;
	while (p < c->len && depth > 0) {
		char ch = c->src[p];
		if (ch == '\'' || ch == '"' || ch == '`') return 0;
		if (ch == ';') return 0;
		if (ch == '/' && p + 1 < c->len && c->src[p + 1] == '>') return 0; // self-closing JSX
		if (ch == '<') {
			depth++;
		} else if (ch == '>') {
			if (p > start && c->src[p - 1] == '=') {
				// `=>` inside type constraint
				p++;
				continue;
			}
			depth--;
			if (depth == 0) {
				p++;
				break;
			}
		} else if (depth == 1) {
			if (ch == ',' || ch == '=') saw_ts_hint = 1;
			if (is_ident_start(ch)) {
				size_t s = p;
				while (p < c->len && is_ident_cont(c->src[p])) p++;
				if (tok_eq(c->src + s, p - s, "extends") || tok_eq(c->src + s, p - s, "const")) saw_ts_hint = 1;
				continue;
			}
		}
		p++;
	}
	if (depth != 0) return 0;
	p = peek_ws(c, p);
	if (p < c->len && c->src[p] == '(' && (saw_ts_hint || !c->is_jsx)) return 1;
	return 0;
}

// Fast lightweight probe copy: avoids copying 8.5 KiB of components/ctor_props/string buffers.
static inline void tsx_probe_init(tsx_ctx *probe, const tsx_ctx *c, size_t pos) {
	probe->src = c->src;
	probe->len = c->len;
	probe->pos = pos;
	probe->line = c->line;
	probe->is_ts = c->is_ts;
	probe->is_jsx = c->is_jsx;
	probe->dev_mode = 0;
	probe->classic_runtime = c->classic_runtime;
	probe->ctor_prop_count = 0;
	probe->comp_count = 0;
	probe->err = NULL;
	probe->err_cap = 0;
	probe->failed = c->failed;
}

// Check if `<...>` immediately after an identifier/member expression is a TS generic call
// or instantiation (`useState<number | null>(null)`, `new Map<string, number>()`).
static int is_ts_generic_call(const tsx_ctx *c, size_t start) {
	if (!c->is_ts || start >= c->len || c->src[start] != '<') return 0;
	tsx_ctx probe;
	tsx_probe_init(&probe, c, start);
	if (!try_skip_angle_type(&probe)) return 0;
	size_t after = peek_ws(&probe, probe.pos);
	if (after < c->len && (c->src[after] == '(' || c->src[after] == '`')) return 1;
	return 0;
}

// Skip a TypeScript type annotation starting AFTER `:` or `as` or `satisfies`.
// Stops before `,`, `)`, `]`, `}`, `;`, `=`, `{` (for function body), `=>`, or newline when complete.
static void skip_ts_type_ex(tsx_ctx *c, int stop_at_brace, int stop_at_eq, int stop_at_arrow) {
	int paren = 0, brack = 0, angle = 0;
	int expect_atom = 1;
	int saw_extends = 0;
	int cond_depth = 0;
	while (c->pos < c->len) {
		size_t before = c->pos;
		skip_ws_and_comments(c, NULL);
		if (c->pos >= c->len) break;
		char ch = c->src[c->pos];

		if (paren == 0 && brack == 0 && angle == 0) {
			if (ch == ',' || ch == ')' || ch == ']' || ch == '}' || ch == ';') break;
			if (stop_at_eq && ch == '=' && (c->pos + 1 >= c->len || c->src[c->pos + 1] != '>')) break;
			if (stop_at_brace && ch == '{' && !expect_atom) break;
			if (ch == '=' && c->pos + 1 < c->len && c->src[c->pos + 1] == '>') {
				if (expect_atom) {
					c->pos += 2;
					expect_atom = 1;
					continue;
				}
				// Could be a function type return `(a: number) => void` vs arrow function body `): void => {`
				if (stop_at_arrow) {
					c->pos = before;
					break;
				}
				c->pos += 2;
				expect_atom = 1;
				continue;
			}
			// Conditional type `?` / `:` at depth 0 only applies after `extends`
			if (ch == '?') {
				if (!expect_atom && saw_extends > 0) {
					saw_extends--;
					cond_depth++;
					c->pos++;
					expect_atom = 1;
					continue;
				}
				c->pos = before;
				break;
			}
			if (ch == ':') {
				if (!expect_atom && cond_depth > 0) {
					cond_depth--;
					c->pos++;
					expect_atom = 1;
					continue;
				}
				c->pos = before;
				break;
			}
			// If we already parsed a type atom and see a non-continuation token, stop.
			if (!expect_atom && ch != '|' && ch != '&' && ch != '.' && ch != '[' && ch != '<') {
				if (is_ident_start(ch)) {
					size_t s = c->pos;
					size_t e = s;
					while (e < c->len && is_ident_cont(c->src[e])) e++;
					// `is`, `extends`
					if (tok_eq(c->src + s, e - s, "is")) {
						c->pos = e;
						expect_atom = 1;
						continue;
					}
					if (tok_eq(c->src + s, e - s, "extends")) {
						c->pos = e;
						saw_extends++;
						expect_atom = 1;
						continue;
					}
				}
				c->pos = before;
				break;
			}
		}

		if (ch == '=' && c->pos + 1 < c->len && c->src[c->pos + 1] == '>') {
			c->pos += 2;
			expect_atom = 1;
			continue;
		}
		if (ch == '\'' || ch == '"' || ch == '`') {
			copy_string_or_template(c, NULL);
			expect_atom = 0;
			continue;
		}
		if (ch == '{') {
			skip_balanced(c, '{', '}');
			expect_atom = 0;
			continue;
		}
		if (ch == '(') {
			paren++;
			c->pos++;
			expect_atom = 1;
			continue;
		}
		if (ch == ')') {
			if (paren == 0) break;
			paren--;
			c->pos++;
			expect_atom = 0;
			continue;
		}
		if (ch == '[') {
			brack++;
			c->pos++;
			expect_atom = 1;
			continue;
		}
		if (ch == ']') {
			if (brack == 0) break;
			brack--;
			c->pos++;
			expect_atom = 0;
			continue;
		}
		if (ch == '<') {
			angle++;
			c->pos++;
			expect_atom = 1;
			continue;
		}
		if (ch == '>') {
			if (angle == 0) break;
			angle--;
			c->pos++;
			expect_atom = 0;
			continue;
		}
		if (ch == '|' || ch == '&' || ch == '?' || ch == ':' || ch == '.') {
			c->pos++;
			expect_atom = 1;
			continue;
		}
		if (is_ident_start(ch)) {
			size_t s = c->pos;
			while (c->pos < c->len && is_ident_cont(c->src[c->pos])) c->pos++;
			size_t n = c->pos - s;
			if (tok_eq(c->src + s, n, "keyof") || tok_eq(c->src + s, n, "typeof") ||
			    tok_eq(c->src + s, n, "readonly") || tok_eq(c->src + s, n, "infer") ||
			    tok_eq(c->src + s, n, "unique") || tok_eq(c->src + s, n, "asserts") || tok_eq(c->src + s, n, "new") ||
			    tok_eq(c->src + s, n, "abstract") || tok_eq(c->src + s, n, "import")) {
				expect_atom = 1;
			} else {
				expect_atom = 0;
			}
			continue;
		}
		if (is_digit(ch) || ch == '-') {
			c->pos++;
			while (c->pos < c->len && (is_ident_cont(c->src[c->pos]) || c->src[c->pos] == '.')) c->pos++;
			expect_atom = 0;
			continue;
		}
		c->pos++;
		expect_atom = 0;
	}
}

static void skip_ts_type(tsx_ctx *c, int stop_at_brace, int stop_at_eq) {
	skip_ts_type_ex(c, stop_at_brace, stop_at_eq, stop_at_brace);
}

// ---- TypeScript statement handlers (import type, type/interface, enum, namespace) ------------

static void handle_import(tsx_ctx *c, tsx_sb *out, size_t kw_start) {
	size_t p = peek_ws(c, c->pos);
	// Dynamic `import(...)` or `import.meta`: not an import declaration.
	if (p < c->len && (c->src[p] == '(' || c->src[p] == '.')) {
		sb_append(out, c->src + kw_start, c->pos - kw_start);
		return;
	}
	// `import type ...` -> strip entire import statement (including multiline `{ ... } from '...'`)
	if (c->is_ts && p < c->len && is_ident_start(c->src[p])) {
		size_t e = p;
		while (e < c->len && is_ident_cont(c->src[e])) e++;
		if (tok_eq(c->src + p, e - p, "type")) {
			size_t after = peek_ws(c, e);
			// Distinguish `import type { ... }` / `import type Foo from` from `import type from '...'`
			if (after < c->len && (c->src[after] == '{' || c->src[after] == '*' || is_ident_start(c->src[after]))) {
				// Verify it's not `import type from '...'`
				size_t e2 = after;
				while (e2 < c->len && is_ident_cont(c->src[e2])) e2++;
				if (!tok_eq(c->src + after, e2 - after, "from")) {
					c->pos = after;
					if (c->src[c->pos] == '{') {
						skip_balanced(c, '{', '}');
						skip_ws_and_comments(c, NULL);
					}
					while (c->pos < c->len && c->src[c->pos] != ';') {
						if (c->src[c->pos] == '{') {
							skip_balanced(c, '{', '}');
							continue;
						}
						if (c->src[c->pos] == '\'' || c->src[c->pos] == '"') {
							copy_string_or_template(c, NULL);
							// Module specifier string ends the import statement
							size_t semi = peek_ws(c, c->pos);
							if (semi < c->len && c->src[semi] == ';') c->pos = semi + 1;
							return;
						}
						if (c->src[c->pos] == '\n') c->line++;
						c->pos++;
					}
					if (c->pos < c->len && c->src[c->pos] == ';') c->pos++;
					return;
				}
			}
		}
	}

	// Filter inline `type` specifiers inside `import { a, type B, type C as D } from '...'`
	if (c->is_ts) {
		size_t brace = p;
		int found_brace = 0;
		while (brace < c->len && c->src[brace] != ';' && c->src[brace] != '\n' && c->src[brace] != '\'' &&
		       c->src[brace] != '"') {
			if (c->src[brace] == '{') {
				found_brace = 1;
				break;
			}
			brace++;
		}
		if (found_brace) {
			// Check if any `type ` specifier exists inside `{ ... }`
			size_t close_b = brace + 1;
			while (close_b < c->len && c->src[close_b] != '}') close_b++;
			if (close_b < c->len) {
				tsx_sb filtered;
				sb_init(&filtered, 128);
				int kept = 0;
				size_t q = brace + 1;
				while (q < close_b) {
					while (q < close_b && (is_ws(c->src[q]) || c->src[q] == ',')) q++;
					if (q >= close_b) break;
					size_t item_s = q;
					while (q < close_b && c->src[q] != ',') q++;
					size_t item_e = q;
					while (item_e > item_s && is_ws(c->src[item_e - 1])) item_e--;
					// Check leading `type `
					size_t ts = item_s;
					while (ts < item_e && is_ident_cont(c->src[ts])) ts++;
					if (tok_eq(c->src + item_s, ts - item_s, "type") && ts < item_e && is_ws(c->src[ts])) {
						continue; // drop type-only specifier
					}
					if (kept > 0) sb_puts(&filtered, ", ");
					sb_append(&filtered, c->src + item_s, item_e - item_s);
					kept++;
				}
				// Check whether there is a default import before `{`
				int has_default = 0;
				for (size_t k = p; k < brace; k++) {
					if (is_ident_start(c->src[k])) {
						has_default = 1;
						break;
					}
				}
				if (kept == 0 && !has_default) {
					// All specifiers were `type`; drop entire import statement.
					sb_free(&filtered);
					c->pos = close_b + 1;
					while (c->pos < c->len && c->src[c->pos] != ';' && c->src[c->pos] != '\n') {
						if (c->src[c->pos] == '\'' || c->src[c->pos] == '"') {
							copy_string_or_template(c, NULL);
						} else {
							c->pos++;
						}
					}
					if (c->pos < c->len && c->src[c->pos] == ';') c->pos++;
					return;
				}
				sb_append(out, c->src + kw_start, brace - kw_start);
				if (kept > 0) {
					sb_puts(out, "{ ");
					sb_append(out, filtered.data, filtered.len);
					sb_puts(out, " }");
				} else {
					// Trim trailing comma after default import
					while (out->len > 0 && (is_ws(out->data[out->len - 1]) || out->data[out->len - 1] == ',')) {
						out->len--;
						out->data[out->len] = '\0';
					}
				}
				sb_free(&filtered);
				c->pos = close_b + 1;
				return;
			}
		}
	}

	sb_append(out, c->src + kw_start, c->pos - kw_start);
}

static void handle_enum(tsx_ctx *c, tsx_sb *out, int is_export) {
	skip_ws_and_comments(c, NULL);
	size_t ns = c->pos;
	while (c->pos < c->len && is_ident_cont(c->src[c->pos])) c->pos++;
	size_t nlen = c->pos - ns;
	skip_ws_and_comments(c, NULL);
	if (nlen == 0 || c->pos >= c->len || c->src[c->pos] != '{') return;
	c->pos++; // consume '{'

	if (is_export) sb_puts(out, "export ");
	sb_puts(out, "var ");
	sb_append(out, c->src + ns, nlen);
	sb_puts(out, " = /* @__PURE__ */ ((_e) => { ");

	long long next_num = 0;
	int have_num = 1;
	while (c->pos < c->len) {
		skip_ws_and_comments(c, NULL);
		if (c->pos >= c->len) break;
		if (c->src[c->pos] == '}') {
			c->pos++;
			break;
		}
		if (c->src[c->pos] == ',') {
			c->pos++;
			continue;
		}
		size_t ks = c->pos;
		if (c->src[c->pos] == '"' || c->src[c->pos] == '\'') {
			copy_string_or_template(c, NULL);
		} else {
			while (c->pos < c->len && is_ident_cont(c->src[c->pos])) c->pos++;
		}
		size_t ke = c->pos;
		if (ke == ks) {
			c->pos++;
			continue;
		}
		// Strip quotes if member key was quoted
		const char *kptr = c->src + ks;
		size_t klen = ke - ks;
		if (klen >= 2 && (kptr[0] == '"' || kptr[0] == '\'')) {
			kptr++;
			klen -= 2;
		}
		skip_ws_and_comments(c, NULL);
		if (c->pos < c->len && c->src[c->pos] == '=') {
			c->pos++;
			skip_ws_and_comments(c, NULL);
			size_t vs = c->pos;
			int depth = 0;
			while (c->pos < c->len) {
				char ch = c->src[c->pos];
				if (ch == '\'' || ch == '"' || ch == '`') {
					copy_string_or_template(c, NULL);
					continue;
				}
				if (depth == 0 && (ch == ',' || ch == '}')) break;
				if (ch == '(' || ch == '[' || ch == '{') {
					depth++;
				} else if ((ch == ')' || ch == ']' || ch == '}') && depth > 0) {
					depth--;
				}
				c->pos++;
			}
			size_t ve = c->pos;
			while (ve > vs && is_ws(c->src[ve - 1])) ve--;
			if (ve > vs && (c->src[vs] == '"' || c->src[vs] == '\'' || c->src[vs] == '`')) {
				// String enum member (no reverse mapping)
				sb_puts(out, "_e[");
				sb_append_js_str(out, kptr, klen);
				sb_puts(out, "] = ");
				sb_append(out, c->src + vs, ve - vs);
				sb_puts(out, "; ");
				have_num = 0;
			} else {
				sb_puts(out, "_e[_e[");
				sb_append_js_str(out, kptr, klen);
				sb_puts(out, "] = ");
				sb_append(out, c->src + vs, ve - vs);
				sb_puts(out, "] = ");
				sb_append_js_str(out, kptr, klen);
				sb_puts(out, "; ");
				char numbuf[64];
				if (ve - vs < sizeof(numbuf)) {
					memcpy(numbuf, c->src + vs, ve - vs);
					numbuf[ve - vs] = '\0';
					char *endp = NULL;
					long long parsed = strtoll(numbuf, &endp, 0);
					if (endp && *endp == '\0') {
						next_num = parsed + 1;
						have_num = 1;
					} else {
						have_num = 0;
					}
				} else {
					have_num = 0;
				}
			}
		} else {
			char nbuf[32];
			int nn = snprintf(nbuf, sizeof(nbuf), "%lld", have_num ? next_num++ : 0LL);
			sb_puts(out, "_e[_e[");
			sb_append_js_str(out, kptr, klen);
			sb_puts(out, "] = ");
			sb_append(out, nbuf, nn > 0 ? (size_t)nn : 1);
			sb_puts(out, "] = ");
			sb_append_js_str(out, kptr, klen);
			sb_puts(out, "; ");
		}
	}
	sb_puts(out, "return _e; })({});");
}

static void handle_namespace(tsx_ctx *c, tsx_sb *out, int is_export) {
	skip_ws_and_comments(c, NULL);
	size_t ns = c->pos;
	while (c->pos < c->len && is_ident_cont(c->src[c->pos])) c->pos++;
	size_t nlen = c->pos - ns;
	skip_ws_and_comments(c, NULL);
	if (nlen == 0 || c->pos >= c->len || c->src[c->pos] != '{') return;
	c->pos++; // consume '{'

	tsx_sb body;
	sb_init(&body, 256);
	transform_code(c, &body, '}', 1);
	if (c->pos < c->len && c->src[c->pos] == '}') c->pos++;

	if (is_export) sb_puts(out, "export ");
	sb_puts(out, "var ");
	sb_append(out, c->src + ns, nlen);
	sb_puts(out, " = ((");
	sb_append(out, c->src + ns, nlen);
	sb_puts(out, ") => { ");

	// Rewrite `export const/let/var/function X` inside namespace body to attach `NS.X = X`.
	size_t p = 0;
	while (p < body.len) {
		if (is_ident_start(body.data[p])) {
			size_t s = p;
			while (p < body.len && is_ident_cont(body.data[p])) p++;
			if (tok_eq(body.data + s, p - s, "export")) {
				size_t q = p;
				while (q < body.len && is_ws(body.data[q])) q++;
				size_t kw_s = q;
				while (q < body.len && is_ident_cont(body.data[q])) q++;
				if (tok_eq(body.data + kw_s, q - kw_s, "const") || tok_eq(body.data + kw_s, q - kw_s, "let") ||
				    tok_eq(body.data + kw_s, q - kw_s, "var") || tok_eq(body.data + kw_s, q - kw_s, "function")) {
					size_t r = q;
					while (r < body.len && is_ws(body.data[r])) r++;
					size_t id_s = r;
					while (r < body.len && is_ident_cont(body.data[r])) r++;
					if (r > id_s) {
						sb_append(out, body.data + kw_s, r - kw_s);
						// Emit rest of statement until `;` or `}` at depth 0, then attach `NS.id = id;`
						int depth = 0;
						size_t stmt_p = r;
						while (stmt_p < body.len) {
							char ch = body.data[stmt_p++];
							sb_putc(out, ch);
							if (ch == '{' || ch == '(') {
								depth++;
							} else if (ch == '}' || ch == ')') {
								if (depth > 0) depth--;
								if (depth == 0 && ch == '}') break;
							} else if (depth == 0 && ch == ';') {
								break;
							}
						}
						sb_putc(out, ' ');
						sb_append(out, c->src + ns, nlen);
						sb_putc(out, '.');
						sb_append(out, body.data + id_s, r - id_s);
						sb_puts(out, " = ");
						sb_append(out, body.data + id_s, r - id_s);
						sb_puts(out, "; ");
						p = stmt_p;
						continue;
					}
				}
			}
			sb_append(out, body.data + s, p - s);
			continue;
		}
		sb_putc(out, body.data[p++]);
	}
	sb_puts(out, " return ");
	sb_append(out, c->src + ns, nlen);
	sb_puts(out, "; })({});");
	sb_free(&body);
}

// ---- JSX Parser & Codegen --------------------------------------------------------------------

static void decode_jsx_text(tsx_sb *out, const char *raw, size_t len) {
	if (len == 0) return;
	// Fast path: single-line text with no HTML entities -> zero temp buffers.
	if (!memchr(raw, '\n', len) && !memchr(raw, '\r', len) && !memchr(raw, '&', len)) {
		sb_append_js_str(out, raw, len);
		return;
	}
	// React-spec JSX text whitespace normalization:
	// trim blank leading/trailing lines and collapse multiline indentation to single spaces.
	char clean_stack[256];
	tsx_sb clean;
	if (len + 16 <= sizeof(clean_stack)) {
		sb_init_buf(&clean, clean_stack, sizeof(clean_stack));
	} else {
		sb_init(&clean, len + 16);
	}
	if (!memchr(raw, '\n', len) && !memchr(raw, '\r', len)) {
		sb_append(&clean, raw, len);
	} else {
		size_t i = 0;
		int line_idx = 0;
		while (i < len) {
			size_t ls = i;
			while (i < len && raw[i] != '\n' && raw[i] != '\r') i++;
			size_t le = i;
			if (i < len && raw[i] == '\r') i++;
			if (i < len && raw[i] == '\n') i++;
			size_t ts = ls;
			size_t te = le;
			if (line_idx > 0) {
				while (ts < te && (raw[ts] == ' ' || raw[ts] == '\t')) ts++;
			}
			if (i < len) {
				while (te > ts && (raw[te - 1] == ' ' || raw[te - 1] == '\t')) te--;
			} else {
				// Last line: trim leading whitespace too if it's purely trailing indentation
				size_t chk = ts;
				while (chk < te && (raw[chk] == ' ' || raw[chk] == '\t')) chk++;
				if (chk == te) ts = te;
			}
			if (line_idx == 0) {
				size_t chk = ts;
				while (chk < te && (raw[chk] == ' ' || raw[chk] == '\t')) chk++;
				if (chk == te) ts = te;
			}
			if (te > ts) {
				if (clean.len > 0) sb_putc(&clean, ' ');
				sb_append(&clean, raw + ts, te - ts);
			}
			line_idx++;
		}
	}

	if (clean.len == 0) {
		sb_free(&clean);
		return;
	}
	if (!memchr(clean.data, '&', clean.len)) {
		sb_append_js_str(out, clean.data, clean.len);
		sb_free(&clean);
		return;
	}

	// Decode basic HTML entities (&amp;, &lt;, &gt;, &quot;, &apos;, &nbsp;)
	char dec_stack[256];
	tsx_sb decoded;
	if (clean.len + 16 <= sizeof(dec_stack)) {
		sb_init_buf(&decoded, dec_stack, sizeof(dec_stack));
	} else {
		sb_init(&decoded, clean.len + 16);
	}
	size_t i = 0;
	while (i < clean.len) {
		const char *amp = memchr(clean.data + i, '&', clean.len - i);
		if (!amp) {
			sb_append(&decoded, clean.data + i, clean.len - i);
			break;
		}
		size_t ai = (size_t)(amp - clean.data);
		if (ai > i) sb_append(&decoded, clean.data + i, ai - i);
		i = ai;
		size_t semi = i + 1;
		while (semi < clean.len && semi - i <= 10 && clean.data[semi] != ';' && clean.data[semi] != '&') semi++;
		if (semi < clean.len && clean.data[semi] == ';') {
			const char *ent = clean.data + i + 1;
			size_t elen = semi - (i + 1);
			if (tok_eq(ent, elen, "amp")) {
				sb_putc(&decoded, '&');
				i = semi + 1;
				continue;
			}
			if (tok_eq(ent, elen, "lt")) {
				sb_putc(&decoded, '<');
				i = semi + 1;
				continue;
			}
			if (tok_eq(ent, elen, "gt")) {
				sb_putc(&decoded, '>');
				i = semi + 1;
				continue;
			}
			if (tok_eq(ent, elen, "quot")) {
				sb_putc(&decoded, '"');
				i = semi + 1;
				continue;
			}
			if (tok_eq(ent, elen, "apos")) {
				sb_putc(&decoded, '\'');
				i = semi + 1;
				continue;
			}
			if (tok_eq(ent, elen, "nbsp")) {
				sb_append(&decoded, "\xc2\xa0", 2);
				i = semi + 1;
				continue;
			}
		}
		sb_putc(&decoded, clean.data[i++]);
	}

	if (decoded.len > 0) sb_append_js_str(out, decoded.data, decoded.len);
	sb_free(&clean);
	sb_free(&decoded);
}

static void emit_jsx_attr_key(tsx_sb *props, const char *name, size_t n) {
	int needs_quote = 0;
	for (size_t i = 0; i < n; i++) {
		if (!is_ident_cont(name[i]) || (i == 0 && !is_ident_start(name[i]))) {
			needs_quote = 1;
			break;
		}
	}
	if (needs_quote) {
		sb_append_js_str(props, name, n);
	} else {
		sb_append(props, name, n);
	}
}

static int is_jsx_tag_start(const tsx_ctx *c, size_t p) {
	if (!c->is_jsx || p >= c->len || c->src[p] != '<') return 0;
	if (p + 1 >= c->len) return 0;
	char next = c->src[p + 1];
	if (next == '>') return 1; // Fragment <>
	if (is_ident_start(next)) return 1;
	return 0;
}

static void parse_jsx_element(tsx_ctx *c, tsx_sb *out) {
	int start_line = c->line;
	c->pos++; // consume '<'

	int is_fragment = 0;
	char tag[256] = "";
	size_t tag_len = 0;

	if (c->pos < c->len && c->src[c->pos] == '>') {
		is_fragment = 1;
		c->pos++; // consume '>'
	} else {
		size_t ts = c->pos;
		while (c->pos < c->len && (is_jsx_ident_cont(c->src[c->pos]) || c->src[c->pos] == '.')) c->pos++;
		tag_len = c->pos - ts;
		if (tag_len == 0 || tag_len >= sizeof(tag)) {
			tsx_error(c, "line %d: invalid JSX tag name", start_line);
			return;
		}
		memcpy(tag, c->src + ts, tag_len);
		tag[tag_len] = '\0';
		// Strip TypeScript generic type arguments on JSX elements: `<Select<V> ... />`
		if (c->is_ts && c->pos < c->len && c->src[c->pos] == '<') {
			(void)try_skip_angle_type(c);
		}
	}

	char props_stack[256];
	tsx_sb props;
	sb_init_buf(&props, props_stack, sizeof(props_stack));
	int prop_count = 0;
	char key_stack[96];
	tsx_sb key_expr;
	sb_init_buf(&key_expr, key_stack, sizeof(key_stack));
	int has_key = 0;
	int self_closing = 0;

	if (!is_fragment) {
		while (c->pos < c->len) {
			skip_ws_and_comments(c, NULL);
			if (c->pos >= c->len) break;
			if (c->src[c->pos] == '/' && c->pos + 1 < c->len && c->src[c->pos + 1] == '>') {
				self_closing = 1;
				c->pos += 2;
				break;
			}
			if (c->src[c->pos] == '>') {
				c->pos++;
				break;
			}
			// Spread attribute `{...expr}`
			if (c->src[c->pos] == '{') {
				c->pos++;
				skip_ws_and_comments(c, NULL);
				char expr_stack[128];
				tsx_sb expr;
				sb_init_buf(&expr, expr_stack, sizeof(expr_stack));
				transform_code(c, &expr, '}', 1);
				if (c->pos < c->len && c->src[c->pos] == '}') c->pos++;
				if (prop_count > 0) sb_puts(&props, ", ");
				sb_append(&props, expr.data, expr.len);
				prop_count++;
				sb_free(&expr);
				continue;
			}
			// Named attribute
			size_t as = c->pos;
			while (c->pos < c->len && is_jsx_ident_cont(c->src[c->pos])) c->pos++;
			size_t alen = c->pos - as;
			if (alen == 0) {
				c->pos++;
				continue;
			}
			const char *aname = c->src + as;
			skip_ws_and_comments(c, NULL);

			char val_stack[128];
			tsx_sb val;
			sb_init_buf(&val, val_stack, sizeof(val_stack));
			if (c->pos < c->len && c->src[c->pos] == '=') {
				c->pos++;
				skip_ws_and_comments(c, NULL);
				if (c->pos < c->len && (c->src[c->pos] == '"' || c->src[c->pos] == '\'')) {
					copy_string_or_template(c, &val);
				} else if (c->pos < c->len && c->src[c->pos] == '{') {
					c->pos++;
					transform_code(c, &val, '}', 1);
					if (c->pos < c->len && c->src[c->pos] == '}') c->pos++;
				} else if (c->pos < c->len && c->src[c->pos] == '<') {
					parse_jsx_element(c, &val);
				}
			} else {
				sb_append(&val, "true", 4);
			}

			if (!c->classic_runtime && alen == 3 && memcmp(aname, "key", 3) == 0) {
				key_expr.len = 0;
				sb_append(&key_expr, val.data, val.len);
				has_key = 1;
			} else {
				if (prop_count > 0) sb_append(&props, ", ", 2);
				emit_jsx_attr_key(&props, aname, alen);
				sb_append(&props, ": ", 2);
				sb_append(&props, val.data, val.len);
				prop_count++;
			}
			sb_free(&val);
		}
	}

	// Parse children until closing `</tag>` or `</>` (inline array avoids malloc for <= 8 children)
	tsx_sb inline_children[8];
	tsx_sb *children = inline_children;
	size_t child_count = 0, child_cap = 8;

	if (!self_closing) {
		while (c->pos < c->len && !c->failed) {
			if (c->src[c->pos] == '<' && c->pos + 1 < c->len && c->src[c->pos + 1] == '/') {
				c->pos += 2;
				while (c->pos < c->len && c->src[c->pos] != '>') {
					if (c->src[c->pos] == '\n') c->line++;
					c->pos++;
				}
				if (c->pos < c->len) c->pos++; // consume '>'
				break;
			}
			if (c->src[c->pos] == '<') {
				tsx_sb ch;
				sb_init(&ch, 128);
				parse_jsx_element(c, &ch);
				if (child_count == child_cap) {
					size_t ncap = child_cap * 2;
					tsx_sb *na;
					if (children == inline_children) {
						na = malloc(ncap * sizeof(*children));
						if (na) memcpy(na, inline_children, child_count * sizeof(*children));
					} else {
						na = realloc(children, ncap * sizeof(*children));
					}
					if (!na) {
						sb_free(&ch);
						break;
					}
					children = na;
					child_cap = ncap;
				}
				children[child_count++] = ch;
				continue;
			}
			if (c->src[c->pos] == '{') {
				c->pos++;
				tsx_sb expr;
				sb_init(&expr, 128);
				transform_code(c, &expr, '}', 1);
				if (c->pos < c->len && c->src[c->pos] == '}') c->pos++;
				// Ignore empty expression / comment-only `{/* ... */}`
				size_t p = 0;
				while (p < expr.len && is_ws(expr.data[p])) p++;
				if (p < expr.len) {
					if (child_count == child_cap) {
						size_t ncap = child_cap * 2;
						tsx_sb *na;
						if (children == inline_children) {
							na = malloc(ncap * sizeof(*children));
							if (na) memcpy(na, inline_children, child_count * sizeof(*children));
						} else {
							na = realloc(children, ncap * sizeof(*children));
						}
						if (!na) {
							sb_free(&expr);
							break;
						}
						children = na;
						child_cap = ncap;
					}
					children[child_count++] = expr;
				} else {
					sb_free(&expr);
				}
				continue;
			}
			// Raw JSX text child
			size_t ts = c->pos;
			while (c->pos < c->len && c->src[c->pos] != '<' && c->src[c->pos] != '{') {
				if (c->src[c->pos] == '\n') c->line++;
				c->pos++;
			}
			tsx_sb txt;
			sb_init(&txt, (c->pos - ts) + 16);
			decode_jsx_text(&txt, c->src + ts, c->pos - ts);
			if (txt.len > 0) {
				if (child_count == child_cap) {
					size_t ncap = child_cap * 2;
					tsx_sb *na;
					if (children == inline_children) {
						na = malloc(ncap * sizeof(*children));
						if (na) memcpy(na, inline_children, child_count * sizeof(*children));
					} else {
						na = realloc(children, ncap * sizeof(*children));
					}
					if (!na) {
						sb_free(&txt);
						break;
					}
					children = na;
					child_cap = ncap;
				}
				children[child_count++] = txt;
			} else {
				sb_free(&txt);
			}
		}
	}

	// Emit tag type expression (string for intrinsic lowercase/namespaced tags, ident for Component/Member)
	char type_stack[128];
	tsx_sb type_expr;
	sb_init_buf(&type_expr, type_stack, sizeof(type_stack));
	if (is_fragment) {
		if (c->classic_runtime) {
			sb_puts(&type_expr, c->frag_pragma);
		} else {
			c->used_frag = 1;
			sb_puts(&type_expr, "_Fragment");
		}
	} else {
		int is_component = is_upper(tag[0]) || (strchr(tag, '.') != NULL && strchr(tag, ':') == NULL);
		if (is_component) {
			sb_append(&type_expr, tag, tag_len);
		} else {
			sb_append_js_str(&type_expr, tag, tag_len);
		}
	}

	if (c->classic_runtime) {
		sb_puts(out, c->jsx_pragma);
		sb_putc(out, '(');
		sb_append(out, type_expr.data, type_expr.len);
		sb_puts(out, ", ");
		if (prop_count > 0) {
			sb_puts(out, "{ ");
			sb_append(out, props.data, props.len);
			sb_puts(out, " }");
		} else {
			sb_puts(out, "null");
		}
		for (size_t i = 0; i < child_count; i++) {
			sb_puts(out, ", ");
			sb_append(out, children[i].data, children[i].len);
		}
		sb_putc(out, ')');
	} else {
		// Automatic runtime (`_jsx` / `_jsxs` or `_jsxDEV` in dev_mode)
		int is_static_multi = (child_count > 1);
		if (c->dev_mode) {
			c->used_jsxdev = 1;
			sb_puts(out, "_jsxDEV(");
		} else if (is_static_multi) {
			c->used_jsxs = 1;
			sb_puts(out, "_jsxs(");
		} else {
			c->used_jsx = 1;
			sb_puts(out, "_jsx(");
		}
		sb_append(out, type_expr.data, type_expr.len);
		sb_puts(out, ", {");
		if (prop_count > 0) {
			sb_putc(out, ' ');
			sb_append(out, props.data, props.len);
		}
		if (child_count == 1) {
			if (prop_count > 0) {
				sb_puts(out, ", ");
			} else {
				sb_putc(out, ' ');
			}
			sb_puts(out, "children: ");
			sb_append(out, children[0].data, children[0].len);
		} else if (child_count > 1) {
			if (prop_count > 0) {
				sb_puts(out, ", ");
			} else {
				sb_putc(out, ' ');
			}
			sb_puts(out, "children: [");
			for (size_t i = 0; i < child_count; i++) {
				if (i > 0) sb_puts(out, ", ");
				sb_append(out, children[i].data, children[i].len);
			}
			sb_putc(out, ']');
		}
		if (prop_count > 0 || child_count > 0) sb_putc(out, ' ');
		sb_putc(out, '}');
		if (c->dev_mode) {
			sb_puts(out, ", ");
			if (has_key) {
				sb_append(out, key_expr.data, key_expr.len);
			} else {
				sb_puts(out, "void 0");
			}
			sb_puts(out, is_static_multi ? ", true, { fileName: " : ", false, { fileName: ");
			sb_append_js_str(out, c->filename, strlen(c->filename));
			char lbuf[48];
			int ln = snprintf(lbuf, sizeof(lbuf), ", lineNumber: %d }, this)", start_line);
			sb_append(out, lbuf, ln > 0 ? (size_t)ln : 0);
		} else {
			if (has_key) {
				sb_puts(out, ", ");
				sb_append(out, key_expr.data, key_expr.len);
			}
			sb_putc(out, ')');
		}
	}

	sb_free(&type_expr);
	sb_free(&props);
	sb_free(&key_expr);
	for (size_t i = 0; i < child_count; i++) sb_free(&children[i]);
	if (children != inline_children) free(children);
}

// ---- Main recursive JS/TS/JSX transformer ----------------------------------------------------

static void transform_param_list_ex(tsx_ctx *c, tsx_sb *out, int is_ctor, int is_arrow) {
	// c->pos is right at '('
	sb_putc(out, c->src[c->pos++]);
	int depth = 1;
	int at_param_start = 1;
	while (c->pos < c->len && depth > 0) {
		skip_ws_and_comments(c, out);
		if (c->pos >= c->len) break;
		char ch = c->src[c->pos];
		if (ch == ')') {
			depth--;
			sb_putc(out, c->src[c->pos++]);
			break;
		}
		if (ch == ',') {
			sb_putc(out, c->src[c->pos++]);
			at_param_start = 1;
			continue;
		}
		// Strip TS parameter decorators (`@inject`) and visibility/readonly modifiers
		if (c->is_ts && at_param_start && depth == 1) {
			int is_param_prop = 0;
			for (;;) {
				skip_ws_and_comments(c, NULL);
				if (c->pos < c->len && is_ident_start(c->src[c->pos])) {
					size_t s = c->pos;
					size_t e = s;
					while (e < c->len && is_ident_cont(c->src[e])) e++;
					if (tok_eq(c->src + s, e - s, "public") || tok_eq(c->src + s, e - s, "private") ||
					    tok_eq(c->src + s, e - s, "protected") || tok_eq(c->src + s, e - s, "readonly") ||
					    tok_eq(c->src + s, e - s, "override")) {
						size_t nxt = peek_ws(c, e);
						if (nxt < c->len && is_ident_start(c->src[nxt])) {
							c->pos = e;
							is_param_prop = 1;
							continue;
						}
					}
				}
				break;
			}
			// Record parameter property name for constructor body injection
			if (is_ctor && is_param_prop && c->pos < c->len && is_ident_start(c->src[c->pos])) {
				size_t ps = c->pos;
				size_t pe = ps;
				while (pe < c->len && is_ident_cont(c->src[pe])) pe++;
				if (pe - ps < 96 && c->ctor_prop_count < TSX_MAX_PARAM_PROPS) {
					memcpy(c->ctor_props[c->ctor_prop_count], c->src + ps, pe - ps);
					c->ctor_props[c->ctor_prop_count][pe - ps] = '\0';
					c->ctor_prop_count++;
				}
			}
			// Skip `this: SomeType` fake TS parameter
			if (c->pos < c->len && is_ident_start(c->src[c->pos])) {
				size_t s = c->pos;
				size_t e = s;
				while (e < c->len && is_ident_cont(c->src[e])) e++;
				if (tok_eq(c->src + s, e - s, "this")) {
					size_t nxt = peek_ws(c, e);
					if (nxt < c->len && c->src[nxt] == ':') {
						c->pos = nxt + 1;
						skip_ts_type(c, 0, 1);
						skip_ws_and_comments(c, NULL);
						if (c->pos < c->len && c->src[c->pos] == ',') c->pos++;
						continue;
					}
				}
			}
			at_param_start = 0;
		}
		if (c->is_ts && depth == 1 && ch == '?' && c->pos + 1 < c->len) {
			size_t nxt = peek_ws(c, c->pos + 1);
			if (nxt < c->len &&
			    (c->src[nxt] == ':' || c->src[nxt] == ',' || c->src[nxt] == ')' || c->src[nxt] == '=')) {
				c->pos++; // strip optional `?`
				continue;
			}
		}
		if (c->is_ts && depth == 1 && ch == ':') {
			c->pos++;
			skip_ts_type(c, 0, 1);
			continue;
		}
		if (ch == '=') {
			sb_putc(out, c->src[c->pos++]);
			// Default value expression (may contain JSX or TS `as`)
			while (c->pos < c->len) {
				char dch = c->src[c->pos];
				if (dch == ',' || dch == ')') break;
				if (dch == '(' || dch == '[' || dch == '{') {
					char close_c = (dch == '(') ? ')' : (dch == '[' ? ']' : '}');
					sb_putc(out, c->src[c->pos++]);
					transform_code(c, out, close_c, 1);
					if (c->pos < c->len && c->src[c->pos] == close_c) sb_putc(out, c->src[c->pos++]);
					continue;
				}
				if (dch == '\'' || dch == '"' || dch == '`') {
					copy_string_or_template(c, out);
					continue;
				}
				if (dch == '<' && c->is_ts && !prev_allows_expr(out) && is_ts_generic_call(c, c->pos)) {
					(void)try_skip_angle_type(c);
					continue;
				}
				if (dch == '<' && is_jsx_tag_start(c, c->pos) && prev_allows_expr(out)) {
					parse_jsx_element(c, out);
					continue;
				}
				if (c->is_ts && is_ident_start(dch)) {
					size_t ds = c->pos;
					size_t de = ds;
					while (de < c->len && is_ident_cont(c->src[de])) de++;
					if ((tok_eq(c->src + ds, de - ds, "as") || tok_eq(c->src + ds, de - ds, "satisfies")) &&
					    !prev_allows_expr(out)) {
						c->pos = de;
						skip_ts_type_ex(c, 1, 1, 0);
						continue;
					}
					sb_append(out, c->src + ds, de - ds);
					c->pos = de;
					continue;
				}
				sb_putc(out, c->src[c->pos++]);
			}
			continue;
		}
		if (ch == '(' || ch == '[' || ch == '{') {
			char close_c = (ch == '(') ? ')' : (ch == '[' ? ']' : '}');
			sb_putc(out, c->src[c->pos++]);
			transform_code(c, out, close_c, 1);
			if (c->pos < c->len && c->src[c->pos] == close_c) sb_putc(out, c->src[c->pos++]);
			continue;
		}
		if (ch == '\'' || ch == '"' || ch == '`') {
			copy_string_or_template(c, out);
			continue;
		}
		sb_putc(out, c->src[c->pos++]);
	}
	// Strip optional return type `: ReturnType` right after `)`
	if (c->is_ts) {
		size_t nxt = peek_ws(c, c->pos);
		if (nxt < c->len && c->src[nxt] == ':') {
			c->pos = nxt + 1;
			skip_ts_type_ex(c, 1, 1, is_arrow);
		}
	}
}

static void transform_param_list(tsx_ctx *c, tsx_sb *out, int is_ctor) {
	transform_param_list_ex(c, out, is_ctor, 0);
}

static void transform_code(tsx_ctx *c, tsx_sb *out, char stop_ch, int brace_depth_stop) {
	int nested = 0;
	int ternary_depth = 0;
	int brace_depth = 0;
	int expect_class_brace = 0;
	int class_depths[32];
	int class_depth_top = 0;

	while (c->pos < c->len && !c->failed) {
		char ch = c->src[c->pos];

		// Stop condition when recursing inside `{ ... }`, `( ... )`, `[ ... ]`
		if (stop_ch && nested == 0 && ch == stop_ch) return;

		if (is_ws(ch)) {
			size_t ws_s = c->pos;
			while (c->pos < c->len && is_ws(c->src[c->pos])) {
				if (c->src[c->pos] == '\n') c->line++;
				c->pos++;
			}
			if (out) sb_append(out, c->src + ws_s, c->pos - ws_s);
			continue;
		}
		if (ch == '/' && c->pos + 1 < c->len && (c->src[c->pos + 1] == '/' || c->src[c->pos + 1] == '*')) {
			skip_ws_and_comments(c, out);
			continue;
		}
		if (ch == '\'' || ch == '"' || ch == '`') {
			copy_string_or_template(c, out);
			continue;
		}
		// JS regex literal `/pattern/flags`
		if (ch == '/' && out && prev_allows_expr(out)) {
			size_t j = c->pos + 1;
			int in_class = 0, closed = 0;
			while (j < c->len && c->src[j] != '\n' && c->src[j] != '\r') {
				if (c->src[j] == '\\' && j + 1 < c->len) {
					j += 2;
					continue;
				}
				if (c->src[j] == '[') {
					in_class = 1;
				} else if (c->src[j] == ']') {
					in_class = 0;
				} else if (c->src[j] == '/' && !in_class) {
					closed = 1;
					j++;
					break;
				}
				j++;
			}
			if (closed) {
				while (j < c->len &&
				       ((c->src[j] >= 'a' && c->src[j] <= 'z') || (c->src[j] >= 'A' && c->src[j] <= 'Z'))) {
					j++;
				}
				sb_append(out, c->src + c->pos, j - c->pos);
				c->pos = j;
				continue;
			}
		}

		// Strip TypeScript decorators (`@decorator` / `@decorator(...)`)
		if (c->is_ts && ch == '@') {
			c->pos++;
			while (c->pos < c->len && (is_ident_cont(c->src[c->pos]) || c->src[c->pos] == '.')) c->pos++;
			size_t nxt = peek_ws(c, c->pos);
			if (nxt < c->len && c->src[nxt] == '(') {
				c->pos = nxt;
				skip_balanced(c, '(', ')');
			}
			continue;
		}

		// Handle `<` : TS generic arrow, TS generic call, JSX element, or `<` comparison
		if (ch == '<') {
			if ((!out || prev_allows_expr(out)) && is_ts_generic_arrow(c, c->pos)) {
				(void)try_skip_angle_type(c);
				skip_ws_and_comments(c, NULL);
				if (c->pos < c->len && c->src[c->pos] == '(') {
					transform_param_list_ex(c, out, 0, 1);
				}
				continue;
			}
			if (out && !prev_allows_expr(out) && is_ts_generic_call(c, c->pos)) {
				(void)try_skip_angle_type(c);
				continue;
			}
			if (c->is_jsx && out && prev_allows_expr(out) && is_jsx_tag_start(c, c->pos)) {
				parse_jsx_element(c, out);
				continue;
			}
			if (out) sb_putc(out, ch);
			c->pos++;
			continue;
		}

		// Track ternary `?` so `a ? b : c` is never confused with a TS type annotation `:`
		if (ch == '?') {
			// Nullish coalescing `??` / `??=` must consume both `?` so the second `?` does not bump ternary_depth
			if (c->pos + 1 < c->len && c->src[c->pos + 1] == '?') {
				if (out) sb_puts(out, "??");
				c->pos += 2;
				continue;
			}
			int at_class_member = (class_depth_top > 0 && brace_depth == class_depths[class_depth_top - 1]);
			// Optional parameter/property `foo?: Type`
			if (c->is_ts && out && !prev_allows_expr(out)) {
				size_t nxt = peek_ws(c, c->pos + 1);
				if (nxt < c->len && c->src[nxt] == ':') {
					// Only strip `?:` if it's a class field or parameter (not `a?.b` or `a ? b : c`)
					if (at_class_member) {
						c->pos = nxt + 1;
						skip_ts_type(c, 0, 1);
						continue;
					}
				}
			}
			if (c->pos + 1 < c->len && c->src[c->pos + 1] != '.' && c->src[c->pos + 1] != '?') {
				ternary_depth++;
			}
			if (out) sb_putc(out, ch);
			c->pos++;
			continue;
		}

		// Postfix non-null assertion `!` (e.g. `ref.current!.focus()`, `x!`)
		if (c->is_ts && ch == '!' && out && !prev_allows_expr(out) &&
		    (c->pos + 1 >= c->len || c->src[c->pos + 1] != '=')) {
			c->pos++;
			continue;
		}

		// Track `{` / `}` / `(` / `)` / `[` / `]`
		if (ch == '{') {
			if (out) sb_putc(out, ch);
			c->pos++;
			brace_depth++;
			if (expect_class_brace) {
				expect_class_brace = 0;
				if (class_depth_top < 32) class_depths[class_depth_top++] = brace_depth;
			}
			if (c->ctor_prop_count > 0 && out) {
				sb_putc(out, ' ');
				for (int i = 0; i < c->ctor_prop_count; i++) {
					sb_puts(out, "this.");
					sb_puts(out, c->ctor_props[i]);
					sb_puts(out, " = ");
					sb_puts(out, c->ctor_props[i]);
					sb_puts(out, "; ");
				}
				c->ctor_prop_count = 0;
			}
			if (stop_ch == '}') nested++;
			continue;
		}
		if (ch == '}') {
			if (stop_ch == '}' && nested > 0) nested--;
			if (class_depth_top > 0 && brace_depth == class_depths[class_depth_top - 1]) class_depth_top--;
			if (brace_depth > 0) brace_depth--;
			if (out) sb_putc(out, ch);
			c->pos++;
			continue;
		}
		if (ch == '(') {
			// Check if this is an arrow function parameter list `(...) =>` or `(...): Ret =>`
			if (c->is_ts && out && prev_allows_expr(out)) {
				tsx_ctx probe;
				tsx_probe_init(&probe, c, c->pos);
				skip_balanced(&probe, '(', ')');
				size_t nxt = peek_ws(&probe, probe.pos);
				int is_arrow = 0;
				if (nxt + 1 < c->len && c->src[nxt] == '=' && c->src[nxt + 1] == '>') {
					is_arrow = 1;
				} else if (nxt < c->len && c->src[nxt] == ':') {
					probe.pos = nxt + 1;
					skip_ts_type(&probe, 1, 1);
					size_t nxt2 = peek_ws(&probe, probe.pos);
					if (nxt2 + 1 < c->len && c->src[nxt2] == '=' && c->src[nxt2 + 1] == '>') is_arrow = 1;
				}
				if (is_arrow) {
					transform_param_list_ex(c, out, 0, 1);
					continue;
				}
			}
			if (stop_ch == ')') nested++;
			if (out) sb_putc(out, ch);
			c->pos++;
			continue;
		}
		if (ch == ')') {
			if (stop_ch == ')' && nested > 0) nested--;
			if (out) sb_putc(out, ch);
			c->pos++;
			continue;
		}
		if (ch == '[') {
			if (stop_ch == ']') nested++;
			if (out) sb_putc(out, ch);
			c->pos++;
			continue;
		}
		if (ch == ']') {
			if (stop_ch == ']' && nested > 0) nested--;
			if (out) sb_putc(out, ch);
			c->pos++;
			continue;
		}

		// TypeScript `:` on class fields (`count: number = 0;`)
		if (ch == ':') {
			int at_class_member = (class_depth_top > 0 && brace_depth == class_depths[class_depth_top - 1]);
			if (ternary_depth > 0) {
				ternary_depth--;
				if (out) sb_putc(out, ch);
				c->pos++;
				continue;
			}
			if (c->is_ts && at_class_member && out && !prev_allows_expr(out)) {
				c->pos++;
				skip_ts_type(c, 0, 1);
				continue;
			}
			if (out) sb_putc(out, ch);
			c->pos++;
			continue;
		}

		// Identifiers & keywords
		if (is_ident_start(ch)) {
			size_t ks = c->pos;
			while (c->pos < c->len && is_ident_cont(c->src[c->pos])) c->pos++;
			const char *kw = c->src + ks;
			size_t klen = c->pos - ks;

			// Track React hooks usage for Fast Refresh `$RefreshSig$`
			if (c->dev_mode && klen >= 3 && kw[0] == 'u' && kw[1] == 's' && kw[2] == 'e' &&
			    (klen == 3 || is_upper(kw[3]))) {
				size_t nxt = peek_ws(c, c->pos);
				if (nxt < c->len && (c->src[nxt] == '(' || c->src[nxt] == '<')) c->has_hooks = 1;
			}

			if (tok_eq(kw, klen, "import")) {
				if (out) handle_import(c, out, ks);
				continue;
			}

			// TypeScript `as Type` / `satisfies Type` (not property access `obj.as`)
			if (c->is_ts && (tok_eq(kw, klen, "as") || tok_eq(kw, klen, "satisfies")) && out &&
			    !(ks > 0 && c->src[ks - 1] == '.') && !prev_allows_expr(out)) {
				size_t nxt = peek_ws(c, c->pos);
				if (nxt < c->len && (is_ident_start(c->src[nxt]) || c->src[nxt] == '{' || c->src[nxt] == '[' ||
				                     c->src[nxt] == '(' || c->src[nxt] == '\'' || c->src[nxt] == '"' ||
				                     c->src[nxt] == '`' || c->src[nxt] == '|' || c->src[nxt] == '&')) {
					skip_ts_type_ex(c, 1, 1, 0);
					continue;
				}
			}

			// TypeScript `type Foo = ...;` / `interface Foo { ... }` / `declare ...`
			if (c->is_ts &&
			    (tok_eq(kw, klen, "type") || tok_eq(kw, klen, "interface") || tok_eq(kw, klen, "declare"))) {
				size_t nxt = peek_ws(c, c->pos);
				int is_decl = 0;
				if ((tok_eq(kw, klen, "interface") || tok_eq(kw, klen, "declare")) && nxt < c->len &&
				    is_ident_start(c->src[nxt])) {
					is_decl = 1;
				} else if (tok_eq(kw, klen, "type") && nxt < c->len && is_ident_start(c->src[nxt])) {
					// Distinguish `type Foo = ...` from `const type = ...` or `obj.type`
					int at_stmt_start = (!out || prev_allows_expr(out));
					if (!at_stmt_start) {
						size_t k = ks;
						int saw_nl = 0;
						while (k > 0 && is_ws(c->src[k - 1])) {
							if (c->src[k - 1] == '\n') saw_nl = 1;
							k--;
						}
						size_t k2 = prev_skip_ws_and_comments(c->src, ks);
						if (saw_nl && (k2 == 0 || c->src[k2 - 1] != '.')) at_stmt_start = 1;
					}
					if (at_stmt_start) {
						size_t e = nxt;
						while (e < c->len && is_ident_cont(c->src[e])) e++;
						size_t after = peek_ws(c, e);
						if (after < c->len && (c->src[after] == '=' || c->src[after] == '<')) is_decl = 1;
					}
				}
				if (is_decl) {
					if (tok_eq(kw, klen, "interface")) {
						while (c->pos < c->len && c->src[c->pos] != '{') c->pos++;
						if (c->pos < c->len) skip_balanced(c, '{', '}');
					} else if (tok_eq(kw, klen, "declare")) {
						skip_ws_and_comments(c, NULL);
						size_t dk = c->pos;
						while (c->pos < c->len && is_ident_cont(c->src[c->pos])) c->pos++;
						size_t dkl = c->pos - dk;
						if (tok_eq(c->src + dk, dkl, "const") || tok_eq(c->src + dk, dkl, "let") ||
						    tok_eq(c->src + dk, dkl, "var")) {
							skip_ws_and_comments(c, NULL);
							while (c->pos < c->len && is_ident_cont(c->src[c->pos])) c->pos++;
							size_t col = peek_ws(c, c->pos);
							if (col < c->len && c->src[col] == ':') {
								c->pos = col + 1;
								skip_ts_type_ex(c, 0, 0, 0);
							}
							if (c->pos < c->len && c->src[c->pos] == ';') c->pos++;
						} else {
							while (c->pos < c->len && c->src[c->pos] != ';' && c->src[c->pos] != '{') {
								if (c->src[c->pos] == '\n') c->line++;
								c->pos++;
							}
							if (c->pos < c->len && c->src[c->pos] == '{') {
								skip_balanced(c, '{', '}');
							} else if (c->pos < c->len && c->src[c->pos] == ';') {
								c->pos++;
							}
						}
					} else {
						// `type Foo<T = Default> = ...;`
						skip_ws_and_comments(c, NULL);
						while (c->pos < c->len && is_ident_cont(c->src[c->pos])) c->pos++;
						skip_ws_and_comments(c, NULL);
						if (c->pos < c->len && c->src[c->pos] == '<') (void)try_skip_angle_type(c);
						while (c->pos < c->len && c->src[c->pos] != '=') c->pos++;
						if (c->pos < c->len) {
							c->pos++;
							skip_ts_type_ex(c, 0, 0, 0);
							if (c->pos < c->len && c->src[c->pos] == ';') c->pos++;
						}
					}
					continue;
				}
			}

			// TypeScript `export type ...` / `export interface ...` / `export enum` / `export const enum` / `export
			// namespace`
			if (c->is_ts && tok_eq(kw, klen, "export")) {
				size_t nxt = peek_ws(c, c->pos);
				size_t e = nxt;
				while (e < c->len && is_ident_cont(c->src[e])) e++;
				if (tok_eq(c->src + nxt, e - nxt, "type")) {
					size_t after = peek_ws(c, e);
					if (after < c->len && c->src[after] == '{') {
						c->pos = after;
						skip_balanced(c, '{', '}');
						size_t f = peek_ws(c, c->pos);
						size_t fe = f;
						while (fe < c->len && is_ident_cont(c->src[fe])) fe++;
						if (tok_eq(c->src + f, fe - f, "from")) {
							c->pos = fe;
							skip_ws_and_comments(c, NULL);
							if (c->pos < c->len && (c->src[c->pos] == '\'' || c->src[c->pos] == '"')) {
								copy_string_or_template(c, NULL);
							}
						}
						if (c->pos < c->len && c->src[c->pos] == ';') c->pos++;
						continue;
					}
					// `export type Foo<T = Default> = ...;`
					c->pos = e;
					skip_ws_and_comments(c, NULL);
					while (c->pos < c->len && is_ident_cont(c->src[c->pos])) c->pos++;
					skip_ws_and_comments(c, NULL);
					if (c->pos < c->len && c->src[c->pos] == '<') (void)try_skip_angle_type(c);
					while (c->pos < c->len && c->src[c->pos] != '=') c->pos++;
					if (c->pos < c->len) {
						c->pos++;
						skip_ts_type_ex(c, 0, 0, 0);
						if (c->pos < c->len && c->src[c->pos] == ';') c->pos++;
					}
					continue;
				}
				if (tok_eq(c->src + nxt, e - nxt, "interface")) {
					c->pos = e;
					while (c->pos < c->len && c->src[c->pos] != '{') c->pos++;
					if (c->pos < c->len) skip_balanced(c, '{', '}');
					continue;
				}
				if (tok_eq(c->src + nxt, e - nxt, "enum")) {
					c->pos = e;
					if (out) handle_enum(c, out, 1);
					continue;
				}
				if (tok_eq(c->src + nxt, e - nxt, "namespace")) {
					c->pos = e;
					if (out) handle_namespace(c, out, 1);
					continue;
				}
				if (tok_eq(c->src + nxt, e - nxt, "const")) {
					size_t nxt2 = peek_ws(c, e);
					size_t e2 = nxt2;
					while (e2 < c->len && is_ident_cont(c->src[e2])) e2++;
					if (tok_eq(c->src + nxt2, e2 - nxt2, "enum")) {
						c->pos = e2;
						if (out) handle_enum(c, out, 1);
						continue;
					}
				}
			}

			// Standalone `enum` / `const enum` / `namespace`
			if (c->is_ts && tok_eq(kw, klen, "enum")) {
				size_t nxt = peek_ws(c, c->pos);
				if (nxt < c->len && is_ident_start(c->src[nxt])) {
					if (out) handle_enum(c, out, 0);
					continue;
				}
			}
			if (c->is_ts && tok_eq(kw, klen, "namespace")) {
				if (out) handle_namespace(c, out, 0);
				continue;
			}
			if (c->is_ts && tok_eq(kw, klen, "const")) {
				size_t nxt = peek_ws(c, c->pos);
				size_t e = nxt;
				while (e < c->len && is_ident_cont(c->src[e])) e++;
				if (tok_eq(c->src + nxt, e - nxt, "enum")) {
					c->pos = e;
					if (out) handle_enum(c, out, 0);
					continue;
				}
			}

			// Class modifiers inside class body (`public`, `private`, `protected`, `readonly`, `override`, `abstract`)
			if (c->is_ts &&
			    (tok_eq(kw, klen, "public") || tok_eq(kw, klen, "private") || tok_eq(kw, klen, "protected") ||
			     tok_eq(kw, klen, "readonly") || tok_eq(kw, klen, "override") || tok_eq(kw, klen, "abstract"))) {
				int at_class_member = (class_depth_top > 0 && brace_depth == class_depths[class_depth_top - 1]);
				size_t nxt = peek_ws(c, c->pos);
				if (nxt < c->len && (is_ident_start(c->src[nxt]) || c->src[nxt] == '[')) {
					if (at_class_member || tok_eq(kw, klen, "abstract")) continue;
				}
			}

			// `function foo<T>(a: A): R`
			if (tok_eq(kw, klen, "function")) {
				size_t fnxt = peek_ws(c, c->pos);
				int is_fn_prop = (ks > 0 && c->src[ks - 1] == '.') || (fnxt < c->len && c->src[fnxt] == ':');
				if (out) sb_append(out, kw, klen);
				if (is_fn_prop) continue;
				skip_ws_and_comments(c, out);
				if (c->pos < c->len && c->src[c->pos] == '*') {
					if (out) sb_putc(out, c->src[c->pos++]);
					skip_ws_and_comments(c, out);
				}
				if (c->pos < c->len && is_ident_start(c->src[c->pos])) {
					size_t ns = c->pos;
					while (c->pos < c->len && is_ident_cont(c->src[c->pos])) c->pos++;
					if (out) sb_append(out, c->src + ns, c->pos - ns);
					if (brace_depth_stop == 0) record_component(c, c->src + ns, c->pos - ns);
				}
				if (c->is_ts) {
					size_t nxt = peek_ws(c, c->pos);
					if (nxt < c->len && c->src[nxt] == '<') {
						c->pos = nxt;
						(void)try_skip_angle_type(c);
					}
				}
				skip_ws_and_comments(c, out);
				if (c->pos < c->len && c->src[c->pos] == '(' && out) {
					transform_param_list(c, out, 0);
				}
				continue;
			}

			// `class Foo<T> extends Bar<U> implements Baz { ... }`
			if (tok_eq(kw, klen, "class")) {
				size_t cnxt = peek_ws(c, c->pos);
				int is_class_prop = (cnxt < c->len && c->src[cnxt] == ':') || (ks > 0 && c->src[ks - 1] == '.');
				if (out) sb_append(out, kw, klen);
				if (is_class_prop) continue;
				skip_ws_and_comments(c, out);
				if (c->pos < c->len && is_ident_start(c->src[c->pos])) {
					size_t ns = c->pos;
					while (c->pos < c->len && is_ident_cont(c->src[c->pos])) c->pos++;
					if (out) sb_append(out, c->src + ns, c->pos - ns);
					if (brace_depth_stop == 0) record_component(c, c->src + ns, c->pos - ns);
				}
				if (c->is_ts) {
					size_t nxt = peek_ws(c, c->pos);
					if (nxt < c->len && c->src[nxt] == '<') {
						c->pos = nxt;
						(void)try_skip_angle_type(c);
					}
					// Handle `extends Base<T>` and strip `implements ...`
					for (;;) {
						size_t p = peek_ws(c, c->pos);
						size_t e = p;
						while (e < c->len && is_ident_cont(c->src[e])) e++;
						if (tok_eq(c->src + p, e - p, "extends")) {
							skip_ws_and_comments(c, out);
							if (out) sb_append(out, c->src + p, e - p);
							c->pos = e;
							skip_ws_and_comments(c, out);
							while (c->pos < c->len && (is_ident_cont(c->src[c->pos]) || c->src[c->pos] == '.')) {
								if (out) sb_putc(out, c->src[c->pos]);
								c->pos++;
							}
							size_t g = peek_ws(c, c->pos);
							if (g < c->len && c->src[g] == '<') {
								c->pos = g;
								(void)try_skip_angle_type(c);
							}
							continue;
						}
						if (tok_eq(c->src + p, e - p, "implements")) {
							c->pos = e;
							while (c->pos < c->len && c->src[c->pos] != '{') c->pos++;
							continue;
						}
						break;
					}
				}
				expect_class_brace = 1;
				continue;
			}

			// Class `constructor(...)` or method `foo<T>(a: A): R {`
			if (class_depth_top > 0 && brace_depth == class_depths[class_depth_top - 1] &&
			    tok_eq(kw, klen, "constructor")) {
				if (out) sb_append(out, kw, klen);
				skip_ws_and_comments(c, out);
				if (c->pos < c->len && c->src[c->pos] == '(' && out) {
					transform_param_list(c, out, 1);
				}
				continue;
			}

			// Variable declaration `const/let/var name: Type = ...`
			if ((tok_eq(kw, klen, "const") || tok_eq(kw, klen, "let") || tok_eq(kw, klen, "var")) && out) {
				sb_append(out, kw, klen);
				skip_ws_and_comments(c, out);
				if (c->pos < c->len && is_ident_start(c->src[c->pos])) {
					size_t ns = c->pos;
					while (c->pos < c->len && is_ident_cont(c->src[c->pos])) c->pos++;
					sb_append(out, c->src + ns, c->pos - ns);
					if (brace_depth_stop == 0 && tok_eq(kw, klen, "const")) {
						record_component(c, c->src + ns, c->pos - ns);
					}
					if (c->is_ts) {
						size_t nxt = peek_ws(c, c->pos);
						if (nxt < c->len && c->src[nxt] == '!' && (nxt + 1 >= c->len || c->src[nxt + 1] != '=')) {
							c->pos = nxt + 1;
							nxt = peek_ws(c, c->pos);
						}
						if (nxt < c->len && c->src[nxt] == ':') {
							c->pos = nxt + 1;
							skip_ts_type(c, 0, 1);
						}
					}
				}
				continue;
			}

			// Regular identifier (also handle class/object method `methodName(a: T): R {`)
			if (out) sb_append(out, kw, klen);
			if (c->is_ts && out && !tok_eq(kw, klen, "if") && !tok_eq(kw, klen, "for") && !tok_eq(kw, klen, "while") &&
			    !tok_eq(kw, klen, "switch") && !tok_eq(kw, klen, "catch") && !tok_eq(kw, klen, "with") &&
			    !tok_eq(kw, klen, "return") && !tok_eq(kw, klen, "new") && !tok_eq(kw, klen, "await")) {
				size_t nxt = peek_ws(c, c->pos);
				int has_generic = 0;
				size_t gpos = 0;
				if (nxt < c->len && c->src[nxt] == '<') {
					tsx_ctx gprobe;
					tsx_probe_init(&gprobe, c, nxt);
					if (try_skip_angle_type(&gprobe)) {
						size_t a = peek_ws(&gprobe, gprobe.pos);
						if (a < c->len && c->src[a] == '(') {
							has_generic = 1;
							gpos = gprobe.pos;
							nxt = a;
						}
					}
				}
				if (nxt < c->len && c->src[nxt] == '(') {
					// Check if followed by `): Type {` or `) {` (a method definition)
					tsx_ctx probe;
					tsx_probe_init(&probe, c, nxt);
					skip_balanced(&probe, '(', ')');
					size_t after = peek_ws(&probe, probe.pos);
					int is_method = 0;
					if (after < c->len && c->src[after] == '{') {
						is_method = 1;
					} else if (after < c->len && c->src[after] == ':') {
						probe.pos = after + 1;
						skip_ts_type_ex(&probe, 1, 1, 0);
						size_t after2 = peek_ws(&probe, probe.pos);
						if (after2 < c->len && c->src[after2] == '{') is_method = 1;
					}
					if (is_method) {
						if (has_generic) c->pos = gpos;
						c->pos = nxt;
						transform_param_list(c, out, 0);
					}
				}
			}
			continue;
		}

		if (out) sb_putc(out, ch);
		c->pos++;
	}
}

// Extract leading `'use client';` / `'use server';` directive so runtime imports appear AFTER it.
static size_t extract_directive_prologue(const char *src, size_t len, tsx_sb *prologue) {
	size_t p = 0;
	for (;;) {
		size_t save = p;
		while (p < len && is_ws(src[p])) p++;
		if (p + 1 < len && src[p] == '/' && src[p + 1] == '/') {
			while (p < len && src[p] != '\n') p++;
			continue;
		}
		if (p + 1 < len && src[p] == '/' && src[p + 1] == '*') {
			p += 2;
			while (p + 1 < len && !(src[p] == '*' && src[p + 1] == '/')) p++;
			if (p + 1 < len) p += 2;
			continue;
		}
		if (p < len && (src[p] == '\'' || src[p] == '"')) {
			char q = src[p];
			size_t s = p + 1;
			size_t e = s;
			while (e < len && src[e] != q && src[e] != '\n') e++;
			if (e < len && src[e] == q &&
			    (tok_eq(src + s, e - s, "use client") || tok_eq(src + s, e - s, "use server") ||
			     tok_eq(src + s, e - s, "use strict"))) {
				p = e + 1;
				if (p < len && src[p] == ';') p++;
				sb_append(prologue, src + save, p - save);
				sb_putc(prologue, '\n');
				continue;
			}
		}
		return save;
	}
}

int hw_tsx_transform(const char *src, size_t src_len, const hw_tsx_opts *opts_in, char **out_buf, size_t *out_len,
                     char *err, size_t err_cap) {
	if (!src || !out_buf || !out_len) return -1;
	hw_tsx_opts opts;
	if (opts_in) {
		opts = *opts_in;
	} else {
		hw_tsx_opts_defaults(&opts);
	}

	tsx_ctx c;
	memset(&c, 0, sizeof(c));
	c.src = src;
	c.len = src_len;
	c.line = 1;
	c.is_ts = opts.is_ts;
	c.is_jsx = opts.is_jsx;
	c.dev_mode = opts.dev_mode;
	c.classic_runtime = opts.classic_runtime;
	snprintf(c.filename, sizeof(c.filename), "%s", (opts.filename && opts.filename[0]) ? opts.filename : "module.tsx");
	snprintf(c.jsx_source, sizeof(c.jsx_source), "%s",
	         (opts.jsx_source && opts.jsx_source[0]) ? opts.jsx_source : "react");
	snprintf(c.jsx_pragma, sizeof(c.jsx_pragma), "%s",
	         (opts.jsx_pragma && opts.jsx_pragma[0]) ? opts.jsx_pragma : "React.createElement");
	snprintf(c.frag_pragma, sizeof(c.frag_pragma), "%s",
	         (opts.frag_pragma && opts.frag_pragma[0]) ? opts.frag_pragma : "React.Fragment");
	c.err = err;
	c.err_cap = err_cap;

	scan_pragmas(&c);

	char prologue_stack[256];
	tsx_sb prologue;
	sb_init_buf(&prologue, prologue_stack, sizeof(prologue_stack));
	size_t body_start = extract_directive_prologue(src, src_len, &prologue);
	for (size_t i = 0; i < body_start; i++) {
		if (src[i] == '\n') c.line++;
	}
	c.pos = body_start;

	tsx_sb body;
	sb_init(&body, src_len + 256);
	transform_code(&c, &body, '\0', 0);

	if (c.failed || body.oom || prologue.oom) {
		sb_free(&prologue);
		sb_free(&body);
		return -1;
	}

	int need_jsx_import = (!c.classic_runtime && (c.used_jsx || c.used_jsxs || c.used_frag || c.used_jsxdev));
	int emit_refresh = (c.dev_mode && c.comp_count > 0);
	if (prologue.len == 0 && !need_jsx_import && !emit_refresh) {
		sb_free(&prologue);
		*out_buf = body.data;
		*out_len = body.len;
		return 0;
	}

	tsx_sb final_out;
	sb_init(&final_out, prologue.len + body.len + 512);
	if (prologue.len > 0) sb_append(&final_out, prologue.data, prologue.len);

	// Inject automatic JSX runtime imports (after `'use client'` / `'use server'`)
	if (need_jsx_import) {
		sb_puts(&final_out, "import { ");
		int first = 1;
		if (c.used_jsxdev) {
			sb_puts(&final_out, "jsxDEV as _jsxDEV");
			first = 0;
		}
		if (c.used_jsx) {
			if (!first) sb_puts(&final_out, ", ");
			sb_puts(&final_out, "jsx as _jsx");
			first = 0;
		}
		if (c.used_jsxs) {
			if (!first) sb_puts(&final_out, ", ");
			sb_puts(&final_out, "jsxs as _jsxs");
			first = 0;
		}
		if (c.used_frag) {
			if (!first) sb_puts(&final_out, ", ");
			sb_puts(&final_out, "Fragment as _Fragment");
		}
		sb_puts(&final_out, " } from \"");
		sb_puts(&final_out, c.jsx_source);
		sb_puts(&final_out, c.dev_mode ? "/jsx-dev-runtime\";\n" : "/jsx-runtime\";\n");
	}

	// React Fast Refresh HMR prologue in dev_mode
	if (emit_refresh) {
		sb_puts(&final_out,
		        "var prevRefreshReg = window.$RefreshReg$; var prevRefreshSig = window.$RefreshSig$;\n"
		        "window.$RefreshReg$ = (type, id) => { window.__HW_REFRESH_REG__ && window.__HW_REFRESH_REG__(type, ");
		sb_append_js_str(&final_out, c.filename, strlen(c.filename));
		sb_puts(&final_out, " + \":\" + id); };\n"
		                    "window.$RefreshSig$ = () => (type) => type;\n");
	}

	sb_append(&final_out, body.data, body.len);

	if (emit_refresh) {
		sb_putc(&final_out, '\n');
		for (int i = 0; i < c.comp_count; i++) {
			if (c.has_hooks) {
				sb_puts(&final_out, "var _s");
				char ibuf[16];
				int in = snprintf(ibuf, sizeof(ibuf), "%d", i);
				sb_append(&final_out, ibuf, in > 0 ? (size_t)in : 1);
				sb_puts(&final_out, " = $RefreshSig$(); _s");
				sb_append(&final_out, ibuf, in > 0 ? (size_t)in : 1);
				sb_puts(&final_out, "(");
				sb_puts(&final_out, c.components[i]);
				sb_puts(&final_out, ", \"");
				sb_puts(&final_out, c.components[i]);
				sb_puts(&final_out, "\");\n");
			}
			sb_puts(&final_out, "$RefreshReg$(");
			sb_puts(&final_out, c.components[i]);
			sb_puts(&final_out, ", \"");
			sb_puts(&final_out, c.components[i]);
			sb_puts(&final_out, "\");\n");
		}
		sb_puts(&final_out, "window.$RefreshReg$ = prevRefreshReg; window.$RefreshSig$ = prevRefreshSig;\n"
		                    "window.__HW_FAST_REFRESH__ && window.__HW_FAST_REFRESH__();\n");
	}

	sb_free(&prologue);
	sb_free(&body);
	if (final_out.oom) {
		sb_free(&final_out);
		return -1;
	}
	*out_buf = final_out.data;
	*out_len = final_out.len;
	return 0;
}

// ---- CSS Modules (`*.module.css`) compiler ---------------------------------------------------

#define CSS_MOD_MAX_CLASSES 256

typedef struct css_mod_entry {
	char orig[96];
	char scoped[112];
	uint32_t hash;
	uint8_t orig_len;
	uint8_t scoped_len;
} css_mod_entry;

static inline int is_css_ident_start(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-';
}

static inline int is_css_ident_cont(char c) {
	return is_css_ident_start(c) || is_digit(c);
}

static const uint8_t CSS_MOD_STOP[256] = {
    ['/'] = 1, ['"'] = 1, ['\''] = 1, ['{'] = 1, ['}'] = 1, [':'] = 1, [')'] = 1, ['.'] = 1,
};

int hw_css_module_compile(const char *filename, const char *css_in, size_t css_len, char **out_css, size_t *out_css_len,
                          char **out_js, size_t *out_js_len) {
	if (!css_in || !out_css || !out_css_len || !out_js || !out_js_len) return -1;

	// Deterministic 6-hex scope hash from filename + css content (streaming, zero allocation).
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256_ctx hctx;
	hw_sha256_init(&hctx);
	if (filename) hw_sha256_update(&hctx, (const uint8_t *)filename, strlen(filename));
	const uint8_t nul = 0;
	hw_sha256_update(&hctx, &nul, 1);
	hw_sha256_update(&hctx, (const uint8_t *)css_in, css_len);
	hw_sha256_final(&hctx, digest);

	static const char hex[] = "0123456789abcdef";
	char scope[7];
	for (int i = 0; i < 3; i++) {
		scope[i * 2] = hex[digest[i] >> 4];
		scope[i * 2 + 1] = hex[digest[i] & 0x0f];
	}
	scope[6] = '\0';

	css_mod_entry *map = malloc(CSS_MOD_MAX_CLASSES * sizeof(*map));
	if (!map) return -1;
	size_t map_count = 0;

	tsx_sb css_out;
	sb_init(&css_out, css_len + 256);

	int brace_depth = 0;
	int in_global_paren = 0;
	size_t i = 0;
	while (i < css_len) {
		char ch = css_in[i];
		if (!CSS_MOD_STOP[(uint8_t)ch]) {
			size_t s = i++;
			while (i < css_len && !CSS_MOD_STOP[(uint8_t)css_in[i]]) i++;
			sb_append(&css_out, css_in + s, i - s);
			continue;
		}
		// Comments
		if (ch == '/' && i + 1 < css_len && css_in[i + 1] == '*') {
			size_t s = i;
			i += 2;
			while (i + 1 < css_len) {
				const char *star = memchr(css_in + i, '*', css_len - 1 - i);
				if (!star) {
					i = css_len;
					break;
				}
				i = (size_t)(star - css_in);
				if (css_in[i + 1] == '/') {
					i += 2;
					break;
				}
				i++;
			}
			sb_append(&css_out, css_in + s, i - s);
			continue;
		}
		// Strings
		if (ch == '"' || ch == '\'') {
			char q = ch;
			size_t s = i++;
			while (i < css_len) {
				char sc = css_in[i++];
				if (sc == '\\' && i < css_len) {
					i++;
				} else if (sc == q) {
					break;
				}
			}
			sb_append(&css_out, css_in + s, i - s);
			continue;
		}
		if (ch == '{') {
			brace_depth++;
			sb_putc(&css_out, css_in[i++]);
			continue;
		}
		if (ch == '}') {
			if (brace_depth > 0) brace_depth--;
			sb_putc(&css_out, css_in[i++]);
			continue;
		}
		// `:global(...)` pass-through (unwrap `:global(` and matching `)`)
		if (brace_depth == 0 && ch == ':' && i + 8 <= css_len && memcmp(css_in + i, ":global(", 8) == 0) {
			in_global_paren++;
			i += 8;
			continue;
		}
		if (in_global_paren > 0 && ch == ')') {
			in_global_paren--;
			i++;
			continue;
		}
		// Local class selector `.className` at selector level (brace_depth == 0, not inside :global)
		if (brace_depth == 0 && in_global_paren == 0 && ch == '.' && i + 1 < css_len &&
		    is_css_ident_start(css_in[i + 1])) {
			size_t cs = i + 1;
			size_t ce = cs;
			while (ce < css_len && is_css_ident_cont(css_in[ce])) ce++;
			size_t clen = ce - cs;
			if (clen > 0 && clen < 96) {
				const char *orig = css_in + cs;
				uint32_t h = tsx_fnv1a(orig, clen);
				// Record in export map if not already present
				int found = 0;
				for (size_t k = 0; k < map_count; k++) {
					if (map[k].hash == h && map[k].orig_len == clen && memcmp(map[k].orig, orig, clen) == 0) {
						found = 1;
						break;
					}
				}
				if (!found && map_count < CSS_MOD_MAX_CLASSES) {
					css_mod_entry *e = &map[map_count++];
					memcpy(e->orig, orig, clen);
					e->orig[clen] = '\0';
					e->orig_len = (uint8_t)clen;
					memcpy(e->scoped, orig, clen);
					e->scoped[clen] = '_';
					memcpy(e->scoped + clen + 1, scope, 7);
					e->scoped_len = (uint8_t)(clen + 7);
					e->hash = h;
				}
				sb_putc(&css_out, '.');
				sb_append(&css_out, orig, clen);
				sb_putc(&css_out, '_');
				sb_append(&css_out, scope, 6);
				i = ce;
				continue;
			}
		}
		sb_putc(&css_out, css_in[i++]);
	}

	// Build ES module JS wrapper exporting class map + auto-injecting scoped <style>
	tsx_sb js_out;
	sb_init(&js_out, css_out.len + 256);
	sb_puts(&js_out, "if (typeof document !== \"undefined\" && !document.querySelector('style[data-hw-cm=\"");
	sb_append(&js_out, scope, 6);
	sb_puts(&js_out, "\"]')) { const _s = document.createElement(\"style\"); _s.setAttribute(\"data-hw-cm\", \"");
	sb_append(&js_out, scope, 6);
	sb_puts(&js_out, "\"); _s.textContent = ");
	sb_append_js_str(&js_out, css_out.data, css_out.len);
	sb_puts(&js_out, "; document.head.appendChild(_s); }\nexport default {");
	for (size_t k = 0; k < map_count; k++) {
		if (k > 0) sb_append(&js_out, ", ", 2);
		sb_append_js_str(&js_out, map[k].orig, map[k].orig_len);
		sb_append(&js_out, ": ", 2);
		sb_append_js_str(&js_out, map[k].scoped, map[k].scoped_len);
	}
	sb_puts(&js_out, "};\n");

	free(map);
	if (css_out.oom || js_out.oom) {
		sb_free(&css_out);
		sb_free(&js_out);
		return -1;
	}
	*out_css = css_out.data;
	*out_css_len = css_out.len;
	*out_js = js_out.data;
	*out_js_len = js_out.len;
	return 0;
}
