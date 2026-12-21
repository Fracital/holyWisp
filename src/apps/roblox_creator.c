/*
 * apps/roblox_creator.c - First-party Roblox Creator Hub app module (`use roblox_creator;`).
 *
 * Provides the full Creator Hub / Developer Experience backend for Experiences, Avatar Items
 * (auto-listed into `roblox_market_listings`), Development Items, Game Passes, Dev Products,
 * Badges, and safe `/uploads/assets/` serving.
 */
#include "roblox_creator.h"

#include "holywisp/buf.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"

#include "roblox_market.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <sys/stat.h>

// ---- Module state & session hook --------------------------------------------------------------

static hw_roblox_session_lookup_fn g_creator_session_lookup = NULL;

void hw_roblox_creator_set_session_lookup(hw_roblox_session_lookup_fn fn) {
	g_creator_session_lookup = fn;
}

typedef struct creator_state {
	hw_app_pg_pool *pg;
	char uploads_dir[PATH_MAX];
	char places_dir[PATH_MAX];
	int schema_ready;
} creator_state;

// ---- Postgres helpers -------------------------------------------------------------------------

static void pg_result_free(hw_app_pg_result *res) {
	if (!res || !res->rows) return;
	for (size_t r = 0; r < res->row_count; r++) {
		if (res->rows[r].cols) {
			for (size_t c = 0; c < res->rows[r].col_count; c++) free(res->rows[r].cols[c]);
			free(res->rows[r].cols);
		}
	}
	free(res->rows);
	res->rows = NULL;
	res->row_count = 0;
	res->col_count = 0;
}

static int pg_exec(hw_app_pg_pool *pg, const char *sql, int nparams, const char *const *params, hw_app_pg_result *out) {
	if (!pg || !pg->ops || !pg->ops->exec_params) {
		if (out) {
			memset(out, 0, sizeof(*out));
			snprintf(out->err, sizeof(out->err), "postgres pool unavailable");
		}
		return -1;
	}
	return pg->ops->exec_params(pg->impl, sql, nparams, params, out);
}

static const char *row_str(const hw_app_pg_row *row, size_t idx) {
	if (!row || idx >= row->col_count || !row->cols[idx]) return "";
	return row->cols[idx];
}

static int64_t row_i64(const hw_app_pg_row *row, size_t idx) {
	const char *s = row_str(row, idx);
	if (!s[0]) return 0;
	return strtoll(s, NULL, 10);
}

static int row_bool(const hw_app_pg_row *row, size_t idx) {
	const char *s = row_str(row, idx);
	return (s[0] == 't' || s[0] == 'T' || s[0] == '1') ? 1 : 0;
}

// ---- Buffer, JSON, and HTTP response helpers --------------------------------------------------

static int buf_puts(hw_buf *b, const char *s) {
	return s ? hw_buf_append(b, s, strlen(s)) : 0;
}

static int buf_putc(hw_buf *b, char c) {
	return hw_buf_append_u8(b, (uint8_t)c);
}

static int buf_json_str(hw_buf *b, const char *s) {
	if (buf_putc(b, '"') != 0) return -1;
	if (s) {
		for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
			if (*p == '"') {
				if (buf_puts(b, "\\\"") != 0) return -1;
			} else if (*p == '\\') {
				if (buf_puts(b, "\\\\") != 0) return -1;
			} else if (*p == '\n') {
				if (buf_puts(b, "\\n") != 0) return -1;
			} else if (*p == '\r') {
				if (buf_puts(b, "\\r") != 0) return -1;
			} else if (*p == '\t') {
				if (buf_puts(b, "\\t") != 0) return -1;
			} else if (*p < 0x20u) {
				char esc[8];
				snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)*p);
				if (buf_puts(b, esc) != 0) return -1;
			} else {
				if (buf_putc(b, (char)*p) != 0) return -1;
			}
		}
	}
	return buf_putc(b, '"');
}

static int buf_kv_str(hw_buf *b, int first, const char *k, const char *v) {
	if (!first && buf_putc(b, ',') != 0) return -1;
	if (buf_json_str(b, k) != 0 || buf_putc(b, ':') != 0) return -1;
	return buf_json_str(b, v ? v : "");
}

static int buf_kv_i64(hw_buf *b, int first, const char *k, int64_t v) {
	char tmp[32];
	snprintf(tmp, sizeof(tmp), "%" PRId64, v);
	if (!first && buf_putc(b, ',') != 0) return -1;
	if (buf_json_str(b, k) != 0 || buf_putc(b, ':') != 0) return -1;
	return buf_puts(b, tmp);
}

static int buf_kv_bool(hw_buf *b, int first, const char *k, int v) {
	if (!first && buf_putc(b, ',') != 0) return -1;
	if (buf_json_str(b, k) != 0 || buf_putc(b, ':') != 0) return -1;
	return buf_puts(b, v ? "true" : "false");
}

static void resp_add_header(hw_app_http_resp *resp, const char *line) {
	if (!resp || !line || resp->extra_header_count >= HW_APP_MAX_HEADERS) return;
	snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
}

static int resp_json_buf(hw_app_http_resp *resp, int status, const hw_buf *b) {
	resp->status = status;
	snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
	resp_add_header(resp, "Cache-Control: no-store");
	resp_add_header(resp, "X-Content-Type-Options: nosniff");
	if (hw_buf_avail(b) > 0) {
		if (hw_app_http_resp_set_body(resp, hw_buf_head(b), hw_buf_avail(b)) != 0) return -1;
	}
	return 1;
}

static int resp_err(hw_app_http_resp *resp, int status, const char *msg) {
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"error\":") != 0 || buf_json_str(&b, msg ? msg : "error") != 0 || buf_puts(&b, "}\n") != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = resp_json_buf(resp, status, &b);
	hw_buf_free(&b);
	return rc;
}

static const char *req_header(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].name && strcasecmp(req->headers[i].name, name) == 0) {
			return req->headers[i].value ? req->headers[i].value : "";
		}
	}
	return NULL;
}

