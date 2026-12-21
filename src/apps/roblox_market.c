/*
 * apps/roblox_market.c - First-party Roblox market app module (`use roblox_market;`).
 *
 * Mounts `/roblox/market` and provides:
 *   GET    /roblox/market/health
 *   GET    /roblox/market/listings          (public browse of active listings)
 *   GET    /roblox/market/listings/<id>     (single listing)
 *   POST   /roblox/market/listings          (authenticated seller creates listing)
 *   DELETE /roblox/market/listings/<id>     (authenticated seller/admin cancels listing)
 *   POST   /roblox/market/trades            (authenticated buyer executes idempotent atomic trade)
 *   GET    /roblox/market/trades/<id>       (authenticated buyer/seller/admin receipt + ledger)
 *   GET    /roblox/market/balances/me       (authenticated balance + recent ledger rows)
 *   GET    /roblox/market/ownership/me      (authenticated owned catalog places & room items)
 */
#include "roblox_market.h"

#include "holywisp/buf.h"
#include "holywisp/log.h"
#include "holywisp/sha256.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// ---- Module state & session hook --------------------------------------------------------------

static hw_roblox_session_lookup_fn g_market_session_lookup = NULL;

void hw_roblox_market_set_session_lookup(hw_roblox_session_lookup_fn fn) {
	g_market_session_lookup = fn;
}

typedef struct market_state {
	hw_app_pg_pool *pg;
	int schema_ready;
} market_state;

// ---- Small buffer / JSON / HTTP / PG helpers --------------------------------------------------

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

static const char *req_hdr(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].name && strcasecmp(req->headers[i].name, name) == 0) {
			return req->headers[i].value;
		}
	}
	return NULL;
}

static int hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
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

static int valid_item_key(const char *s) {
	if (!s || !*s) return 0;
	size_t n = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++, n++) {
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' ||
		      *p == '-' || *p == ':')) {
			return 0;
		}
	}
	return n > 0 && n <= 96;
}

static int valid_idempotency_key(const char *s) {
	if (!s || !*s) return 0;
	size_t n = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++, n++) {
		if (*p < 0x21u || *p > 0x7eu) return 0;
	}
	return n > 0 && n <= HW_ROBLOX_MARKET_MAX_IDEMPOTENCY;
}

static int valid_item_type(const char *s) {
	if (!s || !*s) return 0;
	static const char *const TYPES[] = {"place", "room_item", "hat",    "shirt",     "pants",
	                                    "face",  "gear",      "bundle", "game_pass", "limited"};
	for (size_t i = 0; i < sizeof(TYPES) / sizeof(TYPES[0]); i++) {
		if (strcmp(s, TYPES[i]) == 0) return 1;
	}
	return 0;
}

static int valid_category(const char *s) {
	if (!s || !*s) return 0;
	size_t n = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++, n++) {
		if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-')) return 0;
	}
	return n > 0 && n <= 32;
}

static int valid_thumbnail(const char *s) {
	if (!s || !*s) return 1;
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
	       strncmp(s, "/rbx/thumb/", 11) == 0 ||
	       strncmp(s, "/stomp/thumb/", 13) == 0;
}

// ---- Default Postgres session lookup (`roblox_sessions`) --------------------------------------

static int extract_cookie_value(const char *cookie_hdr, const char *name, char *out, size_t out_cap) {
	if (!cookie_hdr || !name || !out || out_cap == 0) return 0;
	size_t nlen = strlen(name);
	const char *p = cookie_hdr;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ';') p++;
		if (!*p) break;
		const char *semi = strchr(p, ';');
		size_t seg = semi ? (size_t)(semi - p) : strlen(p);
		const char *eq = memchr(p, '=', seg);
		if (eq) {
			size_t klen = (size_t)(eq - p);
			while (klen > 0 && (p[klen - 1] == ' ' || p[klen - 1] == '\t')) klen--;
			if (klen == nlen && memcmp(p, name, nlen) == 0) {
				const char *vs = eq + 1;
				size_t vlen = (size_t)((p + seg) - vs);
				while (vlen > 0 && (*vs == ' ' || *vs == '\t')) {
					vs++;
					vlen--;
				}
				while (vlen > 0 && (vs[vlen - 1] == ' ' || vs[vlen - 1] == '\t')) vlen--;
				if (vlen == 0 || vlen >= out_cap) return 0;
				memcpy(out, vs, vlen);
				out[vlen] = '\0';
				return 1;
			}
		}
		if (!semi) break;
		p = semi + 1;
	}
	return 0;
}

int hw_roblox_market_default_session_lookup(const hw_app_http_req *req, hw_app_pg_pool *pg,
                                            hw_roblox_account_session *out, char *err, size_t err_cap) {
	if (!req || !pg || !out) {
		if (err && err_cap) snprintf(err, err_cap, "invalid session lookup arguments");
		return -1;
	}
	memset(out, 0, sizeof(*out));

	char raw_tok[256] = "";
	const char *cookie = req_hdr(req, "Cookie");
	int found = extract_cookie_value(cookie, HW_ROBLOX_MARKET_SESSION_COOKIE, raw_tok, sizeof(raw_tok));
	if (!found) {
		const char *auth = req_hdr(req, "Authorization");
		if (auth && strncasecmp(auth, "Bearer ", 7) == 0) {
			const char *t = auth + 7;
			while (*t == ' ' || *t == '\t') t++;
			size_t tl = strlen(t);
			while (tl > 0 && (t[tl - 1] == ' ' || t[tl - 1] == '\t')) tl--;
			if (tl > 0 && tl < sizeof(raw_tok)) {
				memcpy(raw_tok, t, tl);
				raw_tok[tl] = '\0';
				found = 1;
			}
		}
	}
	if (!found || !raw_tok[0]) return 0;

	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(raw_tok, strlen(raw_tok), digest);
	static const char HEX[] = "0123456789abcdef";
	char token_hash[HW_SHA256_LEN * 2 + 1];
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		token_hash[i * 2] = HEX[(digest[i] >> 4) & 0x0fu];
		token_hash[i * 2 + 1] = HEX[digest[i] & 0x0fu];
	}
	token_hash[HW_SHA256_LEN * 2] = '\0';

	const char *params[1] = {token_hash};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "SELECT s.session_id, s.account_id::text, s.username, "
	                  "COALESCE(s.expires_at, 0)::text, "
	                  "COALESCE(s.is_admin, FALSE)::text, "
	                  "COALESCE(a.is_guest, FALSE)::text, "
	                  "COALESCE(a.guest_gender, 0)::text "
	                  "FROM roblox_sessions s "
	                  "LEFT JOIN roblox_accounts a ON a.account_id = s.account_id "
	                  "WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
	                  "AND s.expires_at > EXTRACT(EPOCH FROM NOW())::bigint "
	                  "LIMIT 1";
	if (pg_exec(pg, sql, 1, params, &res) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "%s", res.err[0] ? res.err : "session query failed");
		pg_result_free(&res);
		return -1;
	}
	if (res.row_count == 0 || res.rows[0].col_count < 7) {
		pg_result_free(&res);
		return 0;
	}

	const hw_app_pg_row *r = &res.rows[0];
	int64_t aid = 0;
	int64_t exp = 0;
	if (!r->cols[1] || parse_i64(r->cols[1], &aid) != 0 || aid <= 0) {
		pg_result_free(&res);
		return 0;
	}
	if (r->cols[3]) (void)parse_i64(r->cols[3], &exp);
	out->account_id = aid;
	out->expires_at = exp;
	snprintf(out->session_id, sizeof(out->session_id), "%s", r->cols[0] ? r->cols[0] : "");
	snprintf(out->username, sizeof(out->username), "%s", r->cols[2] ? r->cols[2] : "");
	out->is_admin = (r->cols[4] && (r->cols[4][0] == 't' || r->cols[4][0] == '1')) ? 1 : 0;
	out->is_guest = (r->cols[5] && (r->cols[5][0] == 't' || r->cols[5][0] == '1')) ? 1 : 0;
	out->guest_gender = r->cols[6] ? (int)strtol(r->cols[6], NULL, 10) : 0;

	pg_result_free(&res);
	return 1;
}

static int resolve_session(const market_state *st, const hw_app_http_req *req, hw_roblox_account_session *out,
                           hw_app_http_resp *resp) {
	hw_roblox_session_lookup_fn fn = g_market_session_lookup ? g_market_session_lookup
	                                                         : hw_roblox_market_default_session_lookup;
	char err[256] = "";
	int rc = fn(req, st->pg, out, err, sizeof(err));
	if (rc < 0) {
		HW_WARN("roblox_market", "session lookup failed: %s", err);
		return resp_err(resp, 500, "session lookup failed");
	}
	if (rc == 0) {
		return resp_err(resp, 401, "not signed in");
	}
	return 0;
}

