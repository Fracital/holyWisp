/*
 * tests/test_reviq_cf.c - unit tests for Cloudflare Real-IP / reverse proxy trust and Rev.IQ auto-injector.
 */
#include "holywisp/filter.h"
#include "holywisp/net.h"
#include "holywisp/ws.h"

#include "server/cf_ips.h"
#include "server/reviq.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>

static struct sockaddr_storage make_addr(const char *ip) {
	struct sockaddr_storage ss;
	socklen_t len = 0;
	int r = hw_addr_parse(ip, 443, &ss, &len);
	CHECK_EQ(r, 1);
	return ss;
}

static void add_header(hw_http_request *req, const char *name, const char *value) {
	CHECK(req->header_count < HW_HTTP_MAX_HEADERS, "header space");
	hw_http_header *h = &req->headers[req->header_count++];
	snprintf(h->name, sizeof(h->name), "%s", name);
	snprintf(h->value, sizeof(h->value), "%s", value);
	h->cut = 0;
}

static void test_cf_embedded_ipv4_ipv6_and_mapped(void) {
	// Representative addresses from all 15 Cloudflare IPv4 CIDRs.
	static const char *const cf_v4[] = {
	    "173.245.48.1",   "103.21.244.10", "103.22.200.5", "103.31.4.250",  "141.101.64.1",
	    "108.162.192.42", "190.93.240.1",  "188.114.96.1", "197.234.240.1", "198.41.128.1",
	    "162.158.12.34",  "104.16.0.1",    "104.24.255.1", "172.64.0.1",    "131.0.72.1",
	};
	for (size_t i = 0; i < sizeof(cf_v4) / sizeof(cf_v4[0]); i++) {
		struct sockaddr_storage ss = make_addr(cf_v4[i]);
		CHECK_EQ(hw_cf_is_cloudflare_ip((const struct sockaddr *)&ss), 1);
	}

	// Representative addresses from all 7 Cloudflare IPv6 CIDRs.
	static const char *const cf_v6[] = {
	    "2400:cb00::1", "2606:4700::6810:1", "2803:f800::1", "2405:b500::1",
	    "2405:8100::1", "2a06:98c0::1",      "2c0f:f248::1",
	};
	for (size_t i = 0; i < sizeof(cf_v6) / sizeof(cf_v6[0]); i++) {
		struct sockaddr_storage ss = make_addr(cf_v6[i]);
		CHECK_EQ(hw_cf_is_cloudflare_ip((const struct sockaddr *)&ss), 1);
	}

	// IPv4-mapped IPv6 addresses for Cloudflare IPv4 ranges must match.
	struct sockaddr_storage mapped_cf = make_addr("::ffff:104.16.132.229");
	CHECK_EQ(hw_cf_is_cloudflare_ip((const struct sockaddr *)&mapped_cf), 1);

	// Non-Cloudflare IPv4, IPv6, and IPv4-mapped IPv6 must not match.
	static const char *const non_cf[] = {
	    "1.1.1.1", "8.8.8.8", "127.0.0.1", "192.168.1.1", "104.15.255.255", "::1", "2001:db8::1", "::ffff:8.8.8.8",
	};
	for (size_t i = 0; i < sizeof(non_cf) / sizeof(non_cf[0]); i++) {
		struct sockaddr_storage ss = make_addr(non_cf[i]);
		CHECK_EQ(hw_cf_is_cloudflare_ip((const struct sockaddr *)&ss), 0);
	}

	CHECK_EQ(hw_cf_is_cloudflare_ip(NULL), 0);
}

