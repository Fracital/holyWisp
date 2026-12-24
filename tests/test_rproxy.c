/*
 * tests/test_rproxy.c - end-to-end tests for src/server/rproxy.c over real loopback sockets
 * and hw_loop: HTTP/1.1 forwarding with spoof-resistant X-Real-IP stamping, keepalive reuse,
 * streaming Range 206 (proxy_buffering off), WebSocket / Vite HMR 101 bidirectional pass-through,
 * request body streaming + 413 limit, and automatic failover from a dead backend to a healthy one.
 */
#include "holywisp/hw.h"
#include "holywisp/loop.h"
#include "holywisp/sys.h"
#include "holywisp/ws.h"

#include "server/rproxy.h"
#include "server/upstream.h"
#include "test.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

// ---- Mock HTTP/1.1 + WebSocket/HMR loopback backend -------------------------------------------

typedef struct mock_backend {
	int listen_fd;
	uint16_t port;
	pthread_t thread;
	_Atomic int stop;
	_Atomic int accepted_conns;
	_Atomic int requests_handled;
} mock_backend;

static int send_all(int fd, const void *buf, size_t len) {
	const uint8_t *p = buf;
	size_t off = 0;
	while (off < len) {
		ssize_t n = send(fd, p + off, len - off, HW_MSG_NOSIGNAL);
		if (n > 0) {
			off += (size_t)n;
		} else if (n < 0 && errno == EINTR) {
			continue;
		} else {
			return -1;
		}
	}
	return 0;
}

static int recv_exact(int fd, void *buf, size_t len) {
	uint8_t *p = buf;
	size_t off = 0;
	while (off < len) {
		ssize_t n = recv(fd, p + off, len - off, 0);
		if (n > 0) {
			off += (size_t)n;
		} else if (n < 0 && errno == EINTR) {
			continue;
		} else {
			return -1;
		}
	}
	return 0;
}

static int recv_http_head(int fd, uint8_t *buf, size_t cap, size_t *out_total, size_t *out_head_end) {
	size_t total = 0;
	size_t scanned = 0;
	while (total < cap) {
		ssize_t n = recv(fd, buf + total, cap - total, 0);
		if (n > 0) {
			total += (size_t)n;
			size_t end = hw_http_head_end(buf, total, scanned);
			if (end > 0) {
				*out_total = total;
				*out_head_end = end;
				return 0;
			}
			scanned = total;
		} else if (n < 0 && errno == EINTR) {
			continue;
		} else {
			return -1;
		}
	}
	return -1;
}

static void handle_backend_conn(mock_backend *mb, int cfd) {
	uint8_t buf[8192];
	for (;;) {
		size_t total = 0;
		size_t head_end = 0;
		if (recv_http_head(cfd, buf, sizeof(buf), &total, &head_end) != 0) break;

		hw_http_request req;
		if (hw_http_parse_request(buf, head_end, &req) <= 0) break;
		atomic_fetch_add(&mb->requests_handled, 1);

		// WebSocket / Vite HMR upgrade endpoint.
		if (req.is_websocket && strcmp(req.path, "/@vite/client") == 0) {
			char accept[HW_WS_ACCEPT_LEN + 1];
			hw_ws_accept_key(req.ws_key, accept);
			char resp[512];
			int rlen = snprintf(resp, sizeof(resp),
			                    "HTTP/1.1 101 Switching Protocols\r\n"
			                    "Upgrade: websocket\r\n"
			                    "Connection: Upgrade\r\n"
			                    "Sec-WebSocket-Accept: %s\r\n"
			                    "Sec-WebSocket-Protocol: %s\r\n"
			                    "\r\n",
			                    accept, req.ws_protocol[0] ? req.ws_protocol : "vite-hmr");
			if (send_all(cfd, resp, (size_t)rlen) != 0) break;

			// Raw bidirectional echo loop: echo back every chunk received until client closes.
			uint8_t wsbuf[2048];
			if (total > head_end) {
				if (send_all(cfd, buf + head_end, total - head_end) != 0) break;
			}
			for (;;) {
				ssize_t n = recv(cfd, wsbuf, sizeof(wsbuf), 0);
				if (n > 0) {
					if (send_all(cfd, wsbuf, (size_t)n) != 0) break;
				} else if (n < 0 && errno == EINTR) {
					continue;
				} else {
					break;
				}
			}
			break;
		}

		// Streaming Range endpoint: returns 206 Partial Content in two flushed writes.
		if (strcmp(req.path, "/range") == 0) {
			const char *range = hw_http_header_get(&req, "Range");
			const char *if_range = hw_http_header_get(&req, "If-Range");
			if (range && strcmp(range, "bytes=0-3") == 0) {
				char hdr[512];
				int hlen = snprintf(hdr, sizeof(hdr),
				                    "HTTP/1.1 206 Partial Content\r\n"
				                    "Content-Type: application/octet-stream\r\n"
				                    "Content-Range: bytes 0-3/16\r\n"
				                    "X-Got-If-Range: %s\r\n"
				                    "Content-Length: 4\r\n"
				                    "Connection: keep-alive\r\n"
				                    "\r\n",
				                    if_range ? if_range : "none");
				if (send_all(cfd, hdr, (size_t)hlen) != 0) break;
				if (send_all(cfd, "AB", 2) != 0) break;
				usleep(15000);
				if (send_all(cfd, "CD", 2) != 0) break;
				continue;
			}
		}

		// 401 with Connection: close endpoint (mirrors conn.c closing on HTTP >= 400).
		if (strcmp(req.method, "GET") == 0 && strcmp(req.path, "/close-401") == 0) {
			static const char resp[] = "HTTP/1.1 401 Unauthorized\r\n"
			                           "Content-Type: application/json\r\n"
			                           "Content-Length: 14\r\n"
			                           "Connection: close\r\n"
			                           "\r\n{\"error\":true}";
			(void)send_all(cfd, resp, sizeof(resp) - 1);
			break;
		}

		// POST echo endpoint.
		if (strcmp(req.method, "POST") == 0 && strcmp(req.path, "/echo") == 0) {
			const char *cl_s = hw_http_header_get(&req, "Content-Length");
			size_t cl = cl_s ? (size_t)strtoull(cl_s, NULL, 10) : 0;
			uint8_t *body = malloc(cl > 0 ? cl : 1);
			if (!body) break;
			size_t have = total - head_end;
			if (have > cl) have = cl;
			if (have > 0) memcpy(body, buf + head_end, have);
			if (have < cl && recv_exact(cfd, body + have, cl - have) != 0) {
				free(body);
				break;
			}
			char hdr[256];
			int hlen = snprintf(hdr, sizeof(hdr),
			                    "HTTP/1.1 200 OK\r\n"
			                    "Content-Type: application/octet-stream\r\n"
			                    "Content-Length: %zu\r\n"
			                    "Connection: keep-alive\r\n"
			                    "\r\n",
			                    cl);
			int ok = (send_all(cfd, hdr, (size_t)hlen) == 0 && (cl == 0 || send_all(cfd, body, cl) == 0));
			free(body);
			if (!ok) break;
			continue;
		}

		// Smuggling regression endpoints: duplicate CL and TE+CL responses.
		if (strcmp(req.path, "/dup-cl") == 0) {
			const char *bad = "HTTP/1.1 200 OK\r\n"
			                  "Content-Length: 2\r\n"
			                  "Content-Length: 4\r\n"
			                  "Connection: keep-alive\r\n"
			                  "\r\nok";
			(void)send_all(cfd, bad, strlen(bad));
			break;
		}
		if (strcmp(req.path, "/te-cl") == 0) {
			const char *bad = "HTTP/1.1 200 OK\r\n"
			                  "Transfer-Encoding: chunked\r\n"
			                  "Content-Length: 2\r\n"
			                  "Connection: keep-alive\r\n"
			                  "\r\n0\r\n\r\n";
			(void)send_all(cfd, bad, strlen(bad));
			break;
		}
		if (strcmp(req.path, "/ws-reject") == 0) {
			// Reject upgrade with 403 + Connection: keep-alive; must never receive pipelined bytes or be parked.
			const char *rej = "HTTP/1.1 403 Forbidden\r\n"
			                  "Content-Length: 6\r\n"
			                  "Connection: keep-alive\r\n"
			                  "\r\ndenied";
			(void)send_all(cfd, rej, strlen(rej));
			break;
		}
		if (strcmp(req.path, "/extra-cl-inline") == 0) {
			const char *resp = "HTTP/1.1 200 OK\r\n"
			                   "Content-Length: 4\r\n"
			                   "Connection: keep-alive\r\n"
			                   "\r\nABCDEXTRA_SMUGGLED";
			(void)send_all(cfd, resp, strlen(resp));
			break;
		}
		if (strcmp(req.path, "/extra-cl-split") == 0) {
			const char *hdr = "HTTP/1.1 200 OK\r\n"
			                  "Content-Length: 4\r\n"
			                  "Connection: keep-alive\r\n"
			                  "\r\n";
			if (send_all(cfd, hdr, strlen(hdr)) != 0) break;
			usleep(10000);
			(void)send_all(cfd, "ABCDEXTRA_SMUGGLED", 18);
			break;
		}
		if (strcmp(req.path, "/extra-chunked") == 0) {
			const char *resp = "HTTP/1.1 200 OK\r\n"
			                   "Transfer-Encoding: chunked\r\n"
			                   "Connection: keep-alive\r\n"
			                   "\r\n4\r\nABCD\r\n0\r\n\r\nEXTRA_SMUGGLED";
			(void)send_all(cfd, resp, strlen(resp));
			break;
		}

		// Default GET handler: echo back verified X-Real-IP, X-Forwarded-For, Host, and path.
		const char *xrip = hw_http_header_get(&req, "X-Real-IP");
		const char *xff = hw_http_header_get(&req, "X-Forwarded-For");
		const char *host = hw_http_header_get(&req, "Host");
		char body[512];
		int blen = snprintf(body, sizeof(body), "path=%s;host=%s;xrip=%s;xff=%s", req.path, host ? host : "",
		                    xrip ? xrip : "", xff ? xff : "");
		char resp[1024];
		int rlen = snprintf(resp, sizeof(resp),
		                    "HTTP/1.1 200 OK\r\n"
		                    "Content-Type: text/plain\r\n"
		                    "Content-Length: %d\r\n"
		                    "Connection: keep-alive\r\n"
		                    "\r\n%s",
		                    blen, body);
		if (send_all(cfd, resp, (size_t)rlen) != 0) break;
	}
	close(cfd);
}

