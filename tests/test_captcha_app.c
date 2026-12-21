/*
 * tests/test_captcha_app.c - Unit & integration tests for the live HTTP Captcha &
 * Fingerprinting app module (src/apps/captcha_app.{h,c}).
 */
#include "holywisp/app.h"
#include "holywisp/server.h"
#include "holywisp/sha256.h"

#include "apps/captcha_app.h"
#include "apps/captcha_conveyor.h"
#include "server/nginx_conf.h"
#include "server/site.h"
#include "test.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int64_t g_fake_sec = 1700000000LL;

static int64_t fake_wall_sec(void *ud) {
	(void)ud;
	return g_fake_sec;
}

static uint64_t fake_now_ms(void *ud) {
	(void)ud;
	return (uint64_t)g_fake_sec * 1000ULL;
}

static const hw_app_header K_BROWSER_HDRS[] = {
    {"Host", "captcha.example.test"},
    {"User-Agent",
     "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"},
    {"Accept", "application/json"},
    {"Accept-Language", "en-US,en;q=0.9"},
    {"Accept-Encoding", "gzip, deflate, br"},
};

static const hw_app_header K_BOT_HDRS[] = {
    {"Host", "captcha.example.test"},
    {"User-Agent", "HeadlessChrome/120.0"},
};

static int has_header_substr(const hw_app_http_resp *resp, const char *needle) {
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strstr(resp->extra_headers[i], needle) != NULL) return 1;
	}
	return 0;
}

static int extract_json_str(const char *json, const char *key, char *out, size_t cap) {
	char pat[64];
	snprintf(pat, sizeof(pat), "\"%s\":\"", key);
	const char *p = strstr(json, pat);
	if (!p) return -1;
	p += strlen(pat);
	const char *end = strchr(p, '"');
	if (!end || (size_t)(end - p) >= cap) return -1;
	memcpy(out, p, (size_t)(end - p));
	out[end - p] = '\0';
	return 0;
}

static uint64_t solve_pow(const char *ray_id, const char *nonce, uint32_t bits) {
	char msg[128];
	uint8_t digest[HW_SHA256_LEN];
	uint32_t full_bytes = bits / 8u;
	uint32_t rem_bits = bits % 8u;
	uint8_t mask = rem_bits ? (uint8_t)(0xffu << (8u - rem_bits)) : 0u;
	for (uint64_t ctr = 0;; ctr++) {
		int n = snprintf(msg, sizeof(msg), "%s:%s:%llu", ray_id, nonce, (unsigned long long)ctr);
		hw_sha256(msg, (size_t)n, digest);
		int ok = 1;
		for (uint32_t i = 0; i < full_bytes; i++) {
			if (digest[i] != 0) {
				ok = 0;
				break;
			}
		}
		if (ok && rem_bits && (digest[full_bytes] & mask) != 0) ok = 0;
		if (ok) return ctr;
	}
}

static void wait_for_pool(const hw_app_module *mod, void *st) {
	for (int i = 0; i < 200; i++) {
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "GET";
		req.path = "/captcha/stats";
		req.client_ip = "127.0.0.1";
		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		int h = mod->on_http(st, &req, &resp);
		int ready = (h == 1 && resp.status == 200 && resp.body &&
		             strstr((const char *)resp.body, "\"pool_depth\":0,") == NULL);
		hw_app_http_resp_free(&resp);
		if (ready) return;
		usleep(10000);
	}
}

