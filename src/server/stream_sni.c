/*
 * server/stream_sni.h implementation: TLS ClientHello SNI parser and threaded epoll TCP
 * passthrough splitter.
 */
#if !defined(_GNU_SOURCE) && defined(__linux__)
#define _GNU_SOURCE
#endif

#include "stream_sni.h"

#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <netdb.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#ifdef __linux__
#include <sys/epoll.h>
#include <sys/eventfd.h>
#endif
#include <sys/socket.h>

#define STREAM_SNI_TAG      "stream-sni"
#define STREAM_SNI_BUF_SIZE 16384u
#define STREAM_SNI_PEEK_MAX 4096u
#define STREAM_SNI_EVENTS   64

// ---- TLS ClientHello SNI parser --------------------------------------------------------------

int hw_stream_sni_parse_client_hello(const uint8_t *buf, size_t len, char *sni_out, size_t sni_cap) {
	if (!buf || !sni_out || sni_cap == 0) return -1;
	sni_out[0] = '\0';

	if (len == 0) return 0;
	if (buf[0] != 0x16) return -1; // not a TLS Handshake record
	if (len == 1) return 0;
	if (buf[1] != 0x03) return -1; // not SSL 3.0 / TLS 1.x record version
	if (len < 5u) return 0;
	if (buf[2] > 0x04) return -1;

	uint16_t rec_len = (uint16_t)(((uint16_t)buf[3] << 8) | buf[4]);
	if (rec_len < 4u || rec_len > 16384u) return -1;
	if (len < 5u + rec_len) return 0; // incomplete TLS record

	// Handshake header (4 bytes): type=0x01 (ClientHello) + 24-bit length.
	if (buf[5] != 0x01) return -1;
	uint32_t hs_len = ((uint32_t)buf[6] << 16) | ((uint32_t)buf[7] << 8) | buf[8];
	if (hs_len > (uint32_t)(rec_len - 4u)) return -1;

	size_t hs_end = 9u + (size_t)hs_len;
	size_t pos = 9u;

	// client_version (2) + random (32)
	if (pos + 34u > hs_end) return -1;
	pos += 34u;

	// session_id
	if (pos + 1u > hs_end) return -1;
	uint8_t sid_len = buf[pos++];
	if (sid_len > 32u || pos + sid_len > hs_end) return -1;
	pos += sid_len;

	// cipher_suites
	if (pos + 2u > hs_end) return -1;
	uint16_t cs_len = (uint16_t)(((uint16_t)buf[pos] << 8) | buf[pos + 1]);
	pos += 2u;
	if (cs_len < 2u || (cs_len & 1u) != 0 || pos + cs_len > hs_end) return -1;
	pos += cs_len;

	// compression_methods
	if (pos + 1u > hs_end) return -1;
	uint8_t comp_len = buf[pos++];
	if (comp_len < 1u || pos + comp_len > hs_end) return -1;
	pos += comp_len;

	// extensions (optional in SSLv3/TLS 1.0, required for SNI)
	if (pos == hs_end) return -1;
	if (pos + 2u > hs_end) return -1;
	uint16_t ext_total = (uint16_t)(((uint16_t)buf[pos] << 8) | buf[pos + 1]);
	pos += 2u;
	if (pos + ext_total > hs_end) return -1;
	size_t ext_end = pos + ext_total;

	while (pos < ext_end) {
		if (pos + 4u > ext_end) return -1;
		uint16_t ext_type = (uint16_t)(((uint16_t)buf[pos] << 8) | buf[pos + 1]);
		uint16_t ext_len = (uint16_t)(((uint16_t)buf[pos + 2] << 8) | buf[pos + 3]);
		pos += 4u;
		if (pos + ext_len > ext_end) return -1;

		if (ext_type == 0x0000) {
			if (ext_len < 2u) return -1;
			uint16_t list_len = (uint16_t)(((uint16_t)buf[pos] << 8) | buf[pos + 1]);
			if (2u + list_len > ext_len) return -1;
			size_t p = pos + 2u;
			size_t list_end = p + list_len;
			while (p < list_end) {
				if (p + 3u > list_end) return -1;
				uint8_t name_type = buf[p];
				uint16_t name_len = (uint16_t)(((uint16_t)buf[p + 1] << 8) | buf[p + 2]);
				p += 3u;
				if (p + name_len > list_end) return -1;
				if (name_type == 0x00) {
					size_t out_len = name_len;
					while (out_len > 0 && buf[p + out_len - 1] == '.') out_len--;
					if (out_len == 0 || out_len > 253u || out_len >= sni_cap) return -1;
					for (size_t i = 0; i < out_len; i++) {
						unsigned char ch = buf[p + i];
						if (ch <= 0x20 || ch >= 0x7f) return -1;
						sni_out[i] = (char)tolower(ch);
					}
					sni_out[out_len] = '\0';
					return 1;
				}
				p += name_len;
			}
			return -1;
		}
		pos += ext_len;
	}
	return -1;
}

