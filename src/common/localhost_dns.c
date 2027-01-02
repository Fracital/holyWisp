/*
 * common/localhost_dns.c - Loopback UDP DNS responder for RFC 6761 `*.localhost`
 * and system getaddrinfo() resolution.
 */
#include "holywisp/localhost_dns.h"

#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

// Locale-independent ASCII lowercase table.
static const uint8_t k_lower[256] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
    0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,
    0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f,
    0x40, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',
    'p',  'q',  'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x5b, 0x5c, 0x5d, 0x5e, 0x5f,
    0x60, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',
    'p',  'q',  'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x7b, 0x7c, 0x7d, 0x7e, 0x7f,
    0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f,
    0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f,
    0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf,
    0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf,
    0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xcb, 0xcc, 0xcd, 0xce, 0xcf,
    0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf,
    0xe0, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xed, 0xee, 0xef,
    0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
};

struct hw_localhost_dns {
	int fd;
	uint16_t port;
	char addr[32];
	volatile int stop;
	pthread_t thread;
	int thread_started;
};

typedef struct dns_question {
	char name[256];
	size_t name_len;
	uint16_t qtype;
	size_t end_off;
} dns_question;

static uint16_t read_u16be(const uint8_t *p) {
	return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static void write_u16be(uint8_t *p, uint16_t v) {
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)(v & 0xffu);
}

static void write_u32be(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)((v >> 16) & 0xffu);
	p[2] = (uint8_t)((v >> 8) & 0xffu);
	p[3] = (uint8_t)(v & 0xffu);
}

/*
 * Parse a single DNS question section with compression pointer support (up to 16 hops).
 * Returns 0 on success, -1 if malformed or QDCOUNT != 1.
 */
static int parse_question(const uint8_t *buf, size_t len, dns_question *out) {
	if (!buf || !out || len < 12) return -1;
	if (read_u16be(buf + 4) != 1) return -1;

	size_t offset = 12;
	size_t end = 12;
	int hops = 0;
	int jumped = 0;
	size_t name_len = 0;
	out->name[0] = '\0';

	while (offset < len && hops < 16) {
		uint8_t label_len = buf[offset];
		if (label_len == 0) {
			if (!jumped) end = offset + 1;
			break;
		}
		if ((label_len & 0xc0u) == 0xc0u) {
			if (offset + 1 >= len) return -1;
			if (!jumped) end = offset + 2;
			jumped = 1;
			size_t ptr = (size_t)(((uint16_t)(label_len & 0x3fu) << 8) | buf[offset + 1]);
			// Never jump into the 12-byte DNS header, onto ourselves, or past the packet.
			if (ptr < 12 || ptr >= len || ptr == offset) return -1;
			offset = ptr;
			hops++;
			continue;
		}
		if (label_len & 0xc0u) return -1;
		offset++;
		if (offset + label_len > len) return -1;
		if (name_len > 0) {
			if (name_len + 1 >= sizeof(out->name)) return -1;
			out->name[name_len++] = '.';
		}
		if (name_len + label_len >= sizeof(out->name)) return -1;
		for (uint8_t i = 0; i < label_len; i++) {
			out->name[name_len++] = (char)k_lower[buf[offset + i]];
		}
		out->name[name_len] = '\0';
		offset += label_len;
		if (!jumped) end = offset;
	}

	if (offset >= len || buf[offset] != 0) return -1;
	if (!jumped) end = offset + 1;
	if (end + 4 > len) return -1;

	/* Strip trailing dot if present. */
	while (name_len > 0 && out->name[name_len - 1] == '.') {
		out->name[--name_len] = '\0';
	}

	out->name_len = name_len;
	out->qtype = read_u16be(buf + end);
	out->end_off = end + 4;
	return 0;
}

static int is_rfc6761_localhost(const char *name, size_t nlen) {
	if (!name || nlen < 9) return 0;
	if (nlen == 9) return memcmp(name, "localhost", 9) == 0;
	return nlen > 10 && memcmp(name + nlen - 10, ".localhost", 10) == 0;
}

static size_t build_nxdomain(const uint8_t *query, size_t query_len, uint8_t *out, size_t out_cap) {
	size_t n = query_len;
	if (n > HW_LOCALHOST_DNS_UDP_MAX) n = HW_LOCALHOST_DNS_UDP_MAX;
	if (n > out_cap || n < 12) return 0;
	memcpy(out, query, n);
	uint16_t rd = (uint16_t)(read_u16be(query + 2) & 0x0100u);
	write_u16be(out + 2, (uint16_t)(0x8183u | rd));
	return n;
}

static size_t build_reply(const uint8_t *query, const dns_question *q, const uint8_t *addrs, size_t addr_count,
                          size_t addr_width, uint8_t *out, size_t out_cap) {
	size_t max_len = out_cap < HW_LOCALHOST_DNS_UDP_MAX ? out_cap : HW_LOCALHOST_DNS_UDP_MAX;
	if (q->end_off > max_len) return 0;

	size_t fit = 0;
	size_t size = q->end_off;
	while (fit < addr_count) {
		if (size + 12 + addr_width > max_len) break;
		size += 12 + addr_width;
		fit++;
	}

	memcpy(out, query, q->end_off);
	uint16_t rd = (uint16_t)(read_u16be(query + 2) & 0x0100u);
	/* Standard response, recursion available, preserve RD bit. */
	write_u16be(out + 2, (uint16_t)(0x8180u | rd));
	write_u16be(out + 4, 1);
	write_u16be(out + 6, (uint16_t)fit);
	write_u16be(out + 8, 0);
	write_u16be(out + 10, 0);

	size_t off = q->end_off;
	for (size_t i = 0; i < fit; i++) {
		write_u16be(out + off, 0xc00cu);
		write_u16be(out + off + 2, q->qtype);
		write_u16be(out + off + 4, 1); /* IN */
		write_u32be(out + off + 6, HW_LOCALHOST_DNS_TTL);
		write_u16be(out + off + 10, (uint16_t)addr_width);
		off += 12;
		memcpy(out + off, addrs + i * addr_width, addr_width);
		off += addr_width;
	}
	return off;
}

