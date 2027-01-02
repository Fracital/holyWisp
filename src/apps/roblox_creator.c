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
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

// ---- Module state & session hook --------------------------------------------------------------

static hw_roblox_session_lookup_fn g_creator_session_lookup = NULL;

void hw_roblox_creator_set_session_lookup(hw_roblox_session_lookup_fn fn) {
	g_creator_session_lookup = fn;
}

#define OC_MAX_DS_VERSIONS 16
#define OC_MAX_DS_VALUE_BYTES (256u * 1024u)
#define OC_MAX_STD_ENTRIES 16384u
#define OC_MAX_ORD_ENTRIES 16384u
#define OC_MAX_PLACE_VERS 4096u
#define OC_MAX_MSG_BYTES 1024u
#define OC_MSG_RING_CAP 64u

typedef struct oc_ds_version {
	char version[40];
	char created_at[32];
	char *value;
	size_t value_len;
	int deleted;
} oc_ds_version;

typedef struct oc_std_entry {
	int64_t universe_id;
	char datastore[64];
	char scope[64];
	char key[64];
	int64_t next_ver;
	size_t ver_count;
	oc_ds_version versions[OC_MAX_DS_VERSIONS];
} oc_std_entry;

typedef struct oc_ord_entry {
	int64_t universe_id;
	char datastore[64];
	char scope[64];
	char id[64];
	int64_t value;
	char updated_at[32];
} oc_ord_entry;

typedef struct oc_msg_item {
	int64_t universe_id;
	char topic[84];
	char message[OC_MAX_MSG_BYTES + 1];
	char published_at[32];
} oc_msg_item;

typedef struct oc_place_ver {
	int64_t place_id;
	int64_t version_number;
	char file_name[128];
	size_t file_size;
	int is_published;
	char created_at[32];
} oc_place_ver;

