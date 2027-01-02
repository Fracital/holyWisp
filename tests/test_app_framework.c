/*
 * tests/test_app_framework.c - Unit tests for the one-line App Integration ABI & registry.
 */
#include "holywisp/app.h"
#include "holywisp/sha256.h"

#include "../src/server/app_pools.h"
#include "../src/server/app_registry.h"
#include "../src/server/edge_dispatch.h"
#include "../src/server/internal.h"
#include "../src/server/nginx_conf.h"
#include "../src/server/site.h"
#include "test.h"

#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>

typedef struct mock_holt_state {
	int reloads;
	char arg[64];
} mock_holt_state;

static void *mock_holt_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	mock_holt_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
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
	if (err && err_cap) err[0] = '\0';
	mock_holt_state *st = state;
	st->reloads++;
	return 0;
}

static void mock_holt_destroy(void *state) {
	free(state);
}

static const hw_app_module K_MOCK_HOLT = {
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
	CHECK(hw_app_registry_register(reg, &K_MOCK_HOLT, &host, err, sizeof(err)) == 0, "register holt: %s", err);
	CHECK_EQ(hw_app_registry_count(reg), 1u);

	// Duplicate registration must fail.
	CHECK(hw_app_registry_register(reg, &K_MOCK_HOLT, &host, err, sizeof(err)) != 0, "duplicate rejected");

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

static void test_powermouse_builtin_module(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "wss://wisp.baby/";

	char err[256] = "";
	CHECK_EQ(hw_app_registry_register(reg, hw_app_powermouse_v1(), &host, err, sizeof(err)), 0);

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/config.js";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "BROWSER_CONFIG") != NULL, "config.js body");
	CHECK(strstr((const char *)resp.body, "wss://wisp.baby/") != NULL, "relay url injected");
	hw_app_http_resp_free(&resp);

	req.path = "/api/status";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK(strstr((const char *)resp.body, "holywisp-c11") != NULL, "status engine");
	hw_app_http_resp_free(&resp);

	req.path = "/api/tor";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK(strstr((const char *)resp.body, "\"state\":\"client\"") != NULL, "tor state");
	hw_app_http_resp_free(&resp);

	req.path = "/api/commits";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK(strstr((const char *)resp.body, "\"commits\":[]") != NULL, "empty commits fallback");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
}

static int test_eg_has_pow(const char *ray_id, const char *nonce, uint64_t counter, int difficulty) {
	char msg[128];
	int n = snprintf(msg, sizeof(msg), "%s:%s:%llu", ray_id, nonce, (unsigned long long)counter);
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(msg, (size_t)n, digest);
	int full = difficulty / 8;
	int rem = difficulty % 8;
	for (int i = 0; i < full; i++) {
		if (digest[i] != 0) return 0;
	}
	if (rem > 0) {
		uint8_t mask = (uint8_t)(0xffu << (8 - rem));
		if ((digest[full] & mask) != 0) return 0;
	}
	return 1;
}

static void test_estrogen_gate_builtin_module(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "0123456789abcdef0123456789abcdef";

	char err[256] = "";
	CHECK_EQ(hw_app_registry_register(reg, hw_app_estrogen_gate_v1(), &host, err, sizeof(err)), 0);

	// 1. Exempt path passes through.
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/health";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 0);
	hw_app_http_resp_free(&resp);

	// 2. Blocked bot UA gets 403 Access denied.
	const hw_app_header bot_hdrs[] = {{"User-Agent", "curl/8.5.0"}};
	req.path = "/";
	req.headers = bot_hdrs;
	req.header_count = 1;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 403);
	CHECK(strstr((const char *)resp.body, "Access denied") != NULL, "bot denied");
	hw_app_http_resp_free(&resp);

	// 3. Normal browser UA receives signed PoW challenge.
	const char *ua_str = "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15";
	const hw_app_header ua_hdrs[] = {{"User-Agent", ua_str}};
	req.headers = ua_hdrs;
	req.header_count = 1;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 403);
	const char *chal = strstr((const char *)resp.body, "window.__EG_CHAL=");
	CHECK(chal != NULL, "challenge script emitted");

	char ray_id[32] = "", nonce[32] = "", sig[128] = "";
	int difficulty = 0;
	long long issued_at = 0, expires_at = 0;
	// Fixed test challenge fixture emitted by estrogen_gate; return value is asserted == 6.
	int parsed = sscanf( // NOLINT(bugprone-unchecked-string-to-number-conversion)
	    chal,
	    "window.__EG_CHAL={rayId:\"%31[^\"]\",nonce:\"%31[^\"]\",difficulty:%d,"
	    "issuedAt:%lld,expiresAt:%lld,signature:\"%127[^\"]\"",
	    ray_id, nonce, &difficulty, &issued_at, &expires_at, sig);
	CHECK_EQ(parsed, 6);
	hw_app_http_resp_free(&resp);

	// 4. Solve PoW and POST /__estrogen_fw/verify -> 200 + Set-Cookie.
	uint64_t counter = 0;
	while (!test_eg_has_pow(ray_id, nonce, counter, difficulty)) {
		counter++;
	}
	char vbody[512];
	int vlen = snprintf(vbody, sizeof(vbody),
	                    "{\"rayId\":\"%s\",\"nonce\":\"%s\",\"counter\":%llu,\"difficulty\":%d,"
	                    "\"issuedAt\":%lld,\"expiresAt\":%lld,\"signature\":\"%s\","
	                    "\"verdict\":\"human\",\"score\":5,\"trusted\":true}",
	                    ray_id, nonce, (unsigned long long)counter, difficulty, issued_at, expires_at, sig);
	req.method = "POST";
	req.path = "/__estrogen_fw/verify";
	req.body = (const uint8_t *)vbody;
	req.body_len = (size_t)vlen;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"ok\":true") != NULL, "verify ok");

	char cookie_val[512] = "";
	for (size_t i = 0; i < resp.extra_header_count; i++) {
		if (strncmp(resp.extra_headers[i], "Set-Cookie: ", 12) == 0) {
			const char *p = resp.extra_headers[i] + 12;
			const char *semi = strchr(p, ';');
			size_t clen = semi ? (size_t)(semi - p) : strlen(p);
			if (clen < sizeof(cookie_val)) {
				memcpy(cookie_val, p, clen);
				cookie_val[clen] = '\0';
			}
		}
	}
	CHECK(strncmp(cookie_val, "__estrogen_fw=", 14) == 0, "clearance cookie issued");
	hw_app_http_resp_free(&resp);

	// 5. Replaying the same nonce is rejected with 403.
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 403);
	CHECK(strstr((const char *)resp.body, "replayed") != NULL, "replay rejected");
	hw_app_http_resp_free(&resp);

	// 6. Valid clearance cookie with matching UA passes through (0).
	const hw_app_header auth_hdrs[] = {{"User-Agent", ua_str}, {"Cookie", cookie_val}};
	req.method = "GET";
	req.path = "/";
	req.body = NULL;
	req.body_len = 0;
	req.headers = auth_hdrs;
	req.header_count = 2;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 0);
	hw_app_http_resp_free(&resp);

	// 7. Same cookie with mismatched UA is rejected (403).
	const hw_app_header bad_hdrs[] = {{"User-Agent", "Mozilla/5.0 (Different Browser)"}, {"Cookie", cookie_val}};
	req.headers = bad_hdrs;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
}