// ---- Config helpers --------------------------------------------------------------------------

void hw_stream_sni_config_defaults(hw_stream_sni_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	snprintf(cfg->bind_host, sizeof(cfg->bind_host), "0.0.0.0");
	cfg->peek_timeout_ms = 3000;
	cfg->connect_timeout_ms = 5000;
	cfg->idle_timeout_ms = 300000;
	cfg->max_conns = 4096;
}

int hw_stream_sni_config_add_route(hw_stream_sni_config *cfg, const char *sni, const char *target_host,
                                   uint16_t target_port) {
	if (!cfg || !sni || !*sni || !target_host || !*target_host || target_port == 0) return -1;
	if (cfg->route_count >= HW_STREAM_SNI_MAX_ROUTES) return -1;

	hw_stream_sni_route *r = &cfg->routes[cfg->route_count];
	size_t n = strlen(sni);
	while (n > 0 && sni[n - 1] == '.') n--;
	if (n == 0 || n >= sizeof(r->sni)) return -1;
	for (size_t i = 0; i < n; i++) r->sni[i] = (char)tolower((unsigned char)sni[i]);
	r->sni[n] = '\0';
	snprintf(r->target_host, sizeof(r->target_host), "%s", target_host);
	r->target_port = target_port;
	cfg->route_count++;
	return 0;
}

// ---- Epoll passthrough runtime ---------------------------------------------------------------
#ifdef __linux__

enum sni_fd_kind {
	SNI_FD_LISTEN = 0,
	SNI_FD_WAKEUP = 1,
	SNI_FD_CLIENT = 2,
	SNI_FD_UPSTREAM = 3
};

enum sni_conn_state {
	SNI_STATE_PEEKING = 0,
	SNI_STATE_CONNECTING = 1,
	SNI_STATE_RELAYING = 2
};

struct sni_conn;

typedef struct sni_fd_ref {
	int kind;
	struct sni_conn *conn;
} sni_fd_ref;

typedef struct sni_conn {
	int client_fd;
	int upstream_fd;
	int state;
	int closing;
	uint64_t deadline_ms;

	uint32_t client_ev;
	uint32_t upstream_ev;
	sni_fd_ref client_ref;
	sni_fd_ref upstream_ref;

	uint8_t c2u[STREAM_SNI_BUF_SIZE];
	size_t c2u_off;
	size_t c2u_len;

	uint8_t u2c[STREAM_SNI_BUF_SIZE];
	size_t u2c_off;
	size_t u2c_len;

	int client_eof;
	int upstream_eof;
	int client_shut_wr;
	int upstream_shut_wr;

	struct sni_conn *prev;
	struct sni_conn *next;
	struct sni_conn *free_next;
} sni_conn;

struct hw_stream_sni {
	hw_stream_sni_config cfg;
	int listen_fd;
	int epoll_fd;
	int wakeup_fd;
	uint16_t bound_port;

	sni_fd_ref listen_ref;
	sni_fd_ref wakeup_ref;

	sni_conn *conns_head;
	size_t conn_count;
	sni_conn *deferred_free;

	_Atomic int stop_flag;
	pthread_t thread;
	int thread_started;
};

