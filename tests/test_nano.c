/*
 * tests/test_nano.c - end-to-end verification for the freestanding
 * holywisp-nano static x86-64 ELF binary.
 */
#define _POSIX_C_SOURCE 200809L

#include "test.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef NANO_BIN_PATH
#define NANO_BIN_PATH "./holywisp-nano"
#endif

static uint16_t pick_free_port(void) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0, "socket: %s", strerror(errno));
	struct sockaddr_in a;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	a.sin_port = 0;
	CHECK(bind(fd, (struct sockaddr *)&a, sizeof(a)) == 0, "bind: %s", strerror(errno));
	socklen_t alen = sizeof(a);
	CHECK(getsockname(fd, (struct sockaddr *)&a, &alen) == 0, "getsockname: %s", strerror(errno));
	uint16_t port = ntohs(a.sin_port);
	close(fd);
	return port;
}

static int tcp_connect_loopback(uint16_t port) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	struct sockaddr_in a;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	a.sin_port = htons(port);
	if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static void write_all(int fd, const uint8_t *buf, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, buf + off, len - off);
		if (n < 0 && errno == EINTR) continue;
		CHECK(n > 0, "write failed: %s", strerror(errno));
		off += (size_t)n;
	}
}

static void read_exact(int fd, uint8_t *buf, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t n = read(fd, buf + off, len - off);
		if (n < 0 && errno == EINTR) continue;
		CHECK(n > 0, "read failed: %zd (%s)", n, strerror(errno));
		off += (size_t)n;
	}
}

static void ws_send_masked(int fd, uint8_t opcode, const uint8_t *payload, size_t len) {
	uint8_t hdr[14];
	size_t hlen = 2;
	hdr[0] = (uint8_t)(0x80U | (opcode & 0x0fU));
	if (len < 126) {
		hdr[1] = (uint8_t)(0x80U | len);
	} else if (len <= 65535) {
		hdr[1] = (uint8_t)(0x80U | 126);
		hdr[2] = (uint8_t)((len >> 8) & 0xffU);
		hdr[3] = (uint8_t)(len & 0xffU);
		hlen = 4;
	} else {
		hdr[1] = (uint8_t)(0x80U | 127);
		for (int i = 0; i < 8; i++) hdr[9 - i] = (uint8_t)((len >> (i * 8)) & 0xffU);
		hlen = 10;
	}
	uint8_t mask[4] = {0x37, 0xfa, 0x21, 0x3d};
	memcpy(hdr + hlen, mask, 4);
	hlen += 4;
	write_all(fd, hdr, hlen);
	if (len > 0) {
		uint8_t *masked = malloc(len);
		CHECK(masked != NULL, "malloc failed");
		for (size_t i = 0; i < len; i++) masked[i] = (uint8_t)(payload[i] ^ mask[i & 3U]);
		write_all(fd, masked, len);
		free(masked);
	}
}

static size_t ws_recv_frame(int fd, uint8_t *opcode_out, uint8_t *buf, size_t cap) {
	uint8_t h[2];
	read_exact(fd, h, 2);
	CHECK((h[0] & 0x80U) != 0, "expected FIN=1");
	CHECK((h[1] & 0x80U) == 0, "server frame must not be masked");
	*opcode_out = (uint8_t)(h[0] & 0x0fU);
	size_t len = (size_t)(h[1] & 0x7fU);
	if (len == 126) {
		uint8_t ext[2];
		read_exact(fd, ext, 2);
		len = ((size_t)ext[0] << 8) | ext[1];
	} else if (len == 127) {
		uint8_t ext[8];
		read_exact(fd, ext, 8);
		len = 0;
		for (int i = 0; i < 8; i++) len = (len << 8) | ext[i];
	}
	CHECK(len <= cap, "frame len %zu > cap %zu", len, cap);
	if (len > 0) read_exact(fd, buf, len);
	return len;
}

struct echo_ctx {
	int lfd;
};