static void *mock_backend_thread(void *arg) {
	mock_backend *mb = arg;
	while (!atomic_load(&mb->stop)) {
		struct pollfd pfd;
		pfd.fd = mb->listen_fd;
		pfd.events = POLLIN;
		pfd.revents = 0;
		int r = poll(&pfd, 1, 50);
		if (r <= 0) continue;

		int cfd = accept(mb->listen_fd, NULL, NULL);
		if (cfd < 0) continue;
		atomic_fetch_add(&mb->accepted_conns, 1);
		handle_backend_conn(mb, cfd);
	}
	return NULL;
}

static int mock_backend_start(mock_backend *mb) {
	memset(mb, 0, sizeof(*mb));
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	int one = 1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = 0;
	if (bind(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
		close(fd);
		return -1;
	}
	socklen_t slen = (socklen_t)sizeof(sin);
	if (getsockname(fd, (struct sockaddr *)&sin, &slen) != 0) {
		close(fd);
		return -1;
	}
	if (listen(fd, 16) != 0) {
		close(fd);
		return -1;
	}
	mb->listen_fd = fd;
	mb->port = ntohs(sin.sin_port);
	atomic_init(&mb->stop, 0);
	atomic_init(&mb->accepted_conns, 0);
	atomic_init(&mb->requests_handled, 0);
	if (pthread_create(&mb->thread, NULL, mock_backend_thread, mb) != 0) {
		close(fd);
		return -1;
	}
	return 0;
}

static void mock_backend_stop(mock_backend *mb) {
	atomic_store(&mb->stop, 1);
	shutdown(mb->listen_fd, SHUT_RDWR);
	pthread_join(mb->thread, NULL);
	close(mb->listen_fd);
}

// Allocate an unused loopback port and close it immediately so connect() gets ECONNREFUSED.
static uint16_t get_dead_port(void) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0, "socket");
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = 0;
	CHECK(bind(fd, (struct sockaddr *)&sin, sizeof(sin)) == 0, "bind");
	socklen_t slen = (socklen_t)sizeof(sin);
	CHECK(getsockname(fd, (struct sockaddr *)&sin, &slen) == 0, "getsockname");
	uint16_t port = ntohs(sin.sin_port);
	close(fd);
	return port;
}

// ---- Test harness helpers ---------------------------------------------------------------------

typedef struct done_state {
	int called;
	int status;
} done_state;

static void on_rproxy_done(hw_rproxy *rp, int status, void *ud) {
	(void)rp;
	done_state *ds = ud;
	ds->called = 1;
	ds->status = status;
}

static void drive_until_done(hw_loop *loop, done_state *ds, uint64_t timeout_ms) {
	uint64_t deadline = hw_now_ms() + timeout_ms;
	while (!ds->called && hw_now_ms() < deadline) {
		hw_loop_run_once(loop, 20);
	}
	CHECK(ds->called == 1, "rproxy session timed out");
}

// ---- Test 1: Plain HTTP GET + verified X-Real-IP stamping + keepalive reuse -------------------

static void test_http_get_and_keepalive(void) {
	mock_backend mb;
	CHECK(mock_backend_start(&mb) == 0, "start backend");

	hw_loop *loop = hw_loop_new();
	CHECK(loop != NULL, "loop");

	hw_upstream_pool pool;
	hw_upstream_pool_init(&pool, "app");
	CHECK(hw_upstream_pool_add_backend(&pool, "127.0.0.1", mb.port, 1, 1, 10, 0) == 0, "add backend");

	hw_up_keepalive_pool ka;
	hw_up_keepalive_init(&ka, 8, 30000);

	// Client sends spoofed X-Real-IP and X-Forwarded-For headers.
	const char *raw_req = "GET /hello?a=1 HTTP/1.1\r\n"
	                      "Host: demo.example.com\r\n"
	                      "X-Real-IP: 1.2.3.4\r\n"
	                      "X-Forwarded-For: 5.6.7.8, 9.10.11.12\r\n"
	                      "Connection: keep-alive\r\n"
	                      "\r\n";
	hw_http_request req;
	CHECK(hw_http_parse_request((const uint8_t *)raw_req, strlen(raw_req), &req) > 0, "parse req");

	// Run two sequential requests to verify keepalive fd parking and reuse.
	for (int iter = 0; iter < 2; iter++) {
		int sv[2];
		CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair");
		CHECK(hw_set_nonblock(sv[0]) == 0, "nonblock");

		done_state ds = {0, 0};
		hw_rproxy_opts opts;
		memset(&opts, 0, sizeof(opts));
		opts.loop = loop;
		opts.pool = &pool;
		opts.ka_pool = &ka;
		opts.client_fd = sv[0];
		opts.req = &req;
		opts.client_ip = "203.0.113.42";
		opts.scheme = "https";
		opts.on_done = on_rproxy_done;
		opts.ud = &ds;

		hw_rproxy *rp = hw_rproxy_start(&opts);
		CHECK(rp != NULL, "rproxy_start");
		drive_until_done(loop, &ds, 3000);
		CHECK_EQ(ds.status, 0);
		CHECK_EQ(hw_rproxy_status_code(rp), 200);
		CHECK_EQ(hw_rproxy_upgraded(rp), 0);
		CHECK_EQ(hw_rproxy_retries(rp), 0);

		char resp[1024];
		ssize_t n = recv(sv[1], resp, sizeof(resp) - 1, 0);
		CHECK(n > 0, "recv response");
		resp[n] = '\0';
		CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "200 status");
		CHECK(strstr(resp, "path=/hello?a=1;host=demo.example.com;xrip=203.0.113.42;xff=203.0.113.42") != NULL,
		      "verified IP stamped and spoofed headers stripped: %s", resp);

		hw_rproxy_free(rp);
		close(sv[0]);
		close(sv[1]);

		// Keepalive pool should hold the parked upstream fd after each clean HTTP/1.1 response.
		CHECK_EQ(ka.count, 1);
	}

	// Both requests should have been served over a single accepted upstream TCP connection.
	CHECK_EQ(atomic_load(&mb.accepted_conns), 1);
	CHECK_EQ(atomic_load(&mb.requests_handled), 2);
	CHECK_EQ(atomic_load(&pool.backends[0].active_conns), 0);

	hw_up_keepalive_drain(&ka);
	hw_loop_free(loop);
	mock_backend_stop(&mb);
}