static int sni_match_route(const hw_stream_sni_config *cfg, const char *sni, const char **host_out,
                           uint16_t *port_out) {
	if (sni && *sni) {
		size_t slen = strlen(sni);
		for (size_t i = 0; i < cfg->route_count; i++) {
			const hw_stream_sni_route *r = &cfg->routes[i];
			if (r->sni[0] == '*' && r->sni[1] == '.') {
				const char *suffix = r->sni + 1; // ".example.com"
				size_t suflen = strlen(suffix);
				if (slen > suflen && strcmp(sni + slen - suflen, suffix) == 0) {
					*host_out = r->target_host;
					*port_out = r->target_port;
					return 0;
				}
			} else if (strcmp(r->sni, sni) == 0) {
				*host_out = r->target_host;
				*port_out = r->target_port;
				return 0;
			}
		}
	}
	if (cfg->default_host[0] && cfg->default_port != 0) {
		*host_out = cfg->default_host;
		*port_out = cfg->default_port;
		return 0;
	}
	return -1;
}

static void ep_set(int epfd, int fd, uint32_t *cur_ev, uint32_t want_ev, sni_fd_ref *ref) {
	if (fd < 0 || *cur_ev == want_ev) return;
	struct epoll_event ev;
	memset(&ev, 0, sizeof(ev));
	ev.events = want_ev;
	ev.data.ptr = ref;
	int op = (*cur_ev == 0) ? EPOLL_CTL_ADD : EPOLL_CTL_MOD;
	if (epoll_ctl(epfd, op, fd, &ev) == 0) *cur_ev = want_ev;
}

static void conn_close(hw_stream_sni *s, sni_conn *c) {
	if (!c || c->closing) return;
	c->closing = 1;
	if (c->client_fd >= 0) {
		(void)epoll_ctl(s->epoll_fd, EPOLL_CTL_DEL, c->client_fd, NULL);
		close(c->client_fd);
		c->client_fd = -1;
	}
	if (c->upstream_fd >= 0) {
		(void)epoll_ctl(s->epoll_fd, EPOLL_CTL_DEL, c->upstream_fd, NULL);
		close(c->upstream_fd);
		c->upstream_fd = -1;
	}
	if (c->prev) {
		c->prev->next = c->next;
	} else {
		s->conns_head = c->next;
	}
	if (c->next) c->next->prev = c->prev;
	c->prev = NULL;
	c->next = NULL;
	if (s->conn_count > 0) s->conn_count--;

	c->free_next = s->deferred_free;
	s->deferred_free = c;
}

static void flush_deferred_frees(hw_stream_sni *s) {
	sni_conn *c = s->deferred_free;
	s->deferred_free = NULL;
	while (c) {
		sni_conn *next = c->free_next;
		free(c);
		c = next;
	}
}

static int connect_nonblock(const char *host, uint16_t port, int *in_progress) {
	struct sockaddr_storage ss;
	socklen_t sslen = 0;
	memset(&ss, 0, sizeof(ss));

	struct in_addr v4;
	struct in6_addr v6;
	if (inet_pton(AF_INET, host, &v4) == 1) {
		struct sockaddr_in *sin = (struct sockaddr_in *)&ss;
		sin->sin_family = AF_INET;
		sin->sin_port = htons(port);
		sin->sin_addr = v4;
		sslen = sizeof(*sin);
	} else if (inet_pton(AF_INET6, host, &v6) == 1) {
		struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *)&ss;
		sin6->sin6_family = AF_INET6;
		sin6->sin6_port = htons(port);
		sin6->sin6_addr = v6;
		sslen = sizeof(*sin6);
	} else {
		struct addrinfo hints;
		struct addrinfo *res = NULL;
		memset(&hints, 0, sizeof(hints));
		hints.ai_socktype = SOCK_STREAM;
		hints.ai_family = AF_UNSPEC;
		char port_str[16];
		snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
		if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) return -1;
		memcpy(&ss, res->ai_addr, res->ai_addrlen);
		sslen = res->ai_addrlen;
		freeaddrinfo(res);
	}

	int fd = hw_sys_socket(ss.ss_family, SOCK_STREAM, 0, 1);
	if (fd < 0) return -1;
	int one = 1;
	(void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

	int rc = connect(fd, (const struct sockaddr *)&ss, sslen);
	if (rc == 0) {
		*in_progress = 0;
		return fd;
	}
	if (errno == EINPROGRESS) {
		*in_progress = 1;
		return fd;
	}
	close(fd);
	return -1;
}