static int resolve_claimed_session(const market_state *st, const hw_app_http_req *req, hw_roblox_account_session *out,
                                   hw_app_http_resp *resp) {
	hw_roblox_session_lookup_fn fn = g_market_session_lookup ? g_market_session_lookup
	                                                         : hw_roblox_market_default_session_lookup;
	char err[256] = "";
	int rc = fn(req, st->pg, out, err, sizeof(err));
	if (rc < 0) {
		HW_WARN("roblox_market", "session lookup failed: %s", err);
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

static int json_get_string(const char *body, size_t len, const char *key, char *out, size_t out_cap) {
	const char *vs = NULL;
	const char *ve = NULL;
	int f = json_find_field(body, len, key, &vs, &ve);
	if (f <= 0) return f;
	if (vs + 2 > ve || *vs != '"' || *(ve - 1) != '"' || out_cap == 0) return -1;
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

// ---- Schema & Migrations ----------------------------------------------------------------------

static int market_init_schema(market_state *st, char *err, size_t err_cap) {
	static const char *const STMTS[] = {
	    "CREATE TABLE IF NOT EXISTS roblox_schema_migrations ("
	    "module TEXT NOT NULL,"
	    "version INTEGER NOT NULL,"
	    "applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "PRIMARY KEY (module, version)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS roblox_market_balances ("
	    "account_id BIGINT PRIMARY KEY CHECK (account_id > 0),"
	    "balance_units BIGINT NOT NULL DEFAULT 0 CHECK (balance_units >= 0),"
	    "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()"
	    ");",

	    "CREATE TABLE IF NOT EXISTS roblox_market_listings ("
	    "listing_id BIGSERIAL PRIMARY KEY,"
	    "seller_account_id BIGINT NOT NULL CHECK (seller_account_id > 0),"
	    "item_type TEXT NOT NULL CHECK (item_type IN ('place', 'room_item')),"
	    "place_id BIGINT NOT NULL CHECK (place_id > 0),"
	    "item_key TEXT NOT NULL DEFAULT '',"
	    "title TEXT NOT NULL,"
	    "price_units BIGINT NOT NULL CHECK (price_units > 0),"
	    "quantity_total INTEGER NOT NULL CHECK (quantity_total > 0),"
	    "quantity_remaining INTEGER NOT NULL CHECK (quantity_remaining >= 0 AND quantity_remaining <= quantity_total),"
	    "status TEXT NOT NULL DEFAULT 'active' CHECK (status IN ('active', 'sold', 'cancelled')),"
	    "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "CHECK ((item_type = 'place' AND item_key = '') OR (item_type = 'room_item' AND item_key <> ''))"
	    ");",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_market_listings_active "
	    "ON roblox_market_listings (created_at DESC, listing_id DESC) "
	    "WHERE status = 'active';",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_market_listings_place "
	    "ON roblox_market_listings (place_id, item_type, price_units ASC, listing_id ASC) "
	    "WHERE status = 'active';",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_market_listings_seller "
	    "ON roblox_market_listings (seller_account_id, created_at DESC, listing_id DESC);",

	    "CREATE TABLE IF NOT EXISTS roblox_market_trades ("
	    "trade_id BIGSERIAL PRIMARY KEY,"
	    "buyer_account_id BIGINT NOT NULL CHECK (buyer_account_id > 0),"
	    "seller_account_id BIGINT NOT NULL CHECK (seller_account_id > 0),"
	    "listing_id BIGINT NOT NULL REFERENCES roblox_market_listings(listing_id),"
	    "item_type TEXT NOT NULL CHECK (item_type IN ('place', 'room_item')),"
	    "place_id BIGINT NOT NULL CHECK (place_id > 0),"
	    "item_key TEXT NOT NULL DEFAULT '',"
	    "quantity INTEGER NOT NULL CHECK (quantity > 0),"
	    "unit_price_units BIGINT NOT NULL CHECK (unit_price_units > 0),"
	    "total_price_units BIGINT NOT NULL CHECK (total_price_units > 0),"
	    "idempotency_key TEXT NOT NULL,"
	    "status TEXT NOT NULL DEFAULT 'committed' CHECK (status IN ('committed')),"
	    "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "CHECK (buyer_account_id <> seller_account_id)"
	    ");",

	    // Database-enforced idempotency: retries with the same key cannot double-spend.
	    "CREATE UNIQUE INDEX IF NOT EXISTS idx_roblox_market_trades_idem "
	    "ON roblox_market_trades (buyer_account_id, idempotency_key);",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_market_trades_buyer "
	    "ON roblox_market_trades (buyer_account_id, created_at DESC, trade_id DESC);",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_market_trades_seller "
	    "ON roblox_market_trades (seller_account_id, created_at DESC, trade_id DESC);",

	    "CREATE TABLE IF NOT EXISTS roblox_market_ledger ("
	    "ledger_id BIGSERIAL PRIMARY KEY,"
	    "trade_id BIGINT REFERENCES roblox_market_trades(trade_id),"
	    "account_id BIGINT NOT NULL CHECK (account_id > 0),"
	    "entry_type TEXT NOT NULL CHECK (entry_type IN ('trade_debit', 'trade_credit', 'grant')),"
	    "delta_units BIGINT NOT NULL CHECK (delta_units <> 0),"
	    "balance_after_units BIGINT NOT NULL CHECK (balance_after_units >= 0),"
	    "idempotency_key TEXT NOT NULL,"
	    "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()"
	    ");",

	    "CREATE UNIQUE INDEX IF NOT EXISTS idx_roblox_market_ledger_trade_side "
	    "ON roblox_market_ledger (trade_id, account_id, entry_type) "
	    "WHERE trade_id IS NOT NULL;",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_market_ledger_account "
	    "ON roblox_market_ledger (account_id, created_at DESC, ledger_id DESC);",

	    // Append-only guard: ledger rows are written once and cannot be updated or deleted.
	    "CREATE OR REPLACE FUNCTION roblox_market_ledger_no_mutate() RETURNS TRIGGER AS $$ "
	    "BEGIN "
	    "RAISE EXCEPTION 'roblox_market_ledger is append-only'; "
	    "END; "
	    "$$ LANGUAGE plpgsql;",

	    "DROP TRIGGER IF EXISTS trg_roblox_market_ledger_no_mutate ON roblox_market_ledger;",

	    "CREATE TRIGGER trg_roblox_market_ledger_no_mutate "
	    "BEFORE UPDATE OR DELETE ON roblox_market_ledger "
	    "FOR EACH ROW EXECUTE FUNCTION roblox_market_ledger_no_mutate();",

	    "CREATE TABLE IF NOT EXISTS roblox_market_ownership ("
	    "account_id BIGINT NOT NULL CHECK (account_id > 0),"
	    "item_type TEXT NOT NULL CHECK (item_type IN ('place', 'room_item')),"
	    "place_id BIGINT NOT NULL CHECK (place_id > 0),"
	    "item_key TEXT NOT NULL DEFAULT '',"
	    "quantity INTEGER NOT NULL CHECK (quantity > 0),"
	    "last_trade_id BIGINT REFERENCES roblox_market_trades(trade_id),"
	    "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "PRIMARY KEY (account_id, item_type, place_id, item_key)"
	    ");",

	    ("INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_market', 1) "
	     "ON CONFLICT (module, version) DO NOTHING;"),

	    // Migration v2: expanded item categories, listing metadata, P2P trade offers, and RAP index.
	    "ALTER TABLE roblox_market_listings ADD COLUMN IF NOT EXISTS category TEXT NOT NULL DEFAULT 'general';",
	    "ALTER TABLE roblox_market_listings ADD COLUMN IF NOT EXISTS subcategory TEXT NOT NULL DEFAULT '';",
	    "ALTER TABLE roblox_market_listings ADD COLUMN IF NOT EXISTS description TEXT NOT NULL DEFAULT '';",
	    "ALTER TABLE roblox_market_listings ADD COLUMN IF NOT EXISTS thumbnail_url TEXT NOT NULL DEFAULT '';",
	    "ALTER TABLE roblox_market_listings ADD COLUMN IF NOT EXISTS is_limited BOOLEAN NOT NULL DEFAULT FALSE;",

	    ("DO $$ DECLARE r RECORD; BEGIN "
	     "FOR r IN SELECT conname, conrelid::regclass AS tbl FROM pg_constraint "
	     "WHERE contype = 'c' AND conrelid IN ('roblox_market_listings'::regclass, "
	     "'roblox_market_trades'::regclass, 'roblox_market_ownership'::regclass, 'roblox_market_ledger'::regclass) "
	     "AND (pg_get_constraintdef(oid) LIKE '%item_type%' OR pg_get_constraintdef(oid) LIKE '%entry_type%') "
	     "LOOP EXECUTE format('ALTER TABLE %s DROP CONSTRAINT IF EXISTS %I', r.tbl, r.conname); END LOOP; END $$;"),

	    ("ALTER TABLE roblox_market_listings ADD CONSTRAINT chk_market_listings_item_type "
	     "CHECK (item_type IN ('place','room_item','hat','shirt','pants','face','gear','bundle','game_pass','limited'));"),
	    ("ALTER TABLE roblox_market_listings ADD CONSTRAINT chk_market_listings_item_key "
	     "CHECK ((item_type = 'place' AND item_key = '') OR (item_type <> 'place' AND item_key <> ''));"),

	    ("ALTER TABLE roblox_market_trades ADD CONSTRAINT chk_market_trades_item_type "
	     "CHECK (item_type IN ('place','room_item','hat','shirt','pants','face','gear','bundle','game_pass','limited'));"),

	    ("ALTER TABLE roblox_market_ownership ADD CONSTRAINT chk_market_ownership_item_type "
	     "CHECK (item_type IN ('place','room_item','hat','shirt','pants','face','gear','bundle','game_pass','limited'));"),

	    ("ALTER TABLE roblox_market_ledger ADD CONSTRAINT chk_market_ledger_entry_type "
	     "CHECK (entry_type IN ('trade_debit','trade_credit','grant','p2p_debit','p2p_credit'));"),

	    ("CREATE TABLE IF NOT EXISTS roblox_market_trade_offers ("
	     "offer_id BIGSERIAL PRIMARY KEY,"
	     "proposer_account_id BIGINT NOT NULL CHECK (proposer_account_id > 0),"
	     "recipient_account_id BIGINT NOT NULL CHECK (recipient_account_id > 0),"
	     "offer_item_type TEXT NOT NULL CHECK (offer_item_type IN "
	     "('place','room_item','hat','shirt','pants','face','gear','bundle','game_pass','limited')),"
	     "offer_place_id BIGINT NOT NULL CHECK (offer_place_id > 0),"
	     "offer_item_key TEXT NOT NULL DEFAULT '',"
	     "offer_quantity INTEGER NOT NULL DEFAULT 1 CHECK (offer_quantity > 0),"
	     "offer_robux_units BIGINT NOT NULL DEFAULT 0 CHECK (offer_robux_units >= 0),"
	     "request_item_type TEXT NOT NULL CHECK (request_item_type IN "
	     "('place','room_item','hat','shirt','pants','face','gear','bundle','game_pass','limited')),"
	     "request_place_id BIGINT NOT NULL CHECK (request_place_id > 0),"
	     "request_item_key TEXT NOT NULL DEFAULT '',"
	     "request_quantity INTEGER NOT NULL DEFAULT 1 CHECK (request_quantity > 0),"
	     "request_robux_units BIGINT NOT NULL DEFAULT 0 CHECK (request_robux_units >= 0),"
	     "parent_offer_id BIGINT REFERENCES roblox_market_trade_offers(offer_id),"
	     "status TEXT NOT NULL DEFAULT 'pending' CHECK (status IN ('pending','accepted','declined','countered','cancelled')),"
	     "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	     "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	     "CHECK (proposer_account_id <> recipient_account_id)"
	     ");"),

	    "ALTER TABLE roblox_market_ledger ADD COLUMN IF NOT EXISTS offer_id BIGINT REFERENCES roblox_market_trade_offers(offer_id);",

	    ("CREATE INDEX IF NOT EXISTS idx_roblox_market_listings_cat "
	     "ON roblox_market_listings (category, price_units ASC, listing_id ASC) WHERE status = 'active';"),

	    ("CREATE INDEX IF NOT EXISTS idx_roblox_market_trades_item_rap "
	     "ON roblox_market_trades (item_key, created_at DESC) WHERE item_key <> '';"),

	    ("CREATE INDEX IF NOT EXISTS idx_roblox_market_offers_recipient "
	     "ON roblox_market_trade_offers (recipient_account_id, status, created_at DESC, offer_id DESC);"),

	    ("CREATE INDEX IF NOT EXISTS idx_roblox_market_offers_proposer "
	     "ON roblox_market_trade_offers (proposer_account_id, status, created_at DESC, offer_id DESC);"),

	    ("INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_market', 2) "
	     "ON CONFLICT (module, version) DO NOTHING;"),

	    // Migration v3: optional group_id on listings for group stores.
	    "ALTER TABLE roblox_market_listings ADD COLUMN IF NOT EXISTS group_id BIGINT;",
	    ("CREATE INDEX IF NOT EXISTS idx_roblox_market_listings_group "
	     "ON roblox_market_listings (group_id, created_at DESC, listing_id DESC) "
	     "WHERE status = 'active' AND group_id IS NOT NULL;"),
	    ("INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_market', 3) "
	     "ON CONFLICT (module, version) DO NOTHING;"),
	};

	for (size_t i = 0; i < sizeof(STMTS) / sizeof(STMTS[0]); i++) {
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (pg_exec(st->pg, STMTS[i], 0, NULL, &res) != 0) {
			if (err && err_cap > 0) {
				snprintf(err, err_cap, "market migration %zu failed: %s", i, res.err[0] ? res.err : "pg error");
			}
			pg_result_free(&res);
			return -1;
		}
		pg_result_free(&res);
	}
	st->schema_ready = 1;
	return 0;
}

// ---- JSON serializers -------------------------------------------------------------------------

#define SELECT_LISTING_COLS                                                                   \
	"listing_id::text, seller_account_id::text, item_type, place_id::text, item_key, title, " \
	"price_units::text, quantity_total::text, quantity_remaining::text, status, "             \
	"to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "              \
	"to_char(updated_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "              \
	"to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.US\"Z\"'), "           \
	"category, subcategory, description, thumbnail_url, is_limited::text, COALESCE(group_id::text, 'null')"

static int append_listing_json(hw_buf *b, const hw_app_pg_row *r) {
	if (!r || r->col_count < 19) return -1;
	int is_lim = (r->cols[17] && (r->cols[17][0] == 't' || r->cols[17][0] == '1'));
	if (buf_puts(b, "{\"listingId\":") != 0 || buf_puts(b, r->cols[0] ? r->cols[0] : "0") != 0 ||
	    buf_puts(b, ",\"sellerAccountId\":") != 0 || buf_puts(b, r->cols[1] ? r->cols[1] : "0") != 0 ||
	    buf_puts(b, ",\"groupId\":") != 0 || buf_puts(b, r->cols[18] ? r->cols[18] : "null") != 0 ||
	    buf_puts(b, ",\"itemType\":") != 0 || buf_json_str(b, r->cols[2] ? r->cols[2] : "") != 0 ||
	    buf_puts(b, ",\"placeId\":") != 0 || buf_puts(b, r->cols[3] ? r->cols[3] : "0") != 0 ||
	    buf_puts(b, ",\"itemKey\":") != 0 || buf_json_str(b, r->cols[4] ? r->cols[4] : "") != 0 ||
	    buf_puts(b, ",\"title\":") != 0 || buf_json_str(b, r->cols[5] ? r->cols[5] : "") != 0 ||
	    buf_puts(b, ",\"category\":") != 0 || buf_json_str(b, r->cols[13] ? r->cols[13] : "general") != 0 ||
	    buf_puts(b, ",\"subcategory\":") != 0 || buf_json_str(b, r->cols[14] ? r->cols[14] : "") != 0 ||
	    buf_puts(b, ",\"description\":") != 0 || buf_json_str(b, r->cols[15] ? r->cols[15] : "") != 0 ||
	    buf_puts(b, ",\"thumbnail\":") != 0 || buf_json_str(b, r->cols[16] ? r->cols[16] : "") != 0 ||
	    buf_puts(b, ",\"isLimited\":") != 0 || buf_puts(b, is_lim ? "true" : "false") != 0 ||
	    buf_puts(b, ",\"priceUnits\":") != 0 || buf_puts(b, r->cols[6] ? r->cols[6] : "0") != 0 ||
	    buf_puts(b, ",\"quantityTotal\":") != 0 || buf_puts(b, r->cols[7] ? r->cols[7] : "0") != 0 ||
	    buf_puts(b, ",\"quantityRemaining\":") != 0 || buf_puts(b, r->cols[8] ? r->cols[8] : "0") != 0 ||
	    buf_puts(b, ",\"status\":") != 0 || buf_json_str(b, r->cols[9] ? r->cols[9] : "") != 0 ||
	    buf_puts(b, ",\"createdAt\":") != 0 || buf_json_str(b, r->cols[10] ? r->cols[10] : "") != 0 ||
	    buf_puts(b, ",\"updatedAt\":") != 0 || buf_json_str(b, r->cols[11] ? r->cols[11] : "") != 0 ||
	    buf_putc(b, '}') != 0) {
		return -1;
	}
	return 0;
}

#define SELECT_TRADE_COLS                                                                                    \
	"trade_id::text, buyer_account_id::text, seller_account_id::text, listing_id::text, "                    \
	"item_type, place_id::text, item_key, quantity::text, unit_price_units::text, total_price_units::text, " \
	"idempotency_key, status, to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')"

static int append_trade_json(hw_buf *b, const hw_app_pg_row *r, int idempotent_replay) {
	if (!r || r->col_count < 13) return -1;
	if (buf_puts(b, "{\"tradeId\":") != 0 || buf_puts(b, r->cols[0] ? r->cols[0] : "0") != 0 ||
	    buf_puts(b, ",\"buyerAccountId\":") != 0 || buf_puts(b, r->cols[1] ? r->cols[1] : "0") != 0 ||
	    buf_puts(b, ",\"sellerAccountId\":") != 0 || buf_puts(b, r->cols[2] ? r->cols[2] : "0") != 0 ||
	    buf_puts(b, ",\"listingId\":") != 0 || buf_puts(b, r->cols[3] ? r->cols[3] : "0") != 0 ||
	    buf_puts(b, ",\"itemType\":") != 0 || buf_json_str(b, r->cols[4] ? r->cols[4] : "") != 0 ||
	    buf_puts(b, ",\"placeId\":") != 0 || buf_puts(b, r->cols[5] ? r->cols[5] : "0") != 0 ||
	    buf_puts(b, ",\"itemKey\":") != 0 || buf_json_str(b, r->cols[6] ? r->cols[6] : "") != 0 ||
	    buf_puts(b, ",\"quantity\":") != 0 || buf_puts(b, r->cols[7] ? r->cols[7] : "0") != 0 ||
	    buf_puts(b, ",\"unitPriceUnits\":") != 0 || buf_puts(b, r->cols[8] ? r->cols[8] : "0") != 0 ||
	    buf_puts(b, ",\"totalPriceUnits\":") != 0 || buf_puts(b, r->cols[9] ? r->cols[9] : "0") != 0 ||
	    buf_puts(b, ",\"idempotencyKey\":") != 0 || buf_json_str(b, r->cols[10] ? r->cols[10] : "") != 0 ||
	    buf_puts(b, ",\"status\":") != 0 || buf_json_str(b, r->cols[11] ? r->cols[11] : "committed") != 0 ||
	    buf_puts(b, ",\"idempotentReplay\":") != 0 || buf_puts(b, idempotent_replay ? "true" : "false") != 0 ||
	    buf_puts(b, ",\"createdAt\":") != 0 || buf_json_str(b, r->cols[12] ? r->cols[12] : "") != 0 ||
	    buf_putc(b, '}') != 0) {
		return -1;
	}
	return 0;
}

// ---- HTTP Handlers ----------------------------------------------------------------------------

static int handle_health(const market_state *st, hw_app_http_resp *resp) {
	char body[160];
	snprintf(body, sizeof(body), "{\"ok\":true,\"module\":\"roblox_market\",\"pg\":%s,\"schemaReady\":%s}",
	         st->pg ? "true" : "false", st->schema_ready ? "true" : "false");
	hw_app_http_resp_set_json(resp, 200, body);
	return 1;
}

static int parse_limit(const char *query, int *limit_out) {
	*limit_out = HW_ROBLOX_MARKET_DEFAULT_LIMIT;
	char buf[32];
	int f = query_param(query, "limit", buf, sizeof(buf));
	if (f < 0) return -1;
	if (f == 0 || !buf[0]) return 0;
	int64_t v = 0;
	if (parse_i64(buf, &v) != 0 || v < 1) return -1;
	if (v > HW_ROBLOX_MARKET_MAX_LIMIT) v = HW_ROBLOX_MARKET_MAX_LIMIT;
	*limit_out = (int)v;
	return 0;
}

// GET
// /roblox/market/listings?place_id=&item_type=&category=&subcategory=&q=&min_price=&max_price=&seller_id=&limited=&sort=newest|price_asc|price_desc&limit=20&cursor=...
static int handle_list_listings(const market_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int limit = HW_ROBLOX_MARKET_DEFAULT_LIMIT;
	if (parse_limit(req->query, &limit) != 0) return resp_err(resp, 400, "invalid limit parameter");

	char pid_buf[32] = "";
	int pf = query_param(req->query, "place_id", pid_buf, sizeof(pid_buf));
	if (pf < 0) return resp_err(resp, 400, "invalid place_id");
	int has_pid = (pf == 1 && pid_buf[0] != '\0');
	int64_t pid = 0;
	if (has_pid && (parse_i64(pid_buf, &pid) != 0 || pid <= 0)) {
		return resp_err(resp, 400, "place_id must be positive");
	}

	char type_buf[32] = "";
	int tf = query_param(req->query, "item_type", type_buf, sizeof(type_buf));
	if (tf < 0) return resp_err(resp, 400, "invalid item_type");
	int has_type = (tf == 1 && type_buf[0] != '\0');
	if (has_type && !valid_item_type(type_buf)) {
		return resp_err(resp, 400, "invalid item_type");
	}

	char cat_buf[40] = "";
	int catf = query_param(req->query, "category", cat_buf, sizeof(cat_buf));
	if (catf < 0) return resp_err(resp, 400, "invalid category");
	int has_cat = (catf == 1 && cat_buf[0] != '\0');
	if (has_cat) {
		for (char *c = cat_buf; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!valid_category(cat_buf)) return resp_err(resp, 400, "invalid category format");
	}

	char subcat_buf[40] = "";
	int scf = query_param(req->query, "subcategory", subcat_buf, sizeof(subcat_buf));
	if (scf < 0) return resp_err(resp, 400, "invalid subcategory");
	int has_subcat = (scf == 1 && subcat_buf[0] != '\0');
	if (has_subcat) {
		for (char *c = subcat_buf; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!valid_category(subcat_buf)) return resp_err(resp, 400, "invalid subcategory format");
	}

	char q_buf[128] = "";
	int qf = query_param(req->query, "q", q_buf, sizeof(q_buf));
	if (qf < 0) return resp_err(resp, 400, "invalid q");
	int has_q = (qf == 1 && q_buf[0] != '\0');
	char q_like[264] = "";
	if (has_q) {
		size_t o = 0;
		q_like[o++] = '%';
		for (const unsigned char *p = (const unsigned char *)q_buf; *p && o + 3 < sizeof(q_like); p++) {
			char ch = (char)tolower(*p);
			if (ch == '%' || ch == '_' || ch == '\\') q_like[o++] = '\\';
			q_like[o++] = ch;
		}
		q_like[o++] = '%';
		q_like[o] = '\0';
	}

	char minp_buf[32] = "";
	int minf = query_param(req->query, "min_price", minp_buf, sizeof(minp_buf));
	if (minf < 0) return resp_err(resp, 400, "invalid min_price");
	int has_minp = (minf == 1 && minp_buf[0] != '\0');
	int64_t minp = 0;
	if (has_minp && (parse_i64(minp_buf, &minp) != 0 || minp < 0)) return resp_err(resp, 400, "invalid min_price");

	char maxp_buf[32] = "";
	int maxf = query_param(req->query, "max_price", maxp_buf, sizeof(maxp_buf));
	if (maxf < 0) return resp_err(resp, 400, "invalid max_price");
	int has_maxp = (maxf == 1 && maxp_buf[0] != '\0');
	int64_t maxp = 0;
	if (has_maxp && (parse_i64(maxp_buf, &maxp) != 0 || maxp < 0)) return resp_err(resp, 400, "invalid max_price");

	char seller_buf[32] = "";
	int self = query_param(req->query, "seller_id", seller_buf, sizeof(seller_buf));
	if (self < 0) return resp_err(resp, 400, "invalid seller_id");
	int has_seller = (self == 1 && seller_buf[0] != '\0');
	int64_t seller_id = 0;
	if (has_seller && (parse_i64(seller_buf, &seller_id) != 0 || seller_id <= 0)) {
		return resp_err(resp, 400, "seller_id must be positive");
	}

	char lim_flag[16] = "";
	int lf = query_param(req->query, "limited", lim_flag, sizeof(lim_flag));
	if (lf < 0) return resp_err(resp, 400, "invalid limited");
	int has_lim_flag = (lf == 1 && lim_flag[0] != '\0');
	if (has_lim_flag && strcmp(lim_flag, "true") != 0 && strcmp(lim_flag, "false") != 0) {
		return resp_err(resp, 400, "limited must be true or false");
	}

	char sort_buf[24] = "newest";
	int sortf = query_param(req->query, "sort", sort_buf, sizeof(sort_buf));
	if (sortf < 0) return resp_err(resp, 400, "invalid sort");
	if (sortf == 0 || !sort_buf[0]) snprintf(sort_buf, sizeof(sort_buf), "newest");
	enum {
		LSORT_NEWEST = 0,
		LSORT_PRICE_ASC = 1,
		LSORT_PRICE_DESC = 2
	} lsort = LSORT_NEWEST;
	if (strcmp(sort_buf, "newest") == 0) {
		lsort = LSORT_NEWEST;
	} else if (strcmp(sort_buf, "price_asc") == 0) {
		lsort = LSORT_PRICE_ASC;
	} else if (strcmp(sort_buf, "price_desc") == 0) {
		lsort = LSORT_PRICE_DESC;
	} else {
		return resp_err(resp, 400, "sort must be newest, price_asc, or price_desc");
	}

	char cursor_buf[96] = "";
	int cf = query_param(req->query, "cursor", cursor_buf, sizeof(cursor_buf));
	if (cf < 0) return resp_err(resp, 400, "invalid cursor");
	int has_cursor = (cf == 1 && cursor_buf[0] != '\0');
	char cur_a[48] = "";
	char cur_id[32] = "";
	if (has_cursor) {
		char *sep = strchr(cursor_buf, '|');
		int64_t lid = 0;
		if (!sep) return resp_err(resp, 400, "malformed cursor");
		*sep = '\0';
		if (parse_i64(sep + 1, &lid) != 0 || lid <= 0) return resp_err(resp, 400, "malformed cursor");
		if (lsort == LSORT_NEWEST) {
			if (strlen(cursor_buf) < 19 || strlen(cursor_buf) > 40) return resp_err(resp, 400, "malformed cursor");
			snprintf(cur_a, sizeof(cur_a), "%s", cursor_buf);
		} else {
			int64_t pv = 0;
			if (parse_i64(cursor_buf, &pv) != 0 || pv <= 0) return resp_err(resp, 400, "malformed cursor");
			snprintf(cur_a, sizeof(cur_a), "%" PRId64, pv);
		}
		snprintf(cur_id, sizeof(cur_id), "%" PRId64, lid);
	}

	char gid_buf[32] = "";
	int gf = query_param(req->query, "group_id", gid_buf, sizeof(gid_buf));
	if (gf < 0) return resp_err(resp, 400, "invalid group_id");
	if (gf == 0 || !gid_buf[0]) {
		gf = query_param(req->query, "groupId", gid_buf, sizeof(gid_buf));
		if (gf < 0) return resp_err(resp, 400, "invalid groupId");
	}
	int has_group = (gf == 1 && gid_buf[0] != '\0');
	int64_t gid_val = 0;
	if (has_group && (parse_i64(gid_buf, &gid_val) != 0 || gid_val <= 0)) {
		return resp_err(resp, 400, "group_id must be positive");
	}

	char limit_str[16];
	snprintf(limit_str, sizeof(limit_str), "%d", limit + 1);

	const char *params[16];
	int nparams = 0;
	hw_buf sql;
	hw_buf_init(&sql);
	if (buf_puts(&sql, "SELECT " SELECT_LISTING_COLS " FROM roblox_market_listings WHERE status = 'active'") != 0) {
		hw_buf_free(&sql);
		return -1;
	}
	if (has_group) {
		char pnum[32];
		params[nparams++] = gid_buf;
		snprintf(pnum, sizeof(pnum), " AND group_id = $%d::bigint", nparams);
		if (buf_puts(&sql, pnum) != 0) goto sql_fail;
	}
	if (has_pid) {
		char pnum[32];
		params[nparams++] = pid_buf;
		snprintf(pnum, sizeof(pnum), " AND place_id = $%d::bigint", nparams);
		if (buf_puts(&sql, pnum) != 0) goto sql_fail;
	}
	if (has_type) {
		char pnum[32];
		params[nparams++] = type_buf;
		snprintf(pnum, sizeof(pnum), " AND item_type = $%d", nparams);
		if (buf_puts(&sql, pnum) != 0) goto sql_fail;
	}
	if (has_cat) {
		char pnum[32];
		params[nparams++] = cat_buf;
		snprintf(pnum, sizeof(pnum), " AND category = $%d", nparams);
		if (buf_puts(&sql, pnum) != 0) goto sql_fail;
	}
	if (has_subcat) {
		char pnum[32];
		params[nparams++] = subcat_buf;
		snprintf(pnum, sizeof(pnum), " AND subcategory = $%d", nparams);
		if (buf_puts(&sql, pnum) != 0) goto sql_fail;
	}
	if (has_q) {
		char pnum[96];
		params[nparams++] = q_like;
		snprintf(pnum, sizeof(pnum), " AND (lower(title) LIKE $%d OR lower(description) LIKE $%d)", nparams, nparams);
		if (buf_puts(&sql, pnum) != 0) goto sql_fail;
	}
	if (has_minp) {
		char pnum[32];
		params[nparams++] = minp_buf;
		snprintf(pnum, sizeof(pnum), " AND price_units >= $%d::bigint", nparams);
		if (buf_puts(&sql, pnum) != 0) goto sql_fail;
	}
	if (has_maxp) {
		char pnum[32];
		params[nparams++] = maxp_buf;
		snprintf(pnum, sizeof(pnum), " AND price_units <= $%d::bigint", nparams);
		if (buf_puts(&sql, pnum) != 0) goto sql_fail;
	}
	if (has_seller) {
		char pnum[40];
		params[nparams++] = seller_buf;
		snprintf(pnum, sizeof(pnum), " AND seller_account_id = $%d::bigint", nparams);
		if (buf_puts(&sql, pnum) != 0) goto sql_fail;
	}
	if (has_lim_flag) {
		char pnum[32];
		params[nparams++] = lim_flag;
		snprintf(pnum, sizeof(pnum), " AND is_limited = $%d::bool", nparams);
		if (buf_puts(&sql, pnum) != 0) goto sql_fail;
	}
	if (has_cursor) {
		char pnum[144];
		int p1 = ++nparams;
		params[p1 - 1] = cur_a;
		int p2 = ++nparams;
		params[p2 - 1] = cur_id;
		if (lsort == LSORT_NEWEST) {
			snprintf(
			    pnum, sizeof(pnum),
			    " AND (created_at < $%d::timestamptz OR (created_at = $%d::timestamptz AND listing_id < $%d::bigint))",
			    p1, p1, p2);
		} else if (lsort == LSORT_PRICE_ASC) {
			snprintf(pnum, sizeof(pnum),
			         " AND (price_units > $%d::bigint OR (price_units = $%d::bigint AND listing_id > $%d::bigint))", p1,
			         p1, p2);
		} else {
			snprintf(pnum, sizeof(pnum),
			         " AND (price_units < $%d::bigint OR (price_units = $%d::bigint AND listing_id < $%d::bigint))", p1,
			         p1, p2);
		}
		if (buf_puts(&sql, pnum) != 0) goto sql_fail;
	}
	{
		char tail[96];
		int plim = ++nparams;
		params[plim - 1] = limit_str;
		if (lsort == LSORT_NEWEST) {
			snprintf(tail, sizeof(tail), " ORDER BY created_at DESC, listing_id DESC LIMIT $%d::int", plim);
		} else if (lsort == LSORT_PRICE_ASC) {
			snprintf(tail, sizeof(tail), " ORDER BY price_units ASC, listing_id ASC LIMIT $%d::int", plim);
		} else {
			snprintf(tail, sizeof(tail), " ORDER BY price_units DESC, listing_id DESC LIMIT $%d::int", plim);
		}
		if (buf_puts(&sql, tail) != 0) goto sql_fail;
	}
	if (buf_putc(&sql, '\0') != 0) goto sql_fail;

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, (const char *)hw_buf_head(&sql), nparams, params, &res) != 0) {
		HW_WARN("roblox_market", "list listings failed: %s", res.err);
		pg_result_free(&res);
		hw_buf_free(&sql);
		return resp_err(resp, 500, "listings query failed");
	}
	hw_buf_free(&sql);

	int has_more = (res.row_count > (size_t)limit);
	size_t emit = has_more ? (size_t)limit : res.row_count;

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"sort\":") != 0 || buf_json_str(&b, sort_buf) != 0 || buf_puts(&b, ",\"limit\":") != 0) {
		goto out_fail;
	}
	char lhdr[32];
	snprintf(lhdr, sizeof(lhdr), "%d,\"listings\":[", limit);
	if (buf_puts(&b, lhdr) != 0) goto out_fail;
	for (size_t i = 0; i < emit; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto out_fail;
		if (append_listing_json(&b, &res.rows[i]) != 0) goto out_fail;
	}
	if (buf_puts(&b, "],\"hasMore\":") != 0 || buf_puts(&b, has_more ? "true" : "false") != 0 ||
	    buf_puts(&b, ",\"nextCursor\":") != 0) {
		goto out_fail;
	}
	if (has_more && emit > 0) {
		const hw_app_pg_row *last = &res.rows[emit - 1];
		char nc[96];
		if (lsort == LSORT_NEWEST) {
			snprintf(nc, sizeof(nc), "%s|%s", last->cols[12] ? last->cols[12] : "",
			         last->cols[0] ? last->cols[0] : "0");
		} else {
			snprintf(nc, sizeof(nc), "%s|%s", last->cols[6] ? last->cols[6] : "0", last->cols[0] ? last->cols[0] : "0");
		}
		if (buf_json_str(&b, nc) != 0) goto out_fail;
	} else {
		if (buf_puts(&b, "null") != 0) goto out_fail;
	}
	if (buf_putc(&b, '}') != 0) goto out_fail;

	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;

sql_fail:
	hw_buf_free(&sql);
	return -1;
out_fail:
	pg_result_free(&res);
	hw_buf_free(&b);
	return -1;
}

