/*
 * apps/warp_socks5.c - Native C11 port of warp-pinned-socks5.py.
 *
 * Loopback-only SO_MARK-pinned SOCKS5 listeners for WARP tunnels on edge.
 * Implements HW_APP_ABI_VERSION 1 (include/holywisp/app.h) as a loadable
 * shared module (libhw_warp_socks5.so):
 *   - Default 23 listeners on 127.0.0.1:11101..11123 mapped to SO_MARK
 *     0x7703..0x7719 (warp2..warp24), matching /usr/local/bin/warp-pinned-socks5.py.
 *   - Env/host->arg overrides: WARP_SOCKS5_BASE_PORT / base_port,
 *     WARP_SOCKS5_COUNT / count, WARP_SOCKS5_SKIP_MARK / skip_mark.
 *   - RFC 1928 SOCKS5 NO AUTH (0x05 0x00) + CONNECT (0x01) for IPv4 (atyp=1),
 *     domain (atyp=3), and IPv6 (atyp=4), with non-blocking timeouts, half-close
 *     aware bidirectional TCP relay, and instant shutdown() teardown.
 */
#include "holywisp/app.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#define WS5_DEFAULT_BASE_PORT  11101
#define WS5_DEFAULT_COUNT      23
#define WS5_DEFAULT_BASE_MARK  0x7703u
#define WS5_DEFAULT_NAME_START 2u
#define WS5_MAX_LISTENERS      64
#define WS5_IO_TIMEOUT_MS      10000
#define WS5_CONNECT_TIMEOUT_MS 10000
#define WS5_RELAY_IDLE_MS      120000
#define WS5_RELAY_BUF_SIZE     65536

const hw_app_module *hw_app_module_v1(void);
int hw_app_health_v1(void *state, char *detail, size_t detail_cap);

typedef struct ws5_listener {
	int fd;
	uint16_t port;
	uint32_t mark;
	char name[16];
} ws5_listener;

typedef struct ws5_state ws5_state;

typedef struct ws5_conn {
	ws5_state *st;
	int client_fd;
	int upstream_fd;
	uint32_t mark;
	pthread_t thread;
	_Atomic int done;
	struct ws5_conn *prev;
	struct ws5_conn *next;
} ws5_conn;

struct ws5_state {
	ws5_listener listeners[WS5_MAX_LISTENERS];
	size_t listener_count;
	uint16_t base_port;
	int skip_mark;

	int wake_fds[2]; /* read=[0], write=[1] */
	_Atomic int stopping;
	pthread_t accept_thread;
	int accept_started;

	pthread_mutex_t mu;
	ws5_conn *conns_head;
	size_t active_conns;

	_Atomic uint64_t total_conns;
	_Atomic uint64_t failed_conns;
	_Atomic uint64_t bytes_c2u;
	_Atomic uint64_t bytes_u2c;
};

/* ---- Helpers ------------------------------------------------------------------------------- */

static uint64_t ws5_mono_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void ws5_trim_copy(const char *src, size_t len, char *dst, size_t cap) {
	if (!dst || cap == 0) return;
	size_t s = 0, e = len;
	while (s < e && isspace((unsigned char)src[s])) s++;
	while (e > s && isspace((unsigned char)src[e - 1])) e--;
	size_t n = e - s;
	if (n >= cap) n = cap - 1;
	if (n > 0) memcpy(dst, src + s, n);
	dst[n] = '\0';
}

static int ws5_parse_arg_kv(const char *arg, const char *key, char *out, size_t cap) {
	if (!arg || !key || !out || cap == 0) return 0;
	size_t klen = strlen(key);
	const char *p = arg;
	while (*p) {
		while (*p && (isspace((unsigned char)*p) || *p == ';' || *p == ',')) p++;
		if (!*p) break;
		const char *eq = strchr(p, '=');
		const char *end = p;
		while (*end && !isspace((unsigned char)*end) && *end != ';' && *end != ',') end++;
		if (eq && eq < end && (size_t)(eq - p) == klen && strncmp(p, key, klen) == 0) {
			ws5_trim_copy(eq + 1, (size_t)(end - (eq + 1)), out, cap);
			return out[0] != '\0';
		}
		p = end;
	}
	return 0;
}

