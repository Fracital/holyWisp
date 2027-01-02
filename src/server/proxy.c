/*
 * Upstream proxy: SOCKS5 (RFC 1928, username/password RFC 1929) and HTTP CONNECT (RFC 7231
 * section 4.3.6), driven as a state machine on the stream's socket. The destination handed to the
 * proxy is the hostname the client asked for (SOCKS5 ATYP 3, CONNECT host:port), the way a
 * socks5h:// proxy expects it, so a classifying or geo-routing proxy can resolve the name itself.
 * The name was still resolved and policy-checked locally before the dial, so the egress rules
 * apply unchanged; only a literal IP in CONNECT is sent as an address.
 */
#include "holywisp/base64.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"
#include "holywisp/wisp.h"

#include "internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <arpa/inet.h>
#include <netinet/in.h>

// ---------------------------------------------------------------------------------- config

int proxy_config_parse(const char *url, hw_proxy_config *out, char *err, size_t err_cap) {
	out->kind = PROXY_NONE;
	out->host[0] = '\0';
	out->port = 0;
	out->user[0] = '\0';
	out->pass[0] = '\0';
	out->addr_len = 0;
	if (!url || !*url) return 0;
	const char *p;
	if (!strncmp(url, "socks5://", 9)) {
		out->kind = PROXY_SOCKS5;
		out->port = 1080;
		p = url + 9;
	} else if (!strncmp(url, "socks5h://", 10)) {
		out->kind = PROXY_SOCKS5;
		out->port = 1080;
		p = url + 10;
	} else if (!strncmp(url, "http://", 7)) {
		out->kind = PROXY_HTTP;
		out->port = 80;
		p = url + 7;
	} else if (!strncmp(url, "https://", 8)) {
		snprintf(err, err_cap, "proxy: https:// proxies need TLS, which this server does not speak");
		return -1;
	} else {
		snprintf(err, err_cap, "proxy: scheme must be socks5://, socks5h:// or http://");
		return -1;
	}
	// Single pass: reject '/', '?', '#', track last '@', and measure total length.
	const char *at = NULL;
	const char *q = p;
	for (; *q; q++) {
		char ch = *q;
		if (HW_UNLIKELY(ch == '/' || ch == '?' || ch == '#')) {
			snprintf(err, err_cap, "proxy: URL may not have a path, query or fragment");
			return -1;
		}
		if (ch == '@') at = q;
	}
	if (at) {
		const char *colon = memchr(p, ':', (size_t)(at - p));
		size_t ul = colon ? (size_t)(colon - p) : (size_t)(at - p);
		size_t pl = colon ? (size_t)(at - colon - 1) : 0;
		if (ul == 0 || ul >= sizeof(out->user) || pl >= sizeof(out->pass)) {
			snprintf(err, err_cap, "proxy: bad credentials");
			return -1;
		}
		memcpy(out->user, p, ul);
		out->user[ul] = '\0';
		if (pl) memcpy(out->pass, colon + 1, pl);
		out->pass[pl] = '\0';
		p = at + 1;
	}
	size_t plen = (size_t)(q - p);
	if (plen >= 320u) {
		snprintf(err, err_cap, "proxy: host too long");
		return -1;
	}
	const char *host = p;
	size_t hlen = plen;
	const char *port_str = NULL;
	if (plen > 0 && p[0] == '[') {
		const char *close = memchr(p, ']', plen);
		if (!close) {
			snprintf(err, err_cap, "proxy: unbalanced [ ]");
			return -1;
		}
		host = p + 1;
		hlen = (size_t)(close - host);
		if (close[1] == ':') port_str = close + 2;
	} else {
		const char *colon = NULL;
		for (size_t i = plen; i > 0; i--) {
			if (p[i - 1] == ':') {
				colon = p + i - 1;
				break;
			}
		}
		if (colon) {
			hlen = (size_t)(colon - p);
			port_str = colon + 1;
		}
	}
	if (hlen == 0 || hlen >= sizeof(out->host)) {
		snprintf(err, err_cap, "proxy: missing host");
		return -1;
	}
	memcpy(out->host, host, hlen);
	out->host[hlen] = '\0';
	if (port_str) {
		unsigned d = (unsigned)(unsigned char)port_str[0] - '0';
		if (HW_LIKELY(d <= 9u)) {
			unsigned long n = d;
			const char *ps = port_str + 1;
			while ((d = (unsigned)(unsigned char)*ps - '0') <= 9u) {
				n = n * 10u + d;
				if (HW_UNLIKELY(n > 65535u)) {
					snprintf(err, err_cap, "proxy: bad port");
					return -1;
				}
				ps++;
			}
			if (HW_UNLIKELY(*ps != '\0' || n < 1u)) {
				snprintf(err, err_cap, "proxy: bad port");
				return -1;
			}
			out->port = (uint16_t)n;
		} else {
			char *end;
			long n = strtol(port_str, &end, 10);
			if (end == port_str || *end || n < 1 || n > 65535) {
				snprintf(err, err_cap, "proxy: bad port");
				return -1;
			}
			out->port = (uint16_t)n;
		}
	}
	return 0;
}