// ---- Test 2: Streaming Range request (206 Partial Content, proxy_buffering off) ---------------

static void test_range_streaming(void) {
	mock_backend mb;
	CHECK(mock_backend_start(&mb) == 0, "start backend");

	hw_loop *loop = hw_loop_new();
	CHECK(loop != NULL, "loop");

	hw_upstream_pool pool;
	hw_upstream_pool_init(&pool, "media");
	CHECK(hw_upstream_pool_add_backend(&pool, "127.0.0.1", mb.port, 1, 1, 10, 0) == 0, "add backend");

	const char *raw_req = "GET /range HTTP/1.1\r\n"
	                      "Host: media.example.com\r\n"
	                      "Range: bytes=0-3\r\n"
	                      "If-Range: \"etag-v1\"\r\n"
	                      "\r\n";
	hw_http_request req;
	CHECK(hw_http_parse_request((const uint8_t *)raw_req, strlen(raw_req), &req) > 0, "parse req");

	int sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair");
	CHECK(hw_set_nonblock(sv[0]) == 0, "nonblock");
	CHECK(hw_set_nonblock(sv[1]) == 0, "nonblock client");

	done_state ds = {0, 0};
	hw_rproxy_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.loop = loop;
	opts.pool = &pool;
	opts.client_fd = sv[0];
	opts.req = &req;
	opts.client_ip = "198.51.100.7";
	opts.on_done = on_rproxy_done;
	opts.ud = &ds;

	hw_rproxy *rp = hw_rproxy_start(&opts);
	CHECK(rp != NULL, "rproxy_start");

	// Verify proxy_buffering off: first chunk ("AB") arrives before the delayed second chunk ("CD").
	char resp[1024];
	size_t got = 0;
	int saw_partial_before_done = 0;
	uint64_t deadline = hw_now_ms() + 3000;
	while (!ds.called && hw_now_ms() < deadline) {
		hw_loop_run_once(loop, 5);
		ssize_t n = recv(sv[1], resp + got, sizeof(resp) - 1 - got, 0);
		if (n > 0) {
			got += (size_t)n;
			resp[got] = '\0';
			if (!ds.called && strstr(resp, "\r\n\r\nAB") != NULL && strstr(resp, "\r\n\r\nABCD") == NULL) {
				saw_partial_before_done = 1;
			}
		}
	}
	// Drain any remaining bytes after completion.
	for (;;) {
		ssize_t n = recv(sv[1], resp + got, sizeof(resp) - 1 - got, 0);
		if (n > 0) {
			got += (size_t)n;
			resp[got] = '\0';
		} else {
			break;
		}
	}

	CHECK(ds.called == 1, "completed");
	CHECK_EQ(ds.status, 0);
	CHECK_EQ(hw_rproxy_status_code(rp), 206);
	CHECK(saw_partial_before_done == 1,
	      "expected first chunk forwarded before response finished (proxy_buffering off)");
	CHECK(strstr(resp, "HTTP/1.1 206 Partial Content") != NULL, "206 status");
	CHECK(strstr(resp, "Content-Range: bytes 0-3/16") != NULL, "Content-Range");
	CHECK(strstr(resp, "X-Got-If-Range: \"etag-v1\"") != NULL, "If-Range forwarded");
	CHECK(strstr(resp, "\r\n\r\nABCD") != NULL, "full range payload: %s", resp);

	hw_rproxy_free(rp);
	close(sv[0]);
	close(sv[1]);
	hw_loop_free(loop);
	mock_backend_stop(&mb);
}

// ---- Test 3: WebSocket / Vite HMR 101 Switching Protocols bidirectional pass-through ----------

typedef struct ws_client_args {
	int fd;
	int ok;
} ws_client_args;

static void *ws_client_thread(void *arg) {
	ws_client_args *ca = arg;
	uint8_t buf[1024];
	size_t total = 0;
	size_t head_end = 0;
	if (recv_http_head(ca->fd, buf, sizeof(buf), &total, &head_end) != 0) return NULL;

	// Verify 101 Switching Protocols and Vite HMR subprotocol echo.
	char head_str[1024];
	size_t copy = head_end < sizeof(head_str) - 1 ? head_end : sizeof(head_str) - 1;
	memcpy(head_str, buf, copy);
	head_str[copy] = '\0';
	if (!strstr(head_str, "HTTP/1.1 101 Switching Protocols")) return NULL;
	if (!strstr(head_str, "Sec-WebSocket-Protocol: vite-hmr")) return NULL;

	// Send two WebSocket text frames (Vite HMR payloads) and verify raw bidirectional echo.
	const char *msg1 = "{\"type\":\"connected\"}";
	const char *msg2 = "{\"type\":\"update\",\"updates\":[{\"path\":\"/src/App.tsx\"}]}";
	const char *msgs[2] = {msg1, msg2};

	for (int i = 0; i < 2; i++) {
		uint8_t mask[4] = {0x12, 0x34, 0x56, 0x78};
		uint8_t frame[256];
		size_t mlen = strlen(msgs[i]);
		size_t hlen = hw_ws_write_header(frame, 1, HW_WS_TEXT, mlen, mask);
		hw_ws_mask_copy(frame + hlen, (const uint8_t *)msgs[i], mlen, mask, 0);
		size_t flen = hlen + mlen;

		if (send_all(ca->fd, frame, flen) != 0) return NULL;
		uint8_t echo[256];
		if (recv_exact(ca->fd, echo, flen) != 0) return NULL;
		if (memcmp(echo, frame, flen) != 0) return NULL;
	}

	// Half-close write side so the backend exits its echo loop and closes cleanly.
	shutdown(ca->fd, SHUT_WR);
	uint8_t drain[64];
	while (recv(ca->fd, drain, sizeof(drain), 0) > 0) {
	}

	ca->ok = 1;
	return NULL;
}

static void test_websocket_hmr_passthrough(void) {
	mock_backend mb;
	CHECK(mock_backend_start(&mb) == 0, "start backend");

	hw_loop *loop = hw_loop_new();
	CHECK(loop != NULL, "loop");

	hw_upstream_pool pool;
	hw_upstream_pool_init(&pool, "vite");
	CHECK(hw_upstream_pool_add_backend(&pool, "127.0.0.1", mb.port, 1, 1, 10, 0) == 0, "add backend");

	hw_up_keepalive_pool ka;
	hw_up_keepalive_init(&ka, 8, 30000);

	const char *raw_req = "GET /@vite/client HTTP/1.1\r\n"
	                      "Host: dev.example.com\r\n"
	                      "Upgrade: websocket\r\n"
	                      "Connection: Upgrade\r\n"
	                      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
	                      "Sec-WebSocket-Version: 13\r\n"
	                      "Sec-WebSocket-Protocol: vite-hmr\r\n"
	                      "\r\n";
	hw_http_request req;
	CHECK(hw_http_parse_request((const uint8_t *)raw_req, strlen(raw_req), &req) > 0, "parse ws req");
	CHECK_EQ(req.is_websocket, 1);

	int sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair");
	CHECK(hw_set_nonblock(sv[0]) == 0, "nonblock");

	ws_client_args ca = {.fd = sv[1], .ok = 0};
	pthread_t cth;
	CHECK(pthread_create(&cth, NULL, ws_client_thread, &ca) == 0, "client thread");

	done_state ds = {0, 0};
	hw_rproxy_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.loop = loop;
	opts.pool = &pool;
	opts.ka_pool = &ka;
	opts.client_fd = sv[0];
	opts.req = &req;
	opts.client_ip = "192.0.2.99";
	opts.on_done = on_rproxy_done;
	opts.ud = &ds;

	hw_rproxy *rp = hw_rproxy_start(&opts);
	CHECK(rp != NULL, "rproxy_start");
	drive_until_done(loop, &ds, 4000);

	pthread_join(cth, NULL);
	CHECK_EQ(ca.ok, 1);
	CHECK_EQ(ds.status, 0);
	CHECK_EQ(hw_rproxy_status_code(rp), 101);
	CHECK_EQ(hw_rproxy_upgraded(rp), 1);
	CHECK(hw_rproxy_bytes_in(rp) > 0, "ws client->up bytes forwarded");
	CHECK(hw_rproxy_bytes_out(rp) > 0, "ws up->client bytes forwarded");
	// Upgraded tunnel fds must never be parked back in the HTTP keepalive pool.
	CHECK_EQ(ka.count, 0);
	CHECK_EQ(atomic_load(&pool.backends[0].active_conns), 0);

	hw_rproxy_free(rp);
	close(sv[0]);
	close(sv[1]);
	hw_up_keepalive_drain(&ka);
	hw_loop_free(loop);
	mock_backend_stop(&mb);
}

