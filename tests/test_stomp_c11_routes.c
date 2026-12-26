/*
 * tests/test_stomp_c11_routes.c - End-to-end tests for pure C11 STomp & powerMouse routes:
 *   1. POST /stomp/sync-relay (validation, redirects, Set-Cookie, gzip/deflate/br/zstd, chunked, warp hook)
 *   2. /api/commits, /api/commits/stream (SSE), /api/commits/avatars/:name (ETag, 304, git merge, cache)
 *   3. GET/HEAD /tor-client/bootstrap.zip (.br/.gz/raw, q=0, ETag/304, HEAD, expiry, torn check)
 *   4. GET /webtransport.json (upstream proxy, url injection, CORS, status forwarding)
 */
#include "holywisp/app.h"
#include "holywisp/base64.h"

#include "../src/server/internal.h"
#include "../src/server/site.h"
#include "test.h"

#include <brotli/encode.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>
#include <zstd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>

static int has_hdr(const hw_app_http_resp *resp, const char *needle) {
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strcasestr(resp->extra_headers[i], needle) != NULL) return 1;
	}
	return 0;
}

static uint16_t bind_loopback(int *out_fd) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	int one = 1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return 0;
	}
	if (listen(fd, 16) != 0) {
		close(fd);
		return 0;
	}
	socklen_t al = sizeof(addr);
	getsockname(fd, (struct sockaddr *)&addr, &al);
	*out_fd = fd;
	return ntohs(addr.sin_port);
}

typedef struct mock_srv {
	int lfd;
	uint16_t port;
	_Atomic int stop;
	pthread_t th;
	_Atomic int gh_hits;
	_Atomic int gh_saw_inm;
	_Atomic int av_hits;
	_Atomic int warp_calls;
	_Atomic int saw_auth_on_redir;
	_Atomic int saw_body_hdr_on_redir;
	_Atomic int ua_linux_hits;
	_Atomic int ua_android_hits;
	_Atomic int ua_fail;
	int wt_mode; // 0 = no url, 1 = has url, 2 = 503
} mock_srv;

static void send_all(int fd, const void *buf, size_t len) {
	const uint8_t *p = buf;
	size_t off = 0;
	while (off < len) {
		ssize_t n = send(fd, p + off, len - off, MSG_NOSIGNAL);
		if (n <= 0) break;
		off += (size_t)n;
	}
}

static void send_http(int fd, int status, const char *reason, const char *hdrs, const void *body, size_t blen) {
	char head[2048];
	int n = snprintf(head, sizeof(head), "HTTP/1.1 %d %s\r\nContent-Length: %zu\r\nConnection: close\r\n%s\r\n", status,
	                 reason, blen, hdrs ? hdrs : "");
	send_all(fd, head, (size_t)n);
	if (body && blen > 0) send_all(fd, body, blen);
}

