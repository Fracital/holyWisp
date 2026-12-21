/*
 * tests/test_fingerprint.c - unit tests for inbound TLS/HTTP fingerprinting, bot scoring,
 * and outbound Chrome-mimic HTTP header serialization.
 */
#include "server/fingerprint.h"
#include "test.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

// Helper to append big-endian integers into a test ClientHello buffer.
typedef struct {
	uint8_t data[2048];
	size_t len;
} ch_buf;

static void ch_u8(ch_buf *b, uint8_t v) {
	b->data[b->len++] = v;
}

static void ch_u16(ch_buf *b, uint16_t v) {
	b->data[b->len++] = (uint8_t)(v >> 8);
	b->data[b->len++] = (uint8_t)(v & 0xffu);
}

static void ch_bytes(ch_buf *b, const void *p, size_t n) {
	memcpy(b->data + b->len, p, n);
	b->len += n;
}

static void build_test_client_hello(ch_buf *out, int wrap_record, int with_grease, int swap_ext_order, const char *sni,
                                    const char *alpn) {
	memset(out, 0, sizeof(*out));
	ch_buf body;
	memset(&body, 0, sizeof(body));

	ch_u16(&body, 0x0303u); // legacy_version TLS 1.2
	for (int i = 0; i < 32; i++) ch_u8(&body, (uint8_t)(i + 1));
	ch_u8(&body, 0); // empty session_id

	// Cipher suites
	static const uint16_t CIPHERS[] = {0x1301u, 0x1302u, 0x1303u, 0xc02bu, 0xc02fu, 0xcca9u, 0xcca8u};
	size_t cs_cnt = sizeof(CIPHERS) / sizeof(CIPHERS[0]) + (with_grease ? 1u : 0u);
	ch_u16(&body, (uint16_t)(cs_cnt * 2u));
	if (with_grease) ch_u16(&body, 0x2a2au);
	for (size_t i = 0; i < sizeof(CIPHERS) / sizeof(CIPHERS[0]); i++) ch_u16(&body, CIPHERS[i]);

	// Compression methods: null
	ch_u8(&body, 1);
	ch_u8(&body, 0);

	// Extensions
	ch_buf exts;
	memset(&exts, 0, sizeof(exts));
	if (with_grease) {
		ch_u16(&exts, 0x4a4au);
		ch_u16(&exts, 0);
	}
	if (sni && *sni && !swap_ext_order) {
		size_t slen = strlen(sni);
		ch_u16(&exts, 0x0000u);
		ch_u16(&exts, (uint16_t)(slen + 5u));
		ch_u16(&exts, (uint16_t)(slen + 3u));
		ch_u8(&exts, 0x00u);
		ch_u16(&exts, (uint16_t)slen);
		ch_bytes(&exts, sni, slen);
	}
	// supported_groups (0x000a)
	ch_u16(&exts, 0x000au);
	ch_u16(&exts, with_grease ? 8u : 6u);
	ch_u16(&exts, with_grease ? 6u : 4u);
	if (with_grease) ch_u16(&exts, 0x6a6au);
	ch_u16(&exts, 0x001du);
	ch_u16(&exts, 0x0017u);

	// ec_point_formats (0x000b)
	ch_u16(&exts, 0x000bu);
	ch_u16(&exts, 2u);
	ch_u8(&exts, 1u);
	ch_u8(&exts, 0u);

	// signature_algorithms (0x000d)
	ch_u16(&exts, 0x000du);
	ch_u16(&exts, 6u);
	ch_u16(&exts, 4u);
	ch_u16(&exts, 0x0403u);
	ch_u16(&exts, 0x0804u);

	// ALPN (0x0010)
	if (alpn && *alpn) {
		size_t alen = strlen(alpn);
		ch_u16(&exts, 0x0010u);
		ch_u16(&exts, (uint16_t)(alen + 3u));
		ch_u16(&exts, (uint16_t)(alen + 1u));
		ch_u8(&exts, (uint8_t)alen);
		ch_bytes(&exts, alpn, alen);
	}

	// supported_versions (0x002b)
	ch_u16(&exts, 0x002bu);
	ch_u16(&exts, with_grease ? 7u : 5u);
	ch_u8(&exts, with_grease ? 6u : 4u);
	if (with_grease) ch_u16(&exts, 0x8a8au);
	ch_u16(&exts, 0x0304u);
	ch_u16(&exts, 0x0303u);

	if (sni && *sni && swap_ext_order) {
		size_t slen = strlen(sni);
		ch_u16(&exts, 0x0000u);
		ch_u16(&exts, (uint16_t)(slen + 5u));
		ch_u16(&exts, (uint16_t)(slen + 3u));
		ch_u8(&exts, 0x00u);
		ch_u16(&exts, (uint16_t)slen);
		ch_bytes(&exts, sni, slen);
	}

	ch_u16(&body, (uint16_t)exts.len);
	ch_bytes(&body, exts.data, exts.len);

	size_t hs_total = 4u + body.len;
	if (wrap_record) {
		ch_u8(out, 0x16u);
		ch_u8(out, 0x03u);
		ch_u8(out, 0x01u);
		ch_u16(out, (uint16_t)hs_total);
	}
	ch_u8(out, 0x01u);
	ch_u8(out, (uint8_t)((body.len >> 16) & 0xffu));
	ch_u8(out, (uint8_t)((body.len >> 8) & 0xffu));
	ch_u8(out, (uint8_t)(body.len & 0xffu));
	ch_bytes(out, body.data, body.len);
}

