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

static const char *const STRIP_HEADERS[] = {
    "Server", "X-Powered-By", "X-AspNet-Version", "X-AspNetMvc-Version", "X-Runtime", "X-Generator",
};

static const char *const SINGLETON_HEADERS[] = {
    "Content-Type",
    "Content-Length",
    "Content-Encoding",
    "Content-Range",
    "Accept-Ranges",
    "Cache-Control",
    "ETag",
    "Last-Modified",
    "Expires",
    "Age",
    "Date",
    "Location",
    "Access-Control-Allow-Origin",
    "Access-Control-Allow-Credentials",
    "Access-Control-Allow-Methods",
    "Access-Control-Allow-Headers",
    "Access-Control-Expose-Headers",
    "Access-Control-Max-Age",
    "Cross-Origin-Opener-Policy",
    "Cross-Origin-Embedder-Policy",
    "Cross-Origin-Resource-Policy",
    "Strict-Transport-Security",
    "X-Content-Type-Options",
    "X-Frame-Options",
    "Referrer-Policy",
    "Content-Security-Policy",
    "Origin-Agent-Cluster",
    "X-Cache-Status",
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

// RFC 9110 Section 5.6.2 token character (tchar). Rejects CTLs, whitespace, NUL, CR, LF, and ':'.
static int is_tchar(unsigned char c) {
	if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) return 1;
	switch (c) {
	case '!':
	case '#':
	case '$':
	case '%':
	case '&':
	case '\'':
	case '*':
	case '+':
	case '-':
	case '.':
	case '^':
	case '_':
	case '`':
	case '|':
	case '~':
		return 1;
	default:
		return 0;
	}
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
	size_t count = sizeof(STRIP_HEADERS) / sizeof(STRIP_HEADERS[0]);
	for (size_t i = 0; i < count; i++) {
		if (ascii_eq_ci_cstr(name, name_len, STRIP_HEADERS[i])) return 1;
	}
	return 0;
}

static const char *find_singleton_canonical(const char *name, size_t name_len) {
	size_t count = sizeof(SINGLETON_HEADERS) / sizeof(SINGLETON_HEADERS[0]);
	for (size_t i = 0; i < count; i++) {
		if (ascii_eq_ci_cstr(name, name_len, SINGLETON_HEADERS[i])) return SINGLETON_HEADERS[i];
	}
	return NULL;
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

	const char *canon = find_singleton_canonical(name, name_len);
	if (canon) {
		size_t clen = strlen(canon);
		int idx = hdr_list_find(hl, canon, clen);
		if (idx >= 0) {
			memcpy(hl->items[idx].name, canon, clen + 1);
			memcpy(hl->items[idx].value, value, val_len);
			hl->items[idx].value[val_len] = '\0';
			return 0;
		}
		if (hl->count >= HW_HDR_LIST_MAX) return -1;
		hw_hdr_entry *e = &hl->items[hl->count++];
		memcpy(e->name, canon, clen + 1);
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

int hw_hdr_normalize_http1_head(const uint8_t *raw_head, size_t raw_len, uint8_t *out, size_t out_cap,
                                size_t *out_len) {
	if (!raw_head || raw_len == 0 || !out || out_cap == 0) return -1;

	size_t line_end = 0;
	if (find_crlf_line(raw_head, raw_len, 0, &line_end) != 0) return -1;
	if (!status_line_valid(raw_head, line_end)) return -1;

	size_t status_len = line_end;
	size_t pos = line_end + 2;

	hw_hdr_list hl;
	hw_hdr_list_init(&hl);

	int found_end = 0;
	while (pos < raw_len) {
		if (find_crlf_line(raw_head, raw_len, pos, &line_end) != 0) return -1;
		size_t line_len = line_end - pos;
		if (line_len == 0) {
			found_end = 1;
			break;
		}

		const uint8_t *line = raw_head + pos;
		// Reject obsolete line folding (RFC 9112 Section 5.2).
		if (line[0] == ' ' || line[0] == '\t') return -1;

		const uint8_t *colon = memchr(line, ':', line_len);
		if (!colon) return -1;

		size_t name_len = (size_t)(colon - line);
		size_t val_len = line_len - name_len - 1;
		if (hdr_list_add_n(&hl, (const char *)line, name_len, (const char *)(colon + 1), val_len) != 0) return -1;

		pos = line_end + 2;
	}

	if (!found_end) return -1;

	size_t written = 0;
	if (status_len + 2 > out_cap) return -1;
	memcpy(out, raw_head, status_len);
	written += status_len;
	out[written++] = '\r';
	out[written++] = '\n';

	for (size_t i = 0; i < hl.count; i++) {
		size_t nlen = strlen(hl.items[i].name);
		size_t vlen = strlen(hl.items[i].value);
		size_t need = nlen + 2 + vlen + 2;
		if (need > out_cap - written) return -1;
		memcpy(out + written, hl.items[i].name, nlen);
		written += nlen;
		out[written++] = ':';
		out[written++] = ' ';
		memcpy(out + written, hl.items[i].value, vlen);
		written += vlen;
		out[written++] = '\r';
		out[written++] = '\n';
	}

	if (2 > out_cap - written) return -1;
	out[written++] = '\r';
	out[written++] = '\n';
	if (written < out_cap) out[written] = '\0';
	if (out_len) *out_len = written;
	return 0;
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