static void *mock_srv_main(void *arg) {
	mock_srv *m = arg;
	static const char *plain = "hello-sync-relay-payload-1234567890-repeated-repeated-repeated!";
	static const uint8_t fake_png[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 1, 2, 3, 4};

	while (!atomic_load(&m->stop)) {
		fd_set fds;
		FD_ZERO(&fds);
		FD_SET(m->lfd, &fds);
		struct timeval tv = {.tv_sec = 0, .tv_usec = 50000};
		if (select(m->lfd + 1, &fds, NULL, NULL, &tv) <= 0) continue;
		int cfd = accept(m->lfd, NULL, NULL);
		if (cfd < 0) continue;
		char req[8192];
		ssize_t rn = recv(cfd, req, sizeof(req) - 1, 0);
		if (rn <= 0) {
			close(cfd);
			continue;
		}
		req[rn] = '\0';

		if (strncmp(req, "POST /echo ", 11) == 0) {
			send_http(cfd, 200, "OK", "Content-Type: text/plain\r\nSet-Cookie: a=1; Path=/\r\n", "echoed", 6);
		} else if (strncmp(req, "POST /redir1 ", 13) == 0) {
			char hdrs[256];
			snprintf(hdrs, sizeof(hdrs), "Location: /redir2\r\nSet-Cookie: hop1=one; Path=/\r\n");
			send_http(cfd, 302, "Found", hdrs, "", 0);
		} else if (strncmp(req, "GET /redir2 ", 12) == 0) {
			if (strcasestr(req, "content-type:") != NULL) atomic_store(&m->saw_body_hdr_on_redir, 1);
			send_http(cfd, 200, "OK", "Content-Type: text/plain\r\nSet-Cookie: hop2=two; Path=/\r\n", "landed", 6);
		} else if (strncmp(req, "GET /gzip ", 10) == 0) {
			uLongf cap = compressBound((uLong)strlen(plain)) + 64;
			uint8_t *zbuf = malloc(cap);
			z_stream zs;
			memset(&zs, 0, sizeof(zs));
			deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
			zs.next_in = (Bytef *)plain;
			zs.avail_in = (uInt)strlen(plain);
			zs.next_out = zbuf;
			zs.avail_out = (uInt)cap;
			deflate(&zs, Z_FINISH);
			size_t zlen = zs.total_out;
			deflateEnd(&zs);
			send_http(cfd, 200, "OK", "Content-Encoding: gzip\r\nContent-Type: text/plain\r\n", zbuf, zlen);
			free(zbuf);
		} else if (strncmp(req, "GET /deflate ", 13) == 0) {
			uLongf cap = compressBound((uLong)strlen(plain)) + 64;
			uint8_t *zbuf = malloc(cap);
			z_stream zs;
			memset(&zs, 0, sizeof(zs));
			deflateInit(&zs, Z_DEFAULT_COMPRESSION);
			zs.next_in = (Bytef *)plain;
			zs.avail_in = (uInt)strlen(plain);
			zs.next_out = zbuf;
			zs.avail_out = (uInt)cap;
			deflate(&zs, Z_FINISH);
			size_t zlen = zs.total_out;
			deflateEnd(&zs);
			send_http(cfd, 200, "OK", "Content-Encoding: deflate\r\nContent-Type: text/plain\r\n", zbuf, zlen);
			free(zbuf);
		} else if (strncmp(req, "GET /br ", 8) == 0) {
			size_t cap = BrotliEncoderMaxCompressedSize(strlen(plain)) + 64;
			uint8_t *bbuf = malloc(cap);
			size_t blen = cap;
			BrotliEncoderCompress(4, BROTLI_DEFAULT_WINDOW, BROTLI_MODE_TEXT, strlen(plain), (const uint8_t *)plain,
			                      &blen, bbuf);
			send_http(cfd, 200, "OK", "Content-Encoding: br\r\nContent-Type: text/plain\r\n", bbuf, blen);
			free(bbuf);
		} else if (strncmp(req, "GET /zstd ", 10) == 0) {
			size_t cap = ZSTD_compressBound(strlen(plain));
			uint8_t *sbuf = malloc(cap);
			size_t slen = ZSTD_compress(sbuf, cap, plain, strlen(plain), 1);
			send_http(cfd, 200, "OK", "Content-Encoding: zstd\r\nContent-Type: text/plain\r\n", sbuf, slen);
			free(sbuf);
		} else if (strncmp(req, "GET /chunked ", 13) == 0) {
			static const char *ch = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
			                        "5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n";
			send_all(cfd, ch, strlen(ch));
		} else if (strncmp(req, "GET /webtransport.json ", 23) == 0) {
			if (m->wt_mode == 2) {
				send_http(cfd, 503, "Service Unavailable", "", "down", 4);
			} else if (m->wt_mode == 1) {
				static const char *j = "{\"url\":\"https://custom.example/wt\",\"hashes\":[]}\n";
				send_http(cfd, 200, "OK", "Content-Type: application/json\r\n", j, strlen(j));
			} else {
				static const char *j = "{\"hashes\":[{\"algorithm\":\"sha-256\",\"value\":\"abc\"}]}\n";
				send_http(cfd, 200, "OK", "Content-Type: application/json\r\n", j, strlen(j));
			}
		} else if (strncmp(req, "GET /repos/", 11) == 0) {
			int hit = atomic_fetch_add(&m->gh_hits, 1);
			if (strcasestr(req, "If-None-Match: \"etag-v1\"") != NULL) {
				atomic_store(&m->gh_saw_inm, 1);
				send_http(cfd, 304, "Not Modified", "X-RateLimit-Remaining: 50\r\n", "", 0);
			} else {
				char body[1024];
				snprintf(body, sizeof(body),
				         "[{\"sha\":\"1111111222222233333334444444555555566666\","
				         "\"html_url\":\"https://github.com/Fracital/powerMouse/commit/1111111\","
				         "\"commit\":{\"message\":\"feat: c11 parity\\nextra line\","
				         "\"author\":{\"name\":\"Alice\",\"email\":\"alice@example.com\","
				         "\"date\":\"2026-12-01T12:00:00Z\"},"
				         "\"committer\":{\"date\":\"2026-12-01T12:00:00Z\"}},"
				         "\"author\":{\"login\":\"alice\","
				         "\"avatar_url\":\"http://127.0.0.1:%u/avatars/u/42?v=4\"}}]",
				         (unsigned)m->port);
				(void)hit;
				send_http(cfd, 200, "OK",
				          "Content-Type: application/json\r\nETag: \"etag-v1\"\r\n"
				          "X-RateLimit-Remaining: 59\r\nX-RateLimit-Reset: 1999999999\r\n",
				          body, strlen(body));
			}
		} else if (strncmp(req, "GET /avatars/", 13) == 0) {
			atomic_fetch_add(&m->av_hits, 1);
			send_http(cfd, 200, "OK", "Content-Type: image/png\r\n", fake_png, sizeof(fake_png));
		} else if (strncmp(req, "GET /linux/channels/stable/versions", 35) == 0) {
			atomic_fetch_add(&m->ua_linux_hits, 1);
			if (atomic_load(&m->ua_fail)) {
				send_http(cfd, 500, "Internal Server Error", "", "err", 3);
			} else {
				static const char *j = "{\"versions\":[{\"name\":\"chrome/platforms/linux/versions/161.0.8000.12\","
				                       "\"version\":\"161.0.8000.12\"}]}";
				send_http(cfd, 200, "OK", "Content-Type: application/json\r\n", j, strlen(j));
			}
		} else if (strncmp(req, "GET /android/channels/stable/versions", 37) == 0) {
			atomic_fetch_add(&m->ua_android_hits, 1);
			if (atomic_load(&m->ua_fail)) {
				send_http(cfd, 500, "Internal Server Error", "", "err", 3);
			} else {
				static const char *j = "{\"versions\":[{\"name\":\"chrome/platforms/android/versions/162.0.8100.34\","
				                       "\"version\":\"162.0.8100.34\"}]}";
				send_http(cfd, 200, "OK", "Content-Type: application/json\r\n", j, strlen(j));
			}
		} else {
			send_http(cfd, 404, "Not Found", "", "nope", 4);
		}
		close(cfd);
	}
	return NULL;
}

static int fake_warp_mark(void *ud, int fd, int v6, const char *host) {
	(void)fd;
	(void)v6;
	(void)host;
	mock_srv *m = ud;
	atomic_fetch_add(&m->warp_calls, 1);
	return 0;
}

static void post_relay(hw_app_registry *reg, const char *json, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "POST";
	req.path = "/stomp/sync-relay";
	req.body = (const uint8_t *)json;
	req.body_len = strlen(json);
	hw_app_http_resp_init(resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, resp), 1);
	CHECK_EQ(resp->status, 200);
	CHECK(has_hdr(resp, "Cache-Control: no-store"), "sync-relay must be no-store");
}

