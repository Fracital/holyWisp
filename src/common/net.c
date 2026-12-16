/*
 * holywisp/net.h implementation: sockets and address classification. The resolver is resolver.c.
 */
#include "holywisp/net.h"

#include "holywisp/hw.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>

int hw_socket_nb(int domain, int type, int protocol) {
	return hw_sys_socket(domain, type, protocol, 1);
}

int hw_accept_nb(int listen_fd, struct sockaddr_storage *addr, socklen_t *addr_len) {
	return hw_sys_accept(listen_fd, (struct sockaddr *)addr, addr_len);
}

int hw_listen_tcp(const char *host, uint16_t port, int reuseport, int backlog, uint16_t *bound_port) {
	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_flags = AI_PASSIVE | AI_NUMERICSERV;
	if (!host || !*host) {
		hints.ai_flags |= AI_ADDRCONFIG;
		host = NULL;
	}
	char service[8];
	snprintf(service, sizeof(service), "%u", port);
	struct addrinfo *res = NULL;
	int gai = getaddrinfo(host, service, &hints, &res);
	if (gai != 0) {
		errno = gai == EAI_SYSTEM ? errno : EINVAL;
		return -1;
	}
	// Prefer an IPv6 wildcard (dual-stack) when binding to every interface.
	struct addrinfo *pick = res;
	if (!host) {
		for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
			if (ai->ai_family == AF_INET6) {
				pick = ai;
				break;
			}
		}
	}
	int fd = -1;
	int saved = 0;
	for (struct addrinfo *ai = pick; ai; ai = ai->ai_next) {
		fd = hw_socket_nb(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (fd < 0) {
			saved = errno;
			continue;
		}
		int one = 1;
		setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
		if (reuseport) setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
		if (ai->ai_family == AF_INET6) {
			int zero = 0;
			setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof(zero));
		}
		if (bind(fd, ai->ai_addr, ai->ai_addrlen) == 0 && listen(fd, backlog) == 0) break;
		saved = errno;
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	if (fd < 0) {
		errno = saved ? saved : EADDRNOTAVAIL;
		return -1;
	}
	if (bound_port) {
		struct sockaddr_storage ss;
		memset(&ss, 0, sizeof(ss));
		socklen_t sl = sizeof(ss);
		if (getsockname(fd, (struct sockaddr *)&ss, &sl) == 0) *bound_port = hw_addr_port((struct sockaddr *)&ss);
	}
	return fd;
}

// Happy Eyeballs (RFC 8305) in its simple form: a new attempt starts CONNECT_STAGGER_MS after the
// last one (its Connection Attempt Delay) or as soon as the last one failed, the earlier ones stay
// in flight, and the first to connect wins. At most CONNECT_LIVE_MAX attempts at once, and
// hw_connect_tcp considers the first CONNECT_ADDRS_MAX addresses a name has.
#define CONNECT_STAGGER_MS 250
#define CONNECT_LIVE_MAX   8
#define CONNECT_ADDRS_MAX  32

int hw_bind_src_v4(int fd, uint32_t src) {
	if (!src) return 0;
	struct sockaddr_in local;
	memset(&local, 0, sizeof(local));
	local.sin_family = AF_INET;
	local.sin_addr.s_addr = src;
	local.sin_port = 0; // any: the kernel still picks a free port
	if (bind(fd, (struct sockaddr *)&local, sizeof(local)) != 0) return -1;
	return 0;
}