// GET /roblox/market/listings/<id>
static int handle_get_listing(const market_state *st, const char *id_str, hw_app_http_resp *resp) {
	int64_t lid = 0;
	if (parse_i64(id_str, &lid) != 0 || lid <= 0) return resp_err(resp, 400, "invalid listingId");
	char id_param[32];
	snprintf(id_param, sizeof(id_param), "%" PRId64, lid);
	const char *params[1] = {id_param};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "SELECT " SELECT_LISTING_COLS " FROM roblox_market_listings WHERE listing_id = $1::bigint";
	if (pg_exec(st->pg, sql, 1, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "listing lookup failed");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "listing not found");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (append_listing_json(&b, &res.rows[0]) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// POST /roblox/market/listings (authenticated seller)
static int handle_create_listing(const market_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_MARKET_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	const char *body = (const char *)req->body;
	char item_type[32] = "";
	char item_key[100] = "";
	char title[128] = "";
	char category[40] = "general";
	char subcategory[40] = "";
	char desc[1024] = "";
	char thumb[520] = "";
	int is_limited = 0;
	int64_t place_id = 0;
	int64_t price_units = 0;
	int64_t quantity = 1;

	if (json_get_string(body, req->body_len, "itemType", item_type, sizeof(item_type)) != 1 ||
	    !valid_item_type(item_type)) {
		return resp_err(resp, 400, "invalid itemType");
	}
	if (json_get_i64(body, req->body_len, "placeId", &place_id) != 1 || place_id <= 0) {
		return resp_err(resp, 400, "placeId must be a positive integer");
	}
	int kf = json_get_string(body, req->body_len, "itemKey", item_key, sizeof(item_key));
	if (kf < 0) return resp_err(resp, 400, "invalid itemKey");
	if (strcmp(item_type, "place") == 0) {
		if (item_key[0] != '\0') return resp_err(resp, 400, "itemKey must be empty for itemType place");
	} else {
		if (!valid_item_key(item_key)) return resp_err(resp, 400, "itemKey is required for non-place itemType");
	}
	if (json_get_string(body, req->body_len, "title", title, sizeof(title)) != 1 || !title[0]) {
		return resp_err(resp, 400, "title is required");
	}
	int catf = json_get_string(body, req->body_len, "category", category, sizeof(category));
	if (catf < 0) return resp_err(resp, 400, "invalid category");
	if (catf == 1 && category[0]) {
		for (char *c = category; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!valid_category(category)) return resp_err(resp, 400, "invalid category format");
	} else {
		snprintf(category, sizeof(category), "%s", item_type);
	}
	int scf = json_get_string(body, req->body_len, "subcategory", subcategory, sizeof(subcategory));
	if (scf < 0) return resp_err(resp, 400, "invalid subcategory");
	if (scf == 1 && subcategory[0]) {
		for (char *c = subcategory; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!valid_category(subcategory)) return resp_err(resp, 400, "invalid subcategory format");
	}
	if (json_get_string(body, req->body_len, "description", desc, sizeof(desc)) < 0) {
		return resp_err(resp, 400, "invalid description");
	}
	if (json_get_string(body, req->body_len, "thumbnail", thumb, sizeof(thumb)) < 0 || !valid_thumbnail(thumb)) {
		return resp_err(resp, 400, "invalid thumbnail url");
	}
	if (json_get_bool(body, req->body_len, "isLimited", &is_limited) < 0) {
		return resp_err(resp, 400, "invalid isLimited");
	}
	if (strcmp(item_type, "limited") == 0) is_limited = 1;
	if (json_get_i64(body, req->body_len, "priceUnits", &price_units) != 1 || price_units <= 0 ||
	    price_units > 1000000000LL) {
		return resp_err(resp, 400, "priceUnits must be between 1 and 1000000000");
	}
	int qf = json_get_i64(body, req->body_len, "quantity", &quantity);
	if (qf < 0 || quantity < 1 || quantity > 100000LL) {
		return resp_err(resp, 400, "quantity must be between 1 and 100000");
	}

	int64_t group_id = 0;
	int gf = json_get_i64(body, req->body_len, "groupId", &group_id);
	if (gf < 0 || (gf == 1 && group_id <= 0)) return resp_err(resp, 400, "invalid groupId");

	char seller_str[32], pid_str[32], price_str[32], qty_str[32], gid_str[32] = "";
	snprintf(seller_str, sizeof(seller_str), "%" PRId64, sess.account_id);
	snprintf(pid_str, sizeof(pid_str), "%" PRId64, place_id);
	snprintf(price_str, sizeof(price_str), "%" PRId64, price_units);
	snprintf(qty_str, sizeof(qty_str), "%" PRId64, quantity);
	if (gf == 1) snprintf(gid_str, sizeof(gid_str), "%" PRId64, group_id);

	const char *params[13] = {seller_str,
	                          item_type,
	                          pid_str,
	                          item_key,
	                          title,
	                          price_str,
	                          qty_str,
	                          category,
	                          subcategory,
	                          desc,
	                          thumb,
	                          is_limited ? "true" : "false",
	                          gf == 1 ? gid_str : NULL};
	const char *sql =
	    "INSERT INTO roblox_market_listings "
	    "(seller_account_id, item_type, place_id, item_key, title, price_units, quantity_total, quantity_remaining, "
	    "category, subcategory, description, thumbnail_url, is_limited, group_id) "
	    "VALUES ($1::bigint, $2, $3::bigint, $4, $5, $6::bigint, $7::int, $7::int, $8, $9, $10, $11, $12::bool, $13::bigint) "
	    "RETURNING " SELECT_LISTING_COLS;

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, sql, 13, params, &res) != 0) {
		HW_WARN("roblox_market", "create listing failed: %s", res.err);
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to create listing");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (res.row_count == 0 || append_listing_json(&b, &res.rows[0]) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 201, &b);
	hw_buf_free(&b);
	return rc;
}

// DELETE /roblox/market/listings/<id> (authenticated seller or admin)
static int handle_cancel_listing(const market_state *st, const hw_app_http_req *req, const char *id_str,
                                 hw_app_http_resp *resp) {
	int64_t lid = 0;
	if (parse_i64(id_str, &lid) != 0 || lid <= 0) return resp_err(resp, 400, "invalid listingId");

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char lid_str[32], aid_str[32];
	snprintf(lid_str, sizeof(lid_str), "%" PRId64, lid);
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	const char *params[3] = {lid_str, aid_str, sess.is_admin ? "true" : "false"};

	const char *sql =
	    "UPDATE roblox_market_listings SET status = 'cancelled', updated_at = NOW() "
	    "WHERE listing_id = $1::bigint AND status = 'active' AND (seller_account_id = $2::bigint OR $3::bool) "
	    "RETURNING " SELECT_LISTING_COLS;

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, sql, 3, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "cancel listing failed");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "active listing not found or not owned by caller");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (append_listing_json(&b, &res.rows[0]) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static void tx_rollback_and_release(hw_app_pg_pool *pg, void *conn) {
	hw_app_pg_result rb;
	memset(&rb, 0, sizeof(rb));
	(void)pg_exec_conn(pg, conn, "ROLLBACK", 0, NULL, &rb);
	pg_result_free(&rb);
	pg->ops->release_conn(pg->impl, conn);
}

// Lookup an existing committed trade by (buyer_account_id, idempotency_key) and emit replay JSON.
static int respond_idempotent_replay(const market_state *st, int64_t buyer_id, const char *idem_key,
                                     hw_app_http_resp *resp) {
	char bid_str[32];
	snprintf(bid_str, sizeof(bid_str), "%" PRId64, buyer_id);
	const char *params[2] = {bid_str, idem_key};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "SELECT " SELECT_TRADE_COLS
	                  " FROM roblox_market_trades WHERE buyer_account_id = $1::bigint AND idempotency_key = $2";
	if (pg_exec(st->pg, sql, 2, params, &res) != 0 || res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 409, "idempotency conflict");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (append_trade_json(&b, &res.rows[0], 1) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// POST /roblox/market/trades (authenticated buyer; atomic ACID transaction + unique idempotency key)
static int handle_execute_trade(const market_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_MARKET_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	if (!st->pg || !st->pg->ops || !st->pg->ops->acquire_conn || !st->pg->ops->exec_params_conn ||
	    !st->pg->ops->release_conn) {
		return resp_err(resp, 503, "postgres transactional pool unavailable");
	}

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	const char *body = (const char *)req->body;
	char idem_key[HW_ROBLOX_MARKET_MAX_IDEMPOTENCY + 2] = "";
	const char *hdr_idem = req_hdr(req, "Idempotency-Key");
	if (hdr_idem && hdr_idem[0]) {
		snprintf(idem_key, sizeof(idem_key), "%s", hdr_idem);
	} else {
		int jf = json_get_string(body, req->body_len, "idempotencyKey", idem_key, sizeof(idem_key));
		if (jf < 0) return resp_err(resp, 400, "invalid idempotencyKey");
	}
	if (!valid_idempotency_key(idem_key)) {
		return resp_err(resp, 400, "Idempotency-Key header (1..128 printable ASCII chars) is required");
	}

	int64_t listing_id = 0;
	int64_t quantity = 1;
	if (json_get_i64(body, req->body_len, "listingId", &listing_id) != 1 || listing_id <= 0) {
		return resp_err(resp, 400, "listingId must be a positive integer");
	}
	int qf = json_get_i64(body, req->body_len, "quantity", &quantity);
	if (qf < 0 || quantity < 1 || quantity > 100000LL) {
		return resp_err(resp, 400, "quantity must be between 1 and 100000");
	}

	// Fast-path idempotency check before acquiring a write transaction.
	char buyer_str[32];
	snprintf(buyer_str, sizeof(buyer_str), "%" PRId64, sess.account_id);
	{
		const char *p_chk[2] = {buyer_str, idem_key};
		hw_app_pg_result chk;
		memset(&chk, 0, sizeof(chk));
		const char *sql_chk = "SELECT " SELECT_TRADE_COLS
		                      " FROM roblox_market_trades WHERE buyer_account_id = $1::bigint AND idempotency_key = $2";
		if (pg_exec(st->pg, sql_chk, 2, p_chk, &chk) == 0 && chk.row_count > 0) {
			hw_buf b;
			hw_buf_init(&b);
			int ok = (append_trade_json(&b, &chk.rows[0], 1) == 0);
			pg_result_free(&chk);
			if (!ok) {
				hw_buf_free(&b);
				return -1;
			}
			int rc = resp_json_buf(resp, 200, &b);
			hw_buf_free(&b);
			return rc;
		}
		pg_result_free(&chk);
	}

	// Acquire a pinned Postgres connection for the ACID trade transaction.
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

	// 1. Lock the target listing row.
	char lid_str[32];
	snprintf(lid_str, sizeof(lid_str), "%" PRId64, listing_id);
	const char *p_lock[1] = {lid_str};
	const char *sql_lock = "SELECT seller_account_id::text, item_type, place_id::text, item_key, price_units::text, "
	                       "quantity_remaining::text, status "
	                       "FROM roblox_market_listings WHERE listing_id = $1::bigint FOR UPDATE";
	if (pg_exec_conn(st->pg, conn, sql_lock, 1, p_lock, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to lock listing");
	}
	if (res.row_count == 0 || res.rows[0].col_count < 7) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 404, "listing not found");
	}

	int64_t seller_id = 0, place_id = 0, unit_price = 0, qty_rem = 0;
	char item_type[32] = "";
	char item_key[100] = "";
	char status[32] = "";
	(void)parse_i64(res.rows[0].cols[0], &seller_id);
	snprintf(item_type, sizeof(item_type), "%s", res.rows[0].cols[1] ? res.rows[0].cols[1] : "");
	(void)parse_i64(res.rows[0].cols[2], &place_id);
	snprintf(item_key, sizeof(item_key), "%s", res.rows[0].cols[3] ? res.rows[0].cols[3] : "");
	(void)parse_i64(res.rows[0].cols[4], &unit_price);
	(void)parse_i64(res.rows[0].cols[5], &qty_rem);
	snprintf(status, sizeof(status), "%s", res.rows[0].cols[6] ? res.rows[0].cols[6] : "");
	pg_result_free(&res);

	if (strcmp(status, "active") != 0 || qty_rem < quantity) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 409, "listing unavailable or insufficient quantity");
	}
	if (seller_id == sess.account_id) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 400, "cannot buy own listing");
	}
	if (unit_price <= 0 || unit_price > INT64_MAX / quantity) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 400, "trade total overflow");
	}
	int64_t total_price = unit_price * quantity;

	// 2. Ensure balance rows exist and lock them in deterministic account_id ASC order.
	char seller_str[32];
	snprintf(seller_str, sizeof(seller_str), "%" PRId64, seller_id);
	const char *p_accts[2] = {buyer_str, seller_str};
	if (pg_exec_conn(st->pg, conn,
	                 "INSERT INTO roblox_market_balances (account_id, balance_units) "
	                 "VALUES ($1::bigint, 0), ($2::bigint, 0) ON CONFLICT (account_id) DO NOTHING",
	                 2, p_accts, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to prepare balance rows");
	}
	pg_result_free(&res);

	if (pg_exec_conn(st->pg, conn,
	                 "SELECT account_id::text, balance_units::text FROM roblox_market_balances "
	                 "WHERE account_id IN ($1::bigint, $2::bigint) ORDER BY account_id ASC FOR UPDATE",
	                 2, p_accts, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to lock balances");
	}
	int64_t buyer_bal = -1;
	int64_t seller_bal = -1;
	for (size_t i = 0; i < res.row_count; i++) {
		int64_t aid = 0, bal = 0;
		if (res.rows[i].col_count >= 2 && parse_i64(res.rows[i].cols[0], &aid) == 0 &&
		    parse_i64(res.rows[i].cols[1], &bal) == 0) {
			if (aid == sess.account_id) buyer_bal = bal;
			if (aid == seller_id) seller_bal = bal;
		}
	}
	pg_result_free(&res);

	if (buyer_bal < total_price) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 402, "insufficient balance");
	}
	if (seller_bal > INT64_MAX - total_price) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 409, "seller balance overflow");
	}

	// 3. Insert trade row with database-enforced UNIQUE(buyer_account_id, idempotency_key).
	char pid_str[32], qty_str[32], uprice_str[32], tprice_str[32];
	snprintf(pid_str, sizeof(pid_str), "%" PRId64, place_id);
	snprintf(qty_str, sizeof(qty_str), "%" PRId64, quantity);
	snprintf(uprice_str, sizeof(uprice_str), "%" PRId64, unit_price);
	snprintf(tprice_str, sizeof(tprice_str), "%" PRId64, total_price);

	const char *p_trade[10] = {buyer_str, seller_str, lid_str,    item_type,  pid_str,
	                           item_key,  qty_str,    uprice_str, tprice_str, idem_key};
	const char *sql_trade =
	    "INSERT INTO roblox_market_trades "
	    "(buyer_account_id, seller_account_id, listing_id, item_type, place_id, item_key, "
	    "quantity, unit_price_units, total_price_units, idempotency_key) "
	    "VALUES ($1::bigint, $2::bigint, $3::bigint, $4, $5::bigint, $6, $7::int, $8::bigint, $9::bigint, $10) "
	    "ON CONFLICT (buyer_account_id, idempotency_key) DO NOTHING "
	    "RETURNING " SELECT_TRADE_COLS;
	if (pg_exec_conn(st->pg, conn, sql_trade, 10, p_trade, &res) != 0) {
		HW_WARN("roblox_market", "insert trade failed: %s", res.err);
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to record trade");
	}
	if (res.row_count == 0) {
		// Concurrent duplicate idempotency key lost the unique index race: roll back and replay winner.
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return respond_idempotent_replay(st, sess.account_id, idem_key, resp);
	}

	// Save serialized receipt JSON before releasing `res`.
	char trade_id_str[32];
	snprintf(trade_id_str, sizeof(trade_id_str), "%s", res.rows[0].cols[0] ? res.rows[0].cols[0] : "0");
	hw_buf receipt;
	hw_buf_init(&receipt);
	if (append_trade_json(&receipt, &res.rows[0], 0) != 0) {
		pg_result_free(&res);
		hw_buf_free(&receipt);
		tx_rollback_and_release(st->pg, conn);
		return -1;
	}
	pg_result_free(&res);

	// 4. Update buyer & seller balances.
	int64_t buyer_after = buyer_bal - total_price;
	int64_t seller_after = seller_bal + total_price;
	char neg_total[32], buyer_after_str[32], seller_after_str[32];
	snprintf(neg_total, sizeof(neg_total), "%" PRId64, -total_price);
	snprintf(buyer_after_str, sizeof(buyer_after_str), "%" PRId64, buyer_after);
	snprintf(seller_after_str, sizeof(seller_after_str), "%" PRId64, seller_after);

	const char *p_bupd[2] = {tprice_str, buyer_str};
	if (pg_exec_conn(st->pg, conn,
	                 "UPDATE roblox_market_balances SET balance_units = balance_units - $1::bigint, updated_at = NOW() "
	                 "WHERE account_id = $2::bigint",
	                 2, p_bupd, &res) != 0) {
		pg_result_free(&res);
		hw_buf_free(&receipt);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to debit buyer");
	}
	pg_result_free(&res);

	const char *p_supd[2] = {tprice_str, seller_str};
	if (pg_exec_conn(st->pg, conn,
	                 "UPDATE roblox_market_balances SET balance_units = balance_units + $1::bigint, updated_at = NOW() "
	                 "WHERE account_id = $2::bigint",
	                 2, p_supd, &res) != 0) {
		pg_result_free(&res);
		hw_buf_free(&receipt);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to credit seller");
	}
	pg_result_free(&res);

	// 5. Write both immutable double-entry ledger rows (written once inside the same transaction).
	const char *p_l1[5] = {trade_id_str, buyer_str, neg_total, buyer_after_str, idem_key};
	if (pg_exec_conn(st->pg, conn,
	                 "INSERT INTO roblox_market_ledger "
	                 "(trade_id, account_id, entry_type, delta_units, balance_after_units, idempotency_key) "
	                 "VALUES ($1::bigint, $2::bigint, 'trade_debit', $3::bigint, $4::bigint, $5)",
	                 5, p_l1, &res) != 0) {
		pg_result_free(&res);
		hw_buf_free(&receipt);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to write buyer ledger row");
	}
	pg_result_free(&res);

	const char *p_l2[5] = {trade_id_str, seller_str, tprice_str, seller_after_str, idem_key};
	if (pg_exec_conn(st->pg, conn,
	                 "INSERT INTO roblox_market_ledger "
	                 "(trade_id, account_id, entry_type, delta_units, balance_after_units, idempotency_key) "
	                 "VALUES ($1::bigint, $2::bigint, 'trade_credit', $3::bigint, $4::bigint, $5)",
	                 5, p_l2, &res) != 0) {
		pg_result_free(&res);
		hw_buf_free(&receipt);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to write seller ledger row");
	}
	pg_result_free(&res);

	// 6. Decrement listing quantity remaining.
	const char *p_lupd[2] = {qty_str, lid_str};
	if (pg_exec_conn(st->pg, conn,
	                 "UPDATE roblox_market_listings SET quantity_remaining = quantity_remaining - $1::int, "
	                 "status = CASE WHEN quantity_remaining - $1::int = 0 THEN 'sold' ELSE 'active' END, "
	                 "updated_at = NOW() WHERE listing_id = $2::bigint",
	                 2, p_lupd, &res) != 0) {
		pg_result_free(&res);
		hw_buf_free(&receipt);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to update listing quantity");
	}
	pg_result_free(&res);

	// 7. Grant ownership to buyer.
	const char *p_own[6] = {buyer_str, item_type, pid_str, item_key, qty_str, trade_id_str};
	if (pg_exec_conn(st->pg, conn,
	                 "INSERT INTO roblox_market_ownership "
	                 "(account_id, item_type, place_id, item_key, quantity, last_trade_id, updated_at) "
	                 "VALUES ($1::bigint, $2, $3::bigint, $4, $5::int, $6::bigint, NOW()) "
	                 "ON CONFLICT (account_id, item_type, place_id, item_key) DO UPDATE SET "
	                 "quantity = roblox_market_ownership.quantity + EXCLUDED.quantity, "
	                 "last_trade_id = EXCLUDED.last_trade_id, updated_at = NOW()",
	                 6, p_own, &res) != 0) {
		pg_result_free(&res);
		hw_buf_free(&receipt);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to record ownership");
	}
	pg_result_free(&res);

	// 8. Commit transaction atomically.
	if (pg_exec_conn(st->pg, conn, "COMMIT", 0, NULL, &res) != 0) {
		HW_WARN("roblox_market", "commit trade failed: %s", res.err);
		pg_result_free(&res);
		hw_buf_free(&receipt);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to commit trade");
	}
	pg_result_free(&res);
	st->pg->ops->release_conn(st->pg->impl, conn);

	int rc = resp_json_buf(resp, 201, &receipt);
	hw_buf_free(&receipt);
	return rc;
}