static void test_sync_relay(mock_srv *m) {
	setenv("STOMP_ALLOW_LOOPBACK", "1", 1);
	hw_app_registry *reg = hw_app_registry_new();
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.warp_mark_socket = fake_warp_mark;
	host.warp_ud = m;
	char err[256] = "";
	CHECK_EQ(hw_app_registry_register(reg, hw_app_stomp_v1(), &host, err, sizeof(err)), 0);

	// 1. Bad JSON / non-http scheme -> 200 { error }
	hw_app_http_resp resp;
	post_relay(reg, "{bad", &resp);
	CHECK(strstr((const char *)resp.body, "\"error\"") != NULL, "bad json returns error");
	hw_app_http_resp_free(&resp);

	post_relay(reg, "{\"url\":\"ftp://example.com/\"}", &resp);
	CHECK(strstr((const char *)resp.body, "\"error\"") != NULL, "ftp rejected");
	hw_app_http_resp_free(&resp);

	// 2. Method not allowed on GET
	hw_app_http_req greq;
	memset(&greq, 0, sizeof(greq));
	greq.method = "GET";
	greq.path = "/stomp/sync-relay";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &greq, &resp), 1);
	CHECK_EQ(resp.status, 405);
	hw_app_http_resp_free(&resp);

	// 3. POST redirect -> GET strips body headers & captures cookies from BOTH hops
	char reqj[512];
	snprintf(
	    reqj, sizeof(reqj),
	    "{\"url\":\"http://127.0.0.1:%u/redir1\",\"method\":\"POST\","
	    "\"headers\":[[\"Content-Type\",\"application/json\"],[\"Host\",\"evil.test\"],[\"Connection\",\"close\"]],"
	    "\"body\":\"e30=\",\"redirect\":\"follow\"}",
	    (unsigned)m->port);
	post_relay(reg, reqj, &resp);
	CHECK(strstr((const char *)resp.body, "\"status\":200") != NULL, "redir landed 200");
	CHECK(strstr((const char *)resp.body, "\"redirected\":true") != NULL, "redirected true");
	CHECK(strstr((const char *)resp.body, "hop1=one") != NULL, "hop1 cookie captured");
	CHECK(strstr((const char *)resp.body, "hop2=two") != NULL, "hop2 cookie captured");
	CHECK(strstr((const char *)resp.body, "bGFuZGVk") != NULL, "base64('landed')");
	CHECK_EQ(atomic_load(&m->saw_body_hdr_on_redir), 0);
	CHECK(atomic_load(&m->warp_calls) >= 2, "warp hook called per hop");
	hw_app_http_resp_free(&resp);

	// 4. redirect: "error" refuses redirect
	snprintf(reqj, sizeof(reqj), "{\"url\":\"http://127.0.0.1:%u/redir1\",\"method\":\"POST\",\"redirect\":\"error\"}",
	         (unsigned)m->port);
	post_relay(reg, reqj, &resp);
	CHECK(strstr((const char *)resp.body, "refuses") != NULL, "redirect error refused");
	hw_app_http_resp_free(&resp);

	// 5. redirect: "manual" keeps 302
	snprintf(reqj, sizeof(reqj), "{\"url\":\"http://127.0.0.1:%u/redir1\",\"method\":\"POST\",\"redirect\":\"manual\"}",
	         (unsigned)m->port);
	post_relay(reg, reqj, &resp);
	CHECK(strstr((const char *)resp.body, "\"status\":302") != NULL, "manual keeps 302");
	hw_app_http_resp_free(&resp);

	// 6. Content-Encoding: gzip, deflate, br, zstd
	static const char *plain = "hello-sync-relay-payload-1234567890-repeated-repeated-repeated!";
	char expected_b64[HW_BASE64_LEN(128)];
	size_t eb_len = hw_base64_encode((const uint8_t *)plain, strlen(plain), expected_b64, sizeof(expected_b64));
	expected_b64[eb_len] = '\0';

	const char *enc_paths[] = {"/gzip", "/deflate", "/br", "/zstd"};
	for (size_t i = 0; i < 4; i++) {
		snprintf(reqj, sizeof(reqj), "{\"url\":\"http://127.0.0.1:%u%s\"}", (unsigned)m->port, enc_paths[i]);
		post_relay(reg, reqj, &resp);
		CHECK(strstr((const char *)resp.body, expected_b64) != NULL, "decoded %s matches expected base64",
		      enc_paths[i]);
		hw_app_http_resp_free(&resp);
	}

	// 7. Chunked response
	snprintf(reqj, sizeof(reqj), "{\"url\":\"http://127.0.0.1:%u/chunked\"}", (unsigned)m->port);
	post_relay(reg, reqj, &resp);
	CHECK(strstr((const char *)resp.body, "aGVsbG8gd29ybGQ=") != NULL, "chunked base64('hello world')");
	hw_app_http_resp_free(&resp);

	// 8. Held load smoke check
	hw_app_http_req hreq;
	memset(&hreq, 0, sizeof(hreq));
	hreq.method = "POST";
	hreq.path = "/stomp/sync-relay/held/abcd1234";
	hreq.body = (const uint8_t *)"var x=1;";
	hreq.body_len = 8;
	hw_app_header ct_hdr = {"Content-Type", "text/javascript"};
	hreq.headers = &ct_hdr;
	hreq.header_count = 1;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &hreq, &resp), 1);
	CHECK_EQ(resp.status, 204);
	hw_app_http_resp_free(&resp);

	hreq.method = "GET";
	hreq.body = NULL;
	hreq.body_len = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &hreq, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, 8u);
	hw_app_http_resp_free(&resp);

	// 9. Fail-closed Tor sync-relay: 503 with Cache-Control: no-store
	const char *tor_relay_paths[] = {"/stomp-tor/sync-relay", "/runtime-tor/sync-relay"};
	for (size_t i = 0; i < 2; i++) {
		hw_app_http_req treq;
		memset(&treq, 0, sizeof(treq));
		treq.method = "POST";
		treq.path = tor_relay_paths[i];
		const char *payload = "{\"url\":\"http://example.com/\"}";
		treq.body = (const uint8_t *)payload;
		treq.body_len = strlen(payload);
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &treq, &resp), 1);
		CHECK_EQ(resp.status, 503);
		CHECK(has_hdr(&resp, "Cache-Control: no-store"), "tor sync-relay must be no-store");
		CHECK(strstr((const char *)resp.body, "Tor mode has no server relay") != NULL,
		      "tor sync-relay exact error JSON");
		hw_app_http_resp_free(&resp);

		treq.method = "GET";
		treq.body = NULL;
		treq.body_len = 0;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &treq, &resp), 1);
		CHECK_EQ(resp.status, 405);
		hw_app_http_resp_free(&resp);
	}

	// 10. Held loads: PUT/POST/GET/HEAD, /runtime/ alias, and strict Tor namespace isolation
	{
		hw_app_header js_ct = {"Content-Type", "application/javascript"};
		hw_app_header plain_ct = {"Content-Type", "text/plain"};
		hw_app_http_req r;
		memset(&r, 0, sizeof(r));
		r.method = "PUT";
		r.path = "/stomp/sync-relay/held/ordtok01";
		r.body = (const uint8_t *)"ordinary-js";
		r.body_len = 11;
		r.headers = &js_ct;
		r.header_count = 1;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &r, &resp), 1);
		CHECK_EQ(resp.status, 204);
		hw_app_http_resp_free(&resp);

		// Duplicate live token -> 409
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &r, &resp), 1);
		CHECK_EQ(resp.status, 409);
		hw_app_http_resp_free(&resp);

		// Accessible via /runtime/sync-relay/held/<token> with Content-Type preserved
		r.method = "GET";
		r.path = "/runtime/sync-relay/held/ordtok01";
		r.body = NULL;
		r.body_len = 0;
		r.headers = NULL;
		r.header_count = 0;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &r, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK(strcmp(resp.content_type, "application/javascript") == 0, "held Content-Type preserved");
		CHECK(has_hdr(&resp, "Cache-Control: no-store"), "held no-store");
		CHECK_EQ(resp.body_len, 11u);
		CHECK(memcmp(resp.body, "ordinary-js", 11) == 0, "ordinary held body matches");
		hw_app_http_resp_free(&resp);

		// HEAD returns 200 with head_content_length
		r.method = "HEAD";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &r, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK_EQ(resp.has_head_len, 1);
		CHECK_EQ(resp.head_content_length, 11u);
		hw_app_http_resp_free(&resp);

		// Invisible from Tor namespace (404)
		r.method = "GET";
		r.path = "/stomp-tor/sync-relay/held/ordtok01";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &r, &resp), 1);
		CHECK_EQ(resp.status, 404);
		hw_app_http_resp_free(&resp);

		r.path = "/runtime-tor/sync-relay/held/ordtok01";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &r, &resp), 1);
		CHECK_EQ(resp.status, 404);
		hw_app_http_resp_free(&resp);

		// Same token name can be stored independently in Tor namespace
		r.method = "PUT";
		r.path = "/stomp-tor/sync-relay/held/ordtok01";
		r.body = (const uint8_t *)"tor-only";
		r.body_len = 8;
		r.headers = &plain_ct;
		r.header_count = 1;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &r, &resp), 1);
		CHECK_EQ(resp.status, 204);
		hw_app_http_resp_free(&resp);

		// Cross-read returns each namespace's own bytes
		r.method = "GET";
		r.path = "/runtime-tor/sync-relay/held/ordtok01";
		r.body = NULL;
		r.body_len = 0;
		r.headers = NULL;
		r.header_count = 0;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &r, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK(strcmp(resp.content_type, "text/plain") == 0, "tor held Content-Type preserved");
		CHECK_EQ(resp.body_len, 8u);
		CHECK(memcmp(resp.body, "tor-only", 8) == 0, "tor held body matches");
		hw_app_http_resp_free(&resp);

		r.path = "/stomp/sync-relay/held/ordtok01";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &r, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK_EQ(resp.body_len, 11u);
		CHECK(memcmp(resp.body, "ordinary-js", 11) == 0, "ordinary held body unchanged");
		hw_app_http_resp_free(&resp);

		// POST to /runtime-tor/ is invisible from /stomp/
		r.method = "POST";
		r.path = "/runtime-tor/sync-relay/held/tortok02";
		r.body = (const uint8_t *)"tor-post";
		r.body_len = 8;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &r, &resp), 1);
		CHECK_EQ(resp.status, 204);
		hw_app_http_resp_free(&resp);

		r.method = "GET";
		r.path = "/stomp/sync-relay/held/tortok02";
		r.body = NULL;
		r.body_len = 0;
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &r, &resp), 1);
		CHECK_EQ(resp.status, 404);
		hw_app_http_resp_free(&resp);

		// Unknown and malformed tokens -> 404
		r.path = "/stomp/sync-relay/held/missing123";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &r, &resp), 1);
		CHECK_EQ(resp.status, 404);
		hw_app_http_resp_free(&resp);

		r.path = "/stomp/sync-relay/held/BAD!";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &r, &resp), 1);
		CHECK_EQ(resp.status, 404);
		hw_app_http_resp_free(&resp);
	}

	hw_app_registry_free(reg);
}

