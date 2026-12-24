/*
 * apps/roblox_catalog.c - First-party Roblox catalog app module (`use roblox_catalog;`).
 *
 * Mounts `/roblox/catalog` and provides:
 *   GET    /roblox/catalog/health
 *   GET    /roblox/catalog/entries              (curated/popular/top_rated/updated keyset pagination, optional
 * tag/asset_type) GET    /roblox/catalog/assets               (downloadable clothing/asset browse with asset_type,
 * category, q, cursor) GET    /roblox/catalog/asset-types          (distinct non-place asset_type values with counts)
 *   GET    /roblox/catalog/assets/<asset_id>    (single downloadable catalog asset metadata)
 *   GET    /roblox/catalog/search               (full-text + title-prefix + tag search via search side table)
 *   GET    /roblox/catalog/entries/<id>         (single place metadata + votes/favorites/visits + RCC room link)
 *   POST   /roblox/catalog/entries              (authenticated author/admin upsert)
 *   PATCH  /roblox/catalog/entries/<id>         (authenticated author/admin partial metadata update)
 *   PUT    /roblox/catalog/entries/<id>/vote    (authenticated idempotent like/dislike/clear)
 *   POST   /roblox/catalog/entries/<id>/favorite (authenticated favorite)
 *   DELETE /roblox/catalog/entries/<id>/favorite (authenticated unfavorite)
 *   GET    /roblox/catalog/favorites/me         (authenticated caller favorites)
 *   POST   /roblox/catalog/entries/<id>/visit   (increment visit + popularity counter)
 */
#include "roblox_catalog.h"

#include "holywisp/buf.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"

#include "roblox_archive_seed.h"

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

// ---- Module state & session hook --------------------------------------------------------------

static hw_roblox_session_lookup_fn g_catalog_session_lookup = NULL;

void hw_roblox_catalog_set_session_lookup(hw_roblox_session_lookup_fn fn) {
	g_catalog_session_lookup = fn;
}

typedef struct catalog_state {
	hw_app_pg_pool *pg;
	char rcc_rooms_base[128];
	int schema_ready;
} catalog_state;

// ---- Small buffer / JSON / HTTP helpers -------------------------------------------------------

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

static int pg_exec_conn(hw_app_pg_pool *pg, void *conn, const char *sql, int nparams, const char *const *params,
                        hw_app_pg_result *out) {
	if (!pg || !conn || !pg->ops || !pg->ops->exec_params_conn) {
		if (out) {
			memset(out, 0, sizeof(*out));
			snprintf(out->err, sizeof(out->err), "postgres transactional connection unavailable");
		}
		return -1;
	}
	return pg->ops->exec_params_conn(pg->impl, conn, sql, nparams, params, out);
}

static void tx_rollback_and_release(hw_app_pg_pool *pg, void *conn) {
	hw_app_pg_result rb;
	memset(&rb, 0, sizeof(rb));
	(void)pg_exec_conn(pg, conn, "ROLLBACK", 0, NULL, &rb);
	pg_result_free(&rb);
	pg->ops->release_conn(pg->impl, conn);
}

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

static int resp_json_buf(hw_app_http_resp *resp, int status, const hw_buf *b) {
	resp->status = status;
	snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
	if (hw_buf_avail(b) > 0) {
		if (hw_app_http_resp_set_body(resp, hw_buf_head(b), hw_buf_avail(b)) != 0) return -1;
	} else {
		if (hw_app_http_resp_set_body(resp, "{}", 2) != 0) return -1;
	}
	return 1;
}

static int resp_send_json(hw_app_http_resp *resp, int status, const hw_buf *b, int is_head) {
	resp->status = status;
	snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
	if (is_head) return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
	return resp_json_buf(resp, status, b);
}

static int resp_err(hw_app_http_resp *resp, int status, const char *msg) {
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"error\":") != 0 || buf_json_str(&b, msg ? msg : "error") != 0 || buf_putc(&b, '}') != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = resp_json_buf(resp, status, &b);
	hw_buf_free(&b);
	return rc;
}

static int hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

// Extract and percent-decode a query parameter into `out`. Returns 1 if found, 0 if absent, -1 on error.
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
			size_t o = 0;
			for (size_t i = 0; i < vlen; i++) {
				char ch = val[i];
				if (ch == '+') {
					ch = ' ';
				} else if (ch == '%') {
					if (i + 2 >= vlen) return -1;
					int hi = hex_val(val[i + 1]);
					int lo = hex_val(val[i + 2]);
					if (hi < 0 || lo < 0) return -1;
					ch = (char)((hi << 4) | lo);
					i += 2;
				}
				if (ch == '\0' || ((unsigned char)ch < 0x20u && ch != ' ') || (unsigned char)ch == 0x7fu) return -1;
				if (o + 1 >= out_cap) return -1;
				out[o++] = ch;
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
	if (!s || !*s || !out) return -1;
	if (s[0] == '+' || isspace((unsigned char)s[0])) return -1;
	errno = 0;
	char *end = NULL;
	long long v = strtoll(s, &end, 10);
	if (errno != 0 || !end || *end != '\0') return -1;
	*out = (int64_t)v;
	return 0;
}

static int valid_tag(const char *s) {
	if (!s || !*s) return 0;
	size_t n = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++, n++) {
		if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_')) return 0;
	}
	return n > 0 && n <= HW_ROBLOX_CATALOG_MAX_TAG_LEN;
}

static int valid_slug(const char *s) {
	if (!s || !*s) return 0;
	size_t n = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++, n++) {
		if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-')) return 0;
	}
	return n > 0 && n <= 96;
}

static int valid_place_file(const char *s) {
	if (!s || !*s) return 0;
	if (strstr(s, "..") != NULL) return 0;
	size_t n = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++, n++) {
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' ||
		      *p == '-' || *p == '.')) {
			return 0;
		}
	}
	return n > 0 && n <= 128;
}

static int valid_thumbnail(const char *s) {
	if (!s || !*s) return 1; // empty is allowed
	size_t len = strlen(s);
	if (len > 512) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < 0x21u || c > 0x7eu || c == '\\') return 0;
		if (c == '.' && i + 1 < len && s[i + 1] == '.') return 0;
		if (c == '/' && i + 1 < len && s[i + 1] == '/') return 0;
		if (c == '%' && i + 2 < len && s[i + 1] == '2' && (s[i + 2] == 'e' || s[i + 2] == 'E')) return 0;
	}
	return strncmp(s, "/thumbs/", 8) == 0 || strncmp(s, "/uploads/assets/", 16) == 0 ||
	       strncmp(s, "/rbx/thumb/", 11) == 0 || strncmp(s, "/stomp/thumb/", 13) == 0;
}

static int valid_genre(const char *s) {
	if (!s || !*s) return 0;
	size_t n = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++, n++) {
		if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_')) return 0;
	}
	return n > 0 && n <= 32;
}

// ---- Minimal JSON object field extractors -----------------------------------------------------

static const char *skip_ws(const char *p, const char *end) {
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *skip_json_value(const char *p, const char *end);

static const char *skip_json_string(const char *p, const char *end) {
	if (p >= end || *p != '"') return NULL;
	p++;
	while (p < end) {
		if (*p == '\\') {
			p += 2;
			if (p > end) return NULL;
			continue;
		}
		if (*p == '"') return p + 1;
		p++;
	}
	return NULL;
}

static const char *skip_json_value(const char *p, const char *end) {
	p = skip_ws(p, end);
	if (p >= end) return NULL;
	if (*p == '"') return skip_json_string(p, end);
	if (*p == '{' || *p == '[') {
		char open = *p;
		char close = (open == '{') ? '}' : ']';
		int depth = 1;
		p++;
		while (p < end && depth > 0) {
			if (*p == '"') {
				p = skip_json_string(p, end);
				if (!p) return NULL;
				continue;
			}
			if (*p == open)
				depth++;
			else if (*p == close)
				depth--;
			p++;
		}
		return depth == 0 ? p : NULL;
	}
	while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
	return p;
}

// Locate a top-level field value pointer inside a JSON object. Returns 1 if found, 0 if absent, -1 on syntax error.
static int json_find_field(const char *body, size_t body_len, const char *key, const char **val_out,
                           const char **val_end_out) {
	const char *end = body + body_len;
	const char *p = skip_ws(body, end);
	if (p >= end || *p != '{') return -1;
	p++;
	size_t klen = strlen(key);
	for (;;) {
		p = skip_ws(p, end);
		if (p >= end) return -1;
		if (*p == '}') return 0;
		if (*p != '"') return -1;
		const char *ks = p + 1;
		const char *ke = skip_json_string(p, end);
		if (!ke) return -1;
		size_t cur_klen = (size_t)((ke - 1) - ks);
		p = skip_ws(ke, end);
		if (p >= end || *p != ':') return -1;
		p = skip_ws(p + 1, end);
		const char *vs = p;
		const char *ve = skip_json_value(p, end);
		if (!ve) return -1;
		if (cur_klen == klen && memcmp(ks, key, klen) == 0) {
			*val_out = vs;
			*val_end_out = ve;
			return 1;
		}
		p = skip_ws(ve, end);
		if (p >= end) return -1;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '}') return 0;
		return -1;
	}
}

static int decode_json_string_span(const char *vs, const char *ve, char *out, size_t out_cap) {
	if (!vs || !ve || vs + 2 > ve || *vs != '"' || *(ve - 1) != '"' || out_cap == 0) return -1;
	size_t o = 0;
	for (const char *p = vs + 1; p < ve - 1; p++) {
		char ch = *p;
		if (ch == '\\') {
			p++;
			if (p >= ve - 1) return -1;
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
				return -1;
			}
		} else if ((unsigned char)ch < 0x20u) {
			return -1;
		}
		if (o + 1 >= out_cap) return -1;
		out[o++] = ch;
	}
	out[o] = '\0';
	return 0;
}

static int json_get_string(const char *body, size_t len, const char *key, char *out, size_t out_cap) {
	const char *vs = NULL;
	const char *ve = NULL;
	int f = json_find_field(body, len, key, &vs, &ve);
	if (f <= 0) return f;
	if (decode_json_string_span(vs, ve, out, out_cap) != 0) return -1;
	return 1;
}

static int json_get_i64(const char *body, size_t len, const char *key, int64_t *out) {
	const char *vs = NULL;
	const char *ve = NULL;
	int f = json_find_field(body, len, key, &vs, &ve);
	if (f <= 0) return f;
	size_t n = (size_t)(ve - vs);
	if (n == 0 || n >= 32) return -1;
	char tmp[32];
	memcpy(tmp, vs, n);
	tmp[n] = '\0';
	if (parse_i64(tmp, out) != 0) return -1;
	return 1;
}

static int json_get_bool(const char *body, size_t len, const char *key, int *out) {
	const char *vs = NULL;
	const char *ve = NULL;
	int f = json_find_field(body, len, key, &vs, &ve);
	if (f <= 0) return f;
	size_t n = (size_t)(ve - vs);
	if (n == 4 && memcmp(vs, "true", 4) == 0) {
		*out = 1;
		return 1;
	}
	if (n == 5 && memcmp(vs, "false", 5) == 0) {
		*out = 0;
		return 1;
	}
	return -1;
}

// Parse JSON string array `tags` into a Postgres TEXT[] literal `{"a","b"}` after validating each tag.
static int json_get_pg_tags_array(const char *body, size_t len, const char *key, char *out, size_t out_cap) {
	const char *vs = NULL;
	const char *ve = NULL;
	int f = json_find_field(body, len, key, &vs, &ve);
	if (f <= 0) return f;
	if (vs + 2 > ve || *vs != '[' || *(ve - 1) != ']') return -1;

	size_t o = 0;
	if (out_cap < 3) return -1;
	out[o++] = '{';
	const char *p = skip_ws(vs + 1, ve - 1);
	size_t count = 0;
	while (p < ve - 1) {
		if (*p != '"') return -1;
		const char *se = skip_json_string(p, ve - 1);
		if (!se) return -1;
		char tag[HW_ROBLOX_CATALOG_MAX_TAG_LEN + 2];
		if (decode_json_string_span(p, se, tag, sizeof(tag)) != 0) return -1;
		for (char *c = tag; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!valid_tag(tag)) return -1;
		if (count >= HW_ROBLOX_CATALOG_MAX_TAGS) return -1;
		size_t tlen = strlen(tag);
		if (o + (count > 0 ? 1 : 0) + tlen + 2 >= out_cap) return -1;
		if (count > 0) out[o++] = ',';
		memcpy(out + o, tag, tlen);
		o += tlen;
		count++;
		p = skip_ws(se, ve - 1);
		if (p < ve - 1) {
			if (*p != ',') return -1;
			p = skip_ws(p + 1, ve - 1);
		}
	}
	out[o++] = '}';
	out[o] = '\0';
	return 1;
}

// ---- Schema & Migrations ----------------------------------------------------------------------

// ---- Archive seed (staged classic places) -----------------------------------------------------

// The archive seed lands in one multi-row INSERT per table, with every value a bound
// parameter: no title or file name is ever pasted into SQL text. A slug that another row
// already owns would fail the whole statement, so the seed runs in small batches and a
// batch that hits a slug clash is retried row by row (the clashing row is skipped, the
// rest of the archive still lands).
#define HW_ARCHIVE_SEED_BATCH 64

static const char *const HW_ARCHIVE_SEED_DESC_REAL = "Classic Roblox experience restored from the community archive.";
static const char *const HW_ARCHIVE_SEED_DESC_SYNTH =
    "Classic Roblox experience from the community archive (offline copy, not the live Roblox place).";

// One INSERT for one row, used when a batch has to fall back to single rows.
static int catalog_seed_row(catalog_state *st, const hw_archive_seed_row *row, int synthetic, char *err,
                            size_t err_cap) {
	hw_buf sql;
	hw_buf_init(&sql);
	const char *params[8];
	int nparams = 0;
	char pid_s[24];
	snprintf(pid_s, sizeof(pid_s), "%lld", (long long)row->place_id);
	char thumb[128];
	if (row->has_icon) {
		snprintf(thumb, sizeof(thumb), "/thumbs/%lld-icon.png", (long long)row->place_id);
	} else {
		thumb[0] = '\0';
	}
	char pop[24];
	snprintf(pop, sizeof(pop), "%lld", 200000LL + (long long)(row->place_id % 100000));
	params[nparams++] = pid_s;
	params[nparams++] = row->slug;
	params[nparams++] = row->place_file;
	params[nparams++] = row->title;
	params[nparams++] = synthetic ? HW_ARCHIVE_SEED_DESC_SYNTH : HW_ARCHIVE_SEED_DESC_REAL;
	params[nparams++] = thumb;
	params[nparams++] = pop;
	const char *prefix = "INSERT INTO roblox_catalog_entries "
	                     "(place_id, slug, place_file, title, description, thumbnail_url, tags, genre, "
	                     "author_account_id, author_username, curated_rank, popularity_score, max_players, "
	                     "is_published) VALUES ($1::bigint, $2, $3, $4, $5, $6, "
	                     "ARRAY['trending','2006-2014','classic'], 'classic', 1, 'Roblox Archive', 600, "
	                     "$7::bigint, 12, TRUE) "
	                     "ON CONFLICT (place_id) DO UPDATE SET place_file = EXCLUDED.place_file, "
	                     "title = EXCLUDED.title, thumbnail_url = EXCLUDED.thumbnail_url, "
	                     "is_published = TRUE, "
	                     "popularity_score = GREATEST(roblox_catalog_entries.popularity_score, "
	                     "EXCLUDED.popularity_score), updated_at = NOW();";
	if (hw_buf_append(&sql, prefix, strlen(prefix)) != 0 || hw_buf_append_u8(&sql, 0) != 0) {
		hw_buf_free(&sql);
		return -1;
	}
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	int rc = pg_exec(st->pg, (const char *)hw_buf_head(&sql), nparams, params, &res);
	if (rc != 0) {
		// A slug another row already owns is not a reason to abort the whole seed: the
		// archive has hundreds of files and two of them can normalise to one slug. Skip
		// that one file and keep going, so the rest of the archive still lands.
		if (res.err[0] != '\0' && strstr(res.err, "roblox_catalog_entries_slug_key") != NULL) {
			HW_WARN_LIMITED("roblox_catalog", "catalog seed %lld skipped (slug %s taken)", (long long)row->place_id,
			                row->slug);
			pg_result_free(&res);
			hw_buf_free(&sql);
			return 0;
		}
		if (err && err_cap > 0) {
			snprintf(err, err_cap, "catalog seed %lld failed: %s", (long long)row->place_id,
			         res.err[0] ? res.err : "pg error");
		}
		pg_result_free(&res);
		hw_buf_free(&sql);
		return -1;
	}
	pg_result_free(&res);
	hw_buf_free(&sql);
	return 0;
}

// Insert one batch of rows in a single statement. Returns 0 on success, 1 when the batch
// hit a slug clash (the caller retries the rows one by one), -1 on a real error.
static int catalog_seed_batch(catalog_state *st, const hw_archive_seed_row *rows, size_t count, int synthetic,
                              char *err, size_t err_cap) {
	if (count == 0) return 0;
	hw_buf sql;
	hw_buf_init(&sql);
	const char *prefix = "INSERT INTO roblox_catalog_entries "
	                     "(place_id, slug, place_file, title, description, thumbnail_url, tags, genre, "
	                     "author_account_id, author_username, curated_rank, popularity_score, max_players, "
	                     "is_published) VALUES";
	if (hw_buf_append(&sql, prefix, strlen(prefix)) != 0) {
		hw_buf_free(&sql);
		return -1;
	}
	// Each row needs 7 parameters, so a batch of N needs 7N.
	const int params_cap = HW_ARCHIVE_SEED_BATCH * 7 + 8;
	const char **params = (const char **)calloc((size_t)params_cap, sizeof(*params));
	// The bound values have to outlive the loop, so the three formatted strings per row live
	// in one arena instead of on the stack.
	char(*strs)[160] = calloc((size_t)HW_ARCHIVE_SEED_BATCH * 3, sizeof(*strs));
	if (!params || !strs) {
		free(params);
		free(strs);
		hw_buf_free(&sql);
		return -1;
	}
	int nparams = 0;
	for (size_t i = 0; i < count; i++) {
		const hw_archive_seed_row *row = &rows[i];
		char *pid_s = strs[i * 3];
		char *thumb = strs[i * 3 + 1];
		char *pop = strs[i * 3 + 2];
		snprintf(pid_s, 160, "%lld", (long long)row->place_id);
		if (row->has_icon) {
			snprintf(thumb, 160, "/thumbs/%lld-icon.png", (long long)row->place_id);
		} else {
			thumb[0] = '\0';
		}
		snprintf(pop, 160, "%lld", 200000LL + (long long)(row->place_id % 100000));
		if (i > 0 && hw_buf_append_u8(&sql, ',') != 0) {
			free(params);
			free(strs);
			hw_buf_free(&sql);
			return -1;
		}
		char tuple[256];
		snprintf(tuple, sizeof(tuple),
		         " ($%d::bigint, $%d, $%d, $%d, $%d, $%d, "
		         "ARRAY['trending','2006-2014','classic'], 'classic', 1, 'Roblox Archive', 600, "
		         "$%d::bigint, 12, TRUE)",
		         nparams + 1, nparams + 2, nparams + 3, nparams + 4, nparams + 5, nparams + 6, nparams + 7);
		if (hw_buf_append(&sql, tuple, strlen(tuple)) != 0) {
			free(params);
			free(strs);
			hw_buf_free(&sql);
			return -1;
		}
		params[nparams++] = pid_s;
		params[nparams++] = row->slug;
		params[nparams++] = row->place_file;
		params[nparams++] = row->title;
		params[nparams++] = synthetic ? HW_ARCHIVE_SEED_DESC_SYNTH : HW_ARCHIVE_SEED_DESC_REAL;
		params[nparams++] = thumb;
		params[nparams++] = pop;
	}
	const char *suffix = " ON CONFLICT (place_id) DO UPDATE SET place_file = EXCLUDED.place_file, "
	                     "title = EXCLUDED.title, thumbnail_url = EXCLUDED.thumbnail_url, "
	                     "is_published = TRUE, "
	                     "popularity_score = GREATEST(roblox_catalog_entries.popularity_score, "
	                     "EXCLUDED.popularity_score), updated_at = NOW();";
	if (hw_buf_append(&sql, suffix, strlen(suffix)) != 0 || hw_buf_append_u8(&sql, 0) != 0) {
		free(params);
		free(strs);
		hw_buf_free(&sql);
		return -1;
	}
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	int rc = pg_exec(st->pg, (const char *)hw_buf_head(&sql), nparams, params, &res);
	int out = 0;
	if (rc != 0) {
		if (res.err[0] != '\0' && strstr(res.err, "roblox_catalog_entries_slug_key") != NULL) {
			out = 1; // A slug clash: the caller retries the rows one by one.
		} else {
			if (err && err_cap > 0) {
				snprintf(err, err_cap, "catalog seed batch failed: %s", res.err[0] ? res.err : "pg error");
			}
			out = -1;
		}
	}
	pg_result_free(&res);
	free(params);
	free(strs);
	hw_buf_free(&sql);
	return out;
}

static int catalog_seed_table(catalog_state *st, const hw_archive_seed_row *rows, size_t count, int synthetic,
                              char *err, size_t err_cap) {
	for (size_t off = 0; off < count;) {
		size_t n = count - off;
		if (n > HW_ARCHIVE_SEED_BATCH) n = HW_ARCHIVE_SEED_BATCH;
		int rc = catalog_seed_batch(st, &rows[off], n, synthetic, err, err_cap);
		if (rc < 0) return -1;
		if (rc > 0) {
			// Retry the batch row by row so one clashing slug costs one row, not the batch.
			for (size_t i = 0; i < n; i++) {
				if (catalog_seed_row(st, &rows[off + i], synthetic, err, err_cap) != 0) return -1;
			}
		}
		off += n;
	}
	return 0;
}

static int catalog_seed_archive_places(catalog_state *st, char *err, size_t err_cap) {
	if (catalog_seed_table(st, HW_ARCHIVE_SEED_REAL, HW_ARCHIVE_SEED_REAL_COUNT, 0, err, err_cap) != 0) return -1;
	if (catalog_seed_table(st, HW_ARCHIVE_SEED_SYNTH, HW_ARCHIVE_SEED_SYNTH_COUNT, 1, err, err_cap) != 0) return -1;
	return 0;
}