static int ws5_parse_bool(const char *s, int def) {
	if (!s || !*s) return def;
	if (strcmp(s, "1") == 0 || strcasecmp(s, "true") == 0 || strcasecmp(s, "yes") == 0 || strcasecmp(s, "on") == 0) {
		return 1;
	}
	if (strcmp(s, "0") == 0 || strcasecmp(s, "false") == 0 || strcasecmp(s, "no") == 0 || strcasecmp(s, "off") == 0) {
		return 0;
	}
	return def;
}

static int ws5_parse_int_range(const char *s, int min_v, int max_v, int *out) {
	if (!s || !*s || !out) return -1;
	char *end = NULL;
	long v = strtol(s, &end, 10);
	if (end == s || *end != '\0' || v < min_v || v > max_v) return -1;
	*out = (int)v;
	return 0;
}

static int ws5_make_wake_pipe(int fds[2]) {
	fds[0] = -1;
	fds[1] = -1;
	if (pipe(fds) != 0) return -1;
	for (int i = 0; i < 2; i++) {
		int fl = fcntl(fds[i], F_GETFL, 0);
		if (fl >= 0) fcntl(fds[i], F_SETFL, fl | O_NONBLOCK);
		int fdfl = fcntl(fds[i], F_GETFD, 0);
		if (fdfl >= 0) fcntl(fds[i], F_SETFD, fdfl | FD_CLOEXEC);
	}
	return 0;
}

static void ws5_wake_signal(ws5_state *st) {
	if (st && st->wake_fds[1] >= 0) {
		char b = 1;
		ssize_t r = write(st->wake_fds[1], &b, 1);
		(void)r;
	}
}

static int ws5_wait_fd(int fd, short events, int wake_fd, int timeout_ms) {
	struct pollfd pfds[2];
	pfds[0].fd = fd;
	pfds[0].events = events;
	pfds[0].revents = 0;
	nfds_t n = 1;
	if (wake_fd >= 0) {
		pfds[1].fd = wake_fd;
		pfds[1].events = POLLIN;
		pfds[1].revents = 0;
		n = 2;
	}
	for (;;) {
		int pr = poll(pfds, n, timeout_ms);
		if (pr < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		if (pr == 0) {
			errno = ETIMEDOUT;
			return -1;
		}
		if (n == 2 && (pfds[1].revents & (POLLIN | POLLERR | POLLHUP))) {
			errno = ECANCELED;
			return -1;
		}
		return 0;
	}
}

static int ws5_read_exact(int fd, uint8_t *buf, size_t len, int wake_fd, int timeout_ms) {
	size_t off = 0;
	uint64_t deadline = ws5_mono_ms() + (uint64_t)timeout_ms;
	while (off < len) {
		uint64_t now = ws5_mono_ms();
		if (now >= deadline) {
			errno = ETIMEDOUT;
			return -1;
		}
		int rem = (int)(deadline - now);
		if (ws5_wait_fd(fd, POLLIN, wake_fd, rem) != 0) return -1;
		ssize_t n = hw_sys_recv(fd, buf + off, len - off, 0);
		if (n > 0) {
			off += (size_t)n;
			continue;
		}
		if (n == 0) {
			errno = EPIPE;
			return -1;
		}
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
		return -1;
	}
	return 0;
}

static int ws5_write_all(int fd, const uint8_t *buf, size_t len, int wake_fd, int timeout_ms) {
	size_t off = 0;
	uint64_t deadline = ws5_mono_ms() + (uint64_t)timeout_ms;
	while (off < len) {
		ssize_t n = hw_sys_send(fd, buf + off, len - off, HW_MSG_NOSIGNAL);
		if (n > 0) {
			off += (size_t)n;
			continue;
		}
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
			if (errno == EINTR) continue;
			uint64_t now = ws5_mono_ms();
			if (now >= deadline) {
				errno = ETIMEDOUT;
				return -1;
			}
			int rem = (int)(deadline - now);
			if (ws5_wait_fd(fd, POLLOUT, wake_fd, rem) != 0) return -1;
			continue;
		}
		return -1;
	}
	return 0;
}