static void write_file_bytes(const char *path, const void *data, size_t len) {
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL, "open %s", path);
	if (f) {
		fwrite(data, 1, len, f);
		fclose(f);
	}
}

static int test_sse_capture_send(hw_app_sse_stream *stream, const void *data, size_t len) {
	char *dst = stream ? (char *)stream->transport_ud : NULL;
	if (!dst || !data || len == 0) return 0;
	size_t cur = strlen(dst);
	size_t cap = 4096u;
	if (cur + 1u >= cap) return 0;
	size_t copy = len < (cap - cur - 1u) ? len : (cap - cur - 1u);
	memcpy(dst + cur, data, copy);
	dst[cur + copy] = '\0';
	return 0;
}

static void test_powermouse_routes(mock_srv *m) {
	// Prepare temp tor snapshot dir
	char tor_dir[] = "/tmp/hw-tor-snap-XXXXXX";
	CHECK(mkdtemp(tor_dir) != NULL, "mkdtemp tor_dir");
	char p_raw[128], p_gz[128], p_br[128], p_meta[128];
	snprintf(p_raw, sizeof(p_raw), "%s/bootstrap.zip", tor_dir);
	snprintf(p_gz, sizeof(p_gz), "%s/bootstrap.zip.gz", tor_dir);
	snprintf(p_br, sizeof(p_br), "%s/bootstrap.zip.br", tor_dir);
	snprintf(p_meta, sizeof(p_meta), "%s/bootstrap.json", tor_dir);
	write_file_bytes(p_raw, "RAWZIPBYTES", 11);
	write_file_bytes(p_gz, "GZBYTES", 7);
	write_file_bytes(p_br, "BRBYTES", 7);

	int64_t future_ms = (int64_t)time(NULL) * 1000LL + 3600000LL;
	char meta[256];
	snprintf(meta, sizeof(meta),
	         "{\"bytes\":11,\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\","
	         "\"validUntil\":%lld}",
	         (long long)future_ms);
	write_file_bytes(p_meta, meta, strlen(meta));

	// Configure env for powermouse
	char api_url[128], wp_str[16];
	snprintf(api_url, sizeof(api_url), "http://127.0.0.1:%u", (unsigned)m->port);
	snprintf(wp_str, sizeof(wp_str), "%u", (unsigned)m->port);
	setenv("STOMP_GITHUB_API", api_url, 1);
	setenv("STOMP_GITHUB_POLL_MS", "60000", 1);
	setenv("STOMP_TOR_BOOTSTRAP", tor_dir, 1);
	setenv("STOMP_WISP_PORT", wp_str, 1);

	hw_app_registry *reg = hw_app_registry_new();
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[256] = "";
	CHECK_EQ(hw_app_registry_register(reg, hw_app_powermouse_v1(), &host, err, sizeof(err)), 0);

	// 1. GET /api/commits (polls mock GitHub)
	hw_app_http_req req;
	hw_app_http_resp resp;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/api/commits";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"sha\":\"1111111\"") != NULL, "commit sha present");
	CHECK(strstr((const char *)resp.body, "feat: c11 parity") != NULL, "commit first line only");
	CHECK(strstr((const char *)resp.body, "/api/commits/avatars/") != NULL, "neutral avatar path");
	// Extract avatar path
	char av_path[64] = "";
	const char *ap = strstr((const char *)resp.body, "/api/commits/avatars/");
	if (ap) {
		size_t al = 0;
		while (ap[al] && ap[al] != '"' && al + 1 < sizeof(av_path)) {
			av_path[al] = ap[al];
			al++;
		}
		av_path[al] = '\0';
	}
	hw_app_http_resp_free(&resp);

	// 2. GET /api/commits/stream (SSE)
	req.path = "/api/commits/stream";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr(resp.content_type, "text/event-stream") != NULL, "SSE content-type");
	CHECK(has_hdr(&resp, "X-Accel-Buffering: no"), "SSE no nginx buffering");
	CHECK(resp.sse_open != NULL, "SSE persistent open callback wired");
	CHECK(resp.sse_close != NULL, "SSE persistent close callback wired");
	CHECK(strstr((const char *)resp.body, "retry: 5000") != NULL, "SSE retry line");
	CHECK(strstr((const char *)resp.body, "retry: 5000") != NULL, "SSE retry line");
	char sse_buf[4096];
	memset(sse_buf, 0, sizeof(sse_buf));
	hw_app_sse_stream sse_cap;
	memset(&sse_cap, 0, sizeof(sse_cap));
	sse_cap.send = test_sse_capture_send;
	sse_cap.transport_ud = sse_buf;
	CHECK_EQ(resp.sse_open(resp.sse_ud, &sse_cap), 0);
	CHECK(strstr(sse_buf, "event: commits\ndata: ") != NULL, "SSE commits event from sse_open");
	CHECK(strstr(sse_buf + 21, "event: commits\ndata: ") == NULL, "SSE commits event not duplicated");
	resp.sse_close(resp.sse_ud, &sse_cap);
	hw_app_http_resp_free(&resp);

	// 3. GET /api/commits/avatars/:name (fetch + cache hit + unknown 404)
	CHECK(av_path[0] != '\0', "extracted avatar path");
	req.path = av_path;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strcmp(resp.content_type, "image/png") == 0, "avatar image/png");
	CHECK(has_hdr(&resp, "X-Content-Type-Options: nosniff"), "avatar nosniff");
	CHECK_EQ(atomic_load(&m->av_hits), 1);
	hw_app_http_resp_free(&resp);

	// Second fetch hits cache (av_hits stays 1)
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(atomic_load(&m->av_hits), 1);
	hw_app_http_resp_free(&resp);

	req.path = "/api/commits/avatars/0000000000000000";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	// 4. GET/HEAD /tor-client/bootstrap.zip
	req.path = "/tor-client/bootstrap.zip";
	hw_app_header ae_br = {"Accept-Encoding", "gzip, br"};
	req.headers = &ae_br;
	req.header_count = 1;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(has_hdr(&resp, "Content-Encoding: br"), "br preferred");
	CHECK(has_hdr(&resp, "Vary: Accept-Encoding"), "Vary Accept-Encoding");
	CHECK_EQ(resp.body_len, 7u);
	CHECK(memcmp(resp.body, "BRBYTES", 7) == 0, "br bytes served");
	hw_app_http_resp_free(&resp);

	// q=0 refuses br -> falls back to gzip
	hw_app_header ae_nob = {"Accept-Encoding", "br;q=0, gzip"};
	req.headers = &ae_nob;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(has_hdr(&resp, "Content-Encoding: gzip"), "gz fallback on br;q=0");
	CHECK(memcmp(resp.body, "GZBYTES", 7) == 0, "gz bytes served");
	hw_app_http_resp_free(&resp);

	// identity -> raw zip
	req.headers = NULL;
	req.header_count = 0;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(!has_hdr(&resp, "Content-Encoding:"), "no content-encoding for identity");
	CHECK_EQ(resp.body_len, 11u);
	hw_app_http_resp_free(&resp);

	// HEAD sets head_content_length
	req.method = "HEAD";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.has_head_len, 1);
	CHECK_EQ(resp.head_content_length, 11u);
	hw_app_http_resp_free(&resp);
	req.method = "GET";

	// If-None-Match -> 304
	hw_app_header inm = {"If-None-Match", "\"0123456789abcdef0123456789abcdef\""};
	req.headers = &inm;
	req.header_count = 1;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 304);
	hw_app_http_resp_free(&resp);
	req.headers = NULL;
	req.header_count = 0;

	// 5. GET /webtransport.json (url injection, preservation, 503 forwarding)
	m->wt_mode = 0;
	req.path = "/webtransport.json";
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(has_hdr(&resp, "Access-Control-Allow-Origin: *"), "wt CORS");
	char expect_url[128];
	snprintf(expect_url, sizeof(expect_url), "\"url\":\"https://127.0.0.1:%u/\"", (unsigned)m->port);
	CHECK(strstr((const char *)resp.body, expect_url) != NULL, "wt url injected");
	hw_app_http_resp_free(&resp);

	m->wt_mode = 1;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "https://custom.example/wt") != NULL, "wt custom url kept");
	hw_app_http_resp_free(&resp);

	m->wt_mode = 2;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
	CHECK_EQ(resp.status, 503);
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);

	// Cleanup temp tor snapshot dir
	unlink(p_raw);
	unlink(p_gz);
	unlink(p_br);
	unlink(p_meta);
	rmdir(tor_dir);
	unsetenv("STOMP_GITHUB_API");
	unsetenv("STOMP_TOR_BOOTSTRAP");
	unsetenv("STOMP_WISP_PORT");
}

