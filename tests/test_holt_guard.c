#include "holywisp/app.h"
#include "holywisp/server.h"

#include "server/holt_guard.h"
#include "server/internal.h"
#include "server/nginx_conf.h"
#include "test.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>

static void test_ua_family(void) {
	char out[32];
	CHECK_EQ(
	    hw_holt_ua_family("Mozilla/5.0 (Windows NT 10.0; Win64; x64) Chrome/131.0.0.0 Safari/537.36", out, sizeof(out)),
	    0);
	CHECK_STR(out, "cr|win");

	CHECK_EQ(
	    hw_holt_ua_family("Mozilla/5.0 (X11; CrOS x86_64 14541.0.0) Chrome/130.0.0.0 Edg/130.0.0.0", out, sizeof(out)),
	    0);
	CHECK_STR(out, "edge|cros");

	CHECK_EQ(
	    hw_holt_ua_family("Mozilla/5.0 (X11; Linux x86_64; rv:132.0) Gecko/20100101 Firefox/132.0", out, sizeof(out)),
	    0);
	CHECK_STR(out, "ff|lin");

	CHECK_EQ(hw_holt_ua_family("Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) Version/17.0 Safari/605.1.15", out,
	                           sizeof(out)),
	         0);
	CHECK_STR(out, "sf|mac");

	CHECK_EQ(hw_holt_ua_family("Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) CriOS/130.0", out, sizeof(out)),
	         0);
	CHECK_STR(out, "cr|ios");

	CHECK_EQ(hw_holt_ua_family("curl/8.5.0", out, sizeof(out)), 0);
	CHECK_STR(out, "other|other");
}

static void test_cv_cookie(void) {
	const char *secret = "test-holt-secret-v3";
	const char *ua_cr = "Mozilla/5.0 (Windows NT 10.0) Chrome/131.0.0.0 Safari/537.36";
	const char *ua_ff = "Mozilla/5.0 (X11; Linux x86_64; rv:132.0) Firefox/132.0";
	uint32_t now = 1750000000u;
	char val[128];
	char hdr[256];
	char extracted[128];
	hw_holt_cv_result res;

	/* PASS round-trip */
	CHECK_EQ(hw_holt_seal_cv_cookie(secret, HW_HOLT_CV_PASS, now + 3600, ua_cr, val, sizeof(val)), 0);
	snprintf(hdr, sizeof(hdr), "foo=bar; _cv=%s; baz=1", val);
	CHECK_EQ(hw_holt_read_cv_cookie(hdr, extracted, sizeof(extracted)), 0);
	CHECK_STR(extracted, val);
	CHECK_EQ(hw_holt_open_cv_cookie(secret, extracted, ua_cr, now, &res), 0);
	CHECK_EQ(res.kind, HW_HOLT_CV_PASS);
	CHECK_EQ(res.exp_sec, now + 3600);

	/* DTEMP and DPERM */
	CHECK_EQ(hw_holt_seal_cv_cookie(secret, HW_HOLT_CV_DTEMP, now + 60, ua_cr, val, sizeof(val)), 0);
	CHECK_EQ(hw_holt_open_cv_cookie(secret, val, ua_cr, now, &res), 0);
	CHECK_EQ(res.kind, HW_HOLT_CV_DTEMP);

	CHECK_EQ(hw_holt_seal_cv_cookie(secret, HW_HOLT_CV_DPERM, now + 60, ua_cr, val, sizeof(val)), 0);
	CHECK_EQ(hw_holt_open_cv_cookie(secret, val, ua_cr, now, &res), 0);
	CHECK_EQ(res.kind, HW_HOLT_CV_DPERM);

	/* Expired */
	CHECK_EQ(hw_holt_open_cv_cookie(secret, val, ua_cr, now + 60, &res), -1);
	/* Wrong UA */
	CHECK_EQ(hw_holt_open_cv_cookie(secret, val, ua_ff, now, &res), -1);
	/* Wrong secret */
	CHECK_EQ(hw_holt_open_cv_cookie("wrong-secret", val, ua_cr, now, &res), -1);
	/* Tampered character */
	val[10] = (val[10] == 'A') ? 'B' : 'A';
	CHECK_EQ(hw_holt_open_cv_cookie(secret, val, ua_cr, now, &res), -1);
}

