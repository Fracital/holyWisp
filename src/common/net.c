/*
 * holywisp/net.h implementation: sockets and address classification. The resolver is resolver.c.
 */
#include "holywisp/net.h"

#include "holywisp/hw.h"
#include "holywisp/sys.h"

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

static inline char *fmt_u16(char *p, uint16_t v);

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
	char *sp = fmt_u16(service, port);
	*sp = '\0';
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
	char *sp = fmt_u16(service, port);
	*sp = '\0';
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

// Byte classification LUT for hw_addr_parse / hw_addr_parse_endpoint (avoids locale-dependent ctype).
enum {
	ADDR_CHR_BAD = 1u << 0,   // <= 0x20 or 0x7f
	ADDR_CHR_DEC = 1u << 1,   // '0'..'9'
	ADDR_CHR_HEX = 1u << 2,   // '0'..'9', 'a'..'f', 'A'..'F'
	ADDR_CHR_DOT = 1u << 3,   // '.'
	ADDR_CHR_COLON = 1u << 4, // ':'
	ADDR_CHR_NONV6 = 1u << 5, // not in [0-9a-fA-F:.]
	ADDR_CHR_V6 = ADDR_CHR_HEX | ADDR_CHR_DOT | ADDR_CHR_COLON
};

#define N ADDR_CHR_NONV6
#define B (ADDR_CHR_BAD | ADDR_CHR_NONV6)
#define D (ADDR_CHR_DEC | ADDR_CHR_HEX)
#define H ADDR_CHR_HEX
static const uint8_t ADDR_CHAR_LUT[256] = {
    // 0x00..0x20: control chars + space
    B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B, B,
    // 0x21..0x2d
    N, N, N, N, N, N, N, N, N, N, N, N, N,
    // 0x2e '.' , 0x2f '/'
    ADDR_CHR_DOT, N,
    // 0x30..0x39 '0'..'9'
    D, D, D, D, D, D, D, D, D, D,
    // 0x3a ':' , 0x3b..0x40
    ADDR_CHR_COLON, N, N, N, N, N, N,
    // 0x41..0x46 'A'..'F'
    H, H, H, H, H, H,
    // 0x47..0x60
    N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N,
    // 0x61..0x66 'a'..'f'
    H, H, H, H, H, H,
    // 0x67..0x7e
    N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N,
    // 0x7f DEL
    B,
    // 0x80..0xff
    N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N,
    N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N,
    N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N,
    N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N, N,
};
#undef N
#undef B
#undef D
#undef H

// Whether the last label of host[0..n) is a number: all digits, or hexadecimal behind "0x". Such a
// name is an address to every resolver's inet_aton ("0x7f.1", "2130706433", "0x8.0x8.0x8.0x8"),
// never a name in the DNS, whose top-level labels are not numeric. One trailing dot is not a label.
static inline int ends_in_number_len(const char *host, size_t n) {
	if (n > 0 && host[n - 1] == '.') n--;
	if (n == 0) return 0;
	unsigned char last = (unsigned char)host[n - 1];
	// Fast reject: almost all DNS TLDs end in a non-hex letter (neither [0-9a-fA-F] nor 'x'/'X').
	if (__builtin_expect(!(ADDR_CHAR_LUT[last] & ADDR_CHR_HEX) && last != 'x' && last != 'X', 1)) return 0;
	size_t start = n;
	while (start > 0 && host[start - 1] != '.') start--;
	const char *label = host + start;
	size_t len = n - start;
	if (len == 0) return 0;
	if (len >= 2 && label[0] == '0' && (label[1] == 'x' || label[1] == 'X')) {
		for (size_t i = 2; i < len; i++) {
			if (!(ADDR_CHAR_LUT[(unsigned char)label[i]] & ADDR_CHR_HEX)) return 0;
		}
		return 1;
	}
	for (size_t i = 0; i < len; i++) {
		if (!(ADDR_CHAR_LUT[(unsigned char)label[i]] & ADDR_CHR_DEC)) return 0;
	}
	return 1;
}

