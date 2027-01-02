/*
 * apps/rcc_place_xml.c - Pure-C11 streaming XML loader for Roblox .rbxlx/.rbxmx and
 * legacy XML .rbxl/.rbxm files (2004-2026).
 */
#include "rcc_place_xml.h"

#include "holywisp/buf.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define XML_IO_BUF_CAP     65536u
#define XML_MAX_DEPTH      4096u
#define XML_MAX_INSTANCES  (1u << 22)
#define XML_MAX_CLASSES    (1u << 18)
#define XML_MAX_NAME_LEN   256u
#define XML_MAX_ATTR_BYTES 65536u
#define XML_MAX_PROP_BYTES (64u << 20)

static void set_err(char *err, size_t cap, const char *msg) {
	if (err && cap > 0) snprintf(err, cap, "%s", msg ? msg : "xml error");
}

// ---- Format detection -------------------------------------------------------------------------

int hw_rcc_place_is_xml(const uint8_t *buf, size_t len) {
	if (!buf || len < 7) return 0;
	size_t i = 0;
	// Skip optional UTF-8 BOM.
	if (len >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF) i = 3;

	while (i < len) {
		while (i < len && (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\r' || buf[i] == '\n')) i++;
		if (i >= len) return 0;
		// Skip XML declaration / processing instruction: <? ... ?>
		if (len - i >= 2 && buf[i] == '<' && buf[i + 1] == '?') {
			i += 2;
			int closed = 0;
			while (i + 1 < len) {
				if (buf[i] == '?' && buf[i + 1] == '>') {
					i += 2;
					closed = 1;
					break;
				}
				i++;
			}
			if (!closed) return 0;
			continue;
		}
		// Skip XML comment: <!-- ... -->
		if (len - i >= 4 && memcmp(buf + i, "<!--", 4) == 0) {
			i += 4;
			int closed = 0;
			while (i + 2 < len) {
				if (buf[i] == '-' && buf[i + 1] == '-' && buf[i + 2] == '>') {
					i += 3;
					closed = 1;
					break;
				}
				i++;
			}
			if (!closed) return 0;
			continue;
		}
		// Skip DOCTYPE declaration: <!DOCTYPE ...> (not <![CDATA[)
		if (len - i >= 2 && buf[i] == '<' && buf[i + 1] == '!') {
			if (len - i >= 3 && buf[i + 2] == '[') return 0;
			i += 2;
			int depth = 1;
			uint8_t quote = 0;
			while (i < len && depth > 0) {
				uint8_t c = buf[i++];
				if (quote) {
					if (c == quote) quote = 0;
				} else if (c == '"' || c == '\'') {
					quote = c;
				} else if (c == '<') {
					depth++;
				} else if (c == '>') {
					depth--;
				}
			}
			if (depth != 0) return 0;
			continue;
		}
		break;
	}

	if (len - i < 7) return 0;
	if (memcmp(buf + i, "<roblox", 7) != 0) return 0;
	// Binary .rbxl/.rbxm starts with "<roblox!"
	if (len - i >= 8 && buf[i + 7] == '!') return 0;
	// Must be followed by whitespace, '>', or '/'
	if (len - i == 7) return 1;
	uint8_t next = buf[i + 7];
	return next == ' ' || next == '\t' || next == '\r' || next == '\n' || next == '>' || next == '/';
}

// ---- String -> uint32_t open-addressing hash map ----------------------------------------------

typedef struct str_u32_slot {
	char *key;
	uint32_t hash;
	uint32_t val;
	int used;
} str_u32_slot;

typedef struct str_u32_map {
	str_u32_slot *slots;
	size_t cap;
	size_t len;
} str_u32_map;

static uint32_t fnv1a_str(const char *s) {
	uint32_t h = 2166136261u;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		h ^= *p;
		h *= 16777619u;
	}
	return h;
}

static void smap_free(str_u32_map *m) {
	if (!m) return;
	for (size_t i = 0; i < m->cap; i++) {
		if (m->slots[i].used) free(m->slots[i].key);
	}
	free(m->slots);
	memset(m, 0, sizeof(*m));
}

static int smap_grow(str_u32_map *m, size_t ncap) {
	if (ncap == 0 || ncap > SIZE_MAX / sizeof(str_u32_slot)) return -1;
	str_u32_slot *ns = calloc(ncap, sizeof(*ns));
	if (!ns) return -1;
	size_t mask = ncap - 1;
	for (size_t i = 0; i < m->cap; i++) {
		if (!m->slots[i].used) continue;
		size_t idx = m->slots[i].hash & mask;
		while (ns[idx].used) idx = (idx + 1) & mask;
		ns[idx] = m->slots[i];
	}
	free(m->slots);
	m->slots = ns;
	m->cap = ncap;
	return 0;
}

static int smap_get(const str_u32_map *m, const char *key, uint32_t *val_out) {
	if (!m || m->cap == 0 || !key) return 0;
	uint32_t h = fnv1a_str(key);
	size_t mask = m->cap - 1;
	size_t idx = h & mask;
	while (m->slots[idx].used) {
		if (m->slots[idx].hash == h && strcmp(m->slots[idx].key, key) == 0) {
			if (val_out) *val_out = m->slots[idx].val;
			return 1;
		}
		idx = (idx + 1) & mask;
	}
	return 0;
}

static int smap_put(str_u32_map *m, const char *key, uint32_t val) {
	if (m->len * 10 >= m->cap * 7) {
		size_t ncap = m->cap ? m->cap * 2 : 128;
		if (smap_grow(m, ncap) != 0) return -1;
	}
	uint32_t h = fnv1a_str(key);
	size_t mask = m->cap - 1;
	size_t idx = h & mask;
	while (m->slots[idx].used) {
		if (m->slots[idx].hash == h && strcmp(m->slots[idx].key, key) == 0) {
			m->slots[idx].val = val;
			return 0;
		}
		idx = (idx + 1) & mask;
	}
	char *dup = strdup(key);
	if (!dup) return -1;
	m->slots[idx].key = dup;
	m->slots[idx].hash = h;
	m->slots[idx].val = val;
	m->slots[idx].used = 1;
	m->len++;
	return 0;
}

// ---- Streaming byte reader (file or memory) ---------------------------------------------------

typedef struct xml_src {
	FILE *fp;
	uint8_t *fbuf;
	const uint8_t *buf;
	size_t len;
	size_t pos;
	int eof;
	int err;
} xml_src;

static int src_refill(xml_src *s) {
	if (s->eof || !s->fp) {
		s->eof = 1;
		return 0;
	}
	size_t n = fread(s->fbuf, 1, XML_IO_BUF_CAP, s->fp);
	if (n == 0) {
		if (ferror(s->fp)) s->err = 1;
		s->eof = 1;
		s->buf = s->fbuf;
		s->len = 0;
		s->pos = 0;
		return 0;
	}
	s->buf = s->fbuf;
	s->len = n;
	s->pos = 0;
	return 1;
}

static inline int src_peek(xml_src *s) {
	if (s->pos < s->len) return s->buf[s->pos];
	if (!src_refill(s)) return -1;
	return s->buf[s->pos];
}

static inline int src_get(xml_src *s) {
	if (s->pos < s->len) return s->buf[s->pos++];
	if (!src_refill(s)) return -1;
	return s->buf[s->pos++];
}

static void src_skip_ws(xml_src *s) {
	for (;;) {
		while (s->pos < s->len) {
			uint8_t c = s->buf[s->pos];
			if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
				s->pos++;
			} else {
				return;
			}
		}
		if (!src_refill(s)) return;
	}
}

// ---- UTF-8 codepoint encoder & XML entity decoder ---------------------------------------------

