/*
 * tests/test_warp_socks5.c - Integration & ABI test for libhw_warp_socks5.so.
 *
 * Loads libhw_warp_socks5.so through hw_app_registry_load_so() with ephemeral
 * loopback ports and WARP_SOCKS5_SKIP_MARK=1, starts a local TCP echo server,
 * verifies:
 *   - ABI v1 symbol loading, health JSON, and HTTP /_warp_socks5/health endpoint.
 *   - SOCKS5 NO AUTH (0x05 0x00) + CONNECT (0x01) for IPv4 (atyp=1) and
 *     domain (atyp=3, "localhost") with full bidirectional echo + half-close.
 *   - Unsupported command (BIND 0x02) -> reply 0x07.
 *   - Unsupported address type (0x09) -> reply 0x08.
 *   - Clean shutdown/teardown with no hanging threads.
 */
#include "holywisp/app.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#define CHECK(expr)                                                         \
	do {                                                                    \
		if (!(expr)) {                                                      \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
			exit(1);                                                        \
		}                                                                   \
	} while (0)

typedef struct echo_srv {
	int listen_fd;
	uint16_t port;
	pthread_t thread;
	volatile int stop;
} echo_srv;

static void *echo_main(void *arg) {
	echo_srv *s = (echo_srv *)arg;
	while (!s->stop) {
		int cfd = accept(s->listen_fd, NULL, NULL);
		if (cfd < 0) break;
		uint8_t buf[4096];
		for (;;) {
			ssize_t n = recv(cfd, buf, sizeof(buf), 0);
			if (n <= 0) break;
			size_t off = 0;
			while (off < (size_t)n) {
				ssize_t w = send(cfd, buf + off, (size_t)n - off, 0);
				if (w <= 0) break;
				off += (size_t)w;
			}
		}
		close(cfd);
	}
	return NULL;
}

static void echo_start(echo_srv *s) {
	memset(s, 0, sizeof(*s));
	s->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(s->listen_fd >= 0);
	int one = 1;
	setsockopt(s->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = 0;
	CHECK(bind(s->listen_fd, (struct sockaddr *)&sin, sizeof(sin)) == 0);
	CHECK(listen(s->listen_fd, 8) == 0);
	socklen_t len = sizeof(sin);
	CHECK(getsockname(s->listen_fd, (struct sockaddr *)&sin, &len) == 0);
	s->port = ntohs(sin.sin_port);
	CHECK(pthread_create(&s->thread, NULL, echo_main, s) == 0);
}

static void echo_stop(echo_srv *s) {
	s->stop = 1;
	shutdown(s->listen_fd, SHUT_RDWR);
	close(s->listen_fd);
	pthread_join(s->thread, NULL);
}

static int connect_loopback(uint16_t port) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0);
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = htons(port);
	CHECK(connect(fd, (struct sockaddr *)&sin, sizeof(sin)) == 0);
	return fd;
}

static void recv_exact(int fd, uint8_t *buf, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t n = recv(fd, buf + off, len - off, 0);
		CHECK(n > 0);
		off += (size_t)n;
	}
}

static uint16_t parse_first_port(const char *json) {
	const char *p = strstr(json, "\"ports\":[");
	CHECK(p != NULL);
	p += strlen("\"ports\":[");
	unsigned port = 0;
	CHECK(sscanf(p, "%u", &port) == 1);
	CHECK(port > 0 && port <= 65535);
	return (uint16_t)port;
}

static void socks5_echo_roundtrip(uint16_t socks_port, int atyp, const char *domain, uint16_t echo_port,
                                  const char *payload) {
	int fd = connect_loopback(socks_port);

	/* Greeting: VER=5, NMETHODS=1, NO AUTH=0 */
	uint8_t greet[3] = {0x05, 0x01, 0x00};
	CHECK(send(fd, greet, sizeof(greet), 0) == (ssize_t)sizeof(greet));
	uint8_t gresp[2];
	recv_exact(fd, gresp, 2);
	CHECK(gresp[0] == 0x05 && gresp[1] == 0x00);

	/* CONNECT request */
	uint8_t req[300];
	size_t rlen = 0;
	req[rlen++] = 0x05;
	req[rlen++] = 0x01;
	req[rlen++] = 0x00;
	req[rlen++] = (uint8_t)atyp;
	if (atyp == 1) {
		req[rlen++] = 127;
		req[rlen++] = 0;
		req[rlen++] = 0;
		req[rlen++] = 1;
	} else if (atyp == 3) {
		size_t dlen = strlen(domain);
		req[rlen++] = (uint8_t)dlen;
		memcpy(req + rlen, domain, dlen);
		rlen += dlen;
	} else {
		CHECK(0);
	}
	req[rlen++] = (uint8_t)(echo_port >> 8);
	req[rlen++] = (uint8_t)(echo_port & 0xff);
	CHECK(send(fd, req, rlen, 0) == (ssize_t)rlen);

	uint8_t rep[10];
	recv_exact(fd, rep, 10);
	CHECK(rep[0] == 0x05 && rep[1] == 0x00);

	/* Bidirectional echo */
	size_t plen = strlen(payload);
	CHECK(send(fd, payload, plen, 0) == (ssize_t)plen);
	CHECK(shutdown(fd, SHUT_WR) == 0);

	uint8_t back[256];
	recv_exact(fd, back, plen);
	CHECK(memcmp(back, payload, plen) == 0);

	/* Expect clean EOF after half-close */
	uint8_t extra = 0;
	CHECK(recv(fd, &extra, 1, 0) == 0);
	close(fd);
}

