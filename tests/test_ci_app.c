/*
 * tests/test_ci_app.c - Unit tests for the in-process C11 CI app module (`use ci;`).
 */
#include "holywisp/app.h"
#include "holywisp/ci_bench.h"
#include "holywisp/sha256.h"

#include "../src/mcp/hw_ci.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

typedef struct ws_capture {
	int count;
	int closed;
	uint16_t close_code;
	char last_msg[4096];
} ws_capture;

static int mock_ws_send(hw_app_ws_conn *conn, enum hw_app_ws_opcode op, const uint8_t *data, size_t len) {
	ws_capture *cap = conn->transport_ud;
	if (!cap || op != HW_APP_WS_TEXT) return -1;
	cap->count++;
	size_t n = len < sizeof(cap->last_msg) - 1 ? len : sizeof(cap->last_msg) - 1;
	memcpy(cap->last_msg, data, n);
	cap->last_msg[n] = '\0';
	return 0;
}

static void mock_ws_close(hw_app_ws_conn *conn, uint16_t code, const char *reason) {
	(void)reason;
	ws_capture *cap = conn->transport_ud;
	if (!cap) return;
	cap->closed = 1;
	cap->close_code = code;
}

static void write_fixture(const char *path, const char *content) {
	FILE *f = fopen(path, "w");
	if (!f) return;
	fputs(content, f);
	fclose(f);
}