static void test_wispbaby_builtin_module(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "edge-iad";

	char err[256] = "";
	CHECK_EQ(hw_app_registry_register(reg, hw_app_wispbaby_v1(), &host, err, sizeof(err)), 0);

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.client_ip = "203.0.113.99";

	hw_app_http_resp resp;
	req.path = "/where";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"site\":\"edge-iad\"") != NULL, "where site");
	hw_app_http_resp_free(&resp);

	req.path = "/speedtest/ping";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 204);
	hw_app_http_resp_free(&resp);

	req.path = "/speedtest/down";
	req.query = "bytes=4096";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, 4096u);
	hw_app_http_resp_free(&resp);

	const uint8_t up_buf[512] = {0};
	req.method = "POST";
	req.path = "/speedtest/up";
	req.query = NULL;
	req.body = up_buf;
	req.body_len = sizeof(up_buf);
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"bytes\":512") != NULL, "upload bytes");
	hw_app_http_resp_free(&resp);

	req.method = "GET";
	req.path = "/you";
	req.body = NULL;
	req.body_len = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"ip\":\"203.0.113.99\"") != NULL, "you ip");
	CHECK(strstr((const char *)resp.body, "\"bytes\":4608") != NULL, "you day bytes accumulated");
	hw_app_http_resp_free(&resp);

	req.path = "/live";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"speedtestBytes\":4608") != NULL, "live speedtest bytes");
	hw_app_http_resp_free(&resp);

	req.path = "/stats.json";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"speedtestBytesDown\":4096") != NULL, "stats down");
	CHECK(strstr((const char *)resp.body, "\"speedtestBytesUp\":512") != NULL, "stats up");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
}

typedef struct mock_wb_redis {
	const char *live_key;
	const char *live_val;
	const char *hist_key;
	const char *hist_val;
	_Atomic int live_calls;
	_Atomic int hist_calls;
} mock_wb_redis;

static int mock_wb_redis_get(void *impl, const char *key, char **val_out, size_t *len_out) {
	mock_wb_redis *m = impl;
	*val_out = NULL;
	*len_out = 0;
	const char *val = NULL;
	if (m->live_key && strcmp(key, m->live_key) == 0) {
		atomic_fetch_add(&m->live_calls, 1);
		val = m->live_val;
	} else if (m->hist_key && strcmp(key, m->hist_key) == 0) {
		atomic_fetch_add(&m->hist_calls, 1);
		val = m->hist_val;
	}
	if (!val) return 0;
	size_t n = strlen(val);
	char *cp = calloc(n + 1, 1);
	if (!cp) return -1;
	memcpy(cp, val, n + 1);
	*val_out = cp;
	*len_out = n;
	return 1;
}

typedef struct mock_wb_clock {
	_Atomic int64_t sec;
} mock_wb_clock;

static int64_t mock_wb_wall_sec(void *ud) {
	mock_wb_clock *c = ud;
	return atomic_load(&c->sec);
}

static void test_wispbaby_redis_history_and_snapshot(void) {
	// 1. Redis mock returning 1 for wispbaby:live and wispbaby:history is served from cache.
	mock_wb_redis mrd;
	memset(&mrd, 0, sizeof(mrd));
	mrd.live_key = "wispbaby:live";
	mrd.live_val = "{\"v\":1,\"ts\":1700000000000,\"now\":{\"downBps\":123456,\"upBps\":65432}}";
	mrd.hist_key = "wispbaby:history";
	mrd.hist_val =
	    "{\"v\":1,\"ts\":1700000000000,\"m10\":{\"step\":2000,\"t0\":1700000000000,\"sites\":{\"mia\":[999]}}}";

	hw_app_redis_ops rd_ops;
	memset(&rd_ops, 0, sizeof(rd_ops));
	rd_ops.get = mock_wb_redis_get;

	hw_app_redis rd;
	memset(&rd, 0, sizeof(rd));
	rd.impl = &mrd;
	rd.ops = &rd_ops;

	mock_wb_clock clk;
	atomic_init(&clk.sec, 1700000000LL);

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "mia";
	host.redis = &rd;
	host.wall_sec = mock_wb_wall_sec;
	host.clock_ud = &clk;

	char err[256] = "";
	CHECK_EQ(hw_app_registry_register(reg, hw_app_wispbaby_v1(), &host, err, sizeof(err)), 0);

	// Wait briefly for the background thread's initial Redis cache warm.
	struct timespec nap = {.tv_sec = 0, .tv_nsec = 2000000L};
	for (int i = 0; i < 250; i++) {
		if (atomic_load(&mrd.live_calls) > 0 && atomic_load(&mrd.hist_calls) > 0) break;
		nanosleep(&nap, NULL);
	}
	CHECK(atomic_load(&mrd.live_calls) > 0, "background thread fetched wispbaby:live");
	CHECK(atomic_load(&mrd.hist_calls) > 0, "background thread fetched wispbaby:history");

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.client_ip = "203.0.113.10";

	hw_app_http_resp resp;
	req.path = "/live";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"stale\":false") != NULL, "live fresh from redis");
	CHECK(strstr((const char *)resp.body, "\"downBps\":123456") != NULL, "live payload from redis");
	hw_app_http_resp_free(&resp);

	req.path = "/live/history";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"sites\":{\"mia\":[999]}") != NULL, "history payload from redis");
	hw_app_http_resp_free(&resp);

	// Advance clock past 10s staleness threshold: cached blob stays served with stale=true.
	atomic_store(&clk.sec, 1700000015LL);
	req.path = "/live";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"stale\":true") != NULL, "live marks stale after 10s");
	CHECK(strstr((const char *)resp.body, "\"downBps\":123456") != NULL, "stale live keeps cached payload");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);

	// 2. Local /live/history (m10, h24, d7) and snapshot persistence across destroy + init.
	char snap_path[128];
	snprintf(snap_path, sizeof(snap_path), "/tmp/test_wispbaby_snap_%ld.bin", (long)getpid());
	(void)remove(snap_path);
	CHECK_EQ(setenv("WISPBABY_STATE_FILE", snap_path, 1), 0);

	atomic_store(&clk.sec, 1700000100LL);
	reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc 2");
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "edge-iad";
	host.wall_sec = mock_wb_wall_sec;
	host.clock_ud = &clk;
	CHECK_EQ(hw_app_registry_register(reg, hw_app_wispbaby_v1(), &host, err, sizeof(err)), 0);

	req.method = "GET";
	req.path = "/speedtest/down";
	req.query = "bytes=8192";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	const uint8_t up_buf[1024] = {0};
	req.method = "POST";
	req.path = "/speedtest/up";
	req.query = NULL;
	req.body = up_buf;
	req.body_len = sizeof(up_buf);
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	req.method = "GET";
	req.path = "/live/history";
	req.body = NULL;
	req.body_len = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"m10\":{\"step\":2000,") != NULL, "history has m10 block");
	CHECK(strstr((const char *)resp.body, "\"h24\":{\"step\":300000,") != NULL, "history has h24 block");
	CHECK(strstr((const char *)resp.body, "\"d7\":{\"step\":3600000,") != NULL, "history has d7 block");
	CHECK(strstr((const char *)resp.body, "\"domainLabels\":[{\"key\":\"wispbaby\",\"label\":\"wisp.baby\"") != NULL,
	      "history has canonical domainLabels");
	CHECK(strstr((const char *)resp.body, "{\"key\":\"other\",\"label\":\"Other\"}]") != NULL,
	      "history has other domainLabel last");
	hw_app_http_resp_free(&resp);

	// Destroy flushes pending sample and writes snapshot atomically.
	hw_app_registry_free(reg);

	// Re-init from the saved snapshot and verify both totals and m10 sample survived.
	reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc 3");
	CHECK_EQ(hw_app_registry_register(reg, hw_app_wispbaby_v1(), &host, err, sizeof(err)), 0);

	req.path = "/live";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"speedtestBytes\":9216") != NULL, "snapshot preserved speedtestBytes");
	hw_app_http_resp_free(&resp);

	req.path = "/live/history";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"edge-iad\":[36864]") != NULL, "snapshot preserved m10 sample");
	const char *h24_sec = strstr((const char *)resp.body, "\"h24\":");
	const char *d7_sec = strstr((const char *)resp.body, "\"d7\":");
	CHECK(h24_sec != NULL && strstr(h24_sec, "\"edge-iad\":[36864]") != NULL, "h24 emits partial accumulator sample");
	CHECK(d7_sec != NULL && strstr(d7_sec, "\"edge-iad\":[36864]") != NULL, "d7 emits partial accumulator sample");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);

	// 3. Split-brain snapshot load picks whichever of state_file / fallback has newer saved_ms.
	char fallback_path[128];
	snprintf(fallback_path, sizeof(fallback_path), "/tmp/test_wispbaby_fb_%ld.bin", (long)getpid());
	(void)remove(fallback_path);
	CHECK(rename(snap_path, fallback_path) == 0, "move fresh snapshot to fallback path");

	// Seed an older snapshot at snap_path (t = 1700000050, speedtestBytes = 0).
	atomic_store(&clk.sec, 1700000050LL);
	CHECK_EQ(setenv("WISPBABY_STATE_FILE", snap_path, 1), 0);
	unsetenv("WISPBABY_FALLBACK_STATE_FILE");
	reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc older");
	CHECK_EQ(hw_app_registry_register(reg, hw_app_wispbaby_v1(), &host, err, sizeof(err)), 0);
	hw_app_registry_free(reg);

	// Now expose both snap_path (older) and fallback_path (newer); fallback must win.
	atomic_store(&clk.sec, 1700000105LL);
	CHECK_EQ(setenv("WISPBABY_FALLBACK_STATE_FILE", fallback_path, 1), 0);
	reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc split-brain");
	CHECK_EQ(hw_app_registry_register(reg, hw_app_wispbaby_v1(), &host, err, sizeof(err)), 0);
	req.path = "/live";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"speedtestBytes\":9216") != NULL,
	      "split-brain picked newer fallback snapshot");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	unsetenv("WISPBABY_FALLBACK_STATE_FILE");
	unsetenv("WISPBABY_STATE_FILE");
	(void)remove(snap_path);
	(void)remove(fallback_path);
}

