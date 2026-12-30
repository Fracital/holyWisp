#include "holywisp/smap.h"

#include "server/asset_cache.h"
#include "server/dos_shield.h"
#include "server/edge_dispatch.h"
#include "server/tls_edge_bridge.h"
#include "server/tls_tcp.h"
#include "test.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

static void test_asset_cache_l1_and_l2(void) {
	hw_asset_cache *c = hw_asset_cache_new(8192, 5000);
	CHECK(c != NULL, "cache new");

	// Query-string normalization strips junk cache-busting params (?rand=123).
	char k1[512], k2[512];
	CHECK(hw_asset_normalize_key("fracital", "/_astro/app.js?rand=123", "br", k1, sizeof(k1)) > 0, "norm k1");
	CHECK(hw_asset_normalize_key("fracital", "/_astro/app.js?cb=99999", "br", k2, sizeof(k2)) > 0, "norm k2");
	CHECK_STR(k1, k2);
	CHECK_STR(k1, "fracital:/_astro/app.js:br");

	const uint8_t payload[] = "BROTLI_HOT_BUNDLE";
	CHECK_EQ(hw_asset_cache_put(c, k1, payload, sizeof(payload) - 1, "W/\"11-22\"", "application/javascript", "br",
	                            "public, max-age=31536000, immutable", 1000, 10000),
	         0);

	hw_asset_entry *e = hw_asset_cache_get(c, k2, 11000);
	CHECK(e != NULL, "L1 cache hit");
	CHECK_EQ(e->len, sizeof(payload) - 1);
	CHECK(memcmp(e->data, payload, e->len) == 0, "payload intact");
	CHECK_STR(e->content_encoding, "br");
	hw_asset_entry_unref(e);

	// Expired entry misses.
	CHECK(hw_asset_cache_get(c, k2, 16000) == NULL, "expired entry misses");

	// Entries > bytes_max/4 are skipped (2049 > 2048).
	uint8_t big[2049];
	memset(big, 'A', sizeof(big));
	CHECK_EQ(hw_asset_cache_put(c, "fracital:/big.wasm:raw", big, sizeof(big), "W/\"1\"", "application/wasm", "",
	                            "public", 1000, 20000),
	         1);

	// LRU eviction under memory cap (8192 bytes max, ~1900 bytes each with metadata).
	uint8_t chunk[1000];
	memset(chunk, 'X', sizeof(chunk));
	for (int i = 0; i < 6; i++) {
		char key[64];
		snprintf(key, sizeof(key), "site:/f%d.js:raw", i);
		CHECK_EQ(hw_asset_cache_put(c, key, chunk, sizeof(chunk), "W/\"1\"", "text/plain", "", "public", 1, 30000), 0);
	}
	CHECK(c->bytes_used <= 8192, "bytes_used capped");
	CHECK(atomic_load(&c->evictions) >= 2, "evictions occurred");

	// Site purge clears all entries for that site.
	hw_asset_cache_purge_site(c, "site");
	CHECK_EQ(c->bytes_used, 0);

	// L2 SHA-256 prebake cache key determinism & rotation.
	char h1[65], h2[65], h3[65];
	hw_prebake_cache_key("tree1", "cfg1", "estrogen-1.0", HW_OBF_ROTATE_MANUAL, NULL, h1);
	hw_prebake_cache_key("tree1", "cfg1", "estrogen-1.0", HW_OBF_ROTATE_MANUAL, NULL, h2);
	hw_prebake_cache_key("tree1", "cfg1", "estrogen-1.0", HW_OBF_ROTATE_ON_DEPLOY, "deploy-42", h3);
	CHECK_EQ(strlen(h1), 64);
	CHECK_STR(h1, h2);
	CHECK(strcmp(h1, h3) != 0, "deploy rotation changes key");

	hw_asset_cache_free(c);
}

