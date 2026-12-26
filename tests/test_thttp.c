/*
 * Unit and end-to-end tests for transparent HTTP/S forwarding (Wisp v2 extension 0xE5,
 * HW_STREAM_HTTP 0x04).
 */
#include "holywisp/base64.h"
#include "holywisp/buf.h"
#include "holywisp/filter.h"
#include "holywisp/log.h"
#include "holywisp/net.h"
#include "holywisp/server.h"
#include "holywisp/sha1.h"
#include "holywisp/sys.h"
#include "holywisp/thttp.h"
#include "holywisp/wisp.h"
#include "holywisp/ws.h"

#include "test.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/socket.h>

// ---------------------------------------------------------------------------------- unit tests

static void test_codec_roundtrip(void) {
	hw_buf b;
	hw_buf_init(&b);

	hw_thttp_header hdrs[2] = {
	    {"User-Agent", 10, "Mozilla/5.0", 11},
	    {"X-Test", 6, "abc123", 6},
	};
	CHECK_EQ(hw_thttp_append_req_head(&b, HW_THTTP_REQ_HTTPS | HW_THTTP_REQ_END_STREAM, "GET", "/headers?a=1", hdrs, 2),
	         0);
	uint8_t type = 0;
	const uint8_t *pay = NULL;
	size_t plen = 0;
	ssize_t used = hw_thttp_frame_parse(hw_buf_head(&b), hw_buf_avail(&b), HW_THTTP_MAX_HEAD, &type, &pay, &plen);
	CHECK(used > 0, "parse frame");
	CHECK_EQ(type, HW_THTTP_REQ_HEAD);

	hw_thttp_req_head req;
	CHECK_EQ(hw_thttp_parse_req_head(pay, plen, &req), 0);
	CHECK_EQ(req.flags, HW_THTTP_REQ_HTTPS | HW_THTTP_REQ_END_STREAM);
	CHECK_EQ(req.method_len, 3);
	CHECK(memcmp(req.method, "GET", 3) == 0, "method");
	CHECK_EQ(req.path_len, 12);
	CHECK(memcmp(req.path, "/headers?a=1", 12) == 0, "path");
	CHECK_EQ(req.header_count, 2);
	CHECK(memcmp(req.headers[0].name, "User-Agent", 10) == 0, "h0 name");
	CHECK(memcmp(req.headers[1].val, "abc123", 6) == 0, "h1 val");
	hw_buf_free(&b);

	// RESP_HEAD + ERROR roundtrip.
	hw_buf_init(&b);
	hw_thttp_header rh[1] = {{"content-type", 12, "application/json", 16}};
	CHECK_EQ(hw_thttp_append_resp_head(&b, 0, 201, "h3", rh, 1), 0);
	CHECK_EQ(hw_thttp_append_error(&b, 502, "bad gateway"), 0);
	used = hw_thttp_frame_parse(hw_buf_head(&b), hw_buf_avail(&b), HW_THTTP_MAX_HEAD, &type, &pay, &plen);
	CHECK(used > 0, "parse resp");
	CHECK_EQ(type, HW_THTTP_RESP_HEAD);
	hw_thttp_resp_head resp;
	CHECK_EQ(hw_thttp_parse_resp_head(pay, plen, &resp), 0);
	CHECK_EQ(resp.status, 201);
	CHECK_EQ(resp.proto_len, 2);
	CHECK(memcmp(resp.proto, "h3", 2) == 0, "proto");
	CHECK_EQ(resp.header_count, 1);
	hw_buf_consume(&b, (size_t)used);

	used = hw_thttp_frame_parse(hw_buf_head(&b), hw_buf_avail(&b), HW_THTTP_MAX_HEAD, &type, &pay, &plen);
	CHECK(used > 0, "parse err");
	CHECK_EQ(type, HW_THTTP_ERROR);
	uint16_t code = 0;
	const char *emsg = NULL;
	size_t elen = 0;
	CHECK_EQ(hw_thttp_parse_error(pay, plen, &code, &emsg, &elen), 0);
	CHECK_EQ(code, 502);
	CHECK(elen == 11 && memcmp(emsg, "bad gateway", 11) == 0, "err msg");
	hw_buf_free(&b);
}