int proxy_config_resolve(hw_proxy_config *p) {
	if (p->kind == PROXY_NONE) return 0;
	socklen_t sl;
	if (hw_addr_parse(p->host, p->port, &p->addr, &sl) == 1) {
		p->addr_len = sl;
		return 0;
	}
	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_flags = AI_ADDRCONFIG | AI_NUMERICSERV;
	char service[8];
	snprintf(service, sizeof(service), "%u", p->port);
	struct addrinfo *res = NULL;
	if (getaddrinfo(p->host, service, &hints, &res) != 0 || !res) {
		errno = EHOSTUNREACH;
		return -1;
	}
	memcpy(&p->addr, res->ai_addr, res->ai_addrlen);
	p->addr_len = res->ai_addrlen;
	freeaddrinfo(res);
	return 0;
}

// ---------------------------------------------------------------------------------- handshake

static int proxy_send(hw_stream *s, const uint8_t *data, size_t len) {
	// The handshake is a handful of bytes on a fresh socket: a short write here is an error, not
	// something worth a queue.
	ssize_t n = send(s->fd, data, len, HW_MSG_NOSIGNAL | MSG_DONTWAIT);
	if (n != (ssize_t)len) {
		stream_close(s, HW_CLOSE_NETWORK_ERROR, 1);
		return -1;
	}
	return 0;
}

static void proxy_fail(hw_stream *s, const char *why, uint8_t reason) {
	HW_DEBUG("proxy", "%s: stream %u: %s", s->conn->peer, s->id, why);
	stream_close(s, reason, 1);
}

// The destination address the stream is currently trying, as a sockaddr.
static const struct sockaddr *target_addr(const hw_stream *s) {
	return (const struct sockaddr *)&s->dial->addrs[s->dial->addr_idx - 1];
}

static size_t append_u16(char *dst, uint16_t v) {
	char tmp[5];
	size_t n = 0;
	do {
		tmp[n++] = (char)('0' + (v % 10));
		v /= 10;
	} while (v);
	for (size_t i = 0; i < n; i++) dst[i] = tmp[n - 1 - i];
	return n;
}

// "host:port" for an HTTP CONNECT line: the name as the client gave it, or the literal address.
static size_t target_str(const hw_stream *s, char *buf, size_t cap) {
	if (s->dial->literal_host) {
		hw_addr_str(target_addr(s), buf, cap);
		return strlen(buf);
	}
	size_t hl = strlen(s->dial->host);
	if (hl + 7 >= cap) {
		int n = snprintf(buf, cap, "%s:%u", s->dial->host, s->port);
		return n > 0 ? (size_t)n : 0;
	}
	memcpy(buf, s->dial->host, hl);
	buf[hl++] = ':';
	hl += append_u16(buf + hl, s->port);
	buf[hl] = '\0';
	return hl;
}

static int socks5_send_connect(hw_stream *s) {
	uint8_t req[4 + 1 + 255 + 2];
	size_t n = 0;
	req[n++] = 5;
	req[n++] = 1; // CONNECT
	req[n++] = 0;
	const struct sockaddr *sa = target_addr(s);
	if (!s->dial->literal_host) {
		size_t hl = strlen(s->dial->host); // handle_connect capped it at 255
		req[n++] = 3;
		req[n++] = (uint8_t)hl;
		memcpy(req + n, s->dial->host, hl);
		n += hl;
	} else if (sa->sa_family == AF_INET) {
		req[n++] = 1;
		memcpy(req + n, &((const struct sockaddr_in *)sa)->sin_addr, 4);
		n += 4;
	} else {
		req[n++] = 4;
		memcpy(req + n, &((const struct sockaddr_in6 *)sa)->sin6_addr, 16);
		n += 16;
	}
	req[n++] = (uint8_t)(s->port >> 8);
	req[n++] = (uint8_t)s->port;
	s->dial->proxy_phase = PROXY_PHASE_CONNECT;
	return proxy_send(s, req, n);
}

// The user name the proxy is given: the client's key with proxy-client-key, else the URL's.
static const char *proxy_user(const hw_stream *s) {
	return s->conn->client_key[0] ? s->conn->client_key : s->conn->w->server->proxy.user;
}