static int query_param(const char *query, const char *key, char *out, size_t out_cap) {
	if (!query || !*query || !key || !out || out_cap == 0) return 0;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
		if (seg_len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
			const char *val = p + klen + 1;
			size_t vlen = seg_len - klen - 1;
			size_t n = 0;
			for (size_t i = 0; i < vlen && n + 1 < out_cap; i++) {
				if (val[i] == '+') {
					out[n++] = ' ';
				} else if (val[i] == '%' && i + 2 < vlen && isxdigit((unsigned char)val[i + 1]) &&
				           isxdigit((unsigned char)val[i + 2])) {
					char hx[3] = {val[i + 1], val[i + 2], '\0'};
					out[n++] = (char)strtol(hx, NULL, 16);
					i += 2;
				} else {
					out[n++] = val[i];
				}
			}
			out[n] = '\0';
			return 1;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

// ---- Minimal JSON field extraction ------------------------------------------------------------

static const char *json_find_key(const char *json, size_t len, const char *key) {
	size_t klen = strlen(key);
	const char *p = json;
	const char *end = json + len;
	int depth = 0;
	while (p < end) {
		if (*p == '{' || *p == '[') {
			depth++;
			p++;
			continue;
		}
		if (*p == '}' || *p == ']') {
			depth--;
			p++;
			continue;
		}
		if (*p == '"') {
			const char *s = p + 1;
			const char *q = s;
			while (q < end && *q != '"') {
				if (*q == '\\' && q + 1 < end) q++;
				q++;
			}
			if (q >= end) return NULL;
			size_t slen = (size_t)(q - s);
			const char *after = q + 1;
			while (after < end && (*after == ' ' || *after == '\t' || *after == '\r' || *after == '\n')) after++;
			if (depth == 1 && after < end && *after == ':' && slen == klen && memcmp(s, key, klen) == 0) {
				after++;
				while (after < end && (*after == ' ' || *after == '\t' || *after == '\r' || *after == '\n')) after++;
				return after;
			}
			p = q + 1;
			continue;
		}
		p++;
	}
	return NULL;
}

// Returns 1 if found and parsed, 0 if absent, -1 if wrong type or truncated.
static int json_get_str(const char *json, size_t len, const char *key, char *out, size_t out_cap) {
	const char *v = json_find_key(json, len, key);
	if (!v) return 0;
	const char *end = json + len;
	if (v >= end || *v != '"') return -1;
	v++;
	size_t n = 0;
	while (v < end && *v != '"') {
		char ch = *v++;
		if (ch == '\\') {
			if (v >= end) return -1;
			char esc = *v++;
			switch (esc) {
			case '"':
				ch = '"';
				break;
			case '\\':
				ch = '\\';
				break;
			case '/':
				ch = '/';
				break;
			case 'n':
				ch = '\n';
				break;
			case 'r':
				ch = '\r';
				break;
			case 't':
				ch = '\t';
				break;
			default:
				ch = esc;
				break;
			}
		}
		if (n + 1 >= out_cap) return -1;
		out[n++] = ch;
	}
	if (v >= end || *v != '"') return -1;
	out[n] = '\0';
	return 1;
}

// Heap-allocated string extraction for large fields (e.g. base64 file payloads).
static int json_get_str_alloc(const char *json, size_t len, const char *key, char **out, size_t *out_len) {
	*out = NULL;
	*out_len = 0;
	const char *v = json_find_key(json, len, key);
	if (!v) return 0;
	const char *end = json + len;
	if (v >= end || *v != '"') return -1;
	v++;
	const char *start = v;
	while (v < end && *v != '"') {
		if (*v == '\\' && v + 1 < end) v++;
		v++;
	}
	if (v >= end || *v != '"') return -1;
	size_t raw_len = (size_t)(v - start);
	char *buf = malloc(raw_len + 1);
	if (!buf) return -1;
	size_t n = 0;
	for (const char *p = start; p < v; p++) {
		char ch = *p;
		if (ch == '\\' && p + 1 < v) {
			p++;
			switch (*p) {
			case '"':
				ch = '"';
				break;
			case '\\':
				ch = '\\';
				break;
			case '/':
				ch = '/';
				break;
			case 'n':
				ch = '\n';
				break;
			case 'r':
				ch = '\r';
				break;
			case 't':
				ch = '\t';
				break;
			default:
				ch = *p;
				break;
			}
		}
		buf[n++] = ch;
	}
	buf[n] = '\0';
	*out = buf;
	*out_len = n;
	return 1;
}

static int json_get_i64(const char *json, size_t len, const char *key, int64_t *out) {
	const char *v = json_find_key(json, len, key);
	if (!v) return 0;
	const char *end = json + len;
	if (v >= end) return -1;
	if (*v != '-' && !isdigit((unsigned char)*v)) return -1;
	char tmp[32];
	size_t n = 0;
	while (v < end && n + 1 < sizeof(tmp) && (*v == '-' || isdigit((unsigned char)*v))) {
		tmp[n++] = *v++;
	}
	tmp[n] = '\0';
	char *ep = NULL;
	errno = 0;
	long long parsed = strtoll(tmp, &ep, 10);
	if (errno != 0 || !ep || *ep != '\0') return -1;
	*out = (int64_t)parsed;
	return 1;
}

static int json_get_bool(const char *json, size_t len, const char *key, int *out) {
	const char *v = json_find_key(json, len, key);
	if (!v) return 0;
	size_t rem = (size_t)((json + len) - v);
	if (rem >= 4 && memcmp(v, "true", 4) == 0) {
		*out = 1;
		return 1;
	}
	if (rem >= 5 && memcmp(v, "false", 5) == 0) {
		*out = 0;
		return 1;
	}
	return -1;
}

// ---- Base64 decoder & multipart/form-data parser ----------------------------------------------

static int b64_val(unsigned char c) {
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+' || c == '-') return 62;
	if (c == '/' || c == '_') return 63;
	return -1;
}

static int b64_decode_alloc(const char *in, size_t in_len, size_t max_out, uint8_t **out, size_t *out_len) {
	*out = NULL;
	*out_len = 0;
	if (!in || in_len == 0) return -1;
	// Strip optional data URI prefix (`data:...;base64,`).
	if (in_len > 5 && strncmp(in, "data:", 5) == 0) {
		const char *comma = memchr(in, ',', in_len);
		if (!comma) return -1;
		in_len -= (size_t)((comma + 1) - in);
		in = comma + 1;
	}
	size_t est = (in_len / 4u + 1u) * 3u;
	if (est > max_out + 64u) return -1;
	uint8_t *buf = malloc(est > 0 ? est : 1u);
	if (!buf) return -1;
	size_t n = 0;
	uint32_t acc = 0;
	int bits = 0;
	for (size_t i = 0; i < in_len; i++) {
		unsigned char c = (unsigned char)in[i];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
		if (c == '=') break;
		int v = b64_val(c);
		if (v < 0) {
			free(buf);
			return -1;
		}
		acc = (acc << 6) | (uint32_t)v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			if (n >= max_out) {
				free(buf);
				return -1;
			}
			buf[n++] = (uint8_t)((acc >> bits) & 0xFFu);
		}
	}
	*out = buf;
	*out_len = n;
	return 0;
}

typedef struct mp_part {
	char name[64];
	char filename[160];
	const uint8_t *data;
	size_t len;
} mp_part;

static int parse_multipart_boundary(const char *ct, char *boundary, size_t cap) {
	if (!ct || strncasecmp(ct, "multipart/form-data", 19) != 0) return 0;
	const char *b = strcasestr(ct, "boundary=");
	if (!b) return 0;
	b += 9;
	int quoted = 0;
	if (*b == '"') {
		quoted = 1;
		b++;
	}
	size_t n = 0;
	while (*b && n + 1 < cap) {
		if (quoted && *b == '"') break;
		if (!quoted && (*b == ';' || *b == ' ' || *b == '\t' || *b == '\r' || *b == '\n')) break;
		boundary[n++] = *b++;
	}
	boundary[n] = '\0';
	return n > 0 ? 1 : 0;
}

static const uint8_t *mem_find(const uint8_t *hay, size_t hlen, const uint8_t *needle, size_t nlen) {
	if (nlen == 0 || hlen < nlen) return NULL;
	for (size_t i = 0; i + nlen <= hlen; i++) {
		if (hay[i] == needle[0] && memcmp(hay + i, needle, nlen) == 0) return hay + i;
	}
	return NULL;
}

static void extract_disp_attr(const char *hdr, size_t hlen, const char *attr, char *out, size_t cap) {
	out[0] = '\0';
	size_t alen = strlen(attr);
	for (size_t i = 0; i + alen + 2 <= hlen; i++) {
		if (strncasecmp(hdr + i, attr, alen) == 0 && hdr[i + alen] == '=') {
			const char *p = hdr + i + alen + 1;
			const char *end = hdr + hlen;
			int q = 0;
			if (p < end && *p == '"') {
				q = 1;
				p++;
			}
			size_t n = 0;
			while (p < end && n + 1 < cap) {
				if (q && *p == '"') break;
				if (!q && (*p == ';' || *p == '\r' || *p == '\n')) break;
				out[n++] = *p++;
			}
			out[n] = '\0';
			return;
		}
	}
}

static size_t parse_multipart_parts(const uint8_t *body, size_t body_len, const char *boundary, mp_part *parts,
                                    size_t max_parts) {
	char delim[160];
	int dlen_i = snprintf(delim, sizeof(delim), "--%s", boundary);
	if (dlen_i <= 2 || (size_t)dlen_i >= sizeof(delim)) return 0;
	size_t dlen = (size_t)dlen_i;

	const uint8_t *cur = mem_find(body, body_len, (const uint8_t *)delim, dlen);
	if (!cur) return 0;

	size_t count = 0;
	while (cur && count < max_parts) {
		cur += dlen;
		size_t rem = (size_t)((body + body_len) - cur);
		if (rem >= 2 && cur[0] == '-' && cur[1] == '-') break; // closing boundary
		if (rem >= 2 && cur[0] == '\r' && cur[1] == '\n') {
			cur += 2;
		} else if (rem >= 1 && cur[0] == '\n') {
			cur += 1;
		} else {
			break;
		}

		rem = (size_t)((body + body_len) - cur);
		const uint8_t *hdr_end = mem_find(cur, rem, (const uint8_t *)"\r\n\r\n", 4);
		size_t sep_len = 4;
		if (!hdr_end) {
			hdr_end = mem_find(cur, rem, (const uint8_t *)"\n\n", 2);
			sep_len = 2;
		}
		if (!hdr_end) break;

		const uint8_t *data_start = hdr_end + sep_len;
		size_t data_rem = (size_t)((body + body_len) - data_start);
		const uint8_t *next = mem_find(data_start, data_rem, (const uint8_t *)delim, dlen);
		if (!next) break;

		const uint8_t *data_end = next;
		if (data_end >= data_start + 2 && data_end[-2] == '\r' && data_end[-1] == '\n') {
			data_end -= 2;
		} else if (data_end >= data_start + 1 && data_end[-1] == '\n') {
			data_end -= 1;
		}

		mp_part *pt = &parts[count];
		memset(pt, 0, sizeof(*pt));
		extract_disp_attr((const char *)cur, (size_t)(hdr_end - cur), "name", pt->name, sizeof(pt->name));
		extract_disp_attr((const char *)cur, (size_t)(hdr_end - cur), "filename", pt->filename, sizeof(pt->filename));
		pt->data = data_start;
		pt->len = (size_t)(data_end - data_start);
		if (pt->name[0]) count++;
		cur = next;
	}
	return count;
}

static const mp_part *find_mp_part(const mp_part *parts, size_t count, const char *name) {
	for (size_t i = 0; i < count; i++) {
		if (strcmp(parts[i].name, name) == 0) return &parts[i];
	}
	return NULL;
}

// ---- Strict magic-byte & format validation ----------------------------------------------------

static int ci_mem_contains(const uint8_t *data, size_t len, const char *needle) {
	size_t nlen = strlen(needle);
	if (nlen == 0 || len < nlen) return 0;
	for (size_t i = 0; i + nlen <= len; i++) {
		size_t j = 0;
		for (; j < nlen; j++) {
			if (tolower((unsigned char)data[i + j]) != tolower((unsigned char)needle[j])) break;
		}
		if (j == nlen) return 1;
	}
	return 0;
}

static int is_png(const uint8_t *d, size_t n) {
	static const uint8_t SIG[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
	return n >= 8 && memcmp(d, SIG, 8) == 0;
}

static int is_jpeg(const uint8_t *d, size_t n) {
	return n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF;
}

static int is_ogg(const uint8_t *d, size_t n) {
	return n >= 4 && memcmp(d, "OggS", 4) == 0;
}

static int is_mp3(const uint8_t *d, size_t n) {
	if (n < 3) return 0;
	if (memcmp(d, "ID3", 3) == 0) return 1;
	// MPEG-1/2 Layer III frame sync: 11 set bits + non-zero layer.
	if (d[0] == 0xFF && (d[1] & 0xE0u) == 0xE0u && (d[1] & 0x06u) != 0) return 1;
	return 0;
}

static int is_roblox_binary(const uint8_t *d, size_t n) {
	return n >= 8 && memcmp(d, "<roblox!", 8) == 0;
}

static int is_roblox_xml(const uint8_t *d, size_t n) {
	size_t off = 0;
	if (n >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) off = 3;
	while (off < n && (d[off] == ' ' || d[off] == '\t' || d[off] == '\r' || d[off] == '\n')) off++;
	if (off + 7 > n) return 0;
	if (memcmp(d + off, "<roblox", 7) != 0) return 0;
	if (d[off + 7 - 1] == '!') return 0; // handled by binary check
	if (off + 7 < n && d[off + 7] != ' ' && d[off + 7] != '>' && d[off + 7] != '\r' && d[off + 7] != '\n' &&
	    d[off + 7] != '\t') {
		return 0;
	}
	// Defense-in-depth: never accept HTML/SVG/script payloads disguised as XML.
	size_t scan = n < 4096u ? n : 4096u;
	if (ci_mem_contains(d, scan, "<script") || ci_mem_contains(d, scan, "<svg") || ci_mem_contains(d, scan, "<html")) {
		return 0;
	}
	return 1;
}

static int is_wavefront_obj(const uint8_t *d, size_t n) {
	if (n < 4) return 0;
	size_t scan = n < 8192u ? n : 8192u;
	if (ci_mem_contains(d, scan, "<html") || ci_mem_contains(d, scan, "<!doctype") ||
	    ci_mem_contains(d, scan, "<svg") || ci_mem_contains(d, scan, "<script")) {
		return 0;
	}
	int has_directive = 0;
	size_t line_start = 0;
	for (size_t i = 0; i < scan; i++) {
		uint8_t c = d[i];
		if (c == 0) return 0; // binary NUL not allowed in OBJ
		if (c < 0x20u && c != '\n' && c != '\r' && c != '\t') return 0;
		if (i == line_start) {
			if ((i + 2 <= scan &&
			     (memcmp(d + i, "v ", 2) == 0 || memcmp(d + i, "f ", 2) == 0 || memcmp(d + i, "o ", 2) == 0 ||
			      memcmp(d + i, "g ", 2) == 0 || memcmp(d + i, "# ", 2) == 0)) ||
			    (i + 3 <= scan && (memcmp(d + i, "vn ", 3) == 0 || memcmp(d + i, "vt ", 3) == 0)) ||
			    (i + 7 <= scan && (memcmp(d + i, "mtllib ", 7) == 0 || memcmp(d + i, "usemtl ", 7) == 0))) {
				has_directive = 1;
			}
		}
		if (c == '\n') line_start = i + 1;
	}
	return has_directive;
}

static int asset_type_info(const char *asset_type, int *is_avatar_out, const char **market_type_out,
                           const char **market_cat_out, const char **market_sub_out) {
	if (!asset_type || !asset_type[0]) return 0;
	if (strcmp(asset_type, "shirt") == 0) {
		*is_avatar_out = 1;
		*market_type_out = "shirt";
		*market_cat_out = "clothing";
		*market_sub_out = "shirt";
		return 1;
	}
	if (strcmp(asset_type, "tshirt") == 0) {
		*is_avatar_out = 1;
		*market_type_out = "shirt";
		*market_cat_out = "clothing";
		*market_sub_out = "tshirt";
		return 1;
	}
	if (strcmp(asset_type, "pants") == 0) {
		*is_avatar_out = 1;
		*market_type_out = "pants";
		*market_cat_out = "clothing";
		*market_sub_out = "pants";
		return 1;
	}
	if (strcmp(asset_type, "accessory") == 0) {
		*is_avatar_out = 1;
		*market_type_out = "hat";
		*market_cat_out = "accessories";
		*market_sub_out = "accessory";
		return 1;
	}
	if (strcmp(asset_type, "hat") == 0) {
		*is_avatar_out = 1;
		*market_type_out = "hat";
		*market_cat_out = "accessories";
		*market_sub_out = "hat";
		return 1;
	}
	if (strcmp(asset_type, "face") == 0) {
		*is_avatar_out = 1;
		*market_type_out = "face";
		*market_cat_out = "heads";
		*market_sub_out = "face";
		return 1;
	}
	if (strcmp(asset_type, "gear") == 0) {
		*is_avatar_out = 1;
		*market_type_out = "gear";
		*market_cat_out = "gear";
		*market_sub_out = "gear";
		return 1;
	}
	if (strcmp(asset_type, "bundle") == 0) {
		*is_avatar_out = 1;
		*market_type_out = "bundle";
		*market_cat_out = "bundles";
		*market_sub_out = "bundle";
		return 1;
	}
	if (strcmp(asset_type, "decal") == 0 || strcmp(asset_type, "audio") == 0 || strcmp(asset_type, "model") == 0 ||
	    strcmp(asset_type, "mesh") == 0) {
		*is_avatar_out = 0;
		*market_type_out = "";
		*market_cat_out = "";
		*market_sub_out = "";
		return 1;
	}
	return 0;
}

int hw_roblox_creator_validate_asset(const char *asset_type, const uint8_t *data, size_t len, char *ext_out,
                                     size_t ext_cap, char *mime_out, size_t mime_cap, char *err_out, size_t err_cap) {
	if (!asset_type || !data || len == 0) {
		if (err_out && err_cap) snprintf(err_out, err_cap, "file payload is empty");
		return -1;
	}
	int is_avatar = 0;
	const char *mt = NULL, *mc = NULL, *ms = NULL;
	if (!asset_type_info(asset_type, &is_avatar, &mt, &mc, &ms)) {
		if (err_out && err_cap) snprintf(err_out, err_cap, "unsupported assetType");
		return -1;
	}

	const char *ext = NULL;
	const char *mime = NULL;
	size_t max_len = HW_ROBLOX_CREATOR_MAX_ASSET_BYTES;

	if (is_png(data, len)) {
		ext = "png";
		mime = "image/png";
		max_len = HW_ROBLOX_CREATOR_MAX_IMAGE_BYTES;
	} else if (is_jpeg(data, len)) {
		ext = "jpg";
		mime = "image/jpeg";
		max_len = HW_ROBLOX_CREATOR_MAX_IMAGE_BYTES;
	} else if (is_ogg(data, len)) {
		ext = "ogg";
		mime = "audio/ogg";
	} else if (is_mp3(data, len)) {
		ext = "mp3";
		mime = "audio/mpeg";
	} else if (is_roblox_binary(data, len) || is_roblox_xml(data, len)) {
		ext = "rbxm";
		mime = "application/octet-stream";
	} else if (is_wavefront_obj(data, len)) {
		ext = "obj";
		mime = "application/octet-stream";
	} else {
		if (err_out && err_cap) {
			snprintf(err_out, err_cap,
			         "unsupported or invalid file magic bytes (allowed: PNG, JPEG, OGG, MP3, RBXM, OBJ)");
		}
		return -1;
	}

	if (len > max_len) {
		if (err_out && err_cap) snprintf(err_out, err_cap, "file exceeds maximum allowed size");
		return -1;
	}

	int allowed = 0;
	if (strcmp(asset_type, "shirt") == 0 || strcmp(asset_type, "tshirt") == 0 || strcmp(asset_type, "pants") == 0 ||
	    strcmp(asset_type, "decal") == 0 || strcmp(asset_type, "face") == 0) {
		allowed = (strcmp(ext, "png") == 0 || strcmp(ext, "jpg") == 0);
	} else if (strcmp(asset_type, "audio") == 0) {
		allowed = (strcmp(ext, "ogg") == 0 || strcmp(ext, "mp3") == 0);
	} else if (strcmp(asset_type, "model") == 0 || strcmp(asset_type, "mesh") == 0) {
		allowed = (strcmp(ext, "rbxm") == 0 || strcmp(ext, "obj") == 0);
	} else {
		// accessory, hat, gear, bundle: accept image preview or 3D model/mesh.
		allowed = (strcmp(ext, "png") == 0 || strcmp(ext, "jpg") == 0 || strcmp(ext, "rbxm") == 0 ||
		           strcmp(ext, "obj") == 0);
	}

	if (!allowed) {
		if (err_out && err_cap) {
			snprintf(err_out, err_cap, "file format .%s is not allowed for assetType '%s'", ext, asset_type);
		}
		return -1;
	}

	if (ext_out && ext_cap) snprintf(ext_out, ext_cap, "%s", ext);
	if (mime_out && mime_cap) snprintf(mime_out, mime_cap, "%s", mime);
	return 0;
}

int hw_roblox_creator_validate_place(const uint8_t *data, size_t len, char *ext_out, size_t ext_cap, char *err_out,
                                     size_t err_cap) {
	if (!data || len == 0) {
		if (err_out && err_cap) snprintf(err_out, err_cap, "place file is empty");
		return -1;
	}
	if (len > HW_ROBLOX_CREATOR_MAX_PLACE_BYTES) {
		if (err_out && err_cap) snprintf(err_out, err_cap, "place file exceeds 32 MiB limit");
		return -1;
	}
	if (is_roblox_binary(data, len)) {
		if (ext_out && ext_cap) snprintf(ext_out, ext_cap, "rbxl");
		return 0;
	}
	if (is_roblox_xml(data, len)) {
		if (ext_out && ext_cap) snprintf(ext_out, ext_cap, "rbxlx");
		return 0;
	}
	if (err_out && err_cap) snprintf(err_out, err_cap, "place file must be valid .rbxl or .rbxlx");
	return -1;
}

// ---- Filesystem helpers -----------------------------------------------------------------------

static int random_hex(char *out, size_t bytes) {
	uint8_t raw[32];
	if (bytes > sizeof(raw)) return -1;
	if (hw_sys_random(raw, bytes) != 0) return -1;
	static const char HEX[] = "0123456789abcdef";
	for (size_t i = 0; i < bytes; i++) {
		out[i * 2] = HEX[(raw[i] >> 4) & 0x0Fu];
		out[i * 2 + 1] = HEX[raw[i] & 0x0Fu];
	}
	out[bytes * 2] = '\0';
	return 0;
}

static int ensure_dir_exists(const char *dir) {
	if (!dir || !*dir) return -1;
	struct stat st;
	if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode)) return 0;
	char tmp[PATH_MAX];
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

static int write_file_atomic(const char *dir, const char *filename, const uint8_t *data, size_t len, char *err,
                             size_t err_cap) {
	if (ensure_dir_exists(dir) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "upload directory unavailable");
		return -1;
	}
	char rhex[17];
	if (random_hex(rhex, 8) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "random generator failed");
		return -1;
	}
	char tmp_path[PATH_MAX];
	char dst_path[PATH_MAX];
	int tn = snprintf(tmp_path, sizeof(tmp_path), "%s/.tmp-%s", dir, rhex);
	int dn = snprintf(dst_path, sizeof(dst_path), "%s/%s", dir, filename);
	if (tn <= 0 || (size_t)tn >= sizeof(tmp_path) || dn <= 0 || (size_t)dn >= sizeof(dst_path)) {
		if (err && err_cap) snprintf(err, err_cap, "file path too long");
		return -1;
	}

	int fd = open(tmp_path, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
	if (fd < 0) {
		if (err && err_cap) snprintf(err, err_cap, "open temp upload failed: %s", strerror(errno));
		return -1;
	}

	size_t written = 0;
	while (written < len) {
		ssize_t n = write(fd, data + written, len - written);
		if (n < 0) {
			if (errno == EINTR) continue;
			close(fd);
			(void)unlink(tmp_path);
			if (err && err_cap) snprintf(err, err_cap, "write upload failed: %s", strerror(errno));
			return -1;
		}
		written += (size_t)n;
	}
	if (close(fd) != 0) {
		(void)unlink(tmp_path);
		if (err && err_cap) snprintf(err, err_cap, "close upload failed");
		return -1;
	}
	if (rename(tmp_path, dst_path) != 0) {
		(void)unlink(tmp_path);
		if (err && err_cap) snprintf(err, err_cap, "commit upload failed: %s", strerror(errno));
		return -1;
	}
	return 0;
}