static void test_end_to_end_flow(void) {
	const hw_app_module *mod = hw_app_captcha_v1();
	CHECK(mod != NULL, "hw_app_captcha_v1 returned NULL");
	CHECK(mod->abi_version == HW_APP_ABI_VERSION, "abi version mismatch");

	g_fake_sec = 1700000000LL;
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.wall_sec = fake_wall_sec;
	host.now_ms = fake_now_ms;
	// Request 512 MiB to confirm hard clamp to <= 128 MiB; enable match_count for deterministic test solve.
	host.arg = "capacity=64;high_watermark=32;low_watermark=8;max_ram_mb=512;rate=500;pow_bits=8;allow_match_count=1";

	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "captcha_app init failed: %s", err);

	wait_for_pool(mod, st);

	// 1. GET /captcha/stats enforces <= 128 MiB RAM cap and 1 worker thread.
	{
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "GET";
		req.path = "/captcha/stats";
		req.client_ip = "127.0.0.1";
		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1, "stats not handled");
		CHECK(resp.status == 200, "stats status=%d", resp.status);
		const char *body = (const char *)resp.body;
		CHECK(strstr(body, "\"max_ram_bytes\":134217728") != NULL, "max_ram_bytes not clamped to 128 MiB: %s", body);
		CHECK(strstr(body, "\"worker_threads\":1") != NULL, "worker_threads != 1: %s", body);
		hw_app_http_resp_free(&resp);
	}

	// 2. POST /captcha/challenge (0-match grid-select so valid answer is [] without ever leaking truth).
	char chal_id[64] = "";
	char image_ref[256] = "";
	char fp_hash[128] = "";
	{
		const char *req_body = "{\"family\":\"grid-select\",\"match_count\":0}";
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "POST";
		req.path = "/captcha/challenge";
		req.host = "captcha.example.test";
		req.client_ip = "198.51.100.10";
		req.headers = K_BROWSER_HDRS;
		req.header_count = sizeof(K_BROWSER_HDRS) / sizeof(K_BROWSER_HDRS[0]);
		req.body = (const uint8_t *)req_body;
		req.body_len = strlen(req_body);

		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1, "challenge not handled");
		CHECK(resp.status == 200, "challenge status=%d body=%s", resp.status, (const char *)resp.body);
		const char *body = (const char *)resp.body;
		CHECK(extract_json_str(body, "id", chal_id, sizeof(chal_id)) == 0, "missing id");
		CHECK(extract_json_str(body, "image_ref", image_ref, sizeof(image_ref)) == 0, "missing image_ref");
		CHECK(extract_json_str(body, "fp_hash", fp_hash, sizeof(fp_hash)) == 0, "missing fp_hash");
		CHECK(strlen(chal_id) == 32, "id len");
		CHECK(strlen(fp_hash) == 64, "fp_hash len");
		CHECK(strstr(body, "\"bot_score\":0") != NULL, "expected human bot_score 0: %s", body);
		// Privacy invariant: never leak solution, seed, or tile_classes.
		CHECK(strstr(body, "solution") == NULL, "leaked solution");
		CHECK(strstr(body, "seed") == NULL, "leaked seed");
		CHECK(strstr(body, "tile_classes") == NULL, "leaked tile_classes");
		hw_app_http_resp_free(&resp);
	}

	// 3. GET /captcha/image/<id>?exp=...&sig=... serves valid PNG once, then 403 on replay/tamper.
	{
		char img_path[128] = "";
		const char *qmark = strchr(image_ref, '?');
		CHECK(qmark != NULL, "image_ref missing query: %s", image_ref);
		size_t plen = (size_t)(qmark - image_ref);
		CHECK(plen < sizeof(img_path), "img_path overflow");
		memcpy(img_path, image_ref, plen);
		img_path[plen] = '\0';
		const char *img_query = qmark + 1;

		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "GET";
		req.path = img_path;
		req.query = img_query;
		req.client_ip = "198.51.100.10";

		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1, "image not handled");
		CHECK(resp.status == 200, "image status=%d", resp.status);
		CHECK(strcmp(resp.content_type, "image/png") == 0, "image content_type=%s", resp.content_type);
		CHECK(has_header_substr(&resp, "Cache-Control: no-store, private"), "missing Cache-Control");
		CHECK(has_header_substr(&resp, "X-Content-Type-Options: nosniff"), "missing nosniff");
		static const uint8_t PNG_SIG[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
		CHECK(resp.body_len > 64 && memcmp(resp.body, PNG_SIG, 8) == 0, "invalid PNG header");
		hw_app_http_resp_free(&resp);

		// Second GET to same signed image URL must be rejected (403 replay).
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1, "image replay not handled");
		CHECK(resp.status == 403, "image replay status=%d (expected 403)", resp.status);
		hw_app_http_resp_free(&resp);

		// Tampered signature must be rejected (403).
		char bad_query[256];
		snprintf(bad_query, sizeof(bad_query), "%s", img_query);
		size_t qlen = strlen(bad_query);
		bad_query[qlen - 1] = (bad_query[qlen - 1] == 'a') ? 'b' : 'a';
		req.query = bad_query;
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1, "tampered image not handled");
		CHECK(resp.status == 403, "tampered image status=%d (expected 403)", resp.status);
		hw_app_http_resp_free(&resp);
	}

	// 4. Bot request to POST /captcha/verify claiming score:0 must be rejected by server-side fp score.
	{
		char vbody[256];
		snprintf(vbody, sizeof(vbody), "{\"id\":\"%s\",\"answer\":[],\"score\":0}", chal_id);
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "POST";
		req.path = "/captcha/verify";
		req.host = "captcha.example.test";
		req.client_ip = "198.51.100.10";
		req.headers = K_BOT_HDRS;
		req.header_count = sizeof(K_BOT_HDRS) / sizeof(K_BOT_HDRS[0]);
		req.body = (const uint8_t *)vbody;
		req.body_len = strlen(vbody);

		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1, "bot verify not handled");
		CHECK(resp.status == 403, "bot verify should be 403, got %d", resp.status);
		CHECK(strstr((const char *)resp.body, "\"reason\":\"bot_score_exceeded\"") != NULL,
		      "expected bot_score_exceeded reject, got: %s", (const char *)resp.body);
		hw_app_http_resp_free(&resp);
	}

	// 5. Wrong answer with browser headers rejected (403 wrong_answer).
	{
		char vbody[256];
		snprintf(vbody, sizeof(vbody), "{\"id\":\"%s\",\"answer\":[1]}", chal_id);
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "POST";
		req.path = "/captcha/verify";
		req.host = "captcha.example.test";
		req.client_ip = "198.51.100.10";
		req.headers = K_BROWSER_HDRS;
		req.header_count = sizeof(K_BROWSER_HDRS) / sizeof(K_BROWSER_HDRS[0]);
		req.body = (const uint8_t *)vbody;
		req.body_len = strlen(vbody);

		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1, "wrong verify not handled");
		CHECK(resp.status == 403, "wrong answer should be 403, got %d", resp.status);
		CHECK(strstr((const char *)resp.body, "\"reason\":\"wrong_answer\"") != NULL, "expected wrong_answer: %s",
		      (const char *)resp.body);
		hw_app_http_resp_free(&resp);
	}

	// 6. Valid answer + valid PoW with browser headers -> 200 + clearance_token bound to fp_hash.
	{
		const char *ray = "ray1234567890abc";
		const char *nonce = "non1234567890abc";
		uint64_t ctr = solve_pow(ray, nonce, 8);
		char vbody[512];
		snprintf(vbody, sizeof(vbody),
		         "{\"id\":\"%s\",\"answer\":[],\"pow_ray_id\":\"%s\",\"pow_nonce\":\"%s\",\"pow_counter\":%llu,"
		         "\"pow_bits\":8}",
		         chal_id, ray, nonce, (unsigned long long)ctr);

		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "POST";
		req.path = "/captcha/verify";
		req.host = "captcha.example.test";
		req.client_ip = "198.51.100.10";
		req.headers = K_BROWSER_HDRS;
		req.header_count = sizeof(K_BROWSER_HDRS) / sizeof(K_BROWSER_HDRS[0]);
		req.body = (const uint8_t *)vbody;
		req.body_len = strlen(vbody);

		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1, "valid verify not handled");
		CHECK(resp.status == 200, "valid verify status=%d body=%s", resp.status, (const char *)resp.body);
		const char *body = (const char *)resp.body;
		CHECK(strstr(body, "\"accepted\":true") != NULL, "expected accepted:true");
		char token[256] = "";
		CHECK(extract_json_str(body, "clearance_token", token, sizeof(token)) == 0, "missing clearance_token");

		// Clearance token validates ONLY for matching fp_hash and unexpired timestamp.
		CHECK(hw_captcha_app_verify_clearance(st, token, fp_hash, g_fake_sec + 10) == 0,
		      "clearance token failed for matching fp_hash");
		char other_fp[65];
		memset(other_fp, 'f', 64);
		other_fp[64] = '\0';
		CHECK(hw_captcha_app_verify_clearance(st, token, other_fp, g_fake_sec + 10) != 0,
		      "clearance token accepted mismatched fp_hash");
		CHECK(hw_captcha_app_verify_clearance(st, token, fp_hash, g_fake_sec + 999999) != 0,
		      "clearance token accepted after expiry");
		hw_app_http_resp_free(&resp);

		// Replay of solved challenge must fail (403 replay).
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1, "replay verify not handled");
		CHECK(resp.status == 403, "replay verify should be 403, got %d", resp.status);
		CHECK(strstr((const char *)resp.body, "\"reason\":\"replay\"") != NULL, "expected replay: %s",
		      (const char *)resp.body);
		hw_app_http_resp_free(&resp);
	}

	// 7. POST /captcha/conveyor/mode toggles idle/active.
	{
		const char *m_idle = "{\"mode\":\"idle\"}";
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "POST";
		req.path = "/captcha/conveyor/mode";
		req.client_ip = "127.0.0.1";
		req.body = (const uint8_t *)m_idle;
		req.body_len = strlen(m_idle);

		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1 && resp.status == 200, "mode idle failed");
		CHECK(strstr((const char *)resp.body, "\"requested_mode\":\"idle\"") != NULL, "mode idle body");
		hw_app_http_resp_free(&resp);

		const char *m_active = "{\"mode\":\"active\"}";
		req.body = (const uint8_t *)m_active;
		req.body_len = strlen(m_active);
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1 && resp.status == 200, "mode active failed");
		CHECK(strstr((const char *)resp.body, "\"requested_mode\":\"active\"") != NULL, "mode active body");
		hw_app_http_resp_free(&resp);
	}

	// 8. MCP loopback endpoints: /_captcha/status, /_captcha/tiles/generate, /_captcha/sheet, loopback guard.
	{
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "GET";
		req.path = "/_captcha/status";
		req.client_ip = "203.0.113.5"; // non-loopback must be 403
		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1 && resp.status == 403, "non-loopback MCP should be 403");
		hw_app_http_resp_free(&resp);

		req.client_ip = "127.0.0.1";
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1 && resp.status == 200, "loopback /_captcha/status failed");
		hw_app_http_resp_free(&resp);

		const char *gbody = "{\"count\":5,\"seed\":\"top-secret-seed-xyz\"}";
		req.method = "POST";
		req.path = "/_captcha/tiles/generate";
		req.body = (const uint8_t *)gbody;
		req.body_len = strlen(gbody);
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1 && resp.status == 200, "/_captcha/tiles/generate failed");
		CHECK(strstr((const char *)resp.body, "top-secret-seed-xyz") == NULL, "seed leaked in generate response");
		hw_app_http_resp_free(&resp);

		const char *sbody = "{\"count\":4,\"columns\":2,\"human_review\":true}";
		req.path = "/_captcha/sheet";
		req.body = (const uint8_t *)sbody;
		req.body_len = strlen(sbody);
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1 && resp.status == 200, "/_captcha/sheet failed");
		CHECK(strcmp(resp.content_type, "image/png") == 0 && resp.body_len > 64, "sheet not PNG");
		hw_app_http_resp_free(&resp);
	}

	mod->destroy(st);
}