typedef struct sse_probe_state {
	pthread_mutex_t mu;
	hw_app_sse_stream *stream;
	_Atomic int opened;
	_Atomic int closed;
} sse_probe_state;

static int sse_probe_open(void *ud, hw_app_sse_stream *stream) {
	sse_probe_state *ps = ud;
	pthread_mutex_lock(&ps->mu);
	ps->stream = stream;
	pthread_mutex_unlock(&ps->mu);
	atomic_store(&ps->opened, 1);
	return 0;
}

static void sse_probe_close(void *ud, hw_app_sse_stream *stream) {
	sse_probe_state *ps = ud;
	(void)stream;
	pthread_mutex_lock(&ps->mu);
	ps->stream = NULL;
	pthread_mutex_unlock(&ps->mu);
	atomic_store(&ps->closed, 1);
}

static void *sse_probe_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	(void)err;
	(void)err_cap;
	return host->arg ? (void *)host->arg : NULL;
}

static int sse_probe_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	sse_probe_state *ps = state;
	if (!req || strcmp(req->path, "/sse-ka") != 0) return 0;
	resp->status = 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "text/event-stream; charset=utf-8");
	snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "X-Accel-Buffering: no");
	resp->sse_open = sse_probe_open;
	resp->sse_close = sse_probe_close;
	resp->sse_ud = ps;
	resp->sse_keepalive_ms = 60;
	(void)hw_app_http_resp_set_body(resp, "retry: 1000\n\n", 13);
	return 1;
}

