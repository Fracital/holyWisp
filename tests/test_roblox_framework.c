/*
 * tests/test_roblox_framework.c - Unit tests & microsecond latency benchmark for the C11
 * Roblox SSR <meta> injector, bundle manifest generator, and window.__ROBLOX_BOOTSTRAP__
 * serializer.
 */
#include "holywisp/app.h"
#include "holywisp/buf.h"

#include "apps/roblox_framework.h"
#include "apps/roblox_web.h"
#include "test.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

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

static int resp_has_header(const hw_app_http_resp *resp, const char *exact_line) {
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strcmp(resp->extra_headers[i], exact_line) == 0) return 1;
	}
	return 0;
}

static int resp_has_header_prefix(const hw_app_http_resp *resp, const char *prefix) {
	size_t n = strlen(prefix);
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strncasecmp(resp->extra_headers[i], prefix, n) == 0) return 1;
	}
	return 0;
}

static void write_small_file(const char *path, const char *data) {
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL, "fopen %s failed", path);
	size_t n = strlen(data);
	size_t wn = fwrite(data, 1, n, f);
	CHECK_EQ(wn, n);
	int rc = fclose(f);
	CHECK_EQ(rc, 0);
}

// ---- Test 6: roblox_web CDN sidecar mutable-shim Cache-Control & Accept-Encoding q=0 ---------

static void test_roblox_web_cdn_sidecar_cache_and_q0(void) {
	char dir_tmpl[] = "/tmp/hw_rw_cdn_XXXXXX";
	char *cdn_dir = mkdtemp(dir_tmpl);
	CHECK(cdn_dir != NULL, "mkdtemp failed");

	char f_loader[256], f_loader_br[256], f_loader_gz[256], f_wasm[256], f_wasm_br[256];
	snprintf(f_loader, sizeof(f_loader), "%s/WasmLoader.js", cdn_dir);
	snprintf(f_loader_br, sizeof(f_loader_br), "%s/WasmLoader.js.br", cdn_dir);
	snprintf(f_loader_gz, sizeof(f_loader_gz), "%s/WasmLoader.js.gz", cdn_dir);
	snprintf(f_wasm, sizeof(f_wasm), "%s/engine.wasm", cdn_dir);
	snprintf(f_wasm_br, sizeof(f_wasm_br), "%s/engine.wasm.br", cdn_dir);

	write_small_file(f_loader, "console.log('loader');\n");
	write_small_file(f_loader_br, "br-loader-bytes");
	write_small_file(f_loader_gz, "gz-loader-bytes");
	write_small_file(f_wasm, "wasm-raw-bytes");
	write_small_file(f_wasm_br, "wasm-br-bytes");

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	char arg[320];
	snprintf(arg, sizeof(arg), "cdn_dir=%s", cdn_dir);
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. Mutable shim with Accept-Encoding: br, gzip must keep max-age=60 (NOT immutable).
	hw_app_header hdr_br[1] = {{"Accept-Encoding", "br, gzip"}};
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/rbx/cdn/WasmLoader.js";
	req.headers = hdr_br;
	req.header_count = 1;

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp_has_header(&resp, "Content-Encoding: br"), "expected brotli sidecar");
	CHECK(resp_has_header(&resp, "Cache-Control: public, max-age=60"),
	      "mutable shim sidecar must not be cached as immutable");
	hw_app_http_resp_free(&resp);

	// 2. Accept-Encoding with br;q=0 must skip .br and pick .gz, still with max-age=60.
	hw_app_header hdr_q0[1] = {{"Accept-Encoding", "zstd;q=0, br;q=0.0, gzip;q=0.8"}};
	req.headers = hdr_q0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp_has_header(&resp, "Content-Encoding: gzip"), "expected gzip after br;q=0");
	CHECK(resp_has_header(&resp, "Cache-Control: public, max-age=60"), "expected max-age=60 on gz shim");
	hw_app_http_resp_free(&resp);

	// 3. Immutable engine.wasm with br;q=0.000 must serve uncompressed and immutable.
	hw_app_header hdr_none[1] = {{"Accept-Encoding", "br;q=0.000"}};
	req.path = "/rbx/cdn/engine.wasm";
	req.headers = hdr_none;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(!resp_has_header_prefix(&resp, "Content-Encoding:"), "must not send br when br;q=0.000");
	CHECK(resp_has_header(&resp, "Cache-Control: public, max-age=31536000, immutable"),
	      "expected immutable cache header for wasm");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	unlink(f_loader);
	unlink(f_loader_br);
	unlink(f_loader_gz);
	unlink(f_wasm);
	unlink(f_wasm_br);
	rmdir(cdn_dir);
	printf("ok test_roblox_web_cdn_sidecar_cache_and_q0\n");
}

// ---- Test 7: roblox_web 405 Allow/security headers, /content/ enforce_host, builtin template --

static void test_roblox_web_405_and_host_enforcement(void) {
	char dir_tmpl[] = "/tmp/hw_rw_host_XXXXXX";
	char *cdn_dir = mkdtemp(dir_tmpl);
	CHECK(cdn_dir != NULL, "mkdtemp failed");

	char content_dir[256], f_txt[300];
	snprintf(content_dir, sizeof(content_dir), "%s/content", cdn_dir);
	CHECK_EQ(mkdir(content_dir, 0755), 0);
	snprintf(f_txt, sizeof(f_txt), "%s/hello.txt", content_dir);
	write_small_file(f_txt, "hello-content\n");

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	char arg[384];
	snprintf(arg, sizeof(arg), "enforce_host=1;frontend_host=roblox.int.eli.gift;cdn_dir=%s", cdn_dir);
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. /content/ must respect enforce_host=1.
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/content/hello.txt";
	req.host = "evil.example";

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 403);
	CHECK(resp_has_header(&resp, "X-Content-Type-Options: nosniff"), "missing nosniff on 403");
	CHECK(resp_has_header(&resp, "Cache-Control: no-store"), "missing no-store on 403");
	hw_app_http_resp_free(&resp);

	req.host = "roblox.int.eli.gift";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);

	// 2. 405 on health, config, shell, asset_rel must include Allow, security headers, and valid JSON.
	const char *ro_paths[] = {"/roblox-web/health", "/roblox-web/config", "/home", "/roblox-web/app.js"};
	for (size_t i = 0; i < sizeof(ro_paths) / sizeof(ro_paths[0]); i++) {
		req.method = "POST";
		req.path = ro_paths[i];
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 405);
		CHECK(resp_has_header(&resp, "Allow: GET, HEAD"), "missing Allow on %s", ro_paths[i]);
		CHECK(resp_has_header(&resp, "X-Content-Type-Options: nosniff"), "missing nosniff on %s", ro_paths[i]);
		CHECK(resp_has_header(&resp, "Cache-Control: no-store"), "missing no-store on %s", ro_paths[i]);
		CHECK(resp.body != NULL && resp.body_len > 0, "missing JSON body on 405 for %s", ro_paths[i]);
		hw_app_http_resp_free(&resp);
	}

	// 3. 405 on rewrite rules must include exact Allow header for that rule.
	req.method = "DELETE";
	req.path = "/rbx/cdn/foo.js";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 405);
	CHECK(resp_has_header(&resp, "Allow: GET, HEAD"), "expected Allow: GET, HEAD on cdn rule");
	CHECK(resp_has_header(&resp, "Cache-Control: no-store"), "expected no-store on cdn 405");
	hw_app_http_resp_free(&resp);

	req.method = "PATCH";
	req.path = "/rbx/join/v1/join-game";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 405);
	CHECK(resp_has_header(&resp, "Allow: GET, POST"), "expected Allow: GET, POST on join rule");
	hw_app_http_resp_free(&resp);

	// 4. Builtin template place HEAD/GET must include security headers.
	req.method = "HEAD";
	req.path = "/rbx/assetdelivery/v1/asset/";
	req.query = "id=95206881";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp_has_header(&resp, "X-Content-Type-Options: nosniff"), "missing nosniff on template place");
	CHECK(resp_has_header(&resp, "Cross-Origin-Resource-Policy: same-origin"), "missing CORP on template place");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	unlink(f_txt);
	rmdir(content_dir);
	rmdir(cdn_dir);
	printf("ok test_roblox_web_405_and_host_enforcement\n");
}