static void conn_update_relay_events(hw_stream_sni *s, sni_conn *c) {
	uint32_t cev = EPOLLRDHUP;
	uint32_t uev = EPOLLRDHUP;
	if (!c->client_eof && c->c2u_len < STREAM_SNI_BUF_SIZE) cev |= EPOLLIN;
	if (c->u2c_len > 0) cev |= EPOLLOUT;
	if (!c->upstream_eof && c->u2c_len < STREAM_SNI_BUF_SIZE) uev |= EPOLLIN;
	if (c->c2u_len > 0) uev |= EPOLLOUT;

	ep_set(s->epoll_fd, c->client_fd, &c->client_ev, cev, &c->client_ref);
	ep_set(s->epoll_fd, c->upstream_fd, &c->upstream_ev, uev, &c->upstream_ref);
}

static void conn_start_upstream(hw_stream_sni *s, sni_conn *c, const char *sni) {
	const char *host = NULL;
	uint16_t port = 0;
	if (sni_match_route(&s->cfg, sni, &host, &port) != 0) {
		conn_close(s, c);
		return;
	}

	int in_progress = 0;
	int ufd = connect_nonblock(host, port, &in_progress);
	if (ufd < 0) {
		conn_close(s, c);
		return;
	}

	c->upstream_fd = ufd;
	c->upstream_ref.kind = SNI_FD_UPSTREAM;
	c->upstream_ref.conn = c;

	if (in_progress) {
		c->state = SNI_STATE_CONNECTING;
		c->deadline_ms = hw_now_ms() + (uint64_t)s->cfg.connect_timeout_ms;
		// Pause client reads until upstream connect finishes.
		ep_set(s->epoll_fd, c->client_fd, &c->client_ev, EPOLLRDHUP, &c->client_ref);
		ep_set(s->epoll_fd, c->upstream_fd, &c->upstream_ev, EPOLLOUT | EPOLLERR | EPOLLHUP, &c->upstream_ref);
	} else {
		c->state = SNI_STATE_RELAYING;
		c->deadline_ms = hw_now_ms() + (uint64_t)s->cfg.idle_timeout_ms;
		conn_update_relay_events(s, c);
	}
}

static void conn_on_peek(hw_stream_sni *s, sni_conn *c) {
	size_t cap = STREAM_SNI_PEEK_MAX < STREAM_SNI_BUF_SIZE ? STREAM_SNI_PEEK_MAX : STREAM_SNI_BUF_SIZE;
	while (c->c2u_len < cap) {
		ssize_t n = recv(c->client_fd, c->c2u + c->c2u_len, cap - c->c2u_len, MSG_DONTWAIT);
		if (n > 0) {
			c->c2u_len += (size_t)n;
		} else if (n == 0) {
			conn_close(s, c);
			return;
		} else {
			if (errno == EINTR) continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK) break;
			conn_close(s, c);
			return;
		}
	}
	if (c->c2u_len == 0) return;

	char sni[256];
	int rc = hw_stream_sni_parse_client_hello(c->c2u, c->c2u_len, sni, sizeof(sni));
	if (rc == 1) {
		conn_start_upstream(s, c, sni);
	} else if (rc == 0 && c->c2u_len < cap) {
		// Incomplete ClientHello; wait for more bytes until peek_timeout_ms.
		return;
	} else {
		// Non-TLS, missing SNI, or ClientHello larger than peek buffer: route to default target.
		conn_start_upstream(s, c, NULL);
	}
}