// ---- Test 4: Automatic failover from dead backend port to healthy peer ------------------------

static void test_failover_dead_to_healthy(void) {
	mock_backend mb;
	CHECK(mock_backend_start(&mb) == 0, "start healthy backend");
	uint16_t dead_port = get_dead_port();

	hw_loop *loop = hw_loop_new();
	CHECK(loop != NULL, "loop");

	hw_upstream_pool pool;
	hw_upstream_pool_init(&pool, "ha");
	// Backend 0 is dead (picked first by RR); backend 1 is healthy.
	CHECK(hw_upstream_pool_add_backend(&pool, "127.0.0.1", dead_port, 1, 1, 10, 0) == 0, "add dead backend");
	CHECK(hw_upstream_pool_add_backend(&pool, "127.0.0.1", mb.port, 1, 1, 10, 0) == 0, "add healthy backend");

	const char *raw_req = "GET /failover HTTP/1.1\r\n"
	                      "Host: ha.example.com\r\n"
	                      "\r\n";
	hw_http_request req;
	CHECK(hw_http_parse_request((const uint8_t *)raw_req, strlen(raw_req), &req) > 0, "parse req");

	int sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair");
	CHECK(hw_set_nonblock(sv[0]) == 0, "nonblock");

	done_state ds = {0, 0};
	hw_rproxy_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.loop = loop;
	opts.pool = &pool;
	opts.client_fd = sv[0];
	opts.req = &req;
	opts.client_ip = "203.0.113.55";
	opts.on_done = on_rproxy_done;
	opts.ud = &ds;

	hw_rproxy *rp = hw_rproxy_start(&opts);
	CHECK(rp != NULL, "rproxy_start");
	drive_until_done(loop, &ds, 3000);

	CHECK_EQ(ds.status, 0);
	CHECK_EQ(hw_rproxy_status_code(rp), 200);
	CHECK(hw_rproxy_retries(rp) >= 1, "expected at least 1 failover retry");
	CHECK_EQ(atomic_load(&pool.backends[0].healthy), 0);
	CHECK_EQ(atomic_load(&pool.backends[1].healthy), 1);
	CHECK_EQ(atomic_load(&pool.backends[0].active_conns), 0);
	CHECK_EQ(atomic_load(&pool.backends[1].active_conns), 0);

	char resp[1024];
	ssize_t n = recv(sv[1], resp, sizeof(resp) - 1, 0);
	CHECK(n > 0, "recv response");
	resp[n] = '\0';
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "200 from healthy backend");
	CHECK(strstr(resp, "path=/failover;") != NULL, "body from healthy backend");

	hw_rproxy_free(rp);
	close(sv[0]);
	close(sv[1]);
	hw_loop_free(loop);
	mock_backend_stop(&mb);
}

// ---- Test 5: POST request body streaming & max_body_size 413 enforcement ----------------------

static void test_post_body_and_limit(void) {
	mock_backend mb;
	CHECK(mock_backend_start(&mb) == 0, "start backend");

	hw_loop *loop = hw_loop_new();
	CHECK(loop != NULL, "loop");

	hw_upstream_pool pool;
	hw_upstream_pool_init(&pool, "upload");
	CHECK(hw_upstream_pool_add_backend(&pool, "127.0.0.1", mb.port, 1, 1, 10, 0) == 0, "add backend");

	// Part A: POST body within limit streams through cleanly.
	const char *body_payload = "0123456789abcdef";
	const char *raw_req = "POST /echo HTTP/1.1\r\n"
	                      "Host: upload.example.com\r\n"
	                      "Content-Length: 16\r\n"
	                      "\r\n";
	hw_http_request req;
	CHECK(hw_http_parse_request((const uint8_t *)raw_req, strlen(raw_req), &req) > 0, "parse post req");

	int sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair");
	CHECK(hw_set_nonblock(sv[0]) == 0, "nonblock");
	// Send second half of body over client socket; first half passed via initial_body.
	CHECK(send_all(sv[1], body_payload + 8, 8) == 0, "send tail body");

	done_state ds = {0, 0};
	hw_rproxy_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.loop = loop;
	opts.pool = &pool;
	opts.client_fd = sv[0];
	opts.req = &req;
	opts.initial_body = (const uint8_t *)body_payload;
	opts.initial_body_len = 8;
	opts.client_ip = "203.0.113.88";
	opts.max_body_size = 1024;
	opts.on_done = on_rproxy_done;
	opts.ud = &ds;

	hw_rproxy *rp = hw_rproxy_start(&opts);
	CHECK(rp != NULL, "rproxy_start post");
	drive_until_done(loop, &ds, 3000);
	CHECK_EQ(ds.status, 0);
	CHECK_EQ(hw_rproxy_status_code(rp), 200);
	CHECK_EQ(hw_rproxy_bytes_in(rp), 16);

	char resp[512];
	ssize_t n = recv(sv[1], resp, sizeof(resp) - 1, 0);
	CHECK(n > 0, "recv post resp");
	resp[n] = '\0';
	CHECK(strstr(resp, "\r\n\r\n0123456789abcdef") != NULL, "echoed body: %s", resp);

	hw_rproxy_free(rp);
	close(sv[0]);
	close(sv[1]);

	// Part B: Content-Length exceeding max_body_size returns 413 Content Too Large.
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair 413");
	CHECK(hw_set_nonblock(sv[0]) == 0, "nonblock 413");
	ds.called = 0;
	ds.status = 0;
	opts.client_fd = sv[0];
	opts.initial_body = NULL;
	opts.initial_body_len = 0;
	opts.max_body_size = 8; // smaller than Content-Length: 16

	rp = hw_rproxy_start(&opts);
	CHECK(rp != NULL, "rproxy_start 413");
	drive_until_done(loop, &ds, 3000);
	CHECK_EQ(ds.status, 0);
	CHECK_EQ(hw_rproxy_status_code(rp), 413);

	n = recv(sv[1], resp, sizeof(resp) - 1, 0);
	CHECK(n > 0, "recv 413 resp");
	resp[n] = '\0';
	CHECK(strstr(resp, "HTTP/1.1 413 Content Too Large") != NULL, "413 status: %s", resp);

	hw_rproxy_free(rp);
	close(sv[0]);
	close(sv[1]);
	hw_loop_free(loop);
	mock_backend_stop(&mb);
}

// ---- Test 6: HTTP/1.1 smuggling & hop-by-hop stripping defenses -------------------------------