static void test_wisp_ticket(void) {
	const char *secret = "test-holt-wisp-secret";
	const char *ua_cr = "Mozilla/5.0 (Windows NT 10.0) Chrome/131.0.0.0 Safari/537.36";
	const char *ua_ff = "Mozilla/5.0 (X11; Linux x86_64; rv:132.0) Firefox/132.0";
	int64_t now_ms = 1750000000000LL;
	char net[64];
	char tok[256];
	char nonce[32];
	char uri[320];
	char ext[256];
	int64_t exp_ms = 0;
	hw_holt_ticket_result tr;

	CHECK_EQ(hw_holt_normalize_wisp_net("198.51.100.42", net, sizeof(net)), 0);
	CHECK_STR(net, "198.51.100.0/24");
	CHECK_EQ(hw_holt_normalize_wisp_net("::ffff:198.51.100.99", net, sizeof(net)), 0);
	CHECK_STR(net, "198.51.100.0/24");
	CHECK_EQ(hw_holt_normalize_wisp_net("2001:db8:abcd:12::1", net, sizeof(net)), 0);
	CHECK_STR(net, "2001:0db8:abcd:0012::/64");
	CHECK_EQ(hw_holt_normalize_wisp_net("not-an-ip", net, sizeof(net)), -1);

	CHECK_EQ(hw_holt_mint_wisp_ticket(secret, ua_cr, "198.51.100.12", 1800, now_ms, tok, sizeof(tok), &exp_ms, nonce,
	                                  sizeof(nonce)),
	         0);
	CHECK_EQ(exp_ms, (now_ms / 1000 + 1800) * 1000);

	/* Extract from URI forms */
	snprintf(uri, sizeof(uri), "/wisp/s/%s", tok);
	CHECK_EQ(hw_holt_extract_wisp_ticket(uri, ext, sizeof(ext)), 1);
	CHECK_STR(ext, tok);

	snprintf(uri, sizeof(uri), "/s/%s/?foo=1", tok);
	CHECK_EQ(hw_holt_extract_wisp_ticket(uri, ext, sizeof(ext)), 1);
	CHECK_STR(ext, tok);

	snprintf(uri, sizeof(uri), "/s/%s?x=1", tok);
	CHECK_EQ(hw_holt_extract_wisp_ticket(uri, ext, sizeof(ext)), 1);
	CHECK_STR(ext, tok);

	CHECK_EQ(hw_holt_extract_wisp_ticket("/wisp/plain", ext, sizeof(ext)), 0);

	/* Valid same /24 IPv4 and ::ffff: mapped */
	hw_holt_verify_wisp_ticket(tok, secret, ua_cr, "198.51.100.250", 1, now_ms, &tr);
	CHECK_EQ(tr.ok, 1);
	CHECK_EQ(tr.ip_match, 1);
	CHECK_STR(tr.nonce, nonce);

	hw_holt_verify_wisp_ticket(tok, secret, ua_cr, "::ffff:198.51.100.7", 1, now_ms, &tr);
	CHECK_EQ(tr.ok, 1);
	CHECK_EQ(tr.ip_match, 1);

	/* IP mismatch with check_ip=1 vs check_ip=0 */
	hw_holt_verify_wisp_ticket(tok, secret, ua_cr, "203.0.113.5", 1, now_ms, &tr);
	CHECK_EQ(tr.ok, 0);
	CHECK_STR(tr.reason, "ip");

	hw_holt_verify_wisp_ticket(tok, secret, ua_cr, "203.0.113.5", 0, now_ms, &tr);
	CHECK_EQ(tr.ok, 1);
	CHECK_EQ(tr.ip_match, 0);

	/* UA mismatch vs NULL UA (WT CONNECT) */
	hw_holt_verify_wisp_ticket(tok, secret, ua_ff, "198.51.100.12", 1, now_ms, &tr);
	CHECK_EQ(tr.ok, 0);
	CHECK_STR(tr.reason, "ua");

	hw_holt_verify_wisp_ticket(tok, secret, NULL, "198.51.100.12", 1, now_ms, &tr);
	CHECK_EQ(tr.ok, 1);

	/* Expired */
	hw_holt_verify_wisp_ticket(tok, secret, ua_cr, "198.51.100.12", 1, exp_ms, &tr);
	CHECK_EQ(tr.ok, 0);
	CHECK_STR(tr.reason, "expired");

	/* Bad signature */
	char bad[256];
	snprintf(bad, sizeof(bad), "%s", tok);
	size_t blen = strlen(bad);
	bad[blen - 2] = (bad[blen - 2] == 'A') ? 'B' : 'A';
	hw_holt_verify_wisp_ticket(bad, secret, ua_cr, "198.51.100.12", 1, now_ms, &tr);
	CHECK_EQ(tr.ok, 0);
	CHECK_STR(tr.reason, "sig");
}