static void test_cf_real_ip_and_spoofing_rejection(void) {
	hw_real_ip_cfg cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.trust_cloudflare = 1;

	char out[HW_IP_STR_LEN];
	struct sockaddr_storage cf_peer = make_addr("104.16.10.20");
	struct sockaddr_storage mapped_cf_peer = make_addr("::ffff:172.64.1.2");
	struct sockaddr_storage attacker_peer = make_addr("198.51.100.77");

	// Cloudflare peer with valid CF-Connecting-IP.
	hw_http_request req;
	memset(&req, 0, sizeof(req));
	add_header(&req, "CF-Connecting-IP", "203.0.113.42");
	add_header(&req, "X-Forwarded-For", "198.51.100.1, 203.0.113.42");
	CHECK_EQ(hw_real_ip_resolve(&cfg, (const struct sockaddr *)&cf_peer, &req, out, sizeof(out)), 1);
	CHECK_STR(out, "203.0.113.42");

	// IPv4-mapped Cloudflare peer with IPv6 CF-Connecting-IP.
	memset(&req, 0, sizeof(req));
	add_header(&req, "CF-Connecting-IP", "2001:db8::99");
	CHECK_EQ(hw_real_ip_resolve(&cfg, (const struct sockaddr *)&mapped_cf_peer, &req, out, sizeof(out)), 1);
	CHECK_STR(out, "2001:db8::99");

	// Non-Cloudflare peer trying to spoof CF-Connecting-IP and X-Forwarded-For must be ignored.
	memset(&req, 0, sizeof(req));
	add_header(&req, "CF-Connecting-IP", "203.0.113.9");
	add_header(&req, "True-Client-IP", "203.0.113.9");
	add_header(&req, "X-Real-IP", "203.0.113.9");
	add_header(&req, "X-Forwarded-For", "203.0.113.9");
	CHECK_EQ(hw_real_ip_resolve(&cfg, (const struct sockaddr *)&attacker_peer, &req, out, sizeof(out)), 0);
	CHECK_STR(out, "198.51.100.77");

	// Fallback to True-Client-IP when CF-Connecting-IP is absent.
	memset(&req, 0, sizeof(req));
	add_header(&req, "True-Client-IP", "203.0.113.55");
	CHECK_EQ(hw_real_ip_resolve(&cfg, (const struct sockaddr *)&cf_peer, &req, out, sizeof(out)), 1);
	CHECK_STR(out, "203.0.113.55");

	// Fallback to X-Forwarded-For right-to-left skipping Cloudflare hops.
	memset(&req, 0, sizeof(req));
	add_header(&req, "X-Forwarded-For", "198.51.100.1, 203.0.113.88, 104.24.1.5");
	CHECK_EQ(hw_real_ip_resolve(&cfg, (const struct sockaddr *)&cf_peer, &req, out, sizeof(out)), 1);
	CHECK_STR(out, "203.0.113.88");

	// Invalid / garbage / CRLF-injected CF-Connecting-IP must be rejected (fall back to peer IP).
	static const char *const bad_ips[] = {
	    "not-an-ip", "203.0.113.1\r\nX-Evil: 1", "203.0.113.999", "203.0.113.1, 203.0.113.2", "", "   ",
	};
	for (size_t i = 0; i < sizeof(bad_ips) / sizeof(bad_ips[0]); i++) {
		memset(&req, 0, sizeof(req));
		add_header(&req, "CF-Connecting-IP", bad_ips[i]);
		CHECK_EQ(hw_real_ip_resolve(&cfg, (const struct sockaddr *)&cf_peer, &req, out, sizeof(out)), 0);
		CHECK_STR(out, "104.16.10.20");
	}

	// Truncated (cut) forwarding header must be rejected.
	memset(&req, 0, sizeof(req));
	add_header(&req, "CF-Connecting-IP", "203.0.113.42");
	req.headers[0].cut = 1;
	CHECK_EQ(hw_real_ip_resolve(&cfg, (const struct sockaddr *)&cf_peer, &req, out, sizeof(out)), 0);
	CHECK_STR(out, "104.16.10.20");
}

static void test_cf_custom_cidr_refresh(void) {
	hw_cf_cidr_set set;
	CHECK_EQ(hw_cf_cidr_set_init(&set), 0);

	struct sockaddr_storage orig_cf = make_addr("104.16.1.1");
	struct sockaddr_storage custom_v4 = make_addr("198.51.100.42");
	struct sockaddr_storage custom_v6 = make_addr("2001:db8:cafe::1");

	// Initially seeded with embedded Cloudflare CIDRs.
	CHECK_EQ(hw_cf_cidr_set_contains(&set, (const struct sockaddr *)&orig_cf), 1);
	CHECK_EQ(hw_cf_cidr_set_contains(&set, (const struct sockaddr *)&custom_v4), 0);

	// Acquire a snapshot across the atomic swap to verify refcounting under ASan.
	hw_cf_cidr_snapshot *held = hw_cf_cidr_set_acquire(&set);
	CHECK(held != NULL, "held snapshot");
	CHECK_EQ(held->count, HW_CF_DEFAULT_COUNT);

	const char *v4_list = "# refreshed v4\n198.51.100.0/24\n\n";
	const char *v6_list = "# refreshed v6\n2001:db8:cafe::/48\n";
	CHECK_EQ(hw_cf_load_cidrs_text(&set, v4_list, v6_list), 0);

	CHECK_EQ(hw_cf_cidr_set_contains(&set, (const struct sockaddr *)&orig_cf), 0);
	CHECK_EQ(hw_cf_cidr_set_contains(&set, (const struct sockaddr *)&custom_v4), 1);
	CHECK_EQ(hw_cf_cidr_set_contains(&set, (const struct sockaddr *)&custom_v6), 1);

	// Failed refresh leaves active snapshot intact.
	CHECK_EQ(hw_cf_load_cidrs_text(&set, "not-a-cidr\n", NULL), -1);
	CHECK_EQ(hw_cf_cidr_set_contains(&set, (const struct sockaddr *)&custom_v4), 1);

	// Resolve with custom cf_cidrs in cfg.
	hw_real_ip_cfg cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.trust_cloudflare = 1;
	cfg.cf_cidrs = &set;

	hw_http_request req;
	memset(&req, 0, sizeof(req));
	add_header(&req, "CF-Connecting-IP", "203.0.113.7");
	char out[HW_IP_STR_LEN];
	CHECK_EQ(hw_real_ip_resolve(&cfg, (const struct sockaddr *)&custom_v4, &req, out, sizeof(out)), 1);
	CHECK_STR(out, "203.0.113.7");

	// Release old snapshot after swap.
	hw_cf_cidr_snapshot_release(held);
	hw_cf_cidr_set_free(&set);
}