static void test_smuggling_and_hop_headers(void) {
	// Part A: Connection-nominated hop-by-hop headers are stripped while holyWisp's own
	// X-Real-IP / X-Forwarded-For / X-Forwarded-Proto are stamped after stripping.
	const char *raw_hop = "GET /api HTTP/1.1\r\n"
	                      "Host: app.example.com\r\n"
	                      "Connection: keep-alive, X-Drop-Me, X-Forwarded-For\r\n"
	                      "X-Drop-Me: secret\r\n"
	                      "X-Keep-Me: ok\r\n"
	                      "\r\n";
	hw_http_request req;
	CHECK(hw_http_parse_request((const uint8_t *)raw_hop, strlen(raw_hop), &req) > 0, "parse hop req");
	char formatted[2048];
	size_t flen = hw_upstream_format_request(&req, NULL, "203.0.113.7", "https", NULL, 0, 1, formatted,
	                                         sizeof(formatted));
	CHECK(flen > 0, "format hop req");
	CHECK(strstr(formatted, "X-Drop-Me:") == NULL, "Connection-nominated header stripped: %s", formatted);
	CHECK(strstr(formatted, "X-Keep-Me: ok\r\n") != NULL, "normal header preserved: %s", formatted);
	CHECK(strstr(formatted, "X-Forwarded-For: 203.0.113.7\r\n") != NULL, "XFF stamped after strip: %s", formatted);
	CHECK(strstr(formatted, "X-Real-IP: 203.0.113.7\r\n") != NULL, "X-Real-IP stamped: %s", formatted);
	CHECK(strstr(formatted, "X-Forwarded-Proto: https\r\n") != NULL, "XFP stamped: %s", formatted);

	mock_backend mb;
	CHECK(mock_backend_start(&mb) == 0, "start backend");
	hw_loop *loop = hw_loop_new();
	CHECK(loop != NULL, "loop");
	hw_upstream_pool pool;
	hw_upstream_pool_init(&pool, "smug");
	CHECK(hw_upstream_pool_add_backend(&pool, "127.0.0.1", mb.port, 1, 5, 10, 0) == 0, "add backend");
	hw_up_keepalive_pool ka;
	hw_up_keepalive_init(&ka, 4, 30000);

	// Part B: Duplicate Content-Length and TE+CL upstream responses fail with 502 + nosniff.
	const char *bad_paths[] = {"/dup-cl", "/te-cl"};
	for (size_t i = 0; i < 2; i++) {
		char raw_bad[256];
		snprintf(raw_bad, sizeof(raw_bad), "GET %s HTTP/1.1\r\nHost: smug.example.com\r\n\r\n", bad_paths[i]);
		CHECK(hw_http_parse_request((const uint8_t *)raw_bad, strlen(raw_bad), &req) > 0, "parse bad path req");
		int sv[2];
		CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair");
		CHECK(hw_set_nonblock(sv[0]) == 0, "nonblock");
		done_state ds = {0, 0};
		hw_rproxy_opts opts;
		memset(&opts, 0, sizeof(opts));
		opts.loop = loop;
		opts.pool = &pool;
		opts.ka_pool = &ka;
		opts.client_fd = sv[0];
		opts.req = &req;
		opts.client_ip = "203.0.113.10";
		opts.on_done = on_rproxy_done;
		opts.ud = &ds;

		hw_rproxy *rp = hw_rproxy_start(&opts);
		CHECK(rp != NULL, "rproxy_start bad resp");
		drive_until_done(loop, &ds, 3000);
		CHECK_EQ(hw_rproxy_status_code(rp), 502);
		CHECK_EQ(ka.count, 0);

		char resp[512];
		ssize_t n = recv(sv[1], resp, sizeof(resp) - 1, 0);
		CHECK(n > 0, "recv 502 resp");
		resp[n] = '\0';
		CHECK(strstr(resp, "HTTP/1.1 502 Bad Gateway") != NULL, "502 status: %s", resp);
		CHECK(strstr(resp, "X-Content-Type-Options: nosniff\r\n") != NULL, "nosniff on 502: %s", resp);

		hw_rproxy_free(rp);
		close(sv[0]);
		close(sv[1]);
	}

	// Part C: Bare LF in client chunked body is rejected with 400 + nosniff.
	const char *raw_chunk = "POST /echo HTTP/1.1\r\n"
	                        "Host: smug.example.com\r\n"
	                        "Transfer-Encoding: chunked\r\n"
	                        "\r\n";
	CHECK(hw_http_parse_request((const uint8_t *)raw_chunk, strlen(raw_chunk), &req) > 0, "parse chunk req");
	int sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair chunk");
	CHECK(hw_set_nonblock(sv[0]) == 0, "nonblock chunk");
	const char *bad_chunk_body = "4\nTEST\n0\n\n";
	done_state ds = {0, 0};
	hw_rproxy_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.loop = loop;
	opts.pool = &pool;
	opts.ka_pool = &ka;
	opts.client_fd = sv[0];
	opts.req = &req;
	opts.initial_body = (const uint8_t *)bad_chunk_body;
	opts.initial_body_len = strlen(bad_chunk_body);
	opts.client_ip = "203.0.113.11";
	opts.on_done = on_rproxy_done;
	opts.ud = &ds;

	hw_rproxy *rp = hw_rproxy_start(&opts);
	CHECK(rp != NULL, "rproxy_start bare-lf chunk");
	drive_until_done(loop, &ds, 3000);
	CHECK_EQ(hw_rproxy_status_code(rp), 400);

	char resp[512];
	ssize_t n = recv(sv[1], resp, sizeof(resp) - 1, 0);
	CHECK(n > 0, "recv 400 resp");
	resp[n] = '\0';
	CHECK(strstr(resp, "HTTP/1.1 400 Bad Request") != NULL, "400 status: %s", resp);
	CHECK(strstr(resp, "X-Content-Type-Options: nosniff\r\n") != NULL, "nosniff on 400: %s", resp);

	hw_rproxy_free(rp);
	close(sv[0]);
	close(sv[1]);
	hw_up_keepalive_drain(&ka);
	hw_loop_free(loop);
	mock_backend_stop(&mb);
}

// ---- Test 7: 1-backend stale keep-alive retry + client keep-alive framing ---------------------

static void test_stale_keepalive_single_backend(void) {
	mock_backend mb;
	CHECK(mock_backend_start(&mb) == 0, "start backend");

	hw_loop *loop = hw_loop_new();
	CHECK(loop != NULL, "loop");

	hw_upstream_pool pool;
	hw_upstream_pool_init(&pool, "single");
	CHECK(hw_upstream_pool_add_backend(&pool, "127.0.0.1", mb.port, 1, 1, 10, 0) == 0, "add backend");
	CHECK_EQ(hw_upstream_backend_resolve(&pool.backends[0]), 0);

	hw_up_keepalive_pool ka;
	hw_up_keepalive_init(&ka, 4, 30000);

	// Park a live socketpair fd under the backend's address; closing the peer right after
	// hw_rproxy_start() simulates an upstream closing an idle keepalive connection mid-write.
	int stale_sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, stale_sv) == 0, "stale socketpair");
	CHECK(hw_set_nonblock(stale_sv[0]) == 0, "stale nonblock");
	CHECK_EQ(hw_up_keepalive_put(&ka, stale_sv[0], (const struct sockaddr *)&pool.backends[0].addr,
	                             pool.backends[0].addr_len),
	         0);
	CHECK_EQ(ka.count, 1);

	const char *raw_req = "GET /stale-retry HTTP/1.1\r\n"
	                      "Host: single.example.com\r\n"
	                      "\r\n";
	hw_http_request req;
	CHECK(hw_http_parse_request((const uint8_t *)raw_req, strlen(raw_req), &req) > 0, "parse req");

	int sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "client socketpair");
	CHECK(hw_set_nonblock(sv[0]) == 0, "client nonblock");

	done_state ds = {0, 0};
	hw_rproxy_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.loop = loop;
	opts.pool = &pool;
	opts.ka_pool = &ka;
	opts.client_fd = sv[0];
	opts.req = &req;
	opts.client_ip = "203.0.113.77";
	opts.client_keepalive = 1;
	opts.on_done = on_rproxy_done;
	opts.ud = &ds;

	hw_rproxy *rp = hw_rproxy_start(&opts);
	CHECK(rp != NULL, "rproxy_start stale");
	CHECK_EQ(ka.count, 0);

	// Drop the peer end of the reused idle socket so rproxy gets EOF with 0 response bytes.
	close(stale_sv[1]);

	drive_until_done(loop, &ds, 3000);
	CHECK_EQ(ds.status, 0);
	CHECK_EQ(hw_rproxy_status_code(rp), 200);
	CHECK_EQ(hw_rproxy_client_reusable(rp), 1);
	CHECK_EQ(atomic_load(&mb.accepted_conns), 1);
	CHECK_EQ(atomic_load(&mb.requests_handled), 1);
	CHECK_EQ(atomic_load(&pool.backends[0].healthy), 1);
	CHECK_EQ(atomic_load(&pool.backends[0].active_conns), 0);
	CHECK_EQ(ka.count, 1);

	char resp[1024];
	ssize_t n = recv(sv[1], resp, sizeof(resp) - 1, 0);
	CHECK(n > 0, "recv retry resp");
	resp[n] = '\0';
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "200 after stale retry: %s", resp);
	CHECK(strstr(resp, "Connection: keep-alive\r\n") != NULL, "client keep-alive header: %s", resp);
	CHECK(strstr(resp, "path=/stale-retry;") != NULL, "body after stale retry: %s", resp);

	hw_rproxy_free(rp);
	close(sv[0]);
	close(sv[1]);
	hw_up_keepalive_drain(&ka);
	hw_loop_free(loop);
	mock_backend_stop(&mb);
}