static int buf_append_utf8(hw_buf *b, uint32_t cp) {
	uint8_t u[4];
	size_t n = 0;
	if (cp == 0 || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
		// Replace invalid or surrogate codepoints with U+FFFD.
		cp = 0xFFFDu;
	}
	if (cp < 0x80u) {
		u[0] = (uint8_t)cp;
		n = 1;
	} else if (cp < 0x800u) {
		u[0] = (uint8_t)(0xC0u | (cp >> 6));
		u[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
		n = 2;
	} else if (cp < 0x10000u) {
		u[0] = (uint8_t)(0xE0u | (cp >> 12));
		u[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
		u[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
		n = 3;
	} else {
		u[0] = (uint8_t)(0xF0u | (cp >> 18));
		u[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu));
		u[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
		u[3] = (uint8_t)(0x80u | (cp & 0x3Fu));
		n = 4;
	}
	return hw_buf_append(b, u, n);
}

// Called right after consuming '&'. Reads entity up to ';' and appends decoded UTF-8 to `out`.
static int read_entity(xml_src *s, hw_buf *out) {
	char ent[32];
	size_t n = 0;
	for (;;) {
		int ch = src_peek(s);
		if (ch < 0 || ch == '<' || ch == '>' || ch == '&' || ch == '"' || ch == '\'' || ch == ' ' || ch == '\t' ||
		    ch == '\r' || ch == '\n' || n >= sizeof(ent) - 1) {
			// Malformed/unterminated entity: emit literally without consuming delimiter.
			if (hw_buf_append_u8(out, '&') != 0) return -1;
			return n ? hw_buf_append(out, ent, n) : 0;
		}
		(void)src_get(s);
		if (ch == ';') break;
		ent[n++] = (char)ch;
	}
	ent[n] = '\0';

	if (strcmp(ent, "lt") == 0) return hw_buf_append_u8(out, '<');
	if (strcmp(ent, "gt") == 0) return hw_buf_append_u8(out, '>');
	if (strcmp(ent, "amp") == 0) return hw_buf_append_u8(out, '&');
	if (strcmp(ent, "quot") == 0) return hw_buf_append_u8(out, '"');
	if (strcmp(ent, "apos") == 0) return hw_buf_append_u8(out, '\'');
	if (ent[0] == '#') {
		uint32_t cp = 0;
		int ok = 0;
		if (ent[1] == 'x' || ent[1] == 'X') {
			const char *p = ent + 2;
			while (*p) {
				uint32_t d = 0;
				if (*p >= '0' && *p <= '9') {
					d = (uint32_t)(*p - '0');
				} else if (*p >= 'a' && *p <= 'f') {
					d = (uint32_t)(10 + (*p - 'a'));
				} else if (*p >= 'A' && *p <= 'F') {
					d = (uint32_t)(10 + (*p - 'A'));
				} else {
					ok = 0;
					break;
				}
				if (cp <= 0x10FFFFu) {
					cp = (cp << 4) | d;
				} else {
					cp = 0x110000u;
				}
				ok = 1;
				p++;
			}
		} else {
			const char *p = ent + 1;
			while (*p) {
				if (*p < '0' || *p > '9') {
					ok = 0;
					break;
				}
				if (cp <= 0x10FFFFu) {
					cp = cp * 10u + (uint32_t)(*p - '0');
				} else {
					cp = 0x110000u;
				}
				ok = 1;
				p++;
			}
		}
		if (ok) return buf_append_utf8(out, cp);
	}
	// Unknown entity: emit literally.
	if (hw_buf_append_u8(out, '&') != 0) return -1;
	if (n && hw_buf_append(out, ent, n) != 0) return -1;
	return hw_buf_append_u8(out, ';');
}

// ---- Base64 decoder (ignores whitespace, for BinaryString & SharedString) ---------------------

static const signed char XML_B64_VAL[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 62, -1, -1, -1, 63, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61,
    -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
    22, 23, 24, 25, -1, -1, -1, -1, -1, -1, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44,
    45, 46, 47, 48, 49, 50, 51, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static int base64_decode(const char *src, size_t len, hw_buf *out) {
	uint32_t acc = 0;
	int bits = 0;
	size_t count = 0;
	size_t pad_count = 0;
	uint8_t chunk[256];
	size_t clen = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)src[i];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
		if (c == '=') {
			pad_count++;
			if (pad_count > 2u) return -1;
			continue;
		}
		if (pad_count > 0u) return -1;
		int v = XML_B64_VAL[c];
		if (v < 0) return -1;
		acc = (acc << 6) | (uint32_t)v;
		bits += 6;
		count++;
		if (bits >= 8) {
			bits -= 8;
			chunk[clen++] = (uint8_t)((acc >> bits) & 0xFFu);
			if (clen == sizeof(chunk)) {
				if (hw_buf_append(out, chunk, clen) != 0) return -1;
				clen = 0;
			}
		}
	}
	if ((count & 3u) == 1u) return -1;
	if (pad_count > 0u && ((count + pad_count) & 3u) != 0u) return -1;
	if (clen > 0 && hw_buf_append(out, chunk, clen) != 0) return -1;
	return 0;
}

// ---- XML low-level tag / comment / CDATA helpers ----------------------------------------------

// Skip `<!-- ... -->` after `<!` has been read and `--` confirmed.
static int skip_comment(xml_src *s) {
	int dashes = 0;
	for (;;) {
		int ch = src_get(s);
		if (ch < 0) return -1;
		if (ch == '-') {
			if (dashes < 2) dashes++;
		} else if (ch == '>' && dashes >= 2) {
			return 0;
		} else {
			dashes = 0;
			if (s->pos < s->len) {
				const uint8_t *d = memchr(s->buf + s->pos, '-', s->len - s->pos);
				s->pos = d ? (size_t)(d - s->buf) : s->len;
			}
		}
	}
}

// Skip `<? ... ?>` after `<?` has been consumed.
static int skip_pi(xml_src *s) {
	int prev = 0;
	for (;;) {
		int ch = src_get(s);
		if (ch < 0) return -1;
		if (prev == '?' && ch == '>') return 0;
		prev = ch;
		if (ch != '?' && s->pos < s->len) {
			const uint8_t *q = memchr(s->buf + s->pos, '?', s->len - s->pos);
			s->pos = q ? (size_t)(q - s->buf) : s->len;
		}
	}
}

// Read `<![CDATA[ ... ]]>` after `<![CDATA[` has been consumed, appending raw bytes to `out` (if non-NULL).
// Normalizes XML 1.0 CRLF/CR line endings to LF per §2.11.
static int read_cdata(xml_src *s, hw_buf *out) {
	int brackets = 0;
	for (;;) {
		int ch = src_get(s);
		if (ch < 0) return -1;
		if (ch == ']') {
			if (brackets == 2) {
				if (out && hw_buf_append_u8(out, ']') != 0) return -1;
			} else {
				brackets++;
			}
		} else if (ch == '>' && brackets == 2) {
			return 0;
		} else {
			for (int i = 0; i < brackets; i++) {
				if (out && hw_buf_append_u8(out, ']') != 0) return -1;
			}
			brackets = 0;
			if (ch == '\r') {
				if (out && hw_buf_avail(out) >= XML_MAX_PROP_BYTES) return -1;
				if (src_peek(s) == '\n') (void)src_get(s);
				if (out && hw_buf_append_u8(out, '\n') != 0) return -1;
			} else if (out) {
				size_t avail = hw_buf_avail(out);
				if (avail >= XML_MAX_PROP_BYTES) return -1;
				size_t max_take = XML_MAX_PROP_BYTES - avail;
				size_t start = s->pos - 1;
				size_t cur = s->pos;
				while (cur < s->len && (cur - start) < max_take && s->buf[cur] != ']' && s->buf[cur] != '\r') cur++;
				if (hw_buf_append(out, s->buf + start, cur - start) != 0) return -1;
				s->pos = cur;
			} else {
				size_t cur = s->pos;
				while (cur < s->len && s->buf[cur] != ']' && s->buf[cur] != '\r') cur++;
				s->pos = cur;
			}
		}
	}
}

// Called after consuming '<' and '!'. Handles `<!--...-->`, `<![CDATA[...]]>`, or `<!DOCTYPE ...>`.
// Returns: 1 if CDATA (appended to `cdata_out`), 0 if comment/doctype skipped, -1 on error.
static int handle_bang(xml_src *s, hw_buf *cdata_out) {
	int ch = src_get(s);
	if (ch < 0) return -1;
	if (ch == '-') {
		if (src_get(s) != '-') return -1;
		return skip_comment(s);
	}
	if (ch == '[') {
		static const char k_cdata[] = "CDATA[";
		for (size_t i = 0; i < 6; i++) {
			if (src_get(s) != (int)k_cdata[i]) return -1;
		}
		if (read_cdata(s, cdata_out) != 0) return -1;
		return 1;
	}
	// DOCTYPE or other declaration: skip to matching '>', respecting quoted strings.
	int depth = 1;
	int quote = 0;
	while (depth > 0) {
		ch = src_get(s);
		if (ch < 0) return -1;
		if (quote) {
			if (ch == quote) quote = 0;
		} else if (ch == '"' || ch == '\'') {
			quote = ch;
		} else if (ch == '<') {
			depth++;
		} else if (ch == '>') {
			depth--;
		}
	}
	return 0;
}

static int read_tag_name(xml_src *s, char *out, size_t cap) {
	static const uint8_t NAME_CHAR[256] = {
	    ['-'] = 1, ['.'] = 1, ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1,
	    ['8'] = 1, ['9'] = 1, [':'] = 1, ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1,
	    ['H'] = 1, ['I'] = 1, ['J'] = 1, ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1,
	    ['R'] = 1, ['S'] = 1, ['T'] = 1, ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1, ['_'] = 1,
	    ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1,
	    ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1,
	    ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
	};
	size_t n = 0;
	for (;;) {
		while (s->pos < s->len) {
			uint8_t c = s->buf[s->pos];
			if (!NAME_CHAR[c]) {
				if (cap > 0) out[n] = '\0';
				return n > 0 ? 0 : -1;
			}
			s->pos++;
			if (n + 1 < cap) out[n++] = (char)c;
		}
		if (!src_refill(s)) break;
	}
	if (cap > 0) out[n] = '\0';
	return n > 0 ? 0 : -1;
}

typedef struct xml_attrs {
	char name[XML_MAX_NAME_LEN];
	char cls[XML_MAX_NAME_LEN];
	char referent[XML_MAX_NAME_LEN];
	char md5[XML_MAX_NAME_LEN];
	int self_closing;
} xml_attrs;

// Parse attributes of an open tag until `>` or `/>`.
static int read_attrs(xml_src *s, xml_attrs *a, hw_buf *scratch) {
	memset(a, 0, sizeof(*a));
	for (;;) {
		src_skip_ws(s);
		int ch = src_peek(s);
		if (ch < 0) return -1;
		if (ch == '>') {
			(void)src_get(s);
			return 0;
		}
		if (ch == '/') {
			(void)src_get(s);
			if (src_get(s) != '>') return -1;
			a->self_closing = 1;
			return 0;
		}
		char key[XML_MAX_NAME_LEN];
		if (read_tag_name(s, key, sizeof(key)) != 0) return -1;
		src_skip_ws(s);
		if (src_get(s) != '=') return -1;
		src_skip_ws(s);
		int q = src_get(s);
		if (q != '"' && q != '\'') return -1;

		hw_buf_clear(scratch);
		for (;;) {
			ch = src_get(s);
			if (ch < 0) return -1;
			if (ch == q) break;
			if (ch == '&') {
				if (hw_buf_avail(scratch) < XML_MAX_ATTR_BYTES) {
					if (read_entity(s, scratch) != 0) return -1;
				}
			} else if (ch == '\r' || ch == '\n' || ch == '\t') {
				if (ch == '\r' && src_peek(s) == '\n') (void)src_get(s);
				if (hw_buf_avail(scratch) < XML_MAX_ATTR_BYTES) {
					if (hw_buf_append_u8(scratch, ' ') != 0) return -1;
				}
			} else if (hw_buf_avail(scratch) < XML_MAX_ATTR_BYTES) {
				size_t avail = hw_buf_avail(scratch);
				size_t max_take = XML_MAX_ATTR_BYTES - avail;
				size_t start = s->pos - 1;
				size_t cur = s->pos;
				while (cur < s->len && (cur - start) < max_take) {
					uint8_t rc = s->buf[cur];
					if (rc == (uint8_t)q || rc == '&' || rc == '\r' || rc == '\n' || rc == '\t') break;
					cur++;
				}
				if (hw_buf_append(scratch, s->buf + start, cur - start) != 0) return -1;
				s->pos = cur;
			}
		}
		if (hw_buf_append_u8(scratch, '\0') != 0) return -1;
		const char *val = (const char *)hw_buf_head(scratch);
		size_t vlen = hw_buf_avail(scratch) - 1;
		char *dst = NULL;
		if (strcmp(key, "name") == 0) {
			dst = a->name;
		} else if (strcmp(key, "class") == 0) {
			dst = a->cls;
		} else if (strcmp(key, "referent") == 0) {
			dst = a->referent;
		} else if (strcmp(key, "md5") == 0) {
			dst = a->md5;
		}
		if (dst) {
			size_t copy_len = (vlen >= XML_MAX_NAME_LEN) ? (XML_MAX_NAME_LEN - 1) : vlen;
			if (copy_len > 0) memcpy(dst, val, copy_len);
			dst[copy_len] = '\0';
		}
	}
}

// Consume closing tag `</...>` after `</` has been consumed.
static int consume_close_tag(xml_src *s, char *name_out, size_t cap) {
	if (read_tag_name(s, name_out, cap) != 0) return -1;
	src_skip_ws(s);
	return src_get(s) == '>' ? 0 : -1;
}

static inline int append_text_run(xml_src *s, hw_buf *out) {
	size_t avail = hw_buf_avail(out);
	if (avail >= XML_MAX_PROP_BYTES) return -1;
	size_t max_take = XML_MAX_PROP_BYTES - avail;
	size_t start = s->pos - 1;
	size_t cur = s->pos;
	while (cur < s->len && (cur - start) < max_take && s->buf[cur] != '<' && s->buf[cur] != '&' &&
	       s->buf[cur] != '\r') {
		cur++;
	}
	if (hw_buf_append(out, s->buf + start, cur - start) != 0) return -1;
	s->pos = cur;
	return 0;
}

// Read text content (including entities and CDATA) of a leaf element until its closing `</tag>`.
// Ignores comments/PIs; if an unexpected child element appears, skips it cleanly.
// When `close_tag` is non-NULL, verifies the outer closing tag matches `close_tag`.
static int read_elem_text(xml_src *s, const char *close_tag, hw_buf *out, hw_buf *scratch) {
	hw_buf_clear(out);
	int depth = 0;
	for (;;) {
		int ch = src_get(s);
		if (ch < 0) return -1;
		if (ch == '<') {
			int next = src_peek(s);
			if (next == '!') {
				(void)src_get(s);
				int r = handle_bang(s, depth == 0 ? out : NULL);
				if (r < 0) return -1;
			} else if (next == '?') {
				(void)src_get(s);
				if (skip_pi(s) != 0) return -1;
			} else if (next == '/') {
				(void)src_get(s);
				char cname[XML_MAX_NAME_LEN];
				if (consume_close_tag(s, cname, sizeof(cname)) != 0) return -1;
				if (depth == 0) return (!close_tag || strcmp(cname, close_tag) == 0) ? 0 : -1;
				depth--;
			} else {
				char tname[XML_MAX_NAME_LEN];
				xml_attrs attrs;
				if (read_tag_name(s, tname, sizeof(tname)) != 0) return -1;
				if (read_attrs(s, &attrs, scratch) != 0) return -1;
				if (!attrs.self_closing) {
					if (depth >= (int)XML_MAX_DEPTH) return -1;
					depth++;
				}
			}
		} else if (depth == 0) {
			if (ch == '&') {
				if (hw_buf_avail(out) >= XML_MAX_PROP_BYTES) return -1;
				if (read_entity(s, out) != 0) return -1;
			} else if (ch == '\r') {
				if (hw_buf_avail(out) >= XML_MAX_PROP_BYTES) return -1;
				if (src_peek(s) == '\n') (void)src_get(s);
				if (hw_buf_append_u8(out, '\n') != 0) return -1;
			} else {
				if (append_text_run(s, out) != 0) return -1;
			}
		}
	}
}

// Skip the remainder of an open element (balanced tags) until its matching closing tag.
// When `close_tag` is non-NULL, verifies the outer closing tag matches `close_tag`.
static int skip_elem_body(xml_src *s, const char *close_tag, hw_buf *scratch) {
	int depth = 1;
	while (depth > 0) {
		int ch = src_get(s);
		if (ch < 0) return -1;
		if (ch != '<') {
			if (s->pos < s->len) {
				const uint8_t *lt = memchr(s->buf + s->pos, '<', s->len - s->pos);
				s->pos = lt ? (size_t)(lt - s->buf) : s->len;
			}
			continue;
		}
		int next = src_peek(s);
		if (next == '!') {
			(void)src_get(s);
			if (handle_bang(s, NULL) < 0) return -1;
		} else if (next == '?') {
			(void)src_get(s);
			if (skip_pi(s) != 0) return -1;
		} else if (next == '/') {
			(void)src_get(s);
			char cname[XML_MAX_NAME_LEN];
			if (consume_close_tag(s, cname, sizeof(cname)) != 0) return -1;
			depth--;
			if (depth == 0 && close_tag && strcmp(cname, close_tag) != 0) return -1;
		} else {
			char tname[XML_MAX_NAME_LEN];
			xml_attrs attrs;
			if (read_tag_name(s, tname, sizeof(tname)) != 0) return -1;
			if (read_attrs(s, &attrs, scratch) != 0) return -1;
			if (!attrs.self_closing) {
				if (depth >= (int)XML_MAX_DEPTH) return -1;
				depth++;
			}
		}
	}
	return 0;
}

// Read next tag inside a container element.
// Returns: 1 for open tag (fills tag_out, attrs_out), 0 for close tag (fills tag_out), -1 on EOF/error.
static int next_child_tag(xml_src *s, char *tag_out, size_t cap, xml_attrs *attrs_out, hw_buf *scratch) {
	for (;;) {
		int ch = src_get(s);
		if (ch < 0) return -1;
		if (ch != '<') continue;
		int next = src_peek(s);
		if (next == '!') {
			(void)src_get(s);
			// CDATA sections are invalid in prolog and between container child tags.
			if (handle_bang(s, NULL) != 0) return -1;
			continue;
		}
		if (next == '?') {
			(void)src_get(s);
			if (skip_pi(s) != 0) return -1;
			continue;
		}
		if (next == '/') {
			(void)src_get(s);
			if (consume_close_tag(s, tag_out, cap) != 0) return -1;
			return 0;
		}
		if (read_tag_name(s, tag_out, cap) != 0) return -1;
		if (read_attrs(s, attrs_out, scratch) != 0) return -1;
		return 1;
	}
}

// ---- Parser state & place builder helpers -----------------------------------------------------

typedef struct ref_fixup {
	size_t inst_idx;
	size_t prop_idx;
	char *referent;
} ref_fixup;

typedef struct xml_parser {
	xml_src src;
	hw_rcc_place *pl;
	size_t class_cap;
	size_t inst_cap;
	size_t sstr_cap;
	str_u32_map class_map;
	str_u32_map ref_map;
	str_u32_map sstr_map;
	ref_fixup *fixups;
	size_t fixup_count;
	size_t fixup_cap;
	hw_buf text;
	hw_buf scratch;
	hw_buf bin;
	char *err;
	size_t err_cap;
} xml_parser;

static int is_known_service(const char *cls) {
	size_t n = strlen(cls);
	if (n > 7 && strcmp(cls + n - 7, "Service") == 0) return 1;
	static const char *const k_svcs[] = {
	    "Workspace",           "Lighting",
	    "Players",             "ReplicatedStorage",
	    "ReplicatedFirst",     "ServerStorage",
	    "StarterGui",          "StarterPack",
	    "StarterPlayer",       "Teams",
	    "Debris",              "Chat",
	    "NetworkClient",       "NetworkServer",
	    "Geometry",            "CoreGui",
	    "CorePackages",        "ScriptContext",
	    "ContentProvider",     "KeyframeSequenceProvider",
	    "MeshContentProvider", "SolidModelContentProvider",
	    "Stats",               "StudioData",
	    "Selection",           "FilteredSelection",
	    "RenderSettings",      "RobloxReplicatedStorage",
	    "VirtualInputManager", "Visit",
	    "Timer",               "RemoteDebuggerServer",
	};
	for (size_t i = 0; i < sizeof(k_svcs) / sizeof(k_svcs[0]); i++) {
		if (strcmp(cls, k_svcs[i]) == 0) return 1;
	}
	return 0;
}

static int parser_get_or_add_class(xml_parser *p, const char *cname, uint32_t *id_out) {
	uint32_t existing = 0;
	if (smap_get(&p->class_map, cname, &existing)) {
		*id_out = existing;
		return 0;
	}
	if (p->pl->class_count >= XML_MAX_CLASSES) {
		set_err(p->err, p->err_cap, "too many classes in XML place");
		return -1;
	}
	if (p->pl->class_count == p->class_cap) {
		size_t ncap = p->class_cap ? p->class_cap * 2 : 64;
		if (ncap > SIZE_MAX / sizeof(hw_rcc_class)) return -1;
		hw_rcc_class *nc = realloc(p->pl->classes, ncap * sizeof(*nc));
		if (!nc) return -1;
		p->pl->classes = nc;
		p->class_cap = ncap;
	}
	uint32_t id = (uint32_t)p->pl->class_count;
	char *dup = strdup(cname);
	if (!dup) return -1;
	hw_rcc_class *cls = &p->pl->classes[p->pl->class_count++];
	cls->id = id;
	cls->name = dup;
	cls->is_service = is_known_service(cname);
	cls->instance_count = 0;
	if (smap_put(&p->class_map, cname, id) != 0) return -1;
	*id_out = id;
	return 0;
}

static int parser_add_instance(xml_parser *p, const char *cname, const char *referent, int32_t parent,
                               int32_t *ref_out) {
	if (p->pl->instance_count >= XML_MAX_INSTANCES) {
		set_err(p->err, p->err_cap, "too many instances in XML place");
		return -1;
	}
	uint32_t cid = 0;
	if (parser_get_or_add_class(p, cname, &cid) != 0) return -1;

	if (p->pl->instance_count == p->inst_cap) {
		size_t ncap = p->inst_cap ? p->inst_cap * 2 : 256;
		if (ncap > SIZE_MAX / sizeof(hw_rcc_instance)) return -1;
		hw_rcc_instance *ni = realloc(p->pl->instances, ncap * sizeof(*ni));
		if (!ni) return -1;
		p->pl->instances = ni;
		p->inst_cap = ncap;
	}
	int32_t ref = (int32_t)p->pl->instance_count;
	hw_rcc_instance *in = &p->pl->instances[p->pl->instance_count++];
	in->ref = ref;
	in->parent = parent;
	in->class_id = cid;
	in->props = NULL;
	in->prop_count = 0;
	p->pl->classes[cid].instance_count++;

	if (referent && referent[0]) {
		if (smap_put(&p->ref_map, referent, (uint32_t)ref) != 0) return -1;
	}
	*ref_out = ref;
	return 0;
}

static int inst_push_prop(hw_rcc_instance *in, size_t *prop_cap, const char *name, uint8_t type, const void *raw,
                          size_t len, size_t *prop_idx_out) {
	if (in->prop_count >= *prop_cap) {
		size_t ncap = *prop_cap ? *prop_cap * 2 : 8;
		if (ncap <= in->prop_count) ncap = in->prop_count + 8;
		if (ncap > SIZE_MAX / sizeof(hw_rcc_prop)) return -1;
		hw_rcc_prop *np = realloc(in->props, ncap * sizeof(*np));
		if (!np) return -1;
		in->props = np;
		*prop_cap = ncap;
	}
	size_t idx = in->prop_count;
	hw_rcc_prop *pr = &in->props[idx];
	pr->name = strdup(name);
	pr->type = type;
	pr->raw = malloc(len ? len : 1);
	if (!pr->name || !pr->raw) {
		free(pr->name);
		free(pr->raw);
		return -1;
	}
	if (len) memcpy(pr->raw, raw, len);
	pr->raw_len = len;
	in->prop_count++;
	if (prop_idx_out) *prop_idx_out = idx;
	return 0;
}

static int parser_get_or_add_sstr(xml_parser *p, const char *md5, uint32_t *idx_out) {
	uint32_t existing = 0;
	if (smap_get(&p->sstr_map, md5, &existing)) {
		*idx_out = existing;
		return 0;
	}
	if (p->pl->shared_string_count == p->sstr_cap) {
		size_t ncap = p->sstr_cap ? p->sstr_cap * 2 : 32;
		if (ncap > SIZE_MAX / sizeof(char *) || ncap > SIZE_MAX / sizeof(size_t)) return -1;
		char **ns = realloc(p->pl->shared_strings, ncap * sizeof(char *));
		if (!ns) return -1;
		p->pl->shared_strings = ns;
		size_t *nl = realloc(p->pl->shared_string_lens, ncap * sizeof(size_t));
		if (!nl) return -1;
		p->pl->shared_string_lens = nl;
		p->sstr_cap = ncap;
	}
	uint32_t idx = (uint32_t)p->pl->shared_string_count++;
	p->pl->shared_strings[idx] = strdup("");
	p->pl->shared_string_lens[idx] = 0;
	if (!p->pl->shared_strings[idx]) return -1;
	if (smap_put(&p->sstr_map, md5, idx) != 0) return -1;
	*idx_out = idx;
	return 0;
}

static int parser_add_ref_fixup(xml_parser *p, size_t inst_idx, size_t prop_idx, const char *referent) {
	if (p->fixup_count == p->fixup_cap) {
		size_t ncap = p->fixup_cap ? p->fixup_cap * 2 : 64;
		if (ncap > SIZE_MAX / sizeof(ref_fixup)) return -1;
		ref_fixup *nf = realloc(p->fixups, ncap * sizeof(*nf));
		if (!nf) return -1;
		p->fixups = nf;
		p->fixup_cap = ncap;
	}
	char *dup = strdup(referent);
	if (!dup) return -1;
	p->fixups[p->fixup_count].inst_idx = inst_idx;
	p->fixups[p->fixup_count].prop_idx = prop_idx;
	p->fixups[p->fixup_count].referent = dup;
	p->fixup_count++;
	return 0;
}

// ---- Text-to-value parsing helpers ------------------------------------------------------------

static const char *trim_text(hw_buf *b, size_t *len_out) {
	if (hw_buf_append_u8(b, '\0') != 0) return NULL;
	const char *s = (const char *)hw_buf_head(b);
	size_t n = hw_buf_avail(b) - 1;
	while (n > 0 && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) {
		s++;
		n--;
	}
	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) n--;
	if (len_out) *len_out = n;
	return s;
}

static float parse_f32_next(const char *s, const char **next_out) {
	if (!s || !*s) {
		if (next_out) *next_out = s;
		return 0.0f;
	}
	while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
	char *end = NULL;
	float v = strtof(s, &end);
	if (end && end[0] == '#') {
		// Handle legacy Windows MSVC float serialization (1.#INF, -1.#INF, 1.#QNAN, -1.#IND).
		int neg = (s[0] == '-');
		if (strncasecmp(end, "#INF", 4) == 0) {
			end += 4;
			while (*end && !isspace((unsigned char)*end)) end++;
			if (next_out) *next_out = end;
			return neg ? -(float)INFINITY : (float)INFINITY;
		}
		if (strncasecmp(end, "#IND", 4) == 0 || strncasecmp(end, "#QNAN", 5) == 0 ||
		    strncasecmp(end, "#SNAN", 5) == 0) {
			end += (end[1] == 'I' || end[1] == 'i') ? 4 : 5;
			while (*end && !isspace((unsigned char)*end)) end++;
			if (next_out) *next_out = end;
			return (float)NAN;
		}
	}
	if (next_out) *next_out = end ? end : s;
	return v;
}

static float parse_f32(const char *s) {
	return parse_f32_next(s, NULL);
}

static double parse_f64(const char *s) {
	if (!s || !*s) return 0.0;
	while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
	char *end = NULL;
	double v = strtod(s, &end);
	if (end && end[0] == '#') {
		int neg = (s[0] == '-');
		if (strncasecmp(end, "#INF", 4) == 0) return neg ? -(double)INFINITY : (double)INFINITY;
		if (strncasecmp(end, "#IND", 4) == 0 || strncasecmp(end, "#QNAN", 5) == 0 ||
		    strncasecmp(end, "#SNAN", 5) == 0) {
			return (double)NAN;
		}
	}
	return v;
}

static int64_t parse_i64(const char *s) {
	if (!s || !*s) return 0;
	char *end = NULL;
	return strtoll(s, &end, 10);
}

static uint64_t parse_u64(const char *s) {
	if (!s || !*s) return 0;
	char *end = NULL;
	return strtoull(s, &end, 10);
}

static uint32_t parse_packed_color(const char *s) {
	if (!s || !*s) return 0;
	while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
	if (*s == '-') return (uint32_t)(int32_t)parse_i64(s);
	return (uint32_t)parse_u64(s);
}

static int hex_nibble(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
	if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
	return -1;
}

// ---- Compound property parsers ----------------------------------------------------------------

static int parse_cframe_children(xml_parser *p, const char *close_tag, float out[12]) {
	// Default identity CFrame.
	memset(out, 0, 12 * sizeof(float));
	out[3] = 1.0f;
	out[7] = 1.0f;
	out[11] = 1.0f;
	char tag[XML_MAX_NAME_LEN];
	xml_attrs attrs;
	for (;;) {
		int r = next_child_tag(&p->src, tag, sizeof(tag), &attrs, &p->scratch);
		if (r < 0) return -1;
		if (r == 0) return strcmp(tag, close_tag) == 0 ? 0 : -1;
		if (attrs.self_closing) continue;
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		const char *s = trim_text(&p->text, NULL);
		if (!s) return -1;
		float v = parse_f32(s);
		if (strcasecmp(tag, "X") == 0)
			out[0] = v;
		else if (strcasecmp(tag, "Y") == 0)
			out[1] = v;
		else if (strcasecmp(tag, "Z") == 0)
			out[2] = v;
		else if (strcasecmp(tag, "R00") == 0)
			out[3] = v;
		else if (strcasecmp(tag, "R01") == 0)
			out[4] = v;
		else if (strcasecmp(tag, "R02") == 0)
			out[5] = v;
		else if (strcasecmp(tag, "R10") == 0)
			out[6] = v;
		else if (strcasecmp(tag, "R11") == 0)
			out[7] = v;
		else if (strcasecmp(tag, "R12") == 0)
			out[8] = v;
		else if (strcasecmp(tag, "R20") == 0)
			out[9] = v;
		else if (strcasecmp(tag, "R21") == 0)
			out[10] = v;
		else if (strcasecmp(tag, "R22") == 0)
			out[11] = v;
	}
}

static int parse_vec_children(xml_parser *p, const char *close_tag, float *out, int is_color3, int comps) {
	memset(out, 0, (size_t)comps * sizeof(float));
	// Legacy 2006-2013 XML <Color3> can be either <R><G><B> children or a bare uint32 text.
	hw_buf_clear(&p->text);
	int saw_child = 0;
	for (;;) {
		int ch = src_get(&p->src);
		if (ch < 0) return -1;
		if (ch == '<') {
			int next = src_peek(&p->src);
			if (next == '!') {
				(void)src_get(&p->src);
				if (handle_bang(&p->src, saw_child ? NULL : &p->text) < 0) return -1;
				continue;
			}
			if (next == '?') {
				(void)src_get(&p->src);
				if (skip_pi(&p->src) != 0) return -1;
				continue;
			}
			if (next == '/') {
				(void)src_get(&p->src);
				char cname[XML_MAX_NAME_LEN];
				if (consume_close_tag(&p->src, cname, sizeof(cname)) != 0) return -1;
				if (strcasecmp(cname, close_tag) != 0) return -1;
				if (!saw_child && is_color3) {
					size_t n = 0;
					const char *s = trim_text(&p->text, &n);
					if (s && n > 0) {
						uint32_t packed = parse_packed_color(s);
						out[0] = (float)((packed >> 16) & 0xFFu) / 255.0f;
						out[1] = (float)((packed >> 8) & 0xFFu) / 255.0f;
						out[2] = (float)(packed & 0xFFu) / 255.0f;
					}
				}
				return 0;
			}
			saw_child = 1;
			char tag[XML_MAX_NAME_LEN];
			xml_attrs attrs;
			if (read_tag_name(&p->src, tag, sizeof(tag)) != 0) return -1;
			if (read_attrs(&p->src, &attrs, &p->scratch) != 0) return -1;
			if (attrs.self_closing) continue;
			if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
			const char *s = trim_text(&p->text, NULL);
			if (!s) return -1;
			float v = parse_f32(s);
			if (is_color3) {
				if (strcasecmp(tag, "R") == 0)
					out[0] = v;
				else if (strcasecmp(tag, "G") == 0)
					out[1] = v;
				else if (strcasecmp(tag, "B") == 0)
					out[2] = v;
			} else {
				if (strcasecmp(tag, "X") == 0)
					out[0] = v;
				else if (strcasecmp(tag, "Y") == 0)
					out[1] = v;
				else if (comps >= 3 && strcasecmp(tag, "Z") == 0)
					out[2] = v;
			}
		} else if (!saw_child) {
			if (ch == '&') {
				if (hw_buf_avail(&p->text) >= XML_MAX_PROP_BYTES) return -1;
				if (read_entity(&p->src, &p->text) != 0) return -1;
			} else if (ch == '\r') {
				if (hw_buf_avail(&p->text) >= XML_MAX_PROP_BYTES) return -1;
				if (hw_buf_append_u8(&p->text, '\r') != 0) return -1;
			} else {
				if (append_text_run(&p->src, &p->text) != 0) return -1;
			}
		}
	}
}

static int parse_property(xml_parser *p, size_t inst_idx, size_t *prop_cap, const char *tag, const xml_attrs *attrs) {
	hw_rcc_instance *in = &p->pl->instances[inst_idx];
	const char *pname = attrs->name;

	if (attrs->self_closing) {
		if (!pname[0]) return 0;
		if (strcmp(tag, "string") == 0 || strcmp(tag, "ProtectedString") == 0 || strcmp(tag, "BinaryString") == 0) {
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_STRING, "", 0, NULL);
		}
		if (strcmp(tag, "Content") == 0 || strcmp(tag, "ContentId") == 0) {
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_CONTENT, "", 0, NULL);
		}
		if (strcmp(tag, "Font") == 0) {
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_FONT, "", 0, NULL);
		}
		if (strcmp(tag, "Ref") == 0) {
			int32_t null_ref = -1;
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_REF, &null_ref, 4, NULL);
		}
		if (strcmp(tag, "bool") == 0) {
			uint8_t z = 0;
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_BOOL, &z, 1, NULL);
		}
		if (strcmp(tag, "int") == 0 || strcmp(tag, "BrickColor") == 0) {
			int32_t z = 0;
			int is_bc = strcmp(tag, "BrickColor") == 0 || strcmp(pname, "TeamColor") == 0 ||
			            strcmp(pname, "BrickColor") == 0;
			uint8_t pt = is_bc ? HW_RCC_PT_BRICKCOLOR : HW_RCC_PT_INT32;
			return inst_push_prop(in, prop_cap, pname, pt, &z, 4, NULL);
		}
		if (strcmp(tag, "token") == 0) {
			uint32_t z = 0;
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_ENUM, &z, 4, NULL);
		}
		if (strcmp(tag, "int64") == 0) {
			int64_t z = 0;
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_INT64, &z, 8, NULL);
		}
		if (strcmp(tag, "float") == 0) {
			float z = 0.0f;
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_FLOAT, &z, 4, NULL);
		}
		if (strcmp(tag, "double") == 0) {
			double z = 0.0;
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_DOUBLE, &z, 8, NULL);
		}
		if (strcmp(tag, "Color3uint8") == 0) {
			uint8_t rgb[3] = {0, 0, 0};
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_COLOR3U8, rgb, 3, NULL);
		}
		if (strcmp(tag, "Vector3") == 0 || strcmp(tag, "Color3") == 0) {
			float z[3] = {0.0f, 0.0f, 0.0f};
			uint8_t pt = strcmp(tag, "Color3") == 0 ? HW_RCC_PT_COLOR3 : HW_RCC_PT_VECTOR3;
			return inst_push_prop(in, prop_cap, pname, pt, z, sizeof(z), NULL);
		}
		if (strcmp(tag, "Vector2") == 0) {
			float z[2] = {0.0f, 0.0f};
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_VECTOR2, z, sizeof(z), NULL);
		}
		if (strcmp(tag, "CoordinateFrame") == 0) {
			float cf[12] = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_CFRAME, cf, sizeof(cf), NULL);
		}
		if (strcmp(tag, "UDim") == 0) {
			uint8_t z[8] = {0};
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_UDIM, z, sizeof(z), NULL);
		}
		if (strcmp(tag, "UDim2") == 0) {
			uint8_t z[16] = {0};
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_UDIM2, z, sizeof(z), NULL);
		}
		if (strcmp(tag, "NumberRange") == 0) {
			float z[2] = {0.0f, 0.0f};
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_NUMBERRANGE, z, sizeof(z), NULL);
		}
		if (strcmp(tag, "Rect2D") == 0) {
			float z[4] = {0.0f, 0.0f, 0.0f, 0.0f};
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_RECT, z, sizeof(z), NULL);
		}
		if (strcmp(tag, "Ray") == 0) {
			float z[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_RAY, z, sizeof(z), NULL);
		}
		if (strcmp(tag, "Vector3int16") == 0) {
			int16_t z[3] = {0, 0, 0};
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_VECTOR3INT16, z, sizeof(z), NULL);
		}
		if (strcmp(tag, "Faces") == 0 || strcmp(tag, "Axes") == 0) {
			uint8_t z = 0;
			uint8_t pt = strcmp(tag, "Faces") == 0 ? HW_RCC_PT_FACES : HW_RCC_PT_AXES;
			return inst_push_prop(in, prop_cap, pname, pt, &z, 1, NULL);
		}
		if (strcmp(tag, "PhysicalProperties") == 0) {
			uint8_t z = 0;
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_PHYSPROPS, &z, 1, NULL);
		}
		if (strcmp(tag, "SecurityCapabilities") == 0) {
			uint64_t z = 0;
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_SECURITYCAPS, &z, 8, NULL);
		}
		if (strcmp(tag, "NumberSequence") == 0 || strcmp(tag, "ColorSequence") == 0) {
			uint8_t pt = strcmp(tag, "NumberSequence") == 0 ? HW_RCC_PT_NUMBERSEQ : HW_RCC_PT_COLORSEQ;
			return inst_push_prop(in, prop_cap, pname, pt, "", 0, NULL);
		}
		return 0;
	}

	if (!pname[0]) return skip_elem_body(&p->src, tag, &p->scratch);

	if (strcmp(tag, "string") == 0 || strcmp(tag, "ProtectedString") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_STRING, hw_buf_head(&p->text), hw_buf_avail(&p->text),
		                      NULL);
	}
	if (strcmp(tag, "BinaryString") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		hw_buf_clear(&p->bin);
		const char *raw = (const char *)hw_buf_head(&p->text);
		size_t rlen = hw_buf_avail(&p->text);
		int has_b64 = 0;
		for (size_t i = 0; i < rlen; i++) {
			unsigned char c = (unsigned char)raw[i];
			if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
				has_b64 = 1;
				break;
			}
		}
		if (!has_b64) {
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_STRING, "", 0, NULL);
		}
		if (base64_decode(raw, rlen, &p->bin) == 0) {
			return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_STRING, hw_buf_head(&p->bin), hw_buf_avail(&p->bin),
			                      NULL);
		}
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_STRING, raw, rlen, NULL);
	}
	if (strcmp(tag, "bool") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		size_t n = 0;
		const char *s = trim_text(&p->text, &n);
		if (!s) return -1;
		uint8_t v = (n == 4 && strncasecmp(s, "true", 4) == 0) || (n == 1 && s[0] == '1') ? 1 : 0;
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_BOOL, &v, 1, NULL);
	}
	if (strcmp(tag, "int") == 0 || strcmp(tag, "BrickColor") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		const char *s = trim_text(&p->text, NULL);
		if (!s) return -1;
		int32_t v = (int32_t)parse_i64(s);
		int is_bc = strcmp(tag, "BrickColor") == 0 || strcmp(pname, "TeamColor") == 0 ||
		            strcmp(pname, "BrickColor") == 0;
		uint8_t pt = is_bc ? HW_RCC_PT_BRICKCOLOR : HW_RCC_PT_INT32;
		return inst_push_prop(in, prop_cap, pname, pt, &v, 4, NULL);
	}
	if (strcmp(tag, "token") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		const char *s = trim_text(&p->text, NULL);
		if (!s) return -1;
		uint32_t v = (uint32_t)parse_u64(s);
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_ENUM, &v, 4, NULL);
	}
	if (strcmp(tag, "int64") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		const char *s = trim_text(&p->text, NULL);
		if (!s) return -1;
		int64_t v = parse_i64(s);
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_INT64, &v, 8, NULL);
	}
	if (strcmp(tag, "float") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		const char *s = trim_text(&p->text, NULL);
		if (!s) return -1;
		float v = parse_f32(s);
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_FLOAT, &v, 4, NULL);
	}
	if (strcmp(tag, "double") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		const char *s = trim_text(&p->text, NULL);
		if (!s) return -1;
		double v = parse_f64(s);
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_DOUBLE, &v, 8, NULL);
	}
	if (strcmp(tag, "Color3uint8") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		const char *s = trim_text(&p->text, NULL);
		if (!s) return -1;
		uint32_t packed = parse_packed_color(s);
		uint8_t rgb[3] = {(uint8_t)((packed >> 16) & 0xFFu), (uint8_t)((packed >> 8) & 0xFFu),
		                  (uint8_t)(packed & 0xFFu)};
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_COLOR3U8, rgb, 3, NULL);
	}
	if (strcmp(tag, "Vector3") == 0) {
		float v[3];
		if (parse_vec_children(p, "Vector3", v, 0, 3) != 0) return -1;
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_VECTOR3, v, sizeof(v), NULL);
	}
	if (strcmp(tag, "Vector2") == 0) {
		float v[2];
		if (parse_vec_children(p, "Vector2", v, 0, 2) != 0) return -1;
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_VECTOR2, v, sizeof(v), NULL);
	}
	if (strcmp(tag, "Color3") == 0) {
		float v[3];
		if (parse_vec_children(p, "Color3", v, 1, 3) != 0) return -1;
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_COLOR3, v, sizeof(v), NULL);
	}
	if (strcmp(tag, "CoordinateFrame") == 0) {
		float cf[12];
		if (parse_cframe_children(p, "CoordinateFrame", cf) != 0) return -1;
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_CFRAME, cf, sizeof(cf), NULL);
	}
	if (strcmp(tag, "OptionalCoordinateFrame") == 0) {
		float cf[12] = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
		int has_cf = 0;
		char ctag[XML_MAX_NAME_LEN];
		xml_attrs cattrs;
		for (;;) {
			int r = next_child_tag(&p->src, ctag, sizeof(ctag), &cattrs, &p->scratch);
			if (r < 0) return -1;
			if (r == 0) {
				if (strcmp(ctag, "OptionalCoordinateFrame") != 0) return -1;
				break;
			}
			if (strcmp(ctag, "CFrame") == 0) {
				if (cattrs.self_closing) {
					float id[12] = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
					memcpy(cf, id, sizeof(cf));
				} else if (parse_cframe_children(p, "CFrame", cf) != 0) {
					return -1;
				}
				has_cf = 1;
			} else if (!cattrs.self_closing) {
				if (skip_elem_body(&p->src, ctag, &p->scratch) != 0) return -1;
			}
		}
		if (has_cf) return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_CFRAME, cf, sizeof(cf), NULL);
		return 0;
	}
	if (strcmp(tag, "UDim") == 0) {
		float scale = 0.0f;
		int32_t offset = 0;
		char ctag[XML_MAX_NAME_LEN];
		xml_attrs cattrs;
		for (;;) {
			int r = next_child_tag(&p->src, ctag, sizeof(ctag), &cattrs, &p->scratch);
			if (r < 0) return -1;
			if (r == 0) {
				if (strcmp(ctag, "UDim") != 0) return -1;
				break;
			}
			if (cattrs.self_closing) continue;
			if (read_elem_text(&p->src, ctag, &p->text, &p->scratch) != 0) return -1;
			const char *s = trim_text(&p->text, NULL);
			if (!s) return -1;
			if (strcasecmp(ctag, "S") == 0)
				scale = parse_f32(s);
			else if (strcasecmp(ctag, "O") == 0)
				offset = (int32_t)parse_i64(s);
		}
		uint8_t raw[8];
		memcpy(raw, &scale, 4);
		memcpy(raw + 4, &offset, 4);
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_UDIM, raw, sizeof(raw), NULL);
	}
	if (strcmp(tag, "UDim2") == 0) {
		float sx = 0.0f, sy = 0.0f;
		int32_t ox = 0, oy = 0;
		char ctag[XML_MAX_NAME_LEN];
		xml_attrs cattrs;
		for (;;) {
			int r = next_child_tag(&p->src, ctag, sizeof(ctag), &cattrs, &p->scratch);
			if (r < 0) return -1;
			if (r == 0) {
				if (strcmp(ctag, "UDim2") != 0) return -1;
				break;
			}
			if (cattrs.self_closing) continue;
			if (read_elem_text(&p->src, ctag, &p->text, &p->scratch) != 0) return -1;
			const char *s = trim_text(&p->text, NULL);
			if (!s) return -1;
			if (strcasecmp(ctag, "XS") == 0)
				sx = parse_f32(s);
			else if (strcasecmp(ctag, "XO") == 0)
				ox = (int32_t)parse_i64(s);
			else if (strcasecmp(ctag, "YS") == 0)
				sy = parse_f32(s);
			else if (strcasecmp(ctag, "YO") == 0)
				oy = (int32_t)parse_i64(s);
		}
		uint8_t raw[16];
		memcpy(raw, &sx, 4);
		memcpy(raw + 4, &ox, 4);
		memcpy(raw + 8, &sy, 4);
		memcpy(raw + 12, &oy, 4);
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_UDIM2, raw, sizeof(raw), NULL);
	}
	if (strcmp(tag, "Ref") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		size_t n = 0;
		const char *s = trim_text(&p->text, &n);
		if (!s) return -1;
		int32_t placeholder = -1;
		size_t pidx = 0;
		if (inst_push_prop(in, prop_cap, pname, HW_RCC_PT_REF, &placeholder, 4, &pidx) != 0) return -1;
		if (n > 0 && !(n == 4 && strncasecmp(s, "null", 4) == 0) && !(n == 3 && strncasecmp(s, "nil", 3) == 0)) {
			// Copy trimmed string so fixup doesn't carry trailing whitespace.
			char refbuf[XML_MAX_NAME_LEN];
			if (n >= sizeof(refbuf)) n = sizeof(refbuf) - 1;
			memcpy(refbuf, s, n);
			refbuf[n] = '\0';
			if (parser_add_ref_fixup(p, inst_idx, pidx, refbuf) != 0) return -1;
		}
		return 0;
	}
	if (strcmp(tag, "Content") == 0 || strcmp(tag, "ContentId") == 0) {
		hw_buf_clear(&p->bin);
		hw_buf_clear(&p->text);
		int saw_child = 0;
		for (;;) {
			int ch = src_get(&p->src);
			if (ch < 0) return -1;
			if (ch == '<') {
				int next = src_peek(&p->src);
				if (next == '!') {
					(void)src_get(&p->src);
					if (handle_bang(&p->src, saw_child ? NULL : &p->text) < 0) return -1;
					continue;
				}
				if (next == '?') {
					(void)src_get(&p->src);
					if (skip_pi(&p->src) != 0) return -1;
					continue;
				}
				if (next == '/') {
					(void)src_get(&p->src);
					char cname[XML_MAX_NAME_LEN];
					if (consume_close_tag(&p->src, cname, sizeof(cname)) != 0) return -1;
					if (strcmp(cname, tag) != 0) return -1;
					if (!saw_child) {
						size_t ulen = 0;
						const char *u = trim_text(&p->text, &ulen);
						if (u && ulen > 0 && hw_buf_append(&p->bin, u, ulen) != 0) return -1;
					}
					break;
				}
				saw_child = 1;
				char ctag[XML_MAX_NAME_LEN];
				xml_attrs cattrs;
				if (read_tag_name(&p->src, ctag, sizeof(ctag)) != 0) return -1;
				if (read_attrs(&p->src, &cattrs, &p->scratch) != 0) return -1;
				if (cattrs.self_closing) continue;
				if (strcmp(ctag, "url") == 0 || strcmp(ctag, "uri") == 0) {
					if (read_elem_text(&p->src, ctag, &p->text, &p->scratch) != 0) return -1;
					hw_buf_clear(&p->bin);
					size_t ulen = 0;
					const char *u = trim_text(&p->text, &ulen);
					if (u && ulen > 0 && hw_buf_append(&p->bin, u, ulen) != 0) return -1;
				} else {
					if (skip_elem_body(&p->src, ctag, &p->scratch) != 0) return -1;
				}
			} else if (!saw_child) {
				if (ch == '&') {
					if (hw_buf_avail(&p->text) >= XML_MAX_PROP_BYTES) return -1;
					if (read_entity(&p->src, &p->text) != 0) return -1;
				} else if (ch == '\r') {
					if (hw_buf_avail(&p->text) >= XML_MAX_PROP_BYTES) return -1;
					if (src_peek(&p->src) == '\n') (void)src_get(&p->src);
					if (hw_buf_append_u8(&p->text, '\n') != 0) return -1;
				} else {
					if (append_text_run(&p->src, &p->text) != 0) return -1;
				}
			}
		}
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_CONTENT, hw_buf_head(&p->bin), hw_buf_avail(&p->bin),
		                      NULL);
	}
	if (strcmp(tag, "SharedString") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		size_t n = 0;
		const char *s = trim_text(&p->text, &n);
		if (!s) return -1;
		if (n == 0) return 0;
		char md5[XML_MAX_NAME_LEN];
		if (n >= sizeof(md5)) n = sizeof(md5) - 1;
		memcpy(md5, s, n);
		md5[n] = '\0';
		uint32_t sidx = 0;
		if (parser_get_or_add_sstr(p, md5, &sidx) != 0) return -1;
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_SHAREDSTRING, &sidx, 4, NULL);
	}
	if (strcmp(tag, "UniqueId") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		size_t n = 0;
		const char *s = trim_text(&p->text, &n);
		if (!s) return -1;
		if (n == 32 || n == 36) {
			uint8_t uid[16];
			size_t out_i = 0;
			int hi = -1;
			int ok = 1;
			for (size_t i = 0; i < n; i++) {
				if (n == 36 && (i == 8 || i == 13 || i == 18 || i == 23)) {
					if (s[i] != '-') {
						ok = 0;
						break;
					}
					continue;
				}
				int nib = hex_nibble(s[i]);
				if (nib < 0) {
					ok = 0;
					break;
				}
				if (hi < 0) {
					hi = nib;
				} else {
					if (out_i >= 16) {
						ok = 0;
						break;
					}
					uid[out_i++] = (uint8_t)((hi << 4) | nib);
					hi = -1;
				}
			}
			if (ok && hi < 0 && out_i == 16) {
				return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_UNIQUEID, uid, 16, NULL);
			}
		}
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_UNIQUEID, s, n, NULL);
	}
	if (strcmp(tag, "SecurityCapabilities") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		const char *s = trim_text(&p->text, NULL);
		if (!s) return -1;
		uint64_t v = parse_u64(s);
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_SECURITYCAPS, &v, 8, NULL);
	}
	if (strcmp(tag, "Font") == 0) {
		hw_buf_clear(&p->bin);
		int have_family = 0;
		char ctag[XML_MAX_NAME_LEN];
		xml_attrs cattrs;
		for (;;) {
			int r = next_child_tag(&p->src, ctag, sizeof(ctag), &cattrs, &p->scratch);
			if (r < 0) return -1;
			if (r == 0) {
				if (strcmp(ctag, "Font") != 0) return -1;
				break;
			}
			if (cattrs.self_closing) continue;
			if (strcmp(ctag, "Family") == 0 || (!have_family && strcmp(ctag, "CachedFaceId") == 0)) {
				int is_family = (strcmp(ctag, "Family") == 0);
				hw_buf_clear(&p->text);
				int saw_fchild = 0;
				for (;;) {
					int ch = src_get(&p->src);
					if (ch < 0) return -1;
					if (ch == '<') {
						int next = src_peek(&p->src);
						if (next == '!') {
							(void)src_get(&p->src);
							if (handle_bang(&p->src, saw_fchild ? NULL : &p->text) < 0) return -1;
							continue;
						}
						if (next == '?') {
							(void)src_get(&p->src);
							if (skip_pi(&p->src) != 0) return -1;
							continue;
						}
						if (next == '/') {
							(void)src_get(&p->src);
							char cname[XML_MAX_NAME_LEN];
							if (consume_close_tag(&p->src, cname, sizeof(cname)) != 0) return -1;
							if (strcmp(cname, ctag) != 0) return -1;
							if (!saw_fchild) {
								size_t flen = 0;
								const char *fu = trim_text(&p->text, &flen);
								if (fu && flen > 0) {
									hw_buf_clear(&p->bin);
									if (hw_buf_append(&p->bin, fu, flen) != 0) return -1;
									if (is_family) have_family = 1;
								}
							}
							break;
						}
						saw_fchild = 1;
						char ftag[XML_MAX_NAME_LEN];
						xml_attrs fattrs;
						if (read_tag_name(&p->src, ftag, sizeof(ftag)) != 0) return -1;
						if (read_attrs(&p->src, &fattrs, &p->scratch) != 0) return -1;
						if (fattrs.self_closing) continue;
						if (strcmp(ftag, "url") == 0 || strcmp(ftag, "uri") == 0) {
							if (read_elem_text(&p->src, ftag, &p->text, &p->scratch) != 0) return -1;
							hw_buf_clear(&p->bin);
							size_t flen = 0;
							const char *fu = trim_text(&p->text, &flen);
							if (fu && flen > 0) {
								if (hw_buf_append(&p->bin, fu, flen) != 0) return -1;
								if (is_family) have_family = 1;
							}
						} else {
							if (skip_elem_body(&p->src, ftag, &p->scratch) != 0) return -1;
						}
					} else if (!saw_fchild) {
						if (ch == '&') {
							if (hw_buf_avail(&p->text) >= XML_MAX_PROP_BYTES) return -1;
							if (read_entity(&p->src, &p->text) != 0) return -1;
						} else if (ch == '\r') {
							if (hw_buf_avail(&p->text) >= XML_MAX_PROP_BYTES) return -1;
							if (src_peek(&p->src) == '\n') (void)src_get(&p->src);
							if (hw_buf_append_u8(&p->text, '\n') != 0) return -1;
						} else {
							if (append_text_run(&p->src, &p->text) != 0) return -1;
						}
					}
				}
			} else {
				if (skip_elem_body(&p->src, ctag, &p->scratch) != 0) return -1;
			}
		}
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_FONT, hw_buf_head(&p->bin), hw_buf_avail(&p->bin), NULL);
	}
	if (strcmp(tag, "NumberRange") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		const char *s = trim_text(&p->text, NULL);
		if (!s) return -1;
		const char *end1 = NULL;
		float lo = parse_f32_next(s, &end1);
		const char *end2 = NULL;
		float hi = (end1 && end1 != s) ? parse_f32_next(end1, &end2) : lo;
		if (!end2 || end2 == end1) hi = lo;
		float v[2] = {lo, hi};
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_NUMBERRANGE, v, sizeof(v), NULL);
	}
	if (strcmp(tag, "Rect2D") == 0) {
		float rect[4] = {0.0f, 0.0f, 0.0f, 0.0f};
		char ctag[XML_MAX_NAME_LEN];
		xml_attrs cattrs;
		for (;;) {
			int r = next_child_tag(&p->src, ctag, sizeof(ctag), &cattrs, &p->scratch);
			if (r < 0) return -1;
			if (r == 0) {
				if (strcmp(ctag, "Rect2D") != 0) return -1;
				break;
			}
			if (cattrs.self_closing) continue;
			if (strcasecmp(ctag, "min") == 0) {
				if (parse_vec_children(p, "min", &rect[0], 0, 2) != 0) return -1;
			} else if (strcasecmp(ctag, "max") == 0) {
				if (parse_vec_children(p, "max", &rect[2], 0, 2) != 0) return -1;
			} else {
				if (skip_elem_body(&p->src, ctag, &p->scratch) != 0) return -1;
			}
		}
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_RECT, rect, sizeof(rect), NULL);
	}
	if (strcmp(tag, "Ray") == 0) {
		float ray[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
		char ctag[XML_MAX_NAME_LEN];
		xml_attrs cattrs;
		for (;;) {
			int r = next_child_tag(&p->src, ctag, sizeof(ctag), &cattrs, &p->scratch);
			if (r < 0) return -1;
			if (r == 0) {
				if (strcmp(ctag, "Ray") != 0) return -1;
				break;
			}
			if (cattrs.self_closing) continue;
			if (strcasecmp(ctag, "origin") == 0) {
				if (parse_vec_children(p, "origin", &ray[0], 0, 3) != 0) return -1;
			} else if (strcasecmp(ctag, "direction") == 0) {
				if (parse_vec_children(p, "direction", &ray[3], 0, 3) != 0) return -1;
			} else {
				if (skip_elem_body(&p->src, ctag, &p->scratch) != 0) return -1;
			}
		}
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_RAY, ray, sizeof(ray), NULL);
	}
	if (strcmp(tag, "PhysicalProperties") == 0) {
		uint8_t flags = 0;
		float vals[6] = {0.7f, 0.3f, 0.5f, 1.0f, 1.0f, 1.0f};
		char ctag[XML_MAX_NAME_LEN];
		xml_attrs cattrs;
		for (;;) {
			int r = next_child_tag(&p->src, ctag, sizeof(ctag), &cattrs, &p->scratch);
			if (r < 0) return -1;
			if (r == 0) {
				if (strcmp(ctag, "PhysicalProperties") != 0) return -1;
				break;
			}
			if (cattrs.self_closing) continue;
			if (read_elem_text(&p->src, ctag, &p->text, &p->scratch) != 0) return -1;
			size_t n = 0;
			const char *s = trim_text(&p->text, &n);
			if (!s) return -1;
			if (strcasecmp(ctag, "CustomPhysics") == 0) {
				if ((n == 4 && strncasecmp(s, "true", 4) == 0) || (n == 1 && s[0] == '1')) flags |= 1u;
			} else if (strcasecmp(ctag, "Density") == 0) {
				vals[0] = parse_f32(s);
			} else if (strcasecmp(ctag, "Friction") == 0) {
				vals[1] = parse_f32(s);
			} else if (strcasecmp(ctag, "Elasticity") == 0) {
				vals[2] = parse_f32(s);
			} else if (strcasecmp(ctag, "FrictionWeight") == 0) {
				vals[3] = parse_f32(s);
			} else if (strcasecmp(ctag, "ElasticityWeight") == 0) {
				vals[4] = parse_f32(s);
			} else if (strcasecmp(ctag, "AcousticAbsorption") == 0) {
				vals[5] = parse_f32(s);
				flags |= 2u;
			}
		}
		if ((flags & 1u) == 0) flags = 0;
		uint8_t raw[1 + 24];
		size_t rlen = 1;
		raw[0] = flags;
		if ((flags & 1u) != 0) {
			memcpy(raw + rlen, vals, 20);
			rlen += 20;
		}
		if ((flags & 2u) != 0) {
			memcpy(raw + rlen, &vals[5], 4);
			rlen += 4;
		}
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_PHYSPROPS, raw, rlen, NULL);
	}
	if (strcmp(tag, "Vector3int16") == 0) {
		int16_t v[3] = {0, 0, 0};
		char ctag[XML_MAX_NAME_LEN];
		xml_attrs cattrs;
		for (;;) {
			int r = next_child_tag(&p->src, ctag, sizeof(ctag), &cattrs, &p->scratch);
			if (r < 0) return -1;
			if (r == 0) {
				if (strcmp(ctag, "Vector3int16") != 0) return -1;
				break;
			}
			if (cattrs.self_closing) continue;
			if (read_elem_text(&p->src, ctag, &p->text, &p->scratch) != 0) return -1;
			const char *s = trim_text(&p->text, NULL);
			if (!s) return -1;
			int16_t val = (int16_t)parse_i64(s);
			if (strcasecmp(ctag, "X") == 0)
				v[0] = val;
			else if (strcasecmp(ctag, "Y") == 0)
				v[1] = val;
			else if (strcasecmp(ctag, "Z") == 0)
				v[2] = val;
		}
		return inst_push_prop(in, prop_cap, pname, HW_RCC_PT_VECTOR3INT16, v, sizeof(v), NULL);
	}
	if (strcmp(tag, "Faces") == 0 || strcmp(tag, "Axes") == 0) {
		uint8_t mask = 0;
		char ctag[XML_MAX_NAME_LEN];
		xml_attrs cattrs;
		for (;;) {
			int r = next_child_tag(&p->src, ctag, sizeof(ctag), &cattrs, &p->scratch);
			if (r < 0) return -1;
			if (r == 0) {
				if (strcmp(ctag, tag) != 0) return -1;
				break;
			}
			if (cattrs.self_closing) continue;
			if (read_elem_text(&p->src, ctag, &p->text, &p->scratch) != 0) return -1;
			const char *s = trim_text(&p->text, NULL);
			if (s && (strcasecmp(ctag, "faces") == 0 || strcasecmp(ctag, "axes") == 0)) mask = (uint8_t)parse_u64(s);
		}
		uint8_t pt = strcmp(tag, "Faces") == 0 ? HW_RCC_PT_FACES : HW_RCC_PT_AXES;
		return inst_push_prop(in, prop_cap, pname, pt, &mask, 1, NULL);
	}
	if (strcmp(tag, "NumberSequence") == 0 || strcmp(tag, "ColorSequence") == 0) {
		if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
		size_t slen = 0;
		const char *s = trim_text(&p->text, &slen);
		if (!s) return -1;
		uint8_t pt = strcmp(tag, "NumberSequence") == 0 ? HW_RCC_PT_NUMBERSEQ : HW_RCC_PT_COLORSEQ;
		return inst_push_prop(in, prop_cap, pname, pt, s, slen, NULL);
	}

	// Unknown or complex property: skip cleanly.
	return skip_elem_body(&p->src, tag, &p->scratch);
}

