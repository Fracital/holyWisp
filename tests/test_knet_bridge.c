/*
 * tests/test_knet_bridge.c - unit tests for KrunkNative KNET_CONNECT_RESPONSE IP injection,
 * loopback port-range allowlist, and same-address-space local UDP dispatch.
 */
#include "holywisp/log.h"
#include "holywisp/server.h"
#include "holywisp/ws.h"

#include "server/knet_bridge.h"
#include "test.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

static void test_rewrite_basic_ipv4_and_ipv6(void) {
	// Clean 13-byte KNET_CONNECT_RESPONSE: [0x03][salt 4B][cookie 8B]
	uint8_t pkt[13] = {0x03, 0x11, 0x22, 0x33, 0x44, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x01, 0x02};
	uint8_t out[HW_KNET_CONNECT_REWRITTEN_MAX];
	size_t out_len = 0;

	int rc = hw_knet_rewrite_connect(pkt, sizeof(pkt), "203.0.113.42", out, sizeof(out), &out_len);
	CHECK_EQ(rc, 1);
	CHECK_EQ(out_len, 14 + strlen("203.0.113.42"));
	CHECK(memcmp(out, pkt, 13) == 0, "header preserved");
	CHECK_EQ(out[13], (uint8_t)strlen("203.0.113.42"));
	CHECK(memcmp(out + 14, "203.0.113.42", strlen("203.0.113.42")) == 0, "ipv4 injected");

	const char *v6 = "2001:db8:85a3::8a2e:370:7334";
	rc = hw_knet_rewrite_connect(pkt, sizeof(pkt), v6, out, sizeof(out), &out_len);
	CHECK_EQ(rc, 1);
	CHECK_EQ(out_len, 14 + strlen(v6));
	CHECK_EQ(out[13], (uint8_t)strlen(v6));
	CHECK(memcmp(out + 14, v6, strlen(v6)) == 0, "ipv6 injected");
}

static void test_rewrite_spoofing_override_and_inplace(void) {
	// Client attempts to spoof forwarded IP "1.2.3.4" in KNET_CONNECT_RESPONSE.
	uint8_t spoofed[64];
	memset(spoofed, 0, sizeof(spoofed));
	spoofed[0] = 0x03;
	spoofed[1] = 0xde;
	spoofed[2] = 0xad;
	spoofed[3] = 0xbe;
	spoofed[4] = 0xef;
	for (int i = 0; i < 8; i++) spoofed[5 + i] = (uint8_t)(0x10 + i);
	spoofed[13] = 7;
	memcpy(spoofed + 14, "1.2.3.4", 7);

	uint8_t out[HW_KNET_CONNECT_REWRITTEN_MAX];
	size_t out_len = 0;
	int rc = hw_knet_rewrite_connect(spoofed, 21, "198.51.100.9", out, sizeof(out), &out_len);
	CHECK_EQ(rc, 1);
	CHECK_EQ(out_len, 14 + strlen("198.51.100.9"));
	CHECK(memcmp(out, spoofed, 13) == 0, "salt+cookie intact");
	CHECK_EQ(out[13], (uint8_t)strlen("198.51.100.9"));
	CHECK(memcmp(out + 14, "198.51.100.9", strlen("198.51.100.9")) == 0, "spoofed IP replaced");

	// In-place rewrite (in == out).
	rc = hw_knet_rewrite_connect(spoofed, 21, "192.0.2.77", spoofed, sizeof(spoofed), &out_len);
	CHECK_EQ(rc, 1);
	CHECK_EQ(out_len, 14 + strlen("192.0.2.77"));
	CHECK_EQ(spoofed[0], 0x03);
	CHECK_EQ(spoofed[1], 0xde);
	CHECK_EQ(spoofed[13], (uint8_t)strlen("192.0.2.77"));
	CHECK(memcmp(spoofed + 14, "192.0.2.77", strlen("192.0.2.77")) == 0, "in-place rewrite");
}