size_t hw_localhost_dns_handle_query(const uint8_t *query, size_t query_len, uint8_t *out, size_t out_cap) {
	if (!query || !out || out_cap < 12) return 0;
	dns_question q;
	if (parse_question(query, query_len, &q) != 0) return 0;
	if (q.qtype != 1 && q.qtype != 28) return 0;

	int want_v6 = (q.qtype == 28);
	size_t width = want_v6 ? 16 : 4;
	uint8_t addrs[32 * 16];
	size_t addr_count = 0;

	/* RFC 6761: localhost and *.localhost always resolve to loopback. */
	if (is_rfc6761_localhost(q.name, q.name_len)) {
		if (want_v6) {
			memset(addrs, 0, 16);
			addrs[15] = 1;
		} else {
			addrs[0] = 127;
			addrs[1] = 0;
			addrs[2] = 0;
			addrs[3] = 1;
		}
		addr_count = 1;
		return build_reply(query, &q, addrs, addr_count, width, out, out_cap);
	}

	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	struct addrinfo *res = NULL;
	int gai = getaddrinfo(q.name, NULL, &hints, &res);
	if (gai != 0) {
		if (gai == EAI_NONAME) return build_nxdomain(query, query_len, out, out_cap);
#ifdef EAI_NODATA
		if (gai == EAI_NODATA) return build_reply(query, &q, addrs, 0, width, out, out_cap);
#endif
		return 0;
	}

	for (struct addrinfo *ai = res; ai && addr_count < 32; ai = ai->ai_next) {
		const uint8_t *raw = NULL;
		if (!want_v6 && ai->ai_family == AF_INET) {
			const struct sockaddr_in *sin = (const struct sockaddr_in *)ai->ai_addr;
			raw = (const uint8_t *)&sin->sin_addr.s_addr;
		} else if (want_v6 && ai->ai_family == AF_INET6) {
			const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *)ai->ai_addr;
			raw = sin6->sin6_addr.s6_addr;
		} else {
			continue;
		}
		/* Deduplicate identical addresses in the answer. */
		int dup = 0;
		for (size_t i = 0; i < addr_count; i++) {
			if (memcmp(addrs + i * width, raw, width) == 0) {
				dup = 1;
				break;
			}
		}
		if (!dup) {
			memcpy(addrs + addr_count * width, raw, width);
			addr_count++;
		}
	}
	freeaddrinfo(res);
	return build_reply(query, &q, addrs, addr_count, width, out, out_cap);
}

static void *dns_server_main(void *arg) {
	hw_localhost_dns *srv = (hw_localhost_dns *)arg;
	uint8_t rx[1500];
	uint8_t tx[HW_LOCALHOST_DNS_UDP_MAX];
	while (!srv->stop) {
		struct pollfd pfd = {srv->fd, POLLIN, 0};
		int pr = poll(&pfd, 1, 100);
		if (pr <= 0) continue;
		if (!(pfd.revents & POLLIN)) continue;
		struct sockaddr_storage from;
		socklen_t flen = sizeof(from);
		ssize_t n = recvfrom(srv->fd, rx, sizeof(rx), 0, (struct sockaddr *)&from, &flen);
		if (n <= 0) continue;
		size_t rlen = hw_localhost_dns_handle_query(rx, (size_t)n, tx, sizeof(tx));
		if (rlen > 0) {
			(void)sendto(srv->fd, tx, rlen, 0, (struct sockaddr *)&from, flen);
		}
	}
	return NULL;
}

hw_localhost_dns *hw_localhost_dns_start(void) {
	hw_localhost_dns *srv = calloc(1, sizeof(*srv));
	if (!srv) return NULL;
	srv->fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (srv->fd < 0) {
		free(srv);
		return NULL;
	}
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = 0;
	if (bind(srv->fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
		close(srv->fd);
		free(srv);
		return NULL;
	}
	socklen_t slen = sizeof(sin);
	if (getsockname(srv->fd, (struct sockaddr *)&sin, &slen) != 0) {
		close(srv->fd);
		free(srv);
		return NULL;
	}
	srv->port = ntohs(sin.sin_port);
	snprintf(srv->addr, sizeof(srv->addr), "127.0.0.1:%u", (unsigned)srv->port);

	if (pthread_create(&srv->thread, NULL, dns_server_main, srv) != 0) {
		close(srv->fd);
		free(srv);
		return NULL;
	}
	srv->thread_started = 1;
	return srv;
}

uint16_t hw_localhost_dns_port(const hw_localhost_dns *srv) {
	return srv ? srv->port : 0;
}

const char *hw_localhost_dns_addr(const hw_localhost_dns *srv) {
	return srv ? srv->addr : "";
}

void hw_localhost_dns_stop(hw_localhost_dns *srv) {
	if (!srv) return;
	srv->stop = 1;
	if (srv->thread_started) pthread_join(srv->thread, NULL);
	if (srv->fd >= 0) close(srv->fd);
	free(srv);
}