// ---- Test 8: roblox_web exact asset query parsing & contentdelivery rule header --------------

static void test_roblox_web_asset_query_and_rule_headers(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "upstream_scheme=http;upstream_assetdelivery=127.0.0.1:1;upstream_contentdelivery=127.0.0.1:1;"
	           "upstream_timeout_ms=500";
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. contentdelivery ?hash= short-circuit must report X-Roblox-Upstream-Rule: contentdelivery.
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/rbx/contentdelivery/v1/asset/";
	req.query = "hash=0123456789abcdef0123456789abcdef";

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 404);
	CHECK(resp_has_header(&resp, "X-Roblox-Upstream-Rule: contentdelivery"),
	      "expected contentdelivery rule header on hash-unavailable");
	CHECK(resp_has_header(&resp, "X-Roblox-Cache: hash-unavailable"), "expected hash-unavailable header");
	hw_app_http_resp_free(&resp);

	// 2. contentdelivery legacy Slingshot id=94689376 must report X-Roblox-Upstream-Rule: contentdelivery.
	req.query = "id=94689376";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 404);
	CHECK(resp_has_header(&resp, "X-Roblox-Upstream-Rule: contentdelivery"),
	      "expected contentdelivery rule header on auth-required-unavailable");
	CHECK(resp_has_header(&resp, "X-Roblox-Cache: auth-required-unavailable"), "expected auth-required-unavailable");
	hw_app_http_resp_free(&resp);

	// 3. Substring id=946893761 must NOT falsely match legacy id 94689376 (hits 127.0.0.1:1 -> 502).
	req.path = "/rbx/assetdelivery/v1/asset/";
	req.query = "id=946893761";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK(!resp_has_header(&resp, "X-Roblox-Cache: auth-required-unavailable"),
	      "substring id=946893761 falsely matched legacy id=94689376");
	CHECK_EQ(resp.status, 502);
	hw_app_http_resp_free(&resp);

	// 4. Trailing garbage id=95206881abc must NOT falsely match template 95206881.
	req.query = "id=95206881abc";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK(!resp_has_header(&resp, "X-Roblox-Cache: builtin-baseplate"),
	      "malformed id=95206881abc falsely matched template 95206881");
	CHECK(!resp_has_header(&resp, "X-Roblox-Cache: local-template"),
	      "malformed id=95206881abc falsely matched local template 95206881");
	CHECK_EQ(resp.status, 502);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_asset_query_and_rule_headers\n");
}

// ---- Test 9: Studio /studio/e.png beacon & /login/negotiate.ashx auth negotiation (@vinegar #49)

static void test_roblox_web_studio_beacon_and_negotiate(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. GET /studio/e.png must return 200 image/png with valid PNG signature (not HTML SPA shell).
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/studio/e.png";
	req.host = "www.roblox.com";

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strcmp(resp.content_type, "image/png") == 0, "expected image/png, got %s", resp.content_type);
	CHECK(resp.body != NULL && resp.body_len == 70, "expected 70-byte 1x1 PNG, got %zu", resp.body_len);
	CHECK(resp.body[0] == 0x89 && resp.body[1] == 'P' && resp.body[2] == 'N' && resp.body[3] == 'G',
	      "invalid PNG magic bytes");
	CHECK(resp_has_header(&resp, "X-Roblox-Telemetry: beacon"), "missing beacon header");
	CHECK(resp_has_header(&resp, "Cache-Control: no-store"), "missing no-store on beacon");
	hw_app_http_resp_free(&resp);

	// 2. HEAD /studio/e.png must report head_content_length=70 with empty body.
	req.method = "HEAD";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.has_head_len, 1);
	CHECK_EQ(resp.head_content_length, 70ULL);
	CHECK_EQ(resp.body_len, 0U);
	hw_app_http_resp_free(&resp);

	// 3. GET /login/negotiate.ashx?suggest=test must return 200 + Set-Cookie: .ROBLOSECURITY=... (not HTML).
	req.method = "GET";
	req.path = "/login/negotiate.ashx";
	req.query = "suggest=test";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strncmp(resp.content_type, "text/plain", 10) == 0, "expected text/plain, got %s", resp.content_type);
	CHECK_EQ(resp.body_len, 0U);
	CHECK(resp_has_header_prefix(&resp, "Set-Cookie: .ROBLOSECURITY="), "missing .ROBLOSECURITY Set-Cookie");
	CHECK(resp_has_header(&resp, "Cache-Control: no-store"), "missing no-store on negotiate");
	hw_app_http_resp_free(&resp);

	// 4. Case-insensitive /Login/RequestAuth.ashx returns ticket URL on loopback HTTP.
	req.path = "/Login/RequestAuth.ashx";
	req.query = NULL;
	req.host = "127.0.0.1:18880";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL && resp.body_len > 0, "expected ticket URL body");
	CHECK(strstr((const char *)resp.body, "http://127.0.0.1:18880/Login/Negotiate.ashx?suggest=") != NULL,
	      "unexpected RequestAuth body");
	hw_app_http_resp_free(&resp);

	// 5. Unknown .ashx under /login/ must NOT be swallowed as HTML SPA shell.
	req.path = "/login/unknown.ashx";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 0);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_studio_beacon_and_negotiate\n");
}

// ---- Test 10: CORS OPTIONS preflight (trusted vs untrusted Origin) & .mjs/.webp MIME types ----

static void test_roblox_web_cors_options_and_mime(void) {
	char dir_tmpl[] = "/tmp/hw_rw_mime_XXXXXX";
	char *cdn_dir = mkdtemp(dir_tmpl);
	CHECK(cdn_dir != NULL, "mkdtemp failed");

	char f_mjs[256], f_webp[256];
	snprintf(f_mjs, sizeof(f_mjs), "%s/module.mjs", cdn_dir);
	snprintf(f_webp, sizeof(f_webp), "%s/thumb.webp", cdn_dir);
	write_small_file(f_mjs, "export const ok = true;\n");
	write_small_file(f_webp, "RIFFxxxxWEBP");

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	char arg[384];
	snprintf(arg, sizeof(arg), "frontend_host=roblox.int.eli.gift;cdn_dir=%s", cdn_dir);
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. OPTIONS preflight from trusted frontend_host returns 204 with ACAO + ACAM + Vary: Origin.
	hw_app_header hdr_ok[1] = {{"Origin", "https://roblox.int.eli.gift"}};
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "OPTIONS";
	req.path = "/rbx/api/v1/users";
	req.headers = hdr_ok;
	req.header_count = 1;

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 204);
	CHECK(resp_has_header(&resp, "Access-Control-Allow-Origin: https://roblox.int.eli.gift"),
	      "missing ACAO for trusted origin");
	CHECK(resp_has_header(&resp, "Access-Control-Allow-Credentials: true"), "missing ACAC");
	CHECK(resp_has_header(&resp, "Vary: Origin"), "missing Vary: Origin");
	CHECK(resp_has_header_prefix(&resp, "Access-Control-Allow-Methods: GET, HEAD, POST"), "missing ACAM");
	hw_app_http_resp_free(&resp);

	// 2. OPTIONS preflight from untrusted origin must NOT echo ACAO.
	hw_app_header hdr_evil[1] = {{"Origin", "https://evil.example"}};
	req.headers = hdr_evil;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 204);
	CHECK(!resp_has_header_prefix(&resp, "Access-Control-Allow-Origin:"),
	      "must not reflect untrusted Origin in ACAO");
	CHECK(resp_has_header(&resp, "Vary: Origin"), "missing Vary: Origin on rejected origin");
	hw_app_http_resp_free(&resp);

	// 3. .mjs and .webp served from cdn_dir get proper MIME types (not application/octet-stream).
	req.method = "GET";
	req.headers = NULL;
	req.header_count = 0;
	req.path = "/rbx/cdn/module.mjs";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strcmp(resp.content_type, "application/javascript; charset=utf-8") == 0, "bad .mjs mime: %s",
	      resp.content_type);
	hw_app_http_resp_free(&resp);

	req.path = "/rbx/cdn/thumb.webp";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strcmp(resp.content_type, "image/webp") == 0, "bad .webp mime: %s", resp.content_type);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	unlink(f_mjs);
	unlink(f_webp);
	rmdir(cdn_dir);
	printf("ok test_roblox_web_cors_options_and_mime\n");
}

