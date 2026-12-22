/*
 * tests/test_ci_app.c - Unit tests for the in-process C11 CI app module (`use ci;`).
 */
#include "holywisp/app.h"

#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

	char run_json[640], run_log[640], runs_html[640];
	snprintf(run_json, sizeof(run_json), "%s/test-run-1.json", runs_dir);
	snprintf(run_log, sizeof(run_log), "%s/test-run-1.log", runs_dir);
	snprintf(runs_html, sizeof(runs_html), "%s/index.html", ui_runs_dir);
	write_fixture(run_json, "{\"id\":\"test-run-1\",\"repo\":\"Fracital/holyWisp\",\"slug\":\"holywisp\","
	                        "\"branch\":\"master\",\"sha\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\","
	                        "\"state\":\"success\",\"status\":\"completed\",\"conclusion\":\"success\","
	                        "\"durationMs\":1234,\"targets\":[{\"name\":\"linux-x64\",\"status\":\"success\"}]}\n");
	write_fixture(run_log, "[holywisp-ci] step build ok\n");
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

	// GET /api/status (loopback client)
	hw_app_http_req req;
	hw_app_http_resp resp;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/api/status";
	req.client_ip = "127.0.0.1";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"service\":\"holywisp-ci\"") != NULL, "status has service");
	hw_app_http_resp_free(&resp);

	// GET /api/repos, /api/targets, /api/stats
	const char *json_paths[] = {"/api/repos", "/api/targets", "/api/stats", "/api/runs"};
	for (size_t i = 0; i < 4; i++) {
		req.path = json_paths[i];
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK(strstr((const char *)resp.body, "\"ok\":true") != NULL, "endpoint %s ok", json_paths[i]);
		hw_app_http_resp_free(&resp);
	}

	// GET /api/runs/test-run-1 and /logs
	req.path = "/api/runs/test-run-1";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"test-run-1\"") != NULL, "run json returned");
	hw_app_http_resp_free(&resp);

	req.path = "/api/runs/test-run-1/logs";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "step build ok") != NULL, "run log returned");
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

	// Non-loopback unauthenticated GET /api/runs/<id> and /logs MUST fail closed with 401.
	req.client_ip = "203.0.113.42";
	req.path = "/api/runs/test-run-1/logs";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	req.path = "/api/runs/test-run-1";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	req.path = "/api/events";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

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

	// POST /api/cancel/<id> without auth -> 401
	req.path = "/api/cancel/test-run-1";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	// POST /webhook/github without signature -> 401
	req.path = "/webhook/github";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	// Static path passes through (0) so `site` serves it natively.
	req.method = "GET";
	req.path = "/_astro/app.js";
	req.body = NULL;
	req.body_len = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 0);
	hw_app_http_resp_free(&resp);

	// WebSocket /api/ws rejects non-loopback unauthenticated clients with 1008.
	CHECK_EQ(hw_app_registry_has_ws_mount(reg, "/api/ws"), 1);
	ws_capture wcap;
	memset(&wcap, 0, sizeof(wcap));
	hw_app_ws_conn wconn;
	memset(&wconn, 0, sizeof(wconn));
	wconn.conn_id = 41;
	wconn.path = "/api/ws";
	wconn.client_ip = "203.0.113.42";
	wconn.send = mock_ws_send;
	wconn.close = mock_ws_close;
	wconn.transport_ud = &wcap;
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN, .data = NULL, .len = 0};
	CHECK_EQ(hw_app_registry_dispatch_ws(reg, &wconn, &f_open), 1);
	CHECK_EQ(wcap.closed, 1);
	CHECK_EQ(wcap.close_code, 1008u);

	// WebSocket /api/ws from loopback sends snapshot on OPEN and replies pong to ping.
	memset(&wcap, 0, sizeof(wcap));
	wconn.conn_id = 42;
	wconn.client_ip = "127.0.0.1";
	CHECK_EQ(hw_app_registry_dispatch_ws(reg, &wconn, &f_open), 1);
	CHECK_EQ(wcap.count, 1);
	CHECK(strstr(wcap.last_msg, "\"event\":\"snapshot\"") != NULL, "ws open pushes snapshot");

	hw_app_ws_frame f_ping = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)"ping", .len = 4};
	CHECK_EQ(hw_app_registry_dispatch_ws(reg, &wconn, &f_ping), 1);
	CHECK_EQ(wcap.count, 2);
	CHECK(strstr(wcap.last_msg, "\"event\":\"pong\"") != NULL, "ws ping replies pong");

	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE, .data = NULL, .len = 0};
	CHECK_EQ(hw_app_registry_dispatch_ws(reg, &wconn, &f_close), 1);

	// Reload hook succeeds.
	CHECK_EQ(hw_app_registry_reload_all(reg, err, sizeof(err)), 0);

	hw_app_registry_free(reg);

	unlink(run_json);
	unlink(run_log);
	unlink(runs_html);
	rmdir(ui_runs_dir);
	rmdir(ui_dir);
	rmdir(runs_dir);
	rmdir(base);
}

int main(void) {
	RUN(test_ci_app_routes_and_ws);
	return 0;
}