static void test_dos_shield(void) {
	hw_dos_config cfg;
	hw_dos_config_defaults(&cfg);
	cfg.req_per_ip_per_sec = 3;
	cfg.req_per_subnet_per_sec = 5;
	cfg.h2_max_rst_per_sec = 2;
	cfg.h2_max_ctrl_frames_per_sec = 3;
	hw_dos_shield *d = hw_dos_shield_new(&cfg);
	CHECK(d != NULL, "dos_shield new");

	// Subnet collapsing (IPv4, IPv4-mapped IPv6, native IPv6 /48).
	char sub[64];
	CHECK_EQ(hw_subnet_key("203.0.113.42", sub), 0);
	CHECK_STR(sub, "203.0.113.0/24");
	CHECK_EQ(hw_subnet_key("::ffff:203.0.113.99", sub), 0);
	CHECK_STR(sub, "203.0.113.0/24");
	CHECK_EQ(hw_subnet_key("2001:db8:abcd:1234::1", sub), 0);
	CHECK_STR(sub, "2001:0db8:abcd::/48");

	// Per-IP rate limit (3/sec).
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.1", 1000), 1);
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.1", 1000), 1);
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.1", 1000), 1);
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.1", 1000), 0);

	// Per-/24 subnet rate limit (2 more from sibling IP -> 5 total, 6th blocked).
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.2", 1000), 1);
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.2", 1000), 1);
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.2", 1000), 0);

	// Fast-path distributed ban (IP and /24 subnet) + expiry sweep.
	hw_dos_ban_add(d, "203.0.113.0/24", 5000, 1000);
	CHECK_EQ(hw_dos_is_banned(d, "203.0.113.77", 2000), 1);
	CHECK_EQ(hw_dos_is_banned(d, "::ffff:203.0.113.88", 2000), 1);
	CHECK_EQ(hw_dos_is_banned(d, "203.0.113.77", 7000), 0);
	hw_dos_ban_sweep(d, 7000);

	// HTTP/2 Rapid Reset (CVE-2023-44487) and control-frame flood detection.
	hw_h2_guard g = {0};
	CHECK_EQ(hw_dos_h2_on_rst(d, &g, 10000), HW_H2_OK);
	CHECK_EQ(hw_dos_h2_on_rst(d, &g, 10000), HW_H2_OK);
	CHECK_EQ(hw_dos_h2_on_rst(d, &g, 10000), HW_H2_FLOOD_RST);
	// Next second resets window.
	CHECK_EQ(hw_dos_h2_on_rst(d, &g, 11000), HW_H2_OK);

	// Slow-POST throughput floor & QUIC 3x anti-amplification.
	CHECK_EQ(hw_dos_body_rate_ok(d, 500, 5000), 0);
	CHECK_EQ(hw_dos_body_rate_ok(d, 6000, 5000), 1);
	CHECK_EQ(hw_quic_amp_allowed(0, 1200, 2400, 1200), 1);
	CHECK_EQ(hw_quic_amp_allowed(0, 1200, 2400, 1201), 0);
	CHECK_EQ(hw_quic_amp_allowed(1, 1200, 2400, 9999), 1);

	hw_dos_shield_free(d);
}

static void test_keyed_siphash_bytes(void) {
	uint64_t h1 = hw_hash_bytes("203.0.113.42", 12);
	uint64_t h2 = hw_hash_bytes("203.0.113.42", 12);
	uint64_t h3 = hw_hash_bytes("203.0.113.43", 12);
	uint64_t he = hw_hash_bytes("", 0);
	CHECK_EQ(h1, h2);
	CHECK(h1 != h3, "distinct inputs hash differently");
	CHECK(he != h1, "empty input hashes differently");
}

#if defined(__linux__) && defined(HW_HAVE_OPENSSL)
typedef struct mock_backend {
	int listen_fd;
	uint16_t port;
	pthread_t thr;
	char req_buf[4096];
	size_t req_len;
	const char *reply;
} mock_backend;

static void *mock_backend_thr(void *arg) {
	mock_backend *mb = (mock_backend *)arg;
	struct pollfd pfd = {.fd = mb->listen_fd, .events = POLLIN};
	if (poll(&pfd, 1, 3000) <= 0) return NULL;
	int cfd = accept(mb->listen_fd, NULL, NULL);
	if (cfd < 0) return NULL;
	struct pollfd cpfd = {.fd = cfd, .events = POLLIN};
	while (mb->req_len < sizeof(mb->req_buf) - 1) {
		if (poll(&cpfd, 1, 1000) <= 0) break;
		ssize_t n = recv(cfd, mb->req_buf + mb->req_len, sizeof(mb->req_buf) - 1 - mb->req_len, 0);
		if (n <= 0) break;
		mb->req_len += (size_t)n;
		mb->req_buf[mb->req_len] = '\0';
		if (strstr(mb->req_buf, "\r\n\r\n")) break;
	}
	const char *rep = mb->reply ? mb->reply : "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nOK";
	(void)send(cfd, rep, strlen(rep), MSG_NOSIGNAL);
	close(cfd);
	return NULL;
}