static void ws5_send_reply(int fd, uint8_t rep, int wake_fd) {
	uint8_t pkt[10] = {0x05, rep, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
	(void)ws5_write_all(fd, pkt, sizeof(pkt), wake_fd, WS5_IO_TIMEOUT_MS);
}

/* ---- Outbound connect with SO_MARK --------------------------------------------------------- */

static int ws5_connect_marked_addr(const struct sockaddr *addr, socklen_t alen, uint32_t mark, int skip_mark,
                                   int wake_fd) {
	int fd = hw_sys_socket(addr->sa_family, SOCK_STREAM, 0, 1);
	if (fd < 0) return -1;
	if (!skip_mark && hw_sys_set_mark(fd, mark) != 0) {
		close(fd);
		return -1;
	}
	int rc = hw_sys_connect(fd, addr, alen);
	if (rc == 0) return fd;
	if (errno == EINPROGRESS) {
		if (ws5_wait_fd(fd, POLLOUT, wake_fd, WS5_CONNECT_TIMEOUT_MS) == 0) {
			int so_err = 0;
			socklen_t slen = sizeof(so_err);
			if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) == 0 && so_err == 0) {
				return fd;
			}
		}
	}
	close(fd);
	return -1;
}

static int ws5_connect_marked(const char *host, uint16_t port, uint32_t mark, int skip_mark, int wake_fd) {
	char port_str[16];
	snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);

	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;

	struct addrinfo *res = NULL;
	if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) return -1;

	int connected_fd = -1;
	for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
		connected_fd = ws5_connect_marked_addr(ai->ai_addr, ai->ai_addrlen, mark, skip_mark, wake_fd);
		if (connected_fd >= 0 || errno == ECANCELED) break;
	}
	freeaddrinfo(res);
	return connected_fd;
}

/* ---- Bidirectional half-close-aware relay -------------------------------------------------- */

typedef struct ws5_pipe_buf {
	uint8_t *data;
	size_t off;
	size_t len;
	int src_eof;
	int dst_shut;
} ws5_pipe_buf;

static void ws5_relay_step_read(int src_fd, ws5_pipe_buf *b) {
	if (b->src_eof || b->len >= WS5_RELAY_BUF_SIZE) return;
	if (b->off > 0 && b->off == b->len) {
		b->off = 0;
		b->len = 0;
	}
	size_t avail = WS5_RELAY_BUF_SIZE - b->len;
	if (avail == 0) return;
	ssize_t n = hw_sys_recv(src_fd, b->data + b->len, avail, 0);
	if (n > 0) {
		b->len += (size_t)n;
	} else if (n == 0) {
		b->src_eof = 1;
	} else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
		b->src_eof = 1;
	}
}

static int ws5_relay_step_write(int dst_fd, ws5_pipe_buf *b, _Atomic uint64_t *counter) {
	if (b->off < b->len) {
		ssize_t n = hw_sys_send(dst_fd, b->data + b->off, b->len - b->off, HW_MSG_NOSIGNAL);
		if (n > 0) {
			b->off += (size_t)n;
			atomic_fetch_add_explicit(counter, (uint64_t)n, memory_order_relaxed);
			if (b->off == b->len) {
				b->off = 0;
				b->len = 0;
			}
			return 0;
		}
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return 0;
		return -1;
	}
	if (b->src_eof && !b->dst_shut) {
		shutdown(dst_fd, SHUT_WR);
		b->dst_shut = 1;
	}
	return 0;
}