static void test_classifiers_and_html(void) {
	CHECK_EQ(hw_holt_is_filter_vendor_referer("https://app.goguardian.com/check"), 1);
	CHECK_EQ(hw_holt_is_filter_vendor_referer("https://securly.com/"), 1);
	CHECK_EQ(hw_holt_is_filter_vendor_referer("https://example.com/"), 0);

	CHECK_EQ(hw_holt_is_obvious_scraper_ua("curl/8.5.0"), 1);
	CHECK_EQ(hw_holt_is_obvious_scraper_ua("python-requests/2.31.0"), 1);
	CHECK_EQ(hw_holt_is_obvious_scraper_ua("Mozilla/5.0 (Windows NT 10.0) Chrome/131.0.0.0 Safari/537.36"), 0);

	CHECK_EQ(hw_holt_is_bypass_path("/_holt/api/t/rt.js"), 1);
	CHECK_EQ(hw_holt_is_bypass_path("/.well-known/acme-challenge/abc"), 1);
	CHECK_EQ(hw_holt_is_bypass_path("/health"), 1);
	CHECK_EQ(hw_holt_is_bypass_path("/app.js?v=1"), 1);
	CHECK_EQ(hw_holt_is_bypass_path("/assets/main.css"), 1);
	CHECK_EQ(hw_holt_is_bypass_path("/"), 0);
	CHECK_EQ(hw_holt_is_bypass_path("/games"), 0);

	char html[1024];
	CHECK(hw_holt_render_cover_html(html, sizeof(html)) > 0, "cover html rendered");
	CHECK(strstr(html, "Study Reference Notes") != NULL, "cover html title");
	CHECK(hw_holt_render_gate_html("/_holt/api/t", html, sizeof(html)) > 0, "gate html rendered");
	CHECK(strstr(html, "/_holt/api/t/rt.js") != NULL, "gate html script");
	char blocked[1536];
	CHECK(hw_holt_render_blocked_html("bad.example", "Cloudflare Families: Adult <test>", blocked, sizeof(blocked)) > 0,
	      "blocked html rendered");
	CHECK(strstr(blocked, "Access Blocked") != NULL, "blocked html title");
	CHECK(strstr(blocked, "bad.example") != NULL, "blocked html host");
	CHECK(strstr(blocked, "&lt;test&gt;") != NULL, "blocked html escapes html");
}

static void test_nginx_conf_directives(void) {
	const char *conf = "server {\n"
	                   "    server_name guard.example.com;\n"
	                   "    holt_guard on;\n"
	                   "    holt_guard_mount /_hg/t;\n"
	                   "    holt_guard_secret s3cr3t;\n"
	                   "    holt_wisp_ticket on;\n"
	                   "    holt_wisp_check_ip off;\n"
	                   "    holt_filter on;\n"
	                   "    holt_filter_vendor goguardian;\n"
	                   "}\n";
	char err[256] = {0};
	hw_nginx_config *nc = hw_nginx_config_parse_str(conf, "test.conf", NULL, err, sizeof(err));
	CHECK(nc != NULL, "parse failed: %s", err);
	const hw_site *s = hw_site_match_host(nc->sites, "guard.example.com");
	CHECK(s != NULL, "site matched");
	CHECK_EQ(s->holt_guard, 1);
	CHECK_STR(s->holt_guard_mount, "/_hg/t");
	CHECK_STR(s->holt_guard_secret, "s3cr3t");
	CHECK_EQ(s->holt_wisp_ticket, 1);
	CHECK_EQ(s->holt_wisp_check_ip, 0);
	CHECK_EQ(s->holt_filter, 1);
	CHECK_STR(s->holt_filter_vendor, "goguardian");
	hw_nginx_config_free(nc);
}

static void *stub_filter_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	(void)host;
	(void)err;
	(void)err_cap;
	static int sentinel = 1;
	return &sentinel;
}

static int stub_filter_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	(void)state;
	if (strcmp(req->path, "/_holt/api/filter/check") == 0) {
		hw_app_http_resp_set_json(resp, 200, "{\"ok\":true,\"route\":\"filter-check\"}");
		return 1;
	}
	return 0;
}

static int stub_filter_check(void *state, const char *url, const char *vendor_slug, char *category_out,
                             size_t category_cap) {
	(void)state;
	(void)vendor_slug;
	if (strcmp(url, "blocked.example") == 0) {
		snprintf(category_out, category_cap, "Cloudflare Families: DNS sinkhole (0.0.0.0)");
		return 1;
	}
	if (strcmp(url, "error.example") == 0) {
		return -1; // Simulate filter engine error -> must fail open
	}
	return 0; // Benign host
}

static const hw_app_module STUB_FILTER_MOD = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "holt",
    .default_mounts = {"/_holt/"},
    .default_mount_count = 1,
    .init = stub_filter_init,
    .on_http = stub_filter_on_http,
};

static void *run_srv_thread(void *ud) {
	hw_server_run((hw_server *)ud);
	return NULL;
}

static int http_raw_exchange(uint16_t port, const char *host, const char *path, char *out, size_t out_cap) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port);
	inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
		close(fd);
		return -1;
	}
	char req[512];
	int n = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host);
	if (send(fd, req, (size_t)n, 0) != n) {
		close(fd);
		return -1;
	}
	size_t total = 0;
	while (total + 1 < out_cap) {
		ssize_t r = recv(fd, out + total, out_cap - 1 - total, 0);
		if (r <= 0) break;
		total += (size_t)r;
	}
	out[total] = '\0';
	close(fd);
	return (int)total;
}