// GET /roblox/market/trades/<id> (authenticated buyer, seller, or admin)
static int handle_get_trade(const market_state *st, const hw_app_http_req *req, const char *id_str,
                            hw_app_http_resp *resp) {
	int64_t tid = 0;
	if (parse_i64(id_str, &tid) != 0 || tid <= 0) return resp_err(resp, 400, "invalid tradeId");

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char tid_str[32], aid_str[32];
	snprintf(tid_str, sizeof(tid_str), "%" PRId64, tid);
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	const char *params[3] = {tid_str, aid_str, sess.is_admin ? "true" : "false"};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "SELECT " SELECT_TRADE_COLS " FROM roblox_market_trades WHERE trade_id = $1::bigint "
	                  "AND (buyer_account_id = $2::bigint OR seller_account_id = $2::bigint OR $3::bool)";
	if (pg_exec(st->pg, sql, 3, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "trade lookup failed");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "trade not found");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (append_trade_json(&b, &res.rows[0], 0) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// GET /roblox/market/balances/me?limit=20
static int handle_get_balance(const market_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int limit = HW_ROBLOX_MARKET_DEFAULT_LIMIT;
	if (parse_limit(req->query, &limit) != 0) return resp_err(resp, 400, "invalid limit");

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char aid_str[32], lim_str[16];
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	snprintf(lim_str, sizeof(lim_str), "%d", limit);

	const char *p_bal[1] = {aid_str};
	hw_app_pg_result bres;
	memset(&bres, 0, sizeof(bres));
	if (pg_exec(st->pg,
	            "SELECT balance_units::text, to_char(updated_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
	            "FROM roblox_market_balances WHERE account_id = $1::bigint",
	            1, p_bal, &bres) != 0) {
		pg_result_free(&bres);
		return resp_err(resp, 500, "balance query failed");
	}

	const char *bal_val = (bres.row_count > 0 && bres.rows[0].cols[0]) ? bres.rows[0].cols[0] : "0";
	const char *bal_upd = (bres.row_count > 0 && bres.rows[0].cols[1]) ? bres.rows[0].cols[1] : "";

	const char *p_led[2] = {aid_str, lim_str};
	hw_app_pg_result lres;
	memset(&lres, 0, sizeof(lres));
	if (pg_exec(st->pg,
	            "SELECT ledger_id::text, COALESCE(trade_id::text, 'null'), entry_type, delta_units::text, "
	            "balance_after_units::text, idempotency_key, "
	            "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
	            "FROM roblox_market_ledger WHERE account_id = $1::bigint "
	            "ORDER BY created_at DESC, ledger_id DESC LIMIT $2::int",
	            2, p_led, &lres) != 0) {
		pg_result_free(&bres);
		pg_result_free(&lres);
		return resp_err(resp, 500, "ledger query failed");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"accountId\":") != 0 || buf_puts(&b, aid_str) != 0 || buf_puts(&b, ",\"balanceUnits\":") != 0 ||
	    buf_puts(&b, bal_val) != 0 || buf_puts(&b, ",\"updatedAt\":") != 0 || buf_json_str(&b, bal_upd) != 0 ||
	    buf_puts(&b, ",\"ledger\":[") != 0) {
		goto fail;
	}
	for (size_t i = 0; i < lres.row_count; i++) {
		const hw_app_pg_row *r = &lres.rows[i];
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (buf_puts(&b, "{\"ledgerId\":") != 0 || buf_puts(&b, r->cols[0] ? r->cols[0] : "0") != 0 ||
		    buf_puts(&b, ",\"tradeId\":") != 0 || buf_puts(&b, r->cols[1] ? r->cols[1] : "null") != 0 ||
		    buf_puts(&b, ",\"entryType\":") != 0 || buf_json_str(&b, r->cols[2] ? r->cols[2] : "") != 0 ||
		    buf_puts(&b, ",\"deltaUnits\":") != 0 || buf_puts(&b, r->cols[3] ? r->cols[3] : "0") != 0 ||
		    buf_puts(&b, ",\"balanceAfterUnits\":") != 0 || buf_puts(&b, r->cols[4] ? r->cols[4] : "0") != 0 ||
		    buf_puts(&b, ",\"idempotencyKey\":") != 0 || buf_json_str(&b, r->cols[5] ? r->cols[5] : "") != 0 ||
		    buf_puts(&b, ",\"createdAt\":") != 0 || buf_json_str(&b, r->cols[6] ? r->cols[6] : "") != 0 ||
		    buf_putc(&b, '}') != 0) {
			goto fail;
		}
	}
	if (buf_puts(&b, "]}") != 0) goto fail;

	pg_result_free(&bres);
	pg_result_free(&lres);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;

fail:
	pg_result_free(&bres);
	pg_result_free(&lres);
	hw_buf_free(&b);
	return -1;
}

// GET /roblox/market/ownership/me?limit=20
static int handle_get_ownership(const market_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int limit = HW_ROBLOX_MARKET_DEFAULT_LIMIT;
	if (parse_limit(req->query, &limit) != 0) return resp_err(resp, 400, "invalid limit");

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
	if (pg_exec(st->pg,
	            "SELECT item_type, place_id::text, item_key, quantity::text, COALESCE(last_trade_id::text, 'null'), "
	            "to_char(updated_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
	            "FROM roblox_market_ownership WHERE account_id = $1::bigint "
	            "ORDER BY updated_at DESC, place_id ASC, item_key ASC LIMIT $2::int",
	            2, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "ownership query failed");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"accountId\":") != 0 || buf_puts(&b, aid_str) != 0 || buf_puts(&b, ",\"items\":[") != 0) {
		goto fail;
	}
	for (size_t i = 0; i < res.row_count; i++) {
		const hw_app_pg_row *r = &res.rows[i];
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (buf_puts(&b, "{\"itemType\":") != 0 || buf_json_str(&b, r->cols[0] ? r->cols[0] : "") != 0 ||
		    buf_puts(&b, ",\"placeId\":") != 0 || buf_puts(&b, r->cols[1] ? r->cols[1] : "0") != 0 ||
		    buf_puts(&b, ",\"itemKey\":") != 0 || buf_json_str(&b, r->cols[2] ? r->cols[2] : "") != 0 ||
		    buf_puts(&b, ",\"quantity\":") != 0 || buf_puts(&b, r->cols[3] ? r->cols[3] : "0") != 0 ||
		    buf_puts(&b, ",\"lastTradeId\":") != 0 || buf_puts(&b, r->cols[4] ? r->cols[4] : "null") != 0 ||
		    buf_puts(&b, ",\"updatedAt\":") != 0 || buf_json_str(&b, r->cols[5] ? r->cols[5] : "") != 0 ||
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

// ---- P2P Trade Offers, Transactions Summary & RAP (W1-MKT-1) ----------------------------------

#define SELECT_OFFER_COLS                                                                                    \
	"offer_id::text, proposer_account_id::text, recipient_account_id::text, "                                \
	"offer_item_type, offer_place_id::text, offer_item_key, offer_quantity::text, offer_robux_units::text, " \
	"request_item_type, request_place_id::text, request_item_key, request_quantity::text, "                  \
	"request_robux_units::text, COALESCE(parent_offer_id::text, 'null'), status, "                           \
	"to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "                             \
	"to_char(updated_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')"

static int append_offer_json(hw_buf *b, const hw_app_pg_row *r) {
	if (!r || r->col_count < 17) return -1;
	if (buf_puts(b, "{\"offerId\":") != 0 || buf_puts(b, r->cols[0] ? r->cols[0] : "0") != 0 ||
	    buf_puts(b, ",\"proposerAccountId\":") != 0 || buf_puts(b, r->cols[1] ? r->cols[1] : "0") != 0 ||
	    buf_puts(b, ",\"recipientAccountId\":") != 0 || buf_puts(b, r->cols[2] ? r->cols[2] : "0") != 0 ||
	    buf_puts(b, ",\"offer\":{\"itemType\":") != 0 || buf_json_str(b, r->cols[3] ? r->cols[3] : "") != 0 ||
	    buf_puts(b, ",\"placeId\":") != 0 || buf_puts(b, r->cols[4] ? r->cols[4] : "0") != 0 ||
	    buf_puts(b, ",\"itemKey\":") != 0 || buf_json_str(b, r->cols[5] ? r->cols[5] : "") != 0 ||
	    buf_puts(b, ",\"quantity\":") != 0 || buf_puts(b, r->cols[6] ? r->cols[6] : "1") != 0 ||
	    buf_puts(b, ",\"robuxUnits\":") != 0 || buf_puts(b, r->cols[7] ? r->cols[7] : "0") != 0 ||
	    buf_puts(b, "},\"request\":{\"itemType\":") != 0 || buf_json_str(b, r->cols[8] ? r->cols[8] : "") != 0 ||
	    buf_puts(b, ",\"placeId\":") != 0 || buf_puts(b, r->cols[9] ? r->cols[9] : "0") != 0 ||
	    buf_puts(b, ",\"itemKey\":") != 0 || buf_json_str(b, r->cols[10] ? r->cols[10] : "") != 0 ||
	    buf_puts(b, ",\"quantity\":") != 0 || buf_puts(b, r->cols[11] ? r->cols[11] : "1") != 0 ||
	    buf_puts(b, ",\"robuxUnits\":") != 0 || buf_puts(b, r->cols[12] ? r->cols[12] : "0") != 0 ||
	    buf_puts(b, "},\"parentOfferId\":") != 0 || buf_puts(b, r->cols[13] ? r->cols[13] : "null") != 0 ||
	    buf_puts(b, ",\"status\":") != 0 || buf_json_str(b, r->cols[14] ? r->cols[14] : "") != 0 ||
	    buf_puts(b, ",\"createdAt\":") != 0 || buf_json_str(b, r->cols[15] ? r->cols[15] : "") != 0 ||
	    buf_puts(b, ",\"updatedAt\":") != 0 || buf_json_str(b, r->cols[16] ? r->cols[16] : "") != 0 ||
	    buf_putc(b, '}') != 0) {
		return -1;
	}
	return 0;
}

// POST /roblox/market/trade-offers (authenticated proposer creates P2P trade offer)
static int handle_create_trade_offer(const market_state *st, const hw_app_http_req *req, int64_t parent_offer_id,
                                     hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_MARKET_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	const char *body = (const char *)req->body;
	int64_t recip_id = 0, offer_pid = 0, offer_qty = 1, offer_robux = 0;
	int64_t req_pid = 0, req_qty = 1, req_robux = 0;
	char offer_type[32] = "", offer_key[100] = "";
	char req_type[32] = "", req_key[100] = "";

	if (json_get_i64(body, req->body_len, "recipientAccountId", &recip_id) != 1 || recip_id <= 0 ||
	    recip_id == sess.account_id) {
		return resp_err(resp, 400, "invalid recipientAccountId");
	}
	if (json_get_string(body, req->body_len, "offerItemType", offer_type, sizeof(offer_type)) != 1 ||
	    !valid_item_type(offer_type) || json_get_i64(body, req->body_len, "offerPlaceId", &offer_pid) != 1 ||
	    offer_pid <= 0) {
		return resp_err(resp, 400, "invalid offer item fields");
	}
	if (json_get_string(body, req->body_len, "offerItemKey", offer_key, sizeof(offer_key)) < 0) {
		return resp_err(resp, 400, "invalid offerItemKey");
	}
	if (strcmp(offer_type, "place") != 0 && !valid_item_key(offer_key)) {
		return resp_err(resp, 400, "offerItemKey is required");
	}
	if (json_get_i64(body, req->body_len, "offerQuantity", &offer_qty) < 0 || offer_qty < 1 || offer_qty > 1000) {
		return resp_err(resp, 400, "invalid offerQuantity");
	}
	if (json_get_i64(body, req->body_len, "offerRobuxUnits", &offer_robux) < 0 || offer_robux < 0 ||
	    offer_robux > 1000000000LL) {
		return resp_err(resp, 400, "invalid offerRobuxUnits");
	}

	if (json_get_string(body, req->body_len, "requestItemType", req_type, sizeof(req_type)) != 1 ||
	    !valid_item_type(req_type) || json_get_i64(body, req->body_len, "requestPlaceId", &req_pid) != 1 ||
	    req_pid <= 0) {
		return resp_err(resp, 400, "invalid request item fields");
	}
	if (json_get_string(body, req->body_len, "requestItemKey", req_key, sizeof(req_key)) < 0) {
		return resp_err(resp, 400, "invalid requestItemKey");
	}
	if (strcmp(req_type, "place") != 0 && !valid_item_key(req_key)) {
		return resp_err(resp, 400, "requestItemKey is required");
	}
	if (json_get_i64(body, req->body_len, "requestQuantity", &req_qty) < 0 || req_qty < 1 || req_qty > 1000) {
		return resp_err(resp, 400, "invalid requestQuantity");
	}
	if (json_get_i64(body, req->body_len, "requestRobuxUnits", &req_robux) < 0 || req_robux < 0 ||
	    req_robux > 1000000000LL) {
		return resp_err(resp, 400, "invalid requestRobuxUnits");
	}

	char prop_s[32], rec_s[32], opid_s[32], oqty_s[16], orbx_s[32];
	char rpid_s[32], rqty_s[16], rrbx_s[32], par_s[32];
	snprintf(prop_s, sizeof(prop_s), "%" PRId64, sess.account_id);
	snprintf(rec_s, sizeof(rec_s), "%" PRId64, recip_id);
	snprintf(opid_s, sizeof(opid_s), "%" PRId64, offer_pid);
	snprintf(oqty_s, sizeof(oqty_s), "%" PRId64, offer_qty);
	snprintf(orbx_s, sizeof(orbx_s), "%" PRId64, offer_robux);
	snprintf(rpid_s, sizeof(rpid_s), "%" PRId64, req_pid);
	snprintf(rqty_s, sizeof(rqty_s), "%" PRId64, req_qty);
	snprintf(rrbx_s, sizeof(rrbx_s), "%" PRId64, req_robux);
	snprintf(par_s, sizeof(par_s), "%" PRId64, parent_offer_id);

	// Verify proposer owns the offered item before recording the proposal.
	{
		const char *p_own[5] = {prop_s, offer_type, opid_s, offer_key, oqty_s};
		hw_app_pg_result ochk;
		memset(&ochk, 0, sizeof(ochk));
		if (pg_exec(st->pg,
		            "SELECT quantity::text FROM roblox_market_ownership "
		            "WHERE account_id = $1::bigint AND item_type = $2 AND place_id = $3::bigint "
		            "AND item_key = $4 AND quantity >= $5::int",
		            5, p_own, &ochk) != 0) {
			pg_result_free(&ochk);
			return resp_err(resp, 500, "ownership check failed");
		}
		if (ochk.row_count == 0) {
			pg_result_free(&ochk);
			return resp_err(resp, 409, "proposer does not own offered item quantity");
		}
		pg_result_free(&ochk);
	}

	// If countering an existing offer, mark parent as countered first (only recipient may counter).
	if (parent_offer_id > 0) {
		const char *p_par[2] = {par_s, prop_s};
		hw_app_pg_result pres;
		memset(&pres, 0, sizeof(pres));
		if (pg_exec(st->pg,
		            "UPDATE roblox_market_trade_offers SET status = 'countered', updated_at = NOW() "
		            "WHERE offer_id = $1::bigint AND recipient_account_id = $2::bigint AND status = 'pending' "
		            "RETURNING offer_id::text",
		            2, p_par, &pres) != 0) {
			pg_result_free(&pres);
			return resp_err(resp, 500, "failed to update parent offer");
		}
		if (pres.row_count == 0) {
			pg_result_free(&pres);
			return resp_err(resp, 404, "pending parent offer not found for recipient");
		}
		pg_result_free(&pres);
	}

	const char *params[13] = {prop_s,
	                          rec_s,
	                          offer_type,
	                          opid_s,
	                          offer_key,
	                          oqty_s,
	                          orbx_s,
	                          req_type,
	                          rpid_s,
	                          req_key,
	                          rqty_s,
	                          rrbx_s,
	                          parent_offer_id > 0 ? par_s : NULL};
	const char *sql =
	    "INSERT INTO roblox_market_trade_offers "
	    "(proposer_account_id, recipient_account_id, offer_item_type, offer_place_id, offer_item_key, offer_quantity, "
	    "offer_robux_units, request_item_type, request_place_id, request_item_key, request_quantity, "
	    "request_robux_units, parent_offer_id) "
	    "VALUES ($1::bigint, $2::bigint, $3, $4::bigint, $5, $6::int, $7::bigint, $8, $9::bigint, $10, $11::int, "
	    "$12::bigint, $13::bigint) "
	    "RETURNING " SELECT_OFFER_COLS;

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, sql, 13, params, &res) != 0 || res.row_count == 0) {
		HW_WARN("roblox_market", "create trade offer failed: %s", res.err);
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to create trade offer");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (append_offer_json(&b, &res.rows[0]) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 201, &b);
	hw_buf_free(&b);
	return rc;
}

// GET /roblox/market/trade-offers?tab=inbound|outbound|completed&limit=20
static int handle_list_trade_offers(const market_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int limit = HW_ROBLOX_MARKET_DEFAULT_LIMIT;
	if (parse_limit(req->query, &limit) != 0) return resp_err(resp, 400, "invalid limit");

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char tab[24] = "inbound";
	int tf = query_param(req->query, "tab", tab, sizeof(tab));
	if (tf < 0) return resp_err(resp, 400, "invalid tab");
	if (tf == 0 || !tab[0]) snprintf(tab, sizeof(tab), "inbound");

	const char *sql = NULL;
	if (strcmp(tab, "inbound") == 0) {
		sql = "SELECT " SELECT_OFFER_COLS
		      " FROM roblox_market_trade_offers WHERE recipient_account_id = $1::bigint AND status = 'pending' "
		      "ORDER BY created_at DESC, offer_id DESC LIMIT $2::int";
	} else if (strcmp(tab, "outbound") == 0) {
		sql = "SELECT " SELECT_OFFER_COLS
		      " FROM roblox_market_trade_offers WHERE proposer_account_id = $1::bigint AND status = 'pending' "
		      "ORDER BY created_at DESC, offer_id DESC LIMIT $2::int";
	} else if (strcmp(tab, "completed") == 0) {
		sql = "SELECT " SELECT_OFFER_COLS " FROM roblox_market_trade_offers "
		      "WHERE (proposer_account_id = $1::bigint OR recipient_account_id = $1::bigint) AND status <> 'pending' "
		      "ORDER BY updated_at DESC, offer_id DESC LIMIT $2::int";
	} else {
		return resp_err(resp, 400, "tab must be inbound, outbound, or completed");
	}

	char aid_str[32], lim_str[16];
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	snprintf(lim_str, sizeof(lim_str), "%d", limit);
	const char *params[2] = {aid_str, lim_str};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, sql, 2, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "trade offers query failed");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"tab\":") != 0 || buf_json_str(&b, tab) != 0 || buf_puts(&b, ",\"offers\":[") != 0) goto fail;
	for (size_t i = 0; i < res.row_count; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (append_offer_json(&b, &res.rows[i]) != 0) goto fail;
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

// GET /roblox/market/trade-offers/inbound/count (compatible with trades.roblox.com/v1/trades/inbound/count)
static int handle_inbound_offer_count(const market_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char aid_str[32];
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	const char *params[1] = {aid_str};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg,
	            "SELECT count(*)::text FROM roblox_market_trade_offers "
	            "WHERE recipient_account_id = $1::bigint AND status = 'pending'",
	            1, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "inbound offer count failed");
	}
	const char *cnt = (res.row_count > 0 && res.rows[0].cols[0]) ? res.rows[0].cols[0] : "0";
	char out[64];
	snprintf(out, sizeof(out), "{\"count\":%s}", cnt);
	pg_result_free(&res);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// Helper to transfer ownership inside an open transaction: decrement `from_id`, increment `to_id`.
