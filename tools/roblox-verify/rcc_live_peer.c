/*
 * tools/roblox-verify/rcc_live_peer.c - a real network client for a live rcc_rooms server.
 *
 * It opens a WebSocket to /rcc/rooms/<id>/ws?ticket=..., does the hello and bulk-channel opening a
 * game client does, then walks a circle by sending position datagrams at 60 Hz and optionally sends
 * {t:'tool_equip',slot[,hand]} at chosen times. Every frame the server sends back is counted. The
 * Roblox MCP tools (list_live_players, live_equip_tool, verify_player_tool, inspect_live_room) are
 * then pointed at the same server from a shell while this process is the player they find.
 *
 * Usage: rcc_live_peer PORT PATH_WITH_TICKET SECONDS [EQUIP_AT_S:SLOT[:HAND] ...]
 * The Origin sent is the server's own (http://127.0.0.1:PORT), as the same-origin rule requires.
 */
#include "holywisp/base64.h"
#include "holywisp/buf.h"

#include "apps/rcc_rooms.h"
#include "apps/rcc_rooms_aoi.h"

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

static uint64_t mono_ns(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int send_all(int fd, const uint8_t *p, size_t n) {
	while (n) {
		ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
		if (w <= 0) return -1;
		p += w;
		n -= (size_t)w;
	}
	return 0;
}

static int ws_send(int fd, uint8_t opcode, const uint8_t *d, size_t n) {
	uint8_t hdr[14];
	size_t h = 0;
	hdr[h++] = 0x80u | opcode;
	if (n < 126) {
		hdr[h++] = 0x80u | (uint8_t)n;
	} else {
		hdr[h++] = 0x80u | 126u;
		hdr[h++] = (uint8_t)(n >> 8);
		hdr[h++] = (uint8_t)n;
	}
	uint8_t key[4];
	for (int i = 0; i < 4; i++) key[i] = (uint8_t)(rand() & 0xff);
	memcpy(hdr + h, key, 4);
	h += 4;
	uint8_t *m = malloc(n ? n : 1);
	if (!m) return -1;
	for (size_t i = 0; i < n; i++) m[i] = d[i] ^ key[i & 3];
	int rc = send_all(fd, hdr, h) == 0 && send_all(fd, m, n) == 0 ? 0 : -1;
	free(m);
	return rc;
}

static int send_dgram_pos(int fd, float x, float y, float z, float yaw) {
	uint8_t pl[3 + 16];
	pl[0] = (uint8_t)HW_RCC_AOI_DGRAM_KIND;
	pl[1] = pl[2] = 0;
	memcpy(pl + 3, &x, 4);
	memcpy(pl + 7, &y, 4);
	memcpy(pl + 11, &z, 4);
	double w = fmod((double)yaw, 6.283185307179586);
	if (w < 0) w += 6.283185307179586;
	uint16_t yw = (uint16_t)(w * (65536.0 / 6.283185307179586));
	pl[15] = (uint8_t)yw;
	pl[16] = (uint8_t)(yw >> 8);
	pl[17] = pl[18] = 0;
	hw_buf f = {0};
	if (hw_rcc_frame_encode(&f, HW_RCC_T_DGRAM, 0, pl, sizeof(pl)) != 0) return -1;
	int rc = ws_send(fd, 2, hw_buf_head(&f), hw_buf_avail(&f));
	hw_buf_free(&f);
	return rc;
}

int main(int argc, char **argv) {
	if (argc < 4) {
		fprintf(stderr, "usage: %s PORT PATH SECONDS [AT_S:SLOT[:HAND]...]\n", argv[0]);
		return 2;
	}
	int port = atoi(argv[1]);
	const char *path = argv[2];
	double secs = atof(argv[3]);
	struct {
		double at;
		int slot;
		char hand[8];
		int done;
	} ev[8];
	int nev = 0;
	for (int i = 4; i < argc && nev < 8; i++) {
		ev[nev].hand[0] = 0;
		ev[nev].done = 0;
		if (sscanf(argv[i], "%lf:%d:%7s", &ev[nev].at, &ev[nev].slot, ev[nev].hand) >= 2) nev++;
	}
	srand((unsigned)getpid());
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
	inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
		perror("connect");
		return 1;
	}
	uint8_t kraw[16];
	for (int i = 0; i < 16; i++) kraw[i] = (uint8_t)(rand() & 0xff);
	char key[64];
	size_t kn = hw_base64_encode(kraw, 16, key, sizeof(key));
	key[kn] = 0;
	char req[1400];
	int rn = snprintf(req, sizeof(req),
	                  "GET %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nOrigin: http://127.0.0.1:%d\r\nUpgrade: websocket\r\n"
	                  "Connection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",
	                  path, port, port, key);
	if (send_all(fd, (const uint8_t *)req, (size_t)rn) != 0) return 1;
	char resp[2048];
	size_t got = 0;
	while (got < sizeof(resp) - 1) {
		ssize_t r = recv(fd, resp + got, sizeof(resp) - 1 - got, 0);
		if (r <= 0) break;
		got += (size_t)r;
		resp[got] = 0;
		if (strstr(resp, "\r\n\r\n")) break;
	}
	if (!strstr(resp, " 101 ")) {
		fprintf(stderr, "upgrade refused: %.120s\n", resp);
		return 1;
	}
	static const char hello[] = "{\"url\":\"ws://localhost/rcc\"}";
	ws_send(fd, 1, (const uint8_t *)hello, sizeof(hello) - 1);
	static const uint8_t bulk[7] = {0x06, 0x01, 0x04, 0x00, 0x00, 0x00, 0x01};
	hw_buf f = {0};
	if (hw_rcc_frame_encode(&f, HW_RCC_T_DATA, 0, bulk, sizeof(bulk)) != 0) return 1;
	ws_send(fd, 2, hw_buf_head(&f), hw_buf_avail(&f));
	hw_buf_free(&f);
	printf("peer connected, walking for %.1f s\n", secs);
	fflush(stdout);

	uint64_t t0 = mono_ns(), next = t0;
	size_t in_bytes = 0, in_reads = 0;
	while ((double)(mono_ns() - t0) * 1e-9 < secs) {
		struct pollfd pf = {.fd = fd, .events = POLLIN};
		if (poll(&pf, 1, 2) > 0 && (pf.revents & POLLIN)) {
			uint8_t buf[65536];
			ssize_t r = recv(fd, buf, sizeof(buf), 0);
			if (r <= 0) break;
			in_bytes += (size_t)r;
			in_reads++;
		}
		uint64_t now = mono_ns();
		double t = (double)(now - t0) * 1e-9;
		if (now >= next) {
			double a = 0.75 * t; // 6 m/s on an 8 m circle
			if (send_dgram_pos(fd, (float)(8.0 * cos(a)), 3.0f, (float)(8.0 * sin(a)), (float)(a + 1.5707963)) != 0)
				break;
			next += 16666667ull;
		}
		for (int i = 0; i < nev; i++) {
			if (ev[i].done || t < ev[i].at) continue;
			ev[i].done = 1;
			char j[160];
			if (ev[i].hand[0])
				snprintf(j, sizeof(j), "{\"t\":\"tool_equip\",\"slot\":%d,\"hand\":\"%s\"}", ev[i].slot, ev[i].hand);
			else
				snprintf(j, sizeof(j), "{\"t\":\"tool_equip\",\"slot\":%d}", ev[i].slot);
			ws_send(fd, 1, (const uint8_t *)j, strlen(j));
			printf("t=%.2f sent %s\n", t, j);
			fflush(stdout);
		}
	}
	printf("peer done: received %zu bytes in %zu reads\n", in_bytes, in_reads);
	close(fd);
	return 0;
}