// ---- Test 11: SPA shell must not swallow Studio API JSON routes & POST /studio/e.png ----------

static void test_roblox_web_spa_exclusions_and_post_beacon(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. Studio JSON / account-info endpoints under SPA prefixes must pass through (return 0).
	const char *passthrough[] = {
	    "/my/settings/json",
	    "/my/account/json",
	    "/my/economy-status",
	    "/users/account-info",
	    "/games/list-json",
	    "/games/getgameinstancesjson",
	    "/catalog/json",
	    "/games/1818/data.json",
	};
	for (size_t i = 0; i < sizeof(passthrough) / sizeof(passthrough[0]); i++) {
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "GET";
		req.path = passthrough[i];
		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 0);
		hw_app_http_resp_free(&resp);
	}

	// 2. Real SPA deep links still return 200 HTML shell.
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/my/account";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strncmp(resp.content_type, "text/html", 9) == 0, "expected HTML for /my/account");
	hw_app_http_resp_free(&resp);

	// 3. POST /studio/e.png returns 200 image/png beacon (not 405).
	req.method = "POST";
	req.path = "/studio/e.png";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strcmp(resp.content_type, "image/png") == 0, "expected image/png on POST /studio/e.png");
	CHECK(resp_has_header(&resp, "X-Roblox-Telemetry: beacon"), "missing beacon header on POST");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_spa_exclusions_and_post_beacon\n");
}

// ---- Test 12: gamejoin null gameId JSON bug, private/reserved join, POST negotiate body -------

static void test_roblox_web_gamejoin_and_negotiate_post(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. gameId:null followed by another key must NOT steal the next key name as jobId!
	const char *join_body = "{\"placeId\":4242,\"gameId\":null,\"isTeleport\":false,\"browserTrackerId\":\"bt1\"}";
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "POST";
	req.path = "/rbx/join/v1/join-game";
	req.body = (const uint8_t *)join_body;
	req.body_len = strlen(join_body);

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL && resp.body_len > 0, "empty gamejoin response");
	char *jb = malloc(resp.body_len + 1);
	CHECK(jb != NULL, "malloc");
	memcpy(jb, resp.body, resp.body_len);
	jb[resp.body_len] = '\0';
	CHECK(hw_test_json_valid(jb), "invalid gamejoin JSON: %s", jb);
	CHECK(strstr(jb, "\"jobId\":\"local-room-4242\"") != NULL, "gameId:null corrupted jobId: %s", jb);
	CHECK(strstr(jb, "\"jobId\":\"isTeleport\"") == NULL, "next JSON key leaked into jobId");
	free(jb);
	hw_app_http_resp_free(&resp);

	// 2. /v1/join-private-game and /v1/join-reserved-game are intercepted locally (with query placeId).
	req.method = "GET";
	req.path = "/rbx/join/v1/join-private-game";
	req.query = "placeId=9001";
	req.body = NULL;
	req.body_len = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp_has_header(&resp, "X-Roblox-Local-Stub: gamejoin"), "expected local gamejoin stub");
	CHECK(strstr((const char *)resp.body, "\"PlaceId\":9001") != NULL, "expected query placeId=9001");
	hw_app_http_resp_free(&resp);

	// 3. POST /login/negotiate.ashx with form-encoded dotted JWT-like suggest in body.
	const char *neg_body = "suggest=eyJ0eXAi.eyJzdWI.sig_123";
	req.method = "POST";
	req.path = "/login/negotiate.ashx";
	req.query = NULL;
	req.body = (const uint8_t *)neg_body;
	req.body_len = strlen(neg_body);
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp_has_header_prefix(&resp, "Set-Cookie: .ROBLOSECURITY=_|WARNING:-DO-NOT-SHARE-THIS|--hw_studio_eyJ0eXAi"),
	      "POST negotiate did not honor dotted suggest token");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_gamejoin_and_negotiate_post\n");
}

// ---- Test 13: safe_upstream_target hardening (#/%00/%0d/%0a), HEAD lengths, custom private_url

static void test_roblox_web_target_hardening_and_head_lengths(void) {
	char dir_tmpl[] = "/tmp/hw_rw_priv_XXXXXX";
	char *cdn_dir = mkdtemp(dir_tmpl);
	CHECK(cdn_dir != NULL, "mkdtemp failed");

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	char arg[384];
	snprintf(arg, sizeof(arg), "private_url=/studio-priv;cdn_dir=%s;static_dir=%s", cdn_dir, cdn_dir);
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. Unsafe encoded CRLF / NUL / fragment in upstream path or query must be rejected with 400.
	const struct {
		const char *path;
		const char *query;
	} bad_targets[] = {
	    {"/studio-priv/api/v1/users#frag", NULL},
	    {"/studio-priv/api/v1/users", "a=1%0d%0aX-Injected:1"},
	    {"/studio-priv/api/v1/users", "a=1%0aX-Evil:1"},
	    {"/studio-priv/api/v1/users", "a=1%00"},
	};
	for (size_t i = 0; i < sizeof(bad_targets) / sizeof(bad_targets[0]); i++) {
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "GET";
		req.path = bad_targets[i].path;
		req.query = bad_targets[i].query;
		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 400);
		hw_app_http_resp_free(&resp);
	}

	// Direct module dispatch for percent-encoded NUL/CRLF in path (bypassing registry path normalizer).
	const hw_app_module *rw_mod = hw_app_roblox_web_v1();
	void *rw_st = rw_mod->init(&host, err, sizeof(err));
	CHECK(rw_st != NULL, "roblox_web init failed");
	const char *bad_raw_paths[] = {"/studio-priv/api/v1/users%0d%0aX-Injected:1", "/studio-priv/api/v1/users%00"};
	for (size_t i = 0; i < sizeof(bad_raw_paths) / sizeof(bad_raw_paths[0]); i++) {
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "GET";
		req.path = bad_raw_paths[i];
		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(rw_mod->on_http(rw_st, &req, &resp), 1);
		CHECK_EQ(resp.status, 400);
		hw_app_http_resp_free(&resp);
	}
	rw_mod->destroy(rw_st);

	// 2. HEAD on health, config, shell fallback, and builtin WasmLoader must set head_content_length > 0 & empty body.
	const char *head_paths[] = {"/studio-priv/health", "/studio-priv/config", "/home",
	                            "/studio-priv/cdn/WasmLoader.js"};
	for (size_t i = 0; i < sizeof(head_paths) / sizeof(head_paths[0]); i++) {
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "HEAD";
		req.path = head_paths[i];
		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK_EQ(resp.body_len, 0U);
		CHECK_EQ(resp.has_head_len, 1);
		CHECK(resp.head_content_length > 0, "expected head_content_length > 0 on %s", head_paths[i]);
		if (strcmp(head_paths[i], "/home") == 0) {
			CHECK(resp_has_header_prefix(&resp, "Link: </studio-priv/clientsettingscdn/ClientSettings.json>"),
			      "Link preload header must use configured private_url");
		}
		hw_app_http_resp_free(&resp);
	}

	hw_app_registry_free(reg);
	rmdir(cdn_dir);
	printf("ok test_roblox_web_target_hardening_and_head_lengths\n");
}