int hw_connect_tcp_list(const struct addrinfo *list, int timeout_ms) {
	struct pollfd live[CONNECT_LIVE_MAX];
	size_t nlive = 0;
	const struct addrinfo *next = list;
	uint64_t now = hw_now_ms();
	uint64_t deadline = timeout_ms < 0 ? UINT64_MAX : now + (uint64_t)timeout_ms;
	uint64_t next_at = now;
	int saved = ECONNREFUSED;
	int fd = -1;
	while (fd < 0) {
		now = hw_now_ms();
		if (now >= deadline) {
			if (nlive || next) saved = ETIMEDOUT;
			break;
		}
		// Start the next attempt when it is due, or at once when none is in flight.
		while (next && nlive < CONNECT_LIVE_MAX && (nlive == 0 || now >= next_at)) {
			const struct addrinfo *ai = next;
			next = next->ai_next;
			int s = hw_socket_nb(ai->ai_family, SOCK_STREAM, ai->ai_protocol);
			if (s < 0) {
				saved = errno;
				continue;
			}
			if (connect(s, ai->ai_addr, ai->ai_addrlen) == 0) {
				fd = s;
				break;
			}
			if (errno != EINPROGRESS) {
				saved = errno; // refused or unreachable at once: the next one goes now
				close(s);
				continue;
			}
			live[nlive].fd = s;
			live[nlive].events = POLLOUT;
			live[nlive].revents = 0;
			nlive++;
			next_at = now + CONNECT_STAGGER_MS;
			break;
		}
		if (fd >= 0) break;
		if (nlive == 0) {
			if (!next) break; // every address failed
			continue;
		}
		uint64_t until = next && nlive < CONNECT_LIVE_MAX ? HW_MIN(next_at, deadline) : deadline;
		int wait = until == UINT64_MAX ? -1 : (int)HW_MIN(until > now ? until - now : 0, (uint64_t)INT_MAX);
		int r = poll(live, (nfds_t)nlive, wait);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) {
			saved = errno;
			break;
		}
		for (size_t i = 0; i < nlive && fd < 0;) {
			if (!live[i].revents) {
				i++;
				continue;
			}
			int err = 0;
			socklen_t el = sizeof(err);
			if (getsockopt(live[i].fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0) err = errno;
			if (err == 0 && !(live[i].revents & (POLLERR | POLLHUP))) {
				fd = live[i].fd;
			} else {
				saved = err ? err : ECONNREFUSED;
				close(live[i].fd);
				next_at = now; // a failure starts the next attempt at once
			}
			live[i] = live[--nlive];
		}
	}
	for (size_t i = 0; i < nlive; i++) close(live[i].fd);
	if (fd < 0) {
		errno = saved;
		return -1;
	}
	// The client is blocking by design; the socket came back non-blocking from hw_socket_nb.
	int fl = fcntl(fd, F_GETFL, 0);
	fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
	return fd;
}

int hw_connect_tcp(const char *host, uint16_t port, int timeout_ms) {
	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_flags = AI_NUMERICSERV;
	char service[8];
	snprintf(service, sizeof(service), "%u", port);
	struct addrinfo *res = NULL;
	if (getaddrinfo(host, service, &hints, &res) != 0) {
		errno = EHOSTUNREACH;
		return -1;
	}
	// The resolver's order, with the families taking turns (RFC 8305 section 4), so a family that
	// is broken here costs one stagger and not every address it has. Copies, relinked: the
	// resolver's own list is freed as it was made.
	struct addrinfo order[CONNECT_ADDRS_MAX];
	size_t n = 0;
	const struct addrinfo *v6 = res, *other = res;
	for (;;) {
		while (v6 && v6->ai_family != AF_INET6) v6 = v6->ai_next;
		while (other && other->ai_family == AF_INET6) other = other->ai_next;
		if (!v6 && !other) break;
		// Whichever family the resolver put first goes first in each pair.
		const struct addrinfo *pair[2] = {v6, other};
		if (res->ai_family != AF_INET6) {
			pair[0] = other;
			pair[1] = v6;
		}
		for (int k = 0; k < 2; k++) {
			if (pair[k] && n < CONNECT_ADDRS_MAX) {
				order[n] = *pair[k];
				order[n].ai_next = NULL;
				if (n) order[n - 1].ai_next = &order[n];
				n++;
			}
		}
		if (v6) v6 = v6->ai_next;
		if (other) other = other->ai_next;
	}
	int fd = hw_connect_tcp_list(n ? order : NULL, timeout_ms);
	int saved = errno;
	freeaddrinfo(res);
	errno = saved;
	return fd;
}