static int connect_loopback(uint16_t port) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = htons(port);
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static size_t recv_until(int fd, char *buf, size_t cap, const char *needle, int timeout_ms) {
	size_t off = 0;
	struct timespec ts0;
	clock_gettime(CLOCK_MONOTONIC, &ts0);
	int64_t deadline = (int64_t)ts0.tv_sec * 1000 + ts0.tv_nsec / 1000000 + timeout_ms;
	while (off + 1 < cap) {
		if (needle && strstr(buf, needle) != NULL) return off;
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		int64_t rem = deadline - ((int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
		if (rem <= 0) break;
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		int pr = poll(&pfd, 1, (int)rem);
		if (pr <= 0) break;
		ssize_t n = recv(fd, buf + off, cap - 1 - off, 0);
		if (n <= 0) break;
		off += (size_t)n;
		buf[off] = '\0';
	}
	return off;
}

static void test_live_sse_stream(mock_srv *m) {
	char conf_path[] = "/tmp/hw-sse-site-XXXXXX";
	int cfd = mkstemp(conf_path);
	CHECK(cfd >= 0, "mkstemp sse site conf");
	if (cfd >= 0) {
		const char *conf = "host = sse.local\nmode = static\nroot = /tmp\n";
		ssize_t wr = write(cfd, conf, strlen(conf));
		(void)wr;
		close(cfd);
	}

	char api_url[128];
	snprintf(api_url, sizeof(api_url), "http://127.0.0.1:%u", (unsigned)m->port);
	setenv("STOMP_GITHUB_API", api_url, 1);
	setenv("STOMP_GITHUB_POLL_MS", "60000", 1);

	sse_probe_state ps;
	memset(&ps, 0, sizeof(ps));
	pthread_mutex_init(&ps.mu, NULL);

	const hw_app_module probe_mod = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .name = "sse-probe",
	    .default_mounts = {"/sse-ka"},
	    .default_mount_count = 1,
	    .init = sse_probe_init,
	    .on_http = sse_probe_http,
	};

	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	snprintf(cfg.site_configs[0], sizeof(cfg.site_configs[0]), "%s", conf_path);
	cfg.site_config_count = 1;

	hw_server *srv = hw_server_new(&cfg);
	CHECK(srv != NULL, "hw_server_new for live SSE test");
	CHECK(srv->sites_cur != NULL && srv->sites_cur->count == 1, "SSE site loaded");
	if (!srv->sites_cur->sites[0].apps) {
		srv->sites_cur->sites[0].apps = hw_app_registry_new();
	}
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = "";
	CHECK_EQ(hw_app_registry_register(srv->sites_cur->sites[0].apps, hw_app_powermouse_v1(), &host, err, sizeof(err)),
	         0);
	host.arg = (const char *)&ps;
	CHECK_EQ(hw_app_registry_register(srv->sites_cur->sites[0].apps, &probe_mod, &host, err, sizeof(err)), 0);
	CHECK_EQ(hw_server_start(srv), 0);
	uint16_t port = hw_server_port(srv);
	CHECK(port > 0, "live SSE server port bound");

	// 1. Live GET /api/commits/stream: immediate headers, pushed event: commits, stays open
	int s1 = connect_loopback(port);
	CHECK(s1 >= 0, "connect /api/commits/stream");
	const char *r1 = "GET /api/commits/stream HTTP/1.1\r\nHost: sse.local\r\n\r\n";
	send_all(s1, r1, strlen(r1));
	char buf1[4096];
	memset(buf1, 0, sizeof(buf1));
	size_t n1 = recv_until(s1, buf1, sizeof(buf1), "event: commits\ndata: ", 2000);
	CHECK(n1 > 0, "received live SSE data");
	CHECK(strncmp(buf1, "HTTP/1.1 200 OK\r\n", 17) == 0, "live SSE 200 OK");
	CHECK(strcasestr(buf1, "Content-Type: text/event-stream") != NULL, "live SSE content-type");
	CHECK(strcasestr(buf1, "Content-Length:") == NULL, "live SSE has no Content-Length");
	CHECK(strcasestr(buf1, "X-Accel-Buffering: no") != NULL, "live SSE X-Accel-Buffering: no");
	CHECK(strstr(buf1, "retry: 5000\n\n") != NULL, "live SSE retry frame");
	CHECK(strstr(buf1, "event: commits\ndata: ") != NULL, "live SSE pushed commits event");
	// Confirm socket is still open (no EOF after initial burst)
	struct pollfd pfd1 = {.fd = s1, .events = POLLIN};
	int pr1 = poll(&pfd1, 1, 80);
	if (pr1 > 0) {
		char tmp[64];
		ssize_t rn = recv(s1, tmp, sizeof(tmp), MSG_DONTWAIT);
		CHECK(rn != 0, "live SSE socket stays open after initial frame");
	}
	close(s1);

	// 2. Live /sse-ka: keepalive frame + async live push + clean disconnect teardown
	int s2 = connect_loopback(port);
	CHECK(s2 >= 0, "connect /sse-ka");
	const char *r2 = "GET /sse-ka HTTP/1.1\r\nHost: sse.local\r\n\r\n";
	send_all(s2, r2, strlen(r2));
	char buf2[4096];
	memset(buf2, 0, sizeof(buf2));
	size_t n2 = recv_until(s2, buf2, sizeof(buf2), ": keepalive\n\n", 1500);
	CHECK(n2 > 0, "received SSE keepalive");
	CHECK(atomic_load(&ps.opened) == 1, "sse_open callback invoked");
	CHECK(strstr(buf2, ": keepalive\n\n") != NULL, "periodic : keepalive frame delivered");

	// Push live event from test thread
	pthread_mutex_lock(&ps.mu);
	hw_app_sse_stream *live = ps.stream;
	int push_rc = -1;
	if (live && live->send) {
		static const char msg[] = "event: ping\ndata: live-ok\n\n";
		push_rc = live->send(live, msg, sizeof(msg) - 1);
	}
	pthread_mutex_unlock(&ps.mu);
	CHECK_EQ(push_rc, 0);
	char buf3[1024];
	memset(buf3, 0, sizeof(buf3));
	size_t n3 = recv_until(s2, buf3, sizeof(buf3), "event: ping\ndata: live-ok\n\n", 1000);
	CHECK(n3 > 0 && strstr(buf3, "event: ping\ndata: live-ok\n\n") != NULL, "async pushed SSE event delivered");

	// Client disconnects; verify sse_close fires promptly
	close(s2);
	int closed = 0;
	for (int i = 0; i < 40; i++) {
		if (atomic_load(&ps.closed) == 1) {
			closed = 1;
			break;
		}
		usleep(25000);
	}
	CHECK(closed == 1, "sse_close fired on client disconnect");

	hw_server_stop(srv);
	hw_server_free(srv);
	pthread_mutex_destroy(&ps.mu);
	unlink(conf_path);
	unsetenv("STOMP_GITHUB_API");
}

static void fetch_config_js(hw_app_registry *reg, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/config.js";
	hw_app_http_resp_init(resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, resp), 1);
	CHECK_EQ(resp->status, 200);
	CHECK(has_hdr(resp, "Cache-Control: no-store"), "/config.js must be no-store");
}