static void test_tls_client_hello_stability(void) {
	ch_buf ch1, ch2, ch_swapped, ch_quic;
	build_test_client_hello(&ch1, 1, 1, 0, "Example.COM", "h2");
	build_test_client_hello(&ch2, 1, 1, 0, "Example.COM", "h2");
	build_test_client_hello(&ch_swapped, 1, 1, 1, "Example.COM", "h2");
	build_test_client_hello(&ch_quic, 0, 1, 0, "Example.COM", "h3");

	hw_fp_tls fp1, fp2, fp_swapped, fp_quic;
	CHECK_EQ(hw_fp_tls_parse(ch1.data, ch1.len, &fp1), 1);
	CHECK_EQ(hw_fp_tls_parse(ch2.data, ch2.len, &fp2), 1);
	CHECK_EQ(hw_fp_tls_parse(ch_swapped.data, ch_swapped.len, &fp_swapped), 1);
	CHECK_EQ(hw_fp_tls_parse(ch_quic.data, ch_quic.len, &fp_quic), 1);

	CHECK_EQ(fp1.present, 1);
	CHECK_EQ(fp1.from_raw_hello, 1);
	CHECK_EQ(fp1.max_version, 0x0304u);
	CHECK_EQ(fp1.cipher_count, 7u);
	CHECK_EQ(fp1.grease_count, 4);
	CHECK_STR(fp1.sni, "example.com");
	CHECK_STR(fp1.alpn[0], "h2");

	// Determinism: identical bytes produce identical JA3 and JA4 hashes.
	CHECK_STR(fp1.ja3_raw, fp2.ja3_raw);
	CHECK_STR(fp1.ja3_sha256, fp2.ja3_sha256);
	CHECK_STR(fp1.ja4_tls, fp2.ja4_tls);
	CHECK(strncmp(fp1.ja4_tls, "t13d0706h2_", 11) == 0, "unexpected ja4_tls: %s", fp1.ja4_tls);

	// Swapped extension order changes JA3 (order-sensitive) while JA4 remains stable (sorted).
	CHECK(strcmp(fp1.ja3_sha256, fp_swapped.ja3_sha256) != 0, "JA3 should reflect extension order");
	CHECK_STR(fp1.ja4_tls, fp_swapped.ja4_tls);

	// QUIC raw handshake message (no 5-byte TLS record header).
	CHECK_EQ(fp_quic.is_quic, 1);
	CHECK(strncmp(fp_quic.ja4_tls, "q13d0706h3_", 11) == 0, "unexpected quic ja4_tls: %s", fp_quic.ja4_tls);

	// Truncated buffer returns 0 (incomplete), garbage returns -1.
	hw_fp_tls trunc;
	CHECK_EQ(hw_fp_tls_parse(ch1.data, 10, &trunc), 0);
	const uint8_t bad[8] = {'G', 'E', 'T', ' ', '/', ' ', 'H', 'T'};
	CHECK_EQ(hw_fp_tls_parse(bad, sizeof(bad), &trunc), -1);
}

