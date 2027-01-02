/*
 * apps/roblox_archive.c - First-party Roblox archive catalog app module (`use roblox_archive;`).
 *
 * Mounts `/roblox/archive` and provides:
 *   GET /roblox/archive/health
 *   GET /roblox/archive/games                     (paginated canonical games; era, uncopylocked, q, sort, view)
 *   GET /roblox/archive/games/<canonicalId>       (full record: era metadata, variants, screenshots, optional modern)
 *   GET /roblox/archive/games/<canonicalId>/variants (legacy-edition variant list only)
 *   GET /roblox/archive/place/<placeId>           (place manifest row)
 */
#include "roblox_archive.h"

#include "holywisp/log.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <sys/stat.h>

#define ARCHIVE_MAX_JSON_DEPTH 64
#define ARCHIVE_SLAB_DEFAULT   (64u * 1024u)
#define ARCHIVE_PATH_CAP       512
#define ARCHIVE_MAX_FILE_BYTES (128u * 1024u * 1024u)

// ---- String arena (owned by an immutable archive_index) ---------------------------------------

typedef struct arena_slab {
	struct arena_slab *next;
	size_t used;
	size_t cap;
	char data[];
} arena_slab;

typedef struct str_arena {
	arena_slab *head;
} str_arena;

static void arena_free(str_arena *a) {
	arena_slab *s = a->head;
	while (s) {
		arena_slab *next = s->next;
		free(s);
		s = next;
	}
	a->head = NULL;
}

static char *arena_alloc(str_arena *a, size_t n) {
	size_t aligned = (n + 7u) & ~(size_t)7u;
	if (!a->head || a->head->used + aligned > a->head->cap) {
		size_t cap = aligned > ARCHIVE_SLAB_DEFAULT ? aligned : ARCHIVE_SLAB_DEFAULT;
		arena_slab *slab = malloc(sizeof(*slab) + cap);
		if (!slab) return NULL;
		slab->next = a->head;
		slab->used = 0;
		slab->cap = cap;
		a->head = slab;
	}
	char *p = a->head->data + a->head->used;
	a->head->used += aligned;
	return p;
}

static const char *arena_strdup_n(str_arena *a, const char *s, size_t len) {
	if (!s || len == 0) return "";
	char *dst = arena_alloc(a, len + 1);
	if (!dst) return NULL;
	memcpy(dst, s, len);
	dst[len] = '\0';
	return dst;
}

// ---- Data model -------------------------------------------------------------------------------

typedef struct archive_place {
	const char *item;
	const char *item_path;
	const char *name;
	uint64_t bytes;
	const char *kind;
	int year;
	const char *version_tag;
	int64_t place_id_guess;
	const char *url;
	const char *sha256;
} archive_place;

typedef struct archive_meta_epoch {
	const char *canonical_title;
	int64_t place_id;
	const char *epoch;
	const char *capture_timestamp;
	const char *url;
	const char *fields_json;
	const char **screenshots;
	size_t screenshot_count;
	int epoch_year;
} archive_meta_epoch;

typedef struct archive_modern {
	const char *canonical_title;
	const char *canonical_id;
	int64_t place_id;
	const char *raw_json;
} archive_modern;

typedef struct archive_game {
	const char *canonical_id;
	const char *canonical_title;
	const char *era;
	int year;
	int64_t *place_ids;
	size_t place_id_count;
	archive_place *variants;
	size_t variant_count;
	size_t reported_variant_count;
	const char *primary_json;
	int has_uncopylocked;

	uint32_t *meta_indices;
	size_t meta_count;
	int32_t primary_meta_idx;
	int32_t modern_idx;
} archive_game;

typedef struct idx_slot {
	uint64_t hash;
	uint32_t value;
	uint8_t used;
} idx_slot;

typedef struct idx_table {
	idx_slot *slots;
	size_t mask;
	size_t cap;
} idx_table;

typedef struct file_sig {
	int exists;
	time_t mtime;
	off_t size;
	ino_t ino;
} file_sig;

typedef struct archive_index {
	str_arena arena;

	archive_place *places;
	size_t place_count;

	archive_game *games;
	size_t game_count;

	archive_meta_epoch *metas;
	size_t meta_count;

	archive_modern *moderns;
	size_t modern_count;

	// Pre-sorted index arrays for zero-allocation paginated listing.
	uint32_t *by_title;
	uint32_t *by_year;
	uint32_t *by_variants;

	// Open-addressed lookup tables for O(1) zero-allocation lookups.
	idx_table game_by_id;
	idx_table game_by_title;
	idx_table game_by_place_id;
	idx_table place_by_id;
	idx_table place_by_sha;
	idx_table place_by_path;
} archive_index;

typedef struct archive_state {
	hw_app_pg_pool *pg;
	int pg_schema_ready;

	char manifest_path[ARCHIVE_PATH_CAP];
	char games_path[ARCHIVE_PATH_CAP];
	char metadata_path[ARCHIVE_PATH_CAP];
	char modern_path[ARCHIVE_PATH_CAP];

	file_sig sigs[4];
	pthread_rwlock_t lock;
	archive_index *idx;
} archive_state;

// ---- Hash & ASCII helpers ---------------------------------------------------------------------

static uint64_t hash_u64(uint64_t x) {
	x += 0x9e3779b97f4a7c15ULL;
	x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
	x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
	return x ^ (x >> 31);
}

static uint64_t hash_str_ci(const char *s) {
	uint64_t h = 14695981039346656037ULL;
	if (!s) return h;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		unsigned char c = (unsigned char)tolower(*p);
		h ^= (uint64_t)c;
		h *= 1099511628211ULL;
	}
	return h;
}

static int str_contains_ci(const char *haystack, const char *needle) {
	if (!needle || !*needle) return 1;
	if (!haystack || !*haystack) return 0;
	size_t nlen = strlen(needle);
	for (const char *h = haystack; *h; h++) {
		size_t i = 0;
		while (i < nlen && h[i] && tolower((unsigned char)h[i]) == tolower((unsigned char)needle[i])) {
			i++;
		}
		if (i == nlen) return 1;
	}
	return 0;
}

static int parse_year_from_str(const char *s) {
	if (!s) return 0;
	for (const char *p = s; *p; p++) {
		if (isdigit((unsigned char)p[0]) && isdigit((unsigned char)p[1]) && isdigit((unsigned char)p[2]) &&
		    isdigit((unsigned char)p[3])) {
			int y = (p[0] - '0') * 1000 + (p[1] - '0') * 100 + (p[2] - '0') * 10 + (p[3] - '0');
			if (y >= 1990 && y <= 2100) return y;
		}
	}
	return 0;
}

static int parse_i64_strict(const char *s, int64_t *out) {
	if (!s || !*s || !out) return -1;
	if (s[0] == '+' || isspace((unsigned char)s[0])) return -1;
	errno = 0;
	char *end = NULL;
	long long v = strtoll(s, &end, 10);
	if (errno != 0 || !end || *end != '\0') return -1;
	*out = (int64_t)v;
	return 0;
}

static const char *slugify_title(str_arena *arena, const char *title, size_t fallback_idx) {
	char buf[256];
	size_t o = 0;
	int prev_dash = 1;
	if (title) {
		for (const unsigned char *p = (const unsigned char *)title; *p && o + 1 < sizeof(buf); p++) {
			if (isalnum(*p)) {
				buf[o++] = (char)tolower(*p);
				prev_dash = 0;
			} else if (!prev_dash && o + 1 < sizeof(buf)) {
				buf[o++] = '-';
				prev_dash = 1;
			}
		}
	}
	while (o > 0 && buf[o - 1] == '-') o--;
	if (o == 0) {
		int n = snprintf(buf, sizeof(buf), "game-%zu", fallback_idx + 1);
		o = n > 0 ? (size_t)n : 0;
	}
	buf[o] = '\0';
	return arena_strdup_n(arena, buf, o);
}

// ---- Zero-extra-allocation HTTP response writer -----------------------------------------------

static int resp_reserve(hw_app_http_resp *resp, size_t extra) {
	if (extra > SIZE_MAX - resp->body_len) return -1;
	size_t need = resp->body_len + extra;
	if (need == SIZE_MAX) return -1;
	if (need <= resp->body_cap) return 0;
	size_t new_cap = resp->body_cap > 0 ? resp->body_cap * 2u : 1024u;
	if (new_cap < 1024u) new_cap = 1024u;
	while (new_cap < need) {
		if (new_cap > SIZE_MAX / 2u) {
			new_cap = need;
			break;
		}
		new_cap *= 2u;
	}
	if (!resp->body || resp->body == resp->inline_body) {
		uint8_t *nb = malloc(new_cap + 1u);
		if (!nb) return -1;
		if (resp->body && resp->body_len > 0) memcpy(nb, resp->body, resp->body_len);
		nb[resp->body_len] = '\0';
		resp->body = nb;
		resp->body_cap = new_cap;
		return 0;
	}
	uint8_t *nb = realloc(resp->body, new_cap + 1u);
	if (!nb) return -1;
	resp->body = nb;
	resp->body_cap = new_cap;
	return 0;
}

static int resp_append(hw_app_http_resp *resp, const void *data, size_t len) {
	if (len == 0) return 0;
	if (resp_reserve(resp, len) != 0) return -1;
	memcpy(resp->body + resp->body_len, data, len);
	resp->body_len += len;
	resp->body[resp->body_len] = '\0';
	return 0;
}

static int resp_puts(hw_app_http_resp *resp, const char *s) {
	return s ? resp_append(resp, s, strlen(s)) : 0;
}

static int resp_putc(hw_app_http_resp *resp, char c) {
	return resp_append(resp, &c, 1);
}

static int resp_u64(hw_app_http_resp *resp, uint64_t v) {
	char tmp[32];
	int n = snprintf(tmp, sizeof(tmp), "%" PRIu64, v);
	if (n < 0) return -1;
	return resp_append(resp, tmp, (size_t)n);
}

static int resp_i64(hw_app_http_resp *resp, int64_t v) {
	char tmp[24];
	char *p = tmp + sizeof(tmp);
	int neg = v < 0;
	uint64_t u = neg ? ((uint64_t)(-(v + 1)) + 1u) : (uint64_t)v;
	do {
		*--p = (char)('0' + (u % 10u));
		u /= 10u;
	} while (u != 0);
	if (neg) *--p = '-';
	return resp_append(resp, p, (size_t)(tmp + sizeof(tmp) - p));
}

static int resp_json_str(hw_app_http_resp *resp, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	if (resp_putc(resp, '"') != 0) return -1;
	if (s) {
		const unsigned char *p = (const unsigned char *)s;
		while (*p) {
			const unsigned char *run = p;
			while (*p) {
				unsigned char c = *p;
				if (c < 0x20u || c == '"' || c == '\\') break;
				p++;
			}
			if (p > run && resp_append(resp, (const char *)run, (size_t)(p - run)) != 0) return -1;
			if (!*p) break;
			unsigned char c = *p++;
			if (c == '"') {
				if (resp_append(resp, "\\\"", 2) != 0) return -1;
			} else if (c == '\\') {
				if (resp_append(resp, "\\\\", 2) != 0) return -1;
			} else if (c == '\n') {
				if (resp_append(resp, "\\n", 2) != 0) return -1;
			} else if (c == '\r') {
				if (resp_append(resp, "\\r", 2) != 0) return -1;
			} else if (c == '\t') {
				if (resp_append(resp, "\\t", 2) != 0) return -1;
			} else {
				char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
				if (resp_append(resp, esc, 6) != 0) return -1;
			}
		}
	}
	return resp_putc(resp, '"');
}

static void resp_begin_json(hw_app_http_resp *resp, int status) {
	static const char K_JSON_CT[] = "application/json; charset=utf-8";
	resp->status = status;
	resp->body_len = 0;
	if (resp->body) resp->body[0] = '\0';
	memcpy(resp->content_type, K_JSON_CT, sizeof(K_JSON_CT));
}

static int resp_err(hw_app_http_resp *resp, int status, const char *msg) {
	resp_begin_json(resp, status);
	if (resp_puts(resp, "{\"error\":") != 0 || resp_json_str(resp, msg ? msg : "error") != 0 ||
	    resp_putc(resp, '}') != 0) {
		return -1;
	}
	return 1;
}

// ---- Query & percent-decoding helpers (stack-only, zero malloc) -------------------------------

static int hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static int pct_decode(const char *src, size_t len, int plus_as_space, char *out, size_t out_cap) {
	if (!out || out_cap == 0) return -1;
	size_t o = 0;
	for (size_t i = 0; i < len; i++) {
		char ch = src[i];
		if (plus_as_space && ch == '+') {
			ch = ' ';
		} else if (ch == '%') {
			if (i + 2 >= len) return -1;
			int hi = hex_val(src[i + 1]);
			int lo = hex_val(src[i + 2]);
			if (hi < 0 || lo < 0) return -1;
			ch = (char)((hi << 4) | lo);
			i += 2;
		}
		if (ch == '\0' || ((unsigned char)ch < 0x20u && ch != ' ') || (unsigned char)ch == 0x7fu) return -1;
		if (o + 1 >= out_cap) return -1;
		out[o++] = ch;
	}
	out[o] = '\0';
	return 0;
}