static void test_user_agent(mock_srv *m) {
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[256] = "";
	hw_app_http_resp resp;

	// 1. Disabled via STOMP_LIVE_USER_AGENT=0 omits userAgent from /config.js
	setenv("STOMP_LIVE_USER_AGENT", "0", 1);
	unsetenv("STOMP_USER_AGENT");
	unsetenv("STOMP_CHROME_VERSION_API");
	{
		hw_app_registry *reg = hw_app_registry_new();
		CHECK_EQ(hw_app_registry_register(reg, hw_app_powermouse_v1(), &host, err, sizeof(err)), 0);
		fetch_config_js(reg, &resp);
		CHECK(strstr((const char *)resp.body, "\"userAgent\"") == NULL, "disabled omits userAgent");
		hw_app_http_resp_free(&resp);
		hw_app_registry_free(reg);
	}

	// 2. Invalid STOMP_USER_AGENT override fails init
	setenv("STOMP_LIVE_USER_AGENT", "1", 1);
	setenv("STOMP_USER_AGENT", "Mozilla/5.0 Firefox/135.0", 1);
	{
		hw_app_registry *reg = hw_app_registry_new();
		err[0] = '\0';
		CHECK(hw_app_registry_register(reg, hw_app_powermouse_v1(), &host, err, sizeof(err)) != 0,
		      "invalid STOMP_USER_AGENT rejected");
		CHECK(strstr(err, "Chrome/<full version>") != NULL, "exact override validation error");
		hw_app_registry_free(reg);
	}

	// 3. Desktop override kept verbatim; mobile uses same Chrome version
	static const char *desk_ov =
	    "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) "
	    "Chrome/145.0.7000.1 Safari/537.36";
	setenv("STOMP_USER_AGENT", desk_ov, 1);
	{
		hw_app_registry *reg = hw_app_registry_new();
		CHECK_EQ(hw_app_registry_register(reg, hw_app_powermouse_v1(), &host, err, sizeof(err)), 0);
		fetch_config_js(reg, &resp);
		char expect_d[512];
		snprintf(expect_d, sizeof(expect_d), "\"desktop\":\"%s\"", desk_ov);
		CHECK(strstr((const char *)resp.body, expect_d) != NULL, "desktop override verbatim");
		CHECK(strstr((const char *)resp.body,
		             "\"mobile\":\"Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) "
		             "Chrome/145.0.7000.1 Mobile Safari/537.36\"") != NULL,
		      "mobile derived from desktop override version");
		hw_app_http_resp_free(&resp);
		hw_app_registry_free(reg);
	}

	// 4. Mobile override kept verbatim; desktop uses same Chrome version
	static const char *mob_ov = "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) "
	                            "Chrome/146.0.7100.2 Mobile Safari/537.36";
	setenv("STOMP_USER_AGENT", mob_ov, 1);
	{
		hw_app_registry *reg = hw_app_registry_new();
		CHECK_EQ(hw_app_registry_register(reg, hw_app_powermouse_v1(), &host, err, sizeof(err)), 0);
		fetch_config_js(reg, &resp);
		char expect_m[512];
		snprintf(expect_m, sizeof(expect_m), "\"mobile\":\"%s\"", mob_ov);
		CHECK(strstr((const char *)resp.body, expect_m) != NULL, "mobile override verbatim");
		CHECK(strstr((const char *)resp.body,
		             "\"desktop\":\"Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) "
		             "Chrome/146.0.7100.2 Safari/537.36\"") != NULL,
		      "desktop derived from mobile override version");
		hw_app_http_resp_free(&resp);
		hw_app_registry_free(reg);
	}

	// 5. Live version API fetch + 1-hour cache (stampede guard)
	unsetenv("STOMP_USER_AGENT");
	char ua_api[128];
	snprintf(ua_api, sizeof(ua_api), "http://127.0.0.1:%u", (unsigned)m->port);
	setenv("STOMP_CHROME_VERSION_API", ua_api, 1);
	atomic_store(&m->ua_linux_hits, 0);
	atomic_store(&m->ua_android_hits, 0);
	atomic_store(&m->ua_fail, 0);
	{
		hw_app_registry *reg = hw_app_registry_new();
		CHECK_EQ(hw_app_registry_register(reg, hw_app_powermouse_v1(), &host, err, sizeof(err)), 0);
		int got_live = 0;
		for (int i = 0; i < 40; i++) {
			fetch_config_js(reg, &resp);
			if (strstr((const char *)resp.body, "Chrome/161.0.8000.12 Safari/537.36") != NULL &&
			    strstr((const char *)resp.body, "Chrome/162.0.8100.34 Mobile Safari/537.36") != NULL) {
				got_live = 1;
				hw_app_http_resp_free(&resp);
				break;
			}
			hw_app_http_resp_free(&resp);
			usleep(25000);
		}
		CHECK(got_live == 1, "live Chrome versions fetched and emitted in /config.js");
		CHECK_EQ(atomic_load(&m->ua_linux_hits), 1);
		CHECK_EQ(atomic_load(&m->ua_android_hits), 1);
		// Second request hits cache without re-fetching
		fetch_config_js(reg, &resp);
		hw_app_http_resp_free(&resp);
		usleep(20000);
		CHECK_EQ(atomic_load(&m->ua_linux_hits), 1);
		CHECK_EQ(atomic_load(&m->ua_android_hits), 1);
		hw_app_registry_free(reg);
	}

	// 6. Failing API keeps fallback 158.0.0.0 and caches failure (no stampede)
	atomic_store(&m->ua_linux_hits, 0);
	atomic_store(&m->ua_android_hits, 0);
	atomic_store(&m->ua_fail, 1);
	{
		hw_app_registry *reg = hw_app_registry_new();
		CHECK_EQ(hw_app_registry_register(reg, hw_app_powermouse_v1(), &host, err, sizeof(err)), 0);
		for (int i = 0; i < 20; i++) {
			if (atomic_load(&m->ua_linux_hits) >= 1 && atomic_load(&m->ua_android_hits) >= 1) break;
			usleep(25000);
		}
		usleep(50000);
		fetch_config_js(reg, &resp);
		CHECK(strstr((const char *)resp.body, "Chrome/158.0.0.0 Safari/537.36") != NULL,
		      "fallback desktop UA on API error");
		CHECK(strstr((const char *)resp.body, "Chrome/158.0.0.0 Mobile Safari/537.36") != NULL,
		      "fallback mobile UA on API error");
		hw_app_http_resp_free(&resp);
		usleep(50000);
		CHECK_EQ(atomic_load(&m->ua_linux_hits), 1);
		CHECK_EQ(atomic_load(&m->ua_android_hits), 1);
		hw_app_registry_free(reg);
	}

	unsetenv("STOMP_LIVE_USER_AGENT");
	unsetenv("STOMP_USER_AGENT");
	unsetenv("STOMP_CHROME_VERSION_API");
}

