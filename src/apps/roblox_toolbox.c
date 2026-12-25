/*
 * src/apps/roblox_toolbox.c - Pure C11 Roblox Toolbox API and searchable ClientToolbox UI.
 *
 * Backed by the Postgres `roblox_toolbox_items` table populated by `holywisp roblox-seed`.
 * Routes:
 *   GET /toolbox-service/v1/marketplace/:assetTypeId
 *   GET /toolbox-service/v1/items/details?assetIds=...
 *   GET /toolbox-service/v1/items/:id
 *   GET /toolbox-service/v1/search/items/details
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

static int buf_html_esc(hw_buf *b, const char *s) {
	for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
		switch (*p) {
		case '&':
			if (buf_puts(b, "&amp;") != 0) return -1;
			break;
		case '<':
			if (buf_puts(b, "&lt;") != 0) return -1;
			break;
		case '>':
			if (buf_puts(b, "&gt;") != 0) return -1;
			break;
		case '"':
			if (buf_puts(b, "&quot;") != 0) return -1;
			break;
		case '\'':
			if (buf_puts(b, "&#39;") != 0) return -1;
			break;
		default:
			if (hw_buf_append_u8(b, *p) != 0) return -1;
			break;
		}
	}
	return 0;
}

static int buf_url_esc(hw_buf *b, const char *s) {
	static const char hex[] = "0123456789ABCDEF";
	for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
		unsigned char c = *p;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			if (hw_buf_append_u8(b, c) != 0) return -1;
		} else if (c == ' ') {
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
	size_t n = hw_buf_avail(b);
	if (is_head) {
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
						out[o++] = (char)((h1 << 4) | h2);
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

static int append_toolbox_item_json(hw_buf *b, const hw_app_pg_row *row) {
	if (!row || row->col_count < 14) return -1;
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

	// If raw_json holds a real harvested Roblox item object, emit it with thumbnailUrl injected.
	size_t rlen = strlen(raw_json);
	if (rlen > 16 && raw_json[0] == '{' && raw_json[rlen - 1] == '}' && strstr(raw_json, "\"asset\"") != NULL) {
		if (hw_buf_append(b, raw_json, rlen - 1) != 0 || buf_puts(b, ",\"thumbnailUrl\":") != 0 ||
		    buf_json_str(b, thumb_url) != 0 || buf_putc(b, '}') != 0) {
			return -1;
		}
		return 0;
	}

	int64_t up = 0, down = 0;
	(void)parse_i64(vote_up, &up);
	(void)parse_i64(vote_down, &down);
	int64_t total_votes = up + down;
	int up_pct = (total_votes > 0) ? (int)((up * 100) / total_votes) : 0;
	int ctype_num = (strcasecmp(creator_type, "Group") == 0) ? 2 : 1;

	if (buf_puts(b, "{\"asset\":{\"id\":") != 0 || buf_puts(b, asset_id) != 0 || buf_puts(b, ",\"name\":") != 0 ||
	    buf_json_str(b, name) != 0 || buf_puts(b, ",\"typeId\":") != 0 || buf_puts(b, type_id) != 0 ||
	    buf_puts(b, ",\"assetType\":") != 0 || buf_json_str(b, asset_type) != 0 ||
	    buf_puts(b, ",\"isEndorsed\":") != 0 || buf_puts(b, endorsed) != 0 || buf_puts(b, ",\"description\":") != 0 ||
	    buf_json_str(b, desc) != 0 || buf_puts(b, "},\"creator\":{\"id\":") != 0 || buf_puts(b, creator_id) != 0 ||
	    buf_puts(b, ",\"name\":") != 0 || buf_json_str(b, creator_name) != 0 ||
	    buf_fmt(b, ",\"type\":%d,\"isVerifiedCreator\":%s},", ctype_num, verified) != 0 ||
	    buf_fmt(b,
	            "\"voting\":{\"showVotes\":true,\"upVotes\":%" PRId64 ",\"downVotes\":%" PRId64
	            ",\"canVote\":false,\"hasVoted\":false,\"voteCount\":%" PRId64 ",\"upVotePercent\":%d},",
	            up, down, total_votes, up_pct) != 0 ||
	    buf_puts(b, "\"thumbnailUrl\":") != 0 || buf_json_str(b, thumb_url) != 0 || buf_putc(b, '}') != 0) {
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

// ---- API Handlers -----------------------------------------------------------------------------

// GET /toolbox-service/v1/marketplace/:assetTypeId
static int handle_marketplace(const toolbox_state *st, int asset_type_id, const hw_app_http_req *req,
                              hw_app_http_resp *resp, int is_head) {
	int limit = TB_DEFAULT_LIMIT;
	char lim_buf[16] = "";
	if (query_param(req->query, "limit", lim_buf, sizeof(lim_buf)) == 1 && lim_buf[0]) {
		int64_t v = 0;
		if (parse_i64(lim_buf, &v) != 0 || v < 1 || v > TB_MAX_LIMIT) {
			return send_json_err(resp, 400, "invalid limit parameter");
		}
		limit = (int)v;
	}

	char kw_buf[128] = "";
	if (query_param(req->query, "keyword", kw_buf, sizeof(kw_buf)) != 1 || !kw_buf[0]) {
		(void)query_param(req->query, "q", kw_buf, sizeof(kw_buf));
	}
	int has_kw = (kw_buf[0] != '\0');
	char like_buf[264] = "";
	if (has_kw) build_like_pattern(kw_buf, like_buf, sizeof(like_buf));

	char cur_buf[64] = "";
	(void)query_param(req->query, "cursor", cur_buf, sizeof(cur_buf));
	int offset = parse_offset_cursor(cur_buf);

	char type_str[16], lim_str[16], off_str[16];
	snprintf(type_str, sizeof(type_str), "%d", asset_type_id);
	snprintf(lim_str, sizeof(lim_str), "%d", limit + 1);
	snprintf(off_str, sizeof(off_str), "%d", offset);

	const char *cnt_params[2] = {type_str, like_buf};
	const char *cnt_sql =
	    has_kw ? "SELECT count(*)::text FROM roblox_toolbox_items "
	             "WHERE asset_type_id = $1::int AND (lower(name) LIKE $2 ESCAPE '\\' OR lower(description) LIKE $2 "
	             "ESCAPE '\\')"
	           : "SELECT count(*)::text FROM roblox_toolbox_items WHERE asset_type_id = $1::int";
	hw_app_pg_result cnt_res;
	memset(&cnt_res, 0, sizeof(cnt_res));
	if (pg_exec(st->pg, cnt_sql, has_kw ? 2 : 1, cnt_params, &cnt_res) != 0) {
		pg_result_clear(&cnt_res);
		return send_json_err(resp, 500, "toolbox count query failed");
	}
	int64_t total_results = 0;
	if (cnt_res.row_count > 0 && cnt_res.rows[0].col_count > 0 && cnt_res.rows[0].cols[0]) {
		(void)parse_i64(cnt_res.rows[0].cols[0], &total_results);
	}
	pg_result_clear(&cnt_res);

	const char *params[4];
	int nparams = 0;
	const char *sql = NULL;
	if (has_kw) {
		params[0] = type_str;
		params[1] = like_buf;
		params[2] = lim_str;
		params[3] = off_str;
		nparams = 4;
		sql = "SELECT asset_id::text FROM roblox_toolbox_items "
		      "WHERE asset_type_id = $1::int AND (lower(name) LIKE $2 ESCAPE '\\' OR lower(description) LIKE $2 "
		      "ESCAPE '\\') "
		      "ORDER BY vote_up DESC, asset_id DESC LIMIT $3::int OFFSET $4::int";
	} else {
		params[0] = type_str;
		params[1] = lim_str;
		params[2] = off_str;
		nparams = 3;
		sql = "SELECT asset_id::text FROM roblox_toolbox_items "
		      "WHERE asset_type_id = $1::int "
		      "ORDER BY vote_up DESC, asset_id DESC LIMIT $2::int OFFSET $3::int";
	}

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, sql, nparams, params, &res) != 0) {
		pg_result_clear(&res);
		return send_json_err(resp, 500, "toolbox marketplace query failed");
	}

	int has_more = (res.row_count > (size_t)limit);
	size_t emit = has_more ? (size_t)limit : res.row_count;

	hw_buf b;
	hw_buf_init(&b);
	if (buf_fmt(&b, "{\"totalResults\":%" PRId64 ",\"filteredKeyword\":", total_results) != 0 ||
	    buf_json_str(&b, kw_buf) != 0 || buf_puts(&b, ",\"nextPageCursor\":") != 0) {
		goto fail;
	}
	if (has_more) {
		char next_cur[32];
		snprintf(next_cur, sizeof(next_cur), "offset_%d", offset + limit);
		if (buf_json_str(&b, next_cur) != 0) goto fail;
	} else {
		if (buf_puts(&b, "null") != 0) goto fail;
	}
	if (buf_puts(&b, ",\"data\":[") != 0) goto fail;
	for (size_t i = 0; i < emit; i++) {
		const char *id = (res.rows[i].col_count > 0 && res.rows[i].cols[0]) ? res.rows[i].cols[0] : "0";
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (buf_puts(&b, "{\"id\":") != 0 || buf_puts(&b, id) != 0 ||
		    buf_puts(&b, ",\"searchResultSource\":\"LexicalWithSort\"}") != 0) {
			goto fail;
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

// GET /toolbox-service/v1/items/details?assetIds=1,2,3
static int handle_items_details(const toolbox_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                int is_head) {
	char ids_buf[2048] = "";
	if (query_param(req->query, "assetIds", ids_buf, sizeof(ids_buf)) != 1 || !ids_buf[0]) {
		return send_json_err(resp, 400, "assetIds parameter is required");
	}

	int64_t ids[TB_MAX_IDS];
	size_t id_count = 0;
	char *p = ids_buf;
	while (*p && id_count < TB_MAX_IDS) {
		while (*p == ',' || *p == ' ') p++;
		if (!*p) break;
		char *comma = strchr(p, ',');
		if (comma) *comma = '\0';
		int64_t v = 0;
		if (parse_i64(p, &v) == 0 && v > 0) ids[id_count++] = v;
		if (!comma) break;
		p = comma + 1;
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
	if (buf_puts(&b, "{\"data\":[") != 0) goto fail;
	for (size_t i = 0; i < res.row_count; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (append_toolbox_item_json(&b, &res.rows[i]) != 0) goto fail;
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

// GET /toolbox-service/v1/items/:id
static int handle_item_by_id(const toolbox_state *st, int64_t asset_id, hw_app_http_resp *resp, int is_head) {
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
	if (res.row_count == 0) {
		pg_result_clear(&res);
		return send_json_err(resp, 404, "toolbox item not found");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (append_toolbox_item_json(&b, &res.rows[0]) != 0) {
		pg_result_clear(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_clear(&res);
	int rc = send_buf(resp, 200, "application/json; charset=utf-8", &b, is_head);
	hw_buf_free(&b);
	return rc;
}

// GET /toolbox-service/v1/search/items/details
static int handle_search_details(const toolbox_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                 int is_head) {
	int limit = TB_DEFAULT_LIMIT;
	char lim_buf[16] = "";
	if (query_param(req->query, "limit", lim_buf, sizeof(lim_buf)) == 1 && lim_buf[0]) {
		int64_t v = 0;
		if (parse_i64(lim_buf, &v) != 0 || v < 1 || v > TB_MAX_LIMIT) {
			return send_json_err(resp, 400, "invalid limit parameter");
		}
		limit = (int)v;
	}

	int asset_type_id = 0;
	char type_buf[16] = "";
	if (query_param(req->query, "assetTypeId", type_buf, sizeof(type_buf)) == 1 && type_buf[0]) {
		int64_t v = 0;
		if (parse_i64(type_buf, &v) == 0 && v > 0) asset_type_id = (int)v;
	}

	char kw_buf[128] = "";
	if (query_param(req->query, "keyword", kw_buf, sizeof(kw_buf)) != 1 || !kw_buf[0]) {
		(void)query_param(req->query, "q", kw_buf, sizeof(kw_buf));
	}
	int has_kw = (kw_buf[0] != '\0');
	char like_buf[264] = "";
	if (has_kw) build_like_pattern(kw_buf, like_buf, sizeof(like_buf));

	char cur_buf[64] = "";
	(void)query_param(req->query, "cursor", cur_buf, sizeof(cur_buf));
	int offset = parse_offset_cursor(cur_buf);

	// Strict allowlist for ORDER BY clause (never interpolate raw user input into SQL).
	static const char *const ORDER_DEFAULT = "ORDER BY vote_up DESC, asset_id DESC";
	static const char *const ORDER_POPULAR = "ORDER BY vote_up DESC, asset_id DESC";
	static const char *const ORDER_NEWEST = "ORDER BY fetched_at DESC, asset_id DESC";
	static const char *const ORDER_VOTES = "ORDER BY (vote_up - vote_down) DESC, vote_up DESC, asset_id DESC";
	char sort_buf[32] = "";
	(void)query_param(req->query, "sort", sort_buf, sizeof(sort_buf));
	int use_fts_rank = 0;
	const char *order_sql = ORDER_DEFAULT;
	if (strcasecmp(sort_buf, "relevance") == 0) {
		use_fts_rank = has_kw;
		order_sql = ORDER_DEFAULT;
	} else if (strcasecmp(sort_buf, "popular") == 0) {
		order_sql = ORDER_POPULAR;
	} else if (strcasecmp(sort_buf, "newest") == 0) {
		order_sql = ORDER_NEWEST;
	} else if (strcasecmp(sort_buf, "votes") == 0) {
		order_sql = ORDER_VOTES;
	} else {
		order_sql = ORDER_DEFAULT;
	}

	char type_str[16], lim_str[16], off_str[16];
	snprintf(type_str, sizeof(type_str), "%d", asset_type_id);
	snprintf(lim_str, sizeof(lim_str), "%d", limit + 1);
	snprintf(off_str, sizeof(off_str), "%d", offset);

	hw_buf where;
	hw_buf_init(&where);
	const char *params[5];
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
	if (cnt_res.row_count > 0 && cnt_res.rows[0].col_count > 0 && cnt_res.rows[0].cols[0]) {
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

	hw_buf b;
	hw_buf_init(&b);
	if (buf_fmt(&b, "{\"totalResults\":%" PRId64 ",\"filteredKeyword\":", total_results) != 0 ||
	    buf_json_str(&b, kw_buf) != 0 || buf_puts(&b, ",\"nextPageCursor\":") != 0) {
		goto fail;
	}
	if (has_more) {
		char next_cur[32];
		snprintf(next_cur, sizeof(next_cur), "offset_%d", offset + limit);
		if (buf_json_str(&b, next_cur) != 0) goto fail;
	} else {
		if (buf_puts(&b, "null") != 0) goto fail;
	}
	if (buf_puts(&b, ",\"data\":[") != 0) goto fail;
	for (size_t i = 0; i < emit; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (append_toolbox_item_json(&b, &res.rows[i]) != 0) goto fail;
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

	int page = 1;
	char page_buf[16] = "";
	if (query_param(req->query, "page", page_buf, sizeof(page_buf)) == 1 && page_buf[0]) {
		int64_t v = 0;
		if (parse_i64(page_buf, &v) == 0 && v >= 1 && v <= 10000) page = (int)v;
	}
	int offset = (page - 1) * TB_HTML_PAGE;

	// Fetch category counts for tabs.
	int64_t c_all = 0, c_10 = 0, c_3 = 0, c_13 = 0, c_40 = 0, c_38 = 0;
	hw_app_pg_result tab_res;
	memset(&tab_res, 0, sizeof(tab_res));
	if (pg_exec(st->pg, "SELECT asset_type_id::text, count(*)::text FROM roblox_toolbox_items GROUP BY asset_type_id",
	            0, NULL, &tab_res) == 0) {
		for (size_t i = 0; i < tab_res.row_count; i++) {
			int64_t tid = 0, cnt = 0;
			if (tab_res.rows[i].col_count >= 2) {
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
			}
		}
	}
	pg_result_clear(&tab_res);

	char type_str[16], lim_str[16], off_str[16];
	snprintf(type_str, sizeof(type_str), "%d", asset_type_id);
	snprintf(lim_str, sizeof(lim_str), "%d", TB_HTML_PAGE + 1);
	snprintf(off_str, sizeof(off_str), "%d", offset);

	hw_buf where;
	hw_buf_init(&where);
	const char *params[4];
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
	            "FROM roblox_toolbox_items %s ORDER BY vote_up DESC, asset_id DESC LIMIT $%d::int OFFSET $%d::int",
	            (const char *)hw_buf_head(&where), plim, poff) != 0 ||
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
	if (buf_puts(&b, "<input type=\"search\" name=\"q\" placeholder=\"Search models, audio, decals...\" value=\"") !=
	        0 ||
	    buf_html_esc(&b, kw_buf) != 0 ||
	    buf_puts(&b, "\"><button type=\"submit\">Search</button></form></header><nav class=\"tabs\">") != 0) {
		goto fail;
	}

	struct {
		int id;
		const char *label;
		int64_t cnt;
	} tabs[] = {
	    {0, "All", c_all},    {10, "Models", c_10}, {3, "Audio", c_3},
	    {13, "Decals", c_13}, {40, "Meshes", c_40}, {38, "Plugins", c_38},
	};
	for (size_t i = 0; i < sizeof(tabs) / sizeof(tabs[0]); i++) {
		if (buf_fmt(&b, "<a class=\"tab%s\" href=\"/ide/ClientToolbox.aspx",
		            (asset_type_id == tabs[i].id) ? " active" : "") != 0) {
			goto fail;
		}
		if (tabs[i].id > 0) {
			if (buf_fmt(&b, "?assetTypeId=%d", tabs[i].id) != 0) goto fail;
			if (has_kw) {
				if (buf_puts(&b, "&amp;q=") != 0 || buf_url_esc(&b, kw_buf) != 0) goto fail;
			}
		} else if (has_kw) {
			if (buf_puts(&b, "?q=") != 0 || buf_url_esc(&b, kw_buf) != 0) goto fail;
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
		if (buf_puts(&b, "\">&larr; Prev</a>") != 0) goto fail;
	}
	if (buf_fmt(&b, "<span>Page %d</span>", page) != 0) goto fail;
	if (has_more) {
		if (buf_fmt(&b, "<a href=\"/ide/ClientToolbox.aspx?page=%d", page + 1) != 0) goto fail;
		if (asset_type_id > 0 && buf_fmt(&b, "&amp;assetTypeId=%d", asset_type_id) != 0) goto fail;
		if (has_kw && (buf_puts(&b, "&amp;q=") != 0 || buf_url_esc(&b, kw_buf) != 0)) goto fail;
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

static int toolbox_handle(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	toolbox_state *st = (toolbox_state *)state;
	if (!st || !req || !resp || !req->path) return 0;

	const char *path = req->path;
	int is_get = (req->method && strcasecmp(req->method, "GET") == 0);
	int is_head = (req->method && strcasecmp(req->method, "HEAD") == 0);

	// Check route ownership first so unmatched paths return 0 (pass through).
	int is_client_tb = (strcasecmp(path, "/ide/ClientToolbox.aspx") == 0);
	int is_mkt = (strncmp(path, "/toolbox-service/v1/marketplace/", 32) == 0);
	int is_details = (strcmp(path, "/toolbox-service/v1/items/details") == 0);
	int is_item_id = (!is_details && strncmp(path, "/toolbox-service/v1/items/", 26) == 0);
	int is_search = (strcmp(path, "/toolbox-service/v1/search/items/details") == 0);

	if (!is_client_tb && !is_mkt && !is_details && !is_item_id && !is_search) return 0;

	if (!is_get && !is_head) {
		return send_json_err(resp, 405, "method not allowed") == 0 ? 1 : -1;
	}
	if (!st->pg) {
		return send_json_err(resp, 503, "toolbox database unavailable") == 0 ? 1 : -1;
	}
	if (!st->schema_ready) {
		(void)toolbox_init_schema(st);
	}

	int rc = 0;
	if (is_client_tb) {
		rc = handle_client_toolbox_html(st, req, resp, is_head);
	} else if (is_mkt) {
		int64_t tid = 0;
		if (parse_i64(path + 32, &tid) != 0 || tid <= 0 || tid > 1000) {
			rc = send_json_err(resp, 400, "invalid assetTypeId");
		} else {
			rc = handle_marketplace(st, (int)tid, req, resp, is_head);
		}
	} else if (is_details) {
		rc = handle_items_details(st, req, resp, is_head);
	} else if (is_item_id) {
		int64_t aid = 0;
		if (parse_i64(path + 26, &aid) != 0 || aid <= 0) {
			rc = send_json_err(resp, 400, "invalid asset id");
		} else {
			rc = handle_item_by_id(st, aid, resp, is_head);
		}
	} else if (is_search) {
		rc = handle_search_details(st, req, resp, is_head);
	}
	return (rc == 0) ? 1 : -1;
}

static const hw_app_module K_ROBLOX_TOOLBOX_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_toolbox",
    .default_mounts = {"/toolbox-service/", "/ide/ClientToolbox.aspx", "/ide/clienttoolbox.aspx"},
    .default_mount_count = 3,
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