static void ws5_relay(ws5_state *st, int cfd, int ufd) {
	uint8_t *buf_c2u = malloc(WS5_RELAY_BUF_SIZE * 2);
	if (!buf_c2u) return;
	uint8_t *buf_u2c = buf_c2u + WS5_RELAY_BUF_SIZE;

	ws5_pipe_buf c2u = {buf_c2u, 0, 0, 0, 0};
	ws5_pipe_buf u2c = {buf_u2c, 0, 0, 0, 0};

	while (!atomic_load_explicit(&st->stopping, memory_order_relaxed) && !(c2u.dst_shut && u2c.dst_shut)) {
		struct pollfd pfds[3];
		pfds[0].fd = cfd;
		pfds[0].events = 0;
		pfds[0].revents = 0;
		if (!c2u.src_eof && c2u.len < WS5_RELAY_BUF_SIZE) pfds[0].events |= POLLIN;
		if (u2c.off < u2c.len) pfds[0].events |= POLLOUT;

		pfds[1].fd = ufd;
		pfds[1].events = 0;
		pfds[1].revents = 0;
		if (!u2c.src_eof && u2c.len < WS5_RELAY_BUF_SIZE) pfds[1].events |= POLLIN;
		if (c2u.off < c2u.len) pfds[1].events |= POLLOUT;

		pfds[2].fd = st->wake_fds[0];
		pfds[2].events = POLLIN;
		pfds[2].revents = 0;

		int pr = poll(pfds, 3, WS5_RELAY_IDLE_MS);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (pr == 0) break;
		if (pfds[2].revents & (POLLIN | POLLERR | POLLHUP)) break;

		if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) ws5_relay_step_read(cfd, &c2u);
		if (pfds[1].revents & (POLLIN | POLLHUP | POLLERR)) ws5_relay_step_read(ufd, &u2c);

		if (ws5_relay_step_write(ufd, &c2u, &st->bytes_c2u) != 0) break;
		if (ws5_relay_step_write(cfd, &u2c, &st->bytes_u2c) != 0) break;

		if (c2u.src_eof && c2u.off == c2u.len && !c2u.dst_shut) {
			shutdown(ufd, SHUT_WR);
			c2u.dst_shut = 1;
		}
		if (u2c.src_eof && u2c.off == u2c.len && !u2c.dst_shut) {
			shutdown(cfd, SHUT_WR);
			u2c.dst_shut = 1;
		}
	}

	free(buf_c2u);
}

/* ---- Client handler & accept loop ---------------------------------------------------------- */

