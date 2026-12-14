/*
 * tests/test_app_framework.c - Unit tests for the one-line App Integration ABI & registry.
 */
#include "holywisp/app.h"

#include "test.h"

#include <stdlib.h>
#include <string.h>

typedef struct mock_holt_state {
	int reloads;
	char arg[64];
} mock_holt_state;

static void *mock_holt_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	(void)err;
	(void)err_cap;
	mock_holt_state *st = calloc(1, sizeof(*st));
	if (!st) return NULL;
	if (host && host->arg) snprintf(st->arg, sizeof(st->arg), "%s", host->arg);
	return st;
}

static int mock_holt_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	mock_holt_state *st = state;
	if (strcmp(req->path, "/_holt/health") == 0) {
		char json[128];
		snprintf(json, sizeof(json), "{\"ok\":true,\"ip\":\"%s\",\"reloads\":%d}", req->client_ip ? req->client_ip : "",
		         st->reloads);
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}
	return 0;
}

static int mock_holt_allow_domain(void *state, const char *domain) {
	(void)state;
	return strcmp(domain, "custom.example.org") == 0 ? 1 : 0;
}

static int mock_holt_reload(void *state, char *err, size_t err_cap) {
	(void)err;
	(void)err_cap;
	mock_holt_state *st = state;
	st->reloads++;
	return 0;
}

static void mock_holt_destroy(void *state) {
	free(state);
}

static const hw_app_module k_mock_holt = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "holt",
    .default_mounts = {"/_holt/", "/ask", "/room/"},
    .default_mount_count = 3,
    .init = mock_holt_init,
    .on_http = mock_holt_http,
    .on_ws = NULL,
    .allow_domain = mock_holt_allow_domain,
    .on_reload = mock_holt_reload,
    .destroy = mock_holt_destroy,
};

static void test_app_register_and_dispatch(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");

	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "default";

	char err[256] = "";
	CHECK(hw_app_registry_register(reg, &k_mock_holt, &host, err, sizeof(err)) == 0, "register holt: %s", err);
	CHECK_EQ(hw_app_registry_count(reg), 1u);

	// Duplicate registration must fail.
	CHECK(hw_app_registry_register(reg, &k_mock_holt, &host, err, sizeof(err)) != 0, "duplicate rejected");

	// Matched mount dispatches to Holt.
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/_holt/health";
	req.client_ip = "203.0.113.42";

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"ip\":\"203.0.113.42\"") != NULL, "verified ip passed");
	hw_app_http_resp_free(&resp);

	// Unmatched path passes through (0).
	req.path = "/index.html";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 0);
	hw_app_http_resp_free(&resp);

	// Domain approval hook.
	CHECK_EQ(hw_app_registry_allow_domain(reg, "custom.example.org"), 1);
	CHECK_EQ(hw_app_registry_allow_domain(reg, "evil.example.org"), 0);

	// Live reload hook.
	CHECK_EQ(hw_app_registry_reload_all(reg, err, sizeof(err)), 0);
	req.path = "/_holt/health";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK(strstr((const char *)resp.body, "\"reloads\":1") != NULL, "reloaded");
	hw_app_http_resp_free(&resp);

	// Traversal name in load_so must be rejected.
	CHECK(hw_app_registry_load_so(reg, "/tmp", "../evil", &host, err, sizeof(err)) != 0, "traversal rejected");

	hw_app_registry_free(reg);
}

int main(void) {
	RUN(test_app_register_and_dispatch);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