static void test_stomp_and_holyunblocker_modules(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[256] = "";
	CHECK_EQ(hw_app_registry_register(reg, hw_app_stomp_v1(), &host, err, sizeof(err)), 0);
	CHECK_EQ(hw_app_registry_register(reg, hw_app_holyunblocker_v1(), &host, err, sizeof(err)), 0);

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	const char *payload = "console.log('held');";
	const hw_app_header ct_hdr[] = {{"Content-Type", "text/javascript"}};
	req.method = "POST";
	req.path = "/stomp/sync-relay/held/abc12345";
	req.headers = ct_hdr;
	req.header_count = 1;
	req.body = (const uint8_t *)payload;
	req.body_len = strlen(payload);
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 204);
	hw_app_http_resp_free(&resp);

	// Duplicate POST to same token returns 409 Conflict (exact demo/syncRelay.js parity).
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 409);
	hw_app_http_resp_free(&resp);

	req.method = "GET";
	req.body = NULL;
	req.body_len = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_STR(resp.content_type, "text/javascript");
	int saw_nosniff = 0;
	for (size_t i = 0; i < resp.extra_header_count; i++) {
		if (strcmp(resp.extra_headers[i], "X-Content-Type-Options: nosniff") == 0) saw_nosniff = 1;
	}
	CHECK(saw_nosniff == 1, "stomp held emits X-Content-Type-Options: nosniff");
	CHECK(strstr((const char *)resp.body, "console.log('held');") != NULL, "stomp held read back");
	hw_app_http_resp_free(&resp);

	// Disallowed Content-Type (stored XSS vector like text/html) is downgraded to application/octet-stream.
	const char *xss_payload = "<script>alert(1)</script>";
	const hw_app_header xss_hdr[] = {{"Content-Type", "text/html; charset=utf-8"}};
	req.method = "POST";
	req.path = "/stomp/sync-relay/held/xss12345";
	req.headers = xss_hdr;
	req.header_count = 1;
	req.body = (const uint8_t *)xss_payload;
	req.body_len = strlen(xss_payload);
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 204);
	hw_app_http_resp_free(&resp);

	req.method = "GET";
	req.headers = NULL;
	req.header_count = 0;
	req.body = NULL;
	req.body_len = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_STR(resp.content_type, "application/octet-stream");
	saw_nosniff = 0;
	for (size_t i = 0; i < resp.extra_header_count; i++) {
		if (strcmp(resp.extra_headers[i], "X-Content-Type-Options: nosniff") == 0) saw_nosniff = 1;
	}
	CHECK(saw_nosniff == 1, "stomp held xss response emits nosniff");
	hw_app_http_resp_free(&resp);

	// Allowlisted type with parameters (text/javascript; charset=utf-8) is normalized to canonical type.
	const hw_app_header param_hdr[] = {{"Content-Type", "application/javascript; charset=utf-8"}};
	req.method = "POST";
	req.path = "/stomp/sync-relay/held/js123456";
	req.headers = param_hdr;
	req.header_count = 1;
	req.body = (const uint8_t *)payload;
	req.body_len = strlen(payload);
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 204);
	hw_app_http_resp_free(&resp);

	req.method = "GET";
	req.headers = NULL;
	req.header_count = 0;
	req.body = NULL;
	req.body_len = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_STR(resp.content_type, "application/javascript");
	hw_app_http_resp_free(&resp);

	// Invalid token returns 404.
	req.path = "/stomp/sync-relay/held/bad!";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	req.path = "/api/config";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"transport\":\"holywisp\"") != NULL, "holyunblocker config");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
}

static int mock_ws_handler(void *state, hw_app_ws_conn *conn, const hw_app_ws_frame *frame) {
	(void)state;
	(void)conn;
	(void)frame;
	return 1;
}

static const hw_app_module K_MOCK_WS = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "mockws",
    .default_mounts = {"/room/", "/_holt/api/rt"},
    .default_mount_count = 2,
    .init = mock_holt_init,
    .on_http = NULL,
    .on_ws = mock_ws_handler,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = mock_holt_destroy,
};

static void test_app_redteam_and_abi_hardening(void) {
	// 1. Inline 512B small-buffer optimization and heap promotion.
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_http_resp_set_json(&resp, 200, "{\"ok\":true}"), 0);
	CHECK(resp.body == resp.inline_body, "small response uses inline buffer");
	CHECK_EQ(resp.body_len, 11u);
	hw_app_http_resp_free(&resp);

	char big[1024];
	memset(big, 'A', sizeof(big));
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_http_resp_set_body(&resp, big, sizeof(big)), 0);
	CHECK(resp.body != resp.inline_body, "large response promotes to heap");
	CHECK_EQ(resp.body_len, sizeof(big));
	hw_app_http_resp_free(&resp);

	// 2. Path normalization rejects '..' escape and collapses '//'.
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[256] = "";
	CHECK_EQ(hw_app_registry_register(reg, &K_MOCK_HOLT, &host, err, sizeof(err)), 0);
	CHECK_EQ(hw_app_registry_register(reg, &K_MOCK_WS, &host, err, sizeof(err)), 0);

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/_holt/../etc/passwd";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 0);
	hw_app_http_resp_free(&resp);

	// 3. WS mount matching (with traversal blocked).
	CHECK_EQ(hw_app_registry_has_ws_mount(reg, "/room/lobby1"), 1);
	CHECK_EQ(hw_app_registry_has_ws_mount(reg, "//room//lobby1"), 1);
	CHECK_EQ(hw_app_registry_has_ws_mount(reg, "/room/../index.html"), 0);
	CHECK_EQ(hw_app_registry_has_ws_mount(reg, "/_holt/health"), 0);
	CHECK_EQ(hw_app_registry_has_ws_mount(reg, "/wisp/"), 0);

	hw_app_registry_free(reg);

	// 4. holyunblocker JSON-escapes quotes and backslashes in wisp_url.
	reg = hw_app_registry_new();
	host.arg = "wss://evil.example/\"quoted\\path";
	CHECK_EQ(hw_app_registry_register(reg, hw_app_holyunblocker_v1(), &host, err, sizeof(err)), 0);
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/api/config";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK(strstr((const char *)resp.body, "\\\"quoted\\\\path") != NULL, "wisp_url JSON-escaped");
	hw_app_http_resp_free(&resp);
	hw_app_registry_free(reg);

	// 5. Shared Redis / Postgres adapter creation and teardown (clean under ASan).
	hw_app_redis *rd = hw_app_redis_adapter_new("redis://127.0.0.1:6379/0");
	CHECK(rd != NULL, "redis adapter created");
	CHECK(rd->ops != NULL && rd->ops->hmget != NULL && rd->ops->get != NULL, "redis ops populated");
	hw_app_redis_adapter_free(rd);
	CHECK(hw_app_redis_adapter_new("") == NULL, "empty redis url rejected");

	hw_app_pg_pool *pg = hw_app_pg_pool_new("postgres://127.0.0.1:5432/test", 4);
	// pg may be NULL if libpq.so.5 is not installed on the test host; free handles NULL safely.
	hw_app_pg_pool_free(pg);

	// 6. Module health JSON serialization.
	reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc for health json");
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	CHECK_EQ(hw_app_registry_register(reg, &K_MOCK_HOLT, &host, err, sizeof(err)), 0);
	char hjson[2048];
	int hlen = hw_app_registry_health_json(reg, hjson, sizeof(hjson));
	CHECK(hlen > 0, "health json serialized");
	CHECK(strstr(hjson, "\"name\":\"holt\"") != NULL, "health json contains holt");
	CHECK(strstr(hjson, "\"health_status\":\"healthy\"") != NULL, "health json contains healthy status");
	CHECK(strstr(hjson, "\"/_holt/\"") != NULL, "health json lists mounts");
	hw_app_registry_free(reg);
}