static void test_header_sanitization(void) {
	CHECK(hw_thttp_header_stripped("X-Real-IP", 9), "strip X-Real-IP");
	CHECK(hw_thttp_header_stripped("x-real-ip", 9), "strip x-real-ip");
	CHECK(hw_thttp_header_stripped("X-Forwarded-For", 15), "strip XFF");
	CHECK(hw_thttp_header_stripped("Forwarded", 9), "strip Forwarded");
	CHECK(hw_thttp_header_stripped("CF-Connecting-IP", 16), "strip CF-Connecting-IP");
	CHECK(hw_thttp_header_stripped("True-Client-IP", 14), "strip True-Client-IP");
	CHECK(hw_thttp_header_stripped("Host", 4), "strip Host");
	CHECK(hw_thttp_header_stripped("Transfer-Encoding", 17), "strip TE");
	CHECK(hw_thttp_header_stripped("X-HolyWisp-Proxy-Secret", 23), "strip proxy secret");
	CHECK(!hw_thttp_header_stripped("User-Agent", 10), "keep UA");
	CHECK(!hw_thttp_header_stripped("Accept-Encoding", 15), "keep Accept-Encoding");
	CHECK(!hw_thttp_header_stripped("Cookie", 6), "keep Cookie");

	CHECK(!hw_thttp_header_valid("Bad Name", 8, "ok", 2), "space in name");
	CHECK(!hw_thttp_header_valid("X-Ok", 4, "bad\r\nval", 8), "CRLF in value");
	CHECK(hw_thttp_header_valid("X-Ok", 4, "good value", 10), "valid header");
}

// ---------------------------------------------------------------------------------- local HTTP upstream

#ifdef HW_HAVE_CURL
typedef struct {
	int lfd;
	uint16_t port;
	pthread_t th;
	_Atomic int stop;
} http_echo_srv;