// Returns 1 if found, 0 if absent, -1 on malformed encoding or overflow.
static int query_param(const char *query, const char *key, char *out, size_t out_cap) {
	if (!query || !key || !out || out_cap == 0) return 0;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
		const char *eq = memchr(p, '=', seg_len);
		size_t name_len = eq ? (size_t)(eq - p) : seg_len;
		if (name_len == klen && memcmp(p, key, klen) == 0) {
			const char *val = eq ? eq + 1 : "";
			size_t vlen = eq ? (seg_len - name_len - 1) : 0;
			if (pct_decode(val, vlen, 1, out, out_cap) != 0) return -1;
			return 1;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

// ---- Minimal RFC 8259 JSON scanner & parser (in-tree, no dependencies) ------------------------

static const char *json_skip_ws(const char *p, const char *end) {
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *json_skip_string(const char *p, const char *end) {
	if (p >= end || *p != '"') return NULL;
	p++;
	while (p < end) {
		unsigned char c = (unsigned char)*p++;
		if (c == '"') return p;
		if (c < 0x20u) return NULL;
		if (c == '\\') {
			if (p >= end) return NULL;
			char e = *p++;
			if (e == '"' || e == '\\' || e == '/' || e == 'b' || e == 'f' || e == 'n' || e == 'r' || e == 't') {
				continue;
			}
			if (e == 'u') {
				if (p + 4 > end) return NULL;
				for (int i = 0; i < 4; i++) {
					if (hex_val(p[i]) < 0) return NULL;
				}
				p += 4;
				continue;
			}
			return NULL;
		}
	}
	return NULL;
}

static const char *json_skip_number(const char *p, const char *end) {
	if (p < end && *p == '-') p++;
	if (p >= end || !isdigit((unsigned char)*p)) return NULL;
	if (*p == '0') {
		p++;
	} else {
		while (p < end && isdigit((unsigned char)*p)) p++;
	}
	if (p < end && *p == '.') {
		p++;
		if (p >= end || !isdigit((unsigned char)*p)) return NULL;
		while (p < end && isdigit((unsigned char)*p)) p++;
	}
	if (p < end && (*p == 'e' || *p == 'E')) {
		p++;
		if (p < end && (*p == '+' || *p == '-')) p++;
		if (p >= end || !isdigit((unsigned char)*p)) return NULL;
		while (p < end && isdigit((unsigned char)*p)) p++;
	}
	return p;
}

static const char *json_skip_value_depth(const char *p, const char *end, int depth) {
	if (depth > ARCHIVE_MAX_JSON_DEPTH) return NULL;
	p = json_skip_ws(p, end);
	if (p >= end) return NULL;
	if (*p == '"') return json_skip_string(p, end);
	if (*p == '-' || isdigit((unsigned char)*p)) return json_skip_number(p, end);
	if (*p == '{') {
		p = json_skip_ws(p + 1, end);
		if (p < end && *p == '}') return p + 1;
		for (;;) {
			p = json_skip_ws(p, end);
			p = json_skip_string(p, end);
			if (!p) return NULL;
			p = json_skip_ws(p, end);
			if (p >= end || *p != ':') return NULL;
			p = json_skip_value_depth(p + 1, end, depth + 1);
			if (!p) return NULL;
			p = json_skip_ws(p, end);
			if (p >= end) return NULL;
			if (*p == ',') {
				p++;
				continue;
			}
			if (*p == '}') return p + 1;
			return NULL;
		}
	}
	if (*p == '[') {
		p = json_skip_ws(p + 1, end);
		if (p < end && *p == ']') return p + 1;
		for (;;) {
			p = json_skip_value_depth(p, end, depth + 1);
			if (!p) return NULL;
			p = json_skip_ws(p, end);
			if (p >= end) return NULL;
			if (*p == ',') {
				p++;
				continue;
			}
			if (*p == ']') return p + 1;
			return NULL;
		}
	}
	if ((size_t)(end - p) >= 4 && memcmp(p, "true", 4) == 0) return p + 4;
	if ((size_t)(end - p) >= 4 && memcmp(p, "null", 4) == 0) return p + 4;
	if ((size_t)(end - p) >= 5 && memcmp(p, "false", 5) == 0) return p + 5;
	return NULL;
}

static const char *json_skip_value(const char *p, const char *end) {
	return json_skip_value_depth(p, end, 0);
}

static size_t utf8_encode(uint32_t cp, char out[4]) {
	if (cp <= 0x7fu) {
		out[0] = (char)cp;
		return 1;
	}
	if (cp <= 0x7ffu) {
		out[0] = (char)(0xc0u | (cp >> 6));
		out[1] = (char)(0x80u | (cp & 0x3fu));
		return 2;
	}
	if (cp <= 0xffffu) {
		out[0] = (char)(0xe0u | (cp >> 12));
		out[1] = (char)(0x80u | ((cp >> 6) & 0x3fu));
		out[2] = (char)(0x80u | (cp & 0x3fu));
		return 3;
	}
	out[0] = (char)(0xf0u | (cp >> 18));
	out[1] = (char)(0x80u | ((cp >> 12) & 0x3fu));
	out[2] = (char)(0x80u | ((cp >> 6) & 0x3fu));
	out[3] = (char)(0x80u | (cp & 0x3fu));
	return 4;
}

static int parse_hex4(const char *p, uint32_t *out) {
	uint32_t v = 0;
	for (int i = 0; i < 4; i++) {
		int h = hex_val(p[i]);
		if (h < 0) return -1;
		v = (v << 4) | (uint32_t)h;
	}
	*out = v;
	return 0;
}

// Unescapes a JSON string token into `arena`. Sets `*next` to the byte after closing `"`.
static const char *json_parse_str_arena(str_arena *arena, const char *p, const char *end, const char **next) {
	p = json_skip_ws(p, end);
	const char *after = json_skip_string(p, end);
	if (!after) return NULL;
	size_t raw_len = (size_t)((after - 1) - (p + 1));
	if (raw_len == 0) {
		*next = after;
		return "";
	}
	char *dst = arena_alloc(arena, raw_len + 1u);
	if (!dst) return NULL;
	size_t o = 0;
	const char *q = p + 1;
	const char *qend = after - 1;
	while (q < qend) {
		char c = *q++;
		if (c != '\\') {
			dst[o++] = c;
			continue;
		}
		if (q >= qend) return NULL;
		char e = *q++;
		switch (e) {
		case '"':
			dst[o++] = '"';
			break;
		case '\\':
			dst[o++] = '\\';
			break;
		case '/':
			dst[o++] = '/';
			break;
		case 'b':
			dst[o++] = '\b';
			break;
		case 'f':
			dst[o++] = '\f';
			break;
		case 'n':
			dst[o++] = '\n';
			break;
		case 'r':
			dst[o++] = '\r';
			break;
		case 't':
			dst[o++] = '\t';
			break;
		case 'u': {
			uint32_t cp = 0;
			if (q + 4 > qend || parse_hex4(q, &cp) != 0) return NULL;
			q += 4;
			if (cp >= 0xd800u && cp <= 0xdbffu && q + 6 <= qend && q[0] == '\\' && q[1] == 'u') {
				uint32_t lo = 0;
				if (parse_hex4(q + 2, &lo) == 0 && lo >= 0xdc00u && lo <= 0xdfffu) {
					cp = 0x10000u + (((cp - 0xd800u) << 10) | (lo - 0xdc00u));
					q += 6;
				}
			}
			char u8[4];
			size_t n = utf8_encode(cp, u8);
			memcpy(dst + o, u8, n);
			o += n;
			break;
		}
		default:
			return NULL;
		}
	}
	dst[o] = '\0';
	*next = after;
	return dst;
}

// Parse JSON string into a caller-provided stack buffer (returns 0 on success).
static int json_parse_str_buf(const char *p, const char *end, char *out, size_t cap, const char **next) {
	p = json_skip_ws(p, end);
	const char *after = json_skip_string(p, end);
	if (!after || !out || cap == 0) return -1;
	size_t o = 0;
	const char *q = p + 1;
	const char *qend = after - 1;
	while (q < qend && o + 1 < cap) {
		char c = *q++;
		if (c != '\\') {
			out[o++] = c;
			continue;
		}
		if (q >= qend) return -1;
		char e = *q++;
		switch (e) {
		case '"':
			out[o++] = '"';
			break;
		case '\\':
			out[o++] = '\\';
			break;
		case '/':
			out[o++] = '/';
			break;
		case 'b':
			out[o++] = '\b';
			break;
		case 'f':
			out[o++] = '\f';
			break;
		case 'n':
			out[o++] = '\n';
			break;
		case 'r':
			out[o++] = '\r';
			break;
		case 't':
			out[o++] = '\t';
			break;
		case 'u':
			if (q + 4 > qend) return -1;
			q += 4;
			out[o++] = '?';
			break;
		default:
			return -1;
		}
	}
	out[o] = '\0';
	*next = after;
	return 0;
}

static int json_parse_i64(const char *p, const char *end, int64_t *out, const char **next) {
	p = json_skip_ws(p, end);
	if (p >= end) return -1;
	if (*p == '"') {
		char tmp[64];
		const char *after = NULL;
		if (json_parse_str_buf(p, end, tmp, sizeof(tmp), &after) != 0) return -1;
		if (parse_i64_strict(tmp, out) != 0) return -1;
		*next = after;
		return 0;
	}
	const char *after = json_skip_number(p, end);
	if (!after) return -1;
	size_t n = (size_t)(after - p);
	if (n >= 64) return -1;
	char tmp[64];
	memcpy(tmp, p, n);
	tmp[n] = '\0';
	errno = 0;
	char *e = NULL;
	long long v = strtoll(tmp, &e, 10);
	if (errno != 0 || !e) return -1;
	*out = (int64_t)v;
	*next = after;
	return 0;
}

static int json_parse_u64(const char *p, const char *end, uint64_t *out, const char **next) {
	int64_t v = 0;
	if (json_parse_i64(p, end, &v, next) != 0) return -1;
	*out = v > 0 ? (uint64_t)v : 0;
	return 0;
}

static int json_parse_bool(const char *p, const char *end, int *out, const char **next) {
	p = json_skip_ws(p, end);
	if ((size_t)(end - p) >= 4 && memcmp(p, "true", 4) == 0) {
		*out = 1;
		*next = p + 4;
		return 0;
	}
	if ((size_t)(end - p) >= 5 && memcmp(p, "false", 5) == 0) {
		*out = 0;
		*next = p + 5;
		return 0;
	}
	int64_t v = 0;
	if (json_parse_i64(p, end, &v, next) == 0) {
		*out = v != 0 ? 1 : 0;
		return 0;
	}
	return -1;
}

// ---- Open-addressed index table helpers -------------------------------------------------------

static int table_init(idx_table *t, size_t count) {
	if (count > SIZE_MAX / 4u) return -1;
	size_t cap = 16;
	while (cap < count * 2u + 8u) cap <<= 1;
	t->slots = calloc(cap, sizeof(*t->slots));
	if (!t->slots) return -1;
	t->cap = cap;
	t->mask = cap - 1u;
	return 0;
}

static void table_free(idx_table *t) {
	free(t->slots);
	t->slots = NULL;
	t->cap = 0;
	t->mask = 0;
}

static void table_insert_u64(idx_table *t, uint64_t key, uint32_t value) {
	if (!t->slots || key == 0) return;
	uint64_t h = hash_u64(key);
	size_t pos = (size_t)h & t->mask;
	for (size_t i = 0; i < t->cap; i++) {
		if (!t->slots[pos].used) {
			t->slots[pos].hash = key;
			t->slots[pos].value = value;
			t->slots[pos].used = 1;
			return;
		}
		if (t->slots[pos].hash == key) return; // keep first entry
		pos = (pos + 1u) & t->mask;
	}
}

static int32_t table_find_u64(const idx_table *t, uint64_t key) {
	if (!t->slots || key == 0) return -1;
	uint64_t h = hash_u64(key);
	size_t pos = (size_t)h & t->mask;
	for (size_t i = 0; i < t->cap; i++) {
		if (!t->slots[pos].used) return -1;
		if (t->slots[pos].hash == key) return (int32_t)t->slots[pos].value;
		pos = (pos + 1u) & t->mask;
	}
	return -1;
}

static void table_insert_str(idx_table *t, const char *key, uint32_t value,
                             const char *(*get_key)(const void *ctx, uint32_t idx), const void *ctx) {
	if (!t->slots || !key || !*key) return;
	uint64_t h = hash_str_ci(key);
	size_t pos = (size_t)h & t->mask;
	for (size_t i = 0; i < t->cap; i++) {
		if (!t->slots[pos].used) {
			t->slots[pos].hash = h;
			t->slots[pos].value = value;
			t->slots[pos].used = 1;
			return;
		}
		if (t->slots[pos].hash == h) {
			const char *existing = get_key(ctx, t->slots[pos].value);
			if (existing && strcasecmp(existing, key) == 0) return;
		}
		pos = (pos + 1u) & t->mask;
	}
}

static int32_t table_find_str(const idx_table *t, const char *key,
                              const char *(*get_key)(const void *ctx, uint32_t idx), const void *ctx) {
	if (!t->slots || !key || !*key) return -1;
	uint64_t h = hash_str_ci(key);
	size_t pos = (size_t)h & t->mask;
	for (size_t i = 0; i < t->cap; i++) {
		if (!t->slots[pos].used) return -1;
		if (t->slots[pos].hash == h) {
			const char *existing = get_key(ctx, t->slots[pos].value);
			if (existing && strcasecmp(existing, key) == 0) return (int32_t)t->slots[pos].value;
		}
		pos = (pos + 1u) & t->mask;
	}
	return -1;
}

static const char *key_game_id(const void *ctx, uint32_t i) {
	const archive_index *idx = ctx;
	return idx->games[i].canonical_id;
}

static const char *key_game_title(const void *ctx, uint32_t i) {
	const archive_index *idx = ctx;
	return idx->games[i].canonical_title;
}

static const char *key_place_sha(const void *ctx, uint32_t i) {
	const archive_index *idx = ctx;
	return idx->places[i].sha256;
}

static const char *key_place_path(const void *ctx, uint32_t i) {
	const archive_index *idx = ctx;
	return idx->places[i].item_path;
}

// ---- File reading & stat signature helpers ----------------------------------------------------

static file_sig stat_file(const char *path) {
	file_sig sig;
	memset(&sig, 0, sizeof(sig));
	if (!path || !*path) return sig;
	struct stat st;
	if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
		sig.exists = 1;
		sig.mtime = st.st_mtime;
		sig.size = st.st_size;
		sig.ino = st.st_ino;
	}
	return sig;
}

static int file_sig_equal(const file_sig *a, const file_sig *b) {
	return a->exists == b->exists && a->mtime == b->mtime && a->size == b->size && a->ino == b->ino;
}

// Reads entire file into a NUL-terminated heap buffer. Returns NULL if missing or empty.
static char *read_whole_file(const char *path, size_t *out_len) {
	*out_len = 0;
	if (!path || !*path) return NULL;
	FILE *fp = fopen(path, "rb");
	if (!fp) return NULL;
	if (fseek(fp, 0, SEEK_END) != 0) {
		fclose(fp);
		return NULL;
	}
	long sz = ftell(fp);
	if (sz <= 0 || (uint64_t)sz > ARCHIVE_MAX_FILE_BYTES) {
		fclose(fp);
		return NULL;
	}
	if (fseek(fp, 0, SEEK_SET) != 0) {
		fclose(fp);
		return NULL;
	}
	size_t n = (size_t)sz;
	char *buf = malloc(n + 1u);
	if (!buf) {
		fclose(fp);
		return NULL;
	}
	size_t rd = fread(buf, 1, n, fp);
	int read_err = ferror(fp);
	fclose(fp);
	if (read_err) {
		free(buf);
		return NULL;
	}
	buf[rd] = '\0';
	*out_len = rd;
	return buf;
}

// ---- JSON object parsers for the 4 input files ------------------------------------------------

static int parse_place_object(str_arena *arena, const char *p, const char *end, archive_place *out, const char **next) {
	memset(out, 0, sizeof(*out));
	out->item = "";
	out->item_path = "";
	out->name = "";
	out->kind = "";
	out->version_tag = "";
	out->url = "";
	out->sha256 = "";

	p = json_skip_ws(p, end);
	if (p >= end || *p != '{') return -1;
	p = json_skip_ws(p + 1, end);
	if (p < end && *p == '}') {
		*next = p + 1;
		return 0;
	}

	for (;;) {
		char key[64];
		const char *after_key = NULL;
		if (json_parse_str_buf(p, end, key, sizeof(key), &after_key) != 0) return -1;
		p = json_skip_ws(after_key, end);
		if (p >= end || *p != ':') return -1;
		p = json_skip_ws(p + 1, end);
		const char *val_end = json_skip_value(p, end);
		if (!val_end) return -1;

		if (*p != 'n') { // not null
			const char *ign = NULL;
			if (strcmp(key, "item") == 0 && *p == '"') {
				const char *s = json_parse_str_arena(arena, p, val_end, &ign);
				if (s) out->item = s;
			} else if ((strcmp(key, "item_path") == 0 || strcmp(key, "path") == 0) && *p == '"') {
				const char *s = json_parse_str_arena(arena, p, val_end, &ign);
				if (s) out->item_path = s;
			} else if ((strcmp(key, "name") == 0 || strcmp(key, "file_name") == 0) && *p == '"') {
				const char *s = json_parse_str_arena(arena, p, val_end, &ign);
				if (s) out->name = s;
			} else if (strcmp(key, "bytes") == 0 || strcmp(key, "size") == 0) {
				uint64_t v = 0;
				if (json_parse_u64(p, val_end, &v, &ign) == 0) out->bytes = v;
			} else if (strcmp(key, "kind") == 0 && *p == '"') {
				const char *s = json_parse_str_arena(arena, p, val_end, &ign);
				if (s) out->kind = s;
			} else if (strcmp(key, "year") == 0) {
				int64_t v = 0;
				if (json_parse_i64(p, val_end, &v, &ign) == 0) out->year = (int)v;
			} else if (strcmp(key, "version_tag") == 0 && *p == '"') {
				const char *s = json_parse_str_arena(arena, p, val_end, &ign);
				if (s) out->version_tag = s;
			} else if (strcmp(key, "place_id_guess") == 0 || strcmp(key, "place_id") == 0) {
				int64_t v = 0;
				if (json_parse_i64(p, val_end, &v, &ign) == 0) out->place_id_guess = v;
			} else if (strcmp(key, "url") == 0 && *p == '"') {
				const char *s = json_parse_str_arena(arena, p, val_end, &ign);
				if (s) out->url = s;
			} else if (strcmp(key, "sha256") == 0 && *p == '"') {
				const char *s = json_parse_str_arena(arena, p, val_end, &ign);
				if (s) out->sha256 = s;
			}
		}

		p = json_skip_ws(val_end, end);
		if (p >= end) return -1;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '}') {
			*next = p + 1;
			return 0;
		}
		return -1;
	}
}

static void enrich_place_from_manifest(archive_place *v, const archive_index *idx) {
	int32_t pi = -1;
	if (v->sha256[0] != '\0') pi = table_find_str(&idx->place_by_sha, v->sha256, key_place_sha, idx);
	if (pi < 0 && v->item_path[0] != '\0') {
		pi = table_find_str(&idx->place_by_path, v->item_path, key_place_path, idx);
	}
	if (pi < 0 && v->place_id_guess > 0) pi = table_find_u64(&idx->place_by_id, (uint64_t)v->place_id_guess);
	if (pi < 0) return;

	const archive_place *m = &idx->places[pi];
	if (v->item[0] == '\0') v->item = m->item;
	if (v->item_path[0] == '\0') v->item_path = m->item_path;
	if (v->name[0] == '\0') v->name = m->name;
	if (v->bytes == 0) v->bytes = m->bytes;
	if (v->kind[0] == '\0') v->kind = m->kind;
	if (v->year == 0) v->year = m->year;
	if (v->version_tag[0] == '\0') v->version_tag = m->version_tag;
	if (v->place_id_guess == 0) v->place_id_guess = m->place_id_guess;
	if (v->url[0] == '\0') v->url = m->url;
	if (v->sha256[0] == '\0') v->sha256 = m->sha256;
}

static int is_place_variant(const archive_place *pl);

static void table_insert_u64_place(idx_table *t, uint64_t key, uint32_t value, const archive_place *places) {
	if (!t->slots || key == 0) return;
	uint64_t h = hash_u64(key);
	size_t pos = (size_t)h & t->mask;
	for (size_t i = 0; i < t->cap; i++) {
		if (!t->slots[pos].used) {
			t->slots[pos].hash = key;
			t->slots[pos].value = value;
			t->slots[pos].used = 1;
			return;
		}
		if (t->slots[pos].hash == key) {
			// Prefer .rbxl/.rbxlx place files over non-place entries (e.g. .rbxm) sharing the same place_id.
			if (!is_place_variant(&places[t->slots[pos].value]) && is_place_variant(&places[value])) {
				t->slots[pos].value = value;
			}
			return;
		}
		pos = (pos + 1u) & t->mask;
	}
}

static void parse_manifest_jsonl(archive_index *idx, const char *path) {
	size_t len = 0;
	char *data = read_whole_file(path, &len);
	if (!data) return;

	size_t cap = 64;
	idx->places = malloc(cap * sizeof(*idx->places));
	if (!idx->places) {
		free(data);
		return;
	}

	const char *p = data;
	const char *end = data + len;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *lend = nl ? nl : end;
		const char *ls = json_skip_ws(p, lend);
		if (ls < lend && *ls == '{') {
			archive_place pl;
			const char *ign = NULL;
			if (parse_place_object(&idx->arena, ls, lend, &pl, &ign) == 0) {
				if (idx->place_count == cap) {
					size_t ncap = cap * 2u;
					archive_place *np = realloc(idx->places, ncap * sizeof(*np));
					if (!np) break;
					idx->places = np;
					cap = ncap;
				}
				idx->places[idx->place_count++] = pl;
			}
		}
		p = nl ? nl + 1 : end;
	}
	free(data);

	if (table_init(&idx->place_by_id, idx->place_count) == 0 && table_init(&idx->place_by_sha, idx->place_count) == 0 &&
	    table_init(&idx->place_by_path, idx->place_count) == 0) {
		for (size_t i = 0; i < idx->place_count; i++) {
			if (idx->places[i].place_id_guess > 0) {
				table_insert_u64_place(&idx->place_by_id, (uint64_t)idx->places[i].place_id_guess, (uint32_t)i,
				                       idx->places);
			}
			if (idx->places[i].sha256[0] != '\0') {
				table_insert_str(&idx->place_by_sha, idx->places[i].sha256, (uint32_t)i, key_place_sha, idx);
			}
			if (idx->places[i].item_path[0] != '\0') {
				table_insert_str(&idx->place_by_path, idx->places[i].item_path, (uint32_t)i, key_place_path, idx);
			}
		}
	}
}