static void test_conveyor_empty_returns_503(void) {
	const hw_app_module *mod = hw_app_captcha_v1();
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.wall_sec = fake_wall_sec;
	host.now_ms = fake_now_ms;
	// Tiny pool + ultra-slow idle trickle so draining it guarantees an empty pool (503).
	host.arg = "capacity=2;high_watermark=2;low_watermark=1;rate=0.05;idle_rate=0.05;start_idle=1";

	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "init failed: %s", err);

	int saw_503 = 0;
	for (int i = 0; i < 10; i++) {
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "POST";
		req.path = "/captcha/challenge";
		req.client_ip = "127.0.0.1";
		req.headers = K_BROWSER_HDRS;
		req.header_count = sizeof(K_BROWSER_HDRS) / sizeof(K_BROWSER_HDRS[0]);
		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK(mod->on_http(st, &req, &resp) == 1, "challenge not handled");
		if (resp.status == 503) {
			CHECK(has_header_substr(&resp, "Retry-After:"), "503 missing Retry-After header");
			CHECK(strstr((const char *)resp.body, "conveyor_empty") != NULL, "503 body missing conveyor_empty");
			saw_503 = 1;
			hw_app_http_resp_free(&resp);
			break;
		}
		hw_app_http_resp_free(&resp);
	}
	CHECK(saw_503, "expected 503 when conveyor is drained (zero on-demand bypass)");

	mod->destroy(st);
}