// ---- Validation helpers -----------------------------------------------------------------------

static int valid_text_field(const char *s, size_t min_len, size_t max_len) {
	if (!s) return min_len == 0;
	size_t n = strlen(s);
	if (n < min_len || n > max_len) return 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < 0x20u && c != '\n' && c != '\r' && c != '\t') return 0;
	}
	return 1;
}

static int valid_icon_or_thumb_url(const char *s) {
	if (!s || !s[0]) return 1;
	size_t n = strlen(s);
	if (n > 512) return 0;
	if (strstr(s, "..") || strchr(s, '\\') || strstr(s, "//") || ci_mem_contains((const uint8_t *)s, n, "%2e")) {
		return 0;
	}
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < 0x20u || c == 0x7fu || c == ' ') return 0;
	}
	if (strncmp(s, "/uploads/assets/", 16) == 0 || strncmp(s, "/thumbs/", 8) == 0 ||
	    strncmp(s, "/rbx/thumb/", 11) == 0 ||
	    strncmp(s, "/stomp/thumb/", 13) == 0) {
		return 1;
	}
	return 0;
}

static void make_slug(const char *title, int64_t place_id, char *out, size_t cap) {
	size_t n = 0;
	int prev_dash = 1;
	for (const char *p = title; *p && n + 20 < cap; p++) {
		unsigned char c = (unsigned char)*p;
		if (isalnum(c)) {
			out[n++] = (char)tolower(c);
			prev_dash = 0;
		} else if (!prev_dash) {
			out[n++] = '-';
			prev_dash = 1;
		}
	}
	while (n > 0 && out[n - 1] == '-') n--;
	if (n == 0) {
		snprintf(out, cap, "place-%" PRId64, place_id);
	} else {
		snprintf(out + n, cap - n, "-%" PRId64, place_id);
	}
}

static int parse_i64_segment(const char *s, int64_t *out) {
	if (!s || !*s) return 0;
	for (const char *p = s; *p; p++) {
		if (!isdigit((unsigned char)*p)) return 0;
	}
	errno = 0;
	char *ep = NULL;
	long long v = strtoll(s, &ep, 10);
	if (errno != 0 || !ep || *ep != '\0' || v <= 0) return 0;
	*out = (int64_t)v;
	return 1;
}

// ---- Session resolution & guest gate ----------------------------------------------------------

static int lookup_session(const creator_state *st, const hw_app_http_req *req, hw_roblox_account_session *out,
                          char *err, size_t err_cap) {
	hw_roblox_session_lookup_fn fn = g_creator_session_lookup ? g_creator_session_lookup
	                                                          : hw_roblox_market_default_session_lookup;
	return fn(req, st->pg, out, err, err_cap);
}

static int resolve_claimed_session(const creator_state *st, const hw_app_http_req *req, hw_roblox_account_session *out,
                                   hw_app_http_resp *resp) {
	char err[256] = "";
	int rc = lookup_session(st, req, out, err, sizeof(err));
	if (rc < 0) {
		HW_WARN("roblox_creator", "session lookup failed: %s", err);
		return resp_err(resp, 500, "session lookup failed");
	}
	if (rc == 0 || out->is_guest) {
		hw_app_http_resp_set_json(
		    resp, 403,
		    "{\"error\":\"claim_required\",\"code\":\"GUEST_ACCOUNT_UNCLAIMED\","
		    "\"message\":\"Claim your Guest account by signing up to create or publish items and experiences.\"}\n");
		resp_add_header(resp, "Cache-Control: no-store");
		resp_add_header(resp, "X-Content-Type-Options: nosniff");
		return 1;
	}
	return 0;
}

// ---- Schema initialization --------------------------------------------------------------------

static int creator_init_schema(creator_state *st, char *err, size_t err_cap) {
	static const char *const STMTS[] = {
	    "CREATE TABLE IF NOT EXISTS roblox_schema_migrations ("
	    "module TEXT NOT NULL,"
	    "version INTEGER NOT NULL,"
	    "applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "PRIMARY KEY (module, version)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS roblox_creator_assets ("
	    "asset_id BIGSERIAL PRIMARY KEY,"
	    "creator_account_id BIGINT NOT NULL CHECK (creator_account_id > 0),"
	    "creator_username TEXT NOT NULL DEFAULT '',"
	    "name TEXT NOT NULL,"
	    "description TEXT NOT NULL DEFAULT '',"
	    "asset_type TEXT NOT NULL CHECK (asset_type IN ("
	    "'shirt','tshirt','pants','accessory','hat','face','gear','bundle',"
	    "'decal','audio','model','mesh')),"
	    "category TEXT NOT NULL CHECK (category IN ('avatar','dev')),"
	    "mime_type TEXT NOT NULL,"
	    "file_name TEXT NOT NULL UNIQUE,"
	    "file_url TEXT NOT NULL,"
	    "file_size BIGINT NOT NULL CHECK (file_size > 0),"
	    "on_sale BOOLEAN NOT NULL DEFAULT FALSE,"
	    "price_units BIGINT NOT NULL DEFAULT 0 CHECK (price_units >= 0),"
	    "listing_id BIGINT,"
	    "status TEXT NOT NULL DEFAULT 'published' CHECK (status IN ('published','archived')),"
	    "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()"
	    ");",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_creator_assets_creator "
	    "ON roblox_creator_assets (creator_account_id, created_at DESC, asset_id DESC);",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_creator_assets_type "
	    "ON roblox_creator_assets (asset_type, created_at DESC, asset_id DESC) "
	    "WHERE status = 'published';",

	    // Ensure private_server_price exists on roblox_catalog_entries when catalog table is present.
	    "DO $$ BEGIN "
	    "IF to_regclass('public.roblox_catalog_entries') IS NOT NULL THEN "
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS private_server_price BIGINT NOT NULL DEFAULT 0; "
	    "END IF; END $$;",

	    "INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_creator', 1) "
	    "ON CONFLICT (module, version) DO NOTHING;",
	};

	for (size_t i = 0; i < sizeof(STMTS) / sizeof(STMTS[0]); i++) {
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (pg_exec(st->pg, STMTS[i], 0, NULL, &res) != 0) {
			if (err && err_cap) snprintf(err, err_cap, "creator schema stmt %zu failed: %s", i, res.err);
			pg_result_free(&res);
			return -1;
		}
		pg_result_free(&res);
	}
	st->schema_ready = 1;
	return 0;
}

// ---- JSON serializers -------------------------------------------------------------------------

// Expected columns (17):
// 0:asset_id 1:creator_account_id 2:creator_username 3:name 4:description 5:asset_type 6:category
// 7:mime_type 8:file_url 9:file_size 10:on_sale 11:price_units 12:listing_id 13:status
// 14:created_at 15:updated_at 16:sales_count (optional) 17:robux_earned (optional)
static int serialize_asset_row(hw_buf *b, const hw_app_pg_row *r) {
	if (buf_putc(b, '{') != 0) return -1;
	if (buf_kv_i64(b, 1, "assetId", row_i64(r, 0)) != 0) return -1;
	if (buf_kv_i64(b, 0, "creatorAccountId", row_i64(r, 1)) != 0) return -1;
	if (buf_kv_str(b, 0, "creatorUsername", row_str(r, 2)) != 0) return -1;
	if (buf_kv_str(b, 0, "name", row_str(r, 3)) != 0) return -1;
	if (buf_kv_str(b, 0, "description", row_str(r, 4)) != 0) return -1;
	if (buf_kv_str(b, 0, "assetType", row_str(r, 5)) != 0) return -1;
	if (buf_kv_str(b, 0, "category", row_str(r, 6)) != 0) return -1;
	if (buf_kv_str(b, 0, "mimeType", row_str(r, 7)) != 0) return -1;
	if (buf_kv_str(b, 0, "fileUrl", row_str(r, 8)) != 0) return -1;
	if (buf_kv_i64(b, 0, "fileSize", row_i64(r, 9)) != 0) return -1;
	if (buf_kv_bool(b, 0, "onSale", row_bool(r, 10)) != 0) return -1;
	if (buf_kv_i64(b, 0, "priceUnits", row_i64(r, 11)) != 0) return -1;
	if (buf_kv_i64(b, 0, "listingId", row_i64(r, 12)) != 0) return -1;
	if (buf_kv_str(b, 0, "status", row_str(r, 13)) != 0) return -1;
	if (buf_kv_str(b, 0, "createdAt", row_str(r, 14)) != 0) return -1;
	if (buf_kv_str(b, 0, "updatedAt", row_str(r, 15)) != 0) return -1;
	if (r->col_count >= 18) {
		if (buf_kv_i64(b, 0, "salesCount", row_i64(r, 16)) != 0) return -1;
		if (buf_kv_i64(b, 0, "robuxEarned", row_i64(r, 17)) != 0) return -1;
	}
	return buf_putc(b, '}');
}

// Expected columns (18):
// 0:place_id 1:slug 2:place_file 3:title 4:description 5:thumbnail_url 6:genre 7:max_players
// 8:is_published 9:private_server_price 10:visits 11:upvotes 12:downvotes 13:favorites_count
// 14:active_players 15:created_at 16:updated_at 17:author_username
static int serialize_experience_row(hw_buf *b, const hw_app_pg_row *r) {
	if (buf_putc(b, '{') != 0) return -1;
	if (buf_kv_i64(b, 1, "placeId", row_i64(r, 0)) != 0) return -1;
	if (buf_kv_str(b, 0, "slug", row_str(r, 1)) != 0) return -1;
	if (buf_kv_str(b, 0, "placeFile", row_str(r, 2)) != 0) return -1;
	if (buf_kv_str(b, 0, "title", row_str(r, 3)) != 0) return -1;
	if (buf_kv_str(b, 0, "description", row_str(r, 4)) != 0) return -1;
	if (buf_kv_str(b, 0, "thumbnailUrl", row_str(r, 5)) != 0) return -1;
	if (buf_kv_str(b, 0, "genre", row_str(r, 6)) != 0) return -1;
	if (buf_kv_i64(b, 0, "maxPlayers", row_i64(r, 7)) != 0) return -1;
	int pub = row_bool(r, 8);
	if (buf_kv_bool(b, 0, "isPublished", pub) != 0) return -1;
	if (buf_kv_bool(b, 0, "public", pub) != 0) return -1;
	if (buf_kv_i64(b, 0, "privateServerPrice", row_i64(r, 9)) != 0) return -1;
	if (buf_kv_i64(b, 0, "visits", row_i64(r, 10)) != 0) return -1;
	if (buf_kv_i64(b, 0, "upvotes", row_i64(r, 11)) != 0) return -1;
	if (buf_kv_i64(b, 0, "downvotes", row_i64(r, 12)) != 0) return -1;
	if (buf_kv_i64(b, 0, "favoritesCount", row_i64(r, 13)) != 0) return -1;
	if (buf_kv_i64(b, 0, "activePlayers", row_i64(r, 14)) != 0) return -1;
	if (buf_kv_str(b, 0, "createdAt", row_str(r, 15)) != 0) return -1;
	if (buf_kv_str(b, 0, "updatedAt", row_str(r, 16)) != 0) return -1;
	if (buf_kv_str(b, 0, "authorUsername", row_str(r, 17)) != 0) return -1;
	return buf_putc(b, '}');
}

// ---- Auto-list avatar items into roblox_market_listings ---------------------------------------

static int sync_asset_market_listing(const creator_state *st, int64_t asset_id, int64_t creator_account_id,
                                     const char *asset_type, const char *name, const char *desc, const char *file_url,
                                     int on_sale, int64_t price_units, const char *status, int64_t cur_listing_id,
                                     int64_t *new_listing_id_out) {
	*new_listing_id_out = cur_listing_id;
	int is_avatar = 0;
	const char *m_type = NULL, *m_cat = NULL, *m_sub = NULL;
	if (!asset_type_info(asset_type, &is_avatar, &m_type, &m_cat, &m_sub) || !is_avatar) return 0;

	char id_s[32], acc_s[32], price_s[32], lid_s[32], item_key[64];
	snprintf(id_s, sizeof(id_s), "%" PRId64, asset_id);
	snprintf(acc_s, sizeof(acc_s), "%" PRId64, creator_account_id);
	snprintf(price_s, sizeof(price_s), "%" PRId64, price_units);
	snprintf(lid_s, sizeof(lid_s), "%" PRId64, cur_listing_id);
	snprintf(item_key, sizeof(item_key), "creator_asset_%" PRId64, asset_id);

	int should_be_active = (on_sale && price_units >= 1 && strcmp(status, "published") == 0);

	if (should_be_active) {
		if (cur_listing_id > 0) {
			const char *params[4] = {lid_s, name, desc, price_s};
			hw_app_pg_result r;
			memset(&r, 0, sizeof(r));
			if (pg_exec(st->pg,
			            "UPDATE roblox_market_listings "
			            "SET title = $2, description = $3, price_units = $4::bigint, "
			            "    status = 'active', updated_at = NOW() "
			            "WHERE listing_id = $1::bigint",
			            4, params, &r) != 0) {
				HW_WARN("roblox_creator", "update market listing %" PRId64 " failed: %s", cur_listing_id, r.err);
			}
			pg_result_free(&r);
		} else {
			const char *params[8] = {acc_s, m_type, item_key, name, desc, file_url, m_cat, m_sub};
			// Need price_units as $9.
			const char *p9[9] = {params[0], params[1], params[2], params[3], params[4],
			                     params[5], params[6], params[7], price_s};
			hw_app_pg_result r;
			memset(&r, 0, sizeof(r));
			if (pg_exec(st->pg,
			            "INSERT INTO roblox_market_listings "
			            "(seller_account_id, item_type, place_id, item_key, title, description, "
			            " thumbnail_url, category, subcategory, price_units, quantity_total, "
			            " quantity_remaining, status) "
			            "VALUES ($1::bigint, $2, 1, $3, $4, $5, $6, $7, $8, $9::bigint, 1000000, 1000000, 'active') "
			            "RETURNING listing_id::text",
			            9, p9, &r) == 0 &&
			    r.row_count > 0) {
				int64_t lid = row_i64(&r.rows[0], 0);
				*new_listing_id_out = lid;
				pg_result_free(&r);

				char new_lid_s[32];
				snprintf(new_lid_s, sizeof(new_lid_s), "%" PRId64, lid);
				const char *up[2] = {new_lid_s, id_s};
				memset(&r, 0, sizeof(r));
				(void)pg_exec(st->pg,
				              "UPDATE roblox_creator_assets SET listing_id = $1::bigint WHERE asset_id = $2::bigint", 2,
				              up, &r);
				pg_result_free(&r);

				// Grant creator ownership so they can immediately equip their published avatar item.
				const char *op[3] = {acc_s, m_type, item_key};
				memset(&r, 0, sizeof(r));
				(void)pg_exec(st->pg,
				              "INSERT INTO roblox_market_ownership "
				              "(account_id, item_type, place_id, item_key, quantity) "
				              "VALUES ($1::bigint, $2, 1, $3, 1) "
				              "ON CONFLICT (account_id, item_type, place_id, item_key) DO NOTHING",
				              3, op, &r);
				pg_result_free(&r);
			} else {
				HW_WARN("roblox_creator", "auto-list asset %" PRId64 " into market failed: %s", asset_id, r.err);
				pg_result_free(&r);
			}
		}
	} else if (cur_listing_id > 0) {
		const char *params[1] = {lid_s};
		hw_app_pg_result r;
		memset(&r, 0, sizeof(r));
		(void)pg_exec(st->pg,
		              "UPDATE roblox_market_listings SET status = 'cancelled', updated_at = NOW() "
		              "WHERE listing_id = $1::bigint",
		              1, params, &r);
		pg_result_free(&r);
	}
	return 0;
}

// ---- Static safe serving of /uploads/assets/<filename> ----------------------------------------

static int handle_serve_upload(const creator_state *st, const hw_app_http_req *req, const char *filename,
                               hw_app_http_resp *resp) {
	if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
		return resp_err(resp, 405, "method not allowed");
	}
	if (!filename || !filename[0] || strlen(filename) >= 128) {
		return resp_err(resp, 400, "invalid asset filename");
	}
	for (const char *p = filename; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!(isalnum(c) || c == '.' || c == '-' || c == '_')) {
			return resp_err(resp, 400, "invalid asset filename");
		}
	}
	if (strstr(filename, "..") != NULL) return resp_err(resp, 400, "invalid asset filename");

	const char *dot = strrchr(filename, '.');
	if (!dot || !dot[1]) return resp_err(resp, 404, "not found");
	const char *ext = dot + 1;
	const char *mime = NULL;
	if (strcmp(ext, "png") == 0) {
		mime = "image/png";
	} else if (strcmp(ext, "jpg") == 0) {
		mime = "image/jpeg";
	} else if (strcmp(ext, "ogg") == 0) {
		mime = "audio/ogg";
	} else if (strcmp(ext, "mp3") == 0) {
		mime = "audio/mpeg";
	} else if (strcmp(ext, "rbxm") == 0 || strcmp(ext, "obj") == 0) {
		mime = "application/octet-stream";
	} else {
		return resp_err(resp, 404, "not found");
	}

	char full_path[PATH_MAX];
	int pn = snprintf(full_path, sizeof(full_path), "%s/%s", st->uploads_dir, filename);
	if (pn <= 0 || (size_t)pn >= sizeof(full_path)) return resp_err(resp, 400, "path too long");

	int fd = open(full_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return resp_err(resp, 404, "asset not found");

	struct stat sb;
	if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size < 0) {
		close(fd);
		return resp_err(resp, 404, "asset not found");
	}

	// Defense-in-depth: re-verify magic bytes for images/audio before serving.
	uint8_t head[16];
	ssize_t nr = read(fd, head, sizeof(head));
	if (nr <= 0 || lseek(fd, 0, SEEK_SET) != 0) {
		close(fd);
		return resp_err(resp, 404, "asset unreadable");
	}
	if ((strcmp(ext, "png") == 0 && !is_png(head, (size_t)nr)) ||
	    (strcmp(ext, "jpg") == 0 && !is_jpeg(head, (size_t)nr)) ||
	    (strcmp(ext, "ogg") == 0 && !is_ogg(head, (size_t)nr)) ||
	    (strcmp(ext, "mp3") == 0 && !is_mp3(head, (size_t)nr))) {
		close(fd);
		return resp_err(resp, 403, "asset integrity mismatch");
	}

	resp->status = 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "%s", mime);
	resp_add_header(resp, "X-Content-Type-Options: nosniff");
	resp_add_header(resp, "Content-Security-Policy: default-src 'none'; sandbox");
	resp_add_header(resp, "Cross-Origin-Resource-Policy: same-origin");
	resp_add_header(resp, "Cache-Control: public, max-age=31536000, immutable");
	if (strcmp(ext, "rbxm") == 0 || strcmp(ext, "obj") == 0) {
		resp_add_header(resp, "Content-Disposition: attachment");
	}
	if (strcmp(req->method, "HEAD") == 0) {
		close(fd);
		resp->file_fd = -1;
		resp->file_size = 0;
	} else {
		resp->file_fd = fd;
		resp->file_size = (uint64_t)sb.st_size;
	}
	return 1;
}