static int tx_transfer_ownership(hw_app_pg_pool *pg, void *conn, int64_t from_id, int64_t to_id, const char *itype,
                                 int64_t pid, const char *ikey, int64_t qty) {
	char from_s[32], to_s[32], pid_s[32], qty_s[16];
	snprintf(from_s, sizeof(from_s), "%" PRId64, from_id);
	snprintf(to_s, sizeof(to_s), "%" PRId64, to_id);
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, pid);
	snprintf(qty_s, sizeof(qty_s), "%" PRId64, qty);

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *p_lock[4] = {from_s, itype, pid_s, ikey};
	if (pg_exec_conn(pg, conn,
	                 "SELECT quantity::text FROM roblox_market_ownership "
	                 "WHERE account_id = $1::bigint AND item_type = $2 AND place_id = $3::bigint "
	                 "AND item_key = $4 FOR UPDATE",
	                 4, p_lock, &res) != 0) {
		pg_result_free(&res);
		return -1;
	}
	int64_t cur_qty = 0;
	if (res.row_count == 0 || !res.rows[0].cols[0] || parse_i64(res.rows[0].cols[0], &cur_qty) != 0 || cur_qty < qty) {
		pg_result_free(&res);
		return 1; // insufficient ownership
	}
	pg_result_free(&res);

	if (cur_qty == qty) {
		if (pg_exec_conn(pg, conn,
		                 "DELETE FROM roblox_market_ownership "
		                 "WHERE account_id = $1::bigint AND item_type = $2 AND place_id = $3::bigint AND item_key = $4",
		                 4, p_lock, &res) != 0) {
			pg_result_free(&res);
			return -1;
		}
		pg_result_free(&res);
	} else {
		const char *p_dec[5] = {qty_s, from_s, itype, pid_s, ikey};
		if (pg_exec_conn(pg, conn,
		                 "UPDATE roblox_market_ownership SET quantity = quantity - $1::int, updated_at = NOW() "
		                 "WHERE account_id = $2::bigint AND item_type = $3 AND place_id = $4::bigint AND item_key = $5",
		                 5, p_dec, &res) != 0) {
			pg_result_free(&res);
			return -1;
		}
		pg_result_free(&res);
	}

	const char *p_inc[5] = {to_s, itype, pid_s, ikey, qty_s};
	if (pg_exec_conn(
	        pg, conn,
	        "INSERT INTO roblox_market_ownership (account_id, item_type, place_id, item_key, quantity, updated_at) "
	        "VALUES ($1::bigint, $2, $3::bigint, $4, $5::int, NOW()) "
	        "ON CONFLICT (account_id, item_type, place_id, item_key) DO UPDATE SET "
	        "quantity = roblox_market_ownership.quantity + EXCLUDED.quantity, updated_at = NOW()",
	        5, p_inc, &res) != 0) {
		pg_result_free(&res);
		return -1;
	}
	pg_result_free(&res);
	return 0;
}