static void test_nginx_conf_directive(void) {
	const char *conf = "http {\n"
	                   "  server {\n"
	                   "    listen 127.0.0.1:18089;\n"
	                   "    server_name captcha.local;\n"
	                   "    captcha_app on capacity=16,high_watermark=8;\n"
	                   "  }\n"
	                   "}\n";
	char err[256] = "";
	hw_nginx_config *nc = hw_nginx_config_parse_str(conf, "test.conf", ".", err, sizeof(err));
	CHECK(nc != NULL, "nginx_conf parse failed: %s", err);
	CHECK(nc->sites != NULL, "sites NULL");

	const hw_site *site = hw_site_match_host(nc->sites, "captcha.local");
	CHECK(site != NULL && site->apps != NULL, "site or apps NULL");

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/captcha/stats";
	req.client_ip = "127.0.0.1";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK(hw_app_registry_dispatch_http(site->apps, &req, &resp) == 1, "captcha_app not dispatched");
	CHECK(resp.status == 200, "stats status=%d", resp.status);
	hw_app_http_resp_free(&resp);

	hw_nginx_config_free(nc);
}

int main(void) {
	test_end_to_end_flow();
	test_conveyor_empty_returns_503();
	test_nginx_conf_directive();
	printf("test_captcha_app: all tests passed\n");
	return 0;
}