static void *ws5_client_main(void *arg) {
	ws5_conn *c = (ws5_conn *)arg;
	ws5_state *st = c->st;
	int cfd = c->client_fd;
	int wake_fd = st->wake_fds[0];

	uint8_t hdr[2];
	if (ws5_read_exact(cfd, hdr, 2, wake_fd, WS5_IO_TIMEOUT_MS) != 0 || hdr[0] != 0x05) {
		atomic_fetch_add_explicit(&st->failed_conns, 1, memory_order_relaxed);
		goto done;
	}
	uint8_t methods[256];
	if (hdr[1] > 0 && ws5_read_exact(cfd, methods, hdr[1], wake_fd, WS5_IO_TIMEOUT_MS) != 0) {
		atomic_fetch_add_explicit(&st->failed_conns, 1, memory_order_relaxed);
		goto done;
	}
	uint8_t auth_ok[2] = {0x05, 0x00};
	if (ws5_write_all(cfd, auth_ok, 2, wake_fd, WS5_IO_TIMEOUT_MS) != 0) {
		atomic_fetch_add_explicit(&st->failed_conns, 1, memory_order_relaxed);
		goto done;
	}

	uint8_t req[4];
	if (ws5_read_exact(cfd, req, 4, wake_fd, WS5_IO_TIMEOUT_MS) != 0) {
		atomic_fetch_add_explicit(&st->failed_conns, 1, memory_order_relaxed);
		goto done;
	}
	if (req[0] != 0x05 || req[1] != 0x01) {
		ws5_send_reply(cfd, 0x07, wake_fd);
		atomic_fetch_add_explicit(&st->failed_conns, 1, memory_order_relaxed);
		goto done;
	}

	char host[256];
	struct sockaddr_storage direct_ss;
	socklen_t direct_len = 0;
	int have_direct = 0;
	uint8_t atyp = req[3];
	if (atyp == 1) {
		uint8_t raw[4];
		if (ws5_read_exact(cfd, raw, 4, wake_fd, WS5_IO_TIMEOUT_MS) != 0) {
			atomic_fetch_add_explicit(&st->failed_conns, 1, memory_order_relaxed);
			goto done;
		}
		struct sockaddr_in sin;
		memset(&sin, 0, sizeof(sin));
		sin.sin_family = AF_INET;
		memcpy(&sin.sin_addr, raw, 4);
		memcpy(&direct_ss, &sin, sizeof(sin));
		direct_len = sizeof(sin);
		have_direct = 1;
	} else if (atyp == 3) {
		uint8_t dlen = 0;
		if (ws5_read_exact(cfd, &dlen, 1, wake_fd, WS5_IO_TIMEOUT_MS) != 0 || dlen == 0) {
			atomic_fetch_add_explicit(&st->failed_conns, 1, memory_order_relaxed);
			goto done;
		}
		if (ws5_read_exact(cfd, (uint8_t *)host, dlen, wake_fd, WS5_IO_TIMEOUT_MS) != 0) {
			atomic_fetch_add_explicit(&st->failed_conns, 1, memory_order_relaxed);
			goto done;
		}
		host[dlen] = '\0';
	} else if (atyp == 4) {
		uint8_t raw[16];
		if (ws5_read_exact(cfd, raw, 16, wake_fd, WS5_IO_TIMEOUT_MS) != 0) {
			atomic_fetch_add_explicit(&st->failed_conns, 1, memory_order_relaxed);
			goto done;
		}
		struct sockaddr_in6 sin6;
		memset(&sin6, 0, sizeof(sin6));
		sin6.sin6_family = AF_INET6;
		memcpy(&sin6.sin6_addr, raw, 16);
		memcpy(&direct_ss, &sin6, sizeof(sin6));
		direct_len = sizeof(sin6);
		have_direct = 1;
	} else {
		ws5_send_reply(cfd, 0x08, wake_fd);
		atomic_fetch_add_explicit(&st->failed_conns, 1, memory_order_relaxed);
		goto done;
	}

	uint8_t pbuf[2];
	if (ws5_read_exact(cfd, pbuf, 2, wake_fd, WS5_IO_TIMEOUT_MS) != 0) {
		atomic_fetch_add_explicit(&st->failed_conns, 1, memory_order_relaxed);
		goto done;
	}
	uint16_t port = (uint16_t)(((uint16_t)pbuf[0] << 8) | pbuf[1]);

	int ufd;
	if (have_direct) {
		if (direct_ss.ss_family == AF_INET) {
			((struct sockaddr_in *)&direct_ss)->sin_port = htons(port);
		} else {
			((struct sockaddr_in6 *)&direct_ss)->sin6_port = htons(port);
		}
		ufd = ws5_connect_marked_addr((struct sockaddr *)&direct_ss, direct_len, c->mark, st->skip_mark, wake_fd);
	} else {
		ufd = ws5_connect_marked(host, port, c->mark, st->skip_mark, wake_fd);
	}
	if (ufd < 0) {
		if (!atomic_load_explicit(&st->stopping, memory_order_relaxed)) ws5_send_reply(cfd, 0x05, wake_fd);
		atomic_fetch_add_explicit(&st->failed_conns, 1, memory_order_relaxed);
		goto done;
	}

	pthread_mutex_lock(&st->mu);
	if (atomic_load_explicit(&st->stopping, memory_order_relaxed)) {
		pthread_mutex_unlock(&st->mu);
		close(ufd);
		goto done;
	}
	c->upstream_fd = ufd;
	pthread_mutex_unlock(&st->mu);

	uint8_t ok_rep[10] = {0x05, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
	if (ws5_write_all(cfd, ok_rep, sizeof(ok_rep), wake_fd, WS5_IO_TIMEOUT_MS) != 0) {
		atomic_fetch_add_explicit(&st->failed_conns, 1, memory_order_relaxed);
		goto done;
	}

	ws5_relay(st, cfd, ufd);

done:
	pthread_mutex_lock(&st->mu);
	if (c->upstream_fd >= 0) {
		close(c->upstream_fd);
		c->upstream_fd = -1;
	}
	if (c->client_fd >= 0) {
		close(c->client_fd);
		c->client_fd = -1;
	}
	atomic_store_explicit(&c->done, 1, memory_order_release);
	pthread_mutex_unlock(&st->mu);
	return NULL;
}

static void ws5_reap_done(ws5_state *st) {
	ws5_conn *reap = NULL;
	pthread_mutex_lock(&st->mu);
	ws5_conn *cur = st->conns_head;
	while (cur) {
		ws5_conn *next = cur->next;
		if (atomic_load_explicit(&cur->done, memory_order_acquire)) {
			if (cur->prev)
				cur->prev->next = cur->next;
			else
				st->conns_head = cur->next;
			if (cur->next) cur->next->prev = cur->prev;
			st->active_conns--;
			cur->next = reap;
			reap = cur;
		}
		cur = next;
	}
	pthread_mutex_unlock(&st->mu);

	while (reap) {
		ws5_conn *next = reap->next;
		pthread_join(reap->thread, NULL);
		free(reap);
		reap = next;
	}
}

static void *ws5_accept_main(void *arg) {
	ws5_state *st = (ws5_state *)arg;
	struct pollfd pfds[WS5_MAX_LISTENERS + 1];

	while (!atomic_load_explicit(&st->stopping, memory_order_relaxed)) {
		ws5_reap_done(st);

		size_t n = st->listener_count;
		for (size_t i = 0; i < n; i++) {
			pfds[i].fd = st->listeners[i].fd;
			pfds[i].events = POLLIN;
			pfds[i].revents = 0;
		}
		pfds[n].fd = st->wake_fds[0];
		pfds[n].events = POLLIN;
		pfds[n].revents = 0;

		int pr = poll(pfds, (nfds_t)(n + 1), 1000);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (pr == 0) continue;
		if (pfds[n].revents & (POLLIN | POLLERR | POLLHUP)) break;

		for (size_t i = 0; i < n; i++) {
			if (!(pfds[i].revents & POLLIN)) continue;
			for (;;) {
				int cfd = hw_sys_accept(st->listeners[i].fd, NULL, NULL);
				if (cfd < 0) break;
				ws5_conn *c = calloc(1, sizeof(*c));
				if (!c) {
					close(cfd);
					continue;
				}
				c->st = st;
				c->client_fd = cfd;
				c->upstream_fd = -1;
				c->mark = st->listeners[i].mark;

				pthread_mutex_lock(&st->mu);
				c->next = st->conns_head;
				if (st->conns_head) st->conns_head->prev = c;
				st->conns_head = c;
				st->active_conns++;
				pthread_mutex_unlock(&st->mu);

				atomic_fetch_add_explicit(&st->total_conns, 1, memory_order_relaxed);
				if (pthread_create(&c->thread, NULL, ws5_client_main, c) != 0) {
					pthread_mutex_lock(&st->mu);
					if (c->prev)
						c->prev->next = c->next;
					else
						st->conns_head = c->next;
					if (c->next) c->next->prev = c->prev;
					st->active_conns--;
					pthread_mutex_unlock(&st->mu);
					close(cfd);
					free(c);
				}
			}
		}
	}
	return NULL;
}

static int ws5_bind_loopback(uint16_t port, uint16_t *actual_port_out) {
	int fd = hw_sys_socket(AF_INET, SOCK_STREAM, 0, 1);
	if (fd < 0) return -1;
	int one = 1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = htons(port);

	if (bind(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0 || listen(fd, 128) != 0) {
		close(fd);
		return -1;
	}
	socklen_t len = sizeof(sin);
	if (getsockname(fd, (struct sockaddr *)&sin, &len) != 0) {
		close(fd);
		return -1;
	}
	if (actual_port_out) *actual_port_out = ntohs(sin.sin_port);
	return fd;
}

/* ---- hw_app_module v1 callbacks ------------------------------------------------------------ */

static void ws5_destroy(void *state) {
	ws5_state *st = (ws5_state *)state;
	if (!st) return;

	atomic_store_explicit(&st->stopping, 1, memory_order_release);
	ws5_wake_signal(st);

	if (st->accept_started) {
		pthread_join(st->accept_thread, NULL);
		st->accept_started = 0;
	}

	/* Shut down active client/upstream sockets so all relay threads exit immediately. */
	pthread_mutex_lock(&st->mu);
	for (ws5_conn *c = st->conns_head; c; c = c->next) {
		if (c->client_fd >= 0) shutdown(c->client_fd, SHUT_RDWR);
		if (c->upstream_fd >= 0) shutdown(c->upstream_fd, SHUT_RDWR);
	}
	ws5_conn *head = st->conns_head;
	st->conns_head = NULL;
	st->active_conns = 0;
	pthread_mutex_unlock(&st->mu);

	while (head) {
		ws5_conn *next = head->next;
		pthread_join(head->thread, NULL);
		free(head);
		head = next;
	}

	for (size_t i = 0; i < st->listener_count; i++) {
		if (st->listeners[i].fd >= 0) {
			close(st->listeners[i].fd);
			st->listeners[i].fd = -1;
		}
	}
	if (st->wake_fds[0] >= 0) close(st->wake_fds[0]);
	if (st->wake_fds[1] >= 0) close(st->wake_fds[1]);
	pthread_mutex_destroy(&st->mu);
	free(st);
}

static void *ws5_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	int base_port = WS5_DEFAULT_BASE_PORT;
	int count = WS5_DEFAULT_COUNT;
	int skip_mark = 0;

	const char *env_bp = getenv("WARP_SOCKS5_BASE_PORT");
	if (env_bp && *env_bp) {
		if (ws5_parse_int_range(env_bp, 0, 65535, &base_port) != 0) {
			if (err && err_cap) snprintf(err, err_cap, "invalid WARP_SOCKS5_BASE_PORT");
			return NULL;
		}
	}
	const char *env_cnt = getenv("WARP_SOCKS5_COUNT");
	if (env_cnt && *env_cnt) {
		if (ws5_parse_int_range(env_cnt, 1, WS5_MAX_LISTENERS, &count) != 0) {
			if (err && err_cap) snprintf(err, err_cap, "invalid WARP_SOCKS5_COUNT");
			return NULL;
		}
	}
	const char *env_skip = getenv("WARP_SOCKS5_SKIP_MARK");
	if (env_skip && *env_skip) skip_mark = ws5_parse_bool(env_skip, 0);

	if (host && host->arg && *host->arg) {
		char tmp[64];
		if (ws5_parse_arg_kv(host->arg, "base_port", tmp, sizeof(tmp))) {
			if (ws5_parse_int_range(tmp, 0, 65535, &base_port) != 0) {
				if (err && err_cap) snprintf(err, err_cap, "invalid base_port arg");
				return NULL;
			}
		}
		if (ws5_parse_arg_kv(host->arg, "count", tmp, sizeof(tmp))) {
			if (ws5_parse_int_range(tmp, 1, WS5_MAX_LISTENERS, &count) != 0) {
				if (err && err_cap) snprintf(err, err_cap, "invalid count arg");
				return NULL;
			}
		}
		if (ws5_parse_arg_kv(host->arg, "skip_mark", tmp, sizeof(tmp))) {
			skip_mark = ws5_parse_bool(tmp, skip_mark);
		}
	}

	if (base_port > 0 && base_port + count - 1 > 65535) {
		if (err && err_cap) snprintf(err, err_cap, "listener port range overflows 65535");
		return NULL;
	}

	ws5_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	st->wake_fds[0] = -1;
	st->wake_fds[1] = -1;
	st->base_port = (uint16_t)base_port;
	st->skip_mark = skip_mark;
	pthread_mutex_init(&st->mu, NULL);

	for (size_t i = 0; i < WS5_MAX_LISTENERS; i++) st->listeners[i].fd = -1;

	if (ws5_make_wake_pipe(st->wake_fds) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "pipe failed: %s", strerror(errno));
		ws5_destroy(st);
		return NULL;
	}

	for (int i = 0; i < count; i++) {
		uint16_t req_port = (base_port == 0) ? 0 : (uint16_t)(base_port + i);
		uint16_t actual_port = 0;
		int fd = ws5_bind_loopback(req_port, &actual_port);
		if (fd < 0) {
			if (err && err_cap) {
				snprintf(err, err_cap, "bind 127.0.0.1:%u failed: %s", (unsigned)req_port, strerror(errno));
			}
			ws5_destroy(st);
			return NULL;
		}
		ws5_listener *l = &st->listeners[st->listener_count++];
		l->fd = fd;
		l->port = actual_port;
		l->mark = WS5_DEFAULT_BASE_MARK + (uint32_t)i;
		snprintf(l->name, sizeof(l->name), "warp%u", WS5_DEFAULT_NAME_START + (unsigned)i);
	}

	if (pthread_create(&st->accept_thread, NULL, ws5_accept_main, st) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "pthread_create failed");
		ws5_destroy(st);
		return NULL;
	}
	st->accept_started = 1;
	return st;
}