// ---- Test 14: OPTIONS preflight on health/config/login.ashx & HEAD CDN file_fd cleanup --------

static void test_roblox_web_options_and_head_fd_cleanup(void) {
	char dir_tmpl[] = "/tmp/hw_rw_opt_XXXXXX";
	char *cdn_dir = mkdtemp(dir_tmpl);
	CHECK(cdn_dir != NULL, "mkdtemp failed");

	char f_js[256];
	snprintf(f_js, sizeof(f_js), "%s/app.js", cdn_dir);
	write_small_file(f_js, "console.log('hi');\n");

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	char arg[384];
	snprintf(arg, sizeof(arg), "frontend_host=roblox.int.eli.gift;cdn_dir=%s", cdn_dir);
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. OPTIONS preflight on health, config, and /login/negotiate.ashx returns 204 with CORS headers.
	hw_app_header hdr_ok[1] = {{"Origin", "https://roblox.int.eli.gift"}};
	const char *opt_paths[] = {"/roblox-web/health", "/roblox-web/config", "/login/negotiate.ashx"};
	for (size_t i = 0; i < sizeof(opt_paths) / sizeof(opt_paths[0]); i++) {
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "OPTIONS";
		req.path = opt_paths[i];
		req.headers = hdr_ok;
		req.header_count = 1;
		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 204);
		CHECK(resp_has_header(&resp, "Access-Control-Allow-Origin: https://roblox.int.eli.gift"),
		      "missing ACAO on OPTIONS %s", opt_paths[i]);
		CHECK(resp_has_header(&resp, "Vary: Origin"), "missing Vary on OPTIONS %s", opt_paths[i]);
		hw_app_http_resp_free(&resp);
	}

	// 2. HEAD on CDN file must close file_fd (-1) and populate head_content_length.
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "HEAD";
	req.path = "/rbx/cdn/app.js";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.file_fd, -1);
	CHECK_EQ(resp.has_head_len, 1);
	CHECK_EQ(resp.head_content_length, 19ULL);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	unlink(f_js);
	rmdir(cdn_dir);
	printf("ok test_roblox_web_options_and_head_fd_cleanup\n");
}

// ---- Test 15: rewrite rule table invariants, strict host/port validation, cookie trimming -----

static void test_roblox_web_rules_and_host_validation(void) {
	size_t count = 0;
	const hw_roblox_web_rule *rules = hw_roblox_web_rules(&count);
	CHECK(rules != NULL && count > 0 && count <= HW_ROBLOX_WEB_MAX_RULES, "invalid rule count %zu", count);

	for (size_t i = 0; i < count; i++) {
		CHECK(rules[i].name != NULL && rules[i].name[0] != '\0', "empty rule name at %zu", i);
		CHECK(rules[i].default_host != NULL && rules[i].default_host[0] != '\0', "empty default_host at %zu", i);
		CHECK(rules[i].allowed_methods != 0, "zero allowed_methods for %s", rules[i].name);
		const hw_roblox_web_rule *found = hw_roblox_web_find_rule(rules[i].name, strlen(rules[i].name));
		CHECK(found == &rules[i], "duplicate or broken lookup for %s", rules[i].name);
		if (strcmp(rules[i].category, "telemetry") == 0) {
			CHECK_EQ(rules[i].telemetry_blackhole, 1);
		}
	}
	CHECK(hw_roblox_web_find_rule("nonexistent_rule", 16) == NULL, "unexpected match for nonexistent rule");

	// Invalid frontend_host values (port > 65535, port 0, leading dot) must be ignored (keep default).
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "frontend_host=bad.host:99999;frontend_host=.leading.dot;frontend_host=zero.port:0";
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/roblox-web/config";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "\"frontendHost\":\"roblox.int.eli.gift\"") != NULL,
	      "malformed frontend_host should have been rejected");
	hw_app_http_resp_free(&resp);

	// Cookie with trailing whitespace before ';' must still parse roomId cleanly in gamejoin.
	hw_app_header hdr_ck[1] = {{"Cookie", "rbx_play_join=roomId=room_trim_77 ; other=1"}};
	req.method = "POST";
	req.path = "/rbx/join/v1/join-game";
	req.headers = hdr_ck;
	req.header_count = 1;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "\"jobId\":\"room_trim_77\"") != NULL,
	      "trailing cookie whitespace broke roomId extraction");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_rules_and_host_validation\n");
}

// ---- Test 16: HEAD on telemetry blackhole & policy stub, static asset Cache-Control -----------

static void test_roblox_web_head_stubs_and_static_cache(void) {
	char dir_tmpl[] = "/tmp/hw_rw_static_XXXXXX";
	char *static_dir = mkdtemp(dir_tmpl);
	CHECK(static_dir != NULL, "mkdtemp failed");

	char f_css[256];
	snprintf(f_css, sizeof(f_css), "%s/app.css", static_dir);
	write_small_file(f_css, "body{margin:0}\n");

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	char arg[320];
	snprintf(arg, sizeof(arg), "static_dir=%s", static_dir);
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. HEAD /rbx/ecsv2/v2/batch returns 200 with head_content_length=3, empty body, blackhole header.
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "HEAD";
	req.path = "/rbx/ecsv2/v2/batch";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, 0U);
	CHECK_EQ(resp.has_head_len, 1);
	CHECK_EQ(resp.head_content_length, 3ULL);
	CHECK(resp_has_header(&resp, "X-Roblox-Telemetry: blackholed"), "missing blackhole header");
	hw_app_http_resp_free(&resp);

	// 2. HEAD /rbx/api/guac-v2/v1/bundles/studio returns 200 with head_content_length > 0, empty body.
	req.path = "/rbx/api/guac-v2/v1/bundles/studio";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, 0U);
	CHECK_EQ(resp.has_head_len, 1);
	CHECK(resp.head_content_length > 100ULL, "expected policy stub head_content_length");
	CHECK(resp_has_header(&resp, "X-Roblox-Local-Stub: policy"), "missing policy stub header");
	hw_app_http_resp_free(&resp);

	// 3. Static shell asset /roblox-web/app.css gets Cache-Control: public, max-age=300.
	req.method = "GET";
	req.path = "/roblox-web/app.css";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp_has_header(&resp, "Cache-Control: public, max-age=300"), "missing Cache-Control on static asset");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	unlink(f_css);
	rmdir(static_dir);
	printf("ok test_roblox_web_head_stubs_and_static_cache\n");
}

// ---- Test 17: Studio PascalCase gamejoin (PlaceId/GameId) & case-insensitive Suggest= ---------