static void test_tls_meta_fallback(void) {
	hw_fp_tls m1, m2;
	CHECK_EQ(hw_fp_tls_from_meta("Edge.Fracit.Al", "h2", 0x0304u, &m1), 0);
	CHECK_EQ(hw_fp_tls_from_meta("edge.fracit.al", "h2", 0x0304u, &m2), 0);
	CHECK_EQ(m1.present, 1);
	CHECK_EQ(m1.from_raw_hello, 0);
	CHECK_STR(m1.sni, "edge.fracit.al");
	CHECK_STR(m1.ja4_tls, m2.ja4_tls);
	CHECK(strncmp(m1.ja4_tls, "t13d0000h2_", 11) == 0, "unexpected meta ja4_tls: %s", m1.ja4_tls);
}

static void test_http_header_order_and_cookies(void) {
	const char *req_a = "GET /index.html HTTP/1.1\r\n"
	                    "Host: example.com\r\n"
	                    "User-Agent: Mozilla/5.0\r\n"
	                    "Accept: text/html\r\n"
	                    "Accept-Language: en-US,en;q=0.9\r\n"
	                    "Cookie: sid=alpha; theme=dark\r\n"
	                    "\r\n";
	const char *req_a_same_order_diff_cookie_val = "GET /index.html HTTP/1.1\r\n"
	                                               "Host: example.com\r\n"
	                                               "User-Agent: Mozilla/5.0\r\n"
	                                               "Accept: text/html\r\n"
	                                               "Accept-Language: en-US,en;q=0.9\r\n"
	                                               "Cookie: sid=DIFFERENT; theme=light\r\n"
	                                               "\r\n";
	const char *req_b_reordered = "GET /index.html HTTP/1.1\r\n"
	                              "Host: example.com\r\n"
	                              "Accept: text/html\r\n"
	                              "User-Agent: Mozilla/5.0\r\n"
	                              "Accept-Language: en-US,en;q=0.9\r\n"
	                              "Cookie: sid=alpha; theme=dark\r\n"
	                              "\r\n";
	const char *req_c_cookie_reordered = "GET /index.html HTTP/1.1\r\n"
	                                     "Host: example.com\r\n"
	                                     "User-Agent: Mozilla/5.0\r\n"
	                                     "Accept: text/html\r\n"
	                                     "Accept-Language: en-US,en;q=0.9\r\n"
	                                     "Cookie: theme=dark; sid=alpha\r\n"
	                                     "\r\n";

	hw_fp_http fa1, fa2, fa_val, fb, fc;
	CHECK_EQ(hw_fp_http_parse((const uint8_t *)req_a, strlen(req_a), HW_FP_TRANSPORT_HTTP1, &fa1), 0);
	CHECK_EQ(hw_fp_http_parse((const uint8_t *)req_a, strlen(req_a), HW_FP_TRANSPORT_HTTP1, &fa2), 0);
	CHECK_EQ(hw_fp_http_parse((const uint8_t *)req_a_same_order_diff_cookie_val,
	                          strlen(req_a_same_order_diff_cookie_val), HW_FP_TRANSPORT_HTTP1, &fa_val),
	         0);
	CHECK_EQ(hw_fp_http_parse((const uint8_t *)req_b_reordered, strlen(req_b_reordered), HW_FP_TRANSPORT_HTTP1, &fb),
	         0);
	CHECK_EQ(hw_fp_http_parse((const uint8_t *)req_c_cookie_reordered, strlen(req_c_cookie_reordered),
	                          HW_FP_TRANSPORT_HTTP1, &fc),
	         0);

	// Same request bytes -> identical fingerprint.
	CHECK_STR(fa1.ja4h, fa2.ja4h);
	CHECK_STR(fa1.header_order_hash, fa2.header_order_hash);
	CHECK(strncmp(fa1.ja4h, "ge11cn04enus_", 13) == 0, "unexpected ja4h: %s", fa1.ja4h);

	// Cookie value changes do not destabilize JA4H.
	CHECK_STR(fa1.ja4h, fa_val.ja4h);

	// Different header order -> different JA4H and header_order_hash.
	CHECK(strcmp(fa1.ja4h, fb.ja4h) != 0, "reordered headers must change ja4h");
	CHECK(strcmp(fa1.header_order_hash, fb.header_order_hash) != 0, "reordered headers must change header_order_hash");

	// Different cookie order -> different JA4H.
	CHECK(strcmp(fa1.ja4h, fc.ja4h) != 0, "reordered cookies must change ja4h");
}

