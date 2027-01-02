/*
 * src/apps/roblox_toolbox.c - Pure C11 Roblox Toolbox API and searchable ClientToolbox UI.
 *
 * Backed by the Postgres `roblox_toolbox_items` table populated by `holywisp roblox-seed`.
 * Routes:
 *   GET /toolbox-service/v1/marketplace/:assetTypeId
 *   GET /toolbox-service/v1/creations/:assetTypeId
 *   GET /toolbox-service/v1/inventory/user/:userId/:assetTypeId
 *   GET /toolbox-service/v1/inventory/group/:groupId/:assetTypeId
 *   GET /toolbox-service/v1/recent/user/:userId/:assetTypeId
 *   GET/POST /toolbox-service/v1/items/details?assetIds=...
 *   GET /toolbox-service/v1/items/:id
 *   GET /toolbox-service/v1/voting/assets/:id/votes
 *   POST/DELETE /toolbox-service/v1/voting/assets/:id/vote
 *   GET /toolbox-service/v1/search/items/details
 *   GET /toolbox-service/v1/search/marketplace
 *   GET /toolbox-service/v1/asset-categories
 *   GET /toolbox-service/v1/categories
 *   GET /toolbox-service/v2/assets:search
 *   GET /toolbox-service/v2/assets/:id
 *   GET /creator-store-api/v1/search?query=...
 *   GET /creator-store-api/v1/assets:search?query=...
 *   GET/POST /creator-store-api/v1/assets?assetIds=...
 *   GET/POST /creator-store-api/v1/assets:batchGet?assetIds=...
 *   GET /creator-store-api/v1/assets/:id
 *   GET /creator-store-api/v1/assets/:id/details
 *   GET /creator-store-api/v1/creator-store-assets/:id
 *   GET /creator-store-api/v1/creator-store-assets/:id/details
 *   GET /creator-inventory-api/v1/-/creator-inventory-items
 *   GET /ide/ClientToolbox.aspx
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "roblox_toolbox.h"

#include "holywisp/buf.h"
#include "holywisp/log.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define TB_DEFAULT_LIMIT 30
#define TB_MAX_LIMIT     100
#define TB_HTML_PAGE     24
#define TB_MAX_IDS       100

typedef struct toolbox_state {
	hw_app_pg_pool *pg;
	int schema_ready;
} toolbox_state;

// ---- Buffer and escaping helpers --------------------------------------------------------------

static int buf_puts(hw_buf *b, const char *s) {
	if (!s || !*s) return 0;
	return hw_buf_append(b, s, strlen(s));
}

static int buf_putc(hw_buf *b, char c) {
	return hw_buf_append_u8(b, (uint8_t)c);
}

static int buf_fmt(hw_buf *b, const char *fmt, ...) {
	char tmp[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n < 0) return -1;
	if ((size_t)n < sizeof(tmp)) return hw_buf_append(b, tmp, (size_t)n);
	char *dyn = malloc((size_t)n + 1u);
	if (!dyn) return -1;
	va_start(ap, fmt);
	int m = vsnprintf(dyn, (size_t)n + 1u, fmt, ap);
	va_end(ap);
	int rc = (m >= 0) ? hw_buf_append(b, dyn, (size_t)m) : -1;
	free(dyn);
	return rc;
}

static int buf_json_str(hw_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	if (buf_putc(b, '"') != 0) return -1;
	const unsigned char *p = (const unsigned char *)(s ? s : "");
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
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', (char)c};
			if (hw_buf_append(b, esc, 2) != 0) return -1;
		} else if (c == '\b') {
			if (hw_buf_append(b, "\\b", 2) != 0) return -1;
		} else if (c == '\f') {
			if (hw_buf_append(b, "\\f", 2) != 0) return -1;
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
	return buf_putc(b, '"');
}

static int buf_html_esc(hw_buf *b, const char *s) {
	const unsigned char *p = (const unsigned char *)(s ? s : "");
	while (*p) {
		const unsigned char *run = p;
		while (*p) {
			unsigned char c = *p;
			if (c == '&' || c == '<' || c == '>' || c == '"' || c == '\'') break;
			p++;
		}
		if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
		if (!*p) break;
		switch (*p++) {
		case '&':
			if (hw_buf_append(b, "&amp;", 5) != 0) return -1;
			break;
		case '<':
			if (hw_buf_append(b, "&lt;", 4) != 0) return -1;
			break;
		case '>':
			if (hw_buf_append(b, "&gt;", 4) != 0) return -1;
			break;
		case '"':
			if (hw_buf_append(b, "&quot;", 6) != 0) return -1;
			break;
		case '\'':
			if (hw_buf_append(b, "&#39;", 5) != 0) return -1;
			break;
		default:
			break;
		}
	}
	return 0;
}

static int buf_url_esc(hw_buf *b, const char *s) {
	static const unsigned char SAFE[256] = {
	    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
	    ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1,
	    ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1,
	    ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1, ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1,
	    ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1,
	    ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1,
	    ['y'] = 1, ['z'] = 1, ['-'] = 1, ['_'] = 1, ['.'] = 1, ['~'] = 1,
	};
	static const char hex[] = "0123456789ABCDEF";
	const unsigned char *p = (const unsigned char *)(s ? s : "");
	while (*p) {
		const unsigned char *run = p;
		while (*p && SAFE[*p]) p++;
		if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
		if (!*p) break;
		unsigned char c = *p++;
		if (c == ' ') {
			if (buf_putc(b, '+') != 0) return -1;
		} else {
			char enc[3] = {'%', hex[(c >> 4) & 0xFu], hex[c & 0xFu]};
			if (hw_buf_append(b, enc, 3) != 0) return -1;
		}
	}
	return 0;
}

// ---- Query & HTTP response helpers ------------------------------------------------------------

static void add_extra_header(hw_app_http_resp *resp, const char *line) {
	if (!resp || !line || resp->extra_header_count >= HW_APP_MAX_HEADERS) return;
	snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
}

static int send_buf(hw_app_http_resp *resp, int status, const char *ct, const hw_buf *b, int is_head) {
	resp->status = status;
	snprintf(resp->content_type, sizeof(resp->content_type), "%s", ct);
	add_extra_header(resp, "Cache-Control: no-store");
	add_extra_header(resp, "X-Content-Type-Options: nosniff");
	if (ct && strstr(ct, "application/json") != NULL) {
		add_extra_header(resp, "Access-Control-Allow-Origin: *");
	}
	size_t n = hw_buf_avail(b);
	if (is_head) {
		char cl[48];
		snprintf(cl, sizeof(cl), "Content-Length: %zu", n);
		add_extra_header(resp, cl);
		resp->body = NULL;
		resp->body_len = 0;
		return 0;
	}
	uint8_t *copy = malloc(n > 0 ? n : 1u);
	if (!copy) return -1;
	if (n > 0) memcpy(copy, hw_buf_head(b), n);
	resp->body = copy;
	resp->body_len = n;
	return 0;
}

static int send_options_ok(hw_app_http_resp *resp) {
	resp->status = 204;
	memcpy(resp->content_type, "text/plain; charset=utf-8", sizeof("text/plain; charset=utf-8"));
	add_extra_header(resp, "Access-Control-Allow-Origin: *");
	add_extra_header(resp, "Access-Control-Allow-Methods: GET, POST, DELETE, HEAD, OPTIONS");
	add_extra_header(resp, "Access-Control-Allow-Headers: Content-Type, Authorization, X-CSRF-TOKEN");
	add_extra_header(resp, "Access-Control-Max-Age: 600");
	resp->body = NULL;
	resp->body_len = 0;
	return 0;
}

static int send_json_err(hw_app_http_resp *resp, int status, const char *msg) {
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"error\":") != 0 || buf_json_str(&b, msg ? msg : "error") != 0 || buf_putc(&b, '}') != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = send_buf(resp, status, "application/json; charset=utf-8", &b, 0);
	hw_buf_free(&b);
	return rc;
}

static int hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static int query_param(const char *query, const char *key, char *out, size_t cap) {
	if (!query || !*query || !key || !*key || !out || cap == 0) return 0;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
		const char *eq = memchr(p, '=', seg_len);
		size_t name_len = eq ? (size_t)(eq - p) : seg_len;
		if (name_len == klen && strncasecmp(p, key, klen) == 0) {
			const char *val = eq ? (eq + 1) : (p + seg_len);
			size_t vlen = eq ? (seg_len - name_len - 1u) : 0u;
			size_t o = 0;
			for (size_t i = 0; i < vlen && o + 1 < cap; i++) {
				char c = val[i];
				if (c == '+') {
					out[o++] = ' ';
				} else if (c == '%' && i + 2 < vlen) {
					int h1 = hex_val(val[i + 1]);
					int h2 = hex_val(val[i + 2]);
					if (h1 >= 0 && h2 >= 0) {
						unsigned char decoded = (unsigned char)((h1 << 4) | h2);
						if (decoded != '\0') out[o++] = (char)decoded;
						i += 2;
					} else {
						out[o++] = c;
					}
				} else {
					out[o++] = c;
				}
			}
			out[o] = '\0';
			return 1;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

static int parse_i64(const char *s, int64_t *out) {
	if (!s || !*s) return -1;
	errno = 0;
	char *end = NULL;
	long long v = strtoll(s, &end, 10);
	if (errno != 0 || !end || *end != '\0') return -1;
	*out = (int64_t)v;
	return 0;
}

static int query_param_bool(const char *query, const char *key) {
	char v[16] = "";
	if (query_param(query, key, v, sizeof(v)) != 1 || !v[0]) return 0;
	return (strcasecmp(v, "true") == 0 || strcmp(v, "1") == 0 || strcasecmp(v, "yes") == 0);
}

static void trim_ascii_inplace(char *s) {
	if (!s || !*s) return;
	char *p = s;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	size_t len = strlen(p);
	while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t' || p[len - 1] == '\r' || p[len - 1] == '\n')) len--;
	if (p != s && len > 0) memmove(s, p, len);
	s[len] = '\0';
}

static int str_icontains(const char *hay, const char *needle) {
	if (!needle || !*needle) return 1;
	if (!hay || !*hay) return 0;
	size_t nlen = strlen(needle);
	unsigned char n0 = (unsigned char)needle[0];
	unsigned char nl = (n0 >= 'A' && n0 <= 'Z') ? (unsigned char)(n0 + 32) : n0;
	for (const char *p = hay; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
		if (c == nl && strncasecmp(p, needle, nlen) == 0) return 1;
	}
	return 0;
}

static const char *strip_category_prefix(const char *seg) {
	if (!seg) return "";
	static const struct {
		const char *s;
		size_t len;
	} PREFIXES[] = {
	    {"Marketplace", 11}, {"Free", 4}, {"Group", 5}, {"Recent", 6}, {"My", 2},
	};
	for (size_t i = 0; i < sizeof(PREFIXES) / sizeof(PREFIXES[0]); i++) {
		size_t plen = PREFIXES[i].len;
		if (strncasecmp(seg, PREFIXES[i].s, plen) == 0 && seg[plen] != '\0') {
			return seg + plen;
		}
	}
	return seg;
}

static int is_accessory_category_name(const char *seg) {
	const char *base = strip_category_prefix(seg);
	return (strcasecmp(base, "Accessory") == 0 || strcasecmp(base, "Accessories") == 0);
}

static int parse_asset_type_segment(const char *seg, int *out) {
	if (!seg || !*seg || !out) return -1;
	int64_t tid = 0;
	if (parse_i64(seg, &tid) == 0) {
		if (tid <= 0 || tid > 1000) return -1;
		*out = (int)tid;
		return 0;
	}
	const char *base = strip_category_prefix(seg);
	static const struct {
		const char *name;
		int id;
	} MAP[] = {
	    {"Image", 1},          {"Images", 1},        {"TShirt", 2},          {"Audio", 3},
	    {"Mesh", 4},           {"Lua", 5},           {"Hat", 8},             {"Accessory", 8},
	    {"Accessories", 8},    {"Place", 9},         {"Places", 9},          {"Model", 10},
	    {"Models", 10},        {"Shirt", 11},        {"Pants", 12},          {"Decal", 13},
	    {"Decals", 13},        {"Head", 17},         {"Face", 18},           {"Gear", 19},
	    {"Animation", 24},     {"Animations", 24},   {"Package", 32},        {"Packages", 32},
	    {"Plugin", 38},        {"Plugins", 38},      {"MeshPart", 40},       {"Meshes", 40},
	    {"HairAccessory", 41}, {"FaceAccessory", 42}, {"NeckAccessory", 43}, {"ShoulderAccessory", 44},
	    {"FrontAccessory", 45}, {"BackAccessory", 46}, {"WaistAccessory", 47}, {"EmoteAnimation", 61},
	    {"Video", 62},         {"Videos", 62},       {"TexturePack", 63},    {"FontFamily", 73},
	    {"Font", 73},          {"Fonts", 73},        {"DynamicHead", 79},
	};
	for (size_t i = 0; i < sizeof(MAP) / sizeof(MAP[0]); i++) {
		if (strcasecmp(base, MAP[i].name) == 0) {
			*out = MAP[i].id;
			return 0;
		}
	}
	return -1;
}

// Adds numeric or named asset types (comma-separated, e.g. "Model,Audio" or "8,41") to out[], deduplicated.
static size_t parse_type_list_dedup(const char *csv, int64_t *out, size_t count, size_t max_ids) {
	if (!csv || !*csv || !out || max_ids == 0) return count;
	const char *p = csv;
	while (*p && count < max_ids) {
		while (*p == ',' || *p == ' ' || *p == '\t') p++;
		if (!*p) break;
		const char *comma = strchr(p, ',');
		size_t len = comma ? (size_t)(comma - p) : strlen(p);
		while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
		if (len > 0 && len < 48) {
			char tok[48];
			memcpy(tok, p, len);
			tok[len] = '\0';
			if (is_accessory_category_name(tok)) {
				static const int64_t ACC_TYPES[] = {8, 41, 42, 43, 44, 45, 46, 47};
				for (size_t a = 0; a < sizeof(ACC_TYPES) / sizeof(ACC_TYPES[0]) && count < max_ids; a++) {
					int dup = 0;
					for (size_t j = 0; j < count; j++) {
						if (out[j] == ACC_TYPES[a]) {
							dup = 1;
							break;
						}
					}
					if (!dup) out[count++] = ACC_TYPES[a];
				}
			} else {
				int tid = 0;
				if (parse_asset_type_segment(tok, &tid) == 0) {
					int dup = 0;
					for (size_t j = 0; j < count; j++) {
						if (out[j] == (int64_t)tid) {
							dup = 1;
							break;
						}
					}
					if (!dup) out[count++] = (int64_t)tid;
				}
			}
		}
		if (!comma) break;
		p = comma + 1;
	}
	return count;
}

static size_t parse_id_csv_dedup_into(const char *csv, int64_t *out, size_t count, size_t max_ids) {
	if (!csv || !*csv || !out || max_ids == 0) return count;
	const char *p = csv;
	while (*p && count < max_ids) {
		while (*p == ',' || *p == ' ' || *p == '\t') p++;
		if (!*p) break;
		const char *comma = strchr(p, ',');
		size_t len = comma ? (size_t)(comma - p) : strlen(p);
		while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
		if (len > 0 && len < 32) {
			char tok[32];
			memcpy(tok, p, len);
			tok[len] = '\0';
			int64_t v = 0;
			if (parse_i64(tok, &v) == 0 && v > 0) {
				int dup = 0;
				for (size_t i = 0; i < count; i++) {
					if (out[i] == v) {
						dup = 1;
						break;
					}
				}
				if (!dup) out[count++] = v;
			}
		}
		if (!comma) break;
		p = comma + 1;
	}
	return count;
}

// Collects numeric IDs across both comma-separated (`key=1,2`) and repeated (`key=1&key=2`) query parameters.
static size_t query_param_ids_dedup(const char *query, const char *key, int64_t *out, size_t max_ids) {
	if (!query || !*query || !key || !*key || !out || max_ids == 0) return 0;
	size_t klen = strlen(key);
	size_t count = 0;
	const char *p = query;
	while (*p && count < max_ids) {
		const char *amp = strchr(p, '&');
		size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
		const char *eq = memchr(p, '=', seg_len);
		size_t name_len = eq ? (size_t)(eq - p) : seg_len;
		if (name_len == klen && strncasecmp(p, key, klen) == 0 && eq) {
			const char *val = eq + 1;
			size_t vlen = seg_len - name_len - 1u;
			char dec[2048];
			size_t o = 0;
			for (size_t i = 0; i < vlen && o + 1 < sizeof(dec); i++) {
				char c = val[i];
				if (c == '+') {
					dec[o++] = ' ';
				} else if (c == '%' && i + 2 < vlen) {
					int h1 = hex_val(val[i + 1]);
					int h2 = hex_val(val[i + 2]);
					if (h1 >= 0 && h2 >= 0) {
						unsigned char decoded = (unsigned char)((h1 << 4) | h2);
						if (decoded != '\0') dec[o++] = (char)decoded;
						i += 2;
					} else {
						dec[o++] = c;
					}
				} else {
					dec[o++] = c;
				}
			}
			dec[o] = '\0';
			count = parse_id_csv_dedup_into(dec, out, count, max_ids);
		}
		if (!amp) break;
		p = amp + 1;
	}
	return count;
}

// Extracts positive integer IDs from a JSON body containing `"assetIds":[...]` or `"ids":[...]`.
static size_t parse_json_body_ids_dedup(const uint8_t *body, size_t body_len, int64_t *out, size_t max_ids) {
	if (!body || body_len == 0 || !out || max_ids == 0) return 0;
	size_t cap = body_len < 8191u ? body_len : 8191u;
	char buf[8192];
	memcpy(buf, body, cap);
	buf[cap] = '\0';
	const char *p = strstr(buf, "\"assetIds\"");
	if (!p) p = strstr(buf, "\"ids\"");
	if (!p) p = buf;
	const char *lb = strchr(p, '[');
	if (!lb) return 0;
	const char *rb = strchr(lb + 1, ']');
	size_t alen = rb ? (size_t)(rb - (lb + 1)) : strlen(lb + 1);
	size_t count = 0;
	const char *cur = lb + 1;
	const char *end = cur + alen;
	while (cur < end && count < max_ids) {
		while (cur < end && (*cur == ' ' || *cur == '\t' || *cur == '\r' || *cur == '\n' || *cur == ',' || *cur == '"')) {
			cur++;
		}
		if (cur >= end) break;
		if (!isdigit((unsigned char)*cur)) {
			while (cur < end && *cur != ',') cur++;
			continue;
		}
		const char *num_start = cur;
		while (cur < end && isdigit((unsigned char)*cur)) cur++;
		size_t nlen = (size_t)(cur - num_start);
		// Skip tokens with trailing non-delimiter garbage (e.g. "123abc").
		if (cur < end && *cur != ',' && *cur != '"' && *cur != ' ' && *cur != '\t' && *cur != '\r' && *cur != '\n') {
			while (cur < end && *cur != ',') cur++;
			continue;
		}
		if (nlen > 0 && nlen < 24) {
			char tok[24];
			memcpy(tok, num_start, nlen);
			tok[nlen] = '\0';
			int64_t v = 0;
			if (parse_i64(tok, &v) == 0 && v > 0) {
				int dup = 0;
				for (size_t i = 0; i < count; i++) {
					if (out[i] == v) {
						dup = 1;
						break;
					}
				}
				if (!dup) out[count++] = v;
			}
		}
	}
	return count;
}

// ---- Seeded fallback items (ensures non-empty metadata for core assets like 1818) -------------

typedef struct tb_seeded_item {
	int64_t asset_id;
	int asset_type_id;
	const char *asset_type;
	const char *name;
	const char *description;
	int64_t creator_id;
	const char *creator_name;
	int creator_type; // 1=User, 2=Group
	int creator_verified;
	int is_endorsed;
	int64_t vote_up;
	int64_t vote_down;
	int64_t price;
	const char *thumbnail_url;
} tb_seeded_item;

static const tb_seeded_item TB_SEEDED_ITEMS[] = {
    {1818, 9, "Place", "Classic: Crossroads", "The classic Crossroads arena preserved on holyWisp RCC.", 1, "Roblox", 1,
     1, 1, 215000, 14200, 0, "/roblox/thumbnails/GameIcon/1818?size=150x150"},
    {189707, 9, "Place", "Natural Disaster Survival", "Survive classic disasters on the island.", 80254,
     "Stickmasterluke", 1, 1, 1, 842000, 61000, 0, "/roblox/thumbnails/GameIcon/189707?size=150x150"},
    {95206881, 9, "Place", "Baseplate", "Standard Roblox Studio baseplate template.", 1, "Roblox", 1, 1, 1, 120000,
     3500, 0, "/roblox/thumbnails/GameIcon/95206881?size=150x150"},
    {6560363541LL, 9, "Place", "Classic Baseplate", "Classic studded Roblox Studio baseplate template.", 1, "Roblox", 1,
     1, 1, 95000, 2100, 0, "/roblox/thumbnails/GameIcon/6560363541?size=150x150"},
    {1028606, 8, "Hat", "Red Baseball Cap", "A classic Roblox baseball cap.", 1, "Roblox", 1, 1, 1, 145000, 4200, 50,
     "/roblox/thumbnails/Asset/1028606?size=150x150"},
    {63690008, 41, "HairAccessory", "Pal Hair", "Classic blue pal hair.", 1, "Roblox", 1, 1, 1, 820000, 19000, 0,
     "/roblox/thumbnails/Asset/63690008?size=150x150"},
    {1029025, 8, "Hat", "Classic ROBLOX Fedora", "Iconic black fedora with red band.", 1, "Roblox", 1, 1, 1, 390000,
     8100, 2500, "/roblox/thumbnails/Asset/1029025?size=150x150"},
    {1365767, 8, "Hat", "Valkyrie Helm", "Winged helm of classic Roblox lore.", 1, "Roblox", 1, 1, 1, 610000, 11000,
     50000, "/roblox/thumbnails/Asset/1365767?size=150x150"},
    {47433, 10, "Model", "Classic Linked Sword", "Classic Roblox linked sword gear model.", 1, "Roblox", 1, 1, 1,
     185000, 4100, 0, "/roblox/thumbnails/Asset/47433?size=150x150"},
    {1848354536, 3, "Audio", "Relaxed Scene", "Ambient Creator Store background music track.", 1, "Roblox", 1, 1, 1,
     92000, 1800, 0, "/roblox/thumbnails/Asset/1848354536?size=150x150"},
    {1290065, 13, "Decal", "Classic Stud Texture", "Classic Roblox stud surface decal.", 1, "Roblox", 1, 1, 1, 74000,
     1200, 0, "/roblox/thumbnails/Asset/1290065?size=150x150"},
};

static int calc_up_vote_percent(int64_t up, int64_t down) {
	if (up <= 0) return 0;
	if (down < 0) down = 0;
	double total = (double)up + (double)down;
	if (total <= 0.0) return 0;
	int pct = (int)(((double)up * 100.0) / total);
	if (pct < 0) return 0;
	if (pct > 100) return 100;
	return pct;
}

static int seeded_item_matches(const tb_seeded_item *it, const int64_t *type_ids, size_t type_id_count,
                               const int64_t *excl_ids, size_t excl_count, const char *kw, int verified_only,
                               int endorsed_only, int free_only, int64_t min_price, int64_t max_price,
                               const char *creator_name, int64_t creator_id, const char *creator_type_norm) {
	if (!it) return 0;
	for (size_t i = 0; i < excl_count; i++) {
		if (excl_ids[i] == it->asset_id) return 0;
	}
	if (type_id_count > 0) {
		int ok = 0;
		for (size_t i = 0; i < type_id_count; i++) {
			if (type_ids[i] == it->asset_type_id) {
				ok = 1;
				break;
			}
		}
		if (!ok) return 0;
	}
	if (kw && *kw && !str_icontains(it->name, kw) && !str_icontains(it->description, kw)) return 0;
	if (verified_only && !it->creator_verified) return 0;
	if (endorsed_only && !it->is_endorsed) return 0;
	if (free_only && it->price > 0) return 0;
	if (min_price > 0 && it->price < min_price) return 0;
	if (max_price >= 0 && it->price > max_price) return 0;
	if (creator_name && *creator_name && strcasecmp(it->creator_name, creator_name) != 0) return 0;
	if (creator_id > 0 && it->creator_id != creator_id) return 0;
	if (creator_type_norm) {
		const char *it_ct = (it->creator_type == 2) ? "group" : "user";
		if (strcasecmp(it_ct, creator_type_norm) != 0) return 0;
	}
	return 1;
}

static void sort_seeded_items(const tb_seeded_item **arr, size_t n, const char *order_sql) {
	if (!arr || n < 2 || !order_sql) return;
	int asc = (strstr(order_sql, " ASC") != NULL);
	int by_net = (strstr(order_sql, "vote_up - vote_down") != NULL);
	int by_name = (strstr(order_sql, "lower(name)") != NULL);
	for (size_t i = 1; i < n; i++) {
		const tb_seeded_item *key = arr[i];
		int64_t kv = by_net ? (key->vote_up - key->vote_down) : key->vote_up;
		size_t j = i;
		while (j > 0) {
			const tb_seeded_item *prev = arr[j - 1];
			int swap = 0;
			if (by_name) {
				int cmp = strcasecmp(prev->name, key->name);
				swap = asc ? (cmp > 0 || (cmp == 0 && prev->asset_id > key->asset_id))
				           : (cmp < 0 || (cmp == 0 && prev->asset_id < key->asset_id));
			} else {
				int64_t pv = by_net ? (prev->vote_up - prev->vote_down) : prev->vote_up;
				swap = asc ? (pv > kv || (pv == kv && prev->asset_id > key->asset_id))
				           : (pv < kv || (pv == kv && prev->asset_id < key->asset_id));
			}
			if (!swap) break;
			arr[j] = prev;
			j--;
		}
		arr[j] = key;
	}
}

static const tb_seeded_item *find_seeded_item(int64_t asset_id) {
	for (size_t i = 0; i < sizeof(TB_SEEDED_ITEMS) / sizeof(TB_SEEDED_ITEMS[0]); i++) {
		if (TB_SEEDED_ITEMS[i].asset_id == asset_id) return &TB_SEEDED_ITEMS[i];
	}
	return NULL;
}

static int append_seeded_item_json(hw_buf *b, const tb_seeded_item *it) {
	if (!it) return -1;
	int64_t up = it->vote_up > 0 ? it->vote_up : 0;
	int64_t down = it->vote_down > 0 ? it->vote_down : 0;
	int64_t total_votes = (up <= INT64_MAX - down) ? (up + down) : INT64_MAX;
	int up_pct = (total_votes > 0) ? calc_up_vote_percent(up, down) : 100;
	const char *ver = it->creator_verified ? "true" : "false";
	const char *end = it->is_endorsed ? "true" : "false";
	if (buf_fmt(b, "{\"asset\":{\"id\":%" PRId64 ",\"name\":", it->asset_id) != 0 || buf_json_str(b, it->name) != 0 ||
	    buf_fmt(b, ",\"typeId\":%d,\"assetTypeId\":%d,\"assetType\":", it->asset_type_id, it->asset_type_id) != 0 ||
	    buf_json_str(b, it->asset_type) != 0 || buf_puts(b, ",\"typeName\":") != 0 ||
	    buf_json_str(b, it->asset_type) != 0 || buf_puts(b, ",\"isEndorsed\":") != 0 || buf_puts(b, end) != 0 ||
	    buf_puts(b, ",\"description\":") != 0 || buf_json_str(b, it->description) != 0 ||
	    buf_puts(b, ",\"createdUtc\":\"2010-01-01T00:00:00Z\",\"updatedUtc\":\"2026-12-29T00:00:00Z\"},"
	                "\"creator\":{\"id\":") != 0 ||
	    buf_fmt(b, "%" PRId64 ",\"name\":", it->creator_id) != 0 || buf_json_str(b, it->creator_name) != 0 ||
	    buf_fmt(b, ",\"type\":%d,\"isVerifiedCreator\":%s,\"hasVerifiedBadge\":%s},", it->creator_type, ver, ver) !=
	        0 ||
	    buf_fmt(b,
	            "\"voting\":{\"showVotes\":true,\"upVotes\":%" PRId64 ",\"downVotes\":%" PRId64
	            ",\"canVote\":false,\"userVote\":null,\"hasVoted\":false,\"voteCount\":%" PRId64
	            ",\"upVotePercent\":%d},",
	            it->vote_up, it->vote_down, total_votes, up_pct) != 0 ||
	    buf_fmt(b,
	            "\"fiatProduct\":{\"purchasable\":%s,\"price\":{\"quantity\":{\"significand\":%" PRId64
	            ",\"exponent\":0}}},\"isFree\":%s,\"hasScripts\":false,\"scriptCount\":0,"
	            "\"assetGenres\":[\"All\"],\"previewAssets\":{\"imagePreviewAssets\":[],"
	            "\"videoPreviewAssets\":[]},\"thumbnailUrl\":",
	            it->price > 0 ? "true" : "false", it->price, it->price > 0 ? "false" : "true") != 0 ||
	    buf_json_str(b, it->thumbnail_url) != 0 || buf_putc(b, '}') != 0) {
		return -1;
	}
	return 0;
}

// ---- Postgres helpers -------------------------------------------------------------------------

static void pg_result_clear(hw_app_pg_result *res) {
	if (!res) return;
	if (res->rows) {
		for (size_t r = 0; r < res->row_count; r++) {
			if (res->rows[r].cols) {
				for (size_t c = 0; c < res->rows[r].col_count; c++) free(res->rows[r].cols[c]);
				free(res->rows[r].cols);
			}
		}
		free(res->rows);
	}
	res->rows = NULL;
	res->row_count = 0;
	res->col_count = 0;
}

static int pg_exec(hw_app_pg_pool *pg, const char *sql, int nparams, const char *const *params, hw_app_pg_result *out) {
	if (!pg || !pg->ops || !pg->ops->exec_params) return -1;
	return pg->ops->exec_params(pg->impl, sql, nparams, params, out);
}

static int toolbox_init_schema(toolbox_state *st) {
	if (!st || !st->pg) return 0;
	static const char *const STMTS[] = {
	    "CREATE TABLE IF NOT EXISTS roblox_toolbox_items ("
	    "asset_id BIGINT PRIMARY KEY,"
	    "asset_type_id INTEGER NOT NULL,"
	    "asset_type TEXT NOT NULL,"
	    "name TEXT NOT NULL,"
	    "description TEXT NOT NULL DEFAULT '',"
	    "creator_id BIGINT NOT NULL DEFAULT 1,"
	    "creator_name TEXT NOT NULL DEFAULT 'Roblox',"
	    "creator_type TEXT NOT NULL DEFAULT 'User',"
	    "creator_verified BOOLEAN NOT NULL DEFAULT FALSE,"
	    "is_endorsed BOOLEAN NOT NULL DEFAULT FALSE,"
	    "vote_up BIGINT NOT NULL DEFAULT 0,"
	    "vote_down BIGINT NOT NULL DEFAULT 0,"
	    "thumbnail_url TEXT NOT NULL DEFAULT '',"
	    "tags TEXT[] NOT NULL DEFAULT '{}',"
	    "raw_json JSONB NOT NULL DEFAULT '{}'::jsonb,"
	    "fetched_at TIMESTAMPTZ NOT NULL DEFAULT NOW()"
	    ");",
	    "CREATE INDEX IF NOT EXISTS idx_roblox_toolbox_items_fts "
	    "ON roblox_toolbox_items USING GIN (to_tsvector('english', name || ' ' || description));",
	    "CREATE INDEX IF NOT EXISTS idx_roblox_toolbox_items_type_votes "
	    "ON roblox_toolbox_items (asset_type_id, vote_up DESC);",
	};
	for (size_t i = 0; i < sizeof(STMTS) / sizeof(STMTS[0]); i++) {
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (pg_exec(st->pg, STMTS[i], 0, NULL, &res) != 0) {
			HW_WARN("roblox_toolbox", "schema init stmt %zu failed: %s", i, res.err);
			pg_result_clear(&res);
			return -1;
		}
		pg_result_clear(&res);
	}
	st->schema_ready = 1;
	return 0;
}

// ---- Item JSON serialization ------------------------------------------------------------------

// Column order for SELECT_TB_COLS:
// 0:asset_id 1:asset_type_id 2:asset_type 3:name 4:description
// 5:creator_id 6:creator_name 7:creator_type 8:creator_verified
// 9:is_endorsed 10:vote_up 11:vote_down 12:thumbnail_url 13:raw_json
#define SELECT_TB_COLS                                                                       \
	"asset_id::text, asset_type_id::text, asset_type, name, description, creator_id::text, " \
	"creator_name, creator_type, CASE WHEN creator_verified THEN 'true' ELSE 'false' END, "  \
	"CASE WHEN is_endorsed THEN 'true' ELSE 'false' END, vote_up::text, vote_down::text, "   \
	"thumbnail_url, raw_json::text"

static int json_object_is_balanced(const char *s, size_t len) {
	if (!s || len < 2 || s[0] != '{' || s[len - 1] != '}') return 0;
	int depth = 0;
	int in_str = 0;
	int esc = 0;
	for (size_t i = 0; i < len; i++) {
		char c = s[i];
		if (in_str) {
			if (esc) {
				esc = 0;
			} else if (c == '\\') {
				esc = 1;
			} else if (c == '"') {
				in_str = 0;
			}
			continue;
		}
		if (c == '"') {
			in_str = 1;
		} else if (c == '{') {
			depth++;
		} else if (c == '}') {
			depth--;
			if (depth < 0) return 0;
			if (depth == 0 && i + 1 < len) return 0;
		}
	}
	return (!in_str && depth == 0);
}

static int append_toolbox_item_json(hw_buf *b, const hw_app_pg_row *row) {
	if (!row || !row->cols || row->col_count < 14) return -1;
	const char *asset_id = row->cols[0] ? row->cols[0] : "0";
	const char *type_id = row->cols[1] ? row->cols[1] : "10";
	const char *asset_type = row->cols[2] ? row->cols[2] : "Model";
	const char *name = row->cols[3] ? row->cols[3] : "";
	const char *desc = row->cols[4] ? row->cols[4] : "";
	const char *creator_id = row->cols[5] ? row->cols[5] : "1";
	const char *creator_name = row->cols[6] ? row->cols[6] : "Roblox";
	const char *creator_type = row->cols[7] ? row->cols[7] : "User";
	const char *verified = (row->cols[8] && strcmp(row->cols[8], "true") == 0) ? "true" : "false";
	const char *endorsed = (row->cols[9] && strcmp(row->cols[9], "true") == 0) ? "true" : "false";
	const char *vote_up = row->cols[10] ? row->cols[10] : "0";
	const char *vote_down = row->cols[11] ? row->cols[11] : "0";
	const char *thumb_url = row->cols[12] ? row->cols[12] : "";
	const char *raw_json = row->cols[13] ? row->cols[13] : "";

	// If raw_json holds a real harvested Roblox item object, emit it with thumbnailUrl injected if absent.
	while (*raw_json == ' ' || *raw_json == '\t' || *raw_json == '\r' || *raw_json == '\n') raw_json++;
	size_t rlen = strlen(raw_json);
	while (rlen > 0 && (raw_json[rlen - 1] == ' ' || raw_json[rlen - 1] == '\t' || raw_json[rlen - 1] == '\r' ||
	                    raw_json[rlen - 1] == '\n')) {
		rlen--;
	}
	if (rlen > 16 && json_object_is_balanced(raw_json, rlen) && strstr(raw_json, "\"asset\"") != NULL) {
		if (strstr(raw_json, "\"thumbnailUrl\"") != NULL) {
			return hw_buf_append(b, raw_json, rlen);
		}
		if (hw_buf_append(b, raw_json, rlen - 1) != 0 || buf_puts(b, ",\"thumbnailUrl\":") != 0 ||
		    buf_json_str(b, thumb_url) != 0 || buf_putc(b, '}') != 0) {
			return -1;
		}
		return 0;
	}

	int64_t aid = 0, tid = 10, cid = 1, up = 0, down = 0;
	(void)parse_i64(asset_id, &aid);
	(void)parse_i64(type_id, &tid);
	(void)parse_i64(creator_id, &cid);
	(void)parse_i64(vote_up, &up);
	(void)parse_i64(vote_down, &down);
	if (up < 0) up = 0;
	if (down < 0) down = 0;
	int64_t total_votes = (up <= INT64_MAX - down) ? (up + down) : INT64_MAX;
	int up_pct = calc_up_vote_percent(up, down);
	int ctype_num = (strcasecmp(creator_type, "Group") == 0) ? 2 : 1;

	if (buf_fmt(b, "{\"asset\":{\"id\":%" PRId64 ",\"name\":", aid) != 0 || buf_json_str(b, name) != 0 ||
	    buf_fmt(b, ",\"typeId\":%" PRId64 ",\"assetTypeId\":%" PRId64 ",\"assetType\":", tid, tid) != 0 ||
	    buf_json_str(b, asset_type) != 0 || buf_puts(b, ",\"typeName\":") != 0 ||
	    buf_json_str(b, asset_type) != 0 || buf_puts(b, ",\"isEndorsed\":") != 0 || buf_puts(b, endorsed) != 0 ||
	    buf_puts(b, ",\"description\":") != 0 || buf_json_str(b, desc) != 0 ||
	    buf_puts(b, ",\"createdUtc\":\"2010-01-01T00:00:00Z\",\"updatedUtc\":\"2026-12-29T00:00:00Z\"},"
	                "\"creator\":{\"id\":") != 0 ||
	    buf_fmt(b, "%" PRId64 ",\"name\":", cid) != 0 || buf_json_str(b, creator_name) != 0 ||
	    buf_fmt(b, ",\"type\":%d,\"isVerifiedCreator\":%s,\"hasVerifiedBadge\":%s},", ctype_num, verified, verified) !=
	        0 ||
	    buf_fmt(b,
	            "\"voting\":{\"showVotes\":true,\"upVotes\":%" PRId64 ",\"downVotes\":%" PRId64
	            ",\"canVote\":false,\"userVote\":null,\"hasVoted\":false,\"voteCount\":%" PRId64
	            ",\"upVotePercent\":%d},",
	            up, down, total_votes, up_pct) != 0 ||
	    buf_puts(b, "\"fiatProduct\":{\"purchasable\":false,\"price\":{\"quantity\":{\"significand\":0,"
	                "\"exponent\":0}}},\"isFree\":true,\"hasScripts\":false,\"scriptCount\":0,"
	                "\"assetGenres\":[\"All\"],\"previewAssets\":{\"imagePreviewAssets\":[],"
	                "\"videoPreviewAssets\":[]},\"thumbnailUrl\":") != 0 ||
	    buf_json_str(b, thumb_url) != 0 || buf_putc(b, '}') != 0) {
		return -1;
	}
	return 0;
}

static void build_like_pattern(const char *q, char *out, size_t cap) {
	size_t o = 0;
	if (cap < 4) {
		if (cap > 0) out[0] = '\0';
		return;
	}
	out[o++] = '%';
	for (const unsigned char *p = (const unsigned char *)q; *p && o + 3 < cap; p++) {
		char c = (char)tolower(*p);
		if (c == '%' || c == '_' || c == '\\') out[o++] = '\\';
		out[o++] = c;
	}
	out[o++] = '%';
	out[o] = '\0';
}

static int parse_offset_cursor(const char *cursor) {
	if (!cursor || !*cursor) return 0;
	const char *p = cursor;
	if (strncmp(p, "offset_", 7) == 0) p += 7;
	int64_t v = 0;
	if (parse_i64(p, &v) != 0 || v < 0 || v > 1000000) return 0;
	return (int)v;
}

// Strict allowlist for ORDER BY clause (never interpolate raw user input into SQL).
static const char *resolve_order_sql(const char *query, int has_kw, int *out_use_fts_rank) {
	static const char *const ORDER_POPULAR_DESC = "ORDER BY vote_up DESC, asset_id DESC";
	static const char *const ORDER_POPULAR_ASC = "ORDER BY vote_up ASC, asset_id ASC";
	static const char *const ORDER_NEWEST_DESC = "ORDER BY fetched_at DESC, asset_id DESC";
	static const char *const ORDER_NEWEST_ASC = "ORDER BY fetched_at ASC, asset_id ASC";
	static const char *const ORDER_VOTES_DESC = "ORDER BY (vote_up - vote_down) DESC, vote_up DESC, asset_id DESC";
	static const char *const ORDER_VOTES_ASC = "ORDER BY (vote_up - vote_down) ASC, vote_up ASC, asset_id ASC";
	static const char *const ORDER_NAME_ASC = "ORDER BY lower(name) ASC, asset_id ASC";
	static const char *const ORDER_NAME_DESC = "ORDER BY lower(name) DESC, asset_id DESC";

	char sort_buf[32] = "";
	if (query_param(query, "sort", sort_buf, sizeof(sort_buf)) != 1 || !sort_buf[0]) {
		if (query_param(query, "sortType", sort_buf, sizeof(sort_buf)) != 1 || !sort_buf[0]) {
			(void)query_param(query, "sortCategory", sort_buf, sizeof(sort_buf));
		}
	}
	char dir_buf[32] = "";
	if (query_param(query, "sortOrder", dir_buf, sizeof(dir_buf)) != 1 || !dir_buf[0]) {
		(void)query_param(query, "sortDirection", dir_buf, sizeof(dir_buf));
	}
	int asc = (strcasecmp(dir_buf, "asc") == 0 || strcasecmp(dir_buf, "ascending") == 0);

	if (out_use_fts_rank) *out_use_fts_rank = 0;
	if (strcasecmp(sort_buf, "relevance") == 0 || strcmp(sort_buf, "0") == 0) {
		if (out_use_fts_rank) *out_use_fts_rank = has_kw;
		return asc ? ORDER_POPULAR_ASC : ORDER_POPULAR_DESC;
	}
	if (strcasecmp(sort_buf, "popular") == 0 || strcasecmp(sort_buf, "MostTaken") == 0 ||
	    strcasecmp(sort_buf, "Trending") == 0 || strcmp(sort_buf, "1") == 0) {
		return asc ? ORDER_POPULAR_ASC : ORDER_POPULAR_DESC;
	}
	if (strcasecmp(sort_buf, "newest") == 0 || strcasecmp(sort_buf, "Updated") == 0 ||
	    strcasecmp(sort_buf, "RecentlyUpdated") == 0 || strcmp(sort_buf, "3") == 0) {
		return asc ? ORDER_NEWEST_ASC : ORDER_NEWEST_DESC;
	}
	if (strcasecmp(sort_buf, "votes") == 0 || strcasecmp(sort_buf, "Ratings") == 0 ||
	    strcasecmp(sort_buf, "Favorites") == 0 || strcmp(sort_buf, "2") == 0 || strcmp(sort_buf, "4") == 0) {
		return asc ? ORDER_VOTES_ASC : ORDER_VOTES_DESC;
	}
	if (strcasecmp(sort_buf, "name") == 0 || strcasecmp(sort_buf, "alphabetical") == 0) {
		return (strcasecmp(dir_buf, "desc") == 0 || strcasecmp(dir_buf, "descending") == 0) ? ORDER_NAME_DESC
		                                                                                   : ORDER_NAME_ASC;
	}
	return asc ? ORDER_POPULAR_ASC : ORDER_POPULAR_DESC;
}

static int parse_limit_param(const char *query, int *out_limit) {
	int limit = TB_DEFAULT_LIMIT;
	char lim_buf[16] = "";
	if (query_param(query, "limit", lim_buf, sizeof(lim_buf)) != 1 || !lim_buf[0]) {
		if (query_param(query, "maxPageSize", lim_buf, sizeof(lim_buf)) != 1 || !lim_buf[0]) {
			(void)query_param(query, "pageSize", lim_buf, sizeof(lim_buf));
		}
	}
	if (lim_buf[0]) {
		int64_t v = 0;
		if (parse_i64(lim_buf, &v) != 0 || v < 1 || v > TB_MAX_LIMIT) return -1;
		limit = (int)v;
	}
	*out_limit = limit;
	return 0;
}

static void parse_keyword_param(const char *query, char *kw_buf, size_t kw_cap) {
	kw_buf[0] = '\0';
	if (query_param(query, "keyword", kw_buf, kw_cap) != 1 || !kw_buf[0]) {
		if (query_param(query, "q", kw_buf, kw_cap) != 1 || !kw_buf[0]) {
			(void)query_param(query, "query", kw_buf, kw_cap);
		}
	}
	trim_ascii_inplace(kw_buf);
}

static int parse_cursor_param(const char *query) {
	char cur_buf[64] = "";
	if (query_param(query, "cursor", cur_buf, sizeof(cur_buf)) != 1 || !cur_buf[0]) {
		(void)query_param(query, "pageToken", cur_buf, sizeof(cur_buf));
	}
	return parse_offset_cursor(cur_buf);
}

// ---- API Handlers -----------------------------------------------------------------------------

// GET /toolbox-service/v1/marketplace/:assetTypeId
static int handle_marketplace(const toolbox_state *st, int asset_type_id, int is_accessories,
                              const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	int limit = TB_DEFAULT_LIMIT;
	if (parse_limit_param(req->query, &limit) != 0) {
		return send_json_err(resp, 400, "invalid limit parameter");
	}

	char kw_buf[128] = "";
	parse_keyword_param(req->query, kw_buf, sizeof(kw_buf));
	int has_kw = (kw_buf[0] != '\0');
	char like_buf[264] = "";
	if (has_kw) build_like_pattern(kw_buf, like_buf, sizeof(like_buf));

	int verified_only = query_param_bool(req->query, "includeOnlyVerifiedCreators") ||
	                    query_param_bool(req->query, "verifiedCreatorsOnly");
	int endorsed_only = query_param_bool(req->query, "includeOnlyEndorsed") ||
	                    query_param_bool(req->query, "endorsedOnly");
	int free_only = query_param_bool(req->query, "includeOnlyFree") || query_param_bool(req->query, "isFree");
	int64_t min_price = -1;
	int64_t max_price = -1;
	char price_buf[32] = "";
	if (query_param(req->query, "minPrice", price_buf, sizeof(price_buf)) == 1 && price_buf[0]) {
		if (parse_i64(price_buf, &min_price) != 0 || min_price < 0) min_price = -1;
	}
	if (query_param(req->query, "maxPrice", price_buf, sizeof(price_buf)) == 1 && price_buf[0]) {
		if (parse_i64(price_buf, &max_price) != 0 || max_price < 0) max_price = -1;
	}
	char tag_buf[64] = "";
	if (query_param(req->query, "tags", tag_buf, sizeof(tag_buf)) != 1 || !tag_buf[0]) {
		(void)query_param(req->query, "tag", tag_buf, sizeof(tag_buf));
	}
	trim_ascii_inplace(tag_buf);
	char creator_name[128] = "";
	(void)query_param(req->query, "creatorName", creator_name, sizeof(creator_name));
	trim_ascii_inplace(creator_name);
	char creator_id_str[32] = "";
	int64_t creator_id = 0;
	if ((query_param(req->query, "creatorTargetId", creator_id_str, sizeof(creator_id_str)) == 1 &&
	     creator_id_str[0]) ||
	    (query_param(req->query, "creatorId", creator_id_str, sizeof(creator_id_str)) == 1 && creator_id_str[0]) ||
	    (query_param(req->query, "userId", creator_id_str, sizeof(creator_id_str)) == 1 && creator_id_str[0])) {
		if (parse_i64(creator_id_str, &creator_id) != 0 || creator_id <= 0) creator_id = 0;
	}
	if (creator_id > 0) snprintf(creator_id_str, sizeof(creator_id_str), "%" PRId64, creator_id);

	int offset = parse_cursor_param(req->query);
	const char *order_sql = resolve_order_sql(req->query, has_kw, NULL);

	int64_t excl_ids[32];
	size_t excl_count =
	    query_param_ids_dedup(req->query, "excludeAssetIds", excl_ids, sizeof(excl_ids) / sizeof(excl_ids[0]));
	if (excl_count == 0) {
		excl_count =
		    query_param_ids_dedup(req->query, "excludedAssetIds", excl_ids, sizeof(excl_ids) / sizeof(excl_ids[0]));
	}

	char type_str[16], lim_str[16], off_str[16];
	snprintf(type_str, sizeof(type_str), "%d", asset_type_id);
	snprintf(lim_str, sizeof(lim_str), "%d", limit + 1);
	snprintf(off_str, sizeof(off_str), "%d", offset);

	hw_buf where;
	hw_buf_init(&where);
	const char *params[12];
	int nparams = 0;
	if (is_accessories) {
		if (buf_puts(&where, "WHERE asset_type_id IN (8,41,42,43,44,45,46,47)") != 0) {
			hw_buf_free(&where);
			return -1;
		}
	} else {
		params[nparams++] = type_str;
		if (buf_puts(&where, "WHERE asset_type_id = $1::int") != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (excl_count > 0) {
		if (buf_puts(&where, " AND asset_id NOT IN (") != 0) {
			hw_buf_free(&where);
			return -1;
		}
		for (size_t i = 0; i < excl_count; i++) {
			if (i > 0 && buf_putc(&where, ',') != 0) {
				hw_buf_free(&where);
				return -1;
			}
			if (buf_fmt(&where, "%" PRId64, excl_ids[i]) != 0) {
				hw_buf_free(&where);
				return -1;
			}
		}
		if (buf_putc(&where, ')') != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (has_kw) {
		params[nparams++] = like_buf;
		if (buf_fmt(&where, " AND (lower(name) LIKE $%d ESCAPE '\\' OR lower(description) LIKE $%d ESCAPE '\\')",
		            nparams, nparams) != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (verified_only) {
		if (buf_puts(&where, " AND creator_verified = TRUE") != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (endorsed_only) {
		if (buf_puts(&where, " AND is_endorsed = TRUE") != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (tag_buf[0]) {
		params[nparams++] = tag_buf;
		if (buf_fmt(&where, " AND $%d = ANY(tags)", nparams) != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (creator_name[0]) {
		params[nparams++] = creator_name;
		if (buf_fmt(&where, " AND lower(creator_name) = lower($%d)", nparams) != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (creator_id > 0) {
		params[nparams++] = creator_id_str;
		if (buf_fmt(&where, " AND creator_id = $%d::bigint", nparams) != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (buf_putc(&where, '\0') != 0) {
		hw_buf_free(&where);
		return -1;
	}

	hw_buf cnt_sql;
	hw_buf_init(&cnt_sql);
	if (buf_fmt(&cnt_sql, "SELECT count(*)::text FROM roblox_toolbox_items %s", (const char *)hw_buf_head(&where)) !=
	        0 ||
	    buf_putc(&cnt_sql, '\0') != 0) {
		hw_buf_free(&where);
		hw_buf_free(&cnt_sql);
		return -1;
	}
	hw_app_pg_result cnt_res;
	memset(&cnt_res, 0, sizeof(cnt_res));
	if (pg_exec(st->pg, (const char *)hw_buf_head(&cnt_sql), nparams, params, &cnt_res) != 0) {
		hw_buf_free(&where);
		hw_buf_free(&cnt_sql);
		pg_result_clear(&cnt_res);
		return send_json_err(resp, 500, "toolbox count query failed");
	}
	hw_buf_free(&cnt_sql);
	int64_t total_results = 0;
	if (cnt_res.row_count > 0 && cnt_res.rows && cnt_res.rows[0].cols && cnt_res.rows[0].col_count > 0 &&
	    cnt_res.rows[0].cols[0]) {
		(void)parse_i64(cnt_res.rows[0].cols[0], &total_results);
	}
	pg_result_clear(&cnt_res);

	int plim = nparams + 1;
	int poff = nparams + 2;
	params[nparams++] = lim_str;
	params[nparams++] = off_str;
	hw_buf q_sql;
	hw_buf_init(&q_sql);
	if (buf_fmt(&q_sql, "SELECT asset_id::text FROM roblox_toolbox_items %s %s LIMIT $%d::int OFFSET $%d::int",
	            (const char *)hw_buf_head(&where), order_sql, plim, poff) != 0 ||
	    buf_putc(&q_sql, '\0') != 0) {
		hw_buf_free(&where);
		hw_buf_free(&q_sql);
		return -1;
	}
	hw_buf_free(&where);

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, (const char *)hw_buf_head(&q_sql), nparams, params, &res) != 0) {
		hw_buf_free(&q_sql);
		pg_result_clear(&res);
		return send_json_err(resp, 500, "toolbox marketplace query failed");
	}
	hw_buf_free(&q_sql);

	int has_more = (res.row_count > (size_t)limit);
	size_t emit = has_more ? (size_t)limit : res.row_count;

	// Fallback to built-in seeded items when Postgres returned 0 rows.
	const tb_seeded_item *seed_matches[sizeof(TB_SEEDED_ITEMS) / sizeof(TB_SEEDED_ITEMS[0])];
	size_t seed_total = 0;
	int use_seed = 0;
	if (total_results == 0 && res.row_count == 0 && !tag_buf[0]) {
		static const int64_t ACC_TYPES[] = {8, 41, 42, 43, 44, 45, 46, 47};
		int64_t tid64 = (int64_t)asset_type_id;
		const int64_t *tlist = is_accessories ? ACC_TYPES : &tid64;
		size_t tcnt = is_accessories ? (sizeof(ACC_TYPES) / sizeof(ACC_TYPES[0])) : 1u;
		for (size_t i = 0; i < sizeof(TB_SEEDED_ITEMS) / sizeof(TB_SEEDED_ITEMS[0]); i++) {
			if (seeded_item_matches(&TB_SEEDED_ITEMS[i], tlist, tcnt, excl_ids, excl_count, kw_buf, verified_only,
			                        endorsed_only, free_only, min_price, max_price, creator_name, creator_id, NULL)) {
				seed_matches[seed_total++] = &TB_SEEDED_ITEMS[i];
			}
		}
		if (seed_total > 0) {
			sort_seeded_items(seed_matches, seed_total, order_sql);
			use_seed = 1;
			total_results = (int64_t)seed_total;
			size_t start = ((size_t)offset < seed_total) ? (size_t)offset : seed_total;
			size_t rem = seed_total - start;
			has_more = (rem > (size_t)limit);
			emit = has_more ? (size_t)limit : rem;
		}
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_fmt(&b, "{\"totalResults\":%" PRId64 ",\"filteredKeyword\":", total_results) != 0 ||
	    buf_json_str(&b, kw_buf) != 0 || buf_puts(&b, ",\"previousPageCursor\":") != 0) {
		goto fail;
	}
	if (offset > 0) {
		char prev_cur[32];
		int prev_off = (offset > limit) ? (offset - limit) : 0;
		snprintf(prev_cur, sizeof(prev_cur), "offset_%d", prev_off);
		if (buf_json_str(&b, prev_cur) != 0) goto fail;
	} else {
		if (buf_puts(&b, "null") != 0) goto fail;
	}
	if (buf_puts(&b, ",\"nextPageCursor\":") != 0) goto fail;
	if (has_more) {
		char next_cur[32];
		snprintf(next_cur, sizeof(next_cur), "offset_%d", offset + limit);
		if (buf_json_str(&b, next_cur) != 0) goto fail;
	} else {
		if (buf_puts(&b, "null") != 0) goto fail;
	}
	if (buf_puts(&b, ",\"data\":[") != 0) goto fail;
	if (use_seed) {
		for (size_t i = 0; i < emit; i++) {
			if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
			if (buf_fmt(&b, "{\"id\":%" PRId64 ",\"searchResultSource\":\"LexicalWithSort\"}",
			            seed_matches[(size_t)offset + i]->asset_id) != 0) {
				goto fail;
			}
		}
	} else {
		for (size_t i = 0; i < emit; i++) {
			int64_t row_id = 0;
			if (res.rows[i].col_count > 0 && res.rows[i].cols[0]) (void)parse_i64(res.rows[i].cols[0], &row_id);
			if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
			if (buf_fmt(&b, "{\"id\":%" PRId64 ",\"searchResultSource\":\"LexicalWithSort\"}", row_id) != 0) {
				goto fail;
			}
		}
	}
	if (buf_puts(&b, "]}") != 0) goto fail;

	pg_result_clear(&res);
	int rc = send_buf(resp, 200, "application/json; charset=utf-8", &b, is_head);
	hw_buf_free(&b);
	return rc;

fail:
	pg_result_clear(&res);
	hw_buf_free(&b);
	return -1;
}

// GET/POST /toolbox-service/v1/items/details?assetIds=1,2,3 (or ?assetIds=1&assetIds=2 or ?ids=... or JSON body)
static int handle_items_details(const toolbox_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                int is_head) {
	int64_t ids[TB_MAX_IDS];
	size_t id_count = 0;
	char has_param[8] = "";
	if (query_param(req->query, "assetIds", has_param, sizeof(has_param)) == 1) {
		id_count = query_param_ids_dedup(req->query, "assetIds", ids, TB_MAX_IDS);
	} else if (query_param(req->query, "ids", has_param, sizeof(has_param)) == 1) {
		id_count = query_param_ids_dedup(req->query, "ids", ids, TB_MAX_IDS);
	} else if (req->body && req->body_len > 0) {
		id_count = parse_json_body_ids_dedup(req->body, req->body_len, ids, TB_MAX_IDS);
	} else {
		return send_json_err(resp, 400, "assetIds parameter is required");
	}
	if (id_count == 0) {
		return send_json_err(resp, 400, "no valid numeric assetIds provided");
	}

	hw_buf sql;
	hw_buf_init(&sql);
	if (buf_puts(&sql, "SELECT " SELECT_TB_COLS " FROM roblox_toolbox_items WHERE asset_id IN (") != 0) {
		hw_buf_free(&sql);
		return -1;
	}
	for (size_t i = 0; i < id_count; i++) {
		if (i > 0 && buf_putc(&sql, ',') != 0) {
			hw_buf_free(&sql);
			return -1;
		}
		if (buf_fmt(&sql, "%" PRId64, ids[i]) != 0) {
			hw_buf_free(&sql);
			return -1;
		}
	}
	if (buf_puts(&sql, ") ORDER BY vote_up DESC, asset_id DESC") != 0 || buf_putc(&sql, '\0') != 0) {
		hw_buf_free(&sql);
		return -1;
	}

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, (const char *)hw_buf_head(&sql), 0, NULL, &res) != 0) {
		hw_buf_free(&sql);
		pg_result_clear(&res);
		return send_json_err(resp, 500, "toolbox details query failed");
	}
	hw_buf_free(&sql);

	hw_buf b;
	hw_buf_init(&b);
	size_t emitted = 0;
	unsigned char row_used[TB_MAX_IDS];
	memset(row_used, 0, sizeof(row_used));
	if (buf_puts(&b, "{\"data\":[") != 0) goto fail;
	// Emit items in caller-requested assetIds order, backfilling seeded assets absent from Postgres.
	for (size_t i = 0; i < id_count; i++) {
		int found = 0;
		for (size_t r = 0; r < res.row_count; r++) {
			int64_t row_id = 0;
			if (res.rows && res.rows[r].cols && res.rows[r].col_count > 0 && res.rows[r].cols[0] &&
			    parse_i64(res.rows[r].cols[0], &row_id) == 0 && row_id == ids[i]) {
				if (emitted > 0 && buf_putc(&b, ',') != 0) goto fail;
				if (append_toolbox_item_json(&b, &res.rows[r]) != 0) goto fail;
				if (r < TB_MAX_IDS) row_used[r] = 1;
				emitted++;
				found = 1;
				break;
			}
		}
		if (found) continue;
		const tb_seeded_item *seed = find_seeded_item(ids[i]);
		if (!seed) continue;
		if (emitted > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (append_seeded_item_json(&b, seed) != 0) goto fail;
		emitted++;
	}
	// Emit any additional Postgres rows not matched by ID (e.g. mock test rows).
	for (size_t r = 0; r < res.row_count; r++) {
		if (r < TB_MAX_IDS && row_used[r]) continue;
		if (emitted > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (append_toolbox_item_json(&b, &res.rows[r]) != 0) goto fail;
		emitted++;
	}
	if (buf_puts(&b, "]}") != 0) goto fail;

	pg_result_clear(&res);
	int rc = send_buf(resp, 200, "application/json; charset=utf-8", &b, is_head);
	hw_buf_free(&b);
	return rc;

fail:
	pg_result_clear(&res);
	hw_buf_free(&b);
	return -1;
}

// GET /toolbox-service/v1/items/:id and GET /creator-store-api/v1/assets/:id
static int handle_item_by_id(const toolbox_state *st, int64_t asset_id, int creator_store_fallback,
                             hw_app_http_resp *resp, int is_head) {
	char id_str[32];
	snprintf(id_str, sizeof(id_str), "%" PRId64, asset_id);
	const char *params[1] = {id_str};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, "SELECT " SELECT_TB_COLS " FROM roblox_toolbox_items WHERE asset_id = $1::bigint", 1, params,
	            &res) != 0) {
		pg_result_clear(&res);
		return send_json_err(resp, 500, "toolbox item query failed");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (res.row_count > 0) {
		if (append_toolbox_item_json(&b, &res.rows[0]) != 0) {
			pg_result_clear(&res);
			hw_buf_free(&b);
			return -1;
		}
	} else {
		const tb_seeded_item *seed = find_seeded_item(asset_id);
		if (seed) {
			if (append_seeded_item_json(&b, seed) != 0) {
				pg_result_clear(&res);
				hw_buf_free(&b);
				return -1;
			}
		} else if (creator_store_fallback) {
			char thumb[96];
			snprintf(thumb, sizeof(thumb), "/roblox/thumbnails/Asset/%" PRId64 "?size=150x150", asset_id);
			tb_seeded_item generic = {
			    .asset_id = asset_id,
			    .asset_type_id = 10,
			    .asset_type = "Model",
			    .name = "Roblox Asset",
			    .description = "Creator Store asset served by holyWisp.",
			    .creator_id = 1,
			    .creator_name = "Roblox",
			    .creator_type = 1,
			    .creator_verified = 1,
			    .is_endorsed = 0,
			    .vote_up = 100,
			    .vote_down = 0,
			    .price = 0,
			    .thumbnail_url = thumb,
			};
			if (append_seeded_item_json(&b, &generic) != 0) {
				pg_result_clear(&res);
				hw_buf_free(&b);
				return -1;
			}
		} else {
			pg_result_clear(&res);
			hw_buf_free(&b);
			return send_json_err(resp, 404, "toolbox item not found");
		}
	}
	pg_result_clear(&res);
	int rc = send_buf(resp, 200, "application/json; charset=utf-8", &b, is_head);
	hw_buf_free(&b);
	return rc;
}

static int parse_scoped_category_route(const char *path, int *out_tid, int *out_is_acc) {
	static const char *const PREFIXES[] = {
	    "/toolbox-service/v1/inventory/user/",
	    "/toolbox-service/v1/inventory/group/",
	    "/toolbox-service/v1/recent/user/",
	};
	for (size_t i = 0; i < sizeof(PREFIXES) / sizeof(PREFIXES[0]); i++) {
		size_t plen = strlen(PREFIXES[i]);
		if (strncmp(path, PREFIXES[i], plen) != 0) continue;
		const char *rest = path + plen;
		const char *slash = strchr(rest, '/');
		if (!slash || slash == rest || slash[1] == '\0') return -1;
		char id_buf[32];
		size_t id_len = (size_t)(slash - rest);
		if (id_len >= sizeof(id_buf)) return -1;
		memcpy(id_buf, rest, id_len);
		id_buf[id_len] = '\0';
		int64_t owner_id = 0;
		if (parse_i64(id_buf, &owner_id) != 0 || owner_id <= 0) return -1;
		const char *cat = slash + 1;
		if (is_accessory_category_name(cat)) {
			*out_tid = 8;
			*out_is_acc = 1;
			return 0;
		}
		int tid = 0;
		if (parse_asset_type_segment(cat, &tid) != 0) return -1;
		*out_tid = tid;
		*out_is_acc = 0;
		return 0;
	}
	return -1;
}

// Shared search implementation for:
//   GET /toolbox-service/v1/search/items/details
//   GET /toolbox-service/v1/creations/:assetTypeId
//   GET /toolbox-service/v1/inventory/{user,group}/:id/:assetTypeId
//   GET /toolbox-service/v1/recent/user/:id/:assetTypeId
//   GET /toolbox-service/v2/assets:search
static int handle_search_common(const toolbox_state *st, int forced_asset_type_id, int forced_is_acc, int v2_envelope,
                                const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	int limit = TB_DEFAULT_LIMIT;
	if (parse_limit_param(req->query, &limit) != 0) {
		return send_json_err(resp, 400, "invalid limit parameter");
	}

	int64_t type_ids[32];
	size_t type_id_count = 0;
	if (forced_is_acc) {
		static const int64_t ACC_TYPES[] = {8, 41, 42, 43, 44, 45, 46, 47};
		for (size_t i = 0; i < sizeof(ACC_TYPES) / sizeof(ACC_TYPES[0]); i++) {
			type_ids[type_id_count++] = ACC_TYPES[i];
		}
	} else if (forced_asset_type_id > 0) {
		type_ids[type_id_count++] = forced_asset_type_id;
	} else {
		type_id_count =
		    query_param_ids_dedup(req->query, "assetTypeIds", type_ids, sizeof(type_ids) / sizeof(type_ids[0]));
	if (type_id_count == 0) {
		char type_buf[128] = "";
		if (query_param(req->query, "assetTypeId", type_buf, sizeof(type_buf)) != 1 || !type_buf[0]) {
			if (query_param(req->query, "searchCategoryType", type_buf, sizeof(type_buf)) != 1 || !type_buf[0]) {
				if (query_param(req->query, "categoryName", type_buf, sizeof(type_buf)) != 1 || !type_buf[0]) {
					char filter_buf[256] = "";
					if (query_param(req->query, "filter", filter_buf, sizeof(filter_buf)) == 1 && filter_buf[0]) {
						const char *at = strstr(filter_buf, "assetTypes=");
						if (!at) at = strstr(filter_buf, "assetType=");
						if (at) {
							const char *v = strchr(at, '=') + 1;
							size_t k = 0;
							while (v[k] && v[k] != ';' && v[k] != '&' && v[k] != ' ' && k + 1 < sizeof(type_buf)) {
								type_buf[k] = v[k];
								k++;
							}
							type_buf[k] = '\0';
						}
					}
				}
			}
		}
		trim_ascii_inplace(type_buf);
		if (type_buf[0]) {
			type_id_count =
			    parse_type_list_dedup(type_buf, type_ids, type_id_count, sizeof(type_ids) / sizeof(type_ids[0]));
		}
	}
	}

	char kw_buf[128] = "";
	parse_keyword_param(req->query, kw_buf, sizeof(kw_buf));
	int has_kw = (kw_buf[0] != '\0');
	char like_buf[264] = "";
	if (has_kw) build_like_pattern(kw_buf, like_buf, sizeof(like_buf));

	int verified_only = query_param_bool(req->query, "includeOnlyVerifiedCreators") ||
	                    query_param_bool(req->query, "verifiedCreatorsOnly");
	int endorsed_only = query_param_bool(req->query, "includeOnlyEndorsed") ||
	                    query_param_bool(req->query, "endorsedOnly");
	int free_only = query_param_bool(req->query, "includeOnlyFree") || query_param_bool(req->query, "isFree");
	int64_t min_price = -1;
	int64_t max_price = -1;
	char price_buf[32] = "";
	if (query_param(req->query, "minPrice", price_buf, sizeof(price_buf)) == 1 && price_buf[0]) {
		if (parse_i64(price_buf, &min_price) != 0 || min_price < 0) min_price = -1;
	}
	if (query_param(req->query, "maxPrice", price_buf, sizeof(price_buf)) == 1 && price_buf[0]) {
		if (parse_i64(price_buf, &max_price) != 0 || max_price < 0) max_price = -1;
	}
	char tag_buf[64] = "";
	if (query_param(req->query, "tags", tag_buf, sizeof(tag_buf)) != 1 || !tag_buf[0]) {
		(void)query_param(req->query, "tag", tag_buf, sizeof(tag_buf));
	}
	trim_ascii_inplace(tag_buf);
	char creator_name[128] = "";
	(void)query_param(req->query, "creatorName", creator_name, sizeof(creator_name));
	trim_ascii_inplace(creator_name);
	char creator_id_str[32] = "";
	int64_t creator_id = 0;
	if ((query_param(req->query, "creatorTargetId", creator_id_str, sizeof(creator_id_str)) == 1 &&
	     creator_id_str[0]) ||
	    (query_param(req->query, "creatorId", creator_id_str, sizeof(creator_id_str)) == 1 && creator_id_str[0]) ||
	    (query_param(req->query, "userId", creator_id_str, sizeof(creator_id_str)) == 1 && creator_id_str[0])) {
		if (parse_i64(creator_id_str, &creator_id) != 0 || creator_id <= 0) creator_id = 0;
	}
	if (creator_id > 0) snprintf(creator_id_str, sizeof(creator_id_str), "%" PRId64, creator_id);

	char creator_type_buf[16] = "";
	const char *creator_type_norm = NULL;
	if (query_param(req->query, "creatorType", creator_type_buf, sizeof(creator_type_buf)) == 1 &&
	    creator_type_buf[0]) {
		if (strcasecmp(creator_type_buf, "User") == 0 || strcmp(creator_type_buf, "1") == 0) {
			creator_type_norm = "user";
		} else if (strcasecmp(creator_type_buf, "Group") == 0 || strcmp(creator_type_buf, "2") == 0) {
			creator_type_norm = "group";
		}
	}

	int offset = parse_cursor_param(req->query);
	int use_fts_rank = 0;
	const char *order_sql = resolve_order_sql(req->query, has_kw, &use_fts_rank);

	int64_t excl_ids[32];
	size_t excl_count =
	    query_param_ids_dedup(req->query, "excludeAssetIds", excl_ids, sizeof(excl_ids) / sizeof(excl_ids[0]));
	if (excl_count == 0) {
		excl_count =
		    query_param_ids_dedup(req->query, "excludedAssetIds", excl_ids, sizeof(excl_ids) / sizeof(excl_ids[0]));
	}

	char type_str[16], lim_str[16], off_str[16];
	snprintf(type_str, sizeof(type_str), "%" PRId64, type_id_count > 0 ? type_ids[0] : (int64_t)0);
	snprintf(lim_str, sizeof(lim_str), "%d", limit + 1);
	snprintf(off_str, sizeof(off_str), "%d", offset);

	hw_buf where;
	hw_buf_init(&where);
	const char *params[16];
	int nparams = 0;
	if (buf_puts(&where, "WHERE 1=1") != 0) {
		hw_buf_free(&where);
		return -1;
	}
	if (excl_count > 0) {
		if (buf_puts(&where, " AND asset_id NOT IN (") != 0) {
			hw_buf_free(&where);
			return -1;
		}
		for (size_t i = 0; i < excl_count; i++) {
			if (i > 0 && buf_putc(&where, ',') != 0) {
				hw_buf_free(&where);
				return -1;
			}
			if (buf_fmt(&where, "%" PRId64, excl_ids[i]) != 0) {
				hw_buf_free(&where);
				return -1;
			}
		}
		if (buf_putc(&where, ')') != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (type_id_count == 1) {
		params[nparams++] = type_str;
		if (buf_fmt(&where, " AND asset_type_id = $%d::int", nparams) != 0) {
			hw_buf_free(&where);
			return -1;
		}
	} else if (type_id_count > 1) {
		if (buf_puts(&where, " AND asset_type_id IN (") != 0) {
			hw_buf_free(&where);
			return -1;
		}
		for (size_t i = 0; i < type_id_count; i++) {
			if (i > 0 && buf_putc(&where, ',') != 0) {
				hw_buf_free(&where);
				return -1;
			}
			if (buf_fmt(&where, "%" PRId64, type_ids[i]) != 0) {
				hw_buf_free(&where);
				return -1;
			}
		}
		if (buf_putc(&where, ')') != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (has_kw) {
		params[nparams++] = like_buf;
		if (buf_fmt(&where, " AND (lower(name) LIKE $%d ESCAPE '\\' OR lower(description) LIKE $%d ESCAPE '\\')",
		            nparams, nparams) != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (verified_only) {
		if (buf_puts(&where, " AND creator_verified = TRUE") != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (endorsed_only) {
		if (buf_puts(&where, " AND is_endorsed = TRUE") != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (tag_buf[0]) {
		params[nparams++] = tag_buf;
		if (buf_fmt(&where, " AND $%d = ANY(tags)", nparams) != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (creator_name[0]) {
		params[nparams++] = creator_name;
		if (buf_fmt(&where, " AND lower(creator_name) = lower($%d)", nparams) != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (creator_id > 0) {
		params[nparams++] = creator_id_str;
		if (buf_fmt(&where, " AND creator_id = $%d::bigint", nparams) != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (creator_type_norm) {
		params[nparams++] = creator_type_norm;
		if (buf_fmt(&where, " AND lower(creator_type) = $%d", nparams) != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (buf_putc(&where, '\0') != 0) {
		hw_buf_free(&where);
		return -1;
	}

	hw_buf cnt_sql;
	hw_buf_init(&cnt_sql);
	if (buf_fmt(&cnt_sql, "SELECT count(*)::text FROM roblox_toolbox_items %s", (const char *)hw_buf_head(&where)) !=
	        0 ||
	    buf_putc(&cnt_sql, '\0') != 0) {
		hw_buf_free(&where);
		hw_buf_free(&cnt_sql);
		return -1;
	}
	hw_app_pg_result cnt_res;
	memset(&cnt_res, 0, sizeof(cnt_res));
	if (pg_exec(st->pg, (const char *)hw_buf_head(&cnt_sql), nparams, params, &cnt_res) != 0) {
		hw_buf_free(&where);
		hw_buf_free(&cnt_sql);
		pg_result_clear(&cnt_res);
		return send_json_err(resp, 500, "toolbox search count failed");
	}
	hw_buf_free(&cnt_sql);
	int64_t total_results = 0;
	if (cnt_res.row_count > 0 && cnt_res.rows && cnt_res.rows[0].cols && cnt_res.rows[0].col_count > 0 &&
	    cnt_res.rows[0].cols[0]) {
		(void)parse_i64(cnt_res.rows[0].cols[0], &total_results);
	}
	pg_result_clear(&cnt_res);

	int prank = 0;
	if (use_fts_rank) {
		prank = nparams + 1;
		params[nparams++] = kw_buf;
	}
	int plim = nparams + 1;
	int poff = nparams + 2;
	params[nparams++] = lim_str;
	params[nparams++] = off_str;
	hw_buf q_sql;
	hw_buf_init(&q_sql);
	int sql_rc = 0;
	if (use_fts_rank) {
		sql_rc = buf_fmt(&q_sql,
		                 "SELECT " SELECT_TB_COLS " FROM roblox_toolbox_items %s "
		                 "ORDER BY ts_rank(to_tsvector('english', name || ' ' || description), "
		                 "plainto_tsquery('english', $%d)) DESC, vote_up DESC, asset_id DESC "
		                 "LIMIT $%d::int OFFSET $%d::int",
		                 (const char *)hw_buf_head(&where), prank, plim, poff);
	} else {
		sql_rc = buf_fmt(&q_sql,
		                 "SELECT " SELECT_TB_COLS " FROM roblox_toolbox_items %s "
		                 "%s LIMIT $%d::int OFFSET $%d::int",
		                 (const char *)hw_buf_head(&where), order_sql, plim, poff);
	}
	if (sql_rc != 0 || buf_putc(&q_sql, '\0') != 0) {
		hw_buf_free(&where);
		hw_buf_free(&q_sql);
		return -1;
	}
	hw_buf_free(&where);

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, (const char *)hw_buf_head(&q_sql), nparams, params, &res) != 0) {
		hw_buf_free(&q_sql);
		pg_result_clear(&res);
		return send_json_err(resp, 500, "toolbox search query failed");
	}
	hw_buf_free(&q_sql);

	int has_more = (res.row_count > (size_t)limit);
	size_t emit = has_more ? (size_t)limit : res.row_count;

	// Fallback to built-in seeded items when Postgres returned 0 rows.
	const tb_seeded_item *seed_matches[sizeof(TB_SEEDED_ITEMS) / sizeof(TB_SEEDED_ITEMS[0])];
	size_t seed_total = 0;
	int use_seed = 0;
	if (total_results == 0 && res.row_count == 0 && !tag_buf[0]) {
		for (size_t i = 0; i < sizeof(TB_SEEDED_ITEMS) / sizeof(TB_SEEDED_ITEMS[0]); i++) {
			if (seeded_item_matches(&TB_SEEDED_ITEMS[i], type_ids, type_id_count, excl_ids, excl_count, kw_buf,
			                        verified_only, endorsed_only, free_only, min_price, max_price, creator_name,
			                        creator_id, creator_type_norm)) {
				seed_matches[seed_total++] = &TB_SEEDED_ITEMS[i];
			}
		}
		if (seed_total > 0) {
			sort_seeded_items(seed_matches, seed_total, order_sql);
			use_seed = 1;
			total_results = (int64_t)seed_total;
			size_t start = ((size_t)offset < seed_total) ? (size_t)offset : seed_total;
			size_t rem = seed_total - start;
			has_more = (rem > (size_t)limit);
			emit = has_more ? (size_t)limit : rem;
		}
	}

	char next_cur[32] = "";
	if (has_more) snprintf(next_cur, sizeof(next_cur), "offset_%d", offset + limit);

	hw_buf items_arr;
	hw_buf_init(&items_arr);
	if (buf_putc(&items_arr, '[') != 0) {
		hw_buf_free(&items_arr);
		pg_result_clear(&res);
		return -1;
	}
	for (size_t i = 0; i < emit; i++) {
		if (i > 0 && buf_putc(&items_arr, ',') != 0) {
			hw_buf_free(&items_arr);
			pg_result_clear(&res);
			return -1;
		}
		int item_rc = use_seed ? append_seeded_item_json(&items_arr, seed_matches[(size_t)offset + i])
		                       : append_toolbox_item_json(&items_arr, &res.rows[i]);
		if (item_rc != 0) {
			hw_buf_free(&items_arr);
			pg_result_clear(&res);
			return -1;
		}
	}
	if (buf_putc(&items_arr, ']') != 0) {
		hw_buf_free(&items_arr);
		pg_result_clear(&res);
		return -1;
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_fmt(&b, "{\"totalResults\":%" PRId64 ",\"filteredKeyword\":", total_results) != 0 ||
	    buf_json_str(&b, kw_buf) != 0 || buf_puts(&b, ",\"previousPageCursor\":") != 0) {
		goto fail;
	}
	if (offset > 0) {
		char prev_cur[32];
		int prev_off = (offset > limit) ? (offset - limit) : 0;
		snprintf(prev_cur, sizeof(prev_cur), "offset_%d", prev_off);
		if (buf_json_str(&b, prev_cur) != 0) goto fail;
	} else {
		if (buf_puts(&b, "null") != 0) goto fail;
	}
	if (buf_puts(&b, ",\"nextPageCursor\":") != 0) goto fail;
	if (has_more) {
		if (buf_json_str(&b, next_cur) != 0) goto fail;
	} else {
		if (buf_puts(&b, "null") != 0) goto fail;
	}
	if (v2_envelope) {
		if (buf_puts(&b, ",\"nextPageToken\":") != 0) goto fail;
		if (has_more) {
			if (buf_json_str(&b, next_cur) != 0) goto fail;
		} else {
			if (buf_puts(&b, "null") != 0) goto fail;
		}
		if (buf_puts(&b, ",\"creatorStoreAssets\":") != 0 ||
		    hw_buf_append(&b, hw_buf_head(&items_arr), hw_buf_avail(&items_arr)) != 0 ||
		    buf_puts(&b, ",\"creatorInventoryItems\":") != 0 ||
		    hw_buf_append(&b, hw_buf_head(&items_arr), hw_buf_avail(&items_arr)) != 0) {
			goto fail;
		}
	}
	if (buf_puts(&b, ",\"data\":") != 0 ||
	    hw_buf_append(&b, hw_buf_head(&items_arr), hw_buf_avail(&items_arr)) != 0 || buf_putc(&b, '}') != 0) {
		goto fail;
	}

	hw_buf_free(&items_arr);
	pg_result_clear(&res);
	int rc = send_buf(resp, 200, "application/json; charset=utf-8", &b, is_head);
	hw_buf_free(&b);
	return rc;

fail:
	hw_buf_free(&items_arr);
	pg_result_clear(&res);
	hw_buf_free(&b);
	return -1;
}

// ---- Searchable HTML Toolbox UI: GET /ide/ClientToolbox.aspx ----------------------------------

static int handle_client_toolbox_html(const toolbox_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                      int is_head) {
	int asset_type_id = 0;
	char type_buf[16] = "";
	if (query_param(req->query, "assetTypeId", type_buf, sizeof(type_buf)) == 1 && type_buf[0]) {
		int64_t v = 0;
		if (parse_i64(type_buf, &v) == 0 && v > 0) asset_type_id = (int)v;
	}

	char kw_buf[128] = "";
	if (query_param(req->query, "q", kw_buf, sizeof(kw_buf)) != 1 || !kw_buf[0]) {
		(void)query_param(req->query, "keyword", kw_buf, sizeof(kw_buf));
	}
	int has_kw = (kw_buf[0] != '\0');
	char like_buf[264] = "";
	if (has_kw) build_like_pattern(kw_buf, like_buf, sizeof(like_buf));

	int verified_only = query_param_bool(req->query, "includeOnlyVerifiedCreators") ||
	                    query_param_bool(req->query, "verifiedOnly");
	char creator_name[128] = "";
	(void)query_param(req->query, "creatorName", creator_name, sizeof(creator_name));
	trim_ascii_inplace(creator_name);
	char sort_buf[32] = "";
	(void)query_param(req->query, "sort", sort_buf, sizeof(sort_buf));
	trim_ascii_inplace(sort_buf);
	const char *order_sql = resolve_order_sql(req->query, has_kw, NULL);

	int page = 1;
	char page_buf[16] = "";
	if (query_param(req->query, "page", page_buf, sizeof(page_buf)) == 1 && page_buf[0]) {
		int64_t v = 0;
		if (parse_i64(page_buf, &v) == 0 && v >= 1 && v <= 10000) page = (int)v;
	}
	int offset = (page - 1) * TB_HTML_PAGE;

	// Fetch category counts for tabs.
	int64_t c_all = 0, c_10 = 0, c_3 = 0, c_13 = 0, c_40 = 0, c_38 = 0, c_62 = 0, c_73 = 0;
	hw_app_pg_result tab_res;
	memset(&tab_res, 0, sizeof(tab_res));
	if (pg_exec(st->pg, "SELECT asset_type_id::text, count(*)::text FROM roblox_toolbox_items GROUP BY asset_type_id",
	            0, NULL, &tab_res) == 0) {
		for (size_t i = 0; i < tab_res.row_count; i++) {
			int64_t tid = 0, cnt = 0;
			if (tab_res.rows && tab_res.rows[i].cols && tab_res.rows[i].col_count >= 2 &&
			    tab_res.rows[i].cols[0] && tab_res.rows[i].cols[1]) {
				(void)parse_i64(tab_res.rows[i].cols[0], &tid);
				(void)parse_i64(tab_res.rows[i].cols[1], &cnt);
				c_all += cnt;
				if (tid == 10)
					c_10 = cnt;
				else if (tid == 3)
					c_3 = cnt;
				else if (tid == 13)
					c_13 = cnt;
				else if (tid == 40)
					c_40 = cnt;
				else if (tid == 38)
					c_38 = cnt;
				else if (tid == 62)
					c_62 = cnt;
				else if (tid == 73)
					c_73 = cnt;
			}
		}
	} else {
		HW_WARN("roblox_toolbox", "tab count query failed: %s", tab_res.err);
	}
	pg_result_clear(&tab_res);
	if (c_all == 0) {
		for (size_t i = 0; i < sizeof(TB_SEEDED_ITEMS) / sizeof(TB_SEEDED_ITEMS[0]); i++) {
			int tid = TB_SEEDED_ITEMS[i].asset_type_id;
			c_all++;
			if (tid == 10)
				c_10++;
			else if (tid == 3)
				c_3++;
			else if (tid == 13)
				c_13++;
			else if (tid == 40)
				c_40++;
			else if (tid == 38)
				c_38++;
			else if (tid == 62)
				c_62++;
			else if (tid == 73)
				c_73++;
		}
	}

	char type_str[16], lim_str[16], off_str[16];
	snprintf(type_str, sizeof(type_str), "%d", asset_type_id);
	snprintf(lim_str, sizeof(lim_str), "%d", TB_HTML_PAGE + 1);
	snprintf(off_str, sizeof(off_str), "%d", offset);

	hw_buf where;
	hw_buf_init(&where);
	const char *params[8];
	int nparams = 0;
	if (buf_puts(&where, "WHERE 1=1") != 0) {
		hw_buf_free(&where);
		return -1;
	}
	if (asset_type_id > 0) {
		params[nparams++] = type_str;
		if (buf_fmt(&where, " AND asset_type_id = $%d::int", nparams) != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (has_kw) {
		params[nparams++] = like_buf;
		if (buf_fmt(&where, " AND (lower(name) LIKE $%d ESCAPE '\\' OR lower(description) LIKE $%d ESCAPE '\\')",
		            nparams, nparams) != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (verified_only) {
		if (buf_puts(&where, " AND creator_verified = TRUE") != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (creator_name[0]) {
		params[nparams++] = creator_name;
		if (buf_fmt(&where, " AND lower(creator_name) = lower($%d)", nparams) != 0) {
			hw_buf_free(&where);
			return -1;
		}
	}
	if (buf_putc(&where, '\0') != 0) {
		hw_buf_free(&where);
		return -1;
	}

	int plim = nparams + 1;
	int poff = nparams + 2;
	params[nparams++] = lim_str;
	params[nparams++] = off_str;

	hw_buf sql;
	hw_buf_init(&sql);
	if (buf_fmt(&sql,
	            "SELECT asset_id::text, asset_type_id::text, asset_type, name, creator_name, "
	            "CASE WHEN creator_verified THEN '1' ELSE '0' END, vote_up::text, vote_down::text, thumbnail_url "
	            "FROM roblox_toolbox_items %s %s LIMIT $%d::int OFFSET $%d::int",
	            (const char *)hw_buf_head(&where), order_sql, plim, poff) != 0 ||
	    buf_putc(&sql, '\0') != 0) {
		hw_buf_free(&where);
		hw_buf_free(&sql);
		return -1;
	}
	hw_buf_free(&where);

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, (const char *)hw_buf_head(&sql), nparams, params, &res) != 0) {
		hw_buf_free(&sql);
		pg_result_clear(&res);
		return send_json_err(resp, 500, "toolbox page query failed");
	}
	hw_buf_free(&sql);

	int has_more = (res.row_count > TB_HTML_PAGE);
	size_t emit = has_more ? TB_HTML_PAGE : res.row_count;

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b,
	             "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
	             "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
	             "<title>Roblox Creator Toolbox</title>"
	             "<style>"
	             "*{box-sizing:border-box}body{margin:0;padding:12px;font-family:system-ui,-apple-system,sans-serif;"
	             "background:#1e1f22;color:#f2f3f5;font-size:13px}"
	             "header{display:flex;flex-wrap:wrap;gap:8px;align-items:center;justify-content:space-between;"
	             "margin-bottom:10px}h1{margin:0;font-size:15px;font-weight:700}"
	             ".search{display:flex;gap:6px;flex:1;max-width:340px}"
	             ".search input{flex:1;padding:6px 8px;border-radius:4px;border:1px solid #3f4147;"
	             "background:#2b2d31;color:#f2f3f5;font-size:13px}"
	             ".search button{padding:6px 12px;border:0;border-radius:4px;background:#00a2ff;color:#fff;"
	             "font-weight:600;cursor:pointer}"
	             ".tabs{display:flex;flex-wrap:wrap;gap:6px;margin-bottom:12px}"
	             ".tab{padding:5px 10px;border-radius:4px;background:#2b2d31;color:#b5bac1;text-decoration:none;"
	             "font-size:12px}.tab.active{background:#00a2ff;color:#fff;font-weight:600}"
	             ".grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(148px,1fr));gap:10px}"
	             ".card{background:#2b2d31;border:1px solid #383a40;border-radius:6px;overflow:hidden;"
	             "display:flex;flex-direction:column}"
	             ".thumb{width:100%;aspect-ratio:1/1;background:#111214;display:flex;align-items:center;"
	             "justify-content:center;overflow:hidden}"
	             ".thumb img{width:100%;height:100%;object-fit:cover;display:block}"
	             ".meta{padding:8px;display:flex;flex-direction:column;gap:4px;flex:1}"
	             ".name{font-weight:600;color:#f2f3f5;line-height:1.25;overflow:hidden;text-overflow:ellipsis;"
	             "display:-webkit-box;-webkit-line-clamp:2;-webkit-box-orient:vertical}"
	             ".creator{font-size:11px;color:#b5bac1}.verified{color:#00a2ff;font-weight:700}"
	             ".row{display:flex;justify-content:space-between;align-items:center;font-size:11px;color:#949ba4;"
	             "margin-top:auto;padding-top:4px}"
	             ".price{color:#2dc770;font-weight:600}"
	             ".insert{display:block;margin-top:6px;text-align:center;padding:5px;border-radius:4px;"
	             "background:#383a40;color:#f2f3f5;text-decoration:none;font-size:12px;font-weight:600}"
	             ".insert:hover{background:#00a2ff;color:#fff}"
	             ".pager{display:flex;gap:10px;align-items:center;justify-content:center;margin-top:14px}"
	             ".pager a{padding:5px 12px;border-radius:4px;background:#2b2d31;color:#f2f3f5;text-decoration:none}"
	             "</style></head><body>"
	             "<header><h1>Creator Toolbox</h1>"
	             "<form class=\"search\" method=\"GET\" action=\"/ide/ClientToolbox.aspx\">") != 0) {
		goto fail;
	}
	if (asset_type_id > 0) {
		if (buf_fmt(&b, "<input type=\"hidden\" name=\"assetTypeId\" value=\"%d\">", asset_type_id) != 0) goto fail;
	}
	if (creator_name[0]) {
		if (buf_puts(&b, "<input type=\"hidden\" name=\"creatorName\" value=\"") != 0 ||
		    buf_html_esc(&b, creator_name) != 0 || buf_puts(&b, "\">") != 0) {
			goto fail;
		}
	}
	if (buf_puts(&b, "<input type=\"search\" name=\"q\" placeholder=\"Search models, audio, decals...\" value=\"") !=
	        0 ||
	    buf_html_esc(&b, kw_buf) != 0 ||
	    buf_fmt(&b,
	            "\"><select name=\"sort\" aria-label=\"Sort\" style=\"padding:6px;border-radius:4px;"
	            "border:1px solid #3f4147;background:#2b2d31;color:#f2f3f5;font-size:12px\">"
	            "<option value=\"popular\"%s>Popular</option>"
	            "<option value=\"votes\"%s>Votes</option>"
	            "<option value=\"newest\"%s>Newest</option>"
	            "<option value=\"name\"%s>Name</option></select>"
	            "<label style=\"display:flex;align-items:center;gap:4px;font-size:12px;white-space:nowrap\">"
	            "<input type=\"checkbox\" name=\"verifiedOnly\" value=\"1\"%s>Verified</label>"
	            "<button type=\"submit\">Search</button></form></header><nav class=\"tabs\">",
	            (!sort_buf[0] || strcasecmp(sort_buf, "popular") == 0) ? " selected" : "",
	            strcasecmp(sort_buf, "votes") == 0 ? " selected" : "",
	            strcasecmp(sort_buf, "newest") == 0 ? " selected" : "",
	            strcasecmp(sort_buf, "name") == 0 ? " selected" : "", verified_only ? " checked" : "") != 0) {
		goto fail;
	}

	struct {
		int id;
		const char *label;
		int64_t cnt;
	} tabs[] = {
	    {0, "All", c_all},    {10, "Models", c_10}, {3, "Audio", c_3},   {13, "Decals", c_13},
	    {40, "Meshes", c_40}, {38, "Plugins", c_38}, {62, "Video", c_62}, {73, "Fonts", c_73},
	};
	for (size_t i = 0; i < sizeof(tabs) / sizeof(tabs[0]); i++) {
		if (buf_fmt(&b, "<a class=\"tab%s\" href=\"/ide/ClientToolbox.aspx",
		            (asset_type_id == tabs[i].id) ? " active" : "") != 0) {
			goto fail;
		}
		int has_qs = 0;
		if (tabs[i].id > 0) {
			if (buf_fmt(&b, "?assetTypeId=%d", tabs[i].id) != 0) goto fail;
			has_qs = 1;
		}
		if (has_kw) {
			if (buf_puts(&b, has_qs ? "&amp;q=" : "?q=") != 0 || buf_url_esc(&b, kw_buf) != 0) goto fail;
			has_qs = 1;
		}
		if (verified_only) {
			if (buf_puts(&b, has_qs ? "&amp;verifiedOnly=1" : "?verifiedOnly=1") != 0) goto fail;
			has_qs = 1;
		}
		if (creator_name[0]) {
			if (buf_puts(&b, has_qs ? "&amp;creatorName=" : "?creatorName=") != 0 ||
			    buf_url_esc(&b, creator_name) != 0) {
				goto fail;
			}
			has_qs = 1;
		}
		if (sort_buf[0]) {
			if (buf_puts(&b, has_qs ? "&amp;sort=" : "?sort=") != 0 || buf_url_esc(&b, sort_buf) != 0) goto fail;
		}
		if (buf_fmt(&b, "\">%s (%" PRId64 ")</a>", tabs[i].label, tabs[i].cnt) != 0) goto fail;
	}
	if (buf_puts(&b, "</nav><main class=\"grid\">") != 0) goto fail;

	for (size_t i = 0; i < emit; i++) {
		const hw_app_pg_row *r = &res.rows[i];
		if (r->col_count < 9) continue;
		const char *aid = r->cols[0] ? r->cols[0] : "0";
		const char *atype = r->cols[2] ? r->cols[2] : "Model";
		const char *name = r->cols[3] ? r->cols[3] : "";
		const char *creator = r->cols[4] ? r->cols[4] : "Roblox";
		int verified = (r->cols[5] && strcmp(r->cols[5], "1") == 0);
		const char *vup = r->cols[6] ? r->cols[6] : "0";
		const char *thumb = r->cols[8] ? r->cols[8] : "";

		if (buf_puts(&b, "<article class=\"card\" data-asset-id=\"") != 0 || buf_html_esc(&b, aid) != 0 ||
		    buf_puts(&b, "\"><div class=\"thumb\">") != 0) {
			goto fail;
		}
		if (thumb[0]) {
			if (buf_puts(&b, "<img loading=\"lazy\" src=\"") != 0 || buf_html_esc(&b, thumb) != 0 ||
			    buf_puts(&b, "\" alt=\"") != 0 || buf_html_esc(&b, name) != 0 || buf_puts(&b, "\">") != 0) {
				goto fail;
			}
		} else {
			if (buf_puts(&b, "<span>") != 0 || buf_html_esc(&b, atype) != 0 || buf_puts(&b, "</span>") != 0) {
				goto fail;
			}
		}
		if (buf_puts(&b, "</div><div class=\"meta\"><div class=\"name\">") != 0 || buf_html_esc(&b, name) != 0 ||
		    buf_puts(&b, "</div><div class=\"creator\">by ") != 0 || buf_html_esc(&b, creator) != 0 ||
		    buf_puts(&b, verified ? " <span class=\"verified\" title=\"Verified\">&#10003;</span>" : "") != 0 ||
		    buf_puts(&b, "</div><div class=\"row\"><span class=\"price\">Free</span><span>") != 0 ||
		    buf_html_esc(&b, atype) != 0 || buf_puts(&b, " &middot; +") != 0 || buf_html_esc(&b, vup) != 0 ||
		    buf_puts(&b, "</span></div><a class=\"insert\" href=\"/v1/asset?id=") != 0 || buf_html_esc(&b, aid) != 0 ||
		    buf_puts(&b, "\">Insert #") != 0 || buf_html_esc(&b, aid) != 0 ||
		    buf_puts(&b, "</a></div></article>") != 0) {
			goto fail;
		}
	}
	if (emit == 0 && page == 1) {
		int64_t tid64 = (int64_t)asset_type_id;
		const tb_seeded_item *seed_matches[sizeof(TB_SEEDED_ITEMS) / sizeof(TB_SEEDED_ITEMS[0])];
		size_t seed_total = 0;
		for (size_t i = 0; i < sizeof(TB_SEEDED_ITEMS) / sizeof(TB_SEEDED_ITEMS[0]); i++) {
			if (seeded_item_matches(&TB_SEEDED_ITEMS[i], asset_type_id > 0 ? &tid64 : NULL,
			                        asset_type_id > 0 ? 1u : 0u, NULL, 0, kw_buf, verified_only, 0, 0, -1, -1,
			                        creator_name, 0, NULL)) {
				seed_matches[seed_total++] = &TB_SEEDED_ITEMS[i];
			}
		}
		sort_seeded_items(seed_matches, seed_total, order_sql);
		for (size_t i = 0; i < seed_total && i < TB_HTML_PAGE; i++) {
			const tb_seeded_item *it = seed_matches[i];
			char aid[32], vup[32];
			snprintf(aid, sizeof(aid), "%" PRId64, it->asset_id);
			snprintf(vup, sizeof(vup), "%" PRId64, it->vote_up);
			if (buf_puts(&b, "<article class=\"card\" data-asset-id=\"") != 0 || buf_html_esc(&b, aid) != 0 ||
			    buf_puts(&b, "\"><div class=\"thumb\">") != 0) {
				goto fail;
			}
			if (it->thumbnail_url && it->thumbnail_url[0]) {
				if (buf_puts(&b, "<img loading=\"lazy\" src=\"") != 0 || buf_html_esc(&b, it->thumbnail_url) != 0 ||
				    buf_puts(&b, "\" alt=\"") != 0 || buf_html_esc(&b, it->name) != 0 ||
				    buf_puts(&b, "\">") != 0) {
					goto fail;
				}
			} else {
				if (buf_puts(&b, "<span>") != 0 || buf_html_esc(&b, it->asset_type) != 0 ||
				    buf_puts(&b, "</span>") != 0) {
					goto fail;
				}
			}
			char price_label[32];
			if (it->price > 0) {
				snprintf(price_label, sizeof(price_label), "R$ %" PRId64, it->price);
			} else {
				snprintf(price_label, sizeof(price_label), "Free");
			}
			if (buf_puts(&b, "</div><div class=\"meta\"><div class=\"name\">") != 0 ||
			    buf_html_esc(&b, it->name) != 0 || buf_puts(&b, "</div><div class=\"creator\">by ") != 0 ||
			    buf_html_esc(&b, it->creator_name) != 0 ||
			    buf_puts(&b, it->creator_verified ? " <span class=\"verified\" title=\"Verified\">&#10003;</span>"
			                                      : "") != 0 ||
			    buf_puts(&b, "</div><div class=\"row\"><span class=\"price\">") != 0 ||
			    buf_html_esc(&b, price_label) != 0 || buf_puts(&b, "</span><span>") != 0 ||
			    buf_html_esc(&b, it->asset_type) != 0 || buf_puts(&b, " &middot; +") != 0 ||
			    buf_html_esc(&b, vup) != 0 ||
			    buf_puts(&b, "</span></div><a class=\"insert\" href=\"/v1/asset?id=") != 0 ||
			    buf_html_esc(&b, aid) != 0 || buf_puts(&b, "\">Insert #") != 0 || buf_html_esc(&b, aid) != 0 ||
			    buf_puts(&b, "</a></div></article>") != 0) {
				goto fail;
			}
			emit++;
		}
	}
	if (emit == 0) {
		if (buf_puts(&b, "<p style=\"grid-column:1/-1;color:#949ba4\">No toolbox items matched your query.</p>") != 0) {
			goto fail;
		}
	}
	if (buf_puts(&b, "</main><div class=\"pager\">") != 0) goto fail;
	if (page > 1) {
		if (buf_fmt(&b, "<a href=\"/ide/ClientToolbox.aspx?page=%d", page - 1) != 0) goto fail;
		if (asset_type_id > 0 && buf_fmt(&b, "&amp;assetTypeId=%d", asset_type_id) != 0) goto fail;
		if (has_kw && (buf_puts(&b, "&amp;q=") != 0 || buf_url_esc(&b, kw_buf) != 0)) goto fail;
		if (verified_only && buf_puts(&b, "&amp;verifiedOnly=1") != 0) goto fail;
		if (creator_name[0] && (buf_puts(&b, "&amp;creatorName=") != 0 || buf_url_esc(&b, creator_name) != 0)) {
			goto fail;
		}
		if (sort_buf[0] && (buf_puts(&b, "&amp;sort=") != 0 || buf_url_esc(&b, sort_buf) != 0)) goto fail;
		if (buf_puts(&b, "\">&larr; Prev</a>") != 0) goto fail;
	}
	if (buf_fmt(&b, "<span>Page %d</span>", page) != 0) goto fail;
	if (has_more) {
		if (buf_fmt(&b, "<a href=\"/ide/ClientToolbox.aspx?page=%d", page + 1) != 0) goto fail;
		if (asset_type_id > 0 && buf_fmt(&b, "&amp;assetTypeId=%d", asset_type_id) != 0) goto fail;
		if (has_kw && (buf_puts(&b, "&amp;q=") != 0 || buf_url_esc(&b, kw_buf) != 0)) goto fail;
		if (verified_only && buf_puts(&b, "&amp;verifiedOnly=1") != 0) goto fail;
		if (creator_name[0] && (buf_puts(&b, "&amp;creatorName=") != 0 || buf_url_esc(&b, creator_name) != 0)) {
			goto fail;
		}
		if (sort_buf[0] && (buf_puts(&b, "&amp;sort=") != 0 || buf_url_esc(&b, sort_buf) != 0)) goto fail;
		if (buf_puts(&b, "\">Next &rarr;</a>") != 0) goto fail;
	}
	if (buf_puts(&b, "</div></body></html>") != 0) goto fail;

	pg_result_clear(&res);
	int rc = send_buf(resp, 200, "text/html; charset=utf-8", &b, is_head);
	hw_buf_free(&b);
	return rc;

fail:
	pg_result_clear(&res);
	hw_buf_free(&b);
	return -1;
}

// ---- hw_app_module lifecycle & dispatch -------------------------------------------------------

static void *toolbox_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	toolbox_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap > 0) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	st->pg = host ? host->pg : NULL;
	if (st->pg) {
		(void)toolbox_init_schema(st);
	} else {
		HW_WARN("roblox_toolbox", "initialized without host->pg; toolbox DB endpoints will return 503");
	}
	return st;
}

static void toolbox_destroy(void *state) {
	free(state);
}

static int handle_asset_categories(hw_app_http_resp *resp, int is_head) {
	static const char CATEGORIES_JSON[] =
	    "{\"data\":["
	    "{\"name\":\"FreeModels\",\"displayName\":\"Models\",\"assetTypeId\":10,\"category\":\"FreeModels\"},"
	    "{\"name\":\"FreeAudio\",\"displayName\":\"Audio\",\"assetTypeId\":3,\"category\":\"FreeAudio\"},"
	    "{\"name\":\"FreeDecals\",\"displayName\":\"Images\",\"assetTypeId\":13,\"category\":\"FreeDecals\"},"
	    "{\"name\":\"FreeMeshes\",\"displayName\":\"Meshes\",\"assetTypeId\":40,\"category\":\"FreeMeshes\"},"
	    "{\"name\":\"FreePlugins\",\"displayName\":\"Plugins\",\"assetTypeId\":38,\"category\":\"FreePlugins\"},"
	    "{\"name\":\"FreeVideo\",\"displayName\":\"Videos\",\"assetTypeId\":62,\"category\":\"FreeVideo\"},"
	    "{\"name\":\"FreeFonts\",\"displayName\":\"Fonts\",\"assetTypeId\":73,\"category\":\"FreeFonts\"},"
	    "{\"name\":\"MarketplaceAccessories\",\"displayName\":\"Accessories\",\"assetTypeId\":8,"
	    "\"category\":\"MarketplaceAccessories\"}"
	    "]}";
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, CATEGORIES_JSON) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = send_buf(resp, 200, "application/json; charset=utf-8", &b, is_head);
	hw_buf_free(&b);
	return rc;
}

static int parse_creator_store_asset_id(const char *tail, int64_t *out_id) {
	if (!tail || !*tail || !out_id) return -1;
	char buf[32];
	const char *slash = strchr(tail, '/');
	if (slash) {
		if (strcmp(slash, "/details") != 0) return -1;
		size_t n = (size_t)(slash - tail);
		if (n == 0 || n >= sizeof(buf)) return -1;
		memcpy(buf, tail, n);
		buf[n] = '\0';
		return (parse_i64(buf, out_id) == 0 && *out_id > 0) ? 0 : -1;
	}
	return (parse_i64(tail, out_id) == 0 && *out_id > 0) ? 0 : -1;
}

// GET /toolbox-service/v1/voting/assets/:id/votes
static int handle_asset_votes(const toolbox_state *st, int64_t asset_id, hw_app_http_resp *resp, int is_head) {
	int64_t up = 0, down = 0;
	int found = 0;
	char id_str[32];
	snprintf(id_str, sizeof(id_str), "%" PRId64, asset_id);
	const char *params[1] = {id_str};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, "SELECT vote_up::text, vote_down::text FROM roblox_toolbox_items WHERE asset_id = $1::bigint",
	            1, params, &res) != 0) {
		HW_WARN("roblox_toolbox", "votes query failed for asset %" PRId64 ": %s", asset_id, res.err);
		pg_result_clear(&res);
		return send_json_err(resp, 500, "toolbox votes query failed");
	}
	if (res.row_count > 0 && res.rows && res.rows[0].cols && res.rows[0].col_count >= 2) {
		if (res.rows[0].cols[0]) (void)parse_i64(res.rows[0].cols[0], &up);
		if (res.rows[0].cols[1]) (void)parse_i64(res.rows[0].cols[1], &down);
		found = 1;
	}
	pg_result_clear(&res);
	if (!found) {
		const tb_seeded_item *seed = find_seeded_item(asset_id);
		if (seed) {
			up = seed->vote_up;
			down = seed->vote_down;
		}
	}
	if (up < 0) up = 0;
	if (down < 0) down = 0;
	int64_t total = (up <= INT64_MAX - down) ? (up + down) : INT64_MAX;
	int pct = calc_up_vote_percent(up, down);
	hw_buf b;
	hw_buf_init(&b);
	if (buf_fmt(&b,
	            "{\"showVotes\":true,\"upVotes\":%" PRId64 ",\"downVotes\":%" PRId64
	            ",\"canVote\":true,\"userVote\":null,\"hasVoted\":false,\"voteCount\":%" PRId64
	            ",\"upVotePercent\":%d}",
	            up, down, total, pct) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = send_buf(resp, 200, "application/json; charset=utf-8", &b, is_head);
	hw_buf_free(&b);
	return rc;
}

static int parse_voting_route(const char *path, int64_t *out_id, int *out_is_mutation) {
	static const char PREFIX[] = "/toolbox-service/v1/voting/assets/";
	size_t plen = sizeof(PREFIX) - 1u;
	size_t len = strlen(path);
	if (len <= plen + 5u || strncmp(path, PREFIX, plen) != 0) return -1;
	size_t slen = 0;
	int is_mut = 0;
	if (len > plen + 6u && strcmp(path + len - 6u, "/votes") == 0) {
		slen = 6u;
		is_mut = 0;
	} else if (len > plen + 5u && strcmp(path + len - 5u, "/vote") == 0) {
		slen = 5u;
		is_mut = 1;
	} else {
		return -1;
	}
	size_t n = len - plen - slen;
	if (n == 0 || n >= 32) return -1;
	char buf[32];
	memcpy(buf, path + plen, n);
	buf[n] = '\0';
	if (parse_i64(buf, out_id) != 0 || *out_id <= 0) return -1;
	if (out_is_mutation) *out_is_mutation = is_mut;
	return 0;
}

// POST/DELETE /toolbox-service/v1/voting/assets/:id/vote
static int handle_asset_vote_mutate(const toolbox_state *st, int64_t asset_id, const hw_app_http_req *req,
                                    hw_app_http_resp *resp, int is_delete) {
	int vote_dir = 0; // 1 = up, -1 = down, 0 = clear/unvote
	if (!is_delete) {
		char vq[16] = "";
		if (query_param(req->query, "vote", vq, sizeof(vq)) == 1 && vq[0]) {
			if (strcasecmp(vq, "true") == 0 || strcmp(vq, "1") == 0)
				vote_dir = 1;
			else if (strcasecmp(vq, "false") == 0 || strcmp(vq, "0") == 0)
				vote_dir = -1;
		} else if (req->body && req->body_len > 0) {
			size_t cap = req->body_len < 511u ? req->body_len : 511u;
			char jbuf[512];
			memcpy(jbuf, req->body, cap);
			jbuf[cap] = '\0';
			const char *p = strstr(jbuf, "\"vote\"");
			if (p) {
				p += 6;
				while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
				if (*p == ':') {
					p++;
					while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
					if (strncmp(p, "true", 4) == 0 && !isalnum((unsigned char)p[4]) && p[4] != '_') {
						vote_dir = 1;
					} else if (strncmp(p, "false", 5) == 0 && !isalnum((unsigned char)p[5]) && p[5] != '_') {
						vote_dir = -1;
					}
				}
			}
		}
	}

	char id_str[32];
	snprintf(id_str, sizeof(id_str), "%" PRId64, asset_id);
	const char *params[1] = {id_str};
	if (vote_dir != 0) {
		const char *upd = (vote_dir > 0)
		                      ? "UPDATE roblox_toolbox_items SET vote_up = vote_up + 1 WHERE asset_id = $1::bigint"
		                      : "UPDATE roblox_toolbox_items SET vote_down = vote_down + 1 WHERE asset_id = $1::bigint";
		hw_app_pg_result ures;
		memset(&ures, 0, sizeof(ures));
		if (pg_exec(st->pg, upd, 1, params, &ures) != 0) {
			HW_WARN("roblox_toolbox", "vote update failed for asset %" PRId64 ": %s", asset_id, ures.err);
			pg_result_clear(&ures);
			return send_json_err(resp, 500, "toolbox vote update failed");
		}
		pg_result_clear(&ures);
	}

	int64_t up = 0, down = 0;
	int found = 0;
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, "SELECT vote_up::text, vote_down::text FROM roblox_toolbox_items WHERE asset_id = $1::bigint",
	            1, params, &res) != 0) {
		HW_WARN("roblox_toolbox", "vote readback failed for asset %" PRId64 ": %s", asset_id, res.err);
		pg_result_clear(&res);
		return send_json_err(resp, 500, "toolbox vote readback failed");
	}
	if (res.row_count > 0 && res.rows && res.rows[0].cols && res.rows[0].col_count >= 2) {
		if (res.rows[0].cols[0]) (void)parse_i64(res.rows[0].cols[0], &up);
		if (res.rows[0].cols[1]) (void)parse_i64(res.rows[0].cols[1], &down);
		found = 1;
	}
	pg_result_clear(&res);
	if (!found) {
		const tb_seeded_item *seed = find_seeded_item(asset_id);
		if (seed) {
			up = seed->vote_up + (vote_dir > 0 ? 1 : 0);
			down = seed->vote_down + (vote_dir < 0 ? 1 : 0);
		} else {
			up = (vote_dir > 0) ? 1 : 0;
			down = (vote_dir < 0) ? 1 : 0;
		}
	}
	if (up < 0) up = 0;
	if (down < 0) down = 0;
	int64_t total = (up <= INT64_MAX - down) ? (up + down) : INT64_MAX;
	int pct = calc_up_vote_percent(up, down);
	const char *user_vote = (vote_dir > 0) ? "true" : (vote_dir < 0 ? "false" : "null");
	const char *has_voted = (vote_dir != 0) ? "true" : "false";

	hw_buf b;
	hw_buf_init(&b);
	if (buf_fmt(&b,
	            "{\"showVotes\":true,\"upVotes\":%" PRId64 ",\"downVotes\":%" PRId64
	            ",\"canVote\":true,\"userVote\":%s,\"hasVoted\":%s,\"voteCount\":%" PRId64
	            ",\"upVotePercent\":%d}",
	            up, down, user_vote, has_voted, total, pct) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = send_buf(resp, 200, "application/json; charset=utf-8", &b, 0);
	hw_buf_free(&b);
	return rc;
}

static int parse_insert_route(const char *path, int64_t *out_id) {
	if (!path || !out_id) return -1;
	static const char P1[] = "/toolbox-service/v1/insert/asset/";
	if (strncmp(path, P1, sizeof(P1) - 1u) == 0 && path[sizeof(P1) - 1u] != '\0') {
		return (parse_i64(path + sizeof(P1) - 1u, out_id) == 0 && *out_id > 0) ? 0 : -1;
	}
	static const char P2[] = "/toolbox-service/v1/items/";
	static const char S2[] = "/insert";
	size_t len = strlen(path);
	size_t plen = sizeof(P2) - 1u;
	size_t slen = sizeof(S2) - 1u;
	if (len > plen + slen && strncmp(path, P2, plen) == 0 && strcmp(path + len - slen, S2) == 0) {
		size_t n = len - plen - slen;
		if (n == 0 || n >= 32) return -1;
		char buf[32];
		memcpy(buf, path + plen, n);
		buf[n] = '\0';
		return (parse_i64(buf, out_id) == 0 && *out_id > 0) ? 0 : -1;
	}
	return -1;
}

static int parse_preview_route(const char *path, int64_t *out_id) {
	if (!path || !out_id) return -1;
	static const char P[] = "/toolbox-service/v1/items/";
	static const char S[] = "/preview";
	size_t len = strlen(path);
	size_t plen = sizeof(P) - 1u;
	size_t slen = sizeof(S) - 1u;
	if (len <= plen + slen || strncmp(path, P, plen) != 0 || strcmp(path + len - slen, S) != 0) return -1;
	size_t n = len - plen - slen;
	if (n == 0 || n >= 32) return -1;
	char buf[32];
	memcpy(buf, path + plen, n);
	buf[n] = '\0';
	return (parse_i64(buf, out_id) == 0 && *out_id > 0) ? 0 : -1;
}

static int handle_item_insert(int64_t asset_id, hw_app_http_resp *resp, int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	if (buf_fmt(&b,
	            "{\"assetId\":%" PRId64 ",\"insertUrl\":\"/v1/asset?id=%" PRId64 "\",\"success\":true}",
	            asset_id, asset_id) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = send_buf(resp, 200, "application/json; charset=utf-8", &b, is_head);
	hw_buf_free(&b);
	return rc;
}

static int handle_item_preview(const toolbox_state *st, int64_t asset_id, hw_app_http_resp *resp, int is_head) {
	char thumb[256] = "";
	const tb_seeded_item *seed = find_seeded_item(asset_id);
	if (st && st->pg) {
		char id_str[32];
		snprintf(id_str, sizeof(id_str), "%" PRId64, asset_id);
		const char *params[1] = {id_str};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (pg_exec(st->pg, "SELECT thumbnail_url FROM roblox_toolbox_items WHERE asset_id = $1::bigint", 1, params,
		            &res) != 0) {
			HW_WARN("roblox_toolbox", "preview query failed for asset %" PRId64 ": %s", asset_id, res.err);
			pg_result_clear(&res);
			return send_json_err(resp, 500, "toolbox preview query failed");
		}
		if (res.row_count > 0 && res.rows && res.rows[0].cols && res.rows[0].col_count > 0 &&
		    res.rows[0].cols[0] && res.rows[0].cols[0][0]) {
			snprintf(thumb, sizeof(thumb), "%s", res.rows[0].cols[0]);
		}
		pg_result_clear(&res);
	}
	if (!thumb[0] && seed && seed->thumbnail_url) {
		snprintf(thumb, sizeof(thumb), "%s", seed->thumbnail_url);
	}
	if (!thumb[0]) {
		snprintf(thumb, sizeof(thumb), "/roblox/thumbnails/Asset/%" PRId64 "?size=150x150", asset_id);
	}
	hw_buf b;
	hw_buf_init(&b);
	if (buf_fmt(&b, "{\"assetId\":%" PRId64 ",\"thumbnailUrl\":", asset_id) != 0 || buf_json_str(&b, thumb) != 0 ||
	    buf_puts(&b, ",\"previewAssets\":{\"imagePreviewAssets\":[],\"videoPreviewAssets\":[]}}") != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = send_buf(resp, 200, "application/json; charset=utf-8", &b, is_head);
	hw_buf_free(&b);
	return rc;
}

static int toolbox_handle(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	toolbox_state *st = (toolbox_state *)state;
	if (!st || !req || !resp || !req->path) return 0;

	char path_buf[512];
	size_t plen = strlen(req->path);
	if (plen == 0 || plen >= sizeof(path_buf)) return 0;
	memcpy(path_buf, req->path, plen + 1u);
	while (plen > 1 && path_buf[plen - 1] == '/') path_buf[--plen] = '\0';
	const char *path = path_buf;

	int is_get = (req->method && strcasecmp(req->method, "GET") == 0);
	int is_post = (req->method && strcasecmp(req->method, "POST") == 0);
	int is_delete = (req->method && strcasecmp(req->method, "DELETE") == 0);
	int is_head = (req->method && strcasecmp(req->method, "HEAD") == 0);
	int is_options = (req->method && strcasecmp(req->method, "OPTIONS") == 0);

	// Check route ownership first so unmatched paths return 0 (pass through).
	int is_client_tb = (strcasecmp(path, "/ide/ClientToolbox.aspx") == 0);
	int is_mkt = (strncmp(path, "/toolbox-service/v1/marketplace/", 32) == 0 && path[32] != '\0');
	int is_creations = (strncmp(path, "/toolbox-service/v1/creations/", 30) == 0 && path[30] != '\0');
	int is_details = (strcmp(path, "/toolbox-service/v1/items/details") == 0 ||
	                  strcmp(path, "/creator-store-api/v1/assets") == 0 ||
	                  strcmp(path, "/creator-store-api/v1/assets:batchGet") == 0);
	int is_item_id = (!is_details && strncmp(path, "/toolbox-service/v1/items/", 26) == 0 && path[26] != '\0');
	int is_v2_item_id = (strncmp(path, "/toolbox-service/v2/assets/", 27) == 0 && path[27] != '\0');
	int is_search = (strcmp(path, "/toolbox-service/v1/search/items/details") == 0 ||
	                 strcmp(path, "/toolbox-service/v1/search/marketplace") == 0 ||
	                 strcmp(path, "/toolbox-service/v1/marketplace") == 0 ||
	                 strcmp(path, "/creator-store-api/v1/search") == 0 ||
	                 strcmp(path, "/creator-store-api/v1/assets:search") == 0);
	int is_categories = (strcmp(path, "/toolbox-service/v1/asset-categories") == 0 ||
	                     strcmp(path, "/toolbox-service/v1/categories") == 0);
	int is_v2_search = (strcmp(path, "/toolbox-service/v2/assets:search") == 0 ||
	                    strcmp(path, "/creator-inventory-api/v1/-/creator-inventory-items") == 0);
	int is_creator_store = (strncmp(path, "/creator-store-api/v1/assets/", 29) == 0 && path[29] != '\0');
	int is_cs_assets = (strncmp(path, "/creator-store-api/v1/creator-store-assets/", 43) == 0 && path[43] != '\0');
	int scoped_tid = 0;
	int scoped_acc = 0;
	int is_scoped = (parse_scoped_category_route(path, &scoped_tid, &scoped_acc) == 0);
	int64_t vote_aid = 0;
	int vote_is_mut = 0;
	int is_votes = (parse_voting_route(path, &vote_aid, &vote_is_mut) == 0);
	int64_t insert_aid = 0;
	int is_insert = (parse_insert_route(path, &insert_aid) == 0);
	int64_t preview_aid = 0;
	int is_preview = (parse_preview_route(path, &preview_aid) == 0);
	if (is_insert || is_preview) is_item_id = 0;

	if (!is_client_tb && !is_mkt && !is_creations && !is_scoped && !is_details && !is_item_id && !is_v2_item_id &&
	    !is_search && !is_categories && !is_v2_search && !is_creator_store && !is_cs_assets && !is_votes &&
	    !is_insert && !is_preview) {
		return 0;
	}

	if (is_options && !is_client_tb) {
		return send_options_ok(resp) == 0 ? 1 : -1;
	}
	int method_ok = (is_get || is_head) || (is_post && (is_details || is_insert)) ||
	                (is_votes && vote_is_mut && (is_post || is_delete));
	if (!method_ok || (is_votes && vote_is_mut && (is_get || is_head))) {
		return send_json_err(resp, 405, "method not allowed") == 0 ? 1 : -1;
	}
	if (is_categories) {
		return handle_asset_categories(resp, is_head) == 0 ? 1 : -1;
	}
	if (is_insert) {
		return handle_item_insert(insert_aid, resp, is_head) == 0 ? 1 : -1;
	}
	if (is_preview) {
		return handle_item_preview(st, preview_aid, resp, is_head) == 0 ? 1 : -1;
	}
	if (!st->pg) {
		// Preserve 503 contract on /toolbox-service/v1/marketplace/:assetTypeId (test_roblox_toolbox.c),
		// while passing other routes through so roblox_api_compat.c can serve seeded data without PG.
		if (is_mkt) {
			return send_json_err(resp, 503, "toolbox database unavailable") == 0 ? 1 : -1;
		}
		return 0;
	}
	if (!st->schema_ready) {
		(void)toolbox_init_schema(st);
	}

	int rc = 0;
	if (is_client_tb) {
		rc = handle_client_toolbox_html(st, req, resp, is_head);
	} else if (is_mkt) {
		const char *raw_seg = path + 32;
		size_t seg_len = strlen(raw_seg);
		if (seg_len == 0 || seg_len >= 64) {
			rc = send_json_err(resp, 400, "invalid assetTypeId");
		} else {
			char mkt_seg[64];
			memcpy(mkt_seg, raw_seg, seg_len + 1u);
			char *pop = strstr(mkt_seg, "/popular");
			if (pop && strcmp(pop, "/popular") == 0) *pop = '\0';
			int tid = 0;
			int acc = is_accessory_category_name(mkt_seg);
			if (!acc && parse_asset_type_segment(mkt_seg, &tid) != 0) {
				rc = send_json_err(resp, 400, "invalid assetTypeId");
			} else {
				rc = handle_marketplace(st, acc ? 8 : tid, acc, req, resp, is_head);
			}
		}
	} else if (is_creations) {
		int tid = 0;
		int acc = is_accessory_category_name(path + 30);
		if (!acc && parse_asset_type_segment(path + 30, &tid) != 0) {
			rc = send_json_err(resp, 400, "invalid assetTypeId");
		} else {
			rc = handle_search_common(st, acc ? 8 : tid, acc, 0, req, resp, is_head);
		}
	} else if (is_scoped) {
		rc = handle_search_common(st, scoped_tid, scoped_acc, 0, req, resp, is_head);
	} else if (is_details) {
		rc = handle_items_details(st, req, resp, is_head);
	} else if (is_item_id || is_v2_item_id) {
		const char *tail = is_v2_item_id ? (path + 27) : (path + 26);
		int64_t aid = 0;
		if (parse_i64(tail, &aid) != 0 || aid <= 0) {
			rc = send_json_err(resp, 400, "invalid asset id");
		} else {
			rc = handle_item_by_id(st, aid, 0, resp, is_head);
		}
	} else if (is_creator_store || is_cs_assets) {
		const char *tail = is_cs_assets ? (path + 43) : (path + 29);
		int64_t aid = 0;
		if (parse_creator_store_asset_id(tail, &aid) != 0) {
			rc = send_json_err(resp, 400, "invalid asset id");
		} else {
			rc = handle_item_by_id(st, aid, 1, resp, is_head);
		}
	} else if (is_votes) {
		rc = vote_is_mut ? handle_asset_vote_mutate(st, vote_aid, req, resp, is_delete)
		                 : handle_asset_votes(st, vote_aid, resp, is_head);
	} else if (is_search) {
		rc = handle_search_common(st, 0, 0, 0, req, resp, is_head);
	} else if (is_v2_search) {
		rc = handle_search_common(st, 0, 0, 1, req, resp, is_head);
	}
	return (rc == 0) ? 1 : -1;
}

static const hw_app_module K_ROBLOX_TOOLBOX_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_toolbox",
    .default_mounts = {"/toolbox-service/", "/creator-store-api/", "/creator-inventory-api/", "/ide/ClientToolbox.aspx",
                       "/ide/clienttoolbox.aspx"},
    .default_mount_count = 5,
    .init = toolbox_init,
    .on_http = toolbox_handle,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = toolbox_destroy,
};

const hw_app_module *hw_app_roblox_toolbox_v1(void) {
	return &K_ROBLOX_TOOLBOX_MODULE;
}