static int parse_game_object(archive_index *idx, const char *p, const char *end, size_t game_idx, archive_game *out,
                             const char **next) {
	memset(out, 0, sizeof(*out));
	out->canonical_id = "";
	out->canonical_title = "";
	out->era = "";
	out->primary_meta_idx = -1;
	out->modern_idx = -1;

	p = json_skip_ws(p, end);
	if (p >= end || *p != '{') return -1;
	p = json_skip_ws(p + 1, end);
	if (p < end && *p == '}') {
		*next = p + 1;
		return 0;
	}

	for (;;) {
		char key[64];
		const char *after_key = NULL;
		if (json_parse_str_buf(p, end, key, sizeof(key), &after_key) != 0) goto fail;
		p = json_skip_ws(after_key, end);
		if (p >= end || *p != ':') goto fail;
		p = json_skip_ws(p + 1, end);
		const char *val_end = json_skip_value(p, end);
		if (!val_end) goto fail;

		if (*p != 'n') {
			const char *ign = NULL;
			if ((strcmp(key, "canonical_id") == 0 || strcmp(key, "slug") == 0 || strcmp(key, "id") == 0) && *p == '"') {
				const char *s = json_parse_str_arena(&idx->arena, p, val_end, &ign);
				if (s) out->canonical_id = s;
			} else if ((strcmp(key, "canonical_title") == 0 || strcmp(key, "title") == 0) && *p == '"') {
				const char *s = json_parse_str_arena(&idx->arena, p, val_end, &ign);
				if (s) out->canonical_title = s;
			} else if (strcmp(key, "era") == 0) {
				if (*p == '"') {
					const char *s = json_parse_str_arena(&idx->arena, p, val_end, &ign);
					if (s) out->era = s;
				} else {
					const char *s = arena_strdup_n(&idx->arena, p, (size_t)(val_end - p));
					if (s) out->era = s;
				}
			} else if (strcmp(key, "year") == 0) {
				int64_t v = 0;
				if (json_parse_i64(p, val_end, &v, &ign) == 0) out->year = (int)v;
			} else if (strcmp(key, "has_uncopylocked") == 0 || strcmp(key, "uncopylocked") == 0) {
				int b = 0;
				if (json_parse_bool(p, val_end, &b, &ign) == 0) out->has_uncopylocked = b;
			} else if (strcmp(key, "variant_count") == 0) {
				uint64_t v = 0;
				if (json_parse_u64(p, val_end, &v, &ign) == 0) out->reported_variant_count = (size_t)v;
			} else if (strcmp(key, "primary") == 0) {
				out->primary_json = arena_strdup_n(&idx->arena, p, (size_t)(val_end - p));
			} else if (strcmp(key, "place_ids") == 0 && *p == '[') {
				const char *ap = json_skip_ws(p + 1, val_end - 1);
				size_t cap = 4;
				int64_t *arr = malloc(cap * sizeof(*arr));
				size_t cnt = 0;
				while (arr && ap < val_end - 1 && *ap != ']') {
					const char *ae = json_skip_value(ap, val_end - 1);
					if (!ae) break;
					int64_t pid = 0;
					if (json_parse_i64(ap, ae, &pid, &ign) == 0 && pid > 0) {
						if (cnt == cap) {
							size_t ncap = cap * 2u;
							int64_t *na = realloc(arr, ncap * sizeof(*na));
							if (!na) break;
							arr = na;
							cap = ncap;
						}
						arr[cnt++] = pid;
					}
					ap = json_skip_ws(ae, val_end - 1);
					if (ap < val_end - 1 && *ap == ',') ap = json_skip_ws(ap + 1, val_end - 1);
				}
				free(out->place_ids);
				out->place_ids = arr;
				out->place_id_count = cnt;
			} else if (strcmp(key, "variants") == 0 && *p == '[') {
				const char *ap = json_skip_ws(p + 1, val_end - 1);
				size_t cap = 4;
				archive_place *arr = malloc(cap * sizeof(*arr));
				size_t cnt = 0;
				while (arr && ap < val_end - 1 && *ap != ']') {
					const char *ae = json_skip_value(ap, val_end - 1);
					if (!ae) break;
					archive_place v;
					memset(&v, 0, sizeof(v));
					int ok = 0;
					if (*ap == '{') {
						if (parse_place_object(&idx->arena, ap, ae, &v, &ign) == 0) {
							enrich_place_from_manifest(&v, idx);
							ok = 1;
						}
					} else if (*ap == '"') {
						const char *ref = json_parse_str_arena(&idx->arena, ap, ae, &ign);
						if (ref) {
							int32_t pi = table_find_str(&idx->place_by_sha, ref, key_place_sha, idx);
							if (pi < 0) pi = table_find_str(&idx->place_by_path, ref, key_place_path, idx);
							if (pi >= 0) {
								v = idx->places[pi];
								ok = 1;
							}
						}
					}
					if (ok) {
						if (cnt == cap) {
							size_t ncap = cap * 2u;
							archive_place *na = realloc(arr, ncap * sizeof(*na));
							if (!na) break;
							arr = na;
							cap = ncap;
						}
						arr[cnt++] = v;
					}
					ap = json_skip_ws(ae, val_end - 1);
					if (ap < val_end - 1 && *ap == ',') ap = json_skip_ws(ap + 1, val_end - 1);
				}
				free(out->variants);
				out->variants = arr;
				out->variant_count = cnt;
			}
		}

		p = json_skip_ws(val_end, end);
		if (p >= end) goto fail;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '}') {
			*next = p + 1;
			break;
		}
		goto fail;
	}

	if (out->canonical_id[0] == '\0') {
		const char *slug = slugify_title(&idx->arena, out->canonical_title, game_idx);
		out->canonical_id = slug ? slug : "";
	}
	if (out->year == 0) out->year = parse_year_from_str(out->era);
	if (out->year == 0) {
		for (size_t i = 0; i < out->variant_count; i++) {
			if (out->variants[i].year > 0 && (out->year == 0 || out->variants[i].year < out->year)) {
				out->year = out->variants[i].year;
			}
		}
	}
	if (out->reported_variant_count == 0 && out->variant_count > 0) {
		out->reported_variant_count = out->variant_count;
	}
	return 0;

fail:
	free(out->place_ids);
	out->place_ids = NULL;
	out->place_id_count = 0;
	free(out->variants);
	out->variants = NULL;
	out->variant_count = 0;
	return -1;
}

static void parse_games_array(archive_index *idx, const char *p, const char *end) {
	p = json_skip_ws(p, end);
	if (p >= end || *p != '[') return;
	p = json_skip_ws(p + 1, end);

	size_t cap = 64;
	idx->games = malloc(cap * sizeof(*idx->games));
	if (!idx->games) return;

	while (p < end && *p != ']') {
		const char *ve = json_skip_value(p, end);
		if (!ve) break;
		if (*p == '{') {
			archive_game g;
			const char *ign = NULL;
			if (parse_game_object(idx, p, ve, idx->game_count, &g, &ign) == 0) {
				if (idx->game_count == cap) {
					size_t ncap = cap * 2u;
					archive_game *ng = realloc(idx->games, ncap * sizeof(*ng));
					if (!ng) {
						free(g.place_ids);
						free(g.variants);
						break;
					}
					idx->games = ng;
					cap = ncap;
				}
				idx->games[idx->game_count++] = g;
			}
		}
		p = json_skip_ws(ve, end);
		if (p < end && *p == ',') p = json_skip_ws(p + 1, end);
	}
}

static void parse_games_json(archive_index *idx, const char *path) {
	size_t len = 0;
	char *data = read_whole_file(path, &len);
	if (!data) return;

	const char *p = json_skip_ws(data, data + len);
	const char *end = data + len;
	if (p < end && *p == '[') {
		parse_games_array(idx, p, end);
	} else if (p < end && *p == '{') {
		// Support wrapper object `{"games": [...]}` or `{"entries": [...]}`.
		p = json_skip_ws(p + 1, end);
		while (p < end && *p != '}') {
			char key[64];
			const char *after_key = NULL;
			if (json_parse_str_buf(p, end, key, sizeof(key), &after_key) != 0) break;
			p = json_skip_ws(after_key, end);
			if (p >= end || *p != ':') break;
			p = json_skip_ws(p + 1, end);
			const char *ve = json_skip_value(p, end);
			if (!ve) break;
			if ((strcmp(key, "games") == 0 || strcmp(key, "entries") == 0) && *p == '[') {
				parse_games_array(idx, p, ve);
				break;
			}
			p = json_skip_ws(ve, end);
			if (p < end && *p == ',') p = json_skip_ws(p + 1, end);
		}
	}
	free(data);
}

