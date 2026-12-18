/*
 * server/hdr_norm.h implementation: response header canonicalizer, deduplicator, and RFC 9110
 * HTTP date and conditional request helpers.
 */
#if !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "hdr_norm.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

typedef struct hdr_lit {
	const char *str;
	size_t len;
} hdr_lit;

#define HDR_LIT(s) {s, sizeof(s) - 1}

static const hdr_lit STRIP_HEADERS[] = {
    HDR_LIT("Server"),    HDR_LIT("X-Powered-By"), HDR_LIT("X-AspNet-Version"), HDR_LIT("X-AspNetMvc-Version"),
    HDR_LIT("X-Runtime"), HDR_LIT("X-Generator"),
};

static const hdr_lit SINGLETON_HEADERS[] = {
    HDR_LIT("Content-Type"),
    HDR_LIT("Content-Length"),
    HDR_LIT("Content-Encoding"),
    HDR_LIT("Content-Range"),
    HDR_LIT("Accept-Ranges"),
    HDR_LIT("Cache-Control"),
    HDR_LIT("ETag"),
    HDR_LIT("Last-Modified"),
    HDR_LIT("Expires"),
    HDR_LIT("Age"),
    HDR_LIT("Date"),
    HDR_LIT("Location"),
    HDR_LIT("Access-Control-Allow-Origin"),
    HDR_LIT("Access-Control-Allow-Credentials"),
    HDR_LIT("Access-Control-Allow-Methods"),
    HDR_LIT("Access-Control-Allow-Headers"),
    HDR_LIT("Access-Control-Expose-Headers"),
    HDR_LIT("Access-Control-Max-Age"),
    HDR_LIT("Cross-Origin-Opener-Policy"),
    HDR_LIT("Cross-Origin-Embedder-Policy"),
    HDR_LIT("Cross-Origin-Resource-Policy"),
    HDR_LIT("Strict-Transport-Security"),
    HDR_LIT("X-Content-Type-Options"),
    HDR_LIT("X-Frame-Options"),
    HDR_LIT("Referrer-Policy"),
    HDR_LIT("Content-Security-Policy"),
    HDR_LIT("Origin-Agent-Cluster"),
    HDR_LIT("X-Cache-Status"),
};

static const char *const DOW_NAMES[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char *const MON_NAMES[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

static unsigned char ascii_lower(unsigned char c) {
	if (c >= 'A' && c <= 'Z') return (unsigned char)(c + ('a' - 'A'));
	return c;
}

static int ascii_eq_ci_n(const char *a, size_t a_len, const char *b, size_t b_len) {
	if (a_len != b_len) return 0;
	for (size_t i = 0; i < a_len; i++) {
		if (ascii_lower((unsigned char)a[i]) != ascii_lower((unsigned char)b[i])) return 0;
	}
	return 1;
}

static int ascii_eq_ci_cstr(const char *a, size_t a_len, const char *b) {
	return ascii_eq_ci_n(a, a_len, b, strlen(b));
}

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

static inline int is_tchar(unsigned char c) {
	return TCHAR_LUT[c];
}

// Reject NUL, CR, LF, DEL, and non-HTAB control characters in field values.
static int value_is_safe(const char *val, size_t len) {
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)val[i];
		if (c == '\0' || c == '\r' || c == '\n' || c == 0x7f) return 0;
		if (c < 0x20 && c != '\t') return 0;
	}
	return 1;
}

static void trim_ows(const char **p, size_t *len) {
	const char *s = *p;
	size_t n = *len;
	while (n > 0 && (s[0] == ' ' || s[0] == '\t')) {
		s++;
		n--;
	}
	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) {
		n--;
	}
	*p = s;
	*len = n;
}

static int is_strip_header(const char *name, size_t name_len) {
	unsigned char c0 = ascii_lower((unsigned char)name[0]);
	if (c0 == 's') return name_len == 6 && ascii_eq_ci_n(name, 6, "Server", 6);
	if (c0 != 'x' || name_len < 9 || name_len > 19) return 0;
	for (size_t i = 1; i < sizeof(STRIP_HEADERS) / sizeof(STRIP_HEADERS[0]); i++) {
		if (name_len == STRIP_HEADERS[i].len &&
		    ascii_eq_ci_n(name, name_len, STRIP_HEADERS[i].str, STRIP_HEADERS[i].len)) {
			return 1;
		}
	}
	return 0;
}