static void test_wispbaby_live_relay_and_domains(void) {
	// 1. Verify host classification across all 6 canonical buckets.
	CHECK_EQ(hw_wb_classify_host(NULL, "wisp.baby"), HW_WBDOM_WISPBABY);
	CHECK_EQ(hw_wb_classify_host(NULL, "mia.wisp.baby:443"), HW_WBDOM_WISPBABY);
	CHECK_EQ(hw_wb_classify_host(NULL, "stomp.fracit.al"), HW_WBDOM_STOMP);
	CHECK_EQ(hw_wb_classify_host(NULL, "fracit.al"), HW_WBDOM_FRACITAL);
	CHECK_EQ(hw_wb_classify_host(NULL, "abstract.lol"), HW_WBDOM_ABSTRACT);
	CHECK_EQ(hw_wb_classify_host(NULL, "holyunb.locker"), HW_WBDOM_HOLYUNB);
	CHECK_EQ(hw_wb_classify_host(NULL, "custom-byod.example"), HW_WBDOM_OTHER);

	// 2. Bind a real hw_server and verify live per-worker / per-domain sampling.
	char snap_path[128];
	snprintf(snap_path, sizeof(snap_path), "/tmp/hw_wb_live_%d.bin", (int)getpid());
	(void)remove(snap_path);
	setenv("WISPBABY_STATE_FILE", snap_path, 1);

	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	hw_server *srv = hw_server_new(&cfg);
	CHECK(srv != NULL, "hw_server_new for wispbaby live stats");

	mock_wb_clock clk;
	atomic_init(&clk.sec, 1796800000LL);

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry alloc");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "mia";
	host.wall_sec = mock_wb_wall_sec;
	host.clock_ud = &clk;
	char err[256] = "";
	CHECK_EQ(hw_app_registry_register(reg, hw_app_wispbaby_v1(), &host, err, sizeof(err)), 0);

	// Simulate real worker relay traffic across Fracital and STomp.
	hw_worker *w = &srv->workers[0];
	HW_WSTAT_ADD(w->bytes_out, 100000);
	HW_WSTAT_ADD(w->bytes_in, 25000);
	HW_WSTAT_ADD(w->st.wb_dom_bytes_out[HW_WBDOM_FRACITAL], 80000);
	HW_WSTAT_ADD(w->st.wb_dom_bytes_out[HW_WBDOM_STOMP], 20000);
	HW_WSTAT_ADD(w->st.wb_dom_bytes_in[HW_WBDOM_STOMP], 25000);
	HW_WSTAT_ADD(w->st.wb_dom_sessions_opened[HW_WBDOM_FRACITAL], 3);
	HW_WSTAT_ADD(w->st.wb_dom_sessions_closed[HW_WBDOM_FRACITAL], 1);
	HW_WSTAT_ADD(w->st.wb_dom_sessions_opened[HW_WBDOM_STOMP], 1);
	HW_WSTAT_ADD(w->st.streams_opened, 7);
	HW_WSTAT_ADD(w->st.streams_closed, 2);

	hw_wispbaby_record_client("198.51.100.42", 4096, 1);
	hw_wispbaby_record_byod_host("my-byod.example", 15);
	hw_wispbaby_sample_now(2000);

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/live";
	req.client_ip = "198.51.100.42";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	const char *body = (const char *)resp.body;
	// 100000 bytes / 2s = 400000 bps down, 25000 bytes / 2s = 100000 bps up.
	CHECK(strstr(body, "\"downBps\":400000,\"upBps\":100000,\"sessionsActive\":3,\"streamsActive\":5") != NULL,
	      "live now matches real worker counters");
	CHECK(strstr(body, "\"peak24h\":{\"bps\":500000,") != NULL, "live has peak24h");
	CHECK(strstr(body, "\"totals\":{\"h5\":{\"bytes\":125000,\"sessions\":4}") != NULL, "live has totals.h5");
	CHECK(strstr(body, "\"speedtest\":{\"h5\":0,\"d7\":0,\"d30\":0,\"all\":0}") != NULL, "live has speedtest windows");
	CHECK(strstr(body, "\"clients\":{\"today\":1,\"d30\":1,\"ipDays30\":1}") != NULL, "live has HLL clients");
	CHECK(strstr(body, "\"byodDomains\":1") != NULL, "live has byodDomains");
	CHECK(strstr(body,
	             "{\"key\":\"fracital\",\"label\":\"Fracital\",\"downBps\":320000,\"upBps\":0,\"sessionsActive\":2}") !=
	          NULL,
	      "live has fracital domain stats");
	CHECK(strstr(body,
	             "{\"key\":\"stomp\",\"label\":\"STomp\",\"downBps\":80000,\"upBps\":100000,\"sessionsActive\":1}") !=
	          NULL,
	      "live has stomp domain stats");
	CHECK(strstr(body, "\"domainTotals\":{") != NULL, "live has domainTotals");
	CHECK(strstr(body, "\"tail\":{\"step\":2000,") != NULL, "live has tail");
	CHECK(strstr(body, "\"fracital\":[320000]") != NULL, "live tail has fracital series");
	hw_app_http_resp_free(&resp);

	req.path = "/live/history";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"mia\":[500000]") != NULL, "history m10 has site bps");
	CHECK(strstr((const char *)resp.body, "\"stomp\":[180000]") != NULL, "history m10 has domain bps");
	hw_app_http_resp_free(&resp);

	req.path = "/you";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK(strstr((const char *)resp.body, "\"openSessions\":1") != NULL, "you reports openSessions=1");
	hw_app_http_resp_free(&resp);

	hw_wispbaby_record_client_close("198.51.100.42");
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK(strstr((const char *)resp.body, "\"openSessions\":0") != NULL, "you reports openSessions=0 after close");
	hw_app_http_resp_free(&resp);

	req.path = "/where";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK(strstr((const char *)resp.body, "\"speedPort\":80") != NULL, "where reports speedPort");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	hw_server_free(srv);
	unsetenv("WISPBABY_STATE_FILE");
	(void)remove(snap_path);
}

static void *pre101_ws_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	(void)host;
	(void)err;
	(void)err_cap;
	return (void *)1;
}