static int catalog_init_schema(catalog_state *st, char *err, size_t err_cap) {
	static const char *const STMTS[] = {
	    "CREATE TABLE IF NOT EXISTS roblox_schema_migrations ("
	    "module TEXT NOT NULL,"
	    "version INTEGER NOT NULL,"
	    "applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "PRIMARY KEY (module, version)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS roblox_catalog_entries ("
	    "place_id BIGINT PRIMARY KEY CHECK (place_id > 0),"
	    "slug TEXT NOT NULL UNIQUE,"
	    "place_file TEXT NOT NULL,"
	    "title TEXT NOT NULL,"
	    "description TEXT NOT NULL DEFAULT '',"
	    "thumbnail_url TEXT NOT NULL DEFAULT '',"
	    "tags TEXT[] NOT NULL DEFAULT '{}',"
	    "author_account_id BIGINT NOT NULL,"
	    "author_username TEXT NOT NULL,"
	    "curated_rank INTEGER NOT NULL DEFAULT 0,"
	    "popularity_score BIGINT NOT NULL DEFAULT 0,"
	    "active_players INTEGER NOT NULL DEFAULT 0,"
	    "active_rooms INTEGER NOT NULL DEFAULT 0,"
	    "is_published BOOLEAN NOT NULL DEFAULT TRUE,"
	    "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()"
	    ");",

	    "CREATE TABLE IF NOT EXISTS roblox_catalog_search ("
	    "place_id BIGINT PRIMARY KEY REFERENCES roblox_catalog_entries(place_id) ON DELETE CASCADE,"
	    "search_vec TSVECTOR NOT NULL,"
	    "title_lower TEXT NOT NULL,"
	    "tags TEXT[] NOT NULL DEFAULT '{}',"
	    "curated_rank INTEGER NOT NULL DEFAULT 0,"
	    "popularity_score BIGINT NOT NULL DEFAULT 0,"
	    "updated_at TIMESTAMPTZ NOT NULL,"
	    "is_published BOOLEAN NOT NULL DEFAULT TRUE"
	    ");",

	    "CREATE OR REPLACE FUNCTION roblox_catalog_sync_search() RETURNS TRIGGER AS $$ "
	    "BEGIN "
	    "INSERT INTO roblox_catalog_search "
	    "(place_id, search_vec, title_lower, tags, curated_rank, popularity_score, updated_at, is_published) "
	    "VALUES ("
	    "NEW.place_id, "
	    "setweight(to_tsvector('simple', COALESCE(NEW.title, '')), 'A') || "
	    "setweight(to_tsvector('simple', COALESCE(array_to_string(NEW.tags, ' '), '')), 'B') || "
	    "setweight(to_tsvector('simple', COALESCE(NEW.description, '')), 'C'), "
	    "lower(NEW.title), NEW.tags, NEW.curated_rank, NEW.popularity_score, NEW.updated_at, NEW.is_published"
	    ") "
	    "ON CONFLICT (place_id) DO UPDATE SET "
	    "search_vec = EXCLUDED.search_vec, "
	    "title_lower = EXCLUDED.title_lower, "
	    "tags = EXCLUDED.tags, "
	    "curated_rank = EXCLUDED.curated_rank, "
	    "popularity_score = EXCLUDED.popularity_score, "
	    "updated_at = EXCLUDED.updated_at, "
	    "is_published = EXCLUDED.is_published; "
	    "RETURN NEW; "
	    "END; "
	    "$$ LANGUAGE plpgsql;",

	    "DROP TRIGGER IF EXISTS trg_roblox_catalog_sync_search ON roblox_catalog_entries;",

	    "CREATE TRIGGER trg_roblox_catalog_sync_search "
	    "AFTER INSERT OR UPDATE ON roblox_catalog_entries "
	    "FOR EACH ROW EXECUTE FUNCTION roblox_catalog_sync_search();",

	    // Partial B-tree indexes backing curated, popular, and updated keyset pagination.
	    "CREATE INDEX IF NOT EXISTS idx_roblox_catalog_curated "
	    "ON roblox_catalog_entries (curated_rank DESC, popularity_score DESC, place_id ASC) "
	    "WHERE is_published = TRUE;",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_catalog_popular "
	    "ON roblox_catalog_entries (popularity_score DESC, updated_at DESC, place_id ASC) "
	    "WHERE is_published = TRUE;",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_catalog_updated "
	    "ON roblox_catalog_entries (updated_at DESC, place_id ASC) "
	    "WHERE is_published = TRUE;",

	    // Search side table indexes: GIN full-text, GIN tag array, and B-tree title prefix.
	    "CREATE INDEX IF NOT EXISTS idx_roblox_catalog_search_fts "
	    "ON roblox_catalog_search USING GIN (search_vec) "
	    "WHERE is_published = TRUE;",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_catalog_search_tags "
	    "ON roblox_catalog_search USING GIN (tags) "
	    "WHERE is_published = TRUE;",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_catalog_search_title_prefix "
	    "ON roblox_catalog_search (title_lower text_pattern_ops, place_id ASC) "
	    "WHERE is_published = TRUE;",

	    ("INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_catalog', 1) "
	     "ON CONFLICT (module, version) DO NOTHING;"),

	    // Migration v2: genre, votes, favorites, visits, max_players, and top_rated index.
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS genre TEXT NOT NULL DEFAULT 'all';",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS upvotes BIGINT NOT NULL DEFAULT 0;",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS downvotes BIGINT NOT NULL DEFAULT 0;",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS favorites_count BIGINT NOT NULL DEFAULT 0;",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS visits BIGINT NOT NULL DEFAULT 0;",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS max_players INTEGER NOT NULL DEFAULT 12;",

	    ("CREATE TABLE IF NOT EXISTS roblox_catalog_votes ("
	     "place_id BIGINT NOT NULL REFERENCES roblox_catalog_entries(place_id) ON DELETE CASCADE,"
	     "account_id BIGINT NOT NULL CHECK (account_id > 0),"
	     "vote SMALLINT NOT NULL CHECK (vote IN (-1, 1)),"
	     "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	     "PRIMARY KEY (place_id, account_id)"
	     ");"),

	    ("CREATE TABLE IF NOT EXISTS roblox_catalog_favorites ("
	     "place_id BIGINT NOT NULL REFERENCES roblox_catalog_entries(place_id) ON DELETE CASCADE,"
	     "account_id BIGINT NOT NULL CHECK (account_id > 0),"
	     "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	     "PRIMARY KEY (place_id, account_id)"
	     ");"),

	    ("CREATE INDEX IF NOT EXISTS idx_roblox_catalog_favorites_account "
	     "ON roblox_catalog_favorites (account_id, created_at DESC, place_id ASC);"),

	    ("CREATE INDEX IF NOT EXISTS idx_roblox_catalog_top_rated "
	     "ON roblox_catalog_entries ((upvotes - downvotes) DESC, upvotes DESC, place_id ASC) "
	     "WHERE is_published = TRUE;"),

	    ("INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_catalog', 2) "
	     "ON CONFLICT (module, version) DO NOTHING;"),

	    // Migration v3: game passes, developer products, badges, badge awards.
	    ("CREATE TABLE IF NOT EXISTS roblox_catalog_passes ("
	     "pass_id BIGSERIAL PRIMARY KEY,"
	     "place_id BIGINT NOT NULL REFERENCES roblox_catalog_entries(place_id) ON DELETE CASCADE,"
	     "author_account_id BIGINT NOT NULL CHECK (author_account_id > 0),"
	     "name TEXT NOT NULL,"
	     "description TEXT NOT NULL DEFAULT '',"
	     "icon_url TEXT NOT NULL DEFAULT '',"
	     "price_units BIGINT NOT NULL CHECK (price_units >= 0),"
	     "is_for_sale BOOLEAN NOT NULL DEFAULT TRUE,"
	     "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	     "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()"
	     ");"),

	    ("CREATE INDEX IF NOT EXISTS idx_roblox_catalog_passes_place "
	     "ON roblox_catalog_passes (place_id, pass_id ASC);"),

	    ("CREATE TABLE IF NOT EXISTS roblox_catalog_dev_products ("
	     "product_id BIGSERIAL PRIMARY KEY,"
	     "place_id BIGINT NOT NULL REFERENCES roblox_catalog_entries(place_id) ON DELETE CASCADE,"
	     "author_account_id BIGINT NOT NULL CHECK (author_account_id > 0),"
	     "name TEXT NOT NULL,"
	     "description TEXT NOT NULL DEFAULT '',"
	     "icon_url TEXT NOT NULL DEFAULT '',"
	     "price_units BIGINT NOT NULL CHECK (price_units > 0),"
	     "is_for_sale BOOLEAN NOT NULL DEFAULT TRUE,"
	     "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	     "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()"
	     ");"),

	    ("CREATE INDEX IF NOT EXISTS idx_roblox_catalog_dev_products_place "
	     "ON roblox_catalog_dev_products (place_id, product_id ASC);"),

	    ("CREATE TABLE IF NOT EXISTS roblox_catalog_badges ("
	     "badge_id BIGSERIAL PRIMARY KEY,"
	     "place_id BIGINT NOT NULL REFERENCES roblox_catalog_entries(place_id) ON DELETE CASCADE,"
	     "author_account_id BIGINT NOT NULL CHECK (author_account_id > 0),"
	     "name TEXT NOT NULL,"
	     "description TEXT NOT NULL DEFAULT '',"
	     "icon_url TEXT NOT NULL DEFAULT '',"
	     "enabled BOOLEAN NOT NULL DEFAULT TRUE,"
	     "awarded_count BIGINT NOT NULL DEFAULT 0,"
	     "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	     "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()"
	     ");"),

	    ("CREATE INDEX IF NOT EXISTS idx_roblox_catalog_badges_place "
	     "ON roblox_catalog_badges (place_id, badge_id ASC);"),

	    ("CREATE TABLE IF NOT EXISTS roblox_catalog_badge_awards ("
	     "badge_id BIGINT NOT NULL REFERENCES roblox_catalog_badges(badge_id) ON DELETE CASCADE,"
	     "account_id BIGINT NOT NULL CHECK (account_id > 0),"
	     "awarded_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	     "PRIMARY KEY (badge_id, account_id)"
	     ");"),

	    ("CREATE INDEX IF NOT EXISTS idx_roblox_catalog_badge_awards_account "
	     "ON roblox_catalog_badge_awards (account_id, awarded_at DESC);"),

	    ("INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_catalog', 3) "
	     "ON CONFLICT (module, version) DO NOTHING;"),

	    // Migration v4: experience followers, virtual events, and group_id ownership.
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS followers_count BIGINT NOT NULL DEFAULT 0;",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS group_id BIGINT;",

	    ("CREATE INDEX IF NOT EXISTS idx_roblox_catalog_group "
	     "ON roblox_catalog_entries (group_id, curated_rank DESC, popularity_score DESC, place_id ASC) "
	     "WHERE is_published = TRUE AND group_id IS NOT NULL;"),

	    ("CREATE TABLE IF NOT EXISTS roblox_catalog_followers ("
	     "place_id BIGINT NOT NULL REFERENCES roblox_catalog_entries(place_id) ON DELETE CASCADE,"
	     "account_id BIGINT NOT NULL CHECK (account_id > 0),"
	     "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	     "PRIMARY KEY (place_id, account_id)"
	     ");"),

	    ("CREATE TABLE IF NOT EXISTS roblox_catalog_events ("
	     "event_id BIGSERIAL PRIMARY KEY,"
	     "place_id BIGINT NOT NULL REFERENCES roblox_catalog_entries(place_id) ON DELETE CASCADE,"
	     "author_account_id BIGINT NOT NULL CHECK (author_account_id > 0),"
	     "title TEXT NOT NULL,"
	     "subtitle TEXT NOT NULL DEFAULT '',"
	     "description TEXT NOT NULL DEFAULT '',"
	     "starts_at TIMESTAMPTZ NOT NULL,"
	     "ends_at TIMESTAMPTZ NOT NULL,"
	     "event_status TEXT NOT NULL DEFAULT 'active' CHECK (event_status IN ('active', 'cancelled', 'ended')),"
	     "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	     "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	     "CHECK (ends_at > starts_at)"
	     ");"),

	    ("CREATE INDEX IF NOT EXISTS idx_roblox_catalog_events_place "
	     "ON roblox_catalog_events (place_id, starts_at ASC, event_id ASC);"),

	    ("INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_catalog', 4) "
	     "ON CONFLICT (module, version) DO NOTHING;"),

	    // Migration v5: downloadable clothing and catalog assets.
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS asset_id BIGINT;",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS creator TEXT NOT NULL DEFAULT '';",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS asset_type TEXT NOT NULL DEFAULT 'place';",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS download_url TEXT NOT NULL DEFAULT '';",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS thumbnail_asset_url TEXT NOT NULL DEFAULT '';",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS archived_source TEXT NOT NULL DEFAULT '';",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS archived_path TEXT NOT NULL DEFAULT '';",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS sha1 TEXT NOT NULL DEFAULT '';",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS file_size BIGINT NOT NULL DEFAULT 0;",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS year TEXT NOT NULL DEFAULT '';",

	    ("CREATE INDEX IF NOT EXISTS idx_roblox_catalog_entries_asset_type "
	     "ON roblox_catalog_entries (asset_type, created_at DESC) "
	     "WHERE asset_type <> 'place';"),

	    ("CREATE UNIQUE INDEX IF NOT EXISTS idx_roblox_catalog_entries_asset_id "
	     "ON roblox_catalog_entries (asset_id) "
	     "WHERE asset_id IS NOT NULL;"),

	    ("INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_catalog', 5) "
	     "ON CONFLICT (module, version) DO NOTHING;"),

	    // Migration v6: real on-site interaction counters weighted above scraped baselines.
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS local_visits BIGINT NOT NULL DEFAULT 0;",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS local_upvotes BIGINT NOT NULL DEFAULT 0;",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS local_downvotes BIGINT NOT NULL DEFAULT 0;",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS local_favorites BIGINT NOT NULL DEFAULT 0;",
	    "ALTER TABLE roblox_catalog_entries ADD COLUMN IF NOT EXISTS local_followers BIGINT NOT NULL DEFAULT 0;",

	    ("INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_catalog', 6) "
	     "ON CONFLICT (module, version) DO NOTHING;"),

	    // Migration v7: idempotent boot seed for classic playable maps with verified thumbnails.
	    // One statement per row, ON CONFLICT DO NOTHING (place_id or slug), so a pre-existing row never aborts the
	    // batch.
	    ("INSERT INTO roblox_catalog_entries "
	     "(place_id, slug, place_file, title, description, thumbnail_url, tags, genre, "
	     " author_account_id, author_username, curated_rank, popularity_score, max_players, is_published) "
	     "VALUES (4723932, 'paintball-classic-4723932', 'Paintball_Classic.rbxl', 'Paintball Classic', "
	     "'Classic team paintball capture-the-flag battle.', '/thumbs/4723932-icon.png', "
	     "ARRAY['trending','2006-2010','fps'], 'fps', 1, 'Roblox', 895, 160000, 16, TRUE) "
	     "ON CONFLICT DO NOTHING;"),
	    ("INSERT INTO roblox_catalog_entries "
	     "(place_id, slug, place_file, title, description, thumbnail_url, tags, genre, "
	     " author_account_id, author_username, curated_rank, popularity_score, max_players, is_published) "
	     "VALUES (18164449, 'base-wars-18164449', 'Base_Wars.rbxl', 'Base Wars', "
	     "'Classic Red vs Blue team warfare with tanks, planes, and capture points.', '/thumbs/18164449-icon.png', "
	     "ARRAY['trending','2006-2010','fighting'], 'fighting', 1, 'Roblox', 890, 155000, 20, TRUE) "
	     "ON CONFLICT DO NOTHING;"),

	    // Existing rows for these maps already live under other place ids; give them real titles/thumbnails and rank.
	    ("UPDATE roblox_catalog_entries AS e SET title = v.title, thumbnail_url = v.thumb, "
	     "curated_rank = GREATEST(e.curated_rank, v.rank), "
	     "popularity_score = GREATEST(e.popularity_score, 250000 + v.rank::bigint * 1000), is_published = TRUE "
	     "FROM (VALUES "
	     "(47324::bigint, 'Sword Fights on the Heights IV', '/thumbs/47324-icon.png', 920), "
	     "(183364845, 'Speed Run 4', '/thumbs/183364845-icon.png', 905), "
	     "(32990482, 'Flood Escape', '/thumbs/32990482-icon.png', 900), "
	     "(26838733, 'Catalog Heaven', '/thumbs/26838733-icon.png', 885), "
	     "(5038415, 'Lumber Tycoon', '/thumbs/5038415-icon.png', 880), "
	     "(25158288, 'Rocket Arena', '/thumbs/25158288-icon.png', 910), "
	     "(11197322, 'Haunted Mansion', '/thumbs/11197322-icon.png', 875), "
	     "(1974897, 'Happy Home in Robloxia', '/thumbs/1974897-icon.png', 870)"
	     ") AS v(pid, title, thumb, rank) WHERE e.place_id = v.pid;"),

	    // Harvested classic places that already have real Roblox place ids in the catalog (previously baseplate rows).
	    ("UPDATE roblox_catalog_entries AS e SET place_file = v.pf, title = v.title, thumbnail_url = v.thumb, "
	     "curated_rank = GREATEST(e.curated_rank, v.rank), "
	     "popularity_score = GREATEST(e.popularity_score, 250000 + v.rank::bigint * 1000), is_published = TRUE "
	     "FROM (VALUES "
	     "(123232244::bigint, 'Pinball_Wizards.rbxl', 'Pinball Wizards', '/thumbs/123232244-icon.png', 860), "
	     "(16885, 'Pirate_Army_HQ.rbxl', 'Pirate Army HQ', '/thumbs/16885-icon.png', 855), "
	     "(11879389542, 'Roblox_City.rbxl', 'ROBLOX City', '/thumbs/11879389542-icon.png', 850), "
	     "(229730, 'Rocket_Fight_Advanced.rbxl', 'Rocket Fight Advanced', '/thumbs/229730-icon.png', 845), "
	     "(4214419, 'Building_with_Friends.rbxl', 'Building with Friends', '/thumbs/4214419-icon.png', 840), "
	     "(2541398, 'Destruction_Derby_Original_xml.rbxl', 'Destruction Derby', '/thumbs/2541398-icon.png', 835), "
	     "(19762318, 'Hide_and_seek_Lance7.rbxl', 'Hide and Seek', '/thumbs/19762318-icon.png', 830)"
	     ") AS v(pid, pf, title, thumb, rank) WHERE e.place_id = v.pid;"),
	    ("UPDATE roblox_catalog_entries AS e SET place_file = v.pf, title = v.title, is_published = TRUE "
	     "FROM (VALUES "
	     "(1911120826::bigint, 'Ninjas_vs_Samurai_Pagoda_Battle.rbxl', 'Ninjas vs Samurai Pagoda Battle'), "
	     "(203159941, 'Stairway_to_Heaven.rbxl', 'Stairway to Heaven'), "
	     "(67304835, 'Sword_Fight_in_the_Dark.rbxl', 'Sword Fight in the Dark')"
	     ") AS v(pid, pf, title) WHERE e.place_id = v.pid;"),

	    ("INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_catalog', 7) "
	     "ON CONFLICT (module, version) DO NOTHING;"),
	};

	// Migration v8: the staged classic places (harvested .rbxl/.rbxlx files on the edge
	// host) as catalog rows, so /home and the play flow can reach them. Idempotent:
	// every row is an upsert keyed by place_id.
	for (size_t i = 0; i < sizeof(STMTS) / sizeof(STMTS[0]); i++) {
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (pg_exec(st->pg, STMTS[i], 0, NULL, &res) != 0) {
			if (err && err_cap > 0) {
				snprintf(err, err_cap, "catalog migration %zu failed: %s", i, res.err[0] ? res.err : "pg error");
			}
			pg_result_free(&res);
			return -1;
		}
		pg_result_free(&res);
	}

	// The seed runs after the schema statements, so the table and its columns exist.
	if (catalog_seed_archive_places(st, err, err_cap) != 0) return -1;
	{
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		const char *mark = "INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_catalog', 8) "
		                   "ON CONFLICT (module, version) DO NOTHING;";
		if (pg_exec(st->pg, mark, 0, NULL, &res) != 0) {
			if (err && err_cap > 0) {
				snprintf(err, err_cap, "catalog migration 8 failed: %s", res.err[0] ? res.err : "pg error");
			}
			pg_result_free(&res);
			return -1;
		}
		pg_result_free(&res);
	}
	// Migration v9: switch Natural Disaster Survival (189707) from corrupted Orb V10 .rbxlx dump
	// to clean binary Natural_Disaster_Survival.rbxl, and reconcile 19 real-id baseplate rows to
	// their matching staged files on edge:/var/www/roblox/places/.
	{
		static const char *const V9_STMTS[] = {
		    ("UPDATE roblox_catalog_entries SET place_file = 'Natural_Disaster_Survival.rbxl', updated_at = NOW() "
		     "WHERE place_id = 189707 AND place_file <> 'Natural_Disaster_Survival.rbxl';"),
		    ("UPDATE roblox_catalog_entries AS e SET place_file = v.pf, updated_at = NOW() "
		     "FROM (VALUES "
		     "(83494::bigint, 'Memories.rbxl'), "
		     "(113678, 'Parkour.rbxl'), "
		     "(342910, 'Welcome_to_the_Town_of_Robloxia.rbxl'), "
		     "(495811, 'idk.rbxl'), "
		     "(548969, 'Zombie_city.rbxl'), "
		     "(2248174, 'Welcome_to_the_Town_of_Robloxia.rbxl'), "
		     "(2904861, 'baseplate.rbxl'), "
		     "(10851597, 'Hole_in_the_Wall.rbxl'), "
		     "(14375697, 'Sword_Fighting_Tournament.rbxl'), "
		     "(15820662, 'The_walking_dead.rbxl'), "
		     "(27013594, 'The_Infection.rbxl'), "
		     "(30624688, 'R_U_N.rbxl'), "
		     "(33683478, 'Bloxtable_fm.rbxl'), "
		     "(34119507, 'Game.rbxl'), "
		     "(38080329, 'Temple_run.rbxl'), "
		     "(82360878, 'Build_and_Race.rbxl'), "
		     "(117461132, 'DeadZone.rbxl'), "
		     "(160198211, 'Bird_Simulator.rbxl'), "
		     "(163697604, 'Battlefield.rbxl')"
		     ") AS v(pid, pf) WHERE e.place_id = v.pid AND e.place_file = 'baseplate';"),
		    ("INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_catalog', 9) "
		     "ON CONFLICT (module, version) DO NOTHING;"),
		};
		for (size_t i = 0; i < sizeof(V9_STMTS) / sizeof(V9_STMTS[0]); i++) {
			hw_app_pg_result res;
			memset(&res, 0, sizeof(res));
			if (pg_exec(st->pg, V9_STMTS[i], 0, NULL, &res) != 0) {
				if (err && err_cap > 0) {
					snprintf(err, err_cap, "catalog migration 9.%zu failed: %s", i, res.err[0] ? res.err : "pg error");
				}
				pg_result_free(&res);
				return -1;
			}
			pg_result_free(&res);
		}
	}
	st->schema_ready = 1;
	return 0;
}

// ---- Entry JSON serialization -----------------------------------------------------------------

// Real on-site interactions heavily outweigh scraped baseline counts.
#define LOCAL_WEIGHT_EXPR                                                                                      \
	"(e.local_visits * 1000 + e.local_upvotes * 2500 - e.local_downvotes * 1000 + e.local_favorites * 2000 + " \
	"e.local_followers * 1500 + FLOOR(LN(GREATEST(e.visits, 1)) * 10)::bigint)"

// Column order for SELECT_ENTRY_COLS:
// 0:place_id 1:slug 2:place_file 3:title 4:description 5:thumbnail_url 6:tags_json
// 7:author_account_id 8:author_username 9:curated_rank 10:popularity_score
// 11:active_players 12:active_rooms 13:updated_at_iso 14:created_at_iso 15:updated_at_cursor
// 16:genre 17:upvotes 18:downvotes 19:favorites_count 20:visits 21:max_players 22:is_published
// 23:followers_count 24:group_id
// 25:local_visits 26:local_upvotes 27:local_downvotes 28:local_favorites 29:local_followers
// 30:local_weight
#define SELECT_ENTRY_COLS                                                                                      \
	"e.place_id::text, e.slug, e.place_file, e.title, e.description, e.thumbnail_url, "                        \
	"COALESCE(array_to_json(e.tags)::text, '[]'), e.author_account_id::text, e.author_username, "              \
	"e.curated_rank::text, e.popularity_score::text, e.active_players::text, e.active_rooms::text, "           \
	"to_char(e.updated_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "                             \
	"to_char(e.created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "                             \
	"to_char(e.updated_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.US\"Z\"'), "                          \
	"e.genre, e.upvotes::text, e.downvotes::text, e.favorites_count::text, e.visits::text, "                   \
	"e.max_players::text, e.is_published::text, e.followers_count::text, COALESCE(e.group_id::text, 'null'), " \
	"e.local_visits::text, e.local_upvotes::text, e.local_downvotes::text, e.local_favorites::text, "          \
	"e.local_followers::text, " LOCAL_WEIGHT_EXPR "::text"

static int append_entry_json(hw_buf *b, const catalog_state *st, const hw_app_pg_row *row) {
	if (!row || row->col_count < 30) return -1;
	const char *place_id = row->cols[0] ? row->cols[0] : "0";
	const char *slug = row->cols[1] ? row->cols[1] : "";
	const char *place_file = row->cols[2] ? row->cols[2] : "";
	const char *title = row->cols[3] ? row->cols[3] : "";
	const char *desc = row->cols[4] ? row->cols[4] : "";
	const char *thumb = row->cols[5] ? row->cols[5] : "";
	const char *tags_json = row->cols[6] ? row->cols[6] : "[]";
	const char *author_id = row->cols[7] ? row->cols[7] : "0";
	const char *author_name = row->cols[8] ? row->cols[8] : "";
	const char *curated = row->cols[9] ? row->cols[9] : "0";
	const char *pop = row->cols[10] ? row->cols[10] : "0";
	const char *players = row->cols[11] ? row->cols[11] : "0";
	const char *rooms = row->cols[12] ? row->cols[12] : "0";
	const char *updated_at = row->cols[13] ? row->cols[13] : "";
	const char *created_at = row->cols[14] ? row->cols[14] : "";
	const char *genre = row->cols[16] ? row->cols[16] : "all";
	const char *upvotes = row->cols[17] ? row->cols[17] : "0";
	const char *downvotes = row->cols[18] ? row->cols[18] : "0";
	const char *favs = row->cols[19] ? row->cols[19] : "0";
	const char *visits = row->cols[20] ? row->cols[20] : "0";
	const char *max_players = row->cols[21] ? row->cols[21] : "12";
	int is_pub = (row->cols[22] && (row->cols[22][0] == 't' || row->cols[22][0] == '1'));
	const char *followers = row->cols[23] ? row->cols[23] : "0";
	const char *group_id = row->cols[24] ? row->cols[24] : "null";
	const char *local_visits = row->cols[25] ? row->cols[25] : "0";
	const char *local_upvotes = row->cols[26] ? row->cols[26] : "0";
	const char *local_downvotes = row->cols[27] ? row->cols[27] : "0";
	const char *local_favorites = row->cols[28] ? row->cols[28] : "0";
	const char *local_followers = row->cols[29] ? row->cols[29] : "0";

	if (buf_puts(b, "{\"placeId\":") != 0 || buf_puts(b, place_id) != 0 || buf_puts(b, ",\"slug\":") != 0 ||
	    buf_json_str(b, slug) != 0 || buf_puts(b, ",\"placeFile\":") != 0 || buf_json_str(b, place_file) != 0 ||
	    buf_puts(b, ",\"title\":") != 0 || buf_json_str(b, title) != 0 || buf_puts(b, ",\"description\":") != 0 ||
	    buf_json_str(b, desc) != 0 || buf_puts(b, ",\"thumbnail\":") != 0 || buf_json_str(b, thumb) != 0 ||
	    buf_puts(b, ",\"genre\":") != 0 || buf_json_str(b, genre) != 0 || buf_puts(b, ",\"tags\":") != 0 ||
	    buf_puts(b, tags_json) != 0 || buf_puts(b, ",\"author\":{\"accountId\":") != 0 || buf_puts(b, author_id) != 0 ||
	    buf_puts(b, ",\"username\":") != 0 || buf_json_str(b, author_name) != 0 || buf_puts(b, "},\"groupId\":") != 0 ||
	    buf_puts(b, group_id) != 0 || buf_puts(b, ",\"curatedRank\":") != 0 || buf_puts(b, curated) != 0 ||
	    buf_puts(b, ",\"popularityScore\":") != 0 || buf_puts(b, pop) != 0 || buf_puts(b, ",\"upvotes\":") != 0 ||
	    buf_puts(b, upvotes) != 0 || buf_puts(b, ",\"downvotes\":") != 0 || buf_puts(b, downvotes) != 0 ||
	    buf_puts(b, ",\"favoritesCount\":") != 0 || buf_puts(b, favs) != 0 ||
	    buf_puts(b, ",\"followersCount\":") != 0 || buf_puts(b, followers) != 0 || buf_puts(b, ",\"visits\":") != 0 ||
	    buf_puts(b, visits) != 0 || buf_puts(b, ",\"localVisits\":") != 0 || buf_puts(b, local_visits) != 0 ||
	    buf_puts(b, ",\"localUpvotes\":") != 0 || buf_puts(b, local_upvotes) != 0 ||
	    buf_puts(b, ",\"localDownvotes\":") != 0 || buf_puts(b, local_downvotes) != 0 ||
	    buf_puts(b, ",\"localFavorites\":") != 0 || buf_puts(b, local_favorites) != 0 ||
	    buf_puts(b, ",\"localFollowers\":") != 0 || buf_puts(b, local_followers) != 0 ||
	    buf_puts(b, ",\"maxPlayers\":") != 0 || buf_puts(b, max_players) != 0 ||
	    buf_puts(b, ",\"isPublished\":") != 0 || buf_puts(b, is_pub ? "true" : "false") != 0 ||
	    buf_puts(b, ",\"activePlayers\":") != 0 || buf_puts(b, players) != 0 || buf_puts(b, ",\"activeRooms\":") != 0 ||
	    buf_puts(b, rooms) != 0 || buf_puts(b, ",\"roomJoinPath\":") != 0 || buf_json_str(b, st->rcc_rooms_base) != 0 ||
	    buf_puts(b, ",\"updatedAt\":") != 0 || buf_json_str(b, updated_at) != 0 ||
	    buf_puts(b, ",\"createdAt\":") != 0 || buf_json_str(b, created_at) != 0 || buf_putc(b, '}') != 0) {
		return -1;
	}
	return 0;
}

// Column order for SELECT_ASSET_COLS:
// 0:asset_id 1:name 2:creator 3:asset_type 4:download_url 5:thumbnail_url
// 6:archived_source 7:file_size 8:year 9:item_key 10:created_at_cursor 11:place_id
#define SELECT_ASSET_COLS                                                                         \
	"COALESCE(e.asset_id, e.place_id)::text, e.title, "                                           \
	"CASE WHEN e.creator <> '' THEN e.creator ELSE e.author_username END, "                       \
	"e.asset_type, e.download_url, "                                                              \
	"CASE WHEN e.thumbnail_asset_url <> '' THEN e.thumbnail_asset_url ELSE e.thumbnail_url END, " \
	"e.archived_source, e.file_size::text, e.year, e.slug, "                                      \
	"to_char(e.created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.US\"Z\"'), e.place_id::text"

static int append_asset_json(hw_buf *b, const hw_app_pg_row *row) {
	if (!row || row->col_count < 12) return -1;
	const char *asset_id = row->cols[0] ? row->cols[0] : "0";
	const char *name = row->cols[1] ? row->cols[1] : "";
	const char *creator = row->cols[2] ? row->cols[2] : "";
	const char *asset_type = row->cols[3] ? row->cols[3] : "other";
	const char *download_url = row->cols[4] ? row->cols[4] : "";
	const char *thumb_url = row->cols[5] ? row->cols[5] : "";
	const char *archived_source = row->cols[6] ? row->cols[6] : "";
	const char *file_size = row->cols[7] ? row->cols[7] : "0";
	const char *year = row->cols[8] ? row->cols[8] : "";
	const char *item_key = row->cols[9] ? row->cols[9] : "";

	if (buf_puts(b, "{\"assetId\":") != 0 || buf_puts(b, asset_id) != 0 || buf_puts(b, ",\"name\":") != 0 ||
	    buf_json_str(b, name) != 0 || buf_puts(b, ",\"creator\":") != 0 || buf_json_str(b, creator) != 0 ||
	    buf_puts(b, ",\"assetType\":") != 0 || buf_json_str(b, asset_type) != 0 || buf_puts(b, ",\"category\":") != 0 ||
	    buf_json_str(b, asset_type) != 0 || buf_puts(b, ",\"priceUnits\":0,\"downloadUrl\":") != 0 ||
	    buf_json_str(b, download_url) != 0 || buf_puts(b, ",\"thumbnailUrl\":") != 0 ||
	    buf_json_str(b, thumb_url) != 0 || buf_puts(b, ",\"archivedSource\":") != 0 ||
	    buf_json_str(b, archived_source) != 0 || buf_puts(b, ",\"fileSize\":") != 0 || buf_puts(b, file_size) != 0 ||
	    buf_puts(b, ",\"year\":") != 0 || buf_json_str(b, year) != 0 || buf_puts(b, ",\"itemKey\":") != 0 ||
	    buf_json_str(b, item_key) != 0 || buf_putc(b, '}') != 0) {
		return -1;
	}
	return 0;
}

static int append_asset_type_clause(hw_buf *sql_buf, const char *asset_type, const char **params, int *nparams) {
	if (!asset_type || !*asset_type || strcmp(asset_type, "place") == 0) {
		return buf_puts(sql_buf, " AND e.asset_type = 'place'");
	}
	if (strcmp(asset_type, "all") == 0) {
		return 0;
	}
	if (strcmp(asset_type, "assets") == 0) {
		return buf_puts(sql_buf, " AND e.asset_type <> 'place'");
	}
	if (strcmp(asset_type, "clothing") == 0) {
		return buf_puts(sql_buf, " AND e.asset_type IN ('shirt', 'pants', 'hat', 'accessory', 'face', 'clothing')");
	}
	char ph[48];
	params[*nparams] = asset_type;
	(*nparams)++;
	snprintf(ph, sizeof(ph), " AND e.asset_type = $%d", *nparams);
	return buf_puts(sql_buf, ph);
}

// ---- HTTP Handlers ----------------------------------------------------------------------------

static int handle_health(const catalog_state *st, hw_app_http_resp *resp) {
	char body[160];
	snprintf(body, sizeof(body), "{\"ok\":true,\"module\":\"roblox_catalog\",\"pg\":%s,\"schemaReady\":%s}",
	         st->pg ? "true" : "false", st->schema_ready ? "true" : "false");
	hw_app_http_resp_set_json(resp, 200, body);
	return 1;
}

// Parse limit query parameter within [1, HW_ROBLOX_CATALOG_MAX_LIMIT].
static int parse_limit(const char *query, int *limit_out) {
	*limit_out = HW_ROBLOX_CATALOG_DEFAULT_LIMIT;
	char buf[32];
	int f = query_param(query, "limit", buf, sizeof(buf));
	if (f < 0) return -1;
	if (f == 0 || !buf[0]) return 0;
	int64_t v = 0;
	if (parse_i64(buf, &v) != 0 || v < 1) return -1;
	if (v > HW_ROBLOX_CATALOG_MAX_LIMIT) v = HW_ROBLOX_CATALOG_MAX_LIMIT;
	*limit_out = (int)v;
	return 0;
}

// GET /roblox/catalog/entries?sort=curated|popular|updated&limit=20&cursor=...&tag=...
static int handle_list(const catalog_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int limit = HW_ROBLOX_CATALOG_DEFAULT_LIMIT;
	if (parse_limit(req->query, &limit) != 0) {
		return resp_err(resp, 400, "invalid limit parameter");
	}

	char sort_buf[32] = "curated";
	int sf = query_param(req->query, "sort", sort_buf, sizeof(sort_buf));
	if (sf < 0) return resp_err(resp, 400, "invalid sort parameter");
	if (sf == 0 || !sort_buf[0]) snprintf(sort_buf, sizeof(sort_buf), "curated");

	enum {
		SORT_CURATED = 0,
		SORT_POPULAR = 1,
		SORT_UPDATED = 2,
		SORT_TOP_RATED = 3
	} sort_mode = SORT_CURATED;
	if (strcmp(sort_buf, "curated") == 0) {
		sort_mode = SORT_CURATED;
	} else if (strcmp(sort_buf, "popular") == 0) {
		sort_mode = SORT_POPULAR;
	} else if (strcmp(sort_buf, "updated") == 0) {
		sort_mode = SORT_UPDATED;
	} else if (strcmp(sort_buf, "top_rated") == 0 || strcmp(sort_buf, "top-rated") == 0) {
		sort_mode = SORT_TOP_RATED;
		snprintf(sort_buf, sizeof(sort_buf), "top_rated");
	} else {
		return resp_err(resp, 400, "sort must be curated, popular, top_rated, or updated");
	}

	char tag_buf[HW_ROBLOX_CATALOG_MAX_TAG_LEN + 2] = "";
	int tf = query_param(req->query, "tag", tag_buf, sizeof(tag_buf));
	if (tf < 0) return resp_err(resp, 400, "invalid tag parameter");
	int has_tag = (tf == 1 && tag_buf[0] != '\0');
	if (has_tag) {
		for (char *c = tag_buf; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!valid_tag(tag_buf)) return resp_err(resp, 400, "invalid tag format");
	}

	char gid_buf[32] = "";
	int gf = query_param(req->query, "group_id", gid_buf, sizeof(gid_buf));
	if (gf < 0) return resp_err(resp, 400, "invalid group_id parameter");
	if (gf == 0 || !gid_buf[0]) {
		gf = query_param(req->query, "groupId", gid_buf, sizeof(gid_buf));
		if (gf < 0) return resp_err(resp, 400, "invalid groupId parameter");
	}
	int has_group = (gf == 1 && gid_buf[0] != '\0');
	int64_t gid_val = 0;
	if (has_group && (parse_i64(gid_buf, &gid_val) != 0 || gid_val <= 0)) {
		return resp_err(resp, 400, "group_id must be a positive integer");
	}

	char asset_type_buf[36] = "";
	int atf = query_param(req->query, "asset_type", asset_type_buf, sizeof(asset_type_buf));
	if (atf < 0) return resp_err(resp, 400, "invalid asset_type parameter");
	if (atf == 1 && asset_type_buf[0] != '\0') {
		for (char *c = asset_type_buf; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!valid_tag(asset_type_buf)) return resp_err(resp, 400, "invalid asset_type format");
	}

	char cursor_buf[128] = "";
	int cf = query_param(req->query, "cursor", cursor_buf, sizeof(cursor_buf));
	if (cf < 0) return resp_err(resp, 400, "invalid cursor parameter");
	int has_cursor = (cf == 1 && cursor_buf[0] != '\0');

	char limit_str[16];
	snprintf(limit_str, sizeof(limit_str), "%d", limit + 1);

	char c0[64] = "";
	char c1[64] = "";
	char c2[64] = "";
	char c3[64] = "";
	int cursor_has_lw = 0;
	if (has_cursor) {
		if (sort_mode == SORT_CURATED) {
			// lw|curated_rank|popularity_score|place_id (also accept legacy 3-part
			// curated_rank|popularity_score|place_id)
			char *s1 = strchr(cursor_buf, '|');
			char *s2 = s1 ? strchr(s1 + 1, '|') : NULL;
			char *s3 = s2 ? strchr(s2 + 1, '|') : NULL;
			int64_t lw = 0, r = 0, pop = 0, pid = 0;
			if (!s1 || !s2) return resp_err(resp, 400, "malformed curated cursor");
			if (s3) {
				*s1 = '\0';
				*s2 = '\0';
				*s3 = '\0';
				if (parse_i64(cursor_buf, &lw) != 0 || parse_i64(s1 + 1, &r) != 0 || parse_i64(s2 + 1, &pop) != 0 ||
				    parse_i64(s3 + 1, &pid) != 0 || pid <= 0) {
					return resp_err(resp, 400, "malformed curated cursor");
				}
				cursor_has_lw = 1;
				snprintf(c0, sizeof(c0), "%" PRId64, lw);
			} else {
				*s1 = '\0';
				*s2 = '\0';
				if (parse_i64(cursor_buf, &r) != 0 || parse_i64(s1 + 1, &pop) != 0 || parse_i64(s2 + 1, &pid) != 0 ||
				    pid <= 0) {
					return resp_err(resp, 400, "malformed curated cursor");
				}
			}
			snprintf(c1, sizeof(c1), "%" PRId64, r);
			snprintf(c2, sizeof(c2), "%" PRId64, pop);
			snprintf(c3, sizeof(c3), "%" PRId64, pid);
		} else if (sort_mode == SORT_POPULAR) {
			// lw|popularity_score|updated_at_iso|place_id (also accept legacy 3-part
			// popularity_score|updated_at_iso|place_id)
			char *s1 = strchr(cursor_buf, '|');
			char *s2 = s1 ? strchr(s1 + 1, '|') : NULL;
			char *s3 = s2 ? strchr(s2 + 1, '|') : NULL;
			int64_t lw = 0, pop = 0, pid = 0;
			if (!s1 || !s2) return resp_err(resp, 400, "malformed popular cursor");
			if (s3) {
				*s1 = '\0';
				*s2 = '\0';
				*s3 = '\0';
				if (parse_i64(cursor_buf, &lw) != 0 || parse_i64(s1 + 1, &pop) != 0 || parse_i64(s3 + 1, &pid) != 0 ||
				    pid <= 0 || strlen(s2 + 1) < 19 || strlen(s2 + 1) > 40) {
					return resp_err(resp, 400, "malformed popular cursor");
				}
				cursor_has_lw = 1;
				snprintf(c0, sizeof(c0), "%" PRId64, lw);
				snprintf(c1, sizeof(c1), "%" PRId64, pop);
				snprintf(c2, sizeof(c2), "%s", s2 + 1);
				snprintf(c3, sizeof(c3), "%" PRId64, pid);
			} else {
				*s1 = '\0';
				*s2 = '\0';
				if (parse_i64(cursor_buf, &pop) != 0 || parse_i64(s2 + 1, &pid) != 0 || pid <= 0 ||
				    strlen(s1 + 1) < 19 || strlen(s1 + 1) > 40) {
					return resp_err(resp, 400, "malformed popular cursor");
				}
				snprintf(c1, sizeof(c1), "%" PRId64, pop);
				snprintf(c2, sizeof(c2), "%s", s1 + 1);
				snprintf(c3, sizeof(c3), "%" PRId64, pid);
			}
		} else if (sort_mode == SORT_TOP_RATED) {
			// net_votes|upvotes|place_id
			char *s1 = strchr(cursor_buf, '|');
			char *s2 = s1 ? strchr(s1 + 1, '|') : NULL;
			int64_t net = 0, up = 0, pid = 0;
			if (!s1 || !s2) return resp_err(resp, 400, "malformed top_rated cursor");
			*s1 = '\0';
			*s2 = '\0';
			if (parse_i64(cursor_buf, &net) != 0 || parse_i64(s1 + 1, &up) != 0 || parse_i64(s2 + 1, &pid) != 0 ||
			    pid <= 0) {
				return resp_err(resp, 400, "malformed top_rated cursor");
			}
			snprintf(c1, sizeof(c1), "%" PRId64, net);
			snprintf(c2, sizeof(c2), "%" PRId64, up);
			snprintf(c3, sizeof(c3), "%" PRId64, pid);
		} else {
			// updated_at_iso|place_id
			char *s1 = strchr(cursor_buf, '|');
			int64_t pid = 0;
			if (!s1) return resp_err(resp, 400, "malformed updated cursor");
			*s1 = '\0';
			size_t ts_len = strlen(cursor_buf);
			if (parse_i64(s1 + 1, &pid) != 0 || pid <= 0 || ts_len < 19 || ts_len > 40) {
				return resp_err(resp, 400, "malformed updated cursor");
			}
			memcpy(c1, cursor_buf, ts_len + 1u);
			snprintf(c2, sizeof(c2), "%" PRId64, pid);
		}
	}

	hw_buf sql_buf;
	hw_buf_init(&sql_buf);
	const char *params[8];
	int nparams = 0;
	char frag[768];

	if (has_group) {
		// Group-scoped listing backed by idx_roblox_catalog_group.
		params[nparams++] = gid_buf;
		if (buf_puts(&sql_buf,
		             "SELECT " SELECT_ENTRY_COLS
		             " FROM roblox_catalog_entries e WHERE e.is_published = TRUE AND e.group_id = $1::bigint") != 0 ||
		    append_asset_type_clause(&sql_buf, asset_type_buf, params, &nparams) != 0) {
			hw_buf_free(&sql_buf);
			return -1;
		}
		params[nparams++] = limit_str;
		snprintf(frag, sizeof(frag),
		         " ORDER BY " LOCAL_WEIGHT_EXPR
		         " DESC, e.curated_rank DESC, e.popularity_score DESC, e.place_id ASC LIMIT $%d::int",
		         nparams);
		if (buf_puts(&sql_buf, frag) != 0 || buf_putc(&sql_buf, '\0') != 0) {
			hw_buf_free(&sql_buf);
			return -1;
		}
	} else {
		const char *tbl_alias = has_tag ? "s" : "e";
		if (has_tag) {
			params[nparams++] = tag_buf;
			if (buf_puts(&sql_buf,
			             "SELECT " SELECT_ENTRY_COLS
			             " FROM roblox_catalog_search s JOIN roblox_catalog_entries e ON e.place_id = s.place_id "
			             "WHERE s.is_published = TRUE AND s.tags @> ARRAY[$1]::text[]") != 0) {
				hw_buf_free(&sql_buf);
				return -1;
			}
		} else {
			if (buf_puts(&sql_buf, "SELECT " SELECT_ENTRY_COLS
			                       " FROM roblox_catalog_entries e WHERE e.is_published = TRUE") != 0) {
				hw_buf_free(&sql_buf);
				return -1;
			}
		}
		if (append_asset_type_clause(&sql_buf, asset_type_buf, params, &nparams) != 0) {
			hw_buf_free(&sql_buf);
			return -1;
		}
		if (has_cursor) {
			if (sort_mode == SORT_CURATED) {
				if (cursor_has_lw) {
					int p0 = ++nparams;
					params[p0 - 1] = c0;
					int p1 = ++nparams;
					params[p1 - 1] = c1;
					int p2 = ++nparams;
					params[p2 - 1] = c2;
					int p3 = ++nparams;
					params[p3 - 1] = c3;
					snprintf(frag, sizeof(frag),
					         " AND (" LOCAL_WEIGHT_EXPR " < $%d::bigint OR (" LOCAL_WEIGHT_EXPR
					         " = $%d::bigint AND (%s.curated_rank < $%d::int OR (%s.curated_rank = $%d::int AND "
					         "%s.popularity_score < $%d::bigint) OR (%s.curated_rank = $%d::int AND "
					         "%s.popularity_score = $%d::bigint AND %s.place_id > $%d::bigint))))",
					         p0, p0, tbl_alias, p1, tbl_alias, p1, tbl_alias, p2, tbl_alias, p1, tbl_alias, p2,
					         tbl_alias, p3);
				} else {
					int p1 = ++nparams;
					params[p1 - 1] = c1;
					int p2 = ++nparams;
					params[p2 - 1] = c2;
					int p3 = ++nparams;
					params[p3 - 1] = c3;
					snprintf(
					    frag, sizeof(frag),
					    " AND (%s.curated_rank < $%d::int OR (%s.curated_rank = $%d::int AND %s.popularity_score < "
					    "$%d::bigint) OR (%s.curated_rank = $%d::int AND %s.popularity_score = $%d::bigint AND "
					    "%s.place_id > $%d::bigint))",
					    tbl_alias, p1, tbl_alias, p1, tbl_alias, p2, tbl_alias, p1, tbl_alias, p2, tbl_alias, p3);
				}
			} else if (sort_mode == SORT_POPULAR) {
				if (cursor_has_lw) {
					int p0 = ++nparams;
					params[p0 - 1] = c0;
					int p1 = ++nparams;
					params[p1 - 1] = c1;
					int p2 = ++nparams;
					params[p2 - 1] = c2;
					int p3 = ++nparams;
					params[p3 - 1] = c3;
					snprintf(frag, sizeof(frag),
					         " AND (" LOCAL_WEIGHT_EXPR " < $%d::bigint OR (" LOCAL_WEIGHT_EXPR
					         " = $%d::bigint AND (%s.popularity_score < $%d::bigint OR (%s.popularity_score = "
					         "$%d::bigint AND %s.updated_at < $%d::timestamptz) OR (%s.popularity_score = $%d::bigint "
					         "AND %s.updated_at = $%d::timestamptz AND %s.place_id > $%d::bigint))))",
					         p0, p0, tbl_alias, p1, tbl_alias, p1, tbl_alias, p2, tbl_alias, p1, tbl_alias, p2,
					         tbl_alias, p3);
				} else {
					int p1 = ++nparams;
					params[p1 - 1] = c1;
					int p2 = ++nparams;
					params[p2 - 1] = c2;
					int p3 = ++nparams;
					params[p3 - 1] = c3;
					snprintf(
					    frag, sizeof(frag),
					    " AND (%s.popularity_score < $%d::bigint OR (%s.popularity_score = $%d::bigint AND "
					    "%s.updated_at < $%d::timestamptz) OR (%s.popularity_score = $%d::bigint AND %s.updated_at = "
					    "$%d::timestamptz AND %s.place_id > $%d::bigint))",
					    tbl_alias, p1, tbl_alias, p1, tbl_alias, p2, tbl_alias, p1, tbl_alias, p2, tbl_alias, p3);
				}
			} else if (sort_mode == SORT_TOP_RATED) {
				int p1 = ++nparams;
				params[p1 - 1] = c1;
				int p2 = ++nparams;
				params[p2 - 1] = c2;
				int p3 = ++nparams;
				params[p3 - 1] = c3;
				snprintf(frag, sizeof(frag),
				         " AND ((e.upvotes - e.downvotes) < $%d::bigint OR ((e.upvotes - e.downvotes) = $%d::bigint "
				         "AND e.upvotes < $%d::bigint) OR ((e.upvotes - e.downvotes) = $%d::bigint AND e.upvotes = "
				         "$%d::bigint AND e.place_id > $%d::bigint))",
				         p1, p1, p2, p1, p2, p3);
			} else {
				int p1 = ++nparams;
				params[p1 - 1] = c1;
				int p2 = ++nparams;
				params[p2 - 1] = c2;
				snprintf(
				    frag, sizeof(frag),
				    " AND (%s.updated_at < $%d::timestamptz OR (%s.updated_at = $%d::timestamptz AND %s.place_id > "
				    "$%d::bigint))",
				    tbl_alias, p1, tbl_alias, p1, tbl_alias, p2);
			}
			if (buf_puts(&sql_buf, frag) != 0) {
				hw_buf_free(&sql_buf);
				return -1;
			}
		}
		int plim = ++nparams;
		params[plim - 1] = limit_str;
		if (sort_mode == SORT_CURATED) {
			snprintf(frag, sizeof(frag),
			         " ORDER BY " LOCAL_WEIGHT_EXPR
			         " DESC, %s.curated_rank DESC, %s.popularity_score DESC, %s.place_id ASC LIMIT $%d::int",
			         tbl_alias, tbl_alias, tbl_alias, plim);
		} else if (sort_mode == SORT_POPULAR) {
			snprintf(frag, sizeof(frag),
			         " ORDER BY " LOCAL_WEIGHT_EXPR
			         " DESC, %s.popularity_score DESC, %s.updated_at DESC, %s.place_id ASC LIMIT $%d::int",
			         tbl_alias, tbl_alias, tbl_alias, plim);
		} else if (sort_mode == SORT_TOP_RATED) {
			snprintf(frag, sizeof(frag),
			         " ORDER BY (e.local_upvotes - e.local_downvotes) DESC, e.local_upvotes DESC, " LOCAL_WEIGHT_EXPR
			         " DESC, (e.upvotes - e.downvotes) DESC, e.place_id ASC LIMIT $%d::int",
			         plim);
		} else {
			snprintf(frag, sizeof(frag), " ORDER BY %s.updated_at DESC, %s.place_id ASC LIMIT $%d::int", tbl_alias,
			         tbl_alias, plim);
		}
		if (buf_puts(&sql_buf, frag) != 0 || buf_putc(&sql_buf, '\0') != 0) {
			hw_buf_free(&sql_buf);
			return -1;
		}
	}

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, (const char *)hw_buf_head(&sql_buf), nparams, params, &res) != 0) {
		HW_WARN("roblox_catalog", "list query failed: %s", res.err);
		hw_buf_free(&sql_buf);
		pg_result_free(&res);
		return resp_err(resp, 500, "catalog query failed");
	}
	hw_buf_free(&sql_buf);

	int has_more = (res.row_count > (size_t)limit);
	size_t emit = has_more ? (size_t)limit : res.row_count;

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"sort\":") != 0 || buf_json_str(&b, sort_buf) != 0 || buf_puts(&b, ",\"limit\":") != 0) {
		goto fail;
	}
	char lnum[16];
	snprintf(lnum, sizeof(lnum), "%d", limit);
	if (buf_puts(&b, lnum) != 0 || buf_puts(&b, ",\"entries\":[") != 0) goto fail;

	for (size_t i = 0; i < emit; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (append_entry_json(&b, st, &res.rows[i]) != 0) goto fail;
	}

	if (buf_puts(&b, "],\"hasMore\":") != 0 || buf_puts(&b, has_more ? "true" : "false") != 0 ||
	    buf_puts(&b, ",\"nextCursor\":") != 0) {
		goto fail;
	}
	if (has_more && emit > 0) {
		const hw_app_pg_row *last = &res.rows[emit - 1];
		char next_cur[160];
		if (sort_mode == SORT_CURATED) {
			snprintf(next_cur, sizeof(next_cur), "%s|%s|%s|%s",
			         (last->col_count > 30 && last->cols[30]) ? last->cols[30] : "0",
			         last->cols[9] ? last->cols[9] : "0", last->cols[10] ? last->cols[10] : "0",
			         last->cols[0] ? last->cols[0] : "0");
		} else if (sort_mode == SORT_POPULAR) {
			snprintf(next_cur, sizeof(next_cur), "%s|%s|%s|%s",
			         (last->col_count > 30 && last->cols[30]) ? last->cols[30] : "0",
			         last->cols[10] ? last->cols[10] : "0", last->cols[15] ? last->cols[15] : "",
			         last->cols[0] ? last->cols[0] : "0");
		} else if (sort_mode == SORT_TOP_RATED) {
			int64_t up = 0, dn = 0;
			if (last->cols[17]) (void)parse_i64(last->cols[17], &up);
			if (last->cols[18]) (void)parse_i64(last->cols[18], &dn);
			snprintf(next_cur, sizeof(next_cur), "%" PRId64 "|%" PRId64 "|%s", up - dn, up,
			         last->cols[0] ? last->cols[0] : "0");
		} else {
			snprintf(next_cur, sizeof(next_cur), "%s|%s", last->cols[15] ? last->cols[15] : "",
			         last->cols[0] ? last->cols[0] : "0");
		}
		if (buf_json_str(&b, next_cur) != 0) goto fail;
	} else {
		if (buf_puts(&b, "null") != 0) goto fail;
	}
	if (buf_putc(&b, '}') != 0) goto fail;

	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;