// Whether the last label of host is a number: all digits, or hexadecimal behind "0x". Such a name
// is an address to every resolver's inet_aton ("0x7f.1", "2130706433", "0x8.0x8.0x8.0x8"), never
// a name in the DNS, whose top-level labels are not numeric. One trailing dot is not a label.
static int ends_in_number(const char *host) {
	size_t n = strlen(host);
	if (n > 0 && host[n - 1] == '.') n--;
	size_t start = n;
	while (start > 0 && host[start - 1] != '.') start--;
	const char *label = host + start;
	size_t len = n - start;
	if (len == 0) return 0;
	if (len >= 2 && label[0] == '0' && (label[1] == 'x' || label[1] == 'X')) {
		for (size_t i = 2; i < len; i++) {
			if (!isxdigit((unsigned char)label[i])) return 0;
		}
		return 1;
	}
	for (size_t i = 0; i < len; i++) {
		if (label[i] < '0' || label[i] > '9') return 0;
	}
	return 1;
}

// Fast single-pass strict canonical IPv4 dotted-quad parser (no leading zeros, 4 octets 0..255).
// Avoids 128-byte memset + inet_pton + inet_ntop + strcmp on every numeric IPv4 connect.
static int parse_ipv4_canonical(const char *s, struct in_addr *addr) {
	uint8_t oct[4];
	const char *p = s;
	for (int i = 0; i < 4; i++) {
		if (*p < '0' || *p > '9') return 0;
		unsigned v = (unsigned)(*p++ - '0');
		if (v == 0) {
			// Leading zero is only canonical when the octet is literally "0".
			if (*p >= '0' && *p <= '9') return 0;
		} else {
			while (*p >= '0' && *p <= '9') {
				v = v * 10u + (unsigned)(*p++ - '0');
				if (v > 255u) return 0;
			}
		}
		oct[i] = (uint8_t)v;
		if (i < 3) {
			if (*p != '.') return 0;
			p++;
		}
	}
	if (*p != '\0') return 0;
	memcpy(&addr->s_addr, oct, 4);
	return 1;
}

// Whether host holds only what an IPv6 address is written with: no zone ("%eth0"), no spaces.
static int v6_chars_only(const char *host) {
	for (const char *c = host; *c; c++) {
		if (!isxdigit((unsigned char)*c) && *c != ':' && *c != '.') return 0;
	}
	return 1;
}

int hw_addr_parse(const char *host, uint16_t port, struct sockaddr_storage *out, socklen_t *out_len) {
	char tmp[INET6_ADDRSTRLEN + 2];
	size_t n = strlen(host);
	int bracketed = 0;
	if (n >= 2 && host[0] == '[' && host[n - 1] == ']') {
		if (n - 2 >= sizeof(tmp)) return -1;
		memcpy(tmp, host + 1, n - 2);
		tmp[n - 2] = '\0';
		host = tmp;
		bracketed = 1;
	}
	struct sockaddr_in *v4 = (struct sockaddr_in *)out;
	struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)out;
	// Fast path for canonical IPv4 literals (only zeroes the 16-byte sockaddr_in).
	if (host[0] >= '0' && host[0] <= '9') {
		struct in_addr a4;
		if (parse_ipv4_canonical(host, &a4)) {
			memset(v4, 0, sizeof(*v4));
			v4->sin_family = AF_INET;
			v4->sin_port = htons(port);
			v4->sin_addr = a4;
			*out_len = sizeof(*v4);
			return 1;
		}
	}
	if (v6_chars_only(host)) {
		struct in6_addr a6;
		if (inet_pton(AF_INET6, host, &a6) == 1) {
			memset(v6, 0, sizeof(*v6));
			v6->sin6_family = AF_INET6;
			v6->sin6_port = htons(port);
			v6->sin6_addr = a6;
			*out_len = sizeof(*v6);
			return 1;
		}
	}
	// Brackets around something that is not an address, a stray colon, or a name that ends in a
	// number: a malformed literal rather than a hostname. The last one matters most. A resolver
	// reads such a name as an address without asking the DNS (one to four parts, each decimal,
	// octal or hexadecimal), so handing it on as a hostname would connect to an address that was
	// never checked as a literal.
	if (bracketed) return -1;
	if (strchr(host, ':')) return -1;
	if (ends_in_number(host)) return -1;
	// Nor is anything with a space or a control byte in it a name. Some resolvers stop reading
	// a number at the first whitespace and take what stood before it ("0x7f.1 x").
	for (const char *c = host; *c; c++) {
		if ((unsigned char)*c <= 0x20 || *c == 0x7f) return -1;
	}
	return 0;
}

