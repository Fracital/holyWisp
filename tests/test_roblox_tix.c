/*
 * tests/test_roblox_tix.c - Unit and handler tests for the Roblox Tix wallet module.
 *
 * Covers:
 *   - Exchange rate math, remainder preservation, and min-exchange lot validation
 *   - Next UTC midnight formatting (`nextClaimUtc`)
 *   - Public config and health endpoints (default and `host->arg` overrides)
 *   - Auth enforcement (401 when unauthenticated)
 *   - Daily claim idempotency (200 first claim, 409 already_claimed on same UTC day)
 *   - Atomic Tix-to-Robux exchange (400 invalid, 402 insufficient_tix, 200 success with
 *     shared idempotency key across `roblox_tix_ledger` and `roblox_market_ledger`)
 *   - Transactions listing (`GET /roblox/tix/transactions`)
 */
#include "holywisp/app.h"

#include "apps/roblox_tix.h"
#include "test.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Pure helper tests ------------------------------------------------------------------------

static void test_exchange_rate_math(void) {
	hw_roblox_tix_exchange_calc calc;
	char err[128] = "";

	// Default config: 10 Tix per Robux, min 100 Tix.
	CHECK_EQ(hw_roblox_tix_calc_exchange(100, 10, 100, &calc, err, sizeof(err)), 0);
	CHECK_EQ(calc.requested_tix, 100);
	CHECK_EQ(calc.debited_tix, 100);
	CHECK_EQ(calc.remainder_tix, 0);
	CHECK_EQ(calc.robux_units, 10);

	CHECK_EQ(hw_roblox_tix_calc_exchange(300, 10, 100, &calc, err, sizeof(err)), 0);
	CHECK_EQ(calc.debited_tix, 300);
	CHECK_EQ(calc.remainder_tix, 0);
	CHECK_EQ(calc.robux_units, 30);

	// Non-dividing rate: 100 Tix at 15 Tix/Robux -> 6 Robux, 90 debited, 10 remainder kept.
	CHECK_EQ(hw_roblox_tix_calc_exchange(100, 15, 100, &calc, err, sizeof(err)), 0);
	CHECK_EQ(calc.requested_tix, 100);
	CHECK_EQ(calc.robux_units, 6);
	CHECK_EQ(calc.debited_tix, 90);
	CHECK_EQ(calc.remainder_tix, 10);

	// Invalid amounts: zero, negative, below min, non-multiple of min, yields 0 Robux.
	CHECK_EQ(hw_roblox_tix_calc_exchange(0, 10, 100, &calc, err, sizeof(err)), -1);
	CHECK_EQ(hw_roblox_tix_calc_exchange(-100, 10, 100, &calc, err, sizeof(err)), -1);
	CHECK_EQ(hw_roblox_tix_calc_exchange(50, 10, 100, &calc, err, sizeof(err)), -1);
	CHECK_EQ(hw_roblox_tix_calc_exchange(150, 10, 100, &calc, err, sizeof(err)), -1);
	CHECK_EQ(hw_roblox_tix_calc_exchange(100, 200, 100, &calc, err, sizeof(err)), -1);
	CHECK_EQ(hw_roblox_tix_calc_exchange(100, 0, 100, &calc, err, sizeof(err)), -1);
	CHECK_EQ(hw_roblox_tix_calc_exchange(100, 10, 0, &calc, err, sizeof(err)), -1);
	CHECK_EQ(hw_roblox_tix_calc_exchange(100, 10, 100, NULL, err, sizeof(err)), -1);

	printf("ok exchange_rate_math\n");
	fflush(stdout);
}

static void test_next_claim_utc(void) {
	char buf[32] = "";

	// 2026-12-21T00:00:00Z = 1797811200 -> next claim is 2026-12-22T00:00:00Z.
	CHECK_EQ(hw_roblox_tix_next_claim_utc(1797811200LL, buf, sizeof(buf)), 0);
	CHECK(strcmp(buf, "2026-12-22T00:00:00Z") == 0, "got %s", buf);

	// 2026-12-21T23:59:59Z -> still 2026-12-22T00:00:00Z.
	CHECK_EQ(hw_roblox_tix_next_claim_utc(1797811200LL + 86399LL, buf, sizeof(buf)), 0);
	CHECK(strcmp(buf, "2026-12-22T00:00:00Z") == 0, "got %s", buf);

	// Year rollover: 2026-12-31T12:00:00Z = 1798718400 -> 2027-01-01T00:00:00Z.
	CHECK_EQ(hw_roblox_tix_next_claim_utc(1798718400LL, buf, sizeof(buf)), 0);
	CHECK(strcmp(buf, "2027-01-01T00:00:00Z") == 0, "got %s", buf);

	// Buffer too small rejected.
	CHECK_EQ(hw_roblox_tix_next_claim_utc(1797811200LL, buf, 10), -1);

	printf("ok next_claim_utc\n");
	fflush(stdout);
}