// ---- Dashboard endpoint -----------------------------------------------------------------------

static int handle_dashboard(const creator_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	char serr[256] = "";
	int s_rc = lookup_session(st, req, &sess, serr, sizeof(serr));
	if (s_rc < 0) return resp_err(resp, 500, "session lookup failed");

	hw_buf b;
	hw_buf_init(&b);

	if (s_rc == 0) {
		const char *anon = "{\"authenticated\":false,\"isGuest\":true,\"claimRequired\":true,"
		                   "\"accountId\":0,\"username\":\"\","
		                   "\"summary\":{\"experienceCount\":0,\"totalVisits\":0,\"totalFavorites\":0,"
		                   "\"totalUpvotes\":0,\"assetCount\":0,\"avatarItemCount\":0,\"devItemCount\":0,"
		                   "\"totalSales\":0,\"totalRobuxEarned\":0,\"balanceUnits\":0},"
		                   "\"experiences\":[],\"assets\":[],\"recentSales\":[]}\n";
		if (buf_puts(&b, anon) != 0) {
			hw_buf_free(&b);
			return -1;
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}

	char acc_s[32];
	snprintf(acc_s, sizeof(acc_s), "%" PRId64, sess.account_id);
	const char *p1[1] = {acc_s};

	// Fetch experiences.
	hw_app_pg_result exp_res;
	memset(&exp_res, 0, sizeof(exp_res));
	(void)pg_exec(st->pg,
	              "SELECT place_id::text, slug, place_file, title, description, thumbnail_url, genre, "
	              "       max_players::text, is_published::text, COALESCE(private_server_price, 0)::text, "
	              "       visits::text, upvotes::text, downvotes::text, favorites_count::text, "
	              "       active_players::text, created_at::text, updated_at::text, author_username "
	              "FROM roblox_catalog_entries "
	              "WHERE author_account_id = $1::bigint "
	              "ORDER BY updated_at DESC, place_id DESC LIMIT 100",
	              1, p1, &exp_res);

	// Fetch assets with per-asset sales totals from roblox_market_trades.
	hw_app_pg_result asset_res;
	memset(&asset_res, 0, sizeof(asset_res));
	(void)pg_exec(
	    st->pg,
	    "SELECT a.asset_id::text, a.creator_account_id::text, a.creator_username, a.name, a.description, "
	    "       a.asset_type, a.category, a.mime_type, a.file_url, a.file_size::text, "
	    "       a.on_sale::text, a.price_units::text, COALESCE(a.listing_id, 0)::text, a.status, "
	    "       a.created_at::text, a.updated_at::text, "
	    "       COALESCE((SELECT COUNT(*) FROM roblox_market_trades t WHERE t.listing_id = a.listing_id), 0)::text, "
	    "       COALESCE((SELECT SUM(t.total_price_units) FROM roblox_market_trades t WHERE t.listing_id = a.listing_id), 0)::text "
	    "FROM roblox_creator_assets a "
	    "WHERE a.creator_account_id = $1::bigint "
	    "ORDER BY a.created_at DESC, a.asset_id DESC LIMIT 100",
	    1, p1, &asset_res);

	// Fetch recent sales & balance.
	hw_app_pg_result sales_res;
	memset(&sales_res, 0, sizeof(sales_res));
	(void)pg_exec(st->pg,
	              "SELECT t.trade_id::text, t.listing_id::text, COALESCE(l.title, t.item_key), "
	              "       t.item_type, t.quantity::text, t.total_price_units::text, "
	              "       t.buyer_account_id::text, t.created_at::text "
	              "FROM roblox_market_trades t "
	              "LEFT JOIN roblox_market_listings l ON l.listing_id = t.listing_id "
	              "WHERE t.seller_account_id = $1::bigint "
	              "ORDER BY t.created_at DESC, t.trade_id DESC LIMIT 25",
	              1, p1, &sales_res);

	int64_t balance_units = 0;
	hw_app_pg_result bal_res;
	memset(&bal_res, 0, sizeof(bal_res));
	if (pg_exec(st->pg, "SELECT balance_units::text FROM roblox_market_balances WHERE account_id = $1::bigint", 1, p1,
	            &bal_res) == 0 &&
	    bal_res.row_count > 0) {
		balance_units = row_i64(&bal_res.rows[0], 0);
	}
	pg_result_free(&bal_res);

	int64_t total_visits = 0, total_favorites = 0, total_upvotes = 0;
	for (size_t i = 0; i < exp_res.row_count; i++) {
		total_visits += row_i64(&exp_res.rows[i], 10);
		total_upvotes += row_i64(&exp_res.rows[i], 11);
		total_favorites += row_i64(&exp_res.rows[i], 13);
	}
	int64_t avatar_cnt = 0, dev_cnt = 0, total_sales = 0, total_robux = 0;
	for (size_t i = 0; i < asset_res.row_count; i++) {
		if (strcmp(row_str(&asset_res.rows[i], 6), "avatar") == 0) {
			avatar_cnt++;
		} else {
			dev_cnt++;
		}
		total_sales += row_i64(&asset_res.rows[i], 16);
		total_robux += row_i64(&asset_res.rows[i], 17);
	}

	if (buf_putc(&b, '{') != 0 || buf_kv_bool(&b, 1, "authenticated", 1) != 0 ||
	    buf_kv_bool(&b, 0, "isGuest", sess.is_guest ? 1 : 0) != 0 ||
	    buf_kv_bool(&b, 0, "claimRequired", sess.is_guest ? 1 : 0) != 0 ||
	    buf_kv_i64(&b, 0, "accountId", sess.account_id) != 0 || buf_kv_str(&b, 0, "username", sess.username) != 0 ||
	    buf_puts(&b, ",\"summary\":{") != 0 || buf_kv_i64(&b, 1, "experienceCount", (int64_t)exp_res.row_count) != 0 ||
	    buf_kv_i64(&b, 0, "totalVisits", total_visits) != 0 ||
	    buf_kv_i64(&b, 0, "totalFavorites", total_favorites) != 0 ||
	    buf_kv_i64(&b, 0, "totalUpvotes", total_upvotes) != 0 ||
	    buf_kv_i64(&b, 0, "assetCount", (int64_t)asset_res.row_count) != 0 ||
	    buf_kv_i64(&b, 0, "avatarItemCount", avatar_cnt) != 0 || buf_kv_i64(&b, 0, "devItemCount", dev_cnt) != 0 ||
	    buf_kv_i64(&b, 0, "totalSales", total_sales) != 0 || buf_kv_i64(&b, 0, "totalRobuxEarned", total_robux) != 0 ||
	    buf_kv_i64(&b, 0, "balanceUnits", balance_units) != 0 || buf_puts(&b, "},\"experiences\":[") != 0) {
		goto fail;
	}
	for (size_t i = 0; i < exp_res.row_count; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (serialize_experience_row(&b, &exp_res.rows[i]) != 0) goto fail;
	}
	if (buf_puts(&b, "],\"assets\":[") != 0) goto fail;
	for (size_t i = 0; i < asset_res.row_count; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (serialize_asset_row(&b, &asset_res.rows[i]) != 0) goto fail;
	}
	if (buf_puts(&b, "],\"recentSales\":[") != 0) goto fail;
	for (size_t i = 0; i < sales_res.row_count; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		const hw_app_pg_row *sr = &sales_res.rows[i];
		if (buf_putc(&b, '{') != 0 || buf_kv_i64(&b, 1, "tradeId", row_i64(sr, 0)) != 0 ||
		    buf_kv_i64(&b, 0, "listingId", row_i64(sr, 1)) != 0 || buf_kv_str(&b, 0, "title", row_str(sr, 2)) != 0 ||
		    buf_kv_str(&b, 0, "itemType", row_str(sr, 3)) != 0 || buf_kv_i64(&b, 0, "quantity", row_i64(sr, 4)) != 0 ||
		    buf_kv_i64(&b, 0, "totalPriceUnits", row_i64(sr, 5)) != 0 ||
		    buf_kv_i64(&b, 0, "buyerAccountId", row_i64(sr, 6)) != 0 ||
		    buf_kv_str(&b, 0, "createdAt", row_str(sr, 7)) != 0 || buf_putc(&b, '}') != 0) {
			goto fail;
		}
	}
	if (buf_puts(&b, "]}\n") != 0) goto fail;

	pg_result_free(&exp_res);
	pg_result_free(&asset_res);
	pg_result_free(&sales_res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;

fail:
	pg_result_free(&exp_res);
	pg_result_free(&asset_res);
	pg_result_free(&sales_res);
	hw_buf_free(&b);
	return -1;
}

// ---- Assets endpoints (GET / POST / PATCH /roblox/creator/assets) -----------------------------

static int handle_list_assets(const creator_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	char type_q[32] = "";
	char cat_q[16] = "";
	char all_q[8] = "";
	(void)query_param(req->query, "type", type_q, sizeof(type_q));
	(void)query_param(req->query, "category", cat_q, sizeof(cat_q));
	(void)query_param(req->query, "all", all_q, sizeof(all_q));
	int show_all = (all_q[0] == '1' || strcasecmp(all_q, "true") == 0);

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	char serr[256] = "";
	int s_rc = lookup_session(st, req, &sess, serr, sizeof(serr));
	if (s_rc < 0) return resp_err(resp, 500, "session lookup failed");

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));

	if (!show_all && s_rc == 0) {
		hw_app_http_resp_set_json(resp, 200, "{\"assets\":[],\"total\":0}\n");
		resp_add_header(resp, "Cache-Control: no-store");
		return 1;
	}

	char acc_s[32];
	snprintf(acc_s, sizeof(acc_s), "%" PRId64, sess.account_id);
	const char *params[3] = {show_all ? "0" : acc_s, type_q, cat_q};

	if (pg_exec(
	        st->pg,
	        "SELECT a.asset_id::text, a.creator_account_id::text, a.creator_username, a.name, a.description, "
	        "       a.asset_type, a.category, a.mime_type, a.file_url, a.file_size::text, "
	        "       a.on_sale::text, a.price_units::text, COALESCE(a.listing_id, 0)::text, a.status, "
	        "       a.created_at::text, a.updated_at::text, "
	        "       COALESCE((SELECT COUNT(*) FROM roblox_market_trades t WHERE t.listing_id = a.listing_id), 0)::text, "
	        "       COALESCE((SELECT SUM(t.total_price_units) FROM roblox_market_trades t WHERE t.listing_id = a.listing_id), 0)::text "
	        "FROM roblox_creator_assets a "
	        "WHERE ($1::bigint = 0 AND a.status = 'published' OR a.creator_account_id = $1::bigint) "
	        "  AND ($2 = '' OR a.asset_type = $2) "
	        "  AND ($3 = '' OR a.category = $3) "
	        "ORDER BY a.created_at DESC, a.asset_id DESC LIMIT 100",
	        3, params, &res) != 0) {
		HW_WARN("roblox_creator", "list assets failed: %s", res.err);
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to load assets");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"assets\":[") != 0) goto fail;
	for (size_t i = 0; i < res.row_count; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (serialize_asset_row(&b, &res.rows[i]) != 0) goto fail;
	}
	char tail[64];
	snprintf(tail, sizeof(tail), "],\"total\":%zu}\n", res.row_count);
	if (buf_puts(&b, tail) != 0) goto fail;

	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;