// POST /roblox/market/trade-offers/<id>/accept (atomic P2P ownership + Robux swap with immutable ledger rows)
static int handle_accept_trade_offer(const market_state *st, const hw_app_http_req *req, int64_t offer_id,
                                     hw_app_http_resp *resp) {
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

	char oid_s[32];
	snprintf(oid_s, sizeof(oid_s), "%" PRId64, offer_id);
	const char *p_oid[1] = {oid_s};
	if (pg_exec_conn(st->pg, conn,
	                 "SELECT " SELECT_OFFER_COLS
	                 " FROM roblox_market_trade_offers WHERE offer_id = $1::bigint FOR UPDATE",
	                 1, p_oid, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to lock offer");
	}
	if (res.row_count == 0 || res.rows[0].col_count < 15) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 404, "trade offer not found");
	}

	int64_t prop_id = 0, recip_id = 0, o_pid = 0, o_qty = 0, o_rbx = 0, r_pid = 0, r_qty = 0, r_rbx = 0;
	char o_type[32] = "", o_key[100] = "", r_type[32] = "", r_key[100] = "", status[24] = "";
	(void)parse_i64(res.rows[0].cols[1], &prop_id);
	(void)parse_i64(res.rows[0].cols[2], &recip_id);
	snprintf(o_type, sizeof(o_type), "%s", res.rows[0].cols[3] ? res.rows[0].cols[3] : "");
	(void)parse_i64(res.rows[0].cols[4], &o_pid);
	snprintf(o_key, sizeof(o_key), "%s", res.rows[0].cols[5] ? res.rows[0].cols[5] : "");
	(void)parse_i64(res.rows[0].cols[6], &o_qty);
	(void)parse_i64(res.rows[0].cols[7], &o_rbx);
	snprintf(r_type, sizeof(r_type), "%s", res.rows[0].cols[8] ? res.rows[0].cols[8] : "");
	(void)parse_i64(res.rows[0].cols[9], &r_pid);
	snprintf(r_key, sizeof(r_key), "%s", res.rows[0].cols[10] ? res.rows[0].cols[10] : "");
	(void)parse_i64(res.rows[0].cols[11], &r_qty);
	(void)parse_i64(res.rows[0].cols[12], &r_rbx);
	snprintf(status, sizeof(status), "%s", res.rows[0].cols[14] ? res.rows[0].cols[14] : "");
	pg_result_free(&res);

	if (recip_id != sess.account_id) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 403, "only recipient may accept this offer");
	}
	if (strcmp(status, "pending") != 0) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 409, "trade offer is no longer pending");
	}

	// Lock both account balances in deterministic ascending account_id order.
	char prop_s[32], rec_s[32];
	snprintf(prop_s, sizeof(prop_s), "%" PRId64, prop_id);
	snprintf(rec_s, sizeof(rec_s), "%" PRId64, recip_id);
	const char *p_accts[2] = {prop_s, rec_s};
	if (pg_exec_conn(st->pg, conn,
	                 "INSERT INTO roblox_market_balances (account_id, balance_units) "
	                 "VALUES ($1::bigint, 0), ($2::bigint, 0) ON CONFLICT (account_id) DO NOTHING",
	                 2, p_accts, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to prepare balances");
	}
	pg_result_free(&res);

	if (pg_exec_conn(st->pg, conn,
	                 "SELECT account_id::text, balance_units::text FROM roblox_market_balances "
	                 "WHERE account_id IN ($1::bigint, $2::bigint) ORDER BY account_id ASC FOR UPDATE",
	                 2, p_accts, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to lock balances");
	}
	int64_t prop_bal = 0, recip_bal = 0;
	for (size_t i = 0; i < res.row_count; i++) {
		int64_t aid = 0, bal = 0;
		if (parse_i64(res.rows[i].cols[0], &aid) == 0 && parse_i64(res.rows[i].cols[1], &bal) == 0) {
			if (aid == prop_id) prop_bal = bal;
			if (aid == recip_id) recip_bal = bal;
		}
	}
	pg_result_free(&res);

	// Net Robux transfer: positive net means proposer pays recipient; negative means recipient pays proposer.
	int64_t net_prop_to_recip = o_rbx - r_rbx;
	if (net_prop_to_recip > 0 && prop_bal < net_prop_to_recip) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 402, "proposer has insufficient balance");
	}
	if (net_prop_to_recip < 0 && recip_bal < -net_prop_to_recip) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 402, "recipient has insufficient balance");
	}

	// Swap ownership atomically (both legs checked under FOR UPDATE).
	int t1 = tx_transfer_ownership(st->pg, conn, prop_id, recip_id, o_type, o_pid, o_key, o_qty);
	if (t1 != 0) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, t1 == 1 ? 409 : 500,
		                t1 == 1 ? "proposer no longer owns offered item" : "ownership swap failed");
	}
	int t2 = tx_transfer_ownership(st->pg, conn, recip_id, prop_id, r_type, r_pid, r_key, r_qty);
	if (t2 != 0) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, t2 == 1 ? 409 : 500,
		                t2 == 1 ? "recipient does not own requested item" : "ownership swap failed");
	}

	// Apply balanced Robux transfer + immutable double-entry ledger rows when net != 0.
	if (net_prop_to_recip != 0) {
		int64_t payer = net_prop_to_recip > 0 ? prop_id : recip_id;
		int64_t payee = net_prop_to_recip > 0 ? recip_id : prop_id;
		int64_t amt = net_prop_to_recip > 0 ? net_prop_to_recip : -net_prop_to_recip;
		int64_t payer_after = (payer == prop_id ? prop_bal : recip_bal) - amt;
		int64_t payee_after = (payee == prop_id ? prop_bal : recip_bal) + amt;

		char payer_s[32], payee_s[32], amt_s[32], neg_s[32], pa_s[32], pb_s[32], idem_s[64];
		snprintf(payer_s, sizeof(payer_s), "%" PRId64, payer);
		snprintf(payee_s, sizeof(payee_s), "%" PRId64, payee);
		snprintf(amt_s, sizeof(amt_s), "%" PRId64, amt);
		snprintf(neg_s, sizeof(neg_s), "%" PRId64, -amt);
		snprintf(pa_s, sizeof(pa_s), "%" PRId64, payer_after);
		snprintf(pb_s, sizeof(pb_s), "%" PRId64, payee_after);
		snprintf(idem_s, sizeof(idem_s), "p2p-offer-%" PRId64, offer_id);

		const char *p_d[2] = {amt_s, payer_s};
		const char *p_c[2] = {amt_s, payee_s};
		if (pg_exec_conn(
		        st->pg, conn,
		        "UPDATE roblox_market_balances SET balance_units = balance_units - $1::bigint, updated_at = NOW() "
		        "WHERE account_id = $2::bigint",
		        2, p_d, &res) != 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 500, "failed to debit payer");
		}
		pg_result_free(&res);

		if (pg_exec_conn(
		        st->pg, conn,
		        "UPDATE roblox_market_balances SET balance_units = balance_units + $1::bigint, updated_at = NOW() "
		        "WHERE account_id = $2::bigint",
		        2, p_c, &res) != 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 500, "failed to credit payee");
		}
		pg_result_free(&res);

		const char *p_l1[5] = {oid_s, payer_s, neg_s, pa_s, idem_s};
		if (pg_exec_conn(st->pg, conn,
		                 "INSERT INTO roblox_market_ledger "
		                 "(offer_id, account_id, entry_type, delta_units, balance_after_units, idempotency_key) "
		                 "VALUES ($1::bigint, $2::bigint, 'p2p_debit', $3::bigint, $4::bigint, $5)",
		                 5, p_l1, &res) != 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 500, "failed to write payer ledger row");
		}
		pg_result_free(&res);

		const char *p_l2[5] = {oid_s, payee_s, amt_s, pb_s, idem_s};
		if (pg_exec_conn(st->pg, conn,
		                 "INSERT INTO roblox_market_ledger "
		                 "(offer_id, account_id, entry_type, delta_units, balance_after_units, idempotency_key) "
		                 "VALUES ($1::bigint, $2::bigint, 'p2p_credit', $3::bigint, $4::bigint, $5)",
		                 5, p_l2, &res) != 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 500, "failed to write payee ledger row");
		}
		pg_result_free(&res);
	}

	if (pg_exec_conn(st->pg, conn,
	                 "UPDATE roblox_market_trade_offers SET status = 'accepted', updated_at = NOW() "
	                 "WHERE offer_id = $1::bigint RETURNING " SELECT_OFFER_COLS,
	                 1, p_oid, &res) != 0 ||
	    res.row_count == 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to mark offer accepted");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (append_offer_json(&b, &res.rows[0]) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		tx_rollback_and_release(st->pg, conn);
		return -1;
	}
	pg_result_free(&res);

	if (pg_exec_conn(st->pg, conn, "COMMIT", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to commit trade offer");
	}
	pg_result_free(&res);
	st->pg->ops->release_conn(st->pg->impl, conn);

	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// POST /roblox/market/trade-offers/<id>/{decline,cancel}
static int handle_update_offer_status(const market_state *st, const hw_app_http_req *req, int64_t offer_id,
                                      const char *new_status, int require_recipient, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char oid_s[32], aid_s[32];
	snprintf(oid_s, sizeof(oid_s), "%" PRId64, offer_id);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *params[3] = {new_status, oid_s, aid_s};

	const char *sql = require_recipient
	                      ? "UPDATE roblox_market_trade_offers SET status = $1, updated_at = NOW() "
	                        "WHERE offer_id = $2::bigint AND recipient_account_id = $3::bigint AND status = 'pending' "
	                        "RETURNING " SELECT_OFFER_COLS
	                      : "UPDATE roblox_market_trade_offers SET status = $1, updated_at = NOW() "
	                        "WHERE offer_id = $2::bigint AND proposer_account_id = $3::bigint AND status = 'pending' "
	                        "RETURNING " SELECT_OFFER_COLS;

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec(st->pg, sql, 3, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to update offer status");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "pending offer not found for caller");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (append_offer_json(&b, &res.rows[0]) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// GET /roblox/market/transactions?type=all|trade_debit|trade_credit|grant|p2p_debit|p2p_credit&cursor=&limit=20
static int handle_get_transactions(const market_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int limit = HW_ROBLOX_MARKET_DEFAULT_LIMIT;
	if (parse_limit(req->query, &limit) != 0) return resp_err(resp, 400, "invalid limit");

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char type_buf[24] = "all";
	int tf = query_param(req->query, "type", type_buf, sizeof(type_buf));
	if (tf < 0) return resp_err(resp, 400, "invalid type");
	if (tf == 0 || !type_buf[0]) snprintf(type_buf, sizeof(type_buf), "all");
	int filter_type = (strcmp(type_buf, "all") != 0);
	if (filter_type && strcmp(type_buf, "trade_debit") != 0 && strcmp(type_buf, "trade_credit") != 0 &&
	    strcmp(type_buf, "grant") != 0 && strcmp(type_buf, "p2p_debit") != 0 && strcmp(type_buf, "p2p_credit") != 0) {
		return resp_err(resp, 400, "invalid transaction type");
	}

	char cur_buf[32] = "";
	int cf = query_param(req->query, "cursor", cur_buf, sizeof(cur_buf));
	if (cf < 0) return resp_err(resp, 400, "invalid cursor");
	int has_cur = (cf == 1 && cur_buf[0] != '\0');
	int64_t cur_lid = 0;
	if (has_cur && (parse_i64(cur_buf, &cur_lid) != 0 || cur_lid <= 0)) {
		return resp_err(resp, 400, "cursor must be a positive ledgerId");
	}

	char aid_s[32], lim_s[16];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(lim_s, sizeof(lim_s), "%d", limit + 1);

	// Summary totals (incoming, outgoing, pending offer robux).
	const char *p_sum[1] = {aid_s};
	hw_app_pg_result sres;
	memset(&sres, 0, sizeof(sres));
	if (pg_exec(st->pg,
	            "SELECT COALESCE(SUM(CASE WHEN delta_units > 0 THEN delta_units ELSE 0 END), 0)::text, "
	            "COALESCE(SUM(CASE WHEN delta_units < 0 THEN -delta_units ELSE 0 END), 0)::text, "
	            "(SELECT COALESCE(SUM(offer_robux_units), 0)::text FROM roblox_market_trade_offers "
	            " WHERE recipient_account_id = $1::bigint AND status = 'pending') "
	            "FROM roblox_market_ledger WHERE account_id = $1::bigint",
	            1, p_sum, &sres) != 0) {
		pg_result_free(&sres);
		return resp_err(resp, 500, "transaction summary failed");
	}
	const char *incoming = (sres.row_count > 0 && sres.rows[0].cols[0]) ? sres.rows[0].cols[0] : "0";
	const char *outgoing = (sres.row_count > 0 && sres.rows[0].cols[1]) ? sres.rows[0].cols[1] : "0";
	const char *pending = (sres.row_count > 0 && sres.rows[0].cols[2]) ? sres.rows[0].cols[2] : "0";

	const char *params[4];
	int nparams = 0;
	params[nparams++] = aid_s;
	hw_buf sql;
	hw_buf_init(&sql);
	if (buf_puts(&sql, "SELECT ledger_id::text, COALESCE(trade_id::text, 'null'), COALESCE(offer_id::text, 'null'), "
	                   "entry_type, delta_units::text, balance_after_units::text, idempotency_key, "
	                   "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
	                   "FROM roblox_market_ledger WHERE account_id = $1::bigint") != 0) {
		pg_result_free(&sres);
		hw_buf_free(&sql);
		return -1;
	}
	if (filter_type) {
		char pnum[32];
		params[nparams++] = type_buf;
		snprintf(pnum, sizeof(pnum), " AND entry_type = $%d", nparams);
		if (buf_puts(&sql, pnum) != 0) goto tsql_fail;
	}
	if (has_cur) {
		char pnum[32];
		params[nparams++] = cur_buf;
		snprintf(pnum, sizeof(pnum), " AND ledger_id < $%d::bigint", nparams);
		if (buf_puts(&sql, pnum) != 0) goto tsql_fail;
	}
	{
		char tail[64];
		params[nparams++] = lim_s;
		snprintf(tail, sizeof(tail), " ORDER BY ledger_id DESC LIMIT $%d::int", nparams);
		if (buf_puts(&sql, tail) != 0) goto tsql_fail;
	}
	if (buf_putc(&sql, '\0') != 0) goto tsql_fail;

	hw_app_pg_result lres;
	memset(&lres, 0, sizeof(lres));
	if (pg_exec(st->pg, (const char *)hw_buf_head(&sql), nparams, params, &lres) != 0) {
		pg_result_free(&sres);
		pg_result_free(&lres);
		hw_buf_free(&sql);
		return resp_err(resp, 500, "transactions query failed");
	}
	hw_buf_free(&sql);

	int has_more = (lres.row_count > (size_t)limit);
	size_t emit = has_more ? (size_t)limit : lres.row_count;

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"accountId\":") != 0 || buf_puts(&b, aid_s) != 0 || buf_puts(&b, ",\"type\":") != 0 ||
	    buf_json_str(&b, type_buf) != 0 || buf_puts(&b, ",\"summary\":{\"incomingUnits\":") != 0 ||
	    buf_puts(&b, incoming) != 0 || buf_puts(&b, ",\"outgoingUnits\":") != 0 || buf_puts(&b, outgoing) != 0 ||
	    buf_puts(&b, ",\"pendingUnits\":") != 0 || buf_puts(&b, pending) != 0 ||
	    buf_puts(&b, "},\"transactions\":[") != 0) {
		goto tout_fail;
	}
	for (size_t i = 0; i < emit; i++) {
		const hw_app_pg_row *r = &lres.rows[i];
		if (i > 0 && buf_putc(&b, ',') != 0) goto tout_fail;
		if (buf_puts(&b, "{\"ledgerId\":") != 0 || buf_puts(&b, r->cols[0] ? r->cols[0] : "0") != 0 ||
		    buf_puts(&b, ",\"tradeId\":") != 0 || buf_puts(&b, r->cols[1] ? r->cols[1] : "null") != 0 ||
		    buf_puts(&b, ",\"offerId\":") != 0 || buf_puts(&b, r->cols[2] ? r->cols[2] : "null") != 0 ||
		    buf_puts(&b, ",\"entryType\":") != 0 || buf_json_str(&b, r->cols[3] ? r->cols[3] : "") != 0 ||
		    buf_puts(&b, ",\"deltaUnits\":") != 0 || buf_puts(&b, r->cols[4] ? r->cols[4] : "0") != 0 ||
		    buf_puts(&b, ",\"balanceAfterUnits\":") != 0 || buf_puts(&b, r->cols[5] ? r->cols[5] : "0") != 0 ||
		    buf_puts(&b, ",\"idempotencyKey\":") != 0 || buf_json_str(&b, r->cols[6] ? r->cols[6] : "") != 0 ||
		    buf_puts(&b, ",\"createdAt\":") != 0 || buf_json_str(&b, r->cols[7] ? r->cols[7] : "") != 0 ||
		    buf_putc(&b, '}') != 0) {
			goto tout_fail;
		}
	}
	if (buf_puts(&b, "],\"hasMore\":") != 0 || buf_puts(&b, has_more ? "true" : "false") != 0 ||
	    buf_puts(&b, ",\"nextCursor\":") != 0) {
		goto tout_fail;
	}
	if (has_more && emit > 0) {
		if (buf_json_str(&b, lres.rows[emit - 1].cols[0] ? lres.rows[emit - 1].cols[0] : "") != 0) goto tout_fail;
	} else {
		if (buf_puts(&b, "null") != 0) goto tout_fail;
	}
	if (buf_putc(&b, '}') != 0) goto tout_fail;

	pg_result_free(&sres);
	pg_result_free(&lres);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;

tsql_fail:
	pg_result_free(&sres);
	hw_buf_free(&sql);
	return -1;
tout_fail:
	pg_result_free(&sres);
	pg_result_free(&lres);
	hw_buf_free(&b);
	return -1;
}

// GET /roblox/market/items/<item_key>/rap (Recent Average Price across last 10 committed trades)
static int handle_get_item_rap(const market_state *st, const char *item_key, hw_app_http_resp *resp) {
	if (!valid_item_key(item_key)) return resp_err(resp, 400, "invalid itemKey");
	const char *params[1] = {item_key};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql =
	    "WITH recent AS ("
	    "SELECT unit_price_units, quantity FROM roblox_market_trades "
	    "WHERE item_key = $1 ORDER BY created_at DESC, trade_id DESC LIMIT 10"
	    ") SELECT COALESCE(ROUND(AVG(unit_price_units))::bigint, 0)::text, "
	    "COUNT(*)::text, COALESCE(MIN(unit_price_units), 0)::text, COALESCE(MAX(unit_price_units), 0)::text "
	    "FROM recent";
	if (pg_exec(st->pg, sql, 1, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "rap calculation failed");
	}
	const char *rap = (res.row_count > 0 && res.rows[0].cols[0]) ? res.rows[0].cols[0] : "0";
	const char *cnt = (res.row_count > 0 && res.rows[0].cols[1]) ? res.rows[0].cols[1] : "0";
	const char *minp = (res.row_count > 0 && res.rows[0].cols[2]) ? res.rows[0].cols[2] : "0";
	const char *maxp = (res.row_count > 0 && res.rows[0].cols[3]) ? res.rows[0].cols[3] : "0";

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"itemKey\":") != 0 || buf_json_str(&b, item_key) != 0 || buf_puts(&b, ",\"rapUnits\":") != 0 ||
	    buf_puts(&b, rap) != 0 || buf_puts(&b, ",\"sampleCount\":") != 0 || buf_puts(&b, cnt) != 0 ||
	    buf_puts(&b, ",\"minPriceUnits\":") != 0 || buf_puts(&b, minp) != 0 ||
	    buf_puts(&b, ",\"maxPriceUnits\":") != 0 || buf_puts(&b, maxp) != 0 || buf_putc(&b, '}') != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int split_offer_action(const char *sub, int64_t *id_out, char action_out[24]) {
	if (strncmp(sub, "/trade-offers/", 14) != 0) return 0;
	const char *rest = sub + 14;
	const char *slash = strchr(rest, '/');
	if (!slash || slash == rest || slash[1] == '\0' || strchr(slash + 1, '/') != NULL) return 0;
	size_t id_len = (size_t)(slash - rest);
	size_t act_len = strlen(slash + 1);
	if (id_len >= 32 || act_len >= 24) return 0;
	char id_buf[32];
	memcpy(id_buf, rest, id_len);
	id_buf[id_len] = '\0';
	if (parse_i64(id_buf, id_out) != 0 || *id_out <= 0) return 0;
	memcpy(action_out, slash + 1, act_len + 1);
	return 1;
}

// ---- Wave-2: Resellers, Creator Publish, Categories/Subcategories/Topics & Metadata -----------

// GET /roblox/market/items/<item_key>/resellers?limit=20
static int handle_get_item_resellers(const market_state *st, const hw_app_http_req *req, const char *item_key,
                                     hw_app_http_resp *resp) {
	if (!valid_item_key(item_key)) return resp_err(resp, 400, "invalid itemKey");
	int limit = HW_ROBLOX_MARKET_DEFAULT_LIMIT;
	if (parse_limit(req->query, &limit) != 0) return resp_err(resp, 400, "invalid limit");

	char lim_s[16];
	snprintf(lim_s, sizeof(lim_s), "%d", limit);
	const char *params[2] = {item_key, lim_s};

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql = "SELECT " SELECT_LISTING_COLS
	                  " FROM roblox_market_listings WHERE item_key = $1 AND status = 'active' "
	                  "ORDER BY price_units ASC, listing_id ASC LIMIT $2::int";
	if (pg_exec(st->pg, sql, 2, params, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "resellers query failed");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"itemKey\":") != 0 || buf_json_str(&b, item_key) != 0 || buf_puts(&b, ",\"data\":[") != 0) {
		goto fail;
	}
	for (size_t i = 0; i < res.row_count; i++) {
		if (i > 0 && buf_putc(&b, ',') != 0) goto fail;
		if (append_listing_json(&b, &res.rows[i]) != 0) goto fail;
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

// POST /roblox/market/items/<item_key>/resellers (authenticated owner lists owned item for resale)
static int handle_create_reseller_listing(const market_state *st, const hw_app_http_req *req, const char *item_key,
                                          hw_app_http_resp *resp) {
	if (!valid_item_key(item_key)) return resp_err(resp, 400, "invalid itemKey");
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_MARKET_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_claimed_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	const char *body = (const char *)req->body;
	int64_t price_units = 0;
	int64_t quantity = 1;
	char title[128] = "";
	if (json_get_i64(body, req->body_len, "priceUnits", &price_units) != 1 || price_units <= 0 ||
	    price_units > 1000000000LL) {
		return resp_err(resp, 400, "priceUnits must be between 1 and 1000000000");
	}
	if (json_get_i64(body, req->body_len, "quantity", &quantity) < 0 || quantity < 1 || quantity > 1000) {
		return resp_err(resp, 400, "quantity must be between 1 and 1000");
	}
	(void)json_get_string(body, req->body_len, "title", title, sizeof(title));

	// Verify caller owns the requested quantity of item_key.
	char aid_s[32], qty_s[16], pr_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(qty_s, sizeof(qty_s), "%" PRId64, quantity);
	snprintf(pr_s, sizeof(pr_s), "%" PRId64, price_units);

	const char *p_own[3] = {aid_s, item_key, qty_s};
	hw_app_pg_result own;
	memset(&own, 0, sizeof(own));
	if (pg_exec(st->pg,
	            "SELECT item_type, place_id::text FROM roblox_market_ownership "
	            "WHERE account_id = $1::bigint AND item_key = $2 AND quantity >= $3::int LIMIT 1",
	            3, p_own, &own) != 0) {
		pg_result_free(&own);
		return resp_err(resp, 500, "ownership check failed");
	}
	if (own.row_count == 0) {
		pg_result_free(&own);
		return resp_err(resp, 409, "caller does not own required quantity of this item");
	}
	char itype[32] = "";
	char pid_s[32] = "";
	snprintf(itype, sizeof(itype), "%s", own.rows[0].cols[0] ? own.rows[0].cols[0] : "limited");
	snprintf(pid_s, sizeof(pid_s), "%s", own.rows[0].cols[1] ? own.rows[0].cols[1] : "1");
	pg_result_free(&own);

	if (!title[0]) snprintf(title, sizeof(title), "%s", item_key);
	const char *params[9] = {aid_s, itype, pid_s, item_key, title, pr_s, qty_s, itype, "true"};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql =
	    "INSERT INTO roblox_market_listings "
	    "(seller_account_id, item_type, place_id, item_key, title, price_units, quantity_total, quantity_remaining, "
	    "category, is_limited) "
	    "VALUES ($1::bigint, $2, $3::bigint, $4, $5, $6::bigint, $7::int, $7::int, $8, $9::bool) "
	    "RETURNING " SELECT_LISTING_COLS;
	if (pg_exec(st->pg, sql, 9, params, &res) != 0 || res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "failed to create reseller listing");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (append_listing_json(&b, &res.rows[0]) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 201, &b);
	hw_buf_free(&b);
	return rc;
}

// POST /roblox/market/assets (Creator Hub item publish: creates listing + grants initial creator ownership)
static int handle_publish_asset(const market_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_MARKET_MAX_BODY) {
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
	char item_type[32] = "", item_key[100] = "", title[128] = "";
	char category[40] = "", subcategory[40] = "", desc[1024] = "", thumb[520] = "";
	int is_limited = 0;
	int64_t place_id = 1, price_units = 0, quantity = 1;

	if (json_get_string(body, req->body_len, "itemType", item_type, sizeof(item_type)) != 1 ||
	    !valid_item_type(item_type) || strcmp(item_type, "place") == 0) {
		return resp_err(resp, 400, "itemType must be a publishable catalog item type");
	}
	if (json_get_string(body, req->body_len, "itemKey", item_key, sizeof(item_key)) != 1 || !valid_item_key(item_key)) {
		return resp_err(resp, 400, "valid itemKey is required");
	}
	if (json_get_string(body, req->body_len, "title", title, sizeof(title)) != 1 || !title[0]) {
		return resp_err(resp, 400, "title is required");
	}
	if (json_get_i64(body, req->body_len, "placeId", &place_id) < 0 || place_id <= 0) {
		return resp_err(resp, 400, "invalid placeId");
	}
	if (json_get_i64(body, req->body_len, "priceUnits", &price_units) != 1 || price_units <= 0 ||
	    price_units > 1000000000LL) {
		return resp_err(resp, 400, "priceUnits must be between 1 and 1000000000");
	}
	if (json_get_i64(body, req->body_len, "quantity", &quantity) < 0 || quantity < 1 || quantity > 100000LL) {
		return resp_err(resp, 400, "invalid quantity");
	}
	if (json_get_string(body, req->body_len, "category", category, sizeof(category)) < 0) {
		return resp_err(resp, 400, "invalid category");
	}
	if (!category[0])
		snprintf(category, sizeof(category), "%s", item_type);
	else {
		for (char *c = category; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!valid_category(category)) return resp_err(resp, 400, "invalid category format");
	}
	if (json_get_string(body, req->body_len, "subcategory", subcategory, sizeof(subcategory)) < 0) {
		return resp_err(resp, 400, "invalid subcategory");
	}
	if (subcategory[0]) {
		for (char *c = subcategory; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!valid_category(subcategory)) return resp_err(resp, 400, "invalid subcategory format");
	}
	if (json_get_string(body, req->body_len, "description", desc, sizeof(desc)) < 0) {
		return resp_err(resp, 400, "invalid description");
	}
	if (json_get_string(body, req->body_len, "thumbnail", thumb, sizeof(thumb)) < 0 || !valid_thumbnail(thumb)) {
		return resp_err(resp, 400, "invalid thumbnail");
	}
	if (json_get_bool(body, req->body_len, "isLimited", &is_limited) < 0) {
		return resp_err(resp, 400, "invalid isLimited");
	}
	if (strcmp(item_type, "limited") == 0) is_limited = 1;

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

	char aid_s[32], pid_s[32], pr_s[32], qty_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
	snprintf(pr_s, sizeof(pr_s), "%" PRId64, price_units);
	snprintf(qty_s, sizeof(qty_s), "%" PRId64, quantity);

	const char *params[12] = {aid_s, item_type, pid_s,       item_key, title, pr_s,
	                          qty_s, category,  subcategory, desc,     thumb, is_limited ? "true" : "false"};
	const char *sql =
	    "INSERT INTO roblox_market_listings "
	    "(seller_account_id, item_type, place_id, item_key, title, price_units, quantity_total, quantity_remaining, "
	    "category, subcategory, description, thumbnail_url, is_limited) "
	    "VALUES ($1::bigint, $2, $3::bigint, $4, $5, $6::bigint, $7::int, $7::int, $8, $9, $10, $11, $12::bool) "
	    "RETURNING " SELECT_LISTING_COLS;
	if (pg_exec_conn(st->pg, conn, sql, 12, params, &res) != 0 || res.row_count == 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to publish asset listing");
	}
	hw_buf b;
	hw_buf_init(&b);
	if (append_listing_json(&b, &res.rows[0]) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		tx_rollback_and_release(st->pg, conn);
		return -1;
	}
	pg_result_free(&res);

	// Grant creator 1 copy in ownership so they can equip or trade their published item.
	const char *p_own[4] = {aid_s, item_type, pid_s, item_key};
	if (pg_exec_conn(
	        st->pg, conn,
	        "INSERT INTO roblox_market_ownership (account_id, item_type, place_id, item_key, quantity, updated_at) "
	        "VALUES ($1::bigint, $2, $3::bigint, $4, 1, NOW()) "
	        "ON CONFLICT (account_id, item_type, place_id, item_key) DO UPDATE SET "
	        "quantity = roblox_market_ownership.quantity + 1, updated_at = NOW()",
	        4, p_own, &res) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to grant creator ownership");
	}
	pg_result_free(&res);

	if (pg_exec_conn(st->pg, conn, "COMMIT", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "failed to commit asset publish");
	}
	pg_result_free(&res);
	st->pg->ops->release_conn(st->pg->impl, conn);

	int rc = resp_json_buf(resp, 201, &b);
	hw_buf_free(&b);
	return rc;
}

// GET /roblox/market/categories (compatible with catalog.roblox.com/v1/categories)
static int handle_get_categories(hw_app_http_resp *resp) {
	static const char BODY[] = "{\"Featured\":0,\"All\":1,\"Collectibles\":2,\"Clothing\":3,\"BodyParts\":4,\"Gear\":5,"
	                           "\"Accessories\":11,\"AvatarAnimations\":12,\"CommunityCreations\":13}";
	hw_app_http_resp_set_json(resp, 200, BODY);
	return 1;
}

// GET /roblox/market/subcategories (compatible with catalog.roblox.com/v1/subcategories)
static int handle_get_subcategories(hw_app_http_resp *resp) {
	static const char BODY[] = "{\"Featured\":0,\"All\":1,\"Collectibles\":2,\"Clothing\":3,\"BodyParts\":4,\"Gear\":5,"
	                           "\"Hats\":9,\"Faces\":10,\"Shirts\":12,\"TShirts\":13,\"Pants\":14,\"Heads\":15,"
	                           "\"Accessories\":19,\"Bundles\":37,\"Limiteds\":2,\"GamePasses\":34}";
	hw_app_http_resp_set_json(resp, 200, BODY);
	return 1;
}

// GET /roblox/market/topics (compatible with catalog.roblox.com/v1/topic/get-topics)
static int handle_get_topics(hw_app_http_resp *resp) {
	static const char BODY[] =
	    "{\"topics\":["
	    "{\"displayName\":\"Featured\",\"originalTopicName\":\"featured\",\"category\":\"all\"},"
	    "{\"displayName\":\"Limiteds\",\"originalTopicName\":\"limiteds\",\"category\":\"limited\"},"
	    "{\"displayName\":\"Hats\",\"originalTopicName\":\"hats\",\"category\":\"hat\"},"
	    "{\"displayName\":\"Shirts\",\"originalTopicName\":\"shirts\",\"category\":\"shirt\"},"
	    "{\"displayName\":\"Pants\",\"originalTopicName\":\"pants\",\"category\":\"pants\"},"
	    "{\"displayName\":\"Gear\",\"originalTopicName\":\"gear\",\"category\":\"gear\"},"
	    "{\"displayName\":\"Bundles\",\"originalTopicName\":\"bundles\",\"category\":\"bundle\"},"
	    "{\"displayName\":\"Game Passes\",\"originalTopicName\":\"game_passes\",\"category\":\"game_pass\"}"
	    "]}";
	hw_app_http_resp_set_json(resp, 200, BODY);
	return 1;
}

// GET /roblox/market/metadata (compatible with economy.roblox.com/v2/metadata)
static int handle_get_metadata(hw_app_http_resp *resp) {
	static const char BODY[] =
	    "{\"isMarketPlaceEnabled\":true,\"isItemsXchangeEnabled\":true,\"isGroupPayoutsEnabled\":false,"
	    "\"currencyName\":\"Robux\",\"marketplaceFeePercent\":0}";
	hw_app_http_resp_set_json(resp, 200, BODY);
	return 1;
}

// ---- Wave-3: Batch Item Details & Try-On Preview ----------------------------------------------

// POST /roblox/market/items/details/batch (compatible with catalog.roblox.com/v1/catalog/items/details)
// Body: `{"items":[{"itemKey":"..."},{"listingId":1}]}` or `{"itemKeys":["a","b"]}` (up to 64 items).
static int handle_items_details_batch(const market_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_MARKET_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 64 KiB");
	}
	const char *body = (const char *)req->body;
	const char *vs = NULL, *ve = NULL;
	int f = json_find_field(body, req->body_len, "items", &vs, &ve);
	int is_keys = 0;
	if (f <= 0) {
		f = json_find_field(body, req->body_len, "itemKeys", &vs, &ve);
		is_keys = 1;
	}
	if (f != 1 || vs + 2 > ve || *vs != '[' || *(ve - 1) != ']') {
		return resp_err(resp, 400, "items or itemKeys array is required");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"data\":[") != 0) {
		hw_buf_free(&b);
		return -1;
	}

	const char *p = skip_ws(vs + 1, ve - 1);
	size_t seen = 0;
	size_t emitted = 0;
	while (p < ve - 1) {
		if (seen >= 64) {
			hw_buf_free(&b);
			return resp_err(resp, 400, "batch exceeds max 64 items");
		}
		const char *elem_end = skip_json_value(p, ve - 1);
		if (!elem_end) {
			hw_buf_free(&b);
			return resp_err(resp, 400, "malformed element in batch");
		}

		char ikey[100] = "";
		int64_t lid = 0;
		if (is_keys) {
			if (*p != '"' || *(elem_end - 1) != '"') {
				hw_buf_free(&b);
				return resp_err(resp, 400, "itemKeys entries must be strings");
			}
			size_t kl = (size_t)((elem_end - 1) - (p + 1));
			if (kl == 0 || kl >= sizeof(ikey)) {
				hw_buf_free(&b);
				return resp_err(resp, 400, "invalid itemKey");
			}
			memcpy(ikey, p + 1, kl);
			ikey[kl] = '\0';
			if (!valid_item_key(ikey)) {
				hw_buf_free(&b);
				return resp_err(resp, 400, "invalid itemKey");
			}
		} else {
			size_t elen = (size_t)(elem_end - p);
			(void)json_get_string(p, elen, "itemKey", ikey, sizeof(ikey));
			(void)json_get_i64(p, elen, "listingId", &lid);
			if (!ikey[0] && lid <= 0) {
				hw_buf_free(&b);
				return resp_err(resp, 400, "each item requires itemKey or listingId");
			}
			if (ikey[0] && !valid_item_key(ikey)) {
				hw_buf_free(&b);
				return resp_err(resp, 400, "invalid itemKey");
			}
		}

		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (lid > 0) {
			char lid_s[32];
			snprintf(lid_s, sizeof(lid_s), "%" PRId64, lid);
			const char *qp[1] = {lid_s};
			if (pg_exec(st->pg,
			            "SELECT " SELECT_LISTING_COLS " FROM roblox_market_listings WHERE listing_id = $1::bigint", 1,
			            qp, &res) == 0 &&
			    res.row_count > 0) {
				if (emitted > 0 && buf_putc(&b, ',') != 0) {
					pg_result_free(&res);
					hw_buf_free(&b);
					return -1;
				}
				if (append_listing_json(&b, &res.rows[0]) != 0) {
					pg_result_free(&res);
					hw_buf_free(&b);
					return -1;
				}
				emitted++;
			}
		} else {
			const char *qp[1] = {ikey};
			if (pg_exec(st->pg,
			            "SELECT " SELECT_LISTING_COLS " FROM roblox_market_listings WHERE item_key = $1 "
			            "ORDER BY (status = 'active') DESC, price_units ASC, listing_id DESC LIMIT 1",
			            1, qp, &res) == 0 &&
			    res.row_count > 0) {
				if (emitted > 0 && buf_putc(&b, ',') != 0) {
					pg_result_free(&res);
					hw_buf_free(&b);
					return -1;
				}
				if (append_listing_json(&b, &res.rows[0]) != 0) {
					pg_result_free(&res);
					hw_buf_free(&b);
					return -1;
				}
				emitted++;
			}
		}
		pg_result_free(&res);
		seen++;

		p = skip_ws(elem_end, ve - 1);
		if (p < ve - 1) {
			if (*p != ',') {
				hw_buf_free(&b);
				return resp_err(resp, 400, "expected ',' in batch array");
			}
			p = skip_ws(p + 1, ve - 1);
		}
	}

	if (buf_puts(&b, "]}") != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// GET/POST /roblox/market/items/<item_key>/try-on (returns non-persistent avatar preview descriptor)
static int handle_item_try_on(const market_state *st, const hw_app_http_req *req, const char *item_key,
                              hw_app_http_resp *resp) {
	if (!valid_item_key(item_key)) return resp_err(resp, 400, "invalid itemKey");

	const char *qp[1] = {item_key};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	const char *sql =
	    "SELECT item_type, title, category, subcategory, thumbnail_url, price_units::text, listing_id::text "
	    "FROM roblox_market_listings WHERE item_key = $1 "
	    "ORDER BY (status = 'active') DESC, price_units ASC, listing_id DESC LIMIT 1";
	if (pg_exec(st->pg, sql, 1, qp, &res) != 0) {
		pg_result_free(&res);
		return resp_err(resp, 500, "try-on lookup failed");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		return resp_err(resp, 404, "item not found");
	}

	const char *itype = res.rows[0].cols[0] ? res.rows[0].cols[0] : "hat";
	const char *title = res.rows[0].cols[1] ? res.rows[0].cols[1] : item_key;
	const char *cat = res.rows[0].cols[2] ? res.rows[0].cols[2] : "general";
	const char *subcat = res.rows[0].cols[3] ? res.rows[0].cols[3] : "";
	const char *thumb = res.rows[0].cols[4] ? res.rows[0].cols[4] : "";
	const char *price = res.rows[0].cols[5] ? res.rows[0].cols[5] : "0";
	const char *lid = res.rows[0].cols[6] ? res.rows[0].cols[6] : "0";

	const char *slot = "accessory";
	if (strcmp(itype, "hat") == 0)
		slot = "hat";
	else if (strcmp(itype, "shirt") == 0)
		slot = "shirt";
	else if (strcmp(itype, "pants") == 0)
		slot = "pants";
	else if (strcmp(itype, "face") == 0)
		slot = "face";
	else if (strcmp(itype, "gear") == 0)
		slot = "gear";
	else if (strcmp(itype, "bundle") == 0)
		slot = "bundle";

	// Optional caller ownership flag so UI can show "Owned" vs "Buy & Equip".
	int owned = 0;
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	hw_roblox_session_lookup_fn fn = g_market_session_lookup ? g_market_session_lookup
	                                                         : hw_roblox_market_default_session_lookup;
	char serr[128] = "";
	if (fn(req, st->pg, &sess, serr, sizeof(serr)) == 1) {
		char aid_s[32];
		snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
		const char *op[2] = {aid_s, item_key};
		hw_app_pg_result ores;
		memset(&ores, 0, sizeof(ores));
		if (pg_exec(st->pg,
		            "SELECT 1 FROM roblox_market_ownership WHERE account_id = $1::bigint AND item_key = $2 LIMIT 1", 2,
		            op, &ores) == 0 &&
		    ores.row_count > 0) {
			owned = 1;
		}
		pg_result_free(&ores);
	}

	char preview_url[256];
	snprintf(preview_url, sizeof(preview_url), "/rbx/thumb/v1/assets/%s.png", item_key);

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"itemKey\":") != 0 || buf_json_str(&b, item_key) != 0 || buf_puts(&b, ",\"listingId\":") != 0 ||
	    buf_puts(&b, lid) != 0 || buf_puts(&b, ",\"itemType\":") != 0 || buf_json_str(&b, itype) != 0 ||
	    buf_puts(&b, ",\"slot\":") != 0 || buf_json_str(&b, slot) != 0 || buf_puts(&b, ",\"title\":") != 0 ||
	    buf_json_str(&b, title) != 0 || buf_puts(&b, ",\"category\":") != 0 || buf_json_str(&b, cat) != 0 ||
	    buf_puts(&b, ",\"subcategory\":") != 0 || buf_json_str(&b, subcat) != 0 ||
	    buf_puts(&b, ",\"priceUnits\":") != 0 || buf_puts(&b, price) != 0 || buf_puts(&b, ",\"owned\":") != 0 ||
	    buf_puts(&b, owned ? "true" : "false") != 0 ||
	    buf_puts(&b, ",\"preview\":{\"mode\":\"avatar_overlay\",\"thumbnail\":") != 0 ||
	    buf_json_str(&b, thumb[0] ? thumb : preview_url) != 0 || buf_puts(&b, ",\"persistent\":false}}") != 0) {
		pg_result_free(&res);
		hw_buf_free(&b);
		return -1;
	}
	pg_result_free(&res);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// ---- Module ABI callbacks ---------------------------------------------------------------------

static void *market_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	market_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	st->pg = host ? host->pg : NULL;
	if (st->pg) {
		if (market_init_schema(st, err, err_cap) != 0) {
			HW_WARN("roblox_market", "schema init deferred: %s", err ? err : "error");
		}
	} else {
		HW_WARN("roblox_market", "initialized without host->pg; DB endpoints will return 503");
	}
	return st;
}

