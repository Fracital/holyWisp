/*
 * apps/roblox_tix.c - First-party Roblox Tix wallet app module (`use roblox_tix;`).
 *
 * Mounts `/roblox/tix` and provides:
 *   GET  /roblox/tix/health
 *   GET  /roblox/tix/config
 *   GET  /roblox/tix/balance
 *   GET  /roblox/tix/daily/status
 *   POST /roblox/tix/daily
 *   POST /roblox/tix/exchange
 *   GET  /roblox/tix/transactions?limit=30
 *
 * Unit scale:
 *   - `roblox_market_balances.balance_units` stores whole Robux (1 unit = 1 Robux; see
 *     `src/apps/roblox_market.c:588` and `handle_get_balance` at lines 1789-1818).
 *   - `roblox_tix_wallets.tix_units` stores whole Tix (`HW_ROBLOX_TIX_UNITS_PER_TIX = 1`).
 *   - Exchange rate `tix_per_robux` is whole Tix per whole Robux (default 10:1).
 */
#include "roblox_tix.h"

#include "holywisp/buf.h"
#include "holywisp/log.h"

#include "roblox_market.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

// Default economy knobs (defined in roblox_tix.h; overridable at init via `use roblox_tix ...;`):
//   HW_ROBLOX_TIX_DAILY_GRANT_TIX  = 250  (daily UTC login grant per account)
//   HW_ROBLOX_TIX_PER_ROBUX        = 10   (whole Tix required per 1 whole Robux)
//   HW_ROBLOX_TIX_MIN_EXCHANGE_TIX = 100  (minimum exchange lot size and step multiple)

// ---- Module state & session hook --------------------------------------------------------------

static hw_roblox_session_lookup_fn g_tix_session_lookup = NULL;
static atomic_uint_fast64_t g_tix_idem_seq = 1;

void hw_roblox_tix_set_session_lookup(hw_roblox_session_lookup_fn fn) {
	g_tix_session_lookup = fn;
}

#define TIX_RATE_BUCKETS       128u
#define TIX_RATE_WINDOW_SEC    10
#define TIX_RATE_MAX_MUTATIONS 20

typedef struct tix_rate_bucket {
	int64_t account_id;
	int64_t window_start;
	uint32_t count;
} tix_rate_bucket;

typedef struct tix_state {
	hw_app_pg_pool *pg;
	int64_t (*wall_sec)(void *clock_ud);
	uint64_t (*now_ms)(void *clock_ud);
	void *clock_ud;
	int schema_ready;
	int64_t daily_grant_tix;
	int64_t tix_per_robux;
	int64_t min_exchange_tix;
	pthread_mutex_t rate_mu;
	tix_rate_bucket rate_buckets[TIX_RATE_BUCKETS];
} tix_state;

// ---- Pure economy & time helpers --------------------------------------------------------------

int hw_roblox_tix_calc_exchange(int64_t tix_units, int64_t tix_per_robux, int64_t min_exchange_tix,
                                hw_roblox_tix_exchange_calc *out, char *err, size_t err_cap) {
	if (!out) {
		if (err && err_cap) snprintf(err, err_cap, "internal error");
		return -1;
	}
	memset(out, 0, sizeof(*out));
	if (tix_per_robux <= 0 || min_exchange_tix <= 0) {
		if (err && err_cap) snprintf(err, err_cap, "exchange configuration invalid");
		return -1;
	}
	if (tix_units <= 0) {
		if (err && err_cap) snprintf(err, err_cap, "tixUnits must be a positive integer");
		return -1;
	}
	if (tix_units < min_exchange_tix || (tix_units % min_exchange_tix) != 0) {
		if (err && err_cap) {
			snprintf(err, err_cap, "tixUnits must be a positive multiple of %" PRId64, min_exchange_tix);
		}
		return -1;
	}
	int64_t robux = tix_units / tix_per_robux;
	if (robux <= 0) {
		if (err && err_cap) snprintf(err, err_cap, "tixUnits is too small to yield at least 1 Robux");
		return -1;
	}
	if (robux > INT64_MAX / tix_per_robux) {
		if (err && err_cap) snprintf(err, err_cap, "exchange calculation overflow");
		return -1;
	}
	int64_t debited = robux * tix_per_robux;
	out->requested_tix = tix_units;
	out->debited_tix = debited;
	out->remainder_tix = tix_units - debited;
	out->robux_units = robux;
	return 0;
}

static const int64_t HW_TIX_CYCLE_BASE_REWARDS[HW_ROBLOX_TIX_CYCLE_DAYS] = {
    100,  // Day 1
    150,  // Day 2
    200,  // Day 3
    250,  // Day 4
    350,  // Day 5
    500,  // Day 6
    750,  // Day 7
    1000, // Day 8
    1500, // Day 9
    HW_ROBLOX_TIX_DAY10_BASE_TIX,
};

int hw_roblox_tix_is_weekend_utc(int64_t now_sec) {
	if (now_sec < 0) now_sec = 0;
	time_t t = (time_t)now_sec;
	struct tm utc_tm;
	if (!gmtime_r(&t, &utc_tm)) return 0;
	return (utc_tm.tm_wday == 0 || utc_tm.tm_wday == 6) ? 1 : 0;
}

int hw_roblox_tix_weekend_multiplier(int64_t now_sec) {
	return hw_roblox_tix_is_weekend_utc(now_sec) ? 2 : 1;
}

int64_t hw_roblox_tix_day_base_tix(int day) {
	if (day < 1 || day > HW_ROBLOX_TIX_CYCLE_DAYS) return 0;
	return HW_TIX_CYCLE_BASE_REWARDS[day - 1];
}

int64_t hw_roblox_tix_day_robux_bonus(int day) {
	return (day == HW_ROBLOX_TIX_CYCLE_DAYS) ? HW_ROBLOX_TIX_DAY10_ROBUX_BONUS : 0;
}

int hw_roblox_tix_next_claim_utc(int64_t now_sec, char *out, size_t out_cap) {
	if (!out || out_cap < 21) return -1;
	if (now_sec < 0) now_sec = 0;
	// Guard signed overflow before advancing to the next 86400-second UTC day.
	int64_t day_idx = now_sec / 86400;
	if (day_idx >= INT64_MAX / 86400) return -1;
	int64_t next_day = (day_idx + 1) * 86400;
	time_t t = (time_t)next_day;
	struct tm utc_tm;
	if (!gmtime_r(&t, &utc_tm)) return -1;
	int n = snprintf(out, out_cap, "%04d-%02d-%02dT00:00:00Z", utc_tm.tm_year + 1900, utc_tm.tm_mon + 1,
	                 utc_tm.tm_mday);
	return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
}

static int64_t tix_wall_sec(const tix_state *st) {
	if (st && st->wall_sec) return st->wall_sec(st->clock_ud);
	return (int64_t)time(NULL);
}

static uint64_t tix_now_ms(const tix_state *st) {
	if (st && st->now_ms) return st->now_ms(st->clock_ud);
	return (uint64_t)time(NULL) * 1000u;
}