static int parse_properties(xml_parser *p, size_t inst_idx) {
	size_t prop_cap = p->pl->instances[inst_idx].prop_count;
	char tag[XML_MAX_NAME_LEN];
	xml_attrs attrs;
	for (;;) {
		int r = next_child_tag(&p->src, tag, sizeof(tag), &attrs, &p->scratch);
		if (r < 0) return -1;
		if (r == 0) return strcmp(tag, "Properties") == 0 ? 0 : -1;
		if (parse_property(p, inst_idx, &prop_cap, tag, &attrs) != 0) return -1;
	}
}

static int parse_shared_strings(xml_parser *p) {
	char tag[XML_MAX_NAME_LEN];
	xml_attrs attrs;
	for (;;) {
		int r = next_child_tag(&p->src, tag, sizeof(tag), &attrs, &p->scratch);
		if (r < 0) return -1;
		if (r == 0) return strcmp(tag, "SharedStrings") == 0 ? 0 : -1;
		if (attrs.self_closing) {
			if (strcmp(tag, "SharedString") == 0 && attrs.md5[0]) {
				uint32_t sidx = 0;
				if (parser_get_or_add_sstr(p, attrs.md5, &sidx) != 0) return -1;
			}
			continue;
		}
		if (strcmp(tag, "SharedString") == 0 && attrs.md5[0]) {
			if (read_elem_text(&p->src, tag, &p->text, &p->scratch) != 0) return -1;
			uint32_t sidx = 0;
			if (parser_get_or_add_sstr(p, attrs.md5, &sidx) != 0) return -1;
			hw_buf_clear(&p->bin);
			const char *raw = (const char *)hw_buf_head(&p->text);
			size_t rlen = hw_buf_avail(&p->text);
			int has_b64 = 0;
			for (size_t i = 0; i < rlen; i++) {
				unsigned char c = (unsigned char)raw[i];
				if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
					has_b64 = 1;
					break;
				}
			}
			const uint8_t *src_bytes = (const uint8_t *)raw;
			size_t slen = rlen;
			if (!has_b64) {
				slen = 0;
			} else if (base64_decode(raw, rlen, &p->bin) == 0) {
				src_bytes = hw_buf_head(&p->bin);
				slen = hw_buf_avail(&p->bin);
			}
			char *copy = malloc(slen + 1);
			if (!copy) return -1;
			if (slen) memcpy(copy, src_bytes, slen);
			copy[slen] = '\0';
			free(p->pl->shared_strings[sidx]);
			p->pl->shared_strings[sidx] = copy;
			p->pl->shared_string_lens[sidx] = slen;
		} else {
			if (skip_elem_body(&p->src, tag, &p->scratch) != 0) return -1;
		}
	}
}