static void mock_backend_start(mock_backend *mb, const char *reply) {
	memset(mb, 0, sizeof(*mb));
	mb->reply = reply;
	mb->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(mb->listen_fd >= 0, "backend socket");
	int one = 1;
	setsockopt(mb->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK_EQ(bind(mb->listen_fd, (struct sockaddr *)&sin, sizeof(sin)), 0);
	CHECK_EQ(listen(mb->listen_fd, 4), 0);
	socklen_t sl = sizeof(sin);
	CHECK_EQ(getsockname(mb->listen_fd, (struct sockaddr *)&sin, &sl), 0);
	mb->port = ntohs(sin.sin_port);
	CHECK_EQ(pthread_create(&mb->thr, NULL, mock_backend_thr, mb), 0);
}

static void mock_backend_stop(mock_backend *mb) {
	pthread_join(mb->thr, NULL);
	close(mb->listen_fd);
}

static int tcp_connect_loopback(uint16_t port) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = htons(port);
	if (connect(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static size_t tcp_read_all(int fd, char *buf, size_t cap) {
	size_t off = 0;
	struct pollfd pfd = {.fd = fd, .events = POLLIN};
	while (off + 1 < cap) {
		if (poll(&pfd, 1, 2000) <= 0) break;
		ssize_t n = recv(fd, buf + off, cap - 1 - off, 0);
		if (n <= 0) break;
		off += (size_t)n;
	}
	buf[off] = '\0';
	return off;
}

static void test_tls_edge_bridge_http80_hardening(void) {
	mock_backend mb;
	mock_backend_start(&mb, NULL);

	hw_edge_dispatcher disp;
	hw_edge_dispatcher_init(&disp);

	hw_tls_edge_bridge_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	snprintf(cfg.bind_host, sizeof(cfg.bind_host), "127.0.0.1");
	cfg.http_port = 0;
	// Bind an ephemeral HTTP :80 listener by picking a free port first.
	int probe = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(probe >= 0, "probe socket");
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK_EQ(bind(probe, (struct sockaddr *)&sin, sizeof(sin)), 0);
	socklen_t sl = sizeof(sin);
	CHECK_EQ(getsockname(probe, (struct sockaddr *)&sin, &sl), 0);
	uint16_t http_port = ntohs(sin.sin_port);
	close(probe);

	cfg.http_port = http_port;
	cfg.backend_port = mb.port;
	cfg.disp = &disp;

	hw_tls_edge_bridge *b = hw_tls_edge_bridge_start(&cfg);
	CHECK(b != NULL, "bridge start");

	// 1. Open-redirect URI (//evil.com) -> static 400 Bad Request with nosniff.
	int fd = tcp_connect_loopback(http_port);
	CHECK(fd >= 0, "connect http80");
	const char bad_redir[] = "GET //evil.com HTTP/1.1\r\nHost: wisp.baby\r\n\r\n";
	CHECK_EQ(send(fd, bad_redir, sizeof(bad_redir) - 1, MSG_NOSIGNAL), (ssize_t)(sizeof(bad_redir) - 1));
	char resp[1024];
	tcp_read_all(fd, resp, sizeof(resp));
	close(fd);
	CHECK(strstr(resp, "HTTP/1.1 400 Bad Request\r\n") == resp, "open redirect yields 400");
	CHECK(strstr(resp, "X-Content-Type-Options: nosniff\r\n") != NULL, "400 has nosniff");
	CHECK(strstr(resp, "evil.com") == NULL, "400 does not echo raw input");

	// 2. Bare LF in request line -> static 400 Bad Request.
	fd = tcp_connect_loopback(http_port);
	CHECK(fd >= 0, "connect http80 bare lf");
	const char bare_lf[] = "GET /ok HTTP/1.1\nHost: wisp.baby\r\n\r\n";
	CHECK_EQ(send(fd, bare_lf, sizeof(bare_lf) - 1, MSG_NOSIGNAL), (ssize_t)(sizeof(bare_lf) - 1));
	tcp_read_all(fd, resp, sizeof(resp));
	close(fd);
	CHECK(strstr(resp, "HTTP/1.1 400 Bad Request\r\n") == resp, "bare LF yields 400");

	// 3. Non-loopback peer (127.0.0.2, not in self_ips) -> 403 Forbidden without hitting backend.
	fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0, "socket 127.0.0.2");
	struct sockaddr_in bind_addr;
	memset(&bind_addr, 0, sizeof(bind_addr));
	bind_addr.sin_family = AF_INET;
	CHECK_EQ(inet_pton(AF_INET, "127.0.0.2", &bind_addr.sin_addr), 1);
	if (bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) == 0) {
		struct sockaddr_in dst;
		memset(&dst, 0, sizeof(dst));
		dst.sin_family = AF_INET;
		dst.sin_port = htons(http_port);
		dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		CHECK_EQ(connect(fd, (struct sockaddr *)&dst, sizeof(dst)), 0);
		const char ext_req[] = "GET /speedtest/range/0-1 HTTP/1.1\r\nHost: wisp.baby\r\n\r\n";
		CHECK_EQ(send(fd, ext_req, sizeof(ext_req) - 1, MSG_NOSIGNAL), (ssize_t)(sizeof(ext_req) - 1));
		tcp_read_all(fd, resp, sizeof(resp));
		CHECK(strstr(resp, "HTTP/1.1 403 Forbidden\r\n") == resp, "external /speedtest/ yields 403");
		CHECK(strstr(resp, "X-Content-Type-Options: nosniff\r\n") != NULL, "403 has nosniff");
	}
	close(fd);

	// 4. /speedtest/ from 127.0.0.1 strips client-supplied X-Real-IP and injects peer IP (127.0.0.1).
	fd = tcp_connect_loopback(http_port);
	CHECK(fd >= 0, "connect http80 speedtest");
	const char st_req[] = "GET /speedtest/range/1 HTTP/1.1\r\n"
	                      "Host: 1.2.3.4\r\n"
	                      "X-Real-IP: 9.9.9.9\r\n"
	                      "\r\n";
	CHECK_EQ(send(fd, st_req, sizeof(st_req) - 1, MSG_NOSIGNAL), (ssize_t)(sizeof(st_req) - 1));
	tcp_read_all(fd, resp, sizeof(resp));
	close(fd);
	CHECK(strstr(resp, "HTTP/1.1 200 OK\r\n") == resp, "speedtest bridged");

	mock_backend_stop(&mb);
	CHECK(strstr(mb.req_buf, "X-Real-IP: 9.9.9.9") == NULL, "spoofed X-Real-IP stripped");
	CHECK(strstr(mb.req_buf, "X-Real-IP: 127.0.0.1\r\n") != NULL, "peer X-Real-IP injected");
	CHECK(strstr(mb.req_buf, "Host: wisp.baby\r\n") != NULL, "Host rewritten to wisp.baby");

	hw_tls_edge_bridge_stop(b);

	// 5. Configured self_ips allows 127.0.0.2 to reach :80 /speedtest/.
	mock_backend mb2;
	mock_backend_start(&mb2, NULL);
	memset(&cfg, 0, sizeof(cfg));
	snprintf(cfg.bind_host, sizeof(cfg.bind_host), "127.0.0.1");
	probe = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(probe >= 0, "probe socket 2");
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK_EQ(bind(probe, (struct sockaddr *)&sin, sizeof(sin)), 0);
	sl = sizeof(sin);
	CHECK_EQ(getsockname(probe, (struct sockaddr *)&sin, &sl), 0);
	http_port = ntohs(sin.sin_port);
	close(probe);
	cfg.http_port = http_port;
	cfg.backend_port = mb2.port;
	cfg.disp = &disp;
	snprintf(cfg.self_ips[0], sizeof(cfg.self_ips[0]), "127.0.0.2");
	cfg.self_ip_count = 1;
	b = hw_tls_edge_bridge_start(&cfg);
	CHECK(b != NULL, "bridge start 2");
	fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0, "socket 127.0.0.2 allowed");
	if (bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) == 0) {
		struct sockaddr_in dst;
		memset(&dst, 0, sizeof(dst));
		dst.sin_family = AF_INET;
		dst.sin_port = htons(http_port);
		dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		CHECK_EQ(connect(fd, (struct sockaddr *)&dst, sizeof(dst)), 0);
		const char st_self[] = "GET /speedtest/range/1 HTTP/1.1\r\nHost: wisp.baby\r\n\r\n";
		CHECK_EQ(send(fd, st_self, sizeof(st_self) - 1, MSG_NOSIGNAL), (ssize_t)(sizeof(st_self) - 1));
		tcp_read_all(fd, resp, sizeof(resp));
		CHECK(strstr(resp, "HTTP/1.1 200 OK\r\n") == resp, "self-ip /speedtest/ yields 200");
	}
	close(fd);
	mock_backend_stop(&mb2);
	hw_tls_edge_bridge_stop(b);
}
#endif

int main(void) {
	RUN(test_asset_cache_l1_and_l2);
	RUN(test_dos_shield);
	RUN(test_keyed_siphash_bytes);
#if defined(__linux__) && defined(HW_HAVE_OPENSSL)
	RUN(test_tls_edge_bridge_http80_hardening);
#endif
	return 0;
}