// Per-account sliding-window rate limit for mutating endpoints (daily claim & exchange).
// Returns 0 if allowed, or retry-after seconds (> 0) when limited.
static int tix_rate_check(tix_state *st, int64_t account_id) {
	if (!st || account_id <= 0) return 0;
	int64_t now = tix_wall_sec(st);
	if (now < 0) now = 0;
	size_t idx = ((uint64_t)account_id * 11400714819323198485ULL) % TIX_RATE_BUCKETS;
	int retry_after = 0;

	pthread_mutex_lock(&st->rate_mu);
	tix_rate_bucket *b = &st->rate_buckets[idx];
	if (b->account_id != account_id || now < b->window_start || now - b->window_start >= TIX_RATE_WINDOW_SEC) {
		b->account_id = account_id;
		b->window_start = now;
		b->count = 1;
	} else if (b->count >= TIX_RATE_MAX_MUTATIONS) {
		int64_t rem = TIX_RATE_WINDOW_SEC - (now - b->window_start);
		retry_after = (rem > 0) ? (int)rem : 1;
	} else {
		b->count++;
	}
	pthread_mutex_unlock(&st->rate_mu);
	return retry_after;
}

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

static int buf_i64(hw_buf *b, int64_t v) {
	char tmp[32];
	int n = snprintf(tmp, sizeof(tmp), "%" PRId64, v);
	if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
	return hw_buf_append(b, tmp, (size_t)n);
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

static int resp_json_buf(hw_app_http_resp *resp, int status, const hw_buf *b) {
	static const char K_JSON_CT[] = "application/json; charset=utf-8";
	resp->status = status;
	memcpy(resp->content_type, K_JSON_CT, sizeof(K_JSON_CT));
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
	unsigned char n0 = (unsigned char)name[0];
	unsigned char nl = (n0 >= 'A' && n0 <= 'Z') ? (unsigned char)(n0 + 32) : n0;
	for (size_t i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		if (!hn) continue;
		unsigned char h0 = (unsigned char)hn[0];
		if (h0 >= 'A' && h0 <= 'Z') h0 = (unsigned char)(h0 + 32);
		if (h0 == nl && strcasecmp(hn, name) == 0) {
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

static int valid_idempotency_key(const char *s) {
	if (!s || !*s) return 0;
	size_t n = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++, n++) {
		if (*p < 0x21u || *p > 0x7eu) return 0;
	}
	return n > 0 && n <= HW_ROBLOX_TIX_MAX_IDEMPOTENCY;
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

static int parse_limit(const char *query, int *limit_out) {
	*limit_out = HW_ROBLOX_TIX_DEFAULT_LIMIT;
	char buf[32];
	int f = query_param(query, "limit", buf, sizeof(buf));
	if (f < 0) return -1;
	if (f == 0 || !buf[0]) return 0;
	int64_t v = 0;
	if (parse_i64(buf, &v) != 0 || v < 1) return -1;
	if (v > HW_ROBLOX_TIX_MAX_LIMIT) v = HW_ROBLOX_TIX_MAX_LIMIT;
	*limit_out = (int)v;
	return 0;
}

// ---- Session resolution -----------------------------------------------------------------------

static int resolve_session(const tix_state *st, const hw_app_http_req *req, hw_roblox_account_session *out,
                           hw_app_http_resp *resp) {
	hw_roblox_session_lookup_fn fn = g_tix_session_lookup ? g_tix_session_lookup
	                                                      : hw_roblox_market_default_session_lookup;
	char err[256] = "";
	int rc = fn(req, st->pg, out, err, sizeof(err));
	if (rc < 0) {
		HW_WARN("roblox_tix", "session lookup failed: %s", err);
		return resp_err(resp, 503, "session lookup unavailable");
	}
	if (rc == 0) {
		return resp_err(resp, 401, "not signed in");
	}
	return 0;
}

// ---- Minimal JSON object field extractors -----------------------------------------------------

static const char *skip_ws(const char *p, const char *end) {
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *skip_json_string(const char *p, const char *end) {
	if (p >= end || *p != '"') return NULL;
	p++;
	while (p < end) {
		if (*p == '\\') {
			if (end - p < 2) return NULL;
			p += 2;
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
			if (*p == open) {
				depth++;
			} else if (*p == close) {
				depth--;
			}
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
	int found = 0;
	for (;;) {
		p = skip_ws(p, end);
		if (p >= end) return -1;
		if (*p == '}') {
			p = skip_ws(p + 1, end);
			return (p == end) ? found : -1;
		}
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
			if (found) return -1;
			*val_out = vs;
			*val_end_out = ve;
			found = 1;
		}
		p = skip_ws(ve, end);
		if (p >= end) return -1;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '}') {
			p = skip_ws(p + 1, end);
			return (p == end) ? found : -1;
		}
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

// ---- Schema & Migrations ----------------------------------------------------------------------

static int tix_init_schema(tix_state *st, char *err, size_t err_cap) {
	static const char *const STMTS[] = {
	    "CREATE TABLE IF NOT EXISTS roblox_schema_migrations ("
	    "module TEXT NOT NULL,"
	    "version INTEGER NOT NULL,"
	    "applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "PRIMARY KEY (module, version)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS roblox_tix_wallets ("
	    "account_id BIGINT PRIMARY KEY CHECK (account_id > 0),"
	    "tix_units BIGINT NOT NULL DEFAULT 0 CHECK (tix_units >= 0),"
	    "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()"
	    ");",

	    "CREATE TABLE IF NOT EXISTS roblox_tix_daily_claims ("
	    "account_id BIGINT NOT NULL,"
	    "claim_date DATE NOT NULL,"
	    "tix_units BIGINT NOT NULL CHECK (tix_units > 0),"
	    "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "PRIMARY KEY (account_id, claim_date)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS roblox_tix_ledger ("
	    "ledger_id BIGSERIAL PRIMARY KEY,"
	    "account_id BIGINT NOT NULL,"
	    "entry_type TEXT NOT NULL CHECK (entry_type IN ('daily_grant','exchange_debit','exchange_credit','admin_grant')),"
	    "delta_units BIGINT NOT NULL CHECK (delta_units <> 0),"
	    "balance_after_units BIGINT NOT NULL CHECK (balance_after_units >= 0),"
	    "idempotency_key TEXT NOT NULL,"
	    "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()"
	    ");",

	    "CREATE UNIQUE INDEX IF NOT EXISTS idx_roblox_tix_ledger_idem "
	    "ON roblox_tix_ledger (idempotency_key);",

	    "CREATE INDEX IF NOT EXISTS idx_roblox_tix_ledger_account "
	    "ON roblox_tix_ledger (account_id, created_at DESC, ledger_id DESC);",

	    // Append-only guard: Tix ledger rows are written once and cannot be updated or deleted.
	    "CREATE OR REPLACE FUNCTION roblox_tix_ledger_no_mutate() RETURNS TRIGGER AS $$ "
	    "BEGIN "
	    "RAISE EXCEPTION 'roblox_tix_ledger is append-only'; "
	    "END; "
	    "$$ LANGUAGE plpgsql;",

	    "DROP TRIGGER IF EXISTS trg_roblox_tix_ledger_no_mutate ON roblox_tix_ledger;",

	    "CREATE TRIGGER trg_roblox_tix_ledger_no_mutate "
	    "BEFORE UPDATE OR DELETE ON roblox_tix_ledger "
	    "FOR EACH ROW EXECUTE FUNCTION roblox_tix_ledger_no_mutate();",

	    "INSERT INTO roblox_schema_migrations (module, version) VALUES ('roblox_tix', 1) "
	    "ON CONFLICT (module, version) DO NOTHING;",
	};

	for (size_t i = 0; i < sizeof(STMTS) / sizeof(STMTS[0]); i++) {
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (pg_exec(st->pg, STMTS[i], 0, NULL, &res) != 0) {
			if (err && err_cap > 0) {
				snprintf(err, err_cap, "tix migration %zu failed: %.200s", i, res.err[0] ? res.err : "pg error");
			}
			pg_result_free(&res);
			return -1;
		}
		pg_result_free(&res);
	}
	st->schema_ready = 1;
	return 0;
}

// ---- HTTP Handlers ----------------------------------------------------------------------------

static int handle_health(const tix_state *st, hw_app_http_resp *resp) {
	char body[160];
	snprintf(body, sizeof(body), "{\"ok\":true,\"module\":\"roblox_tix\",\"pg\":%s,\"schemaReady\":%s}",
	         st->pg ? "true" : "false", st->schema_ready ? "true" : "false");
	hw_app_http_resp_set_json(resp, 200, body);
	return 1;
}

// Convert civil UTC date (year, month 1..12, day 1..31) to days since 1970-01-01.
// Uses Howard Hinnant's branch-free civil-to-days formula to avoid locale/TZ dependence.
static int64_t days_from_civil(int y, unsigned m, unsigned d) {
	y -= m <= 2;
	int64_t era = (y >= 0 ? y : y - 399) / 400;
	unsigned yoe = (unsigned)(y - era * 400);
	unsigned doy = (153 * (m + (m > 2 ? (unsigned)-3 : 9)) + 2) / 5 + d - 1;
	unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + (int64_t)doe - 719468;
}

static unsigned days_in_month(int y, unsigned m) {
	static const unsigned DAYS[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (m < 1 || m > 12) return 0;
	if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0))) return 29;
	return DAYS[m - 1];
}

static int parse_iso_date_day(const char *s, int64_t *day_out) {
	if (!s || !day_out) return -1;
	for (size_t i = 0; i < 10; i++) {
		if (i == 4 || i == 7) {
			if (s[i] != '-') return -1;
		} else if (!isdigit((unsigned char)s[i])) {
			return -1;
		}
	}
	if (s[10] != '\0') return -1;
	int y = (s[0] - '0') * 1000 + (s[1] - '0') * 100 + (s[2] - '0') * 10 + (s[3] - '0');
	unsigned m = (unsigned)((s[5] - '0') * 10 + (s[6] - '0'));
	unsigned d = (unsigned)((s[8] - '0') * 10 + (s[9] - '0'));
	if (y < 1970 || y > 9999 || m < 1 || m > 12) return -1;
	unsigned max_d = days_in_month(y, m);
	if (d < 1 || d > max_d) return -1;
	*day_out = days_from_civil(y, m, d);
	return 0;
}

typedef struct tix_streak_info {
	int can_claim_today;
	int streak;
	int current_day; // 1..10
} tix_streak_info;

static void compute_streak_from_pg_rows(const hw_app_pg_result *res, int64_t now_sec, tix_streak_info *out) {
	memset(out, 0, sizeof(*out));
	if (now_sec < 0) now_sec = 0;
	int64_t today_day = now_sec / 86400;
	int claimed_today = 0;
	int streak = 0;
	int64_t expected = today_day;

	if (res && res->row_count > 0) {
		for (size_t i = 0; i < res->row_count; i++) {
			if (res->rows[i].col_count < 1 || !res->rows[i].cols[0]) continue;
			int64_t row_day = 0;
			if (parse_iso_date_day(res->rows[i].cols[0], &row_day) != 0) continue;
			if (row_day > today_day) continue;

			if (streak == 0 && !claimed_today) {
				if (row_day == today_day) {
					claimed_today = 1;
					streak = 1;
					expected = today_day - 1;
					continue;
				}
				if (row_day == today_day - 1) {
					streak = 1;
					expected = today_day - 2;
					continue;
				}
				break;
			}

			if (row_day == expected + 1) continue; // Duplicate date row.
			if (row_day == expected) {
				streak++;
				expected--;
			} else {
				break;
			}
		}
	}

	out->can_claim_today = claimed_today ? 0 : 1;
	out->streak = streak;
	if (claimed_today) {
		out->current_day = ((streak - 1) % HW_ROBLOX_TIX_CYCLE_DAYS) + 1;
	} else {
		out->current_day = (streak % HW_ROBLOX_TIX_CYCLE_DAYS) + 1;
	}
}

static int buf_daily_days_json(hw_buf *b, const tix_streak_info *si, int is_weekend, int multiplier) {
	if (buf_putc(b, '[') != 0) return -1;
	for (int d = 1; d <= HW_ROBLOX_TIX_CYCLE_DAYS; d++) {
		int64_t base_tix = hw_roblox_tix_day_base_tix(d);
		int64_t eff_tix = base_tix * (int64_t)multiplier;
		int64_t robux_bonus = hw_roblox_tix_day_robux_bonus(d);
		const char *status = "locked";
		if (si->can_claim_today) {
			if (d < si->current_day) {
				status = "claimed";
			} else if (d == si->current_day) {
				status = "claimable";
			}
		} else {
			if (d <= si->current_day) status = "claimed";
		}

		if (d > 1 && buf_putc(b, ',') != 0) return -1;
		if (buf_puts(b, "{\"day\":") != 0 || buf_i64(b, d) != 0 || buf_puts(b, ",\"baseTix\":") != 0 ||
		    buf_i64(b, base_tix) != 0 || buf_puts(b, ",\"effectiveTix\":") != 0 || buf_i64(b, eff_tix) != 0 ||
		    buf_puts(b, ",\"robuxBonus\":") != 0 || buf_i64(b, robux_bonus) != 0 || buf_puts(b, ",\"status\":") != 0 ||
		    buf_json_str(b, status) != 0 || buf_puts(b, ",\"weekendBonus\":") != 0 ||
		    buf_puts(b, is_weekend ? "true" : "false") != 0 || buf_putc(b, '}') != 0) {
			return -1;
		}
	}
	return buf_putc(b, ']');
}

// GET /roblox/tix/config (public)
static int handle_config(const tix_state *st, hw_app_http_resp *resp) {
	int64_t now_sec = tix_wall_sec(st);
	int is_weekend = hw_roblox_tix_is_weekend_utc(now_sec);
	int multiplier = is_weekend ? 2 : 1;
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"dailyGrantTix\":") != 0 || buf_i64(&b, st->daily_grant_tix) != 0 ||
	    buf_puts(&b, ",\"tixPerRobux\":") != 0 || buf_i64(&b, st->tix_per_robux) != 0 ||
	    buf_puts(&b, ",\"minExchangeTix\":") != 0 || buf_i64(&b, st->min_exchange_tix) != 0 ||
	    buf_puts(&b, ",\"cycleDays\":") != 0 || buf_i64(&b, HW_ROBLOX_TIX_CYCLE_DAYS) != 0 ||
	    buf_puts(&b, ",\"day10RobuxBonus\":") != 0 || buf_i64(&b, HW_ROBLOX_TIX_DAY10_ROBUX_BONUS) != 0 ||
	    buf_puts(&b, ",\"isWeekend\":") != 0 || buf_puts(&b, is_weekend ? "true" : "false") != 0 ||
	    buf_puts(&b, ",\"multiplier\":") != 0 || buf_i64(&b, multiplier) != 0 || buf_putc(&b, '}') != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// GET /roblox/tix/daily/status (authenticated)
static int handle_daily_status(const tix_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char aid_str[32];
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	const char *p1[1] = {aid_str};

	hw_app_pg_result dres;
	memset(&dres, 0, sizeof(dres));
	if (pg_exec(st->pg,
	            "SELECT to_char(claim_date, 'YYYY-MM-DD') FROM roblox_tix_daily_claims "
	            "WHERE account_id = $1::bigint ORDER BY claim_date DESC LIMIT 60",
	            1, p1, &dres) != 0) {
		pg_result_free(&dres);
		return resp_err(resp, 503, "daily claim status unavailable");
	}

	int64_t now_sec = tix_wall_sec(st);
	tix_streak_info si;
	compute_streak_from_pg_rows(&dres, now_sec, &si);
	pg_result_free(&dres);

	int is_weekend = hw_roblox_tix_is_weekend_utc(now_sec);
	int multiplier = is_weekend ? 2 : 1;
	int64_t today_base_tix = hw_roblox_tix_day_base_tix(si.current_day);
	int64_t today_reward_tix = today_base_tix * (int64_t)multiplier;
	int64_t today_reward_robux = hw_roblox_tix_day_robux_bonus(si.current_day);

	char next_claim[32] = "";
	if (hw_roblox_tix_next_claim_utc(now_sec, next_claim, sizeof(next_claim)) != 0) {
		snprintf(next_claim, sizeof(next_claim), "1970-01-02T00:00:00Z");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"ok\":true,\"canClaimToday\":") != 0 ||
	    buf_puts(&b, si.can_claim_today ? "true" : "false") != 0 || buf_puts(&b, ",\"streak\":") != 0 ||
	    buf_i64(&b, si.streak) != 0 || buf_puts(&b, ",\"currentDay\":") != 0 || buf_i64(&b, si.current_day) != 0 ||
	    buf_puts(&b, ",\"cycleDays\":") != 0 || buf_i64(&b, HW_ROBLOX_TIX_CYCLE_DAYS) != 0 ||
	    buf_puts(&b, ",\"isWeekend\":") != 0 || buf_puts(&b, is_weekend ? "true" : "false") != 0 ||
	    buf_puts(&b, ",\"multiplier\":") != 0 || buf_i64(&b, multiplier) != 0 ||
	    buf_puts(&b, ",\"todayBaseTix\":") != 0 || buf_i64(&b, today_base_tix) != 0 ||
	    buf_puts(&b, ",\"todayRewardTix\":") != 0 || buf_i64(&b, today_reward_tix) != 0 ||
	    buf_puts(&b, ",\"todayRewardRobux\":") != 0 || buf_i64(&b, today_reward_robux) != 0 ||
	    buf_puts(&b, ",\"nextClaimUtc\":") != 0 || buf_json_str(&b, next_claim) != 0 ||
	    buf_puts(&b, ",\"days\":") != 0 || buf_daily_days_json(&b, &si, is_weekend, multiplier) != 0 ||
	    buf_putc(&b, '}') != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// GET /roblox/tix/balance (authenticated)
static int handle_balance(const tix_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char aid_str[32];
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	const char *p1[1] = {aid_str};

	int64_t tix_units = 0;
	hw_app_pg_result tres;
	memset(&tres, 0, sizeof(tres));
	if (pg_exec(st->pg, "SELECT tix_units::text FROM roblox_tix_wallets WHERE account_id = $1::bigint", 1, p1, &tres) !=
	    0) {
		pg_result_free(&tres);
		return resp_err(resp, 503, "tix wallet unavailable");
	}
	if (tres.row_count > 0 && tres.rows[0].col_count >= 1) {
		if (!tres.rows || !tres.rows[0].cols || !tres.rows[0].cols[0] ||
		    parse_i64(tres.rows[0].cols[0], &tix_units) != 0 || tix_units < 0) {
			pg_result_free(&tres);
			return resp_err(resp, 500, "corrupt tix wallet balance");
		}
	}
	pg_result_free(&tres);

	int64_t robux_units = 0;
	hw_app_pg_result rres;
	memset(&rres, 0, sizeof(rres));
	if (pg_exec(st->pg, "SELECT balance_units::text FROM roblox_market_balances WHERE account_id = $1::bigint", 1, p1,
	            &rres) != 0) {
		pg_result_free(&rres);
		return resp_err(resp, 503, "robux balance unavailable");
	}
	if (rres.row_count > 0 && rres.rows[0].col_count >= 1) {
		if (!rres.rows || !rres.rows[0].cols || !rres.rows[0].cols[0] ||
		    parse_i64(rres.rows[0].cols[0], &robux_units) != 0 || robux_units < 0) {
			pg_result_free(&rres);
			return resp_err(resp, 500, "corrupt robux balance");
		}
	}
	pg_result_free(&rres);

	int daily_available = 1;
	hw_app_pg_result dres;
	memset(&dres, 0, sizeof(dres));
	if (pg_exec(st->pg,
	            "SELECT 1 FROM roblox_tix_daily_claims "
	            "WHERE account_id = $1::bigint AND claim_date = (NOW() AT TIME ZONE 'UTC')::date LIMIT 1",
	            1, p1, &dres) != 0) {
		pg_result_free(&dres);
		return resp_err(resp, 503, "daily claim status unavailable");
	}
	if (dres.row_count > 0) daily_available = 0;
	pg_result_free(&dres);

	char next_claim[32] = "";
	if (hw_roblox_tix_next_claim_utc(tix_wall_sec(st), next_claim, sizeof(next_claim)) != 0) {
		snprintf(next_claim, sizeof(next_claim), "1970-01-02T00:00:00Z");
	}

	int64_t tix_display = tix_units / HW_ROBLOX_TIX_UNITS_PER_TIX;
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"accountId\":") != 0 || buf_i64(&b, sess.account_id) != 0 ||
	    buf_puts(&b, ",\"tixUnits\":") != 0 || buf_i64(&b, tix_units) != 0 || buf_puts(&b, ",\"tix\":") != 0 ||
	    buf_i64(&b, tix_display) != 0 || buf_puts(&b, ",\"robuxUnits\":") != 0 || buf_i64(&b, robux_units) != 0 ||
	    buf_puts(&b, ",\"dailyAvailable\":") != 0 || buf_puts(&b, daily_available ? "true" : "false") != 0 ||
	    buf_puts(&b, ",\"nextClaimUtc\":") != 0 || buf_json_str(&b, next_claim) != 0 ||
	    buf_puts(&b, ",\"rate\":{\"tixPerRobux\":") != 0 || buf_i64(&b, st->tix_per_robux) != 0 ||
	    buf_puts(&b, "}}") != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

static int resp_rate_limited(hw_app_http_resp *resp, int retry_after) {
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"error\":\"rate_limited\",\"retryAfterSec\":") != 0 || buf_i64(&b, retry_after) != 0 ||
	    buf_putc(&b, '}') != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = resp_json_buf(resp, 429, &b);
	hw_buf_free(&b);
	return rc;
}

// POST /roblox/tix/daily (authenticated; idempotent per UTC day, 10-day streak + weekend 2x + Day 10 Robux bonus)
static int handle_daily(tix_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!st->pg || !st->pg->ops || !st->pg->ops->acquire_conn || !st->pg->ops->exec_params_conn ||
	    !st->pg->ops->release_conn) {
		return resp_err(resp, 503, "postgres transactional pool unavailable");
	}

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	int retry_after = tix_rate_check(st, sess.account_id);
	if (retry_after > 0) return resp_rate_limited(resp, retry_after);

	int64_t now_sec = tix_wall_sec(st);
	char next_claim[32] = "";
	if (hw_roblox_tix_next_claim_utc(now_sec, next_claim, sizeof(next_claim)) != 0) {
		snprintf(next_claim, sizeof(next_claim), "1970-01-02T00:00:00Z");
	}
	int is_weekend = hw_roblox_tix_is_weekend_utc(now_sec);
	int multiplier = is_weekend ? 2 : 1;

	void *conn = st->pg->ops->acquire_conn(st->pg->impl);
	if (!conn) return resp_err(resp, 503, "postgres connection pool busy");

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec_conn(st->pg, conn, "BEGIN", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		st->pg->ops->release_conn(st->pg->impl, conn);
		return resp_err(resp, 503, "failed to begin transaction");
	}
	pg_result_free(&res);

	char aid_str[32];
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	const char *p_aid[1] = {aid_str};

	// Ensure wallet row exists and lock it before checking or granting.
	if (pg_exec_conn(st->pg, conn,
	                 "INSERT INTO roblox_tix_wallets (account_id, tix_units) "
	                 "VALUES ($1::bigint, 0) ON CONFLICT (account_id) DO NOTHING",
	                 1, p_aid, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to prepare tix wallet");
	}
	pg_result_free(&res);

	if (pg_exec_conn(st->pg, conn,
	                 "SELECT tix_units::text FROM roblox_tix_wallets WHERE account_id = $1::bigint FOR UPDATE", 1,
	                 p_aid, &res) != 0 ||
	    res.row_count == 0 || res.rows[0].col_count < 1) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to lock tix wallet");
	}
	int64_t cur_tix = 0;
	if (!res.rows[0].cols[0] || parse_i64(res.rows[0].cols[0], &cur_tix) != 0 || cur_tix < 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "corrupt tix wallet balance");
	}
	pg_result_free(&res);

	// Read recent claim dates to determine the 10-day streak position before inserting today's claim.
	if (pg_exec_conn(st->pg, conn,
	                 "SELECT to_char(claim_date, 'YYYY-MM-DD') FROM roblox_tix_daily_claims "
	                 "WHERE account_id = $1::bigint ORDER BY claim_date DESC LIMIT 60",
	                 1, p_aid, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to read daily claim streak");
	}
	tix_streak_info si_before;
	compute_streak_from_pg_rows(&res, now_sec, &si_before);
	pg_result_free(&res);

	int claim_day_num = si_before.current_day;
	int64_t base_tix = hw_roblox_tix_day_base_tix(claim_day_num);
	// Primary key (account_id, claim_date) guarantees at most one grant per UTC day.
	if (base_tix <= 0 || multiplier <= 0 || base_tix > INT64_MAX / (int64_t)multiplier) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "daily reward configuration overflow");
	}
	int64_t grant_tix = base_tix * (int64_t)multiplier;
	int64_t grant_robux = hw_roblox_tix_day_robux_bonus(claim_day_num);
	char grant_str[32];
	snprintf(grant_str, sizeof(grant_str), "%" PRId64, grant_tix);
	const char *p_claim[2] = {aid_str, grant_str};
	if (pg_exec_conn(st->pg, conn,
	                 "INSERT INTO roblox_tix_daily_claims (account_id, claim_date, tix_units) "
	                 "VALUES ($1::bigint, (NOW() AT TIME ZONE 'UTC')::date, $2::bigint) "
	                 "ON CONFLICT (account_id, claim_date) DO NOTHING "
	                 "RETURNING to_char(claim_date, 'YYYY-MM-DD')",
	                 2, p_claim, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to record daily claim");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		hw_buf b;
		hw_buf_init(&b);
		if (buf_puts(&b, "{\"error\":\"already_claimed\",\"tixUnits\":") != 0 || buf_i64(&b, cur_tix) != 0 ||
		    buf_puts(&b, ",\"nextClaimUtc\":") != 0 || buf_json_str(&b, next_claim) != 0 || buf_putc(&b, '}') != 0) {
			hw_buf_free(&b);
			return -1;
		}
		int rc = resp_json_buf(resp, 409, &b);
		hw_buf_free(&b);
		return rc;
	}

	char claim_day[32] = "";
	if (res.rows[0].col_count < 1 || !res.rows[0].cols || !res.rows[0].cols[0] || !res.rows[0].cols[0][0]) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "missing claim date from database");
	}
	snprintf(claim_day, sizeof(claim_day), "%s", res.rows[0].cols[0]);
	int64_t claim_day_idx = 0;
	if (parse_iso_date_day(claim_day, &claim_day_idx) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "invalid claim date from database");
	}
	pg_result_free(&res);

	if (cur_tix > INT64_MAX - grant_tix) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 409, "tix balance overflow");
	}
	int64_t new_tix = cur_tix + grant_tix;

	const char *p_upd[2] = {grant_str, aid_str};
	if (pg_exec_conn(st->pg, conn,
	                 "UPDATE roblox_tix_wallets SET tix_units = tix_units + $1::bigint, updated_at = NOW() "
	                 "WHERE account_id = $2::bigint",
	                 2, p_upd, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to credit tix wallet");
	}
	pg_result_free(&res);

	char new_tix_str[32], idem_key[96];
	snprintf(new_tix_str, sizeof(new_tix_str), "%" PRId64, new_tix);
	snprintf(idem_key, sizeof(idem_key), "daily:%" PRId64 ":%s", sess.account_id, claim_day);
	const char *p_led[4] = {aid_str, grant_str, new_tix_str, idem_key};
	if (pg_exec_conn(st->pg, conn,
	                 "INSERT INTO roblox_tix_ledger "
	                 "(account_id, entry_type, delta_units, balance_after_units, idempotency_key) "
	                 "VALUES ($1::bigint, 'daily_grant', $2::bigint, $3::bigint, $4)",
	                 4, p_led, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to write tix ledger row");
	}
	pg_result_free(&res);

	// Read Robux balance, and on Day 10 atomically credit the 1000 Robux milestone bonus.
	int64_t new_robux = 0;
	if (grant_robux > 0) {
		if (pg_exec_conn(st->pg, conn,
		                 "INSERT INTO roblox_market_balances (account_id, balance_units) "
		                 "VALUES ($1::bigint, 0) ON CONFLICT (account_id) DO NOTHING",
		                 1, p_aid, &res) != 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 503, "failed to prepare robux balance row");
		}
		pg_result_free(&res);

		if (pg_exec_conn(st->pg, conn,
		                 "SELECT balance_units::text FROM roblox_market_balances "
		                 "WHERE account_id = $1::bigint FOR UPDATE",
		                 1, p_aid, &res) != 0 ||
		    res.row_count == 0 || res.rows[0].col_count < 1) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 503, "failed to lock robux balance");
		}
		int64_t cur_robux = 0;
		if (!res.rows[0].cols[0] || parse_i64(res.rows[0].cols[0], &cur_robux) != 0 || cur_robux < 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 500, "corrupt robux balance");
		}
		pg_result_free(&res);

		if (cur_robux > INT64_MAX - grant_robux) {
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 409, "robux balance overflow");
		}
		new_robux = cur_robux + grant_robux;

		char robux_str[32], new_robux_str[32], robux_idem[108];
		snprintf(robux_str, sizeof(robux_str), "%" PRId64, grant_robux);
		snprintf(new_robux_str, sizeof(new_robux_str), "%" PRId64, new_robux);
		snprintf(robux_idem, sizeof(robux_idem), "daily_robux:%" PRId64 ":%s", sess.account_id, claim_day);

		const char *p_rupd[2] = {robux_str, aid_str};
		if (pg_exec_conn(st->pg, conn,
		                 "UPDATE roblox_market_balances SET balance_units = balance_units + $1::bigint, "
		                 "updated_at = NOW() WHERE account_id = $2::bigint",
		                 2, p_rupd, &res) != 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 503, "failed to credit day 10 robux bonus");
		}
		pg_result_free(&res);

		const char *p_mled[4] = {aid_str, robux_str, new_robux_str, robux_idem};
		if (pg_exec_conn(st->pg, conn,
		                 "INSERT INTO roblox_market_ledger "
		                 "(trade_id, account_id, entry_type, delta_units, balance_after_units, idempotency_key) "
		                 "VALUES (NULL, $1::bigint, 'grant', $2::bigint, $3::bigint, $4)",
		                 4, p_mled, &res) != 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 503, "failed to write day 10 robux ledger row");
		}
		pg_result_free(&res);
	} else {
		if (pg_exec_conn(st->pg, conn,
		                 "SELECT balance_units::text FROM roblox_market_balances WHERE account_id = $1::bigint", 1,
		                 p_aid, &res) != 0) {
			pg_result_free(&res);
			tx_rollback_and_release(st->pg, conn);
			return resp_err(resp, 503, "failed to read robux balance");
		}
		if (res.row_count > 0 && res.rows[0].col_count >= 1) {
			if (!res.rows[0].cols[0] || parse_i64(res.rows[0].cols[0], &new_robux) != 0 || new_robux < 0) {
				pg_result_free(&res);
				tx_rollback_and_release(st->pg, conn);
				return resp_err(resp, 500, "corrupt robux balance");
			}
		}
		pg_result_free(&res);
	}

	if (pg_exec_conn(st->pg, conn, "COMMIT", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to commit daily claim");
	}
	pg_result_free(&res);
	st->pg->ops->release_conn(st->pg->impl, conn);

	tix_streak_info si_after = {
	    .can_claim_today = 0,
	    .streak = si_before.streak + 1,
	    .current_day = claim_day_num,
	};

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"ok\":true,\"accountId\":") != 0 || buf_i64(&b, sess.account_id) != 0 ||
	    buf_puts(&b, ",\"tixUnits\":") != 0 || buf_i64(&b, new_tix) != 0 || buf_puts(&b, ",\"tix\":") != 0 ||
	    buf_i64(&b, new_tix / HW_ROBLOX_TIX_UNITS_PER_TIX) != 0 || buf_puts(&b, ",\"robuxUnits\":") != 0 ||
	    buf_i64(&b, new_robux) != 0 || buf_puts(&b, ",\"grantedTix\":") != 0 || buf_i64(&b, grant_tix) != 0 ||
	    buf_puts(&b, ",\"grantedTixUnits\":") != 0 || buf_i64(&b, grant_tix) != 0 ||
	    buf_puts(&b, ",\"grantedRobux\":") != 0 || buf_i64(&b, grant_robux) != 0 || buf_puts(&b, ",\"streak\":") != 0 ||
	    buf_i64(&b, si_after.streak) != 0 || buf_puts(&b, ",\"currentDay\":") != 0 ||
	    buf_i64(&b, si_after.current_day) != 0 || buf_puts(&b, ",\"cycleDays\":") != 0 ||
	    buf_i64(&b, HW_ROBLOX_TIX_CYCLE_DAYS) != 0 || buf_puts(&b, ",\"isWeekend\":") != 0 ||
	    buf_puts(&b, is_weekend ? "true" : "false") != 0 || buf_puts(&b, ",\"multiplier\":") != 0 ||
	    buf_i64(&b, multiplier) != 0 || buf_puts(&b, ",\"dailyAvailable\":false,\"nextClaimUtc\":") != 0 ||
	    buf_json_str(&b, next_claim) != 0 || buf_puts(&b, ",\"days\":") != 0 ||
	    buf_daily_days_json(&b, &si_after, is_weekend, multiplier) != 0 || buf_putc(&b, '}') != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// POST /roblox/tix/exchange (authenticated; atomic Tix debit + Robux credit)