int hw_addr_parse_endpoint(const char *spec, uint16_t default_port, struct sockaddr_storage *out, socklen_t *out_len) {
	char host[INET6_ADDRSTRLEN + 2];
	const char *port_s = NULL;
	size_t hl;
	int bracketed = spec[0] == '[';
	if (bracketed) {
		const char *close = strchr(spec, ']');
		if (!close) return -1;
		hl = (size_t)(close - spec) + 1; // the brackets go to hw_addr_parse with the address
		if (close[1] == ':') {
			port_s = close + 2;
		} else if (close[1]) {
			return -1;
		}
	} else {
		const char *colon = strchr(spec, ':');
		if (colon && strchr(colon + 1, ':')) return -1; // IPv6 without brackets
		hl = colon ? (size_t)(colon - spec) : strlen(spec);
		if (colon) port_s = colon + 1;
	}
	if (hl == 0 || hl >= sizeof(host)) return -1;
	memcpy(host, spec, hl);
	host[hl] = '\0';
	uint16_t port = default_port;
	if (port_s) {
		unsigned long p = 0;
		size_t digits = 0;
		for (const char *c = port_s; *c; c++, digits++) {
			if (*c < '0' || *c > '9' || digits >= 5) return -1;
			p = p * 10 + (unsigned long)(*c - '0');
		}
		if (digits == 0 || p == 0 || p > 65535) return -1;
		port = (uint16_t)p;
	}
	if (hw_addr_parse(host, port, out, out_len) != 1) return -1;
	if (bracketed != (out->ss_family == AF_INET6)) return -1;
	return 0;
}

uint16_t hw_addr_port(const struct sockaddr *sa) {
	if (sa->sa_family == AF_INET) return ntohs(((const struct sockaddr_in *)sa)->sin_port);
	if (sa->sa_family == AF_INET6) return ntohs(((const struct sockaddr_in6 *)sa)->sin6_port);
	return 0;
}

const char *hw_addr_str(const struct sockaddr *sa, char *buf, size_t cap) {
	char ip[INET6_ADDRSTRLEN] = "?";
	if (sa->sa_family == AF_INET) {
		inet_ntop(AF_INET, &((const struct sockaddr_in *)sa)->sin_addr, ip, sizeof(ip));
		snprintf(buf, cap, "%s:%u", ip, hw_addr_port(sa));
	} else if (sa->sa_family == AF_INET6) {
		inet_ntop(AF_INET6, &((const struct sockaddr_in6 *)sa)->sin6_addr, ip, sizeof(ip));
		snprintf(buf, cap, "[%s]:%u", ip, hw_addr_port(sa));
	} else {
		snprintf(buf, cap, "<af %d>", sa->sa_family);
	}
	return buf;
}