static void test_local_and_trusted_proxy(void) {
	hw_cidr proxy_cidr;
	CHECK_EQ(hw_cidr_parse("10.10.0.0/16", &proxy_cidr), 0);

	hw_real_ip_cfg cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.trust_local = 1;
	cfg.trusted_proxies = &proxy_cidr;
	cfg.trusted_proxy_count = 1;

	char out[HW_IP_STR_LEN];
	struct sockaddr_storage local_v4 = make_addr("127.0.0.1");
	struct sockaddr_storage local_v6 = make_addr("::1");
	struct sockaddr_storage proxy_peer = make_addr("10.10.5.9");

	// Default header for local proxy is X-Real-IP.
	hw_http_request req;
	memset(&req, 0, sizeof(req));
	add_header(&req, "X-Real-IP", "203.0.113.10");
	CHECK_EQ(hw_real_ip_resolve(&cfg, (const struct sockaddr *)&local_v4, &req, out, sizeof(out)), 1);
	CHECK_STR(out, "203.0.113.10");
	CHECK_EQ(hw_real_ip_resolve(&cfg, (const struct sockaddr *)&local_v6, &req, out, sizeof(out)), 1);
	CHECK_STR(out, "203.0.113.10");

	// Fallback to X-Forwarded-For skipping trusted internal proxies.
	memset(&req, 0, sizeof(req));
	add_header(&req, "X-Forwarded-For", "198.51.100.2, 203.0.113.21, 10.10.5.1, 127.0.0.1");
	CHECK_EQ(hw_real_ip_resolve(&cfg, (const struct sockaddr *)&proxy_peer, &req, out, sizeof(out)), 1);
	CHECK_STR(out, "203.0.113.21");

	// Custom real_ip_header.
	cfg.real_ip_header = "X-Client-IP";
	memset(&req, 0, sizeof(req));
	add_header(&req, "X-Client-IP", "203.0.113.99");
	CHECK_EQ(hw_real_ip_resolve(&cfg, (const struct sockaddr *)&local_v4, &req, out, sizeof(out)), 1);
	CHECK_STR(out, "203.0.113.99");
}

