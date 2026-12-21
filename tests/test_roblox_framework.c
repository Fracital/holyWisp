/*
 * tests/test_roblox_framework.c - Unit tests & microsecond latency benchmark for the C11
 * Roblox SSR <meta> injector, bundle manifest generator, and window.__ROBLOX_BOOTSTRAP__
 * serializer.
 */
#include "holywisp/app.h"
#include "holywisp/buf.h"

#include "apps/roblox_framework.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static char *buf_to_cstr(const hw_buf *b) {
	size_t n = hw_buf_avail(b);
	char *s = malloc(n + 1);
	CHECK(s != NULL, "malloc failed");
	if (n > 0) memcpy(s, hw_buf_head(b), n);
	s[n] = '\0';
	return s;
}

static uint64_t monotonic_ns(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

// ---- Test 1: XSS escaping in HTML <meta> & inline <script> JSON -------------------------------

static void test_xss_escaping(void) {
	hw_rbx_ssr_ctx ctx;
	hw_rbx_ssr_ctx_init(&ctx);
	ctx.user.is_authenticated = true;
	ctx.user.user_id = 424242;
	ctx.user.name = "evil\"/><script>alert(1)</script>";
	ctx.user.display_name = "Bob & 'Alice' <img onerror=1>";
	ctx.user.is_premium = true;
	ctx.user.created_iso = "2020-01-01T00:00:00Z";
	ctx.page.internal_page_name = "Profile";
	ctx.page.route_path = "/users/424242/profile?x=<script>";
	ctx.page.title = "Profile </script><svg onload=alert(1)>";
	ctx.csrf_token = "tok\"en<script>/&";
	ctx.request_id = 999111;

	hw_buf meta;
	hw_buf_init(&meta);
	CHECK_EQ(hw_rbx_render_meta_tags(&ctx, &meta), 0);
	char *meta_s = buf_to_cstr(&meta);
	CHECK(strstr(meta_s, "<script>") == NULL, "raw <script> leaked into meta tags: %s", meta_s);
	CHECK(strstr(meta_s, "&quot;") != NULL, "missing &quot; escape in meta");
	CHECK(strstr(meta_s, "&lt;script&gt;") != NULL, "missing &lt;script&gt; escape in meta");
	CHECK(strstr(meta_s, "&amp;") != NULL, "missing &amp; escape in meta");
	CHECK(strstr(meta_s, "&#39;") != NULL, "missing &#39; escape in meta");
	CHECK(strstr(meta_s, "name=\"user-data\"") != NULL, "missing user-data");
	CHECK(strstr(meta_s, "data-userid=\"424242\"") != NULL, "missing data-userid");
	CHECK(strstr(meta_s, "name=\"environment-meta\"") != NULL, "missing environment-meta");
	CHECK(strstr(meta_s, "name=\"page-meta\"") != NULL, "missing page-meta");
	CHECK(strstr(meta_s, "name=\"device-meta\"") != NULL, "missing device-meta");
	CHECK(strstr(meta_s, "name=\"csrf-token\"") != NULL, "missing csrf-token");
	free(meta_s);
	hw_buf_free(&meta);

	hw_buf boot;
	hw_buf_init(&boot);
	CHECK_EQ(hw_rbx_render_bootstrap_script(&ctx, &boot), 0);
	char *boot_s = buf_to_cstr(&boot);
	const char *prefix = "<script id=\"rbx-bootstrap\">window.__ROBLOX_BOOTSTRAP__=";
	CHECK(strncmp(boot_s, prefix, strlen(prefix)) == 0, "bad bootstrap prefix");
	const char *json_start = boot_s + strlen(prefix);
	const char *suffix = ";</script>\n";
	size_t boot_len = strlen(boot_s);
	CHECK(boot_len > strlen(prefix) + strlen(suffix), "bootstrap too short");
	CHECK(strcmp(boot_s + boot_len - strlen(suffix), suffix) == 0, "bad bootstrap suffix");

	size_t json_len = boot_len - strlen(prefix) - strlen(suffix);
	char *json_only = malloc(json_len + 1);
	CHECK(json_only != NULL, "malloc");
	memcpy(json_only, json_start, json_len);
	json_only[json_len] = '\0';

	// Must never contain raw </script> or unescaped '<' / '>' inside the JSON payload.
	CHECK(strstr(json_only, "</script>") == NULL, "raw </script> breakout in bootstrap JSON!");
	CHECK(strchr(json_only, '<') == NULL, "raw '<' in bootstrap JSON!");
	CHECK(strchr(json_only, '>') == NULL, "raw '>' in bootstrap JSON!");
	CHECK(strstr(json_only, "\\u003c") != NULL, "missing \\u003c escape in bootstrap JSON");
	CHECK(hw_test_json_valid(json_only), "bootstrap payload is not valid JSON: %s", json_only);

	free(json_only);
	free(boot_s);
	hw_buf_free(&boot);

	// Also verify U+2028 / U+2029 and control characters in hw_rbx_json_escape.
	hw_buf esc;
	hw_buf_init(&esc);
	const char tricky[] = "a\xE2\x80\xA8"
	                      "b\xE2\x80\xA9"
	                      "c\x01\n\t";
	CHECK_EQ(hw_rbx_json_escape(&esc, tricky, sizeof(tricky) - 1), 0);
	char *esc_s = buf_to_cstr(&esc);
	CHECK(strstr(esc_s, "\\u2028") != NULL, "missing \\u2028 escape");
	CHECK(strstr(esc_s, "\\u2029") != NULL, "missing \\u2029 escape");
	CHECK(strstr(esc_s, "\\u0001") != NULL, "missing control char escape");
	free(esc_s);
	hw_buf_free(&esc);

	printf("ok test_xss_escaping\n");
}

// ---- Test 2: User-Agent device classification -------------------------------------------------

static void test_device_detection(void) {
	hw_rbx_device_meta d;

	hw_rbx_detect_device("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 Chrome/131.0", &d);
	CHECK(strcmp(d.device_type, "computer") == 0, "linux device_type=%s", d.device_type);
	CHECK(strcmp(d.os_name, "linux") == 0, "linux os=%s", d.os_name);
	CHECK(d.is_desktop && !d.is_phone && !d.is_tablet && !d.is_console, "linux flags");

	hw_rbx_detect_device("Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) Mobile/15E148", &d);
	CHECK(strcmp(d.device_type, "phone") == 0, "iphone device_type=%s", d.device_type);
	CHECK(strcmp(d.os_name, "ios") == 0, "iphone os=%s", d.os_name);
	CHECK(d.is_phone && d.is_touch && !d.is_desktop, "iphone flags");

	hw_rbx_detect_device("Mozilla/5.0 (iPad; CPU OS 18_0 like Mac OS X) AppleWebKit/605.1.15", &d);
	CHECK(strcmp(d.device_type, "tablet") == 0, "ipad device_type=%s", d.device_type);
	CHECK(d.is_tablet && d.is_touch && !d.is_desktop, "ipad flags");

	hw_rbx_detect_device("Mozilla/5.0 (Windows NT 10.0; Win64; x64; Xbox; Xbox One) RobloxApp/2.650", &d);
	CHECK(strcmp(d.device_type, "console") == 0, "xbox device_type=%s", d.device_type);
	CHECK(d.is_console && d.is_in_app && !d.is_desktop, "xbox flags");

	printf("ok test_device_detection\n");
}

// ---- Test 3: Bundle manifest & HTML </head> injection -----------------------------------------

static void test_inject_head_and_manifest(void) {
	hw_rbx_ssr_ctx ctx;
	hw_rbx_ssr_ctx_init(&ctx);
	ctx.page.internal_page_name = "GameDetail";
	ctx.page.route_path = "/games/1818/Classic-Crossroads";
	ctx.page.title = "Classic: Crossroads";
	ctx.csrf_token = "csrf_abc123";
	ctx.emit_bundle_tags = true;

	hw_buf man;
	hw_buf_init(&man);
	CHECK_EQ(hw_rbx_render_bundle_manifest_json(&ctx, &man), 0);
	char *man_s = buf_to_cstr(&man);
	CHECK(hw_test_json_valid(man_s), "invalid manifest JSON: %s", man_s);
	CHECK(strstr(man_s, "\"ShellRuntime\"") != NULL, "missing ShellRuntime bundle");
	CHECK(strstr(man_s, "\"GameDetailPage\"") != NULL, "missing GameDetailPage bundle");
	CHECK(strstr(man_s, "\"WasmPlayerIsland\"") != NULL, "missing WasmPlayerIsland lazy bundle");
	CHECK(strstr(man_s, "\"omniBundleUrl\":\"\\/roblox\\/omni-bundle\"") != NULL, "missing omniBundleUrl");
	free(man_s);
	hw_buf_free(&man);

	const char *tmpl = "<!doctype html><html><head><meta charset=\"utf-8\"><title>X</title></HEAD>"
	                   "<body><main id=\"container-main\"></main></body></html>";
	hw_buf out;
	hw_buf_init(&out);
	CHECK_EQ(hw_rbx_inject_head(tmpl, strlen(tmpl), &ctx, &out), 0);
	char *out_s = buf_to_cstr(&out);
	const char *meta_pos = strstr(out_s, "<meta name=\"page-meta\"");
	const char *boot_pos = strstr(out_s, "window.__ROBLOX_BOOTSTRAP__=");
	const char *head_end = strstr(out_s, "</HEAD>");
	CHECK(meta_pos != NULL && boot_pos != NULL && head_end != NULL, "missing injected sections");
	CHECK(meta_pos < boot_pos && boot_pos < head_end, "injection order wrong");
	CHECK(strstr(out_s, "data-bundlename=\"GameDetailPage\"") != NULL, "missing eager bundle script tag");
	// Lazy island should NOT be emitted as an eager <script> tag, only in manifest JSON.
	CHECK(strstr(out_s, "data-bundlename=\"WasmPlayerIsland\"") == NULL, "lazy bundle emitted eagerly");
	free(out_s);
	hw_buf_free(&out);

	printf("ok test_inject_head_and_manifest\n");
}

// ---- Test 4: holyWisp HTTP app module dispatch ------------------------------------------------

static void test_http_app_module(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_framework_v1(), &host, err, sizeof(err)), 0);

	hw_app_header hdrs[1] = {{"User-Agent", "Mozilla/5.0 (iPhone; CPU iPhone OS 18_0) Mobile"}};
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/roblox/framework/bootstrap";
	req.query = "page=Catalog&route=/catalog";
	req.headers = hdrs;
	req.header_count = 1;

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL && resp.body_len > 0, "empty response");

	char *body_s = malloc(resp.body_len + 1);
	CHECK(body_s != NULL, "malloc");
	memcpy(body_s, resp.body, resp.body_len);
	body_s[resp.body_len] = '\0';
	CHECK(hw_test_json_valid(body_s), "invalid HTTP bootstrap JSON: %s", body_s);
	CHECK(strstr(body_s, "\"internalPageName\":\"Catalog\"") != NULL, "missing Catalog page");
	CHECK(strstr(body_s, "\"deviceType\":\"phone\"") != NULL, "missing phone device");
	CHECK(strstr(body_s, "\"CatalogPage\"") != NULL, "missing CatalogPage bundle");
	free(body_s);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_http_app_module\n");
}