static void test_install_scripts_and_status(mock_srv *m) {
	// 1. Default mounts include /install.sh and /install.ps1
	const hw_app_module *mod = hw_app_powermouse_v1();
	int saw_sh = 0, saw_ps1 = 0;
	for (size_t i = 0; i < mod->default_mount_count; i++) {
		if (strcmp(mod->default_mounts[i], "/install.sh") == 0) saw_sh = 1;
		if (strcmp(mod->default_mounts[i], "/install.ps1") == 0) saw_ps1 = 1;
	}
	CHECK(saw_sh && saw_ps1, "default_mounts includes /install.sh and /install.ps1");

	// 2. Absent public root / files -> 404
	unsetenv("STOMP_PUBLIC_DIR");
	unsetenv("STOMP_PUBLIC_ROOT");
	unsetenv("STOMP_CHECKOUT");
	unsetenv("STOMP_GITHUB_API");
	setenv("STOMP_LIVE_USER_AGENT", "0", 1);
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[256] = "";
	hw_app_http_resp resp;
	{
		hw_app_registry *reg = hw_app_registry_new();
		CHECK_EQ(hw_app_registry_register(reg, mod, &host, err, sizeof(err)), 0);
		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "GET";
		req.path = "/install.sh";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 404);
		hw_app_http_resp_free(&resp);

		req.path = "/install.ps1";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 404);
		hw_app_http_resp_free(&resp);

		// Enriched /api/status with UA disabled
		req.path = "/api/status";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK(strstr((const char *)resp.body, "\"requests_total\":3") != NULL, "status counts requests_total");
		CHECK(strstr((const char *)resp.body, "\"sse_subscribers\":0") != NULL, "status has sse_subscribers");
		CHECK(strstr((const char *)resp.body, "\"commits_count\":0") != NULL, "status has commits_count");
		CHECK(strstr((const char *)resp.body, "\"ua_desktop\":null") != NULL, "status ua_desktop null when disabled");
		CHECK(strstr((const char *)resp.body, "\"ua_mobile\":null") != NULL, "status ua_mobile null when disabled");
		hw_app_http_resp_free(&resp);
		hw_app_registry_free(reg);
	}

	// 3. Configured public dir with install.sh, install.ps1, symlink escape guard, and enriched /api/status
	char pub_dir[] = "/tmp/hw-pm-pub-XXXXXX";
	CHECK(mkdtemp(pub_dir) != NULL, "mkdtemp pub_dir");
	char outside_file[] = "/tmp/hw-pm-outside-XXXXXX";
	int ofd = mkstemp(outside_file);
	CHECK(ofd >= 0, "mkstemp outside_file");
	if (ofd >= 0) {
		ssize_t wr = write(ofd, "secret", 6);
		(void)wr;
		close(ofd);
	}
	char p_sh[256], p_ps1[256];
	snprintf(p_sh, sizeof(p_sh), "%s/install.sh", pub_dir);
	snprintf(p_ps1, sizeof(p_ps1), "%s/install.ps1", pub_dir);
	static const char *sh_body = "#!/bin/sh\necho ok\n";
	write_file_bytes(p_sh, sh_body, strlen(sh_body));
	// Make install.ps1 a symlink outside pub_dir -> must be refused with 404
	CHECK_EQ(symlink(outside_file, p_ps1), 0);

	char api_url[128];
	snprintf(api_url, sizeof(api_url), "http://127.0.0.1:%u", (unsigned)m->port);
	setenv("STOMP_PUBLIC_DIR", pub_dir, 1);
	setenv("STOMP_GITHUB_API", api_url, 1);
	setenv("STOMP_LIVE_USER_AGENT", "1", 1);
	setenv("STOMP_USER_AGENT",
	       "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) "
	       "Chrome/159.0.1.2 Safari/537.36",
	       1);
	{
		hw_app_registry *reg = hw_app_registry_new();
		CHECK_EQ(hw_app_registry_register(reg, mod, &host, err, sizeof(err)), 0);

		hw_app_http_req req;
		memset(&req, 0, sizeof(req));
		req.method = "GET";
		req.path = "/install.sh";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK(strcmp(resp.content_type, "text/plain; charset=utf-8") == 0, "install.sh content-type");
		CHECK(has_hdr(&resp, "Cache-Control: no-cache"), "install.sh no-cache");
		CHECK(resp.body_len == strlen(sh_body) && memcmp(resp.body, sh_body, resp.body_len) == 0,
		      "install.sh body matches");
		hw_app_http_resp_free(&resp);

		req.method = "HEAD";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK_EQ(resp.has_head_len, 1);
		CHECK_EQ(resp.head_content_length, (uint64_t)strlen(sh_body));
		hw_app_http_resp_free(&resp);

		// Symlink outside public root -> 404
		req.method = "GET";
		req.path = "/install.ps1";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 404);
		hw_app_http_resp_free(&resp);

		// Replace install.ps1 with regular file -> 200
		unlink(p_ps1);
		static const char *ps1_body = "Write-Host ok\r\n";
		write_file_bytes(p_ps1, ps1_body, strlen(ps1_body));
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK(strcmp(resp.content_type, "text/plain; charset=utf-8") == 0, "install.ps1 content-type");
		CHECK(has_hdr(&resp, "Cache-Control: no-cache"), "install.ps1 no-cache");
		CHECK(resp.body_len == strlen(ps1_body) && memcmp(resp.body, ps1_body, resp.body_len) == 0,
		      "install.ps1 body matches");
		hw_app_http_resp_free(&resp);

		// Poll commits so commits_count is populated
		req.path = "/api/commits";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		hw_app_http_resp_free(&resp);

		// Enriched /api/status
		req.path = "/api/status";
		hw_app_http_resp_init(&resp);
		CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, &resp), 1);
		CHECK_EQ(resp.status, 200);
		CHECK(strstr((const char *)resp.body, "\"requests_total\":6") != NULL, "status requests_total=6");
		CHECK(strstr((const char *)resp.body, "\"sse_subscribers\":0") != NULL, "status sse_subscribers=0");
		CHECK(strstr((const char *)resp.body, "\"commits_count\":1") != NULL, "status commits_count=1");
		CHECK(strstr((const char *)resp.body, "\"ua_desktop\":\"159.0.1.2\"") != NULL, "status ua_desktop");
		CHECK(strstr((const char *)resp.body, "\"ua_mobile\":\"159.0.1.2\"") != NULL, "status ua_mobile");
		hw_app_http_resp_free(&resp);

		hw_app_registry_free(reg);
	}

	unlink(p_sh);
	unlink(p_ps1);
	unlink(outside_file);
	rmdir(pub_dir);
	unsetenv("STOMP_PUBLIC_DIR");
	unsetenv("STOMP_GITHUB_API");
	unsetenv("STOMP_LIVE_USER_AGENT");
	unsetenv("STOMP_USER_AGENT");
}

int main(void) {
	mock_srv m;
	memset(&m, 0, sizeof(m));
	m.port = bind_loopback(&m.lfd);
	CHECK(m.port > 0, "bind loopback mock server");
	pthread_create(&m.th, NULL, mock_srv_main, &m);

	test_sync_relay(&m);
	test_powermouse_routes(&m);
	test_user_agent(&m);
	test_install_scripts_and_status(&m);
	test_live_sse_stream(&m);

	atomic_store(&m.stop, 1);
	pthread_join(m.th, NULL);
	close(m.lfd);
	printf("ok test_stomp_c11_routes (%d checks)\n", g_checks);
	return 0;
}