// ---- Test 8: Protected end-to-end headers, upgrade smuggling, and trailing response bytes -----

static void test_security_batch_b(void) {
	// Part A: Connection: Content-Length / Transfer-Encoding / Host must NOT strip those headers.
	{
		const char *raw_cl = "POST /submit HTTP/1.1\r\n"
		                     "Host: app.example.com\r\n"
		                     "Connection: Content-Length, Host, X-Drop-Me\r\n"
		                     "Content-Length: 5\r\n"
		                     "X-Drop-Me: gone\r\n"
		                     "\r\n";
		hw_http_request req;
		CHECK(hw_http_parse_request((const uint8_t *)raw_cl, strlen(raw_cl), &req) > 0, "parse cl conn");
		char out[2048];
		size_t n = hw_upstream_format_request(&req, NULL, "203.0.113.1", "https", NULL, 0, 1, out, sizeof(out));
		CHECK(n > 0, "format cl conn");
		CHECK(strstr(out, "Host: app.example.com\r\n") != NULL, "Host preserved: %s", out);
		CHECK(strstr(out, "Content-Length: 5\r\n") != NULL, "Content-Length preserved: %s", out);
		CHECK(strstr(out, "X-Drop-Me:") == NULL, "X-Drop-Me stripped: %s", out);

		const char *raw_te = "POST /stream HTTP/1.1\r\n"
		                     "Host: app.example.com\r\n"
		                     "Connection: Transfer-Encoding, Host\r\n"
		                     "Transfer-Encoding: chunked\r\n"
		                     "\r\n";
		CHECK(hw_http_parse_request((const uint8_t *)raw_te, strlen(raw_te), &req) > 0, "parse te conn");
		n = hw_upstream_format_request(&req, NULL, "203.0.113.1", "https", NULL, 0, 1, out, sizeof(out));
		CHECK(n > 0, "format te conn");
		CHECK(strstr(out, "Host: app.example.com\r\n") != NULL, "Host preserved on TE: %s", out);
		CHECK(strstr(out, "Transfer-Encoding: chunked\r\n") != NULL, "Transfer-Encoding preserved: %s", out);
	}

	mock_backend mb;
	CHECK(mock_backend_start(&mb) == 0, "start backend");
	hw_loop *loop = hw_loop_new();
	CHECK(loop != NULL, "loop");
	hw_upstream_pool pool;
	hw_upstream_pool_init(&pool, "secb");
	CHECK(hw_upstream_pool_add_backend(&pool, "127.0.0.1", mb.port, 1, 5, 10, 0) == 0, "add backend");
	hw_up_keepalive_pool ka;
	hw_up_keepalive_init(&ka, 4, 30000);

	// Part B: Upgrade request carrying Content-Length or Transfer-Encoding is rejected with 400.
	{
		const char *bad_upgrades[] = {
		    "GET /@vite/client HTTP/1.1\r\n"
		    "Host: dev.example.com\r\n"
		    "Upgrade: websocket\r\n"
		    "Connection: Upgrade\r\n"
		    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
		    "Sec-WebSocket-Version: 13\r\n"
		    "Content-Length: 4\r\n"
		    "\r\n",
		    "GET /@vite/client HTTP/1.1\r\n"
		    "Host: dev.example.com\r\n"
		    "Upgrade: websocket\r\n"
		    "Connection: Upgrade\r\n"
		    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
		    "Sec-WebSocket-Version: 13\r\n"
		    "Transfer-Encoding: chunked\r\n"
		    "\r\n",
		};
		for (size_t i = 0; i < 2; i++) {
			hw_http_request req;
			CHECK(hw_http_parse_request((const uint8_t *)bad_upgrades[i], strlen(bad_upgrades[i]), &req) > 0,
			      "parse bad upgrade");
			int sv[2];
			CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair");
			CHECK(hw_set_nonblock(sv[0]) == 0, "nonblock");
			done_state ds = {0, 0};
			hw_rproxy_opts opts;
			memset(&opts, 0, sizeof(opts));
			opts.loop = loop;
			opts.pool = &pool;
			opts.ka_pool = &ka;
			opts.client_fd = sv[0];
			opts.req = &req;
			opts.client_ip = "203.0.113.20";
			opts.on_done = on_rproxy_done;
			opts.ud = &ds;

			hw_rproxy *rp = hw_rproxy_start(&opts);
			CHECK(rp != NULL, "rproxy_start bad upgrade");
			drive_until_done(loop, &ds, 3000);
			CHECK_EQ(hw_rproxy_status_code(rp), 400);
			CHECK_EQ(ka.count, 0);
			hw_rproxy_free(rp);
			close(sv[0]);
			close(sv[1]);
		}
	}

	// Part C: Rejected WebSocket upgrade must NOT forward pipelined bytes and must NOT park upstream fd.
	{
		const char *raw_rej = "GET /ws-reject HTTP/1.1\r\n"
		                      "Host: dev.example.com\r\n"
		                      "Upgrade: websocket\r\n"
		                      "Connection: Upgrade\r\n"
		                      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
		                      "Sec-WebSocket-Version: 13\r\n"
		                      "\r\n";
		hw_http_request req;
		CHECK(hw_http_parse_request((const uint8_t *)raw_rej, strlen(raw_rej), &req) > 0, "parse ws reject");
		int sv[2];
		CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair");
		CHECK(hw_set_nonblock(sv[0]) == 0, "nonblock");
		const char *pipelined = "SMUGGLED_TUNNEL_BYTES";
		done_state ds = {0, 0};
		hw_rproxy_opts opts;
		memset(&opts, 0, sizeof(opts));
		opts.loop = loop;
		opts.pool = &pool;
		opts.ka_pool = &ka;
		opts.client_fd = sv[0];
		opts.req = &req;
		opts.initial_body = (const uint8_t *)pipelined;
		opts.initial_body_len = strlen(pipelined);
		opts.client_ip = "203.0.113.21";
		opts.on_done = on_rproxy_done;
		opts.ud = &ds;

		hw_rproxy *rp = hw_rproxy_start(&opts);
		CHECK(rp != NULL, "rproxy_start ws reject");
		drive_until_done(loop, &ds, 3000);
		CHECK_EQ(ds.status, 0);
		CHECK_EQ(hw_rproxy_status_code(rp), 403);
		CHECK_EQ(hw_rproxy_upgraded(rp), 0);
		CHECK_EQ(hw_rproxy_bytes_in(rp), 0);
		CHECK_EQ(ka.count, 0);

		char resp[512];
		ssize_t n = recv(sv[1], resp, sizeof(resp) - 1, 0);
		CHECK(n > 0, "recv 403");
		resp[n] = '\0';
		CHECK(strstr(resp, "HTTP/1.1 403 Forbidden") != NULL, "403 status: %s", resp);
		CHECK(strstr(resp, "\r\n\r\ndenied") != NULL, "403 body: %s", resp);

		hw_rproxy_free(rp);
		close(sv[0]);
		close(sv[1]);
	}

	// Part D: Extra trailing bytes past Content-Length or chunked terminator are NOT forwarded.
	{
		const char *extra_paths[] = {"/extra-cl-inline", "/extra-cl-split", "/extra-chunked"};
		for (size_t i = 0; i < 3; i++) {
			char raw[256];
			snprintf(raw, sizeof(raw), "GET %s HTTP/1.1\r\nHost: smug.example.com\r\n\r\n", extra_paths[i]);
			hw_http_request req;
			CHECK(hw_http_parse_request((const uint8_t *)raw, strlen(raw), &req) > 0, "parse extra req");
			int sv[2];
			CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair");
			CHECK(hw_set_nonblock(sv[0]) == 0, "nonblock");
			done_state ds = {0, 0};
			hw_rproxy_opts opts;
			memset(&opts, 0, sizeof(opts));
			opts.loop = loop;
			opts.pool = &pool;
			opts.ka_pool = &ka;
			opts.client_fd = sv[0];
			opts.req = &req;
			opts.client_ip = "203.0.113.22";
			opts.client_keepalive = 1;
			opts.on_done = on_rproxy_done;
			opts.ud = &ds;

			hw_rproxy *rp = hw_rproxy_start(&opts);
			CHECK(rp != NULL, "rproxy_start extra");
			drive_until_done(loop, &ds, 3000);
			CHECK_EQ(ds.status, 0);
			CHECK_EQ(hw_rproxy_status_code(rp), 200);
			CHECK_EQ(ka.count, 0);

			char resp[512];
			ssize_t n = recv(sv[1], resp, sizeof(resp) - 1, 0);
			CHECK(n > 0, "recv extra resp");
			resp[n] = '\0';
			CHECK(strstr(resp, "ABCD") != NULL, "framed body present: %s", resp);
			CHECK(strstr(resp, "EXTRA_SMUGGLED") == NULL, "trailing unframed bytes stripped: %s", resp);

			hw_rproxy_free(rp);
			close(sv[0]);
			close(sv[1]);
		}
	}

	hw_up_keepalive_drain(&ka);
	hw_loop_free(loop);
	mock_backend_stop(&mb);
}

