/*
 * tests/test_estrogen_email.c - Unit tests for apps/estrogen_email.c
 * Verifies fail-closed init, HTTP routing/auth/body limits/JSON validation,
 * exact scoring parity with /opt/estrogen-email/score.js, allowlist behavior,
 * and sliding-window per-IP rate limiting.
 */
#include "holywisp/app.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr)                                                                                                    \
	do {                                                                                                           \
		if (!(expr)) {                                                                                         \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);                                \
			exit(1);                                                                                       \
		}                                                                                                      \
	} while (0)

static uint64_t g_fake_now_ms = 1000000ULL;

static uint64_t fake_now_ms(void *ud) {
	(void)ud;
	return g_fake_now_ms;
}

static int dispatch_one_ip(const hw_app_module *mod, void *st, const char *method, const char *path,
                           const char *client_ip, const hw_app_header *hdrs, size_t hcount, const char *body,
                           size_t blen, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = method;
	req.path = path;
	req.client_ip = client_ip;
	req.headers = hdrs;
	req.header_count = hcount;
	req.body = (const uint8_t *)body;
	req.body_len = blen;
	hw_app_http_resp_init(resp);
	return mod->on_http(st, &req, resp);
}

static int dispatch_one(const hw_app_module *mod, void *st, const char *method, const char *path,
                        const hw_app_header *hdrs, size_t hcount, const char *body, size_t blen,
                        hw_app_http_resp *resp) {
	return dispatch_one_ip(mod, st, method, path, "127.0.0.1", hdrs, hcount, body, blen, resp);
}

static int has_header(const hw_app_http_resp *resp, const char *substr) {
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strstr(resp->extra_headers[i], substr)) return 1;
	}
	return 0;
}

static void test_fail_closed_init(const hw_app_module *mod) {
	char err[256] = "";
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;

	unsetenv("ESTROGEN_EMAIL_HOST");
	unsetenv("ESTROGEN_EMAIL_AUTH_TOKEN");

	/* Missing host */
	host.arg = "token=secret123";
	CHECK(mod->init(&host, err, sizeof(err)) == NULL);
	CHECK(strstr(err, "loopback") != NULL);

	/* Non-loopback host */
	err[0] = '\0';
	host.arg = "host=0.0.0.0 token=secret123";
	CHECK(mod->init(&host, err, sizeof(err)) == NULL);
	CHECK(strstr(err, "loopback") != NULL);

	/* Missing token */
	err[0] = '\0';
	host.arg = "host=127.0.0.1";
	CHECK(mod->init(&host, err, sizeof(err)) == NULL);
	CHECK(strstr(err, "AUTH_TOKEN") != NULL);

	/* Valid IPv6 loopback */
	host.arg = "host=::1 token=secret123";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL);
	mod->destroy(st);

	printf("  [PASS] fail-closed init (missing/non-loopback host, missing token, ::1 ok)\n");
}