static int market_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	market_state *st = state;
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	const char *p = req->path;
	static const char PFX[] = "/roblox/market";
	size_t pfx_len = sizeof(PFX) - 1;
	if (strncmp(p, PFX, pfx_len) != 0) return 0;
	const char *sub = p + pfx_len;
	if (*sub != '\0' && *sub != '/') return 0;

	if (strcmp(req->method, "GET") == 0) {
		if (strcmp(sub, "/health") == 0) return handle_health(st, resp);
		if (strcmp(sub, "/categories") == 0) return handle_get_categories(resp);
		if (strcmp(sub, "/subcategories") == 0) return handle_get_subcategories(resp);
		if (strcmp(sub, "/topics") == 0) return handle_get_topics(resp);
		if (strcmp(sub, "/metadata") == 0) return handle_get_metadata(resp);
	}

	if (!st->pg) {
		return resp_err(resp, 503, "postgres pool unavailable");
	}

	if (strcmp(req->method, "GET") == 0) {
		if (*sub == '\0' || strcmp(sub, "/") == 0 || strcmp(sub, "/listings") == 0) {
			return handle_list_listings(st, req, resp);
		}
		if (strncmp(sub, "/listings/", 10) == 0 && sub[10] != '\0' && strchr(sub + 10, '/') == NULL) {
			return handle_get_listing(st, sub + 10, resp);
		}
		if (strncmp(sub, "/trades/", 8) == 0 && sub[8] != '\0' && strchr(sub + 8, '/') == NULL) {
			return handle_get_trade(st, req, sub + 8, resp);
		}
		if (strcmp(sub, "/balances/me") == 0) {
			return handle_get_balance(st, req, resp);
		}
		if (strcmp(sub, "/ownership/me") == 0) {
			return handle_get_ownership(st, req, resp);
		}
		if (strcmp(sub, "/transactions") == 0) {
			return handle_get_transactions(st, req, resp);
		}
		if (strcmp(sub, "/trade-offers") == 0) {
			return handle_list_trade_offers(st, req, resp);
		}
		if (strcmp(sub, "/trade-offers/inbound/count") == 0) {
			return handle_inbound_offer_count(st, req, resp);
		}
		if (strncmp(sub, "/items/", 7) == 0) {
			const char *rest = sub + 7;
			const char *slash = strchr(rest, '/');
			if (slash && slash > rest) {
				size_t klen = (size_t)(slash - rest);
				if (klen < 100) {
					char ikey[100];
					memcpy(ikey, rest, klen);
					ikey[klen] = '\0';
					if (strcmp(slash, "/rap") == 0) return handle_get_item_rap(st, ikey, resp);
					if (strcmp(slash, "/resellers") == 0) return handle_get_item_resellers(st, req, ikey, resp);
					if (strcmp(slash, "/try-on") == 0) return handle_item_try_on(st, req, ikey, resp);
				}
			}
		}
		return resp_err(resp, 404, "not found");
	}

	if (strcmp(req->method, "POST") == 0) {
		if (strcmp(sub, "/listings") == 0) {
			return handle_create_listing(st, req, resp);
		}
		if (strcmp(sub, "/assets") == 0) {
			return handle_publish_asset(st, req, resp);
		}
		if (strcmp(sub, "/trades") == 0) {
			return handle_execute_trade(st, req, resp);
		}
		if (strcmp(sub, "/trade-offers") == 0) {
			return handle_create_trade_offer(st, req, 0, resp);
		}
		if (strcmp(sub, "/items/details/batch") == 0) {
			return handle_items_details_batch(st, req, resp);
		}
		if (strncmp(sub, "/items/", 7) == 0) {
			const char *rest = sub + 7;
			const char *slash = strchr(rest, '/');
			if (slash && slash > rest && (size_t)(slash - rest) < 100) {
				char ikey[100];
				size_t klen = (size_t)(slash - rest);
				memcpy(ikey, rest, klen);
				ikey[klen] = '\0';
				if (strcmp(slash, "/resellers") == 0) return handle_create_reseller_listing(st, req, ikey, resp);
				if (strcmp(slash, "/try-on") == 0) return handle_item_try_on(st, req, ikey, resp);
			}
		}
		int64_t oid = 0;
		char act[24] = "";
		if (split_offer_action(sub, &oid, act)) {
			if (strcmp(act, "accept") == 0) return handle_accept_trade_offer(st, req, oid, resp);
			if (strcmp(act, "decline") == 0) return handle_update_offer_status(st, req, oid, "declined", 1, resp);
			if (strcmp(act, "cancel") == 0) return handle_update_offer_status(st, req, oid, "cancelled", 0, resp);
			if (strcmp(act, "counter") == 0) return handle_create_trade_offer(st, req, oid, resp);
		}
		return resp_err(resp, 404, "not found");
	}

	if (strcmp(req->method, "DELETE") == 0) {
		if (strncmp(sub, "/listings/", 10) == 0 && sub[10] != '\0' && strchr(sub + 10, '/') == NULL) {
			return handle_cancel_listing(st, req, sub + 10, resp);
		}
		return resp_err(resp, 404, "not found");
	}

	return resp_err(resp, 405, "method not allowed");
}

static void market_destroy(void *state) {
	free(state);
}

static const hw_app_module ROBLOX_MARKET_MOD = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_market",
    .default_mounts = {"/roblox/market"},
    .default_mount_count = 1,
    .init = market_init,
    .on_http = market_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = market_destroy,
};

const hw_app_module *hw_app_roblox_market_v1(void) {
	return &ROBLOX_MARKET_MOD;
}