static int handle_exchange(tix_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0 || req->body_len > HW_ROBLOX_TIX_MAX_BODY) {
		return resp_err(resp, 400, "request body missing or exceeds 16 KiB");
	}
	if (!st->pg || !st->pg->ops || !st->pg->ops->acquire_conn || !st->pg->ops->exec_params_conn ||
	    !st->pg->ops->release_conn) {
		return resp_err(resp, 503, "postgres transactional pool unavailable");
	}

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	int retry_after = tix_rate_check(st, sess.account_id);
	if (retry_after > 0) return resp_rate_limited(resp, retry_after);

	const char *body = (const char *)req->body;
	int64_t req_tix = 0;
	if (json_get_i64(body, req->body_len, "tixUnits", &req_tix) != 1) {
		return resp_err(resp, 400, "tixUnits must be a positive integer");
	}

	hw_roblox_tix_exchange_calc calc;
	char calc_err[128] = "";
	if (hw_roblox_tix_calc_exchange(req_tix, st->tix_per_robux, st->min_exchange_tix, &calc, calc_err,
	                                sizeof(calc_err)) != 0) {
		return resp_err(resp, 400, calc_err[0] ? calc_err : "invalid tixUnits");
	}

	// Scope caller-supplied Idempotency-Key under `tix_xchg:<account_id>:` so one account
	// cannot collide with another account or poison `daily:<account_id>:<date>` ledger keys.
	char idem_key[HW_ROBLOX_TIX_MAX_IDEMPOTENCY + 40] = "";
	const char *hdr_idem = req_hdr(req, "Idempotency-Key");
	if (hdr_idem && hdr_idem[0]) {
		if (!valid_idempotency_key(hdr_idem)) {
			return resp_err(resp, 400, "invalid Idempotency-Key header");
		}
		snprintf(idem_key, sizeof(idem_key), "tix_xchg:%" PRId64 ":%s", sess.account_id, hdr_idem);
	} else {
		char json_idem[HW_ROBLOX_TIX_MAX_IDEMPOTENCY + 2] = "";
		int jf = json_get_string(body, req->body_len, "idempotencyKey", json_idem, sizeof(json_idem));
		if (jf < 0) return resp_err(resp, 400, "invalid idempotencyKey");
		if (jf == 1 && json_idem[0]) {
			if (!valid_idempotency_key(json_idem)) {
				return resp_err(resp, 400, "invalid idempotencyKey");
			}
			snprintf(idem_key, sizeof(idem_key), "tix_xchg:%" PRId64 ":%s", sess.account_id, json_idem);
		} else {
			uint64_t seq = atomic_fetch_add_explicit(&g_tix_idem_seq, 1, memory_order_relaxed);
			snprintf(idem_key, sizeof(idem_key), "tix_xchg:%" PRId64 ":%" PRIu64 ":%" PRIu64, sess.account_id,
			         tix_now_ms(st), seq);
		}
	}

	void *conn = st->pg->ops->acquire_conn(st->pg->impl);
	if (!conn) return resp_err(resp, 503, "postgres connection pool busy");

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (pg_exec_conn(st->pg, conn, "BEGIN", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		st->pg->ops->release_conn(st->pg->impl, conn);
		return resp_err(resp, 503, "failed to begin transaction");
	}
	pg_result_free(&res);

	char aid_str[32];
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	const char *p_aid[1] = {aid_str};

	// 1. Ensure both wallet rows exist before taking row locks.
	if (pg_exec_conn(st->pg, conn,
	                 "INSERT INTO roblox_tix_wallets (account_id, tix_units) "
	                 "VALUES ($1::bigint, 0) ON CONFLICT (account_id) DO NOTHING",
	                 1, p_aid, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to prepare tix wallet");
	}
	pg_result_free(&res);

	if (pg_exec_conn(st->pg, conn,
	                 "INSERT INTO roblox_market_balances (account_id, balance_units) "
	                 "VALUES ($1::bigint, 0) ON CONFLICT (account_id) DO NOTHING",
	                 1, p_aid, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to prepare robux balance row");
	}
	pg_result_free(&res);

	// 2. Lock Tix wallet then Robux balance in a fixed table order to avoid deadlocks.
	if (pg_exec_conn(st->pg, conn,
	                 "SELECT tix_units::text FROM roblox_tix_wallets WHERE account_id = $1::bigint FOR UPDATE", 1,
	                 p_aid, &res) != 0 ||
	    res.row_count == 0 || res.rows[0].col_count < 1) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to lock tix wallet");
	}
	int64_t cur_tix = 0;
	if (!res.rows[0].cols[0] || parse_i64(res.rows[0].cols[0], &cur_tix) != 0 || cur_tix < 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "corrupt tix wallet balance");
	}
	pg_result_free(&res);

	if (pg_exec_conn(st->pg, conn,
	                 "SELECT balance_units::text FROM roblox_market_balances WHERE account_id = $1::bigint FOR UPDATE",
	                 1, p_aid, &res) != 0 ||
	    res.row_count == 0 || res.rows[0].col_count < 1) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to lock robux balance");
	}
	int64_t cur_robux = 0;
	if (!res.rows[0].cols[0] || parse_i64(res.rows[0].cols[0], &cur_robux) != 0 || cur_robux < 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 500, "corrupt robux balance");
	}
	pg_result_free(&res);

	if (cur_tix < calc.requested_tix) {
		tx_rollback_and_release(st->pg, conn);
		hw_buf b;
		hw_buf_init(&b);
		if (buf_puts(&b, "{\"error\":\"insufficient_tix\",\"tixUnits\":") != 0 || buf_i64(&b, cur_tix) != 0 ||
		    buf_putc(&b, '}') != 0) {
			hw_buf_free(&b);
			return -1;
		}
		int rc = resp_json_buf(resp, 402, &b);
		hw_buf_free(&b);
		return rc;
	}
	if (cur_robux > INT64_MAX - calc.robux_units) {
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 409, "robux balance overflow");
	}

	int64_t new_tix = cur_tix - calc.debited_tix;
	int64_t new_robux = cur_robux + calc.robux_units;

	char debit_str[32], neg_debit_str[32], new_tix_str[32];
	char robux_str[32], new_robux_str[32];
	snprintf(debit_str, sizeof(debit_str), "%" PRId64, calc.debited_tix);
	snprintf(neg_debit_str, sizeof(neg_debit_str), "%" PRId64, -calc.debited_tix);
	snprintf(new_tix_str, sizeof(new_tix_str), "%" PRId64, new_tix);
	snprintf(robux_str, sizeof(robux_str), "%" PRId64, calc.robux_units);
	snprintf(new_robux_str, sizeof(new_robux_str), "%" PRId64, new_robux);

	// 3. Insert Tix ledger debit first so the UNIQUE(idempotency_key) index guards retries.
	const char *p_tled[4] = {aid_str, neg_debit_str, new_tix_str, idem_key};
	if (pg_exec_conn(st->pg, conn,
	                 "INSERT INTO roblox_tix_ledger "
	                 "(account_id, entry_type, delta_units, balance_after_units, idempotency_key) "
	                 "VALUES ($1::bigint, 'exchange_debit', $2::bigint, $3::bigint, $4) "
	                 "ON CONFLICT (idempotency_key) DO NOTHING RETURNING ledger_id::text",
	                 4, p_tled, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to write tix ledger row");
	}
	if (res.row_count == 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 409, "duplicate idempotency key");
	}
	pg_result_free(&res);

	// 4. Debit Tix wallet and credit Robux balance atomically.
	const char *p_tupd[2] = {debit_str, aid_str};
	if (pg_exec_conn(st->pg, conn,
	                 "UPDATE roblox_tix_wallets SET tix_units = tix_units - $1::bigint, updated_at = NOW() "
	                 "WHERE account_id = $2::bigint",
	                 2, p_tupd, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to debit tix wallet");
	}
	pg_result_free(&res);

	const char *p_rupd[2] = {robux_str, aid_str};
	if (pg_exec_conn(st->pg, conn,
	                 "UPDATE roblox_market_balances SET balance_units = balance_units + $1::bigint, updated_at = NOW() "
	                 "WHERE account_id = $2::bigint",
	                 2, p_rupd, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to credit robux balance");
	}
	pg_result_free(&res);

	// 5. Write matching `grant` row into `roblox_market_ledger` with the same idempotency key.
	const char *p_mled[4] = {aid_str, robux_str, new_robux_str, idem_key};
	if (pg_exec_conn(st->pg, conn,
	                 "INSERT INTO roblox_market_ledger "
	                 "(trade_id, account_id, entry_type, delta_units, balance_after_units, idempotency_key) "
	                 "VALUES (NULL, $1::bigint, 'grant', $2::bigint, $3::bigint, $4)",
	                 4, p_mled, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to write robux ledger row");
	}
	pg_result_free(&res);

	// 6. Commit transaction.
	if (pg_exec_conn(st->pg, conn, "COMMIT", 0, NULL, &res) != 0) {
		pg_result_free(&res);
		tx_rollback_and_release(st->pg, conn);
		return resp_err(resp, 503, "failed to commit exchange");
	}
	pg_result_free(&res);
	st->pg->ops->release_conn(st->pg->impl, conn);

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"ok\":true,\"tixUnits\":") != 0 || buf_i64(&b, new_tix) != 0 ||
	    buf_puts(&b, ",\"robuxUnits\":") != 0 || buf_i64(&b, new_robux) != 0 ||
	    buf_puts(&b, ",\"creditedRobuxUnits\":") != 0 || buf_i64(&b, calc.robux_units) != 0 ||
	    buf_puts(&b, ",\"debitedTixUnits\":") != 0 || buf_i64(&b, calc.debited_tix) != 0 ||
	    buf_puts(&b, ",\"remainderTixUnits\":") != 0 || buf_i64(&b, calc.remainder_tix) != 0 ||
	    buf_putc(&b, '}') != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;
}

// GET /roblox/tix/transactions?limit=30 (authenticated)
static int handle_transactions(const tix_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	int limit = HW_ROBLOX_TIX_DEFAULT_LIMIT;
	if (parse_limit(req->query, &limit) != 0) return resp_err(resp, 400, "invalid limit");

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int auth_rc = resolve_session(st, req, &sess, resp);
	if (auth_rc != 0) return auth_rc;

	char aid_str[32], lim_str[16];
	snprintf(aid_str, sizeof(aid_str), "%" PRId64, sess.account_id);
	snprintf(lim_str, sizeof(lim_str), "%d", limit);
	const char *p_led[2] = {aid_str, lim_str};

	hw_app_pg_result lres;
	memset(&lres, 0, sizeof(lres));
	if (pg_exec(st->pg,
	            "SELECT ledger_id::text, entry_type, delta_units::text, balance_after_units::text, "
	            "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
	            "FROM roblox_tix_ledger WHERE account_id = $1::bigint "
	            "ORDER BY created_at DESC, ledger_id DESC LIMIT $2::int",
	            2, p_led, &lres) != 0) {
		pg_result_free(&lres);
		return resp_err(resp, 503, "tix transactions unavailable");
	}

	char next_claim[32] = "";
	if (hw_roblox_tix_next_claim_utc(tix_wall_sec(st), next_claim, sizeof(next_claim)) != 0) {
		snprintf(next_claim, sizeof(next_claim), "1970-01-02T00:00:00Z");
	}

	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"rows\":[") != 0) goto fail;
	size_t emitted = 0;
	for (size_t i = 0; i < lres.row_count; i++) {
		const hw_app_pg_row *r = &lres.rows[i];
		if (r->col_count < 5) continue;
		int64_t ledger_id = 0, delta_units = 0, balance_after = 0;
		if (!r->cols[0] || parse_i64(r->cols[0], &ledger_id) != 0 ||
		    !r->cols[2] || parse_i64(r->cols[2], &delta_units) != 0 ||
		    !r->cols[3] || parse_i64(r->cols[3], &balance_after) != 0) {
			pg_result_free(&lres);
			hw_buf_free(&b);
			return resp_err(resp, 500, "corrupt tix ledger row");
		}
		if (emitted > 0 && buf_putc(&b, ',') != 0) goto fail;
		emitted++;
		if (buf_puts(&b, "{\"ledgerId\":") != 0 || buf_i64(&b, ledger_id) != 0 ||
		    buf_puts(&b, ",\"entryType\":") != 0 || buf_json_str(&b, r->cols[1] ? r->cols[1] : "") != 0 ||
		    buf_puts(&b, ",\"deltaUnits\":") != 0 || buf_i64(&b, delta_units) != 0 ||
		    buf_puts(&b, ",\"balanceAfterUnits\":") != 0 || buf_i64(&b, balance_after) != 0 ||
		    buf_puts(&b, ",\"createdAt\":") != 0 || buf_json_str(&b, r->cols[4] ? r->cols[4] : "") != 0 ||
		    buf_putc(&b, '}') != 0) {
			goto fail;
		}
	}
	if (buf_puts(&b, "],\"nextClaimUtc\":") != 0 || buf_json_str(&b, next_claim) != 0 || buf_putc(&b, '}') != 0) {
		goto fail;
	}

	pg_result_free(&lres);
	int rc = resp_json_buf(resp, 200, &b);
	hw_buf_free(&b);
	return rc;