static void test_roblox_web_studio_casing_parity(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. Studio PascalCase {"PlaceId": 7777, "GameId": "studio-job-9"} in gamejoin body.
	const char *join_body = "{\"PlaceId\":7777,\"GameId\":\"studio-job-9\"}";
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "POST";
	req.path = "/rbx/join/v1/join-game";
	req.body = (const uint8_t *)join_body;
	req.body_len = strlen(join_body);

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "\"PlaceId\":7777") != NULL,
	      "PascalCase PlaceId not parsed");
	CHECK(strstr((const char *)resp.body, "\"jobId\":\"studio-job-9\"") != NULL, "PascalCase GameId not parsed");
	hw_app_http_resp_free(&resp);

	// 2. GET /Login/Negotiate.ashx?Suggest=StudioTicket_42 honors uppercase Suggest=.
	req.method = "GET";
	req.path = "/Login/Negotiate.ashx";
	req.query = "Suggest=StudioTicket_42";
	req.body = NULL;
	req.body_len = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp_has_header_prefix(&resp,
	                             "Set-Cookie: .ROBLOSECURITY=_|WARNING:-DO-NOT-SHARE-THIS|--hw_studio_StudioTicket_42"),
	      "uppercase Suggest= query param not honored");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_studio_casing_parity\n");
}

// ---- Test 18: gamejoin scheme selection (loopback HTTP/WS vs X-Forwarded-Proto: https) --------

static void test_roblox_web_gamejoin_scheme_selection(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. Plain loopback HTTP host (127.0.0.1:18880) without X-Forwarded-Proto: https uses http:// & ws://.
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "POST";
	req.path = "/rbx/join/v1/join-game";
	req.host = "127.0.0.1:18880";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "\"BaseUrl\":\"http://127.0.0.1:18880/\"") != NULL,
	      "expected http:// BaseUrl on loopback");
	CHECK(strstr((const char *)resp.body, "\"WebTransportRelayUrl\":\"ws://127.0.0.1:18880/wt-relay?") != NULL,
	      "expected ws:// relay URL on loopback");
	hw_app_http_resp_free(&resp);

	// 2. Same loopback host WITH X-Forwarded-Proto: https uses https:// & wss://.
	hw_app_header hdr_https[1] = {{"X-Forwarded-Proto", "https"}};
	req.headers = hdr_https;
	req.header_count = 1;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "\"BaseUrl\":\"https://127.0.0.1:18880/\"") != NULL,
	      "expected https:// BaseUrl with X-Forwarded-Proto: https");
	CHECK(strstr((const char *)resp.body, "\"WebTransportRelayUrl\":\"wss://127.0.0.1:18880/wt-relay?") != NULL,
	      "expected wss:// relay URL with X-Forwarded-Proto: https");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_gamejoin_scheme_selection\n");
}

// ---- Test 19: nested private_url under /rbx/ matches configured private_url first -------------

static void test_roblox_web_nested_private_url(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "private_url=/rbx/studio";
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "POST";
	req.path = "/rbx/studio/ecsv2/v2/batch";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp_has_header(&resp, "X-Roblox-Telemetry: blackholed"),
	      "nested private_url=/rbx/studio should match ecsv2 rewrite rule");
	hw_app_http_resp_free(&resp);

	// Versioned REST API paths under SPA prefixes must pass through (never return HTML SPA shell; @vinegar #386).
	const char *api_v_paths[] = {
	    "/groups/v1/users/1/groups/roles",
	    "/groups/v2/users/1/groups/roles",
	    "/games/v1/games",
	    "/games/v2/users/1/games",
	    "/users/v1/users/1",
	    "/users/v2/users/1",
	    "/catalog/v1/search/items",
	    "/catalog/v2/search/items",
	    "/inventory/v1/users/1/assets",
	    "/trades/v1/trades/inbound",
	};
	for (size_t i = 0; i < sizeof(api_v_paths) / sizeof(api_v_paths[0]); i++) {
		hw_app_http_req areq;
		memset(&areq, 0, sizeof(areq));
		areq.method = "GET";
		areq.path = api_v_paths[i];
		areq.host = "apis.roblox.com";
		hw_app_http_resp aresp;
		hw_app_http_resp_init(&aresp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &areq, &aresp), 0);
		hw_app_http_resp_free(&aresp);
	}

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_nested_private_url\n");
}

// ---- Test 20: Roblox API subdomains never receive HTML SPA shell; 400/413 have no-store -------

static void test_roblox_web_api_subdomain_no_spa_and_error_cache(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. API subdomains must never get the HTML SPA shell even on /games, /groups, /users, /create, /home.
	const struct {
		const char *host;
		const char *path;
	} api_reqs[] = {
	    {"apis.roblox.com", "/groups/some-endpoint"},
	    {"games.roblox.com", "/games/sorts"},
	    {"users.roblox.com", "/users/123"},
	    {"develop.roblox.com", "/create/places"},
	    {"catalog.roblox.com", "/catalog/items"},
	};
	for (size_t i = 0; i < sizeof(api_reqs) / sizeof(api_reqs[0]); i++) {
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "GET";
		req.host = api_reqs[i].host;
		req.path = api_reqs[i].path;
		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 0);
		hw_app_http_resp_free(&resp);
	}

	// 2. Frontend host (www.roblox.com) still serves SPA HTML on /games/1818.
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.host = "www.roblox.com";
	req.path = "/games/1818";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strncmp(resp.content_type, "text/html", 9) == 0, "expected HTML for www.roblox.com/games/1818");
	hw_app_http_resp_free(&resp);

	// 3. 400 unsafe upstream target includes Cache-Control: no-store.
	req.path = "/rbx/api/v1/users#bad";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 400);
	CHECK(resp_has_header(&resp, "Cache-Control: no-store"), "missing no-store on 400");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_api_subdomain_no_spa_and_error_cache\n");
}

// ---- Test 21: large (>1KiB) Studio gamejoin payload & 404/414 Cache-Control: no-store ---------

static void test_roblox_web_large_gamejoin_and_error_nostore(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. Gamejoin JSON > 1024 bytes with placeId & gameId near the end must still parse cleanly.
	char big_join[2048];
	memset(big_join, 'a', 1200);
	char payload[2400];
	snprintf(payload, sizeof(payload),
	         "{\"padding\":\"%.1200s\",\"placeId\":88888,\"gameId\":\"big-room-88\"}", big_join);

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "POST";
	req.path = "/rbx/join/v1/join-game";
	req.body = (const uint8_t *)payload;
	req.body_len = strlen(payload);
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "\"PlaceId\":88888") != NULL,
	      "large gamejoin payload truncated placeId");
	CHECK(strstr((const char *)resp.body, "\"jobId\":\"big-room-88\"") != NULL,
	      "large gamejoin payload truncated gameId");
	hw_app_http_resp_free(&resp);

	// 2. Missing static asset 404 includes Cache-Control: no-store.
	req.method = "GET";
	req.path = "/roblox-web/does-not-exist-999.js";
	req.body = NULL;
	req.body_len = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 404);
	CHECK(resp_has_header(&resp, "Cache-Control: no-store"), "missing no-store on asset 404");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_large_gamejoin_and_error_nostore\n");
}

// ---- Test 22: CORS Access-Control-Expose-Headers & query gameId/jobId in gamejoin -------------

static void test_roblox_web_cors_expose_and_query_gameid(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "frontend_host=roblox.int.eli.gift";
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. Trusted Origin gets Access-Control-Expose-Headers including X-CSRF-Token.
	hw_app_header hdr_ok[1] = {{"Origin", "https://roblox.int.eli.gift"}};
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/rbx/join/v1/join-game-instance";
	req.query = "placeId=1818&gameId=query-inst-42";
	req.headers = hdr_ok;
	req.header_count = 1;

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp_has_header(&resp,
	                      "Access-Control-Expose-Headers: X-CSRF-Token, Retry-After, "
	                      "X-Roblox-Upstream-Rule, X-Roblox-Upstream-Status"),
	      "missing Access-Control-Expose-Headers");
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "\"jobId\":\"query-inst-42\"") != NULL,
	      "query gameId not honored in join-game-instance");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_cors_expose_and_query_gameid\n");
}