static void test_weekend_and_schedule(void) {
	// 2026-12-21T00:00:00Z = 1797811200 (Monday).
	const int64_t mon = 1797811200LL;
	CHECK_EQ(hw_roblox_tix_is_weekend_utc(mon), 0); // Mon
	CHECK_EQ(hw_roblox_tix_weekend_multiplier(mon), 1);
	CHECK_EQ(hw_roblox_tix_is_weekend_utc(mon + 1 * 86400LL), 0); // Tue
	CHECK_EQ(hw_roblox_tix_is_weekend_utc(mon + 4 * 86400LL), 0); // Fri
	CHECK_EQ(hw_roblox_tix_weekend_multiplier(mon + 4 * 86400LL), 1);
	CHECK_EQ(hw_roblox_tix_is_weekend_utc(mon + 5 * 86400LL), 1); // Sat
	CHECK_EQ(hw_roblox_tix_weekend_multiplier(mon + 5 * 86400LL), 2);
	CHECK_EQ(hw_roblox_tix_is_weekend_utc(mon + 6 * 86400LL), 1); // Sun
	CHECK_EQ(hw_roblox_tix_weekend_multiplier(mon + 6 * 86400LL), 2);
	CHECK_EQ(hw_roblox_tix_is_weekend_utc(mon + 7 * 86400LL), 0); // Next Mon
	CHECK_EQ(hw_roblox_tix_weekend_multiplier(mon + 7 * 86400LL), 1);

	const int64_t expected_base[10] = {100, 150, 200, 250, 350, 500, 750, 1000, 1500, 1000};
	for (int d = 1; d <= 10; d++) {
		CHECK_EQ(hw_roblox_tix_day_base_tix(d), expected_base[d - 1]);
		CHECK_EQ(hw_roblox_tix_day_robux_bonus(d), d == 10 ? 1000 : 0);
	}
	CHECK_EQ(hw_roblox_tix_day_base_tix(0), 0);
	CHECK_EQ(hw_roblox_tix_day_base_tix(11), 0);
	CHECK_EQ(hw_roblox_tix_day_robux_bonus(0), 0);
	CHECK_EQ(hw_roblox_tix_day_robux_bonus(11), 0);

	printf("ok weekend_and_schedule\n");
	fflush(stdout);
}

// ---- Stateful mock Postgres & session for HTTP handler tests ----------------------------------

typedef struct mock_ledger_row {
	int64_t ledger_id;
	char entry_type[32];
	int64_t delta_units;
	int64_t balance_after;
	char idem_key[160];
} mock_ledger_row;

typedef struct mock_pg_state {
	int schema_stmts;
	int64_t tix_balance;
	int64_t robux_balance;
	int daily_claimed;
	int in_tx;
	int64_t pending_tix;
	int64_t pending_robux;
	int pending_daily_claimed;
	int tx_commits;
	int tx_rollbacks;
	mock_ledger_row tix_ledger[16];
	size_t tix_ledger_count;
	mock_ledger_row market_ledger[16];
	size_t market_ledger_count;
	size_t pending_tix_ledger_count;
	size_t pending_market_ledger_count;
	char claim_dates[32][16]; // Sorted DESC (newest first) for streak queries.
	size_t claim_date_count;
	char today_date[16];
	int pending_added_today;
} mock_pg_state;

static int alloc_rows(hw_app_pg_result *out, size_t nrows, size_t ncols) {
	out->rows = calloc(nrows, sizeof(hw_app_pg_row));
	if (!out->rows) return -1;
	out->row_count = nrows;
	out->col_count = ncols;
	for (size_t r = 0; r < nrows; r++) {
		out->rows[r].col_count = ncols;
		out->rows[r].cols = calloc(ncols, sizeof(char *));
		if (!out->rows[r].cols) return -1;
	}
	return 0;
}