// Fast single-pass strict canonical IPv4 dotted-quad parser (no leading zeros, 4 octets 0..255).
// Avoids 128-byte memset + inet_pton + inet_ntop + strcmp on every numeric IPv4 connect.
static inline int parse_ipv4_canonical(const char *s, struct in_addr *addr) {
	uint8_t oct[4];
	const unsigned char *p = (const unsigned char *)s;
	for (int i = 0; i < 4; i++) {
		unsigned d = (unsigned)(*p - '0');
		if (d > 9u) return 0;
		p++;
		unsigned v = d;
		if (v == 0) {
			// Leading zero is only canonical when the octet is literally "0".
			if ((unsigned)(*p - '0') <= 9u) return 0;
		} else {
			d = (unsigned)(*p - '0');
			if (d <= 9u) {
				v = v * 10u + d;
				p++;
				d = (unsigned)(*p - '0');
				if (d <= 9u) {
					v = v * 10u + d;
					if (v > 255u) return 0;
					p++;
					if ((unsigned)(*p - '0') <= 9u) return 0;
				}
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
static inline int v6_chars_only(const char *host) {
	for (const unsigned char *c = (const unsigned char *)host; *c; c++) {
		if (!(ADDR_CHAR_LUT[*c] & ADDR_CHR_V6)) return 0;
	}
	return 1;
}

int hw_addr_parse(const char *host, uint16_t port, struct sockaddr_storage *out, socklen_t *out_len) {
	char tmp[INET6_ADDRSTRLEN + 2];
	int bracketed = 0;
	if (host[0] == '[') {
		size_t n = strlen(host);
		if (n >= 2 && host[n - 1] == ']') {
			if (n - 2 >= sizeof(tmp)) return -1;
			memcpy(tmp, host + 1, n - 2);
			tmp[n - 2] = '\0';
			host = tmp;
			bracketed = 1;
		}
	}
	struct sockaddr_in *v4 = (struct sockaddr_in *)out;
	struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)out;
	// Fast path for canonical IPv4 literals (only zeroes the 16-byte sockaddr_in).
	if ((unsigned)(host[0] - '0') <= 9u) {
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
	// Single-pass branchless LUT scan: simultaneously checks control/space bytes, colon presence,
	// IPv6-only character set, and captures length for ends_in_number_len.
	uint8_t seen = 0;
	const unsigned char *p = (const unsigned char *)host;
	while (*p) seen |= ADDR_CHAR_LUT[*p++];
	if (__builtin_expect((seen & ADDR_CHR_BAD) != 0, 0)) return -1;
	size_t len = (size_t)((const char *)p - host);
	if (__builtin_expect((seen & ADDR_CHR_COLON) != 0, 0)) {
		if (!(seen & ADDR_CHR_NONV6)) {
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
		return -1;
	}
	// Brackets around something that is not an address, or a name that ends in a number: a
	// malformed literal rather than a hostname. The last one matters most. A resolver reads such
	// a name as an address without asking the DNS (one to four parts, each decimal, octal or
	// hexadecimal), so handing it on as a hostname would connect to an address that was never
	// checked as a literal.
	if (bracketed) return -1;
	if (ends_in_number_len(host, len)) return -1;
	return 0;
}

static inline int parse_port_str(const char *port_s, uint16_t *out_port) {
	unsigned long p = 0;
	size_t digits = 0;
	for (const char *c = port_s; *c; c++, digits++) {
		unsigned d = (unsigned)(*c - '0');
		if (d > 9u || digits >= 5) return -1;
		p = p * 10 + d;
	}
	if (digits == 0 || p == 0 || p > 65535) return -1;
	*out_port = (uint16_t)p;
	return 0;
}

int hw_addr_parse_endpoint(const char *spec, uint16_t default_port, struct sockaddr_storage *out, socklen_t *out_len) {
	// Zero-copy fast path for canonical IPv4[:port].
	if ((unsigned)(spec[0] - '0') <= 9u) {
		uint8_t oct[4];
		const unsigned char *p = (const unsigned char *)spec;
		int ok = 1;
		for (int i = 0; i < 4; i++) {
			unsigned d = (unsigned)(*p - '0');
			if (d > 9u) {
				ok = 0;
				break;
			}
			p++;
			unsigned v = d;
			if (v == 0) {
				if ((unsigned)(*p - '0') <= 9u) {
					ok = 0;
					break;
				}
			} else {
				d = (unsigned)(*p - '0');
				if (d <= 9u) {
					v = v * 10u + d;
					p++;
					d = (unsigned)(*p - '0');
					if (d <= 9u) {
						v = v * 10u + d;
						if (v > 255u) {
							ok = 0;
							break;
						}
						p++;
						if ((unsigned)(*p - '0') <= 9u) {
							ok = 0;
							break;
						}
					}
				}
			}
			oct[i] = (uint8_t)v;
			if (i < 3) {
				if (*p != '.') {
					ok = 0;
					break;
				}
				p++;
			}
		}
		if (ok && (*p == '\0' || *p == ':')) {
			uint16_t port = default_port;
			if (*p == ':') {
				if (parse_port_str((const char *)(p + 1), &port) != 0) return -1;
			}
			struct sockaddr_in *v4 = (struct sockaddr_in *)out;
			memset(v4, 0, sizeof(*v4));
			v4->sin_family = AF_INET;
			v4->sin_port = htons(port);
			memcpy(&v4->sin_addr.s_addr, oct, 4);
			*out_len = sizeof(*v4);
			return 0;
		}
		return -1;
	}
	if (spec[0] != '[') return -1;
	char host[INET6_ADDRSTRLEN + 2];
	const char *close = strchr(spec + 1, ']');
	if (!close) return -1;
	size_t hl = (size_t)(close - (spec + 1));
	if (hl == 0 || hl >= sizeof(host)) return -1;
	uint16_t port = default_port;
	if (close[1] == ':') {
		if (parse_port_str(close + 2, &port) != 0) return -1;
	} else if (close[1]) {
		return -1;
	}
	memcpy(host, spec + 1, hl);
	host[hl] = '\0';
	if (!v6_chars_only(host)) return -1;
	struct in6_addr a6;
	if (inet_pton(AF_INET6, host, &a6) != 1) return -1;
	struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)out;
	memset(v6, 0, sizeof(*v6));
	v6->sin6_family = AF_INET6;
	v6->sin6_port = htons(port);
	v6->sin6_addr = a6;
	*out_len = sizeof(*v6);
	return 0;
}

uint16_t hw_addr_port(const struct sockaddr *sa) {
	if (sa->sa_family == AF_INET) return ntohs(((const struct sockaddr_in *)sa)->sin_port);
	if (sa->sa_family == AF_INET6) return ntohs(((const struct sockaddr_in6 *)sa)->sin6_port);
	return 0;
}

static const char DIGIT_PAIRS[201] = "0001020304050607080910111213141516171819"
                                       "2021222324252627282930313233343536373839"
                                       "4041424344454647484950515253545556575859"
                                       "6061626364656667686970717273747576777879"
                                       "8081828384858687888990919293949596979899";

static inline char *fmt_u8(char *p, uint8_t v) {
	if (v >= 100) {
		unsigned q = v / 100u;
		*p++ = (char)('0' + q);
		unsigned r = v - q * 100u;
		memcpy(p, DIGIT_PAIRS + r * 2u, 2);
		return p + 2;
	}
	if (v >= 10) {
		memcpy(p, DIGIT_PAIRS + (unsigned)v * 2u, 2);
		return p + 2;
	}
	*p++ = (char)('0' + v);
	return p;
}

static inline char *fmt_u16(char *p, uint16_t v) {
	char tmp[5];
	int n = 0;
	unsigned u = v;
	if (u == 0) {
		*p++ = '0';
		return p;
	}
	while (u >= 100u) {
		unsigned q = u / 100u;
		unsigned r = u - q * 100u;
		tmp[n++] = DIGIT_PAIRS[r * 2u + 1u];
		tmp[n++] = DIGIT_PAIRS[r * 2u];
		u = q;
	}
	if (u >= 10u) {
		tmp[n++] = DIGIT_PAIRS[u * 2u + 1u];
		tmp[n++] = DIGIT_PAIRS[u * 2u];
	} else if (u > 0) {
		tmp[n++] = (char)('0' + u);
	}
	while (n > 0) *p++ = tmp[--n];
	return p;
}

const char *hw_addr_str(const struct sockaddr *sa, char *buf, size_t cap) {
	if (cap == 0) return buf;
	if (sa->sa_family == AF_INET) {
		const struct sockaddr_in *s4 = (const struct sockaddr_in *)sa;
		uint8_t ip[4];
		memcpy(ip, &s4->sin_addr.s_addr, 4);
		char tmp[24];
		char *p = cap >= sizeof(tmp) ? buf : tmp;
		char *start = p;
		p = fmt_u8(p, ip[0]);
		*p++ = '.';
		p = fmt_u8(p, ip[1]);
		*p++ = '.';
		p = fmt_u8(p, ip[2]);
		*p++ = '.';
		p = fmt_u8(p, ip[3]);
		*p++ = ':';
		p = fmt_u16(p, ntohs(s4->sin_port));
		*p = '\0';
		if (start != buf) {
			size_t len = (size_t)(p - start);
			if (len >= cap) len = cap - 1;
			memcpy(buf, start, len);
			buf[len] = '\0';
		}
	} else if (sa->sa_family == AF_INET6) {
		const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)sa;
		if (cap >= INET6_ADDRSTRLEN + 8) {
			buf[0] = '[';
			if (inet_ntop(AF_INET6, &s6->sin6_addr, buf + 1, INET6_ADDRSTRLEN)) {
				char *p = buf + 1 + strlen(buf + 1);
				*p++ = ']';
				*p++ = ':';
				p = fmt_u16(p, ntohs(s6->sin6_port));
				*p = '\0';
				return buf;
			}
		}
		char ip[INET6_ADDRSTRLEN] = "?";
		inet_ntop(AF_INET6, &s6->sin6_addr, ip, sizeof(ip));
		snprintf(buf, cap, "[%s]:%u", ip, hw_addr_port(sa));
	} else {
		snprintf(buf, cap, "<af %d>", sa->sa_family);
	}
	return buf;
}

static inline uint64_t load_be64(const uint8_t *p) {
	uint64_t v;
	memcpy(&v, p, 8);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	return __builtin_bswap64(v);
#elif defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	return v;
#else
	return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) | ((uint64_t)p[2] << 40) | ((uint64_t)p[3] << 32) |
	       ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) | ((uint64_t)p[6] << 8) | (uint64_t)p[7];
#endif
}

static inline enum hw_addr_class classify_v4(uint32_t a) {
	uint8_t b0 = (uint8_t)(a >> 24), b1 = (uint8_t)(a >> 16), b2 = (uint8_t)(a >> 8);
	if (b0 == 0) return HW_ADDR_UNSPECIFIED;
	if (b0 == 127) return HW_ADDR_LOOPBACK;
	if (b0 == 10) return HW_ADDR_PRIVATE;
	if (b0 == 172) return (b1 & 0xF0) == 16 ? HW_ADDR_PRIVATE : HW_ADDR_PUBLIC;
	if (b0 == 192) {
		if (b1 == 168) return HW_ADDR_PRIVATE;
		if (b1 == 0 && (b2 == 0 || b2 == 2)) return HW_ADDR_RESERVED; // IETF protocol / TEST-NET-1
		if (b1 == 88 && b2 == 99) return HW_ADDR_RESERVED;            // 6to4 relay anycast, deprecated
		return HW_ADDR_PUBLIC;
	}
	if (b0 == 100) {
		if (a == 0x646464C8u) return HW_ADDR_RESERVED; // cloud IMDS 100.100.100.200
		return (b1 & 0xC0) == 64 ? HW_ADDR_PRIVATE : HW_ADDR_PUBLIC;
	}
	if (b0 == 169 && b1 == 254) {
		// Cloud metadata (IMDS) endpoints are always reserved so allow-link-local cannot expose them.
		if (a == 0xA9FEA9FEu || a == 0xA9FEAA02u) return HW_ADDR_RESERVED;
		return HW_ADDR_LINK_LOCAL;
	}
	if (b0 == 198) {
		if ((b1 & 0xFE) == 18 || (b1 == 51 && b2 == 100)) return HW_ADDR_RESERVED; // benchmarking / TEST-NET-2
		return HW_ADDR_PUBLIC;
	}
	if (b0 == 203 && b1 == 0 && b2 == 113) return HW_ADDR_RESERVED; // TEST-NET-3
	if (b0 >= 224) {
		if (b0 <= 239 || a == 0xFFFFFFFFu) return HW_ADDR_MULTICAST;
		return HW_ADDR_RESERVED;
	}
	return HW_ADDR_PUBLIC;
}

// An IPv4 address carried inside an IPv6 one by a translation or tunnelling scheme: the packet
// ends up at the IPv4 address, so that is what the policy is about. A public one is still not a
// public IPv6 destination (nothing routes these prefixes for a stranger), so it is reserved.
static inline enum hw_addr_class classify_wrapped_u32(uint32_t v4) {
	enum hw_addr_class c = classify_v4(v4);
	return c == HW_ADDR_PUBLIC ? HW_ADDR_RESERVED : c;
}

enum hw_addr_class hw_addr_classify(const struct sockaddr *sa) {
	if (sa->sa_family == AF_INET) {
		return classify_v4(ntohl(((const struct sockaddr_in *)sa)->sin_addr.s_addr));
	}
	if (__builtin_expect(sa->sa_family != AF_INET6, 0)) return HW_ADDR_RESERVED;
	const uint8_t *a = ((const struct sockaddr_in6 *)sa)->sin6_addr.s6_addr;
	uint64_t hi = load_be64(a);
	uint64_t lo = load_be64(a + 8);
	uint32_t lo_hi = (uint32_t)(lo >> 32);
	uint32_t lo_lo = (uint32_t)lo;
	if (__builtin_expect(hi == 0, 0)) {
		if (lo <= 1u) return lo ? HW_ADDR_LOOPBACK : HW_ADDR_UNSPECIFIED;
		// ::ffff:a.b.c.d is the IPv4 address itself, public ones included: a dual-stack socket
		// connects to it over IPv4.
		if (lo_hi == 0x0000ffffu) return classify_v4(lo_lo);
		// ::a.b.c.d (deprecated compatible) and ::ffff:0:a.b.c.d (IPv4-translated, RFC 2765).
		if (lo_hi == 0u || lo_hi == 0xffff0000u) return classify_wrapped_u32(lo_lo);
		return HW_ADDR_RESERVED;
	}
	// 64:ff9b::/96 (NAT64).
	if (__builtin_expect(hi == 0x0064ff9b00000000ULL && lo_hi == 0u, 0)) return classify_wrapped_u32(lo_lo);
	if (__builtin_expect((hi >> 56) == 0xffu, 0)) return HW_ADDR_MULTICAST;
	// An ISATAP interface id (RFC 5214: 0000:5efe or 0200:5efe, then the IPv4 address) under any
	// prefix, link-local and private ones included: a host with such an interface tunnels the
	// packet to the IPv4 address, so that address decides before the prefix does.
	if (__builtin_expect((lo_hi & 0xfdffffffu) == 0x00005efeu, 0)) return classify_wrapped_u32(lo_lo);
	// Global unicast is 2000::/3 and nothing else.
	if (__builtin_expect((hi >> 61) == 1u, 1)) {
		if ((hi >> 48) == 0x2002u) return classify_wrapped_u32((uint32_t)(hi >> 16)); // 2002::/16, 6to4
		// 2001::/23 (IETF protocol assignments: Teredo, benchmarking, ORCHID, etc.).
		if ((hi & 0xfffffe0000000000ULL) == 0x2001000000000000ULL) return HW_ADDR_RESERVED;
		if ((hi >> 32) == 0x20010db8u) return HW_ADDR_RESERVED; // 2001:db8::/32
		if ((hi >> 44) == 0x3fff0u) return HW_ADDR_RESERVED;    // 3fff::/20
		return HW_ADDR_PUBLIC;
	}
	// IPv6 cloud IMDS endpoints (AWS EC2 fd00:ec2::254, link-local fe80::a9fe:a9fe) are always reserved.
	if ((hi & 0xfe00000000000000ULL) == 0xfc00000000000000ULL) {
		if (hi == 0xfd000ec200000000ULL && lo == 0x0000000000000254ULL) return HW_ADDR_RESERVED;
		return HW_ADDR_PRIVATE; // fc00::/7 ULA
	}
	if ((hi & 0xffc0000000000000ULL) == 0xfe80000000000000ULL) {
		if (hi == 0xfe80000000000000ULL && lo == 0x00000000a9fea9feULL) return HW_ADDR_RESERVED;
		return HW_ADDR_LINK_LOCAL; // fe80::/10
	}
	return HW_ADDR_RESERVED;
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