// ---- Test 9: Keepalive liveness probe always runs even < 100 ms after parking ----------------

static void test_keepalive_liveness_always_checked(void) {
	hw_up_keepalive_pool ka;
	hw_up_keepalive_init(&ka, 4, 30000);

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons(12345);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

	int sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "liveness socketpair");
	CHECK(hw_set_nonblock(sv[0]) == 0, "liveness nonblock");
	CHECK_EQ(hw_up_keepalive_put(&ka, sv[0], (const struct sockaddr *)&addr, sizeof(addr)), 0);
	CHECK_EQ(ka.count, 1);

	// Close peer immediately (< 100 ms after park). Without the always-on probe,
	// hw_up_keepalive_get() skips poll() and hands back the dead fd.
	close(sv[1]);
	int got = hw_up_keepalive_get(&ka, (const struct sockaddr *)&addr, sizeof(addr));
	CHECK_EQ(got, -1);
	CHECK_EQ(ka.count, 0);

	hw_up_keepalive_drain(&ka);
}

// ---- Test 10: Backend Connection: close (401) is never parked in keepalive pool ---------------

static void test_backend_conn_close_not_parked(void) {
	mock_backend mb;
	CHECK(mock_backend_start(&mb) == 0, "start backend");
	hw_loop *loop = hw_loop_new();
	CHECK(loop != NULL, "loop");

	hw_upstream_pool pool;
	hw_upstream_pool_init(&pool, "close401");
	CHECK(hw_upstream_pool_add_backend(&pool, "127.0.0.1", mb.port, 1, 1, 10, 0) == 0, "add backend");
	CHECK_EQ(hw_upstream_backend_resolve(&pool.backends[0]), 0);

	hw_up_keepalive_pool ka;
	hw_up_keepalive_init(&ka, 4, 30000);

	const char *raw_req = "GET /close-401 HTTP/1.1\r\n"
	                      "Host: close401.example.com\r\n"
	                      "\r\n";
	hw_http_request req;
	CHECK(hw_http_parse_request((const uint8_t *)raw_req, strlen(raw_req), &req) > 0, "parse req");

	int sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "client socketpair");
	CHECK(hw_set_nonblock(sv[0]) == 0, "client nonblock");

	done_state ds = {0, 0};
	hw_rproxy_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.loop = loop;
	opts.pool = &pool;
	opts.ka_pool = &ka;
	opts.client_fd = sv[0];
	opts.req = &req;
	opts.client_ip = "203.0.113.88";
	opts.client_keepalive = 1;
	opts.on_done = on_rproxy_done;
	opts.ud = &ds;

	hw_rproxy *rp = hw_rproxy_start(&opts);
	CHECK(rp != NULL, "rproxy_start 401");
	drive_until_done(loop, &ds, 3000);
	CHECK_EQ(ds.status, 0);
	CHECK_EQ(hw_rproxy_status_code(rp), 401);
	CHECK_EQ(ka.count, 0);

	hw_rproxy_free(rp);
	close(sv[0]);
	close(sv[1]);
	hw_up_keepalive_drain(&ka);
	hw_loop_free(loop);
	mock_backend_stop(&mb);
}

// ---- Test 11: POST with body skips parked keepalive fd and is never parked --------------------

static void test_post_body_skips_keepalive_pool(void) {
	mock_backend mb;
	CHECK(mock_backend_start(&mb) == 0, "start backend");
	hw_loop *loop = hw_loop_new();
	CHECK(loop != NULL, "loop");

	hw_upstream_pool pool;
	hw_upstream_pool_init(&pool, "postka");
	CHECK(hw_upstream_pool_add_backend(&pool, "127.0.0.1", mb.port, 1, 1, 10, 0) == 0, "add backend");
	CHECK_EQ(hw_upstream_backend_resolve(&pool.backends[0]), 0);

	hw_up_keepalive_pool ka;
	hw_up_keepalive_init(&ka, 4, 30000);

	// Park a socket whose peer closes right after hw_rproxy_start().
	// Because POST with a body must not reuse a parked keepalive fd, it dials fresh and gets 200.
	int stale_sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, stale_sv) == 0, "stale socketpair");
	CHECK(hw_set_nonblock(stale_sv[0]) == 0, "stale nonblock");
	CHECK_EQ(hw_up_keepalive_put(&ka, stale_sv[0], (const struct sockaddr *)&pool.backends[0].addr,
	                             pool.backends[0].addr_len),
	         0);
	CHECK_EQ(ka.count, 1);

	const char *body = "{\"ok\":true}";
	char raw_req[256];
	int rlen = snprintf(raw_req, sizeof(raw_req),
	                    "POST /echo HTTP/1.1\r\n"
	                    "Host: postka.example.com\r\n"
	                    "Content-Length: %zu\r\n"
	                    "\r\n%s",
	                    strlen(body), body);
	CHECK(rlen > 0, "format post req");
	hw_http_request req;
	int hlen = hw_http_parse_request((const uint8_t *)raw_req, (size_t)rlen, &req);
	CHECK(hlen > 0, "parse post req");

	int sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "client socketpair");
	CHECK(hw_set_nonblock(sv[0]) == 0, "client nonblock");

	done_state ds = {0, 0};
	hw_rproxy_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.loop = loop;
	opts.pool = &pool;
	opts.ka_pool = &ka;
	opts.client_fd = sv[0];
	opts.req = &req;
	opts.initial_body = (const uint8_t *)raw_req + hlen;
	opts.initial_body_len = (size_t)(rlen - hlen);
	opts.client_ip = "203.0.113.99";
	opts.client_keepalive = 1;
	opts.on_done = on_rproxy_done;
	opts.ud = &ds;

	hw_rproxy *rp = hw_rproxy_start(&opts);
	CHECK(rp != NULL, "rproxy_start post");
	// The parked socket was NOT consumed by the POST request.
	CHECK_EQ(ka.count, 1);
	close(stale_sv[1]);

	drive_until_done(loop, &ds, 3000);
	CHECK_EQ(ds.status, 0);
	CHECK_EQ(hw_rproxy_status_code(rp), 200);
	CHECK_EQ(atomic_load(&mb.accepted_conns), 1);
	CHECK_EQ(atomic_load(&mb.requests_handled), 1);
	// The POST socket was not parked back either; only the untouched stale fd remains.
	CHECK_EQ(ka.count, 1);

	char resp[512];
	ssize_t n = recv(sv[1], resp, sizeof(resp) - 1, 0);
	CHECK(n > 0, "recv post resp");
	resp[n] = '\0';
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "200 on post: %s", resp);
	CHECK(strstr(resp, body) != NULL, "echo body on post: %s", resp);

	hw_rproxy_free(rp);
	close(sv[0]);
	close(sv[1]);
	hw_up_keepalive_drain(&ka);
	hw_loop_free(loop);
	mock_backend_stop(&mb);
}