static int parse_item(xml_parser *p, int32_t parent, const xml_attrs *attrs, unsigned depth) {
	if (depth >= XML_MAX_DEPTH) {
		set_err(p->err, p->err_cap, "XML nesting depth exceeded");
		return -1;
	}
	const char *cname = attrs->cls[0] ? attrs->cls : "Instance";
	int32_t ref = -1;
	if (parser_add_instance(p, cname, attrs->referent, parent, &ref) != 0) return -1;
	if (attrs->self_closing) return 0;

	char tag[XML_MAX_NAME_LEN];
	xml_attrs cattrs;
	for (;;) {
		int r = next_child_tag(&p->src, tag, sizeof(tag), &cattrs, &p->scratch);
		if (r < 0) return -1;
		if (r == 0) return strcmp(tag, "Item") == 0 ? 0 : -1;
		if (strcmp(tag, "Properties") == 0) {
			if (!cattrs.self_closing && parse_properties(p, (size_t)ref) != 0) return -1;
		} else if (strcmp(tag, "Item") == 0) {
			if (parse_item(p, ref, &cattrs, depth + 1) != 0) return -1;
		} else {
			if (!cattrs.self_closing && skip_elem_body(&p->src, tag, &p->scratch) != 0) return -1;
		}
	}
}

static int parser_run(xml_parser *p) {
	// Skip optional UTF-8 BOM.
	if (src_peek(&p->src) == 0xEF) {
		(void)src_get(&p->src);
		if (src_peek(&p->src) != 0xBB) {
			set_err(p->err, p->err_cap, "invalid UTF-8 BOM");
			return -1;
		}
		(void)src_get(&p->src);
		if (src_peek(&p->src) != 0xBF) {
			set_err(p->err, p->err_cap, "invalid UTF-8 BOM");
			return -1;
		}
		(void)src_get(&p->src);
	}

	// Find root <roblox> element (rejecting non-whitespace text before root).
	src_skip_ws(&p->src);
	char root_tag[XML_MAX_NAME_LEN];
	xml_attrs root_attrs;
	int r = next_child_tag(&p->src, root_tag, sizeof(root_tag), &root_attrs, &p->scratch);
	if (r != 1 || strcmp(root_tag, "roblox") != 0) {
		set_err(p->err, p->err_cap, "missing <roblox> root element");
		return -1;
	}
	if (!root_attrs.self_closing) {
		char tag[XML_MAX_NAME_LEN];
		xml_attrs attrs;
		for (;;) {
			int cr = next_child_tag(&p->src, tag, sizeof(tag), &attrs, &p->scratch);
			if (cr < 0) {
				set_err(p->err, p->err_cap, "truncated or malformed XML place");
				return -1;
			}
			if (cr == 0) {
				if (strcmp(tag, "roblox") != 0) {
					set_err(p->err, p->err_cap, "mismatched closing tag for <roblox>");
					return -1;
				}
				break;
			}
			if (strcmp(tag, "Item") == 0) {
				if (parse_item(p, -1, &attrs, 0) != 0) {
					if (p->err && p->err_cap && !p->err[0]) {
						set_err(p->err, p->err_cap, "malformed <Item> in XML place");
					}
					return -1;
				}
			} else if (strcmp(tag, "SharedStrings") == 0) {
				if (!attrs.self_closing && parse_shared_strings(p) != 0) {
					set_err(p->err, p->err_cap, "malformed <SharedStrings> in XML place");
					return -1;
				}
			} else {
				if (!attrs.self_closing && skip_elem_body(&p->src, tag, &p->scratch) != 0) {
					set_err(p->err, p->err_cap, "malformed XML element");
					return -1;
				}
			}
		}
	}

	if (p->src.err) {
		set_err(p->err, p->err_cap, "I/O error reading XML place");
		return -1;
	}

	// Resolve all <Ref> properties against the referent table.
	for (size_t i = 0; i < p->fixup_count; i++) {
		uint32_t target = 0;
		if (smap_get(&p->ref_map, p->fixups[i].referent, &target)) {
			int32_t tref = (int32_t)target;
			hw_rcc_prop *pr = &p->pl->instances[p->fixups[i].inst_idx].props[p->fixups[i].prop_idx];
			if (pr->raw && pr->raw_len >= 4) memcpy(pr->raw, &tref, 4);
		}
	}
	return 0;
}

