/*
 * tests/test_knet_bridge.c - unit tests for KrunkNative KNET_CONNECT_RESPONSE IP injection,
 * loopback port-range allowlist, and same-address-space local UDP dispatch.
 */
#include "server/knet_bridge.h"
#include "test.h"

#include <stdint.h>
#include <string.h>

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

int main(void) {
	RUN(test_rewrite_basic_ipv4_and_ipv6);
	RUN(test_rewrite_spoofing_override_and_inplace);
	RUN(test_rewrite_non_0x03_passthrough);
	RUN(test_rewrite_boundaries);
	RUN(test_port_ranges);
	RUN(test_bridge_registry_and_dispatch);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