static void *http_echo_main(void *arg) {
	http_echo_srv *s = arg;
	while (!atomic_load(&s->stop)) {
		struct pollfd pfd = {.fd = s->lfd, .events = POLLIN};
		if (poll(&pfd, 1, 50) <= 0) continue;
		int fd = accept(s->lfd, NULL, NULL);
		if (fd < 0) continue;
		char req[8192];
		size_t got = 0;
		const char *hend = NULL;
		struct timespec ts0;
		clock_gettime(CLOCK_MONOTONIC, &ts0);
		int64_t deadline_ms = (int64_t)ts0.tv_sec * 1000 + ts0.tv_nsec / 1000000 + 3000;
		while (got < sizeof(req) - 1) {
			struct timespec now;
			clock_gettime(CLOCK_MONOTONIC, &now);
			int64_t rem_ms = deadline_ms - ((int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
			if (rem_ms <= 0) break;
			int wait_ms = rem_ms > 250 ? 250 : (int)rem_ms;
			struct pollfd rp = {.fd = fd, .events = POLLIN};
			int pr = poll(&rp, 1, wait_ms);
			if (pr < 0) {
				if (errno == EINTR) continue;
				break;
			}
			if (pr == 0) continue;
			ssize_t n = recv(fd, req + got, sizeof(req) - 1 - got, 0);
			if (n <= 0) break;
			got += (size_t)n;
			req[got] = '\0';
			hend = strstr(req, "\r\n\r\n");
			if (hend) {
				// Handle both Transfer-Encoding: chunked and Content-Length bodies.
				const char *te = strstr(req, "Transfer-Encoding: chunked");
				if (!te) te = strstr(req, "transfer-encoding: chunked");
				if (te && te < hend) {
					if (strstr(hend + 4, "0\r\n\r\n")) break;
					continue;
				}
				const char *cl = strstr(req, "\r\nContent-Length:");
				if (!cl) cl = strstr(req, "\r\ncontent-length:");
				size_t need = 0;
				if (cl && cl < hend) need = (size_t)strtoul(cl + 17, NULL, 10);
				size_t body_have = got - (size_t)((hend + 4) - req);
				if (body_have >= need) break;
			}
		}
		// Echo back the entire raw request (headers + body) as response body so tests can inspect
		// exact headers (X-Real-IP, stripped X-Forwarded-For, method, path, body).
		char resp[10240];
		int rn = snprintf(resp, sizeof(resp),
		                  "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nX-Upstream: local\r\n"
		                  "Content-Length: %zu\r\nConnection: close\r\n\r\n",
		                  got);
		if (rn > 0 && (size_t)rn + got <= sizeof(resp)) {
			memcpy(resp + rn, req, got);
			(void)send(fd, resp, (size_t)rn + got, HW_MSG_NOSIGNAL);
		}
		close(fd);
	}
	return NULL;
}

static void http_echo_start(http_echo_srv *s) {
	memset(s, 0, sizeof(*s));
	s->lfd = hw_listen_tcp("127.0.0.1", 0, 0, 16, &s->port);
	CHECK(s->lfd >= 0, "listen http echo");
	CHECK_EQ(pthread_create(&s->th, NULL, http_echo_main, s), 0);
}

static void http_echo_stop(http_echo_srv *s) {
	atomic_store(&s->stop, 1);
	pthread_join(s->th, NULL);
	close(s->lfd);
}
#endif

// ---------------------------------------------------------------------------------- raw Wisp v2 client helpers

static int ws_connect_v2(uint16_t port, const char *extra_hdr, hw_buf *rx) {
	int fd = hw_connect_tcp("127.0.0.1", port, 3000);
	CHECK(fd >= 0, "connect server");
	char req[1024];
	int n = snprintf(req, sizeof(req),
	                 "GET / HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
	                 "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n"
	                 "Sec-WebSocket-Protocol: wisp-v2\r\n%s\r\n",
	                 port, extra_hdr ? extra_hdr : "");
	CHECK_EQ(send(fd, req, (size_t)n, HW_MSG_NOSIGNAL), n);
	char resp[2048];
	size_t got = 0;
	char *end = NULL;
	while (got < sizeof(resp) - 1) {
		struct pollfd p = {.fd = fd, .events = POLLIN};
		CHECK_EQ(poll(&p, 1, 3000), 1);
		ssize_t r = recv(fd, resp + got, sizeof(resp) - 1 - got, 0);
		CHECK(r > 0, "read 101");
		got += (size_t)r;
		resp[got] = '\0';
		end = strstr(resp, "\r\n\r\n");
		if (end) break;
	}
	CHECK(end != NULL && strstr(resp, "101") != NULL, "got 101");
	size_t head_len = (size_t)((end + 4) - resp);
	if (got > head_len) CHECK_EQ(hw_buf_append(rx, resp + head_len, got - head_len), 0);
	return fd;
}

static void ws_send_bin(int fd, const uint8_t *data, size_t len) {
	uint8_t mask[4] = {0x12, 0x34, 0x56, 0x78};
	uint8_t hdr[14];
	size_t hlen = hw_ws_write_header(hdr, 1, HW_WS_BINARY, len, mask);
	uint8_t *buf = malloc(hlen + len);
	CHECK(buf != NULL, "alloc");
	memcpy(buf, hdr, hlen);
	memcpy(buf + hlen, data, len);
	hw_ws_mask(buf + hlen, len, mask, 0);
	size_t off = 0;
	while (off < hlen + len) {
		ssize_t n = send(fd, buf + off, hlen + len - off, HW_MSG_NOSIGNAL);
		CHECK(n > 0, "send ws");
		off += (size_t)n;
	}
	free(buf);
}

static int ws_recv_bin(int fd, hw_buf *rx, uint8_t **out, size_t *out_len, int timeout_ms) {
	for (;;) {
		hw_ws_frame f;
		int r = hw_ws_parse_header(hw_buf_head(rx), hw_buf_avail(rx), &f);
		if (r > 0 && hw_buf_avail(rx) >= f.header_len + (size_t)f.payload_len) {
			size_t plen = (size_t)f.payload_len;
			*out = malloc(plen + 1);
			CHECK(*out != NULL, "alloc");
			memcpy(*out, hw_buf_head(rx) + f.header_len, plen);
			(*out)[plen] = 0;
			*out_len = plen;
			hw_buf_consume(rx, f.header_len + plen);
			return 0;
		}
		struct pollfd p = {.fd = fd, .events = POLLIN};
		if (poll(&p, 1, timeout_ms) <= 0) return -1;
		uint8_t tmp[4096];
		ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
		if (n <= 0) return -1;
		CHECK_EQ(hw_buf_append(rx, tmp, (size_t)n), 0);
	}
}

static void send_client_info(int fd, int want_thttp) {
	uint8_t pkt[64];
	size_t n = hw_wisp_build_info(pkt, HW_WISP_MAJOR, HW_WISP_MINOR);
	if (want_thttp) n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_TRANSPARENT_HTTP, NULL, 0);
	ws_send_bin(fd, pkt, n);
}

// ---------------------------------------------------------------------------------- e2e tests

static void test_disabled_by_default(void) {
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.log_level = HW_LOG_NONE;
	hw_server *srv = hw_server_new(&cfg);
	CHECK(srv != NULL, "start server");
	CHECK_EQ(hw_server_start(srv), 0);

	hw_buf rx;
	hw_buf_init(&rx);
	int fd = ws_connect_v2(hw_server_port(srv), NULL, &rx);
	uint8_t *raw = NULL;
	size_t rlen = 0;
	CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
	hw_wisp_packet p;
	hw_wisp_info info;
	CHECK_EQ(hw_wisp_parse(raw, rlen, &p), 0);
	CHECK_EQ(p.type, HW_WISP_INFO);
	CHECK_EQ(hw_wisp_parse_info(&p, &info), 0);
	CHECK_EQ(info.has_transparent_http, 0);
	free(raw);

	// Drain initial CONTINUE(0).
	CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
	free(raw);

	send_client_info(fd, 1);
	uint8_t cpkt[64];
	size_t cn = hw_wisp_build_connect(cpkt, sizeof(cpkt), 1, HW_STREAM_HTTP, 80, "httpbin.org", 11);
	ws_send_bin(fd, cpkt, cn);
	CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
	CHECK_EQ(hw_wisp_parse(raw, rlen, &p), 0);
	CHECK_EQ(p.type, HW_WISP_CLOSE);
	CHECK_EQ(p.stream_id, 1);
	CHECK_EQ(p.payload[0], HW_CLOSE_BLOCKED);
	free(raw);

	hw_buf_free(&rx);
	close(fd);
	hw_server_stop(srv);
	hw_server_free(srv);
}

#ifdef HW_HAVE_CURL
static void test_e2e_transparent_http_and_x_real_ip(void) {
	http_echo_srv echo;
	http_echo_start(&echo);

	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.log_level = HW_LOG_NONE;
	cfg.allow_loopback = 1;
	cfg.allow_direct_ip = 1;
	cfg.parse_real_ip = 1;
	CHECK_EQ(hw_cidr_parse("127.0.0.1/32", &cfg.trusted_proxies[0]), 0);
	cfg.trusted_proxy_count = 1;
	CHECK_EQ(hw_hostlist_add(&cfg.transparent_domains, "127.0.0.1"), 0);
	CHECK_EQ(hw_hostlist_add(&cfg.transparent_domains, "*.rev.iq"), 0);

	hw_server *srv = hw_server_new(&cfg);
	CHECK(srv != NULL, "start server");
	CHECK_EQ(hw_server_start(srv), 0);

	// Connect claiming X-Forwarded-For: 203.0.113.42 from trusted loopback proxy.
	hw_buf rx;
	hw_buf_init(&rx);
	int fd = ws_connect_v2(hw_server_port(srv), "X-Forwarded-For: 203.0.113.42\r\n", &rx);
	uint8_t *raw = NULL;
	size_t rlen = 0;
	CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
	hw_wisp_packet p;
	hw_wisp_info info;
	CHECK_EQ(hw_wisp_parse(raw, rlen, &p), 0);
	CHECK_EQ(p.type, HW_WISP_INFO);
	CHECK_EQ(hw_wisp_parse_info(&p, &info), 0);
	CHECK_EQ(info.has_transparent_http, 1);
	CHECK_EQ(info.transparent_http_ver, HW_THTTP_EXT_VERSION);
	free(raw);

	// Drain initial CONTINUE(0).
	CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
	free(raw);

	send_client_info(fd, 1);

	// 1. Non-allowlisted host MUST be rejected with CLOSE 0x48.
	uint8_t cpkt[64];
	size_t cn = hw_wisp_build_connect(cpkt, sizeof(cpkt), 1, HW_STREAM_HTTP, 443, "example.com", 11);
	ws_send_bin(fd, cpkt, cn);
	CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
	CHECK_EQ(hw_wisp_parse(raw, rlen, &p), 0);
	CHECK_EQ(p.type, HW_WISP_CLOSE);
	CHECK_EQ(p.stream_id, 1);
	CHECK_EQ(p.payload[0], HW_CLOSE_BLOCKED);
	free(raw);

	// 2. Allowlisted host (127.0.0.1) with spoofed X-Real-IP and X-Forwarded-For + streamed POST body.
	cn = hw_wisp_build_connect(cpkt, sizeof(cpkt), 2, HW_STREAM_HTTP, echo.port, "127.0.0.1", 9);
	ws_send_bin(fd, cpkt, cn);

	hw_buf tx;
	hw_buf_init(&tx);
	hw_thttp_header hdrs[3] = {
	    {"X-Real-IP", 9, "9.9.9.9", 7},
	    {"X-Forwarded-For", 15, "8.8.8.8", 7},
	    {"X-Custom", 8, "hello-wisp", 10},
	};
	CHECK_EQ(hw_thttp_append_req_head(&tx, 0, "POST", "/submit?ok=1", hdrs, 3), 0);
	CHECK_EQ(hw_thttp_append_frame(&tx, HW_THTTP_REQ_BODY, "part1-", 6), 0);
	CHECK_EQ(hw_thttp_append_frame(&tx, HW_THTTP_REQ_BODY, "part2", 5), 0);
	CHECK_EQ(hw_thttp_append_frame(&tx, HW_THTTP_REQ_END, NULL, 0), 0);

	uint8_t *dpkt = malloc(HW_WISP_HEADER_LEN + hw_buf_avail(&tx));
	CHECK(dpkt != NULL, "alloc dpkt");
	hw_wisp_write_header(dpkt, HW_WISP_DATA, 2);
	memcpy(dpkt + HW_WISP_HEADER_LEN, hw_buf_head(&tx), hw_buf_avail(&tx));
	ws_send_bin(fd, dpkt, HW_WISP_HEADER_LEN + hw_buf_avail(&tx));
	free(dpkt);
	hw_buf_free(&tx);

	// Collect response TLV stream until CLOSE(2).
	hw_buf resp_stream;
	hw_buf_init(&resp_stream);
	uint8_t close_reason = 0;
	for (;;) {
		CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 5000), 0);
		CHECK_EQ(hw_wisp_parse(raw, rlen, &p), 0);
		if (p.stream_id == 2 && p.type == HW_WISP_DATA) {
			CHECK_EQ(hw_buf_append(&resp_stream, p.payload, p.payload_len), 0);
		} else if (p.stream_id == 2 && p.type == HW_WISP_CLOSE) {
			close_reason = p.payload[0];
			free(raw);
			break;
		}
		free(raw);
	}
	CHECK_EQ(close_reason, HW_CLOSE_VOLUNTARY);

	// Parse RESP_HEAD + RESP_BODY + RESP_END.
	uint8_t ftype = 0;
	const uint8_t *pay = NULL;
	size_t plen = 0;
	ssize_t used = hw_thttp_frame_parse(hw_buf_head(&resp_stream), hw_buf_avail(&resp_stream), 65536, &ftype, &pay,
	                                    &plen);
	CHECK(used > 0, "resp head");
	CHECK_EQ(ftype, HW_THTTP_RESP_HEAD);
	hw_thttp_resp_head rhead;
	CHECK_EQ(hw_thttp_parse_resp_head(pay, plen, &rhead), 0);
	CHECK_EQ(rhead.status, 200);
	hw_buf_consume(&resp_stream, (size_t)used);

	hw_buf body;
	hw_buf_init(&body);
	int saw_end = 0;
	while (hw_buf_avail(&resp_stream) > 0) {
		used = hw_thttp_frame_parse(hw_buf_head(&resp_stream), hw_buf_avail(&resp_stream), 65536, &ftype, &pay, &plen);
		CHECK(used > 0, "resp body/end");
		if (ftype == HW_THTTP_RESP_BODY) {
			CHECK_EQ(hw_buf_append(&body, pay, plen), 0);
		} else if (ftype == HW_THTTP_RESP_END) {
			saw_end = 1;
		}
		hw_buf_consume(&resp_stream, (size_t)used);
	}
	CHECK(saw_end, "saw RESP_END");
	char nul = '\0';
	CHECK_EQ(hw_buf_append(&body, &nul, 1), 0);
	const char *echoed = (const char *)hw_buf_head(&body);
	CHECK(strstr(echoed, "POST /submit?ok=1") != NULL, "method and path echoed");
	CHECK(strstr(echoed, "X-Real-IP: 203.0.113.42") != NULL, "verified X-Real-IP stamped");
	CHECK(strstr(echoed, "9.9.9.9") == NULL, "spoofed X-Real-IP stripped");
	CHECK(strstr(echoed, "8.8.8.8") == NULL, "spoofed X-Forwarded-For stripped");
	CHECK(strstr(echoed, "X-Custom: hello-wisp") != NULL, "custom header forwarded");
	CHECK(strstr(echoed, "part1-part2") != NULL, "streamed POST body received");

	hw_buf_free(&body);
	hw_buf_free(&resp_stream);
	hw_buf_free(&rx);
	close(fd);
	hw_server_stop(srv);
	hw_server_free(srv);
	http_echo_stop(&echo);
}