fail:
	pg_result_free(&lres);
	hw_buf_free(&b);
	return -1;
}

// ---- Module ABI callbacks ---------------------------------------------------------------------

static void parse_arg_kv(const char *arg, tix_state *st) {
	if (!arg || !*arg || !st) return;
	const char *p = arg;
	while (*p) {
		while (*p == ' ' || *p == ',' || *p == '\t') p++;
		if (!*p) break;
		const char *kend = p;
		while (*kend && *kend != '=' && *kend != ' ' && *kend != ',' && *kend != '\t') kend++;
		if (*kend != '=') {
			p = kend;
			continue;
		}
		size_t klen = (size_t)(kend - p);
		const char *val = kend + 1;
		const char *end = val;
		while (*end && *end != ' ' && *end != ',' && *end != '\t') end++;
		size_t vlen = (size_t)(end - val);
		if (vlen > 0 && vlen < 32) {
			char tmp[32];
			memcpy(tmp, val, vlen);
			tmp[vlen] = '\0';
			int64_t parsed = 0;
			if (parse_i64(tmp, &parsed) == 0 && parsed > 0) {
				if (klen == 15 && strncmp(p, "daily_grant_tix", 15) == 0) {
					st->daily_grant_tix = parsed;
				} else if (klen == 13 && strncmp(p, "tix_per_robux", 13) == 0) {
					st->tix_per_robux = parsed;
				} else if (klen == 16 && strncmp(p, "min_exchange_tix", 16) == 0) {
					st->min_exchange_tix = parsed;
				}
			}
		}
		p = end;
	}
}