fail:
	pg_result_free(&res);
	hw_buf_free(&b);
	return -1;
}

// GET /roblox/catalog/search?q=<text>&tag=<tag>&sort=relevance|curated|popular&limit=20&offset=0
static int handle_search(const catalog_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int limit = HW_ROBLOX_CATALOG_DEFAULT_LIMIT;
	if (parse_limit(req->query, &limit) != 0) {
		return resp_err(resp, 400, "invalid limit parameter");
	}

	int offset = 0;
	char off_buf[32] = "";
	int of = query_param(req->query, "offset", off_buf, sizeof(off_buf));
	if (of < 0) return resp_err(resp, 400, "invalid offset parameter");
	if (of == 1 && off_buf[0]) {
		int64_t ov = 0;
		if (parse_i64(off_buf, &ov) != 0 || ov < 0 || ov > HW_ROBLOX_CATALOG_MAX_SEARCH_OFF) {
			return resp_err(resp, 400, "offset must be between 0 and 1000");
		}
		offset = (int)ov;
	}

	char q_buf[HW_ROBLOX_CATALOG_MAX_QUERY_LEN + 2] = "";
	int qf = query_param(req->query, "q", q_buf, sizeof(q_buf));
	if (qf < 0) return resp_err(resp, 400, "invalid q parameter");
	int has_q = (qf == 1 && q_buf[0] != '\0');

	char tag_buf[HW_ROBLOX_CATALOG_MAX_TAG_LEN + 2] = "";
	int tf = query_param(req->query, "tag", tag_buf, sizeof(tag_buf));
	if (tf < 0) return resp_err(resp, 400, "invalid tag parameter");
	int has_tag = (tf == 1 && tag_buf[0] != '\0');
	if (has_tag) {
		for (char *c = tag_buf; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!valid_tag(tag_buf)) return resp_err(resp, 400, "invalid tag format");
	}

	char gid_buf[32] = "";
	int gf = query_param(req->query, "group_id", gid_buf, sizeof(gid_buf));
	if (gf < 0) return resp_err(resp, 400, "invalid group_id parameter");
	if (gf == 0 || !gid_buf[0]) {
		gf = query_param(req->query, "groupId", gid_buf, sizeof(gid_buf));
		if (gf < 0) return resp_err(resp, 400, "invalid groupId parameter");
	}
	int has_group = (gf == 1 && gid_buf[0] != '\0');
	int64_t gid_val = 0;
	if (has_group && (parse_i64(gid_buf, &gid_val) != 0 || gid_val <= 0)) {
		return resp_err(resp, 400, "group_id must be a positive integer");
	}
	if (!has_q && !has_tag) {
		return resp_err(resp, 400, "at least one of q or tag is required");
	}

	char sort_buf[32] = "relevance";
	int sf = query_param(req->query, "sort", sort_buf, sizeof(sort_buf));
	if (sf < 0) return resp_err(resp, 400, "invalid sort parameter");
	if (sf == 0 || !sort_buf[0]) snprintf(sort_buf, sizeof(sort_buf), has_q ? "relevance" : "curated");

	int sort_curated = (strcmp(sort_buf, "curated") == 0);
	int sort_popular = (strcmp(sort_buf, "popular") == 0);
	int sort_rel = (strcmp(sort_buf, "relevance") == 0);
	if (!sort_curated && !sort_popular && !sort_rel) {
		return resp_err(resp, 400, "sort must be relevance, curated, or popular");
	}

	// Escape LIKE wildcards in prefix parameter so `%` and `_` stay literal.
	char prefix_buf[HW_ROBLOX_CATALOG_MAX_QUERY_LEN * 2 + 4];
	size_t po = 0;
	for (const unsigned char *p = (const unsigned char *)q_buf; *p && po + 3 < sizeof(prefix_buf); p++) {
		char ch = (char)tolower(*p);
		if (ch == '%' || ch == '_' || ch == '\\') prefix_buf[po++] = '\\';
		prefix_buf[po++] = ch;
	}
	prefix_buf[po++] = '%';
	prefix_buf[po] = '\0';

	char limit_str[16];
	char off_str[16];
	snprintf(limit_str, sizeof(limit_str), "%d", limit + 1);
	snprintf(off_str, sizeof(off_str), "%d", offset);

	const char *sql = NULL;
	const char *params[5];
	int nparams = 0;

	if (has_q && has_tag) {
		if (sort_curated) {
			sql = "SELECT " SELECT_ENTRY_COLS
			      " FROM roblox_catalog_search s JOIN roblox_catalog_entries e ON e.place_id = s.place_id "
			      "WHERE s.is_published = TRUE AND s.tags @> ARRAY[$3]::text[] "
			      "AND (s.search_vec @@ websearch_to_tsquery('simple', $1) OR s.title_lower LIKE $2 ESCAPE '\\') "
			      "ORDER BY s.curated_rank DESC, s.popularity_score DESC, s.place_id ASC LIMIT $4::int OFFSET $5::int";
		} else if (sort_popular) {
			sql = "SELECT " SELECT_ENTRY_COLS
			      " FROM roblox_catalog_search s JOIN roblox_catalog_entries e ON e.place_id = s.place_id "
			      "WHERE s.is_published = TRUE AND s.tags @> ARRAY[$3]::text[] "
			      "AND (s.search_vec @@ websearch_to_tsquery('simple', $1) OR s.title_lower LIKE $2 ESCAPE '\\') "
			      "ORDER BY s.popularity_score DESC, s.updated_at DESC, s.place_id ASC LIMIT $4::int OFFSET $5::int";
		} else {
			sql = "SELECT " SELECT_ENTRY_COLS
			      " FROM roblox_catalog_search s JOIN roblox_catalog_entries e ON e.place_id = s.place_id "
			      "WHERE s.is_published = TRUE AND s.tags @> ARRAY[$3]::text[] "
			      "AND (s.search_vec @@ websearch_to_tsquery('simple', $1) OR s.title_lower LIKE $2 ESCAPE '\\') "
			      "ORDER BY ts_rank_cd(s.search_vec, websearch_to_tsquery('simple', $1)) DESC, "
			      "s.curated_rank DESC, s.popularity_score DESC, s.place_id ASC LIMIT $4::int OFFSET $5::int";
		}
		params[nparams++] = q_buf;
		params[nparams++] = prefix_buf;
		params[nparams++] = tag_buf;
		params[nparams++] = limit_str;
		params[nparams++] = off_str;
	} else if (has_q) {
		if (sort_curated) {
			sql = "SELECT " SELECT_ENTRY_COLS
			      " FROM roblox_catalog_search s JOIN roblox_catalog_entries e ON e.place_id = s.place_id "
			      "WHERE s.is_published = TRUE "
			      "AND (s.search_vec @@ websearch_to_tsquery('simple', $1) OR s.title_lower LIKE $2 ESCAPE '\\') "
			      "ORDER BY s.curated_rank DESC, s.popularity_score DESC, s.place_id ASC LIMIT $3::int OFFSET $4::int";
		} else if (sort_popular) {
			sql = "SELECT " SELECT_ENTRY_COLS
			      " FROM roblox_catalog_search s JOIN roblox_catalog_entries e ON e.place_id = s.place_id "
			      "WHERE s.is_published = TRUE "
			      "AND (s.search_vec @@ websearch_to_tsquery('simple', $1) OR s.title_lower LIKE $2 ESCAPE '\\') "
			      "ORDER BY s.popularity_score DESC, s.updated_at DESC, s.place_id ASC LIMIT $3::int OFFSET $4::int";
		} else {
			sql = "SELECT " SELECT_ENTRY_COLS
			      " FROM roblox_catalog_search s JOIN roblox_catalog_entries e ON e.place_id = s.place_id "
			      "WHERE s.is_published = TRUE "
			      "AND (s.search_vec @@ websearch_to_tsquery('simple', $1) OR s.title_lower LIKE $2 ESCAPE '\\') "
			      "ORDER BY ts_rank_cd(s.search_vec, websearch_to_tsquery('simple', $1)) DESC, "
			      "s.curated_rank DESC, s.popularity_score DESC, s.place_id ASC LIMIT $3::int OFFSET $4::int";
		}
		params[nparams++] = q_buf;
		params[nparams++] = prefix_buf;
		params[nparams++] = limit_str;
		params[nparams++] = off_str;
	} else {
		if (sort_popular) {
			sql = "SELECT " SELECT_ENTRY_COLS
			      " FROM roblox_catalog_search s JOIN roblox_catalog_entries e ON e.place_id = s.place_id "
			      "WHERE s.is_published = TRUE AND s.tags @> ARRAY[$1]::text[] "
			      "ORDER BY s.popularity_score DESC, s.updated_at DESC, s.place_id ASC LIMIT $2::int OFFSET $3::int";
		} else {
			sql = "SELECT " SELECT_ENTRY_COLS
			      " FROM roblox_catalog_search s JOIN roblox_catalog_entries e ON e.place_id = s.place_id "
			      "WHERE s.is_published = TRUE AND s.tags @> ARRAY[$1]::text[] "
			      "ORDER BY s.curated_rank DESC, s.popularity_score DESC, s.place_id ASC LIMIT $2::int OFFSET $3::int";
		}
		params[nparams++] = tag_buf;
		params[nparams++] = limit_str;
		params[nparams++] = off_str;
	}

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, sql, nparams, params, &res) != 0) {
		HW_WARN("roblox_catalog", "search query failed: %s", res.err);
		pg_result_free(&res);
		return resp_err(resp, 500, "catalog search failed");
	}

	int has_more = (res.row_count > (size_t)limit);
	size_t emit = has_more ? (size_t)limit : res.row_count;

	hw_buf b;
	hw_buf_init(&b);
	char hdr[128];
	snprintf(hdr, sizeof(hdr), "{\"limit\":%d,\"offset\":%d,\"entries\":[", limit, offset);
	if (buf_puts(&b, hdr) != 0) goto fail;

	for (size_t i = 0; i < emit; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (append_entry_json(&b, st, &res.rows[i]) != 0) goto fail;
	}

	if (buf_puts(&b, "],\"hasMore\":") != 0 || buf_puts(&b, has_more ? "true" : "false") != 0 ||
	    buf_putc(&b, '}') != 0) {
		goto fail;
	}

	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;