static void test_ssrf_loopback_blocked(void) {
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.log_level = HW_LOG_NONE;
	cfg.allow_loopback = 0; // SSRF protection ON
	cfg.allow_direct_ip = 1;
	CHECK_EQ(hw_hostlist_add(&cfg.transparent_domains, "127.0.0.1"), 0);

	hw_server *srv = hw_server_new(&cfg);
	CHECK(srv != NULL, "start server");
	CHECK_EQ(hw_server_start(srv), 0);

	hw_buf rx;
	hw_buf_init(&rx);
	int fd = ws_connect_v2(hw_server_port(srv), NULL, &rx);
	uint8_t *raw = NULL;
	size_t rlen = 0;
	CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
	free(raw);
	CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
	free(raw);
	send_client_info(fd, 1);

	uint8_t cpkt[64];
	size_t cn = hw_wisp_build_connect(cpkt, sizeof(cpkt), 1, HW_STREAM_HTTP, 80, "127.0.0.1", 9);
	ws_send_bin(fd, cpkt, cn);
	CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
	hw_wisp_packet p;
	CHECK_EQ(hw_wisp_parse(raw, rlen, &p), 0);
	CHECK_EQ(p.type, HW_WISP_CLOSE);
	CHECK_EQ(p.stream_id, 1);
	CHECK_EQ(p.payload[0], HW_CLOSE_BLOCKED);
	free(raw);

	hw_buf_free(&rx);
	close(fd);
	hw_server_stop(srv);
	hw_server_free(srv);
}