static void test_http_contract(const hw_app_module *mod) {
	char err[256] = "";
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "host=127.0.0.1 token=topsecret";
	host.now_ms = fake_now_ms;

	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL);

	hw_app_http_resp resp;

	/* GET /healthz */
	CHECK(dispatch_one(mod, st, "GET", "/healthz", NULL, 0, NULL, 0, &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(strstr((const char *)resp.body, "\"ok\":true") != NULL);
	CHECK(strstr((const char *)resp.body, "\"uptime_sec\":") != NULL);
	CHECK(strstr((const char *)resp.body, "\"requests_total\":1") != NULL);
	CHECK(has_header(&resp, "Cache-Control: no-store"));
	hw_app_http_resp_free(&resp);

	/* Unknown path -> 404 */
	CHECK(dispatch_one(mod, st, "GET", "/other", NULL, 0, NULL, 0, &resp) == 1);
	CHECK(resp.status == 404);
	hw_app_http_resp_free(&resp);

	/* Wrong method on /api/email/check -> 405 */
	CHECK(dispatch_one(mod, st, "GET", "/api/email/check", NULL, 0, NULL, 0, &resp) == 1);
	CHECK(resp.status == 405);
	hw_app_http_resp_free(&resp);

	/* Missing / wrong Bearer -> 401 */
	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", NULL, 0, "{}", 2, &resp) == 1);
	CHECK(resp.status == 401);
	hw_app_http_resp_free(&resp);

	hw_app_header bad_auth[] = {{"Authorization", "Bearer wrong"}};
	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", bad_auth, 1, "{}", 2, &resp) == 1);
	CHECK(resp.status == 401);
	hw_app_http_resp_free(&resp);

	hw_app_header ok_auth[] = {{"Authorization", "Bearer topsecret"}};

	/* Payload > 64 KiB -> 413 */
	char *big = malloc(65537);
	CHECK(big != NULL);
	memset(big, 'a', 65537);
	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", ok_auth, 1, big, 65537, &resp) == 1);
	CHECK(resp.status == 413);
	free(big);
	hw_app_http_resp_free(&resp);

	/* Invalid JSON -> 400 */
	const char *bad_json = "{not json";
	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", ok_auth, 1, bad_json, strlen(bad_json), &resp) == 1);
	CHECK(resp.status == 400);
	CHECK(strstr((const char *)resp.body, "invalid json") != NULL);
	hw_app_http_resp_free(&resp);

	/* Non-object JSON -> 400 */
	const char *arr_json = "[1,2,3]";
	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", ok_auth, 1, arr_json, strlen(arr_json), &resp) == 1);
	CHECK(resp.status == 400);
	CHECK(strstr((const char *)resp.body, "expected json object") != NULL);
	hw_app_http_resp_free(&resp);

	/* Empty body -> valid empty object */
	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", ok_auth, 1, "", 0, &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(strstr((const char *)resp.body, "\"dmarc-none\"") != NULL);
	CHECK(strstr((const char *)resp.body, "\"invalid-helo\"") != NULL);
	hw_app_http_resp_free(&resp);

	mod->destroy(st);
	printf("  [PASS] HTTP contract (/healthz, 404, 405, 401, 413, 400, empty body)\n");
}