static void test_rewrite_non_0x03_passthrough(void) {
	uint8_t types[] = {0x01, 0x02, 0x04, 0x05, 0x06, 0x07, 0xff};
	uint8_t out[HW_KNET_CONNECT_REWRITTEN_MAX];
	size_t out_len = 999;

	for (size_t i = 0; i < sizeof(types); i++) {
		uint8_t pkt[20];
		memset(pkt, 0x55, sizeof(pkt));
		pkt[0] = types[i];
		int rc = hw_knet_rewrite_connect(pkt, sizeof(pkt), "198.51.100.1", out, sizeof(out), &out_len);
		CHECK_EQ(rc, 0);
	}

	// Truncated 0x03 (< 13 bytes) is not a valid KNET_CONNECT_RESPONSE -> passthrough.
	uint8_t short_pkt[12];
	memset(short_pkt, 0, sizeof(short_pkt));
	short_pkt[0] = 0x03;
	CHECK_EQ(hw_knet_rewrite_connect(short_pkt, sizeof(short_pkt), "198.51.100.1", out, sizeof(out), &out_len), 0);
	CHECK_EQ(hw_knet_rewrite_connect(short_pkt, 0, "198.51.100.1", out, sizeof(out), &out_len), 0);
}

static void test_rewrite_boundaries(void) {
	uint8_t pkt[13];
	memset(pkt, 0x42, sizeof(pkt));
	pkt[0] = 0x03;

	uint8_t out[HW_KNET_CONNECT_REWRITTEN_MAX];
	size_t out_len = 0;

	// Exact max 47 bytes succeeds.
	char ip47[48];
	memset(ip47, 'a', 47);
	ip47[47] = '\0';
	CHECK_EQ(hw_knet_rewrite_connect(pkt, sizeof(pkt), ip47, out, sizeof(out), &out_len), 1);
	CHECK_EQ(out_len, HW_KNET_CONNECT_REWRITTEN_MAX);
	CHECK_EQ(out[13], 47);

	// 48 bytes exceeds KNET_FORWARDED_MAX -> -1.
	char ip48[49];
	memset(ip48, 'b', 48);
	ip48[48] = '\0';
	CHECK_EQ(hw_knet_rewrite_connect(pkt, sizeof(pkt), ip48, out, sizeof(out), &out_len), -1);

	// Empty IP -> -1.
	CHECK_EQ(hw_knet_rewrite_connect(pkt, sizeof(pkt), "", out, sizeof(out), &out_len), -1);
	CHECK_EQ(hw_knet_rewrite_connect(pkt, sizeof(pkt), NULL, out, sizeof(out), &out_len), -1);

	// Output buffer 1 byte too small -> -1.
	CHECK_EQ(hw_knet_rewrite_connect(pkt, sizeof(pkt), "1.2.3.4", out, 14 + 7 - 1, &out_len), -1);
}

static void test_port_ranges(void) {
	hw_knet_port_range r[2];
	CHECK_EQ(hw_knet_parse_port_range("7000", &r[0]), 0);
	CHECK_EQ(r[0].lo, 7000);
	CHECK_EQ(r[0].hi, 7000);

	CHECK_EQ(hw_knet_parse_port_range("27000-27050", &r[1]), 0);
	CHECK_EQ(r[1].lo, 27000);
	CHECK_EQ(r[1].hi, 27050);

	CHECK_EQ(hw_knet_port_allowed(6999, r, 2), 0);
	CHECK_EQ(hw_knet_port_allowed(7000, r, 2), 1);
	CHECK_EQ(hw_knet_port_allowed(7001, r, 2), 0);
	CHECK_EQ(hw_knet_port_allowed(26999, r, 2), 0);
	CHECK_EQ(hw_knet_port_allowed(27000, r, 2), 1);
	CHECK_EQ(hw_knet_port_allowed(27025, r, 2), 1);
	CHECK_EQ(hw_knet_port_allowed(27050, r, 2), 1);
	CHECK_EQ(hw_knet_port_allowed(27051, r, 2), 0);
	CHECK_EQ(hw_knet_port_allowed(0, r, 2), 0);
	CHECK_EQ(hw_knet_port_allowed(7000, r, 0), 0);

	// Invalid range specs.
	hw_knet_port_range bad;
	CHECK_EQ(hw_knet_parse_port_range("", &bad), -1);
	CHECK_EQ(hw_knet_parse_port_range("0", &bad), -1);
	CHECK_EQ(hw_knet_parse_port_range("65536", &bad), -1);
	CHECK_EQ(hw_knet_parse_port_range("8000-7000", &bad), -1);
	CHECK_EQ(hw_knet_parse_port_range("7000-", &bad), -1);
	CHECK_EQ(hw_knet_parse_port_range("abc", &bad), -1);
}