// Extract screenshot/thumbnail URL strings from a metadata `fields` JSON object.
static void extract_screenshots(str_arena *arena, const char *fields_json, const char ***out_urls, size_t *out_count) {
	*out_urls = NULL;
	*out_count = 0;
	if (!fields_json || fields_json[0] != '{') return;

	const char *end = fields_json + strlen(fields_json);
	const char *p = json_skip_ws(fields_json + 1, end);
	while (p < end && *p != '}') {
		char key[64];
		const char *after_key = NULL;
		if (json_parse_str_buf(p, end, key, sizeof(key), &after_key) != 0) break;
		p = json_skip_ws(after_key, end);
		if (p >= end || *p != ':') break;
		p = json_skip_ws(p + 1, end);
		const char *ve = json_skip_value(p, end);
		if (!ve) break;

		if ((strcmp(key, "screenshots") == 0 || strcmp(key, "era_screenshots") == 0 ||
		     strcmp(key, "thumbnails") == 0) &&
		    *p == '[') {
			const char *ap = json_skip_ws(p + 1, ve - 1);
			size_t cap = 4;
			const char **urls = malloc(cap * sizeof(*urls));
			size_t cnt = 0;
			while (urls && ap < ve - 1 && *ap != ']') {
				const char *ae = json_skip_value(ap, ve - 1);
				if (!ae) break;
				if (*ap == '"') {
					const char *ign = NULL;
					const char *u = json_parse_str_arena(arena, ap, ae, &ign);
					if (u && *u) {
						if (cnt == cap) {
							size_t ncap = cap * 2u;
							const char **nu = realloc(urls, ncap * sizeof(*nu));
							if (!nu) break;
							urls = nu;
							cap = ncap;
						}
						urls[cnt++] = u;
					}
				}
				ap = json_skip_ws(ae, ve - 1);
				if (ap < ve - 1 && *ap == ',') ap = json_skip_ws(ap + 1, ve - 1);
			}
			if (cnt > 0) {
				*out_urls = urls;
				*out_count = cnt;
				return;
			}
			free(urls);
		}

		p = json_skip_ws(ve, end);
		if (p < end && *p == ',') p = json_skip_ws(p + 1, end);
	}
}

static int parse_meta_object(str_arena *arena, const char *p, const char *end, archive_meta_epoch *out) {
	memset(out, 0, sizeof(*out));
	out->canonical_title = "";
	out->epoch = "";
	out->capture_timestamp = "";
	out->url = "";
	out->fields_json = "{}";

	p = json_skip_ws(p, end);
	if (p >= end || *p != '{') return -1;
	p = json_skip_ws(p + 1, end);
	if (p < end && *p == '}') return 0;

	for (;;) {
		char key[64];
		const char *after_key = NULL;
		if (json_parse_str_buf(p, end, key, sizeof(key), &after_key) != 0) return -1;
		p = json_skip_ws(after_key, end);
		if (p >= end || *p != ':') return -1;
		p = json_skip_ws(p + 1, end);
		const char *ve = json_skip_value(p, end);
		if (!ve) return -1;

		if (*p != 'n') {
			const char *ign = NULL;
			if (strcmp(key, "canonical_title") == 0 && *p == '"') {
				const char *s = json_parse_str_arena(arena, p, ve, &ign);
				if (s) out->canonical_title = s;
			} else if (strcmp(key, "place_id") == 0) {
				int64_t v = 0;
				if (json_parse_i64(p, ve, &v, &ign) == 0) out->place_id = v;
			} else if (strcmp(key, "epoch") == 0) {
				if (*p == '"') {
					const char *s = json_parse_str_arena(arena, p, ve, &ign);
					if (s) out->epoch = s;
				} else {
					const char *s = arena_strdup_n(arena, p, (size_t)(ve - p));
					if (s) out->epoch = s;
				}
			} else if (strcmp(key, "capture_timestamp") == 0 && *p == '"') {
				const char *s = json_parse_str_arena(arena, p, ve, &ign);
				if (s) out->capture_timestamp = s;
			} else if (strcmp(key, "url") == 0 && *p == '"') {
				const char *s = json_parse_str_arena(arena, p, ve, &ign);
				if (s) out->url = s;
			} else if (strcmp(key, "fields") == 0 && *p == '{') {
				const char *raw = arena_strdup_n(arena, p, (size_t)(ve - p));
				if (raw) out->fields_json = raw;
			}
		}

		p = json_skip_ws(ve, end);
		if (p >= end) return -1;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '}') break;
		return -1;
	}

	out->epoch_year = parse_year_from_str(out->epoch);
	if (out->epoch_year == 0) out->epoch_year = parse_year_from_str(out->capture_timestamp);
	extract_screenshots(arena, out->fields_json, &out->screenshots, &out->screenshot_count);
	return 0;
}

static void parse_metadata_jsonl(archive_index *idx, const char *path) {
	size_t len = 0;
	char *data = read_whole_file(path, &len);
	if (!data) return;

	size_t cap = 64;
	idx->metas = malloc(cap * sizeof(*idx->metas));
	if (!idx->metas) {
		free(data);
		return;
	}

	const char *p = data;
	const char *end = data + len;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *lend = nl ? nl : end;
		const char *ls = json_skip_ws(p, lend);
		if (ls < lend && *ls == '{') {
			archive_meta_epoch m;
			if (parse_meta_object(&idx->arena, ls, lend, &m) == 0) {
				if (idx->meta_count == cap) {
					size_t ncap = cap * 2u;
					archive_meta_epoch *nm = realloc(idx->metas, ncap * sizeof(*nm));
					if (!nm) {
						free(m.screenshots);
						break;
					}
					idx->metas = nm;
					cap = ncap;
				}
				idx->metas[idx->meta_count++] = m;
			}
		}
		p = nl ? nl + 1 : end;
	}
	free(data);
}

static void extract_modern_identity(str_arena *arena, const char *obj, const char *end, archive_modern *out) {
	const char *p = json_skip_ws(obj + 1, end);
	while (p < end && *p != '}') {
		char key[64];
		const char *after_key = NULL;
		if (json_parse_str_buf(p, end, key, sizeof(key), &after_key) != 0) break;
		p = json_skip_ws(after_key, end);
		if (p >= end || *p != ':') break;
		p = json_skip_ws(p + 1, end);
		const char *ve = json_skip_value(p, end);
		if (!ve) break;

		const char *ign = NULL;
		if (strcmp(key, "canonical_title") == 0 && *p == '"') {
			const char *s = json_parse_str_arena(arena, p, ve, &ign);
			if (s) out->canonical_title = s;
		} else if ((strcmp(key, "canonical_id") == 0 || strcmp(key, "slug") == 0) && *p == '"') {
			const char *s = json_parse_str_arena(arena, p, ve, &ign);
			if (s) out->canonical_id = s;
		} else if (strcmp(key, "place_id") == 0) {
			int64_t v = 0;
			if (json_parse_i64(p, ve, &v, &ign) == 0) out->place_id = v;
		}

		p = json_skip_ws(ve, end);
		if (p < end && *p == ',') p = json_skip_ws(p + 1, end);
	}
}

static void parse_modern_json(archive_index *idx, const char *path) {
	size_t len = 0;
	char *data = read_whole_file(path, &len);
	if (!data) return;

	size_t cap = 64;
	idx->moderns = malloc(cap * sizeof(*idx->moderns));
	if (!idx->moderns) {
		free(data);
		return;
	}

	const char *p = json_skip_ws(data, data + len);
	const char *end = data + len;

	if (p < end && *p == '[') {
		p = json_skip_ws(p + 1, end);
		while (p < end && *p != ']') {
			const char *ve = json_skip_value(p, end);
			if (!ve) break;
			if (*p == '{') {
				archive_modern m = {"", "", 0, NULL};
				m.raw_json = arena_strdup_n(&idx->arena, p, (size_t)(ve - p));
				extract_modern_identity(&idx->arena, p, ve, &m);
				if (m.raw_json) {
					if (idx->modern_count == cap) {
						size_t ncap = cap * 2u;
						archive_modern *nm = realloc(idx->moderns, ncap * sizeof(*nm));
						if (!nm) break;
						idx->moderns = nm;
						cap = ncap;
					}
					idx->moderns[idx->modern_count++] = m;
				}
			}
			p = json_skip_ws(ve, end);
			if (p < end && *p == ',') p = json_skip_ws(p + 1, end);
		}
	} else if (p < end && *p == '{') {
		// Map of `{ "<canonical_title>": { ... }, ... }` or wrapper `{"games": [...]}`.
		p = json_skip_ws(p + 1, end);
		while (p < end && *p != '}') {
			const char *after_key = NULL;
			const char *kstr = json_parse_str_arena(&idx->arena, p, end, &after_key);
			if (!kstr) break;
			p = json_skip_ws(after_key, end);
			if (p >= end || *p != ':') break;
			p = json_skip_ws(p + 1, end);
			const char *ve = json_skip_value(p, end);
			if (!ve) break;

			if ((strcmp(kstr, "games") == 0 || strcmp(kstr, "entries") == 0) && *p == '[') {
				const char *ap = json_skip_ws(p + 1, ve - 1);
				while (ap < ve - 1 && *ap != ']') {
					const char *ae = json_skip_value(ap, ve - 1);
					if (!ae) break;
					if (*ap == '{') {
						archive_modern m = {"", "", 0, NULL};
						m.raw_json = arena_strdup_n(&idx->arena, ap, (size_t)(ae - ap));
						extract_modern_identity(&idx->arena, ap, ae, &m);
						if (m.raw_json) {
							if (idx->modern_count == cap) {
								size_t ncap = cap * 2u;
								archive_modern *nm = realloc(idx->moderns, ncap * sizeof(*nm));
								if (!nm) break;
								idx->moderns = nm;
								cap = ncap;
							}
							idx->moderns[idx->modern_count++] = m;
						}
					}
					ap = json_skip_ws(ae, ve - 1);
					if (ap < ve - 1 && *ap == ',') ap = json_skip_ws(ap + 1, ve - 1);
				}
			} else if (*p == '{') {
				archive_modern m = {kstr, "", 0, NULL};
				m.raw_json = arena_strdup_n(&idx->arena, p, (size_t)(ve - p));
				extract_modern_identity(&idx->arena, p, ve, &m);
				if (m.canonical_title[0] == '\0') m.canonical_title = kstr;
				if (m.raw_json) {
					if (idx->modern_count == cap) {
						size_t ncap = cap * 2u;
						archive_modern *nm = realloc(idx->moderns, ncap * sizeof(*nm));
						if (!nm) break;
						idx->moderns = nm;
						cap = ncap;
					}
					idx->moderns[idx->modern_count++] = m;
				}
			}

			p = json_skip_ws(ve, end);
			if (p < end && *p == ',') p = json_skip_ws(p + 1, end);
		}
	}

	free(data);
}

// ---- Pre-sorting comparators (no globals, thread-safe) ----------------------------------------

typedef struct sort_item {
	uint32_t index;
	const archive_game *game;
} sort_item;

static int cmp_by_title(const void *a, const void *b) {
	const sort_item *sa = a;
	const sort_item *sb = b;
	int c = strcasecmp(sa->game->canonical_title, sb->game->canonical_title);
	if (c != 0) return c;
	return sa->index < sb->index ? -1 : (sa->index > sb->index ? 1 : 0);
}

static int cmp_by_year(const void *a, const void *b) {
	const sort_item *sa = a;
	const sort_item *sb = b;
	int ya = sa->game->year > 0 ? sa->game->year : INT_MAX;
	int yb = sb->game->year > 0 ? sb->game->year : INT_MAX;
	if (ya != yb) return ya < yb ? -1 : 1;
	return cmp_by_title(a, b);
}

static int cmp_by_variants(const void *a, const void *b) {
	const sort_item *sa = a;
	const sort_item *sb = b;
	if (sa->game->reported_variant_count != sb->game->reported_variant_count) {
		return sa->game->reported_variant_count > sb->game->reported_variant_count ? -1 : 1;
	}
	return cmp_by_title(a, b);
}

// ---- Index build & teardown -------------------------------------------------------------------

static void archive_index_free(archive_index *idx) {
	if (!idx) return;
	for (size_t i = 0; i < idx->game_count; i++) {
		free(idx->games[i].place_ids);
		free(idx->games[i].variants);
		free(idx->games[i].meta_indices);
	}
	for (size_t i = 0; i < idx->meta_count; i++) {
		free(idx->metas[i].screenshots);
	}
	free(idx->places);
	free(idx->games);
	free(idx->metas);
	free(idx->moderns);
	free(idx->by_title);
	free(idx->by_year);
	free(idx->by_variants);
	table_free(&idx->game_by_id);
	table_free(&idx->game_by_title);
	table_free(&idx->game_by_place_id);
	table_free(&idx->place_by_id);
	table_free(&idx->place_by_sha);
	table_free(&idx->place_by_path);
	arena_free(&idx->arena);
	free(idx);
}