static const hdr_lit *find_singleton_canonical_idx(const char *name, size_t name_len, int *idx_out) {
	if (name_len < 3 || name_len > 32) return NULL;
	unsigned char c0 = ascii_lower((unsigned char)name[0]);
	// Fast reject by initial character: singletons start only with a,c,d,e,l,o,r,s,x.
	switch (c0) {
	case 'a':
	case 'c':
	case 'd':
	case 'e':
	case 'l':
	case 'o':
	case 'r':
	case 's':
	case 'x':
		break;
	default:
		return NULL;
	}
	size_t count = sizeof(SINGLETON_HEADERS) / sizeof(SINGLETON_HEADERS[0]);
	for (size_t i = 0; i < count; i++) {
		if (name_len == SINGLETON_HEADERS[i].len && ascii_lower((unsigned char)SINGLETON_HEADERS[i].str[0]) == c0 &&
		    ascii_eq_ci_n(name, name_len, SINGLETON_HEADERS[i].str, SINGLETON_HEADERS[i].len)) {
			if (idx_out) *idx_out = (int)i;
			return &SINGLETON_HEADERS[i];
		}
	}
	return NULL;
}

static const hdr_lit *find_singleton_canonical(const char *name, size_t name_len) {
	return find_singleton_canonical_idx(name, name_len, NULL);
}

static int hdr_list_find(const hw_hdr_list *hl, const char *name, size_t name_len) {
	for (size_t i = 0; i < hl->count; i++) {
		if (ascii_eq_ci_cstr(name, name_len, hl->items[i].name)) return (int)i;
	}
	return -1;
}

static int vary_has_token(const char *existing, const char *tok, size_t tok_len) {
	const char *p = existing;
	while (*p) {
		const char *comma = strchr(p, ',');
		size_t seg_len = comma ? (size_t)(comma - p) : strlen(p);
		const char *seg = p;
		trim_ows(&seg, &seg_len);
		if (ascii_eq_ci_n(seg, seg_len, tok, tok_len)) return 1;
		if (!comma) break;
		p = comma + 1;
	}
	return 0;
}