static void ws5_resp_set_json(hw_app_http_resp *resp, int status, const char *json, size_t len) {
	resp->status = status;
	memcpy(resp->content_type, "application/json; charset=utf-8", 32);
	if (len < HW_APP_INLINE_BODY && (!resp->body || resp->body == resp->inline_body)) {
		resp->body = resp->inline_body;
		resp->body_cap = HW_APP_INLINE_BODY - 1;
		memcpy(resp->body, json, len);
		resp->body[len] = '\0';
		resp->body_len = len;
		return;
	}
	uint8_t *old_heap = (resp->body && resp->body != resp->inline_body) ? resp->body : NULL;
	uint8_t *nb = realloc(old_heap, len + 1);
	if (!nb) return;
	memcpy(nb, json, len);
	nb[len] = '\0';
	resp->body = nb;
	resp->body_len = len;
	resp->body_cap = len;
}

static int ws5_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	ws5_state *st = (ws5_state *)state;
	if (!st || !req || !req->path || !resp) return 0;
	if (strcmp(req->path, "/_warp_socks5/health") != 0) return 0;

	char json[4096];
	size_t off = 0;
	pthread_mutex_lock(&st->mu);
	size_t active = st->active_conns;
	pthread_mutex_unlock(&st->mu);

	int n = snprintf(json, sizeof(json),
	                 "{\"ok\":true,\"count\":%zu,\"skip_mark\":%s,\"active_conns\":%zu,"
	                 "\"total_conns\":%llu,\"failed_conns\":%llu,\"bytes_c2u\":%llu,\"bytes_u2c\":%llu,\"ports\":[",
	                 st->listener_count, st->skip_mark ? "true" : "false", active,
	                 (unsigned long long)atomic_load_explicit(&st->total_conns, memory_order_relaxed),
	                 (unsigned long long)atomic_load_explicit(&st->failed_conns, memory_order_relaxed),
	                 (unsigned long long)atomic_load_explicit(&st->bytes_c2u, memory_order_relaxed),
	                 (unsigned long long)atomic_load_explicit(&st->bytes_u2c, memory_order_relaxed));
	if (n < 0 || (size_t)n >= sizeof(json)) return -1;
	off = (size_t)n;
	for (size_t i = 0; i < st->listener_count; i++) {
		n = snprintf(json + off, sizeof(json) - off, "%s%u", i ? "," : "", (unsigned)st->listeners[i].port);
		if (n < 0 || off + (size_t)n >= sizeof(json)) return -1;
		off += (size_t)n;
	}
	n = snprintf(json + off, sizeof(json) - off, "],\"marks\":[");
	if (n < 0 || off + (size_t)n >= sizeof(json)) return -1;
	off += (size_t)n;
	for (size_t i = 0; i < st->listener_count; i++) {
		n = snprintf(json + off, sizeof(json) - off, "%s\"0x%x\"", i ? "," : "", (unsigned)st->listeners[i].mark);
		if (n < 0 || off + (size_t)n >= sizeof(json)) return -1;
		off += (size_t)n;
	}
	n = snprintf(json + off, sizeof(json) - off, "]}");
	if (n < 0 || off + (size_t)n >= sizeof(json)) return -1;
	off += (size_t)n;
	ws5_resp_set_json(resp, 200, json, off);
	return 1;
}

