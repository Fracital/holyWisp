/*
 * tests/test_hdr_norm.c - unit tests for response header canonicalization, deduplication,
 * injection rejection, and RFC 9110 date/conditional helpers.
 */
#include "server/hdr_norm.h"
#include "test.h"

#include <stdint.h>
#include <string.h>

static void test_openresty_http1_head_normalize(void) {
	const char raw[] = "HTTP/1.1 200 OK\r\n"
	                   "server: openresty\r\n"
	                   "X-Powered-By: Express\r\n"
	                   "content-type: text/plain\r\n"
	                   "Content-Type: text/html; charset=utf-8\r\n"
	                   "vary: Accept-Encoding\r\n"
	                   "vary: Accept-Encoding\r\n"
	                   "vary: Origin\r\n"
	                   "Set-Cookie: sid=abc; Path=/; HttpOnly\r\n"
	                   "Set-Cookie: theme=dark; Path=/\r\n"
	                   "x-cache-status: MISS\r\n"
	                   "X-Cache-Status: HIT\r\n"
	                   "Link: </a.css>; rel=preload\r\n"
	                   "Link: </b.js>; rel=preload\r\n"
	                   "\r\n";

	uint8_t out[4096];
	size_t out_len = 0;
	CHECK_EQ(hw_hdr_normalize_http1_head((const uint8_t *)raw, sizeof(raw) - 1, out, sizeof(out), &out_len), 0);
	CHECK(out_len > 0 && out_len < sizeof(out), "output length valid");
	out[out_len] = '\0';

	const char expected[] = "HTTP/1.1 200 OK\r\n"
	                        "Content-Type: text/html; charset=utf-8\r\n"
	                        "Vary: Accept-Encoding, Origin\r\n"
	                        "Set-Cookie: sid=abc; Path=/; HttpOnly\r\n"
	                        "Set-Cookie: theme=dark; Path=/\r\n"
	                        "X-Cache-Status: HIT\r\n"
	                        "Link: </a.css>; rel=preload\r\n"
	                        "Link: </b.js>; rel=preload\r\n"
	                        "\r\n";

	CHECK_EQ(out_len, sizeof(expected) - 1);
	CHECK_STR((const char *)out, expected);
	CHECK(strstr((const char *)out, "openresty") == NULL, "server stripped");
	CHECK(strstr((const char *)out, "Express") == NULL, "x-powered-by stripped");
}

static void test_strip_and_vary_wildcard(void) {
	hw_hdr_list hl;
	hw_hdr_list_init(&hl);

	// All six software-disclosure headers are stripped regardless of case.
	CHECK_EQ(hw_hdr_list_add(&hl, "Server", "nginx/1.25"), 0);
	CHECK_EQ(hw_hdr_list_add(&hl, "x-powered-by", "PHP/8.3"), 0);
	CHECK_EQ(hw_hdr_list_add(&hl, "X-AspNet-Version", "4.0.30319"), 0);
	CHECK_EQ(hw_hdr_list_add(&hl, "x-aspnetmvc-version", "5.2"), 0);
	CHECK_EQ(hw_hdr_list_add(&hl, "X-Runtime", "0.012345"), 0);
	CHECK_EQ(hw_hdr_list_add(&hl, "X-Generator", "Drupal 10"), 0);
	CHECK_EQ(hl.count, 0);

	// Vary merging, case-insensitive deduplication, and wildcard dominance.
	CHECK_EQ(hw_hdr_list_add(&hl, "vary", "Accept-Encoding, Origin"), 0);
	CHECK_EQ(hw_hdr_list_add(&hl, "Vary", "accept-encoding"), 0);
	CHECK_EQ(hw_hdr_list_add(&hl, "VARY", "Accept-Language"), 0);
	CHECK_EQ(hl.count, 1);
	CHECK_STR(hl.items[0].name, "Vary");
	CHECK_STR(hl.items[0].value, "Accept-Encoding, Origin, Accept-Language");

	CHECK_EQ(hw_hdr_list_add(&hl, "Vary", "*"), 0);
	CHECK_STR(hl.items[0].value, "*");
	CHECK_EQ(hw_hdr_list_add(&hl, "Vary", "Cookie"), 0);
	CHECK_STR(hl.items[0].value, "*");

	// Multi-value headers preserve duplicates.
	CHECK_EQ(hw_hdr_list_add(&hl, "Warning", "199 - \"misc1\""), 0);
	CHECK_EQ(hw_hdr_list_add(&hl, "Warning", "199 - \"misc2\""), 0);
	CHECK_EQ(hw_hdr_list_add(&hl, "WWW-Authenticate", "Basic realm=\"a\""), 0);
	CHECK_EQ(hw_hdr_list_add(&hl, "WWW-Authenticate", "Bearer realm=\"b\""), 0);
	CHECK_EQ(hl.count, 5);

	char buf[1024];
	size_t len = 0;
	CHECK_EQ(hw_hdr_list_format(&hl, buf, sizeof(buf), &len), 0);
	CHECK_EQ(len, strlen(buf));
	CHECK(strstr(buf, "Vary: *\r\n") != NULL, "vary wildcard formatted");
	CHECK(strstr(buf, "Warning: 199 - \"misc1\"\r\nWarning: 199 - \"misc2\"\r\n") != NULL, "warnings preserved");
}