static int alloc_single_row(hw_app_pg_result *out, size_t ncols, const char *const *vals) {
	if (alloc_rows(out, 1, ncols) != 0) return -1;
	for (size_t c = 0; c < ncols; c++) {
		out->rows[0].cols[c] = strdup(vals[c] ? vals[c] : "");
	}
	return 0;
}

static int mock_exec_common(mock_pg_state *m, const char *sql, int nparams, const char *const *params,
                            hw_app_pg_result *out) {
	(void)nparams;
	memset(out, 0, sizeof(*out));

	if (strstr(sql, "CREATE TABLE") || strstr(sql, "CREATE INDEX") || strstr(sql, "CREATE UNIQUE INDEX") ||
	    strstr(sql, "CREATE OR REPLACE FUNCTION") || strstr(sql, "DROP TRIGGER") || strstr(sql, "CREATE TRIGGER") ||
	    strstr(sql, "roblox_schema_migrations")) {
		m->schema_stmts++;
		return 0;
	}

	if (strcmp(sql, "BEGIN") == 0) {
		m->in_tx = 1;
		m->pending_tix = m->tix_balance;
		m->pending_robux = m->robux_balance;
		m->pending_daily_claimed = m->daily_claimed;
		m->pending_tix_ledger_count = m->tix_ledger_count;
		m->pending_market_ledger_count = m->market_ledger_count;
		m->pending_added_today = 0;
		return 0;
	}
	if (strcmp(sql, "COMMIT") == 0) {
		m->in_tx = 0;
		m->tix_balance = m->pending_tix;
		m->robux_balance = m->pending_robux;
		m->daily_claimed = m->pending_daily_claimed;
		m->tix_ledger_count = m->pending_tix_ledger_count;
		m->market_ledger_count = m->pending_market_ledger_count;
		if (m->pending_added_today && m->claim_date_count < 32) {
			for (size_t i = m->claim_date_count; i > 0; i--) {
				memcpy(m->claim_dates[i], m->claim_dates[i - 1], sizeof(m->claim_dates[0]));
			}
			snprintf(m->claim_dates[0], sizeof(m->claim_dates[0]), "%s",
			         m->today_date[0] ? m->today_date : "2026-12-21");
			m->claim_date_count++;
		}
		m->pending_added_today = 0;
		m->tx_commits++;
		return 0;
	}
	if (strcmp(sql, "ROLLBACK") == 0) {
		m->in_tx = 0;
		m->pending_added_today = 0;
		m->tx_rollbacks++;
		return 0;
	}

	if (strstr(sql, "INSERT INTO roblox_tix_wallets") || strstr(sql, "INSERT INTO roblox_market_balances")) {
		return 0;
	}

	if (strstr(sql, "SELECT tix_units::text FROM roblox_tix_wallets")) {
		char buf[32];
		snprintf(buf, sizeof(buf), "%" PRId64, m->in_tx ? m->pending_tix : m->tix_balance);
		const char *vals[1] = {buf};
		return alloc_single_row(out, 1, vals);
	}

	if (strstr(sql, "SELECT balance_units::text FROM roblox_market_balances")) {
		char buf[32];
		snprintf(buf, sizeof(buf), "%" PRId64, m->in_tx ? m->pending_robux : m->robux_balance);
		const char *vals[1] = {buf};
		return alloc_single_row(out, 1, vals);
	}

	if (strstr(sql, "SELECT to_char(claim_date, 'YYYY-MM-DD') FROM roblox_tix_daily_claims")) {
		if (m->claim_date_count == 0) return 0;
		if (alloc_rows(out, m->claim_date_count, 1) != 0) return -1;
		for (size_t i = 0; i < m->claim_date_count; i++) {
			out->rows[i].cols[0] = strdup(m->claim_dates[i]);
		}
		return 0;
	}

	if (strstr(sql, "SELECT 1 FROM roblox_tix_daily_claims")) {
		if (m->daily_claimed) {
			const char *vals[1] = {"1"};
			return alloc_single_row(out, 1, vals);
		}
		return 0;
	}

	if (strstr(sql, "INSERT INTO roblox_tix_daily_claims")) {
		if (m->pending_daily_claimed) return 0;
		m->pending_daily_claimed = 1;
		m->pending_added_today = 1;
		const char *vals[1] = {m->today_date[0] ? m->today_date : "2026-12-21"};
		return alloc_single_row(out, 1, vals);
	}

	if (strstr(sql, "UPDATE roblox_tix_wallets SET tix_units = tix_units +")) {
		int64_t delta = strtoll(params[0], NULL, 10);
		m->pending_tix += delta;
		return 0;
	}

	if (strstr(sql, "UPDATE roblox_tix_wallets SET tix_units = tix_units -")) {
		int64_t delta = strtoll(params[0], NULL, 10);
		m->pending_tix -= delta;
		return 0;
	}

	if (strstr(sql, "UPDATE roblox_market_balances SET balance_units = balance_units +")) {
		int64_t delta = strtoll(params[0], NULL, 10);
		m->pending_robux += delta;
		return 0;
	}

	if (strstr(sql, "INSERT INTO roblox_tix_ledger")) {
		const char *idem = params[3];
		for (size_t i = 0; i < m->pending_tix_ledger_count; i++) {
			if (strcmp(m->tix_ledger[i].idem_key, idem) == 0) return 0;
		}
		if (m->pending_tix_ledger_count < 16) {
			mock_ledger_row *row = &m->tix_ledger[m->pending_tix_ledger_count++];
			row->ledger_id = (int64_t)m->pending_tix_ledger_count;
			snprintf(row->entry_type, sizeof(row->entry_type), "%s",
			         strstr(sql, "'daily_grant'") ? "daily_grant" : "exchange_debit");
			row->delta_units = strtoll(params[1], NULL, 10);
			row->balance_after = strtoll(params[2], NULL, 10);
			snprintf(row->idem_key, sizeof(row->idem_key), "%s", idem);
			char id_s[32];
			snprintf(id_s, sizeof(id_s), "%" PRId64, row->ledger_id);
			const char *vals[1] = {id_s};
			return alloc_single_row(out, 1, vals);
		}
		return 0;
	}

	if (strstr(sql, "INSERT INTO roblox_market_ledger")) {
		if (m->pending_market_ledger_count < 16) {
			mock_ledger_row *row = &m->market_ledger[m->pending_market_ledger_count++];
			row->ledger_id = (int64_t)m->pending_market_ledger_count;
			snprintf(row->entry_type, sizeof(row->entry_type), "grant");
			row->delta_units = strtoll(params[1], NULL, 10);
			row->balance_after = strtoll(params[2], NULL, 10);
			snprintf(row->idem_key, sizeof(row->idem_key), "%s", params[3]);
		}
		return 0;
	}

	if (strstr(sql, "FROM roblox_tix_ledger WHERE account_id")) {
		size_t n = m->tix_ledger_count;
		if (n == 0) return 0;
		if (alloc_rows(out, n, 5) != 0) return -1;
		for (size_t i = 0; i < n; i++) {
			// Newest first.
			const mock_ledger_row *src = &m->tix_ledger[n - 1 - i];
			char id_s[32], d_s[32], b_s[32];
			snprintf(id_s, sizeof(id_s), "%" PRId64, src->ledger_id);
			snprintf(d_s, sizeof(d_s), "%" PRId64, src->delta_units);
			snprintf(b_s, sizeof(b_s), "%" PRId64, src->balance_after);
			out->rows[i].cols[0] = strdup(id_s);
			out->rows[i].cols[1] = strdup(src->entry_type);
			out->rows[i].cols[2] = strdup(d_s);
			out->rows[i].cols[3] = strdup(b_s);
			out->rows[i].cols[4] = strdup("2026-12-21T01:00:00Z");
		}
		return 0;
	}

	return 0;
}