typedef struct creator_state {
	hw_app_pg_pool *pg;
	char uploads_dir[PATH_MAX];
	char places_dir[PATH_MAX];
	int schema_ready;

	pthread_mutex_t oc_mu;
	int oc_mu_ready;
	oc_std_entry *std_entries;
	size_t std_count;
	size_t std_cap;
	oc_ord_entry *ord_entries;
	size_t ord_count;
	size_t ord_cap;
	oc_msg_item msgs[OC_MSG_RING_CAP];
	size_t msg_head;
	size_t msg_count;
	oc_place_ver *place_vers;
	size_t place_ver_count;
	size_t place_ver_cap;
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
	static const char HEX[] = "0123456789abcdef";
	if (buf_putc(b, '"') != 0) return -1;
	if (s) {
		const unsigned char *p = (const unsigned char *)s;
		while (*p) {
			const unsigned char *run = p;
			while (*p) {
				unsigned char c = *p;
				if (c < 0x20u || c == '"' || c == '\\') break;
				p++;
			}
			if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
			if (!*p) break;
			unsigned char c = *p++;
			if (c == '"') {
				if (hw_buf_append(b, "\\\"", 2) != 0) return -1;
			} else if (c == '\\') {
				if (hw_buf_append(b, "\\\\", 2) != 0) return -1;
			} else if (c == '\n') {
				if (hw_buf_append(b, "\\n", 2) != 0) return -1;
			} else if (c == '\r') {
				if (hw_buf_append(b, "\\r", 2) != 0) return -1;
			} else if (c == '\t') {
				if (hw_buf_append(b, "\\t", 2) != 0) return -1;
			} else {
				char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
				if (hw_buf_append(b, esc, 6) != 0) return -1;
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
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	resp_add_header(resp, "Cache-Control: no-store");
	resp_add_header(resp, "X-Content-Type-Options: nosniff");
	if (hw_buf_avail(b) > 0) {
		if (hw_app_http_resp_set_body(resp, hw_buf_head(b), hw_buf_avail(b)) != 0) return -1;
	}
	return 1;
}

static int resp_err(hw_app_http_resp *resp, int status, const char *msg) {
	const char *m = msg ? msg : "error";
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"error\":") != 0 || buf_json_str(&b, m) != 0 || buf_puts(&b, ",\"message\":") != 0 ||
	    buf_json_str(&b, m) != 0 || buf_puts(&b, ",\"errors\":[{\"code\":0,\"message\":") != 0 ||
	    buf_json_str(&b, m) != 0 || buf_puts(&b, "}]}\n") != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = resp_json_buf(resp, status, &b);
	hw_buf_free(&b);
	return rc;
}

static int resp_405(hw_app_http_resp *resp, const char *allow) {
	if (allow && allow[0]) {
		char hdr[128];
		snprintf(hdr, sizeof(hdr), "Allow: %s", allow);
		resp_add_header(resp, hdr);
	}
	return resp_err(resp, 405, "method not allowed");
}

static const char *req_header(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	unsigned char n0 = (unsigned char)name[0];
	unsigned char nl = (n0 >= 'A' && n0 <= 'Z') ? (unsigned char)(n0 + 32) : n0;
	for (size_t i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		if (!hn) continue;
		unsigned char h0 = (unsigned char)hn[0];
		if (h0 >= 'A' && h0 <= 'Z') h0 = (unsigned char)(h0 + 32);
		if (h0 == nl && strcasecmp(hn, name) == 0) {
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
					long decoded = strtol(hx, NULL, 16);
					if (decoded == 0) return 0; // reject NUL-byte smuggling
					out[n++] = (char)decoded;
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
			if (depth < 0) return NULL;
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

static int json_hex4(const char *p, uint32_t *out) {
	uint32_t v = 0;
	for (int i = 0; i < 4; i++) {
		unsigned char c = (unsigned char)p[i];
		v <<= 4;
		if (c >= '0' && c <= '9') {
			v |= (uint32_t)(c - '0');
		} else if (c >= 'a' && c <= 'f') {
			v |= (uint32_t)(c - 'a' + 10);
		} else if (c >= 'A' && c <= 'F') {
			v |= (uint32_t)(c - 'A' + 10);
		} else {
			return -1;
		}
	}
	*out = v;
	return 0;
}

static size_t utf8_encode(uint32_t cp, char out[4]) {
	if (cp <= 0x7Fu) {
		out[0] = (char)cp;
		return 1;
	}
	if (cp <= 0x7FFu) {
		out[0] = (char)(0xC0u | (cp >> 6));
		out[1] = (char)(0x80u | (cp & 0x3Fu));
		return 2;
	}
	if (cp <= 0xFFFFu) {
		out[0] = (char)(0xE0u | (cp >> 12));
		out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
		out[2] = (char)(0x80u | (cp & 0x3Fu));
		return 3;
	}
	if (cp <= 0x10FFFFu) {
		out[0] = (char)(0xF0u | (cp >> 18));
		out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
		out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
		out[3] = (char)(0x80u | (cp & 0x3Fu));
		return 4;
	}
	return 0;
}

static int json_is_delim(char c) {
	return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',' || c == '}' || c == ']';
}

static int json_is_null(const char *v, const char *end) {
	size_t rem = (size_t)(end - v);
	return rem >= 4 && memcmp(v, "null", 4) == 0 && (rem == 4 || json_is_delim(v[4]));
}

// Returns 1 if found and parsed, 0 if absent or null, -1 if wrong type or truncated.
static int json_get_str(const char *json, size_t len, const char *key, char *out, size_t out_cap) {
	const char *v = json_find_key(json, len, key);
	if (!v) return 0;
	const char *end = json + len;
	if (json_is_null(v, end)) return 0;
	if (v >= end || *v != '"') return -1;
	v++;
	size_t n = 0;
	while (v < end && *v != '"') {
		char ch = *v++;
		if (ch == '\0') return -1;
		if (ch == '\\') {
			if (v >= end) return -1;
			char esc = *v++;
			if (esc == '\0') return -1;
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
			case 'b':
				ch = '\b';
				break;
			case 'f':
				ch = '\f';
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
			case 'u': {
				if (v + 4 > end) return -1;
				uint32_t cp = 0;
				if (json_hex4(v, &cp) != 0) return -1;
				v += 4;
				if (cp >= 0xD800u && cp <= 0xDBFFu && v + 6 <= end && v[0] == '\\' && v[1] == 'u') {
					uint32_t lo = 0;
					if (json_hex4(v + 2, &lo) == 0 && lo >= 0xDC00u && lo <= 0xDFFFu) {
						cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
						v += 6;
					} else {
						return -1;
					}
				} else if (cp == 0 || (cp >= 0xD800u && cp <= 0xDFFFu)) {
					return -1;
				}
				char u8[4];
				size_t ulen = utf8_encode(cp, u8);
				if (ulen == 0 || n + ulen >= out_cap) return -1;
				memcpy(out + n, u8, ulen);
				n += ulen;
				continue;
			}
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
	if (json_is_null(v, end)) return 0;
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
		if (ch == '\0') {
			free(buf);
			return -1;
		}
		if (ch == '\\' && p + 1 < v) {
			p++;
			if (*p == '\0') {
				free(buf);
				return -1;
			}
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
			case 'b':
				ch = '\b';
				break;
			case 'f':
				ch = '\f';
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
			case 'u': {
				if (p + 5 > v) {
					free(buf);
					return -1;
				}
				uint32_t cp = 0;
				if (json_hex4(p + 1, &cp) != 0) {
					free(buf);
					return -1;
				}
				p += 4;
				if (cp >= 0xD800u && cp <= 0xDBFFu && p + 6 < v && p[1] == '\\' && p[2] == 'u') {
					uint32_t lo = 0;
					if (json_hex4(p + 3, &lo) == 0 && lo >= 0xDC00u && lo <= 0xDFFFu) {
						cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
						p += 6;
					} else {
						free(buf);
						return -1;
					}
				} else if (cp == 0 || (cp >= 0xD800u && cp <= 0xDFFFu)) {
					free(buf);
					return -1;
				}
				char u8[4];
				size_t ulen = utf8_encode(cp, u8);
				if (ulen == 0 || n + ulen > raw_len) {
					free(buf);
					return -1;
				}
				memcpy(buf + n, u8, ulen);
				n += ulen;
				continue;
			}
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
	if (json_is_null(v, end)) return 0;
	if (*v != '-' && !isdigit((unsigned char)*v)) return -1;
	char tmp[32];
	size_t n = 0;
	if (*v == '-') tmp[n++] = *v++;
	if (v >= end || !isdigit((unsigned char)*v)) return -1;
	while (v < end && n + 1 < sizeof(tmp) && isdigit((unsigned char)*v)) {
		tmp[n++] = *v++;
	}
	if (v < end && !json_is_delim(*v)) return -1;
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
	const char *end = json + len;
	if (json_is_null(v, end)) return 0;
	size_t rem = (size_t)(end - v);
	if (rem >= 4 && memcmp(v, "true", 4) == 0 && (rem == 4 || json_is_delim(v[4]))) {
		*out = 1;
		return 1;
	}
	if (rem >= 5 && memcmp(v, "false", 5) == 0 && (rem == 5 || json_is_delim(v[5]))) {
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
		if (c == '=') {
			for (size_t j = i + 1; j < in_len; j++) {
				unsigned char tc = (unsigned char)in[j];
				if (tc != '=' && tc != ' ' && tc != '\t' && tc != '\r' && tc != '\n') {
					free(buf);
					return -1;
				}
			}
			break;
		}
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
	const char *b = strcasestr(ct, "boundary");
	if (!b) return 0;
	b += 8;
	while (*b == ' ' || *b == '\t') b++;
	if (*b != '=') return 0;
	b++;
	while (*b == ' ' || *b == '\t') b++;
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
	// Scope attribute lookup to the Content-Disposition header line so Content-Type parameters cannot shadow it.
	const char *line = hdr;
	const char *hdr_end = hdr + hlen;
	const char *disp = NULL;
	size_t disp_len = 0;
	while (line < hdr_end) {
		const char *nl = memchr(line, '\n', (size_t)(hdr_end - line));
		size_t llen = nl ? (size_t)(nl - line) : (size_t)(hdr_end - line);
		if (llen > 20 && strncasecmp(line, "Content-Disposition:", 20) == 0) {
			disp = line + 20;
			disp_len = llen - 20;
			break;
		}
		if (!nl) break;
		line = nl + 1;
	}
	if (!disp) return;

	size_t alen = strlen(attr);
	for (size_t i = 0; i + alen + 2 <= disp_len; i++) {
		if (i > 0) {
			unsigned char prev = (unsigned char)disp[i - 1];
			if (isalnum(prev) || prev == '-' || prev == '_') continue;
		}
		if (disp[i + alen] == '=' && strncasecmp(disp + i, attr, alen) == 0) {
			const char *p = disp + i + alen + 1;
			const char *end = disp + disp_len;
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
	// MPEG-1/2/2.5 frame sync: 11 set bits, non-reserved version/layer/bitrate/sample-rate.
	if (d[0] == 0xFF && (d[1] & 0xE0u) == 0xE0u && (d[1] & 0x18u) != 0x08u && (d[1] & 0x06u) != 0 &&
	    (d[2] & 0xF0u) != 0xF0u && (d[2] & 0x0Cu) != 0x0Cu) {
		return 1;
	}
	return 0;
}

static int is_roblox_binary(const uint8_t *d, size_t n) {
	return n >= 8 && memcmp(d, "<roblox!", 8) == 0;
}

static int is_roblox_xml(const uint8_t *d, size_t n) {
	size_t off = 0;
	if (n >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) off = 3;
	while (off < n && (d[off] == ' ' || d[off] == '\t' || d[off] == '\r' || d[off] == '\n')) off++;
	// Allow standard XML declaration prolog (<?xml version="1.0" ...?>) exported by Studio 0.751.
	if (off + 5 <= n && memcmp(d + off, "<?xml", 5) == 0) {
		const uint8_t *end_decl = mem_find(d + off + 5, n - off - 5, (const uint8_t *)"?>", 2);
		if (!end_decl || (size_t)(end_decl - (d + off)) > 256u) return 0;
		off = (size_t)((end_decl + 2) - d);
		while (off < n && (d[off] == ' ' || d[off] == '\t' || d[off] == '\r' || d[off] == '\n')) off++;
	}
	if (off + 7 > n) return 0;
	if (memcmp(d + off, "<roblox", 7) != 0) return 0;
	if (off + 7 < n && d[off + 7] == '!') return 0; // handled by binary check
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

static int64_t asset_type_to_roblox_id(const char *asset_type) {
	if (!asset_type) return 0;
	if (strcmp(asset_type, "tshirt") == 0) return 2;
	if (strcmp(asset_type, "audio") == 0) return 3;
	if (strcmp(asset_type, "mesh") == 0) return 4;
	if (strcmp(asset_type, "hat") == 0) return 8;
	if (strcmp(asset_type, "model") == 0) return 10;
	if (strcmp(asset_type, "shirt") == 0) return 11;
	if (strcmp(asset_type, "pants") == 0) return 12;
	if (strcmp(asset_type, "decal") == 0) return 13;
	if (strcmp(asset_type, "face") == 0) return 18;
	if (strcmp(asset_type, "gear") == 0) return 19;
	if (strcmp(asset_type, "bundle") == 0) return 32;
	if (strcmp(asset_type, "accessory") == 0) return 41;
	return 0;
}

static const char *normalize_asset_type(const char *raw, int64_t type_id) {
	if (raw && raw[0]) {
		if (strcasecmp(raw, "shirt") == 0) return "shirt";
		if (strcasecmp(raw, "tshirt") == 0 || strcasecmp(raw, "t-shirt") == 0) return "tshirt";
		if (strcasecmp(raw, "pants") == 0) return "pants";
		if (strcasecmp(raw, "accessory") == 0) return "accessory";
		if (strcasecmp(raw, "hat") == 0) return "hat";
		if (strcasecmp(raw, "face") == 0) return "face";
		if (strcasecmp(raw, "gear") == 0) return "gear";
		if (strcasecmp(raw, "bundle") == 0) return "bundle";
		if (strcasecmp(raw, "decal") == 0 || strcasecmp(raw, "image") == 0) return "decal";
		if (strcasecmp(raw, "audio") == 0) return "audio";
		if (strcasecmp(raw, "model") == 0) return "model";
		if (strcasecmp(raw, "mesh") == 0 || strcasecmp(raw, "meshpart") == 0) return "mesh";
		return NULL;
	}
	switch (type_id) {
	case 1:
	case 13:
		return "decal";
	case 2:
		return "tshirt";
	case 3:
		return "audio";
	case 4:
	case 40:
		return "mesh";
	case 8:
		return "hat";
	case 10:
		return "model";
	case 11:
		return "shirt";
	case 12:
		return "pants";
	case 18:
		return "face";
	case 19:
		return "gear";
	case 32:
		return "bundle";
	case 41:
	case 42:
	case 43:
	case 44:
	case 45:
	case 46:
	case 47:
		return "accessory";
	default:
		return NULL;
	}
}

static int valid_genre(const char *s) {
	if (!s || !s[0]) return 0;
	size_t n = strlen(s);
	if (n == 0 || n > 32) return 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!(isalnum(c) || c == '-' || c == '_' || c == ' ')) return 0;
	}
	return 1;
}

static int valid_place_file(const char *s) {
	if (!s || !s[0]) return 0;
	size_t n = strlen(s);
	if (n == 0 || n > 128) return 0;
	if (s[0] == '.' || strstr(s, "..") != NULL) return 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!(isalnum(c) || c == '.' || c == '-' || c == '_')) return 0;
	}
	return 1;
}

static int valid_slug(const char *s) {
	if (!s || !s[0]) return 0;
	size_t n = strlen(s);
	if (n == 0 || n > 96) return 0;
	if (s[0] == '-' || s[n - 1] == '-') return 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!(islower(c) || isdigit(c) || c == '-')) return 0;
	}
	return 1;
}

static int valid_icon_or_thumb_url(const char *s) {
	if (!s || !s[0]) return 1;
	size_t n = strlen(s);
	if (n > 512) return 0;
	if (strstr(s, "..") || strchr(s, '\\') || strstr(s, "//") || ci_mem_contains((const uint8_t *)s, n, "%2e") ||
	    ci_mem_contains((const uint8_t *)s, n, "%2f") || ci_mem_contains((const uint8_t *)s, n, "%5c")) {
		return 0;
	}
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < 0x20u || c == 0x7fu || c == ' ') return 0;
	}
	if (strncmp(s, "/uploads/assets/", 16) == 0 || strncmp(s, "/thumbs/", 8) == 0 ||
	    strncmp(s, "/rbx/thumb/", 11) == 0 || strncmp(s, "/stomp/thumb/", 13) == 0) {
		return 1;
	}
	return 0;
}

static void make_slug(const char *title, int64_t place_id, char *out, size_t cap) {
	size_t n = 0;
	int prev_dash = 1;
	for (const char *p = title; *p && n + 22 < cap; p++) {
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

static int pg_available(const creator_state *st) {
	return st && st->pg && st->pg->ops && st->pg->ops->exec_params ? 1 : 0;
}

static int resp_unauth(hw_app_http_resp *resp) {
	hw_app_http_resp_set_json(
	    resp, 401,
	    "{\"error\":\"unauthorized\",\"message\":\"Authentication required\","
	    "\"errors\":[{\"code\":0,\"message\":\"Authorization has been denied for this request.\"}]}\n");
	resp_add_header(resp, "Cache-Control: no-store");
	resp_add_header(resp, "X-Content-Type-Options: nosniff");
	return 1;
}

static int resp_db_unavail(hw_app_http_resp *resp) {
	hw_app_http_resp_set_json(
	    resp, 503,
	    "{\"error\":\"database_unavailable\",\"message\":\"Creator database is unavailable\","
	    "\"errors\":[{\"code\":0,\"message\":\"Service temporarily unavailable.\"}]}\n");
	resp_add_header(resp, "Cache-Control: no-store");
	resp_add_header(resp, "X-Content-Type-Options: nosniff");
	return 1;
}

static int req_has_session_cred(const hw_app_http_req *req) {
	const char *cookie = req_header(req, "Cookie");
	if (cookie && (strstr(cookie, HW_ROBLOX_MARKET_SESSION_COOKIE "=") != NULL ||
	               strstr(cookie, ".ROBLOSECURITY=") != NULL)) {
		return 1;
	}
	const char *auth = req_header(req, "Authorization");
	if (auth && strncasecmp(auth, "Bearer ", 7) == 0 && auth[7] != '\0') return 1;
	return 0;
}

// Returns 1 if authenticated, 0 if unauthenticated, -2 if DB unavailable, -1 on error.
static int lookup_session(const creator_state *st, const hw_app_http_req *req, hw_roblox_account_session *out,
                          char *err, size_t err_cap) {
	if (g_creator_session_lookup) {
		return g_creator_session_lookup(req, st->pg, out, err, err_cap);
	}
	if (!pg_available(st)) {
		memset(out, 0, sizeof(*out));
		if (!req_has_session_cred(req)) return 0;
		if (err && err_cap) snprintf(err, err_cap, "postgres pool unavailable");
		return -2;
	}
	return hw_roblox_market_default_session_lookup(req, st->pg, out, err, err_cap);
}

static int resolve_claimed_session(const creator_state *st, const hw_app_http_req *req, hw_roblox_account_session *out,
                                   hw_app_http_resp *resp) {
	char err[256] = "";
	int rc = lookup_session(st, req, out, err, sizeof(err));
	if (rc == -2) return resp_db_unavail(resp);
	if (rc < 0) {
		HW_WARN("roblox_creator", "session lookup failed: %s", err);
		return resp_err(resp, 500, "session lookup failed");
	}
	if (rc == 0) return resp_unauth(resp);
	if (out->is_guest) {
		hw_app_http_resp_set_json(
		    resp, 403,
		    "{\"error\":\"claim_required\",\"code\":\"GUEST_ACCOUNT_UNCLAIMED\","
		    "\"message\":\"Claim your Guest account by signing up to create or publish items and experiences.\"}\n");
		resp_add_header(resp, "Cache-Control: no-store");
		resp_add_header(resp, "X-Content-Type-Options: nosniff");
		return 1;
	}
	if (!pg_available(st)) return resp_db_unavail(resp);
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
			if (err && err_cap) snprintf(err, err_cap, "creator schema stmt %zu failed: %.200s", i, res.err);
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
	int64_t aid = row_i64(r, 0);
	const char *atype = row_str(r, 5);
	if (buf_putc(b, '{') != 0) return -1;
	if (buf_kv_i64(b, 1, "assetId", aid) != 0) return -1;
	if (buf_kv_i64(b, 0, "id", aid) != 0) return -1;
	if (buf_kv_i64(b, 0, "creatorAccountId", row_i64(r, 1)) != 0) return -1;
	if (buf_kv_str(b, 0, "creatorUsername", row_str(r, 2)) != 0) return -1;
	if (buf_kv_str(b, 0, "name", row_str(r, 3)) != 0) return -1;
	if (buf_kv_str(b, 0, "description", row_str(r, 4)) != 0) return -1;
	if (buf_kv_str(b, 0, "assetType", atype) != 0) return -1;
	if (buf_kv_i64(b, 0, "assetTypeId", asset_type_to_roblox_id(atype)) != 0) return -1;
	if (buf_kv_str(b, 0, "category", row_str(r, 6)) != 0) return -1;
	if (buf_kv_str(b, 0, "mimeType", row_str(r, 7)) != 0) return -1;
	if (buf_kv_str(b, 0, "fileUrl", row_str(r, 8)) != 0) return -1;
	if (buf_kv_i64(b, 0, "fileSize", row_i64(r, 9)) != 0) return -1;
	int on_sale = row_bool(r, 10);
	int64_t price = row_i64(r, 11);
	if (buf_kv_bool(b, 0, "onSale", on_sale) != 0) return -1;
	if (buf_kv_bool(b, 0, "isForSale", on_sale) != 0) return -1;
	if (buf_kv_i64(b, 0, "priceUnits", price) != 0) return -1;
	if (buf_kv_i64(b, 0, "priceInRobux", price) != 0) return -1;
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
	int64_t pid = row_i64(r, 0);
	const char *title = row_str(r, 3);
	const char *author = row_str(r, 17);
	int64_t favs = row_i64(r, 13);
	int64_t active = row_i64(r, 14);
	const char *created = row_str(r, 15);
	const char *updated = row_str(r, 16);
	if (buf_putc(b, '{') != 0) return -1;
	if (buf_kv_i64(b, 1, "placeId", pid) != 0) return -1;
	if (buf_kv_i64(b, 0, "id", pid) != 0) return -1;
	if (buf_kv_i64(b, 0, "universeId", pid) != 0) return -1;
	if (buf_kv_i64(b, 0, "rootPlaceId", pid) != 0) return -1;
	if (buf_kv_str(b, 0, "slug", row_str(r, 1)) != 0) return -1;
	if (buf_kv_str(b, 0, "placeFile", row_str(r, 2)) != 0) return -1;
	if (buf_kv_str(b, 0, "title", title) != 0) return -1;
	if (buf_kv_str(b, 0, "name", title) != 0) return -1;
	if (buf_kv_str(b, 0, "description", row_str(r, 4)) != 0) return -1;
	if (buf_kv_str(b, 0, "thumbnailUrl", row_str(r, 5)) != 0) return -1;
	if (buf_kv_str(b, 0, "genre", row_str(r, 6)) != 0) return -1;
	if (buf_kv_i64(b, 0, "maxPlayers", row_i64(r, 7)) != 0) return -1;
	int pub = row_bool(r, 8);
	if (buf_kv_bool(b, 0, "isPublished", pub) != 0) return -1;
	if (buf_kv_bool(b, 0, "public", pub) != 0) return -1;
	if (buf_kv_bool(b, 0, "isActive", pub) != 0) return -1;
	if (buf_kv_str(b, 0, "privacyType", pub ? "Public" : "Private") != 0) return -1;
	if (buf_kv_i64(b, 0, "privateServerPrice", row_i64(r, 9)) != 0) return -1;
	if (buf_kv_i64(b, 0, "visits", row_i64(r, 10)) != 0) return -1;
	if (buf_kv_i64(b, 0, "upvotes", row_i64(r, 11)) != 0) return -1;
	if (buf_kv_i64(b, 0, "downvotes", row_i64(r, 12)) != 0) return -1;
	if (buf_kv_i64(b, 0, "favoritesCount", favs) != 0) return -1;
	if (buf_kv_i64(b, 0, "favoritedCount", favs) != 0) return -1;
	if (buf_kv_i64(b, 0, "activePlayers", active) != 0) return -1;
	if (buf_kv_i64(b, 0, "playing", active) != 0) return -1;
	if (buf_kv_str(b, 0, "createdAt", created) != 0) return -1;
	if (buf_kv_str(b, 0, "created", created) != 0) return -1;
	if (buf_kv_str(b, 0, "updatedAt", updated) != 0) return -1;
	if (buf_kv_str(b, 0, "updated", updated) != 0) return -1;
	if (buf_kv_str(b, 0, "authorUsername", author) != 0) return -1;
	if (buf_kv_str(b, 0, "creatorName", author) != 0) return -1;
	if (buf_kv_str(b, 0, "creatorType", "User") != 0) return -1;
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
				if (pg_exec(st->pg,
				            "UPDATE roblox_creator_assets SET listing_id = $1::bigint WHERE asset_id = $2::bigint", 2,
				            up, &r) != 0) {
					HW_WARN("roblox_creator", "link listing %" PRId64 " to asset %" PRId64 " failed: %s", lid, asset_id,
					        r.err);
				}
				pg_result_free(&r);

				// Grant creator ownership so they can immediately equip their published avatar item.
				const char *op[3] = {acc_s, m_type, item_key};
				memset(&r, 0, sizeof(r));
				if (pg_exec(st->pg,
				            "INSERT INTO roblox_market_ownership "
				            "(account_id, item_type, place_id, item_key, quantity) "
				            "VALUES ($1::bigint, $2, 1, $3, 1) "
				            "ON CONFLICT (account_id, item_type, place_id, item_key) DO NOTHING",
				            3, op, &r) != 0) {
					HW_WARN("roblox_creator", "grant creator ownership for asset %" PRId64 " failed: %s", asset_id,
					        r.err);
				}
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
		if (pg_exec(st->pg,
		            "UPDATE roblox_market_listings SET status = 'cancelled', updated_at = NOW() "
		            "WHERE listing_id = $1::bigint",
		            1, params, &r) != 0) {
			HW_WARN("roblox_creator", "cancel market listing %" PRId64 " failed: %s", cur_listing_id, r.err);
		}
		pg_result_free(&r);
	}
	return 0;
}

// ---- Static safe serving of /uploads/assets/<filename> ----------------------------------------

static int handle_serve_upload(const creator_state *st, const hw_app_http_req *req, const char *filename,
                               hw_app_http_resp *resp) {
	if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
		return resp_405(resp, "GET, HEAD");
	}
	if (!filename || !filename[0] || filename[0] == '.' || filename[0] == '-' || strlen(filename) >= 128) {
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

	// Defense-in-depth: re-verify magic bytes (512 B covers XML prologs) before serving.
	uint8_t head[512];
	ssize_t nr;
	do {
		nr = read(fd, head, sizeof(head));
	} while (nr < 0 && errno == EINTR);
	if (nr <= 0 || lseek(fd, 0, SEEK_SET) != 0) {
		close(fd);
		return resp_err(resp, 404, "asset unreadable");
	}
	if ((strcmp(ext, "png") == 0 && !is_png(head, (size_t)nr)) ||
	    (strcmp(ext, "jpg") == 0 && !is_jpeg(head, (size_t)nr)) ||
	    (strcmp(ext, "ogg") == 0 && !is_ogg(head, (size_t)nr)) ||
	    (strcmp(ext, "mp3") == 0 && !is_mp3(head, (size_t)nr)) ||
	    (strcmp(ext, "rbxm") == 0 && !is_roblox_binary(head, (size_t)nr) && !is_roblox_xml(head, (size_t)nr)) ||
	    (strcmp(ext, "obj") == 0 &&
	     (ci_mem_contains(head, (size_t)nr, "<html") || ci_mem_contains(head, (size_t)nr, "<script") ||
	      ci_mem_contains(head, (size_t)nr, "<svg")))) {
		close(fd);
		return resp_err(resp, 403, "asset integrity mismatch");
	}

	char etag_hdr[160];
	char quoted_fn[140];
	snprintf(etag_hdr, sizeof(etag_hdr), "ETag: \"%s\"", filename);
	snprintf(quoted_fn, sizeof(quoted_fn), "\"%s\"", filename);
	const char *inm = req_header(req, "If-None-Match");
	if (inm) {
		while (*inm == ' ' || *inm == '\t') inm++;
		size_t ilen = strlen(inm);
		while (ilen > 0 && (inm[ilen - 1] == ' ' || inm[ilen - 1] == '\t')) ilen--;
		if ((ilen == 1 && inm[0] == '*') || strstr(inm, quoted_fn) != NULL) {
			close(fd);
			resp->status = 304;
			resp->file_fd = -1;
			resp->file_size = 0;
			resp_add_header(resp, etag_hdr);
			resp_add_header(resp, "X-Content-Type-Options: nosniff");
			resp_add_header(resp, "Cache-Control: public, max-age=31536000, immutable");
			return 1;
		}
	}

	resp->status = 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "%s", mime);
	resp_add_header(resp, etag_hdr);
	struct tm gmt;
	if (gmtime_r(&sb.st_mtime, &gmt) != NULL) {
		char lm_hdr[96];
		if (strftime(lm_hdr, sizeof(lm_hdr), "Last-Modified: %a, %d %b %Y %H:%M:%S GMT", &gmt) > 0) {
			resp_add_header(resp, lm_hdr);
		}
	}
	resp_add_header(resp, "X-Content-Type-Options: nosniff");
	resp_add_header(resp, "Accept-Ranges: none");
	resp_add_header(resp, "Content-Security-Policy: default-src 'none'; sandbox");
	resp_add_header(resp, "Cross-Origin-Resource-Policy: same-origin");
	resp_add_header(resp, "Cache-Control: public, max-age=31536000, immutable");
	if (strcmp(ext, "rbxm") == 0 || strcmp(ext, "obj") == 0) {
		resp_add_header(resp, "Content-Disposition: attachment");
	}
	if (strcmp(req->method, "HEAD") == 0) {
		char cl_hdr[64];
		snprintf(cl_hdr, sizeof(cl_hdr), "Content-Length: %" PRIu64, (uint64_t)sb.st_size);
		resp_add_header(resp, cl_hdr);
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
	if (s_rc == -2) return resp_db_unavail(resp);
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

	if (!pg_available(st)) {
		hw_buf_free(&b);
		return resp_db_unavail(resp);
	}

	char acc_s[32];
	snprintf(acc_s, sizeof(acc_s), "%" PRId64, sess.account_id);
	const char *p1[1] = {acc_s};

	// Fetch experiences.
	hw_app_pg_result exp_res;
	memset(&exp_res, 0, sizeof(exp_res));
	if (pg_exec(st->pg,
	            "SELECT place_id::text, slug, place_file, title, description, thumbnail_url, genre, "
	            "       max_players::text, is_published::text, COALESCE(private_server_price, 0)::text, "
	            "       visits::text, upvotes::text, downvotes::text, favorites_count::text, "
	            "       active_players::text, created_at::text, updated_at::text, author_username "
	            "FROM roblox_catalog_entries "
	            "WHERE author_account_id = $1::bigint "
	            "ORDER BY updated_at DESC, place_id DESC LIMIT 100",
	            1, p1, &exp_res) != 0) {
		HW_WARN("roblox_creator", "dashboard experiences query failed: %s", exp_res.err);
		pg_result_free(&exp_res);
		hw_buf_free(&b);
		return resp_err(resp, 500, "failed to load dashboard experiences");
	}

	// Fetch assets with per-asset sales totals from roblox_market_trades.
	hw_app_pg_result asset_res;
	memset(&asset_res, 0, sizeof(asset_res));
	if (pg_exec(
	        st->pg,
	        "SELECT a.asset_id::text, a.creator_account_id::text, a.creator_username, a.name, a.description, "
	        "       a.asset_type, a.category, a.mime_type, a.file_url, a.file_size::text, "
	        "       a.on_sale::text, a.price_units::text, COALESCE(a.listing_id, 0)::text, a.status, "
	        "       a.created_at::text, a.updated_at::text, "
	        "       COALESCE((SELECT COUNT(*) FROM roblox_market_trades t WHERE t.listing_id = a.listing_id), 0)::text, "
	        "       COALESCE((SELECT SUM(t.total_price_units) "
	        "                 FROM roblox_market_trades t WHERE t.listing_id = a.listing_id), 0)::text "
	        "FROM roblox_creator_assets a "
	        "WHERE a.creator_account_id = $1::bigint "
	        "ORDER BY a.created_at DESC, a.asset_id DESC LIMIT 100",
	        1, p1, &asset_res) != 0) {
		HW_WARN("roblox_creator", "dashboard assets query failed: %s", asset_res.err);
		pg_result_free(&exp_res);
		pg_result_free(&asset_res);
		hw_buf_free(&b);
		return resp_err(resp, 500, "failed to load dashboard assets");
	}

	// Fetch recent sales & balance.
	hw_app_pg_result sales_res;
	memset(&sales_res, 0, sizeof(sales_res));
	if (pg_exec(st->pg,
	            "SELECT t.trade_id::text, t.listing_id::text, COALESCE(l.title, t.item_key), "
	            "       t.item_type, t.quantity::text, t.total_price_units::text, "
	            "       t.buyer_account_id::text, t.created_at::text "
	            "FROM roblox_market_trades t "
	            "LEFT JOIN roblox_market_listings l ON l.listing_id = t.listing_id "
	            "WHERE t.seller_account_id = $1::bigint "
	            "ORDER BY t.created_at DESC, t.trade_id DESC LIMIT 25",
	            1, p1, &sales_res) != 0) {
		HW_WARN("roblox_creator", "dashboard sales query failed: %s", sales_res.err);
	}

	int64_t balance_units = 0;
	hw_app_pg_result bal_res;
	memset(&bal_res, 0, sizeof(bal_res));
	if (pg_exec(st->pg, "SELECT balance_units::text FROM roblox_market_balances WHERE account_id = $1::bigint", 1, p1,
	            &bal_res) != 0) {
		HW_WARN("roblox_creator", "dashboard balance query failed: %s", bal_res.err);
	} else if (bal_res.row_count > 0) {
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

static void parse_page_params(const char *query, int64_t *limit_out, int64_t *offset_out) {
	int64_t lim = 100;
	int64_t off = 0;
	char buf[32] = "";
	if (query_param(query, "limit", buf, sizeof(buf)) && buf[0]) {
		char *ep = NULL;
		errno = 0;
		long long v = strtoll(buf, &ep, 10);
		if (errno == 0 && ep && *ep == '\0') {
			if (v < 1) v = 1;
			if (v > 100) v = 100;
			lim = (int64_t)v;
		}
	}
	buf[0] = '\0';
	if ((query_param(query, "offset", buf, sizeof(buf)) && buf[0]) ||
	    (query_param(query, "cursor", buf, sizeof(buf)) && buf[0])) {
		char *ep = NULL;
		errno = 0;
		long long v = strtoll(buf, &ep, 10);
		if (errno == 0 && ep && *ep == '\0' && v >= 0 && v <= 1000000) {
			off = (int64_t)v;
		}
	}
	*limit_out = lim;
	*offset_out = off;
}

static int handle_list_assets(const creator_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	char type_q[32] = "";
	char tid_q[16] = "";
	char cat_q[16] = "";
	char status_q[16] = "";
	char search_q[128] = "";
	char sort_q[16] = "";
	char all_q[8] = "";
	(void)query_param(req->query, "type", type_q, sizeof(type_q));
	(void)query_param(req->query, "assetTypeId", tid_q, sizeof(tid_q));
	(void)query_param(req->query, "category", cat_q, sizeof(cat_q));
	(void)query_param(req->query, "status", status_q, sizeof(status_q));
	if (!query_param(req->query, "q", search_q, sizeof(search_q))) {
		(void)query_param(req->query, "keyword", search_q, sizeof(search_q));
	}
	(void)query_param(req->query, "sortOrder", sort_q, sizeof(sort_q));
	(void)query_param(req->query, "all", all_q, sizeof(all_q));
	int show_all = (all_q[0] == '1' || strcasecmp(all_q, "true") == 0);
	int sort_asc = (strcasecmp(sort_q, "asc") == 0);

	if (type_q[0] || tid_q[0]) {
		int64_t tid = 0;
		if (tid_q[0]) {
			char *ep = NULL;
			errno = 0;
			long long v = strtoll(tid_q, &ep, 10);
			if (errno != 0 || !ep || *ep != '\0' || v <= 0) {
				return resp_err(resp, 400, "invalid assetTypeId filter");
			}
			tid = (int64_t)v;
		}
		const char *nt = normalize_asset_type(type_q, tid);
		if (nt) {
			snprintf(type_q, sizeof(type_q), "%s", nt);
		} else if (!type_q[0]) {
			return resp_err(resp, 400, "unsupported assetTypeId filter");
		}
	}
	if (status_q[0] && strcmp(status_q, "published") != 0 && strcmp(status_q, "archived") != 0) {
		return resp_err(resp, 400, "invalid status filter");
	}
	int64_t limit = 100, offset = 0;
	parse_page_params(req->query, &limit, &offset);

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	char serr[256] = "";
	int s_rc = lookup_session(st, req, &sess, serr, sizeof(serr));
	if (s_rc == -2) return resp_db_unavail(resp);
	if (s_rc < 0) return resp_err(resp, 500, "session lookup failed");

	if (!show_all && s_rc == 0) return resp_unauth(resp);
	if (!pg_available(st)) return resp_db_unavail(resp);

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));

	char acc_s[32], lim_s[16], off_s[16];
	snprintf(acc_s, sizeof(acc_s), "%" PRId64, sess.account_id);
	snprintf(lim_s, sizeof(lim_s), "%" PRId64, limit);
	snprintf(off_s, sizeof(off_s), "%" PRId64, offset);
	const char *params[7] = {
	    show_all ? "0" : acc_s, type_q, cat_q, show_all ? "" : status_q, search_q, lim_s, off_s};
	const char *sql =
	    sort_asc
	        ? "SELECT a.asset_id::text, a.creator_account_id::text, a.creator_username, a.name, a.description, "
	          "       a.asset_type, a.category, a.mime_type, a.file_url, a.file_size::text, "
	          "       a.on_sale::text, a.price_units::text, COALESCE(a.listing_id, 0)::text, a.status, "
	          "       a.created_at::text, a.updated_at::text, "
	          "       COALESCE((SELECT COUNT(*) FROM roblox_market_trades t "
	          "                 WHERE t.listing_id = a.listing_id), 0)::text, "
	          "       COALESCE((SELECT SUM(t.total_price_units) FROM roblox_market_trades t "
	          "                 WHERE t.listing_id = a.listing_id), 0)::text "
	          "FROM roblox_creator_assets a "
	          "WHERE ($1::bigint = 0 AND a.status = 'published' OR a.creator_account_id = $1::bigint) "
	          "  AND ($2 = '' OR a.asset_type = $2) "
	          "  AND ($3 = '' OR lower(a.category) = lower($3)) "
	          "  AND ($4 = '' OR a.status = $4) "
	          "  AND ($5 = '' OR strpos(lower(a.name), lower($5)) > 0) "
	          "ORDER BY a.created_at ASC, a.asset_id ASC LIMIT $6::integer OFFSET $7::integer"
	        : "SELECT a.asset_id::text, a.creator_account_id::text, a.creator_username, a.name, a.description, "
	          "       a.asset_type, a.category, a.mime_type, a.file_url, a.file_size::text, "
	          "       a.on_sale::text, a.price_units::text, COALESCE(a.listing_id, 0)::text, a.status, "
	          "       a.created_at::text, a.updated_at::text, "
	          "       COALESCE((SELECT COUNT(*) FROM roblox_market_trades t "
	          "                 WHERE t.listing_id = a.listing_id), 0)::text, "
	          "       COALESCE((SELECT SUM(t.total_price_units) FROM roblox_market_trades t "
	          "                 WHERE t.listing_id = a.listing_id), 0)::text "
	          "FROM roblox_creator_assets a "
	          "WHERE ($1::bigint = 0 AND a.status = 'published' OR a.creator_account_id = $1::bigint) "
	          "  AND ($2 = '' OR a.asset_type = $2) "
	          "  AND ($3 = '' OR lower(a.category) = lower($3)) "
	          "  AND ($4 = '' OR a.status = $4) "
	          "  AND ($5 = '' OR strpos(lower(a.name), lower($5)) > 0) "
	          "ORDER BY a.created_at DESC, a.asset_id DESC LIMIT $6::integer OFFSET $7::integer";

	if (pg_exec(st->pg, sql, 7, params, &res) != 0) {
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
	char tail[192];
	char prev_s[48];
	if (offset > 0) {
		int64_t prev_off = offset > limit ? offset - limit : 0;
		snprintf(prev_s, sizeof(prev_s), "\"%" PRId64 "\"", prev_off);
	} else {
		snprintf(prev_s, sizeof(prev_s), "null");
	}
	if ((int64_t)res.row_count == limit) {
		snprintf(tail, sizeof(tail), "],\"total\":%zu,\"previousPageCursor\":%s,\"nextPageCursor\":\"%" PRId64 "\"}\n",
		         res.row_count, prev_s, offset + limit);
	} else {
		snprintf(tail, sizeof(tail), "],\"total\":%zu,\"previousPageCursor\":%s,\"nextPageCursor\":null}\n",
		         res.row_count, prev_s);
	}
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

static int body_looks_like_json(const uint8_t *body, size_t len) {
	size_t i = 0;
	while (i < len && (body[i] == ' ' || body[i] == '\t' || body[i] == '\r' || body[i] == '\n')) i++;
	return i < len && body[i] == '{';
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
	int64_t asset_type_id = 0;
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
		const mp_part *p_tid = find_mp_part(parts, nparts, "assetTypeId");
		const mp_part *p_sale = find_mp_part(parts, nparts, "onSale");
		if (!p_sale) p_sale = find_mp_part(parts, nparts, "isForSale");
		const mp_part *p_price = find_mp_part(parts, nparts, "priceUnits");
		if (!p_price) p_price = find_mp_part(parts, nparts, "priceInRobux");
		const mp_part *p_file = find_mp_part(parts, nparts, "file");
		if (!p_file) p_file = find_mp_part(parts, nparts, "fileContent");
		if (!p_file) p_file = find_mp_part(parts, nparts, "content");
		if (!p_file) p_file = find_mp_part(parts, nparts, "asset");
		if (p_name) {
			if (p_name->len >= sizeof(name) || memchr(p_name->data, '\0', p_name->len) != NULL) {
				return resp_err(resp, 400, "name must be 1..100 printable characters");
			}
			memcpy(name, p_name->data, p_name->len);
			name[p_name->len] = '\0';
		}
		if (p_desc) {
			if (p_desc->len >= sizeof(desc) || memchr(p_desc->data, '\0', p_desc->len) != NULL) {
				return resp_err(resp, 400, "description exceeds 2000 characters");
			}
			memcpy(desc, p_desc->data, p_desc->len);
			desc[p_desc->len] = '\0';
		}
		if (p_type) {
			if (p_type->len >= sizeof(asset_type) || memchr(p_type->data, '\0', p_type->len) != NULL) {
				return resp_err(resp, 400, "invalid assetType");
			}
			memcpy(asset_type, p_type->data, p_type->len);
			asset_type[p_type->len] = '\0';
		}
		if (p_tid && p_tid->len > 0) {
			if (p_tid->len >= 24 || memchr(p_tid->data, '\0', p_tid->len) != NULL) {
				return resp_err(resp, 400, "invalid assetTypeId");
			}
			char tmp[24];
			memcpy(tmp, p_tid->data, p_tid->len);
			tmp[p_tid->len] = '\0';
			char *ep = NULL;
			errno = 0;
			long long parsed = strtoll(tmp, &ep, 10);
			if (errno != 0 || !ep || *ep != '\0') return resp_err(resp, 400, "invalid assetTypeId");
			asset_type_id = (int64_t)parsed;
		}
		if (p_sale && p_sale->len > 0) {
			if (memchr(p_sale->data, '\0', p_sale->len) != NULL) {
				return resp_err(resp, 400, "invalid onSale");
			}
			if ((p_sale->len == 4 && strncasecmp((const char *)p_sale->data, "true", 4) == 0) ||
			    (p_sale->len == 1 && p_sale->data[0] == '1')) {
				on_sale = 1;
			} else if (!((p_sale->len == 5 && strncasecmp((const char *)p_sale->data, "false", 5) == 0) ||
			             (p_sale->len == 1 && p_sale->data[0] == '0'))) {
				return resp_err(resp, 400, "invalid onSale");
			}
		}
		if (p_price && p_price->len > 0) {
			if (p_price->len >= 24 || memchr(p_price->data, '\0', p_price->len) != NULL) {
				return resp_err(resp, 400, "priceUnits out of range");
			}
			char tmp[24];
			memcpy(tmp, p_price->data, p_price->len);
			tmp[p_price->len] = '\0';
			char *ep = NULL;
			errno = 0;
			long long parsed = strtoll(tmp, &ep, 10);
			if (errno != 0 || !ep || *ep != '\0') return resp_err(resp, 400, "invalid priceUnits");
			price_units = (int64_t)parsed;
		}
		if (p_file) {
			file_data = p_file->data;
			file_len = p_file->len;
		}
	} else if ((ct && strcasestr(ct, "application/json") != NULL) ||
	           body_looks_like_json(req->body, req->body_len)) {
		const char *body = (const char *)req->body;
		if (json_get_str(body, req->body_len, "name", name, sizeof(name)) < 0) {
			return resp_err(resp, 400, "invalid name");
		}
		if (json_get_str(body, req->body_len, "description", desc, sizeof(desc)) < 0) {
			return resp_err(resp, 400, "invalid description");
		}
		if (json_get_str(body, req->body_len, "assetType", asset_type, sizeof(asset_type)) < 0) {
			return resp_err(resp, 400, "invalid assetType");
		}
		if (json_get_i64(body, req->body_len, "assetTypeId", &asset_type_id) < 0) {
			return resp_err(resp, 400, "invalid assetTypeId");
		}
		int r_sale = json_get_bool(body, req->body_len, "onSale", &on_sale);
		if (r_sale == 0) r_sale = json_get_bool(body, req->body_len, "isForSale", &on_sale);
		if (r_sale < 0) return resp_err(resp, 400, "invalid onSale");
		int r_price = json_get_i64(body, req->body_len, "priceUnits", &price_units);
		if (r_price == 0) r_price = json_get_i64(body, req->body_len, "priceInRobux", &price_units);
		if (r_price < 0) return resp_err(resp, 400, "invalid priceUnits");
		char *b64 = NULL;
		size_t b64_len = 0;
		int b64_rc = json_get_str_alloc(body, req->body_len, "fileBase64", &b64, &b64_len);
		if (b64_rc == 0) b64_rc = json_get_str_alloc(body, req->body_len, "contentBase64", &b64, &b64_len);
		if (b64_rc < 0) {
			free(b64);
			return resp_err(resp, 400, "invalid fileBase64 payload");
		}
		if (b64_rc == 1 && b64_len > 0) {
			if (b64_decode_alloc(b64, b64_len, HW_ROBLOX_CREATOR_MAX_ASSET_BYTES, &decoded_file, &file_len) != 0) {
				free(b64);
				return resp_err(resp, 400, "invalid fileBase64 payload");
			}
			free(b64);
			file_data = decoded_file;
		} else {
			free(b64);
		}
	} else {
		// Raw binary asset upload with metadata in query string (Studio/Open Cloud style).
		(void)query_param(req->query, "name", name, sizeof(name));
		(void)query_param(req->query, "description", desc, sizeof(desc));
		if (!query_param(req->query, "assetType", asset_type, sizeof(asset_type))) {
			(void)query_param(req->query, "type", asset_type, sizeof(asset_type));
		}
		char tid_s[24] = "", sale_s[16] = "", price_s[24] = "";
		if (query_param(req->query, "assetTypeId", tid_s, sizeof(tid_s)) && tid_s[0]) {
			char *ep = NULL;
			errno = 0;
			long long v = strtoll(tid_s, &ep, 10);
			if (errno != 0 || !ep || *ep != '\0') return resp_err(resp, 400, "invalid assetTypeId");
			asset_type_id = (int64_t)v;
		}
		if ((query_param(req->query, "onSale", sale_s, sizeof(sale_s)) ||
		     query_param(req->query, "isForSale", sale_s, sizeof(sale_s))) &&
		    sale_s[0]) {
			if (strcasecmp(sale_s, "true") == 0 || strcmp(sale_s, "1") == 0) {
				on_sale = 1;
			} else if (strcasecmp(sale_s, "false") != 0 && strcmp(sale_s, "0") != 0) {
				return resp_err(resp, 400, "invalid onSale");
			}
		}
		if ((query_param(req->query, "priceUnits", price_s, sizeof(price_s)) ||
		     query_param(req->query, "priceInRobux", price_s, sizeof(price_s))) &&
		    price_s[0]) {
			char *ep = NULL;
			errno = 0;
			long long v = strtoll(price_s, &ep, 10);
			if (errno != 0 || !ep || *ep != '\0') return resp_err(resp, 400, "invalid priceUnits");
			price_units = (int64_t)v;
		}
		file_data = req->body;
		file_len = req->body_len;
	}

	const char *norm_type = normalize_asset_type(asset_type, asset_type_id);
	if (norm_type) snprintf(asset_type, sizeof(asset_type), "%s", norm_type);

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
		int on = snprintf(orphan, sizeof(orphan), "%s/%s", st->uploads_dir, file_name);
		if (on > 0 && (size_t)on < sizeof(orphan)) {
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
		char *dup = strdup(lid_s);
		if (dup) {
			free(res.rows[0].cols[12]);
			res.rows[0].cols[12] = dup;
		}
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

static int handle_get_asset(const creator_state *st, const hw_app_http_req *req, int64_t asset_id,
                            hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	char serr[256] = "";
	int s_rc = lookup_session(st, req, &sess, serr, sizeof(serr));
	if (s_rc == -2) return resp_db_unavail(resp);
	if (s_rc < 0) return resp_err(resp, 500, "session lookup failed");
	if (!pg_available(st)) return resp_db_unavail(resp);

	char id_s[32];
	snprintf(id_s, sizeof(id_s), "%" PRId64, asset_id);
	const char *p1[1] = {id_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(
	        st->pg,
	        "SELECT a.asset_id::text, a.creator_account_id::text, a.creator_username, a.name, a.description, "
	        "       a.asset_type, a.category, a.mime_type, a.file_url, a.file_size::text, "
	        "       a.on_sale::text, a.price_units::text, COALESCE(a.listing_id, 0)::text, a.status, "
	        "       a.created_at::text, a.updated_at::text, "
	        "       COALESCE((SELECT COUNT(*) FROM roblox_market_trades t "
	        "                 WHERE t.listing_id = a.listing_id), 0)::text, "
	        "       COALESCE((SELECT SUM(t.total_price_units) FROM roblox_market_trades t "
	        "                 WHERE t.listing_id = a.listing_id), 0)::text "
	        "FROM roblox_creator_assets a WHERE a.asset_id = $1::bigint",
	        1, p1, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "database error");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "asset not found");
	}
	int64_t owner_id = row_i64(&res.rows[0], 1);
	const char *status = row_str(&res.rows[0], 13);
	if (strcmp(status, "published") != 0 && (s_rc == 0 || (owner_id != sess.account_id && !sess.is_admin))) {
		pg_result_free(&res);
		return resp_err(resp, 404, "asset not found");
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

static int handle_delete_asset(const creator_state *st, const hw_app_http_req *req, int64_t asset_id,
                               hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char id_s[32];
	snprintf(id_s, sizeof(id_s), "%" PRId64, asset_id);
	const char *p1[1] = {id_s};
	hw_app_pg_result cur;
	memset(&cur, 0, sizeof(cur));
	if (pg_exec(st->pg,
	            "SELECT creator_account_id::text, asset_type, name, description, file_url, "
	            "       COALESCE(listing_id, 0)::text "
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
	char asset_type[32], name[128], desc[2048], file_url[160];
	snprintf(asset_type, sizeof(asset_type), "%s", row_str(&cur.rows[0], 1));
	snprintf(name, sizeof(name), "%s", row_str(&cur.rows[0], 2));
	snprintf(desc, sizeof(desc), "%s", row_str(&cur.rows[0], 3));
	snprintf(file_url, sizeof(file_url), "%s", row_str(&cur.rows[0], 4));
	int64_t listing_id = row_i64(&cur.rows[0], 5);
	pg_result_free(&cur);

	hw_app_pg_result up;
	memset(&up, 0, sizeof(up));
	if (pg_exec(st->pg,
	            "UPDATE roblox_creator_assets "
	            "SET status = 'archived', on_sale = FALSE, updated_at = NOW() "
	            "WHERE asset_id = $1::bigint RETURNING asset_id::text",
	            1, p1, &up) != 0 ||
	    up.row_count == 0) {
		pg_result_free(&up);
		return resp_err(resp, 500, "failed to archive asset");
	}
	pg_result_free(&up);

	int64_t new_lid = listing_id;
	(void)sync_asset_market_listing(st, asset_id, owner_id, asset_type, name, desc, file_url, 0, 0, "archived",
	                                listing_id, &new_lid);

	char out[160];
	snprintf(out, sizeof(out),
	         "{\"deleted\":true,\"id\":%" PRId64 ",\"assetId\":%" PRId64
	         ",\"status\":\"archived\",\"onSale\":false,\"isForSale\":false}\n",
	         asset_id, asset_id);
	hw_app_http_resp_set_json(resp, 200, out);
	resp_add_header(resp, "Cache-Control: no-store");
	resp_add_header(resp, "X-Content-Type-Options: nosniff");
	return 1;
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
	int r_sale = json_get_bool(body, req->body_len, "onSale", &on_sale);
	if (r_sale == 0) r_sale = json_get_bool(body, req->body_len, "isForSale", &on_sale);
	if (r_sale < 0) return resp_err(resp, 400, "invalid onSale");
	int r_price = json_get_i64(body, req->body_len, "priceUnits", &price_units);
	if (r_price == 0) r_price = json_get_i64(body, req->body_len, "priceInRobux", &price_units);
	if (r_price < 0 || price_units < 0 || price_units > 1000000000LL) {
		return resp_err(resp, 400, "invalid priceUnits");
	}
	int r_st = json_get_str(body, req->body_len, "status", status, sizeof(status));
	if (r_st == 0) {
		int is_arch = 0;
		int r_arch = json_get_bool(body, req->body_len, "isArchived", &is_arch);
		if (r_arch < 0) return resp_err(resp, 400, "invalid isArchived");
		if (r_arch == 1) snprintf(status, sizeof(status), "%s", is_arch ? "archived" : "published");
	}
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
		char *dup = strdup(lid_s);
		if (dup) {
			free(res.rows[0].cols[12]);
			res.rows[0].cols[12] = dup;
		}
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

static int handle_list_experiences_kind(const creator_state *st, const hw_app_http_req *req, const char *list_key,
                                        int include_data_alias, hw_app_http_resp *resp) {
	char all_q[8] = "";
	char search_q[128] = "";
	char genre_q[40] = "";
	char sort_q[16] = "";
	(void)query_param(req->query, "all", all_q, sizeof(all_q));
	if (!query_param(req->query, "q", search_q, sizeof(search_q))) {
		(void)query_param(req->query, "keyword", search_q, sizeof(search_q));
	}
	(void)query_param(req->query, "genre", genre_q, sizeof(genre_q));
	(void)query_param(req->query, "sortOrder", sort_q, sizeof(sort_q));
	int show_all = (all_q[0] == '1' || strcasecmp(all_q, "true") == 0);
	int sort_asc = (strcasecmp(sort_q, "asc") == 0);

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	char serr[256] = "";
	int s_rc = lookup_session(st, req, &sess, serr, sizeof(serr));
	if (s_rc == -2) return resp_db_unavail(resp);
	if (s_rc < 0) return resp_err(resp, 500, "session lookup failed");
	if (!show_all && s_rc == 0) return resp_unauth(resp);
	if (!pg_available(st)) return resp_db_unavail(resp);

	int64_t limit = 100, offset = 0;
	parse_page_params(req->query, &limit, &offset);
	char acc_s[32], lim_s[16], off_s[16];
	snprintf(acc_s, sizeof(acc_s), "%" PRId64, show_all ? (int64_t)0 : sess.account_id);
	snprintf(lim_s, sizeof(lim_s), "%" PRId64, limit);
	snprintf(off_s, sizeof(off_s), "%" PRId64, offset);
	const char *p5[5] = {acc_s, search_q, genre_q, lim_s, off_s};
	const char *sql =
	    sort_asc
	        ? "SELECT place_id::text, slug, place_file, title, description, thumbnail_url, genre, "
	          "       max_players::text, is_published::text, COALESCE(private_server_price, 0)::text, "
	          "       visits::text, upvotes::text, downvotes::text, favorites_count::text, "
	          "       active_players::text, created_at::text, updated_at::text, author_username "
	          "FROM roblox_catalog_entries "
	          "WHERE ($1::bigint = 0 AND is_published = TRUE OR author_account_id = $1::bigint) "
	          "  AND ($2 = '' OR strpos(lower(title), lower($2)) > 0) "
	          "  AND ($3 = '' OR lower(genre) = lower($3)) "
	          "ORDER BY updated_at ASC, place_id ASC LIMIT $4::integer OFFSET $5::integer"
	        : "SELECT place_id::text, slug, place_file, title, description, thumbnail_url, genre, "
	          "       max_players::text, is_published::text, COALESCE(private_server_price, 0)::text, "
	          "       visits::text, upvotes::text, downvotes::text, favorites_count::text, "
	          "       active_players::text, created_at::text, updated_at::text, author_username "
	          "FROM roblox_catalog_entries "
	          "WHERE ($1::bigint = 0 AND is_published = TRUE OR author_account_id = $1::bigint) "
	          "  AND ($2 = '' OR strpos(lower(title), lower($2)) > 0) "
	          "  AND ($3 = '' OR lower(genre) = lower($3)) "
	          "ORDER BY updated_at DESC, place_id DESC LIMIT $4::integer OFFSET $5::integer";
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, sql, 5, p5, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to load experiences");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_putc(&b, '{') != 0 || buf_json_str(&b, list_key) != 0 || buf_puts(&b, ":[") != 0) goto fail;
	for (size_t i = 0; i < res.row_count; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (serialize_experience_row(&b, &res.rows[i]) != 0) goto fail;
	}
	if (buf_putc(&b, ']') != 0) goto fail;
	if (include_data_alias) {
		if (buf_puts(&b, ",\"data\":[") != 0) goto fail;
		for (size_t i = 0; i < res.row_count; i++) {
			if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
			if (serialize_experience_row(&b, &res.rows[i]) != 0) goto fail;
		}
		if (buf_putc(&b, ']') != 0) goto fail;
	}
	char curs[128];
	if (offset > 0) {
		int64_t prev_off = offset > limit ? offset - limit : 0;
		snprintf(curs, sizeof(curs), ",\"previousPageCursor\":\"%" PRId64 "\"", prev_off);
	} else {
		snprintf(curs, sizeof(curs), ",\"previousPageCursor\":null");
	}
	if (buf_puts(&b, curs) != 0) goto fail;
	if ((int64_t)res.row_count == limit) {
		snprintf(curs, sizeof(curs), ",\"nextPageCursor\":\"%" PRId64 "\"", offset + limit);
	} else {
		snprintf(curs, sizeof(curs), ",\"nextPageCursor\":null");
	}
	if (buf_puts(&b, curs) != 0) goto fail;
	char tail[48];
	snprintf(tail, sizeof(tail), ",\"total\":%zu}\n", res.row_count);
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

static int handle_list_experiences(const creator_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	return handle_list_experiences_kind(st, req, "experiences", 0, resp);
}

static int handle_universe_places(const creator_state *st, const hw_app_http_req *req, int64_t universe_id,
                                  hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	char serr[256] = "";
	int s_rc = lookup_session(st, req, &sess, serr, sizeof(serr));
	if (s_rc == -2) return resp_db_unavail(resp);
	if (s_rc < 0) return resp_err(resp, 500, "session lookup failed");
	if (!pg_available(st)) return resp_db_unavail(resp);

	char pid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, universe_id);
	const char *p1[1] = {pid_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg,
	            "SELECT place_id::text, slug, place_file, title, description, thumbnail_url, genre, "
	            "       max_players::text, is_published::text, COALESCE(private_server_price, 0)::text, "
	            "       visits::text, upvotes::text, downvotes::text, favorites_count::text, "
	            "       active_players::text, created_at::text, updated_at::text, author_username, "
	            "       author_account_id::text "
	            "FROM roblox_catalog_entries WHERE place_id = $1::bigint",
	            1, p1, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "database error");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "universe not found");
	}
	int is_pub = row_bool(&res.rows[0], 8);
	int64_t author_id = row_i64(&res.rows[0], 18);
	if (!is_pub && (s_rc == 0 || (author_id != sess.account_id && !sess.is_admin))) {
		pg_result_free(&res);
		return resp_err(resp, 404, "universe not found");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"places\":[") != 0 || serialize_experience_row(&b, &res.rows[0]) != 0 ||
	    buf_puts(&b, "],\"data\":[") != 0 || serialize_experience_row(&b, &res.rows[0]) != 0 ||
	    buf_puts(&b, "],\"previousPageCursor\":null,\"nextPageCursor\":null,\"total\":1}\n") != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_get_experience(const creator_state *st, const hw_app_http_req *req, int64_t place_id,
                                 hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	char serr[256] = "";
	int s_rc = lookup_session(st, req, &sess, serr, sizeof(serr));
	if (s_rc == -2) return resp_db_unavail(resp);
	if (s_rc < 0) return resp_err(resp, 500, "session lookup failed");
	if (!pg_available(st)) return resp_db_unavail(resp);

	char pid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	const char *p1[1] = {pid_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg,
	            "SELECT place_id::text, slug, place_file, title, description, thumbnail_url, genre, "
	            "       max_players::text, is_published::text, COALESCE(private_server_price, 0)::text, "
	            "       visits::text, upvotes::text, downvotes::text, favorites_count::text, "
	            "       active_players::text, created_at::text, updated_at::text, author_username, "
	            "       author_account_id::text "
	            "FROM roblox_catalog_entries WHERE place_id = $1::bigint",
	            1, p1, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "database error");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "experience not found");
	}
	int is_pub = row_bool(&res.rows[0], 8);
	int64_t author_id = row_i64(&res.rows[0], 18);
	if (!is_pub && (s_rc == 0 || (author_id != sess.account_id && !sess.is_admin))) {
		pg_result_free(&res);
		return resp_err(resp, 404, "experience not found");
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

	int r_title = json_get_str(body, req->body_len, "title", title, sizeof(title));
	if (r_title == 0) r_title = json_get_str(body, req->body_len, "name", title, sizeof(title));
	if (r_title != 1 || !valid_text_field(title, 1, 100)) {
		return resp_err(resp, 400, "title must be 1..100 characters");
	}
	if (json_get_str(body, req->body_len, "description", desc, sizeof(desc)) < 0 || !valid_text_field(desc, 0, 2000)) {
		return resp_err(resp, 400, "invalid description");
	}
	if (json_get_str(body, req->body_len, "genre", genre, sizeof(genre)) < 0 || !valid_genre(genre)) {
		return resp_err(resp, 400, "invalid genre");
	}
	if (json_get_str(body, req->body_len, "placeFile", place_file, sizeof(place_file)) < 0 ||
	    !valid_place_file(place_file)) {
		return resp_err(resp, 400, "invalid placeFile");
	}
	int r_thumb = json_get_str(body, req->body_len, "thumbnailUrl", thumb, sizeof(thumb));
	if (r_thumb == 0) r_thumb = json_get_str(body, req->body_len, "iconUrl", thumb, sizeof(thumb));
	if (r_thumb < 0 || !valid_icon_or_thumb_url(thumb)) {
		return resp_err(resp, 400, "invalid thumbnailUrl");
	}
	int r_pid = json_get_i64(body, req->body_len, "placeId", &place_id);
	if (r_pid == 0) r_pid = json_get_i64(body, req->body_len, "universeId", &place_id);
	if (r_pid < 0 || (r_pid == 1 && place_id < 0)) {
		return resp_err(resp, 400, "invalid placeId");
	}
	int r_mp = json_get_i64(body, req->body_len, "maxPlayers", &max_players);
	if (r_mp == 0) r_mp = json_get_i64(body, req->body_len, "maxPlayerCount", &max_players);
	if (r_mp < 0 || max_players < 1 || max_players > 100) {
		return resp_err(resp, 400, "maxPlayers must be 1..100");
	}
	if (json_get_i64(body, req->body_len, "privateServerPrice", &priv_price) < 0 || priv_price < 0 ||
	    priv_price > 1000000000LL) {
		return resp_err(resp, 400, "privateServerPrice out of range");
	}
	int r_pub = json_get_bool(body, req->body_len, "isPublished", &is_pub);
	if (r_pub < 0) return resp_err(resp, 400, "invalid isPublished");
	if (r_pub == 0) {
		r_pub = json_get_bool(body, req->body_len, "public", &is_pub);
		if (r_pub < 0) return resp_err(resp, 400, "invalid public");
	}
	if (r_pub == 0) {
		r_pub = json_get_bool(body, req->body_len, "isActive", &is_pub);
		if (r_pub < 0) return resp_err(resp, 400, "invalid isActive");
	}
	if (r_pub == 0) {
		char ptype[24] = "";
		int r_pt = json_get_str(body, req->body_len, "privacyType", ptype, sizeof(ptype));
		if (r_pt < 0) return resp_err(resp, 400, "invalid privacyType");
		if (r_pt == 1) {
			if (strcasecmp(ptype, "Public") == 0) {
				is_pub = 1;
			} else if (strcasecmp(ptype, "Private") == 0) {
				is_pub = 0;
			} else {
				return resp_err(resp, 400, "privacyType must be 'Public' or 'Private'");
			}
		} else {
			int is_arch = 0;
			int r_arch = json_get_bool(body, req->body_len, "isArchived", &is_arch);
			if (r_arch < 0) return resp_err(resp, 400, "invalid isArchived");
			if (r_arch == 1) is_pub = !is_arch;
		}
	}

	if (place_id <= 0) {
		uint32_t rnd = 0;
		if (hw_sys_random(&rnd, sizeof(rnd)) != 0) {
			return resp_err(resp, 500, "random id generation failed");
		}
		place_id = 100000000LL + (int64_t)(rnd % 899999999u);
	}
	int r_slug = json_get_str(body, req->body_len, "slug", slug, sizeof(slug));
	if (r_slug < 0) return resp_err(resp, 400, "invalid slug");
	if (r_slug == 1 && slug[0]) {
		if (!valid_slug(slug)) return resp_err(resp, 400, "invalid slug");
	} else {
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

static int handle_experience_set_active(const creator_state *st, const hw_app_http_req *req, int64_t place_id,
                                        int active, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	int own_rc = check_experience_owner(st, place_id, &sess, resp);
	if (own_rc != 0) return own_rc;

	char pid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	const char *p2[2] = {pid_s, active ? "true" : "false"};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg,
	            "UPDATE roblox_catalog_entries SET is_published = $2::boolean, updated_at = NOW() "
	            "WHERE place_id = $1::bigint RETURNING place_id::text",
	            2, p2, &res) != 0 ||
	    res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, active ? "failed to activate experience" : "failed to deactivate experience");
	}
	pg_result_free(&res);

	char out[224];
	snprintf(out, sizeof(out),
	         "{\"id\":%" PRId64 ",\"universeId\":%" PRId64 ",\"placeId\":%" PRId64 ",\"isPublished\":%s,"
	         "\"public\":%s,\"isActive\":%s,\"privacyType\":\"%s\"}\n",
	         place_id, place_id, place_id, active ? "true" : "false", active ? "true" : "false",
	         active ? "true" : "false", active ? "Public" : "Private");
	hw_app_http_resp_set_json(resp, 200, out);
	resp_add_header(resp, "Cache-Control: no-store");
	resp_add_header(resp, "X-Content-Type-Options: nosniff");
	return 1;
}

static int handle_get_experience_config(const creator_state *st, const hw_app_http_req *req, int64_t place_id,
                                        hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	char serr[256] = "";
	int s_rc = lookup_session(st, req, &sess, serr, sizeof(serr));
	if (s_rc == -2) return resp_db_unavail(resp);
	if (s_rc < 0) return resp_err(resp, 500, "session lookup failed");
	if (!pg_available(st)) return resp_db_unavail(resp);

	char pid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	const char *p1[1] = {pid_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg,
	            "SELECT place_id::text, title, description, genre, max_players::text, is_published::text, "
	            "       COALESCE(private_server_price, 0)::text, author_account_id::text "
	            "FROM roblox_catalog_entries WHERE place_id = $1::bigint",
	            1, p1, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "database error");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "experience not found");
	}
	int is_pub = row_bool(&res.rows[0], 5);
	int64_t author_id = row_i64(&res.rows[0], 7);
	if (!is_pub && (s_rc == 0 || (author_id != sess.account_id && !sess.is_admin))) {
		pg_result_free(&res);
		return resp_err(resp, 404, "experience not found");
	}

	int64_t pid = row_i64(&res.rows[0], 0);
	int64_t max_p = row_i64(&res.rows[0], 4);
	int64_t priv_price = row_i64(&res.rows[0], 6);

	hw_buf b;
	hw_buf_init(&b);
	if (buf_putc(&b, '{') != 0 || buf_kv_i64(&b, 1, "id", pid) != 0 || buf_kv_i64(&b, 0, "universeId", pid) != 0 ||
	    buf_kv_i64(&b, 0, "placeId", pid) != 0 || buf_kv_str(&b, 0, "name", row_str(&res.rows[0], 1)) != 0 ||
	    buf_kv_str(&b, 0, "description", row_str(&res.rows[0], 2)) != 0 ||
	    buf_kv_str(&b, 0, "genre", row_str(&res.rows[0], 3)) != 0 || buf_kv_i64(&b, 0, "maxPlayerCount", max_p) != 0 ||
	    buf_kv_i64(&b, 0, "maxPlayers", max_p) != 0 ||
	    buf_kv_str(&b, 0, "privacyType", is_pub ? "Public" : "Private") != 0 ||
	    buf_kv_bool(&b, 0, "isActive", is_pub) != 0 || buf_kv_bool(&b, 0, "isPublished", is_pub) != 0 ||
	    buf_kv_bool(&b, 0, "isArchived", !is_pub) != 0 || buf_kv_bool(&b, 0, "isFriendsOnly", 0) != 0 ||
	    buf_kv_bool(&b, 0, "allowPrivateServers", 1) != 0 ||
	    buf_kv_i64(&b, 0, "privateServerPrice", priv_price) != 0 ||
	    buf_kv_bool(&b, 0, "isStudioAccessToApisAllowed", 1) != 0 ||
	    buf_kv_str(&b, 0, "universeAvatarType", "MorphToR6") != 0 ||
	    buf_kv_str(&b, 0, "universeScaleType", "AllScales") != 0 ||
	    buf_kv_str(&b, 0, "universeAnimationType", "PlayerChoice") != 0 ||
	    buf_kv_str(&b, 0, "universeCollisionType", "OuterBox") != 0 ||
	    buf_kv_str(&b, 0, "universeBodyType", "Standard") != 0 ||
	    buf_kv_str(&b, 0, "universeJointPositioningType", "ArtistIntent") != 0 ||
	    buf_puts(&b, ",\"playableDevices\":[\"Computer\",\"Phone\",\"Tablet\",\"Console\"]}\n") != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int handle_delete_experience(const creator_state *st, const hw_app_http_req *req, int64_t place_id,
                                    hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	int own_rc = check_experience_owner(st, place_id, &sess, resp);
	if (own_rc != 0) return own_rc;

	char pid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	const char *p1[1] = {pid_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg,
	            "UPDATE roblox_catalog_entries SET is_published = FALSE, updated_at = NOW() "
	            "WHERE place_id = $1::bigint RETURNING place_id::text",
	            1, p1, &res) != 0 ||
	    res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to archive experience");
	}
	pg_result_free(&res);

	char out[224];
	snprintf(out, sizeof(out),
	         "{\"deleted\":true,\"id\":%" PRId64 ",\"placeId\":%" PRId64 ",\"universeId\":%" PRId64 ","
	         "\"isPublished\":false,\"isActive\":false,\"privacyType\":\"Private\"}\n",
	         place_id, place_id, place_id);
	hw_app_http_resp_set_json(resp, 200, out);
	resp_add_header(resp, "Cache-Control: no-store");
	resp_add_header(resp, "X-Content-Type-Options: nosniff");
	return 1;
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
	int r_title = json_get_str(body, req->body_len, "title", title, sizeof(title));
	if (r_title == 0) r_title = json_get_str(body, req->body_len, "name", title, sizeof(title));
	if (r_title < 0 || !valid_text_field(title, 1, 100)) {
		return resp_err(resp, 400, "invalid title");
	}
	if (json_get_str(body, req->body_len, "description", desc, sizeof(desc)) < 0 || !valid_text_field(desc, 0, 2000)) {
		return resp_err(resp, 400, "invalid description");
	}
	if (json_get_str(body, req->body_len, "genre", genre, sizeof(genre)) < 0 || !valid_genre(genre)) {
		return resp_err(resp, 400, "invalid genre");
	}
	int r_mp = json_get_i64(body, req->body_len, "maxPlayers", &max_players);
	if (r_mp == 0) r_mp = json_get_i64(body, req->body_len, "maxPlayerCount", &max_players);
	if (r_mp < 0 || max_players < 1 || max_players > 100) {
		return resp_err(resp, 400, "maxPlayers must be 1..100");
	}
	int r_pub = json_get_bool(body, req->body_len, "isPublished", &is_pub);
	if (r_pub < 0) return resp_err(resp, 400, "invalid isPublished");
	if (r_pub == 0) {
		r_pub = json_get_bool(body, req->body_len, "public", &is_pub);
		if (r_pub < 0) return resp_err(resp, 400, "invalid public");
	}
	if (r_pub == 0) {
		r_pub = json_get_bool(body, req->body_len, "isActive", &is_pub);
		if (r_pub < 0) return resp_err(resp, 400, "invalid isActive");
	}
	if (r_pub == 0) {
		char ptype[24] = "";
		int r_pt = json_get_str(body, req->body_len, "privacyType", ptype, sizeof(ptype));
		if (r_pt < 0) return resp_err(resp, 400, "invalid privacyType");
		if (r_pt == 1) {
			if (strcasecmp(ptype, "Public") == 0) {
				is_pub = 1;
			} else if (strcasecmp(ptype, "Private") == 0) {
				is_pub = 0;
			} else {
				return resp_err(resp, 400, "privacyType must be 'Public' or 'Private'");
			}
		} else {
			int is_arch = 0;
			int r_arch = json_get_bool(body, req->body_len, "isArchived", &is_arch);
			if (r_arch < 0) return resp_err(resp, 400, "invalid isArchived");
			if (r_arch == 1) is_pub = !is_arch;
		}
	}
	if (json_get_i64(body, req->body_len, "privateServerPrice", &priv_price) < 0 || priv_price < 0 ||
	    priv_price > 1000000000LL) {
		return resp_err(resp, 400, "invalid privateServerPrice");
	}
	if (json_get_str(body, req->body_len, "placeFile", place_file, sizeof(place_file)) < 0 ||
	    !valid_place_file(place_file)) {
		return resp_err(resp, 400, "invalid placeFile");
	}
	int r_thumb = json_get_str(body, req->body_len, "thumbnailUrl", thumb, sizeof(thumb));
	if (r_thumb == 0) r_thumb = json_get_str(body, req->body_len, "iconUrl", thumb, sizeof(thumb));
	if (r_thumb < 0 || !valid_icon_or_thumb_url(thumb)) {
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

static void oc_record_place_ver(creator_state *st, int64_t place_id, const char *file_name, size_t file_size,
                                int is_published);

static int handle_upload_experience(creator_state *st, const hw_app_http_req *req, int64_t place_id,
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
		if (!pp) pp = find_mp_part(parts, nparts, "placeFile");
		if (!pp) pp = find_mp_part(parts, nparts, "content");
		const mp_part *pt = find_mp_part(parts, nparts, "thumbnail");
		if (!pt) pt = find_mp_part(parts, nparts, "icon");
		if (pp && pp->len > 0) {
			place_data = pp->data;
			place_len = pp->len;
		}
		if (pt && pt->len > 0) {
			thumb_data = pt->data;
			thumb_len = pt->len;
		}
	} else if ((ct && strcasestr(ct, "application/json") != NULL) ||
	           body_looks_like_json(req->body, req->body_len)) {
		const char *body = (const char *)req->body;
		char *pb64 = NULL;
		size_t pb64_len = 0;
		int prc = json_get_str_alloc(body, req->body_len, "placeBase64", &pb64, &pb64_len);
		if (prc < 0) {
			free(pb64);
			return resp_err(resp, 400, "invalid placeBase64");
		}
		if (prc == 1 && pb64_len > 0) {
			if (b64_decode_alloc(pb64, pb64_len, HW_ROBLOX_CREATOR_MAX_PLACE_BYTES, &dec_place, &place_len) != 0) {
				free(pb64);
				return resp_err(resp, 400, "invalid placeBase64");
			}
			place_data = dec_place;
		}
		free(pb64);
		char *tb64 = NULL;
		size_t tb64_len = 0;
		int trc = json_get_str_alloc(body, req->body_len, "thumbnailBase64", &tb64, &tb64_len);
		if (trc < 0) {
			free(tb64);
			free(dec_place);
			return resp_err(resp, 400, "invalid thumbnailBase64");
		}
		if (trc == 1 && tb64_len > 0) {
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
		int has_kind = query_param(req->query, "kind", kind, sizeof(kind));
		if (strcmp(kind, "thumbnail") == 0 ||
		    (!has_kind && ct && (strncasecmp(ct, "image/png", 9) == 0 || strncasecmp(ct, "image/jpeg", 10) == 0))) {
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
	char saved_thumb_file[96] = "";
	char pext[16] = "";
	char text[16] = "";

	// Validate both payloads before writing either file to disk.
	if (place_data) {
		char perr[160] = "";
		if (hw_roblox_creator_validate_place(place_data, place_len, pext, sizeof(pext), perr, sizeof(perr)) != 0) {
			free(dec_place);
			free(dec_thumb);
			return resp_err(resp, 400, perr[0] ? perr : "invalid place file");
		}
	}
	if (thumb_data) {
		char tmime[64] = "";
		char terr[160] = "";
		if (hw_roblox_creator_validate_asset("decal", thumb_data, thumb_len, text, sizeof(text), tmime, sizeof(tmime),
		                                     terr, sizeof(terr)) != 0) {
			free(dec_place);
			free(dec_thumb);
			return resp_err(resp, 400, terr[0] ? terr : "thumbnail must be PNG or JPEG");
		}
	}

	if (place_data) {
		snprintf(new_place_file, sizeof(new_place_file), "place-%" PRId64 ".%s", place_id, pext);
		char werr[160] = "";
		if (write_file_atomic(st->places_dir, new_place_file, place_data, place_len, werr, sizeof(werr)) != 0) {
			free(dec_place);
			free(dec_thumb);
			return resp_err(resp, 500, werr[0] ? werr : "failed to save place file");
		}
		oc_record_place_ver(st, place_id, new_place_file, place_len, 1);
	}

	if (thumb_data) {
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
		snprintf(saved_thumb_file, sizeof(saved_thumb_file), "%s", tfile);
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
		if (saved_thumb_file[0]) {
			char orphan[PATH_MAX];
			int on = snprintf(orphan, sizeof(orphan), "%s/%s", st->uploads_dir, saved_thumb_file);
			if (on > 0 && (size_t)on < sizeof(orphan)) {
				(void)unlink(orphan);
			}
		}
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
	int is_pass = (strcmp(kind, "passes") == 0 || strcmp(kind, "game-passes") == 0);
	int is_prod = (strcmp(kind, "dev-products") == 0 || strcmp(kind, "developer-products") == 0);
	int is_badge = (strcmp(kind, "badges") == 0);
	if (!is_pass && !is_prod && !is_badge) return 0;

	// Gate unsupported HTTP methods before auth/DB checks (RFC 9110 405).
	if (item_id == 0) {
		if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "POST") != 0) {
			return resp_405(resp, "GET, POST");
		}
	} else {
		if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "PATCH") != 0 &&
		    strcmp(req->method, "PUT") != 0 && strcmp(req->method, "DELETE") != 0) {
			return resp_405(resp, "GET, PATCH, PUT, DELETE");
		}
	}

	char pid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);

	if (strcmp(req->method, "GET") == 0 && item_id == 0) {
		if (!pg_available(st)) return resp_db_unavail(resp);
		int64_t limit = 100, offset = 0;
		parse_page_params(req->query, &limit, &offset);
		char lim_s[16], off_s[16];
		snprintf(lim_s, sizeof(lim_s), "%" PRId64, limit);
		snprintf(off_s, sizeof(off_s), "%" PRId64, offset);
		const char *p3[3] = {pid_s, lim_s, off_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		const char *sql =
		    is_pass   ? "SELECT pass_id::text, place_id::text, name, description, icon_url, price_units::text, "
		                "       is_for_sale::text, created_at::text, updated_at::text "
		                "FROM roblox_catalog_passes WHERE place_id = $1::bigint "
		                "ORDER BY pass_id ASC LIMIT $2::integer OFFSET $3::integer"
		    : is_prod ? "SELECT product_id::text, place_id::text, name, description, icon_url, price_units::text, "
		                "       is_for_sale::text, created_at::text, updated_at::text "
		                "FROM roblox_catalog_dev_products WHERE place_id = $1::bigint "
		                "ORDER BY product_id ASC LIMIT $2::integer OFFSET $3::integer"
		              : "SELECT badge_id::text, place_id::text, name, description, icon_url, awarded_count::text, "
		                "       enabled::text, created_at::text, updated_at::text "
		                "FROM roblox_catalog_badges WHERE place_id = $1::bigint "
		                "ORDER BY badge_id ASC LIMIT $2::integer OFFSET $3::integer";
		if (pg_exec(st->pg, sql, 3, p3, &res) != 0) {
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
			    buf_kv_i64(&b, 0, "id", row_i64(r, 0)) != 0 ||
			    buf_kv_i64(&b, 0, "placeId", row_i64(r, 1)) != 0 || buf_kv_str(&b, 0, "name", row_str(r, 2)) != 0 ||
			    buf_kv_str(&b, 0, "displayName", row_str(r, 2)) != 0 ||
			    buf_kv_str(&b, 0, "description", row_str(r, 3)) != 0 ||
			    buf_kv_str(&b, 0, "iconUrl", row_str(r, 4)) != 0) {
				goto list_fail;
			}
			if (is_badge) {
				if (buf_kv_i64(&b, 0, "awardedCount", row_i64(r, 5)) != 0 ||
				    buf_kv_bool(&b, 0, "enabled", row_bool(r, 6)) != 0 ||
				    buf_kv_bool(&b, 0, "isActive", row_bool(r, 6)) != 0) {
					goto list_fail;
				}
			} else {
				if (buf_kv_i64(&b, 0, "priceUnits", row_i64(r, 5)) != 0 ||
				    buf_kv_i64(&b, 0, "priceInRobux", row_i64(r, 5)) != 0 ||
				    buf_kv_bool(&b, 0, "isForSale", row_bool(r, 6)) != 0 ||
				    buf_kv_bool(&b, 0, "onSale", row_bool(r, 6)) != 0) {
					goto list_fail;
				}
			}
			if (buf_kv_str(&b, 0, "createdAt", row_str(r, 7)) != 0 ||
			    buf_kv_str(&b, 0, "updatedAt", row_str(r, 8)) != 0 || buf_putc(&b, '}') != 0) {
				goto list_fail;
			}
		}
		char tail[192];
		char prev_s[48];
		if (offset > 0) {
			int64_t prev_off = offset > limit ? offset - limit : 0;
			snprintf(prev_s, sizeof(prev_s), "\"%" PRId64 "\"", prev_off);
		} else {
			snprintf(prev_s, sizeof(prev_s), "null");
		}
		if ((int64_t)res.row_count == limit) {
			snprintf(tail, sizeof(tail),
			         "],\"total\":%zu,\"previousPageCursor\":%s,\"nextPageCursor\":\"%" PRId64 "\"}\n",
			         res.row_count, prev_s, offset + limit);
		} else {
			snprintf(tail, sizeof(tail), "],\"total\":%zu,\"previousPageCursor\":%s,\"nextPageCursor\":null}\n",
			         res.row_count, prev_s);
		}
		if (buf_puts(&b, tail) != 0) goto list_fail;
		pg_result_free(&res);
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	list_fail:
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}

	if (strcmp(req->method, "GET") == 0 && item_id > 0) {
		if (!pg_available(st)) return resp_db_unavail(resp);
		char iid_s[32];
		snprintf(iid_s, sizeof(iid_s), "%" PRId64, item_id);
		const char *p2[2] = {iid_s, pid_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		const char *sql =
		    is_pass   ? "SELECT pass_id::text, place_id::text, name, description, icon_url, price_units::text, "
		                "       is_for_sale::text, created_at::text, updated_at::text "
		                "FROM roblox_catalog_passes WHERE pass_id = $1::bigint AND place_id = $2::bigint"
		    : is_prod ? "SELECT product_id::text, place_id::text, name, description, icon_url, price_units::text, "
		                "       is_for_sale::text, created_at::text, updated_at::text "
		                "FROM roblox_catalog_dev_products WHERE product_id = $1::bigint AND place_id = $2::bigint"
		              : "SELECT badge_id::text, place_id::text, name, description, icon_url, awarded_count::text, "
		                "       enabled::text, created_at::text, updated_at::text "
		                "FROM roblox_catalog_badges WHERE badge_id = $1::bigint AND place_id = $2::bigint";
		if (pg_exec(st->pg, sql, 2, p2, &res) != 0) {
			pg_result_free(&res);
			return resp_err(resp, 500, "database error");
		}
		if (res.row_count == 0) {
			pg_result_free(&res);
			return resp_err(resp, 404, "item not found");
		}
		hw_buf b;
		hw_buf_init(&b);
		const char *obj_key = is_pass ? "pass" : (is_prod ? "devProduct" : "badge");
		const hw_app_pg_row *row = &res.rows[0];
		if (buf_putc(&b, '{') != 0 || buf_json_str(&b, obj_key) != 0 || buf_puts(&b, ":{") != 0 ||
		    buf_kv_i64(&b, 1, is_pass ? "passId" : (is_prod ? "productId" : "badgeId"), row_i64(row, 0)) != 0 ||
		    buf_kv_i64(&b, 0, "id", row_i64(row, 0)) != 0 ||
		    buf_kv_i64(&b, 0, "placeId", row_i64(row, 1)) != 0 || buf_kv_str(&b, 0, "name", row_str(row, 2)) != 0 ||
		    buf_kv_str(&b, 0, "displayName", row_str(row, 2)) != 0 ||
		    buf_kv_str(&b, 0, "description", row_str(row, 3)) != 0 ||
		    buf_kv_str(&b, 0, "iconUrl", row_str(row, 4)) != 0 ||
		    (is_badge ? (buf_kv_i64(&b, 0, "awardedCount", row_i64(row, 5)) != 0 ||
		                 buf_kv_bool(&b, 0, "enabled", row_bool(row, 6)) != 0 ||
		                 buf_kv_bool(&b, 0, "isActive", row_bool(row, 6)) != 0)
		              : (buf_kv_i64(&b, 0, "priceUnits", row_i64(row, 5)) != 0 ||
		                 buf_kv_i64(&b, 0, "priceInRobux", row_i64(row, 5)) != 0 ||
		                 buf_kv_bool(&b, 0, "isForSale", row_bool(row, 6)) != 0 ||
		                 buf_kv_bool(&b, 0, "onSale", row_bool(row, 6)) != 0)) ||
		    buf_kv_str(&b, 0, "createdAt", row_str(row, 7)) != 0 ||
		    buf_kv_str(&b, 0, "updatedAt", row_str(row, 8)) != 0 || buf_puts(&b, "}}\n") != 0) {
			pg_result_free(&res);
			hw_buf_free(&b);
			return -1;
		}
		pg_result_free(&res);
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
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
		const char *dsql = is_pass ? "DELETE FROM roblox_catalog_passes "
		                             "WHERE pass_id = $1::bigint AND place_id = $2::bigint RETURNING pass_id::text"
		                 : is_prod ? "DELETE FROM roblox_catalog_dev_products "
		                             "WHERE product_id = $1::bigint AND place_id = $2::bigint RETURNING product_id::text"
		                           : "DELETE FROM roblox_catalog_badges "
		                             "WHERE badge_id = $1::bigint AND place_id = $2::bigint RETURNING badge_id::text";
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
		char out[128];
		snprintf(out, sizeof(out), "{\"deleted\":true,\"id\":%" PRId64 ",\"%s\":%" PRId64 "}\n", item_id,
		         is_pass ? "passId" : (is_prod ? "productId" : "badgeId"), item_id);
		hw_app_http_resp_set_json(resp, 200, out);
		resp_add_header(resp, "Cache-Control: no-store");
		resp_add_header(resp, "X-Content-Type-Options: nosniff");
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
		int r_name = json_get_str(body, req->body_len, "name", name, sizeof(name));
		if (r_name == 0) r_name = json_get_str(body, req->body_len, "displayName", name, sizeof(name));
		if (r_name != 1 || !valid_text_field(name, 1, 100)) {
			return resp_err(resp, 400, "name must be 1..100 characters");
		}
		if (json_get_str(body, req->body_len, "description", desc, sizeof(desc)) < 0 ||
		    !valid_text_field(desc, 0, 1000)) {
			return resp_err(resp, 400, "invalid description");
		}
		int r_icon = json_get_str(body, req->body_len, "iconUrl", icon, sizeof(icon));
		if (r_icon == 0) r_icon = json_get_str(body, req->body_len, "thumbnailUrl", icon, sizeof(icon));
		if (r_icon < 0 || !valid_icon_or_thumb_url(icon)) {
			return resp_err(resp, 400, "invalid iconUrl");
		}
		if (!is_badge) {
			int r_price = json_get_i64(body, req->body_len, "priceUnits", &price_units);
			if (r_price == 0) r_price = json_get_i64(body, req->body_len, "priceInRobux", &price_units);
			if (r_price == 0) r_price = json_get_i64(body, req->body_len, "price", &price_units);
			if (r_price < 0 || price_units < (is_prod ? 1 : 0) || price_units > 1000000000LL) {
				return resp_err(resp, 400, is_prod ? "priceUnits must be >= 1" : "priceUnits must be >= 0");
			}
			int r_flag = json_get_bool(body, req->body_len, "isForSale", &flag);
			if (r_flag == 0) r_flag = json_get_bool(body, req->body_len, "onSale", &flag);
			if (r_flag < 0) {
				return resp_err(resp, 400, "invalid isForSale");
			}
		} else {
			int r_flag = json_get_bool(body, req->body_len, "enabled", &flag);
			if (r_flag == 0) r_flag = json_get_bool(body, req->body_len, "isActive", &flag);
			if (r_flag < 0) {
				return resp_err(resp, 400, "invalid enabled");
			}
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
		    buf_kv_i64(&b, 0, "id", row_i64(row, 0)) != 0 ||
		    buf_kv_i64(&b, 0, "placeId", row_i64(row, 1)) != 0 || buf_kv_str(&b, 0, "name", row_str(row, 2)) != 0 ||
		    buf_kv_str(&b, 0, "displayName", row_str(row, 2)) != 0 ||
		    buf_kv_str(&b, 0, "description", row_str(row, 3)) != 0 ||
		    buf_kv_str(&b, 0, "iconUrl", row_str(row, 4)) != 0 ||
		    (is_badge ? (buf_kv_i64(&b, 0, "awardedCount", row_i64(row, 5)) != 0 ||
		                 buf_kv_bool(&b, 0, "enabled", row_bool(row, 6)) != 0 ||
		                 buf_kv_bool(&b, 0, "isActive", row_bool(row, 6)) != 0)
		              : (buf_kv_i64(&b, 0, "priceUnits", row_i64(row, 5)) != 0 ||
		                 buf_kv_i64(&b, 0, "priceInRobux", row_i64(row, 5)) != 0 ||
		                 buf_kv_bool(&b, 0, "isForSale", row_bool(row, 6)) != 0 ||
		                 buf_kv_bool(&b, 0, "onSale", row_bool(row, 6)) != 0)) ||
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

	if ((strcmp(req->method, "PATCH") == 0 || strcmp(req->method, "PUT") == 0) && item_id > 0) {
		char iid_s[32];
		snprintf(iid_s, sizeof(iid_s), "%" PRId64, item_id);
		int r_name = json_get_str(body, req->body_len, "name", name, sizeof(name));
		if (r_name == 0) r_name = json_get_str(body, req->body_len, "displayName", name, sizeof(name));
		int r_desc = json_get_str(body, req->body_len, "description", desc, sizeof(desc));
		int r_icon = json_get_str(body, req->body_len, "iconUrl", icon, sizeof(icon));
		if (r_icon == 0) r_icon = json_get_str(body, req->body_len, "thumbnailUrl", icon, sizeof(icon));
		if (r_name < 0 || (r_name == 1 && !valid_text_field(name, 1, 100))) return resp_err(resp, 400, "invalid name");
		if (r_desc < 0 || (r_desc == 1 && !valid_text_field(desc, 0, 1000))) {
			return resp_err(resp, 400, "invalid description");
		}
		if (r_icon < 0 || (r_icon == 1 && !valid_icon_or_thumb_url(icon))) return resp_err(resp, 400, "invalid iconUrl");
		int has_name = (r_name == 1);
		int has_desc = (r_desc == 1);
		int has_icon = (r_icon == 1);

		int has_price = 0;
		int has_flag = 0;
		if (!is_badge) {
			int r_price = json_get_i64(body, req->body_len, "priceUnits", &price_units);
			if (r_price == 0) r_price = json_get_i64(body, req->body_len, "priceInRobux", &price_units);
			if (r_price == 0) r_price = json_get_i64(body, req->body_len, "price", &price_units);
			if (r_price < 0 || (r_price == 1 && (price_units < (is_prod ? 1 : 0) || price_units > 1000000000LL))) {
				return resp_err(resp, 400, "invalid priceUnits");
			}
			has_price = (r_price == 1);
			int r_flag = json_get_bool(body, req->body_len, "isForSale", &flag);
			if (r_flag == 0) r_flag = json_get_bool(body, req->body_len, "onSale", &flag);
			if (r_flag < 0) return resp_err(resp, 400, "invalid isForSale");
			has_flag = (r_flag == 1);
		} else {
			int r_flag = json_get_bool(body, req->body_len, "enabled", &flag);
			if (r_flag == 0) r_flag = json_get_bool(body, req->body_len, "isActive", &flag);
			if (r_flag < 0) return resp_err(resp, 400, "invalid enabled");
			has_flag = (r_flag == 1);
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
		    buf_kv_i64(&b, 0, "id", row_i64(row, 0)) != 0 ||
		    buf_kv_i64(&b, 0, "placeId", row_i64(row, 1)) != 0 || buf_kv_str(&b, 0, "name", row_str(row, 2)) != 0 ||
		    buf_kv_str(&b, 0, "displayName", row_str(row, 2)) != 0 ||
		    buf_kv_str(&b, 0, "description", row_str(row, 3)) != 0 ||
		    buf_kv_str(&b, 0, "iconUrl", row_str(row, 4)) != 0 ||
		    (is_badge ? (buf_kv_i64(&b, 0, "awardedCount", row_i64(row, 5)) != 0 ||
		                 buf_kv_bool(&b, 0, "enabled", row_bool(row, 6)) != 0 ||
		                 buf_kv_bool(&b, 0, "isActive", row_bool(row, 6)) != 0)
		              : (buf_kv_i64(&b, 0, "priceUnits", row_i64(row, 5)) != 0 ||
		                 buf_kv_i64(&b, 0, "priceInRobux", row_i64(row, 5)) != 0 ||
		                 buf_kv_bool(&b, 0, "isForSale", row_bool(row, 6)) != 0 ||
		                 buf_kv_bool(&b, 0, "onSale", row_bool(row, 6)) != 0)) ||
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

	return resp_405(resp, item_id > 0 ? "GET, PATCH, PUT, DELETE" : "GET, POST");
}

// ---- Open Cloud DataStores, OrderedDataStores, MessagingService & Place Versions --------------

static void oc_now_iso(char out[32]) {
	time_t now = time(NULL);
	struct tm gmt;
	if (gmtime_r(&now, &gmt) != NULL) {
		strftime(out, 32, "%Y-%m-%dT%H:%M:%SZ", &gmt);
	} else {
		snprintf(out, 32, "2026-12-30T00:00:00Z");
	}
}

static void oc_record_place_ver(creator_state *st, int64_t place_id, const char *file_name, size_t file_size,
                                int is_published) {
	if (!st || !st->oc_mu_ready) return;
	pthread_mutex_lock(&st->oc_mu);
	int64_t next_v = 1;
	for (size_t i = 0; i < st->place_ver_count; i++) {
		if (st->place_vers[i].place_id == place_id && st->place_vers[i].version_number >= next_v) {
			next_v = st->place_vers[i].version_number + 1;
		}
	}
	if (st->place_ver_count == st->place_ver_cap) {
		if (st->place_ver_cap >= OC_MAX_PLACE_VERS) {
			pthread_mutex_unlock(&st->oc_mu);
			return;
		}
		size_t ncap = st->place_ver_cap ? st->place_ver_cap * 2 : 16;
		if (ncap > OC_MAX_PLACE_VERS) ncap = OC_MAX_PLACE_VERS;
		oc_place_ver *nv = realloc(st->place_vers, ncap * sizeof(*nv));
		if (!nv) {
			pthread_mutex_unlock(&st->oc_mu);
			return;
		}
		st->place_vers = nv;
		st->place_ver_cap = ncap;
	}
	oc_place_ver *v = &st->place_vers[st->place_ver_count++];
	memset(v, 0, sizeof(*v));
	v->place_id = place_id;
	v->version_number = next_v;
	snprintf(v->file_name, sizeof(v->file_name), "%s", file_name ? file_name : "");
	v->file_size = file_size;
	v->is_published = is_published ? 1 : 0;
	oc_now_iso(v->created_at);
	pthread_mutex_unlock(&st->oc_mu);
}

static oc_std_entry *oc_find_std(creator_state *st, int64_t uid, const char *ds, const char *scope, const char *key,
                                 int create) {
	for (size_t i = 0; i < st->std_count; i++) {
		oc_std_entry *e = &st->std_entries[i];
		if (e->universe_id == uid && strcmp(e->datastore, ds) == 0 && strcmp(e->scope, scope) == 0 &&
		    strcmp(e->key, key) == 0) {
			return e;
		}
	}
	if (!create) return NULL;
	if (st->std_count == st->std_cap) {
		if (st->std_cap >= OC_MAX_STD_ENTRIES) return NULL;
		size_t ncap = st->std_cap ? st->std_cap * 2 : 32;
		if (ncap > OC_MAX_STD_ENTRIES) ncap = OC_MAX_STD_ENTRIES;
		oc_std_entry *ne = realloc(st->std_entries, ncap * sizeof(*ne));
		if (!ne) return NULL;
		st->std_entries = ne;
		st->std_cap = ncap;
	}
	oc_std_entry *e = &st->std_entries[st->std_count++];
	memset(e, 0, sizeof(*e));
	e->universe_id = uid;
	snprintf(e->datastore, sizeof(e->datastore), "%s", ds);
	snprintf(e->scope, sizeof(e->scope), "%s", scope);
	snprintf(e->key, sizeof(e->key), "%s", key);
	e->next_ver = 1;
	return e;
}

static int oc_std_append_ver(oc_std_entry *e, const char *val, size_t val_len, int deleted,
                             oc_ds_version **out_ver) {
	char *copy = NULL;
	if (!deleted) {
		copy = malloc(val_len + 1);
		if (!copy) return -1;
		if (val_len > 0) memcpy(copy, val, val_len);
		copy[val_len] = '\0';
	}
	if (e->ver_count == OC_MAX_DS_VERSIONS) {
		free(e->versions[0].value);
		memmove(&e->versions[0], &e->versions[1], (OC_MAX_DS_VERSIONS - 1) * sizeof(e->versions[0]));
		e->ver_count--;
	}
	oc_ds_version *v = &e->versions[e->ver_count++];
	memset(v, 0, sizeof(*v));
	snprintf(v->version, sizeof(v->version), "08DC%" PRId64 ".00000001", e->next_ver++);
	oc_now_iso(v->created_at);
	v->value = copy;
	v->value_len = deleted ? 0 : val_len;
	v->deleted = deleted ? 1 : 0;
	if (out_ver) *out_ver = v;
	return 0;
}

static int valid_oc_name(const char *s, size_t max_len) {
	if (!s || !s[0]) return 0;
	size_t n = strlen(s);
	if (n == 0 || n > max_len) return 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < 0x20u || c == 0x7fu) return 0;
	}
	return 1;
}

static int oc_resp_std_ver(hw_app_http_resp *resp, const oc_ds_version *v, int as_entry_info) {
	if (!v) return resp_err(resp, 404, "entry not found");
	if (v->deleted && !as_entry_info) return resp_err(resp, 404, "entry not found");
	char hdr[160];
	snprintf(hdr, sizeof(hdr), "roblox-entry-version: %s", v->version);
	resp_add_header(resp, hdr);
	snprintf(hdr, sizeof(hdr), "roblox-entry-created-time: %s", v->created_at);
	resp_add_header(resp, hdr);
	snprintf(hdr, sizeof(hdr), "roblox-entry-version-created-time: %s", v->created_at);
	resp_add_header(resp, hdr);
	resp_add_header(resp, "roblox-entry-attributes: {}");
	resp_add_header(resp, "roblox-entry-userids: []");
	snprintf(hdr, sizeof(hdr), "ETag: \"%s\"", v->version);
	resp_add_header(resp, hdr);
	if (as_entry_info) {
		hw_buf b;
		hw_buf_init(&b);
		if (buf_putc(&b, '{') != 0 || buf_kv_str(&b, 1, "version", v->version) != 0 ||
		    buf_kv_bool(&b, 0, "deleted", v->deleted) != 0 ||
		    buf_kv_i64(&b, 0, "contentLength", (int64_t)v->value_len) != 0 ||
		    buf_kv_str(&b, 0, "createdTime", v->created_at) != 0 ||
		    buf_kv_str(&b, 0, "objectCreatedTime", v->created_at) != 0 || buf_puts(&b, "}\n") != 0) {
			hw_buf_free(&b);
			return -1;
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}
	resp->status = 200;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	resp_add_header(resp, "Cache-Control: no-store");
	resp_add_header(resp, "X-Content-Type-Options: nosniff");
	if (v->value && v->value_len > 0) {
		if (hw_app_http_resp_set_body(resp, (const uint8_t *)v->value, v->value_len) != 0) return -1;
	}
	return 1;
}

static int handle_oc_std_datastores(creator_state *st, const hw_app_http_req *req, int64_t uid, const char *sub,
                                    hw_app_http_resp *resp) {
	if (!st->oc_mu_ready) return resp_err(resp, 503, "datastore service unavailable");
	if (strcmp(sub, "/standard-datastores") == 0) {
		if (strcmp(req->method, "GET") != 0) return resp_405(resp, "GET");
		char prefix[64] = "";
		(void)query_param(req->query, "prefix", prefix, sizeof(prefix));
		size_t plen = strlen(prefix);
		int64_t limit = 100, offset = 0;
		parse_page_params(req->query, &limit, &offset);
		pthread_mutex_lock(&st->oc_mu);
		hw_buf b;
		hw_buf_init(&b);
		if (buf_puts(&b, "{\"datastores\":[") != 0) {
			pthread_mutex_unlock(&st->oc_mu);
			hw_buf_free(&b);
			return -1;
		}
		int64_t seen = 0, emitted = 0;
		int has_more = 0;
		for (size_t i = 0; i < st->std_count; i++) {
			const oc_std_entry *e = &st->std_entries[i];
			if (e->universe_id != uid) continue;
			if (plen > 0 && strncmp(e->datastore, prefix, plen) != 0) continue;
			int dup = 0;
			for (size_t j = 0; j < i; j++) {
				if (st->std_entries[j].universe_id == uid && strcmp(st->std_entries[j].datastore, e->datastore) == 0) {
					dup = 1;
					break;
				}
			}
			if (dup) continue;
			if (seen++ < offset) continue;
			if (emitted >= limit) {
				has_more = 1;
				break;
			}
			const char *ts = e->ver_count > 0 ? e->versions[0].created_at : "";
			if (emitted > 0 && buf_putc(&b, ',') != 0) break;
			if (buf_putc(&b, '{') != 0 || buf_kv_str(&b, 1, "name", e->datastore) != 0 ||
			    buf_kv_str(&b, 0, "createdTime", ts) != 0 || buf_putc(&b, '}') != 0) {
				break;
			}
			emitted++;
		}
		pthread_mutex_unlock(&st->oc_mu);
		char tail[96];
		if (has_more) {
			snprintf(tail, sizeof(tail), "],\"nextPageCursor\":\"%" PRId64 "\"}\n", offset + limit);
		} else {
			snprintf(tail, sizeof(tail), "],\"nextPageCursor\":null}\n");
		}
		if (buf_puts(&b, tail) != 0) {
			hw_buf_free(&b);
			return -1;
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}

	char ds[64] = "";
	char scope[64] = "global";
	char key[64] = "";
	if (!query_param(req->query, "datastoreName", ds, sizeof(ds)) || !valid_oc_name(ds, 50)) {
		return resp_err(resp, 400, "valid datastoreName is required");
	}
	if (!query_param(req->query, "scope", scope, sizeof(scope)) || !scope[0]) {
		snprintf(scope, sizeof(scope), "global");
	} else if (!valid_oc_name(scope, 50)) {
		return resp_err(resp, 400, "invalid scope");
	}

	if (strcmp(sub, "/standard-datastores/datastore/entries") == 0) {
		if (strcmp(req->method, "GET") != 0) return resp_405(resp, "GET");
		char prefix[64] = "";
		(void)query_param(req->query, "prefix", prefix, sizeof(prefix));
		size_t plen = strlen(prefix);
		int64_t limit = 100, offset = 0;
		parse_page_params(req->query, &limit, &offset);

		pthread_mutex_lock(&st->oc_mu);
		hw_buf b;
		hw_buf_init(&b);
		if (buf_puts(&b, "{\"keys\":[") != 0) {
			pthread_mutex_unlock(&st->oc_mu);
			hw_buf_free(&b);
			return -1;
		}
		int64_t seen = 0, emitted = 0;
		int has_more = 0;
		for (size_t i = 0; i < st->std_count; i++) {
			const oc_std_entry *e = &st->std_entries[i];
			if (e->universe_id != uid || strcmp(e->datastore, ds) != 0 || strcmp(e->scope, scope) != 0) continue;
			if (e->ver_count == 0 || e->versions[e->ver_count - 1].deleted) continue;
			if (plen > 0 && strncmp(e->key, prefix, plen) != 0) continue;
			if (seen++ < offset) continue;
			if (emitted >= limit) {
				has_more = 1;
				break;
			}
			if (emitted > 0 && buf_putc(&b, ',') != 0) break;
			if (buf_putc(&b, '{') != 0 || buf_kv_str(&b, 1, "key", e->key) != 0 ||
			    buf_kv_str(&b, 0, "scope", e->scope) != 0 || buf_putc(&b, '}') != 0) {
				break;
			}
			emitted++;
		}
		pthread_mutex_unlock(&st->oc_mu);
		char tail[96];
		if (has_more) {
			snprintf(tail, sizeof(tail), "],\"nextPageCursor\":\"%" PRId64 "\"}\n", offset + limit);
		} else {
			snprintf(tail, sizeof(tail), "],\"nextPageCursor\":null}\n");
		}
		if (buf_puts(&b, tail) != 0) {
			hw_buf_free(&b);
			return -1;
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}

	if (!query_param(req->query, "entryKey", key, sizeof(key)) || !valid_oc_name(key, 50)) {
		return resp_err(resp, 400, "valid entryKey is required");
	}

	if (strcmp(sub, "/standard-datastores/datastore/entries/entry") == 0) {
		if (strcmp(req->method, "GET") == 0) {
			pthread_mutex_lock(&st->oc_mu);
			oc_std_entry *e = oc_find_std(st, uid, ds, scope, key, 0);
			const oc_ds_version *v = (e && e->ver_count > 0) ? &e->versions[e->ver_count - 1] : NULL;
			int rc = oc_resp_std_ver(resp, v, 0);
			pthread_mutex_unlock(&st->oc_mu);
			return rc;
		}
		if (strcmp(req->method, "POST") == 0) {
			if (!req->body || req->body_len == 0 || req->body_len > OC_MAX_DS_VALUE_BYTES) {
				return resp_err(resp, 400, "entry body required (max 256 KiB)");
			}
			pthread_mutex_lock(&st->oc_mu);
			oc_std_entry *e = oc_find_std(st, uid, ds, scope, key, 1);
			oc_ds_version *v = NULL;
			if (!e || oc_std_append_ver(e, (const char *)req->body, req->body_len, 0, &v) != 0) {
				pthread_mutex_unlock(&st->oc_mu);
				return resp_err(resp, 500, "failed to store datastore entry");
			}
			int rc = oc_resp_std_ver(resp, v, 1);
			pthread_mutex_unlock(&st->oc_mu);
			return rc;
		}
		if (strcmp(req->method, "DELETE") == 0) {
			pthread_mutex_lock(&st->oc_mu);
			oc_std_entry *e = oc_find_std(st, uid, ds, scope, key, 0);
			if (!e || e->ver_count == 0 || e->versions[e->ver_count - 1].deleted) {
				pthread_mutex_unlock(&st->oc_mu);
				return resp_err(resp, 404, "entry not found");
			}
			oc_ds_version *v = NULL;
			if (oc_std_append_ver(e, "", 0, 1, &v) != 0) {
				pthread_mutex_unlock(&st->oc_mu);
				return resp_err(resp, 500, "failed to delete datastore entry");
			}
			pthread_mutex_unlock(&st->oc_mu);
			resp->status = 204;
			resp_add_header(resp, "Cache-Control: no-store");
			return 1;
		}
		return resp_405(resp, "GET, POST, DELETE");
	}

	if (strcmp(sub, "/standard-datastores/datastore/entries/entry/increment") == 0) {
		if (strcmp(req->method, "POST") != 0) return resp_405(resp, "POST");
		char inc_s[32] = "";
		if (!query_param(req->query, "incrementBy", inc_s, sizeof(inc_s)) || !inc_s[0]) {
			return resp_err(resp, 400, "incrementBy is required");
		}
		char *ep = NULL;
		errno = 0;
		long long delta = strtoll(inc_s, &ep, 10);
		if (errno != 0 || !ep || *ep != '\0') return resp_err(resp, 400, "invalid incrementBy");
		pthread_mutex_lock(&st->oc_mu);
		oc_std_entry *e = oc_find_std(st, uid, ds, scope, key, 1);
		if (!e) {
			pthread_mutex_unlock(&st->oc_mu);
			return resp_err(resp, 500, "failed to allocate datastore entry");
		}
		int64_t cur_val = 0;
		if (e->ver_count > 0 && !e->versions[e->ver_count - 1].deleted && e->versions[e->ver_count - 1].value) {
			char *vep = NULL;
			errno = 0;
			long long parsed = strtoll(e->versions[e->ver_count - 1].value, &vep, 10);
			if (errno != 0 || !vep || (*vep != '\0' && *vep != '\n' && *vep != '\r' && *vep != ' ')) {
				pthread_mutex_unlock(&st->oc_mu);
				return resp_err(resp, 409, "existing entry is not an integer");
			}
			cur_val = (int64_t)parsed;
		}
		int64_t next_val = 0;
		if ((delta > 0 && cur_val > INT64_MAX - (int64_t)delta) ||
		    (delta < 0 && cur_val < INT64_MIN - (int64_t)delta)) {
			pthread_mutex_unlock(&st->oc_mu);
			return resp_err(resp, 409, "integer overflow");
		}
		next_val = cur_val + (int64_t)delta;
		char vbuf[32];
		int vlen = snprintf(vbuf, sizeof(vbuf), "%" PRId64, next_val);
		oc_ds_version *v = NULL;
		if (vlen <= 0 || oc_std_append_ver(e, vbuf, (size_t)vlen, 0, &v) != 0) {
			pthread_mutex_unlock(&st->oc_mu);
			return resp_err(resp, 500, "failed to increment datastore entry");
		}
		int rc = oc_resp_std_ver(resp, v, 0);
		pthread_mutex_unlock(&st->oc_mu);
		return rc;
	}

	if (strcmp(sub, "/standard-datastores/datastore/entries/entry/versions") == 0) {
		if (strcmp(req->method, "GET") != 0) return resp_405(resp, "GET");
		pthread_mutex_lock(&st->oc_mu);
		oc_std_entry *e = oc_find_std(st, uid, ds, scope, key, 0);
		hw_buf b;
		hw_buf_init(&b);
		if (buf_puts(&b, "{\"versions\":[") != 0) {
			pthread_mutex_unlock(&st->oc_mu);
			hw_buf_free(&b);
			return -1;
		}
		if (e) {
			for (size_t i = e->ver_count; i > 0; i--) {
				const oc_ds_version *v = &e->versions[i - 1];
				if (i < e->ver_count && buf_putc(&b, ',') != 0) break;
				if (buf_putc(&b, '{') != 0 || buf_kv_str(&b, 1, "version", v->version) != 0 ||
				    buf_kv_bool(&b, 0, "deleted", v->deleted) != 0 ||
				    buf_kv_i64(&b, 0, "contentLength", (int64_t)v->value_len) != 0 ||
				    buf_kv_str(&b, 0, "createdTime", v->created_at) != 0 ||
				    buf_kv_str(&b, 0, "objectCreatedTime", v->created_at) != 0 || buf_putc(&b, '}') != 0) {
					break;
				}
			}
		}
		pthread_mutex_unlock(&st->oc_mu);
		if (buf_puts(&b, "],\"nextPageCursor\":null}\n") != 0) {
			hw_buf_free(&b);
			return -1;
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}

	if (strcmp(sub, "/standard-datastores/datastore/entries/entry/versions/version") == 0) {
		if (strcmp(req->method, "GET") != 0) return resp_405(resp, "GET");
		char ver_id[48] = "";
		if (!query_param(req->query, "versionId", ver_id, sizeof(ver_id)) || !ver_id[0]) {
			return resp_err(resp, 400, "versionId is required");
		}
		pthread_mutex_lock(&st->oc_mu);
		oc_std_entry *e = oc_find_std(st, uid, ds, scope, key, 0);
		const oc_ds_version *found = NULL;
		if (e) {
			for (size_t i = 0; i < e->ver_count; i++) {
				if (strcmp(e->versions[i].version, ver_id) == 0) {
					found = &e->versions[i];
					break;
				}
			}
		}
		int rc = oc_resp_std_ver(resp, found, 0);
		pthread_mutex_unlock(&st->oc_mu);
		return rc;
	}

	return resp_err(resp, 404, "not found");
}

static oc_ord_entry *oc_find_ord(creator_state *st, int64_t uid, const char *ds, const char *scope, const char *id,
                                 int create) {
	for (size_t i = 0; i < st->ord_count; i++) {
		oc_ord_entry *e = &st->ord_entries[i];
		if (e->universe_id == uid && strcmp(e->datastore, ds) == 0 && strcmp(e->scope, scope) == 0 &&
		    strcmp(e->id, id) == 0) {
			return e;
		}
	}
	if (!create) return NULL;
	if (st->ord_count == st->ord_cap) {
		if (st->ord_cap >= OC_MAX_ORD_ENTRIES) return NULL;
		size_t ncap = st->ord_cap ? st->ord_cap * 2 : 32;
		if (ncap > OC_MAX_ORD_ENTRIES) ncap = OC_MAX_ORD_ENTRIES;
		oc_ord_entry *ne = realloc(st->ord_entries, ncap * sizeof(*ne));
		if (!ne) return NULL;
		st->ord_entries = ne;
		st->ord_cap = ncap;
	}
	oc_ord_entry *e = &st->ord_entries[st->ord_count++];
	memset(e, 0, sizeof(*e));
	e->universe_id = uid;
	snprintf(e->datastore, sizeof(e->datastore), "%s", ds);
	snprintf(e->scope, sizeof(e->scope), "%s", scope);
	snprintf(e->id, sizeof(e->id), "%s", id);
	oc_now_iso(e->updated_at);
	return e;
}

static int oc_ord_cmp_desc(const void *a, const void *b) {
	const oc_ord_entry *ea = *(const oc_ord_entry *const *)a;
	const oc_ord_entry *eb = *(const oc_ord_entry *const *)b;
	if (ea->value != eb->value) return (ea->value > eb->value) ? -1 : 1;
	return strcmp(ea->id, eb->id);
}

static int oc_ord_cmp_asc(const void *a, const void *b) {
	const oc_ord_entry *ea = *(const oc_ord_entry *const *)a;
	const oc_ord_entry *eb = *(const oc_ord_entry *const *)b;
	if (ea->value != eb->value) return (ea->value < eb->value) ? -1 : 1;
	return strcmp(ea->id, eb->id);
}

static int oc_resp_ord_entry(hw_buf *b, const oc_ord_entry *e) {
	char path_buf[256];
	snprintf(path_buf, sizeof(path_buf), "universes/%" PRId64 "/ordered-data-stores/%s/scopes/%s/entries/%s",
	         e->universe_id, e->datastore, e->scope, e->id);
	return buf_putc(b, '{') == 0 && buf_kv_str(b, 1, "path", path_buf) == 0 && buf_kv_str(b, 0, "id", e->id) == 0 &&
	               buf_kv_i64(b, 0, "value", e->value) == 0 && buf_putc(b, '}') == 0
	           ? 0
	           : -1;
}

// Handles /ordered-datastores/:ds/scopes/:scope/entries[/:id[:increment]]
static int handle_oc_ord_datastores(creator_state *st, const hw_app_http_req *req, int64_t uid, const char *sub,
                                    hw_app_http_resp *resp) {
	if (!st->oc_mu_ready) return resp_err(resp, 503, "ordered datastore service unavailable");
	const char *p = sub + 20; // after "/ordered-datastores/"
	const char *scopes = strstr(p, "/scopes/");
	if (!scopes || scopes == p) return resp_err(resp, 404, "not found");
	char ds[64];
	size_t dslen = (size_t)(scopes - p);
	if (dslen == 0 || dslen >= sizeof(ds)) return resp_err(resp, 400, "invalid ordered datastore name");
	memcpy(ds, p, dslen);
	ds[dslen] = '\0';
	if (!valid_oc_name(ds, 50) || strstr(ds, "..") != NULL || strchr(ds, '/') != NULL) {
		return resp_err(resp, 400, "invalid ordered datastore name");
	}

	const char *sp = scopes + 8;
	const char *entries = strstr(sp, "/entries");
	if (!entries || entries == sp) return resp_err(resp, 404, "not found");
	char scope[64];
	size_t splen = (size_t)(entries - sp);
	if (splen == 0 || splen >= sizeof(scope)) return resp_err(resp, 400, "invalid scope");
	memcpy(scope, sp, splen);
	scope[splen] = '\0';
	if (!valid_oc_name(scope, 50) || strstr(scope, "..") != NULL || strchr(scope, '/') != NULL) {
		return resp_err(resp, 400, "invalid scope");
	}

	const char *after = entries + 8;
	if (after[0] == '\0') {
		if (strcmp(req->method, "GET") == 0) {
			char order_q[32] = "";
			char limit_q[16] = "";
			char tok_q[24] = "";
			(void)query_param(req->query, "order_by", order_q, sizeof(order_q));
			int asc = (strcasestr(order_q, "asc") != NULL);
			int64_t limit = 50;
			int64_t offset = 0;
			if (query_param(req->query, "max_page_size", limit_q, sizeof(limit_q)) && limit_q[0]) {
				char *ep = NULL;
				errno = 0;
				long long v = strtoll(limit_q, &ep, 10);
				if (errno == 0 && ep && *ep == '\0' && v >= 1 && v <= 100) limit = (int64_t)v;
			}
			if (query_param(req->query, "page_token", tok_q, sizeof(tok_q)) && tok_q[0]) {
				char *ep = NULL;
				errno = 0;
				long long v = strtoll(tok_q, &ep, 10);
				if (errno == 0 && ep && *ep == '\0' && v >= 0 && v <= 1000000) offset = (int64_t)v;
			}
			pthread_mutex_lock(&st->oc_mu);
			const oc_ord_entry **list = NULL;
			size_t lcnt = 0;
			if (st->ord_count > 0) {
				list = malloc(st->ord_count * sizeof(*list));
				if (!list) {
					pthread_mutex_unlock(&st->oc_mu);
					return resp_err(resp, 500, "out of memory");
				}
				for (size_t i = 0; i < st->ord_count; i++) {
					const oc_ord_entry *e = &st->ord_entries[i];
					if (e->universe_id == uid && strcmp(e->datastore, ds) == 0 && strcmp(e->scope, scope) == 0) {
						list[lcnt++] = e;
					}
				}
				if (lcnt > 1) qsort(list, lcnt, sizeof(*list), asc ? oc_ord_cmp_asc : oc_ord_cmp_desc);
			}
			hw_buf b;
			hw_buf_init(&b);
			int ok = (buf_puts(&b, "{\"entries\":[") == 0);
			size_t start = (size_t)offset < lcnt ? (size_t)offset : lcnt;
			size_t end = start + (size_t)limit < lcnt ? start + (size_t)limit : lcnt;
			for (size_t i = start; ok && i < end; i++) {
				if (i > start && buf_putc(&b, ',') != 0) ok = 0;
				if (ok && oc_resp_ord_entry(&b, list[i]) != 0) ok = 0;
			}
			int has_more = (end < lcnt);
			free(list);
			pthread_mutex_unlock(&st->oc_mu);
			char tail[96];
			if (has_more) {
				snprintf(tail, sizeof(tail), "],\"nextPageToken\":\"%zu\"}\n", end);
			} else {
				snprintf(tail, sizeof(tail), "],\"nextPageToken\":null}\n");
			}
			if (!ok || buf_puts(&b, tail) != 0) {
				hw_buf_free(&b);
				return -1;
			}
			int rc = resp_json_buf(resp, 200, &b);
			hw_buf_free(&b);
			return rc;
		}
		if (strcmp(req->method, "POST") == 0) {
			char id[64] = "";
			if (!query_param(req->query, "id", id, sizeof(id)) || !id[0]) {
				return resp_err(resp, 400, "id query parameter is required");
			}
			int64_t val = 0;
			if (!req->body || json_get_i64((const char *)req->body, req->body_len, "value", &val) != 1) {
				return resp_err(resp, 400, "integer value is required");
			}
			pthread_mutex_lock(&st->oc_mu);
			oc_ord_entry *e = oc_find_ord(st, uid, ds, scope, id, 1);
			if (!e) {
				pthread_mutex_unlock(&st->oc_mu);
				return resp_err(resp, 500, "failed to store ordered entry");
			}
			e->value = val;
			oc_now_iso(e->updated_at);
			hw_buf b;
			hw_buf_init(&b);
			int ok = (oc_resp_ord_entry(&b, e) == 0 && buf_putc(&b, '\n') == 0);
			pthread_mutex_unlock(&st->oc_mu);
			if (!ok) {
				hw_buf_free(&b);
				return -1;
			}
			int rc = resp_json_buf(resp, 200, &b);
			hw_buf_free(&b);
			return rc;
		}
		return resp_405(resp, "GET, POST");
	}

	if (after[0] != '/') return resp_err(resp, 404, "not found");
	const char *id_seg = after + 1;
	int is_inc = 0;
	char id[64];
	const char *colon = strstr(id_seg, ":increment");
	if (colon && colon[10] == '\0') {
		is_inc = 1;
		size_t ilen = (size_t)(colon - id_seg);
		if (ilen == 0 || ilen >= sizeof(id)) return resp_err(resp, 400, "invalid entry id");
		memcpy(id, id_seg, ilen);
		id[ilen] = '\0';
	} else {
		if (!id_seg[0] || strlen(id_seg) >= sizeof(id)) return resp_err(resp, 400, "invalid entry id");
		snprintf(id, sizeof(id), "%s", id_seg);
	}
	if (!valid_oc_name(id, 50) || strstr(id, "..") != NULL || strchr(id, '/') != NULL) {
		return resp_err(resp, 400, "invalid entry id");
	}

	if (is_inc) {
		if (strcmp(req->method, "POST") != 0) return resp_405(resp, "POST");
		int64_t amt = 0;
		if (!req->body || json_get_i64((const char *)req->body, req->body_len, "amount", &amt) != 1) {
			return resp_err(resp, 400, "integer amount is required");
		}
		pthread_mutex_lock(&st->oc_mu);
		oc_ord_entry *e = oc_find_ord(st, uid, ds, scope, id, 1);
		if (!e) {
			pthread_mutex_unlock(&st->oc_mu);
			return resp_err(resp, 500, "failed to increment ordered entry");
		}
		if ((amt > 0 && e->value > INT64_MAX - amt) || (amt < 0 && e->value < INT64_MIN - amt)) {
			pthread_mutex_unlock(&st->oc_mu);
			return resp_err(resp, 409, "integer overflow");
		}
		e->value += amt;
		oc_now_iso(e->updated_at);
		hw_buf b;
		hw_buf_init(&b);
		int ok = (oc_resp_ord_entry(&b, e) == 0 && buf_putc(&b, '\n') == 0);
		pthread_mutex_unlock(&st->oc_mu);
		if (!ok) {
			hw_buf_free(&b);
			return -1;
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}

	if (strcmp(req->method, "GET") == 0) {
		pthread_mutex_lock(&st->oc_mu);
		oc_ord_entry *e = oc_find_ord(st, uid, ds, scope, id, 0);
		if (!e) {
			pthread_mutex_unlock(&st->oc_mu);
			return resp_err(resp, 404, "entry not found");
		}
		hw_buf b;
		hw_buf_init(&b);
		int ok = (oc_resp_ord_entry(&b, e) == 0 && buf_putc(&b, '\n') == 0);
		pthread_mutex_unlock(&st->oc_mu);
		if (!ok) {
			hw_buf_free(&b);
			return -1;
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}
	if (strcmp(req->method, "PATCH") == 0 || strcmp(req->method, "PUT") == 0) {
		int64_t val = 0;
		if (!req->body || json_get_i64((const char *)req->body, req->body_len, "value", &val) != 1) {
			return resp_err(resp, 400, "integer value is required");
		}
		pthread_mutex_lock(&st->oc_mu);
		oc_ord_entry *e = oc_find_ord(st, uid, ds, scope, id, 1);
		if (!e) {
			pthread_mutex_unlock(&st->oc_mu);
			return resp_err(resp, 500, "failed to update ordered entry");
		}
		e->value = val;
		oc_now_iso(e->updated_at);
		hw_buf b;
		hw_buf_init(&b);
		int ok = (oc_resp_ord_entry(&b, e) == 0 && buf_putc(&b, '\n') == 0);
		pthread_mutex_unlock(&st->oc_mu);
		if (!ok) {
			hw_buf_free(&b);
			return -1;
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}
	if (strcmp(req->method, "DELETE") == 0) {
		pthread_mutex_lock(&st->oc_mu);
		for (size_t i = 0; i < st->ord_count; i++) {
			oc_ord_entry *e = &st->ord_entries[i];
			if (e->universe_id == uid && strcmp(e->datastore, ds) == 0 && strcmp(e->scope, scope) == 0 &&
			    strcmp(e->id, id) == 0) {
				st->ord_entries[i] = st->ord_entries[--st->ord_count];
				pthread_mutex_unlock(&st->oc_mu);
				resp->status = 200;
				hw_app_http_resp_set_json(resp, 200, "{}\n");
				return 1;
			}
		}
		pthread_mutex_unlock(&st->oc_mu);
		return resp_err(resp, 404, "entry not found");
	}
	return resp_405(resp, "GET, PATCH, PUT, DELETE");
}

static int handle_oc_messaging(creator_state *st, const hw_app_http_req *req, int64_t uid, const char *topic,
                               hw_app_http_resp *resp) {
	if (!st->oc_mu_ready) return resp_err(resp, 503, "messaging service unavailable");
	if (!valid_oc_name(topic, 80)) {
		return resp_err(resp, 400, "topic must be 1..80 printable characters");
	}
	if (strcmp(req->method, "POST") == 0) {
		char msg[OC_MAX_MSG_BYTES + 1] = "";
		if (!req->body || req->body_len == 0 ||
		    json_get_str((const char *)req->body, req->body_len, "message", msg, sizeof(msg)) != 1) {
			return resp_err(resp, 400, "message string (max 1024 bytes) is required");
		}
		pthread_mutex_lock(&st->oc_mu);
		size_t idx = st->msg_head;
		st->msg_head = (st->msg_head + 1) % OC_MSG_RING_CAP;
		if (st->msg_count < OC_MSG_RING_CAP) st->msg_count++;
		oc_msg_item *it = &st->msgs[idx];
		it->universe_id = uid;
		snprintf(it->topic, sizeof(it->topic), "%s", topic);
		snprintf(it->message, sizeof(it->message), "%s", msg);
		oc_now_iso(it->published_at);
		pthread_mutex_unlock(&st->oc_mu);
		hw_app_http_resp_set_json(resp, 200, "{}\n");
		resp_add_header(resp, "Cache-Control: no-store");
		resp_add_header(resp, "X-Content-Type-Options: nosniff");
		return 1;
	}
	if (strcmp(req->method, "GET") == 0) {
		pthread_mutex_lock(&st->oc_mu);
		hw_buf b;
		hw_buf_init(&b);
		if (buf_puts(&b, "{\"messages\":[") != 0) {
			pthread_mutex_unlock(&st->oc_mu);
			hw_buf_free(&b);
			return -1;
		}
		size_t emitted = 0;
		for (size_t i = 0; i < st->msg_count; i++) {
			size_t idx = (st->msg_head + OC_MSG_RING_CAP - 1 - i) % OC_MSG_RING_CAP;
			const oc_msg_item *it = &st->msgs[idx];
			if (it->universe_id != uid || strcmp(it->topic, topic) != 0) continue;
			if (emitted > 0 && buf_putc(&b, ',') != 0) break;
			if (buf_putc(&b, '{') != 0 || buf_kv_str(&b, 1, "topic", it->topic) != 0 ||
			    buf_kv_str(&b, 0, "message", it->message) != 0 ||
			    buf_kv_str(&b, 0, "publishedAt", it->published_at) != 0 || buf_putc(&b, '}') != 0) {
				break;
			}
			emitted++;
		}
		pthread_mutex_unlock(&st->oc_mu);
		if (buf_puts(&b, "]}\n") != 0) {
			hw_buf_free(&b);
			return -1;
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}
	return resp_405(resp, "GET, POST");
}

static int handle_oc_place_versions(creator_state *st, const hw_app_http_req *req, int64_t place_id, int is_publish,
                                    hw_app_http_resp *resp) {
	if (!st->oc_mu_ready) return resp_err(resp, 503, "version history unavailable");
	if (strcmp(req->method, "GET") == 0 && !is_publish) {
		pthread_mutex_lock(&st->oc_mu);
		hw_buf b;
		hw_buf_init(&b);
		if (buf_puts(&b, "{\"versions\":[") != 0) {
			pthread_mutex_unlock(&st->oc_mu);
			hw_buf_free(&b);
			return -1;
		}
		size_t emitted = 0;
		for (size_t i = st->place_ver_count; i > 0; i--) {
			const oc_place_ver *v = &st->place_vers[i - 1];
			if (v->place_id != place_id) continue;
			if (emitted > 0 && buf_putc(&b, ',') != 0) break;
			if (buf_putc(&b, '{') != 0 || buf_kv_i64(&b, 1, "versionNumber", v->version_number) != 0 ||
			    buf_kv_i64(&b, 0, "placeId", v->place_id) != 0 ||
			    buf_kv_i64(&b, 0, "assetId", v->place_id) != 0 ||
			    buf_kv_str(&b, 0, "fileName", v->file_name) != 0 ||
			    buf_kv_i64(&b, 0, "size", (int64_t)v->file_size) != 0 ||
			    buf_kv_bool(&b, 0, "isPublished", v->is_published) != 0 ||
			    buf_kv_str(&b, 0, "created", v->created_at) != 0 || buf_putc(&b, '}') != 0) {
				break;
			}
			emitted++;
		}
		pthread_mutex_unlock(&st->oc_mu);
		if (buf_puts(&b, "]}\n") != 0) {
			hw_buf_free(&b);
			return -1;
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}
	if (strcmp(req->method, "POST") == 0) {
		char vt[24] = "Saved";
		if (is_publish) {
			snprintf(vt, sizeof(vt), "Published");
		} else {
			(void)query_param(req->query, "versionType", vt, sizeof(vt));
		}
		int pub = (strcasecmp(vt, "Published") == 0);
		if (!req->body || req->body_len == 0) {
			return resp_err(resp, 400, "place file body is required");
		}
		const uint8_t *place_data = req->body;
		size_t place_len = req->body_len;
		uint8_t *dec_place = NULL;
		const char *ct = req_header(req, "Content-Type");
		char boundary[128] = "";
		if (parse_multipart_boundary(ct, boundary, sizeof(boundary))) {
			mp_part parts[8];
			size_t nparts = parse_multipart_parts(req->body, req->body_len, boundary, parts, 8);
			const mp_part *pp = find_mp_part(parts, nparts, "place");
			if (!pp) pp = find_mp_part(parts, nparts, "file");
			if (!pp) pp = find_mp_part(parts, nparts, "placeFile");
			if (!pp) pp = find_mp_part(parts, nparts, "content");
			if (!pp || pp->len == 0) return resp_err(resp, 400, "place file part is required");
			place_data = pp->data;
			place_len = pp->len;
		} else if ((ct && strcasestr(ct, "application/json") != NULL) ||
		           body_looks_like_json(req->body, req->body_len)) {
			const char *body = (const char *)req->body;
			if (!is_publish) {
				(void)json_get_str(body, req->body_len, "versionType", vt, sizeof(vt));
				pub = (strcasecmp(vt, "Published") == 0);
			}
			char *pb64 = NULL;
			size_t pb64_len = 0;
			int prc = json_get_str_alloc(body, req->body_len, "placeBase64", &pb64, &pb64_len);
			if (prc != 1 || pb64_len == 0 ||
			    b64_decode_alloc(pb64, pb64_len, HW_ROBLOX_CREATOR_MAX_PLACE_BYTES, &dec_place, &place_len) != 0) {
				free(pb64);
				return resp_err(resp, 400, "valid placeBase64 is required");
			}
			free(pb64);
			place_data = dec_place;
		}
		char pext[16] = "";
		char perr[160] = "";
		if (hw_roblox_creator_validate_place(place_data, place_len, pext, sizeof(pext), perr, sizeof(perr)) != 0) {
			free(dec_place);
			return resp_err(resp, 400, perr[0] ? perr : "invalid place file");
		}
		char pfile[128];
		snprintf(pfile, sizeof(pfile), "place-%" PRId64 ".%s", place_id, pext);
		char werr[160] = "";
		if (write_file_atomic(st->places_dir, pfile, place_data, place_len, werr, sizeof(werr)) != 0) {
			free(dec_place);
			return resp_err(resp, 500, werr[0] ? werr : "failed to save place version");
		}
		free(dec_place);
		oc_record_place_ver(st, place_id, pfile, place_len, pub);
		int64_t latest_ver = 1;
		pthread_mutex_lock(&st->oc_mu);
		for (size_t i = st->place_ver_count; i > 0; i--) {
			if (st->place_vers[i - 1].place_id == place_id) {
				latest_ver = st->place_vers[i - 1].version_number;
				break;
			}
		}
		pthread_mutex_unlock(&st->oc_mu);
		hw_buf b;
		hw_buf_init(&b);
		if (buf_putc(&b, '{') != 0 || buf_kv_i64(&b, 1, "versionNumber", latest_ver) != 0 ||
		    buf_kv_i64(&b, 0, "placeId", place_id) != 0 || buf_kv_str(&b, 0, "fileName", pfile) != 0 ||
		    buf_kv_bool(&b, 0, "isPublished", pub) != 0 || buf_kv_i64(&b, 0, "size", (int64_t)place_len) != 0 ||
		    buf_puts(&b, "}\n") != 0) {
			hw_buf_free(&b);
			return -1;
		}
		int rc = resp_json_buf(resp, 200, &b);
		hw_buf_free(&b);
		return rc;
	}
	return resp_405(resp, is_publish ? "POST" : "GET, POST");
}

static int handle_oc_place_ver_get(creator_state *st, const hw_app_http_req *req, int64_t place_id, int64_t ver_num,
                                 hw_app_http_resp *resp) {
	if (!st->oc_mu_ready) return resp_err(resp, 503, "version history unavailable");
	if (strcmp(req->method, "GET") != 0) return resp_405(resp, "GET");
	pthread_mutex_lock(&st->oc_mu);
	for (size_t i = 0; i < st->place_ver_count; i++) {
		const oc_place_ver *v = &st->place_vers[i];
		if (v->place_id == place_id && v->version_number == ver_num) {
			hw_buf b;
			hw_buf_init(&b);
			int ok = (buf_putc(&b, '{') == 0 && buf_kv_i64(&b, 1, "versionNumber", v->version_number) == 0 &&
			          buf_kv_i64(&b, 0, "placeId", v->place_id) == 0 &&
			          buf_kv_i64(&b, 0, "assetId", v->place_id) == 0 &&
			          buf_kv_str(&b, 0, "fileName", v->file_name) == 0 &&
			          buf_kv_i64(&b, 0, "size", (int64_t)v->file_size) == 0 &&
			          buf_kv_bool(&b, 0, "isPublished", v->is_published) == 0 &&
			          buf_kv_str(&b, 0, "created", v->created_at) == 0 && buf_puts(&b, "}\n") == 0);
			pthread_mutex_unlock(&st->oc_mu);
			if (!ok) {
				hw_buf_free(&b);
				return -1;
			}
			int rc = resp_json_buf(resp, 200, &b);
			hw_buf_free(&b);
			return rc;
		}
	}
	pthread_mutex_unlock(&st->oc_mu);
	return resp_err(resp, 404, "place version not found");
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
	const char *raw_sub = path + 15;
	char sub_buf[256];
	size_t slen = strlen(raw_sub);
	if (slen >= sizeof(sub_buf)) return resp_err(resp, 404, "not found");
	memcpy(sub_buf, raw_sub, slen + 1);
	while (slen > 1 && sub_buf[slen - 1] == '/') {
		sub_buf[--slen] = '\0';
	}
	const char *sub = sub_buf;

	if (sub[0] == '\0' || strcmp(sub, "/") == 0) {
		if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
			return resp_405(resp, "GET, HEAD");
		}
		char out[384];
		snprintf(out, sizeof(out),
		         "{\"ok\":true,\"module\":\"roblox_creator\",\"schemaReady\":%s,"
		         "\"endpoints\":[\"/roblox/creator/health\",\"/roblox/creator/dashboard\","
		         "\"/roblox/creator/assets\",\"/roblox/creator/experiences\","
		         "\"/roblox/creator/universes\",\"/roblox/creator/places\"]}\n",
		         st->schema_ready ? "true" : "false");
		hw_app_http_resp_set_json(resp, 200, out);
		resp_add_header(resp, "Cache-Control: no-store");
		resp_add_header(resp, "X-Content-Type-Options: nosniff");
		return 1;
	}

	if (strcmp(sub, "/health") == 0) {
		if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
			return resp_405(resp, "GET, HEAD");
		}
		char out[256];
		snprintf(out, sizeof(out), "{\"ok\":true,\"module\":\"roblox_creator\",\"schemaReady\":%s}\n",
		         st->schema_ready ? "true" : "false");
		hw_app_http_resp_set_json(resp, 200, out);
		resp_add_header(resp, "Cache-Control: no-store");
		resp_add_header(resp, "X-Content-Type-Options: nosniff");
		return 1;
	}

	if (strcmp(sub, "/dashboard") == 0) {
		if (strcmp(req->method, "GET") != 0) return resp_405(resp, "GET");
		return handle_dashboard(st, req, resp);
	}

	if (strcmp(sub, "/assets") == 0) {
		if (strcmp(req->method, "GET") == 0) return handle_list_assets(st, req, resp);
		if (strcmp(req->method, "POST") == 0) return handle_create_asset(st, req, resp);
		return resp_405(resp, "GET, POST");
	}

	if (strncmp(sub, "/assets/", 8) == 0) {
		int64_t asset_id = 0;
		if (!parse_i64_segment(sub + 8, &asset_id)) return resp_err(resp, 400, "invalid asset id");
		if (strcmp(req->method, "GET") == 0) return handle_get_asset(st, req, asset_id, resp);
		if (strcmp(req->method, "PATCH") == 0 || strcmp(req->method, "PUT") == 0) {
			return handle_patch_asset(st, req, asset_id, resp);
		}
		if (strcmp(req->method, "DELETE") == 0) return handle_delete_asset(st, req, asset_id, resp);
		return resp_405(resp, "GET, PATCH, PUT, DELETE");
	}

	if (strcmp(sub, "/experiences") == 0) {
		if (strcmp(req->method, "GET") == 0) return handle_list_experiences(st, req, resp);
		if (strcmp(req->method, "POST") == 0) return handle_create_experience(st, req, resp);
		return resp_405(resp, "GET, POST");
	}

	if (strcmp(sub, "/universes") == 0) {
		if (strcmp(req->method, "GET") == 0) return handle_list_experiences_kind(st, req, "universes", 1, resp);
		if (strcmp(req->method, "POST") == 0) return handle_create_experience(st, req, resp);
		return resp_405(resp, "GET, POST");
	}

	if (strcmp(sub, "/places") == 0) {
		if (strcmp(req->method, "GET") == 0) return handle_list_experiences_kind(st, req, "places", 1, resp);
		if (strcmp(req->method, "POST") == 0) return handle_create_experience(st, req, resp);
		return resp_405(resp, "GET, POST");
	}

	if (strncmp(sub, "/universes/", 11) == 0 || strncmp(sub, "/places/", 8) == 0 ||
	    strncmp(sub, "/experiences/", 13) == 0) {
		int is_univ = (strncmp(sub, "/universes/", 11) == 0);
		const char *rest = is_univ ? (sub + 11) : (strncmp(sub, "/places/", 8) == 0 ? (sub + 8) : (sub + 13));
		const char *slash = strchr(rest, '/');
		char pid_buf[32];
		size_t pid_len = slash ? (size_t)(slash - rest) : strlen(rest);
		if (pid_len == 0 || pid_len >= sizeof(pid_buf)) return resp_err(resp, 400, "invalid placeId");
		memcpy(pid_buf, rest, pid_len);
		pid_buf[pid_len] = '\0';
		int64_t place_id = 0;
		if (!parse_i64_segment(pid_buf, &place_id)) return resp_err(resp, 400, "invalid placeId");

		if (!slash) {
			if (strcmp(req->method, "GET") == 0) return handle_get_experience(st, req, place_id, resp);
			if (strcmp(req->method, "PATCH") == 0 || strcmp(req->method, "PUT") == 0) {
				return handle_patch_experience(st, req, place_id, resp);
			}
			if (strcmp(req->method, "DELETE") == 0) return handle_delete_experience(st, req, place_id, resp);
			return resp_405(resp, "GET, PATCH, PUT, DELETE");
		}
		if (is_univ &&
		    (strcmp(slash, "/standard-datastores") == 0 ||
		     strncmp(slash, "/standard-datastores/", 21) == 0)) {
			return handle_oc_std_datastores(st, req, place_id, slash, resp);
		}
		if (is_univ && strncmp(slash, "/ordered-datastores/", 20) == 0) {
			return handle_oc_ord_datastores(st, req, place_id, slash, resp);
		}
		if (is_univ && strncmp(slash, "/messaging-service/topics/", 26) == 0) {
			return handle_oc_messaging(st, req, place_id, slash + 26, resp);
		}
		if (strcmp(slash, "/versions") == 0) {
			return handle_oc_place_versions(st, req, place_id, 0, resp);
		}
		if (strncmp(slash, "/versions/", 10) == 0) {
			int64_t ver_num = 0;
			if (!parse_i64_segment(slash + 10, &ver_num)) return resp_err(resp, 400, "invalid versionNumber");
			return handle_oc_place_ver_get(st, req, place_id, ver_num, resp);
		}
		if (strcmp(slash, "/publish") == 0) {
			return handle_oc_place_versions(st, req, place_id, 1, resp);
		}
		if (is_univ && strcmp(slash, "/places") == 0) {
			if (strcmp(req->method, "GET") == 0) return handle_universe_places(st, req, place_id, resp);
			return resp_405(resp, "GET");
		}
		if (is_univ && strncmp(slash, "/places/", 8) == 0) {
			const char *prest = slash + 8;
			const char *pslash = strchr(prest, '/');
			char sub_pid_buf[32];
			size_t sub_pid_len = pslash ? (size_t)(pslash - prest) : strlen(prest);
			if (sub_pid_len == 0 || sub_pid_len >= sizeof(sub_pid_buf)) return resp_err(resp, 400, "invalid placeId");
			memcpy(sub_pid_buf, prest, sub_pid_len);
			sub_pid_buf[sub_pid_len] = '\0';
			int64_t sub_place_id = 0;
			if (!parse_i64_segment(sub_pid_buf, &sub_place_id)) return resp_err(resp, 400, "invalid placeId");
			if (!pslash) {
				if (strcmp(req->method, "GET") == 0) return handle_get_experience(st, req, sub_place_id, resp);
				if (strcmp(req->method, "PATCH") == 0 || strcmp(req->method, "PUT") == 0) {
					return handle_patch_experience(st, req, sub_place_id, resp);
				}
				if (strcmp(req->method, "DELETE") == 0) {
					return handle_delete_experience(st, req, sub_place_id, resp);
				}
				return resp_405(resp, "GET, PATCH, PUT, DELETE");
			}
			if (strcmp(pslash, "/upload") == 0) {
				if (strcmp(req->method, "POST") == 0 || strcmp(req->method, "PUT") == 0) {
					return handle_upload_experience(st, req, sub_place_id, resp);
				}
				return resp_405(resp, "POST, PUT");
			}
			if (strcmp(pslash, "/versions") == 0) {
				return handle_oc_place_versions(st, req, sub_place_id, 0, resp);
			}
			if (strncmp(pslash, "/versions/", 10) == 0) {
				int64_t ver_num = 0;
				if (!parse_i64_segment(pslash + 10, &ver_num)) return resp_err(resp, 400, "invalid versionNumber");
				return handle_oc_place_ver_get(st, req, sub_place_id, ver_num, resp);
			}
			if (strcmp(pslash, "/publish") == 0) {
				return handle_oc_place_versions(st, req, sub_place_id, 1, resp);
			}
			if (strcmp(pslash, "/configuration") == 0) {
				if (strcmp(req->method, "GET") == 0) {
					return handle_get_experience_config(st, req, sub_place_id, resp);
				}
				if (strcmp(req->method, "PATCH") == 0 || strcmp(req->method, "PUT") == 0) {
					return handle_patch_experience(st, req, sub_place_id, resp);
				}
				return resp_405(resp, "GET, PATCH, PUT");
			}
			return resp_err(resp, 404, "not found");
		}
		if (strcmp(slash, "/configuration") == 0) {
			if (strcmp(req->method, "GET") == 0) return handle_get_experience_config(st, req, place_id, resp);
			if (strcmp(req->method, "PATCH") == 0 || strcmp(req->method, "PUT") == 0) {
				return handle_patch_experience(st, req, place_id, resp);
			}
			return resp_405(resp, "GET, PATCH, PUT");
		}
		if (strcmp(slash, "/activate") == 0) {
			if (strcmp(req->method, "POST") == 0) return handle_experience_set_active(st, req, place_id, 1, resp);
			return resp_405(resp, "POST");
		}
		if (strcmp(slash, "/deactivate") == 0) {
			if (strcmp(req->method, "POST") == 0) return handle_experience_set_active(st, req, place_id, 0, resp);
			return resp_405(resp, "POST");
		}
		if (strcmp(slash, "/upload") == 0) {
			if (strcmp(req->method, "POST") == 0 || strcmp(req->method, "PUT") == 0) {
				return handle_upload_experience(st, req, place_id, resp);
			}
			return resp_405(resp, "POST, PUT");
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
		int m_rc = handle_experience_monetize(st, req, place_id, kind, item_id, resp);
		if (m_rc == 0) return resp_err(resp, 404, "not found");
		return m_rc;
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

	size_t ulen = strlen(st->uploads_dir);
	while (ulen > 1 && st->uploads_dir[ulen - 1] == '/') st->uploads_dir[--ulen] = '\0';
	size_t plen = strlen(st->places_dir);
	while (plen > 1 && st->places_dir[plen - 1] == '/') st->places_dir[--plen] = '\0';

	if (pthread_mutex_init(&st->oc_mu, NULL) == 0) {
		st->oc_mu_ready = 1;
	}
	if (st->pg) {
		char serr[256] = "";
		if (creator_init_schema(st, serr, sizeof(serr)) != 0) {
			HW_WARN("roblox_creator", "schema init failed (continuing degraded): %s", serr);
		}
	}
	return st;
}

static void creator_destroy(void *state) {
	creator_state *st = (creator_state *)state;
	if (!st) return;
	if (st->oc_mu_ready) {
		pthread_mutex_destroy(&st->oc_mu);
		st->oc_mu_ready = 0;
	}
	for (size_t i = 0; i < st->std_count; i++) {
		for (size_t v = 0; v < st->std_entries[i].ver_count; v++) {
			free(st->std_entries[i].versions[v].value);
		}
	}
	free(st->std_entries);
	free(st->ord_entries);
	free(st->place_vers);
	free(st);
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