static int pre101_ws_on_ws(void *state, hw_app_ws_conn *conn, const hw_app_ws_frame *frame) {
	(void)state;
	if (frame->opcode == HW_APP_WS_OPEN) {
		if (strcmp(conn->path, "/ws-deny") == 0) {
			conn->close(conn, 4003, "unlicensed");
			return 1;
		}
		if (strcmp(conn->path, "/ws-unauth") == 0) {
			conn->close(conn, 4001, "invalid session");
			return 1;
		}
		if (strcmp(conn->path, "/ws-full") == 0) {
			conn->close(conn, 1013, "room full");
			return 1;
		}
		if (strcmp(conn->path, "/ws-custom") == 0) {
			conn->close(conn, 4999, "custom refusal");
			return 1;
		}
		if (strcmp(conn->path, "/ws-allow") == 0) {
			const char *hello = "{\"type\":\"hello\"}";
			conn->send(conn, HW_APP_WS_TEXT, (const uint8_t *)hello, strlen(hello));
			return 1;
		}
	}
	return 1;
}

static const hw_app_module K_PRE101_WS_APP = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "pre101-test",
    .default_mounts = {"/ws-deny", "/ws-unauth", "/ws-full", "/ws-custom", "/ws-allow"},
    .default_mount_count = 5,
    .init = pre101_ws_init,
    .on_http = NULL,
    .on_ws = pre101_ws_on_ws,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = NULL,
};

static ssize_t raw_ws_exchange(uint16_t port, const char *path, char *out, size_t out_cap, int expect_eof) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	struct timeval tv = {.tv_sec = 2, .tv_usec = 0};
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_port = htons(port);
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (connect(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
		close(fd);
		return -1;
	}
	char req[512];
	int n = snprintf(req, sizeof(req),
	                 "GET %s HTTP/1.1\r\n"
	                 "Host: ws.local\r\n"
	                 "Upgrade: websocket\r\n"
	                 "Connection: Upgrade\r\n"
	                 "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
	                 "Sec-WebSocket-Version: 13\r\n\r\n",
	                 path);
	if (send(fd, req, (size_t)n, 0) != n) {
		close(fd);
		return -1;
	}
	size_t total = 0;
	while (total + 1 < out_cap) {
		ssize_t r = recv(fd, out + total, out_cap - 1 - total, 0);
		if (r <= 0) break;
		total += (size_t)r;
		if (!expect_eof && memmem(out, total, "{\"type\":\"hello\"}", 16) != NULL) break;
	}
	out[total] = '\0';
	close(fd);
	return (ssize_t)total;
}

static void test_app_ws_pre101_refusal_and_accept(void) {
	char conf_path[128];
	snprintf(conf_path, sizeof(conf_path), "/tmp/hw_pre101_%d.conf", (int)getpid());
	FILE *fp = fopen(conf_path, "wb");
	CHECK(fp != NULL, "create temp site conf");
	if (fp) {
		fprintf(fp, "host = ws.local\nmode = static\nroot = /tmp\n");
		fclose(fp);
	}

	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	snprintf(cfg.site_configs[0], sizeof(cfg.site_configs[0]), "%s", conf_path);
	cfg.site_config_count = 1;

	hw_server *srv = hw_server_new(&cfg);
	CHECK(srv != NULL, "hw_server_new for pre-101 WS test");
	CHECK(srv->sites_cur != NULL && srv->sites_cur->count == 1, "site loaded");
	if (!srv->sites_cur->sites[0].apps) {
		srv->sites_cur->sites[0].apps = hw_app_registry_new();
	}
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = "";
	CHECK_EQ(hw_app_registry_register(srv->sites_cur->sites[0].apps, &K_PRE101_WS_APP, &host, err, sizeof(err)), 0);
	CHECK_EQ(hw_server_start(srv), 0);
	uint16_t port = hw_server_port(srv);

	char buf[2048];
	// 1. Denied on OPEN (4003) -> HTTP 403, Content-Length, Connection: close, ZERO 101 bytes, clean EOF.
	ssize_t n1 = raw_ws_exchange(port, "/ws-deny", buf, sizeof(buf), 1);
	CHECK(n1 > 0, "received 403 response");
	CHECK(strncmp(buf, "HTTP/1.1 403 Forbidden\r\n", 24) == 0, "starts with 403 Forbidden: %s", buf);
	CHECK(strstr(buf, "Content-Length:") != NULL, "has Content-Length");
	CHECK(strstr(buf, "Connection: close") != NULL, "has Connection: close");
	CHECK(strstr(buf, "101 Switching Protocols") == NULL, "zero 101 bytes on wire");
	CHECK(strstr(buf, "unlicensed") != NULL, "includes refusal reason");

	// 2. Denied on OPEN (4001) -> HTTP 401 Unauthorized, zero 101 bytes.
	ssize_t n2 = raw_ws_exchange(port, "/ws-unauth", buf, sizeof(buf), 1);
	CHECK(n2 > 0, "received 401 response");
	CHECK(strncmp(buf, "HTTP/1.1 401 Unauthorized\r\n", 27) == 0, "starts with 401 Unauthorized: %s", buf);
	CHECK(strstr(buf, "101 Switching Protocols") == NULL, "zero 101 bytes on 401");

	// 3. Denied on OPEN (1013) -> HTTP 503 Service Unavailable, zero 101 bytes.
	ssize_t n2b = raw_ws_exchange(port, "/ws-full", buf, sizeof(buf), 1);
	CHECK(n2b > 0, "received 503 response");
	CHECK(strncmp(buf, "HTTP/1.1 503 Service Unavailable\r\n", 34) == 0, "starts with 503 Service Unavailable: %s",
	      buf);
	CHECK(strstr(buf, "Content-Length:") != NULL, "503 has Content-Length");
	CHECK(strstr(buf, "Connection: close") != NULL, "503 has Connection: close");
	CHECK(strstr(buf, "101 Switching Protocols") == NULL, "zero 101 bytes on 503");

	// 4. Denied on OPEN with unmapped custom code (4999) -> default HTTP 403 Forbidden, zero 101 bytes.
	ssize_t n2c = raw_ws_exchange(port, "/ws-custom", buf, sizeof(buf), 1);
	CHECK(n2c > 0, "received default 403 response for unmapped 4999");
	CHECK(strncmp(buf, "HTTP/1.1 403 Forbidden\r\n", 24) == 0, "starts with 403 Forbidden for 4999: %s", buf);
	CHECK(strstr(buf, "Content-Length:") != NULL, "4999 has Content-Length");
	CHECK(strstr(buf, "Connection: close") != NULL, "4999 has Connection: close");
	CHECK(strstr(buf, "101 Switching Protocols") == NULL, "zero 101 bytes on 4999");

	// 5. Accepted on OPEN -> HTTP 101 Switching Protocols + hello text frame arrives.
	ssize_t n3 = raw_ws_exchange(port, "/ws-allow", buf, sizeof(buf), 0);
	CHECK(n3 > 0, "received 101 response");
	CHECK(strncmp(buf, "HTTP/1.1 101 Switching Protocols\r\n", 34) == 0, "starts with 101: %s", buf);
	CHECK(memmem(buf, (size_t)n3, "{\"type\":\"hello\"}", 16) != NULL, "initial OPEN frame delivered");

	hw_server_stop(srv);
	hw_server_free(srv);
	(void)remove(conf_path);
}

#if defined(__linux__) || defined(__APPLE__)
static int write_text_file(const char *path, const char *content) {
	FILE *f = fopen(path, "wb");
	if (!f) return -1;
	size_t n = strlen(content);
	int ok = (fwrite(content, 1, n, f) == n);
	if (fclose(f) != 0) ok = 0;
	return ok ? 0 : -1;
}

static int read_int_file(const char *path) {
	FILE *f = fopen(path, "rb");
	if (!f) return -1;
	char buf[64] = "";
	size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	if (n == 0) return -1;
	return (int)strtol(buf, NULL, 10);
}