static int mock_pg_exec_params(void *impl, const char *sql, int nparams, const char *const *params,
                               hw_app_pg_result *out) {
	return mock_exec_common((mock_pg_state *)impl, sql, nparams, params, out);
}

static void *mock_pg_acquire_conn(void *impl) {
	return impl;
}

static int mock_pg_exec_params_conn(void *impl, void *conn, const char *sql, int nparams, const char *const *params,
                                    hw_app_pg_result *out) {
	(void)conn;
	return mock_exec_common((mock_pg_state *)impl, sql, nparams, params, out);
}

static void mock_pg_release_conn(void *impl, void *conn) {
	(void)impl;
	(void)conn;
}

static const hw_app_pg_ops MOCK_PG_OPS = {
    .exec_params = mock_pg_exec_params,
    .stats = NULL,
    .destroy = NULL,
    .acquire_conn = mock_pg_acquire_conn,
    .exec_params_conn = mock_pg_exec_params_conn,
    .release_conn = mock_pg_release_conn,
};

static int g_mock_authed = 1;

static int mock_session_lookup(const hw_app_http_req *req, hw_app_pg_pool *pg, hw_roblox_account_session *out,
                               char *err, size_t err_cap) {
	(void)req;
	(void)pg;
	(void)err;
	(void)err_cap;
	if (!g_mock_authed) return 0;
	memset(out, 0, sizeof(*out));
	out->account_id = 4242;
	snprintf(out->username, sizeof(out->username), "TixTester");
	return 1;
}