// ---- Test 5: Latency benchmark (< 50 us per request) ------------------------------------------

static void test_inject_latency_under_50us(void) {
	// Realistic ~4 KiB Astro shell HTML document.
	char html[4096];
	int pos = snprintf(html, sizeof(html),
	                   "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
	                   "<title>Top Roblox Games</title></head><body><main id=\"container-main\">");
	CHECK(pos > 0 && (size_t)pos < sizeof(html) - 64, "snprintf");
	while ((size_t)pos < sizeof(html) - 32) {
		html[pos++] = ' ';
	}
	memcpy(html + pos, "</main></body></html>", 22);
	size_t html_len = (size_t)pos + 21;

	hw_rbx_ssr_ctx ctx;
	hw_rbx_ssr_ctx_init(&ctx);
	ctx.user.is_authenticated = true;
	ctx.user.user_id = 156;
	ctx.user.name = "Builderman";
	ctx.user.display_name = "Builderman";
	ctx.user.is_premium = true;
	ctx.page.internal_page_name = "GameCarousel";
	ctx.page.route_path = "/charts";
	ctx.page.title = "Top Roblox Games";
	ctx.csrf_token = "QIuTnSDJdn/v";
	ctx.request_id = 1;
	ctx.emit_bundle_tags = true;

	hw_buf out;
	hw_buf_init(&out);

	// Warmup
	for (int i = 0; i < 200; i++) {
		hw_buf_clear(&out);
		CHECK_EQ(hw_rbx_inject_head(html, html_len, &ctx, &out), 0);
	}

	const int iters = 10000;
	uint64_t t0 = monotonic_ns();
	for (int i = 0; i < iters; i++) {
		ctx.request_id = (uint64_t)(i + 1);
		hw_buf_clear(&out);
		CHECK_EQ(hw_rbx_inject_head(html, html_len, &ctx, &out), 0);
	}
	uint64_t elapsed_ns = monotonic_ns() - t0;
	double avg_us = (double)elapsed_ns / ((double)iters * 1000.0);

	printf("ok test_inject_latency_under_50us (%.2f us/req over %d iters, out=%zu B)\n", avg_us, iters,
	       hw_buf_avail(&out));
	CHECK(avg_us < 50.0, "SSR inject too slow: %.2f us/req (budget < 50 us)", avg_us);
	hw_buf_free(&out);
}

int main(void) {
	test_xss_escaping();
	test_device_detection();
	test_inject_head_and_manifest();
	test_http_app_module();
	test_inject_latency_under_50us();
	return 0;
}