static archive_index *archive_index_build(const char *manifest_path, const char *games_path, const char *metadata_path,
                                          const char *modern_path) {
	archive_index *idx = calloc(1, sizeof(*idx));
	if (!idx) return NULL;

	parse_manifest_jsonl(idx, manifest_path);
	parse_games_json(idx, games_path);
	parse_metadata_jsonl(idx, metadata_path);
	parse_modern_json(idx, modern_path);

	// Build game lookup tables.
	size_t total_pids = 0;
	for (size_t i = 0; i < idx->game_count; i++) {
		total_pids += idx->games[i].place_id_count + idx->games[i].variant_count;
	}

	if (table_init(&idx->game_by_id, idx->game_count) != 0 || table_init(&idx->game_by_title, idx->game_count) != 0 ||
	    table_init(&idx->game_by_place_id, total_pids) != 0) {
		archive_index_free(idx);
		return NULL;
	}

	for (size_t i = 0; i < idx->game_count; i++) {
		archive_game *g = &idx->games[i];
		table_insert_str(&idx->game_by_id, g->canonical_id, (uint32_t)i, key_game_id, idx);
		table_insert_str(&idx->game_by_title, g->canonical_title, (uint32_t)i, key_game_title, idx);
		for (size_t j = 0; j < g->place_id_count; j++) {
			table_insert_u64(&idx->game_by_place_id, (uint64_t)g->place_ids[j], (uint32_t)i);
		}
	}
	// Index variant place_id_guess values after explicit place_ids so explicit mappings keep priority.
	for (size_t i = 0; i < idx->game_count; i++) {
		archive_game *g = &idx->games[i];
		for (size_t j = 0; j < g->variant_count; j++) {
			if (g->variants[j].place_id_guess > 0) {
				table_insert_u64(&idx->game_by_place_id, (uint64_t)g->variants[j].place_id_guess, (uint32_t)i);
			}
		}
	}

	// Link metadata epochs to games.
	for (size_t i = 0; i < idx->meta_count; i++) {
		const archive_meta_epoch *m = &idx->metas[i];
		int32_t gi = -1;
		if (m->canonical_title[0] != '\0') {
			gi = table_find_str(&idx->game_by_title, m->canonical_title, key_game_title, idx);
			if (gi < 0) gi = table_find_str(&idx->game_by_id, m->canonical_title, key_game_id, idx);
		}
		if (gi < 0 && m->place_id > 0) gi = table_find_u64(&idx->game_by_place_id, (uint64_t)m->place_id);
		if (gi < 0) continue;

		archive_game *g = &idx->games[gi];
		uint32_t *nm = realloc(g->meta_indices, (g->meta_count + 1u) * sizeof(*nm));
		if (!nm) continue;
		g->meta_indices = nm;
		g->meta_indices[g->meta_count++] = (uint32_t)i;
	}

	// Select primary era-accurate metadata epoch for each game.
	for (size_t i = 0; i < idx->game_count; i++) {
		archive_game *g = &idx->games[i];
		if (g->meta_count == 0) continue;
		int32_t best = (int32_t)g->meta_indices[0];
		int best_score = -1;
		for (size_t j = 0; j < g->meta_count; j++) {
			uint32_t mi = g->meta_indices[j];
			const archive_meta_epoch *m = &idx->metas[mi];
			int score = 0;
			if (g->era[0] != '\0' && m->epoch[0] != '\0' && strcasecmp(g->era, m->epoch) == 0) {
				score = 3;
			} else if (g->year > 0 && m->epoch_year == g->year) {
				score = 2;
			} else if (m->epoch_year > 0) {
				score = 1;
			}
			if (score > best_score) {
				best_score = score;
				best = (int32_t)mi;
			}
		}
		g->primary_meta_idx = best;
	}

	// Link modern parity records to games.
	for (size_t i = 0; i < idx->modern_count; i++) {
		const archive_modern *mod = &idx->moderns[i];
		int32_t gi = -1;
		if (mod->canonical_id[0] != '\0') gi = table_find_str(&idx->game_by_id, mod->canonical_id, key_game_id, idx);
		if (gi < 0 && mod->canonical_title[0] != '\0') {
			gi = table_find_str(&idx->game_by_title, mod->canonical_title, key_game_title, idx);
			if (gi < 0) gi = table_find_str(&idx->game_by_id, mod->canonical_title, key_game_id, idx);
		}
		if (gi < 0 && mod->place_id > 0) gi = table_find_u64(&idx->game_by_place_id, (uint64_t)mod->place_id);
		if (gi >= 0 && idx->games[gi].modern_idx < 0) {
			idx->games[gi].modern_idx = (int32_t)i;
		}
	}

	// Build pre-sorted index arrays so listing requests do zero heap allocations.
	if (idx->game_count > 0) {
		idx->by_title = malloc(idx->game_count * sizeof(*idx->by_title));
		idx->by_year = malloc(idx->game_count * sizeof(*idx->by_year));
		idx->by_variants = malloc(idx->game_count * sizeof(*idx->by_variants));
		sort_item *tmp = malloc(idx->game_count * sizeof(*tmp));
		if (!idx->by_title || !idx->by_year || !idx->by_variants || !tmp) {
			free(tmp);
			archive_index_free(idx);
			return NULL;
		}

		for (size_t i = 0; i < idx->game_count; i++) {
			tmp[i].index = (uint32_t)i;
			tmp[i].game = &idx->games[i];
		}
		qsort(tmp, idx->game_count, sizeof(*tmp), cmp_by_title);
		for (size_t i = 0; i < idx->game_count; i++) idx->by_title[i] = tmp[i].index;

		qsort(tmp, idx->game_count, sizeof(*tmp), cmp_by_year);
		for (size_t i = 0; i < idx->game_count; i++) idx->by_year[i] = tmp[i].index;

		qsort(tmp, idx->game_count, sizeof(*tmp), cmp_by_variants);
		for (size_t i = 0; i < idx->game_count; i++) idx->by_variants[i] = tmp[i].index;

		free(tmp);
	}

	return idx;
}

static void archive_maybe_reload(archive_state *st, int force) {
	file_sig cur[4];
	cur[0] = stat_file(st->manifest_path);
	cur[1] = stat_file(st->games_path);
	cur[2] = stat_file(st->metadata_path);
	cur[3] = stat_file(st->modern_path);

	if (!force) {
		pthread_rwlock_rdlock(&st->lock);
		int same = st->idx != NULL && file_sig_equal(&cur[0], &st->sigs[0]) && file_sig_equal(&cur[1], &st->sigs[1]) &&
		           file_sig_equal(&cur[2], &st->sigs[2]) && file_sig_equal(&cur[3], &st->sigs[3]);
		pthread_rwlock_unlock(&st->lock);
		if (same) return;
	}

	// Build outside the write lock so readers are never stalled during parsing.
	archive_index *fresh = archive_index_build(st->manifest_path, st->games_path, st->metadata_path, st->modern_path);
	if (!fresh) return;

	pthread_rwlock_wrlock(&st->lock);
	archive_index *old = st->idx;
	st->idx = fresh;
	for (int i = 0; i < 4; i++) st->sigs[i] = cur[i];
	pthread_rwlock_unlock(&st->lock);

	archive_index_free(old);
}

// ---- JSON emitters (write directly into hw_app_http_resp) -------------------------------------

static int has_path_traversal(const char *s) {
	if (!s || !*s) return 0;
	if (s[0] == '/' || strchr(s, '\\') != NULL) return 1;
	const char *p = s;
	while (*p) {
		if (p[0] == '.' && p[1] == '.' && (p[2] == '\0' || p[2] == '/')) return 1;
		const char *slash = strchr(p, '/');
		if (!slash) break;
		p = slash + 1;
	}
	return 0;
}

static int str_ends_with_ci(const char *s, const char *suffix) {
	if (!s || !suffix) return 0;
	size_t slen = strlen(s);
	size_t suflen = strlen(suffix);
	if (slen < suflen) return 0;
	if (suflen == 0) return 1;
	unsigned char a = (unsigned char)s[slen - 1];
	unsigned char b = (unsigned char)suffix[suflen - 1];
	if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + 32);
	if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + 32);
	if (a != b) return 0;
	return strcasecmp(s + slen - suflen, suffix) == 0;
}

static int is_place_variant(const archive_place *pl) {
	if (!pl) return 0;
	if (pl->kind && pl->kind[0] != '\0') {
		if (strcasecmp(pl->kind, "rbxl") == 0 || strcasecmp(pl->kind, "rbxlx") == 0) return 1;
	}
	return str_ends_with_ci(pl->name, ".rbxl") || str_ends_with_ci(pl->name, ".rbxlx") ||
	       str_ends_with_ci(pl->item_path, ".rbxl") || str_ends_with_ci(pl->item_path, ".rbxlx");
}

static int emit_place_ex(hw_app_http_resp *resp, const archive_place *pl, int include_place_id, int64_t pid_override) {
	if (resp_putc(resp, '{') != 0) return -1;
	if (include_place_id) {
		int64_t pid = pl->place_id_guess > 0 ? pl->place_id_guess : pid_override;
		if (resp_puts(resp, "\"place_id\":") != 0 || resp_i64(resp, pid) != 0 || resp_putc(resp, ',') != 0) {
			return -1;
		}
	}
	if (resp_puts(resp, "\"name\":") != 0 || resp_json_str(resp, pl->name) != 0 ||
	    resp_puts(resp, ",\"bytes\":") != 0 || resp_u64(resp, pl->bytes) != 0 || resp_puts(resp, ",\"item\":") != 0 ||
	    resp_json_str(resp, pl->item) != 0 || resp_puts(resp, ",\"item_path\":") != 0 ||
	    resp_json_str(resp, pl->item_path) != 0 || resp_puts(resp, ",\"sha256\":") != 0 ||
	    resp_json_str(resp, pl->sha256) != 0 || resp_puts(resp, ",\"year\":") != 0 || resp_i64(resp, pl->year) != 0 ||
	    resp_puts(resp, ",\"version_tag\":") != 0 || resp_json_str(resp, pl->version_tag) != 0 ||
	    resp_puts(resp, ",\"kind\":") != 0 || resp_json_str(resp, pl->kind) != 0 ||
	    resp_puts(resp, ",\"place_id_guess\":") != 0 || resp_i64(resp, pl->place_id_guess) != 0 ||
	    resp_puts(resp, ",\"url\":") != 0 || resp_json_str(resp, pl->url) != 0 || resp_putc(resp, '}') != 0) {
		return -1;
	}
	return 0;
}

static int emit_place(hw_app_http_resp *resp, const archive_place *pl, int include_place_id) {
	return emit_place_ex(resp, pl, include_place_id, 0);
}

static int emit_meta_epoch(hw_app_http_resp *resp, const archive_meta_epoch *m) {
	if (resp_puts(resp, "{\"epoch\":") != 0 || resp_json_str(resp, m->epoch) != 0 ||
	    resp_puts(resp, ",\"capture_timestamp\":") != 0 || resp_json_str(resp, m->capture_timestamp) != 0 ||
	    resp_puts(resp, ",\"url\":") != 0 || resp_json_str(resp, m->url) != 0 ||
	    resp_puts(resp, ",\"place_id\":") != 0 || resp_i64(resp, m->place_id) != 0 ||
	    resp_puts(resp, ",\"fields\":") != 0 ||
	    resp_puts(resp, (m->fields_json && m->fields_json[0]) ? m->fields_json : "{}") != 0 ||
	    resp_putc(resp, '}') != 0) {
		return -1;
	}
	return 0;
}

static int emit_game_summary(hw_app_http_resp *resp, const archive_index *idx, const archive_game *g, int view_modern) {
	if (resp_puts(resp, "{\"canonical_id\":") != 0 || resp_json_str(resp, g->canonical_id) != 0 ||
	    resp_puts(resp, ",\"canonical_title\":") != 0 || resp_json_str(resp, g->canonical_title) != 0 ||
	    resp_puts(resp, ",\"era\":") != 0 || resp_json_str(resp, g->era) != 0 || resp_puts(resp, ",\"year\":") != 0 ||
	    resp_i64(resp, g->year) != 0 || resp_puts(resp, ",\"place_ids\":[") != 0) {
		return -1;
	}
	for (size_t i = 0; i < g->place_id_count; i++) {
		if (i > 0 && resp_putc(resp, ',') != 0) return -1;
		if (resp_i64(resp, g->place_ids[i]) != 0) return -1;
	}
	if (resp_puts(resp, "],\"has_uncopylocked\":") != 0 ||
	    resp_puts(resp, g->has_uncopylocked ? "true" : "false") != 0 || resp_puts(resp, ",\"variant_count\":") != 0 ||
	    resp_u64(resp, g->reported_variant_count) != 0 || resp_puts(resp, ",\"primary\":") != 0 ||
	    resp_puts(resp, (g->primary_json && g->primary_json[0]) ? g->primary_json : "null") != 0 ||
	    resp_puts(resp, ",\"metadata\":") != 0) {
		return -1;
	}
	if (g->primary_meta_idx >= 0) {
		if (emit_meta_epoch(resp, &idx->metas[g->primary_meta_idx]) != 0) return -1;
	} else {
		if (resp_puts(resp, "null") != 0) return -1;
	}
	if (resp_puts(resp, ",\"has_modern\":") != 0 || resp_puts(resp, g->modern_idx >= 0 ? "true" : "false") != 0) {
		return -1;
	}
	if (view_modern) {
		if (resp_puts(resp, ",\"modern\":") != 0) return -1;
		if (g->modern_idx >= 0 && idx->moderns[g->modern_idx].raw_json) {
			if (resp_puts(resp, idx->moderns[g->modern_idx].raw_json) != 0) return -1;
		} else {
			if (resp_puts(resp, "null") != 0) return -1;
		}
	}
	return resp_putc(resp, '}');
}

// ---- File-backed request handlers (zero per-request heap allocs beyond resp->body) ------------

static int game_matches_filter(const archive_game *g, const char *era, int era_year, int has_uncopylocked_filter,
                               int uncopylocked_val, const char *q) {
	if (era && *era) {
		int ok = 0;
		if (g->era[0] != '\0' && (strcasecmp(g->era, era) == 0 || str_contains_ci(g->era, era))) ok = 1;
		if (!ok && era_year > 0 && g->year == era_year) ok = 1;
		if (!ok) return 0;
	}
	if (has_uncopylocked_filter && (g->has_uncopylocked ? 1 : 0) != uncopylocked_val) return 0;
	if (q && *q) {
		if (!str_contains_ci(g->canonical_title, q) && !str_contains_ci(g->canonical_id, q)) return 0;
	}
	return 1;
}

static const archive_game *find_game_by_param(const archive_index *idx, const char *raw_id) {
	char decoded[256];
	if (pct_decode(raw_id, strlen(raw_id), 0, decoded, sizeof(decoded)) != 0 || decoded[0] == '\0' ||
	    has_path_traversal(decoded)) {
		return NULL;
	}
	int32_t gi = table_find_str(&idx->game_by_id, decoded, key_game_id, idx);
	if (gi < 0) gi = table_find_str(&idx->game_by_title, decoded, key_game_title, idx);
	if (gi < 0) {
		int64_t pid = 0;
		if (parse_i64_strict(decoded, &pid) == 0 && pid > 0) {
			gi = table_find_u64(&idx->game_by_place_id, (uint64_t)pid);
		}
	}
	return gi >= 0 ? &idx->games[gi] : NULL;
}

static int parse_view_param(const char *query, int *out_modern) {
	*out_modern = 0;
	char view[32];
	int rc = query_param(query, "view", view, sizeof(view));
	if (rc < 0) return -1;
	if (rc == 0 || view[0] == '\0' || strcmp(view, "era") == 0) return 0;
	if (strcmp(view, "modern") == 0) {
		*out_modern = 1;
		return 0;
	}
	return -1;
}