fail:
	pg_result_free(&res);
	hw_buf_free(&b);
	return -1;
}

// GET /roblox/catalog/entries/<place_id>
static int handle_get_entry(const catalog_state *st, const char *id_str, hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) {
		return resp_err(resp, 400, "invalid placeId");
	}
	char pid_param[32];
	snprintf(pid_param, sizeof(pid_param), "%" PRId64, place_id);
	const char *params[1] = {pid_param};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "SELECT " SELECT_ENTRY_COLS
	                  " FROM roblox_catalog_entries e WHERE e.place_id = $1::bigint AND e.is_published = TRUE";
	if (pg_exec(st->pg, sql, 1, params, &res) != 0) {
		HW_WARN("roblox_catalog", "get entry failed: %s", res.err);
		pg_result_free(&res);
		return resp_err(resp, 500, "catalog lookup failed");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "catalog entry not found");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (append_entry_json(&b, st, &res.rows[0]) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int resolve_session(const catalog_state *st, const hw_app_http_req *req, hw_roblox_account_session *out,
                           hw_app_http_resp *resp) {
	hw_roblox_session_lookup_fn fn = g_catalog_session_lookup ? g_catalog_session_lookup
	                                                          : hw_roblox_market_default_session_lookup;
	char err[256] = "";
	int rc = fn(req, st->pg, out, err, sizeof(err));
	if (rc < 0) {
		HW_WARN("roblox_catalog", "session lookup failed: %s", err);
		return resp_err(resp, 500, "session lookup failed");
	}
	if (rc == 0) {
		return resp_err(resp, 401, "not signed in");
	}
	return 0;
}

static int resolve_claimed_session(const catalog_state *st, const hw_app_http_req *req, hw_roblox_account_session *out,
                                   hw_app_http_resp *resp) {
	hw_roblox_session_lookup_fn fn = g_catalog_session_lookup ? g_catalog_session_lookup
	                                                          : hw_roblox_market_default_session_lookup;
	char err[256] = "";
	int rc = fn(req, st->pg, out, err, sizeof(err));
	if (rc < 0) {
		HW_WARN("roblox_catalog", "session lookup failed: %s", err);
		return resp_err(resp, 500, "session lookup failed");
	}
	if (rc == 0 || out->is_guest) {
		hw_app_http_resp_set_json(
		    resp, 403,
		    "{\"error\":\"claim_required\",\"code\":\"GUEST_ACCOUNT_UNCLAIMED\","
		    "\"message\":\"Claim your Guest account by signing up to make Marketplace transactions.\"}\n");
		return 1;
	}
	return 0;
}

// POST /roblox/catalog/entries (authenticated author/admin upsert)
static int handle_create_entry(const catalog_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_CATALOG_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	const char *body = (const char *)req->body;
	int64_t place_id = 0;
	if (json_get_i64(body, req->body_len, "placeId", &place_id) != 1 || place_id <= 0) {
		return resp_err(resp, 400, "placeId must be a positive integer");
	}

	char slug[100] = "";
	char place_file[132] = "";
	char title[128] = "";
	char desc[2048] = "";
	char thumb[520] = "";
	char tags_pg[1024] = "{}";

	if (json_get_string(body, req->body_len, "slug", slug, sizeof(slug)) != 1 || !valid_slug(slug)) {
		return resp_err(resp, 400, "invalid slug");
	}
	if (json_get_string(body, req->body_len, "placeFile", place_file, sizeof(place_file)) != 1 ||
	    !valid_place_file(place_file)) {
		return resp_err(resp, 400, "invalid placeFile");
	}
	if (json_get_string(body, req->body_len, "title", title, sizeof(title)) != 1 || !title[0]) {
		return resp_err(resp, 400, "title is required");
	}
	if (json_get_string(body, req->body_len, "description", desc, sizeof(desc)) < 0) {
		return resp_err(resp, 400, "invalid description");
	}
	if (json_get_string(body, req->body_len, "thumbnail", thumb, sizeof(thumb)) < 0 || !valid_thumbnail(thumb)) {
		return resp_err(resp, 400, "invalid thumbnail url");
	}
	int tf = json_get_pg_tags_array(body, req->body_len, "tags", tags_pg, sizeof(tags_pg));
	if (tf < 0) return resp_err(resp, 400, "invalid tags array");

	int64_t curated_rank = 0;
	int cf = json_get_i64(body, req->body_len, "curatedRank", &curated_rank);
	if (cf < 0) return resp_err(resp, 400, "invalid curatedRank");
	if (cf == 1 && !sess.is_admin) curated_rank = 0;
	if (curated_rank < 0 || curated_rank > 1000000) return resp_err(resp, 400, "curatedRank out of range");

	int64_t group_id = 0;
	int gf = json_get_i64(body, req->body_len, "groupId", &group_id);
	if (gf < 0 || (gf == 1 && group_id <= 0)) return resp_err(resp, 400, "invalid groupId");

	char pid_str[32];
	char aid_str[32];
	char cr_str[32];
	char gid_str[32] = "";
	snprintf(pid_str, sizeof(pid_str), "%" PRId64, place_id);
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	snprintf(cr_str, sizeof(cr_str), "%" PRId64, curated_rank);
	if (gf == 1) snprintf(gid_str, sizeof(gid_str), "%" PRId64, group_id);

	const char *all_params[12] = {pid_str,
	                              slug,
	                              place_file,
	                              title,
	                              desc,
	                              thumb,
	                              tags_pg,
	                              aid_str,
	                              sess.username,
	                              cr_str,
	                              sess.is_admin ? "true" : "false",
	                              gf == 1 ? gid_str : NULL};

	// Alias `e` is needed by SELECT_ENTRY_COLS; wrap the upsert in a CTE.
	const char *cte_sql =
	    "WITH upserted AS ("
	    "INSERT INTO roblox_catalog_entries "
	    "(place_id, slug, place_file, title, description, thumbnail_url, tags, author_account_id, author_username, "
	    "curated_rank, group_id) "
	    "VALUES ($1::bigint, $2, $3, $4, $5, $6, $7::text[], $8::bigint, $9, $10::int, $12::bigint) "
	    "ON CONFLICT (place_id) DO UPDATE SET "
	    "slug = EXCLUDED.slug, place_file = EXCLUDED.place_file, title = EXCLUDED.title, "
	    "description = EXCLUDED.description, thumbnail_url = EXCLUDED.thumbnail_url, tags = EXCLUDED.tags, "
	    "group_id = COALESCE(EXCLUDED.group_id, roblox_catalog_entries.group_id), "
	    "curated_rank = CASE WHEN $11::bool THEN EXCLUDED.curated_rank ELSE roblox_catalog_entries.curated_rank END, "
	    "updated_at = NOW() "
	    "WHERE roblox_catalog_entries.author_account_id = $8::bigint OR $11::bool "
	    "RETURNING *"
	    ") SELECT " SELECT_ENTRY_COLS " FROM upserted e";

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, cte_sql, 12, all_params, &res) != 0) {
		HW_WARN("roblox_catalog", "upsert entry failed: %s", res.err);
		pg_result_free(&res);
		return resp_err(resp, 409, "catalog entry conflict or invalid data");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 403, "not authorized to modify this placeId");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (append_entry_json(&b, st, &res.rows[0]) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 201, &b);
	hw_buf_free(&b);
	return rc;
}

// PATCH /roblox/catalog/entries/<place_id> (authenticated author or admin partial metadata update)
static int handle_patch_entry(const catalog_state *st, const hw_app_http_req *req, const char *id_str,
                              hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) {
		return resp_err(resp, 400, "invalid placeId");
	}
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_CATALOG_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	const char *body = (const char *)req->body;
	char title[128] = "";
	char desc[2048] = "";
	char thumb[520] = "";
	char place_file[132] = "";
	char genre[40] = "";
	char tags_pg[1024] = "";
	int is_pub = 1;
	int64_t max_players = 0;
	int64_t curated_rank = 0;

	int has_title = json_get_string(body, req->body_len, "title", title, sizeof(title));
	if (has_title < 0 || (has_title == 1 && !title[0])) return resp_err(resp, 400, "invalid title");

	int has_desc = json_get_string(body, req->body_len, "description", desc, sizeof(desc));
	if (has_desc < 0) return resp_err(resp, 400, "invalid description");

	int has_thumb = json_get_string(body, req->body_len, "thumbnail", thumb, sizeof(thumb));
	if (has_thumb < 0 || (has_thumb == 1 && !valid_thumbnail(thumb))) return resp_err(resp, 400, "invalid thumbnail");

	int has_pf = json_get_string(body, req->body_len, "placeFile", place_file, sizeof(place_file));
	if (has_pf < 0 || (has_pf == 1 && !valid_place_file(place_file))) return resp_err(resp, 400, "invalid placeFile");

	int has_genre = json_get_string(body, req->body_len, "genre", genre, sizeof(genre));
	if (has_genre < 0) return resp_err(resp, 400, "invalid genre");
	if (has_genre == 1) {
		for (char *c = genre; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!valid_genre(genre)) return resp_err(resp, 400, "invalid genre format");
	}

	int has_tags = json_get_pg_tags_array(body, req->body_len, "tags", tags_pg, sizeof(tags_pg));
	if (has_tags < 0) return resp_err(resp, 400, "invalid tags array");

	int has_pub = json_get_bool(body, req->body_len, "isPublished", &is_pub);
	if (has_pub < 0) return resp_err(resp, 400, "invalid isPublished");

	int has_mp = json_get_i64(body, req->body_len, "maxPlayers", &max_players);
	if (has_mp < 0 || (has_mp == 1 && (max_players < 1 || max_players > 100))) {
		return resp_err(resp, 400, "maxPlayers must be between 1 and 100");
	}

	int has_cr = json_get_i64(body, req->body_len, "curatedRank", &curated_rank);
	if (has_cr < 0 || (has_cr == 1 && (curated_rank < 0 || curated_rank > 1000000))) {
		return resp_err(resp, 400, "curatedRank out of range");
	}
	if (has_cr == 1 && !sess.is_admin) has_cr = 0;

	if (!has_title && !has_desc && !has_thumb && !has_pf && !has_genre && !has_tags && !has_pub && !has_mp && !has_cr) {
		return resp_err(resp, 400, "no updatable fields provided");
	}

	char pid_str[32], aid_str[32], mp_str[16], cr_str[32];
	snprintf(pid_str, sizeof(pid_str), "%" PRId64, place_id);
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	snprintf(mp_str, sizeof(mp_str), "%" PRId64, max_players);
	snprintf(cr_str, sizeof(cr_str), "%" PRId64, curated_rank);

	// Check existence + ownership first so 404 vs 403 is unambiguous.
	{
		const char *p_chk[1] = {pid_str};
		hw_app_pg_result chk;
		memset(&chk, 0, sizeof(chk));
		if (pg_exec(st->pg, "SELECT author_account_id::text FROM roblox_catalog_entries WHERE place_id = $1::bigint", 1,
		            p_chk, &chk) != 0) {
			pg_result_free(&chk);
			return resp_err(resp, 500, "catalog lookup failed");
		}
		if (chk.row_count == 0) {
			pg_result_free(&chk);
			return resp_err(resp, 404, "catalog entry not found");
		}
		int64_t owner_id = 0;
		if (chk.rows[0].cols[0]) (void)parse_i64(chk.rows[0].cols[0], &owner_id);
		pg_result_free(&chk);
		if (owner_id != sess.account_id && !sess.is_admin) {
			return resp_err(resp, 403, "not authorized to modify this placeId");
		}
	}

	const char *params[12] = {
	    pid_str,
	    aid_str,
	    sess.is_admin ? "true" : "false",
	    has_title ? title : NULL,
	    has_desc ? desc : NULL,
	    has_thumb ? thumb : NULL,
	    has_pf ? place_file : NULL,
	    has_genre ? genre : NULL,
	    has_tags ? tags_pg : NULL,
	    has_pub ? (is_pub ? "true" : "false") : NULL,
	    has_mp ? mp_str : NULL,
	    has_cr ? cr_str : NULL,
	};

	const char *sql = "WITH updated AS ("
	                  "UPDATE roblox_catalog_entries SET "
	                  "title = COALESCE($4, title), "
	                  "description = COALESCE($5, description), "
	                  "thumbnail_url = COALESCE($6, thumbnail_url), "
	                  "place_file = COALESCE($7, place_file), "
	                  "genre = COALESCE($8, genre), "
	                  "tags = COALESCE($9::text[], tags), "
	                  "is_published = COALESCE($10::bool, is_published), "
	                  "max_players = COALESCE($11::int, max_players), "
	                  "curated_rank = COALESCE($12::int, curated_rank), "
	                  "updated_at = NOW() "
	                  "WHERE place_id = $1::bigint AND (author_account_id = $2::bigint OR $3::bool) "
	                  "RETURNING *"
	                  ") SELECT " SELECT_ENTRY_COLS " FROM updated e";

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, sql, 12, params, &res) != 0) {
		HW_WARN("roblox_catalog", "patch entry failed: %s", res.err);
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to update catalog entry");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 403, "not authorized to modify this placeId");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (append_entry_json(&b, st, &res.rows[0]) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// PUT /roblox/catalog/entries/<place_id>/vote (authenticated idempotent like/dislike/clear)
static int handle_vote_entry(const catalog_state *st, const hw_app_http_req *req, const char *id_str,
                             hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) {
		return resp_err(resp, 400, "invalid placeId");
	}
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_CATALOG_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	if (!st->pg->ops || !st->pg->ops->acquire_conn || !st->pg->ops->exec_params_conn || !st->pg->ops->release_conn) {
		return resp_err(resp, 503, "postgres transactional pool unavailable");
	}

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	const char *body = (const char *)req->body;
	int64_t vote = 0;
	int vf = json_get_i64(body, req->body_len, "vote", &vote);
	if (vf != 1) {
		char vstr[16] = "";
		if (json_get_string(body, req->body_len, "vote", vstr, sizeof(vstr)) == 1) {
			if (strcmp(vstr, "up") == 0 || strcmp(vstr, "like") == 0) {
				vote = 1;
				vf = 1;
			} else if (strcmp(vstr, "down") == 0 || strcmp(vstr, "dislike") == 0) {
				vote = -1;
				vf = 1;
			} else if (strcmp(vstr, "none") == 0 || strcmp(vstr, "clear") == 0) {
				vote = 0;
				vf = 1;
			}
		}
	}
	if (vf != 1 || (vote != -1 && vote != 0 && vote != 1)) {
		return resp_err(resp, 400, "vote must be 1, -1, or 0");
	}

	void *conn = st->pg->ops->acquire_conn(st->pg->impl);
	if (!conn) return resp_err(resp, 503, "postgres connection pool busy");

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec_conn(st->pg, conn, "BEGIN", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		st->pg->ops->release_conn(st->pg->impl, conn);
		return resp_err(resp, 500, "failed to begin transaction");
	}
	pg_result_free(&res);

	char pid_str[32], aid_str[32], vote_str[8];
	snprintf(pid_str, sizeof(pid_str), "%" PRId64, place_id);
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	snprintf(vote_str, sizeof(vote_str), "%" PRId64, vote);

	// Lock entry row to serialize upvote/downvote counter updates.
	const char *p_pid[1] = {pid_str};
	if (pg_exec_conn(st->pg, conn,
	                 "SELECT upvotes::text, downvotes::text, local_upvotes::text, local_downvotes::text "
	                 "FROM roblox_catalog_entries WHERE place_id = $1::bigint AND is_published = TRUE FOR UPDATE",
	                 1, p_pid, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to lock catalog entry");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 404, "catalog entry not found");
	}
	int64_t upvotes = 0, downvotes = 0, local_upvotes = 0, local_downvotes = 0;
	if (res.rows[0].cols[0]) (void)parse_i64(res.rows[0].cols[0], &upvotes);
	if (res.rows[0].cols[1]) (void)parse_i64(res.rows[0].cols[1], &downvotes);
	if (res.rows[0].cols[2]) (void)parse_i64(res.rows[0].cols[2], &local_upvotes);
	if (res.rows[0].cols[3]) (void)parse_i64(res.rows[0].cols[3], &local_downvotes);
	pg_result_free(&res);

	const char *p_pa[2] = {pid_str, aid_str};
	if (pg_exec_conn(st->pg, conn,
	                 "SELECT vote::text FROM roblox_catalog_votes "
	                 "WHERE place_id = $1::bigint AND account_id = $2::bigint FOR UPDATE",
	                 2, p_pa, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to read previous vote");
	}
	int64_t prev_vote = 0;
	if (res.row_count > 0 && res.rows[0].cols[0]) (void)parse_i64(res.rows[0].cols[0], &prev_vote);
	pg_result_free(&res);

	if (prev_vote != vote) {
		if (vote == 0) {
			if (pg_exec_conn(st->pg, conn,
			                 "DELETE FROM roblox_catalog_votes WHERE place_id = $1::bigint AND account_id = $2::bigint",
			                 2, p_pa, &res) != 0) {
				pg_result_free(&res);
				tx_rollback_and_release(st->pg, conn);
				return resp_err(resp, 500, "failed to clear vote");
			}
			pg_result_free(&res);
		} else {
			const char *p_ins[3] = {pid_str, aid_str, vote_str};
			if (pg_exec_conn(
			        st->pg, conn,
			        "INSERT INTO roblox_catalog_votes (place_id, account_id, vote, updated_at) "
			        "VALUES ($1::bigint, $2::bigint, $3::smallint, NOW()) "
			        "ON CONFLICT (place_id, account_id) DO UPDATE SET vote = EXCLUDED.vote, updated_at = NOW()",
			        3, p_ins, &res) != 0) {
				pg_result_free(&res);
				tx_rollback_and_release(st->pg, conn);
				return resp_err(resp, 500, "failed to upsert vote");
			}
			pg_result_free(&res);
		}

		int64_t up_delta = (vote == 1 ? 1 : 0) - (prev_vote == 1 ? 1 : 0);
		int64_t dn_delta = (vote == -1 ? 1 : 0) - (prev_vote == -1 ? 1 : 0);
		char ud_str[16], dd_str[16];
		snprintf(ud_str, sizeof(ud_str), "%" PRId64, up_delta);
		snprintf(dd_str, sizeof(dd_str), "%" PRId64, dn_delta);
		const char *p_upd[3] = {ud_str, dd_str, pid_str};
		if (pg_exec_conn(
		        st->pg, conn,
		        "UPDATE roblox_catalog_entries SET "
		        "upvotes = GREATEST(0, upvotes + $1::bigint), "
		        "downvotes = GREATEST(0, downvotes + $2::bigint), "
		        "local_upvotes = (SELECT COUNT(*) FROM roblox_catalog_votes WHERE place_id = $3::bigint AND vote = 1), "
		        "local_downvotes = (SELECT COUNT(*) FROM roblox_catalog_votes WHERE place_id = $3::bigint AND vote = -1) "
		        "WHERE place_id = $3::bigint "
		        "RETURNING upvotes::text, downvotes::text, local_upvotes::text, local_downvotes::text",
		        3, p_upd, &res) != 0 ||
		    res.row_count == 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 500, "failed to update vote counters");
		}
		if (res.rows[0].cols[0]) (void)parse_i64(res.rows[0].cols[0], &upvotes);
		if (res.rows[0].cols[1]) (void)parse_i64(res.rows[0].cols[1], &downvotes);
		if (res.rows[0].cols[2]) (void)parse_i64(res.rows[0].cols[2], &local_upvotes);
		if (res.rows[0].cols[3]) (void)parse_i64(res.rows[0].cols[3], &local_downvotes);
		pg_result_free(&res);
	}

	if (pg_exec_conn(st->pg, conn, "COMMIT", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to commit vote");
	}
	pg_result_free(&res);
	st->pg->ops->release_conn(st->pg->impl, conn);

	char out[256];
	snprintf(out, sizeof(out),
	         "{\"placeId\":%" PRId64 ",\"vote\":%" PRId64 ",\"myVote\":%" PRId64 ",\"upvotes\":%" PRId64
	         ",\"downvotes\":%" PRId64 ",\"localUpvotes\":%" PRId64 ",\"localDownvotes\":%" PRId64 "}",
	         place_id, vote, vote, upvotes, downvotes, local_upvotes, local_downvotes);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// POST/DELETE /roblox/catalog/entries/<place_id>/favorite (authenticated idempotent favorite toggle)
static int handle_favorite_entry(const catalog_state *st, const hw_app_http_req *req, const char *id_str, int add,
                                 hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) {
		return resp_err(resp, 400, "invalid placeId");
	}
	if (!st->pg->ops || !st->pg->ops->acquire_conn || !st->pg->ops->exec_params_conn || !st->pg->ops->release_conn) {
		return resp_err(resp, 503, "postgres transactional pool unavailable");
	}

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	void *conn = st->pg->ops->acquire_conn(st->pg->impl);
	if (!conn) return resp_err(resp, 503, "postgres connection pool busy");

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec_conn(st->pg, conn, "BEGIN", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		st->pg->ops->release_conn(st->pg->impl, conn);
		return resp_err(resp, 500, "failed to begin transaction");
	}
	pg_result_free(&res);

	char pid_str[32], aid_str[32];
	snprintf(pid_str, sizeof(pid_str), "%" PRId64, place_id);
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	const char *p_pid[1] = {pid_str};
	if (pg_exec_conn(st->pg, conn,
	                 "SELECT favorites_count::text, local_favorites::text FROM roblox_catalog_entries "
	                 "WHERE place_id = $1::bigint AND is_published = TRUE FOR UPDATE",
	                 1, p_pid, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to lock catalog entry");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 404, "catalog entry not found");
	}
	int64_t fav_count = 0, local_favs = 0;
	if (res.rows[0].cols[0]) (void)parse_i64(res.rows[0].cols[0], &fav_count);
	if (res.rows[0].cols[1]) (void)parse_i64(res.rows[0].cols[1], &local_favs);
	pg_result_free(&res);

	const char *p_pa[2] = {pid_str, aid_str};
	int changed = 0;
	if (add) {
		if (pg_exec_conn(st->pg, conn,
		                 "INSERT INTO roblox_catalog_favorites (place_id, account_id) "
		                 "VALUES ($1::bigint, $2::bigint) ON CONFLICT (place_id, account_id) DO NOTHING "
		                 "RETURNING place_id::text",
		                 2, p_pa, &res) != 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 500, "failed to add favorite");
		}
		changed = (res.row_count > 0);
		pg_result_free(&res);
	} else {
		if (pg_exec_conn(st->pg, conn,
		                 "DELETE FROM roblox_catalog_favorites "
		                 "WHERE place_id = $1::bigint AND account_id = $2::bigint RETURNING place_id::text",
		                 2, p_pa, &res) != 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 500, "failed to remove favorite");
		}
		changed = (res.row_count > 0);
		pg_result_free(&res);
	}

	if (changed) {
		const char *upd_sql =
		    add ? "UPDATE roblox_catalog_entries SET "
		          "favorites_count = favorites_count + 1, "
		          "local_favorites = (SELECT COUNT(*) FROM roblox_catalog_favorites WHERE place_id = $1::bigint) "
		          "WHERE place_id = $1::bigint RETURNING favorites_count::text, local_favorites::text"
		        : "UPDATE roblox_catalog_entries SET "
		          "favorites_count = GREATEST(0, favorites_count - 1), "
		          "local_favorites = (SELECT COUNT(*) FROM roblox_catalog_favorites WHERE place_id = $1::bigint) "
		          "WHERE place_id = $1::bigint RETURNING favorites_count::text, local_favorites::text";
		if (pg_exec_conn(st->pg, conn, upd_sql, 1, p_pid, &res) != 0 || res.row_count == 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 500, "failed to update favorites count");
		}
		if (res.rows[0].cols[0]) (void)parse_i64(res.rows[0].cols[0], &fav_count);
		if (res.rows[0].cols[1]) (void)parse_i64(res.rows[0].cols[1], &local_favs);
		pg_result_free(&res);
	}

	if (pg_exec_conn(st->pg, conn, "COMMIT", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to commit favorite");
	}
	pg_result_free(&res);
	st->pg->ops->release_conn(st->pg->impl, conn);

	char out[160];
	snprintf(out, sizeof(out),
	         "{\"placeId\":%" PRId64 ",\"favorited\":%s,\"favoritesCount\":%" PRId64 ",\"localFavorites\":%" PRId64 "}",
	         place_id, add ? "true" : "false", fav_count, local_favs);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// GET /roblox/catalog/favorites/me?limit=20
static int handle_my_favorites(const catalog_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int limit = HW_ROBLOX_CATALOG_DEFAULT_LIMIT;
	if (parse_limit(req->query, &limit) != 0) return resp_err(resp, 400, "invalid limit parameter");

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char aid_str[32], lim_str[16];
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	snprintf(lim_str, sizeof(lim_str), "%d", limit);
	const char *params[2] = {aid_str, lim_str};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "SELECT " SELECT_ENTRY_COLS " FROM roblox_catalog_favorites f "
	                  "JOIN roblox_catalog_entries e ON e.place_id = f.place_id "
	                  "WHERE f.account_id = $1::bigint AND e.is_published = TRUE "
	                  "ORDER BY f.created_at DESC, f.place_id ASC LIMIT $2::int";
	if (pg_exec(st->pg, sql, 2, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "favorites query failed");
	}

	hw_buf b;
	hw_buf_init(&b);
	char hdr[96];
	snprintf(hdr, sizeof(hdr), "{\"accountId\":%" PRId64 ",\"limit\":%d,\"entries\":[", sess.account_id, limit);
	if (buf_puts(&b, hdr) != 0) goto fail;
	for (size_t i = 0; i < res.row_count; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (append_entry_json(&b, st, &res.rows[i]) != 0) goto fail;
	}
	if (buf_puts(&b, "]}") != 0) goto fail;

	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;

fail:
	pg_result_free(&res);
	hw_buf_free(&b);
	return -1;
}

// POST /roblox/catalog/entries/<place_id>/visit (increment visits + popularity)
static int handle_visit_entry(const catalog_state *st, const char *id_str, hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) {
		return resp_err(resp, 400, "invalid placeId");
	}
	char pid_str[32];
	snprintf(pid_str, sizeof(pid_str), "%" PRId64, place_id);
	const char *params[1] = {pid_str};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "UPDATE roblox_catalog_entries SET "
	                  "local_visits = local_visits + 1, visits = visits + 1, "
	                  "popularity_score = popularity_score + 100 "
	                  "WHERE place_id = $1::bigint AND is_published = TRUE "
	                  "RETURNING visits::text, popularity_score::text, local_visits::text";
	if (pg_exec(st->pg, sql, 1, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "visit update failed");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "catalog entry not found");
	}
	char out[192];
	snprintf(out, sizeof(out), "{\"placeId\":%" PRId64 ",\"visits\":%s,\"popularityScore\":%s,\"localVisits\":%s}",
	         place_id, res.rows[0].cols[0] ? res.rows[0].cols[0] : "0", res.rows[0].cols[1] ? res.rows[0].cols[1] : "0",
	         res.rows[0].cols[2] ? res.rows[0].cols[2] : "0");
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// Helper to parse `/entries/<id>/<action>` subpaths.
static int split_entry_action(const char *sub, char id_out[32], char action_out[32]) {
	if (strncmp(sub, "/entries/", 9) != 0) return 0;
	const char *rest = sub + 9;
	const char *slash = strchr(rest, '/');
	if (!slash || slash == rest || slash[1] == '\0' || strchr(slash + 1, '/') != NULL) return 0;
	size_t id_len = (size_t)(slash - rest);
	size_t act_len = strlen(slash + 1);
	if (id_len >= 32 || act_len >= 32) return 0;
	memcpy(id_out, rest, id_len);
	id_out[id_len] = '\0';
	memcpy(action_out, slash + 1, act_len + 1);
	return 1;
}

// ---- Wave-2: Game Passes, Developer Products, Badges, Recommendations & Thumbnails Batch -----

static int check_entry_owner(const catalog_state *st, int64_t place_id, const hw_roblox_account_session *sess,
                             hw_app_http_resp *resp) {
	char pid_str[32];
	snprintf(pid_str, sizeof(pid_str), "%" PRId64, place_id);
	const char *p[1] = {pid_str};
	hw_app_pg_result chk;
	memset(&chk, 0, sizeof(chk));
	if (pg_exec(st->pg, "SELECT author_account_id::text FROM roblox_catalog_entries WHERE place_id = $1::bigint", 1, p,
	            &chk) != 0) {
		pg_result_free(&chk);
		return resp_err(resp, 500, "catalog lookup failed");
	}
	if (chk.row_count == 0) {
		pg_result_free(&chk);
		return resp_err(resp, 404, "catalog entry not found");
	}
	int64_t owner_id = 0;
	if (chk.rows[0].cols[0]) (void)parse_i64(chk.rows[0].cols[0], &owner_id);
	pg_result_free(&chk);
	if (owner_id != sess->account_id && !sess->is_admin) {
		return resp_err(resp, 403, "not authorized to modify this placeId");
	}
	return 0;
}

// GET /roblox/catalog/entries/<id>/passes
static int handle_list_passes(const catalog_state *st, const char *id_str, hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) return resp_err(resp, 400, "invalid placeId");
	char pid_str[32];
	snprintf(pid_str, sizeof(pid_str), "%" PRId64, place_id);
	const char *p[1] = {pid_str};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "SELECT pass_id::text, place_id::text, author_account_id::text, name, description, icon_url, "
	                  "price_units::text, is_for_sale::text, "
	                  "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
	                  "FROM roblox_catalog_passes WHERE place_id = $1::bigint ORDER BY pass_id ASC LIMIT 100";
	if (pg_exec(st->pg, sql, 1, p, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "passes query failed");
	}

	hw_buf b;
	hw_buf_init(&b);
	char hdr[64];
	snprintf(hdr, sizeof(hdr), "{\"placeId\":%" PRId64 ",\"data\":[", place_id);
	if (buf_puts(&b, hdr) != 0) goto fail;
	for (size_t i = 0; i < res.row_count; i++) {
		const hw_app_pg_row *r = &res.rows[i];
		int fs = (r->cols[7] && (r->cols[7][0] == 't' || r->cols[7][0] == '1'));
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (buf_puts(&b, "{\"passId\":") != 0 || buf_puts(&b, r->cols[0] ? r->cols[0] : "0") != 0 ||
		    buf_puts(&b, ",\"placeId\":") != 0 || buf_puts(&b, r->cols[1] ? r->cols[1] : "0") != 0 ||
		    buf_puts(&b, ",\"authorAccountId\":") != 0 || buf_puts(&b, r->cols[2] ? r->cols[2] : "0") != 0 ||
		    buf_puts(&b, ",\"name\":") != 0 || buf_json_str(&b, r->cols[3] ? r->cols[3] : "") != 0 ||
		    buf_puts(&b, ",\"description\":") != 0 || buf_json_str(&b, r->cols[4] ? r->cols[4] : "") != 0 ||
		    buf_puts(&b, ",\"iconUrl\":") != 0 || buf_json_str(&b, r->cols[5] ? r->cols[5] : "") != 0 ||
		    buf_puts(&b, ",\"priceUnits\":") != 0 || buf_puts(&b, r->cols[6] ? r->cols[6] : "0") != 0 ||
		    buf_puts(&b, ",\"isForSale\":") != 0 || buf_puts(&b, fs ? "true" : "false") != 0 ||
		    buf_puts(&b, ",\"createdAt\":") != 0 || buf_json_str(&b, r->cols[8] ? r->cols[8] : "") != 0 ||
		    buf_putc(&b, '}') != 0) {
			goto fail;
		}
	}
	if (buf_puts(&b, "]}") != 0) goto fail;
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
fail:
	pg_result_free(&res);
	hw_buf_free(&b);
	return -1;
}

