/*
 * tests/test_localhost_dns.c - Unit tests for common/localhost_dns.c
 * Verifies RFC 6761 localhost and *.localhost A/AAAA replies, compression pointers,
 * non-A/AAAA silence, malformed query rejection, NXDOMAIN, and live UDP round-trip.
 */
#include "holywisp/dns.h"
#include "holywisp/localhost_dns.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define CHECK(expr)                                                                                                    \
	do {                                                                                                           \
		if (!(expr)) {                                                                                         \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);                                \
			exit(1);                                                                                       \
		}                                                                                                      \
	} while (0)

static uint16_t rd16(const uint8_t *p) {
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t rd32(const uint8_t *p) {
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void test_rfc6761_packet_level(void) {
	uint8_t q[128], r[HW_LOCALHOST_DNS_UDP_MAX];

	/* A query for sub.app.localhost */
	size_t qlen = hw_dns_build_query(q, sizeof(q), 0x1234, "sub.app.localhost", 1);
	CHECK(qlen > 0);
	size_t rlen = hw_localhost_dns_handle_query(q, qlen, r, sizeof(r));
	CHECK(rlen == qlen + 16);
	CHECK(rd16(r) == 0x1234);
	CHECK(rd16(r + 2) == 0x8180); /* QR=1 RD=1 RA=1 RCODE=0 */
	CHECK(rd16(r + 4) == 1);
	CHECK(rd16(r + 6) == 1);
	CHECK(rd16(r + qlen) == 0xc00c);
	CHECK(rd16(r + qlen + 2) == 1);
	CHECK(rd16(r + qlen + 4) == 1);
	CHECK(rd32(r + qlen + 6) == HW_LOCALHOST_DNS_TTL);
	CHECK(rd16(r + qlen + 10) == 4);
	CHECK(r[qlen + 12] == 127 && r[qlen + 13] == 0 && r[qlen + 14] == 0 && r[qlen + 15] == 1);

	/* AAAA query for localhost (case-insensitive) */
	qlen = hw_dns_build_query(q, sizeof(q), 0x5678, "LOCALHOST", 28);
	CHECK(qlen > 0);
	rlen = hw_localhost_dns_handle_query(q, qlen, r, sizeof(r));
	CHECK(rlen == qlen + 28);
	CHECK(rd16(r + 6) == 1);
	CHECK(rd16(r + qlen + 2) == 28);
	CHECK(rd16(r + qlen + 10) == 16);
	for (int i = 0; i < 15; i++) CHECK(r[qlen + 12 + i] == 0);
	CHECK(r[qlen + 12 + 15] == 1);

	/* Non-A/AAAA (HTTPS type 65) -> ignored (0 bytes) */
	qlen = hw_dns_build_query(q, sizeof(q), 0x1111, "sub.localhost", 65);
	CHECK(qlen > 0);
	CHECK(hw_localhost_dns_handle_query(q, qlen, r, sizeof(r)) == 0);

	/* Malformed short packet and QDCOUNT=0 -> ignored */
	CHECK(hw_localhost_dns_handle_query(q, 4, r, sizeof(r)) == 0);
	uint8_t zero_qd[12] = {0};
	CHECK(hw_localhost_dns_handle_query(zero_qd, sizeof(zero_qd), r, sizeof(r)) == 0);

	/* Compression pointer loop -> rejected safely */
	uint8_t loop_pkt[18] = {0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
	                        0x00, 0x00, 0x00, 0xc0, 0x0c, 0x00, 0x01, 0x00, 0x01};
	CHECK(hw_localhost_dns_handle_query(loop_pkt, sizeof(loop_pkt), r, sizeof(r)) == 0);

	/* Non-existent .invalid TLD -> NXDOMAIN (RCODE 3) */
	qlen = hw_dns_build_query(q, sizeof(q), 0xbeef, "nonexistent.example.invalid", 1);
	CHECK(qlen > 0);
	rlen = hw_localhost_dns_handle_query(q, qlen, r, sizeof(r));
	CHECK(rlen > 0);
	CHECK(rd16(r) == 0xbeef);
	CHECK((rd16(r + 2) & 0x000fu) == 3);

	printf("  [PASS] packet-level RFC 6761 A/AAAA, non-A/AAAA silence, malformed/loop safety, NXDOMAIN\n");
}

static void test_live_udp_server(void) {
	hw_localhost_dns *srv = hw_localhost_dns_start();
	CHECK(srv != NULL);
	uint16_t port = hw_localhost_dns_port(srv);
	CHECK(port > 0);
	CHECK(strncmp(hw_localhost_dns_addr(srv), "127.0.0.1:", 10) == 0);

	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	CHECK(fd >= 0);
	struct timeval tv = {2, 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

	struct sockaddr_in dst;
	memset(&dst, 0, sizeof(dst));
	dst.sin_family = AF_INET;
	dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	dst.sin_port = htons(port);

	uint8_t q[128], r[512];
	size_t qlen = hw_dns_build_query(q, sizeof(q), 0xabcd, "demo.test.localhost", 1);
	CHECK(qlen > 0);
	CHECK(sendto(fd, q, qlen, 0, (struct sockaddr *)&dst, sizeof(dst)) == (ssize_t)qlen);

	ssize_t n = recvfrom(fd, r, sizeof(r), 0, NULL, NULL);
	CHECK(n == (ssize_t)(qlen + 16));
	CHECK(rd16(r) == 0xabcd);
	CHECK(rd16(r + 6) == 1);
	CHECK(r[qlen + 12] == 127 && r[qlen + 15] == 1);

	close(fd);
	hw_localhost_dns_stop(srv);
	printf("  [PASS] live UDP responder on 127.0.0.1:%u\n", (unsigned)port);
}

int main(void) {
	printf("test_localhost_dns\n");
	test_rfc6761_packet_level();
	test_live_udp_server();
	printf("test_localhost_dns: ALL PASSED\n");
	return 0;
}