static void test_scoring_parity(const hw_app_module *mod) {
	char err[256] = "";
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "host=127.0.0.1 token=t allow_domains=trusted.org rate_limit=2 rate_window=600 rate_penalty=25";
	host.now_ms = fake_now_ms;

	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL);
	hw_app_header auth[] = {{"Authorization", "Bearer t"}};
	hw_app_http_resp resp;

	/* Clean all-pass email -> allow, score 0 */
	const char *clean = "{"
	                    "\"mailFrom\":\"Alice <alice@example.com>\","
	                    "\"helo\":\"mail.example.com\","
	                    "\"spfResult\":\"pass\",\"dkimResult\":\"pass\",\"dmarcResult\":\"pass\","
	                    "\"headers\":{\"From\":\"alice@example.com\",\"Reply-To\":\"alice@example.com\"},"
	                    "\"subject\":\"Weekly update\","
	                    "\"textExcerpt\":\"Hello team, here are the notes for Tuesday.\""
	                    "}";
	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", auth, 1, clean, strlen(clean), &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(strstr((const char *)resp.body, "\"verdict\":\"allow\"") != NULL);
	CHECK(strstr((const char *)resp.body, "\"score\":0") != NULL);
	CHECK(strstr((const char *)resp.body, "\"auth-all-pass\"") != NULL);
	hw_app_http_resp_free(&resp);

	/* Allowlisted domain with non-fail SPF/DMARC -> allow, score 0, ["allowlisted"] */
	const char *allowed = "{"
	                      "\"mailFrom\":\"bob@trusted.org\","
	                      "\"helo\":\"localhost\","
	                      "\"spfResult\":\"softfail\",\"dkimResult\":\"fail\",\"dmarcResult\":\"none\","
	                      "\"subject\":\"VERIFY YOUR ACCOUNT!!!\","
	                      "\"textExcerpt\":\"wire transfer http://bit.ly/x\""
	                      "}";
	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", auth, 1, allowed, strlen(allowed), &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(strcmp((const char *)resp.body,
	              "{\"verdict\":\"allow\",\"score\":0,\"reasons\":[\"allowlisted\"],\"ttlSec\":300}") == 0);
	hw_app_http_resp_free(&resp);

	/* Phishing / scam email -> reject, score 100 */
	const char *spam = "{"
	                   "\"mailFrom\":\"scam@evil.xyz\","
	                   "\"helo\":\"192.168.1.1\","
	                   "\"spfResult\":\"fail\",\"dkimResult\":\"fail\",\"dmarcResult\":\"fail\","
	                   "\"headers\":{\"From\":\"support@bank.com\",\"Reply-To\":\"steal@evil.xyz\"},"
	                   "\"subject\":\"URGENT VERIFY YOUR ACCOUNT!!!\","
	                   "\"textExcerpt\":\"Wire transfer or gift card now http://bit.ly/abc http://1.2.3.4/login\""
	                   "}";
	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", auth, 1, spam, strlen(spam), &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(strstr((const char *)resp.body, "\"verdict\":\"reject\"") != NULL);
	CHECK(strstr((const char *)resp.body, "\"score\":100") != NULL);
	CHECK(strstr((const char *)resp.body, "\"dmarc-fail\"") != NULL);
	CHECK(strstr((const char *)resp.body, "\"spf-fail\"") != NULL);
	CHECK(strstr((const char *)resp.body, "\"dkim-fail\"") != NULL);
	CHECK(strstr((const char *)resp.body, "\"invalid-helo\"") != NULL);
	CHECK(strstr((const char *)resp.body, "\"suspicious-sender-tld\"") != NULL);
	CHECK(strstr((const char *)resp.body, "\"reply-to-domain-mismatch\"") != NULL);
	CHECK(strstr((const char *)resp.body, "\"from-mailfrom-mismatch\"") != NULL);
	CHECK(strstr((const char *)resp.body, "\"url-shortener\"") != NULL);
	CHECK(strstr((const char *)resp.body, "\"raw-ip-url\"") != NULL);
	CHECK(strstr((const char *)resp.body, "\"spammy-subject-style\"") != NULL);
	hw_app_http_resp_free(&resp);

	/* Rate limiting: limit=2, 3rd hit within window adds +25 and rate-limit-exceeded */
	const char *rl_req = "{"
	                     "\"mailFrom\":\"a@example.com\","
	                     "\"helo\":\"mail.example.com\","
	                     "\"remoteIp\":\"203.0.113.5\","
	                     "\"spfResult\":\"pass\",\"dkimResult\":\"pass\",\"dmarcResult\":\"pass\""
	                     "}";
	g_fake_now_ms = 2000000ULL;
	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", auth, 1, rl_req, strlen(rl_req), &resp) == 1);
	CHECK(strstr((const char *)resp.body, "rate-limit-exceeded") == NULL);
	hw_app_http_resp_free(&resp);

	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", auth, 1, rl_req, strlen(rl_req), &resp) == 1);
	CHECK(strstr((const char *)resp.body, "rate-limit-exceeded") == NULL);
	hw_app_http_resp_free(&resp);

	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", auth, 1, rl_req, strlen(rl_req), &resp) == 1);
	CHECK(strstr((const char *)resp.body, "\"rate-limit-exceeded\"") != NULL);
	CHECK(strstr((const char *)resp.body, "\"score\":25") != NULL);
	hw_app_http_resp_free(&resp);

	/* Advance past 600s window -> resets */
	g_fake_now_ms += 601000ULL;
	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", auth, 1, rl_req, strlen(rl_req), &resp) == 1);
	CHECK(strstr((const char *)resp.body, "rate-limit-exceeded") == NULL);
	hw_app_http_resp_free(&resp);

	mod->destroy(st);
	printf("  [PASS] scoring parity (all-pass, allowlist, phishing reject, sliding-window rate limit)\n");
}