int proxy_start(hw_stream *s) {
	const hw_proxy_config *p = &s->conn->w->server->proxy;
	const char *user = proxy_user(s);
	hw_buf_clear(&s->dial->pin);
	if (p->kind == PROXY_SOCKS5) {
		// With a user name both methods are offered, so a proxy that takes no credentials picks
		// "none" and a client key is simply not heard.
		uint8_t greet[4] = {5, 1, 0, 0};
		size_t n = 3;
		if (user[0]) {
			greet[1] = 2;
			greet[3] = 2; // also offer username/password
			n = 4;
		}
		s->dial->proxy_phase = PROXY_PHASE_GREETING;
		return proxy_send(s, greet, n);
	}
	// HTTP CONNECT host:port
	char dest[sizeof(s->dial->host) + 8];
	size_t dlen = target_str(s, dest, sizeof(dest));
	char auth[512];
	size_t alen = 0;
	if (user[0]) {
		char cred[260];
		size_t ul = strlen(user), pl = strlen(p->pass);
		size_t cl = 0;
		if (ul + 1 + pl < sizeof(cred)) {
			memcpy(cred, user, ul);
			cred[ul] = ':';
			memcpy(cred + ul + 1, p->pass, pl);
			cl = ul + 1 + pl;
		} else {
			int w = snprintf(cred, sizeof(cred), "%s:%s", user, p->pass);
			cl = w > 0 ? (size_t)w : 0;
		}
		static const char prefix[] = "Proxy-Authorization: Basic ";
		memcpy(auth, prefix, sizeof(prefix) - 1);
		alen = sizeof(prefix) - 1;
		size_t b64_n = hw_base64_encode((const uint8_t *)cred, cl, auth + alen, sizeof(auth) - alen - 3);
		alen += b64_n;
		auth[alen++] = '\r';
		auth[alen++] = '\n';
	}
	char req[1024];
	size_t n = 0;
	if (8 + dlen + 17 + dlen + 33 + alen + 2 <= sizeof(req)) {
		memcpy(req + n, "CONNECT ", 8);
		n += 8;
		memcpy(req + n, dest, dlen);
		n += dlen;
		memcpy(req + n, " HTTP/1.1\r\nHost: ", 17);
		n += 17;
		memcpy(req + n, dest, dlen);
		n += dlen;
		memcpy(req + n, "\r\nProxy-Connection: Keep-Alive\r\n", 32);
		n += 32;
		if (alen) {
			memcpy(req + n, auth, alen);
			n += alen;
		}
		req[n++] = '\r';
		req[n++] = '\n';
	} else {
		auth[alen] = '\0';
		int w = snprintf(req, sizeof(req),
		                 "CONNECT %s HTTP/1.1\r\n"
		                 "Host: %s\r\n"
		                 "Proxy-Connection: Keep-Alive\r\n"
		                 "%s"
		                 "\r\n",
		                 dest, dest, auth);
		n = w > 0 ? (size_t)w : 0;
	}
	s->dial->proxy_phase = PROXY_PHASE_CONNECT;
	return proxy_send(s, (const uint8_t *)req, n);
}

static int socks5_reply_len(const uint8_t *d, size_t len) {
	if (len < 5) return 0;
	switch (d[3]) {
	case 1:
		return 10;
	case 4:
		return 22;
	case 3:
		return 7 + d[4];
	default:
		return -1;
	}
}

static uint8_t socks5_reason(uint8_t rep) {
	switch (rep) {
	case 3:
	case 4:
		return HW_CLOSE_UNREACHABLE;
	case 5:
		return HW_CLOSE_REFUSED;
	case 6:
		return HW_CLOSE_NO_RESPONSE;
	case 2:
		return HW_CLOSE_BLOCKED;
	default:
		return HW_CLOSE_NETWORK_ERROR;
	}
}

// Returns 1 when the handshake finished and `consumed` bytes of pin belong to it, 0 for more.
static int socks5_step(hw_stream *s, size_t *consumed) {
	const hw_proxy_config *p = &s->conn->w->server->proxy;
	const uint8_t *d = hw_buf_head(&s->dial->pin);
	size_t len = hw_buf_avail(&s->dial->pin);
	*consumed = 0;
	switch (s->dial->proxy_phase) {
	case PROXY_PHASE_GREETING: {
		if (len < 2) return 0;
		if (d[0] != 5) {
			proxy_fail(s, "socks5: bad version", HW_CLOSE_NETWORK_ERROR);
			return -1;
		}
		*consumed = 2;
		if (d[1] == 0) return socks5_send_connect(s) == 0 ? 0 : -1;
		const char *user = proxy_user(s);
		if (d[1] == 2 && user[0]) {
			uint8_t req[1 + 1 + 127 + 1 + 127];
			size_t ul = strlen(user), pl = strlen(p->pass);
			size_t n = 0;
			req[n++] = 1;
			req[n++] = (uint8_t)ul;
			memcpy(req + n, user, ul);
			n += ul;
			req[n++] = (uint8_t)pl;
			memcpy(req + n, p->pass, pl);
			n += pl;
			s->dial->proxy_phase = PROXY_PHASE_AUTH;
			return proxy_send(s, req, n) == 0 ? 0 : -1;
		}
		proxy_fail(s, "socks5: no acceptable auth method", HW_CLOSE_BLOCKED);
		return -1;
	}
	case PROXY_PHASE_AUTH:
		if (len < 2) return 0;
		*consumed = 2;
		if (d[1] != 0) {
			proxy_fail(s, "socks5: authentication rejected", HW_CLOSE_BLOCKED);
			return -1;
		}
		return socks5_send_connect(s) == 0 ? 0 : -1;
	case PROXY_PHASE_CONNECT: {
		int need = socks5_reply_len(d, len);
		if (need < 0) {
			proxy_fail(s, "socks5: bad reply address type", HW_CLOSE_NETWORK_ERROR);
			return -1;
		}
		if (need == 0 || len < (size_t)need) return 0;
		*consumed = (size_t)need;
		if (d[1] != 0) {
			char why[48];
			snprintf(why, sizeof(why), "socks5: connect failed (rep %u)", d[1]);
			proxy_fail(s, why, socks5_reason(d[1]));
			return -1;
		}
		return 1;
	}
	}
	return -1;
}