typedef struct ws_drain_client_args {
	int fd;
	_Atomic int upgraded;
	_Atomic int sent_ping;
	_Atomic int close_code;
	char close_reason[64];
	int ok;
} ws_drain_client_args;

static void *ws_drain_client_thread(void *ud) {
	ws_drain_client_args *ca = ud;
	uint8_t buf[1024];
	size_t total = 0;
	size_t head_end = 0;
	if (recv_http_head(ca->fd, buf, sizeof(buf), &total, &head_end) != 0) return NULL;
	char head_str[1024];
	size_t copy = head_end < sizeof(head_str) - 1 ? head_end : sizeof(head_str) - 1;
	memcpy(head_str, buf, copy);
	head_str[copy] = '\0';
	if (!strstr(head_str, "HTTP/1.1 101 Switching Protocols")) return NULL;
	atomic_store(&ca->upgraded, 1);

	// Pause briefly so activity timestamp advances measurably when the frame flows.
	usleep(25000);
	const char *msg = "keepalive-tick";
	uint8_t mask[4] = {0x22, 0x33, 0x44, 0x55};
	uint8_t frame[128];
	size_t mlen = strlen(msg);
	size_t hlen = hw_ws_write_header(frame, 1, HW_WS_TEXT, mlen, mask);
	hw_ws_mask_copy(frame + hlen, (const uint8_t *)msg, mlen, mask, 0);
	size_t flen = hlen + mlen;
	if (send_all(ca->fd, frame, flen) != 0) return NULL;
	uint8_t echo[128];
	if (recv_exact(ca->fd, echo, flen) != 0) return NULL;
	if (memcmp(echo, frame, flen) != 0) return NULL;
	atomic_store(&ca->sent_ping, 1);

	// Wait for RFC 6455 close frame sent by hw_rproxy_ws_close.
	uint8_t hdr[2];
	if (recv_exact(ca->fd, hdr, 2) != 0) return NULL;
	if ((hdr[0] & 0x0f) != HW_WS_CLOSE) return NULL;
	size_t plen = hdr[1] & 0x7f;
	if (plen < 2 || plen > 66) return NULL;
	uint8_t payload[66];
	if (recv_exact(ca->fd, payload, plen) != 0) return NULL;
	int code = ((int)payload[0] << 8) | payload[1];
	atomic_store(&ca->close_code, code);
	size_t rlen = plen - 2;
	if (rlen >= sizeof(ca->close_reason)) rlen = sizeof(ca->close_reason) - 1;
	memcpy(ca->close_reason, payload + 2, rlen);
	ca->close_reason[rlen] = '\0';
	shutdown(ca->fd, SHUT_WR);
	ca->ok = 1;
	return NULL;
}

static void test_websocket_drain_activity_and_close(void) {
	mock_backend mb;
	CHECK(mock_backend_start(&mb) == 0, "start backend");

	hw_loop *loop = hw_loop_new();
	CHECK(loop != NULL, "loop");

	hw_upstream_pool pool;
	hw_upstream_pool_init(&pool, "ws-drain");
	CHECK(hw_upstream_pool_add_backend(&pool, "127.0.0.1", mb.port, 1, 1, 10, 0) == 0, "add backend");

	hw_up_keepalive_pool ka;
	hw_up_keepalive_init(&ka, 4, 30000);

	const char *raw_req = "GET /@vite/client HTTP/1.1\r\n"
	                      "Host: game.example.com\r\n"
	                      "Upgrade: websocket\r\n"
	                      "Connection: Upgrade\r\n"
	                      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
	                      "Sec-WebSocket-Version: 13\r\n"
	                      "Sec-WebSocket-Protocol: vite-hmr\r\n"
	                      "\r\n";
	hw_http_request req;
	CHECK(hw_http_parse_request((const uint8_t *)raw_req, strlen(raw_req), &req) > 0, "parse ws req");

	int sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair");
	CHECK(hw_set_nonblock(sv[0]) == 0, "nonblock");

	ws_drain_client_args ca;
	memset(&ca, 0, sizeof(ca));
	ca.fd = sv[1];
	pthread_t cth;
	CHECK(pthread_create(&cth, NULL, ws_drain_client_thread, &ca) == 0, "client thread");

	done_state ds = {0, 0};
	hw_rproxy_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.loop = loop;
	opts.pool = &pool;
	opts.ka_pool = &ka;
	opts.client_fd = sv[0];
	opts.req = &req;
	opts.client_ip = "192.0.2.100";
	opts.on_done = on_rproxy_done;
	opts.ud = &ds;

	hw_rproxy *rp = hw_rproxy_start(&opts);
	CHECK(rp != NULL, "rproxy_start");

	uint64_t t_upgrade = 0;
	uint64_t deadline = hw_now_ms() + 4000;
	while (!atomic_load(&ca.upgraded) && hw_now_ms() < deadline) {
		hw_loop_run_once(loop, 10);
	}
	CHECK_EQ(atomic_load(&ca.upgraded), 1);
	CHECK_EQ(hw_rproxy_upgraded(rp), 1);
	t_upgrade = hw_rproxy_last_activity_ms(rp);
	CHECK(t_upgrade > 0, "last_activity_ms populated on upgrade");

	while (!atomic_load(&ca.sent_ping) && hw_now_ms() < deadline) {
		hw_loop_run_once(loop, 10);
	}
	CHECK_EQ(atomic_load(&ca.sent_ping), 1);
	uint64_t t_active = hw_rproxy_last_activity_ms(rp);
	CHECK(t_active > t_upgrade, "last_activity_ms advances on active ws traffic (%llu > %llu)",
	      (unsigned long long)t_active, (unsigned long long)t_upgrade);

	// Graceful drain close handshake uses RFC 6455 1001 Going Away instead of 1012.
	CHECK_EQ(hw_rproxy_ws_close_sent(rp), 0);
	CHECK_EQ(hw_rproxy_ws_close(rp, 1001, "going away", 0), 1);
	CHECK_EQ(hw_rproxy_ws_close_sent(rp), 1);

	drive_until_done(loop, &ds, 4000);
	pthread_join(cth, NULL);
	CHECK_EQ(ca.ok, 1);
	CHECK_EQ(atomic_load(&ca.close_code), 1001);
	CHECK(strcmp(ca.close_reason, "going away") == 0, "close reason: %s", ca.close_reason);

	hw_rproxy_free(rp);
	close(sv[0]);
	close(sv[1]);
	hw_up_keepalive_drain(&ka);
	hw_loop_free(loop);
	mock_backend_stop(&mb);
}

int main(void) {
	RUN(test_http_get_and_keepalive);
	RUN(test_range_streaming);
	RUN(test_websocket_hmr_passthrough);
	RUN(test_failover_dead_to_healthy);
	RUN(test_post_body_and_limit);
	RUN(test_smuggling_and_hop_headers);
	RUN(test_stale_keepalive_single_backend);
	RUN(test_security_batch_b);
	RUN(test_keepalive_liveness_always_checked);
	RUN(test_backend_conn_close_not_parked);
	RUN(test_post_body_skips_keepalive_pool);
	RUN(test_websocket_drain_activity_and_close);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