static void conn_on_connect_done(hw_stream_sni *s, sni_conn *c) {
	int err = 0;
	socklen_t err_len = sizeof(err);
	if (getsockopt(c->upstream_fd, SOL_SOCKET, SO_ERROR, &err, &err_len) != 0 || err != 0) {
		conn_close(s, c);
		return;
	}
	c->state = SNI_STATE_RELAYING;
	c->deadline_ms = hw_now_ms() + (uint64_t)s->cfg.idle_timeout_ms;
	conn_update_relay_events(s, c);
}

static int relay_pump(int from_fd, int to_fd, uint8_t *buf, size_t *off, size_t *len, int *from_eof, int *to_shut_wr) {
	// Drain buffered bytes first.
	while (*len > 0) {
		ssize_t wn = send(to_fd, buf + *off, *len, MSG_DONTWAIT | HW_MSG_NOSIGNAL);
		if (wn > 0) {
			*off += (size_t)wn;
			*len -= (size_t)wn;
			if (*len == 0) *off = 0;
		} else if (wn < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			break;
		} else if (wn < 0 && errno == EINTR) {
			continue;
		} else {
			return -1;
		}
	}

	// Read new bytes when buffer has room and peer has not sent EOF.
	while (!*from_eof && *len < STREAM_SNI_BUF_SIZE) {
		if (*off > 0 && *len > 0) {
			memmove(buf, buf + *off, *len);
			*off = 0;
		} else if (*len == 0) {
			*off = 0;
		}
		ssize_t rn = recv(from_fd, buf + *len, STREAM_SNI_BUF_SIZE - *len, MSG_DONTWAIT);
		if (rn > 0) {
			*len += (size_t)rn;
			// Try immediate write to minimize latency.
			while (*len > 0) {
				ssize_t wn = send(to_fd, buf + *off, *len, MSG_DONTWAIT | HW_MSG_NOSIGNAL);
				if (wn > 0) {
					*off += (size_t)wn;
					*len -= (size_t)wn;
					if (*len == 0) *off = 0;
				} else if (wn < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
					return 0;
				} else if (wn < 0 && errno == EINTR) {
					continue;
				} else {
					return -1;
				}
			}
		} else if (rn == 0) {
			*from_eof = 1;
			break;
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			break;
		} else if (errno == EINTR) {
			continue;
		} else {
			return -1;
		}
	}

	if (*from_eof && *len == 0 && !*to_shut_wr) {
		(void)shutdown(to_fd, SHUT_WR);
		*to_shut_wr = 1;
	}
	return 0;
}

static void conn_on_relay(hw_stream_sni *s, sni_conn *c) {
	if (relay_pump(c->client_fd, c->upstream_fd, c->c2u, &c->c2u_off, &c->c2u_len, &c->client_eof,
	               &c->upstream_shut_wr) != 0) {
		conn_close(s, c);
		return;
	}
	if (relay_pump(c->upstream_fd, c->client_fd, c->u2c, &c->u2c_off, &c->u2c_len, &c->upstream_eof,
	               &c->client_shut_wr) != 0) {
		conn_close(s, c);
		return;
	}
	if (c->client_eof && c->upstream_eof && c->c2u_len == 0 && c->u2c_len == 0) {
		conn_close(s, c);
		return;
	}
	c->deadline_ms = hw_now_ms() + (uint64_t)s->cfg.idle_timeout_ms;
	conn_update_relay_events(s, c);
}

static void accept_incoming(hw_stream_sni *s) {
	for (;;) {
		int cfd = hw_sys_accept(s->listen_fd, NULL, NULL);
		if (cfd < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
			break;
		}
		if (s->conn_count >= s->cfg.max_conns) {
			close(cfd);
			continue;
		}
		int one = 1;
		(void)setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

		sni_conn *c = calloc(1, sizeof(*c));
		if (!c) {
			close(cfd);
			continue;
		}
		c->client_fd = cfd;
		c->upstream_fd = -1;
		c->state = SNI_STATE_PEEKING;
		c->deadline_ms = hw_now_ms() + (uint64_t)s->cfg.peek_timeout_ms;
		c->client_ref.kind = SNI_FD_CLIENT;
		c->client_ref.conn = c;

		c->next = s->conns_head;
		if (s->conns_head) s->conns_head->prev = c;
		s->conns_head = c;
		s->conn_count++;

		ep_set(s->epoll_fd, c->client_fd, &c->client_ev, EPOLLIN | EPOLLRDHUP, &c->client_ref);
	}
}

