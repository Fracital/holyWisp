/*
 * tests/test_roblox_health.c - Unit tests for Roblox deep readiness probe & Prometheus metrics.
 */
#include "holywisp/app.h"

#include "apps/roblox_health.h"
#include "test.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

// ---- Mock Postgres pool & clock ---------------------------------------------------------------

typedef struct mock_pg {
	int fail_query;
	const char *err_msg;
	size_t active;
	size_t idle;
	size_t max;
} mock_pg;

static int mock_pg_exec(void *impl, const char *sql, int nparams, const char *const *params, hw_app_pg_result *out) {
	(void)sql;
	(void)nparams;
	(void)params;
	mock_pg *pg = (mock_pg *)impl;
	memset(out, 0, sizeof(*out));
	if (pg->fail_query) {
		if (pg->err_msg) snprintf(out->err, sizeof(out->err), "%s", pg->err_msg);
		return -1;
	}
	out->row_count = 1;
	out->col_count = 1;
	out->rows = calloc(1, sizeof(hw_app_pg_row));
	CHECK(out->rows != NULL, "calloc rows");
	out->rows[0].col_count = 1;
	out->rows[0].cols = calloc(1, sizeof(char *));
	CHECK(out->rows[0].cols != NULL, "calloc cols");
	out->rows[0].cols[0] = strdup("1");
	CHECK(out->rows[0].cols[0] != NULL, "strdup");
	return 0;
}

static void mock_pg_stats(void *impl, size_t *active_out, size_t *idle_out, size_t *max_out) {
	mock_pg *pg = (mock_pg *)impl;
	if (active_out) *active_out = pg->active;
	if (idle_out) *idle_out = pg->idle;
	if (max_out) *max_out = pg->max;
}

static const hw_app_pg_ops MOCK_PG_OPS = {
    .exec_params = mock_pg_exec,
    .stats = mock_pg_stats,
    .destroy = NULL,
};

static uint64_t mock_now_ms(void *ud) {
	return *(uint64_t *)ud;
}

static void write_bytes(const char *path, const void *data, size_t len) {
	FILE *fp = fopen(path, "wb");
	CHECK(fp != NULL, "fopen %s failed", path);
	CHECK(fwrite(data, 1, len, fp) == len, "fwrite %s failed", path);
	fclose(fp);
}

static void dispatch_req(const hw_app_registry *reg, const char *method, const char *path, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = method;
	req.path = path;
	hw_app_http_resp_init(resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, resp), 1);
}

static int resp_has_header(const hw_app_http_resp *resp, const char *needle) {
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strstr(resp->extra_headers[i], needle) != NULL) return 1;
	}
	return 0;
}

// ---- Optional live probe callbacks ------------------------------------------------------------

typedef struct mock_rcc_ctx {
	int fail;
	hw_roblox_rcc_status st;
} mock_rcc_ctx;

static int mock_rcc_probe(void *ud, hw_roblox_rcc_status *out) {
	mock_rcc_ctx *ctx = (mock_rcc_ctx *)ud;
	if (ctx->fail) return -1;
	*out = ctx->st;
	return 0;
}

typedef struct mock_archive_ctx {
	int rc;
	uint64_t games;
} mock_archive_ctx;

static int mock_archive_probe(void *ud, uint64_t *games_out) {
	mock_archive_ctx *ctx = (mock_archive_ctx *)ud;
	if (games_out) *games_out = ctx->games;
	return ctx->rc;
}

// ---- Test cases -------------------------------------------------------------------------------