static void *decide_server_fn(void *arg) {
	http_echo_srv *e = arg;
	while (!e->stop) {
		struct pollfd pfd = {.fd = e->lfd, .events = POLLIN};
		if (poll(&pfd, 1, 100) <= 0) continue;
		int cfd = accept(e->lfd, NULL, NULL);
		if (cfd < 0) continue;
		char req[8192];
		size_t got = 0;
		size_t body_off = 0;
		size_t content_len = 0;
		while (got + 1 < sizeof(req)) {
			struct pollfd rp = {.fd = cfd, .events = POLLIN};
			if (poll(&rp, 1, 500) <= 0) break;
			ssize_t n = recv(cfd, req + got, sizeof(req) - 1 - got, 0);
			if (n <= 0) break;
			got += (size_t)n;
			req[got] = '\0';
			if (!body_off) {
				char *end = strstr(req, "\r\n\r\n");
				if (end) {
					body_off = (size_t)(end - req) + 4;
					char *cl = strstr(req, "Content-Length:");
					if (!cl) cl = strstr(req, "content-length:");
					if (cl) content_len = (size_t)strtoul(cl + 15, NULL, 10);
				}
			}
			if (body_off && got >= body_off + content_len) break;
		}
		const char *json = "{\"allow\":false}";
		if (strstr(req, "X-HolyWisp-Proxy-Secret: hook-secret-123") ||
		    strstr(req, "x-holywisp-proxy-secret: hook-secret-123")) {
			const char *body = body_off ? req + body_off : "";
			if (strstr(body, "\"/allow\"")) {
				json = "{\"allow\":true,\"headers\":[[\"X-From-Hook\",\"yes\"]]}";
			} else if (strstr(body, "\"/short\"")) {
				json = "{\"allow\":true,\"shortCircuit\":true,\"status\":201,"
				       "\"headers\":[[\"X-Short\",\"1\"]],\"bodyBase64\":\"aGVsbG8=\"}";
			} else if (strstr(body, "\"/deny\"")) {
				json = "{\"allow\":false}";
			}
		}
		char resp[1024];
		int rn = snprintf(resp, sizeof(resp),
		                  "HTTP/1.1 200 OK\r\n"
		                  "Content-Type: application/json\r\n"
		                  "Content-Length: %zu\r\n"
		                  "Connection: close\r\n\r\n%s",
		                  strlen(json), json);
		if (rn > 0) (void)send(cfd, resp, (size_t)rn, 0);
		close(cfd);
	}
	return NULL;
}