static void parser_cleanup(xml_parser *p) {
	smap_free(&p->class_map);
	smap_free(&p->ref_map);
	smap_free(&p->sstr_map);
	for (size_t i = 0; i < p->fixup_count; i++) free(p->fixups[i].referent);
	free(p->fixups);
	hw_buf_free(&p->text);
	hw_buf_free(&p->scratch);
	hw_buf_free(&p->bin);
	free(p->src.fbuf);
}

int hw_rcc_place_load_xml_mem(const uint8_t *data, size_t len, hw_rcc_place *out, char *err, size_t err_cap) {
	if (!data || !out) {
		set_err(err, err_cap, "invalid arguments");
		return -1;
	}
	memset(out, 0, sizeof(*out));
	if (err && err_cap > 0) err[0] = '\0';

	xml_parser p;
	memset(&p, 0, sizeof(p));
	p.src.buf = data;
	p.src.len = len;
	p.pl = out;
	p.err = err;
	p.err_cap = err_cap;

	int rc = parser_run(&p);
	parser_cleanup(&p);
	if (rc != 0) hw_rcc_place_free(out);
	return rc;
}

int hw_rcc_place_load_xml_file(const char *path, hw_rcc_place *out, char *err, size_t err_cap) {
	if (!path || !out) {
		set_err(err, err_cap, "invalid arguments");
		return -1;
	}
	memset(out, 0, sizeof(*out));
	if (err && err_cap > 0) err[0] = '\0';

	FILE *f = fopen(path, "rb");
	if (!f) {
		set_err(err, err_cap, "cannot open place file");
		return -1;
	}
	uint8_t *fbuf = malloc(XML_IO_BUF_CAP);
	if (!fbuf) {
		fclose(f);
		set_err(err, err_cap, "oom");
		return -1;
	}

	xml_parser p;
	memset(&p, 0, sizeof(p));
	p.src.fp = f;
	p.src.fbuf = fbuf;
	p.pl = out;
	p.err = err;
	p.err_cap = err_cap;

	int rc = parser_run(&p);
	fclose(f);
	parser_cleanup(&p);
	if (rc != 0) hw_rcc_place_free(out);
	return rc;
}