static void test_so_module_dedup_and_reload(void) {
	char dir_tmpl[] = "/tmp/hw_app_dedup_XXXXXX";
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp failed");

	char sym_dir[PATH_MAX];
	int sn = snprintf(sym_dir, sizeof(sym_dir), "%s_sym", dir);
	CHECK(sn > 0 && (size_t)sn < sizeof(sym_dir), "sym_dir snprintf");
	(void)unlink(sym_dir);
	CHECK(symlink(dir, sym_dir) == 0, "symlink failed");

	char src_path[PATH_MAX], so_path[PATH_MAX], log_init[PATH_MAX], log_destroy[PATH_MAX], log_reload[PATH_MAX];
	snprintf(src_path, sizeof(src_path), "%s/dedup_test.c", dir);
	snprintf(so_path, sizeof(so_path), "%s/libhw_dedup_test.so", dir);
	snprintf(log_init, sizeof(log_init), "%s/init.count", dir);
	snprintf(log_destroy, sizeof(log_destroy), "%s/destroy.count", dir);
	snprintf(log_reload, sizeof(log_reload), "%s/reload.count", dir);

	const char *plugin_src =
	    "#include \"holywisp/app.h\"\n"
	    "#include <stdio.h>\n"
	    "#include <stdlib.h>\n"
	    "#include <string.h>\n"
	    "static int g_inits = 0;\n"
	    "static int g_destroys = 0;\n"
	    "static int g_reloads = 0;\n"
	    "static void bump(const char *env, int val) {\n"
	    "  const char *p = getenv(env);\n"
	    "  if (!p || !*p) return;\n"
	    "  FILE *f = fopen(p, \"wb\");\n"
	    "  if (f) { fprintf(f, \"%d\\n\", val); fclose(f); }\n"
	    "}\n"
	    "typedef struct st { char arg[64]; } st;\n"
	    "static void *dt_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {\n"
	    "  (void)err; (void)err_cap;\n"
	    "  st *s = calloc(1, sizeof(*s));\n"
	    "  if (!s) return NULL;\n"
	    "  if (host && host->arg) snprintf(s->arg, sizeof(s->arg), \"%s\", host->arg);\n"
	    "  g_inits++;\n"
	    "  bump(\"HW_DEDUP_INIT\", g_inits);\n"
	    "  return s;\n"
	    "}\n"
	    "static int dt_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {\n"
	    "  st *s = state;\n"
	    "  if (strcmp(req->path, \"/_dedup/stats\") == 0) {\n"
	    "    char j[256];\n"
	    "    int len = snprintf(j, sizeof(j), \"{\\\"inits\\\":%d,\\\"destroys\\\":%d,\\\"reloads\\\":%d,\\\"arg\\\":\\\"%s\\\"}\",\n"
	    "                       g_inits, g_destroys, g_reloads, s->arg);\n"
	    "    if (len < 0 || (size_t)len >= sizeof(resp->inline_body)) return -1;\n"
	    "    resp->status = 200;\n"
	    "    snprintf(resp->content_type, sizeof(resp->content_type), \"application/json; charset=utf-8\");\n"
	    "    memcpy(resp->inline_body, j, (size_t)len + 1);\n"
	    "    resp->body = resp->inline_body;\n"
	    "    resp->body_len = (size_t)len;\n"
	    "    return 1;\n"
	    "  }\n"
	    "  return 0;\n"
	    "}\n"
	    "static int dt_reload(void *state, char *err, size_t err_cap) {\n"
	    "  (void)state; (void)err; (void)err_cap;\n"
	    "  g_reloads++;\n"
	    "  bump(\"HW_DEDUP_RELOAD\", g_reloads);\n"
	    "  return 0;\n"
	    "}\n"
	    "static void dt_destroy(void *state) {\n"
	    "  g_destroys++;\n"
	    "  bump(\"HW_DEDUP_DESTROY\", g_destroys);\n"
	    "  free(state);\n"
	    "}\n"
	    "static const hw_app_module K_MOD = {\n"
	    "  .abi_version = HW_APP_ABI_VERSION,\n"
	    "  .name = \"dedup_test\",\n"
	    "  .default_mounts = {\"/_dedup/\"},\n"
	    "  .default_mount_count = 1,\n"
	    "  .init = dt_init,\n"
	    "  .on_http = dt_http,\n"
	    "  .on_reload = dt_reload,\n"
	    "  .destroy = dt_destroy,\n"
	    "};\n"
	    "const hw_app_module *hw_app_module_v1(void) { return &K_MOD; }\n";

	CHECK_EQ(write_text_file(src_path, plugin_src), 0);
	char cmd[PATH_MAX * 3];
	const char *cc = getenv("CC");
	if (!cc || !cc[0]) cc = "cc";
	const char *inc = "include";
	if (access("include/holywisp/app.h", R_OK) != 0) {
		if (access("../include/holywisp/app.h", R_OK) == 0) {
			inc = "../include";
		} else if (access("../../include/holywisp/app.h", R_OK) == 0) {
			inc = "../../include";
		}
	}
	snprintf(cmd, sizeof(cmd), "%s -shared -fPIC -O2 -I'%s' -o '%s' '%s'", cc, inc, so_path, src_path);
	CHECK_EQ(system(cmd), 0);

	setenv("HW_DEDUP_INIT", log_init, 1);
	setenv("HW_DEDUP_DESTROY", log_destroy, 1);
	setenv("HW_DEDUP_RELOAD", log_reload, 1);
	setenv("HOLYWISP_APP_DIR", dir, 1);

	// 1. 6 vhosts sharing the same .so (including via symlink dir) initialize ONCE.
	const char *nginx_src =
	    "http {\n"
	    "  server { listen 80; server_name a.local; use dedup_test; }\n"
	    "  server { listen 80; server_name b.local; use dedup_test; }\n"
	    "  server { listen 80; server_name c.local; use dedup_test; }\n"
	    "  server { listen 80; server_name d.local; use dedup_test; }\n"
	    "  server { listen 80; server_name e.local; use dedup_test; }\n"
	    "  server { listen 80; server_name f.local; use dedup_test; }\n"
	    "}\n";
	char err[512] = "";
	hw_nginx_config *nc1 = hw_nginx_config_parse_str_ex(nginx_src, "dedup1.conf", NULL, 0, err, sizeof(err));
	CHECK(nc1 != NULL && nc1->sites != NULL && nc1->sites->count == 6, "nc1 parsed: %s", err);
	CHECK_EQ(read_int_file(log_init), 1);
	CHECK(access(log_destroy, F_OK) != 0, "destroy not called while live");

	// Symlink path to the same .so still shares the single instance.
	hw_app_registry *sym_reg = hw_app_registry_new();
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	CHECK_EQ(hw_app_registry_load_so(sym_reg, sym_dir, "dedup_test", &host, err, sizeof(err)), 0);
	CHECK_EQ(read_int_file(log_init), 1);

	// Duplicate load within the SAME registry must still fail.
	CHECK(hw_app_registry_load_so(sym_reg, dir, "dedup_test", &host, err, sizeof(err)) != 0,
	      "duplicate within same registry rejected");

	// 2. Reload generation deduplication: on_reload runs ONCE across all 6 vhosts + sym_reg.
	for (int i = 0; i < nc1->sites->count; i++) {
		CHECK_EQ(hw_app_registry_reload_all_gen(nc1->sites->sites[i].apps, 42, err, sizeof(err)), 0);
	}
	CHECK_EQ(hw_app_registry_reload_all_gen(sym_reg, 42, err, sizeof(err)), 0);
	CHECK_EQ(read_int_file(log_reload), 1);
	for (int i = 0; i < nc1->sites->count; i++) {
		CHECK_EQ(hw_app_registry_reload_all_gen(nc1->sites->sites[i].apps, 43, err, sizeof(err)), 0);
	}
	CHECK_EQ(read_int_file(log_reload), 2);

	// 3. Simulated config reload (nc2 built while nc1 is live): STILL only 1 init, 0 destroys when nc1 frees.
	hw_nginx_config *nc2 = hw_nginx_config_parse_str_ex(nginx_src, "dedup2.conf", NULL, 0, err, sizeof(err));
	CHECK(nc2 != NULL && nc2->sites != NULL && nc2->sites->count == 6, "nc2 parsed: %s", err);
	CHECK_EQ(read_int_file(log_init), 1);

	// edge_dispatcher refcounting keeps nc1->sites alive until swapped and freed.
	hw_edge_dispatcher disp;
	hw_edge_dispatcher_init(&disp);
	hw_edge_dispatcher_set_sites(&disp, nc1->sites);
	hw_nginx_config_free(nc1);
	CHECK(access(log_destroy, F_OK) != 0, "edge_disp kept nc1->sites alive");
	hw_edge_dispatcher_set_sites(&disp, nc2->sites);
	CHECK(access(log_destroy, F_OK) != 0, "nc2 + sym_reg keep shared module alive after nc1 free");

	// 4. Different host.arg isolates cleanly into a second instance.
	hw_app_registry *iso_reg = hw_app_registry_new();
	host.arg = "tenant-b";
	CHECK_EQ(hw_app_registry_load_so(iso_reg, dir, "dedup_test", &host, err, sizeof(err)), 0);
	CHECK_EQ(read_int_file(log_init), 2);

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/_dedup/stats";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(iso_reg, &req, &resp), 1);
	CHECK(strstr((const char *)resp.body, "\"arg\":\"tenant-b\"") != NULL, "isolated arg preserved");
	hw_app_http_resp_free(&resp);

	// Verify shared instance still serves requests and reports empty arg.
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(sym_reg, &req, &resp), 1);
	CHECK(strstr((const char *)resp.body, "\"arg\":\"\"") != NULL, "shared arg preserved");
	hw_app_http_resp_free(&resp);

	// 5. Release all refs: shared destroys once, isolated destroys once (total 2).
	hw_edge_dispatcher_destroy(&disp);
	hw_app_registry_free(sym_reg);
	CHECK(access(log_destroy, F_OK) != 0, "nc2 still holds shared refs");
	hw_nginx_config_free(nc2);
	CHECK_EQ(read_int_file(log_destroy), 1);
	hw_app_registry_free(iso_reg);
	CHECK_EQ(read_int_file(log_destroy), 2);

	unsetenv("HOLYWISP_APP_DIR");
	unsetenv("HW_DEDUP_INIT");
	unsetenv("HW_DEDUP_DESTROY");
	unsetenv("HW_DEDUP_RELOAD");
	(void)unlink(log_init);
	(void)unlink(log_destroy);
	(void)unlink(log_reload);
	(void)unlink(so_path);
	(void)unlink(src_path);
	(void)unlink(sym_dir);
	(void)rmdir(dir);
}