static void send_simple_thttp_get(int fd, uint32_t stream_id, uint16_t port, const char *path) {
	uint8_t cpkt[64];
	size_t cn = hw_wisp_build_connect(cpkt, sizeof(cpkt), stream_id, HW_STREAM_HTTP, port, "127.0.0.1", 9);
	ws_send_bin(fd, cpkt, cn);
	hw_buf tx;
	hw_buf_init(&tx);
	CHECK_EQ(hw_thttp_append_req_head(&tx, 0, "GET", path, NULL, 0), 0);
	CHECK_EQ(hw_thttp_append_frame(&tx, HW_THTTP_REQ_END, NULL, 0), 0);
	uint8_t *dpkt = malloc(HW_WISP_HEADER_LEN + hw_buf_avail(&tx));
	CHECK(dpkt != NULL, "alloc dpkt");
	hw_wisp_write_header(dpkt, HW_WISP_DATA, stream_id);
	memcpy(dpkt + HW_WISP_HEADER_LEN, hw_buf_head(&tx), hw_buf_avail(&tx));
	ws_send_bin(fd, dpkt, HW_WISP_HEADER_LEN + hw_buf_avail(&tx));
	free(dpkt);
	hw_buf_free(&tx);
}

static void test_backend_decide_hook(void) {
	http_echo_srv echo;
	http_echo_start(&echo);

	http_echo_srv decide;
	memset(&decide, 0, sizeof(decide));
	decide.lfd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(decide.lfd >= 0, "decide socket");
	int one = 1;
	setsockopt(decide.lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK_EQ(bind(decide.lfd, (struct sockaddr *)&sa, sizeof(sa)), 0);
	CHECK_EQ(listen(decide.lfd, 8), 0);
	socklen_t sl = sizeof(sa);
	CHECK_EQ(getsockname(decide.lfd, (struct sockaddr *)&sa, &sl), 0);
	decide.port = ntohs(sa.sin_port);
	CHECK_EQ(pthread_create(&decide.th, NULL, decide_server_fn, &decide), 0);

	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.log_level = HW_LOG_NONE;
	cfg.allow_loopback = 1;
	cfg.allow_direct_ip = 1;
	cfg.parse_real_ip = 1;
	CHECK_EQ(hw_cidr_parse("127.0.0.1/32", &cfg.trusted_proxies[0]), 0);
	cfg.trusted_proxy_count = 1;
	snprintf(cfg.trusted_proxy_secret, sizeof(cfg.trusted_proxy_secret), "hook-secret-123");
	snprintf(cfg.transparent_backend, sizeof(cfg.transparent_backend), "http://127.0.0.1:%u", decide.port);
	CHECK_EQ(hw_hostlist_add(&cfg.transparent_domains, "127.0.0.1"), 0);

	hw_server *srv = hw_server_new(&cfg);
	CHECK(srv != NULL, "start server");
	CHECK_EQ(hw_server_start(srv), 0);

	hw_buf rx;
	hw_buf_init(&rx);
	int fd = ws_connect_v2(hw_server_port(srv),
	                       "X-Forwarded-For: 203.0.113.42\r\n"
	                       "X-HolyWisp-Proxy-Secret: hook-secret-123\r\n",
	                       &rx);
	uint8_t *raw = NULL;
	size_t rlen = 0;
	CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
	free(raw);
	CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
	free(raw);
	send_client_info(fd, 1);

	// 1. /deny -> HW_THTTP_ERROR DATA frame followed by CLOSE 0x48
	send_simple_thttp_get(fd, 1, echo.port, "/deny");
	hw_wisp_packet p;
	uint8_t deny_close = 0;
	int saw_err_frame = 0;
	for (;;) {
		CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
		CHECK_EQ(hw_wisp_parse(raw, rlen, &p), 0);
		if (p.stream_id == 1 && p.type == HW_WISP_DATA) {
			uint8_t ft = 0;
			const uint8_t *fp = NULL;
			size_t fl = 0;
			if (hw_thttp_frame_parse(p.payload, p.payload_len, 4096, &ft, &fp, &fl) > 0 && ft == HW_THTTP_ERROR) {
				saw_err_frame = 1;
			}
		} else if (p.stream_id == 1 && p.type == HW_WISP_CLOSE) {
			deny_close = p.payload[0];
			free(raw);
			break;
		}
		free(raw);
	}
	CHECK(saw_err_frame, "saw HW_THTTP_ERROR on deny");
	CHECK_EQ(deny_close, HW_CLOSE_BLOCKED);

	// 2. /short -> short-circuit 201 + X-Short: 1 + body "hello"
	send_simple_thttp_get(fd, 2, echo.port, "/short");
	hw_buf rs;
	hw_buf_init(&rs);
	for (;;) {
		CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
		CHECK_EQ(hw_wisp_parse(raw, rlen, &p), 0);
		if (p.stream_id == 2 && p.type == HW_WISP_DATA) {
			CHECK_EQ(hw_buf_append(&rs, p.payload, p.payload_len), 0);
		} else if (p.stream_id == 2 && p.type == HW_WISP_CLOSE) {
			CHECK_EQ(p.payload[0], HW_CLOSE_VOLUNTARY);
			free(raw);
			break;
		}
		free(raw);
	}
	uint8_t ftype = 0;
	const uint8_t *pay = NULL;
	size_t plen = 0;
	ssize_t used = hw_thttp_frame_parse(hw_buf_head(&rs), hw_buf_avail(&rs), 65536, &ftype, &pay, &plen);
	CHECK(used > 0 && ftype == HW_THTTP_RESP_HEAD, "short resp head");
	hw_thttp_resp_head rh;
	CHECK_EQ(hw_thttp_parse_resp_head(pay, plen, &rh), 0);
	CHECK_EQ(rh.status, 201);
	CHECK_EQ(rh.header_count, 1);
	CHECK(rh.headers[0].name_len == 7 && memcmp(rh.headers[0].name, "X-Short", 7) == 0, "X-Short header");
	hw_buf_consume(&rs, (size_t)used);
	used = hw_thttp_frame_parse(hw_buf_head(&rs), hw_buf_avail(&rs), 65536, &ftype, &pay, &plen);
	CHECK(used > 0 && ftype == HW_THTTP_RESP_BODY && plen == 5 && memcmp(pay, "hello", 5) == 0, "short body");
	hw_buf_free(&rs);

	// 3. /allow -> forwarded to echo with X-From-Hook: yes and X-Real-IP: 203.0.113.42
	send_simple_thttp_get(fd, 3, echo.port, "/allow");
	hw_buf_init(&rs);
	for (;;) {
		CHECK_EQ(ws_recv_bin(fd, &rx, &raw, &rlen, 3000), 0);
		CHECK_EQ(hw_wisp_parse(raw, rlen, &p), 0);
		if (p.stream_id == 3 && p.type == HW_WISP_DATA) {
			CHECK_EQ(hw_buf_append(&rs, p.payload, p.payload_len), 0);
		} else if (p.stream_id == 3 && p.type == HW_WISP_CLOSE) {
			CHECK_EQ(p.payload[0], HW_CLOSE_VOLUNTARY);
			free(raw);
			break;
		}
		free(raw);
	}
	used = hw_thttp_frame_parse(hw_buf_head(&rs), hw_buf_avail(&rs), 65536, &ftype, &pay, &plen);
	CHECK(used > 0 && ftype == HW_THTTP_RESP_HEAD, "allow resp head");
	hw_buf_consume(&rs, (size_t)used);
	hw_buf body;
	hw_buf_init(&body);
	while (hw_buf_avail(&rs) > 0) {
		used = hw_thttp_frame_parse(hw_buf_head(&rs), hw_buf_avail(&rs), 65536, &ftype, &pay, &plen);
		CHECK(used > 0, "allow body");
		if (ftype == HW_THTTP_RESP_BODY) CHECK_EQ(hw_buf_append(&body, pay, plen), 0);
		hw_buf_consume(&rs, (size_t)used);
	}
	char nul = '\0';
	CHECK_EQ(hw_buf_append(&body, &nul, 1), 0);
	CHECK(strstr((const char *)hw_buf_head(&body), "X-From-Hook: yes") != NULL, "hook header applied");
	CHECK(strstr((const char *)hw_buf_head(&body), "X-Real-IP: 203.0.113.42") != NULL, "X-Real-IP preserved");

	hw_buf_free(&body);
	hw_buf_free(&rs);
	hw_buf_free(&rx);
	close(fd);
	hw_server_stop(srv);
	hw_server_free(srv);
	http_echo_stop(&decide);
	http_echo_stop(&echo);
}
#endif

int main(void) {
	RUN(test_codec_roundtrip);
	RUN(test_header_sanitization);
	RUN(test_disabled_by_default);
#ifdef HW_HAVE_CURL
	RUN(test_e2e_transparent_http_and_x_real_ip);
	RUN(test_ssrf_loopback_blocked);
	RUN(test_backend_decide_hook);
#endif
	printf("test_thttp: all passed\n");
	return 0;
}