static void test_injection_and_malformed_rejection(void) {
	hw_hdr_list hl;
	hw_hdr_list_init(&hl);

	// CR/LF injection in name or value must fail, even on stripped headers.
	CHECK_EQ(hw_hdr_list_add(&hl, "X-Test\r\nEvil", "1"), -1);
	CHECK_EQ(hw_hdr_list_add(&hl, "X-Test", "ok\r\nSet-Cookie: pwn=1"), -1);
	CHECK_EQ(hw_hdr_list_add(&hl, "X-Test", "ok\nnext"), -1);
	CHECK_EQ(hw_hdr_list_add(&hl, "X-Test", "ok\r"), -1);
	CHECK_EQ(hw_hdr_list_add(&hl, "Server", "nginx\r\nSet-Cookie: pwn=1"), -1);
	CHECK_EQ(hw_hdr_list_add(&hl, "", "val"), -1);
	CHECK_EQ(hw_hdr_list_add(&hl, "Bad Name", "val"), -1);
	CHECK_EQ(hl.count, 0);

	// Embedded NUL in raw HTTP/1.1 head must be rejected.
	const uint8_t nul_head[] = "HTTP/1.1 200 OK\r\nX-Foo: a\0b\r\n\r\n";
	uint8_t out[256];
	size_t out_len = 0;
	CHECK_EQ(hw_hdr_normalize_http1_head(nul_head, sizeof(nul_head) - 1, out, sizeof(out), &out_len), -1);

	// Bare LF line ending must be rejected.
	const char bare_lf[] = "HTTP/1.1 200 OK\nContent-Type: text/plain\n\n";
	CHECK_EQ(hw_hdr_normalize_http1_head((const uint8_t *)bare_lf, sizeof(bare_lf) - 1, out, sizeof(out), &out_len),
	         -1);

	// Obsolete line folding must be rejected.
	const char obs_fold[] = "HTTP/1.1 200 OK\r\nX-Foo: a\r\n b\r\n\r\n";
	CHECK_EQ(hw_hdr_normalize_http1_head((const uint8_t *)obs_fold, sizeof(obs_fold) - 1, out, sizeof(out), &out_len),
	         -1);

	// Missing terminating CRLF must be rejected.
	const char truncated[] = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n";
	CHECK_EQ(hw_hdr_normalize_http1_head((const uint8_t *)truncated, sizeof(truncated) - 1, out, sizeof(out), &out_len),
	         -1);
}