typedef struct redis_cb_slot {
	pthread_mutex_t mu;
	hw_app_redis *ptr;
	hw_app_redis *last_cleared;
	hw_app_redis *held[4];
	int cb_calls;
	int saw_live_clear;
} redis_cb_slot;

static void redis_clear_slot_cb(hw_app_redis *r, void *ud) {
	redis_cb_slot *slot = (redis_cb_slot *)ud;
	pthread_mutex_lock(&slot->mu);
	slot->cb_calls++;
	slot->last_cleared = r;
	for (int i = 0; i < 4; i++) {
		if (slot->held[i] == r) slot->saw_live_clear = 1;
	}
	if (slot->ptr == r) slot->ptr = NULL;
	pthread_mutex_unlock(&slot->mu);
}

typedef struct redis_race_arg {
	redis_cb_slot *slot;
	const char *url;
	hw_app_redis *expected;
	int tid;
	_Atomic int bad;
} redis_race_arg;

static void *redis_held_worker(void *arg) {
	redis_race_arg *a = (redis_race_arg *)arg;
	for (int i = 0; i < 400; i++) {
		hw_app_redis *r = hw_app_redis_adapter_new(a->url);
		if (!r || r != a->expected) {
			atomic_store(&a->bad, 1);
			if (r) hw_app_redis_adapter_free(r);
			break;
		}
		hw_app_redis_adapter_release_with_cb(r, redis_clear_slot_cb, a->slot);
	}
	return NULL;
}

static void *redis_last_ref_worker(void *arg) {
	redis_race_arg *a = (redis_race_arg *)arg;
	for (int i = 0; i < 400; i++) {
		hw_app_redis *r = hw_app_redis_adapter_new(a->url);
		if (!r) {
			atomic_store(&a->bad, 1);
			break;
		}
		pthread_mutex_lock(&a->slot->mu);
		a->slot->held[a->tid] = r;
		if (!a->slot->ptr) a->slot->ptr = r;
		pthread_mutex_unlock(&a->slot->mu);
		sched_yield();
		pthread_mutex_lock(&a->slot->mu);
		a->slot->held[a->tid] = NULL;
		pthread_mutex_unlock(&a->slot->mu);
		hw_app_redis_adapter_release_with_cb(r, redis_clear_slot_cb, a->slot);
	}
	return NULL;
}

static void test_redis_adapter_release_with_cb_race(void) {
	// 1. Single-threaded exact semantics.
	redis_cb_slot slot;
	memset(&slot, 0, sizeof(slot));
	pthread_mutex_init(&slot.mu, NULL);

	hw_app_redis *r = hw_app_redis_adapter_new("redis://127.0.0.1:6379/11");
	CHECK(r != NULL, "redis adapter alloc");
	CHECK_EQ(hw_app_redis_adapter_retain(r), 1);
	slot.ptr = r;
	hw_app_redis_adapter_release_with_cb(r, redis_clear_slot_cb, &slot);
	CHECK_EQ(slot.cb_calls, 0);
	CHECK(slot.ptr == r, "ptr not cleared before last ref");
	hw_app_redis_adapter_release_with_cb(r, redis_clear_slot_cb, &slot);
	CHECK_EQ(slot.cb_calls, 1);
	CHECK(slot.last_cleared == r, "on_last received expected ptr");
	CHECK(slot.ptr == NULL, "ptr cleared on last ref");

	// Unmanaged adapter still invokes on_last once.
	hw_app_redis *unmanaged = calloc(1, sizeof(*unmanaged));
	CHECK(unmanaged != NULL, "unmanaged alloc");
	slot.cb_calls = 0;
	slot.ptr = unmanaged;
	hw_app_redis_adapter_release_with_cb(unmanaged, redis_clear_slot_cb, &slot);
	CHECK_EQ(slot.cb_calls, 1);
	CHECK(slot.ptr == NULL, "unmanaged ptr cleared");

	// 2. Concurrent new/release while main holds a live ref: on_last must fire zero times until main drops it.
	memset(&slot, 0, sizeof(slot));
	pthread_mutex_init(&slot.mu, NULL);
	const char *held_url = "redis://127.0.0.1:6379/12";
	r = hw_app_redis_adapter_new(held_url);
	CHECK(r != NULL, "redis held alloc");
	slot.ptr = r;

	pthread_t th[4];
	redis_race_arg args[4];
	for (int i = 0; i < 4; i++) {
		memset(&args[i], 0, sizeof(args[i]));
		args[i].slot = &slot;
		args[i].url = held_url;
		args[i].expected = r;
		args[i].tid = i;
		atomic_init(&args[i].bad, 0);
		CHECK_EQ(pthread_create(&th[i], NULL, redis_held_worker, &args[i]), 0);
	}
	for (int i = 0; i < 4; i++) {
		CHECK_EQ(pthread_join(th[i], NULL), 0);
		CHECK_EQ(atomic_load(&args[i].bad), 0);
	}
	CHECK_EQ(slot.cb_calls, 0);
	CHECK(slot.ptr == r, "held ref survived concurrent new/release");
	hw_app_redis_adapter_release_with_cb(r, redis_clear_slot_cb, &slot);
	CHECK_EQ(slot.cb_calls, 1);
	CHECK(slot.ptr == NULL, "cleared once after final release");
	pthread_mutex_destroy(&slot.mu);

	// 3. Concurrent last-ref churn: on_last must never clear an adapter held by another thread.
	memset(&slot, 0, sizeof(slot));
	pthread_mutex_init(&slot.mu, NULL);
	const char *race_url = "redis://127.0.0.1:6379/13";
	for (int i = 0; i < 4; i++) {
		memset(&args[i], 0, sizeof(args[i]));
		args[i].slot = &slot;
		args[i].url = race_url;
		args[i].tid = i;
		atomic_init(&args[i].bad, 0);
		CHECK_EQ(pthread_create(&th[i], NULL, redis_last_ref_worker, &args[i]), 0);
	}
	for (int i = 0; i < 4; i++) {
		CHECK_EQ(pthread_join(th[i], NULL), 0);
		CHECK_EQ(atomic_load(&args[i].bad), 0);
	}
	CHECK_EQ(slot.saw_live_clear, 0);
	CHECK(slot.cb_calls >= 1, "at least one last-ref clear fired");
	CHECK(slot.ptr == NULL, "slot cleared when all workers exited");
	pthread_mutex_destroy(&slot.mu);
}