static void test_ci_app_routes_and_ws(void) {
	setenv("HW_CI_DISABLE_GH_STATUS", "1", 1);
	setenv("HW_CI_BENCH_DISABLED", "1", 1);
	setenv("HW_CI_WEBHOOK_SECRET", "test-webhook-secret-0123456789abcdef", 1);
	setenv("HW_CI_API_TOKEN", "test-api-bearer-token-0123456789abcdef", 1);
	char tmp_tpl[] = "/tmp/hw-ci-app-test-XXXXXX";
	char *base = mkdtemp(tmp_tpl);
	CHECK(base != NULL, "mkdtemp succeeded");

	char runs_dir[512], ui_dir[512], ui_runs_dir[512];
	snprintf(runs_dir, sizeof(runs_dir), "%s/runs", base);
	snprintf(ui_dir, sizeof(ui_dir), "%s/ui", base);
	snprintf(ui_runs_dir, sizeof(ui_runs_dir), "%s/ui/runs", base);
	CHECK_EQ(mkdir(runs_dir, 0755), 0);
	CHECK_EQ(mkdir(ui_dir, 0755), 0);
	CHECK_EQ(mkdir(ui_runs_dir, 0755), 0);

	char run_json[640], run_log[640], dead_json[640], live_json[640], runs_html[640];
	snprintf(run_json, sizeof(run_json), "%s/test-run-1.json", runs_dir);
	snprintf(run_log, sizeof(run_log), "%s/test-run-1.log", runs_dir);
	snprintf(dead_json, sizeof(dead_json), "%s/dead-worker-1.json", runs_dir);
	snprintf(live_json, sizeof(live_json), "%s/live-worker-1.json", runs_dir);
	snprintf(runs_html, sizeof(runs_html), "%s/index.html", ui_runs_dir);
	write_fixture(run_json, "{\"id\":\"test-run-1\",\"repo\":\"Fracital/holyWisp\",\"slug\":\"holywisp\","
	                        "\"branch\":\"master\",\"sha\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\","
	                        "\"state\":\"success\",\"status\":\"completed\",\"conclusion\":\"success\","
	                        "\"durationMs\":1234,\"targets\":[{\"name\":\"linux-x64\",\"status\":\"success\"}]}\n");
	write_fixture(run_log, "[holywisp-ci] step build ok\n");
	// Dead worker PID must reconcile to failure (never cancelled), while live PID stays running.
	write_fixture(dead_json, "{\"id\":\"dead-worker-1\",\"repo\":\"Fracital/holyWisp\",\"slug\":\"holywisp\","
	                         "\"branch\":\"master\",\"sha\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\","
	                         "\"runner\":\"host-bench\",\"state\":\"running\",\"status\":\"in_progress\","
	                         "\"workerPid\":99999999,\"createdAt\":1700000000,\"startedAt\":1700000000}\n");
	char live_body[512];
	snprintf(live_body, sizeof(live_body),
	         "{\"id\":\"live-worker-1\",\"repo\":\"Fracital/holyWisp\",\"slug\":\"holywisp\","
	         "\"branch\":\"master\",\"sha\":\"cccccccccccccccccccccccccccccccccccccccc\","
	         "\"runner\":\"devbox\",\"state\":\"running\",\"status\":\"in_progress\","
	         "\"workerPid\":%ld,\"createdAt\":1700000000,\"startedAt\":1700000000}\n",
	         (long)getpid());
	write_fixture(live_json, live_body);
	write_fixture(runs_html, "<!doctype html><title>CI Run Shell</title>\n");

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");

	char arg[1200];
	snprintf(arg, sizeof(arg), "ui_dir=%s runs_dir=%s concurrency=1", ui_dir, runs_dir);
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;

	char err[256] = "";
	CHECK(hw_app_registry_register(reg, hw_app_ci_v1(), &host, err, sizeof(err)) == 0, "register ci app: %s", err);

	// /api/status stays readable unauthenticated but trimmed (no host telemetry or toolchain paths),
	// while returning full telemetry with a valid Bearer token.
	hw_app_http_req req;
	hw_app_http_resp resp;
	hw_app_header bearer_hdr[1] = {
	    {.name = "Authorization", .value = "Bearer test-api-bearer-token-0123456789abcdef"},
	};
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.client_ip = "203.0.113.42";
	req.path = "/api/status";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"service\":\"holywisp-ci\"") != NULL, "trimmed status has service");
	CHECK(strstr((const char *)resp.body, "\"repos\":") != NULL, "trimmed status has repos count");
	CHECK(strstr((const char *)resp.body, "\"webhookConfigured\":") != NULL, "trimmed status has webhookConfigured");
	CHECK(strstr((const char *)resp.body, "\"apiAuthConfigured\":") != NULL, "trimmed status has apiAuthConfigured");
	CHECK(strstr((const char *)resp.body, "\"cached\":true") != NULL, "status marks bench probe cached");
	CHECK(strstr((const char *)resp.body, "load1") == NULL, "unauth status drops load1");
	CHECK(strstr((const char *)resp.body, "memAvailGiB") == NULL, "unauth status drops memAvailGiB");
	CHECK(strstr((const char *)resp.body, "diskFreeGiB") == NULL, "unauth status drops diskFreeGiB");
	CHECK(strstr((const char *)resp.body, "\"reason\"") == NULL, "unauth status drops bench.reason");
	CHECK(strstr((const char *)resp.body, "dmgBytes") == NULL, "unauth status drops dmgBytes");
	CHECK(strstr((const char *)resp.body, "xnuMetalAvailable") == NULL, "unauth status drops xnuMetalAvailable");
	CHECK(strstr((const char *)resp.body, "isolatedPrefixTemplate") == NULL, "unauth status drops template");
	hw_app_http_resp_free(&resp);

	req.headers = bearer_hdr;
	req.header_count = 1;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "load1") != NULL, "authed status includes load1");
	hw_app_http_resp_free(&resp);

	// /api/repos and /api/targets require Bearer auth unconditionally (fail closed even on loopback).
	req.client_ip = "127.0.0.1";
	const char *bearer_paths[] = {"/api/repos", "/api/targets"};
	for (size_t i = 0; i < 2; i++) {
		req.path = bearer_paths[i];
		req.headers = NULL;
		req.header_count = 0;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 401);
		CHECK(strstr((const char *)resp.body, "unauthorized: bearer auth required") != NULL, "standard 401 body");
		hw_app_http_resp_free(&resp);

		req.headers = bearer_hdr;
		req.header_count = 1;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK(strstr((const char *)resp.body, "\"ok\":true") != NULL, "bearer endpoint %s ok", bearer_paths[i]);
		hw_app_http_resp_free(&resp);
	}
	req.headers = NULL;
	req.header_count = 0;

	// GET /api/stats, /api/runs remain readable for the dashboard without Bearer.
	const char *json_paths[] = {"/api/stats", "/api/runs"};
	for (size_t i = 0; i < 2; i++) {
		req.path = json_paths[i];
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK(strstr((const char *)resp.body, "\"ok\":true") != NULL, "endpoint %s ok", json_paths[i]);
		hw_app_http_resp_free(&resp);
	}

	// Dead worker PID run reconciles asynchronously on the background thread to failure (never cancelled);
	// live PID stays running.
	req.path = "/api/runs/dead-worker-1";
	int reaped_ok = 0;
	for (int attempt = 0; attempt < 40; attempt++) {
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		if (strstr((const char *)resp.body, "\"state\":\"interrupted\"") != NULL) {
			CHECK(strstr((const char *)resp.body, "\"conclusion\":\"cancelled\"") != NULL,
			      "dead worker conclusion cancelled");
			CHECK(strstr((const char *)resp.body, "interrupted by engine restart") != NULL,
			      "dead worker error mentions engine restart");
			CHECK(strstr((const char *)resp.body, "\"runner\":\"host-bench\"") != NULL,
			      "runner preserved on reconcile");
			hw_app_http_resp_free(&resp);
			reaped_ok = 1;
			break;
		}
		hw_app_http_resp_free(&resp);
		usleep(50000);
	}
	CHECK(reaped_ok == 1, "dead worker reconciled asynchronously as interrupted");

	req.path = "/api/runs/live-worker-1";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"state\":\"running\"") != NULL, "live worker not clobbered");
	hw_app_http_resp_free(&resp);

	// GET /api/runs/test-run-1 and /logs
	req.path = "/api/runs/test-run-1";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"test-run-1\"") != NULL, "run json returned");
	hw_app_http_resp_free(&resp);

	// /logs and /logs/raw require Bearer unconditionally (even on loopback without proxy headers).
	req.path = "/api/runs/test-run-1/logs";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	req.headers = bearer_hdr;
	req.header_count = 1;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "step build ok") != NULL, "run log returned with bearer");
	hw_app_http_resp_free(&resp);

	// /logs/raw matches /logs; arbitrary suffixes after /logs return 404; empty id returns 400/404.
	req.path = "/api/runs/test-run-1/logs/raw";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "step build ok") != NULL, "run raw log returned with bearer");
	hw_app_http_resp_free(&resp);
	req.headers = NULL;
	req.header_count = 0;

	req.path = "/api/runs/test-run-1/logs/bogus";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	req.path = "/api/runs//logs";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK(resp.status == 400 || resp.status == 404, "empty run id rejected");
	hw_app_http_resp_free(&resp);

	// GET /runs -> 302 to /
	req.path = "/runs";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 302);
	hw_app_http_resp_free(&resp);

	// GET /runs/missing -> 404 HTML
	req.path = "/runs/does-not-exist";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 404);
	CHECK(strstr((const char *)resp.body, "Run not found") != NULL, "missing run 404");
	hw_app_http_resp_free(&resp);

	// GET /runs/<xss> -> 404 HTML with escaped run id
	req.path = "/runs/<img src=x onerror=alert(1)>";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 404);
	CHECK(strstr((const char *)resp.body, "<img") == NULL, "404 html escapes xss");
	CHECK(strstr((const char *)resp.body, "&lt;img") != NULL, "404 html contains escaped tag");
	hw_app_http_resp_free(&resp);

	// GET /runs/test-run-1 -> 200 via file_fd
	req.path = "/runs/test-run-1";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.file_fd >= 0, "valid run serves runs/index.html via file_fd");
	CHECK(resp.file_size > 0, "file_size populated");
	hw_app_http_resp_free(&resp);

	// GET /api/events -> single-shot SSE snapshot
	req.path = "/api/events";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr(resp.content_type, "text/event-stream") != NULL, "SSE content-type");
	CHECK(strstr((const char *)resp.body, "event: snapshot") != NULL, "SSE snapshot event");
	hw_app_http_resp_free(&resp);

	// GET /github/app/setup -> 200 HTML
	req.path = "/github/app/setup";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr(resp.content_type, "text/html") != NULL, "ghapp setup html");
	hw_app_http_resp_free(&resp);

	// Auth split: external dashboard metadata (/api/runs, /api/runs/<id>, /api/events) stays
	// readable (200), while secret-bearing logs (/logs, /logs/raw) fail closed with 401 both for
	// direct external IPs AND for reverse-SSH-tunneled requests (127.0.0.1 + X-Forwarded-For).
	req.client_ip = "203.0.113.42";
	req.path = "/api/runs/test-run-1/logs";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	req.path = "/api/runs/test-run-1/logs/raw";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	req.path = "/api/runs/test-run-1";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	req.path = "/api/events";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	// Reverse SSH tunnel case: peer is 127.0.0.1, but X-Forwarded-For is external -> 401 on /logs,
	// and 200 when a valid Bearer token is supplied.
	{
		req.client_ip = "127.0.0.1";
		req.path = "/api/runs/test-run-1/logs";
		hw_app_header xff_only[1] = {{.name = "X-Forwarded-For", .value = "203.0.113.42"}};
		req.headers = xff_only;
		req.header_count = 1;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 401);
		hw_app_http_resp_free(&resp);

		hw_app_header xff_auth[2] = {
		    {.name = "X-Forwarded-For", .value = "203.0.113.42"},
		    {.name = "Authorization", .value = "Bearer test-api-bearer-token-0123456789abcdef"},
		};
		req.headers = xff_auth;
		req.header_count = 2;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		hw_app_http_resp_free(&resp);

		req.headers = NULL;
		req.header_count = 0;
	}

	// Restore loopback client for remaining checks.
	req.client_ip = "127.0.0.1";

	// POST /api/trigger without auth -> 401
	req.method = "POST";
	req.path = "/api/trigger";
	req.body = (const uint8_t *)"{\"repo\":\"holywisp\"}";
	req.body_len = strlen((const char *)req.body);
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	// Non-NUL-terminated POST /api/trigger body must NEVER read stale bytes past body_len
	// (prevents leaking another repo's "steps" or "repo" field from a reused HTTP buffer).
	{
		static const char raw_trig[] = "{}\"repo\":\"holywisp\",\"steps\":\"lint,typecheck,test\"}";
		req.headers = bearer_hdr;
		req.header_count = 1;
		req.body = (const uint8_t *)raw_trig;
		req.body_len = 2; // only "{}"
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 400);
		CHECK(strstr((const char *)resp.body, "unknown repo") != NULL, "trigger respects body_len");
		hw_app_http_resp_free(&resp);
		req.headers = NULL;
		req.header_count = 0;
	}

	// POST /api/cancel/<id> without auth -> 401
	req.path = "/api/cancel/test-run-1";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	// POST /webhook/github from external IP without signature -> 401
	req.client_ip = "140.82.115.10";
	req.path = "/webhook/github";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	// POST /webhook/github from external IP WITH valid HMAC signature (and NO Bearer token) -> 200 pong
	{
		const char *wh_body = "{\"zen\":\"ci\",\"repository\":{\"full_name\":\"Fracital/powerMouse\"}}";
		const char *wh_sec = "test-webhook-secret-0123456789abcdef";
		uint8_t dig[HW_SHA256_LEN];
		hw_hmac_sha256((const uint8_t *)wh_sec, strlen(wh_sec), wh_body, strlen(wh_body), dig);
		static const char hex[] = "0123456789abcdef";
		char sig[7 + HW_SHA256_LEN * 2 + 1];
		memcpy(sig, "sha256=", 7);
		for (size_t i = 0; i < HW_SHA256_LEN; i++) {
			sig[7 + i * 2] = hex[(dig[i] >> 4) & 0xf];
			sig[7 + i * 2 + 1] = hex[dig[i] & 0xf];
		}
		sig[7 + HW_SHA256_LEN * 2] = '\0';
		hw_app_header wh_hdrs[2] = {
		    {.name = "X-GitHub-Event", .value = "ping"},
		    {.name = "X-Hub-Signature-256", .value = sig},
		};
		req.headers = wh_hdrs;
		req.header_count = 2;
		req.body = (const uint8_t *)wh_body;
		req.body_len = strlen(wh_body);
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK(strstr((const char *)resp.body, "\"pong\":true") != NULL, "external signed webhook accepted");
		hw_app_http_resp_free(&resp);

		// Tampered signature from external IP -> 401
		sig[10] = (sig[10] == 'a') ? 'b' : 'a';
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 401);
		hw_app_http_resp_free(&resp);

		req.headers = NULL;
		req.header_count = 0;
	}
	req.client_ip = "127.0.0.1";

	// Static path passes through (0) so `site` serves it natively.
	req.method = "GET";
	req.path = "/_astro/app.js";
	req.body = NULL;
	req.body_len = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 0);
	hw_app_http_resp_free(&resp);

	// WebSocket /api/ws serves live metadata snapshots to dashboard clients and replies pong to ping.
	CHECK_EQ(hw_app_registry_has_ws_mount(reg, "/api/ws"), 1);
	ws_capture wcap;
	memset(&wcap, 0, sizeof(wcap));
	hw_app_ws_conn wconn;
	memset(&wconn, 0, sizeof(wconn));
	wconn.conn_id = 42;
	wconn.path = "/api/ws";
	wconn.client_ip = "203.0.113.42";
	wconn.send = mock_ws_send;
	wconn.close = mock_ws_close;
	wconn.transport_ud = &wcap;
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN, .data = NULL, .len = 0};
	CHECK_EQ(hw_app_registry_dispatch_ws(reg, &wconn, &f_open), 1);
	CHECK_EQ(wcap.count, 1);
	CHECK(strstr(wcap.last_msg, "\"event\":\"snapshot\"") != NULL, "ws open pushes snapshot");

	hw_app_ws_frame f_ping = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)"ping", .len = 4};
	CHECK_EQ(hw_app_registry_dispatch_ws(reg, &wconn, &f_ping), 1);
	CHECK_EQ(wcap.count, 2);
	CHECK(strstr(wcap.last_msg, "\"event\":\"pong\"") != NULL, "ws ping replies pong");

	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE, .data = NULL, .len = 0};
	CHECK_EQ(hw_app_registry_dispatch_ws(reg, &wconn, &f_close), 1);

	// GitHub OAuth session cookie signing + verification + /api/auth/me + /github/login + /github/callback + logout
	{
		char sess_val[256] = "";
		char out_login[64] = "";
		CHECK_EQ(hw_ci_engine_sign_session_cookie("e9x", (int64_t)time(NULL) + 3600, sess_val, sizeof(sess_val)), 0);
		char cookie_hdr[320];
		snprintf(cookie_hdr, sizeof(cookie_hdr), "hw_ci_session=%s", sess_val);
		CHECK_EQ(hw_ci_engine_check_cookie(cookie_hdr, out_login, sizeof(out_login)), 1);
		CHECK_STR(out_login, "e9x");

		// Tampered signature rejected
		char bad_cookie[320];
		snprintf(bad_cookie, sizeof(bad_cookie), "%s", cookie_hdr);
		size_t bcl = strlen(bad_cookie);
		bad_cookie[bcl - 1] = (bad_cookie[bcl - 1] == '0') ? '1' : '0';
		CHECK_EQ(hw_ci_engine_check_cookie(bad_cookie, out_login, sizeof(out_login)), 0);

		// Expired cookie rejected
		char exp_val[256] = "";
		CHECK_EQ(hw_ci_engine_sign_session_cookie("e9x", (int64_t)time(NULL) - 10, exp_val, sizeof(exp_val)), 0);
		snprintf(bad_cookie, sizeof(bad_cookie), "hw_ci_session=%s", exp_val);
		CHECK_EQ(hw_ci_engine_check_cookie(bad_cookie, out_login, sizeof(out_login)), 0);

		// GET /api/auth/me unauthenticated -> authenticated:false
		req.method = "GET";
		req.path = "/api/auth/me";
		req.headers = NULL;
		req.header_count = 0;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK(strstr((const char *)resp.body, "\"authenticated\":false") != NULL, "auth/me unauthenticated");
		hw_app_http_resp_free(&resp);

		// GET /api/auth/me with valid GitHub session cookie -> authenticated:true, login:e9x
		hw_app_header ck_hdr[1] = {{.name = "Cookie", .value = cookie_hdr}};
		req.headers = ck_hdr;
		req.header_count = 1;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK(strstr((const char *)resp.body, "\"authenticated\":true") != NULL, "auth/me cookie authenticated");
		CHECK(strstr((const char *)resp.body, "\"login\":\"e9x\"") != NULL, "auth/me cookie login");
		hw_app_http_resp_free(&resp);

		// GET /api/runs/<id>/logs with valid GitHub session cookie -> 200
		req.path = "/api/runs/test-run-1/logs";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		hw_app_http_resp_free(&resp);

		// GET /github/login returns 503 when unconfigured, or 302 with hw_ci_oauth_state when configured
		req.path = "/github/login";
		req.headers = NULL;
		req.header_count = 0;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		if (hw_ci_engine_has_gh_oauth()) {
			CHECK_EQ(resp.status, 302);
		} else {
			CHECK_EQ(resp.status, 503);
		}
		hw_app_http_resp_free(&resp);

		// GET /github/callback with missing/bad state -> 400
		req.path = "/github/callback";
		req.query = "code=abc&state=bad";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 400);
		hw_app_http_resp_free(&resp);
		req.query = NULL;

		// POST /api/auth/logout -> 200 and clears hw_ci_session cookie
		req.method = "POST";
		req.path = "/api/auth/logout";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		int saw_clear = 0;
		for (size_t hi = 0; hi < resp.extra_header_count; hi++) {
			if (strstr(resp.extra_headers[hi], "hw_ci_session=") != NULL &&
			    strstr(resp.extra_headers[hi], "Max-Age=0") != NULL) {
				saw_clear = 1;
			}
		}
		CHECK_EQ(saw_clear, 1);
		hw_app_http_resp_free(&resp);
	}

	// Reload hook succeeds.
	CHECK_EQ(hw_app_registry_reload_all(reg, err, sizeof(err)), 0);

	// Drain mode stops new triggers with 503 and exposes draining=true on /api/status
	// so restarts drain in-flight runs instead of killing or accepting new ones.
	CHECK_EQ(hw_ci_engine_is_draining(), 0);
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.client_ip = "127.0.0.1";
	req.path = "/api/status";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"draining\":false") != NULL, "status reports draining=false before drain");
	hw_app_http_resp_free(&resp);

	hw_ci_engine_begin_drain();
	CHECK_EQ(hw_ci_engine_is_draining(), 1);

	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"draining\":true") != NULL, "status reports draining=true during drain");
	hw_app_http_resp_free(&resp);

	{
		const char *trig_body = "{\"repo\":\"Fracital/holyWisp\",\"branch\":\"master\"}";
		memset(&req, 0, sizeof(req));
		req.method = "POST";
		req.client_ip = "127.0.0.1";
		req.path = "/api/trigger";
		req.headers = bearer_hdr;
		req.header_count = 1;
		req.body = (const uint8_t *)trig_body;
		req.body_len = strlen(trig_body);
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 503);
		CHECK(strstr((const char *)resp.body, "draining") != NULL, "trigger 503 mentions draining");
		hw_app_http_resp_free(&resp);
	}

	hw_app_registry_free(reg);

	unlink(run_json);
	unlink(run_log);
	unlink(dead_json);
	unlink(live_json);
	unlink(runs_html);
	rmdir(ui_runs_dir);
	rmdir(ui_dir);
	rmdir(runs_dir);
	rmdir(base);
}