static int file_handle_list_games(archive_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int64_t page = 1;
	int64_t limit = HW_ROBLOX_ARCHIVE_DEFAULT_LIMIT;
	char era[64] = "";
	char q[128] = "";
	char sort_name[32] = "title";
	char tmp[64];
	int has_uncopy = 0;
	int uncopy_val = 0;
	int view_modern = 0;

	int rc = query_param(req->query, "page", tmp, sizeof(tmp));
	if (rc < 0) return resp_err(resp, 400, "invalid page parameter");
	if (rc == 1 && tmp[0] != '\0') {
		if (parse_i64_strict(tmp, &page) != 0 || page < 1) return resp_err(resp, 400, "invalid page parameter");
	}

	rc = query_param(req->query, "limit", tmp, sizeof(tmp));
	if (rc < 0) return resp_err(resp, 400, "invalid limit parameter");
	if (rc == 1 && tmp[0] != '\0') {
		if (parse_i64_strict(tmp, &limit) != 0 || limit < 1) return resp_err(resp, 400, "invalid limit parameter");
		if (limit > HW_ROBLOX_ARCHIVE_MAX_LIMIT) limit = HW_ROBLOX_ARCHIVE_MAX_LIMIT;
	}

	if (query_param(req->query, "era", era, sizeof(era)) < 0) return resp_err(resp, 400, "invalid era parameter");
	if (query_param(req->query, "q", q, sizeof(q)) < 0) return resp_err(resp, 400, "invalid q parameter");

	rc = query_param(req->query, "uncopylocked", tmp, sizeof(tmp));
	if (rc < 0) return resp_err(resp, 400, "invalid uncopylocked parameter");
	if (rc == 1 && tmp[0] != '\0') {
		if (strcmp(tmp, "1") == 0 || strcasecmp(tmp, "true") == 0) {
			has_uncopy = 1;
			uncopy_val = 1;
		} else if (strcmp(tmp, "0") == 0 || strcasecmp(tmp, "false") == 0) {
			has_uncopy = 1;
			uncopy_val = 0;
		} else {
			return resp_err(resp, 400, "invalid uncopylocked parameter");
		}
	}

	rc = query_param(req->query, "sort", tmp, sizeof(tmp));
	if (rc < 0) return resp_err(resp, 400, "invalid sort parameter");
	if (rc == 1 && tmp[0] != '\0') {
		if (strcmp(tmp, "title") == 0) {
			snprintf(sort_name, sizeof(sort_name), "title");
		} else if (strcmp(tmp, "year") == 0) {
			snprintf(sort_name, sizeof(sort_name), "year");
		} else if (strcmp(tmp, "variant_count") == 0) {
			snprintf(sort_name, sizeof(sort_name), "variant_count");
		} else {
			return resp_err(resp, 400, "invalid sort parameter");
		}
	}

	if (parse_view_param(req->query, &view_modern) != 0) return resp_err(resp, 400, "invalid view parameter");

	int era_year = parse_year_from_str(era);

	archive_maybe_reload(st, 0);
	pthread_rwlock_rdlock(&st->lock);
	const archive_index *idx = st->idx;
	const uint32_t *order = NULL;
	if (idx && idx->game_count > 0) {
		if (strcmp(sort_name, "year") == 0) {
			order = idx->by_year;
		} else if (strcmp(sort_name, "variant_count") == 0) {
			order = idx->by_variants;
		} else {
			order = idx->by_title;
		}
	}

	// Pass 1: count matching games (zero heap allocation).
	size_t total = 0;
	if (idx && order) {
		for (size_t i = 0; i < idx->game_count; i++) {
			const archive_game *g = &idx->games[order[i]];
			if (game_matches_filter(g, era, era_year, has_uncopy, uncopy_val, q)) total++;
		}
	}

	size_t total_pages = total > 0 ? (total + (size_t)limit - 1u) / (size_t)limit : 0;
	int page_in_range = (total > 0 && (uint64_t)(page - 1) < (uint64_t)total_pages);
	size_t offset = page_in_range ? (size_t)(page - 1) * (size_t)limit : 0;

	resp_begin_json(resp, 200);
	int err = 0;
	if (resp_puts(resp, "{\"page\":") != 0 || resp_i64(resp, page) != 0 || resp_puts(resp, ",\"limit\":") != 0 ||
	    resp_i64(resp, limit) != 0 || resp_puts(resp, ",\"total\":") != 0 || resp_u64(resp, total) != 0 ||
	    resp_puts(resp, ",\"total_pages\":") != 0 || resp_u64(resp, total_pages) != 0 ||
	    resp_puts(resp, ",\"sort\":") != 0 || resp_json_str(resp, sort_name) != 0 ||
	    resp_puts(resp, ",\"view\":") != 0 || resp_json_str(resp, view_modern ? "modern" : "era") != 0 ||
	    resp_puts(resp, ",\"games\":[") != 0) {
		err = -1;
	}

	// Pass 2: emit the requested page directly into resp->body.
	if (!err && idx && order && page_in_range && offset < total) {
		size_t matched = 0;
		size_t emitted = 0;
		for (size_t i = 0; i < idx->game_count && emitted < (size_t)limit; i++) {
			const archive_game *g = &idx->games[order[i]];
			if (!game_matches_filter(g, era, era_year, has_uncopy, uncopy_val, q)) continue;
			if (matched >= offset) {
				if (emitted > 0 && resp_putc(resp, ',') != 0) {
					err = -1;
					break;
				}
				if (emit_game_summary(resp, idx, g, view_modern) != 0) {
					err = -1;
					break;
				}
				emitted++;
			}
			matched++;
		}
	}

	if (!err && resp_puts(resp, "]}") != 0) err = -1;
	pthread_rwlock_unlock(&st->lock);
	return err == 0 ? 1 : -1;
}

static int file_handle_game_detail(archive_state *st, const hw_app_http_req *req, const char *raw_id,
                                   hw_app_http_resp *resp) {
	int view_modern = 0;
	if (parse_view_param(req->query, &view_modern) != 0) return resp_err(resp, 400, "invalid view parameter");

	archive_maybe_reload(st, 0);
	pthread_rwlock_rdlock(&st->lock);
	const archive_index *idx = st->idx;
	const archive_game *g = idx ? find_game_by_param(idx, raw_id) : NULL;
	if (!g) {
		pthread_rwlock_unlock(&st->lock);
		return resp_err(resp, 404, "game not found");
	}

	resp_begin_json(resp, 200);
	int err = 0;
	if (resp_puts(resp, "{\"canonical_id\":") != 0 || resp_json_str(resp, g->canonical_id) != 0 ||
	    resp_puts(resp, ",\"canonical_title\":") != 0 || resp_json_str(resp, g->canonical_title) != 0 ||
	    resp_puts(resp, ",\"era\":") != 0 || resp_json_str(resp, g->era) != 0 || resp_puts(resp, ",\"year\":") != 0 ||
	    resp_i64(resp, g->year) != 0 || resp_puts(resp, ",\"view\":") != 0 ||
	    resp_json_str(resp, view_modern ? "modern" : "era") != 0 || resp_puts(resp, ",\"place_ids\":[") != 0) {
		err = -1;
	}
	for (size_t i = 0; !err && i < g->place_id_count; i++) {
		if (i > 0 && resp_putc(resp, ',') != 0) err = -1;
		if (!err && resp_i64(resp, g->place_ids[i]) != 0) err = -1;
	}
	if (!err &&
	    (resp_puts(resp, "],\"has_uncopylocked\":") != 0 ||
	     resp_puts(resp, g->has_uncopylocked ? "true" : "false") != 0 || resp_puts(resp, ",\"variant_count\":") != 0 ||
	     resp_u64(resp, g->reported_variant_count) != 0 || resp_puts(resp, ",\"primary\":") != 0 ||
	     resp_puts(resp, (g->primary_json && g->primary_json[0]) ? g->primary_json : "null") != 0 ||
	     resp_puts(resp, ",\"metadata\":") != 0)) {
		err = -1;
	}
	if (!err) {
		if (g->primary_meta_idx >= 0) {
			if (emit_meta_epoch(resp, &idx->metas[g->primary_meta_idx]) != 0) err = -1;
		} else if (resp_puts(resp, "null") != 0) {
			err = -1;
		}
	}
	if (!err && resp_puts(resp, ",\"epochs\":[") != 0) err = -1;
	for (size_t i = 0; !err && i < g->meta_count; i++) {
		if (i > 0 && resp_putc(resp, ',') != 0) err = -1;
		if (!err && emit_meta_epoch(resp, &idx->metas[g->meta_indices[i]]) != 0) err = -1;
	}
	if (!err && resp_puts(resp, "],\"era_screenshots\":[") != 0) err = -1;
	if (!err) {
		size_t emitted_ss = 0;
		for (size_t i = 0; !err && i < g->meta_count; i++) {
			const archive_meta_epoch *m = &idx->metas[g->meta_indices[i]];
			for (size_t j = 0; j < m->screenshot_count; j++) {
				if (emitted_ss > 0 && resp_putc(resp, ',') != 0) {
					err = -1;
					break;
				}
				if (resp_json_str(resp, m->screenshots[j]) != 0) {
					err = -1;
					break;
				}
				emitted_ss++;
			}
		}
	}
	if (!err && resp_puts(resp, "],\"variants\":[") != 0) err = -1;
	for (size_t i = 0; !err && i < g->variant_count; i++) {
		if (i > 0 && resp_putc(resp, ',') != 0) err = -1;
		if (!err && emit_place(resp, &g->variants[i], 0) != 0) err = -1;
	}
	if (!err &&
	    (resp_puts(resp, "],\"has_modern\":") != 0 || resp_puts(resp, g->modern_idx >= 0 ? "true" : "false") != 0)) {
		err = -1;
	}
	if (!err && view_modern) {
		const char *mod_json = (g->modern_idx >= 0 && idx->moderns[g->modern_idx].raw_json)
		                           ? idx->moderns[g->modern_idx].raw_json
		                           : "null";
		const char *era_fields = (g->primary_meta_idx >= 0 && idx->metas[g->primary_meta_idx].fields_json)
		                             ? idx->metas[g->primary_meta_idx].fields_json
		                             : "null";
		if (resp_puts(resp, ",\"modern\":") != 0 || resp_puts(resp, mod_json) != 0 ||
		    resp_puts(resp, ",\"modern_diff\":{\"era\":") != 0 || resp_puts(resp, era_fields) != 0 ||
		    resp_puts(resp, ",\"modern\":") != 0 || resp_puts(resp, mod_json) != 0 || resp_putc(resp, '}') != 0) {
			err = -1;
		}
	}
	if (!err && resp_putc(resp, '}') != 0) err = -1;
	pthread_rwlock_unlock(&st->lock);
	return err == 0 ? 1 : -1;
}

static int file_handle_game_variants(archive_state *st, const char *raw_id, hw_app_http_resp *resp) {
	archive_maybe_reload(st, 0);
	pthread_rwlock_rdlock(&st->lock);
	const archive_index *idx = st->idx;
	const archive_game *g = idx ? find_game_by_param(idx, raw_id) : NULL;
	if (!g) {
		pthread_rwlock_unlock(&st->lock);
		return resp_err(resp, 404, "game not found");
	}

	resp_begin_json(resp, 200);
	int err = 0;
	if (resp_puts(resp, "{\"canonical_id\":") != 0 || resp_json_str(resp, g->canonical_id) != 0 ||
	    resp_puts(resp, ",\"canonical_title\":") != 0 || resp_json_str(resp, g->canonical_title) != 0 ||
	    resp_puts(resp, ",\"variant_count\":") != 0 || resp_u64(resp, g->variant_count) != 0 ||
	    resp_puts(resp, ",\"variants\":[") != 0) {
		err = -1;
	}
	for (size_t i = 0; !err && i < g->variant_count; i++) {
		if (i > 0 && resp_putc(resp, ',') != 0) err = -1;
		if (!err && emit_place(resp, &g->variants[i], 0) != 0) err = -1;
	}
	if (!err && resp_puts(resp, "]}") != 0) err = -1;
	pthread_rwlock_unlock(&st->lock);
	return err == 0 ? 1 : -1;
}

static int file_handle_place_detail(archive_state *st, const char *raw_id, hw_app_http_resp *resp) {
	char decoded[ARCHIVE_PATH_CAP];
	if (pct_decode(raw_id, strlen(raw_id), 0, decoded, sizeof(decoded)) != 0 || decoded[0] == '\0' ||
	    has_path_traversal(decoded)) {
		return resp_err(resp, 400, "invalid place id");
	}

	archive_maybe_reload(st, 0);
	pthread_rwlock_rdlock(&st->lock);
	const archive_index *idx = st->idx;
	const archive_place *found = NULL;
	int64_t pid = 0;
	if (idx) {
		int32_t pi = -1;
		if (parse_i64_strict(decoded, &pid) == 0 && pid > 0) {
			pi = table_find_u64(&idx->place_by_id, (uint64_t)pid);
		}
		if (pi < 0) pi = table_find_str(&idx->place_by_sha, decoded, key_place_sha, idx);
		if (pi < 0) pi = table_find_str(&idx->place_by_path, decoded, key_place_path, idx);
		if (pi >= 0) {
			found = &idx->places[pi];
		} else if (pid > 0) {
			int32_t gi = table_find_u64(&idx->game_by_place_id, (uint64_t)pid);
			if (gi >= 0 && idx->games[gi].variant_count > 0) {
				const archive_game *g = &idx->games[gi];
				const archive_place *place_fallback = NULL;
				for (size_t i = 0; i < g->variant_count; i++) {
					const archive_place *v = &g->variants[i];
					if (v->place_id_guess == pid) {
						found = v;
						break;
					}
					if (!place_fallback && is_place_variant(v)) place_fallback = v;
				}
				if (!found) found = place_fallback ? place_fallback : &g->variants[0];
			}
		}
		if (!found) {
			for (size_t gi = 0; !found && gi < idx->game_count; gi++) {
				const archive_game *g = &idx->games[gi];
				for (size_t vi = 0; vi < g->variant_count; vi++) {
					const archive_place *v = &g->variants[vi];
					if ((v->sha256[0] != '\0' && strcasecmp(v->sha256, decoded) == 0) ||
					    (v->item_path[0] != '\0' && strcasecmp(v->item_path, decoded) == 0)) {
						found = v;
						break;
					}
				}
			}
		}
	}
	if (!found) {
		pthread_rwlock_unlock(&st->lock);
		return resp_err(resp, 404, "place not found");
	}

	resp_begin_json(resp, 200);
	int err = emit_place_ex(resp, found, 1, pid);
	pthread_rwlock_unlock(&st->lock);
	return err == 0 ? 1 : -1;
}

// ---- Optional Postgres-backed variant (when host->pg is provided) -----------------------------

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
	memset(out, 0, sizeof(*out));
	if (!pg || !pg->ops || !pg->ops->exec_params) return -1;
	return pg->ops->exec_params(pg->impl, sql, nparams, params, out);
}