static void *tix_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	tix_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	if (pthread_mutex_init(&st->rate_mu, NULL) != 0) {
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "mutex init failed");
		return NULL;
	}
	st->pg = host ? host->pg : NULL;
	st->wall_sec = host ? host->wall_sec : NULL;
	st->now_ms = host ? host->now_ms : NULL;
	st->clock_ud = host ? host->clock_ud : NULL;
	st->daily_grant_tix = HW_ROBLOX_TIX_DAILY_GRANT_TIX;
	st->tix_per_robux = HW_ROBLOX_TIX_PER_ROBUX;
	st->min_exchange_tix = HW_ROBLOX_TIX_MIN_EXCHANGE_TIX;
	if (host && host->arg) parse_arg_kv(host->arg, st);

	if (st->pg) {
		char serr[256] = "";
		if (tix_init_schema(st, serr, sizeof(serr)) != 0) {
			HW_WARN("roblox_tix", "schema init deferred: %s", serr[0] ? serr : "error");
		}
	} else {
		HW_WARN("roblox_tix", "initialized without host->pg; DB endpoints will return 503");
	}
	return st;
}

static int tix_is_get_route(const char *sub) {
	return strcmp(sub, "/health") == 0 || strcmp(sub, "/config") == 0 || strcmp(sub, "/balance") == 0 ||
	       strcmp(sub, "/daily/status") == 0 || strcmp(sub, "/transactions") == 0;
}