fail:
	pg_result_free(&res);
	hw_buf_free(&b);
	return -1;
}

static int handle_create_asset(const creator_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	if (!req->body || req->body_len == 0) {
		return resp_err(resp, 400, "request body is required");
	}

	char name[128] = "";
	char desc[2048] = "";
	char asset_type[32] = "";
	int on_sale = 0;
	int64_t price_units = 0;
	const uint8_t *file_data = NULL;
	size_t file_len = 0;
	uint8_t *decoded_file = NULL;

	const char *ct = req_header(req, "Content-Type");
	char boundary[128] = "";
	if (parse_multipart_boundary(ct, boundary, sizeof(boundary))) {
		mp_part parts[16];
		size_t nparts = parse_multipart_parts(req->body, req->body_len, boundary, parts, 16);
		const mp_part *p_name = find_mp_part(parts, nparts, "name");
		const mp_part *p_desc = find_mp_part(parts, nparts, "description");
		const mp_part *p_type = find_mp_part(parts, nparts, "assetType");
		const mp_part *p_sale = find_mp_part(parts, nparts, "onSale");
		const mp_part *p_price = find_mp_part(parts, nparts, "priceUnits");
		const mp_part *p_file = find_mp_part(parts, nparts, "file");
		if (p_name && p_name->len < sizeof(name)) {
			memcpy(name, p_name->data, p_name->len);
			name[p_name->len] = '\0';
		}
		if (p_desc && p_desc->len < sizeof(desc)) {
			memcpy(desc, p_desc->data, p_desc->len);
			desc[p_desc->len] = '\0';
		}
		if (p_type && p_type->len < sizeof(asset_type)) {
			memcpy(asset_type, p_type->data, p_type->len);
			asset_type[p_type->len] = '\0';
		}
		if (p_sale && p_sale->len > 0) {
			if ((p_sale->len == 4 && strncasecmp((const char *)p_sale->data, "true", 4) == 0) ||
			    (p_sale->len == 1 && p_sale->data[0] == '1')) {
				on_sale = 1;
			}
		}
		if (p_price && p_price->len > 0 && p_price->len < 24) {
			char tmp[24];
			memcpy(tmp, p_price->data, p_price->len);
			tmp[p_price->len] = '\0';
			price_units = strtoll(tmp, NULL, 10);
		}
		if (p_file) {
			file_data = p_file->data;
			file_len = p_file->len;
		}
	} else {
		const char *body = (const char *)req->body;
		(void)json_get_str(body, req->body_len, "name", name, sizeof(name));
		(void)json_get_str(body, req->body_len, "description", desc, sizeof(desc));
		(void)json_get_str(body, req->body_len, "assetType", asset_type, sizeof(asset_type));
		(void)json_get_bool(body, req->body_len, "onSale", &on_sale);
		(void)json_get_i64(body, req->body_len, "priceUnits", &price_units);
		char *b64 = NULL;
		size_t b64_len = 0;
		if (json_get_str_alloc(body, req->body_len, "fileBase64", &b64, &b64_len) == 1 && b64_len > 0) {
			if (b64_decode_alloc(b64, b64_len, HW_ROBLOX_CREATOR_MAX_ASSET_BYTES, &decoded_file, &file_len) != 0) {
				free(b64);
				return resp_err(resp, 400, "invalid fileBase64 payload");
			}
			free(b64);
			file_data = decoded_file;
		} else {
			free(b64);
		}
	}

	if (!valid_text_field(name, 1, 100)) {
		free(decoded_file);
		return resp_err(resp, 400, "name must be 1..100 printable characters");
	}
	if (!valid_text_field(desc, 0, 2000)) {
		free(decoded_file);
		return resp_err(resp, 400, "description exceeds 2000 characters");
	}
	int is_avatar = 0;
	const char *m_type = NULL, *m_cat = NULL, *m_sub = NULL;
	if (!asset_type_info(asset_type, &is_avatar, &m_type, &m_cat, &m_sub)) {
		free(decoded_file);
		return resp_err(resp, 400, "invalid assetType");
	}
	if (price_units < 0 || price_units > 1000000000LL) {
		free(decoded_file);
		return resp_err(resp, 400, "priceUnits out of range");
	}
	if (on_sale && is_avatar && price_units < 1) {
		free(decoded_file);
		return resp_err(resp, 400, "onSale avatar items require priceUnits >= 1");
	}

	char ext[16] = "";
	char mime[64] = "";
	char verr[160] = "";
	if (hw_roblox_creator_validate_asset(asset_type, file_data, file_len, ext, sizeof(ext), mime, sizeof(mime), verr,
	                                     sizeof(verr)) != 0) {
		free(decoded_file);
		return resp_err(resp, 400, verr[0] ? verr : "invalid asset file");
	}

	char rhex[17];
	if (random_hex(rhex, 8) != 0) {
		free(decoded_file);
		return resp_err(resp, 500, "random id generation failed");
	}
	char file_name[96];
	char file_url[128];
	snprintf(file_name, sizeof(file_name), "%s-%" PRId64 "-%s.%s", asset_type, sess.account_id, rhex, ext);
	snprintf(file_url, sizeof(file_url), "/uploads/assets/%s", file_name);

	char werr[160] = "";
	if (write_file_atomic(st->uploads_dir, file_name, file_data, file_len, werr, sizeof(werr)) != 0) {
		free(decoded_file);
		HW_WARN("roblox_creator", "write asset %s failed: %s", file_name, werr);
		return resp_err(resp, 500, werr[0] ? werr : "failed to persist uploaded asset");
	}
	free(decoded_file);
	decoded_file = NULL;

	char acc_s[32], fsize_s[32], price_s[32];
	snprintf(acc_s, sizeof(acc_s), "%" PRId64, sess.account_id);
	snprintf(fsize_s, sizeof(fsize_s), "%zu", file_len);
	snprintf(price_s, sizeof(price_s), "%" PRId64, price_units);
	const char *cat = is_avatar ? "avatar" : "dev";

	const char *params[12] = {acc_s,
	                          sess.username,
	                          name,
	                          desc,
	                          asset_type,
	                          cat,
	                          mime,
	                          file_name,
	                          file_url,
	                          fsize_s,
	                          on_sale ? "true" : "false",
	                          price_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg,
	            "INSERT INTO roblox_creator_assets "
	            "(creator_account_id, creator_username, name, description, asset_type, category, "
	            " mime_type, file_name, file_url, file_size, on_sale, price_units) "
	            "VALUES ($1::bigint, $2, $3, $4, $5, $6, $7, $8, $9, $10::bigint, $11::boolean, $12::bigint) "
	            "RETURNING asset_id::text, creator_account_id::text, creator_username, name, description, "
	            "          asset_type, category, mime_type, file_url, file_size::text, "
	            "          on_sale::text, price_units::text, COALESCE(listing_id, 0)::text, status, "
	            "          created_at::text, updated_at::text",
	            12, params, &res) != 0 ||
	    res.row_count == 0) {
		HW_WARN("roblox_creator", "insert asset failed: %s", res.err);
		pg_result_free(&res);
		char orphan[PATH_MAX];
		if (snprintf(orphan, sizeof(orphan), "%s/%s", st->uploads_dir, file_name) > 0) {
			(void)unlink(orphan);
		}
		return resp_err(resp, 500, "failed to save asset metadata");
	}

	int64_t asset_id = row_i64(&res.rows[0], 0);
	int64_t listing_id = 0;
	(void)sync_asset_market_listing(st, asset_id, sess.account_id, asset_type, name, desc, file_url, on_sale,
	                                price_units, "published", 0, &listing_id);

	// Update listing_id in the returned row if auto-listed.
	if (listing_id > 0 && res.rows[0].col_count > 12) {
		char lid_s[32];
		snprintf(lid_s, sizeof(lid_s), "%" PRId64, listing_id);
		free(res.rows[0].cols[12]);
		res.rows[0].cols[12] = strdup(lid_s);
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"asset\":") != 0 || serialize_asset_row(&b, &res.rows[0]) != 0 || buf_puts(&b, "}\n") != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 201, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_patch_asset(const creator_state *st, const hw_app_http_req *req, int64_t asset_id,
                              hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	if (!req->body || req->body_len == 0 || req->body_len > 65536u) {
		return resp_err(resp, 400, "invalid JSON body");
	}

	char id_s[32];
	snprintf(id_s, sizeof(id_s), "%" PRId64, asset_id);
	const char *p1[1] = {id_s};
	hw_app_pg_result cur;
	memset(&cur, 0, sizeof(cur));
	if (pg_exec(st->pg,
	            "SELECT creator_account_id::text, asset_type, name, description, file_url, "
	            "       on_sale::text, price_units::text, COALESCE(listing_id, 0)::text, status "
	            "FROM roblox_creator_assets WHERE asset_id = $1::bigint",
	            1, p1, &cur) != 0) {
		pg_result_free(&cur);
		return resp_err(resp, 500, "database error");
	}
	if (cur.row_count == 0) {
		pg_result_free(&cur);
		return resp_err(resp, 404, "asset not found");
	}
	int64_t owner_id = row_i64(&cur.rows[0], 0);
	if (owner_id != sess.account_id && !sess.is_admin) {
		pg_result_free(&cur);
		return resp_err(resp, 403, "not asset owner");
	}

	char asset_type[32], name[128], desc[2048], file_url[160], status[32];
	snprintf(asset_type, sizeof(asset_type), "%s", row_str(&cur.rows[0], 1));
	snprintf(name, sizeof(name), "%s", row_str(&cur.rows[0], 2));
	snprintf(desc, sizeof(desc), "%s", row_str(&cur.rows[0], 3));
	snprintf(file_url, sizeof(file_url), "%s", row_str(&cur.rows[0], 4));
	int on_sale = row_bool(&cur.rows[0], 5);
	int64_t price_units = row_i64(&cur.rows[0], 6);
	int64_t listing_id = row_i64(&cur.rows[0], 7);
	snprintf(status, sizeof(status), "%s", row_str(&cur.rows[0], 8));
	pg_result_free(&cur);

	const char *body = (const char *)req->body;
	int r_name = json_get_str(body, req->body_len, "name", name, sizeof(name));
	if (r_name < 0 || !valid_text_field(name, 1, 100)) return resp_err(resp, 400, "invalid name");
	int r_desc = json_get_str(body, req->body_len, "description", desc, sizeof(desc));
	if (r_desc < 0 || !valid_text_field(desc, 0, 2000)) return resp_err(resp, 400, "invalid description");
	if (json_get_bool(body, req->body_len, "onSale", &on_sale) < 0) return resp_err(resp, 400, "invalid onSale");
	if (json_get_i64(body, req->body_len, "priceUnits", &price_units) < 0 || price_units < 0 ||
	    price_units > 1000000000LL) {
		return resp_err(resp, 400, "invalid priceUnits");
	}
	int r_st = json_get_str(body, req->body_len, "status", status, sizeof(status));
	if (r_st < 0 || (strcmp(status, "published") != 0 && strcmp(status, "archived") != 0)) {
		return resp_err(resp, 400, "status must be 'published' or 'archived'");
	}

	int is_avatar = 0;
	const char *mt = NULL, *mc = NULL, *ms = NULL;
	(void)asset_type_info(asset_type, &is_avatar, &mt, &mc, &ms);
	if (on_sale && is_avatar && price_units < 1) {
		return resp_err(resp, 400, "onSale avatar items require priceUnits >= 1");
	}

	char price_s[32];
	snprintf(price_s, sizeof(price_s), "%" PRId64, price_units);
	const char *up[6] = {id_s, name, desc, on_sale ? "true" : "false", price_s, status};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg,
	            "UPDATE roblox_creator_assets "
	            "SET name = $2, description = $3, on_sale = $4::boolean, "
	            "    price_units = $5::bigint, status = $6, updated_at = NOW() "
	            "WHERE asset_id = $1::bigint "
	            "RETURNING asset_id::text, creator_account_id::text, creator_username, name, description, "
	            "          asset_type, category, mime_type, file_url, file_size::text, "
	            "          on_sale::text, price_units::text, COALESCE(listing_id, 0)::text, status, "
	            "          created_at::text, updated_at::text",
	            6, up, &res) != 0 ||
	    res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to update asset");
	}

	int64_t new_lid = listing_id;
	(void)sync_asset_market_listing(st, asset_id, owner_id, asset_type, name, desc, file_url, on_sale, price_units,
	                                status, listing_id, &new_lid);
	if (new_lid != listing_id && res.rows[0].col_count > 12) {
		char lid_s[32];
		snprintf(lid_s, sizeof(lid_s), "%" PRId64, new_lid);
		free(res.rows[0].cols[12]);
		res.rows[0].cols[12] = strdup(lid_s);
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"asset\":") != 0 || serialize_asset_row(&b, &res.rows[0]) != 0 || buf_puts(&b, "}\n") != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// ---- Experience endpoints ---------------------------------------------------------------------