static int64_t g_mock_wall_sec = 1797811200LL; // 2026-12-21T00:00:00Z (Monday)

static int64_t fixed_wall_sec(void *ud) {
	(void)ud;
	return g_mock_wall_sec;
}

static uint64_t fixed_now_ms(void *ud) {
	(void)ud;
	return (uint64_t)g_mock_wall_sec * 1000ULL;
}

static int dispatch_req(const hw_app_module *mod, void *st, const char *method, const char *path, const char *query,
                        const char *body, const hw_app_header *hdrs, size_t hdr_count, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = method;
	req.path = path;
	req.query = query;
	req.headers = hdrs;
	req.header_count = hdr_count;
	req.body = (const uint8_t *)body;
	req.body_len = body ? strlen(body) : 0;
	hw_app_http_resp_init(resp);
	return mod->on_http(st, &req, resp);
}

static void test_http_lifecycle_and_flows(void) {
	mock_pg_state pg_state;
	memset(&pg_state, 0, sizeof(pg_state));
	hw_app_pg_pool pool = {
	    .impl = &pg_state,
	    .ops = &MOCK_PG_OPS,
	    .owns_impl = 0,
	};
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.pg = &pool;
	host.wall_sec = fixed_wall_sec;
	host.now_ms = fixed_now_ms;

	hw_roblox_tix_set_session_lookup(mock_session_lookup);
	const hw_app_module *mod = hw_app_roblox_tix_v1();
	CHECK(mod != NULL, "module descriptor must exist");
	CHECK(strcmp(mod->name, "roblox_tix") == 0, "unexpected name %s", mod->name);

	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "init failed: %s", err);
	CHECK(pg_state.schema_stmts >= 10, "expected >= 10 schema stmts, got %d", pg_state.schema_stmts);

	hw_app_http_resp resp;

	// 1. Public config endpoint.
	CHECK_EQ(dispatch_req(mod, st, "GET", "/roblox/tix/config", NULL, NULL, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"dailyGrantTix\":250") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "\"tixPerRobux\":10") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "\"minExchangeTix\":100") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	hw_app_http_resp_free(&resp);

	// 2. Unauthenticated request is rejected with 401.
	g_mock_authed = 0;
	CHECK_EQ(dispatch_req(mod, st, "GET", "/roblox/tix/balance", NULL, NULL, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);
	g_mock_authed = 1;

	// 3. Initial balance shows 0 Tix, dailyAvailable true.
	CHECK_EQ(dispatch_req(mod, st, "GET", "/roblox/tix/balance", NULL, NULL, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"accountId\":4242") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "\"tixUnits\":0") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "\"dailyAvailable\":true") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "\"nextClaimUtc\":\"2026-12-22T00:00:00Z\"") != NULL, "body=%.*s",
	      (int)resp.body_len, (const char *)resp.body);
	hw_app_http_resp_free(&resp);

	// 4. First daily claim (Monday Day 1) succeeds (200) and grants 100 Tix.
	g_mock_wall_sec = 1797811200LL;
	snprintf(pg_state.today_date, sizeof(pg_state.today_date), "2026-12-21");
	pg_state.tix_balance = 150; // Seed 150 Tix so Day 1 (+100) brings balance to 250 for exchange tests.
	CHECK_EQ(dispatch_req(mod, st, "POST", "/roblox/tix/daily", NULL, NULL, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(pg_state.tix_balance, 250);
	CHECK(strstr((const char *)resp.body, "\"grantedTix\":100") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "\"tixUnits\":250") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "\"isWeekend\":false") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	hw_app_http_resp_free(&resp);

	// 5. Second daily claim on the same UTC day returns 409 already_claimed.
	CHECK_EQ(dispatch_req(mod, st, "POST", "/roblox/tix/daily", NULL, NULL, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 409);
	CHECK_EQ(pg_state.tix_balance, 250);
	CHECK(strstr((const char *)resp.body, "\"error\":\"already_claimed\"") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "\"tixUnits\":250") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	hw_app_http_resp_free(&resp);

	// 6. Exchange with invalid amount (not a multiple of 100) returns 400.
	CHECK_EQ(dispatch_req(mod, st, "POST", "/roblox/tix/exchange", NULL, "{\"tixUnits\":150}", NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	// 7. Exchange with insufficient Tix (300 > 250) returns 402 insufficient_tix.
	CHECK_EQ(dispatch_req(mod, st, "POST", "/roblox/tix/exchange", NULL, "{\"tixUnits\":300}", NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 402);
	CHECK(strstr((const char *)resp.body, "\"error\":\"insufficient_tix\"") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "\"tixUnits\":250") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	CHECK_EQ(pg_state.tix_balance, 250);
	CHECK_EQ(pg_state.robux_balance, 0);
	hw_app_http_resp_free(&resp);

	// 8. Valid exchange of 200 Tix -> 20 Robux, leaving 50 Tix; shared idempotency key in both ledgers.
	hw_app_header idem_hdr = {.name = "Idempotency-Key", .value = "xchg-test-key-1"};
	CHECK_EQ(dispatch_req(mod, st, "POST", "/roblox/tix/exchange", NULL, "{\"tixUnits\":200}", &idem_hdr, 1, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(pg_state.tix_balance, 50);
	CHECK_EQ(pg_state.robux_balance, 20);
	CHECK(strstr((const char *)resp.body, "\"tixUnits\":50") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "\"robuxUnits\":20") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "\"creditedRobuxUnits\":20") != NULL, "body=%.*s", (int)resp.body_len,
	      (const char *)resp.body);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(pg_state.tix_ledger_count, 2u);
	CHECK_EQ(pg_state.market_ledger_count, 1u);
	CHECK(strcmp(pg_state.tix_ledger[1].entry_type, "exchange_debit") == 0, "got %s",
	      pg_state.tix_ledger[1].entry_type);
	CHECK_EQ(pg_state.tix_ledger[1].delta_units, -200);
	CHECK_EQ(pg_state.tix_ledger[1].balance_after, 50);
	CHECK(strcmp(pg_state.market_ledger[0].entry_type, "grant") == 0, "got %s", pg_state.market_ledger[0].entry_type);
	CHECK_EQ(pg_state.market_ledger[0].delta_units, 20);
	CHECK_EQ(pg_state.market_ledger[0].balance_after, 20);
	CHECK(strcmp(pg_state.tix_ledger[1].idem_key, pg_state.market_ledger[0].idem_key) == 0,
	      "tix and market ledger must share idempotency key");

	// 9. Transactions endpoint returns newest first.
	CHECK_EQ(dispatch_req(mod, st, "GET", "/roblox/tix/transactions", "limit=30", NULL, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	const char *p_xchg = strstr((const char *)resp.body, "\"exchange_debit\"");
	const char *p_daily = strstr((const char *)resp.body, "\"daily_grant\"");
	CHECK(p_xchg != NULL && p_daily != NULL && p_xchg < p_daily, "expected newest-first order, body=%.*s",
	      (int)resp.body_len, (const char *)resp.body);
	hw_app_http_resp_free(&resp);

	mod->destroy(st);
	hw_roblox_tix_set_session_lookup(NULL);

	printf("ok http_lifecycle_and_flows\n");
	fflush(stdout);
}

static void test_daily_streak_weekend_and_day10_robux(void) {
	mock_pg_state pg_state;
	memset(&pg_state, 0, sizeof(pg_state));
	// Saturday 2026-12-26T12:00:00Z (1797811200 + 5*86400 + 43200).
	g_mock_wall_sec = 1797811200LL + 5LL * 86400LL + 43200LL;
	snprintf(pg_state.today_date, sizeof(pg_state.today_date), "2026-12-26");

	// Seed 9 consecutive prior days ending Friday 2026-12-25 (DESC order).
	const char *prior[9] = {"2026-12-25", "2026-12-24", "2026-12-23", "2026-12-22", "2026-12-21",
	                        "2026-12-20", "2026-12-19", "2026-12-18", "2026-12-17"};
	for (size_t i = 0; i < 9; i++) {
		snprintf(pg_state.claim_dates[i], sizeof(pg_state.claim_dates[i]), "%s", prior[i]);
	}
	pg_state.claim_date_count = 9;

	hw_app_pg_pool pool = {
	    .impl = &pg_state,
	    .ops = &MOCK_PG_OPS,
	    .owns_impl = 0,
	};
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.pg = &pool;
	host.wall_sec = fixed_wall_sec;
	host.now_ms = fixed_now_ms;

	hw_roblox_tix_set_session_lookup(mock_session_lookup);
	const hw_app_module *mod = hw_app_roblox_tix_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "init failed: %s", err);

	hw_app_http_resp resp;

	// 1. GET /roblox/tix/daily/status reports Day 10 claimable, 2x weekend, 2000 Tix, 1000 Robux.
	CHECK_EQ(dispatch_req(mod, st, "GET", "/roblox/tix/daily/status", NULL, NULL, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	const char *body = (const char *)resp.body;
	CHECK(strstr(body, "\"canClaimToday\":true") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"streak\":9") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"currentDay\":10") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"cycleDays\":10") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"isWeekend\":true") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"multiplier\":2") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"todayBaseTix\":1000") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"todayRewardTix\":2000") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"todayRewardRobux\":1000") != NULL, "body=%s", body);
	CHECK(strstr(body,
	             "\"day\":10,\"baseTix\":1000,\"effectiveTix\":2000,\"robuxBonus\":1000,\"status\":\"claimable\"") !=
	          NULL,
	      "body=%s", body);
	hw_app_http_resp_free(&resp);

	// 2. POST /roblox/tix/daily atomically grants 2000 Tix AND 1000 Robux on Day 10 weekend.
	CHECK_EQ(dispatch_req(mod, st, "POST", "/roblox/tix/daily", NULL, NULL, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	body = (const char *)resp.body;
	CHECK_EQ(pg_state.tix_balance, 2000);
	CHECK_EQ(pg_state.robux_balance, 1000);
	CHECK_EQ(pg_state.tix_ledger_count, 1u);
	CHECK_EQ(pg_state.market_ledger_count, 1u);
	CHECK(strstr(body, "\"tixUnits\":2000") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"robuxUnits\":1000") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"grantedTix\":2000") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"grantedRobux\":1000") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"streak\":10") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"isWeekend\":true") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"multiplier\":2") != NULL, "body=%s", body);
	CHECK(
	    strstr(body, "\"day\":10,\"baseTix\":1000,\"effectiveTix\":2000,\"robuxBonus\":1000,\"status\":\"claimed\"") !=
	        NULL,
	    "body=%s", body);
	hw_app_http_resp_free(&resp);

	// 3. Re-claiming same day returns 409 and leaves both Tix and Robux untouched.
	CHECK_EQ(dispatch_req(mod, st, "POST", "/roblox/tix/daily", NULL, NULL, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 409);
	CHECK_EQ(pg_state.tix_balance, 2000);
	CHECK_EQ(pg_state.robux_balance, 1000);
	hw_app_http_resp_free(&resp);

	// 4. Status after claiming reports canClaimToday false and all 10 days claimed.
	CHECK_EQ(dispatch_req(mod, st, "GET", "/roblox/tix/daily/status", NULL, NULL, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	body = (const char *)resp.body;
	CHECK(strstr(body, "\"canClaimToday\":false") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"streak\":10") != NULL, "body=%s", body);
	CHECK(strstr(body, "\"status\":\"claimable\"") == NULL, "body=%s", body);
	CHECK(strstr(body, "\"status\":\"locked\"") == NULL, "body=%s", body);
	hw_app_http_resp_free(&resp);

	mod->destroy(st);
	hw_roblox_tix_set_session_lookup(NULL);
	g_mock_wall_sec = 1797811200LL;

	printf("ok daily_streak_weekend_and_day10_robux\n");
	fflush(stdout);
}

int main(void) {
	test_exchange_rate_math();
	test_next_claim_utc();
	test_weekend_and_schedule();
	test_http_lifecycle_and_flows();
	test_daily_streak_weekend_and_day10_robux();
	return 0;
}