static void test_http_date_roundtrip(void) {
	const char *sample = "Mon, 14 Dec 2026 22:57:06 GMT";
	int64_t ts = 0;
	CHECK_EQ(hw_http_parse_date(sample, &ts), 0);

	char fmt[64];
	CHECK_EQ(hw_http_format_date(ts, fmt, sizeof(fmt)), 0);
	CHECK_STR(fmt, sample);

	// Epoch round-trip.
	int64_t epoch = -1;
	CHECK_EQ(hw_http_parse_date("Thu, 01 Jan 1970 00:00:00 GMT", &epoch), 0);
	CHECK_EQ(epoch, 0);
	CHECK_EQ(hw_http_format_date(0, fmt, sizeof(fmt)), 0);
	CHECK_STR(fmt, "Thu, 01 Jan 1970 00:00:00 GMT");

	// Leap years (2000 and 2024 valid, 2023 and 2100 invalid).
	int64_t leap = 0;
	CHECK_EQ(hw_http_parse_date("Thu, 29 Feb 2024 12:34:56 GMT", &leap), 0);
	CHECK_EQ(hw_http_format_date(leap, fmt, sizeof(fmt)), 0);
	CHECK_STR(fmt, "Thu, 29 Feb 2024 12:34:56 GMT");

	CHECK_EQ(hw_http_parse_date("Tue, 29 Feb 2000 00:00:00 GMT", &leap), 0);
	CHECK_EQ(hw_http_parse_date("Wed, 29 Feb 2023 00:00:00 GMT", &leap), -1);
	CHECK_EQ(hw_http_parse_date("Mon, 29 Feb 2100 00:00:00 GMT", &leap), -1);
	CHECK_EQ(hw_http_parse_date("Mon, 14 Dec 2026 22:57:06 UTC", &leap), -1);
	CHECK_EQ(hw_http_parse_date("Mon, 14 Dec 2026 24:00:00 GMT", &leap), -1);
	CHECK_EQ(hw_http_parse_date("not a date", &leap), -1);
	CHECK_EQ(hw_http_format_date(ts, fmt, 29), -1);
}

static void test_conditionals_ims_and_if_range(void) {
	const char *date_hdr = "Mon, 14 Dec 2026 22:57:06 GMT";
	int64_t mtime = 0;
	CHECK_EQ(hw_http_parse_date(date_hdr, &mtime), 0);

	// If-Modified-Since: 304 when mtime <= ims, 200 when mtime > ims or invalid header.
	CHECK_EQ(hw_http_if_modified_since_304(date_hdr, mtime), 1);
	CHECK_EQ(hw_http_if_modified_since_304(date_hdr, mtime - 10), 1);
	CHECK_EQ(hw_http_if_modified_since_304(date_hdr, mtime + 1), 0);
	CHECK_EQ(hw_http_if_modified_since_304("garbage", mtime), 0);
	CHECK_EQ(hw_http_if_modified_since_304(NULL, mtime), 0);

	// If-Range: strong ETag match succeeds; weak ETag never matches (RFC 9110 Section 13.1.5).
	CHECK_EQ(hw_http_if_range_matches("\"v1-abc\"", "\"v1-abc\"", mtime), 1);
	CHECK_EQ(hw_http_if_range_matches("\"v1-abc\"", "\"v2-def\"", mtime), 0);
	CHECK_EQ(hw_http_if_range_matches("W/\"v1-abc\"", "\"v1-abc\"", mtime), 0);
	CHECK_EQ(hw_http_if_range_matches("W/\"v1-abc\"", "W/\"v1-abc\"", mtime), 0);
	CHECK_EQ(hw_http_if_range_matches("\"v1-abc\"", "W/\"v1-abc\"", mtime), 0);
	CHECK_EQ(hw_http_if_range_matches("\"v1-abc\"", NULL, mtime), 0);

	// If-Range: exact Last-Modified date match succeeds; off-by-one fails.
	CHECK_EQ(hw_http_if_range_matches(date_hdr, "\"v1-abc\"", mtime), 1);
	CHECK_EQ(hw_http_if_range_matches(date_hdr, "\"v1-abc\"", mtime - 1), 0);
	CHECK_EQ(hw_http_if_range_matches(date_hdr, "\"v1-abc\"", mtime + 1), 0);
	CHECK_EQ(hw_http_if_range_matches("invalid", "\"v1-abc\"", mtime), 0);
	CHECK_EQ(hw_http_if_range_matches(NULL, "\"v1-abc\"", mtime), 0);
}

int main(void) {
	RUN(test_openresty_http1_head_normalize);
	RUN(test_strip_and_vary_wildcard);
	RUN(test_injection_and_malformed_rejection);
	RUN(test_http_date_roundtrip);
	RUN(test_conditionals_ims_and_if_range);
	return 0;
}