static void sweep_timeouts(hw_stream_sni *s, uint64_t now) {
	sni_conn *c = s->conns_head;
	while (c) {
		sni_conn *next = c->next;
		if (now >= c->deadline_ms) {
			conn_close(s, c);
		}
		c = next;
	}
}

static void *stream_sni_thread(void *arg) {
	hw_stream_sni *s = (hw_stream_sni *)arg;
	struct epoll_event events[STREAM_SNI_EVENTS];

	while (!atomic_load_explicit(&s->stop_flag, memory_order_acquire)) {
		int n = epoll_wait(s->epoll_fd, events, STREAM_SNI_EVENTS, 250);
		if (n < 0) {
			if (errno == EINTR) continue;
			break;
		}
		for (int i = 0; i < n; i++) {
			sni_fd_ref *ref = (sni_fd_ref *)events[i].data.ptr;
			if (!ref) continue;
			if (ref->kind == SNI_FD_WAKEUP) {
				uint64_t val = 0;
				ssize_t rr = read(s->wakeup_fd, &val, sizeof(val));
				(void)rr;
				continue;
			}
			if (ref->kind == SNI_FD_LISTEN) {
				accept_incoming(s);
				continue;
			}
			sni_conn *c = ref->conn;
			if (!c || c->closing) continue;

			if (events[i].events & EPOLLERR) {
				conn_close(s, c);
				continue;
			}

			if (c->state == SNI_STATE_PEEKING) {
				conn_on_peek(s, c);
			} else if (c->state == SNI_STATE_CONNECTING) {
				if (ref->kind == SNI_FD_UPSTREAM) {
					conn_on_connect_done(s, c);
				} else if (events[i].events & (EPOLLHUP | EPOLLRDHUP)) {
					conn_close(s, c);
				}
			} else {
				conn_on_relay(s, c);
			}
		}
		sweep_timeouts(s, hw_now_ms());
		flush_deferred_frees(s);
	}

	while (s->conns_head) conn_close(s, s->conns_head);
	flush_deferred_frees(s);
	return NULL;
}

static int bind_listener(const char *host, uint16_t port, uint16_t *bound_port_out) {
	struct sockaddr_storage ss;
	socklen_t sslen = 0;
	memset(&ss, 0, sizeof(ss));

	struct in_addr v4;
	struct in6_addr v6;
	if (!host || !*host || strcmp(host, "0.0.0.0") == 0) {
		struct sockaddr_in *sin = (struct sockaddr_in *)&ss;
		sin->sin_family = AF_INET;
		sin->sin_port = htons(port);
		sin->sin_addr.s_addr = htonl(INADDR_ANY);
		sslen = sizeof(*sin);
	} else if (inet_pton(AF_INET, host, &v4) == 1) {
		struct sockaddr_in *sin = (struct sockaddr_in *)&ss;
		sin->sin_family = AF_INET;
		sin->sin_port = htons(port);
		sin->sin_addr = v4;
		sslen = sizeof(*sin);
	} else if (inet_pton(AF_INET6, host, &v6) == 1) {
		struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *)&ss;
		sin6->sin6_family = AF_INET6;
		sin6->sin6_port = htons(port);
		sin6->sin6_addr = v6;
		sslen = sizeof(*sin6);
	} else {
		return -1;
	}

	int fd = hw_sys_socket(ss.ss_family, SOCK_STREAM, 0, 1);
	if (fd < 0) return -1;

	int one = 1;
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
	if (ss.ss_family == AF_INET6 && strcmp(host, "::") == 0) {
		int zero = 0;
		(void)setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof(zero));
	}

	if (bind(fd, (const struct sockaddr *)&ss, sslen) != 0 || listen(fd, 512) != 0) {
		close(fd);
		return -1;
	}

	struct sockaddr_storage bound = {0};
	socklen_t blen = sizeof(bound);
	if (getsockname(fd, (struct sockaddr *)&bound, &blen) == 0) {
		if (bound.ss_family == AF_INET) {
			*bound_port_out = ntohs(((const struct sockaddr_in *)&bound)->sin_port);
		} else if (bound.ss_family == AF_INET6) {
			*bound_port_out = ntohs(((const struct sockaddr_in6 *)&bound)->sin6_port);
		}
	}
	return fd;
}