static const char *pg_col(const hw_app_pg_row *row, size_t idx, const char *fallback) {
	if (!row || idx >= row->col_count || !row->cols || !row->cols[idx]) return fallback;
	return row->cols[idx];
}

static const char *pg_col_nonempty(const hw_app_pg_row *row, size_t idx, const char *fallback) {
	const char *s = pg_col(row, idx, fallback);
	return (s && s[0] != '\0') ? s : fallback;
}

static void pg_ensure_schema(archive_state *st) {
	if (!st->pg) return;
	pthread_rwlock_rdlock(&st->lock);
	int ready = st->pg_schema_ready;
	pthread_rwlock_unlock(&st->lock);
	if (ready) return;

	pthread_rwlock_wrlock(&st->lock);
	if (st->pg_schema_ready) {
		pthread_rwlock_unlock(&st->lock);
		return;
	}
	static const char ddl_games[] =
	    "CREATE TABLE IF NOT EXISTS roblox_archive_games ("
	    "canonical_id TEXT PRIMARY KEY, canonical_title TEXT NOT NULL, era TEXT NOT NULL DEFAULT '', "
	    "year INTEGER NOT NULL DEFAULT 0, place_ids_json TEXT NOT NULL DEFAULT '[]', "
	    "has_uncopylocked BOOLEAN NOT NULL DEFAULT FALSE, variant_count INTEGER NOT NULL DEFAULT 0, "
	    "primary_json TEXT NOT NULL DEFAULT 'null', variants_json TEXT NOT NULL DEFAULT '[]')";
	static const char ddl_places[] =
	    "CREATE TABLE IF NOT EXISTS roblox_archive_places ("
	    "place_id BIGINT PRIMARY KEY, item TEXT NOT NULL DEFAULT '', item_path TEXT NOT NULL DEFAULT '', "
	    "name TEXT NOT NULL DEFAULT '', bytes BIGINT NOT NULL DEFAULT 0, kind TEXT NOT NULL DEFAULT '', "
	    "year INTEGER NOT NULL DEFAULT 0, version_tag TEXT NOT NULL DEFAULT '', url TEXT NOT NULL DEFAULT '', "
	    "sha256 TEXT NOT NULL DEFAULT '')";
	static const char ddl_metadata[] =
	    "CREATE TABLE IF NOT EXISTS roblox_archive_metadata ("
	    "canonical_id TEXT NOT NULL, place_id BIGINT NOT NULL DEFAULT 0, epoch TEXT NOT NULL DEFAULT '', "
	    "capture_timestamp TEXT NOT NULL DEFAULT '', url TEXT NOT NULL DEFAULT '', "
	    "fields_json TEXT NOT NULL DEFAULT '{}', screenshots_json TEXT NOT NULL DEFAULT '[]')";
	static const char ddl_modern[] =
	    "CREATE TABLE IF NOT EXISTS roblox_archive_modern ("
	    "canonical_id TEXT PRIMARY KEY, place_id BIGINT NOT NULL DEFAULT 0, modern_json TEXT NOT NULL DEFAULT '{}')";
	static const char *const ddl[] = {ddl_games, ddl_places, ddl_metadata, ddl_modern};
	for (size_t i = 0; i < sizeof(ddl) / sizeof(ddl[0]); i++) {
		hw_app_pg_result r;
		if (pg_exec(st->pg, ddl[i], 0, NULL, &r) != 0) {
			pg_result_free(&r);
			pthread_rwlock_unlock(&st->lock);
			return;
		}
		pg_result_free(&r);
	}
	st->pg_schema_ready = 1;
	pthread_rwlock_unlock(&st->lock);
}

static int file_has_games(archive_state *st);
static int pg_has_games(archive_state *st);

static int pg_handle_list_games(archive_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int64_t page = 1;
	int64_t limit = HW_ROBLOX_ARCHIVE_DEFAULT_LIMIT;
	char era[64] = "";
	char q[128] = "";
	char sort_name[32] = "title";
	char tmp[64];
	char uncopy_param[8] = "";
	int view_modern = 0;

	int rc = query_param(req->query, "page", tmp, sizeof(tmp));
	if (rc < 0) return resp_err(resp, 400, "invalid page parameter");
	if (rc == 1 && tmp[0] != '\0' && (parse_i64_strict(tmp, &page) != 0 || page < 1)) {
		return resp_err(resp, 400, "invalid page parameter");
	}
	rc = query_param(req->query, "limit", tmp, sizeof(tmp));
	if (rc < 0) return resp_err(resp, 400, "invalid limit parameter");
	if (rc == 1 && tmp[0] != '\0') {
		if (parse_i64_strict(tmp, &limit) != 0 || limit < 1) return resp_err(resp, 400, "invalid limit parameter");
		if (limit > HW_ROBLOX_ARCHIVE_MAX_LIMIT) limit = HW_ROBLOX_ARCHIVE_MAX_LIMIT;
	}
	if (query_param(req->query, "era", era, sizeof(era)) < 0) return resp_err(resp, 400, "invalid era parameter");
	if (query_param(req->query, "q", q, sizeof(q)) < 0) return resp_err(resp, 400, "invalid q parameter");
	rc = query_param(req->query, "uncopylocked", tmp, sizeof(tmp));
	if (rc < 0) return resp_err(resp, 400, "invalid uncopylocked parameter");
	if (rc == 1 && tmp[0] != '\0') {
		if (strcmp(tmp, "1") == 0 || strcasecmp(tmp, "true") == 0) {
			snprintf(uncopy_param, sizeof(uncopy_param), "true");
		} else if (strcmp(tmp, "0") == 0 || strcasecmp(tmp, "false") == 0) {
			snprintf(uncopy_param, sizeof(uncopy_param), "false");
		} else {
			return resp_err(resp, 400, "invalid uncopylocked parameter");
		}
	}
	rc = query_param(req->query, "sort", tmp, sizeof(tmp));
	if (rc < 0) return resp_err(resp, 400, "invalid sort parameter");
	if (rc == 1 && tmp[0] != '\0') {
		if (strcmp(tmp, "title") == 0) {
			snprintf(sort_name, sizeof(sort_name), "title");
		} else if (strcmp(tmp, "year") == 0) {
			snprintf(sort_name, sizeof(sort_name), "year");
		} else if (strcmp(tmp, "variant_count") == 0) {
			snprintf(sort_name, sizeof(sort_name), "variant_count");
		} else {
			return resp_err(resp, 400, "invalid sort parameter");
		}
	}
	if (parse_view_param(req->query, &view_modern) != 0) return resp_err(resp, 400, "invalid view parameter");

	pg_ensure_schema(st);

	const char *order_sql = "ORDER BY lower(g.canonical_title) ASC";
	if (strcmp(sort_name, "year") == 0) order_sql = "ORDER BY g.year ASC, lower(g.canonical_title) ASC";
	if (strcmp(sort_name, "variant_count") == 0) {
		order_sql = "ORDER BY g.variant_count DESC, lower(g.canonical_title) ASC";
	}

	int64_t offset = INT64_MAX;
	if ((uint64_t)(page - 1) <= (uint64_t)INT64_MAX / (uint64_t)limit) {
		offset = (page - 1) * limit;
	}

	char lim_str[32];
	char off_str[32];
	snprintf(lim_str, sizeof(lim_str), "%" PRId64, limit);
	snprintf(off_str, sizeof(off_str), "%" PRId64, offset);

	char sql[1024];
	snprintf(sql, sizeof(sql),
	         "SELECT g.canonical_id, g.canonical_title, g.era, g.year, g.place_ids_json, g.has_uncopylocked, "
	         "g.variant_count, g.primary_json, COUNT(*) OVER() AS total_count, "
	         "COALESCE((SELECT m.modern_json FROM roblox_archive_modern m WHERE m.canonical_id = g.canonical_id "
	         "LIMIT 1), '') "
	         "FROM roblox_archive_games g "
	         "WHERE ($1 = '' OR g.era ILIKE '%%' || $1 || '%%') "
	         "AND ($2 = '' OR g.has_uncopylocked = ($2::boolean)) "
	         "AND ($3 = '' OR g.canonical_title ILIKE '%%' || $3 || '%%' OR g.canonical_id ILIKE '%%' || $3 || '%%') "
	         "%s LIMIT $4::int OFFSET $5::int",
	         order_sql);

	const char *params[5] = {era, uncopy_param, q, lim_str, off_str};
	hw_app_pg_result res;
	if (pg_exec(st->pg, sql, 5, params, &res) != 0) {
		pg_result_free(&res);
		if (file_has_games(st)) {
			return file_handle_list_games(st, req, resp);
		}
		return resp_err(resp, 503, "database query failed");
	}

	int64_t total = 0;
	if (res.row_count > 0) (void)parse_i64_strict(pg_col(&res.rows[0], 8, "0"), &total);
	if (total == 0 && !pg_has_games(st) && file_has_games(st)) {
		pg_result_free(&res);
		return file_handle_list_games(st, req, resp);
	}
	size_t total_pages = total > 0 ? ((size_t)total + (size_t)limit - 1u) / (size_t)limit : 0;

	resp_begin_json(resp, 200);
	int err = 0;
	if (resp_puts(resp, "{\"page\":") != 0 || resp_i64(resp, page) != 0 || resp_puts(resp, ",\"limit\":") != 0 ||
	    resp_i64(resp, limit) != 0 || resp_puts(resp, ",\"total\":") != 0 || resp_i64(resp, total) != 0 ||
	    resp_puts(resp, ",\"total_pages\":") != 0 || resp_u64(resp, total_pages) != 0 ||
	    resp_puts(resp, ",\"sort\":") != 0 || resp_json_str(resp, sort_name) != 0 ||
	    resp_puts(resp, ",\"view\":") != 0 || resp_json_str(resp, view_modern ? "modern" : "era") != 0 ||
	    resp_puts(resp, ",\"games\":[") != 0) {
		err = -1;
	}
	for (size_t i = 0; !err && i < res.row_count; i++) {
		const hw_app_pg_row *r = &res.rows[i];
		const char *uncopy_s = pg_col(r, 5, "f");
		int is_uncopy = (uncopy_s[0] == 't' || uncopy_s[0] == '1');
		const char *mod_s = pg_col(r, 9, "");
		if (i > 0 && resp_putc(resp, ',') != 0) {
			err = -1;
			break;
		}
		if (resp_puts(resp, "{\"canonical_id\":") != 0 || resp_json_str(resp, pg_col(r, 0, "")) != 0 ||
		    resp_puts(resp, ",\"canonical_title\":") != 0 || resp_json_str(resp, pg_col(r, 1, "")) != 0 ||
		    resp_puts(resp, ",\"era\":") != 0 || resp_json_str(resp, pg_col(r, 2, "")) != 0 ||
		    resp_puts(resp, ",\"year\":") != 0 || resp_puts(resp, pg_col_nonempty(r, 3, "0")) != 0 ||
		    resp_puts(resp, ",\"place_ids\":") != 0 || resp_puts(resp, pg_col_nonempty(r, 4, "[]")) != 0 ||
		    resp_puts(resp, ",\"has_uncopylocked\":") != 0 || resp_puts(resp, is_uncopy ? "true" : "false") != 0 ||
		    resp_puts(resp, ",\"variant_count\":") != 0 || resp_puts(resp, pg_col_nonempty(r, 6, "0")) != 0 ||
		    resp_puts(resp, ",\"primary\":") != 0 || resp_puts(resp, pg_col_nonempty(r, 7, "null")) != 0 ||
		    resp_puts(resp, ",\"has_modern\":") != 0 || resp_puts(resp, mod_s[0] ? "true" : "false") != 0) {
			err = -1;
			break;
		}
		if (view_modern) {
			if (resp_puts(resp, ",\"modern\":") != 0 || resp_puts(resp, mod_s[0] ? mod_s : "null") != 0) {
				err = -1;
				break;
			}
		}
		if (resp_putc(resp, '}') != 0) err = -1;
	}
	if (!err && resp_puts(resp, "]}") != 0) err = -1;
	pg_result_free(&res);
	return err == 0 ? 1 : -1;
}