struct dispatch_capture {
	int calls;
	uint64_t conn_id;
	uint32_t stream_id;
	uint16_t target_port;
	char client_ip[64];
	uint8_t data[128];
	size_t len;
};

static void on_local_udp_capture(uint64_t conn_id, uint32_t stream_id, uint16_t target_port, const char *client_ip,
                                 const uint8_t *data, size_t len, void *ud) {
	struct dispatch_capture *cap = (struct dispatch_capture *)ud;
	cap->calls++;
	cap->conn_id = conn_id;
	cap->stream_id = stream_id;
	cap->target_port = target_port;
	snprintf(cap->client_ip, sizeof(cap->client_ip), "%s", client_ip ? client_ip : "");
	cap->len = len < sizeof(cap->data) ? len : sizeof(cap->data);
	memcpy(cap->data, data, cap->len);
}

static void test_bridge_registry_and_dispatch(void) {
	hw_knet_bridge b;
	hw_knet_bridge_init(&b);

	CHECK_EQ(hw_knet_bridge_allow_range(&b, 27000, 27010), 0);
	CHECK_EQ(hw_knet_bridge_port_allowed(&b, 27005), 1);
	CHECK_EQ(hw_knet_bridge_port_allowed(&b, 8080), 0);

	struct dispatch_capture cap;
	memset(&cap, 0, sizeof(cap));
	CHECK_EQ(hw_knet_bridge_register(&b, 27000, 27010, on_local_udp_capture, &cap), 0);

	// Disallowed port returns 0 without invoking handler.
	uint8_t data_pkt[16] = {0x06, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
	CHECK_EQ(hw_knet_bridge_dispatch(&b, 1, 10, 8080, "198.51.100.5", data_pkt, sizeof(data_pkt)), 0);
	CHECK_EQ(cap.calls, 0);

	// Allowed port with KNET_DATA passes through untouched.
	CHECK_EQ(hw_knet_bridge_dispatch(&b, 7, 42, 27005, "198.51.100.5", data_pkt, sizeof(data_pkt)), 1);
	CHECK_EQ(cap.calls, 1);
	CHECK_EQ(cap.conn_id, 7u);
	CHECK_EQ(cap.stream_id, 42u);
	CHECK_EQ(cap.target_port, 27005u);
	CHECK_STR(cap.client_ip, "198.51.100.5");
	CHECK_EQ(cap.len, sizeof(data_pkt));
	CHECK(memcmp(cap.data, data_pkt, sizeof(data_pkt)) == 0, "data packet untouched");

	// Allowed port with KNET_CONNECT_RESPONSE rewrites forwarded IP before callback.
	uint8_t conn_pkt[21];
	memset(conn_pkt, 0, sizeof(conn_pkt));
	conn_pkt[0] = 0x03;
	conn_pkt[1] = 0x99;
	conn_pkt[13] = 7;
	// NOLINTNEXTLINE(bugprone-not-null-terminated-result) -- length-prefixed wire field, not NUL-terminated
	memcpy(conn_pkt + 14, "9.9.9.9", 7);

	CHECK_EQ(hw_knet_bridge_dispatch(&b, 8, 43, 27005, "203.0.113.88", conn_pkt, sizeof(conn_pkt)), 1);
	CHECK_EQ(cap.calls, 2);
	CHECK_EQ(cap.len, 14 + strlen("203.0.113.88"));
	CHECK_EQ(cap.data[0], 0x03);
	CHECK_EQ(cap.data[1], 0x99);
	CHECK_EQ(cap.data[13], (uint8_t)strlen("203.0.113.88"));
	CHECK(memcmp(cap.data + 14, "203.0.113.88", strlen("203.0.113.88")) == 0, "client IP injected on dispatch");

	// Unregister stops dispatch.
	CHECK_EQ(hw_knet_bridge_unregister(&b, 27000, 27010, on_local_udp_capture), 1);
	CHECK_EQ(hw_knet_bridge_dispatch(&b, 8, 43, 27005, "203.0.113.88", data_pkt, sizeof(data_pkt)), 0);
	CHECK_EQ(cap.calls, 2);

	hw_knet_bridge_free(&b);
}

static int bind_ephemeral_udp(uint16_t *port_out) {
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) return -1;
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = 0;
	if (bind(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
		close(fd);
		return -1;
	}
	socklen_t sl = sizeof(sin);
	if (getsockname(fd, (struct sockaddr *)&sin, &sl) != 0) {
		close(fd);
		return -1;
	}
	*port_out = ntohs(sin.sin_port);
	return fd;
}

static void test_raw_udp_zero_overhead_and_0rtt_switch(void) {
	// 1. Query parser tests.
	uint16_t qp = 0;
	CHECK_EQ(hw_knet_parse_port_query("/knet/?port=21015", &qp), 0);
	CHECK_EQ(qp, 21015u);
	CHECK_EQ(hw_knet_parse_port_query("/knet/?foo=1&port=21064&bar=2", &qp), 0);
	CHECK_EQ(qp, 21064u);
	CHECK_EQ(hw_knet_parse_port_query("/knet/?port=0", &qp), -1);
	CHECK_EQ(hw_knet_parse_port_query("/knet/?port=70000", &qp), -1);
	CHECK_EQ(hw_knet_parse_port_query("/knet/?port=abc", &qp), -1);
	CHECK_EQ(hw_knet_parse_port_query("/knet/", &qp), -1);

	// 2. Spin up two real loopback UDP game servers (lobby A and lobby B).
	uint16_t port_a = 0, port_b = 0;
	int srv_a = bind_ephemeral_udp(&port_a);
	int srv_b = bind_ephemeral_udp(&port_b);
	CHECK(srv_a >= 0 && srv_b >= 0 && port_a != port_b, "bind two loopback UDP lobbies");

	hw_knet_bridge b;
	hw_knet_bridge_init(&b);
	CHECK_EQ(hw_knet_bridge_allow_range(&b, port_a, port_a), 0);
	CHECK_EQ(hw_knet_bridge_allow_range(&b, port_b, port_b), 0);

	// 3. Fail-closed rejection for non-allowlisted port.
	hw_knet_raw_session s;
	uint16_t denied_port = (port_a == 12345 || port_b == 12345) ? 12346 : 12345;
	CHECK_EQ(hw_knet_raw_session_init(&s, &b, "127.0.0.1", denied_port, "198.51.100.42", 77), -1);
	CHECK_EQ(errno, EACCES);

	// 4. Open 0-byte raw UDP session to lobby A.
	CHECK_EQ(hw_knet_raw_session_init(&s, &b, "127.0.0.1", port_a, "198.51.100.42", 77), 0);

	// Send raw KNET_CONNECT_RESPONSE (0x03) with spoofed IP -> lobby A must receive verified IP with 0-byte framing.
	uint8_t spoof[21];
	memset(spoof, 0, sizeof(spoof));
	spoof[0] = HW_KNET_CONNECT_RESPONSE;
	spoof[1] = 0x5A;
	spoof[13] = 7;
	// NOLINTNEXTLINE(bugprone-not-null-terminated-result) -- length-prefixed wire field, not NUL-terminated
	memcpy(spoof + 14, "1.2.3.4", 7);
	CHECK_EQ(hw_knet_raw_on_client_datagram(&s, spoof, sizeof(spoof)), 0);

	uint8_t rx[256];
	struct sockaddr_in peer;
	socklen_t peer_len = sizeof(peer);
	ssize_t r = recvfrom(srv_a, rx, sizeof(rx), 0, (struct sockaddr *)&peer, &peer_len);
	CHECK_EQ(r, (ssize_t)(14 + strlen("198.51.100.42")));
	CHECK_EQ(rx[0], HW_KNET_CONNECT_RESPONSE);
	CHECK_EQ(rx[1], 0x5A);
	CHECK_EQ(rx[13], (uint8_t)strlen("198.51.100.42"));
	CHECK(memcmp(rx + 14, "198.51.100.42", strlen("198.51.100.42")) == 0, "verified IP injected over raw UDP");

	// Lobby A replies with a raw knet packet -> client reads exact 0-byte-framed payload back.
	const uint8_t srv_reply[] = {0x04, 0xCA, 0xFE, 0xBA, 0xBE};
	CHECK(sendto(srv_a, srv_reply, sizeof(srv_reply), 0, (struct sockaddr *)&peer, peer_len) ==
	          (ssize_t)sizeof(srv_reply),
	      "lobby A sendto");
	uint8_t back[64];
	struct pollfd pfd = {.fd = s.udp_fd, .events = POLLIN, .revents = 0};
	CHECK(poll(&pfd, 1, 1000) == 1 && (pfd.revents & POLLIN), "wait for lobby A UDP reply");
	ssize_t br = hw_knet_raw_recv_server_datagram(&s, back, sizeof(back));
	CHECK_EQ(br, (ssize_t)sizeof(srv_reply));
	CHECK(memcmp(back, srv_reply, sizeof(srv_reply)) == 0, "0-byte framed server reply");

	// 5. 0-RTT lobby switch: invalid length or non-allowlisted port must fail closed.
	uint8_t bad_ctrl[2] = {(uint8_t)(denied_port & 0xFF), (uint8_t)(denied_port >> 8)};
	CHECK_EQ(hw_knet_raw_on_control(&s, bad_ctrl, 2), -1);
	CHECK_EQ(errno, EACCES);
	CHECK_EQ(hw_knet_raw_on_control(&s, bad_ctrl, 1), -1);
	CHECK_EQ(s.target_port, port_a);

	// Valid 2-byte [port u16 LE] control message switches to lobby B with zero reconnect.
	uint8_t ok_ctrl[2] = {(uint8_t)(port_b & 0xFF), (uint8_t)(port_b >> 8)};
	CHECK_EQ(hw_knet_raw_on_control(&s, ok_ctrl, 2), 0);
	CHECK_EQ(s.target_port, port_b);
	CHECK_EQ(s.switches, 1u);

	const uint8_t game_pkt[] = {0x05, 0x11, 0x22, 0x33};
	CHECK_EQ(hw_knet_raw_on_client_datagram(&s, game_pkt, sizeof(game_pkt)), 0);
	ssize_t rb = recvfrom(srv_b, rx, sizeof(rx), 0, NULL, NULL);
	CHECK_EQ(rb, (ssize_t)sizeof(game_pkt));
	CHECK(memcmp(rx, game_pkt, sizeof(game_pkt)) == 0, "0-RTT switched raw packet reached lobby B");

	hw_knet_raw_session_free(&s);
	hw_knet_bridge_free(&b);
	close(srv_a);
	close(srv_b);
}

static void test_knet_ws_stop_sends_1012(void) {
	uint16_t udp_port = 0;
	int srv_udp = bind_ephemeral_udp(&udp_port);
	CHECK(srv_udp >= 0 && udp_port > 0, "bind udp");

	char conf_path[256];
	snprintf(conf_path, sizeof(conf_path), "/tmp/test_knet_stop_%d.conf", (int)getpid());
	FILE *fp = fopen(conf_path, "w");
	CHECK(fp != NULL, "fopen conf");
	fprintf(fp,
	        "server {\n"
	        "    listen 0;\n"
	        "    server_name play.test;\n"
	        "    krunk_raw_udp /knet/ 127.0.0.1:%u-%u;\n"
	        "}\n",
	        (unsigned)udp_port, (unsigned)udp_port);
	fclose(fp);

	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.log_level = HW_LOG_ERROR;
	snprintf(cfg.nginx_config, sizeof(cfg.nginx_config), "%s", conf_path);

	hw_server *srv = hw_server_new(&cfg);
	CHECK(srv != NULL, "hw_server_new");
	CHECK_EQ(hw_server_start(srv), 0);
	uint16_t tcp_port = hw_server_port(srv);

	int fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0, "tcp socket");
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = htons(tcp_port);
	CHECK_EQ(connect(fd, (struct sockaddr *)&sin, sizeof(sin)), 0);

	char req[512];
	int rlen = snprintf(req, sizeof(req),
	                    "GET /knet/?port=%u HTTP/1.1\r\n"
	                    "Host: play.test\r\n"
	                    "Upgrade: websocket\r\n"
	                    "Connection: Upgrade\r\n"
	                    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
	                    "Sec-WebSocket-Version: 13\r\n\r\n",
	                    (unsigned)udp_port);
	CHECK(send(fd, req, (size_t)rlen, 0) == rlen, "send upgrade");

	char head[1024];
	size_t hhave = 0;
	while (hhave + 1 < sizeof(head)) {
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		CHECK(poll(&pfd, 1, 2000) == 1, "poll ws 101");
		ssize_t n = recv(fd, head + hhave, sizeof(head) - 1 - hhave, 0);
		CHECK(n > 0, "recv ws 101");
		hhave += (size_t)n;
		head[hhave] = '\0';
		if (strstr(head, "\r\n\r\n")) break;
	}
	CHECK(strstr(head, "HTTP/1.1 101") != NULL, "ws 101 header: %s", head);

	hw_server_stop(srv);

	// Client must receive RFC 6455 Close 1012 (0x03F4) immediately upon stop.
	uint8_t close_buf[64];
	size_t chave = 0;
	while (chave < 4) {
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		CHECK(poll(&pfd, 1, 2000) == 1, "poll ws close 1012");
		ssize_t n = recv(fd, close_buf + chave, sizeof(close_buf) - chave, 0);
		if (n <= 0) break;
		chave += (size_t)n;
	}
	CHECK(chave >= 4, "received close frame (%zu bytes)", chave);
	hw_ws_frame f;
	CHECK_EQ(hw_ws_parse_header(close_buf, chave, &f), 2);
	CHECK_EQ(f.opcode, HW_WS_CLOSE);
	CHECK_EQ(f.payload_len, 2u);
	uint16_t code = (uint16_t)(((uint16_t)close_buf[2] << 8) | close_buf[3]);
	CHECK_EQ(code, 1012u);

	close(fd);
	hw_server_free(srv);
	unlink(conf_path);
	close(srv_udp);
}

int main(void) {
	RUN(test_rewrite_basic_ipv4_and_ipv6);
	RUN(test_rewrite_spoofing_override_and_inplace);
	RUN(test_rewrite_non_0x03_passthrough);
	RUN(test_rewrite_boundaries);
	RUN(test_port_ranges);
	RUN(test_bridge_registry_and_dispatch);
	RUN(test_raw_udp_zero_overhead_and_0rtt_switch);
	RUN(test_knet_ws_stop_sends_1012);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
