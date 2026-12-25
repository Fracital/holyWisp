/*
 * src/apps/roblox_catalog_seed.c - Pure C11 seeder for harvested Roblox catalog,
 * toolbox, marketplace, game-pass, developer-product, and badge JSON files.
 *
 * Uses runtime dlopen(libpq.so.5) via hw_sys_dlopen() to match src/server/app_pools.c
 * and avoid any compile-time or link-time third-party dependency.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "roblox_catalog_seed.h"

#include "holywisp/buf.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <sys/stat.h>

#define SEED_DEFAULT_IN_DIR "work/roblox-catalog"
#define SEED_MAX_FILE_BYTES (32U * 1024U * 1024U)
#define SEED_MAX_DEPTH      64

// ---- Minimal C11 JSON DOM parser --------------------------------------------------------------

typedef enum jv_type {
	JV_NULL = 0,
	JV_BOOL,
	JV_INT,
	JV_DOUBLE,
	JV_STRING,
	JV_ARRAY,
	JV_OBJECT,
} jv_type;

typedef struct jv jv;

typedef struct jv_kv {
	char *key;
	jv *val;
} jv_kv;

struct jv {
	jv_type type;
	const char *raw_start;
	size_t raw_len;
	union {
		int b;
		int64_t i;
		double d;
		struct {
			char *ptr;
			size_t len;
		} s;
		struct {
			jv **items;
			size_t len;
			size_t cap;
		} a;
		struct {
			jv_kv *pairs;
			size_t len;
			size_t cap;
		} o;
	} u;
};

static void jv_free(jv *v) {
	if (!v) return;
	if (v->type == JV_STRING) {
		free(v->u.s.ptr);
	} else if (v->type == JV_ARRAY) {
		for (size_t i = 0; i < v->u.a.len; i++) jv_free(v->u.a.items[i]);
		free(v->u.a.items);
	} else if (v->type == JV_OBJECT) {
		for (size_t i = 0; i < v->u.o.len; i++) {
			free(v->u.o.pairs[i].key);
			jv_free(v->u.o.pairs[i].val);
		}
		free(v->u.o.pairs);
	}
	free(v);
}

typedef struct jparser {
	const char *s;
	size_t len;
	size_t pos;
	int depth;
} jparser;

static void jp_ws(jparser *p) {
	while (p->pos < p->len) {
		char c = p->s[p->pos];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
			p->pos++;
		else
			break;
	}
}

static int jp_hex4(const char *s, uint32_t *out) {
	uint32_t v = 0;
	for (int i = 0; i < 4; i++) {
		char c = s[i];
		v <<= 4;
		if (c >= '0' && c <= '9')
			v |= (uint32_t)(c - '0');
		else if (c >= 'a' && c <= 'f')
			v |= (uint32_t)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F')
			v |= (uint32_t)(c - 'A' + 10);
		else
			return -1;
	}
	*out = v;
	return 0;
}

static int buf_append_utf8(hw_buf *b, uint32_t cp) {
	uint8_t u[4];
	if (cp <= 0x7Fu) {
		u[0] = (uint8_t)cp;
		return hw_buf_append(b, u, 1);
	} else if (cp <= 0x7FFu) {
		u[0] = (uint8_t)(0xC0u | (cp >> 6));
		u[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
		return hw_buf_append(b, u, 2);
	} else if (cp <= 0xFFFFu) {
		u[0] = (uint8_t)(0xE0u | (cp >> 12));
		u[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
		u[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
		return hw_buf_append(b, u, 3);
	} else if (cp <= 0x10FFFFu) {
		u[0] = (uint8_t)(0xF0u | (cp >> 18));
		u[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu));
		u[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
		u[3] = (uint8_t)(0x80u | (cp & 0x3Fu));
		return hw_buf_append(b, u, 4);
	}
	return 0;
}

static char *jp_parse_raw_string(jparser *p, size_t *out_len) {
	if (p->pos >= p->len || p->s[p->pos] != '"') return NULL;
	p->pos++;
	hw_buf b;
	hw_buf_init(&b);
	while (p->pos < p->len) {
		char c = p->s[p->pos++];
		if (c == '"') {
			size_t n = hw_buf_avail(&b);
			char *res = malloc(n + 1u);
			if (!res) {
				hw_buf_free(&b);
				return NULL;
			}
			if (n > 0) memcpy(res, hw_buf_head(&b), n);
			res[n] = '\0';
			if (out_len) *out_len = n;
			hw_buf_free(&b);
			return res;
		}
		if (c == '\\') {
			if (p->pos >= p->len) goto fail;
			char e = p->s[p->pos++];
			switch (e) {
			case '"':
			case '\\':
			case '/':
				if (hw_buf_append_u8(&b, (uint8_t)e) != 0) goto fail;
				break;
			case 'b':
				if (hw_buf_append_u8(&b, '\b') != 0) goto fail;
				break;
			case 'f':
				if (hw_buf_append_u8(&b, '\f') != 0) goto fail;
				break;
			case 'n':
				if (hw_buf_append_u8(&b, '\n') != 0) goto fail;
				break;
			case 'r':
				if (hw_buf_append_u8(&b, '\r') != 0) goto fail;
				break;
			case 't':
				if (hw_buf_append_u8(&b, '\t') != 0) goto fail;
				break;
			case 'u': {
				if (p->pos + 4 > p->len) goto fail;
				uint32_t cp = 0;
				if (jp_hex4(p->s + p->pos, &cp) != 0) goto fail;
				p->pos += 4;
				if (cp >= 0xD800u && cp <= 0xDBFFu && p->pos + 6 <= p->len && p->s[p->pos] == '\\' &&
				    p->s[p->pos + 1] == 'u') {
					uint32_t lo = 0;
					if (jp_hex4(p->s + p->pos + 2, &lo) == 0 && lo >= 0xDC00u && lo <= 0xDFFFu) {
						cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
						p->pos += 6;
					}
				}
				if (buf_append_utf8(&b, cp) != 0) goto fail;
				break;
			}
			default:
				goto fail;
			}
		} else {
			if (hw_buf_append_u8(&b, (uint8_t)c) != 0) goto fail;
		}
	}
fail:
	hw_buf_free(&b);
	return NULL;
}

static jv *jp_parse_val(jparser *p);

static jv *jp_parse_array(jparser *p) {
	if (p->depth >= SEED_MAX_DEPTH) return NULL;
	p->depth++;
	size_t start = p->pos;
	p->pos++; // '['
	jv *v = calloc(1, sizeof(*v));
	if (!v) {
		p->depth--;
		return NULL;
	}
	v->type = JV_ARRAY;
	v->raw_start = p->s + start;
	jp_ws(p);
	if (p->pos < p->len && p->s[p->pos] == ']') {
		p->pos++;
		v->raw_len = p->pos - start;
		p->depth--;
		return v;
	}
	while (p->pos < p->len) {
		jv *elem = jp_parse_val(p);
		if (!elem) goto fail;
		if (v->u.a.len == v->u.a.cap) {
			size_t ncap = v->u.a.cap ? v->u.a.cap * 2u : 8u;
			jv **ni = realloc(v->u.a.items, ncap * sizeof(*ni));
			if (!ni) {
				jv_free(elem);
				goto fail;
			}
			v->u.a.items = ni;
			v->u.a.cap = ncap;
		}
		v->u.a.items[v->u.a.len++] = elem;
		jp_ws(p);
		if (p->pos < p->len && p->s[p->pos] == ',') {
			p->pos++;
			jp_ws(p);
			continue;
		}
		if (p->pos < p->len && p->s[p->pos] == ']') {
			p->pos++;
			v->raw_len = p->pos - start;
			p->depth--;
			return v;
		}
		goto fail;
	}
fail:
	jv_free(v);
	p->depth--;
	return NULL;
}

static jv *jp_parse_object(jparser *p) {
	if (p->depth >= SEED_MAX_DEPTH) return NULL;
	p->depth++;
	size_t start = p->pos;
	p->pos++; // '{'
	jv *v = calloc(1, sizeof(*v));
	if (!v) {
		p->depth--;
		return NULL;
	}
	v->type = JV_OBJECT;
	v->raw_start = p->s + start;
	jp_ws(p);
	if (p->pos < p->len && p->s[p->pos] == '}') {
		p->pos++;
		v->raw_len = p->pos - start;
		p->depth--;
		return v;
	}
	while (p->pos < p->len) {
		jp_ws(p);
		char *key = jp_parse_raw_string(p, NULL);
		if (!key) goto fail;
		jp_ws(p);
		if (p->pos >= p->len || p->s[p->pos] != ':') {
			free(key);
			goto fail;
		}
		p->pos++;
		jv *val = jp_parse_val(p);
		if (!val) {
			free(key);
			goto fail;
		}
		if (v->u.o.len == v->u.o.cap) {
			size_t ncap = v->u.o.cap ? v->u.o.cap * 2u : 8u;
			jv_kv *np = realloc(v->u.o.pairs, ncap * sizeof(*np));
			if (!np) {
				free(key);
				jv_free(val);
				goto fail;
			}
			v->u.o.pairs = np;
			v->u.o.cap = ncap;
		}
		v->u.o.pairs[v->u.o.len].key = key;
		v->u.o.pairs[v->u.o.len].val = val;
		v->u.o.len++;
		jp_ws(p);
		if (p->pos < p->len && p->s[p->pos] == ',') {
			p->pos++;
			continue;
		}
		if (p->pos < p->len && p->s[p->pos] == '}') {
			p->pos++;
			v->raw_len = p->pos - start;
			p->depth--;
			return v;
		}
		goto fail;
	}
fail:
	jv_free(v);
	p->depth--;
	return NULL;
}

static jv *jp_parse_val(jparser *p) {
	jp_ws(p);
	if (p->pos >= p->len) return NULL;
	char c = p->s[p->pos];
	if (c == '{') return jp_parse_object(p);
	if (c == '[') return jp_parse_array(p);
	if (c == '"') {
		size_t start = p->pos;
		size_t slen = 0;
		char *str = jp_parse_raw_string(p, &slen);
		if (!str) return NULL;
		jv *v = calloc(1, sizeof(*v));
		if (!v) {
			free(str);
			return NULL;
		}
		v->type = JV_STRING;
		v->raw_start = p->s + start;
		v->raw_len = p->pos - start;
		v->u.s.ptr = str;
		v->u.s.len = slen;
		return v;
	}
	if (c == 't' && p->pos + 4 <= p->len && memcmp(p->s + p->pos, "true", 4) == 0) {
		jv *v = calloc(1, sizeof(*v));
		if (!v) return NULL;
		v->type = JV_BOOL;
		v->raw_start = p->s + p->pos;
		v->raw_len = 4;
		v->u.b = 1;
		p->pos += 4;
		return v;
	}
	if (c == 'f' && p->pos + 5 <= p->len && memcmp(p->s + p->pos, "false", 5) == 0) {
		jv *v = calloc(1, sizeof(*v));
		if (!v) return NULL;
		v->type = JV_BOOL;
		v->raw_start = p->s + p->pos;
		v->raw_len = 5;
		v->u.b = 0;
		p->pos += 5;
		return v;
	}
	if (c == 'n' && p->pos + 4 <= p->len && memcmp(p->s + p->pos, "null", 4) == 0) {
		jv *v = calloc(1, sizeof(*v));
		if (!v) return NULL;
		v->type = JV_NULL;
		v->raw_start = p->s + p->pos;
		v->raw_len = 4;
		p->pos += 4;
		return v;
	}
	if (c == '-' || isdigit((unsigned char)c)) {
		size_t start = p->pos;
		int is_float = 0;
		if (p->s[p->pos] == '-') p->pos++;
		while (p->pos < p->len && isdigit((unsigned char)p->s[p->pos])) p->pos++;
		if (p->pos < p->len && p->s[p->pos] == '.') {
			is_float = 1;
			p->pos++;
			while (p->pos < p->len && isdigit((unsigned char)p->s[p->pos])) p->pos++;
		}
		if (p->pos < p->len && (p->s[p->pos] == 'e' || p->s[p->pos] == 'E')) {
			is_float = 1;
			p->pos++;
			if (p->pos < p->len && (p->s[p->pos] == '+' || p->s[p->pos] == '-')) p->pos++;
			while (p->pos < p->len && isdigit((unsigned char)p->s[p->pos])) p->pos++;
		}
		size_t nlen = p->pos - start;
		char nbuf[128];
		if (nlen == 0 || nlen >= sizeof(nbuf)) return NULL;
		memcpy(nbuf, p->s + start, nlen);
		nbuf[nlen] = '\0';
		jv *v = calloc(1, sizeof(*v));
		if (!v) return NULL;
		v->raw_start = p->s + start;
		v->raw_len = nlen;
		if (is_float) {
			v->type = JV_DOUBLE;
			v->u.d = strtod(nbuf, NULL);
		} else {
			v->type = JV_INT;
			v->u.i = (int64_t)strtoll(nbuf, NULL, 10);
		}
		return v;
	}
	return NULL;
}

static jv *jv_parse(const char *src, size_t len) {
	jparser p = {.s = src, .len = len, .pos = 0, .depth = 0};
	return jp_parse_val(&p);
}

static const jv *jv_get(const jv *obj, const char *key) {
	if (!obj || obj->type != JV_OBJECT || !key) return NULL;
	for (size_t i = 0; i < obj->u.o.len; i++) {
		if (strcmp(obj->u.o.pairs[i].key, key) == 0) return obj->u.o.pairs[i].val;
	}
	return NULL;
}

static const char *jv_str(const jv *v, const char *fallback) {
	return (v && v->type == JV_STRING && v->u.s.ptr) ? v->u.s.ptr : fallback;
}

static int64_t jv_i64(const jv *v, int64_t fallback) {
	if (!v) return fallback;
	if (v->type == JV_INT) return v->u.i;
	if (v->type == JV_DOUBLE) return (int64_t)v->u.d;
	return fallback;
}

static int jv_bool(const jv *v, int fallback) {
	if (!v) return fallback;
	if (v->type == JV_BOOL) return v->u.b;
	return fallback;
}

// ---- Runtime dlopen(libpq.so.5) ---------------------------------------------------------------

typedef void pq_conn;
typedef void pq_res;

typedef struct pq_api {
	void *dl;
	pq_conn *(*connectdb)(const char *conninfo);
	int (*status)(const pq_conn *conn);
	void (*finish)(pq_conn *conn);
	char *(*error_msg)(const pq_conn *conn);
	pq_res *(*exec_params)(pq_conn *conn, const char *cmd, int nParams, const unsigned int *paramTypes,
	                       const char *const *paramValues, const int *paramLengths, const int *paramFormats,
	                       int resultFormat);
	int (*result_status)(const pq_res *res);
	char *(*result_error_msg)(const pq_res *res);
	int (*ntuples)(const pq_res *res);
	char *(*getvalue)(const pq_res *res, int row, int col);
	void (*clear)(pq_res *res);
} pq_api;

static int pq_load(pq_api *api) {
	memset(api, 0, sizeof(*api));
	static const char *const libs[] = {"libpq.so.5", "libpq.so", "libpq.5.dylib", "libpq.dylib"};
	void *dl = NULL;
	for (size_t i = 0; i < sizeof(libs) / sizeof(libs[0]) && !dl; i++) {
		dl = hw_sys_dlopen(libs[i]);
	}
	if (!dl) return -1;
#define LOAD_PQ(field, sym)                           \
	do {                                              \
		void *p_ = hw_sys_dlsym(dl, #sym);            \
		if (!p_) {                                    \
			hw_sys_dlclose(dl);                       \
			return -1;                                \
		}                                             \
		memcpy(&api->field, &p_, sizeof(api->field)); \
	} while (0)
	LOAD_PQ(connectdb, PQconnectdb);
	LOAD_PQ(status, PQstatus);
	LOAD_PQ(finish, PQfinish);
	LOAD_PQ(error_msg, PQerrorMessage);
	LOAD_PQ(exec_params, PQexecParams);
	LOAD_PQ(result_status, PQresultStatus);
	LOAD_PQ(result_error_msg, PQresultErrorMessage);
	LOAD_PQ(ntuples, PQntuples);
	LOAD_PQ(getvalue, PQgetvalue);
	LOAD_PQ(clear, PQclear);
#undef LOAD_PQ
	api->dl = dl;
	return 0;
}

static int pq_exec(const pq_api *pq, pq_conn *conn, const char *sql, int nparams, const char *const *params) {
	pq_res *res = pq->exec_params(conn, sql, nparams, NULL, params, NULL, NULL, 0);
	if (!res) return -1;
	int st = pq->result_status(res);
	// PGRES_COMMAND_OK == 1, PGRES_TUPLES_OK == 2
	int ok = (st == 1 || st == 2);
	if (!ok) {
		const char *em = pq->result_error_msg(res);
		fprintf(stderr, "roblox-seed: SQL error: %s\n", em ? em : "unknown");
	}
	pq->clear(res);
	return ok ? 0 : -1;
}

// ---- Filesystem & JSON writing helpers --------------------------------------------------------

static int mkdir_p(const char *path) {
	char tmp[PATH_MAX];
	size_t n = strlen(path);
	if (n == 0 || n >= sizeof(tmp)) return -1;
	memcpy(tmp, path, n + 1u);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
			*p = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int write_file_atomic(const char *path, const void *data, size_t len) {
	char tmp[PATH_MAX];
	int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
	if (n < 0 || (size_t)n >= sizeof(tmp)) return -1;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) return -1;
	const uint8_t *p = (const uint8_t *)data;
	size_t left = len;
	while (left > 0) {
		ssize_t w = write(fd, p, left);
		if (w < 0) {
			if (errno == EINTR) continue;
			close(fd);
			unlink(tmp);
			return -1;
		}
		p += (size_t)w;
		left -= (size_t)w;
	}
	if (close(fd) != 0) {
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static char *read_file_all(const char *path, size_t *out_len) {
	FILE *fp = fopen(path, "rb");
	if (!fp) return NULL;
	if (fseek(fp, 0, SEEK_END) != 0) {
		fclose(fp);
		return NULL;
	}
	long sz = ftell(fp);
	if (sz <= 0 || (size_t)sz > SEED_MAX_FILE_BYTES) {
		fclose(fp);
		return NULL;
	}
	rewind(fp);
	char *buf = malloc((size_t)sz + 1u);
	if (!buf) {
		fclose(fp);
		return NULL;
	}
	size_t rd = fread(buf, 1, (size_t)sz, fp);
	fclose(fp);
	buf[rd] = '\0';
	if (out_len) *out_len = rd;
	return buf;
}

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
	if (buf_putc(b, '"') != 0) return -1;
	for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
		unsigned char c = *p;
		char esc[8];
		if (c == '"' || c == '\\') {
			esc[0] = '\\';
			esc[1] = (char)c;
			if (hw_buf_append(b, esc, 2) != 0) return -1;
		} else if (c == '\n') {
			if (hw_buf_append(b, "\\n", 2) != 0) return -1;
		} else if (c == '\r') {
			if (hw_buf_append(b, "\\r", 2) != 0) return -1;
		} else if (c == '\t') {
			if (hw_buf_append(b, "\\t", 2) != 0) return -1;
		} else if (c < 0x20) {
			int k = snprintf(esc, sizeof(esc), "\\u%04x", (unsigned int)c);
			if (k < 0 || hw_buf_append(b, esc, (size_t)k) != 0) return -1;
		} else {
			if (hw_buf_append_u8(b, c) != 0) return -1;
		}
	}
	return buf_putc(b, '"');
}

// ---- Harvested record types -------------------------------------------------------------------

typedef struct thumb_entry {
	int64_t id;
	char url[512];
} thumb_entry;

typedef struct uni_entry {
	int64_t universe_id;
	int64_t place_id;
} uni_entry;

typedef struct tb_item {
	int64_t asset_id;
	int asset_type_id;
	char asset_type[32];
	char name[256];
	char *description;
	int64_t creator_id;
	char creator_name[128];
	char creator_type[16];
	int creator_verified;
	int is_endorsed;
	int64_t vote_up;
	int64_t vote_down;
	char thumbnail_url[512];
	char tags_pg[512]; // Postgres TEXT[] literal e.g. {"3D Model","Sky"}
	char *raw_json;
} tb_item;

typedef struct cat_item {
	int64_t id;
	char item_type[32]; // "Asset" or "Bundle"
	int asset_type_id;
	char asset_type_slug[32]; // hat, shirt, pants, face, gear, accessory, animation, clothing, other
	char asset_type_label[64];
	char market_item_type[32]; // CHECK-compliant roblox_market_listings.item_type
	char category[32];         // featured, accessories, clothing, heads, animations, characters
	char subcategory[64];
	char name[256];
	char *description;
	int64_t creator_id;
	char creator_name[128];
	int creator_verified;
	int64_t price;
	int64_t lowest_price;
	int64_t favorite_count;
	int is_limited;
	int is_off_sale;
	char year[8];
	char thumbnail_url[512];
} cat_item;

typedef struct badge_item {
	int64_t badge_id;
	int64_t place_id;
	char name[256];
	char *description;
	int64_t icon_id;
	char icon_url[512];
	int enabled;
	int64_t awarded_count;
} badge_item;

typedef struct pass_item {
	int64_t pass_id;
	int64_t place_id;
	int64_t author_id;
	char name[256];
	char *description;
	int64_t icon_id;
	char icon_url[512];
	int64_t price_units;
	int is_for_sale;
} pass_item;

typedef struct devprod_item {
	int64_t product_id;
	int64_t place_id;
	char name[256];
	char *description;
	int64_t icon_id;
	char icon_url[512];
	int64_t price_units;
} devprod_item;

typedef struct seed_store {
	thumb_entry *thumbs;
	size_t thumb_len, thumb_cap;

	uni_entry *unis;
	size_t uni_len, uni_cap;

	tb_item *tb;
	size_t tb_len, tb_cap;

	cat_item *cat;
	size_t cat_len, cat_cap;

	badge_item *badges;
	size_t badge_len, badge_cap;

	pass_item *passes;
	size_t pass_len, pass_cap;

	devprod_item *devprods;
	size_t devprod_len, devprod_cap;
} seed_store;

static void store_free(seed_store *s) {
	free(s->thumbs);
	free(s->unis);
	for (size_t i = 0; i < s->tb_len; i++) {
		free(s->tb[i].description);
		free(s->tb[i].raw_json);
	}
	free(s->tb);
	for (size_t i = 0; i < s->cat_len; i++) free(s->cat[i].description);
	free(s->cat);
	for (size_t i = 0; i < s->badge_len; i++) free(s->badges[i].description);
	free(s->badges);
	for (size_t i = 0; i < s->pass_len; i++) free(s->passes[i].description);
	free(s->passes);
	for (size_t i = 0; i < s->devprod_len; i++) free(s->devprods[i].description);
	free(s->devprods);
}

static char *xstrdup(const char *s) {
	if (!s) s = "";
	size_t n = strlen(s);
	char *p = malloc(n + 1u);
	if (p) memcpy(p, s, n + 1u);
	return p;
}

static void store_add_thumb(seed_store *s, int64_t id, const char *url) {
	if (id <= 0 || !url || !*url) return;
	for (size_t i = 0; i < s->thumb_len; i++) {
		if (s->thumbs[i].id == id) {
			snprintf(s->thumbs[i].url, sizeof(s->thumbs[i].url), "%s", url);
			return;
		}
	}
	if (s->thumb_len == s->thumb_cap) {
		size_t nc = s->thumb_cap ? s->thumb_cap * 2u : 256u;
		thumb_entry *nt = realloc(s->thumbs, nc * sizeof(*nt));
		if (!nt) return;
		s->thumbs = nt;
		s->thumb_cap = nc;
	}
	s->thumbs[s->thumb_len].id = id;
	snprintf(s->thumbs[s->thumb_len].url, sizeof(s->thumbs[s->thumb_len].url), "%s", url);
	s->thumb_len++;
}

static const char *store_find_thumb(const seed_store *s, int64_t id) {
	if (id <= 0) return "";
	for (size_t i = 0; i < s->thumb_len; i++) {
		if (s->thumbs[i].id == id) return s->thumbs[i].url;
	}
	return "";
}

static void store_add_uni(seed_store *s, int64_t uid, int64_t pid) {
	if (uid <= 0 || pid <= 0) return;
	for (size_t i = 0; i < s->uni_len; i++) {
		if (s->unis[i].universe_id == uid) {
			s->unis[i].place_id = pid;
			return;
		}
	}
	if (s->uni_len == s->uni_cap) {
		size_t nc = s->uni_cap ? s->uni_cap * 2u : 32u;
		uni_entry *nu = realloc(s->unis, nc * sizeof(*nu));
		if (!nu) return;
		s->unis = nu;
		s->uni_cap = nc;
	}
	s->unis[s->uni_len].universe_id = uid;
	s->unis[s->uni_len].place_id = pid;
	s->uni_len++;
}

static int64_t store_find_place(const seed_store *s, int64_t uid) {
	for (size_t i = 0; i < s->uni_len; i++) {
		if (s->unis[i].universe_id == uid) return s->unis[i].place_id;
	}
	return 0;
}

static const char *toolbox_type_name(int type_id) {
	switch (type_id) {
	case 3:
		return "Audio";
	case 10:
		return "Model";
	case 13:
		return "Decal";
	case 38:
		return "Plugin";
	case 40:
		return "MeshPart";
	default:
		return "Asset";
	}
}

static void map_catalog_asset_type(int at, const char *item_type, int is_limited, char *slug, size_t slug_cap,
                                   char *label, size_t label_cap, char *mkt_type, size_t mkt_cap, char *cat,
                                   size_t cat_cap, char *subcat, size_t subcat_cap) {
	const char *s = "other", *l = "Asset", *m = "room_item", *c = "accessories", *sc = "Head";
	if (item_type && strcasecmp(item_type, "Bundle") == 0) {
		s = "bundle";
		l = "Bundle";
		m = "bundle";
		c = "characters";
		sc = "Bundles";
	} else {
		switch (at) {
		case 2:
		case 11:
		case 64:
		case 65:
		case 67:
		case 68:
			s = "shirt";
			l = (at == 2) ? "T-Shirt" : "Shirt";
			m = "shirt";
			c = "clothing";
			sc = (at == 11) ? "Classic Shirts" : "Tops";
			break;
		case 12:
		case 66:
		case 69:
		case 72:
			s = "pants";
			l = "Pants";
			m = "pants";
			c = "clothing";
			sc = (at == 12) ? "Classic Pants" : "Bottoms";
			break;
		case 8:
			s = "hat";
			l = "Hat";
			m = "hat";
			c = "accessories";
			sc = "Head";
			break;
		case 17:
		case 79:
			s = "head";
			l = "Dynamic Head";
			m = "face";
			c = "heads";
			sc = "Dynamic Head";
			break;
		case 18:
			s = "face";
			l = "Face";
			m = "face";
			c = "heads";
			sc = "Classic Faces";
			break;
		case 19:
			s = "gear";
			l = "Gear";
			m = "gear";
			c = "accessories";
			sc = "Gear";
			break;
		case 41:
			s = "accessory";
			l = "Hair Accessory";
			m = "hat";
			c = "accessories";
			sc = "Head";
			break;
		case 42:
			s = "accessory";
			l = "Face Accessory";
			m = "face";
			c = "accessories";
			sc = "Face";
			break;
		case 43:
			s = "accessory";
			l = "Neck Accessory";
			m = "hat";
			c = "accessories";
			sc = "Neck";
			break;
		case 44:
			s = "accessory";
			l = "Shoulder Accessory";
			m = "hat";
			c = "accessories";
			sc = "Shoulder";
			break;
		case 45:
			s = "accessory";
			l = "Front Accessory";
			m = "hat";
			c = "accessories";
			sc = "Front";
			break;
		case 46:
			s = "accessory";
			l = "Back Accessory";
			m = "hat";
			c = "accessories";
			sc = "Back";
			break;
		case 47:
			s = "accessory";
			l = "Waist Accessory";
			m = "hat";
			c = "accessories";
			sc = "Waist";
			break;
		case 61:
			s = "animation";
			l = "Emote Animation";
			m = "room_item";
			c = "animations";
			sc = "Animations";
			break;
		default:
			break;
		}
	}
	if (is_limited) m = "limited";
	snprintf(slug, slug_cap, "%s", s);
	snprintf(label, label_cap, "%s", l);
	snprintf(mkt_type, mkt_cap, "%s", m);
	snprintf(cat, cat_cap, "%s", c);
	snprintf(subcat, subcat_cap, "%s", sc);
}

static void build_pg_text_array(const jv *arr1, const jv *arr2, char *out, size_t cap) {
	hw_buf b;
	hw_buf_init(&b);
	(void)buf_putc(&b, '{');
	int count = 0;
	const jv *lists[2] = {arr1, arr2};
	for (int li = 0; li < 2; li++) {
		const jv *a = lists[li];
		if (!a || a->type != JV_ARRAY) continue;
		for (size_t i = 0; i < a->u.a.len && count < 12; i++) {
			const char *s = jv_str(a->u.a.items[i], NULL);
			if (!s || !*s) continue;
			if (count > 0) (void)buf_putc(&b, ',');
			(void)buf_putc(&b, '"');
			for (const char *p = s; *p; p++) {
				if (*p == '"' || *p == '\\') (void)buf_putc(&b, '\\');
				(void)buf_putc(&b, *p);
			}
			(void)buf_putc(&b, '"');
			count++;
		}
	}
	(void)buf_putc(&b, '}');
	size_t n = hw_buf_avail(&b);
	if (n >= cap) n = cap - 1u;
	if (n > 0) memcpy(out, hw_buf_head(&b), n);
	out[n] = '\0';
	hw_buf_free(&b);
}

static void store_upsert_tb(seed_store *s, const tb_item *it) {
	if (it->asset_id <= 0 || !it->name[0]) return;
	for (size_t i = 0; i < s->tb_len; i++) {
		if (s->tb[i].asset_id == it->asset_id) {
			free(s->tb[i].description);
			free(s->tb[i].raw_json);
			s->tb[i] = *it;
			return;
		}
	}
	if (s->tb_len == s->tb_cap) {
		size_t nc = s->tb_cap ? s->tb_cap * 2u : 128u;
		tb_item *nt = realloc(s->tb, nc * sizeof(*nt));
		if (!nt) {
			free(it->description);
			free(it->raw_json);
			return;
		}
		s->tb = nt;
		s->tb_cap = nc;
	}
	s->tb[s->tb_len++] = *it;
}

static void store_upsert_cat(seed_store *s, const cat_item *it) {
	if (it->id <= 0 || !it->name[0]) return;
	for (size_t i = 0; i < s->cat_len; i++) {
		if (s->cat[i].id == it->id) {
			free(s->cat[i].description);
			s->cat[i] = *it;
			return;
		}
	}
	if (s->cat_len == s->cat_cap) {
		size_t nc = s->cat_cap ? s->cat_cap * 2u : 128u;
		cat_item *nc_arr = realloc(s->cat, nc * sizeof(*nc_arr));
		if (!nc_arr) {
			free(it->description);
			return;
		}
		s->cat = nc_arr;
		s->cat_cap = nc;
	}
	s->cat[s->cat_len++] = *it;
}

static void store_upsert_badge(seed_store *s, const badge_item *it) {
	if (it->badge_id <= 0 || it->place_id <= 0 || !it->name[0]) return;
	for (size_t i = 0; i < s->badge_len; i++) {
		if (s->badges[i].badge_id == it->badge_id) {
			free(s->badges[i].description);
			s->badges[i] = *it;
			return;
		}
	}
	if (s->badge_len == s->badge_cap) {
		size_t nc = s->badge_cap ? s->badge_cap * 2u : 64u;
		badge_item *nb = realloc(s->badges, nc * sizeof(*nb));
		if (!nb) {
			free(it->description);
			return;
		}
		s->badges = nb;
		s->badge_cap = nc;
	}
	s->badges[s->badge_len++] = *it;
}

static void store_upsert_pass(seed_store *s, const pass_item *it) {
	if (it->pass_id <= 0 || it->place_id <= 0 || !it->name[0]) return;
	for (size_t i = 0; i < s->pass_len; i++) {
		if (s->passes[i].pass_id == it->pass_id) {
			free(s->passes[i].description);
			s->passes[i] = *it;
			return;
		}
	}
	if (s->pass_len == s->pass_cap) {
		size_t nc = s->pass_cap ? s->pass_cap * 2u : 64u;
		pass_item *np = realloc(s->passes, nc * sizeof(*np));
		if (!np) {
			free(it->description);
			return;
		}
		s->passes = np;
		s->pass_cap = nc;
	}
	s->passes[s->pass_len++] = *it;
}

static void store_upsert_devprod(seed_store *s, const devprod_item *it) {
	if (it->product_id <= 0 || it->place_id <= 0 || !it->name[0]) return;
	for (size_t i = 0; i < s->devprod_len; i++) {
		if (s->devprods[i].product_id == it->product_id) {
			free(s->devprods[i].description);
			s->devprods[i] = *it;
			return;
		}
	}
	if (s->devprod_len == s->devprod_cap) {
		size_t nc = s->devprod_cap ? s->devprod_cap * 2u : 64u;
		devprod_item *nd = realloc(s->devprods, nc * sizeof(*nd));
		if (!nd) {
			free(it->description);
			return;
		}
		s->devprods = nd;
		s->devprod_cap = nc;
	}
	s->devprods[s->devprod_len++] = *it;
}

// ---- File ingestion passes --------------------------------------------------------------------

static void ingest_thumbnails(seed_store *s, const jv *root) {
	const jv *data = jv_get(root, "data");
	if (!data || data->type != JV_ARRAY) return;
	for (size_t i = 0; i < data->u.a.len; i++) {
		const jv *it = data->u.a.items[i];
		int64_t tid = jv_i64(jv_get(it, "targetId"), 0);
		const char *state = jv_str(jv_get(it, "state"), "");
		const char *url = jv_str(jv_get(it, "imageUrl"), "");
		if (tid > 0 && strcmp(state, "Completed") == 0 && url[0]) {
			store_add_thumb(s, tid, url);
		}
	}
}

static void ingest_toolbox_details(seed_store *s, const jv *root) {
	const jv *data = jv_get(root, "data");
	if (!data || data->type != JV_ARRAY) return;
	for (size_t i = 0; i < data->u.a.len; i++) {
		const jv *it = data->u.a.items[i];
		const jv *asset = jv_get(it, "asset");
		const jv *creator = jv_get(it, "creator");
		const jv *voting = jv_get(it, "voting");
		if (!asset || asset->type != JV_OBJECT) continue;

		tb_item rec;
		memset(&rec, 0, sizeof(rec));
		rec.asset_id = jv_i64(jv_get(asset, "id"), 0);
		rec.asset_type_id = (int)jv_i64(jv_get(asset, "typeId"), 10);
		snprintf(rec.asset_type, sizeof(rec.asset_type), "%s", toolbox_type_name(rec.asset_type_id));
		snprintf(rec.name, sizeof(rec.name), "%s", jv_str(jv_get(asset, "name"), ""));
		rec.description = xstrdup(jv_str(jv_get(asset, "description"), ""));
		rec.is_endorsed = jv_bool(jv_get(asset, "isEndorsed"), 0);

		rec.creator_id = jv_i64(jv_get(creator, "id"), 1);
		if (rec.creator_id <= 0) rec.creator_id = 1;
		snprintf(rec.creator_name, sizeof(rec.creator_name), "%s", jv_str(jv_get(creator, "name"), "Roblox"));
		int ctype = (int)jv_i64(jv_get(creator, "type"), 1);
		snprintf(rec.creator_type, sizeof(rec.creator_type), "%s", (ctype == 2) ? "Group" : "User");
		rec.creator_verified = jv_bool(jv_get(creator, "isVerifiedCreator"), 0);

		rec.vote_up = jv_i64(jv_get(voting, "upVotes"), 0);
		rec.vote_down = jv_i64(jv_get(voting, "downVotes"), 0);
		build_pg_text_array(jv_get(asset, "objectTypes"), jv_get(asset, "assetGenres"), rec.tags_pg,
		                    sizeof(rec.tags_pg));

		if (it->raw_start && it->raw_len > 0) {
			rec.raw_json = malloc(it->raw_len + 1u);
			if (rec.raw_json) {
				memcpy(rec.raw_json, it->raw_start, it->raw_len);
				rec.raw_json[it->raw_len] = '\0';
			}
		}
		if (!rec.raw_json) rec.raw_json = xstrdup("{}");
		store_upsert_tb(s, &rec);
	}
}

static void ingest_catalog_one(seed_store *s, const jv *it) {
	if (!it || it->type != JV_OBJECT) return;
	int64_t id = jv_i64(jv_get(it, "id"), 0);
	const char *name = jv_str(jv_get(it, "name"), "");
	if (id <= 0 || !name[0]) return;

	cat_item rec;
	memset(&rec, 0, sizeof(rec));
	rec.id = id;
	snprintf(rec.item_type, sizeof(rec.item_type), "%s", jv_str(jv_get(it, "itemType"), "Asset"));
	rec.asset_type_id = (int)jv_i64(jv_get(it, "assetType"), 0);
	snprintf(rec.name, sizeof(rec.name), "%s", name);
	rec.description = xstrdup(jv_str(jv_get(it, "description"), ""));
	rec.creator_id = jv_i64(jv_get(it, "creatorTargetId"), 1);
	if (rec.creator_id <= 0) rec.creator_id = 1;
	snprintf(rec.creator_name, sizeof(rec.creator_name), "%s", jv_str(jv_get(it, "creatorName"), "Roblox"));
	rec.creator_verified = jv_bool(jv_get(it, "creatorHasVerifiedBadge"), 0);
	rec.price = jv_i64(jv_get(it, "price"), 0);
	rec.lowest_price = jv_i64(jv_get(it, "lowestPrice"), rec.price);
	if (rec.lowest_price <= 0) rec.lowest_price = jv_i64(jv_get(it, "lowestResalePrice"), rec.price);
	rec.favorite_count = jv_i64(jv_get(it, "favoriteCount"), 0);
	rec.is_off_sale = jv_bool(jv_get(it, "isOffSale"), 0);

	const jv *restr = jv_get(it, "itemRestrictions");
	if (restr && restr->type == JV_ARRAY) {
		for (size_t i = 0; i < restr->u.a.len; i++) {
			const char *r = jv_str(restr->u.a.items[i], "");
			if (strcasestr(r, "Limited") != NULL || strcasestr(r, "Collectible") != NULL) {
				rec.is_limited = 1;
				break;
			}
		}
	}

	const char *created = jv_str(jv_get(it, "itemCreatedUtc"), "");
	if (strlen(created) >= 4 && isdigit((unsigned char)created[0])) {
		memcpy(rec.year, created, 4);
		rec.year[4] = '\0';
	}

	map_catalog_asset_type(rec.asset_type_id, rec.item_type, rec.is_limited, rec.asset_type_slug,
	                       sizeof(rec.asset_type_slug), rec.asset_type_label, sizeof(rec.asset_type_label),
	                       rec.market_item_type, sizeof(rec.market_item_type), rec.category, sizeof(rec.category),
	                       rec.subcategory, sizeof(rec.subcategory));

	store_upsert_cat(s, &rec);
}

static void ingest_catalog(seed_store *s, const jv *root) {
	const jv *data = jv_get(root, "data");
	if (data && data->type == JV_ARRAY) {
		for (size_t i = 0; i < data->u.a.len; i++) ingest_catalog_one(s, data->u.a.items[i]);
	} else {
		ingest_catalog_one(s, root);
	}
}

static void ingest_badges(seed_store *s, int64_t fallback_uid, const jv *root) {
	const jv *data = jv_get(root, "data");
	if (!data || data->type != JV_ARRAY) return;
	for (size_t i = 0; i < data->u.a.len; i++) {
		const jv *it = data->u.a.items[i];
		const jv *aw = jv_get(it, "awardingUniverse");
		const jv *stats = jv_get(it, "statistics");
		int64_t pid = jv_i64(jv_get(aw, "rootPlaceId"), 0);
		if (pid <= 0) {
			int64_t uid = jv_i64(jv_get(aw, "id"), fallback_uid);
			pid = store_find_place(s, uid);
		}
		if (pid <= 0) continue;

		badge_item rec;
		memset(&rec, 0, sizeof(rec));
		rec.badge_id = jv_i64(jv_get(it, "id"), 0);
		rec.place_id = pid;
		const char *nm = jv_str(jv_get(it, "displayName"), "");
		if (!nm[0]) nm = jv_str(jv_get(it, "name"), "");
		snprintf(rec.name, sizeof(rec.name), "%s", nm);
		const char *ds = jv_str(jv_get(it, "displayDescription"), "");
		if (!ds[0]) ds = jv_str(jv_get(it, "description"), "");
		rec.description = xstrdup(ds);
		rec.icon_id = jv_i64(jv_get(it, "displayIconImageId"), jv_i64(jv_get(it, "iconImageId"), 0));
		rec.enabled = jv_bool(jv_get(it, "enabled"), 1);
		rec.awarded_count = jv_i64(jv_get(stats, "awardedCount"), 0);
		store_upsert_badge(s, &rec);
	}
}

static void ingest_passes(seed_store *s, int64_t uid, const jv *root) {
	int64_t pid = store_find_place(s, uid);
	if (pid <= 0) return;
	const jv *arr = jv_get(root, "gamePasses");
	if (!arr || arr->type != JV_ARRAY) return;
	for (size_t i = 0; i < arr->u.a.len; i++) {
		const jv *it = arr->u.a.items[i];
		const jv *cr = jv_get(it, "creator");
		pass_item rec;
		memset(&rec, 0, sizeof(rec));
		rec.pass_id = jv_i64(jv_get(it, "id"), 0);
		rec.place_id = pid;
		rec.author_id = jv_i64(jv_get(cr, "creatorId"), 1);
		if (rec.author_id <= 0) rec.author_id = 1;
		const char *nm = jv_str(jv_get(it, "displayName"), "");
		if (!nm[0]) nm = jv_str(jv_get(it, "name"), "");
		snprintf(rec.name, sizeof(rec.name), "%s", nm);
		rec.description = xstrdup(jv_str(jv_get(it, "displayDescription"), ""));
		rec.icon_id = jv_i64(jv_get(it, "displayIconImageAssetId"), 0);
		rec.price_units = jv_i64(jv_get(it, "price"), jv_i64(jv_get(it, "userBasePriceInRobux"), 0));
		if (rec.price_units < 0) rec.price_units = 0;
		rec.is_for_sale = jv_bool(jv_get(it, "isForSale"), 0);
		store_upsert_pass(s, &rec);
	}
}

static void ingest_devprods(seed_store *s, int64_t uid, const jv *root) {
	int64_t pid = store_find_place(s, uid);
	if (pid <= 0) return;
	const jv *arr = jv_get(root, "developerProducts");
	if (!arr || arr->type != JV_ARRAY) return;
	for (size_t i = 0; i < arr->u.a.len; i++) {
		const jv *it = arr->u.a.items[i];
		devprod_item rec;
		memset(&rec, 0, sizeof(rec));
		rec.product_id = jv_i64(jv_get(it, "ProductId"), jv_i64(jv_get(it, "DeveloperProductId"), 0));
		rec.place_id = pid;
		const char *nm = jv_str(jv_get(it, "DisplayName"), "");
		if (!nm[0]) nm = jv_str(jv_get(it, "Name"), "");
		snprintf(rec.name, sizeof(rec.name), "%s", nm);
		const char *ds = jv_str(jv_get(it, "DisplayDescription"), "");
		if (!ds[0]) ds = jv_str(jv_get(it, "Description"), "");
		rec.description = xstrdup(ds);
		rec.icon_id = jv_i64(jv_get(it, "IconImageAssetId"), 0);
		rec.price_units = jv_i64(jv_get(it, "PriceInRobux"), jv_i64(jv_get(it, "UserBasePriceInRobux"), 1));
		if (rec.price_units <= 0) rec.price_units = 1;
		store_upsert_devprod(s, &rec);
	}
}

static int cmp_strptr(const void *a, const void *b) {
	const char *const *sa = (const char *const *)a;
	const char *const *sb = (const char *const *)b;
	return strcmp(*sa, *sb);
}

static int load_harvest_dir(const char *in_dir, seed_store *s) {
	char raw_dir[PATH_MAX];
	snprintf(raw_dir, sizeof(raw_dir), "%s/raw", in_dir);
	DIR *dir = opendir(raw_dir);
	if (!dir) {
		fprintf(stderr, "roblox-seed: failed to open '%s': %s\n", raw_dir, strerror(errno));
		return -1;
	}

	// Default mapping for Crossroads universe 13058 -> place 1818.
	store_add_uni(s, 13058, 1818);

	char **files = NULL;
	size_t nfiles = 0, cap = 0;
	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		size_t nl = strlen(de->d_name);
		if (nl < 6 || strcmp(de->d_name + nl - 5, ".json") != 0) continue;
		if (nfiles == cap) {
			size_t nc = cap ? cap * 2u : 64u;
			char **nf = realloc(files, nc * sizeof(*nf));
			if (!nf) break;
			files = nf;
			cap = nc;
		}
		files[nfiles++] = xstrdup(de->d_name);
	}
	closedir(dir);
	if (nfiles > 1) qsort(files, nfiles, sizeof(*files), cmp_strptr);

	// Pass 1: thumbnails and universe->place maps.
	for (size_t i = 0; i < nfiles; i++) {
		const char *fn = files[i];
		int is_thumb = (strncmp(fn, "thumbnails_", 11) == 0);
		int is_uni = (strncmp(fn, "universe_place_", 15) == 0);
		if (!is_thumb && !is_uni) continue;

		char path[PATH_MAX];
		int pn = snprintf(path, sizeof(path), "%s/%s", raw_dir, fn);
		if (pn < 0 || (size_t)pn >= sizeof(path)) continue;
		size_t len = 0;
		char *buf = read_file_all(path, &len);
		if (!buf) continue;
		jv *root = jv_parse(buf, len);
		if (root) {
			if (is_thumb) {
				ingest_thumbnails(s, root);
			} else if (is_uni) {
				int64_t pid = (int64_t)strtoll(fn + 15, NULL, 10);
				int64_t uid = jv_i64(jv_get(root, "universeId"), 0);
				store_add_uni(s, uid, pid);
			}
			jv_free(root);
		}
		free(buf);
	}

	// Pass 2: toolbox details, catalog pages, badges, game passes, developer products.
	for (size_t i = 0; i < nfiles; i++) {
		const char *fn = files[i];
		int is_tb = (strncmp(fn, "toolbox_details_", 16) == 0 || strncmp(fn, "toolbox_items_details_", 22) == 0);
		int is_cat = (strncmp(fn, "catalog_cat_", 12) == 0 || strncmp(fn, "catalog_sub_", 12) == 0 ||
		              strncmp(fn, "catalog_search_", 15) == 0 || strncmp(fn, "catalog_item_", 13) == 0);
		int is_badge = (strncmp(fn, "badges_universe_", 16) == 0);
		int is_pass = (strncmp(fn, "game_passes_universe_", 21) == 0);
		int is_devp = (strncmp(fn, "devproducts_universe_", 21) == 0);
		if (!is_tb && !is_cat && !is_badge && !is_pass && !is_devp) continue;

		char path[PATH_MAX];
		int pn = snprintf(path, sizeof(path), "%s/%s", raw_dir, fn);
		if (pn < 0 || (size_t)pn >= sizeof(path)) continue;
		size_t len = 0;
		char *buf = read_file_all(path, &len);
		if (!buf) continue;
		jv *root = jv_parse(buf, len);
		if (root) {
			if (is_tb)
				ingest_toolbox_details(s, root);
			else if (is_cat)
				ingest_catalog(s, root);
			else if (is_badge)
				ingest_badges(s, (int64_t)strtoll(fn + 16, NULL, 10), root);
			else if (is_pass)
				ingest_passes(s, (int64_t)strtoll(fn + 21, NULL, 10), root);
			else if (is_devp)
				ingest_devprods(s, (int64_t)strtoll(fn + 21, NULL, 10), root);
			jv_free(root);
		}
		free(buf);
	}

	for (size_t i = 0; i < nfiles; i++) free(files[i]);
	free(files);

	// Attach resolved thumbnail URLs across all record types.
	for (size_t i = 0; i < s->tb_len; i++) {
		const char *u = store_find_thumb(s, s->tb[i].asset_id);
		if (u[0]) snprintf(s->tb[i].thumbnail_url, sizeof(s->tb[i].thumbnail_url), "%s", u);
	}
	for (size_t i = 0; i < s->cat_len; i++) {
		const char *u = store_find_thumb(s, s->cat[i].id);
		if (u[0]) snprintf(s->cat[i].thumbnail_url, sizeof(s->cat[i].thumbnail_url), "%s", u);
	}
	for (size_t i = 0; i < s->badge_len; i++) {
		const char *u = store_find_thumb(s, s->badges[i].icon_id);
		if (u[0]) snprintf(s->badges[i].icon_url, sizeof(s->badges[i].icon_url), "%s", u);
	}
	for (size_t i = 0; i < s->pass_len; i++) {
		const char *u = store_find_thumb(s, s->passes[i].icon_id);
		if (u[0]) snprintf(s->passes[i].icon_url, sizeof(s->passes[i].icon_url), "%s", u);
	}
	for (size_t i = 0; i < s->devprod_len; i++) {
		const char *u = store_find_thumb(s, s->devprods[i].icon_id);
		if (u[0]) snprintf(s->devprods[i].icon_url, sizeof(s->devprods[i].icon_url), "%s", u);
	}

	return 0;
}

// ---- Postgres upsert --------------------------------------------------------------------------

static int seed_postgres(const char *dsn, const seed_store *s) {
	pq_api pq;
	if (pq_load(&pq) != 0) {
		fprintf(stderr, "roblox-seed: libpq.so.5 could not be loaded via dlopen\n");
		return -1;
	}
	pq_conn *conn = pq.connectdb(dsn);
	if (!conn || pq.status(conn) != 0) {
		fprintf(stderr, "roblox-seed: Postgres connect failed: %s\n", conn ? pq.error_msg(conn) : "oom");
		if (conn) pq.finish(conn);
		hw_sys_dlclose(pq.dl);
		return -1;
	}

	static const char *const DDL[] = {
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
	for (size_t i = 0; i < sizeof(DDL) / sizeof(DDL[0]); i++) {
		if (pq_exec(&pq, conn, DDL[i], 0, NULL) != 0) {
			pq.finish(conn);
			hw_sys_dlclose(pq.dl);
			return -1;
		}
	}

	size_t n_tb = 0, n_cat = 0, n_mkt = 0, n_pass = 0, n_devp = 0, n_badge = 0;

	// 1. Upsert roblox_toolbox_items
	static const char *const SQL_TB =
	    "INSERT INTO roblox_toolbox_items "
	    "(asset_id, asset_type_id, asset_type, name, description, creator_id, creator_name, "
	    " creator_type, creator_verified, is_endorsed, vote_up, vote_down, thumbnail_url, tags, raw_json, fetched_at) "
	    "VALUES ($1::bigint, $2::int, $3, $4, $5, $6::bigint, $7, $8, $9::bool, $10::bool, "
	    "        $11::bigint, $12::bigint, $13, $14::text[], $15::jsonb, NOW()) "
	    "ON CONFLICT (asset_id) DO UPDATE SET "
	    "asset_type_id = EXCLUDED.asset_type_id, asset_type = EXCLUDED.asset_type, "
	    "name = EXCLUDED.name, description = EXCLUDED.description, creator_id = EXCLUDED.creator_id, "
	    "creator_name = EXCLUDED.creator_name, creator_type = EXCLUDED.creator_type, "
	    "creator_verified = EXCLUDED.creator_verified, is_endorsed = EXCLUDED.is_endorsed, "
	    "vote_up = EXCLUDED.vote_up, vote_down = EXCLUDED.vote_down, "
	    "thumbnail_url = CASE WHEN EXCLUDED.thumbnail_url <> '' THEN EXCLUDED.thumbnail_url "
	    "                     ELSE roblox_toolbox_items.thumbnail_url END, "
	    "tags = EXCLUDED.tags, raw_json = EXCLUDED.raw_json, fetched_at = NOW();";

	for (size_t i = 0; i < s->tb_len; i++) {
		const tb_item *it = &s->tb[i];
		char aid[32], tid[16], cid[32], vup[32], vdn[32];
		snprintf(aid, sizeof(aid), "%" PRId64, it->asset_id);
		snprintf(tid, sizeof(tid), "%d", it->asset_type_id);
		snprintf(cid, sizeof(cid), "%" PRId64, it->creator_id);
		snprintf(vup, sizeof(vup), "%" PRId64, it->vote_up);
		snprintf(vdn, sizeof(vdn), "%" PRId64, it->vote_down);
		const char *params[15] = {
		    aid,
		    tid,
		    it->asset_type,
		    it->name,
		    it->description ? it->description : "",
		    cid,
		    it->creator_name,
		    it->creator_type,
		    it->creator_verified ? "true" : "false",
		    it->is_endorsed ? "true" : "false",
		    vup,
		    vdn,
		    it->thumbnail_url,
		    it->tags_pg[0] ? it->tags_pg : "{}",
		    it->raw_json ? it->raw_json : "{}",
		};
		if (pq_exec(&pq, conn, SQL_TB, 15, params) == 0) n_tb++;
	}

	// 2. Upsert catalog items into roblox_catalog_entries & roblox_market_listings
	static const char *const SQL_CAT =
	    "INSERT INTO roblox_catalog_entries "
	    "(place_id, slug, place_file, title, description, thumbnail_url, thumbnail_asset_url, "
	    " author_account_id, author_username, creator, asset_id, asset_type, download_url, "
	    " archived_source, year, favorites_count, is_published) "
	    "VALUES ($1::bigint, $2, '', $3, $4, $5, $5, $6::bigint, $7, $7, $1::bigint, $8, $9, "
	    "        'roblox-catalog', $10, $11::bigint, TRUE) "
	    "ON CONFLICT (place_id) DO UPDATE SET "
	    "title = EXCLUDED.title, description = EXCLUDED.description, "
	    "thumbnail_url = CASE WHEN EXCLUDED.thumbnail_url <> '' THEN EXCLUDED.thumbnail_url "
	    "                     ELSE roblox_catalog_entries.thumbnail_url END, "
	    "thumbnail_asset_url = CASE WHEN EXCLUDED.thumbnail_asset_url <> '' THEN EXCLUDED.thumbnail_asset_url "
	    "                           ELSE roblox_catalog_entries.thumbnail_asset_url END, "
	    "creator = EXCLUDED.creator, asset_type = EXCLUDED.asset_type, "
	    "favorites_count = EXCLUDED.favorites_count, updated_at = NOW() "
	    "WHERE roblox_catalog_entries.asset_type <> 'place';";

	static const char *const SQL_MKT_UPD = "UPDATE roblox_market_listings SET "
	                                       "title = $2, category = $3, subcategory = $4, description = $5, "
	                                       "thumbnail_url = CASE WHEN $6 <> '' THEN $6 ELSE thumbnail_url END, "
	                                       "is_limited = $7::bool, price_units = $8::bigint, updated_at = NOW() "
	                                       "WHERE item_key = $1 RETURNING listing_id;";

	static const char *const SQL_MKT_INS =
	    "INSERT INTO roblox_market_listings "
	    "(seller_account_id, item_type, place_id, item_key, title, price_units, "
	    " quantity_total, quantity_remaining, status, category, subcategory, description, thumbnail_url, is_limited) "
	    "VALUES ($1::bigint, $2, 1818, $3, $4, $5::bigint, 9999, 9999, 'active', $6, $7, $8, $9, $10::bool);";

	for (size_t i = 0; i < s->cat_len; i++) {
		const cat_item *it = &s->cat[i];
		char id_s[32], cid_s[32], fav_s[32], slug[96], dl[96];
		snprintf(id_s, sizeof(id_s), "%" PRId64, it->id);
		snprintf(cid_s, sizeof(cid_s), "%" PRId64, it->creator_id);
		snprintf(fav_s, sizeof(fav_s), "%" PRId64, it->favorite_count);
		snprintf(slug, sizeof(slug), "%s-%" PRId64, it->asset_type_slug, it->id);
		snprintf(dl, sizeof(dl), "/v1/asset?id=%" PRId64, it->id);
		const char *cparams[11] = {
		    id_s,
		    slug,
		    it->name,
		    it->description ? it->description : "",
		    it->thumbnail_url,
		    cid_s,
		    it->creator_name,
		    it->asset_type_slug,
		    dl,
		    it->year,
		    fav_s,
		};
		if (pq_exec(&pq, conn, SQL_CAT, 11, cparams) == 0) n_cat++;

		char item_key[64], price_s[32];
		snprintf(item_key, sizeof(item_key), "asset_%" PRId64, it->id);
		int64_t p = it->price > 0 ? it->price : (it->lowest_price > 0 ? it->lowest_price : 1);
		snprintf(price_s, sizeof(price_s), "%" PRId64, p);
		const char *uparams[8] = {
		    item_key,
		    it->name,
		    it->category,
		    it->subcategory,
		    it->description ? it->description : "",
		    it->thumbnail_url,
		    it->is_limited ? "true" : "false",
		    price_s,
		};
		pq_res *ures = pq.exec_params(conn, SQL_MKT_UPD, 8, NULL, uparams, NULL, NULL, 0);
		int updated = (ures && pq.result_status(ures) == 2 && pq.ntuples(ures) > 0);
		if (ures) pq.clear(ures);
		if (updated) {
			n_mkt++;
		} else {
			const char *iparams[10] = {
			    cid_s,
			    it->market_item_type,
			    item_key,
			    it->name,
			    price_s,
			    it->category,
			    it->subcategory,
			    it->description ? it->description : "",
			    it->thumbnail_url,
			    it->is_limited ? "true" : "false",
			};
			if (pq_exec(&pq, conn, SQL_MKT_INS, 10, iparams) == 0) n_mkt++;
		}
	}

	// 3. Upsert game passes
	static const char *const SQL_PASS =
	    "INSERT INTO roblox_catalog_passes "
	    "(pass_id, place_id, author_account_id, name, description, icon_url, price_units, is_for_sale) "
	    "SELECT $1::bigint, $2::bigint, $3::bigint, $4, $5, $6, $7::bigint, $8::bool "
	    "WHERE EXISTS (SELECT 1 FROM roblox_catalog_entries WHERE place_id = $2::bigint) "
	    "ON CONFLICT (pass_id) DO UPDATE SET "
	    "name = EXCLUDED.name, description = EXCLUDED.description, "
	    "icon_url = CASE WHEN EXCLUDED.icon_url <> '' THEN EXCLUDED.icon_url ELSE roblox_catalog_passes.icon_url END, "
	    "price_units = EXCLUDED.price_units, is_for_sale = EXCLUDED.is_for_sale, updated_at = NOW();";

	for (size_t i = 0; i < s->pass_len; i++) {
		const pass_item *it = &s->passes[i];
		char id_s[32], pid_s[32], aid_s[32], pr_s[32];
		snprintf(id_s, sizeof(id_s), "%" PRId64, it->pass_id);
		snprintf(pid_s, sizeof(pid_s), "%" PRId64, it->place_id);
		snprintf(aid_s, sizeof(aid_s), "%" PRId64, it->author_id);
		snprintf(pr_s, sizeof(pr_s), "%" PRId64, it->price_units);
		const char *params[8] = {
		    id_s,
		    pid_s,
		    aid_s,
		    it->name,
		    it->description ? it->description : "",
		    it->icon_url,
		    pr_s,
		    it->is_for_sale ? "true" : "false",
		};
		if (pq_exec(&pq, conn, SQL_PASS, 8, params) == 0) n_pass++;
	}

	// 4. Upsert developer products
	static const char *const SQL_DEVP =
	    "INSERT INTO roblox_catalog_dev_products "
	    "(product_id, place_id, author_account_id, name, description, icon_url, price_units, is_for_sale) "
	    "SELECT $1::bigint, $2::bigint, 1, $3, $4, $5, $6::bigint, TRUE "
	    "WHERE EXISTS (SELECT 1 FROM roblox_catalog_entries WHERE place_id = $2::bigint) "
	    "ON CONFLICT (product_id) DO UPDATE SET "
	    "name = EXCLUDED.name, description = EXCLUDED.description, "
	    "icon_url = CASE WHEN EXCLUDED.icon_url <> '' THEN EXCLUDED.icon_url "
	    "                ELSE roblox_catalog_dev_products.icon_url END, "
	    "price_units = EXCLUDED.price_units, updated_at = NOW();";

	for (size_t i = 0; i < s->devprod_len; i++) {
		const devprod_item *it = &s->devprods[i];
		char id_s[32], pid_s[32], pr_s[32];
		snprintf(id_s, sizeof(id_s), "%" PRId64, it->product_id);
		snprintf(pid_s, sizeof(pid_s), "%" PRId64, it->place_id);
		snprintf(pr_s, sizeof(pr_s), "%" PRId64, it->price_units);
		const char *params[6] = {
		    id_s, pid_s, it->name, it->description ? it->description : "", it->icon_url, pr_s,
		};
		if (pq_exec(&pq, conn, SQL_DEVP, 6, params) == 0) n_devp++;
	}

	// 5. Upsert badges
	static const char *const SQL_BADGE =
	    "INSERT INTO roblox_catalog_badges "
	    "(badge_id, place_id, author_account_id, name, description, icon_url, enabled, awarded_count) "
	    "SELECT $1::bigint, $2::bigint, 1, $3, $4, $5, $6::bool, $7::bigint "
	    "WHERE EXISTS (SELECT 1 FROM roblox_catalog_entries WHERE place_id = $2::bigint) "
	    "ON CONFLICT (badge_id) DO UPDATE SET "
	    "name = EXCLUDED.name, description = EXCLUDED.description, "
	    "icon_url = CASE WHEN EXCLUDED.icon_url <> '' THEN EXCLUDED.icon_url ELSE roblox_catalog_badges.icon_url END, "
	    "enabled = EXCLUDED.enabled, awarded_count = EXCLUDED.awarded_count, updated_at = NOW();";

	for (size_t i = 0; i < s->badge_len; i++) {
		const badge_item *it = &s->badges[i];
		char id_s[32], pid_s[32], aw_s[32];
		snprintf(id_s, sizeof(id_s), "%" PRId64, it->badge_id);
		snprintf(pid_s, sizeof(pid_s), "%" PRId64, it->place_id);
		snprintf(aw_s, sizeof(aw_s), "%" PRId64, it->awarded_count);
		const char *params[7] = {
		    id_s, pid_s, it->name, it->description ? it->description : "", it->icon_url, it->enabled ? "true" : "false",
		    aw_s,
		};
		if (pq_exec(&pq, conn, SQL_BADGE, 7, params) == 0) n_badge++;
	}

	printf("seeded_pg: toolbox=%zu catalog_entries=%zu market_listings=%zu passes=%zu dev_products=%zu badges=%zu\n",
	       n_tb, n_cat, n_mkt, n_pass, n_devp, n_badge);

	pq.finish(conn);
	hw_sys_dlclose(pq.dl);
	return 0;
}

// ---- Static JSON export for Astro -------------------------------------------------------------

static int export_static_json(const char *out_dir, const seed_store *s) {
	char tb_dir[PATH_MAX];
	snprintf(tb_dir, sizeof(tb_dir), "%s/toolbox", out_dir);
	if (mkdir_p(tb_dir) != 0) {
		fprintf(stderr, "roblox-seed: failed to create '%s': %s\n", tb_dir, strerror(errno));
		return -1;
	}

	// 1. marketplace-featured.json
	hw_buf mf;
	hw_buf_init(&mf);
	(void)buf_puts(&mf, "[\n");
	for (size_t i = 0; i < s->cat_len; i++) {
		const cat_item *it = &s->cat[i];
		if (i > 0) (void)buf_puts(&mf, ",\n");
		(void)buf_fmt(&mf, "  {\"id\":%" PRId64 ",\"itemType\":", it->id);
		(void)buf_json_str(&mf, it->item_type);
		(void)buf_puts(&mf, ",\"name\":");
		(void)buf_json_str(&mf, it->name);
		(void)buf_puts(&mf, ",\"creatorName\":");
		(void)buf_json_str(&mf, it->creator_name);
		(void)buf_fmt(&mf, ",\"creatorHasVerifiedBadge\":%s,\"price\":%" PRId64 ",\"lowestPrice\":%" PRId64,
		              it->creator_verified ? "true" : "false", it->price, it->lowest_price);
		(void)buf_puts(&mf, ",\"category\":");
		(void)buf_json_str(&mf, it->category);
		(void)buf_puts(&mf, ",\"subcategory\":");
		(void)buf_json_str(&mf, it->subcategory);
		(void)buf_puts(&mf, ",\"categories\":[\"featured\",");
		(void)buf_json_str(&mf, it->category);
		(void)buf_puts(&mf, "],\"assetType\":");
		(void)buf_json_str(&mf, it->asset_type_label);
		if (it->asset_type_id > 0)
			(void)buf_fmt(&mf, ",\"assetTypeId\":%d", it->asset_type_id);
		else
			(void)buf_puts(&mf, ",\"assetTypeId\":null");
		(void)buf_puts(&mf, ",\"description\":");
		(void)buf_json_str(&mf, it->description ? it->description : "");
		(void)buf_fmt(&mf, ",\"favoriteCount\":%" PRId64 ",\"isLimited\":%s,\"isOffSale\":%s,\"itemRestrictions\":%s",
		              it->favorite_count, it->is_limited ? "true" : "false", it->is_off_sale ? "true" : "false",
		              it->is_limited ? "[\"Limited\"]" : "[]");
		(void)buf_puts(&mf, ",\"thumbUrl\":");
		(void)buf_json_str(&mf, it->thumbnail_url);
		(void)buf_putc(&mf, '}');
	}
	(void)buf_puts(&mf, "\n]\n");

	char mf_path[PATH_MAX];
	snprintf(mf_path, sizeof(mf_path), "%s/marketplace-featured.json", out_dir);
	int rc = write_file_atomic(mf_path, hw_buf_head(&mf), hw_buf_avail(&mf));
	hw_buf_free(&mf);
	if (rc != 0) {
		fprintf(stderr, "roblox-seed: failed to write '%s'\n", mf_path);
		return -1;
	}
	printf("exported: %s (%zu items)\n", mf_path, s->cat_len);

	// 2. toolbox/{models,audio,decals,meshes,plugins}.json
	static const struct {
		int type_id;
		const char *file;
		const char *label;
	} TB_FILES[] = {
	    {10, "models.json", "Model"},    {3, "audio.json", "Audio"},     {13, "decals.json", "Decal"},
	    {40, "meshes.json", "MeshPart"}, {38, "plugins.json", "Plugin"},
	};

	for (size_t fi = 0; fi < sizeof(TB_FILES) / sizeof(TB_FILES[0]); fi++) {
		size_t count = 0;
		for (size_t i = 0; i < s->tb_len; i++) {
			if (s->tb[i].asset_type_id == TB_FILES[fi].type_id) count++;
		}
		hw_buf tb;
		hw_buf_init(&tb);
		(void)buf_fmt(&tb, "{\"assetTypeId\":%d,\"assetType\":", TB_FILES[fi].type_id);
		(void)buf_json_str(&tb, TB_FILES[fi].label);
		(void)buf_fmt(&tb, ",\"totalResults\":%zu,\"data\":[\n", count);
		size_t emitted = 0;
		for (size_t i = 0; i < s->tb_len; i++) {
			const tb_item *it = &s->tb[i];
			if (it->asset_type_id != TB_FILES[fi].type_id) continue;
			if (emitted > 0) (void)buf_puts(&tb, ",\n");
			(void)buf_fmt(&tb, "  {\"assetId\":%" PRId64 ",\"assetTypeId\":%d,\"assetType\":", it->asset_id,
			              it->asset_type_id);
			(void)buf_json_str(&tb, it->asset_type);
			(void)buf_puts(&tb, ",\"name\":");
			(void)buf_json_str(&tb, it->name);
			(void)buf_puts(&tb, ",\"description\":");
			(void)buf_json_str(&tb, it->description ? it->description : "");
			(void)buf_fmt(&tb, ",\"creatorId\":%" PRId64 ",\"creatorName\":", it->creator_id);
			(void)buf_json_str(&tb, it->creator_name);
			(void)buf_puts(&tb, ",\"creatorType\":");
			(void)buf_json_str(&tb, it->creator_type);
			(void)buf_fmt(&tb,
			              ",\"creatorVerified\":%s,\"isEndorsed\":%s,\"voteUp\":%" PRId64 ",\"voteDown\":%" PRId64
			              ",\"thumbnailUrl\":",
			              it->creator_verified ? "true" : "false", it->is_endorsed ? "true" : "false", it->vote_up,
			              it->vote_down);
			(void)buf_json_str(&tb, it->thumbnail_url);
			(void)buf_putc(&tb, '}');
			emitted++;
		}
		(void)buf_puts(&tb, "\n]}\n");

		char p[PATH_MAX];
		int pn = snprintf(p, sizeof(p), "%s/%s", tb_dir, TB_FILES[fi].file);
		if (pn < 0 || (size_t)pn >= sizeof(p)) {
			fprintf(stderr, "roblox-seed: path too long: '%s/%s'\n", tb_dir, TB_FILES[fi].file);
			hw_buf_free(&tb);
			return -1;
		}
		int wrc = write_file_atomic(p, hw_buf_head(&tb), hw_buf_avail(&tb));
		hw_buf_free(&tb);
		if (wrc != 0) {
			fprintf(stderr, "roblox-seed: failed to write '%s'\n", p);
			return -1;
		}
		printf("exported: %s (%zu items)\n", p, emitted);
	}
	return 0;
}

// ---- CLI dispatcher ---------------------------------------------------------------------------

static void print_usage(FILE *fp) {
	fprintf(fp,
	        "usage: holywisp roblox-seed [options]\n"
	        "\n"
	        "options:\n"
	        "  --in <dir>             harvest directory containing raw/*.json (default: %s)\n"
	        "  --pg-dsn <dsn>         Postgres DSN (falls back to HOLYWISP_PG_DSN / DATABASE_URL)\n"
	        "  --export-static <dir>  export marketplace-featured.json and toolbox/*.json\n"
	        "  -h, --help             show this help\n",
	        SEED_DEFAULT_IN_DIR);
}

int hw_rbx_seed_dispatch(int argc, char **argv) {
	if (argc < 2 || strcmp(argv[1], "roblox-seed") != 0) return -1;

	const char *in_dir = SEED_DEFAULT_IN_DIR;
	const char *pg_dsn = NULL;
	const char *export_dir = NULL;

	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			print_usage(stdout);
			return 0;
		} else if (strcmp(argv[i], "--in") == 0 && i + 1 < argc) {
			in_dir = argv[++i];
		} else if (strcmp(argv[i], "--pg-dsn") == 0 && i + 1 < argc) {
			pg_dsn = argv[++i];
		} else if (strcmp(argv[i], "--export-static") == 0 && i + 1 < argc) {
			export_dir = argv[++i];
		} else {
			fprintf(stderr, "roblox-seed: unknown or incomplete option '%s'\n", argv[i]);
			print_usage(stderr);
			return 2;
		}
	}

	if (!pg_dsn || !*pg_dsn) pg_dsn = getenv("HOLYWISP_PG_DSN");
	if (!pg_dsn || !*pg_dsn) pg_dsn = getenv("DATABASE_URL");

	seed_store store;
	memset(&store, 0, sizeof(store));
	if (load_harvest_dir(in_dir, &store) != 0) {
		store_free(&store);
		return 1;
	}
	printf("loaded: thumbs=%zu universes=%zu toolbox=%zu catalog=%zu passes=%zu dev_products=%zu badges=%zu\n",
	       store.thumb_len, store.uni_len, store.tb_len, store.cat_len, store.pass_len, store.devprod_len,
	       store.badge_len);

	int rc = 0;
	if (pg_dsn && *pg_dsn) {
		if (seed_postgres(pg_dsn, &store) != 0) rc = 1;
	}
	if (export_dir && *export_dir) {
		if (export_static_json(export_dir, &store) != 0) rc = 1;
	}
	store_free(&store);
	return rc;
}