static void test_ci_runner_and_bench_env(void) {
	const char *orig_runner = getenv("HW_CI_RUNNER_NAME");
	char saved_runner[128] = "";
	if (orig_runner) snprintf(saved_runner, sizeof(saved_runner), "%s", orig_runner);

	const char *orig_dis = getenv("HW_CI_BENCH_DISABLED");
	char saved_dis[64] = "";
	if (orig_dis) snprintf(saved_dis, sizeof(saved_dis), "%s", orig_dis);

	const char *orig_home = getenv("HOME");
	char saved_home[512] = "";
	if (orig_home) snprintf(saved_home, sizeof(saved_home), "%s", orig_home);

	// HW_CI_RUNNER_NAME sets runner fallback in hw_ci_parse_runner_config().
	setenv("HW_CI_RUNNER_NAME", "swerble", 1);
	hw_ci_runner_cfg cfg;
	hw_ci_parse_runner_config("{}", &cfg);
	CHECK_STR(cfg.fallback, "swerble");

	// Unsetting HW_CI_RUNNER_NAME falls back to short gethostname() (or "local").
	unsetenv("HW_CI_RUNNER_NAME");
	hw_ci_parse_runner_config("{}", &cfg);
	CHECK(cfg.fallback[0] != '\0', "runner fallback must be non-empty");
	CHECK(strchr(cfg.fallback, '.') == NULL, "runner fallback must be short hostname: %s", cfg.fallback);

	// HW_CI_BENCH_DISABLED=1 skips SSH probes immediately.
	setenv("HW_CI_BENCH_DISABLED", "1", 1);
	hw_ci_bench_probe_result bp = hw_ci_bench_probe(1);
	CHECK_EQ(bp.state, HW_BENCH_DOWN);
	CHECK(strstr(bp.reason, "disabled") != NULL, "expected disabled reason, got: %s", bp.reason);

	// Missing $HOME/.ssh also skips SSH probes immediately.
	unsetenv("HW_CI_BENCH_DISABLED");
	char tmp_tpl[] = "/tmp/hw-ci-nossh-XXXXXX";
	char *nossh = mkdtemp(tmp_tpl);
	CHECK(nossh != NULL, "mkdtemp nossh succeeded");
	setenv("HOME", nossh, 1);
	bp = hw_ci_bench_probe(1);
	CHECK_EQ(bp.state, HW_BENCH_DOWN);
	CHECK(strstr(bp.reason, ".ssh") != NULL, "expected missing .ssh reason, got: %s", bp.reason);
	rmdir(nossh);

	// Restore environment.
	if (orig_runner)
		setenv("HW_CI_RUNNER_NAME", saved_runner, 1);
	else
		unsetenv("HW_CI_RUNNER_NAME");
	if (orig_dis)
		setenv("HW_CI_BENCH_DISABLED", saved_dis, 1);
	else
		unsetenv("HW_CI_BENCH_DISABLED");
	if (orig_home)
		setenv("HOME", saved_home, 1);
	else
		unsetenv("HOME");
}