static void test_scoring_curl_vs_chrome(void) {
	const char *curl_req = "GET / HTTP/1.1\r\n"
	                       "Host: holywisp.fracit.al\r\n"
	                       "User-Agent: curl/8.5.0\r\n"
	                       "Accept: */*\r\n"
	                       "\r\n";

	const char *chrome_req =
	    "GET / HTTP/1.1\r\n"
	    "Host: holywisp.fracit.al\r\n"
	    "Connection: keep-alive\r\n"
	    "sec-ch-ua: \"Google Chrome\";v=\"131\", \"Chromium\";v=\"131\", \"Not_A Brand\";v=\"24\"\r\n"
	    "sec-ch-ua-mobile: ?0\r\n"
	    "sec-ch-ua-platform: \"Windows\"\r\n"
	    "Upgrade-Insecure-Requests: 1\r\n"
	    "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like "
	    "Gecko) Chrome/131.0.0.0 Safari/537.36\r\n"
	    "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8\r\n"
	    "Sec-Fetch-Site: none\r\n"
	    "Sec-Fetch-Mode: navigate\r\n"
	    "Sec-Fetch-User: ?1\r\n"
	    "Sec-Fetch-Dest: document\r\n"
	    "Accept-Encoding: gzip, deflate, br, zstd\r\n"
	    "Accept-Language: en-US,en;q=0.9\r\n"
	    "\r\n";

	ch_buf chrome_ch;
	build_test_client_hello(&chrome_ch, 1, 1, 0, "holywisp.fracit.al", "h2");

	hw_fp_client fp_curl;
	memset(&fp_curl, 0, sizeof(fp_curl));
	CHECK_EQ(hw_fp_http_parse((const uint8_t *)curl_req, strlen(curl_req), HW_FP_TRANSPORT_TLS_HTTP1, &fp_curl.http),
	         0);
	CHECK_EQ(hw_fp_client_finalize(&fp_curl), 0);

	hw_fp_client fp_chrome;
	memset(&fp_chrome, 0, sizeof(fp_chrome));
	CHECK_EQ(hw_fp_tls_parse(chrome_ch.data, chrome_ch.len, &fp_chrome.tls), 1);
	CHECK_EQ(
	    hw_fp_http_parse((const uint8_t *)chrome_req, strlen(chrome_req), HW_FP_TRANSPORT_TLS_HTTP1, &fp_chrome.http),
	    0);
	CHECK_EQ(hw_fp_client_finalize(&fp_chrome), 0);

	hw_fp_profile prof;
	hw_fp_profile_defaults(&prof);
	CHECK_EQ(prof.max_score, 45);

	hw_fp_score_result res_curl, res_chrome;
	int s_curl = hw_fingerprint_score(&fp_curl, &prof, &res_curl);
	int s_chrome = hw_fingerprint_score(&fp_chrome, &prof, &res_chrome);

	CHECK(s_curl >= 80, "expected curl score >= 80, got %d", s_curl);
	CHECK_EQ(res_curl.verdict, HW_FP_VERDICT_BOT);
	CHECK_EQ(res_curl.hard_fail, 1);
	CHECK_EQ(res_curl.challenge_required, 1);
	CHECK(res_curl.signal_count >= 3u, "expected multiple signals for curl, got %zu", res_curl.signal_count);
	CHECK_EQ(strlen(res_curl.signals_hash), 16u);

	CHECK_EQ(s_chrome, 0);
	CHECK_EQ(res_chrome.verdict, HW_FP_VERDICT_HUMAN);
	CHECK_EQ(res_chrome.hard_fail, 0);
	CHECK_EQ(res_chrome.challenge_required, 0);
	CHECK_EQ(res_chrome.signal_count, 0u);

	// Spoofed Chrome UA without client hints and without TLS GREASE must exceed max_score (45).
	const char *spoof_req = "GET / HTTP/1.1\r\n"
	                        "Host: holywisp.fracit.al\r\n"
	                        "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like "
	                        "Gecko) Chrome/131.0.0.0 Safari/537.36\r\n"
	                        "Accept: */*\r\n"
	                        "Accept-Encoding: gzip\r\n"
	                        "\r\n";
	ch_buf nogrease_ch;
	build_test_client_hello(&nogrease_ch, 1, 0, 0, "holywisp.fracit.al", "http/1.1");

	hw_fp_client fp_spoof;
	memset(&fp_spoof, 0, sizeof(fp_spoof));
	CHECK_EQ(hw_fp_tls_parse(nogrease_ch.data, nogrease_ch.len, &fp_spoof.tls), 1);
	CHECK_EQ(hw_fp_http_parse((const uint8_t *)spoof_req, strlen(spoof_req), HW_FP_TRANSPORT_TLS_HTTP1, &fp_spoof.http),
	         0);
	hw_fp_score_result res_spoof;
	int s_spoof = hw_fingerprint_score(&fp_spoof, &prof, &res_spoof);
	CHECK(s_spoof > prof.max_score, "spoofed Chrome should exceed max_score (45), got %d", s_spoof);
	CHECK_EQ(res_spoof.challenge_required, 1);
}