// ---- Test 23: loopback upstream proxy (HEAD Content-Length, CSRF, Retry-After, cookie strip) --

typedef struct rw_mock_up {
	int listen_fd;
	int saw_client_cookie;
	int saw_client_auth;
	int saw_forwarded_host;
} rw_mock_up;

static void *rw_mock_up_thread(void *arg) {
	rw_mock_up *m = arg;
	for (int i = 0; i < 2; i++) {
		int cfd = accept(m->listen_fd, NULL, NULL);
		if (cfd < 0) break;
		char buf[4096];
		ssize_t n = read(cfd, buf, sizeof(buf) - 1);
		if (n > 0) {
			buf[n] = '\0';
			if (strstr(buf, "\r\nCookie:") || strstr(buf, "\r\ncookie:")) m->saw_client_cookie = 1;
			if (strstr(buf, "\r\nAuthorization:") || strstr(buf, "\r\nauthorization:")) m->saw_client_auth = 1;
			if (strstr(buf, "\r\nX-Forwarded-Host:") || strstr(buf, "\r\nx-forwarded-host:")) {
				m->saw_forwarded_host = 1;
			}
		}
		const char *reply = (i == 0)
		                        ? "HTTP/1.1 200 OK\r\n"
		                          "Content-Type: application/json\r\n"
		                          "Content-Length: 4321\r\n"
		                          "X-CSRF-Token: csrf_from_up_99\r\n"
		                          "Set-Cookie: rbx_sess=abc; Domain=.roblox.com; Path=/old\r\n"
		                          "Connection: close\r\n\r\n"
		                        : "HTTP/1.1 429 Too Many Requests\r\n"
		                          "Content-Type: application/json\r\n"
		                          "Retry-After: 30\r\n"
		                          "Content-Length: 13\r\n"
		                          "Connection: close\r\n\r\n"
		                          "{\"errors\":[]}";
		size_t rlen = strlen(reply);
		ssize_t wn = write(cfd, reply, rlen);
		(void)wn;
		close(cfd);
	}
	return NULL;
}

static void test_roblox_web_loopback_proxy_headers(void) {
	int lfd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(lfd >= 0, "socket failed");
	int one = 1;
	(void)setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	CHECK_EQ(bind(lfd, (struct sockaddr *)&addr, sizeof(addr)), 0);
	CHECK_EQ(listen(lfd, 4), 0);
	socklen_t alen = sizeof(addr);
	CHECK_EQ(getsockname(lfd, (struct sockaddr *)&addr, &alen), 0);
	unsigned short port = ntohs(addr.sin_port);

	rw_mock_up mock;
	memset(&mock, 0, sizeof(mock));
	mock.listen_fd = lfd;
	pthread_t tid;
	CHECK_EQ(pthread_create(&tid, NULL, rw_mock_up_thread, &mock), 0);

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	char arg[256];
	snprintf(arg, sizeof(arg), "upstream_scheme=http;upstream_api=127.0.0.1:%u;upstream_timeout_ms=3000", port);
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. HEAD request: preserves upstream Content-Length, forwards X-CSRF-Token, sanitizes Set-Cookie, strips secrets.
	hw_app_header req_hdrs[3] = {
	    {"Cookie", ".ROBLOSECURITY=secret_must_not_leak"},
	    {"Authorization", "Bearer top_secret"},
	    {"X-Forwarded-Host", "internal.local"},
	};
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "HEAD";
	req.path = "/rbx/api/v1/check";
	req.headers = req_hdrs;
	req.header_count = 3;

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.has_head_len, 1);
	CHECK_EQ(resp.head_content_length, 4321ULL);
	CHECK(resp_has_header(&resp, "X-CSRF-Token: csrf_from_up_99"), "missing forwarded X-CSRF-Token");
	CHECK(resp_has_header(&resp, "Set-Cookie: rbx_sess=abc; Path=/; HttpOnly; SameSite=Lax; Secure"),
	      "Set-Cookie was not sanitized properly");
	hw_app_http_resp_free(&resp);

	// 2. GET 429 request: forwards Retry-After: 30.
	req.method = "GET";
	req.path = "/rbx/api/v1/limited";
	req.headers = NULL;
	req.header_count = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 429);
	CHECK(resp_has_header(&resp, "Retry-After: 30"), "missing forwarded Retry-After on 429");
	hw_app_http_resp_free(&resp);

	pthread_join(tid, NULL);
	close(lfd);
	CHECK_EQ(mock.saw_client_cookie, 0);
	CHECK_EQ(mock.saw_client_auth, 0);
	CHECK_EQ(mock.saw_forwarded_host, 0);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_loopback_proxy_headers\n");
}

// ---- Test 24: loopback XML asset unwrap (skips assetversionid=, matches uppercase ID=) --------

typedef struct rw_xml_up {
	int listen_fd;
	char hop2_req[256];
} rw_xml_up;

static void *rw_xml_up_thread(void *arg) {
	rw_xml_up *m = arg;
	for (int i = 0; i < 2; i++) {
		int cfd = accept(m->listen_fd, NULL, NULL);
		if (cfd < 0) break;
		char buf[2048];
		ssize_t n = read(cfd, buf, sizeof(buf) - 1);
		if (n > 0 && i == 1) {
			buf[n] = '\0';
			const char *eol = strstr(buf, "\r\n");
			size_t line_len = eol ? (size_t)(eol - buf) : (size_t)n;
			if (line_len >= sizeof(m->hop2_req)) line_len = sizeof(m->hop2_req) - 1;
			memcpy(m->hop2_req, buf, line_len);
			m->hop2_req[line_len] = '\0';
		}
		static const char xml_body[] =
		    "<roblox version=\"4\"><Item class=\"Decal\"><Properties>"
		    "<Content name=\"Texture\"><url>http://www.roblox.com/Asset/?assetversionid=9999&ID=77777</url>"
		    "</Content></Properties></Item></roblox>";
		char reply[1024];
		int rn;
		if (i == 0) {
			rn = snprintf(reply, sizeof(reply),
			              "HTTP/1.1 200 OK\r\nContent-Type: application/xml\r\n"
			              "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
			              sizeof(xml_body) - 1, xml_body);
		} else {
			rn = snprintf(reply, sizeof(reply),
			              "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\n"
			              "Content-Length: 12\r\nConnection: close\r\n\r\nPNG_BYTES_OK");
		}
		if (rn > 0) {
			ssize_t wn = write(cfd, reply, (size_t)rn);
			(void)wn;
		}
		close(cfd);
	}
	return NULL;
}

static void test_roblox_web_xml_unwrap_loopback(void) {
	int lfd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(lfd >= 0, "socket failed");
	int one = 1;
	(void)setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	CHECK_EQ(bind(lfd, (struct sockaddr *)&addr, sizeof(addr)), 0);
	CHECK_EQ(listen(lfd, 4), 0);
	socklen_t alen = sizeof(addr);
	CHECK_EQ(getsockname(lfd, (struct sockaddr *)&addr, &alen), 0);
	unsigned short port = ntohs(addr.sin_port);

	rw_xml_up mock;
	memset(&mock, 0, sizeof(mock));
	mock.listen_fd = lfd;
	pthread_t tid;
	CHECK_EQ(pthread_create(&tid, NULL, rw_xml_up_thread, &mock), 0);

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	char arg[256];
	snprintf(arg, sizeof(arg), "upstream_scheme=http;upstream_assetdelivery=127.0.0.1:%u;upstream_timeout_ms=3000",
	         port);
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/rbx/assetdelivery/v1/asset/";
	req.query = "id=55555";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp_has_header(&resp, "X-Roblox-Cache: xml-unwrapped"), "expected xml-unwrapped header");
	CHECK(resp.body != NULL && resp.body_len == 12 && memcmp(resp.body, "PNG_BYTES_OK", 12) == 0,
	      "unexpected unwrapped body");
	hw_app_http_resp_free(&resp);

	pthread_join(tid, NULL);
	close(lfd);
	CHECK(strstr(mock.hop2_req, "/v1/asset/?id=77777 ") != NULL, "hop2 requested wrong id: %s", mock.hop2_req);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_xml_unwrap_loopback\n");
}