static int handle_list_experiences(const creator_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	char serr[256] = "";
	int s_rc = lookup_session(st, req, &sess, serr, sizeof(serr));
	if (s_rc < 0) return resp_err(resp, 500, "session lookup failed");
	if (s_rc == 0) {
		hw_app_http_resp_set_json(resp, 200, "{\"experiences\":[]}\n");
		resp_add_header(resp, "Cache-Control: no-store");
		return 1;
	}

	char acc_s[32];
	snprintf(acc_s, sizeof(acc_s), "%" PRId64, sess.account_id);
	const char *p1[1] = {acc_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg,
	            "SELECT place_id::text, slug, place_file, title, description, thumbnail_url, genre, "
	            "       max_players::text, is_published::text, COALESCE(private_server_price, 0)::text, "
	            "       visits::text, upvotes::text, downvotes::text, favorites_count::text, "
	            "       active_players::text, created_at::text, updated_at::text, author_username "
	            "FROM roblox_catalog_entries WHERE author_account_id = $1::bigint "
	            "ORDER BY updated_at DESC, place_id DESC LIMIT 100",
	            1, p1, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to load experiences");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"experiences\":[") != 0) goto fail;
	for (size_t i = 0; i < res.row_count; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (serialize_experience_row(&b, &res.rows[i]) != 0) goto fail;
	}
	if (buf_puts(&b, "]}\n") != 0) goto fail;
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;

fail:
	pg_result_free(&res);
	hw_buf_free(&b);
	return -1;
}

static int handle_create_experience(const creator_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	if (!req->body || req->body_len == 0 || req->body_len > 65536u) {
		return resp_err(resp, 400, "invalid JSON body");
	}
	const char *body = (const char *)req->body;

	char title[128] = "";
	char slug[100] = "";
	char desc[2048] = "";
	char genre[40] = "all";
	char place_file[132] = "baseplate";
	char thumb[520] = "";
	int64_t place_id = 0;
	int64_t max_players = 12;
	int64_t priv_price = 0;
	int is_pub = 1;

	if (json_get_str(body, req->body_len, "title", title, sizeof(title)) != 1 || !valid_text_field(title, 1, 100)) {
		return resp_err(resp, 400, "title must be 1..100 characters");
	}
	if (json_get_str(body, req->body_len, "description", desc, sizeof(desc)) < 0 || !valid_text_field(desc, 0, 2000)) {
		return resp_err(resp, 400, "invalid description");
	}
	if (json_get_str(body, req->body_len, "genre", genre, sizeof(genre)) < 0 || !valid_text_field(genre, 1, 32)) {
		return resp_err(resp, 400, "invalid genre");
	}
	if (json_get_str(body, req->body_len, "placeFile", place_file, sizeof(place_file)) < 0 ||
	    !valid_text_field(place_file, 1, 128)) {
		return resp_err(resp, 400, "invalid placeFile");
	}
	if (json_get_str(body, req->body_len, "thumbnailUrl", thumb, sizeof(thumb)) < 0 ||
	    !valid_icon_or_thumb_url(thumb)) {
		return resp_err(resp, 400, "invalid thumbnailUrl");
	}
	(void)json_get_i64(body, req->body_len, "placeId", &place_id);
	if (json_get_i64(body, req->body_len, "maxPlayers", &max_players) < 0 || max_players < 1 || max_players > 100) {
		return resp_err(resp, 400, "maxPlayers must be 1..100");
	}
	if (json_get_i64(body, req->body_len, "privateServerPrice", &priv_price) < 0 || priv_price < 0 ||
	    priv_price > 1000000000LL) {
		return resp_err(resp, 400, "privateServerPrice out of range");
	}
	if (json_get_bool(body, req->body_len, "isPublished", &is_pub) == 0) {
		(void)json_get_bool(body, req->body_len, "public", &is_pub);
	}

	if (place_id <= 0) {
		uint32_t rnd = 0;
		(void)hw_sys_random(&rnd, sizeof(rnd));
		place_id = 100000000LL + (int64_t)(rnd % 899999999u);
	}
	if (json_get_str(body, req->body_len, "slug", slug, sizeof(slug)) != 1 || !slug[0]) {
		make_slug(title, place_id, slug, sizeof(slug));
	}

	char pid_s[32], acc_s[32], max_s[16], priv_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	snprintf(acc_s, sizeof(acc_s), "%" PRId64, sess.account_id);
	snprintf(max_s, sizeof(max_s), "%" PRId64, max_players);
	snprintf(priv_s, sizeof(priv_s), "%" PRId64, priv_price);

	const char *params[12] = {
	    pid_s, slug, place_file, title, desc, thumb, acc_s, sess.username, genre, max_s, is_pub ? "true" : "false",
	    priv_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg,
	            "INSERT INTO roblox_catalog_entries "
	            "(place_id, slug, place_file, title, description, thumbnail_url, "
	            " author_account_id, author_username, genre, max_players, is_published, private_server_price) "
	            "VALUES ($1::bigint, $2, $3, $4, $5, $6, $7::bigint, $8, $9, $10::integer, $11::boolean, $12::bigint) "
	            "RETURNING place_id::text, slug, place_file, title, description, thumbnail_url, genre, "
	            "          max_players::text, is_published::text, COALESCE(private_server_price, 0)::text, "
	            "          visits::text, upvotes::text, downvotes::text, favorites_count::text, "
	            "          active_players::text, created_at::text, updated_at::text, author_username",
	            12, params, &res) != 0 ||
	    res.row_count == 0) {
		HW_WARN("roblox_creator", "create experience failed: %s", res.err);
		int is_dup = strstr(res.err, "duplicate") != NULL || strstr(res.err, "unique") != NULL;
		pg_result_free(&res);
		return resp_err(resp, is_dup ? 409 : 500,
		                is_dup ? "placeId or slug already exists" : "failed to create experience");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"experience\":") != 0 || serialize_experience_row(&b, &res.rows[0]) != 0 ||
	    buf_puts(&b, "}\n") != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 201, &b);
	hw_buf_free(&b);
	return rc;
}

static int check_experience_owner(const creator_state *st, int64_t place_id, const hw_roblox_account_session *sess,
                                  hw_app_http_resp *resp) {
	char pid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	const char *p1[1] = {pid_s};
	hw_app_pg_result r;
	memset(&r, 0, sizeof(r));
	if (pg_exec(st->pg, "SELECT author_account_id::text FROM roblox_catalog_entries WHERE place_id = $1::bigint", 1, p1,
	            &r) != 0) {
		pg_result_free(&r);
		return resp_err(resp, 500, "database error");
	}
	if (r.row_count == 0) {
		pg_result_free(&r);
		return resp_err(resp, 404, "experience not found");
	}
	int64_t author_id = row_i64(&r.rows[0], 0);
	pg_result_free(&r);
	if (author_id != sess->account_id && !sess->is_admin) {
		return resp_err(resp, 403, "not experience owner");
	}
	return 0;
}

static int handle_patch_experience(const creator_state *st, const hw_app_http_req *req, int64_t place_id,
                                   hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	if (!req->body || req->body_len == 0 || req->body_len > 65536u) {
		return resp_err(resp, 400, "invalid JSON body");
	}

	char pid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	const char *p1[1] = {pid_s};
	hw_app_pg_result cur;
	memset(&cur, 0, sizeof(cur));
	if (pg_exec(st->pg,
	            "SELECT author_account_id::text, title, description, genre, max_players::text, "
	            "       is_published::text, COALESCE(private_server_price, 0)::text, place_file, thumbnail_url "
	            "FROM roblox_catalog_entries WHERE place_id = $1::bigint",
	            1, p1, &cur) != 0) {
		pg_result_free(&cur);
		return resp_err(resp, 500, "database error");
	}
	if (cur.row_count == 0) {
		pg_result_free(&cur);
		return resp_err(resp, 404, "experience not found");
	}
	int64_t author_id = row_i64(&cur.rows[0], 0);
	if (author_id != sess.account_id && !sess.is_admin) {
		pg_result_free(&cur);
		return resp_err(resp, 403, "not experience owner");
	}

	char title[128], desc[2048], genre[40], place_file[132], thumb[520];
	snprintf(title, sizeof(title), "%s", row_str(&cur.rows[0], 1));
	snprintf(desc, sizeof(desc), "%s", row_str(&cur.rows[0], 2));
	snprintf(genre, sizeof(genre), "%s", row_str(&cur.rows[0], 3));
	int64_t max_players = row_i64(&cur.rows[0], 4);
	int is_pub = row_bool(&cur.rows[0], 5);
	int64_t priv_price = row_i64(&cur.rows[0], 6);
	snprintf(place_file, sizeof(place_file), "%s", row_str(&cur.rows[0], 7));
	snprintf(thumb, sizeof(thumb), "%s", row_str(&cur.rows[0], 8));
	pg_result_free(&cur);

	const char *body = (const char *)req->body;
	if (json_get_str(body, req->body_len, "title", title, sizeof(title)) < 0 || !valid_text_field(title, 1, 100)) {
		return resp_err(resp, 400, "invalid title");
	}
	if (json_get_str(body, req->body_len, "description", desc, sizeof(desc)) < 0 || !valid_text_field(desc, 0, 2000)) {
		return resp_err(resp, 400, "invalid description");
	}
	if (json_get_str(body, req->body_len, "genre", genre, sizeof(genre)) < 0 || !valid_text_field(genre, 1, 32)) {
		return resp_err(resp, 400, "invalid genre");
	}
	if (json_get_i64(body, req->body_len, "maxPlayers", &max_players) < 0 || max_players < 1 || max_players > 100) {
		return resp_err(resp, 400, "maxPlayers must be 1..100");
	}
	int r_pub = json_get_bool(body, req->body_len, "isPublished", &is_pub);
	if (r_pub < 0) return resp_err(resp, 400, "invalid isPublished");
	if (r_pub == 0) {
		if (json_get_bool(body, req->body_len, "public", &is_pub) < 0) return resp_err(resp, 400, "invalid public");
	}
	if (json_get_i64(body, req->body_len, "privateServerPrice", &priv_price) < 0 || priv_price < 0 ||
	    priv_price > 1000000000LL) {
		return resp_err(resp, 400, "invalid privateServerPrice");
	}
	if (json_get_str(body, req->body_len, "placeFile", place_file, sizeof(place_file)) < 0 ||
	    !valid_text_field(place_file, 1, 128)) {
		return resp_err(resp, 400, "invalid placeFile");
	}
	if (json_get_str(body, req->body_len, "thumbnailUrl", thumb, sizeof(thumb)) < 0 ||
	    !valid_icon_or_thumb_url(thumb)) {
		return resp_err(resp, 400, "invalid thumbnailUrl");
	}

	char max_s[16], priv_s[32];
	snprintf(max_s, sizeof(max_s), "%" PRId64, max_players);
	snprintf(priv_s, sizeof(priv_s), "%" PRId64, priv_price);
	const char *up[9] = {pid_s, title, desc, genre, max_s, is_pub ? "true" : "false", priv_s, place_file, thumb};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg,
	            "UPDATE roblox_catalog_entries "
	            "SET title = $2, description = $3, genre = $4, max_players = $5::integer, "
	            "    is_published = $6::boolean, private_server_price = $7::bigint, "
	            "    place_file = $8, thumbnail_url = $9, updated_at = NOW() "
	            "WHERE place_id = $1::bigint "
	            "RETURNING place_id::text, slug, place_file, title, description, thumbnail_url, genre, "
	            "          max_players::text, is_published::text, COALESCE(private_server_price, 0)::text, "
	            "          visits::text, upvotes::text, downvotes::text, favorites_count::text, "
	            "          active_players::text, created_at::text, updated_at::text, author_username",
	            9, up, &res) != 0 ||
	    res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to update experience");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"experience\":") != 0 || serialize_experience_row(&b, &res.rows[0]) != 0 ||
	    buf_puts(&b, "}\n") != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_upload_experience(const creator_state *st, const hw_app_http_req *req, int64_t place_id,
                                    hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	int own_rc = check_experience_owner(st, place_id, &sess, resp);
	if (own_rc != 0) return own_rc;

	if (!req->body || req->body_len == 0) {
		return resp_err(resp, 400, "upload body is required");
	}

	const uint8_t *place_data = NULL;
	size_t place_len = 0;
	const uint8_t *thumb_data = NULL;
	size_t thumb_len = 0;
	uint8_t *dec_place = NULL;
	uint8_t *dec_thumb = NULL;

	const char *ct = req_header(req, "Content-Type");
	char boundary[128] = "";
	if (parse_multipart_boundary(ct, boundary, sizeof(boundary))) {
		mp_part parts[12];
		size_t nparts = parse_multipart_parts(req->body, req->body_len, boundary, parts, 12);
		const mp_part *pp = find_mp_part(parts, nparts, "place");
		if (!pp) pp = find_mp_part(parts, nparts, "file");
		const mp_part *pt = find_mp_part(parts, nparts, "thumbnail");
		if (pp && pp->len > 0) {
			place_data = pp->data;
			place_len = pp->len;
		}
		if (pt && pt->len > 0) {
			thumb_data = pt->data;
			thumb_len = pt->len;
		}
	} else if (ct && strcasestr(ct, "application/json") != NULL) {
		const char *body = (const char *)req->body;
		char *pb64 = NULL;
		size_t pb64_len = 0;
		if (json_get_str_alloc(body, req->body_len, "placeBase64", &pb64, &pb64_len) == 1 && pb64_len > 0) {
			if (b64_decode_alloc(pb64, pb64_len, HW_ROBLOX_CREATOR_MAX_PLACE_BYTES, &dec_place, &place_len) != 0) {
				free(pb64);
				return resp_err(resp, 400, "invalid placeBase64");
			}
			place_data = dec_place;
		}
		free(pb64);
		char *tb64 = NULL;
		size_t tb64_len = 0;
		if (json_get_str_alloc(body, req->body_len, "thumbnailBase64", &tb64, &tb64_len) == 1 && tb64_len > 0) {
			if (b64_decode_alloc(tb64, tb64_len, HW_ROBLOX_CREATOR_MAX_IMAGE_BYTES, &dec_thumb, &thumb_len) != 0) {
				free(tb64);
				free(dec_place);
				return resp_err(resp, 400, "invalid thumbnailBase64");
			}
			thumb_data = dec_thumb;
		}
		free(tb64);
	} else {
		char kind[16] = "place";
		(void)query_param(req->query, "kind", kind, sizeof(kind));
		if (strcmp(kind, "thumbnail") == 0) {
			thumb_data = req->body;
			thumb_len = req->body_len;
		} else {
			place_data = req->body;
			place_len = req->body_len;
		}
	}

	if (!place_data && !thumb_data) {
		free(dec_place);
		free(dec_thumb);
		return resp_err(resp, 400, "provide at least one of place (.rbxl/.rbxlx) or thumbnail (PNG/JPEG)");
	}

	char new_place_file[128] = "";
	char new_thumb_url[160] = "";

	if (place_data) {
		char pext[16] = "";
		char perr[160] = "";
		if (hw_roblox_creator_validate_place(place_data, place_len, pext, sizeof(pext), perr, sizeof(perr)) != 0) {
			free(dec_place);
			free(dec_thumb);
			return resp_err(resp, 400, perr[0] ? perr : "invalid place file");
		}
		snprintf(new_place_file, sizeof(new_place_file), "place-%" PRId64 ".%s", place_id, pext);
		char werr[160] = "";
		if (write_file_atomic(st->places_dir, new_place_file, place_data, place_len, werr, sizeof(werr)) != 0) {
			free(dec_place);
			free(dec_thumb);
			return resp_err(resp, 500, werr[0] ? werr : "failed to save place file");
		}
	}

	if (thumb_data) {
		char text[16] = "";
		char tmime[64] = "";
		char terr[160] = "";
		if (hw_roblox_creator_validate_asset("decal", thumb_data, thumb_len, text, sizeof(text), tmime, sizeof(tmime),
		                                     terr, sizeof(terr)) != 0) {
			free(dec_place);
			free(dec_thumb);
			return resp_err(resp, 400, terr[0] ? terr : "thumbnail must be PNG or JPEG");
		}
		char rhex[17];
		if (random_hex(rhex, 8) != 0) {
			free(dec_place);
			free(dec_thumb);
			return resp_err(resp, 500, "random id generation failed");
		}
		char tfile[96];
		snprintf(tfile, sizeof(tfile), "thumb-%" PRId64 "-%s.%s", place_id, rhex, text);
		char werr[160] = "";
		if (write_file_atomic(st->uploads_dir, tfile, thumb_data, thumb_len, werr, sizeof(werr)) != 0) {
			free(dec_place);
			free(dec_thumb);
			return resp_err(resp, 500, werr[0] ? werr : "failed to save thumbnail");
		}
		snprintf(new_thumb_url, sizeof(new_thumb_url), "/uploads/assets/%s", tfile);
	}

	free(dec_place);
	free(dec_thumb);

	char pid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	const char *params[3] = {pid_s, new_place_file, new_thumb_url};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg,
	            "UPDATE roblox_catalog_entries "
	            "SET place_file = CASE WHEN $2 <> '' THEN $2 ELSE place_file END, "
	            "    thumbnail_url = CASE WHEN $3 <> '' THEN $3 ELSE thumbnail_url END, "
	            "    updated_at = NOW() "
	            "WHERE place_id = $1::bigint "
	            "RETURNING place_id::text, slug, place_file, title, description, thumbnail_url, genre, "
	            "          max_players::text, is_published::text, COALESCE(private_server_price, 0)::text, "
	            "          visits::text, upvotes::text, downvotes::text, favorites_count::text, "
	            "          active_players::text, created_at::text, updated_at::text, author_username",
	            3, params, &res) != 0 ||
	    res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to update experience upload metadata");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"experience\":") != 0 || serialize_experience_row(&b, &res.rows[0]) != 0 ||
	    buf_kv_str(&b, 0, "placeFile", row_str(&res.rows[0], 2)) != 0 ||
	    buf_kv_str(&b, 0, "thumbnailUrl", row_str(&res.rows[0], 5)) != 0 || buf_puts(&b, "}\n") != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// ---- Passes, Dev Products & Badges under /roblox/creator/experiences/:placeId/... -------------