static void *echo_server_thread(void *arg) {
	struct echo_ctx *ctx = arg;
	int cfd = accept(ctx->lfd, NULL, NULL);
	if (cfd < 0) return NULL;
	uint8_t buf[4096];
	for (;;) {
		ssize_t n = read(cfd, buf, sizeof(buf));
		if (n <= 0) break;
		size_t off = 0;
		while (off < (size_t)n) {
			ssize_t w = write(cfd, buf + off, (size_t)n - off);
			if (w <= 0) break;
			off += (size_t)w;
		}
	}
	close(cfd);
	return NULL;
}

static long read_vmrss_kb(pid_t pid) {
	char path[64];
	snprintf(path, sizeof(path), "/proc/%ld/status", (long)pid);
	FILE *f = fopen(path, "r");
	CHECK(f != NULL, "fopen %s: %s", path, strerror(errno));
	char line[256];
	long kb = -1;
	while (fgets(line, sizeof(line), f)) {
		if (strncmp(line, "VmRSS:", 6) == 0) {
			kb = strtol(line + 6, NULL, 10);
			break;
		}
	}
	fclose(f);
	return kb;
}

static void *burst_server_thread(void *arg) {
	struct echo_ctx *ctx = arg;
	int cfd = accept(ctx->lfd, NULL, NULL);
	if (cfd < 0) return NULL;
	const size_t total = 131072;
	uint8_t *buf = malloc(total);
	if (buf) {
		for (size_t i = 0; i < total; i++) buf[i] = (uint8_t)((i * 73U + 19U) & 0xffU);
		size_t off = 0;
		while (off < total) {
			ssize_t w = write(cfd, buf + off, total - off);
			if (w <= 0) break;
			off += (size_t)w;
		}
		free(buf);
	}
	close(cfd);
	return NULL;
}

static void check_static_binary(const char *bin_path) {
	struct stat st;
	CHECK(stat(bin_path, &st) == 0, "stat %s: %s", bin_path, strerror(errno));
	CHECK(st.st_size > 0 && st.st_size < 16384, "binary size %lld not in (0, 16384)", (long long)st.st_size);

	char cmd[512];
	snprintf(cmd, sizeof(cmd), "ldd '%s' 2>&1", bin_path);
	FILE *p = popen(cmd, "r");
	CHECK(p != NULL, "popen ldd failed");
	char out[256];
	memset(out, 0, sizeof(out));
	size_t n = fread(out, 1, sizeof(out) - 1, p);
	(void)n;
	pclose(p);
	CHECK(strstr(out, "not a dynamic executable") != NULL || strstr(out, "statically linked") != NULL,
	      "unexpected ldd output: %s", out);
	printf("binary_bytes=%lld ldd=%s", (long long)st.st_size, out);
	if (n > 0 && out[n - 1] != '\n') putchar('\n');
}

static double elapsed_ms(struct timespec a, struct timespec b) {
	return (double)(b.tv_sec - a.tv_sec) * 1000.0 + (double)(b.tv_nsec - a.tv_nsec) / 1e6;
}