static void test_healthz_ready_and_degraded(void) {
	hw_roblox_metrics_reset();
	hw_roblox_health_set_rcc_probe(NULL, NULL);
	hw_roblox_health_set_archive_probe(NULL, NULL);

	char dir_tmpl[128];
	hw_test_tmp(dir_tmpl, sizeof(dir_tmpl), "hw-rbx-health");
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp failed");

	char wasm_path[256];
	char archive_path[256];
	snprintf(wasm_path, sizeof(wasm_path), "%s/WebClient.wasm", dir);
	snprintf(archive_path, sizeof(archive_path), "%s/games.json", dir);

	const uint8_t valid_wasm[16] = {0x00, 'a', 's', 'm', 0x01, 0x00, 0x00, 0x00, 0, 0, 0, 0, 0, 0, 0, 0};
	const char *archive_json = "[{\"canonical_title\":\"Crossroads\",\"place_ids\":[1818]}]\n";
	write_bytes(wasm_path, valid_wasm, sizeof(valid_wasm));
	write_bytes(archive_path, archive_json, strlen(archive_json));

	mock_pg pg_impl = {.fail_query = 0, .err_msg = NULL, .active = 2, .idle = 6, .max = 16};
	hw_app_pg_pool pg_pool = {.impl = &pg_impl, .ops = &MOCK_PG_OPS, .owns_impl = 0};
	uint64_t now_ms = 100000;

	char arg[1024];
	snprintf(arg, sizeof(arg), "max_rooms=64 wasm_path=%s archive_games=%s hwpk_remote=http://127.0.0.1:18089/",
	         wasm_path, archive_path);

	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.pg = &pg_pool;
	host.now_ms = mock_now_ms;
	host.clock_ud = &now_ms;
	host.arg = arg;

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	char err[256] = "";
	CHECK(hw_app_registry_register(reg, hw_app_roblox_health_v1(), &host, err, sizeof(err)) == 0, "register failed: %s",
	      err);

	// 1. All 5 subsystems healthy -> 200 ready
	now_ms = 142500; // 42s uptime
	hw_roblox_metrics_set_rooms(3, 19);
	hw_app_http_resp resp;
	dispatch_req(reg, "GET", "/roblox/healthz", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr(resp.content_type, "application/json") != NULL, "json content-type");
	CHECK(resp_has_header(&resp, "Cache-Control: no-store"), "no-store");
	CHECK(resp_has_header(&resp, "X-Content-Type-Options: nosniff"), "nosniff");
	CHECK(resp_has_header(&resp, "Referrer-Policy: no-referrer"), "no-referrer");
	CHECK(hw_test_json_valid((const char *)resp.body), "valid json: %s", (const char *)resp.body);
	CHECK(strstr((const char *)resp.body, "\"status\":\"ready\"") != NULL, "status ready");
	CHECK(strstr((const char *)resp.body, "\"ready\":true") != NULL, "ready true");
	CHECK(strstr((const char *)resp.body, "\"uptime_seconds\":42") != NULL, "uptime 42");
	CHECK(strstr((const char *)resp.body, "\"failing\":[]") != NULL, "empty failing list");
	CHECK(strstr((const char *)resp.body, "\"pool_active\":2,\"pool_idle\":6,\"pool_max\":16") != NULL,
	      "pg pool stats");
	CHECK(strstr((const char *)resp.body, "\"active\":3,\"capacity\":64,\"available\":61,\"players\":19") != NULL,
	      "rcc rooms stats");
	CHECK(strstr((const char *)resp.body, "\"valid_magic\":true,\"size_bytes\":16") != NULL, "wasm valid");
	CHECK(strstr((const char *)resp.body, "\"configured\":true,\"scheme\":\"http\"") != NULL, "hwpk configured");
	hw_app_http_resp_free(&resp);

	// 2. HEAD /roblox/healthz -> 200 empty body
	dispatch_req(reg, "HEAD", "/roblox/healthz", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, 0u);
	hw_app_http_resp_free(&resp);

	// 3. POST /roblox/healthz -> 405 Method Not Allowed
	dispatch_req(reg, "POST", "/roblox/healthz", &resp);
	CHECK_EQ(resp.status, 405);
	CHECK(resp_has_header(&resp, "Allow: GET, HEAD"), "Allow header");
	hw_app_http_resp_free(&resp);

	// 4. Degrade Postgres (with secret in libpq error) -> 503, zero secret leak
	pg_impl.fail_query = 1;
	pg_impl.err_msg = "FATAL: password authentication failed for postgres://admin:PG_SECRET_999@10.0.0.5/roblox";
	dispatch_req(reg, "GET", "/roblox/healthz", &resp);
	CHECK_EQ(resp.status, 503);
	CHECK(hw_test_json_valid((const char *)resp.body), "valid json on 503");
	CHECK(strstr((const char *)resp.body, "\"status\":\"degraded\"") != NULL, "degraded");
	CHECK(strstr((const char *)resp.body, "\"ready\":false") != NULL, "ready false");
	CHECK(strstr((const char *)resp.body, "\"failing\":[\"postgres\"]") != NULL, "failing postgres");
	CHECK(strstr((const char *)resp.body, "PG_SECRET_999") == NULL, "no pg secret leak");
	CHECK(strstr((const char *)resp.body, "10.0.0.5") == NULL, "no pg host leak");
	hw_app_http_resp_free(&resp);
	pg_impl.fail_query = 0;

	// 5. Degrade rcc_rooms at capacity -> 503
	hw_roblox_metrics_set_rooms(64, 512);
	dispatch_req(reg, "GET", "/roblox/healthz", &resp);
	CHECK_EQ(resp.status, 503);
	CHECK(strstr((const char *)resp.body, "\"failing\":[\"rcc_rooms\"]") != NULL, "failing rcc_rooms");
	CHECK(strstr((const char *)resp.body, "\"reason\":\"at_capacity\"") != NULL, "at_capacity reason");
	hw_app_http_resp_free(&resp);
	hw_roblox_metrics_set_rooms(2, 10);

	// 6. Degrade WebClient.wasm with bad magic -> 503
	const uint8_t bad_wasm[16] = {'N', 'O', 'P', 'E', 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
	write_bytes(wasm_path, bad_wasm, sizeof(bad_wasm));
	dispatch_req(reg, "GET", "/roblox/healthz", &resp);
	CHECK_EQ(resp.status, 503);
	CHECK(strstr((const char *)resp.body, "\"failing\":[\"webclient_wasm\"]") != NULL, "failing wasm");
	CHECK(strstr((const char *)resp.body, "\"valid_magic\":false") != NULL, "bad magic detected");
	CHECK(strstr((const char *)resp.body, wasm_path) == NULL, "no raw wasm path leak");
	hw_app_http_resp_free(&resp);

	// 7. Degrade roblox_archive via probe callback + missing wasm -> multiple failing subsystems
	unlink(wasm_path);
	mock_archive_ctx arch_ctx = {.rc = 0, .games = 0};
	hw_roblox_health_set_archive_probe(mock_archive_probe, &arch_ctx);
	dispatch_req(reg, "GET", "/roblox/healthz", &resp);
	CHECK_EQ(resp.status, 503);
	CHECK(strstr((const char *)resp.body, "\"failing\":[\"roblox_archive\",\"webclient_wasm\"]") != NULL,
	      "exact multi-failing list: %s", (const char *)resp.body);
	hw_app_http_resp_free(&resp);

	hw_roblox_health_set_archive_probe(NULL, NULL);
	hw_app_registry_free(reg);
	unlink(archive_path);
	rmdir(dir);
	printf("ok healthz_ready_and_degraded\n");
}

static void test_zero_secret_leaks_and_reload(void) {
	hw_roblox_metrics_reset();
	hw_roblox_health_set_rcc_probe(NULL, NULL);
	hw_roblox_health_set_archive_probe(NULL, NULL);

	char dir_tmpl[128];
	hw_test_tmp(dir_tmpl, sizeof(dir_tmpl), "hw-rbx-secret");
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp failed");

	char wasm_path[256];
	char archive_path[256];
	snprintf(wasm_path, sizeof(wasm_path), "%s/WebClient.wasm", dir);
	snprintf(archive_path, sizeof(archive_path), "%s/games.json", dir);

	const uint8_t valid_wasm[12] = {0x00, 'a', 's', 'm', 1, 0, 0, 0, 0, 0, 0, 0};
	write_bytes(wasm_path, valid_wasm, sizeof(valid_wasm));
	write_bytes(archive_path, "[{\"id\":1}]", 10);

	// Start with unset HW_HWPK_REMOTE_URL -> hwpk_remote fails.
	setenv(HW_ROBLOX_HEALTH_ENV_WASM_PATH, wasm_path, 1);
	setenv(HW_ROBLOX_HEALTH_ENV_ARCHIVE_GAMES, archive_path, 1);
	unsetenv(HW_ROBLOX_HEALTH_ENV_HWPK_REMOTE);
	setenv("HW_HWPK_REMOTE_PASS", "SUPER_SECRET_PASS_42", 1);
	setenv("HW_HWPK_HMAC_SECRET", "SUPER_SECRET_HMAC_99", 1);

	mock_pg pg_impl = {.fail_query = 0, .active = 1, .idle = 1, .max = 4};
	hw_app_pg_pool pg_pool = {.impl = &pg_impl, .ops = &MOCK_PG_OPS, .owns_impl = 0};

	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.pg = &pg_pool;

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	char err[256] = "";
	CHECK(hw_app_registry_register(reg, hw_app_roblox_health_v1(), &host, err, sizeof(err)) == 0, "register failed: %s",
	      err);

	hw_app_http_resp resp;
	dispatch_req(reg, "GET", "/roblox/healthz", &resp);
	CHECK_EQ(resp.status, 503);
	CHECK(strstr((const char *)resp.body, "\"failing\":[\"hwpk_remote\"]") != NULL, "hwpk missing");
	hw_app_http_resp_free(&resp);

	// Configure remote URL containing embedded credentials, reload, and confirm 200 with zero leak.
	setenv(HW_ROBLOX_HEALTH_ENV_HWPK_REMOTE, "https://hwpk_user:EMBEDDED_URL_SECRET_777@127.0.0.1:18089/packs/", 1);
	CHECK_EQ(hw_app_registry_reload_all(reg, err, sizeof(err)), 0);

	dispatch_req(reg, "GET", "/roblox/healthz", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"scheme\":\"https\"") != NULL, "https scheme");
	CHECK(strstr((const char *)resp.body, "EMBEDDED_URL_SECRET_777") == NULL, "no embedded url secret");
	CHECK(strstr((const char *)resp.body, "hwpk_user") == NULL, "no embedded url user");
	CHECK(strstr((const char *)resp.body, "SUPER_SECRET_PASS_42") == NULL, "no env pass secret");
	CHECK(strstr((const char *)resp.body, "SUPER_SECRET_HMAC_99") == NULL, "no env hmac secret");
	CHECK(strstr((const char *)resp.body, "127.0.0.1:18089") == NULL, "no raw remote host");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	unsetenv(HW_ROBLOX_HEALTH_ENV_WASM_PATH);
	unsetenv(HW_ROBLOX_HEALTH_ENV_ARCHIVE_GAMES);
	unsetenv(HW_ROBLOX_HEALTH_ENV_HWPK_REMOTE);
	unsetenv("HW_HWPK_REMOTE_PASS");
	unsetenv("HW_HWPK_HMAC_SECRET");
	unlink(wasm_path);
	unlink(archive_path);
	rmdir(dir);
	printf("ok zero_secret_leaks_and_reload\n");
}