static int handle_experience_monetize(const creator_state *st, const hw_app_http_req *req, int64_t place_id,
                                      const char *kind, int64_t item_id, hw_app_http_resp *resp) {
	int is_pass = (strcmp(kind, "passes") == 0);
	int is_prod = (strcmp(kind, "dev-products") == 0);
	int is_badge = (strcmp(kind, "badges") == 0);
	if (!is_pass && !is_prod && !is_badge) return 0;

	char pid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);

	if (strcmp(req->method, "GET") == 0 && item_id == 0) {
		const char *p1[1] = {pid_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		const char *sql =
		    is_pass   ? "SELECT pass_id::text, place_id::text, name, description, icon_url, price_units::text, "
		                "       is_for_sale::text, created_at::text, updated_at::text "
		                "FROM roblox_catalog_passes WHERE place_id = $1::bigint ORDER BY pass_id ASC LIMIT 100"
		    : is_prod ? "SELECT product_id::text, place_id::text, name, description, icon_url, price_units::text, "
		                "       is_for_sale::text, created_at::text, updated_at::text "
		                "FROM roblox_catalog_dev_products WHERE place_id = $1::bigint ORDER BY product_id ASC LIMIT 100"
		              : "SELECT badge_id::text, place_id::text, name, description, icon_url, awarded_count::text, "
		                "       enabled::text, created_at::text, updated_at::text "
		                "FROM roblox_catalog_badges WHERE place_id = $1::bigint ORDER BY badge_id ASC LIMIT 100";
		if (pg_exec(st->pg, sql, 1, p1, &res) != 0) {
			pg_result_free(&res);
			return resp_err(resp, 500, "database error");
		}
		hw_buf b;
		hw_buf_init(&b);
		const char *arr_key = is_pass ? "passes" : (is_prod ? "devProducts" : "badges");
		if (buf_putc(&b, '{') != 0 || buf_json_str(&b, arr_key) != 0 || buf_puts(&b, ":[") != 0) {
			pg_result_free(&res);
			hw_buf_free(&b);
			return -1;
		}
		for (size_t i = 0; i < res.row_count; i++) {
			const hw_app_pg_row *r = &res.rows[i];
			if (i > 0 && buf_putc(&b, ',') != 0) goto list_fail;
			if (buf_putc(&b, '{') != 0 ||
			    buf_kv_i64(&b, 1, is_pass ? "passId" : (is_prod ? "productId" : "badgeId"), row_i64(r, 0)) != 0 ||
			    buf_kv_i64(&b, 0, "placeId", row_i64(r, 1)) != 0 || buf_kv_str(&b, 0, "name", row_str(r, 2)) != 0 ||
			    buf_kv_str(&b, 0, "description", row_str(r, 3)) != 0 ||
			    buf_kv_str(&b, 0, "iconUrl", row_str(r, 4)) != 0) {
				goto list_fail;
			}
			if (is_badge) {
				if (buf_kv_i64(&b, 0, "awardedCount", row_i64(r, 5)) != 0 ||
				    buf_kv_bool(&b, 0, "enabled", row_bool(r, 6)) != 0) {
					goto list_fail;
				}
			} else {
				if (buf_kv_i64(&b, 0, "priceUnits", row_i64(r, 5)) != 0 ||
				    buf_kv_bool(&b, 0, "isForSale", row_bool(r, 6)) != 0) {
					goto list_fail;
				}
			}
			if (buf_kv_str(&b, 0, "createdAt", row_str(r, 7)) != 0 ||
			    buf_kv_str(&b, 0, "updatedAt", row_str(r, 8)) != 0 || buf_putc(&b, '}') != 0) {
				goto list_fail;
			}
		}
		if (buf_puts(&b, "]}\n") != 0) goto list_fail;
		pg_result_free(&res);
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	list_fail:
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}

	// All write operations require a claimed account + ownership of the experience.
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	int own_rc = check_experience_owner(st, place_id, &sess, resp);
	if (own_rc != 0) return own_rc;

	if (strcmp(req->method, "DELETE") == 0 && item_id > 0) {
		char iid_s[32];
		snprintf(iid_s, sizeof(iid_s), "%" PRId64, item_id);
		const char *p2[2] = {iid_s, pid_s};
		const char *dsql =
		    is_pass
		        ? "DELETE FROM roblox_catalog_passes WHERE pass_id = $1::bigint AND place_id = $2::bigint RETURNING pass_id::text"
		    : is_prod
		        ? "DELETE FROM roblox_catalog_dev_products WHERE product_id = $1::bigint AND place_id = $2::bigint RETURNING product_id::text"
		        : "DELETE FROM roblox_catalog_badges WHERE badge_id = $1::bigint AND place_id = $2::bigint RETURNING badge_id::text";
		hw_app_pg_result dr;
		memset(&dr, 0, sizeof(dr));
		if (pg_exec(st->pg, dsql, 2, p2, &dr) != 0) {
			pg_result_free(&dr);
			return resp_err(resp, 500, "delete failed");
		}
		if (dr.row_count == 0) {
			pg_result_free(&dr);
			return resp_err(resp, 404, "item not found");
		}
		pg_result_free(&dr);
		char out[96];
		snprintf(out, sizeof(out), "{\"deleted\":true,\"%s\":%" PRId64 "}\n",
		         is_pass ? "passId" : (is_prod ? "productId" : "badgeId"), item_id);
		hw_app_http_resp_set_json(resp, 200, out);
		return 1;
	}

	if (!req->body || req->body_len == 0 || req->body_len > 65536u) {
		return resp_err(resp, 400, "invalid JSON body");
	}
	const char *body = (const char *)req->body;

	char name[128] = "";
	char desc[1024] = "";
	char icon[520] = "";
	int64_t price_units = is_prod ? 10 : 0;
	int flag = 1; // isForSale or enabled

	if (strcmp(req->method, "POST") == 0 && item_id == 0) {
		if (json_get_str(body, req->body_len, "name", name, sizeof(name)) != 1 || !valid_text_field(name, 1, 100)) {
			return resp_err(resp, 400, "name must be 1..100 characters");
		}
		if (json_get_str(body, req->body_len, "description", desc, sizeof(desc)) < 0 ||
		    !valid_text_field(desc, 0, 1000)) {
			return resp_err(resp, 400, "invalid description");
		}
		if (json_get_str(body, req->body_len, "iconUrl", icon, sizeof(icon)) < 0 || !valid_icon_or_thumb_url(icon)) {
			return resp_err(resp, 400, "invalid iconUrl");
		}
		if (!is_badge) {
			if (json_get_i64(body, req->body_len, "priceUnits", &price_units) < 0 || price_units < (is_prod ? 1 : 0) ||
			    price_units > 1000000000LL) {
				return resp_err(resp, 400, is_prod ? "priceUnits must be >= 1" : "priceUnits must be >= 0");
			}
			(void)json_get_bool(body, req->body_len, "isForSale", &flag);
		} else {
			(void)json_get_bool(body, req->body_len, "enabled", &flag);
		}

		char acc_s[32], price_s[32];
		snprintf(acc_s, sizeof(acc_s), "%" PRId64, sess.account_id);
		snprintf(price_s, sizeof(price_s), "%" PRId64, price_units);

		hw_app_pg_result r;
		memset(&r, 0, sizeof(r));
		int prc = 0;
		if (is_pass) {
			const char *params[7] = {pid_s, acc_s, name, desc, icon, price_s, flag ? "true" : "false"};
			prc = pg_exec(st->pg,
			              "INSERT INTO roblox_catalog_passes "
			              "(place_id, author_account_id, name, description, icon_url, price_units, is_for_sale) "
			              "VALUES ($1::bigint, $2::bigint, $3, $4, $5, $6::bigint, $7::boolean) "
			              "RETURNING pass_id::text, place_id::text, name, description, icon_url, price_units::text, "
			              "          is_for_sale::text, created_at::text, updated_at::text",
			              7, params, &r);
		} else if (is_prod) {
			const char *params[7] = {pid_s, acc_s, name, desc, icon, price_s, flag ? "true" : "false"};
			prc = pg_exec(st->pg,
			              "INSERT INTO roblox_catalog_dev_products "
			              "(place_id, author_account_id, name, description, icon_url, price_units, is_for_sale) "
			              "VALUES ($1::bigint, $2::bigint, $3, $4, $5, $6::bigint, $7::boolean) "
			              "RETURNING product_id::text, place_id::text, name, description, icon_url, price_units::text, "
			              "          is_for_sale::text, created_at::text, updated_at::text",
			              7, params, &r);
		} else {
			const char *params[6] = {pid_s, acc_s, name, desc, icon, flag ? "true" : "false"};
			prc = pg_exec(st->pg,
			              "INSERT INTO roblox_catalog_badges "
			              "(place_id, author_account_id, name, description, icon_url, enabled) "
			              "VALUES ($1::bigint, $2::bigint, $3, $4, $5, $6::boolean) "
			              "RETURNING badge_id::text, place_id::text, name, description, icon_url, awarded_count::text, "
			              "          enabled::text, created_at::text, updated_at::text",
			              6, params, &r);
		}
		if (prc != 0 || r.row_count == 0) {
			pg_result_free(&r);
			return resp_err(resp, 500, "failed to create monetization item");
		}

		hw_buf b;
		hw_buf_init(&b);
		const char *obj_key = is_pass ? "pass" : (is_prod ? "devProduct" : "badge");
		const hw_app_pg_row *row = &r.rows[0];
		if (buf_putc(&b, '{') != 0 || buf_json_str(&b, obj_key) != 0 || buf_puts(&b, ":{") != 0 ||
		    buf_kv_i64(&b, 1, is_pass ? "passId" : (is_prod ? "productId" : "badgeId"), row_i64(row, 0)) != 0 ||
		    buf_kv_i64(&b, 0, "placeId", row_i64(row, 1)) != 0 || buf_kv_str(&b, 0, "name", row_str(row, 2)) != 0 ||
		    buf_kv_str(&b, 0, "description", row_str(row, 3)) != 0 ||
		    buf_kv_str(&b, 0, "iconUrl", row_str(row, 4)) != 0 ||
		    (is_badge ? (buf_kv_i64(&b, 0, "awardedCount", row_i64(row, 5)) != 0 ||
		                 buf_kv_bool(&b, 0, "enabled", row_bool(row, 6)) != 0)
		              : (buf_kv_i64(&b, 0, "priceUnits", row_i64(row, 5)) != 0 ||
		                 buf_kv_bool(&b, 0, "isForSale", row_bool(row, 6)) != 0)) ||
		    buf_kv_str(&b, 0, "createdAt", row_str(row, 7)) != 0 ||
		    buf_kv_str(&b, 0, "updatedAt", row_str(row, 8)) != 0 || buf_puts(&b, "}}\n") != 0) {
			pg_result_free(&r);
			hw_buf_free(&b);
			return -1;
		}
		pg_result_free(&r);
		int rc = resp_json_buf(resp, 201, &b);
		hw_buf_free(&b);
		return rc;
	}

	if (strcmp(req->method, "PATCH") == 0 && item_id > 0) {
		char iid_s[32];
		snprintf(iid_s, sizeof(iid_s), "%" PRId64, item_id);
		int has_name = (json_get_str(body, req->body_len, "name", name, sizeof(name)) == 1);
		int has_desc = (json_get_str(body, req->body_len, "description", desc, sizeof(desc)) == 1);
		int has_icon = (json_get_str(body, req->body_len, "iconUrl", icon, sizeof(icon)) == 1);
		if (has_name && !valid_text_field(name, 1, 100)) return resp_err(resp, 400, "invalid name");
		if (has_desc && !valid_text_field(desc, 0, 1000)) return resp_err(resp, 400, "invalid description");
		if (has_icon && !valid_icon_or_thumb_url(icon)) return resp_err(resp, 400, "invalid iconUrl");

		int has_price = 0;
		int has_flag = 0;
		if (!is_badge) {
			has_price = (json_get_i64(body, req->body_len, "priceUnits", &price_units) == 1);
			if (has_price && (price_units < (is_prod ? 1 : 0) || price_units > 1000000000LL)) {
				return resp_err(resp, 400, "invalid priceUnits");
			}
			has_flag = (json_get_bool(body, req->body_len, "isForSale", &flag) == 1);
		} else {
			has_flag = (json_get_bool(body, req->body_len, "enabled", &flag) == 1);
		}

		char price_s[32];
		snprintf(price_s, sizeof(price_s), "%" PRId64, price_units);
		hw_app_pg_result r;
		memset(&r, 0, sizeof(r));
		int prc = 0;
		if (is_pass) {
			const char *params[7] = {iid_s,
			                         pid_s,
			                         has_name ? name : NULL,
			                         has_desc ? desc : NULL,
			                         has_icon ? icon : NULL,
			                         has_price ? price_s : NULL,
			                         has_flag ? (flag ? "true" : "false") : NULL};
			prc = pg_exec(st->pg,
			              "UPDATE roblox_catalog_passes "
			              "SET name = COALESCE($3, name), description = COALESCE($4, description), "
			              "    icon_url = COALESCE($5, icon_url), price_units = COALESCE($6::bigint, price_units), "
			              "    is_for_sale = COALESCE($7::boolean, is_for_sale), updated_at = NOW() "
			              "WHERE pass_id = $1::bigint AND place_id = $2::bigint "
			              "RETURNING pass_id::text, place_id::text, name, description, icon_url, price_units::text, "
			              "          is_for_sale::text, created_at::text, updated_at::text",
			              7, params, &r);
		} else if (is_prod) {
			const char *params[7] = {iid_s,
			                         pid_s,
			                         has_name ? name : NULL,
			                         has_desc ? desc : NULL,
			                         has_icon ? icon : NULL,
			                         has_price ? price_s : NULL,
			                         has_flag ? (flag ? "true" : "false") : NULL};
			prc = pg_exec(st->pg,
			              "UPDATE roblox_catalog_dev_products "
			              "SET name = COALESCE($3, name), description = COALESCE($4, description), "
			              "    icon_url = COALESCE($5, icon_url), price_units = COALESCE($6::bigint, price_units), "
			              "    is_for_sale = COALESCE($7::boolean, is_for_sale), updated_at = NOW() "
			              "WHERE product_id = $1::bigint AND place_id = $2::bigint "
			              "RETURNING product_id::text, place_id::text, name, description, icon_url, price_units::text, "
			              "          is_for_sale::text, created_at::text, updated_at::text",
			              7, params, &r);
		} else {
			const char *params[6] = {iid_s,
			                         pid_s,
			                         has_name ? name : NULL,
			                         has_desc ? desc : NULL,
			                         has_icon ? icon : NULL,
			                         has_flag ? (flag ? "true" : "false") : NULL};
			prc = pg_exec(st->pg,
			              "UPDATE roblox_catalog_badges "
			              "SET name = COALESCE($3, name), description = COALESCE($4, description), "
			              "    icon_url = COALESCE($5, icon_url), enabled = COALESCE($6::boolean, enabled), "
			              "    updated_at = NOW() "
			              "WHERE badge_id = $1::bigint AND place_id = $2::bigint "
			              "RETURNING badge_id::text, place_id::text, name, description, icon_url, awarded_count::text, "
			              "          enabled::text, created_at::text, updated_at::text",
			              6, params, &r);
		}
		if (prc != 0) {
			pg_result_free(&r);
			return resp_err(resp, 500, "failed to update monetization item");
		}
		if (r.row_count == 0) {
			pg_result_free(&r);
			return resp_err(resp, 404, "item not found");
		}

		hw_buf b;
		hw_buf_init(&b);
		const char *obj_key = is_pass ? "pass" : (is_prod ? "devProduct" : "badge");
		const hw_app_pg_row *row = &r.rows[0];
		if (buf_putc(&b, '{') != 0 || buf_json_str(&b, obj_key) != 0 || buf_puts(&b, ":{") != 0 ||
		    buf_kv_i64(&b, 1, is_pass ? "passId" : (is_prod ? "productId" : "badgeId"), row_i64(row, 0)) != 0 ||
		    buf_kv_i64(&b, 0, "placeId", row_i64(row, 1)) != 0 || buf_kv_str(&b, 0, "name", row_str(row, 2)) != 0 ||
		    buf_kv_str(&b, 0, "description", row_str(row, 3)) != 0 ||
		    buf_kv_str(&b, 0, "iconUrl", row_str(row, 4)) != 0 ||
		    (is_badge ? (buf_kv_i64(&b, 0, "awardedCount", row_i64(row, 5)) != 0 ||
		                 buf_kv_bool(&b, 0, "enabled", row_bool(row, 6)) != 0)
		              : (buf_kv_i64(&b, 0, "priceUnits", row_i64(row, 5)) != 0 ||
		                 buf_kv_bool(&b, 0, "isForSale", row_bool(row, 6)) != 0)) ||
		    buf_kv_str(&b, 0, "createdAt", row_str(row, 7)) != 0 ||
		    buf_kv_str(&b, 0, "updatedAt", row_str(row, 8)) != 0 || buf_puts(&b, "}}\n") != 0) {
			pg_result_free(&r);
			hw_buf_free(&b);
			return -1;
		}
		pg_result_free(&r);
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}

	return resp_err(resp, 405, "method not allowed");
}