int main(void) {
#ifndef HW_WARP_SOCKS5_SO_DIR
#error "HW_WARP_SOCKS5_SO_DIR must be defined"
#endif
	CHECK(setenv("WARP_SOCKS5_BASE_PORT", "0", 1) == 0);
	CHECK(setenv("WARP_SOCKS5_COUNT", "3", 1) == 0);
	CHECK(setenv("WARP_SOCKS5_SKIP_MARK", "1", 1) == 0);

	echo_srv echo;
	echo_start(&echo);

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL);
	char err[256] = "";
	int rc = hw_app_registry_load_so(reg, HW_WARP_SOCKS5_SO_DIR, "warp_socks5", NULL, err, sizeof(err));
	if (rc != 0) fprintf(stderr, "load_so failed: %s\n", err);
	CHECK(rc == 0);
	CHECK(hw_app_registry_count(reg) == 1);

	/* Health JSON */
	char hjson[1024];
	int hn = hw_app_registry_health_json(reg, hjson, sizeof(hjson));
	CHECK(hn > 0);
	CHECK(strstr(hjson, "\"name\":\"warp_socks5\"") != NULL);
	CHECK(strstr(hjson, "\"health_status\":\"healthy\"") != NULL);
	CHECK(strstr(hjson, "listeners=3") != NULL);
	CHECK(strstr(hjson, "mark0=0x7703") != NULL);

	/* HTTP health endpoint */
	hw_app_http_req hreq;
	memset(&hreq, 0, sizeof(hreq));
	hreq.method = "GET";
	hreq.path = "/_warp_socks5/health";
	hw_app_http_resp hresp;
	hw_app_http_resp_init(&hresp);
	CHECK(hw_app_registry_dispatch_http(reg, &hreq, &hresp) == 1);
	CHECK(hresp.status == 200);
	CHECK(hresp.body != NULL);
	CHECK(strstr((const char *)hresp.body, "\"count\":3") != NULL);
	CHECK(strstr((const char *)hresp.body, "\"0x7703\",\"0x7704\",\"0x7705\"") != NULL);
	uint16_t socks_port = parse_first_port((const char *)hresp.body);
	hw_app_http_resp_free(&hresp);

	/* IPv4 CONNECT + bidirectional relay */
	socks5_echo_roundtrip(socks_port, 1, NULL, echo.port, "hello-warp-socks5-ipv4");

	/* Domain CONNECT + bidirectional relay */
	socks5_echo_roundtrip(socks_port, 3, "localhost", echo.port, "hello-warp-socks5-domain");

	/* Unsupported command (BIND = 0x02) -> 0x07 */
	{
		int fd = connect_loopback(socks_port);
		uint8_t greet[3] = {0x05, 0x01, 0x00};
		CHECK(send(fd, greet, 3, 0) == 3);
		uint8_t gresp[2];
		recv_exact(fd, gresp, 2);
		CHECK(gresp[0] == 0x05 && gresp[1] == 0x00);
		uint8_t req[10] = {0x05, 0x02, 0x00, 0x01, 127, 0, 0, 1, 0, 80};
		CHECK(send(fd, req, 10, 0) == 10);
		uint8_t rep[10];
		recv_exact(fd, rep, 10);
		CHECK(rep[0] == 0x05 && rep[1] == 0x07);
		close(fd);
	}

	/* Unsupported ATYP (0x09) -> 0x08 */
	{
		int fd = connect_loopback(socks_port);
		uint8_t greet[3] = {0x05, 0x01, 0x00};
		CHECK(send(fd, greet, 3, 0) == 3);
		uint8_t gresp[2];
		recv_exact(fd, gresp, 2);
		CHECK(gresp[0] == 0x05 && gresp[1] == 0x00);
		uint8_t req[4] = {0x05, 0x01, 0x00, 0x09};
		CHECK(send(fd, req, 4, 0) == 4);
		uint8_t rep[10];
		recv_exact(fd, rep, 10);
		CHECK(rep[0] == 0x05 && rep[1] == 0x08);
		close(fd);
	}

	/* Clean shutdown */
	hw_app_registry_free(reg);
	echo_stop(&echo);

	printf("test_warp_socks5: ok\n");
	return 0;
}