// ---- Test 25: /studio/e.png OPTIONS preflight & case-insensitive Origin scheme ----------------

static void test_roblox_web_beacon_options_and_scheme_ci(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "frontend_host=roblox.int.eli.gift";
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	hw_app_header hdr_ok[1] = {{"Origin", "HTTPS://roblox.int.eli.gift"}};
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "OPTIONS";
	req.path = "/studio/e.png";
	req.headers = hdr_ok;
	req.header_count = 1;

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 204);
	CHECK(resp_has_header(&resp, "Allow: GET, HEAD, POST, OPTIONS"), "missing Allow on beacon OPTIONS");
	CHECK(resp_has_header(&resp, "Access-Control-Allow-Origin: HTTPS://roblox.int.eli.gift"),
	      "case-insensitive HTTPS Origin scheme not accepted");
	hw_app_http_resp_free(&resp);

	req.method = "GET";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp_has_header(&resp, "Access-Control-Allow-Origin: HTTPS://roblox.int.eli.gift"),
	      "missing ACAO on GET /studio/e.png");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_beacon_options_and_scheme_ci\n");
}

// ---- Test 26: loopback host strict match (reject localhost.evil.com) & scheme case ----------

static void test_roblox_web_loopback_host_and_scheme_config(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "upstream_scheme=HTTP;frontend_host=roblox.int.eli.gift";
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. localhost.evil.com must NOT be treated as loopback HTTP in gamejoin or RequestAuth.ashx.
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "POST";
	req.path = "/rbx/join/v1/join-game";
	req.host = "localhost.evil.com";

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "\"BaseUrl\":\"https://localhost.evil.com/\"") != NULL,
	      "localhost.evil.com was falsely treated as loopback http://");
	CHECK(strstr((const char *)resp.body, "\"WebTransportRelayUrl\":\"wss://localhost.evil.com/wt-relay?") != NULL,
	      "localhost.evil.com was falsely treated as loopback ws://");
	hw_app_http_resp_free(&resp);

	req.method = "GET";
	req.path = "/Login/RequestAuth.ashx";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL &&
	          strstr((const char *)resp.body, "https://localhost.evil.com/Login/Negotiate.ashx?") != NULL,
	      "RequestAuth.ashx falsely downgraded localhost.evil.com to http://");
	hw_app_http_resp_free(&resp);

	// 2. Real localhost:18880 still uses http:// in RequestAuth.ashx.
	req.host = "localhost:18880";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL &&
	          strstr((const char *)resp.body, "http://localhost:18880/Login/Negotiate.ashx?") != NULL,
	      "RequestAuth.ashx failed to use http:// on localhost:18880");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_loopback_host_and_scheme_config\n");
}

// ---- Test 27: HW_ROBLOX_WEB_STOMP_HEALTH env override & assetdelivery assetId passthrough -----

static void test_roblox_web_env_stomp_health_and_assetid_passthrough(void) {
	const char *prev = getenv("HW_ROBLOX_WEB_STOMP_HEALTH");
	char prev_copy[128];
	prev_copy[0] = '\0';
	if (prev) snprintf(prev_copy, sizeof(prev_copy), "%s", prev);
	CHECK_EQ(setenv("HW_ROBLOX_WEB_STOMP_HEALTH", "/custom/stomp-health", 1), 0);

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	if (prev) {
		CHECK_EQ(setenv("HW_ROBLOX_WEB_STOMP_HEALTH", prev_copy, 1), 0);
	} else {
		CHECK_EQ(unsetenv("HW_ROBLOX_WEB_STOMP_HEALTH"), 0);
	}

	// 1. Config JSON reflects HW_ROBLOX_WEB_STOMP_HEALTH env override.
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/roblox-web/config";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL && strstr((const char *)resp.body, "\"stompHealth\":\"/custom/stomp-health\"") != NULL,
	      "HW_ROBLOX_WEB_STOMP_HEALTH env override not applied");
	hw_app_http_resp_free(&resp);

	// 2. /assetdelivery/v{1,2}/assetId/:id passes through (return 0) to roblox_api_compat.
	const char *pass_paths[] = {"/assetdelivery/v1/assetId/1818", "/assetdelivery/v2/assetId/1818"};
	for (size_t i = 0; i < sizeof(pass_paths) / sizeof(pass_paths[0]); i++) {
		req.path = pass_paths[i];
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 0);
		hw_app_http_resp_free(&resp);
	}

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_env_stomp_health_and_assetid_passthrough\n");
}

// ---- Test 28: SSRF redirect blocked & serverplaceid stripped on 403 retry -------------------

typedef struct rw_redir_up {
	int listen_fd;
	char hop2_req[256];
} rw_redir_up;

static void *rw_redir_up_thread(void *arg) {
	rw_redir_up *m = arg;
	for (int i = 0; i < 3; i++) {
		int cfd = accept(m->listen_fd, NULL, NULL);
		if (cfd < 0) break;
		char buf[2048];
		ssize_t n = read(cfd, buf, sizeof(buf) - 1);
		if (n > 0 && i == 2) {
			buf[n] = '\0';
			const char *eol = strstr(buf, "\r\n");
			size_t line_len = eol ? (size_t)(eol - buf) : (size_t)n;
			if (line_len >= sizeof(m->hop2_req)) line_len = sizeof(m->hop2_req) - 1;
			memcpy(m->hop2_req, buf, line_len);
			m->hop2_req[line_len] = '\0';
		}
		const char *reply;
		if (i == 0) {
			reply = "HTTP/1.1 302 Found\r\n"
			        "Location: http://169.254.169.254/latest/meta-data/\r\n"
			        "Content-Length: 0\r\nConnection: close\r\n\r\n";
		} else if (i == 1) {
			reply = "HTTP/1.1 403 Forbidden\r\n"
			        "Content-Length: 0\r\nConnection: close\r\n\r\n";
		} else {
			reply = "HTTP/1.1 200 OK\r\n"
			        "Content-Type: application/octet-stream\r\n"
			        "Content-Length: 9\r\nConnection: close\r\n\r\nASSET_200";
		}
		ssize_t wn = write(cfd, reply, strlen(reply));
		(void)wn;
		close(cfd);
	}
	return NULL;
}