// POST /roblox/catalog/entries/<id>/passes (authenticated owner/admin)
static int handle_create_pass(const catalog_state *st, const hw_app_http_req *req, const char *id_str,
                              hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) return resp_err(resp, 400, "invalid placeId");
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_CATALOG_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;
	int own_rc = check_entry_owner(st, place_id, &sess, resp);
	if (own_rc != 0) return own_rc;

	const char *body = (const char *)req->body;
	char name[128] = "", desc[1024] = "", icon[520] = "";
	int64_t price = 0;
	int is_for_sale = 1;
	if (json_get_string(body, req->body_len, "name", name, sizeof(name)) != 1 || !name[0]) {
		return resp_err(resp, 400, "name is required");
	}
	if (json_get_string(body, req->body_len, "description", desc, sizeof(desc)) < 0) {
		return resp_err(resp, 400, "invalid description");
	}
	if (json_get_string(body, req->body_len, "iconUrl", icon, sizeof(icon)) < 0 || !valid_thumbnail(icon)) {
		return resp_err(resp, 400, "invalid iconUrl");
	}
	if (json_get_i64(body, req->body_len, "priceUnits", &price) != 1 || price < 0 || price > 1000000000LL) {
		return resp_err(resp, 400, "priceUnits must be between 0 and 1000000000");
	}
	if (json_get_bool(body, req->body_len, "isForSale", &is_for_sale) < 0) {
		return resp_err(resp, 400, "invalid isForSale");
	}

	char pid_s[32], aid_s[32], pr_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(pr_s, sizeof(pr_s), "%" PRId64, price);
	const char *params[7] = {pid_s, aid_s, name, desc, icon, pr_s, is_for_sale ? "true" : "false"};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql =
	    "INSERT INTO roblox_catalog_passes (place_id, author_account_id, name, description, icon_url, price_units, is_for_sale) "
	    "VALUES ($1::bigint, $2::bigint, $3, $4, $5, $6::bigint, $7::bool) "
	    "RETURNING pass_id::text, to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')";
	if (pg_exec(st->pg, sql, 7, params, &res) != 0 || res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to create game pass");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"passId\":") != 0 || buf_puts(&b, res.rows[0].cols[0] ? res.rows[0].cols[0] : "0") != 0 ||
	    buf_puts(&b, ",\"placeId\":") != 0 || buf_puts(&b, pid_s) != 0 || buf_puts(&b, ",\"name\":") != 0 ||
	    buf_json_str(&b, name) != 0 || buf_puts(&b, ",\"description\":") != 0 || buf_json_str(&b, desc) != 0 ||
	    buf_puts(&b, ",\"iconUrl\":") != 0 || buf_json_str(&b, icon) != 0 || buf_puts(&b, ",\"priceUnits\":") != 0 ||
	    buf_puts(&b, pr_s) != 0 || buf_puts(&b, ",\"isForSale\":") != 0 ||
	    buf_puts(&b, is_for_sale ? "true" : "false") != 0 || buf_puts(&b, ",\"createdAt\":") != 0 ||
	    buf_json_str(&b, res.rows[0].cols[1] ? res.rows[0].cols[1] : "") != 0 || buf_putc(&b, '}') != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 201, &b);
	hw_buf_free(&b);
	return rc;
}

// GET /roblox/catalog/entries/<id>/dev-products
static int handle_list_dev_products(const catalog_state *st, const char *id_str, hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) return resp_err(resp, 400, "invalid placeId");
	char pid_str[32];
	snprintf(pid_str, sizeof(pid_str), "%" PRId64, place_id);
	const char *p[1] = {pid_str};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "SELECT product_id::text, place_id::text, author_account_id::text, name, description, icon_url, "
	                  "price_units::text, is_for_sale::text, "
	                  "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
	                  "FROM roblox_catalog_dev_products WHERE place_id = $1::bigint ORDER BY product_id ASC LIMIT 100";
	if (pg_exec(st->pg, sql, 1, p, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "dev products query failed");
	}

	hw_buf b;
	hw_buf_init(&b);
	char hdr[64];
	snprintf(hdr, sizeof(hdr), "{\"placeId\":%" PRId64 ",\"data\":[", place_id);
	if (buf_puts(&b, hdr) != 0) goto fail;
	for (size_t i = 0; i < res.row_count; i++) {
		const hw_app_pg_row *r = &res.rows[i];
		int fs = (r->cols[7] && (r->cols[7][0] == 't' || r->cols[7][0] == '1'));
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (buf_puts(&b, "{\"productId\":") != 0 || buf_puts(&b, r->cols[0] ? r->cols[0] : "0") != 0 ||
		    buf_puts(&b, ",\"placeId\":") != 0 || buf_puts(&b, r->cols[1] ? r->cols[1] : "0") != 0 ||
		    buf_puts(&b, ",\"authorAccountId\":") != 0 || buf_puts(&b, r->cols[2] ? r->cols[2] : "0") != 0 ||
		    buf_puts(&b, ",\"name\":") != 0 || buf_json_str(&b, r->cols[3] ? r->cols[3] : "") != 0 ||
		    buf_puts(&b, ",\"description\":") != 0 || buf_json_str(&b, r->cols[4] ? r->cols[4] : "") != 0 ||
		    buf_puts(&b, ",\"iconUrl\":") != 0 || buf_json_str(&b, r->cols[5] ? r->cols[5] : "") != 0 ||
		    buf_puts(&b, ",\"priceUnits\":") != 0 || buf_puts(&b, r->cols[6] ? r->cols[6] : "0") != 0 ||
		    buf_puts(&b, ",\"isForSale\":") != 0 || buf_puts(&b, fs ? "true" : "false") != 0 ||
		    buf_puts(&b, ",\"createdAt\":") != 0 || buf_json_str(&b, r->cols[8] ? r->cols[8] : "") != 0 ||
		    buf_putc(&b, '}') != 0) {
			goto fail;
		}
	}
	if (buf_puts(&b, "]}") != 0) goto fail;
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
fail:
	pg_result_free(&res);
	hw_buf_free(&b);
	return -1;
}

// POST /roblox/catalog/entries/<id>/dev-products (authenticated owner/admin)
static int handle_create_dev_product(const catalog_state *st, const hw_app_http_req *req, const char *id_str,
                                     hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) return resp_err(resp, 400, "invalid placeId");
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_CATALOG_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;
	int own_rc = check_entry_owner(st, place_id, &sess, resp);
	if (own_rc != 0) return own_rc;

	const char *body = (const char *)req->body;
	char name[128] = "", desc[1024] = "", icon[520] = "";
	int64_t price = 0;
	int is_for_sale = 1;
	if (json_get_string(body, req->body_len, "name", name, sizeof(name)) != 1 || !name[0]) {
		return resp_err(resp, 400, "name is required");
	}
	if (json_get_string(body, req->body_len, "description", desc, sizeof(desc)) < 0) {
		return resp_err(resp, 400, "invalid description");
	}
	if (json_get_string(body, req->body_len, "iconUrl", icon, sizeof(icon)) < 0 || !valid_thumbnail(icon)) {
		return resp_err(resp, 400, "invalid iconUrl");
	}
	if (json_get_i64(body, req->body_len, "priceUnits", &price) != 1 || price <= 0 || price > 1000000000LL) {
		return resp_err(resp, 400, "priceUnits must be between 1 and 1000000000");
	}
	if (json_get_bool(body, req->body_len, "isForSale", &is_for_sale) < 0) {
		return resp_err(resp, 400, "invalid isForSale");
	}

	char pid_s[32], aid_s[32], pr_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(pr_s, sizeof(pr_s), "%" PRId64, price);
	const char *params[7] = {pid_s, aid_s, name, desc, icon, pr_s, is_for_sale ? "true" : "false"};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql =
	    "INSERT INTO roblox_catalog_dev_products "
	    "(place_id, author_account_id, name, description, icon_url, price_units, is_for_sale) "
	    "VALUES ($1::bigint, $2::bigint, $3, $4, $5, $6::bigint, $7::bool) "
	    "RETURNING product_id::text, to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')";
	if (pg_exec(st->pg, sql, 7, params, &res) != 0 || res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to create dev product");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"productId\":") != 0 || buf_puts(&b, res.rows[0].cols[0] ? res.rows[0].cols[0] : "0") != 0 ||
	    buf_puts(&b, ",\"placeId\":") != 0 || buf_puts(&b, pid_s) != 0 || buf_puts(&b, ",\"name\":") != 0 ||
	    buf_json_str(&b, name) != 0 || buf_puts(&b, ",\"description\":") != 0 || buf_json_str(&b, desc) != 0 ||
	    buf_puts(&b, ",\"iconUrl\":") != 0 || buf_json_str(&b, icon) != 0 || buf_puts(&b, ",\"priceUnits\":") != 0 ||
	    buf_puts(&b, pr_s) != 0 || buf_puts(&b, ",\"isForSale\":") != 0 ||
	    buf_puts(&b, is_for_sale ? "true" : "false") != 0 || buf_puts(&b, ",\"createdAt\":") != 0 ||
	    buf_json_str(&b, res.rows[0].cols[1] ? res.rows[0].cols[1] : "") != 0 || buf_putc(&b, '}') != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 201, &b);
	hw_buf_free(&b);
	return rc;
}

// GET /roblox/catalog/entries/<id>/badges (compatible with badges.roblox.com/v1/universes/{id}/badges)
static int handle_list_badges(const catalog_state *st, const char *id_str, hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) return resp_err(resp, 400, "invalid placeId");
	char pid_str[32];
	snprintf(pid_str, sizeof(pid_str), "%" PRId64, place_id);
	const char *p[1] = {pid_str};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql =
	    "SELECT badge_id::text, place_id::text, name, description, icon_url, enabled::text, awarded_count::text, "
	    "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "
	    "to_char(updated_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
	    "FROM roblox_catalog_badges WHERE place_id = $1::bigint ORDER BY badge_id ASC LIMIT 100";
	if (pg_exec(st->pg, sql, 1, p, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "badges query failed");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[") != 0) goto fail;
	for (size_t i = 0; i < res.row_count; i++) {
		const hw_app_pg_row *r = &res.rows[i];
		int en = (r->cols[5] && (r->cols[5][0] == 't' || r->cols[5][0] == '1'));
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (buf_puts(&b, "{\"id\":") != 0 || buf_puts(&b, r->cols[0] ? r->cols[0] : "0") != 0 ||
		    buf_puts(&b, ",\"placeId\":") != 0 || buf_puts(&b, r->cols[1] ? r->cols[1] : "0") != 0 ||
		    buf_puts(&b, ",\"name\":") != 0 || buf_json_str(&b, r->cols[2] ? r->cols[2] : "") != 0 ||
		    buf_puts(&b, ",\"description\":") != 0 || buf_json_str(&b, r->cols[3] ? r->cols[3] : "") != 0 ||
		    buf_puts(&b, ",\"iconUrl\":") != 0 || buf_json_str(&b, r->cols[4] ? r->cols[4] : "") != 0 ||
		    buf_puts(&b, ",\"enabled\":") != 0 || buf_puts(&b, en ? "true" : "false") != 0 ||
		    buf_puts(&b, ",\"statistics\":{\"awardedCount\":") != 0 ||
		    buf_puts(&b, r->cols[6] ? r->cols[6] : "0") != 0 || buf_puts(&b, "},\"created\":") != 0 ||
		    buf_json_str(&b, r->cols[7] ? r->cols[7] : "") != 0 || buf_puts(&b, ",\"updated\":") != 0 ||
		    buf_json_str(&b, r->cols[8] ? r->cols[8] : "") != 0 || buf_putc(&b, '}') != 0) {
			goto fail;
		}
	}
	if (buf_puts(&b, "]}") != 0) goto fail;
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
fail:
	pg_result_free(&res);
	hw_buf_free(&b);
	return -1;
}

// POST /roblox/catalog/entries/<id>/badges (authenticated owner/admin)
static int handle_create_badge(const catalog_state *st, const hw_app_http_req *req, const char *id_str,
                               hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) return resp_err(resp, 400, "invalid placeId");
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_CATALOG_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;
	int own_rc = check_entry_owner(st, place_id, &sess, resp);
	if (own_rc != 0) return own_rc;

	const char *body = (const char *)req->body;
	char name[128] = "", desc[1024] = "", icon[520] = "";
	int enabled = 1;
	if (json_get_string(body, req->body_len, "name", name, sizeof(name)) != 1 || !name[0]) {
		return resp_err(resp, 400, "name is required");
	}
	if (json_get_string(body, req->body_len, "description", desc, sizeof(desc)) < 0) {
		return resp_err(resp, 400, "invalid description");
	}
	if (json_get_string(body, req->body_len, "iconUrl", icon, sizeof(icon)) < 0 || !valid_thumbnail(icon)) {
		return resp_err(resp, 400, "invalid iconUrl");
	}
	if (json_get_bool(body, req->body_len, "enabled", &enabled) < 0) {
		return resp_err(resp, 400, "invalid enabled");
	}

	char pid_s[32], aid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *params[6] = {pid_s, aid_s, name, desc, icon, enabled ? "true" : "false"};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql =
	    "INSERT INTO roblox_catalog_badges (place_id, author_account_id, name, description, icon_url, enabled) "
	    "VALUES ($1::bigint, $2::bigint, $3, $4, $5, $6::bool) "
	    "RETURNING badge_id::text, to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')";
	if (pg_exec(st->pg, sql, 6, params, &res) != 0 || res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to create badge");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"id\":") != 0 || buf_puts(&b, res.rows[0].cols[0] ? res.rows[0].cols[0] : "0") != 0 ||
	    buf_puts(&b, ",\"placeId\":") != 0 || buf_puts(&b, pid_s) != 0 || buf_puts(&b, ",\"name\":") != 0 ||
	    buf_json_str(&b, name) != 0 || buf_puts(&b, ",\"description\":") != 0 || buf_json_str(&b, desc) != 0 ||
	    buf_puts(&b, ",\"iconUrl\":") != 0 || buf_json_str(&b, icon) != 0 || buf_puts(&b, ",\"enabled\":") != 0 ||
	    buf_puts(&b, enabled ? "true" : "false") != 0 ||
	    buf_puts(&b, ",\"statistics\":{\"awardedCount\":0},\"created\":") != 0 ||
	    buf_json_str(&b, res.rows[0].cols[1] ? res.rows[0].cols[1] : "") != 0 || buf_putc(&b, '}') != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 201, &b);
	hw_buf_free(&b);
	return rc;
}

// POST /roblox/catalog/badges/<badge_id>/award (authenticated owner/admin awards badge to accountId)
static int handle_award_badge(const catalog_state *st, const hw_app_http_req *req, const char *bid_str,
                              hw_app_http_resp *resp) {
	int64_t badge_id = 0;
	if (parse_i64(bid_str, &badge_id) != 0 || badge_id <= 0) return resp_err(resp, 400, "invalid badgeId");
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_CATALOG_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	if (!st->pg->ops || !st->pg->ops->acquire_conn || !st->pg->ops->exec_params_conn || !st->pg->ops->release_conn) {
		return resp_err(resp, 503, "postgres transactional pool unavailable");
	}
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	int64_t target_aid = 0;
	if (json_get_i64((const char *)req->body, req->body_len, "accountId", &target_aid) != 1 || target_aid <= 0) {
		return resp_err(resp, 400, "accountId must be positive");
	}

	void *conn = st->pg->ops->acquire_conn(st->pg->impl);
	if (!conn) return resp_err(resp, 503, "postgres connection pool busy");

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec_conn(st->pg, conn, "BEGIN", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		st->pg->ops->release_conn(st->pg->impl, conn);
		return resp_err(resp, 500, "failed to begin transaction");
	}
	pg_result_free(&res);

	char bid_s[32], taid_s[32];
	snprintf(bid_s, sizeof(bid_s), "%" PRId64, badge_id);
	snprintf(taid_s, sizeof(taid_s), "%" PRId64, target_aid);
	const char *p_b[1] = {bid_s};
	if (pg_exec_conn(st->pg, conn,
	                 "SELECT author_account_id::text, awarded_count::text FROM roblox_catalog_badges "
	                 "WHERE badge_id = $1::bigint FOR UPDATE",
	                 1, p_b, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "badge lookup failed");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 404, "badge not found");
	}
	int64_t author_id = 0, awarded_cnt = 0;
	if (res.rows[0].cols[0]) (void)parse_i64(res.rows[0].cols[0], &author_id);
	if (res.rows[0].cols[1]) (void)parse_i64(res.rows[0].cols[1], &awarded_cnt);
	pg_result_free(&res);

	if (author_id != sess.account_id && !sess.is_admin) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 403, "not authorized to award this badge");
	}

	const char *p_aw[2] = {bid_s, taid_s};
	if (pg_exec_conn(st->pg, conn,
	                 "INSERT INTO roblox_catalog_badge_awards (badge_id, account_id) "
	                 "VALUES ($1::bigint, $2::bigint) ON CONFLICT (badge_id, account_id) DO NOTHING "
	                 "RETURNING badge_id::text",
	                 2, p_aw, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to record badge award");
	}
	int newly_awarded = (res.row_count > 0);
	pg_result_free(&res);

	if (newly_awarded) {
		if (pg_exec_conn(st->pg, conn,
		                 "UPDATE roblox_catalog_badges SET awarded_count = awarded_count + 1 "
		                 "WHERE badge_id = $1::bigint RETURNING awarded_count::text",
		                 1, p_b, &res) != 0 ||
		    res.row_count == 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 500, "failed to increment badge count");
		}
		if (res.rows[0].cols[0]) (void)parse_i64(res.rows[0].cols[0], &awarded_cnt);
		pg_result_free(&res);
	}

	if (pg_exec_conn(st->pg, conn, "COMMIT", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to commit badge award");
	}
	pg_result_free(&res);
	st->pg->ops->release_conn(st->pg->impl, conn);

	char out[160];
	snprintf(out, sizeof(out),
	         "{\"badgeId\":%" PRId64 ",\"accountId\":%" PRId64 ",\"awarded\":%s,\"awardedCount\":%" PRId64 "}",
	         badge_id, target_aid, newly_awarded ? "true" : "false", awarded_cnt);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// GET /roblox/catalog/entries/<id>/recommendations?limit=10
static int handle_recommendations(const catalog_state *st, const hw_app_http_req *req, const char *id_str,
                                  hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) return resp_err(resp, 400, "invalid placeId");
	int limit = 10;
	if (parse_limit(req->query, &limit) != 0) return resp_err(resp, 400, "invalid limit");

	char pid_s[32], lim_s[16];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	snprintf(lim_s, sizeof(lim_s), "%d", limit);
	const char *params[2] = {pid_s, lim_s};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql =
	    "SELECT " SELECT_ENTRY_COLS " FROM roblox_catalog_entries e "
	    "WHERE e.is_published = TRUE AND e.place_id <> $1::bigint "
	    "ORDER BY (e.genre = COALESCE((SELECT genre FROM roblox_catalog_entries WHERE place_id = $1::bigint), 'all')) DESC, " LOCAL_WEIGHT_EXPR
	    " DESC, e.popularity_score DESC, e.curated_rank DESC, e.place_id ASC LIMIT $2::int";
	if (pg_exec(st->pg, sql, 2, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "recommendations query failed");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"games\":[") != 0) goto fail;
	for (size_t i = 0; i < res.row_count; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (append_entry_json(&b, st, &res.rows[i]) != 0) goto fail;
	}
	if (buf_puts(&b, "]}") != 0) goto fail;
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
fail:
	pg_result_free(&res);
	hw_buf_free(&b);
	return -1;
}