static void test_nano_e2e(void) {
	const char *bin_path = getenv("NANO_BIN");
	if (!bin_path || !*bin_path) bin_path = NANO_BIN_PATH;

	check_static_binary(bin_path);

	uint16_t nano_port = pick_free_port();
	char port_str[16];
	snprintf(port_str, sizeof(port_str), "%u", nano_port);

	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	pid_t pid = fork();
	CHECK(pid >= 0, "fork: %s", strerror(errno));
	if (pid == 0) {
		execl(bin_path, bin_path, "--bind", "127.0.0.1", "--port", port_str, (char *)NULL);
		_exit(127);
	}

	int hfd = -1;
	for (int i = 0; i < 200; i++) {
		hfd = tcp_connect_loopback(nano_port);
		if (hfd >= 0) break;
		struct timespec ts = {0, 200000}; /* 200 us */
		nanosleep(&ts, NULL);
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	CHECK(hfd >= 0, "failed to connect to holywisp-nano on port %u", nano_port);
	double start_ms = elapsed_ms(t0, t1);

	/* 1. GET /health */
	const char *health_req = "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
	write_all(hfd, (const uint8_t *)health_req, strlen(health_req));
	char hresp[512];
	size_t hlen = 0;
	while (hlen < sizeof(hresp) - 1) {
		ssize_t n = read(hfd, hresp + hlen, sizeof(hresp) - 1 - hlen);
		if (n <= 0) break;
		hlen += (size_t)n;
	}
	hresp[hlen] = '\0';
	close(hfd);
	CHECK(strstr(hresp, "200 OK") != NULL, "health status not 200: %s", hresp);
	CHECK(strstr(hresp, "{\"status\":\"ok\",\"engine\":\"holywisp-nano\"}") != NULL, "health body mismatch: %s", hresp);

	/* 2. Local loopback TCP echo server */
	int echo_lfd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(echo_lfd >= 0, "echo socket failed");
	int one = 1;
	setsockopt(echo_lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in ea;
	memset(&ea, 0, sizeof(ea));
	ea.sin_family = AF_INET;
	ea.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	ea.sin_port = 0;
	CHECK(bind(echo_lfd, (struct sockaddr *)&ea, sizeof(ea)) == 0, "echo bind failed");
	socklen_t ealen = sizeof(ea);
	CHECK(getsockname(echo_lfd, (struct sockaddr *)&ea, &ealen) == 0, "echo getsockname failed");
	uint16_t echo_port = ntohs(ea.sin_port);
	CHECK(listen(echo_lfd, 4) == 0, "echo listen failed");

	struct echo_ctx ectx = {.lfd = echo_lfd};
	pthread_t ethread;
	CHECK(pthread_create(&ethread, NULL, echo_server_thread, &ectx) == 0, "pthread_create failed");

	/* 3. RFC 6455 WebSocket upgrade */
	int wfd = tcp_connect_loopback(nano_port);
	CHECK(wfd >= 0, "ws connect failed");
	const char *ws_req =
	    "GET / HTTP/1.1\r\n"
	    "Host: 127.0.0.1\r\n"
	    "Upgrade: websocket\r\n"
	    "Connection: Upgrade\r\n"
	    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
	    "Sec-WebSocket-Version: 13\r\n"
	    "\r\n";
	write_all(wfd, (const uint8_t *)ws_req, strlen(ws_req));

	char wresp[1024];
	size_t wlen = 0;
	while (wlen < sizeof(wresp) - 1) {
		ssize_t n = read(wfd, wresp + wlen, 1);
		CHECK(n == 1, "ws handshake read failed");
		wlen++;
		wresp[wlen] = '\0';
		if (wlen >= 4 && strcmp(wresp + wlen - 4, "\r\n\r\n") == 0) break;
	}
	CHECK(strstr(wresp, "101 Switching Protocols") != NULL, "missing 101: %s", wresp);
	CHECK(strstr(wresp, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != NULL, "bad Sec-WebSocket-Accept: %s", wresp);

	/* 4. Read Wisp v1 CONTINUE(stream 0, 127) */
	uint8_t frame[20480];
	uint8_t op = 0;
	size_t flen = ws_recv_frame(wfd, &op, frame, sizeof(frame));
	CHECK_EQ(op, 0x02);
	CHECK_EQ(flen, 9);
	CHECK_EQ(frame[0], 0x03); /* CONTINUE */
	uint32_t sid0 = (uint32_t)frame[1] | ((uint32_t)frame[2] << 8) | ((uint32_t)frame[3] << 16) |
	                ((uint32_t)frame[4] << 24);
	uint32_t win = (uint32_t)frame[5] | ((uint32_t)frame[6] << 8) | ((uint32_t)frame[7] << 16) |
	               ((uint32_t)frame[8] << 24);
	CHECK_EQ(sid0, 0);
	CHECK_EQ(win, 127);

	/* 5. Ping/pong check */
	const uint8_t ping_payload[4] = {'p', 'i', 'n', 'g'};
	ws_send_masked(wfd, 0x09, ping_payload, sizeof(ping_payload));
	flen = ws_recv_frame(wfd, &op, frame, sizeof(frame));
	CHECK_EQ(op, 0x0A);
	CHECK_EQ(flen, 4);
	CHECK(memcmp(frame, ping_payload, 4) == 0, "pong payload mismatch");

	/* 6. CONNECT(stream 1, tcp, echo_port, "127.0.0.1") */
	const char *target = "127.0.0.1";
	size_t tlen = strlen(target);
	uint8_t conn_pkt[5 + 3 + 16];
	conn_pkt[0] = 0x01; /* CONNECT */
	conn_pkt[1] = 1;
	conn_pkt[2] = 0;
	conn_pkt[3] = 0;
	conn_pkt[4] = 0;
	conn_pkt[5] = 0x01; /* TCP */
	conn_pkt[6] = (uint8_t)(echo_port & 0xffU);
	conn_pkt[7] = (uint8_t)((echo_port >> 8) & 0xffU);
	memcpy(conn_pkt + 8, target, tlen);
	ws_send_masked(wfd, 0x02, conn_pkt, 8 + tlen);

	/* 7. Send 16 KiB DATA (masked per RFC 6455) and verify exact echoed bytes */
	const size_t data_len = 16384;
	uint8_t *send_pkt = malloc(5 + data_len);
	uint8_t *echo_got = malloc(data_len);
	CHECK(send_pkt && echo_got, "malloc failed");
	send_pkt[0] = 0x02; /* DATA */
	send_pkt[1] = 1;
	send_pkt[2] = 0;
	send_pkt[3] = 0;
	send_pkt[4] = 0;
	for (size_t i = 0; i < data_len; i++) send_pkt[5 + i] = (uint8_t)((i * 37U + 13U) & 0xffU);
	ws_send_masked(wfd, 0x02, send_pkt, 5 + data_len);

	size_t got = 0;
	while (got < data_len) {
		flen = ws_recv_frame(wfd, &op, frame, sizeof(frame));
		CHECK_EQ(op, 0x02);
		CHECK(flen > 5, "short DATA frame %zu", flen);
		CHECK_EQ(frame[0], 0x02);
		uint32_t sid = (uint32_t)frame[1] | ((uint32_t)frame[2] << 8) | ((uint32_t)frame[3] << 16) |
		               ((uint32_t)frame[4] << 24);
		CHECK_EQ(sid, 1);
		size_t chunk = flen - 5;
		CHECK(got + chunk <= data_len, "received too many bytes");
		memcpy(echo_got + got, frame + 5, chunk);
		got += chunk;
	}
	CHECK(memcmp(echo_got, send_pkt + 5, data_len) == 0, "16 KiB echo mismatch");
	free(send_pkt);
	free(echo_got);

	/* 8. Verify 128 KiB server->client bulk TCP->WS splice relay (multiple frames + EOF) */
	int burst_lfd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(burst_lfd >= 0, "burst socket failed");
	setsockopt(burst_lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in ba;
	memset(&ba, 0, sizeof(ba));
	ba.sin_family = AF_INET;
	ba.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	ba.sin_port = 0;
	CHECK(bind(burst_lfd, (struct sockaddr *)&ba, sizeof(ba)) == 0, "burst bind failed");
	socklen_t balen = sizeof(ba);
	CHECK(getsockname(burst_lfd, (struct sockaddr *)&ba, &balen) == 0, "burst getsockname failed");
	uint16_t burst_port = ntohs(ba.sin_port);
	CHECK(listen(burst_lfd, 2) == 0, "burst listen failed");

	struct echo_ctx bctx = {.lfd = burst_lfd};
	pthread_t bthread;
	CHECK(pthread_create(&bthread, NULL, burst_server_thread, &bctx) == 0, "burst pthread_create failed");

	uint8_t burst_conn[8 + 9];
	burst_conn[0] = 0x01;
	burst_conn[1] = 3;
	burst_conn[2] = 0;
	burst_conn[3] = 0;
	burst_conn[4] = 0;
	burst_conn[5] = 0x01;
	burst_conn[6] = (uint8_t)(burst_port & 0xffU);
	burst_conn[7] = (uint8_t)((burst_port >> 8) & 0xffU);
	memcpy(burst_conn + 8, "127.0.0.1", 9);
	ws_send_masked(wfd, 0x02, burst_conn, sizeof(burst_conn));

	const size_t burst_len = 131072;
	uint8_t *burst_got = malloc(burst_len);
	uint8_t *big_frame = malloc(65540);
	CHECK(burst_got && big_frame, "malloc burst failed");
	size_t bgot = 0;
	int bframes = 0;
	while (bgot < burst_len) {
		flen = ws_recv_frame(wfd, &op, big_frame, 65540);
		CHECK_EQ(op, 0x02);
		CHECK(flen > 5, "short burst frame %zu", flen);
		CHECK_EQ(big_frame[0], 0x02);
		uint32_t sid = (uint32_t)big_frame[1] | ((uint32_t)big_frame[2] << 8) | ((uint32_t)big_frame[3] << 16) |
		               ((uint32_t)big_frame[4] << 24);
		CHECK_EQ(sid, 3);
		size_t chunk = flen - 5;
		CHECK(bgot + chunk <= burst_len, "burst overflow");
		memcpy(burst_got + bgot, big_frame + 5, chunk);
		bgot += chunk;
		bframes++;
	}
	for (size_t i = 0; i < burst_len; i++) {
		CHECK(burst_got[i] == (uint8_t)((i * 73U + 19U) & 0xffU), "128 KiB burst byte %zu mismatch", i);
	}
	flen = ws_recv_frame(wfd, &op, big_frame, 65540);
	CHECK_EQ(op, 0x02);
	CHECK_EQ(flen, 6);
	CHECK_EQ(big_frame[0], 0x04); /* CLOSE */
	CHECK_EQ(big_frame[1], 3);
	CHECK_EQ(big_frame[5], 0x02); /* EOF */
	printf("burst_bytes=%zu burst_frames=%d\n", bgot, bframes);
	free(burst_got);
	free(big_frame);
	pthread_join(bthread, NULL);
	close(burst_lfd);

	/* 9. Verify Wisp CLOSE 0x44 (refused) on a closed loopback port */
	uint16_t closed_port = pick_free_port();
	uint8_t refuse_pkt[8 + 9];
	refuse_pkt[0] = 0x01;
	refuse_pkt[1] = 2;
	refuse_pkt[2] = 0;
	refuse_pkt[3] = 0;
	refuse_pkt[4] = 0;
	refuse_pkt[5] = 0x01;
	refuse_pkt[6] = (uint8_t)(closed_port & 0xffU);
	refuse_pkt[7] = (uint8_t)((closed_port >> 8) & 0xffU);
	memcpy(refuse_pkt + 8, "127.0.0.1", 9);
	ws_send_masked(wfd, 0x02, refuse_pkt, sizeof(refuse_pkt));
	flen = ws_recv_frame(wfd, &op, frame, sizeof(frame));
	CHECK_EQ(op, 0x02);
	CHECK_EQ(flen, 6);
	CHECK_EQ(frame[0], 0x04); /* CLOSE */
	CHECK_EQ(frame[1], 2);
	CHECK_EQ(frame[5], 0x44); /* ECONNREFUSED */

	/* 10. Check VmRSS while active */
	long vmrss_kb = read_vmrss_kb(pid);
	printf("startup_to_accept_ms=%.3f vmrss_kb=%ld\n", start_ms, vmrss_kb);
	CHECK(vmrss_kb > 0 && vmrss_kb < 256, "VmRSS %ld KiB exceeds 256 KiB", vmrss_kb);

	/* 11. Send Wisp CLOSE(1, 0x01) and WS CLOSE */
	uint8_t close_pkt[6] = {0x04, 1, 0, 0, 0, 0x01};
	ws_send_masked(wfd, 0x02, close_pkt, sizeof(close_pkt));
	uint8_t ws_close[2] = {0x03, 0xe8}; /* 1000 */
	ws_send_masked(wfd, 0x08, ws_close, sizeof(ws_close));
	flen = ws_recv_frame(wfd, &op, frame, sizeof(frame));
	CHECK_EQ(op, 0x08);
	CHECK_EQ(flen, 2);

	close(wfd);
	pthread_join(ethread, NULL);
	close(echo_lfd);

	kill(pid, SIGTERM);
	int status = 0;
	waitpid(pid, &status, 0);
}

int main(void) {
	RUN(test_nano_e2e);
	return 0;
}