static void test_reviq_default_domains(void) {
	hw_hostlist list;
	memset(&list, 0, sizeof(list));
	CHECK_EQ(hw_reviq_apply_default_domains(&list), 0);
	CHECK_EQ(list.count, HW_REVIQ_DEFAULT_DOMAIN_COUNT);

	CHECK_EQ(hw_hostlist_allows(&list, "rev.iq", 6), 1);
	CHECK_EQ(hw_hostlist_allows(&list, "cdn.rev.iq", 10), 1);
	CHECK_EQ(hw_hostlist_allows(&list, "ad.doubleclick.net", 18), 1);
	CHECK_EQ(hw_hostlist_allows(&list, "pagead2.googlesyndication.com", 29), 1);
	CHECK_EQ(hw_hostlist_allows(&list, "www.googleadservices.com", 24), 1);
	CHECK_EQ(hw_hostlist_allows(&list, "ib.adnxs.com", 12), 1);
	CHECK_EQ(hw_hostlist_allows(&list, "ads.pubmatic.com", 16), 1);
	CHECK_EQ(hw_hostlist_allows(&list, "fastlane.rubiconproject.com", 27), 1);
	CHECK_EQ(hw_hostlist_allows(&list, "rtb.openx.net", 13), 1);
	CHECK_EQ(hw_hostlist_allows(&list, "bidder.criteo.com", 17), 1);
	CHECK_EQ(hw_hostlist_allows(&list, "c.amazon-adsystem.com", 21), 1);
	CHECK_EQ(hw_hostlist_allows(&list, "httpbin.org", 11), 1);
	CHECK_EQ(hw_hostlist_allows(&list, "example.com", 11), 0);

	// hw_reviq_is_ad_domain matches ad networks (for Origin/Referer spoofing) and excludes httpbin.org/example.com.
	CHECK_EQ(hw_reviq_is_ad_domain("cdn.rev.iq", 10), 1);
	CHECK_EQ(hw_reviq_is_ad_domain("securepubads.g.doubleclick.net", 30), 1);
	CHECK_EQ(hw_reviq_is_ad_domain("pagead2.googlesyndication.com", 29), 1);
	CHECK_EQ(hw_reviq_is_ad_domain("ib.adnxs.com", 12), 1);
	CHECK_EQ(hw_reviq_is_ad_domain("httpbin.org", 11), 0);
	CHECK_EQ(hw_reviq_is_ad_domain("example.com", 11), 0);
}

static void test_reviq_head_injection_and_idempotency(void) {
	hw_reviq_cfg cfg;
	hw_reviq_cfg_defaults(&cfg);
	cfg.enabled = 1;
	CHECK_EQ(hw_reviq_cfg_set_default_site(&cfg, "site_abc-123.v1"), 0);
	CHECK_EQ(hw_reviq_cfg_add_host(&cfg, "special.example.com", "special_99"), 0);
	CHECK_EQ(hw_reviq_cfg_add_host(&cfg, "off.example.com", "off"), 0);

	uint8_t *out = NULL;
	size_t out_len = 0;

	// 1. Lowercase <head>
	const char *h1 = "<!doctype html><html><head><title>Hi</title></head><body>ok</body></html>";
	CHECK_EQ(hw_reviq_inject_head(&cfg, "app.example.com", (const uint8_t *)h1, strlen(h1), &out, &out_len), 1);
	CHECK(out != NULL, "injected");
	CHECK(strstr((const char *)out, "<head><script async src=\"https://cdn.rev.iq/tag.js?id=site_abc-123.v1\"") != NULL,
	      "injected right after <head>");
	CHECK(strstr((const char *)out, "data-reviq-host=\"app.example.com\"") != NULL, "host attr present");

	// Idempotency: running injection a second time returns 0 with no alloc.
	uint8_t *out2 = NULL;
	size_t out2_len = 0;
	CHECK_EQ(hw_reviq_inject_head(&cfg, "app.example.com", out, out_len, &out2, &out2_len), 0);
	CHECK(out2 == NULL, "no alloc on idempotent skip");
	free(out);

	// 2. Uppercase <HEAD>
	const char *h2 = "<HTML><HEAD><TITLE>UP</TITLE></HEAD></HTML>";
	CHECK_EQ(hw_reviq_inject_head(&cfg, "special.example.com", (const uint8_t *)h2, strlen(h2), &out, &out_len), 1);
	CHECK(strstr((const char *)out, "<HEAD><script async src=\"https://cdn.rev.iq/tag.js?id=special_99\"") != NULL,
	      "uppercase HEAD and per-host site_id");
	free(out);

	// 3. <head lang="en"> with attributes
	const char *h3 = "<html><head lang=\"en\" data-x=\"a>b\"><meta charset=\"utf-8\"></head></html>";
	CHECK_EQ(hw_reviq_inject_head(&cfg, "app.example.com", (const uint8_t *)h3, strlen(h3), &out, &out_len), 1);
	CHECK(strstr((const char *)out, "<head lang=\"en\" data-x=\"a>b\"><script async src=\"") != NULL,
	      "attributes and quoted > handled");
	free(out);

	// 4. Skipping <header> (must not inject into <header>, must inject into <head> or skip if only <header>)
	const char *h4 = "<html><header>Nav</header><head><title>T</title></head></html>";
	CHECK_EQ(hw_reviq_inject_head(&cfg, "app.example.com", (const uint8_t *)h4, strlen(h4), &out, &out_len), 1);
	CHECK(strstr((const char *)out, "<header>Nav</header><head><script async ") != NULL, "skipped <header>");
	free(out);

	const char *h4_only_header = "<html><body><header>Just a header</header></body></html>";
	CHECK_EQ(hw_reviq_inject_head(&cfg, "app.example.com", (const uint8_t *)h4_only_header, strlen(h4_only_header),
	                              &out, &out_len),
	         0);
	CHECK(out == NULL, "header-only skipped");

	// 5. Fallback to </head> when opening <head> is missing.
	const char *h5 = "<html><title>NoOpen</title></head><body>x</body></html>";
	CHECK_EQ(hw_reviq_inject_head(&cfg, "app.example.com", (const uint8_t *)h5, strlen(h5), &out, &out_len), 1);
	CHECK(strstr((const char *)out, "</script></head>") != NULL, "injected before </head>");
	free(out);

	// 6. Disabled host and non-HTML JSON are skipped.
	CHECK_EQ(hw_reviq_inject_head(&cfg, "off.example.com", (const uint8_t *)h1, strlen(h1), &out, &out_len), 0);
	CHECK(out == NULL, "disabled host skipped");

	const char *json = "{\"hello\":\"world\"}";
	CHECK_EQ(hw_reviq_inject_head(&cfg, "app.example.com", (const uint8_t *)json, strlen(json), &out, &out_len), 0);
	CHECK(out == NULL, "non-HTML skipped");
}