// ---- HTTP router ------------------------------------------------------------------------------

static int creator_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	creator_state *st = (creator_state *)state;
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	const char *path = req->path;

	// Safe static serving for uploaded assets: /uploads/assets/<filename>
	if (strncmp(path, "/uploads/assets/", 16) == 0) {
		return handle_serve_upload(st, req, path + 16, resp);
	}

	if (strncmp(path, "/roblox/creator", 15) != 0) return 0;
	const char *sub = path + 15;

	if (strcmp(sub, "/health") == 0) {
		char out[256];
		snprintf(out, sizeof(out), "{\"ok\":true,\"module\":\"roblox_creator\",\"schemaReady\":%s}\n",
		         st->schema_ready ? "true" : "false");
		hw_app_http_resp_set_json(resp, 200, out);
		resp_add_header(resp, "Cache-Control: no-store");
		return 1;
	}

	if (strcmp(sub, "/dashboard") == 0) {
		if (strcmp(req->method, "GET") != 0) return resp_err(resp, 405, "method not allowed");
		return handle_dashboard(st, req, resp);
	}

	if (strcmp(sub, "/assets") == 0) {
		if (strcmp(req->method, "GET") == 0) return handle_list_assets(st, req, resp);
		if (strcmp(req->method, "POST") == 0) return handle_create_asset(st, req, resp);
		return resp_err(resp, 405, "method not allowed");
	}

	if (strncmp(sub, "/assets/", 8) == 0) {
		int64_t asset_id = 0;
		if (!parse_i64_segment(sub + 8, &asset_id)) return resp_err(resp, 400, "invalid asset id");
		if (strcmp(req->method, "PATCH") == 0) return handle_patch_asset(st, req, asset_id, resp);
		return resp_err(resp, 405, "method not allowed");
	}

	if (strcmp(sub, "/experiences") == 0) {
		if (strcmp(req->method, "GET") == 0) return handle_list_experiences(st, req, resp);
		if (strcmp(req->method, "POST") == 0) return handle_create_experience(st, req, resp);
		return resp_err(resp, 405, "method not allowed");
	}

	if (strncmp(sub, "/experiences/", 13) == 0) {
		const char *rest = sub + 13;
		const char *slash = strchr(rest, '/');
		char pid_buf[32];
		size_t pid_len = slash ? (size_t)(slash - rest) : strlen(rest);
		if (pid_len == 0 || pid_len >= sizeof(pid_buf)) return resp_err(resp, 400, "invalid placeId");
		memcpy(pid_buf, rest, pid_len);
		pid_buf[pid_len] = '\0';
		int64_t place_id = 0;
		if (!parse_i64_segment(pid_buf, &place_id)) return resp_err(resp, 400, "invalid placeId");

		if (!slash) {
			if (strcmp(req->method, "PATCH") == 0) return handle_patch_experience(st, req, place_id, resp);
			return resp_err(resp, 405, "method not allowed");
		}
		if (strcmp(slash, "/upload") == 0) {
			if (strcmp(req->method, "POST") == 0) return handle_upload_experience(st, req, place_id, resp);
			return resp_err(resp, 405, "method not allowed");
		}

		// Sub-resources: /passes[/:id], /dev-products[/:id], /badges[/:id]
		const char *kind_start = slash + 1;
		const char *slash2 = strchr(kind_start, '/');
		char kind[32];
		size_t klen = slash2 ? (size_t)(slash2 - kind_start) : strlen(kind_start);
		if (klen == 0 || klen >= sizeof(kind)) return resp_err(resp, 404, "not found");
		memcpy(kind, kind_start, klen);
		kind[klen] = '\0';

		int64_t item_id = 0;
		if (slash2) {
			if (!parse_i64_segment(slash2 + 1, &item_id)) return resp_err(resp, 400, "invalid item id");
		}
		return handle_experience_monetize(st, req, place_id, kind, item_id, resp);
	}

	return resp_err(resp, 404, "not found");
}

// ---- Lifecycle --------------------------------------------------------------------------------

static void parse_arg_kv(const char *arg, creator_state *st) {
	if (!arg || !*arg) return;
	const char *p = arg;
	while (*p) {
		while (*p == ' ' || *p == ',' || *p == '\t') p++;
		if (!*p) break;
		const char *eq = strchr(p, '=');
		if (!eq) break;
		size_t klen = (size_t)(eq - p);
		const char *val = eq + 1;
		const char *end = val;
		while (*end && *end != ' ' && *end != ',' && *end != '\t') end++;
		size_t vlen = (size_t)(end - val);
		if (klen == 11 && strncmp(p, "uploads_dir", 11) == 0 && vlen > 0 && vlen < sizeof(st->uploads_dir)) {
			memcpy(st->uploads_dir, val, vlen);
			st->uploads_dir[vlen] = '\0';
		} else if (klen == 10 && strncmp(p, "places_dir", 10) == 0 && vlen > 0 && vlen < sizeof(st->places_dir)) {
			memcpy(st->places_dir, val, vlen);
			st->places_dir[vlen] = '\0';
		}
		p = end;
	}
}

static void *creator_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	creator_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	st->pg = host ? host->pg : NULL;
	snprintf(st->uploads_dir, sizeof(st->uploads_dir), "/var/www/roblox/uploads/assets");
	snprintf(st->places_dir, sizeof(st->places_dir), "/var/www/roblox/places");

	const char *env_u = getenv("HOLYWISP_ROBLOX_UPLOADS_DIR");
	if (env_u && env_u[0]) snprintf(st->uploads_dir, sizeof(st->uploads_dir), "%s", env_u);
	const char *env_p = getenv("HOLYWISP_ROBLOX_PLACES_DIR");
	if (env_p && env_p[0]) snprintf(st->places_dir, sizeof(st->places_dir), "%s", env_p);
	if (host && host->arg) parse_arg_kv(host->arg, st);

	if (st->pg) {
		char serr[256] = "";
		if (creator_init_schema(st, serr, sizeof(serr)) != 0) {
			HW_WARN("roblox_creator", "schema init failed (continuing degraded): %s", serr);
		}
	}
	return st;
}

static void creator_destroy(void *state) {
	free(state);
}

static const hw_app_module ROBLOX_CREATOR_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_creator",
    .default_mounts = {"/roblox/creator", "/uploads/assets"},
    .default_mount_count = 2,
    .init = creator_init,
    .on_http = creator_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = creator_destroy,
};

const hw_app_module *hw_app_roblox_creator_v1(void) {
	return &ROBLOX_CREATOR_MODULE;
}