static void test_roblox_web_ssrf_redir_blocked_and_strip_serverplace(void) {
	int lfd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(lfd >= 0, "socket failed");
	int one = 1;
	(void)setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	CHECK_EQ(bind(lfd, (struct sockaddr *)&addr, sizeof(addr)), 0);
	CHECK_EQ(listen(lfd, 4), 0);
	socklen_t alen = sizeof(addr);
	CHECK_EQ(getsockname(lfd, (struct sockaddr *)&addr, &alen), 0);
	unsigned short port = ntohs(addr.sin_port);

	rw_redir_up mock;
	memset(&mock, 0, sizeof(mock));
	mock.listen_fd = lfd;
	pthread_t tid;
	CHECK_EQ(pthread_create(&tid, NULL, rw_redir_up_thread, &mock), 0);

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	char arg[256];
	snprintf(arg, sizeof(arg), "upstream_scheme=http;upstream_assetdelivery=127.0.0.1:%u;upstream_timeout_ms=3000",
	         port);
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. 302 to 169.254.169.254 must NOT be followed and must strip Location header.
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/rbx/assetdelivery/v1/asset/";
	req.query = "id=44444";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 302);
	CHECK(!resp_has_header_prefix(&resp, "Location:"), "Location header leaked on blocked redirect");
	hw_app_http_resp_free(&resp);

	// 2. 403 on ?id=66666&serverplaceid=1818 retries without serverplaceid and tags stripped-serverplace.
	req.query = "id=66666&serverplaceid=1818";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp_has_header(&resp, "X-Roblox-Cache: stripped-serverplace"), "missing stripped-serverplace header");
	CHECK(resp.body != NULL && resp.body_len == 9 && memcmp(resp.body, "ASSET_200", 9) == 0,
	      "unexpected retried asset body");
	hw_app_http_resp_free(&resp);

	pthread_join(tid, NULL);
	close(lfd);
	CHECK(strstr(mock.hop2_req, "/v1/asset/?id=66666 ") != NULL, "retry did not strip serverplaceid: %s",
	      mock.hop2_req);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_ssrf_redir_blocked_and_strip_serverplace\n");
}

// ---- Test 29: oversize Origin header never emits truncated ACAO -------------------------------

static void test_roblox_web_no_truncated_headers(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "frontend_host=roblox.int.eli.gift";
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. Oversize Origin header (>= HW_APP_MAX_HDR_LINE) must never emit a truncated ACAO line.
	char big_origin[HW_APP_MAX_HDR_LINE + 64];
	memcpy(big_origin, "https://", 8);
	memset(big_origin + 8, 'a', sizeof(big_origin) - 9);
	big_origin[sizeof(big_origin) - 1] = '\0';

	hw_app_header hdr_big[1] = {{"Origin", big_origin}};
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "OPTIONS";
	req.path = "/roblox-web/health";
	req.headers = hdr_big;
	req.header_count = 1;

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 204);
	CHECK(!resp_has_header_prefix(&resp, "Access-Control-Allow-Origin:"),
	      "oversize Origin must not emit truncated ACAO");
	hw_app_http_resp_free(&resp);

	// 2. Normal request still emits full security headers cleanly.
	req.method = "GET";
	req.headers = NULL;
	req.header_count = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp_has_header(&resp, "X-Content-Type-Options: nosniff"), "missing nosniff");
	CHECK(resp_has_header(&resp, "Referrer-Policy: no-referrer"), "missing referrer policy");
	CHECK(resp_has_header(&resp, "Cross-Origin-Resource-Policy: same-origin"), "missing CORP");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_no_truncated_headers\n");
}

// ---- Test 30: Wave 4 VIP/private/reserved join, FollowUserId, UniverseId, /games/start --------

static void test_roblox_web_wave4_vip_follow_and_launch(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "frontend_host=roblox.int.eli.gift";
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	// 1. Private-server join propagates PrivateServerID, UniverseId, FollowUserId & deterministic room jobId.
	const char *vip_body = "{\"placeId\":1818,\"universeId\":90010,\"followUserId\":4242,"
	                       "\"accessCode\":\"vip_code_abc123\"}";
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "POST";
	req.path = "/rbx/join/v1/join-private-game";
	req.body = (const uint8_t *)vip_body;
	req.body_len = strlen(vip_body);

	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.body != NULL, "empty VIP join response");
	CHECK(hw_test_json_valid((const char *)resp.body), "invalid VIP join JSON");
	CHECK(strstr((const char *)resp.body, "\"jobId\":\"priv-1818-vip_code_abc123\"") != NULL,
	      "missing deterministic private room jobId");
	CHECK(strstr((const char *)resp.body, "\"PrivateServerID\":\"vip_code_abc123\"") != NULL,
	      "missing PrivateServerID");
	CHECK(strstr((const char *)resp.body, "\"UniverseId\":90010") != NULL, "missing UniverseId");
	CHECK(strstr((const char *)resp.body, "\"FollowUserId\":4242") != NULL, "missing FollowUserId");
	hw_app_http_resp_free(&resp);

	// 2. Play-button launch route /games/start returns 200 HTML shell on frontend host.
	req.method = "GET";
	req.path = "/games/start";
	req.query = "placeId=1818&privateServerLinkCode=vip_code_abc123";
	req.host = "www.roblox.com";
	req.body = NULL;
	req.body_len = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strncmp(resp.content_type, "text/html", 9) == 0, "expected HTML shell on /games/start");
	hw_app_http_resp_free(&resp);

	// 3. Live server list /games/v1/games/1818/servers/Public passes through to roblox_api_compat.
	req.path = "/games/v1/games/1818/servers/Public";
	req.query = "sortOrder=Asc&limit=10";
	req.host = "games.roblox.com";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 0);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_wave4_vip_follow_and_launch\n");
}

// ---- Test 31: *-json legacy API routes pass through instead of returning SPA HTML ------------

static void test_roblox_web_wave4_json_suffix_exclusions(void) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_web_v1(), &host, err, sizeof(err)), 0);

	const char *json_api_paths[] = {
	    "/games/list-json",
	    "/users/inventory/list-json",
	    "/games/1818/list-json",
	    "/catalog/search-json",
	};
	for (size_t i = 0; i < sizeof(json_api_paths) / sizeof(json_api_paths[0]); i++) {
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "GET";
		req.host = "www.roblox.com";
		req.path = json_api_paths[i];
		hw_app_http_resp resp;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 0);
		hw_app_http_resp_free(&resp);
	}

	// Real game detail route still returns 200 HTML shell.
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.host = "www.roblox.com";
	req.path = "/games/1818/Classic-Crossroads";
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strncmp(resp.content_type, "text/html", 9) == 0, "expected HTML for /games/1818/Classic-Crossroads");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok test_roblox_web_wave4_json_suffix_exclusions\n");
}

int main(void) {
	test_xss_escaping();
	test_device_detection();
	test_inject_head_and_manifest();
	test_http_app_module();
	test_inject_latency_under_50us();
	test_roblox_web_cdn_sidecar_cache_and_q0();
	test_roblox_web_405_and_host_enforcement();
	test_roblox_web_asset_query_and_rule_headers();
	test_roblox_web_studio_beacon_and_negotiate();
	test_roblox_web_cors_options_and_mime();
	test_roblox_web_spa_exclusions_and_post_beacon();
	test_roblox_web_gamejoin_and_negotiate_post();
	test_roblox_web_target_hardening_and_head_lengths();
	test_roblox_web_options_and_head_fd_cleanup();
	test_roblox_web_rules_and_host_validation();
	test_roblox_web_head_stubs_and_static_cache();
	test_roblox_web_studio_casing_parity();
	test_roblox_web_gamejoin_scheme_selection();
	test_roblox_web_nested_private_url();
	test_roblox_web_api_subdomain_no_spa_and_error_cache();
	test_roblox_web_large_gamejoin_and_error_nostore();
	test_roblox_web_cors_expose_and_query_gameid();
	test_roblox_web_loopback_proxy_headers();
	test_roblox_web_xml_unwrap_loopback();
	test_roblox_web_beacon_options_and_scheme_ci();
	test_roblox_web_loopback_host_and_scheme_config();
	test_roblox_web_env_stomp_health_and_assetid_passthrough();
	test_roblox_web_ssrf_redir_blocked_and_strip_serverplace();
	test_roblox_web_no_truncated_headers();
	test_roblox_web_wave4_vip_follow_and_launch();
	test_roblox_web_wave4_json_suffix_exclusions();
	return 0;
}