static void test_outbound_mimic_profile(void) {
	const hw_fp_mimic_profile *prof = hw_fp_mimic_get_profile(HW_FP_MIMIC_CHROME_WIN);
	CHECK(prof != NULL, "chrome-win profile must exist");
	CHECK(prof->min_tls_version >= 0x0303u, "mimic must never downgrade TLS below 1.2");
	CHECK_STR(prof->alpn_csv, "h2,http/1.1");
	CHECK(prof->header_order_count == 14u, "expected 14 standard Chrome HTTP/1.1 headers");

	hw_fp_mimic_config cfg;
	hw_fp_mimic_config_defaults(&cfg);
	cfg.mode = HW_FP_MIMIC_CHROME_WIN;
	cfg.ua_rotation_seed = 0;

	hw_fp_hdr extra[1];
	memset(extra, 0, sizeof(extra));
	snprintf(extra[0].name, sizeof(extra[0].name), "Cookie");
	snprintf(extra[0].value, sizeof(extra[0].value), "session=ok");

	char out[2048];
	size_t out_len = 0;
	CHECK_EQ(hw_fp_mimic_format_http1(&cfg, "GET", "/test", "example.com", extra, 1, out, sizeof(out), &out_len), 0);
	CHECK(out_len > 0 && out_len < sizeof(out), "formatted request length out of range");

	// Parse emitted request back and verify exact header order + casing against documented profile.
	hw_fp_http parsed;
	CHECK_EQ(hw_fp_http_parse((const uint8_t *)out, out_len, HW_FP_TRANSPORT_TLS_HTTP1, &parsed), 0);
	CHECK_EQ(parsed.header_count, prof->header_order_count + 1u);
	for (size_t i = 0; i < prof->header_order_count; i++) {
		CHECK_STR(parsed.headers[i].name, prof->header_order[i]);
	}
	CHECK_STR(parsed.headers[prof->header_order_count].name, "Cookie");

	// Outbound Chrome-mimic request must score as HUMAN (0) against our own scorer.
	hw_fp_client fp_self;
	memset(&fp_self, 0, sizeof(fp_self));
	fp_self.http = parsed;
	hw_fp_score_result self_res;
	CHECK_EQ(hw_fingerprint_score(&fp_self, NULL, &self_res), 0);
	CHECK_EQ(self_res.verdict, HW_FP_VERDICT_HUMAN);

	// UA rotation stays version-locked with sec-ch-ua.
	const char *ua0 = NULL, *ch0 = NULL, *ua1 = NULL, *ch1 = NULL, *plat = NULL;
	CHECK_EQ(hw_fp_mimic_select_ua(HW_FP_MIMIC_CHROME_LINUX, 0, &ua0, &ch0, &plat), 0);
	CHECK_EQ(hw_fp_mimic_select_ua(HW_FP_MIMIC_CHROME_LINUX, 1, &ua1, &ch1, &plat), 0);
	CHECK(strcmp(ua0, ua1) != 0, "rotation seed 0 and 1 should select distinct UAs");
	CHECK(strstr(ua0, "Chrome/131.") != NULL && strstr(ch0, "v=\"131\"") != NULL, "seed 0 version lock");
	CHECK(strstr(ua1, "Chrome/132.") != NULL && strstr(ch1, "v=\"132\"") != NULL, "seed 1 version lock");
	CHECK_STR(plat, "\"Linux\"");

	// CRLF injection in path or header is rejected.
	CHECK_EQ(hw_fp_mimic_format_http1(&cfg, "GET", "/bad\r\nX-Injected: 1", "example.com", NULL, 0, out, sizeof(out),
	                                  &out_len),
	         -1);
}

int main(void) {
	RUN(test_tls_client_hello_stability);
	RUN(test_tls_meta_fallback);
	RUN(test_http_header_order_and_cookies);
	RUN(test_scoring_curl_vs_chrome);
	RUN(test_outbound_mimic_profile);
	return 0;
}
