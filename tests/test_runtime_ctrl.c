/*
 * tests/test_runtime_ctrl.c - Tests for unified hw_hosts table, runtime.json manifest,
 * and Bearer-authenticated /_hw/ local control API.
 */
#include "holywisp/hosts.h"
#include "holywisp/server.h"

#include "server/runtime_ctrl.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

static void test_hosts_precedence_and_json(void) {
	hw_hosts *h = hw_hosts_new();
	CHECK(h != NULL, "hosts alloc");

	// Precedence: vibeos > holywisp > os.
	CHECK_EQ(hw_hosts_upsert(h, "app.local", "127.0.0.10", HW_HOST_SRC_OS), 0);
	char ip[64];
	CHECK_EQ(hw_hosts_lookup(h, "APP.LOCAL.", ip), 1);
	CHECK_STR(ip, "127.0.0.10");

	CHECK_EQ(hw_hosts_upsert(h, "app.local", "127.0.0.20", HW_HOST_SRC_HOLYWISP), 0);
	CHECK_EQ(hw_hosts_lookup(h, "app.local", ip), 1);
	CHECK_STR(ip, "127.0.0.20");

	CHECK_EQ(hw_hosts_upsert(h, "app.local", "127.0.0.30", HW_HOST_SRC_VIBEOS), 0);
	CHECK_EQ(hw_hosts_lookup(h, "app.local", ip), 1);
	CHECK_STR(ip, "127.0.0.30");

	// Invalid host / IP rejected.
	CHECK(hw_hosts_upsert(h, "bad host\r\n", "127.0.0.1", HW_HOST_SRC_HOLYWISP) != 0, "reject bad host");
	CHECK(hw_hosts_upsert(h, "ok.local", "not-an-ip", HW_HOST_SRC_HOLYWISP) != 0, "reject bad ip");

	size_t jlen = 0;
	char *json = hw_hosts_to_json(h, &jlen);
	CHECK(json != NULL && jlen > 0, "json serialized");
	CHECK(strstr(json, "\"source\":\"vibeos\"") != NULL, "vibeos source in json");
	CHECK(strstr(json, "\"version\":") != NULL, "version in json");
	free(json);

	// Removing dynamic/vibeos falls back to os entry.
	CHECK_EQ(hw_hosts_remove(h, "app.local"), 1);
	CHECK_EQ(hw_hosts_lookup(h, "app.local", ip), 1);
	CHECK_STR(ip, "127.0.0.10");

	hw_hosts_free(h);
}

static void test_runtime_manifest_and_control_api(void) {
	char mpath[256];
	snprintf(mpath, sizeof(mpath), "/tmp/holywisp-test-runtime-%lld.json", (long long)getpid());
	unlink(mpath);

	hw_runtime_ctrl_cfg cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.http_port = 6123;
	cfg.wt_port = 6124;
	cfg.has_vlan = 1;
	cfg.has_thttp = 1;
	cfg.manifest_override = mpath;

	hw_runtime_ctrl *rc = hw_runtime_ctrl_new(&cfg);
	CHECK(rc != NULL, "runtime_ctrl_new");
	CHECK_STR(hw_runtime_ctrl_manifest_path(rc), mpath);
	const char *tok = hw_runtime_ctrl_auth_token(rc);
	CHECK_EQ(strlen(tok), 64u);

	// Verify runtime.json exists and matches v:1 schema.
	FILE *f = fopen(mpath, "r");
	CHECK(f != NULL, "manifest file exists");
	char mbuf[2048];
	size_t mn = fread(mbuf, 1, sizeof(mbuf) - 1, f);
	mbuf[mn] = '\0';
	fclose(f);
	CHECK(strstr(mbuf, "\"v\":1") != NULL, "manifest v:1");
	CHECK(strstr(mbuf, "\"ws_url\":\"ws://127.0.0.1:6123/\"") != NULL, "manifest ws_url");
	CHECK(strstr(mbuf, "\"control_url\":\"http://127.0.0.1:6123/_hw/\"") != NULL, "manifest control_url");
	CHECK(strstr(mbuf, tok) != NULL, "manifest auth_token");

	// Unauthorized request gets 401.
	hw_http_request req;
	memset(&req, 0, sizeof(req));
	snprintf(req.method, sizeof(req.method), "GET");
	snprintf(req.path, sizeof(req.path), "/_hw/info");
	int st = 0;
	char *out = NULL;
	size_t olen = 0;
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, NULL, 0, &st, &out, &olen), 1);
	CHECK_EQ(st, 401);
	free(out);

	// Authorized GET /_hw/info returns 200.
	snprintf(req.headers[0].name, sizeof(req.headers[0].name), "Authorization");
	snprintf(req.headers[0].value, sizeof(req.headers[0].value), "Bearer %s", tok);
	req.header_count = 1;
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, NULL, 0, &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	CHECK(strstr(out, "\"hosts-v1\"") != NULL, "capabilities includes hosts-v1");
	free(out);

	// POST /_hw/hosts + GET /_hw/hosts + DELETE /_hw/hosts/<host>.
	snprintf(req.method, sizeof(req.method), "POST");
	snprintf(req.path, sizeof(req.path), "/_hw/hosts");
	const char *hbody = "{\"host\":\"demo.vibe.local\",\"ip\":\"127.0.0.42\",\"source\":\"vibeos\"}";
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, (const uint8_t *)hbody, strlen(hbody), &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	free(out);

	snprintf(req.method, sizeof(req.method), "GET");
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, NULL, 0, &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	CHECK(strstr(out, "\"demo.vibe.local\"") != NULL, "host present in GET /_hw/hosts");
	free(out);

	snprintf(req.method, sizeof(req.method), "DELETE");
	snprintf(req.path, sizeof(req.path), "/_hw/hosts/demo.vibe.local");
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, NULL, 0, &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	free(out);

	// POST /_hw/listeners + GET /_hw/listeners + DELETE /_hw/listeners/tcp/3000.
	snprintf(req.method, sizeof(req.method), "POST");
	snprintf(req.path, sizeof(req.path), "/_hw/listeners");
	const char *lbody =
	    "{\"bind\":\"127.0.0.1\",\"port\":3000,\"proto\":\"tcp\",\"owner\":\"vibeos\",\"hostname\":\"app.vibe.local\"}";
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, (const uint8_t *)lbody, strlen(lbody), &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	free(out);

	snprintf(req.method, sizeof(req.method), "GET");
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, NULL, 0, &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	CHECK(strstr(out, "\"port\":3000") != NULL && strstr(out, "\"owner\":\"vibeos\"") != NULL, "listener listed");
	free(out);

	snprintf(req.method, sizeof(req.method), "DELETE");
	snprintf(req.path, sizeof(req.path), "/_hw/listeners/tcp/3000");
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, NULL, 0, &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	free(out);

	// Freeing runtime_ctrl unlinks runtime.json cleanly.
	hw_runtime_ctrl_free(rc);
	struct stat sb;
	CHECK(stat(mpath, &sb) != 0, "manifest unlinked on shutdown");
}

int main(void) {
	RUN(test_hosts_precedence_and_json);
	RUN(test_runtime_manifest_and_control_api);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