static void test_prometheus_metrics_endpoint(void) {
	hw_roblox_metrics_reset();
	hw_roblox_health_set_rcc_probe(NULL, NULL);
	hw_roblox_health_set_archive_probe(NULL, NULL);

	uint64_t now_ms = 50000;
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.now_ms = mock_now_ms;
	host.clock_ud = &now_ms;

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	char err[256] = "";
	CHECK(hw_app_registry_register(reg, hw_app_roblox_health_v1(), &host, err, sizeof(err)) == 0, "register failed: %s",
	      err);

	hw_roblox_metrics_set_rooms(7, 134);
	hw_roblox_metrics_inc_place_cache_hit(1024);
	hw_roblox_metrics_inc_place_cache_miss(19);
	hw_roblox_metrics_inc_auth_reject(5);
	hw_roblox_metrics_inc_captcha_reject(11);
	hw_roblox_metrics_inc_http_5xx(2);
	now_ms = 175900; // 125s uptime

	hw_app_http_resp resp;
	dispatch_req(reg, "GET", "/roblox/metrics", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr(resp.content_type, "text/plain; version=0.0.4") != NULL, "prometheus content-type: %s",
	      resp.content_type);
	CHECK(resp_has_header(&resp, "Cache-Control: no-store"), "no-store");
	CHECK(resp_has_header(&resp, "X-Content-Type-Options: nosniff"), "nosniff");

	const char *body = (const char *)resp.body;
	CHECK(strstr(body, "# TYPE roblox_active_rooms gauge\nroblox_active_rooms 7\n") != NULL, "active_rooms");
	CHECK(strstr(body, "# TYPE roblox_active_players gauge\nroblox_active_players 134\n") != NULL, "active_players");
	CHECK(strstr(body, "# TYPE roblox_place_cache_hits_total counter\nroblox_place_cache_hits_total 1024\n") != NULL,
	      "cache_hits");
	CHECK(strstr(body, "# TYPE roblox_place_cache_misses_total counter\nroblox_place_cache_misses_total 19\n") != NULL,
	      "cache_misses");
	CHECK(strstr(body, "# TYPE roblox_auth_rejects_total counter\nroblox_auth_rejects_total 5\n") != NULL,
	      "auth_rejects");
	CHECK(strstr(body, "# TYPE roblox_captcha_rejects_total counter\nroblox_captcha_rejects_total 11\n") != NULL,
	      "captcha_rejects");
	CHECK(strstr(body, "# TYPE roblox_http_5xx_total counter\nroblox_http_5xx_total 2\n") != NULL, "http_5xx");
	CHECK(strstr(body, "# TYPE roblox_uptime_seconds gauge\nroblox_uptime_seconds 125\n") != NULL, "uptime_seconds");
	hw_app_http_resp_free(&resp);

	// Live RCC probe overrides active_rooms / active_players in /roblox/metrics too.
	mock_rcc_ctx rcc_ctx = {.fail = 0, .st = {.active_rooms = 12, .max_rooms = 128, .active_players = 240}};
	hw_roblox_health_set_rcc_probe(mock_rcc_probe, &rcc_ctx);
	dispatch_req(reg, "GET", "/roblox/metrics", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "roblox_active_rooms 12\n") != NULL, "probe active_rooms");
	CHECK(strstr((const char *)resp.body, "roblox_active_players 240\n") != NULL, "probe active_players");
	hw_app_http_resp_free(&resp);

	// HEAD /roblox/metrics -> 200 empty body
	dispatch_req(reg, "HEAD", "/roblox/metrics", &resp);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, 0u);
	hw_app_http_resp_free(&resp);

	hw_roblox_health_set_rcc_probe(NULL, NULL);
	hw_app_registry_free(reg);
	printf("ok prometheus_metrics_endpoint\n");
}