static void test_ci_targets_arm64_s22(void) {
	const char *orig_dis = getenv("HW_CI_S22_DISABLE");
	char saved_dis[64] = "";
	if (orig_dis) snprintf(saved_dis, sizeof(saved_dis), "%s", orig_dis);

	const char *orig_ser = getenv("HW_S22_SERIAL");
	char saved_ser[128] = "";
	if (orig_ser) snprintf(saved_ser, sizeof(saved_ser), "%s", orig_ser);

	// Disable live adb probing so this unit test never requires a physical phone or hangs.
	setenv("HW_CI_S22_DISABLE", "1", 1);
	unsetenv("HW_S22_SERIAL");
	char buf[8192];
	int n = hw_ci_targets_json(buf, sizeof(buf));
	CHECK(n > 0 && (size_t)n < sizeof(buf), "hw_ci_targets_json fits in buffer");
	const char *s22 = strstr(buf, "\"arm64-s22\":{");
	CHECK(s22 != NULL, "arm64-s22 target present in hw_ci_targets_json");
	if (s22) {
		CHECK(strncmp(s22, "\"arm64-s22\":{\"available\":false,", 31) == 0,
		      "arm64-s22 unavailable when HW_CI_S22_DISABLE=1: %.64s", s22);
		CHECK(strstr(s22, "\"adbDevice\":false") != NULL, "arm64-s22 reports adbDevice:false when disabled");
		CHECK(strstr(s22, "\"target\":\"aarch64-linux-musl\"") != NULL, "arm64-s22 reports aarch64-linux-musl target");
	}

	if (orig_dis)
		setenv("HW_CI_S22_DISABLE", saved_dis, 1);
	else
		unsetenv("HW_CI_S22_DISABLE");
	if (orig_ser)
		setenv("HW_S22_SERIAL", saved_ser, 1);
	else
		unsetenv("HW_S22_SERIAL");
}

int main(void) {
	RUN(test_ci_app_routes_and_ws);
	RUN(test_ci_runner_and_bench_env);
	RUN(test_ci_targets_arm64_s22);
	return 0;
}