static int tix_is_post_route(const char *sub) {
	return strcmp(sub, "/daily") == 0 || strcmp(sub, "/exchange") == 0;
}

static int tix_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	tix_state *st = state;
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	const char *p = req->path;
	static const char PFX[] = "/roblox/tix";
	size_t pfx_len = sizeof(PFX) - 1;
	if (strncmp(p, PFX, pfx_len) != 0) return 0;
	const char *sub = p + pfx_len;
	if (*sub != '\0' && *sub != '/') return 0;

	int is_get = tix_is_get_route(sub);
	int is_post = tix_is_post_route(sub);
	if (!is_get && !is_post) {
		return resp_err(resp, 404, "not found");
	}

	if (strcmp(req->method, "GET") == 0) {
		if (!is_get) return resp_err(resp, 405, "method not allowed");
		if (strcmp(sub, "/health") == 0) return handle_health(st, resp);
		if (strcmp(sub, "/config") == 0) return handle_config(st, resp);
		if (!st->pg) return resp_err(resp, 503, "postgres pool unavailable");
		if (strcmp(sub, "/balance") == 0) return handle_balance(st, req, resp);
		if (strcmp(sub, "/daily/status") == 0) return handle_daily_status(st, req, resp);
		return handle_transactions(st, req, resp);
	}

	if (strcmp(req->method, "POST") == 0) {
		if (!is_post) return resp_err(resp, 405, "method not allowed");
		if (!st->pg) return resp_err(resp, 503, "postgres pool unavailable");
		if (strcmp(sub, "/daily") == 0) return handle_daily(st, req, resp);
		return handle_exchange(st, req, resp);
	}

	return resp_err(resp, 405, "method not allowed");
}

static void tix_destroy(void *state) {
	tix_state *st = state;
	if (!st) return;
	pthread_mutex_destroy(&st->rate_mu);
	free(st);
}

static const hw_app_module ROBLOX_TIX_MOD = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_tix",
    .default_mounts = {"/roblox/tix"},
    .default_mount_count = 1,
    .init = tix_init,
    .on_http = tix_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = tix_destroy,
};

const hw_app_module *hw_app_roblox_tix_v1(void) {
	return &ROBLOX_TIX_MOD;
}