static int hdr_list_merge_vary(hw_hdr_list *hl, const char *val, size_t val_len) {
	int idx = hdr_list_find(hl, "Vary", 4);
	size_t pos = 0;

	while (pos < val_len) {
		size_t start = pos;
		while (pos < val_len && val[pos] != ',') pos++;
		const char *tok = val + start;
		size_t tok_len = pos - start;
		if (pos < val_len && val[pos] == ',') pos++;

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

		if (idx >= 0 && strcmp(hl->items[idx].value, "*") == 0) return 0;

		if (idx < 0) {
			if (hl->count >= HW_HDR_LIST_MAX) return -1;
			if (tok_len >= HW_HDR_VAL_MAX) return -1;
			idx = (int)hl->count++;
			memcpy(hl->items[idx].name, "Vary", 5);
			memcpy(hl->items[idx].value, tok, tok_len);
			hl->items[idx].value[tok_len] = '\0';
			continue;
		}

		if (vary_has_token(hl->items[idx].value, tok, tok_len)) continue;

		size_t cur_len = strlen(hl->items[idx].value);
		size_t sep_len = cur_len > 0 ? 2 : 0;
		if (cur_len + sep_len + tok_len >= HW_HDR_VAL_MAX) return -1;
		if (sep_len > 0) {
			hl->items[idx].value[cur_len] = ',';
			hl->items[idx].value[cur_len + 1] = ' ';
		}
		memcpy(hl->items[idx].value + cur_len + sep_len, tok, tok_len);
		hl->items[idx].value[cur_len + sep_len + tok_len] = '\0';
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

	if (ascii_eq_ci_cstr(name, name_len, "Vary")) return hdr_list_merge_vary(hl, value, val_len);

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
	for (size_t i = start; i < len; i++) {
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
			if (line[i] == 0x7f || (line[i] < 0x20 && line[i] != '\t')) return 0;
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
		while (pos < val_len && val[pos] != ',') pos++;
		const char *tok = val + start;
		size_t tok_len = pos - start;
		if (pos < val_len && val[pos] == ',') pos++;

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
			if (*count >= HW_HDR_LIST_MAX) return -1;
			if (tok_len >= HW_HDR_VAL_MAX) return -1;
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

		if (vary_has_token(vary_buf, tok, tok_len)) continue;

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
		if (end - start == tlen && ascii_eq_ci_n(val + start, tlen, tok, tlen)) return 1;
	}
	return 0;
}

static int parse_u64_strict_n(const char *s, size_t len, uint64_t *out) {
	trim_ows(&s, &len);
	if (len == 0) return -1;
	uint64_t v = 0;
	for (size_t i = 0; i < len; i++) {
		if (s[i] < '0' || s[i] > '9') return -1;
		uint64_t d = (uint64_t)(s[i] - '0');
		if (v > (UINT64_MAX - d) / 10ULL) return -1;
		v = v * 10ULL + d;
	}
	*out = v;
	return 0;
}

static int slice_append_hdr(hdr_slice *slices, size_t *count, uint32_t *seen_singletons, int *vary_idx, char *vary_buf,
                            size_t *vary_len, const char *name, size_t name_len, const char *value, size_t val_len) {
	if (name_len == 0 || name_len >= HW_HDR_NAME_MAX) return -1;
	for (size_t i = 0; i < name_len; i++) {
		if (!is_tchar((unsigned char)name[i])) return -1;
	}
	if (!value_is_safe(value, val_len)) return -1;
	trim_ows(&value, &val_len);
	if (val_len >= HW_HDR_VAL_MAX) return -1;

	if (is_strip_header(name, name_len)) return 0;

	if (name_len == 4 && ascii_eq_ci_n(name, 4, "Vary", 4)) {
		return slice_merge_vary(slices, count, vary_idx, vary_buf, vary_len, value, val_len);
	}

	int sidx = -1;
	const hdr_lit *canon = find_singleton_canonical_idx(name, name_len, &sidx);
	if (canon) {
		uint32_t bit = (sidx >= 0 && sidx < 32) ? (1u << (unsigned)sidx) : 0;
		if (bit && (*seen_singletons & bit)) {
			for (size_t i = 0; i < *count; i++) {
				if (slices[i].nlen == canon->len && slices[i].name == canon->str) {
					slices[i].val = value;
					slices[i].vlen = val_len;
					return 0;
				}
			}
		}
		if (*count >= HW_HDR_LIST_MAX) return -1;
		slices[*count].name = canon->str;
		slices[*count].nlen = canon->len;
		slices[*count].val = value;
		slices[*count].vlen = val_len;
		(*count)++;
		*seen_singletons |= bit;
		return 0;
	}

	if (*count >= HW_HDR_LIST_MAX) return -1;
	slices[*count].name = name;
	slices[*count].nlen = name_len;
	slices[*count].val = value;
	slices[*count].vlen = val_len;
	(*count)++;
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
	size_t count = 0;
	char vary_buf[HW_HDR_VAL_MAX];
	size_t vary_len = 0;
	int vary_idx = -1;
	uint32_t seen_singletons = 0;

	int found_end = 0;
	while (pos < raw_len) {
		if (find_crlf_line(raw_head, raw_len, pos, &line_end) != 0) return -1;
		size_t line_len = line_end - pos;
		if (line_len == 0) {
			found_end = 1;
			break;
		}

		const uint8_t *line = raw_head + pos;
		if (line[0] == ' ' || line[0] == '\t') return -1;
		const uint8_t *colon = memchr(line, ':', line_len);
		if (!colon) return -1;

		const char *name = (const char *)line;
		size_t name_len = (size_t)(colon - line);
		const char *value = (const char *)(colon + 1);
		size_t val_len = line_len - name_len - 1;
		if (slice_append_hdr(slices, &count, &seen_singletons, &vary_idx, vary_buf, &vary_len, name, name_len, value,
		                     val_len) != 0) {
			return -1;
		}
		pos = line_end + 2;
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
	size_t count = 0;
	char vary_buf[HW_HDR_VAL_MAX];
	size_t vary_len = 0;
	int vary_idx = -1;
	uint32_t seen_singletons = 0;

	int conn_close = 0, conn_ka = 0;
	int found_end = 0;
	size_t pos = line_end + 2;
	while (pos < raw_len) {
		if (find_crlf_line(raw_head, raw_len, pos, &line_end) != 0) return -1;
		size_t line_len = line_end - pos;
		if (line_len == 0) {
			found_end = 1;
			break;
		}
		const uint8_t *line = raw_head + pos;
		if (line[0] == ' ' || line[0] == '\t') return -1;
		const uint8_t *colon = memchr(line, ':', line_len);
		if (!colon) return -1;

		const char *name = (const char *)line;
		size_t name_len = (size_t)(colon - line);
		const char *value = (const char *)(colon + 1);
		size_t val_len = line_len - name_len - 1;

		if (name_len == 10) {
			if (ascii_eq_ci_n(name, 10, "Connection", 10)) {
				if (value_is_safe(value, val_len)) {
					if (token_list_has_n(value, val_len, "close", 5)) conn_close = 1;
					if (token_list_has_n(value, val_len, "keep-alive", 10)) conn_ka = 1;
				}
				pos = line_end + 2;
				continue;
			}
			if (ascii_eq_ci_n(name, 10, "Keep-Alive", 10)) {
				pos = line_end + 2;
				continue;
			}
		} else if (name_len == 17 && ascii_eq_ci_n(name, 17, "Transfer-Encoding", 17)) {
			meta->has_te = 1;
			if (token_list_has_n(value, val_len, "chunked", 7)) meta->te_chunked = 1;
		} else if (name_len == 14 && ascii_eq_ci_n(name, 14, "Content-Length", 14)) {
			uint64_t parsed = 0;
			if (parse_u64_strict_n(value, val_len, &parsed) != 0 || meta->has_cl) {
				if (bad_framing) *bad_framing = 1;
				return -1;
			}
			meta->has_cl = 1;
			meta->cl = parsed;
		}

		if (slice_append_hdr(slices, &count, &seen_singletons, &vary_idx, vary_buf, &vary_len, name, name_len, value,
		                     val_len) != 0) {
			return -1;
		}
		pos = line_end + 2;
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
			size_t eend = 0;
			if (find_crlf_line(ep, elen, epos, &eend) != 0) return -1;
			size_t ellen = eend - epos;
			if (ellen > 0) {
				const uint8_t *eline = ep + epos;
				if (eline[0] == ' ' || eline[0] == '\t') return -1;
				const uint8_t *ecolon = memchr(eline, ':', ellen);
				if (!ecolon) return -1;
				const char *ename = (const char *)eline;
				size_t enlen = (size_t)(ecolon - eline);
				const char *eval = (const char *)(ecolon + 1);
				size_t evlen = ellen - enlen - 1;
				if ((enlen == 10 &&
				     (ascii_eq_ci_n(ename, 10, "Connection", 10) || ascii_eq_ci_n(ename, 10, "Keep-Alive", 10)))) {
					epos = eend + 2;
					continue;
				}
				if (slice_append_hdr(slices, &count, &seen_singletons, &vary_idx, vary_buf, &vary_len, ename, enlen,
				                     eval, evlen) != 0) {
					return -1;
				}
			}
			epos = eend + 2;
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
		if (s[i] < '0' || s[i] > '9') return -1;
		v = v * 10 + (s[i] - '0');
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

int hw_http_format_date(int64_t unix_sec, char *out, size_t cap) {
	if (!out || cap < 30) return -1;

	time_t t = (time_t)unix_sec;
	if ((int64_t)t != unix_sec) return -1;

	struct tm tm;
	if (!gmtime_r(&t, &tm)) return -1;

	int year = tm.tm_year + 1900;
	if (year < 0 || year > 9999) return -1;
	if (tm.tm_wday < 0 || tm.tm_wday > 6 || tm.tm_mon < 0 || tm.tm_mon > 11) return -1;

	int n = snprintf(out, cap, "%s, %02d %s %04d %02d:%02d:%02d GMT", DOW_NAMES[tm.tm_wday], tm.tm_mday,
	                 MON_NAMES[tm.tm_mon], year, tm.tm_hour, tm.tm_min, tm.tm_sec);
	if (n != 29) return -1;
	return 0;
}

int hw_http_parse_date(const char *s, int64_t *unix_sec_out) {
	if (!s || !unix_sec_out) return -1;

	size_t len = strlen(s);
	trim_ows(&s, &len);
	// IMF-fixdate is always 29 bytes: "Mon, 14 Dec 2026 22:57:06 GMT".
	if (len != 29) return -1;

	int dow_ok = 0;
	for (int i = 0; i < 7; i++) {
		if (memcmp(s, DOW_NAMES[i], 3) == 0) {
			dow_ok = 1;
			break;
		}
	}
	if (!dow_ok) return -1;

	if (s[3] != ',' || s[4] != ' ' || s[7] != ' ' || s[11] != ' ' || s[16] != ' ' || s[19] != ':' || s[22] != ':') {
		return -1;
	}
	if (memcmp(s + 25, " GMT", 4) != 0) return -1;

	int month = 0;
	for (int i = 0; i < 12; i++) {
		if (memcmp(s + 8, MON_NAMES[i], 3) == 0) {
			month = i + 1;
			break;
		}
	}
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