static int pg_handle_game_detail(archive_state *st, const hw_app_http_req *req, const char *raw_id,
                                 hw_app_http_resp *resp, int variants_only) {
	int view_modern = 0;
	if (!variants_only && parse_view_param(req->query, &view_modern) != 0) {
		return resp_err(resp, 400, "invalid view parameter");
	}
	char decoded[256];
	if (pct_decode(raw_id, strlen(raw_id), 0, decoded, sizeof(decoded)) != 0 || decoded[0] == '\0' ||
	    has_path_traversal(decoded)) {
		return resp_err(resp, 400, "invalid game id");
	}

	pg_ensure_schema(st);
	const char *params[1] = {decoded};
	hw_app_pg_result gr;
	if (pg_exec(st->pg,
	            "SELECT canonical_id, canonical_title, era, year, place_ids_json, has_uncopylocked, "
	            "variant_count, primary_json, variants_json "
	            "FROM roblox_archive_games WHERE lower(canonical_id) = lower($1) "
	            "OR lower(canonical_title) = lower($1) LIMIT 1",
	            1, params, &gr) != 0) {
		pg_result_free(&gr);
		if (file_has_games(st)) {
			return variants_only ? file_handle_game_variants(st, raw_id, resp)
			                     : file_handle_game_detail(st, req, raw_id, resp);
		}
		return resp_err(resp, 503, "database query failed");
	}
	if (gr.row_count == 0) {
		pg_result_free(&gr);
		if (!pg_has_games(st) && file_has_games(st)) {
			return variants_only ? file_handle_game_variants(st, raw_id, resp)
			                     : file_handle_game_detail(st, req, raw_id, resp);
		}
		return resp_err(resp, 404, "game not found");
	}

	const hw_app_pg_row *g = &gr.rows[0];
	const char *cid = pg_col(g, 0, "");
	if (variants_only) {
		resp_begin_json(resp, 200);
		int err = 0;
		if (resp_puts(resp, "{\"canonical_id\":") != 0 || resp_json_str(resp, cid) != 0 ||
		    resp_puts(resp, ",\"canonical_title\":") != 0 || resp_json_str(resp, pg_col(g, 1, "")) != 0 ||
		    resp_puts(resp, ",\"variant_count\":") != 0 || resp_puts(resp, pg_col_nonempty(g, 6, "0")) != 0 ||
		    resp_puts(resp, ",\"variants\":") != 0 || resp_puts(resp, pg_col_nonempty(g, 8, "[]")) != 0 ||
		    resp_putc(resp, '}') != 0) {
			err = -1;
		}
		pg_result_free(&gr);
		return err == 0 ? 1 : -1;
	}

	const char *cid_params[1] = {cid};
	hw_app_pg_result mr;
	(void)pg_exec(st->pg,
	              "SELECT epoch, capture_timestamp, url, place_id, fields_json, screenshots_json "
	              "FROM roblox_archive_metadata WHERE canonical_id = $1 ORDER BY epoch ASC",
	              1, cid_params, &mr);

	hw_app_pg_result modr;
	memset(&modr, 0, sizeof(modr));
	if (view_modern) {
		(void)pg_exec(st->pg, "SELECT modern_json FROM roblox_archive_modern WHERE canonical_id = $1 LIMIT 1", 1,
		              cid_params, &modr);
	}

	const char *uncopy_s = pg_col(g, 5, "f");
	int is_uncopy = (uncopy_s[0] == 't' || uncopy_s[0] == '1');
	const char *era_fields = mr.row_count > 0 ? pg_col_nonempty(&mr.rows[0], 4, "null") : "null";

	resp_begin_json(resp, 200);
	int err = 0;
	if (resp_puts(resp, "{\"canonical_id\":") != 0 || resp_json_str(resp, cid) != 0 ||
	    resp_puts(resp, ",\"canonical_title\":") != 0 || resp_json_str(resp, pg_col(g, 1, "")) != 0 ||
	    resp_puts(resp, ",\"era\":") != 0 || resp_json_str(resp, pg_col(g, 2, "")) != 0 ||
	    resp_puts(resp, ",\"year\":") != 0 || resp_puts(resp, pg_col_nonempty(g, 3, "0")) != 0 ||
	    resp_puts(resp, ",\"view\":") != 0 || resp_json_str(resp, view_modern ? "modern" : "era") != 0 ||
	    resp_puts(resp, ",\"place_ids\":") != 0 || resp_puts(resp, pg_col_nonempty(g, 4, "[]")) != 0 ||
	    resp_puts(resp, ",\"has_uncopylocked\":") != 0 || resp_puts(resp, is_uncopy ? "true" : "false") != 0 ||
	    resp_puts(resp, ",\"variant_count\":") != 0 || resp_puts(resp, pg_col_nonempty(g, 6, "0")) != 0 ||
	    resp_puts(resp, ",\"primary\":") != 0 || resp_puts(resp, pg_col_nonempty(g, 7, "null")) != 0 ||
	    resp_puts(resp, ",\"metadata\":") != 0) {
		err = -1;
	}
	if (!err) {
		if (mr.row_count > 0) {
			const hw_app_pg_row *m0 = &mr.rows[0];
			if (resp_puts(resp, "{\"epoch\":") != 0 || resp_json_str(resp, pg_col(m0, 0, "")) != 0 ||
			    resp_puts(resp, ",\"capture_timestamp\":") != 0 || resp_json_str(resp, pg_col(m0, 1, "")) != 0 ||
			    resp_puts(resp, ",\"url\":") != 0 || resp_json_str(resp, pg_col(m0, 2, "")) != 0 ||
			    resp_puts(resp, ",\"place_id\":") != 0 || resp_puts(resp, pg_col_nonempty(m0, 3, "0")) != 0 ||
			    resp_puts(resp, ",\"fields\":") != 0 || resp_puts(resp, pg_col_nonempty(m0, 4, "{}")) != 0 ||
			    resp_putc(resp, '}') != 0) {
				err = -1;
			}
		} else if (resp_puts(resp, "null") != 0) {
			err = -1;
		}
	}
	if (!err && (resp_puts(resp, ",\"era_screenshots\":") != 0 ||
	             resp_puts(resp, mr.row_count > 0 ? pg_col_nonempty(&mr.rows[0], 5, "[]") : "[]") != 0 ||
	             resp_puts(resp, ",\"variants\":") != 0 || resp_puts(resp, pg_col_nonempty(g, 8, "[]")) != 0)) {
		err = -1;
	}
	if (!err && view_modern) {
		const char *mod_json = modr.row_count > 0 ? pg_col_nonempty(&modr.rows[0], 0, "null") : "null";
		if (resp_puts(resp, ",\"modern\":") != 0 || resp_puts(resp, mod_json) != 0 ||
		    resp_puts(resp, ",\"modern_diff\":{\"era\":") != 0 || resp_puts(resp, era_fields) != 0 ||
		    resp_puts(resp, ",\"modern\":") != 0 || resp_puts(resp, mod_json) != 0 || resp_putc(resp, '}') != 0) {
			err = -1;
		}
	}
	if (!err && resp_putc(resp, '}') != 0) err = -1;

	pg_result_free(&modr);
	pg_result_free(&mr);
	pg_result_free(&gr);
	return err == 0 ? 1 : -1;
}

static int pg_handle_place_detail(archive_state *st, const char *raw_id, hw_app_http_resp *resp) {
	int64_t pid = 0;
	if (parse_i64_strict(raw_id, &pid) != 0 || pid <= 0) {
		if (file_has_games(st)) {
			return file_handle_place_detail(st, raw_id, resp);
		}
		return resp_err(resp, 400, "invalid place id");
	}

	pg_ensure_schema(st);
	const char *params[1] = {raw_id};
	hw_app_pg_result r;
	if (pg_exec(st->pg,
	            "SELECT place_id, name, bytes, item, item_path, sha256, year, version_tag, kind, url "
	            "FROM roblox_archive_places WHERE place_id = $1::bigint LIMIT 1",
	            1, params, &r) != 0) {
		pg_result_free(&r);
		if (file_has_games(st)) {
			return file_handle_place_detail(st, raw_id, resp);
		}
		return resp_err(resp, 503, "database query failed");
	}
	if (r.row_count == 0) {
		pg_result_free(&r);
		if (!pg_has_games(st) && file_has_games(st)) {
			return file_handle_place_detail(st, raw_id, resp);
		}
		return resp_err(resp, 404, "place not found");
	}

	const hw_app_pg_row *row = &r.rows[0];
	resp_begin_json(resp, 200);
	int err = 0;
	if (resp_puts(resp, "{\"place_id\":") != 0 || resp_puts(resp, pg_col_nonempty(row, 0, "0")) != 0 ||
	    resp_puts(resp, ",\"name\":") != 0 || resp_json_str(resp, pg_col(row, 1, "")) != 0 ||
	    resp_puts(resp, ",\"bytes\":") != 0 || resp_puts(resp, pg_col_nonempty(row, 2, "0")) != 0 ||
	    resp_puts(resp, ",\"item\":") != 0 || resp_json_str(resp, pg_col(row, 3, "")) != 0 ||
	    resp_puts(resp, ",\"item_path\":") != 0 || resp_json_str(resp, pg_col(row, 4, "")) != 0 ||
	    resp_puts(resp, ",\"sha256\":") != 0 || resp_json_str(resp, pg_col(row, 5, "")) != 0 ||
	    resp_puts(resp, ",\"year\":") != 0 || resp_puts(resp, pg_col_nonempty(row, 6, "0")) != 0 ||
	    resp_puts(resp, ",\"version_tag\":") != 0 || resp_json_str(resp, pg_col(row, 7, "")) != 0 ||
	    resp_puts(resp, ",\"kind\":") != 0 || resp_json_str(resp, pg_col(row, 8, "")) != 0 ||
	    resp_puts(resp, ",\"place_id_guess\":") != 0 || resp_puts(resp, pg_col_nonempty(row, 0, "0")) != 0 ||
	    resp_puts(resp, ",\"url\":") != 0 || resp_json_str(resp, pg_col(row, 9, "")) != 0 ||
	    resp_putc(resp, '}') != 0) {
		err = -1;
	}
	pg_result_free(&r);
	return err == 0 ? 1 : -1;
}

// ---- Module lifecycle & HTTP router -----------------------------------------------------------

static int file_has_games(archive_state *st) {
	if (!st) return 0;
	archive_maybe_reload(st, 0);
	pthread_rwlock_rdlock(&st->lock);
	int has = (st->idx && st->idx->game_count > 0) ? 1 : 0;
	pthread_rwlock_unlock(&st->lock);
	return has;
}

static int pg_has_games(archive_state *st) {
	if (!st || !st->pg) return 0;
	pg_ensure_schema(st);
	hw_app_pg_result r;
	if (pg_exec(st->pg, "SELECT COUNT(*) FROM roblox_archive_games", 0, NULL, &r) != 0) {
		pg_result_free(&r);
		return 0;
	}
	int64_t cnt = 0;
	if (r.row_count > 0) (void)parse_i64_strict(pg_col(&r.rows[0], 0, "0"), &cnt);
	pg_result_free(&r);
	return cnt > 0 ? 1 : 0;
}

static int handle_health(archive_state *st, hw_app_http_resp *resp) {
	if (st->pg && pg_has_games(st)) {
		resp_begin_json(resp, 200);
		if (resp_puts(resp, "{\"status\":\"ok\",\"backend\":\"postgres\"}") != 0) return -1;
		return 1;
	}
	archive_maybe_reload(st, 0);
	pthread_rwlock_rdlock(&st->lock);
	size_t games = st->idx ? st->idx->game_count : 0;
	size_t places = st->idx ? st->idx->place_count : 0;
	size_t metas = st->idx ? st->idx->meta_count : 0;
	size_t moderns = st->idx ? st->idx->modern_count : 0;
	pthread_rwlock_unlock(&st->lock);

	if (st->pg && games == 0) {
		resp_begin_json(resp, 200);
		if (resp_puts(resp, "{\"status\":\"ok\",\"backend\":\"postgres\"}") != 0) return -1;
		return 1;
	}

	resp_begin_json(resp, 200);
	if (resp_puts(resp, "{\"status\":\"ok\",\"backend\":\"file\",\"games\":") != 0 || resp_u64(resp, games) != 0 ||
	    resp_puts(resp, ",\"places\":") != 0 || resp_u64(resp, places) != 0 || resp_puts(resp, ",\"metadata\":") != 0 ||
	    resp_u64(resp, metas) != 0 || resp_puts(resp, ",\"modern\":") != 0 || resp_u64(resp, moderns) != 0 ||
	    resp_putc(resp, '}') != 0) {
		return -1;
	}
	return 1;
}

static void resolve_env_path(const char *env_key, const char *def_path, const char *sys_path, char *out, size_t cap) {
	if (!out || cap == 0) return;
	const char *v = getenv(env_key);
	if (v && *v) {
		int n = snprintf(out, cap, "%s", v);
		if (n < 0 || (size_t)n >= cap) out[0] = '\0';
		return;
	}
	struct stat sb;
	if (sys_path && stat(sys_path, &sb) == 0 && S_ISREG(sb.st_mode)) {
		int n = snprintf(out, cap, "%s", sys_path);
		if (n < 0 || (size_t)n >= cap) out[0] = '\0';
		return;
	}
	int n = snprintf(out, cap, "%s", def_path);
	if (n < 0 || (size_t)n >= cap) out[0] = '\0';
}

static void *archive_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	archive_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	if (pthread_rwlock_init(&st->lock, NULL) != 0) {
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "rwlock init failed");
		return NULL;
	}
	if (host && host->pg && host->pg->ops && host->pg->ops->exec_params) {
		st->pg = host->pg;
	}

	resolve_env_path(HW_ARCHIVE_ENV_MANIFEST, HW_ARCHIVE_DEFAULT_MANIFEST, "/var/www/roblox/archive/manifest.jsonl",
	                 st->manifest_path, sizeof(st->manifest_path));
	resolve_env_path(HW_ARCHIVE_ENV_GAMES, HW_ARCHIVE_DEFAULT_GAMES, "/var/www/roblox/archive/games.json",
	                 st->games_path, sizeof(st->games_path));
	resolve_env_path(HW_ARCHIVE_ENV_METADATA, HW_ARCHIVE_DEFAULT_METADATA, "/var/www/roblox/archive/metadata.jsonl",
	                 st->metadata_path, sizeof(st->metadata_path));
	resolve_env_path(HW_ARCHIVE_ENV_MODERN, HW_ARCHIVE_DEFAULT_MODERN, "/var/www/roblox/archive/modern.json",
	                 st->modern_path, sizeof(st->modern_path));

	if (!st->pg) {
		archive_maybe_reload(st, 1);
	}
	return st;
}

static int archive_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	archive_state *st = state;
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	const char *prefix = "/roblox/archive";
	size_t plen = strlen(prefix);
	if (strncmp(req->path, prefix, plen) != 0) return 0;
	const char *sub = req->path + plen;
	if (*sub != '\0' && *sub != '/') return 0;

	if (strcmp(req->method, "GET") != 0) {
		return resp_err(resp, 405, "method not allowed");
	}

	if (strcmp(sub, "/health") == 0) {
		return handle_health(st, resp);
	}

	if (*sub == '\0' || strcmp(sub, "/") == 0 || strcmp(sub, "/games") == 0 || strcmp(sub, "/games/") == 0) {
		return st->pg ? pg_handle_list_games(st, req, resp) : file_handle_list_games(st, req, resp);
	}

	if (strncmp(sub, "/games/", 7) == 0 && sub[7] != '\0') {
		const char *rest = sub + 7;
		const char *slash = strchr(rest, '/');
		if (!slash) {
			return st->pg ? pg_handle_game_detail(st, req, rest, resp, 0)
			              : file_handle_game_detail(st, req, rest, resp);
		}
		if (strcmp(slash, "/variants") == 0 && slash > rest) {
			char id_buf[256];
			size_t id_len = (size_t)(slash - rest);
			if (id_len >= sizeof(id_buf)) return resp_err(resp, 400, "game id too long");
			memcpy(id_buf, rest, id_len);
			id_buf[id_len] = '\0';
			return st->pg ? pg_handle_game_detail(st, req, id_buf, resp, 1)
			              : file_handle_game_variants(st, id_buf, resp);
		}
		return resp_err(resp, 404, "not found");
	}

	if (strncmp(sub, "/place/", 7) == 0 && sub[7] != '\0' && strchr(sub + 7, '/') == NULL) {
		return st->pg ? pg_handle_place_detail(st, sub + 7, resp) : file_handle_place_detail(st, sub + 7, resp);
	}

	return resp_err(resp, 404, "not found");
}

static int archive_on_reload(void *state, char *err, size_t err_cap) {
	if (err && err_cap) err[0] = '\0';
	archive_state *st = state;
	if (st && !st->pg) archive_maybe_reload(st, 1);
	return 0;
}

static void archive_destroy(void *state) {
	archive_state *st = state;
	if (!st) return;
	archive_index_free(st->idx);
	pthread_rwlock_destroy(&st->lock);
	free(st);
}

static const hw_app_module ROBLOX_ARCHIVE_MOD = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_archive",
    .default_mounts = {"/roblox/archive"},
    .default_mount_count = 1,
    .init = archive_init,
    .on_http = archive_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = archive_on_reload,
    .destroy = archive_destroy,
};

const hw_app_module *hw_app_roblox_archive_v1(void) {
	return &ROBLOX_ARCHIVE_MOD;
}