static void test_healthz_and_metrics(const hw_app_module *mod) {
	char err[256] = "";
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "host=127.0.0.1 token=metsec rate_limit=1 rate_window=600 rate_penalty=25";
	host.now_ms = fake_now_ms;

	g_fake_now_ms = 1000000ULL;
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL);

	hw_app_header ok_auth[] = {{"Authorization", "Bearer metsec"}};
	hw_app_header bad_auth[] = {{"Authorization", "Bearer nope"}};
	hw_app_http_resp resp;

	/* /metrics fail-closed: missing client_ip -> 403 */
	CHECK(dispatch_one_ip(mod, st, "GET", "/metrics", NULL, ok_auth, 1, NULL, 0, &resp) == 1);
	CHECK(resp.status == 403);
	hw_app_http_resp_free(&resp);

	/* /metrics fail-closed: non-loopback client_ip -> 403 even with valid token */
	CHECK(dispatch_one_ip(mod, st, "GET", "/metrics", "203.0.113.9", ok_auth, 1, NULL, 0, &resp) == 1);
	CHECK(resp.status == 403);
	hw_app_http_resp_free(&resp);

	/* /metrics loopback without/bad Bearer -> 401 */
	CHECK(dispatch_one_ip(mod, st, "GET", "/metrics", "127.0.0.1", NULL, 0, NULL, 0, &resp) == 1);
	CHECK(resp.status == 401);
	hw_app_http_resp_free(&resp);

	CHECK(dispatch_one_ip(mod, st, "GET", "/metrics", "::1", bad_auth, 1, NULL, 0, &resp) == 1);
	CHECK(resp.status == 401);
	hw_app_http_resp_free(&resp);

	/* /metrics wrong method -> 405 */
	CHECK(dispatch_one_ip(mod, st, "POST", "/metrics", "127.0.0.1", ok_auth, 1, NULL, 0, &resp) == 1);
	CHECK(resp.status == 405);
	hw_app_http_resp_free(&resp);

	/* Drive 1 allowed, 1 rate-limited (still allow score=25), 1 blocked (reject) */
	const char *clean = "{"
	                    "\"mailFrom\":\"a@example.com\",\"helo\":\"mail.example.com\",\"remoteIp\":\"198.51.100.1\","
	                    "\"spfResult\":\"pass\",\"dkimResult\":\"pass\",\"dmarcResult\":\"pass\""
	                    "}";
	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", ok_auth, 1, clean, strlen(clean), &resp) == 1);
	CHECK(resp.status == 200);
	hw_app_http_resp_free(&resp);

	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", ok_auth, 1, clean, strlen(clean), &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(strstr((const char *)resp.body, "rate-limit-exceeded") != NULL);
	hw_app_http_resp_free(&resp);

	const char *spam = "{"
	                   "\"mailFrom\":\"s@evil.xyz\",\"helo\":\"192.168.1.1\","
	                   "\"spfResult\":\"fail\",\"dkimResult\":\"fail\",\"dmarcResult\":\"fail\""
	                   "}";
	CHECK(dispatch_one(mod, st, "POST", "/api/email/check", ok_auth, 1, spam, strlen(spam), &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(strstr((const char *)resp.body, "\"verdict\":\"reject\"") != NULL);
	hw_app_http_resp_free(&resp);

	/* Advance clock 12s and scrape /metrics */
	g_fake_now_ms += 12000ULL;
	CHECK(dispatch_one_ip(mod, st, "GET", "/metrics", "127.0.0.1", ok_auth, 1, NULL, 0, &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(strcmp(resp.content_type, "text/plain; version=0.0.4; charset=utf-8") == 0);
	CHECK(has_header(&resp, "Cache-Control: no-store"));
	CHECK(strstr((const char *)resp.body, "estrogen_email_up 1\n") != NULL);
	CHECK(strstr((const char *)resp.body, "estrogen_email_uptime_seconds 12\n") != NULL);
	CHECK(strstr((const char *)resp.body, "estrogen_email_requests_total 9\n") != NULL);
	CHECK(strstr((const char *)resp.body, "estrogen_email_allowed_total 2\n") != NULL);
	CHECK(strstr((const char *)resp.body, "estrogen_email_blocked_total 1\n") != NULL);
	CHECK(strstr((const char *)resp.body, "estrogen_email_rate_limited_total 1\n") != NULL);
	CHECK(strstr((const char *)resp.body, "estrogen_email_auth_failed_total 4\n") != NULL);
	hw_app_http_resp_free(&resp);

	/* /healthz JSON counters match */
	CHECK(dispatch_one(mod, st, "GET", "/healthz", NULL, 0, NULL, 0, &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(strstr((const char *)resp.body, "\"uptime_sec\":12") != NULL);
	CHECK(strstr((const char *)resp.body, "\"requests_total\":10") != NULL);
	CHECK(strstr((const char *)resp.body, "\"allowed_total\":2") != NULL);
	CHECK(strstr((const char *)resp.body, "\"blocked_total\":1") != NULL);
	CHECK(strstr((const char *)resp.body, "\"rate_limited_total\":1") != NULL);
	CHECK(strstr((const char *)resp.body, "\"auth_failed_total\":4") != NULL);
	hw_app_http_resp_free(&resp);

	mod->destroy(st);
	printf("  [PASS] /healthz JSON counters + /metrics Prometheus exposition & fail-closed auth\n");
}

int main(void) {
	printf("test_estrogen_email\n");
	const hw_app_module *mod = hw_app_estrogen_email_v1();
	CHECK(mod != NULL);
	CHECK(mod->abi_version == HW_APP_ABI_VERSION);
	CHECK(strcmp(mod->name, "estrogen_email") == 0);

	test_fail_closed_init(mod);
	test_http_contract(mod);
	test_scoring_parity(mod);
	test_healthz_and_metrics(mod);

	printf("test_estrogen_email: ALL PASSED\n");
	return 0;
}