// POST /roblox/thumbnails/batch (compatible with thumbnails.roblox.com/v1/batch)
// Accepts JSON array of `{requestId, targetId, type, size}` (up to 64 items) and resolves local thumbnails.
static int handle_thumbnails_batch(const catalog_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_CATALOG_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	const char *body = (const char *)req->body;
	const char *end = body + req->body_len;
	const char *p = skip_ws(body, end);
	if (p >= end || *p != '[') return resp_err(resp, 400, "body must be a JSON array");
	p++;

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"data\":[") != 0) {
		hw_buf_free(&b);
		return -1;
	}

	size_t count = 0;
	for (;;) {
		p = skip_ws(p, end);
		if (p >= end) {
			hw_buf_free(&b);
			return resp_err(resp, 400, "unterminated array");
		}
		if (*p == ']') break;
		if (*p != '{') {
			hw_buf_free(&b);
			return resp_err(resp, 400, "array element must be object");
		}
		const char *obj_end = skip_json_value(p, end);
		if (!obj_end) {
			hw_buf_free(&b);
			return resp_err(resp, 400, "malformed object in batch");
		}
		if (count >= 64) {
			hw_buf_free(&b);
			return resp_err(resp, 400, "batch exceeds max 64 items");
		}

		size_t obj_len = (size_t)(obj_end - p);
		char req_id[128] = "";
		char type[40] = "GameIcon";
		int64_t target_id = 0;
		(void)json_get_string(p, obj_len, "requestId", req_id, sizeof(req_id));
		(void)json_get_string(p, obj_len, "type", type, sizeof(type));
		if (json_get_i64(p, obj_len, "targetId", &target_id) != 1 || target_id <= 0) {
			hw_buf_free(&b);
			return resp_err(resp, 400, "targetId must be positive");
		}

		char image_url[520] = "";
		if (strcmp(type, "GameIcon") == 0 || strcmp(type, "GameThumbnail") == 0 || strcmp(type, "PlaceIcon") == 0) {
			char tid_s[32];
			snprintf(tid_s, sizeof(tid_s), "%" PRId64, target_id);
			const char *qp[1] = {tid_s};
			hw_app_pg_result res;
			memset(&res, 0, sizeof(res));
			if (pg_exec(st->pg, "SELECT thumbnail_url FROM roblox_catalog_entries WHERE place_id = $1::bigint", 1, qp,
			            &res) == 0 &&
			    res.row_count > 0 && res.rows[0].cols[0] && res.rows[0].cols[0][0]) {
				snprintf(image_url, sizeof(image_url), "%s", res.rows[0].cols[0]);
			}
			pg_result_free(&res);
			if (!image_url[0]) {
				snprintf(image_url, sizeof(image_url), "/rbx/thumb/v1/gameicons/%" PRId64 ".png", target_id);
			}
		} else if (strcmp(type, "AvatarHeadShot") == 0 || strcmp(type, "Avatar") == 0) {
			snprintf(image_url, sizeof(image_url), "/rbx/thumb/v1/users/avatar-headshot?userIds=%" PRId64, target_id);
		} else {
			snprintf(image_url, sizeof(image_url), "/rbx/thumb/v1/assets/%" PRId64 ".png", target_id);
		}

		if (count > 0 && buf_putc(&b, ',') != 0) {
			hw_buf_free(&b);
			return -1;
		}
		char tid_buf[32];
		snprintf(tid_buf, sizeof(tid_buf), "%" PRId64, target_id);
		if (buf_puts(&b, "{\"requestId\":") != 0 || buf_json_str(&b, req_id) != 0 ||
		    buf_puts(&b, ",\"errorCode\":0,\"errorMessage\":\"\",\"targetId\":") != 0 || buf_puts(&b, tid_buf) != 0 ||
		    buf_puts(&b, ",\"state\":\"Completed\",\"imageUrl\":") != 0 || buf_json_str(&b, image_url) != 0 ||
		    buf_puts(&b, ",\"version\":\"TN3\"}") != 0) {
			hw_buf_free(&b);
			return -1;
		}
		count++;

		p = skip_ws(obj_end, end);
		if (p < end && *p == ',') {
			p++;
			continue;
		}
		if (p < end && *p == ']') break;
		hw_buf_free(&b);
		return resp_err(resp, 400, "expected ',' or ']' in batch");
	}

	if (buf_puts(&b, "]}") != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// ---- Wave-3: Home Omni-Recommendation, Unpublish/Publish, Pass/Product/Badge Management ------

static int append_entries_shelf(hw_buf *b, const catalog_state *st, const char *sql, int nparams,
                                const char *const *params) {
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, sql, nparams, params, &res) != 0) {
		pg_result_free(&res);
		return -1;
	}
	if (buf_putc(b, '[') != 0) {
		pg_result_free(&res);
		return -1;
	}
	for (size_t i = 0; i < res.row_count; i++) {
		if (i > 0 && buf_putc(b, ',') != 0) {
			pg_result_free(&res);
			return -1;
		}
		if (append_entry_json(b, st, &res.rows[i]) != 0) {
			pg_result_free(&res);
			return -1;
		}
	}
	pg_result_free(&res);
	return buf_putc(b, ']');
}

// GET /roblox/catalog/home?limit=12 (omni-recommendation feed: recommended, topPlaying, topRated, continue, favorites)
static int handle_home_feed(const catalog_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int limit = 12;
	if (parse_limit(req->query, &limit) != 0) return resp_err(resp, 400, "invalid limit");
	if (limit > 30) limit = 30;
	char lim_s[16];
	snprintf(lim_s, sizeof(lim_s), "%d", limit);
	const char *p_lim[1] = {lim_s};

	// Optional session lookup (public home feed still renders when unauthenticated).
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	hw_roblox_session_lookup_fn fn = g_catalog_session_lookup ? g_catalog_session_lookup
	                                                          : hw_roblox_market_default_session_lookup;
	char serr[128] = "";
	int authed = (fn(req, st->pg, &sess, serr, sizeof(serr)) == 1);

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"sorts\":[") != 0) goto fail;

	// Shelf 1: Recommended For You (real on-site interactions weighted above scraped baseline)
	if (buf_puts(&b, "{\"topicId\":\"recommended\",\"topic\":\"Recommended For You\",\"entries\":") != 0 ||
	    append_entries_shelf(&b, st,
	                         "SELECT " SELECT_ENTRY_COLS
	                         " FROM roblox_catalog_entries e WHERE e.is_published = TRUE AND e.asset_type = 'place' "
	                         "ORDER BY " LOCAL_WEIGHT_EXPR
	                         " DESC, e.curated_rank DESC, e.popularity_score DESC, e.place_id ASC LIMIT $1::int",
	                         1, p_lim) != 0 ||
	    buf_putc(&b, '}') != 0) {
		goto fail;
	}

	// Shelf 2: Top Playing Now (live players, then real on-site weighted score)
	if (buf_puts(&b, ",{\"topicId\":\"top_playing\",\"topic\":\"Top Playing Now\",\"entries\":") != 0 ||
	    append_entries_shelf(&b, st,
	                         "SELECT " SELECT_ENTRY_COLS
	                         " FROM roblox_catalog_entries e WHERE e.is_published = TRUE AND e.asset_type = 'place' "
	                         "ORDER BY e.active_players DESC, " LOCAL_WEIGHT_EXPR
	                         " DESC, e.popularity_score DESC, e.updated_at DESC, e.place_id ASC LIMIT $1::int",
	                         1, p_lim) != 0 ||
	    buf_putc(&b, '}') != 0) {
		goto fail;
	}

	// Shelf 3: Top Rated (real local votes first)
	if (buf_puts(&b, ",{\"topicId\":\"top_rated\",\"topic\":\"Top Rated\",\"entries\":") != 0 ||
	    append_entries_shelf(
	        &b, st,
	        "SELECT " SELECT_ENTRY_COLS
	        " FROM roblox_catalog_entries e WHERE e.is_published = TRUE AND e.asset_type = 'place' "
	        "ORDER BY (e.local_upvotes - e.local_downvotes) DESC, e.local_upvotes DESC, " LOCAL_WEIGHT_EXPR
	        " DESC, (e.upvotes - e.downvotes) DESC, e.place_id ASC LIMIT $1::int",
	        1, p_lim) != 0 ||
	    buf_putc(&b, '}') != 0) {
		goto fail;
	}

	// Shelf 4: Recently Updated (Continue / Fresh)
	if (buf_puts(&b, ",{\"topicId\":\"continue\",\"topic\":\"Continue\",\"entries\":") != 0 ||
	    append_entries_shelf(&b, st,
	                         "SELECT " SELECT_ENTRY_COLS " FROM roblox_catalog_entries e WHERE e.is_published = TRUE "
	                         "ORDER BY e.updated_at DESC, e.place_id ASC LIMIT $1::int",
	                         1, p_lim) != 0 ||
	    buf_putc(&b, '}') != 0) {
		goto fail;
	}

	// Shelf 5: Favorites (only populated when authenticated)
	if (authed) {
		char aid_s[32];
		snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
		const char *p_fav[2] = {aid_s, lim_s};
		if (buf_puts(&b, ",{\"topicId\":\"favorites\",\"topic\":\"Favorites\",\"entries\":") != 0 ||
		    append_entries_shelf(&b, st,
		                         "SELECT " SELECT_ENTRY_COLS " FROM roblox_catalog_favorites f "
		                         "JOIN roblox_catalog_entries e ON e.place_id = f.place_id "
		                         "WHERE f.account_id = $1::bigint AND e.is_published = TRUE "
		                         "ORDER BY f.created_at DESC, f.place_id ASC LIMIT $2::int",
		                         2, p_fav) != 0 ||
		    buf_putc(&b, '}') != 0) {
			goto fail;
		}
	}

	if (buf_puts(&b, "]}") != 0) goto fail;
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
fail:
	hw_buf_free(&b);
	return resp_err(resp, 500, "home feed query failed");
}

// POST /roblox/catalog/entries/<id>/unpublish or /publish (authenticated owner/admin)
static int handle_set_published(const catalog_state *st, const hw_app_http_req *req, const char *id_str, int publish,
                                hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) return resp_err(resp, 400, "invalid placeId");
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;
	int own_rc = check_entry_owner(st, place_id, &sess, resp);
	if (own_rc != 0) return own_rc;

	char pid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	const char *params[2] = {publish ? "true" : "false", pid_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "WITH updated AS ("
	                  "UPDATE roblox_catalog_entries SET is_published = $1::bool, updated_at = NOW() "
	                  "WHERE place_id = $2::bigint RETURNING *"
	                  ") SELECT " SELECT_ENTRY_COLS " FROM updated e";
	if (pg_exec(st->pg, sql, 2, params, &res) != 0 || res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to update publish status");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (append_entry_json(&b, st, &res.rows[0]) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// PATCH /roblox/catalog/passes/<id>, DELETE /roblox/catalog/passes/<id>
static int handle_manage_pass(const catalog_state *st, const hw_app_http_req *req, const char *id_str, int is_delete,
                              hw_app_http_resp *resp) {
	int64_t pass_id = 0;
	if (parse_i64(id_str, &pass_id) != 0 || pass_id <= 0) return resp_err(resp, 400, "invalid passId");
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char id_s[32], aid_s[32];
	snprintf(id_s, sizeof(id_s), "%" PRId64, pass_id);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);

	if (is_delete) {
		const char *p[3] = {id_s, aid_s, sess.is_admin ? "true" : "false"};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (pg_exec(st->pg,
		            "DELETE FROM roblox_catalog_passes WHERE pass_id = $1::bigint "
		            "AND (author_account_id = $2::bigint OR $3::bool) RETURNING pass_id::text",
		            3, p, &res) != 0) {
			pg_result_free(&res);
			return resp_err(resp, 500, "delete pass failed");
		}
		if (res.row_count == 0) {
			pg_result_free(&res);
			return resp_err(resp, 404, "pass not found or not owned");
		}
		pg_result_free(&res);
		char out[64];
		snprintf(out, sizeof(out), "{\"deleted\":true,\"passId\":%" PRId64 "}", pass_id);
		hw_app_http_resp_set_json(resp, 200, out);
		return 1;
	}

	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_CATALOG_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	const char *body = (const char *)req->body;
	char name[128] = "", desc[1024] = "", icon[520] = "", pr_s[32] = "";
	int64_t price = 0;
	int is_for_sale = 1;
	int h_name = json_get_string(body, req->body_len, "name", name, sizeof(name));
	int h_desc = json_get_string(body, req->body_len, "description", desc, sizeof(desc));
	int h_icon = json_get_string(body, req->body_len, "iconUrl", icon, sizeof(icon));
	int h_price = json_get_i64(body, req->body_len, "priceUnits", &price);
	int h_sale = json_get_bool(body, req->body_len, "isForSale", &is_for_sale);
	if (h_name < 0 || h_desc < 0 || h_icon < 0 || (h_icon == 1 && !valid_thumbnail(icon)) || h_price < 0 ||
	    (h_price == 1 && (price < 0 || price > 1000000000LL)) || h_sale < 0) {
		return resp_err(resp, 400, "invalid pass update fields");
	}
	if (!h_name && !h_desc && !h_icon && !h_price && !h_sale) return resp_err(resp, 400, "no updatable fields");
	snprintf(pr_s, sizeof(pr_s), "%" PRId64, price);

	const char *params[8] = {
	    id_s,
	    aid_s,
	    sess.is_admin ? "true" : "false",
	    h_name ? name : NULL,
	    h_desc ? desc : NULL,
	    h_icon ? icon : NULL,
	    h_price ? pr_s : NULL,
	    h_sale ? (is_for_sale ? "true" : "false") : NULL,
	};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql =
	    "UPDATE roblox_catalog_passes SET name = COALESCE($4, name), description = COALESCE($5, description), "
	    "icon_url = COALESCE($6, icon_url), price_units = COALESCE($7::bigint, price_units), "
	    "is_for_sale = COALESCE($8::bool, is_for_sale), updated_at = NOW() "
	    "WHERE pass_id = $1::bigint AND (author_account_id = $2::bigint OR $3::bool) "
	    "RETURNING pass_id::text, place_id::text, name, description, icon_url, price_units::text, is_for_sale::text";
	if (pg_exec(st->pg, sql, 8, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "update pass failed");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "pass not found or not owned");
	}
	const hw_app_pg_row *r = &res.rows[0];
	int fs = (r->cols[6] && (r->cols[6][0] == 't' || r->cols[6][0] == '1'));
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"passId\":") != 0 || buf_puts(&b, r->cols[0] ? r->cols[0] : "0") != 0 ||
	    buf_puts(&b, ",\"placeId\":") != 0 || buf_puts(&b, r->cols[1] ? r->cols[1] : "0") != 0 ||
	    buf_puts(&b, ",\"name\":") != 0 || buf_json_str(&b, r->cols[2] ? r->cols[2] : "") != 0 ||
	    buf_puts(&b, ",\"description\":") != 0 || buf_json_str(&b, r->cols[3] ? r->cols[3] : "") != 0 ||
	    buf_puts(&b, ",\"iconUrl\":") != 0 || buf_json_str(&b, r->cols[4] ? r->cols[4] : "") != 0 ||
	    buf_puts(&b, ",\"priceUnits\":") != 0 || buf_puts(&b, r->cols[5] ? r->cols[5] : "0") != 0 ||
	    buf_puts(&b, ",\"isForSale\":") != 0 || buf_puts(&b, fs ? "true" : "false") != 0 || buf_putc(&b, '}') != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// PATCH /roblox/catalog/dev-products/<id>, DELETE /roblox/catalog/dev-products/<id>
static int handle_manage_dev_product(const catalog_state *st, const hw_app_http_req *req, const char *id_str,
                                     int is_delete, hw_app_http_resp *resp) {
	int64_t prod_id = 0;
	if (parse_i64(id_str, &prod_id) != 0 || prod_id <= 0) return resp_err(resp, 400, "invalid productId");
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char id_s[32], aid_s[32];
	snprintf(id_s, sizeof(id_s), "%" PRId64, prod_id);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);

	if (is_delete) {
		const char *p[3] = {id_s, aid_s, sess.is_admin ? "true" : "false"};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (pg_exec(st->pg,
		            "DELETE FROM roblox_catalog_dev_products WHERE product_id = $1::bigint "
		            "AND (author_account_id = $2::bigint OR $3::bool) RETURNING product_id::text",
		            3, p, &res) != 0) {
			pg_result_free(&res);
			return resp_err(resp, 500, "delete dev product failed");
		}
		if (res.row_count == 0) {
			pg_result_free(&res);
			return resp_err(resp, 404, "dev product not found or not owned");
		}
		pg_result_free(&res);
		char out[64];
		snprintf(out, sizeof(out), "{\"deleted\":true,\"productId\":%" PRId64 "}", prod_id);
		hw_app_http_resp_set_json(resp, 200, out);
		return 1;
	}

	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_CATALOG_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	const char *body = (const char *)req->body;
	char name[128] = "", desc[1024] = "", icon[520] = "", pr_s[32] = "";
	int64_t price = 0;
	int is_for_sale = 1;
	int h_name = json_get_string(body, req->body_len, "name", name, sizeof(name));
	int h_desc = json_get_string(body, req->body_len, "description", desc, sizeof(desc));
	int h_icon = json_get_string(body, req->body_len, "iconUrl", icon, sizeof(icon));
	int h_price = json_get_i64(body, req->body_len, "priceUnits", &price);
	int h_sale = json_get_bool(body, req->body_len, "isForSale", &is_for_sale);
	if (h_name < 0 || h_desc < 0 || h_icon < 0 || (h_icon == 1 && !valid_thumbnail(icon)) || h_price < 0 ||
	    (h_price == 1 && (price <= 0 || price > 1000000000LL)) || h_sale < 0) {
		return resp_err(resp, 400, "invalid dev product update fields");
	}
	if (!h_name && !h_desc && !h_icon && !h_price && !h_sale) return resp_err(resp, 400, "no updatable fields");
	snprintf(pr_s, sizeof(pr_s), "%" PRId64, price);

	const char *params[8] = {
	    id_s,
	    aid_s,
	    sess.is_admin ? "true" : "false",
	    h_name ? name : NULL,
	    h_desc ? desc : NULL,
	    h_icon ? icon : NULL,
	    h_price ? pr_s : NULL,
	    h_sale ? (is_for_sale ? "true" : "false") : NULL,
	};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql =
	    "UPDATE roblox_catalog_dev_products SET name = COALESCE($4, name), description = COALESCE($5, description), "
	    "icon_url = COALESCE($6, icon_url), price_units = COALESCE($7::bigint, price_units), "
	    "is_for_sale = COALESCE($8::bool, is_for_sale), updated_at = NOW() "
	    "WHERE product_id = $1::bigint AND (author_account_id = $2::bigint OR $3::bool) "
	    "RETURNING product_id::text, place_id::text, name, description, icon_url, price_units::text, is_for_sale::text";
	if (pg_exec(st->pg, sql, 8, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "update dev product failed");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "dev product not found or not owned");
	}
	const hw_app_pg_row *r = &res.rows[0];
	int fs = (r->cols[6] && (r->cols[6][0] == 't' || r->cols[6][0] == '1'));
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"productId\":") != 0 || buf_puts(&b, r->cols[0] ? r->cols[0] : "0") != 0 ||
	    buf_puts(&b, ",\"placeId\":") != 0 || buf_puts(&b, r->cols[1] ? r->cols[1] : "0") != 0 ||
	    buf_puts(&b, ",\"name\":") != 0 || buf_json_str(&b, r->cols[2] ? r->cols[2] : "") != 0 ||
	    buf_puts(&b, ",\"description\":") != 0 || buf_json_str(&b, r->cols[3] ? r->cols[3] : "") != 0 ||
	    buf_puts(&b, ",\"iconUrl\":") != 0 || buf_json_str(&b, r->cols[4] ? r->cols[4] : "") != 0 ||
	    buf_puts(&b, ",\"priceUnits\":") != 0 || buf_puts(&b, r->cols[5] ? r->cols[5] : "0") != 0 ||
	    buf_puts(&b, ",\"isForSale\":") != 0 || buf_puts(&b, fs ? "true" : "false") != 0 || buf_putc(&b, '}') != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// PATCH /roblox/catalog/badges/<id>, DELETE /roblox/catalog/badges/<id>
static int handle_manage_badge(const catalog_state *st, const hw_app_http_req *req, const char *id_str, int is_delete,
                               hw_app_http_resp *resp) {
	int64_t badge_id = 0;
	if (parse_i64(id_str, &badge_id) != 0 || badge_id <= 0) return resp_err(resp, 400, "invalid badgeId");
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char id_s[32], aid_s[32];
	snprintf(id_s, sizeof(id_s), "%" PRId64, badge_id);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);

	if (is_delete) {
		const char *p[3] = {id_s, aid_s, sess.is_admin ? "true" : "false"};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (pg_exec(st->pg,
		            "DELETE FROM roblox_catalog_badges WHERE badge_id = $1::bigint "
		            "AND (author_account_id = $2::bigint OR $3::bool) RETURNING badge_id::text",
		            3, p, &res) != 0) {
			pg_result_free(&res);
			return resp_err(resp, 500, "delete badge failed");
		}
		if (res.row_count == 0) {
			pg_result_free(&res);
			return resp_err(resp, 404, "badge not found or not owned");
		}
		pg_result_free(&res);
		char out[64];
		snprintf(out, sizeof(out), "{\"deleted\":true,\"badgeId\":%" PRId64 "}", badge_id);
		hw_app_http_resp_set_json(resp, 200, out);
		return 1;
	}

	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_CATALOG_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	const char *body = (const char *)req->body;
	char name[128] = "", desc[1024] = "", icon[520] = "";
	int enabled = 1;
	int h_name = json_get_string(body, req->body_len, "name", name, sizeof(name));
	int h_desc = json_get_string(body, req->body_len, "description", desc, sizeof(desc));
	int h_icon = json_get_string(body, req->body_len, "iconUrl", icon, sizeof(icon));
	int h_en = json_get_bool(body, req->body_len, "enabled", &enabled);
	if (h_name < 0 || h_desc < 0 || h_icon < 0 || (h_icon == 1 && !valid_thumbnail(icon)) || h_en < 0) {
		return resp_err(resp, 400, "invalid badge update fields");
	}
	if (!h_name && !h_desc && !h_icon && !h_en) return resp_err(resp, 400, "no updatable fields");

	const char *params[7] = {
	    id_s,
	    aid_s,
	    sess.is_admin ? "true" : "false",
	    h_name ? name : NULL,
	    h_desc ? desc : NULL,
	    h_icon ? icon : NULL,
	    h_en ? (enabled ? "true" : "false") : NULL,
	};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql =
	    "UPDATE roblox_catalog_badges SET name = COALESCE($4, name), description = COALESCE($5, description), "
	    "icon_url = COALESCE($6, icon_url), enabled = COALESCE($7::bool, enabled), updated_at = NOW() "
	    "WHERE badge_id = $1::bigint AND (author_account_id = $2::bigint OR $3::bool) "
	    "RETURNING badge_id::text, place_id::text, name, description, icon_url, enabled::text, awarded_count::text";
	if (pg_exec(st->pg, sql, 7, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "update badge failed");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "badge not found or not owned");
	}
	const hw_app_pg_row *r = &res.rows[0];
	int en = (r->cols[5] && (r->cols[5][0] == 't' || r->cols[5][0] == '1'));
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"id\":") != 0 || buf_puts(&b, r->cols[0] ? r->cols[0] : "0") != 0 ||
	    buf_puts(&b, ",\"placeId\":") != 0 || buf_puts(&b, r->cols[1] ? r->cols[1] : "0") != 0 ||
	    buf_puts(&b, ",\"name\":") != 0 || buf_json_str(&b, r->cols[2] ? r->cols[2] : "") != 0 ||
	    buf_puts(&b, ",\"description\":") != 0 || buf_json_str(&b, r->cols[3] ? r->cols[3] : "") != 0 ||
	    buf_puts(&b, ",\"iconUrl\":") != 0 || buf_json_str(&b, r->cols[4] ? r->cols[4] : "") != 0 ||
	    buf_puts(&b, ",\"enabled\":") != 0 || buf_puts(&b, en ? "true" : "false") != 0 ||
	    buf_puts(&b, ",\"statistics\":{\"awardedCount\":") != 0 || buf_puts(&b, r->cols[6] ? r->cols[6] : "0") != 0 ||
	    buf_puts(&b, "}}") != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// ---- Wave-4: Experience Follow, Virtual Events & Live Presence Sync ---------------------------