static int http_step(hw_stream *s, size_t *consumed) {
	const uint8_t *d = hw_buf_head(&s->dial->pin);
	size_t len = hw_buf_avail(&s->dial->pin);
	*consumed = 0;
	size_t head = 0;
	if (len >= 4) {
		const uint8_t *cur = d;
		const uint8_t *limit = d + len - 3;
		while (cur < limit) {
			const uint8_t *cr = memchr(cur, '\r', (size_t)(limit - cur));
			if (!cr) break;
			if (cr[1] == '\n' && cr[2] == '\r' && cr[3] == '\n') {
				head = (size_t)(cr - d) + 4;
				break;
			}
			cur = cr + 1;
		}
	}
	if (!head) {
		if (len > 8192) {
			proxy_fail(s, "http proxy: response head too large", HW_CLOSE_NETWORK_ERROR);
			return -1;
		}
		return 0;
	}
	*consumed = head;
	if (len < 12 || memcmp(d, "HTTP/1.", 7) != 0) {
		proxy_fail(s, "http proxy: not an HTTP response", HW_CLOSE_NETWORK_ERROR);
		return -1;
	}
	// Three digits, read as such: the head is not a string, and strtol would skip a missing status
	// as white space and run on past the end of what was received.
	unsigned d0 = (unsigned)(d[9] - '0');
	unsigned d1 = (unsigned)(d[10] - '0');
	unsigned d2 = (unsigned)(d[11] - '0');
	if (d[8] != ' ' || d0 > 9u || d1 > 9u || d2 > 9u) {
		proxy_fail(s, "http proxy: not an HTTP response", HW_CLOSE_NETWORK_ERROR);
		return -1;
	}
	int status = (int)(d0 * 100u + d1 * 10u + d2);
	if (status < 200 || status > 299) {
		char why[48];
		snprintf(why, sizeof(why), "http proxy: CONNECT returned %d", status);
		proxy_fail(s, why, status == 407 || status == 403 ? HW_CLOSE_BLOCKED : HW_CLOSE_UNREACHABLE);
		return -1;
	}
	return 1;
}

int proxy_on_data(hw_stream *s, const uint8_t *data, size_t len) {
	hw_conn *c = s->conn;
	if (hw_buf_append(&s->dial->pin, data, len) != 0) {
		stream_close(s, HW_CLOSE_UNKNOWN, 1);
		return -1;
	}
	for (;;) {
		size_t consumed = 0;
		int r = c->w->server->proxy.kind == PROXY_SOCKS5 ? socks5_step(s, &consumed) : http_step(s, &consumed);
		if (r < 0) return -1;
		hw_buf_consume(&s->dial->pin, consumed);
		if (r == 1) {
			// Whatever follows the handshake is already payload from the destination. Detach pin
			// before stream_connected recycles s->dial.
			hw_buf leftover = s->dial->pin;
			hw_buf_init(&s->dial->pin);
			size_t rest = hw_buf_avail(&leftover);
			if (stream_connected(s) != 0) {
				hw_buf_free(&leftover);
				return -1; // closed, and s is gone: nothing of it is read
			}
			if (rest > 0) {
				// Counted against stream credit like any read. One receive of the handshake is
				// smaller than the smallest window (HW_WISP_CREDIT_MIN), so it always fits.
				s->credit_sent += rest;
				stream_time_first(s);
				conn_send_data(c, s, hw_buf_head(&leftover), rest);
				hw_buf_free(&leftover);
				if (c->closing) return -1;
			} else {
				hw_buf_free(&leftover);
			}
			return 1;
		}
		if (consumed == 0) return 0;
	}
}
