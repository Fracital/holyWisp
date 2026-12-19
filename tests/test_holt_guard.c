#include "server/holt_guard.h"
#include "server/nginx_conf.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
}

static void test_nginx_conf_directives(void) {
	const char *conf = "server {\n"
	                   "    server_name guard.example.com;\n"
	                   "    holt_guard on;\n"
	                   "    holt_guard_mount /_hg/t;\n"
	                   "    holt_guard_secret s3cr3t;\n"
	                   "    holt_wisp_ticket on;\n"
	                   "    holt_wisp_check_ip off;\n"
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
	hw_nginx_config_free(nc);
}

int main(void) {
	RUN(test_ua_family);
	RUN(test_cv_cookie);
	RUN(test_wisp_ticket);
	RUN(test_classifiers_and_html);
	RUN(test_nginx_conf_directives);
	return 0;
}