static void test_reviq_sanitization_and_kv_reload(void) {
	hw_reviq_cfg cfg;
	hw_reviq_cfg_defaults(&cfg);
	cfg.enabled = 1;
	CHECK_EQ(hw_reviq_cfg_set_default_site(&cfg, "good_site-1"), 0);

	// Reject XSS / injection characters in site_id, host, and script_base.
	CHECK_EQ(hw_reviq_cfg_set_default_site(&cfg, "bad\"><script>alert(1)</script>"), -1);
	CHECK_EQ(hw_reviq_cfg_set_default_site(&cfg, "bad site"), -1);
	CHECK_EQ(hw_reviq_cfg_add_host(&cfg, "bad\"host.com", "ok"), -1);
	CHECK_EQ(hw_reviq_cfg_set_script_base(&cfg, "http://insecure.example/tag.js"), -1);
	CHECK_EQ(hw_reviq_cfg_set_script_base(&cfg, "https://cdn.rev.iq/tag.js\" onclick=\"x"), -1);

	const char *html = "<html><head></head></html>";
	uint8_t *out = NULL;
	size_t out_len = 0;
	CHECK_EQ(hw_reviq_inject_head(&cfg, "evil.com\"><script>alert(1)</script>", (const uint8_t *)html, strlen(html),
	                              &out, &out_len),
	         -1);
	CHECK(out == NULL, "rejected XSS host");

	// KV config file hot-reload.
	char path[128];
	hw_test_tmp(path, sizeof(path), "reviq-cfg");
	int fd = mkstemp(path);
	CHECK(fd >= 0, "mkstemp");
	const char *kv = "# Rev.IQ config\n"
	                 "enabled = true\n"
	                 "site_id = global_v2\n"
	                 "script_base = https://cdn.rev.iq/v2/tag.js\n"
	                 "host.*.fracit.al = fracital_id\n"
	                 "host.disabled.fracit.al = off\n";
	CHECK_EQ(write(fd, kv, strlen(kv)), (ssize_t)strlen(kv));
	close(fd);

	CHECK_EQ(hw_reviq_cfg_load_file(&cfg, path), 0);
	unlink(path);

	char site[HW_REVIQ_SITE_ID_LEN];
	CHECK_EQ(hw_reviq_resolve_site_id(&cfg, "sub.fracit.al", site, sizeof(site)), 1);
	CHECK_STR(site, "fracital_id");
	CHECK_EQ(hw_reviq_resolve_site_id(&cfg, "sub.fracit.al:443", site, sizeof(site)), 1);
	CHECK_STR(site, "fracital_id");
	CHECK_EQ(hw_reviq_resolve_site_id(&cfg, "disabled.fracit.al", site, sizeof(site)), 0);
	CHECK_EQ(hw_reviq_resolve_site_id(&cfg, "other.org", site, sizeof(site)), 1);
	CHECK_STR(site, "global_v2");
}

int main(void) {
	RUN(test_cf_embedded_ipv4_ipv6_and_mapped);
	RUN(test_cf_real_ip_and_spoofing_rejection);
	RUN(test_cf_custom_cidr_refresh);
	RUN(test_local_and_trusted_proxy);
	RUN(test_reviq_default_domains);
	RUN(test_reviq_head_injection_and_idempotency);
	RUN(test_reviq_sanitization_and_kv_reload);
	return 0;
}