static const hw_app_module g_warp_socks5_mod = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "warp_socks5",
    .default_mounts = {"/_warp_socks5"},
    .default_mount_count = 1,
    .init = ws5_init,
    .on_http = ws5_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = ws5_destroy,
};

const hw_app_module *hw_app_module_v1(void) {
	return &g_warp_socks5_mod;
}

int hw_app_health_v1(void *state, char *detail, size_t detail_cap) {
	ws5_state *st = (ws5_state *)state;
	if (!st) {
		if (detail && detail_cap) snprintf(detail, detail_cap, "not initialized");
		return -1;
	}
	pthread_mutex_lock(&st->mu);
	size_t active = st->active_conns;
	pthread_mutex_unlock(&st->mu);
	if (detail && detail_cap) {
		snprintf(detail, detail_cap, "listeners=%zu port0=%u mark0=0x%x skip_mark=%d active=%zu total=%llu",
		         st->listener_count, st->listener_count ? (unsigned)st->listeners[0].port : 0u,
		         st->listener_count ? (unsigned)st->listeners[0].mark : 0u, st->skip_mark, active,
		         (unsigned long long)atomic_load_explicit(&st->total_conns, memory_order_relaxed));
	}
	return (st->listener_count > 0 && !atomic_load_explicit(&st->stopping, memory_order_relaxed)) ? 0 : -1;
}