int hw_roblox_catalog_sync_presence(hw_app_pg_pool *pg, int64_t place_id, int active_players, int active_rooms) {
	if (!pg || place_id <= 0) return -1;
	if (active_players < 0) active_players = 0;
	if (active_rooms < 0) active_rooms = 0;
	char pid_s[32], ap_s[16], ar_s[16];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	snprintf(ap_s, sizeof(ap_s), "%d", active_players);
	snprintf(ar_s, sizeof(ar_s), "%d", active_rooms);
	const char *params[3] = {ap_s, ar_s, pid_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	int rc = pg_exec(pg,
	                 "UPDATE roblox_catalog_entries SET active_players = $1::int, active_rooms = $2::int "
	                 "WHERE place_id = $3::bigint",
	                 3, params, &res);
	pg_result_free(&res);
	return rc == 0 ? 0 : -1;
}

// POST /roblox/catalog/entries/<id>/presence (updates activePlayers and activeRooms from rcc_rooms)
static int handle_sync_presence(const catalog_state *st, const hw_app_http_req *req, const char *id_str,
                                hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) return resp_err(resp, 400, "invalid placeId");
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_CATALOG_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	int64_t active_players = 0, active_rooms = 0;
	const char *body = (const char *)req->body;
	if (json_get_i64(body, req->body_len, "activePlayers", &active_players) != 1 || active_players < 0 ||
	    active_players > 1000000) {
		return resp_err(resp, 400, "activePlayers must be between 0 and 1000000");
	}
	if (json_get_i64(body, req->body_len, "activeRooms", &active_rooms) != 1 || active_rooms < 0 ||
	    active_rooms > 100000) {
		return resp_err(resp, 400, "activeRooms must be between 0 and 100000");
	}

	char pid_s[32], ap_s[16], ar_s[16];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	snprintf(ap_s, sizeof(ap_s), "%" PRId64, active_players);
	snprintf(ar_s, sizeof(ar_s), "%" PRId64, active_rooms);
	const char *params[3] = {ap_s, ar_s, pid_s};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg,
	            "UPDATE roblox_catalog_entries SET active_players = $1::int, active_rooms = $2::int "
	            "WHERE place_id = $3::bigint RETURNING active_players::text, active_rooms::text",
	            3, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "presence sync failed");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "catalog entry not found");
	}
	char out[128];
	snprintf(out, sizeof(out), "{\"placeId\":%" PRId64 ",\"activePlayers\":%s,\"activeRooms\":%s}", place_id,
	         res.rows[0].cols[0] ? res.rows[0].cols[0] : "0", res.rows[0].cols[1] ? res.rows[0].cols[1] : "0");
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// POST/DELETE /roblox/catalog/entries/<id>/follow (authenticated idempotent follow toggle)
static int handle_follow_entry(const catalog_state *st, const hw_app_http_req *req, const char *id_str, int add,
                               hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) return resp_err(resp, 400, "invalid placeId");
	if (!st->pg->ops || !st->pg->ops->acquire_conn || !st->pg->ops->exec_params_conn || !st->pg->ops->release_conn) {
		return resp_err(resp, 503, "postgres transactional pool unavailable");
	}
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	void *conn = st->pg->ops->acquire_conn(st->pg->impl);
	if (!conn) return resp_err(resp, 503, "postgres connection pool busy");

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec_conn(st->pg, conn, "BEGIN", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		st->pg->ops->release_conn(st->pg->impl, conn);
		return resp_err(resp, 500, "failed to begin transaction");
	}
	pg_result_free(&res);

	char pid_s[32], aid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *p_pid[1] = {pid_s};
	if (pg_exec_conn(st->pg, conn,
	                 "SELECT followers_count::text, local_followers::text FROM roblox_catalog_entries "
	                 "WHERE place_id = $1::bigint AND is_published = TRUE FOR UPDATE",
	                 1, p_pid, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to lock catalog entry");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 404, "catalog entry not found");
	}
	int64_t fcount = 0, local_followers = 0;
	if (res.rows[0].cols[0]) (void)parse_i64(res.rows[0].cols[0], &fcount);
	if (res.rows[0].cols[1]) (void)parse_i64(res.rows[0].cols[1], &local_followers);
	pg_result_free(&res);

	const char *p_pa[2] = {pid_s, aid_s};
	int changed = 0;
	if (add) {
		if (pg_exec_conn(st->pg, conn,
		                 "INSERT INTO roblox_catalog_followers (place_id, account_id) "
		                 "VALUES ($1::bigint, $2::bigint) ON CONFLICT (place_id, account_id) DO NOTHING "
		                 "RETURNING place_id::text",
		                 2, p_pa, &res) != 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 500, "failed to add follow");
		}
		changed = (res.row_count > 0);
		pg_result_free(&res);
	} else {
		if (pg_exec_conn(st->pg, conn,
		                 "DELETE FROM roblox_catalog_followers "
		                 "WHERE place_id = $1::bigint AND account_id = $2::bigint RETURNING place_id::text",
		                 2, p_pa, &res) != 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 500, "failed to remove follow");
		}
		changed = (res.row_count > 0);
		pg_result_free(&res);
	}

	if (changed) {
		const char *upd_sql =
		    add ? "UPDATE roblox_catalog_entries SET "
		          "followers_count = followers_count + 1, "
		          "local_followers = (SELECT COUNT(*) FROM roblox_catalog_followers WHERE place_id = $1::bigint) "
		          "WHERE place_id = $1::bigint RETURNING followers_count::text, local_followers::text"
		        : "UPDATE roblox_catalog_entries SET "
		          "followers_count = GREATEST(0, followers_count - 1), "
		          "local_followers = (SELECT COUNT(*) FROM roblox_catalog_followers WHERE place_id = $1::bigint) "
		          "WHERE place_id = $1::bigint RETURNING followers_count::text, local_followers::text";
		if (pg_exec_conn(st->pg, conn, upd_sql, 1, p_pid, &res) != 0 || res.row_count == 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 500, "failed to update followers count");
		}
		if (res.rows[0].cols[0]) (void)parse_i64(res.rows[0].cols[0], &fcount);
		if (res.rows[0].cols[1]) (void)parse_i64(res.rows[0].cols[1], &local_followers);
		pg_result_free(&res);
	}

	if (pg_exec_conn(st->pg, conn, "COMMIT", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to commit follow");
	}
	pg_result_free(&res);
	st->pg->ops->release_conn(st->pg->impl, conn);

	char out[160];
	snprintf(out, sizeof(out),
	         "{\"placeId\":%" PRId64 ",\"following\":%s,\"followersCount\":%" PRId64 ",\"localFollowers\":%" PRId64 "}",
	         place_id, add ? "true" : "false", fcount, local_followers);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// GET /roblox/catalog/entries/<id>/events (compatible with apis.roblox.com/virtual-events/v1)
static int handle_list_events(const catalog_state *st, const char *id_str, hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) return resp_err(resp, 400, "invalid placeId");
	char pid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	const char *p[1] = {pid_s};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql =
	    "SELECT event_id::text, place_id::text, author_account_id::text, title, subtitle, description, "
	    "to_char(starts_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "
	    "to_char(ends_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), event_status, "
	    "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
	    "FROM roblox_catalog_events WHERE place_id = $1::bigint ORDER BY starts_at ASC, event_id ASC LIMIT 50";
	if (pg_exec(st->pg, sql, 1, p, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "events query failed");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"nextPageCursor\":null,\"data\":[") != 0) goto fail;
	for (size_t i = 0; i < res.row_count; i++) {
		const hw_app_pg_row *r = &res.rows[i];
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (buf_puts(&b, "{\"id\":") != 0 || buf_json_str(&b, r->cols[0] ? r->cols[0] : "0") != 0 ||
		    buf_puts(&b, ",\"placeId\":") != 0 || buf_puts(&b, r->cols[1] ? r->cols[1] : "0") != 0 ||
		    buf_puts(&b, ",\"hostAccountId\":") != 0 || buf_puts(&b, r->cols[2] ? r->cols[2] : "0") != 0 ||
		    buf_puts(&b, ",\"title\":") != 0 || buf_json_str(&b, r->cols[3] ? r->cols[3] : "") != 0 ||
		    buf_puts(&b, ",\"subtitle\":") != 0 || buf_json_str(&b, r->cols[4] ? r->cols[4] : "") != 0 ||
		    buf_puts(&b, ",\"description\":") != 0 || buf_json_str(&b, r->cols[5] ? r->cols[5] : "") != 0 ||
		    buf_puts(&b, ",\"eventTime\":{\"startUtc\":") != 0 || buf_json_str(&b, r->cols[6] ? r->cols[6] : "") != 0 ||
		    buf_puts(&b, ",\"endUtc\":") != 0 || buf_json_str(&b, r->cols[7] ? r->cols[7] : "") != 0 ||
		    buf_puts(&b, "},\"eventStatus\":") != 0 || buf_json_str(&b, r->cols[8] ? r->cols[8] : "active") != 0 ||
		    buf_puts(&b, ",\"createdUtc\":") != 0 || buf_json_str(&b, r->cols[9] ? r->cols[9] : "") != 0 ||
		    buf_putc(&b, '}') != 0) {
			goto fail;
		}
	}
	if (buf_puts(&b, "]}") != 0) goto fail;
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
fail:
	pg_result_free(&res);
	hw_buf_free(&b);
	return -1;
}

// POST /roblox/catalog/entries/<id>/events (authenticated owner/admin creates virtual event)
static int handle_create_event(const catalog_state *st, const hw_app_http_req *req, const char *id_str,
                               hw_app_http_resp *resp) {
	int64_t place_id = 0;
	if (parse_i64(id_str, &place_id) != 0 || place_id <= 0) return resp_err(resp, 400, "invalid placeId");
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_CATALOG_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;
	int own_rc = check_entry_owner(st, place_id, &sess, resp);
	if (own_rc != 0) return own_rc;

	const char *body = (const char *)req->body;
	char title[128] = "", subtitle[160] = "", desc[1024] = "";
	char starts_at[48] = "", ends_at[48] = "";
	if (json_get_string(body, req->body_len, "title", title, sizeof(title)) != 1 || !title[0]) {
		return resp_err(resp, 400, "title is required");
	}
	if (json_get_string(body, req->body_len, "subtitle", subtitle, sizeof(subtitle)) < 0) {
		return resp_err(resp, 400, "invalid subtitle");
	}
	if (json_get_string(body, req->body_len, "description", desc, sizeof(desc)) < 0) {
		return resp_err(resp, 400, "invalid description");
	}
	if (json_get_string(body, req->body_len, "startUtc", starts_at, sizeof(starts_at)) != 1 || strlen(starts_at) < 19) {
		return resp_err(resp, 400, "startUtc ISO-8601 timestamp is required");
	}
	if (json_get_string(body, req->body_len, "endUtc", ends_at, sizeof(ends_at)) != 1 || strlen(ends_at) < 19) {
		return resp_err(resp, 400, "endUtc ISO-8601 timestamp is required");
	}

	char pid_s[32], aid_s[32];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *params[7] = {pid_s, aid_s, title, subtitle, desc, starts_at, ends_at};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "INSERT INTO roblox_catalog_events "
	                  "(place_id, author_account_id, title, subtitle, description, starts_at, ends_at) "
	                  "VALUES ($1::bigint, $2::bigint, $3, $4, $5, $6::timestamptz, $7::timestamptz) "
	                  "RETURNING event_id::text, "
	                  "to_char(starts_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "
	                  "to_char(ends_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "
	                  "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')";
	if (pg_exec(st->pg, sql, 7, params, &res) != 0 || res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 400, "failed to create event (check startUtc < endUtc)");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"id\":") != 0 || buf_json_str(&b, res.rows[0].cols[0] ? res.rows[0].cols[0] : "0") != 0 ||
	    buf_puts(&b, ",\"placeId\":") != 0 || buf_puts(&b, pid_s) != 0 || buf_puts(&b, ",\"title\":") != 0 ||
	    buf_json_str(&b, title) != 0 || buf_puts(&b, ",\"subtitle\":") != 0 || buf_json_str(&b, subtitle) != 0 ||
	    buf_puts(&b, ",\"description\":") != 0 || buf_json_str(&b, desc) != 0 ||
	    buf_puts(&b, ",\"eventTime\":{\"startUtc\":") != 0 ||
	    buf_json_str(&b, res.rows[0].cols[1] ? res.rows[0].cols[1] : "") != 0 || buf_puts(&b, ",\"endUtc\":") != 0 ||
	    buf_json_str(&b, res.rows[0].cols[2] ? res.rows[0].cols[2] : "") != 0 ||
	    buf_puts(&b, "},\"eventStatus\":\"active\",\"createdUtc\":") != 0 ||
	    buf_json_str(&b, res.rows[0].cols[3] ? res.rows[0].cols[3] : "") != 0 || buf_putc(&b, '}') != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 201, &b);
	hw_buf_free(&b);
	return rc;
}

// ---- Downloadable clothing & catalog assets ---------------------------------------------------

// GET /roblox/catalog/assets?asset_type=<type>&category=<cat>&q=<text>&limit=<n>&cursor=<c>
static int handle_list_assets(const catalog_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                              int is_head) {
	int limit = HW_ROBLOX_CATALOG_DEFAULT_LIMIT;
	if (parse_limit(req->query, &limit) != 0) {
		return resp_err(resp, 400, "invalid limit parameter");
	}

	char asset_type_buf[36] = "";
	int atf = query_param(req->query, "asset_type", asset_type_buf, sizeof(asset_type_buf));
	if (atf < 0) return resp_err(resp, 400, "invalid asset_type parameter");
	int has_asset_type = (atf == 1 && asset_type_buf[0] != '\0');
	if (has_asset_type) {
		for (char *c = asset_type_buf; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!valid_tag(asset_type_buf)) return resp_err(resp, 400, "invalid asset_type format");
	}

	char cat_buf[36] = "";
	int catf = query_param(req->query, "category", cat_buf, sizeof(cat_buf));
	if (catf < 0) return resp_err(resp, 400, "invalid category parameter");
	int has_cat = (catf == 1 && cat_buf[0] != '\0');
	if (has_cat) {
		for (char *c = cat_buf; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!valid_tag(cat_buf)) return resp_err(resp, 400, "invalid category format");
	}

	char q_buf[HW_ROBLOX_CATALOG_MAX_QUERY_LEN + 2] = "";
	int qf = query_param(req->query, "q", q_buf, sizeof(q_buf));
	if (qf < 0) return resp_err(resp, 400, "invalid q parameter");
	int has_q = (qf == 1 && q_buf[0] != '\0');

	char like_buf[HW_ROBLOX_CATALOG_MAX_QUERY_LEN * 2 + 4];
	if (has_q) {
		size_t lo = 0;
		like_buf[lo++] = '%';
		for (const unsigned char *p = (const unsigned char *)q_buf; *p && lo + 3 < sizeof(like_buf); p++) {
			char ch = (char)tolower(*p);
			if (ch == '%' || ch == '_' || ch == '\\') like_buf[lo++] = '\\';
			like_buf[lo++] = ch;
		}
		like_buf[lo++] = '%';
		like_buf[lo] = '\0';
	}

	char cursor_buf[128] = "";
	int cf = query_param(req->query, "cursor", cursor_buf, sizeof(cursor_buf));
	if (cf < 0) return resp_err(resp, 400, "invalid cursor parameter");
	int has_cursor = (cf == 1 && cursor_buf[0] != '\0');

	char c1[64] = "";
	char c2[64] = "";
	if (has_cursor) {
		// created_at_us_iso|place_id
		char *s1 = strchr(cursor_buf, '|');
		int64_t pid = 0;
		if (!s1) return resp_err(resp, 400, "malformed assets cursor");
		*s1 = '\0';
		size_t ts_len = strlen(cursor_buf);
		if (parse_i64(s1 + 1, &pid) != 0 || pid <= 0 || ts_len < 19 || ts_len > 40) {
			return resp_err(resp, 400, "malformed assets cursor");
		}
		memcpy(c1, cursor_buf, ts_len + 1u);
		snprintf(c2, sizeof(c2), "%" PRId64, pid);
	}

	char limit_str[16];
	snprintf(limit_str, sizeof(limit_str), "%d", limit + 1);

	hw_buf sql_buf;
	hw_buf_init(&sql_buf);
	const char *params[8];
	int nparams = 0;
	char frag[256];

	if (buf_puts(&sql_buf,
	             "SELECT " SELECT_ASSET_COLS
	             " FROM roblox_catalog_entries e WHERE e.is_published = TRUE AND e.asset_type <> 'place'") != 0) {
		hw_buf_free(&sql_buf);
		return -1;
	}

	if (has_asset_type && strcmp(asset_type_buf, "all") != 0 && strcmp(asset_type_buf, "assets") != 0) {
		if (strcmp(asset_type_buf, "clothing") == 0) {
			if (buf_puts(&sql_buf, " AND e.asset_type IN ('shirt', 'pants', 'hat', 'accessory', 'face', 'clothing')") !=
			    0) {
				hw_buf_free(&sql_buf);
				return -1;
			}
		} else {
			int p_at = ++nparams;
			params[p_at - 1] = asset_type_buf;
			snprintf(frag, sizeof(frag), " AND e.asset_type = $%d", p_at);
			if (buf_puts(&sql_buf, frag) != 0) {
				hw_buf_free(&sql_buf);
				return -1;
			}
		}
	}

	if (has_cat && strcmp(cat_buf, "all") != 0 && strcmp(cat_buf, "assets") != 0) {
		if (strcmp(cat_buf, "clothing") == 0) {
			if (buf_puts(&sql_buf, " AND e.asset_type IN ('shirt', 'pants', 'hat', 'accessory', 'face', 'clothing')") !=
			    0) {
				hw_buf_free(&sql_buf);
				return -1;
			}
		} else {
			int p_cat = ++nparams;
			params[p_cat - 1] = cat_buf;
			snprintf(frag, sizeof(frag), " AND (e.asset_type = $%d OR e.genre = $%d)", p_cat, p_cat);
			if (buf_puts(&sql_buf, frag) != 0) {
				hw_buf_free(&sql_buf);
				return -1;
			}
		}
	}

	if (has_q) {
		int p_q = ++nparams;
		params[p_q - 1] = like_buf;
		snprintf(frag, sizeof(frag), " AND lower(e.title) LIKE $%d ESCAPE '\\'", p_q);
		if (buf_puts(&sql_buf, frag) != 0) {
			hw_buf_free(&sql_buf);
			return -1;
		}
	}

	if (has_cursor) {
		int p1 = ++nparams;
		params[p1 - 1] = c1;
		int p2 = ++nparams;
		params[p2 - 1] = c2;
		snprintf(frag, sizeof(frag),
		         " AND (e.created_at < $%d::timestamptz OR (e.created_at = $%d::timestamptz AND e.place_id < "
		         "$%d::bigint))",
		         p1, p1, p2);
		if (buf_puts(&sql_buf, frag) != 0) {
			hw_buf_free(&sql_buf);
			return -1;
		}
	}

	int plim = ++nparams;
	params[plim - 1] = limit_str;
	snprintf(frag, sizeof(frag), " ORDER BY e.created_at DESC, e.place_id DESC LIMIT $%d::int", plim);
	if (buf_puts(&sql_buf, frag) != 0 || buf_putc(&sql_buf, '\0') != 0) {
		hw_buf_free(&sql_buf);
		return -1;
	}

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, (const char *)hw_buf_head(&sql_buf), nparams, params, &res) != 0) {
		HW_WARN("roblox_catalog", "list assets query failed: %s", res.err);
		hw_buf_free(&sql_buf);
		pg_result_free(&res);
		return resp_err(resp, 500, "catalog assets query failed");
	}
	hw_buf_free(&sql_buf);

	int has_more = (res.row_count > (size_t)limit);
	size_t emit = has_more ? (size_t)limit : res.row_count;

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"entries\":[") != 0) goto fail;

	for (size_t i = 0; i < emit; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (append_asset_json(&b, &res.rows[i]) != 0) goto fail;
	}

	if (buf_puts(&b, "],\"hasMore\":") != 0 || buf_puts(&b, has_more ? "true" : "false") != 0 ||
	    buf_puts(&b, ",\"nextCursor\":") != 0) {
		goto fail;
	}
	if (has_more && emit > 0) {
		const hw_app_pg_row *last = &res.rows[emit - 1];
		char next_cur[160];
		snprintf(next_cur, sizeof(next_cur), "%s|%s", last->cols[10] ? last->cols[10] : "",
		         last->cols[11] ? last->cols[11] : "0");
		if (buf_json_str(&b, next_cur) != 0) goto fail;
	} else {
		if (buf_puts(&b, "null") != 0) goto fail;
	}
	if (buf_putc(&b, '}') != 0) goto fail;

	pg_result_free(&res);
	int rc = resp_send_json(resp, 200, &b, is_head);
	hw_buf_free(&b);
	return rc;

fail:
	pg_result_free(&res);
	hw_buf_free(&b);
	return -1;
}

// GET /roblox/catalog/asset-types
static int handle_list_asset_types(const catalog_state *st, hw_app_http_resp *resp, int is_head) {
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "SELECT asset_type, count(*)::text FROM roblox_catalog_entries "
	                  "WHERE is_published = TRUE AND asset_type <> 'place' "
	                  "GROUP BY asset_type ORDER BY count(*) DESC, asset_type ASC";
	if (pg_exec(st->pg, sql, 0, NULL, &res) != 0) {
		HW_WARN("roblox_catalog", "asset-types query failed: %s", res.err);
		pg_result_free(&res);
		return resp_err(resp, 500, "catalog asset-types query failed");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"types\":[") != 0) goto fail;
	for (size_t i = 0; i < res.row_count; i++) {
		const hw_app_pg_row *r = &res.rows[i];
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (buf_puts(&b, "{\"assetType\":") != 0 || buf_json_str(&b, r->cols[0] ? r->cols[0] : "other") != 0 ||
		    buf_puts(&b, ",\"count\":") != 0 || buf_puts(&b, r->cols[1] ? r->cols[1] : "0") != 0 ||
		    buf_putc(&b, '}') != 0) {
			goto fail;
		}
	}
	if (buf_puts(&b, "]}") != 0) goto fail;

	pg_result_free(&res);
	int rc = resp_send_json(resp, 200, &b, is_head);
	hw_buf_free(&b);
	return rc;

fail:
	pg_result_free(&res);
	hw_buf_free(&b);
	return -1;
}

// GET /roblox/catalog/assets/<asset_id>
static int handle_get_asset(const catalog_state *st, const char *id_str, hw_app_http_resp *resp, int is_head) {
	int64_t asset_id = 0;
	if (parse_i64(id_str, &asset_id) != 0 || asset_id <= 0) {
		return resp_err(resp, 400, "invalid assetId");
	}
	char aid_param[32];
	snprintf(aid_param, sizeof(aid_param), "%" PRId64, asset_id);
	const char *params[1] = {aid_param};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "SELECT " SELECT_ASSET_COLS " FROM roblox_catalog_entries e "
	                  "WHERE (e.asset_id = $1::bigint OR e.place_id = $1::bigint) "
	                  "AND e.asset_type <> 'place' AND e.is_published = TRUE LIMIT 1";
	if (pg_exec(st->pg, sql, 1, params, &res) != 0) {
		HW_WARN("roblox_catalog", "get asset failed: %s", res.err);
		pg_result_free(&res);
		return resp_err(resp, 500, "catalog asset lookup failed");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "catalog asset not found");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (append_asset_json(&b, &res.rows[0]) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_send_json(resp, 200, &b, is_head);
	hw_buf_free(&b);
	return rc;
}

// ---- Real Roblox thumbnail fetcher + disk cache, with neutral placeholder fallback ------------

#define THUMB_PNG_MAX_BLOCK  65535u
#define THUMB_MIN_DIM        16u
#define THUMB_MAX_DIM        512u
#define THUMB_DEFAULT_DIM    150u
#define THUMB_CACHE_ROOT     "/var/cache/holywisp"
#define THUMB_CACHE_DIR      "/var/cache/holywisp/thumbs"
#define THUMB_MAX_JSON_BYTES (64u * 1024u)
#define THUMB_MAX_PNG_BYTES  (8u * 1024u * 1024u)

// Runtime dlopen(libcurl) ABI (zero compile-time third-party header dependency).
typedef void cat_curl;
typedef struct cat_curl_slist cat_curl_slist;
typedef size_t (*cat_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	CAT_CURLE_OK = 0,
	CAT_CURLOPT_WRITEDATA = 10001,
	CAT_CURLOPT_URL = 10002,
	CAT_CURLOPT_HTTPHEADER = 10023,
	CAT_CURLOPT_FOLLOWLOCATION = 52,
	CAT_CURLOPT_SSL_VERIFYPEER = 64,
	CAT_CURLOPT_SSL_VERIFYHOST = 81,
	CAT_CURLOPT_NOSIGNAL = 99,
	CAT_CURLOPT_TIMEOUT_MS = 155,
	CAT_CURLOPT_CONNECTTIMEOUT_MS = 156,
	CAT_CURLOPT_WRITEFUNCTION = 20011,
	CAT_CURLINFO_RESPONSE_CODE = 0x200002
};

typedef struct cat_curl_api {
	void *handle;
	int loaded; // 1 = ready, -1 = unavailable
	int (*global_init)(long flags);
	cat_curl *(*easy_init)(void);
	void (*easy_cleanup)(cat_curl *c);
	int (*easy_setopt)(cat_curl *c, int opt, ...);
	int (*easy_perform)(cat_curl *c);
	int (*easy_getinfo)(cat_curl *c, int info, ...);
	cat_curl_slist *(*slist_append)(cat_curl_slist *list, const char *str);
	void (*slist_free_all)(cat_curl_slist *list);
} cat_curl_api;

static cat_curl_api g_cat_curl;
static pthread_once_t g_cat_curl_once = PTHREAD_ONCE_INIT;
static unsigned long g_thumb_tmp_seq = 0;

static void cat_curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_cat_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_SYM(field, sym)                                      \
	do {                                                          \
		void *p_ = hw_sys_dlsym(h, #sym);                         \
		if (!p_) {                                                \
			hw_sys_dlclose(h);                                    \
			g_cat_curl.loaded = -1;                               \
			return;                                               \
		}                                                         \
		memcpy(&g_cat_curl.field, &p_, sizeof(g_cat_curl.field)); \
	} while (0)
	LOAD_SYM(global_init, curl_global_init);
	LOAD_SYM(easy_init, curl_easy_init);
	LOAD_SYM(easy_cleanup, curl_easy_cleanup);
	LOAD_SYM(easy_setopt, curl_easy_setopt);
	LOAD_SYM(easy_perform, curl_easy_perform);
	LOAD_SYM(easy_getinfo, curl_easy_getinfo);
	LOAD_SYM(slist_append, curl_slist_append);
	LOAD_SYM(slist_free_all, curl_slist_free_all);
#undef LOAD_SYM
	g_cat_curl.handle = h;
	(void)g_cat_curl.global_init(3L);
	g_cat_curl.loaded = 1;
}

static int cat_curl_ready(void) {
	pthread_once(&g_cat_curl_once, cat_curl_load_once);
	return g_cat_curl.loaded == 1;
}

typedef struct thumb_fetch_buf {
	hw_buf *buf;
	size_t max_bytes;
	int overflow;
} thumb_fetch_buf;

static size_t thumb_curl_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
	thumb_fetch_buf *fb = userdata;
	if (!fb || !fb->buf || size == 0 || nmemb == 0) return 0;
	if (nmemb > SIZE_MAX / size) {
		fb->overflow = 1;
		return 0;
	}
	size_t total = size * nmemb;
	if (fb->buf->len + total > fb->max_bytes || fb->buf->len + total < fb->buf->len) {
		fb->overflow = 1;
		return 0;
	}
	if (hw_buf_append(fb->buf, ptr, total) != 0) {
		fb->overflow = 1;
		return 0;
	}
	return total;
}

static int thumb_http_get(const char *url, const char *accept_hdr, size_t max_bytes, hw_buf *out, long *out_status) {
	if (out_status) *out_status = 0;
	if (!url || !out || !cat_curl_ready()) return -1;

	cat_curl *eh = g_cat_curl.easy_init();
	if (!eh) return -1;

	cat_curl_slist *hdrs = NULL;
	if (accept_hdr && accept_hdr[0]) {
		char hdr[128];
		snprintf(hdr, sizeof(hdr), "Accept: %s", accept_hdr);
		hdrs = g_cat_curl.slist_append(hdrs, hdr);
	}
	hdrs = g_cat_curl.slist_append(hdrs, "User-Agent: holyWisp-Roblox/1.0");

	thumb_fetch_buf fb = {.buf = out, .max_bytes = max_bytes, .overflow = 0};
	g_cat_curl.easy_setopt(eh, CAT_CURLOPT_URL, url);
	g_cat_curl.easy_setopt(eh, CAT_CURLOPT_HTTPHEADER, hdrs);
	g_cat_curl.easy_setopt(eh, CAT_CURLOPT_WRITEFUNCTION, thumb_curl_write_cb);
	g_cat_curl.easy_setopt(eh, CAT_CURLOPT_WRITEDATA, &fb);
	g_cat_curl.easy_setopt(eh, CAT_CURLOPT_FOLLOWLOCATION, 0L);
	g_cat_curl.easy_setopt(eh, CAT_CURLOPT_NOSIGNAL, 1L);
	g_cat_curl.easy_setopt(eh, CAT_CURLOPT_SSL_VERIFYPEER, 1L);
	g_cat_curl.easy_setopt(eh, CAT_CURLOPT_SSL_VERIFYHOST, 2L);
	g_cat_curl.easy_setopt(eh, CAT_CURLOPT_CONNECTTIMEOUT_MS, 3000L);
	g_cat_curl.easy_setopt(eh, CAT_CURLOPT_TIMEOUT_MS, 6000L);

	int rc = g_cat_curl.easy_perform(eh);
	long status = 0;
	if (rc == CAT_CURLE_OK) {
		g_cat_curl.easy_getinfo(eh, CAT_CURLINFO_RESPONSE_CODE, &status);
	}
	if (out_status) *out_status = status;

	g_cat_curl.slist_free_all(hdrs);
	g_cat_curl.easy_cleanup(eh);

	if (rc != CAT_CURLE_OK || fb.overflow || status != 200) return -1;
	return 0;
}