static size_t read_file_bytes(const char *path, char *buf, size_t cap) {
	FILE *f = fopen(path, "rb");
	if (!f) return 0;
	size_t n = fread(buf, 1, cap, f);
	fclose(f);
	return n;
}

static void *free_reg_worker(void *arg) {
	hw_app_registry_free((hw_app_registry *)arg);
	return NULL;
}

static void test_so_module_destroying_serialization(void) {
	char dir_tmpl[] = "/tmp/hw_app_drace_XXXXXX";
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp failed");

	char src_path[PATH_MAX], so_path[PATH_MAX], log_path[PATH_MAX];
	snprintf(src_path, sizeof(src_path), "%s/destroy_race.c", dir);
	snprintf(so_path, sizeof(so_path), "%s/libhw_destroy_race.so", dir);
	snprintf(log_path, sizeof(log_path), "%s/events.log", dir);

	const char *plugin_src =
	    "#include \"holywisp/app.h\"\n"
	    "#include <fcntl.h>\n"
	    "#include <stdlib.h>\n"
	    "#include <time.h>\n"
	    "#include <unistd.h>\n"
	    "static void log_ev(char ch) {\n"
	    "  const char *p = getenv(\"HW_DRACE_LOG\");\n"
	    "  if (!p || !*p) return;\n"
	    "  int fd = open(p, O_WRONLY | O_CREAT | O_APPEND, 0600);\n"
	    "  if (fd >= 0) { (void)write(fd, &ch, 1); close(fd); }\n"
	    "}\n"
	    "static void *dr_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {\n"
	    "  (void)host; (void)err; (void)err_cap;\n"
	    "  log_ev('I');\n"
	    "  return calloc(1, 8);\n"
	    "}\n"
	    "static void dr_destroy(void *state) {\n"
	    "  log_ev('d');\n"
	    "  struct timespec ts = {.tv_sec = 0, .tv_nsec = 15000000L};\n"
	    "  nanosleep(&ts, NULL);\n"
	    "  log_ev('D');\n"
	    "  free(state);\n"
	    "}\n"
	    "static const hw_app_module K_MOD = {\n"
	    "  .abi_version = HW_APP_ABI_VERSION,\n"
	    "  .name = \"destroy_race\",\n"
	    "  .default_mounts = {\"/_drace/\"},\n"
	    "  .default_mount_count = 1,\n"
	    "  .init = dr_init,\n"
	    "  .destroy = dr_destroy,\n"
	    "};\n"
	    "const hw_app_module *hw_app_module_v1(void) { return &K_MOD; }\n";

	CHECK_EQ(write_text_file(src_path, plugin_src), 0);
	char cmd[PATH_MAX * 3];
	const char *cc = getenv("CC");
	if (!cc || !cc[0]) cc = "cc";
	const char *inc = "include";
	if (access("include/holywisp/app.h", R_OK) != 0) {
		if (access("../include/holywisp/app.h", R_OK) == 0) {
			inc = "../include";
		} else if (access("../../include/holywisp/app.h", R_OK) == 0) {
			inc = "../../include";
		}
	}
	snprintf(cmd, sizeof(cmd), "%s -shared -fPIC -O2 -I'%s' -o '%s' '%s'", cc, inc, so_path, src_path);
	CHECK_EQ(system(cmd), 0);

	setenv("HW_DRACE_LOG", log_path, 1);
	(void)unlink(log_path);

	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[256] = "";

	const int cycles = 8;
	hw_app_registry *cur = hw_app_registry_new();
	CHECK(cur != NULL, "cur alloc");
	CHECK_EQ(hw_app_registry_load_so(cur, dir, "destroy_race", &host, err, sizeof(err)), 0);

	for (int c = 0; c < cycles; c++) {
		char pre[256];
		size_t want_len = (size_t)(c * 3 + 2); // prior c*(I,d,D) + current I + next 'd'
		pthread_t ft;
		CHECK_EQ(pthread_create(&ft, NULL, free_reg_worker, cur), 0);

		// Wait until destroy() has started ('d' appended) and is mid-sleep.
		struct timespec nap = {.tv_sec = 0, .tv_nsec = 500000L};
		int saw_d = 0;
		for (int w = 0; w < 200; w++) {
			size_t n = read_file_bytes(log_path, pre, sizeof(pre));
			if (n >= want_len && pre[want_len - 1] == 'd') {
				saw_d = 1;
				break;
			}
			nanosleep(&nap, NULL);
		}
		CHECK_EQ(saw_d, 1);

		// Reload immediately while destroy() is still sleeping; must wait for 'D' + dlclose.
		hw_app_registry *next = hw_app_registry_new();
		CHECK(next != NULL, "next alloc");
		CHECK_EQ(hw_app_registry_load_so(next, dir, "destroy_race", &host, err, sizeof(err)), 0);
		CHECK_EQ(pthread_join(ft, NULL), 0);
		cur = next;
	}
	hw_app_registry_free(cur);

	char ev[256];
	size_t n = read_file_bytes(log_path, ev, sizeof(ev));
	CHECK_EQ(n, (size_t)((cycles + 1) * 3));
	int state = 0;
	for (size_t i = 0; i < n; i++) {
		if (ev[i] == 'I') {
			CHECK_EQ(state, 0);
			state = 1;
		} else if (ev[i] == 'd') {
			CHECK_EQ(state, 1);
			state = 2;
		} else if (ev[i] == 'D') {
			CHECK_EQ(state, 2);
			state = 0;
		} else {
			CHECK(0, "unexpected event byte");
		}
	}
	CHECK_EQ(state, 0);

	unsetenv("HW_DRACE_LOG");
	(void)unlink(log_path);
	(void)unlink(so_path);
	(void)unlink(src_path);
	(void)rmdir(dir);
}
#endif

int main(void) {
	RUN(test_app_register_and_dispatch);
	RUN(test_powermouse_builtin_module);
	RUN(test_estrogen_gate_builtin_module);
	RUN(test_wispbaby_builtin_module);
	RUN(test_wispbaby_redis_history_and_snapshot);
	RUN(test_wispbaby_live_relay_and_domains);
	RUN(test_stomp_and_holyunblocker_modules);
	RUN(test_app_redteam_and_abi_hardening);
	RUN(test_app_ws_pre101_refusal_and_accept);
#if defined(__linux__) || defined(__APPLE__)
	RUN(test_so_module_dedup_and_reload);
	RUN(test_redis_adapter_release_with_cb_race);
	RUN(test_so_module_destroying_serialization);
#endif
	printf("all %d checks passed\n", g_checks);
	return 0;
}