static enum hw_addr_class classify_v4(uint32_t a) {
	uint8_t b0 = (uint8_t)(a >> 24), b1 = (uint8_t)(a >> 16), b2 = (uint8_t)(a >> 8);
	if (a == 0xFFFFFFFFu) return HW_ADDR_MULTICAST; // limited broadcast
	if (b0 == 0) return HW_ADDR_UNSPECIFIED;
	if (b0 == 127) return HW_ADDR_LOOPBACK;
	// Cloud metadata (IMDS) endpoints are always reserved so allow-private and allow-link-local
	// cannot expose instance credentials (169.254.169.254, 169.254.170.2, 100.100.100.200).
	if (a == 0xA9FEA9FEu || a == 0xA9FEAA02u || a == 0x646464C8u) return HW_ADDR_RESERVED;
	if (b0 == 10) return HW_ADDR_PRIVATE;
	if (b0 == 172 && (b1 & 0xF0) == 16) return HW_ADDR_PRIVATE;
	if (b0 == 192 && b1 == 168) return HW_ADDR_PRIVATE;
	if (b0 == 100 && (b1 & 0xC0) == 64) return HW_ADDR_PRIVATE; // CGNAT
	if (b0 == 169 && b1 == 254) return HW_ADDR_LINK_LOCAL;
	if (b0 >= 224 && b0 <= 239) return HW_ADDR_MULTICAST;
	if (b0 >= 240) return HW_ADDR_RESERVED;
	if (b0 == 192 && b1 == 0 && b2 == 0) return HW_ADDR_RESERVED;     // IETF protocol assignments
	if (b0 == 192 && b1 == 0 && b2 == 2) return HW_ADDR_RESERVED;     // TEST-NET-1
	if (b0 == 192 && b1 == 88 && b2 == 99) return HW_ADDR_RESERVED;   // 6to4 relay anycast, deprecated
	if (b0 == 198 && b1 == 51 && b2 == 100) return HW_ADDR_RESERVED;  // TEST-NET-2
	if (b0 == 203 && b1 == 0 && b2 == 113) return HW_ADDR_RESERVED;   // TEST-NET-3
	if (b0 == 198 && (b1 == 18 || b1 == 19)) return HW_ADDR_RESERVED; // benchmarking
	return HW_ADDR_PUBLIC;
}

// An IPv4 address carried inside an IPv6 one by a translation or tunnelling scheme: the packet
// ends up at the IPv4 address, so that is what the policy is about. A public one is still not a
// public IPv6 destination (nothing routes these prefixes for a stranger), so it is reserved.
static enum hw_addr_class classify_wrapped(const uint8_t *v4) {
	enum hw_addr_class c = classify_v4((uint32_t)v4[0] << 24 | (uint32_t)v4[1] << 16 | (uint32_t)v4[2] << 8 | v4[3]);
	return c == HW_ADDR_PUBLIC ? HW_ADDR_RESERVED : c;
}