static int is_valid_rbxcdn_url(const char *url) {
	if (!url || strncmp(url, "https://", 8) != 0) return 0;
	const char *host = url + 8;
	const char *host_end = host;
	while (*host_end && *host_end != '/' && *host_end != '?' && *host_end != '#') {
		unsigned char c = (unsigned char)*host_end;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-')) {
			return 0;
		}
		host_end++;
	}
	size_t hlen = (size_t)(host_end - host);
	static const char SUFFIX[] = ".rbxcdn.com";
	size_t slen = sizeof(SUFFIX) - 1u;
	if (hlen == slen - 1u && strncasecmp(host, "rbxcdn.com", slen - 1u) == 0) {
		return 1;
	}
	if (hlen > slen && strncasecmp(host_end - slen, SUFFIX, slen) == 0 && host[0] != '.') {
		// Reject any control characters in the remainder of the URL.
		for (const char *p = host_end; *p; p++) {
			if ((unsigned char)*p < 0x21u || (unsigned char)*p == 0x7Fu) return 0;
		}
		return 1;
	}
	return 0;
}

static int extract_first_array_obj(const char *arr_s, const char *arr_e, const char **obj_s, const char **obj_e) {
	if (!arr_s || !arr_e || arr_s >= arr_e || *arr_s != '[') return 0;
	const char *p = skip_ws(arr_s + 1, arr_e);
	if (p >= arr_e || *p != '{') return 0;
	const char *oe = skip_json_value(p, arr_e);
	if (!oe) return 0;
	*obj_s = p;
	*obj_e = oe;
	return 1;
}

static int extract_completed_thumb_url(const char *json, size_t len, int is_icon, char *out, size_t out_cap) {
	const char *ds = NULL;
	const char *de = NULL;
	if (json_find_field(json, len, "data", &ds, &de) != 1) return 0;
	const char *os = NULL;
	const char *oe = NULL;
	if (!extract_first_array_obj(ds, de, &os, &oe)) return 0;

	if (!is_icon) {
		// multiget/thumbnails nests the array under data[0].thumbnails[0].
		const char *ts = NULL;
		const char *te = NULL;
		if (json_find_field(os, (size_t)(oe - os), "thumbnails", &ts, &te) != 1) return 0;
		if (!extract_first_array_obj(ts, te, &os, &oe)) return 0;
	}

	size_t olen = (size_t)(oe - os);
	char state[32] = "";
	if (json_get_string(os, olen, "state", state, sizeof(state)) != 1) return 0;
	if (strcmp(state, "Completed") != 0) return 0;
	if (json_get_string(os, olen, "imageUrl", out, out_cap) != 1) return 0;
	return is_valid_rbxcdn_url(out) ? 1 : 0;
}

static int is_valid_png_bytes(const uint8_t *data, size_t len) {
	static const uint8_t png_sig[8] = {0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au};
	return data && len >= 24u && memcmp(data, png_sig, 8u) == 0;
}

static int ensure_thumb_cache_dir(void) {
	struct stat sb;
	if (stat(THUMB_CACHE_ROOT, &sb) != 0) {
		if (mkdir(THUMB_CACHE_ROOT, 0755) != 0 && errno != EEXIST) return -1;
	}
	if (stat(THUMB_CACHE_DIR, &sb) != 0) {
		if (mkdir(THUMB_CACHE_DIR, 0755) != 0 && errno != EEXIST) return -1;
	}
	return 0;
}

static int thumb_cache_read(const char *path, uint8_t **out_data, size_t *out_len) {
	struct stat sb;
	if (stat(path, &sb) != 0 || !S_ISREG(sb.st_mode)) return 0;
	if (sb.st_size < 24 || (uint64_t)sb.st_size > THUMB_MAX_PNG_BYTES) return 0;
	size_t sz = (size_t)sb.st_size;
	if (!out_data) {
		if (out_len) *out_len = sz;
		return 1;
	}
	FILE *f = fopen(path, "rb");
	if (!f) return 0;
	uint8_t *buf = malloc(sz);
	if (!buf) {
		fclose(f);
		return 0;
	}
	size_t n = fread(buf, 1, sz, f);
	fclose(f);
	if (n != sz || !is_valid_png_bytes(buf, n)) {
		free(buf);
		return 0;
	}
	*out_data = buf;
	if (out_len) *out_len = n;
	return 1;
}

static void thumb_cache_write(const char *path, const uint8_t *data, size_t len) {
	if (!path || !is_valid_png_bytes(data, len) || len > THUMB_MAX_PNG_BYTES) return;
	if (ensure_thumb_cache_dir() != 0) return;
	unsigned long seq = __atomic_fetch_add(&g_thumb_tmp_seq, 1u, __ATOMIC_RELAXED);
	char tmp_path[224];
	int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%lu", path, seq);
	if (n <= 0 || (size_t)n >= sizeof(tmp_path)) return;
	FILE *f = fopen(tmp_path, "wb");
	if (!f) return;
	size_t w = fwrite(data, 1, len, f);
	int close_rc = fclose(f);
	if (w != len || close_rc != 0 || rename(tmp_path, path) != 0) {
		(void)remove(tmp_path);
	}
}

static int fetch_real_roblox_thumb(const char *id_str, int is_icon, hw_buf *png_out) {
	if (!id_str || !id_str[0] || !png_out || !cat_curl_ready()) return -1;

	char api_url[256];
	if (is_icon) {
		snprintf(
		    api_url, sizeof(api_url),
		    "https://thumbnails.roblox.com/v1/places/gameicons?placeIds=%s&size=256x256&format=Png&isCircular=false",
		    id_str);
	} else {
		hw_buf ujson;
		hw_buf_init(&ujson);
		char uni_url[192];
		snprintf(uni_url, sizeof(uni_url), "https://apis.roblox.com/universes/v1/places/%s/universe", id_str);
		long uni_status = 0;
		int urc = thumb_http_get(uni_url, "application/json", THUMB_MAX_JSON_BYTES, &ujson, &uni_status);
		int64_t universe_id = 0;
		if (urc == 0 && ujson.data && ujson.len > 0) {
			(void)json_get_i64((const char *)ujson.data, ujson.len, "universeId", &universe_id);
		}
		hw_buf_free(&ujson);
		if (universe_id <= 0) return -1;
		snprintf(api_url, sizeof(api_url),
		         "https://thumbnails.roblox.com/v1/games/multiget/thumbnails?universeIds=%" PRId64
		         "&countPerUniverse=1&defaults=true&size=768x432&format=Png&isCircular=false",
		         universe_id);
	}

	hw_buf json;
	hw_buf_init(&json);
	long api_status = 0;
	int arc = thumb_http_get(api_url, "application/json", THUMB_MAX_JSON_BYTES, &json, &api_status);
	char img_url[512] = "";
	int found = 0;
	if (arc == 0 && json.data && json.len > 0) {
		found = extract_completed_thumb_url((const char *)json.data, json.len, is_icon, img_url, sizeof(img_url));
	}
	hw_buf_free(&json);
	if (!found) return -1;

	long cdn_status = 0;
	if (thumb_http_get(img_url, "image/png", THUMB_MAX_PNG_BYTES, png_out, &cdn_status) != 0) {
		hw_buf_free(png_out);
		hw_buf_init(png_out);
		return -1;
	}
	if (!is_valid_png_bytes(png_out->data, png_out->len)) {
		hw_buf_free(png_out);
		hw_buf_init(png_out);
		return -1;
	}
	return 0;
}

static const uint32_t THUMB_CRC32_NIBBLE[16] = {
    0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
    0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
};

static inline void thumb_put_be32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)(v & 0xFFu);
}

static inline void thumb_put_le16(uint8_t *p, uint16_t v) {
	p[0] = (uint8_t)(v & 0xFFu);
	p[1] = (uint8_t)(v >> 8);
}

static uint32_t thumb_crc32(const uint8_t *data, size_t len) {
	uint32_t crc = 0xFFFFFFFFu;
	for (size_t i = 0; i < len; i++) {
		crc ^= data[i];
		crc = (crc >> 4) ^ THUMB_CRC32_NIBBLE[crc & 0x0Fu];
		crc = (crc >> 4) ^ THUMB_CRC32_NIBBLE[crc & 0x0Fu];
	}
	return ~crc;
}

static void thumb_adler32_update(uint32_t *s1, uint32_t *s2, const uint8_t *data, size_t len) {
	uint32_t a = *s1;
	uint32_t b = *s2;
	size_t i = 0;
	while (i < len) {
		// Defer modulo for up to 5552 bytes (largest run before uint32 overflow).
		size_t chunk = len - i;
		if (chunk > 5552u) chunk = 5552u;
		for (size_t end = i + chunk; i < end; i++) {
			a += data[i];
			b += a;
		}
		a %= 65521u;
		b %= 65521u;
	}
	*s1 = a;
	*s2 = b;
}

static void parse_thumb_size(const char *query, uint32_t *out_w, uint32_t *out_h) {
	uint32_t w = THUMB_DEFAULT_DIM;
	uint32_t h = THUMB_DEFAULT_DIM;
	char buf[32];
	if (query && query_param(query, "size", buf, sizeof(buf)) == 1 && buf[0] != '\0') {
		const char *sep = strchr(buf, 'x');
		if (!sep) sep = strchr(buf, 'X');
		if (sep && sep > buf && sep[1] != '\0') {
			char *end1 = NULL;
			char *end2 = NULL;
			unsigned long pw = strtoul(buf, &end1, 10);
			unsigned long ph = strtoul(sep + 1, &end2, 10);
			if (end1 == sep && *end2 == '\0' && pw > 0 && ph > 0) {
				if (pw < THUMB_MIN_DIM) pw = THUMB_MIN_DIM;
				if (pw > THUMB_MAX_DIM) pw = THUMB_MAX_DIM;
				if (ph < THUMB_MIN_DIM) ph = THUMB_MIN_DIM;
				if (ph > THUMB_MAX_DIM) ph = THUMB_MAX_DIM;
				w = (uint32_t)pw;
				h = (uint32_t)ph;
			}
		}
	}
	*out_w = w;
	*out_h = h;
}

static size_t thumb_png_total_len(uint32_t w, uint32_t h, size_t *out_raw_total, size_t *out_zlib_len) {
	size_t row_raw = (size_t)w * 3u;
	size_t scanline_len = 1u + row_raw;
	size_t raw_total = scanline_len * (size_t)h;
	size_t num_blocks = (raw_total + THUMB_PNG_MAX_BLOCK - 1u) / THUMB_PNG_MAX_BLOCK;
	if (num_blocks == 0u) num_blocks = 1u;
	size_t zlib_len = 2u + num_blocks * 5u + raw_total + 4u;
	if (out_raw_total) *out_raw_total = raw_total;
	if (out_zlib_len) *out_zlib_len = zlib_len;
	return 8u + 25u + (12u + zlib_len) + 12u;
}

static int synth_thumb_png(uint32_t w, uint32_t h, uint8_t **out_png, size_t *out_len) {
	size_t raw_total = 0;
	size_t zlib_len = 0;
	size_t total_len = thumb_png_total_len(w, h, &raw_total, &zlib_len);
	uint8_t *png = malloc(total_len);
	if (!png) return -1;

	size_t pos = 0;
	static const uint8_t png_sig[8] = {0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au};
	memcpy(png + pos, png_sig, 8u);
	pos += 8u;

	// IHDR chunk (8-bit RGB, no interlace).
	thumb_put_be32(png + pos, 13u);
	pos += 4u;
	size_t ihdr_start = pos;
	memcpy(png + pos, "IHDR", 4u);
	pos += 4u;
	thumb_put_be32(png + pos, w);
	pos += 4u;
	thumb_put_be32(png + pos, h);
	pos += 4u;
	png[pos++] = 8u; // bit depth: 8
	png[pos++] = 2u; // color type: RGB
	png[pos++] = 0u; // compression: deflate
	png[pos++] = 0u; // filter: adaptive
	png[pos++] = 0u; // interlace: none
	thumb_put_be32(png + pos, thumb_crc32(png + ihdr_start, 17u));
	pos += 4u;

	// IDAT chunk with RFC 1950 zlib header and uncompressed stored DEFLATE blocks.
	thumb_put_be32(png + pos, (uint32_t)zlib_len);
	pos += 4u;
	size_t idat_start = pos;
	memcpy(png + pos, "IDAT", 4u);
	pos += 4u;

	png[pos++] = 0x78u;
	png[pos++] = 0x01u;

	uint8_t row_buf[THUMB_MAX_DIM * 3u];
	size_t row_raw = (size_t)w * 3u;
	uint32_t adler_s1 = 1u;
	uint32_t adler_s2 = 0u;
	size_t raw_rem = raw_total;
	size_t blk_rem = 0u;
	uint32_t border = (w < 48u || h < 48u) ? 1u : 2u;

	// Neutral flat dark-slate placeholder (#1f242c fill, #2d3440 border).
	for (uint32_t y = 0; y < h; y++) {
		int y_border = (y < border || y + border >= h);
		for (uint32_t x = 0; x < w; x++) {
			int is_border = y_border || x < border || x + border >= w;
			row_buf[(size_t)x * 3u + 0u] = is_border ? 0x2Du : 0x1Fu;
			row_buf[(size_t)x * 3u + 1u] = is_border ? 0x34u : 0x24u;
			row_buf[(size_t)x * 3u + 2u] = is_border ? 0x40u : 0x2Cu;
		}

		uint8_t filter_byte = 0u;
		const uint8_t *segs[2] = {&filter_byte, row_buf};
		size_t seg_lens[2] = {1u, row_raw};

		for (int s = 0; s < 2; s++) {
			const uint8_t *p = segs[s];
			size_t n = seg_lens[s];
			while (n > 0u) {
				if (blk_rem == 0u) {
					size_t blk_len = raw_rem > THUMB_PNG_MAX_BLOCK ? THUMB_PNG_MAX_BLOCK : raw_rem;
					uint8_t bfinal = (blk_len == raw_rem) ? 1u : 0u;
					png[pos++] = bfinal;
					thumb_put_le16(png + pos, (uint16_t)blk_len);
					pos += 2u;
					thumb_put_le16(png + pos, (uint16_t)(~blk_len & 0xFFFFu));
					pos += 2u;
					blk_rem = blk_len;
				}
				size_t take = n < blk_rem ? n : blk_rem;
				memcpy(png + pos, p, take);
				thumb_adler32_update(&adler_s1, &adler_s2, p, take);
				pos += take;
				p += take;
				n -= take;
				blk_rem -= take;
				raw_rem -= take;
			}
		}
	}

	uint32_t adler = (adler_s2 << 16) | adler_s1;
	thumb_put_be32(png + pos, adler);
	pos += 4u;

	thumb_put_be32(png + pos, thumb_crc32(png + idat_start, 4u + zlib_len));
	pos += 4u;

	// IEND chunk.
	thumb_put_be32(png + pos, 0u);
	pos += 4u;
	memcpy(png + pos, "IEND", 4u);
	pos += 4u;
	thumb_put_be32(png + pos, 0xAE426082u);
	pos += 4u;

	*out_png = png;
	*out_len = pos;
	return 0;
}

static int handle_game_thumbnail(const hw_app_http_req *req, hw_app_http_resp *resp, const char *id_str, int is_icon) {
	const char *suffix = is_icon ? "icon" : "thumb";
	char disk_path[160];
	snprintf(disk_path, sizeof(disk_path), "/var/www/roblox/dist/thumbs/%s-%s.png", id_str, suffix);

	struct stat st_buf;
	if (stat(disk_path, &st_buf) == 0 && S_ISREG(st_buf.st_mode)) {
		resp->status = 302;
		if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
			snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE,
			         "Location: /thumbs/%s-%s.png", id_str, suffix);
		}
		if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
			snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE,
			         "Cache-Control: public, max-age=86400");
		}
		return 1;
	}

	int is_head = (strcmp(req->method, "HEAD") == 0);
	char cache_path[160];
	snprintf(cache_path, sizeof(cache_path), THUMB_CACHE_DIR "/%s_%s.png", is_icon ? "gameicon" : "gamethumb", id_str);

	// 1. Serve cached real PNG if present on disk.
	if (is_head) {
		size_t cached_len = 0;
		if (thumb_cache_read(cache_path, NULL, &cached_len)) {
			resp->status = 200;
			snprintf(resp->content_type, sizeof(resp->content_type), "image/png");
			if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
				snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE,
				         "Cache-Control: public, max-age=86400");
			}
			resp->head_content_length = (uint64_t)cached_len;
			resp->has_head_len = 1;
			return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
		}
	} else {
		uint8_t *cached = NULL;
		size_t cached_len = 0;
		if (thumb_cache_read(cache_path, &cached, &cached_len)) {
			resp->status = 200;
			snprintf(resp->content_type, sizeof(resp->content_type), "image/png");
			if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
				snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE,
				         "Cache-Control: public, max-age=86400");
			}
			int set_rc = hw_app_http_resp_set_body(resp, cached, cached_len);
			free(cached);
			return set_rc == 0 ? 1 : -1;
		}
	}

	// 2. Fetch real PNG from Roblox thumbnails API + tr.rbxcdn.com and cache on disk.
	hw_buf real_png;
	hw_buf_init(&real_png);
	if (fetch_real_roblox_thumb(id_str, is_icon, &real_png) == 0 && real_png.data && real_png.len >= 24u) {
		thumb_cache_write(cache_path, real_png.data, real_png.len);
		resp->status = 200;
		snprintf(resp->content_type, sizeof(resp->content_type), "image/png");
		if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
			snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE,
			         "Cache-Control: public, max-age=86400");
		}
		int set_rc;
		if (is_head) {
			resp->head_content_length = (uint64_t)real_png.len;
			resp->has_head_len = 1;
			set_rc = hw_app_http_resp_set_body(resp, "", 0);
		} else {
			set_rc = hw_app_http_resp_set_body(resp, real_png.data, real_png.len);
		}
		hw_buf_free(&real_png);
		return set_rc == 0 ? 1 : -1;
	}
	hw_buf_free(&real_png);

	// 3. Neutral placeholder fallback only when upstream fails/blocks/404s. Not cached to disk.
	uint32_t w = THUMB_DEFAULT_DIM;
	uint32_t h = THUMB_DEFAULT_DIM;
	parse_thumb_size(req->query, &w, &h);

	resp->status = 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "image/png");
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE,
		         "Cache-Control: public, max-age=300");
	}

	if (is_head) {
		size_t total_len = thumb_png_total_len(w, h, NULL, NULL);
		resp->head_content_length = (uint64_t)total_len;
		resp->has_head_len = 1;
		return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
	}

	uint8_t *png = NULL;
	size_t png_len = 0;
	if (synth_thumb_png(w, h, &png, &png_len) != 0) {
		return resp_err(resp, 500, "thumbnail synthesis failed");
	}
	int set_rc = hw_app_http_resp_set_body(resp, png, png_len);
	free(png);
	return set_rc == 0 ? 1 : -1;
}

// ---- Module ABI callbacks ---------------------------------------------------------------------

static void *catalog_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	catalog_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	st->pg = host ? host->pg : NULL;
	snprintf(st->rcc_rooms_base, sizeof(st->rcc_rooms_base), "%s",
	         (host && host->arg && host->arg[0]) ? host->arg : "/rcc/rooms");

	if (st->pg) {
		if (catalog_init_schema(st, err, err_cap) != 0) {
			HW_WARN("roblox_catalog", "schema init deferred: %s", err ? err : "error");
		}
	} else {
		HW_WARN("roblox_catalog", "initialized without host->pg; DB endpoints will return 503");
	}
	return st;
}

static int catalog_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	catalog_state *st = state;
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	const char *p = req->path;
	if (strcmp(p, "/roblox/thumbnails/batch") == 0) {
		if (strcmp(req->method, "POST") != 0) return resp_err(resp, 405, "method not allowed");
		if (!st->pg) return resp_err(resp, 503, "postgres pool unavailable");
		return handle_thumbnails_batch(st, req, resp);
	}
	if (strncmp(p, "/roblox/thumbnails/GameIcon/", 28) == 0 ||
	    strncmp(p, "/roblox/thumbnails/GameThumbnail/", 33) == 0) {
		int is_icon = (strncmp(p, "/roblox/thumbnails/GameIcon/", 28) == 0);
		const char *id_str = p + (is_icon ? 28 : 33);
		if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
			return resp_err(resp, 405, "method not allowed");
		}
		size_t id_len = strlen(id_str);
		int valid = (id_len >= 1 && id_len <= 20);
		for (size_t i = 0; valid && i < id_len; i++) {
			if (id_str[i] < '0' || id_str[i] > '9') valid = 0;
		}
		if (!valid) return resp_err(resp, 404, "not found");
		return handle_game_thumbnail(req, resp, id_str, is_icon);
	}

	static const char PFX[] = "/roblox/catalog";
	size_t pfx_len = sizeof(PFX) - 1;
	if (strncmp(p, PFX, pfx_len) != 0) return 0;
	const char *sub = p + pfx_len;
	if (*sub != '\0' && *sub != '/') return 0;

	if (strcmp(req->method, "GET") == 0 && strcmp(sub, "/health") == 0) {
		return handle_health(st, resp);
	}

	if (!st->pg) {
		return resp_err(resp, 503, "postgres pool unavailable");
	}

	char entry_id[32];
	char action[32];
	int has_action = split_entry_action(sub, entry_id, action);

	int is_head = (strcmp(req->method, "HEAD") == 0);
	if (strcmp(req->method, "GET") == 0 || is_head) {
		if (strcmp(sub, "/assets") == 0) {
			return handle_list_assets(st, req, resp, is_head);
		}
		if (strcmp(sub, "/asset-types") == 0) {
			return handle_list_asset_types(st, resp, is_head);
		}
		if (strncmp(sub, "/assets/", 8) == 0 && sub[8] != '\0' && strchr(sub + 8, '/') == NULL) {
			return handle_get_asset(st, sub + 8, resp, is_head);
		}
		if (is_head) {
			return resp_err(resp, 405, "method not allowed");
		}
		if (*sub == '\0' || strcmp(sub, "/") == 0 || strcmp(sub, "/entries") == 0) {
			return handle_list(st, req, resp);
		}
		if (strcmp(sub, "/home") == 0) {
			return handle_home_feed(st, req, resp);
		}
		if (strcmp(sub, "/search") == 0) {
			return handle_search(st, req, resp);
		}
		if (strcmp(sub, "/favorites/me") == 0) {
			return handle_my_favorites(st, req, resp);
		}
		if (strncmp(sub, "/entries/", 9) == 0 && sub[9] != '\0' && strchr(sub + 9, '/') == NULL) {
			return handle_get_entry(st, sub + 9, resp);
		}
		if (has_action) {
			if (strcmp(action, "passes") == 0) return handle_list_passes(st, entry_id, resp);
			if (strcmp(action, "dev-products") == 0) return handle_list_dev_products(st, entry_id, resp);
			if (strcmp(action, "badges") == 0) return handle_list_badges(st, entry_id, resp);
			if (strcmp(action, "recommendations") == 0) return handle_recommendations(st, req, entry_id, resp);
			if (strcmp(action, "events") == 0) return handle_list_events(st, entry_id, resp);
		}
		return resp_err(resp, 404, "not found");
	}

	if (strcmp(req->method, "POST") == 0) {
		if (strcmp(sub, "/entries") == 0) {
			return handle_create_entry(st, req, resp);
		}
		if (has_action) {
			if (strcmp(action, "favorite") == 0) return handle_favorite_entry(st, req, entry_id, 1, resp);
			if (strcmp(action, "follow") == 0) return handle_follow_entry(st, req, entry_id, 1, resp);
			if (strcmp(action, "visit") == 0) return handle_visit_entry(st, entry_id, resp);
			if (strcmp(action, "presence") == 0) return handle_sync_presence(st, req, entry_id, resp);
			if (strcmp(action, "unpublish") == 0) return handle_set_published(st, req, entry_id, 0, resp);
			if (strcmp(action, "publish") == 0) return handle_set_published(st, req, entry_id, 1, resp);
			if (strcmp(action, "passes") == 0) return handle_create_pass(st, req, entry_id, resp);
			if (strcmp(action, "dev-products") == 0) return handle_create_dev_product(st, req, entry_id, resp);
			if (strcmp(action, "badges") == 0) return handle_create_badge(st, req, entry_id, resp);
			if (strcmp(action, "events") == 0) return handle_create_event(st, req, entry_id, resp);
		}
		if (strncmp(sub, "/badges/", 8) == 0) {
			const char *rest = sub + 8;
			const char *slash = strchr(rest, '/');
			if (slash && strcmp(slash, "/award") == 0 && slash > rest && (size_t)(slash - rest) < 32) {
				char bid[32];
				size_t bl = (size_t)(slash - rest);
				memcpy(bid, rest, bl);
				bid[bl] = '\0';
				return handle_award_badge(st, req, bid, resp);
			}
		}
		return resp_err(resp, 404, "not found");
	}

	if (strcmp(req->method, "PATCH") == 0) {
		if (strncmp(sub, "/entries/", 9) == 0 && sub[9] != '\0' && strchr(sub + 9, '/') == NULL) {
			return handle_patch_entry(st, req, sub + 9, resp);
		}
		if (strncmp(sub, "/passes/", 8) == 0 && sub[8] != '\0' && strchr(sub + 8, '/') == NULL) {
			return handle_manage_pass(st, req, sub + 8, 0, resp);
		}
		if (strncmp(sub, "/dev-products/", 14) == 0 && sub[14] != '\0' && strchr(sub + 14, '/') == NULL) {
			return handle_manage_dev_product(st, req, sub + 14, 0, resp);
		}
		if (strncmp(sub, "/badges/", 8) == 0 && sub[8] != '\0' && strchr(sub + 8, '/') == NULL) {
			return handle_manage_badge(st, req, sub + 8, 0, resp);
		}
		return resp_err(resp, 404, "not found");
	}

	if (strcmp(req->method, "PUT") == 0) {
		if (has_action && strcmp(action, "vote") == 0) {
			return handle_vote_entry(st, req, entry_id, resp);
		}
		return resp_err(resp, 404, "not found");
	}

	if (strcmp(req->method, "DELETE") == 0) {
		if (has_action && strcmp(action, "favorite") == 0) {
			return handle_favorite_entry(st, req, entry_id, 0, resp);
		}
		if (has_action && strcmp(action, "follow") == 0) {
			return handle_follow_entry(st, req, entry_id, 0, resp);
		}
		if (strncmp(sub, "/passes/", 8) == 0 && sub[8] != '\0' && strchr(sub + 8, '/') == NULL) {
			return handle_manage_pass(st, req, sub + 8, 1, resp);
		}
		if (strncmp(sub, "/dev-products/", 14) == 0 && sub[14] != '\0' && strchr(sub + 14, '/') == NULL) {
			return handle_manage_dev_product(st, req, sub + 14, 1, resp);
		}
		if (strncmp(sub, "/badges/", 8) == 0 && sub[8] != '\0' && strchr(sub + 8, '/') == NULL) {
			return handle_manage_badge(st, req, sub + 8, 1, resp);
		}
		return resp_err(resp, 404, "not found");
	}

	return resp_err(resp, 405, "method not allowed");
}

static void catalog_destroy(void *state) {
	free(state);
}

static const hw_app_module ROBLOX_CATALOG_MOD = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_catalog",
    .default_mounts = {"/roblox/catalog", "/roblox/thumbnails"},
    .default_mount_count = 2,
    .init = catalog_init,
    .on_http = catalog_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = catalog_destroy,
};

const hw_app_module *hw_app_roblox_catalog_v1(void) {
	return &ROBLOX_CATALOG_MOD;
}