hw_stream_sni *hw_stream_sni_start(const hw_stream_sni_config *cfg) {
	if (!cfg) return NULL;
	hw_stream_sni *s = calloc(1, sizeof(*s));
	if (!s) return NULL;
	s->cfg = *cfg;
	if (!s->cfg.bind_host[0]) snprintf(s->cfg.bind_host, sizeof(s->cfg.bind_host), "0.0.0.0");
	if (s->cfg.peek_timeout_ms <= 0) s->cfg.peek_timeout_ms = 3000;
	if (s->cfg.connect_timeout_ms <= 0) s->cfg.connect_timeout_ms = 5000;
	if (s->cfg.idle_timeout_ms <= 0) s->cfg.idle_timeout_ms = 300000;
	if (s->cfg.max_conns == 0) s->cfg.max_conns = 4096;

	s->listen_fd = -1;
	s->epoll_fd = -1;
	s->wakeup_fd = -1;

	s->listen_fd = bind_listener(s->cfg.bind_host, s->cfg.bind_port, &s->bound_port);
	if (s->listen_fd < 0) {
		HW_WARN(STREAM_SNI_TAG, "failed to bind %s:%u: %s", s->cfg.bind_host, (unsigned)s->cfg.bind_port,
		        strerror(errno));
		free(s);
		return NULL;
	}

	s->epoll_fd = epoll_create1(EPOLL_CLOEXEC);
	s->wakeup_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	if (s->epoll_fd < 0 || s->wakeup_fd < 0) {
		hw_stream_sni_stop(s);
		return NULL;
	}

	s->listen_ref.kind = SNI_FD_LISTEN;
	s->wakeup_ref.kind = SNI_FD_WAKEUP;

	struct epoll_event ev;
	memset(&ev, 0, sizeof(ev));
	ev.events = EPOLLIN;
	ev.data.ptr = &s->listen_ref;
	if (epoll_ctl(s->epoll_fd, EPOLL_CTL_ADD, s->listen_fd, &ev) != 0) {
		hw_stream_sni_stop(s);
		return NULL;
	}
	ev.data.ptr = &s->wakeup_ref;
	if (epoll_ctl(s->epoll_fd, EPOLL_CTL_ADD, s->wakeup_fd, &ev) != 0) {
		hw_stream_sni_stop(s);
		return NULL;
	}

	if (pthread_create(&s->thread, NULL, stream_sni_thread, s) != 0) {
		hw_stream_sni_stop(s);
		return NULL;
	}
	s->thread_started = 1;
	return s;
}

uint16_t hw_stream_sni_port(const hw_stream_sni *s) {
	return s ? s->bound_port : 0;
}

void hw_stream_sni_stop(hw_stream_sni *s) {
	if (!s) return;
	atomic_store_explicit(&s->stop_flag, 1, memory_order_release);
	if (s->wakeup_fd >= 0) {
		uint64_t one = 1;
		ssize_t wr = write(s->wakeup_fd, &one, sizeof(one));
		(void)wr;
	}
	if (s->thread_started) {
		(void)pthread_join(s->thread, NULL);
		s->thread_started = 0;
	}
	if (s->listen_fd >= 0) close(s->listen_fd);
	if (s->wakeup_fd >= 0) close(s->wakeup_fd);
	if (s->epoll_fd >= 0) close(s->epoll_fd);
	free(s);
}

#else // !__linux__

hw_stream_sni *hw_stream_sni_start(const hw_stream_sni_config *cfg) {
	(void)cfg;
	errno = ENOSYS;
	return NULL;
}

uint16_t hw_stream_sni_port(const hw_stream_sni *s) {
	(void)s;
	return 0;
}

void hw_stream_sni_stop(hw_stream_sni *s) {
	(void)s;
}

#endif