enum hw_addr_class hw_addr_classify(const struct sockaddr *sa) {
	if (sa->sa_family == AF_INET) {
		return classify_v4(ntohl(((const struct sockaddr_in *)sa)->sin_addr.s_addr));
	}
	if (sa->sa_family != AF_INET6) return HW_ADDR_RESERVED;
	const uint8_t *a = ((const struct sockaddr_in6 *)sa)->sin6_addr.s6_addr;
	static const uint8_t zero[15] = {0};
	if (memcmp(a, zero, 15) == 0) return a[15] == 1 ? HW_ADDR_LOOPBACK : HW_ADDR_UNSPECIFIED;
	// ::ffff:a.b.c.d is the IPv4 address itself, public ones included: a dual-stack socket
	// connects to it over IPv4.
	static const uint8_t mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
	if (memcmp(a, mapped, 12) == 0) {
		return classify_v4((uint32_t)a[12] << 24 | (uint32_t)a[13] << 16 | (uint32_t)a[14] << 8 | a[15]);
	}
	// The other forms that wrap an IPv4 address in the last 32 bits: 64:ff9b::/96 (NAT64),
	// ::a.b.c.d (deprecated compatible) and ::ffff:0:a.b.c.d (IPv4-translated, RFC 2765).
	static const uint8_t nat64[12] = {0, 0x64, 0xff, 0x9b, 0, 0, 0, 0, 0, 0, 0, 0};
	static const uint8_t translated[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 0, 0};
	if (memcmp(a, nat64, 12) == 0 || memcmp(a, zero, 12) == 0 || memcmp(a, translated, 12) == 0) {
		return classify_wrapped(a + 12);
	}
	if (a[0] == 0xff) return HW_ADDR_MULTICAST;
	// An ISATAP interface id (RFC 5214: 0000:5efe or 0200:5efe, then the IPv4 address) under any
	// prefix, link-local and private ones included: a host with such an interface tunnels the
	// packet to the IPv4 address, so that address decides before the prefix does.
	if ((a[8] & 0xfd) == 0 && a[9] == 0 && a[10] == 0x5e && a[11] == 0xfe) return classify_wrapped(a + 12);
	// IPv6 cloud IMDS endpoints (AWS EC2 fd00:ec2::254, link-local fe80::a9fe:a9fe) are always reserved.
	static const uint8_t aws_imds_v6[16] = {0xfd, 0x00, 0x0e, 0xc2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x02, 0x54};
	static const uint8_t ll_imds_v6[16] = {0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xa9, 0xfe, 0xa9, 0xfe};
	if (memcmp(a, aws_imds_v6, 16) == 0 || memcmp(a, ll_imds_v6, 16) == 0) return HW_ADDR_RESERVED;
	if ((a[0] & 0xfe) == 0xfc) return HW_ADDR_PRIVATE;                    // fc00::/7 ULA
	if (a[0] == 0xfe && (a[1] & 0xc0) == 0x80) return HW_ADDR_LINK_LOCAL; // fe80::/10
	// Global unicast is 2000::/3 and nothing else. What is left outside it is unassigned or set
	// aside: 64:ff9b:1::/48 (local-use NAT64, whose IPv4 address sits at a place only its operator
	// knows), 100::/64 (discard), 5f00::/16 (SRv6 SIDs), fec0::/10 (site-local) and the rest.
	if ((a[0] & 0xe0) != 0x20) return HW_ADDR_RESERVED;
	if (a[0] == 0x20 && a[1] == 0x02) return classify_wrapped(a + 2); // 2002::/16, 6to4
	// 2001::/23, the IETF protocol assignments: Teredo (2001::/32), benchmarking (2001:2::/48),
	// ORCHID (2001:10::/28, 2001:20::/28) and smaller ones, none of them a host to relay to.
	if (a[0] == 0x20 && a[1] == 0x01 && a[2] <= 0x01) return HW_ADDR_RESERVED;
	if (a[0] == 0x20 && a[1] == 0x01 && a[2] == 0x0d && a[3] == 0xb8) return HW_ADDR_RESERVED; // 2001:db8::/32
	if (a[0] == 0x3f && a[1] == 0xff && (a[2] & 0xf0) == 0) return HW_ADDR_RESERVED;           // 3fff::/20
	return HW_ADDR_PUBLIC;
}

const char *hw_addr_class_str(enum hw_addr_class c) {
	switch (c) {
	case HW_ADDR_PUBLIC:
		return "public";
	case HW_ADDR_LOOPBACK:
		return "loopback";
	case HW_ADDR_PRIVATE:
		return "private";
	case HW_ADDR_LINK_LOCAL:
		return "link-local";
	case HW_ADDR_UNSPECIFIED:
		return "unspecified";
	case HW_ADDR_MULTICAST:
		return "multicast";
	case HW_ADDR_RESERVED:
		return "reserved";
	}
	return "?";
}

void hw_tcp_tune(int fd, int nodelay) {
	int one = 1;
	if (nodelay) setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
	hw_sys_keepalive(fd, 60, 15, 4);
}