static void test_server_side_holt_filter_enforcement(void) {
	char tmpdir[] = "/tmp/hw-holt-filter-XXXXXX";
	CHECK(mkdtemp(tmpdir) != NULL, "mkdtemp");
	char index_path[512];
	snprintf(index_path, sizeof(index_path), "%s/index.html", tmpdir);
	FILE *fp = fopen(index_path, "wb");
	CHECK(fp != NULL, "create index.html");
	fputs("<!doctype html><html><body>BENIGN_SITE_OK</body></html>", fp);
	fclose(fp);

	char conf[1024];
	snprintf(conf, sizeof(conf),
	         "server {\n"
	         "    server_name blocked.example benign.example error.example;\n"
	         "    root %s;\n"
	         "    holt_filter on;\n"
	         "    holt_filter_vendor cloudflare;\n"
	         "}\n",
	         tmpdir);
	char err[256] = {0};
	hw_nginx_config *nc = hw_nginx_config_parse_str(conf, "filter.conf", NULL, err, sizeof(err));
	CHECK(nc != NULL, "parse filter conf: %s", err);
	hw_site *site = &nc->sites->sites[0];
	site->apps = hw_app_registry_new();
	CHECK(site->apps != NULL, "alloc apps");
	CHECK_EQ(hw_app_registry_register(site->apps, &STUB_FILTER_MOD, NULL, err, sizeof(err)), 0);
	CHECK_EQ(hw_app_registry_set_filter_check(site->apps, "holt", stub_filter_check), 0);

	hw_server_config scfg;
	hw_server_config_defaults(&scfg);
	snprintf(scfg.host, sizeof(scfg.host), "127.0.0.1");
	scfg.port = 0;
	scfg.workers = 1;
	hw_server *srv = hw_server_new(&scfg);
	CHECK(srv != NULL, "hw_server_new");
	atomic_fetch_add(&nc->sites->refs, 1);
	srv->sites_cur = nc->sites;
	atomic_fetch_add(&nc->sites->refs, 1);
	srv->workers[0].sites = nc->sites;

	pthread_t th;
	CHECK_EQ(pthread_create(&th, NULL, run_srv_thread, srv), 0);
	usleep(50 * 1000);
	uint16_t port = hw_server_port(srv);
	CHECK(port > 0, "server bound port");

	char resp[4096];
	// 1. Blocked host -> 403 HTML interstitial, never serves index.html
	CHECK(http_raw_exchange(port, "blocked.example", "/", resp, sizeof(resp)) > 0, "blocked req");
	CHECK(strstr(resp, "HTTP/1.1 403 Forbidden") != NULL, "blocked status 403: %s", resp);
	CHECK(strstr(resp, "text/html") != NULL, "blocked content-type html");
	CHECK(strstr(resp, "X-Holt-Filter: blocked") != NULL, "blocked header");
	CHECK(strstr(resp, "Access Blocked") != NULL, "blocked interstitial body");
	CHECK(strstr(resp, "BENIGN_SITE_OK") == NULL, "blocked must not serve site body");

	// 2. Benign host -> 200 OK with normal site HTML
	CHECK(http_raw_exchange(port, "benign.example", "/", resp, sizeof(resp)) > 0, "benign req");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "benign status 200: %s", resp);
	CHECK(strstr(resp, "BENIGN_SITE_OK") != NULL, "benign body served");

	// 3. Filter error (-1) -> fails open and serves 200 OK
	CHECK(http_raw_exchange(port, "error.example", "/", resp, sizeof(resp)) > 0, "error req");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "error fails open 200: %s", resp);
	CHECK(strstr(resp, "BENIGN_SITE_OK") != NULL, "error fails open body");

	// 4. Existing /_holt/api/filter/* route stays reachable even on a blocked host
	CHECK(http_raw_exchange(port, "blocked.example", "/_holt/api/filter/check", resp, sizeof(resp)) > 0, "api req");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "filter api status 200: %s", resp);
	CHECK(strstr(resp, "\"route\":\"filter-check\"") != NULL, "filter api body intact");

	hw_server_stop(srv);
	pthread_join(th, NULL);
	hw_server_free(srv);
	hw_nginx_config_free(nc);
	unlink(index_path);
	rmdir(tmpdir);
}

int main(void) {
	RUN(test_ua_family);
	RUN(test_cv_cookie);
	RUN(test_wisp_ticket);
	RUN(test_classifiers_and_html);
	RUN(test_nginx_conf_directives);
	RUN(test_server_side_holt_filter_enforcement);
	return 0;
}