static void *metric_worker_thread(void *arg) {
	const hw_app_registry *reg = (const hw_app_registry *)arg;
	for (int i = 0; i < 200; i++) {
		hw_roblox_metrics_inc_place_cache_hit(1);
		hw_roblox_metrics_inc_place_cache_miss(1);
		hw_roblox_metrics_inc_auth_reject(1);
		hw_roblox_metrics_inc_captcha_reject(1);
		hw_roblox_metrics_inc_http_5xx(1);
		if ((i & 31) == 0) {
			hw_app_http_resp resp;
			dispatch_req(reg, "GET", "/roblox/metrics", &resp);
			CHECK_EQ(resp.status, 200);
			hw_app_http_resp_free(&resp);
		}
	}
	return NULL;
}

static void test_concurrent_metric_updates(void) {
	hw_roblox_metrics_reset();
	hw_roblox_health_set_rcc_probe(NULL, NULL);

	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	char err[256] = "";
	CHECK(hw_app_registry_register(reg, hw_app_roblox_health_v1(), &host, err, sizeof(err)) == 0, "register failed: %s",
	      err);

	pthread_t th[4];
	for (int i = 0; i < 4; i++) CHECK_EQ(pthread_create(&th[i], NULL, metric_worker_thread, reg), 0);
	for (int i = 0; i < 4; i++) CHECK_EQ(pthread_join(th[i], NULL), 0);

	hw_roblox_metrics_snapshot snap;
	hw_roblox_metrics_snapshot_get(&snap, 0);
	CHECK_EQ(snap.place_cache_hits_total, 800u);
	CHECK_EQ(snap.place_cache_misses_total, 800u);
	CHECK_EQ(snap.auth_rejects_total, 800u);
	CHECK_EQ(snap.captcha_rejects_total, 800u);
	CHECK_EQ(snap.http_5xx_total, 800u);

	hw_app_registry_free(reg);
	printf("ok concurrent_metric_updates\n");
}

int main(void) {
	test_healthz_ready_and_degraded();
	test_zero_secret_leaks_and_reload();
	test_prometheus_metrics_endpoint();
	test_concurrent_metric_updates();
	return 0;
}
