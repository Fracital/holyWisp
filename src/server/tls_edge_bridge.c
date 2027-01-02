/*
 * server/tls_edge_bridge.c - non-blocking multi-worker SO_REUSEPORT epoll TCP :443 TLS terminator
 * and :80 HTTP handler.
 */
#include "tls_edge_bridge.h"

#if defined(__linux__) && defined(HW_HAVE_OPENSSL)

#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/net.h"
#include "holywisp/smap.h"
#include "holywisp/sys.h"
#include "holywisp/ws.h"

#include "cf_ips.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/uio.h>

#define EB_MAX_EVENTS      64
#define EB_BUF_CAP         32768
#define EB_COMPACT_THRESH  4096
#define EB_HTTP_REQ_CAP    8192
#define EB_IP_BUCKETS      4096 // power of 2 open-addressed per-IP conn tracker
#define EB_DEF_MAX_PER_IP  256
#define EB_DEF_MAX_TOTAL   8192
#define EB_DEF_HS_TMO_MS   10000
#define EB_DEF_HCLOSE_MS   10000
#define EB_DEF_IDLE_MS     180000
#define EB_DEF_SHUTDOWN_MS 2000
#define EB_DEF_PRECONN_MS  60000
#define EB_VIOL_BAN_THRESH 64
#define EB_VIOL_WINDOW_MS  10000
#define EB_AUTO_BAN_TTL_MS 60000
#define EB_IP_TOMB         '\x01'
#define EB_MIN_WORKERS     2
#define EB_MAX_WORKERS     16

typedef struct eb_ip_slot {
	char ip[64];
	int active;
	int violations;
	uint64_t viol_window_ms;
} eb_ip_slot;

typedef enum {
	EB_ROLE_HTTPS_CLIENT = 1,
	EB_ROLE_HTTPS_BACKEND = 2,
	EB_ROLE_HTTP80 = 3,
} eb_role;

typedef struct eb_conn eb_conn;
typedef struct eb_worker eb_worker;

typedef struct eb_fd_tag {
	eb_role role;
	eb_conn *conn;
} eb_fd_tag;

struct eb_conn {
	eb_worker *worker;
	int client_fd;
	int backend_fd;
	uint32_t client_events;
	uint32_t backend_events;
	hw_tls_tcp_conn *tls;
	eb_fd_tag client_tag;
	eb_fd_tag backend_tag;
	size_t c2b_off;
	size_t c2b_len;
	size_t c2b_scanned;
	size_t b2c_off;
	size_t b2c_len;
	size_t http_req_len;
	size_t http80_scanned;
	size_t http80_nul_scanned;
	size_t http_resp_off;
	size_t http_resp_len;
	int client_eof;
	int backend_eof;
	int backend_connecting;
	int backend_shut_wr;
	int closing;
	int tls_shutting_down;
	int client_shut_wr;
	char peer_ip[64];
	size_t peer_ip_len;
	eb_ip_slot *ip_slot;
	int is_cf;
	int is_loopback;
	int counted_ip;
	int is_upgraded;
	int ip_injected;
	int resp_checked;
	uint8_t resp_head[12];
	size_t resp_head_len;
	uint64_t created_ms;
	uint64_t last_active_ms;
	uint64_t half_closed_ms;
	eb_conn *next;
	eb_conn *prev;
	eb_conn *dead_next;
	// I/O buffers live at the end so accept can zero only metadata [0..offsetof(eb_conn, io)).
	union {
		struct {
			uint8_t c2b_buf[EB_BUF_CAP];
			uint8_t b2c_buf[EB_BUF_CAP];
		} https;
		struct {
			char req[EB_HTTP_REQ_CAP];
			char resp[EB_HTTP_REQ_CAP];
		} http80;
	} io;
};

struct eb_worker {
	hw_tls_edge_bridge *bridge;
	int id;
	int epfd;
	int wake_fd;
	int http_listen_fd;
	int https_listen_fd;
	pthread_t thread;
	int thread_started;
	int active_conns;
	uint64_t last_sweep_ms;
	uint64_t last_ban_sweep_ms;
	eb_ip_slot *ip_tab;
	eb_conn *conns;
	eb_conn *dead;
};

struct hw_tls_edge_bridge {
	hw_tls_edge_bridge_config cfg;
	uint16_t bound_http_port;
	uint16_t bound_https_port;
	atomic_int stop_req;
	atomic_int total_conns;
	int nworkers;
	eb_worker *workers;
};

static inline uint32_t eb_rd32_le(const char *p) {
	uint32_t v;
	memcpy(&v, p, sizeof(v));
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap32(v);
#endif
	return v;
}

static inline uint64_t eb_rd64_le(const char *p) {
	uint64_t v;
	memcpy(&v, p, sizeof(v));
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap64(v);
#endif
	return v;
}

static uint32_t eb_ip_hash(const char *ip, size_t ip_len) {
	return (uint32_t)hw_hash_bytes(ip, ip_len);
}

static int eb_is_loopback_sockaddr(const struct sockaddr *peer) {
	if (!peer) return 0;
	if (peer->sa_family == AF_INET) {
		const struct sockaddr_in *s4 = (const struct sockaddr_in *)peer;
		return s4->sin_addr.s_addr == htonl(INADDR_LOOPBACK);
	}
	if (peer->sa_family == AF_INET6) {
		const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)peer;
		if (IN6_IS_ADDR_LOOPBACK(&s6->sin6_addr)) return 1;
		if (IN6_IS_ADDR_V4MAPPED(&s6->sin6_addr)) {
			uint32_t v4;
			memcpy(&v4, &s6->sin6_addr.s6_addr[12], 4);
			return v4 == htonl(INADDR_LOOPBACK);
		}
	}
	return 0;
}

static eb_ip_slot *eb_ip_find(eb_worker *w, const char *ip, size_t ip_len, int create, uint64_t now_ms) {
	if (!w || !w->ip_tab || !ip || ip_len == 0) return NULL;
	uint32_t mask = EB_IP_BUCKETS - 1;
	uint32_t idx = eb_ip_hash(ip, ip_len) & mask;
	eb_ip_slot *empty = NULL;
	for (uint32_t i = 0; i < 64; i++) {
		eb_ip_slot *s = &w->ip_tab[(idx + i) & mask];
		if (s->ip[0] == '\0') {
			if (!empty) empty = s;
			break;
		}
		if (s->ip[0] == EB_IP_TOMB) {
			if (!empty) empty = s;
			continue;
		}
		if (s->active == 0 && s->violations > 0 && now_ms > 0 && now_ms - s->viol_window_ms > EB_VIOL_WINDOW_MS) {
			s->violations = 0;
		}
		if (strcmp(s->ip, ip) == 0) return s;
		if (!empty && s->active == 0 && s->violations == 0) empty = s;
	}
	if (!create || !empty) return NULL;
	if (ip_len >= sizeof(empty->ip)) ip_len = sizeof(empty->ip) - 1;
	memcpy(empty->ip, ip, ip_len);
	empty->ip[ip_len] = '\0';
	empty->active = 0;
	empty->violations = 0;
	empty->viol_window_ms = 0;
	return empty;
}

static void eb_ip_note_violation(eb_worker *w, const char *ip, size_t ip_len, uint64_t now_ms, const char *reason) {
	if (!w || !ip || ip_len == 0) return;
	eb_ip_slot *s = eb_ip_find(w, ip, ip_len, 1, now_ms);
	if (!s) return;
	if (now_ms - s->viol_window_ms > EB_VIOL_WINDOW_MS) {
		s->viol_window_ms = now_ms;
		s->violations = 0;
	}
	s->violations++;
	if (s->violations >= EB_VIOL_BAN_THRESH && w->bridge->cfg.dos) {
		hw_dos_ban_add(w->bridge->cfg.dos, ip, EB_AUTO_BAN_TTL_MS, now_ms);
		s->violations = 0;
		HW_WARN_LIMITED("edge-dos", "auto-banned %s for %ds (%s)", ip, EB_AUTO_BAN_TTL_MS / 1000, reason);
	}
}

static int eb_admit_peer(eb_worker *w, const struct sockaddr *peer, char peer_ip[64], size_t *ip_len_out,
                         eb_ip_slot **slot_out, int *is_cf_out, int *is_lb_out, uint64_t now_ms) {
	hw_tls_edge_bridge *b = w->bridge;
	peer_ip[0] = '\0';
	size_t ip_len = 0;
	if (peer) {
		if (peer->sa_family == AF_INET) {
			const struct sockaddr_in *s4 = (const struct sockaddr_in *)peer;
			if (inet_ntop(AF_INET, &s4->sin_addr, peer_ip, 64)) ip_len = strlen(peer_ip);
		} else if (peer->sa_family == AF_INET6) {
			const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)peer;
			if (inet_ntop(AF_INET6, &s6->sin6_addr, peer_ip, 64)) ip_len = strlen(peer_ip);
		}
	}
	int is_lb = eb_is_loopback_sockaddr(peer);
	int is_cf = (!is_lb && peer) ? hw_cf_is_cloudflare_ip(peer) : 0;
	*ip_len_out = ip_len;
	*slot_out = NULL;
	*is_cf_out = is_cf;
	*is_lb_out = is_lb;
	int max_total = b->cfg.max_conns_total > 0 ? b->cfg.max_conns_total : EB_DEF_MAX_TOTAL;
	int prev_total = atomic_fetch_add_explicit(&b->total_conns, 1, memory_order_relaxed);
	if (prev_total >= max_total) {
		atomic_fetch_sub_explicit(&b->total_conns, 1, memory_order_relaxed);
		HW_WARN_LIMITED("edge-dos", "global edge connection cap (%d) reached; dropping %s", max_total,
		                ip_len > 0 ? peer_ip : "unknown");
		return 0;
	}
	if (!is_lb && !is_cf && ip_len > 0) {
		if (b->cfg.dos && hw_dos_is_banned(b->cfg.dos, peer_ip, now_ms)) {
			atomic_fetch_sub_explicit(&b->total_conns, 1, memory_order_relaxed);
			return 0;
		}
		int max_per_ip = b->cfg.max_conns_per_ip > 0 ? b->cfg.max_conns_per_ip : EB_DEF_MAX_PER_IP;
		eb_ip_slot *slot = eb_ip_find(w, peer_ip, ip_len, 1, now_ms);
		if (!slot) {
			atomic_fetch_sub_explicit(&b->total_conns, 1, memory_order_relaxed);
			return 0;
		}
		if (slot->active >= max_per_ip) {
			eb_ip_note_violation(w, peer_ip, ip_len, now_ms, "per-ip connection flood");
			atomic_fetch_sub_explicit(&b->total_conns, 1, memory_order_relaxed);
			return 0;
		}
		slot->active++;
		*slot_out = slot;
	}
	w->active_conns++;
	return 1;
}

static int eb_listen_tcp(const char *host, uint16_t port, uint16_t *out_port) {
	int want_v6 = (host && (strcmp(host, "::") == 0 || strchr(host, ':') != NULL));
	int fd = -1;
	if (want_v6) {
		fd = socket(AF_INET6, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
		if (fd >= 0) {
			int one = 1;
			int zero = 0;
			(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
			(void)setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
			if (strcmp(host, "::") == 0) {
				(void)setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof(zero));
			}
			struct sockaddr_in6 sin6;
			memset(&sin6, 0, sizeof(sin6));
			sin6.sin6_family = AF_INET6;
			sin6.sin6_port = htons(port);
			if (strcmp(host, "::") != 0 && inet_pton(AF_INET6, host, &sin6.sin6_addr) != 1) {
				sin6.sin6_addr = in6addr_any;
			} else if (strcmp(host, "::") == 0) {
				sin6.sin6_addr = in6addr_any;
			}
			if (bind(fd, (struct sockaddr *)&sin6, sizeof(sin6)) == 0 && listen(fd, 512) == 0) {
				if (out_port) {
					socklen_t sl = sizeof(sin6);
					if (getsockname(fd, (struct sockaddr *)&sin6, &sl) == 0) {
						*out_port = ntohs(sin6.sin6_port);
					}
				}
				return fd;
			}
			close(fd);
			fd = -1;
		}
	}
	fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	int one = 1;
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_port = htons(port);
	if (host && *host && strcmp(host, "0.0.0.0") != 0 && strcmp(host, "::") != 0 && strchr(host, ':') == NULL) {
		if (inet_pton(AF_INET, host, &sin.sin_addr) != 1) {
			sin.sin_addr.s_addr = htonl(INADDR_ANY);
		}
	} else {
		sin.sin_addr.s_addr = htonl(INADDR_ANY);
	}
	if (bind(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0 || listen(fd, 512) != 0) {
		close(fd);
		return -1;
	}
	if (out_port) {
		socklen_t sl = sizeof(sin);
		if (getsockname(fd, (struct sockaddr *)&sin, &sl) == 0) {
			*out_port = ntohs(sin.sin_port);
		}
	}
	return fd;
}

static int eb_connect_loopback(uint16_t port, int *in_progress) {
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	int one = 1;
	(void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_port = htons(port);
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int r = connect(fd, (struct sockaddr *)&sin, sizeof(sin));
	if (r == 0) {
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

static void eb_mark_dead(eb_conn *c) {
	if (!c || c->closing) return;
	c->closing = 1;
	eb_worker *w = c->worker;
	if (w->active_conns > 0) w->active_conns--;
	atomic_fetch_sub_explicit(&w->bridge->total_conns, 1, memory_order_relaxed);
	if (c->counted_ip) {
		c->counted_ip = 0;
		eb_ip_slot *slot = c->ip_slot;
		c->ip_slot = NULL;
		if (slot && slot->active > 0) {
			slot->active--;
			if (slot->active == 0 && slot->violations == 0) slot->ip[0] = EB_IP_TOMB;
		}
	}
	// client_fd and backend_fd are exclusively owned and closed in eb_reap_dead after this batch,
	// so the kernel removes them from epoll automatically without extra EPOLL_CTL_DEL syscalls.
	if (c->prev) {
		c->prev->next = c->next;
	} else {
		w->conns = c->next;
	}
	if (c->next) c->next->prev = c->prev;
	c->prev = c->next = NULL;
	c->dead_next = w->dead;
	w->dead = c;
}

static void eb_reap_dead(eb_worker *w) {
	eb_conn *c = w->dead;
	w->dead = NULL;
	while (c) {
		eb_conn *next = c->dead_next;
		if (c->tls) hw_tls_tcp_free(c->tls);
		if (c->client_fd >= 0) {
			if (!c->client_shut_wr) (void)shutdown(c->client_fd, SHUT_WR);
			// Drain residual unread bytes before close so Linux sends FIN instead of TCP RST.
			uint8_t discard[1024];
			for (int i = 0; i < 4; i++) {
				ssize_t dn = recv(c->client_fd, discard, sizeof(discard), MSG_DONTWAIT);
				if (dn <= 0) break;
			}
			close(c->client_fd);
		}
		if (c->backend_fd >= 0) close(c->backend_fd);
		free(c);
		c = next;
	}
}

static void eb_update_https_events(eb_conn *c) {
	if (c->closing) return;
	eb_worker *w = c->worker;
	uint32_t cev = 0;
	if (c->tls_shutting_down) {
		cev = EPOLLIN;
		if (c->tls && hw_tls_tcp_want_write(c->tls)) cev |= EPOLLOUT;
		if (cev != c->client_events) {
			struct epoll_event ev;
			memset(&ev, 0, sizeof(ev));
			ev.events = cev;
			ev.data.ptr = &c->client_tag;
			if (epoll_ctl(w->epfd, EPOLL_CTL_MOD, c->client_fd, &ev) == 0) c->client_events = cev;
		}
		return;
	}
	if (c->tls && !hw_tls_tcp_is_handshake_done(c->tls)) {
		cev = EPOLLIN;
		if (hw_tls_tcp_want_write(c->tls)) cev |= EPOLLOUT;
	} else {
		if (!c->client_eof && c->c2b_len < EB_BUF_CAP) cev |= EPOLLIN;
		if (c->tls && hw_tls_tcp_want_read(c->tls)) cev |= EPOLLIN;
		if (c->b2c_len > 0 || (c->tls && hw_tls_tcp_want_write(c->tls))) cev |= EPOLLOUT;
	}
	if (cev != c->client_events) {
		struct epoll_event ev;
		memset(&ev, 0, sizeof(ev));
		ev.events = cev;
		ev.data.ptr = &c->client_tag;
		if (epoll_ctl(w->epfd, EPOLL_CTL_MOD, c->client_fd, &ev) == 0) c->client_events = cev;
	}

	if (c->backend_fd >= 0) {
		uint32_t bev = 0;
		if (c->backend_connecting) {
			bev = EPOLLOUT;
		} else {
			if (!c->backend_eof && c->b2c_len < EB_BUF_CAP) bev |= EPOLLIN;
			if (c->ip_injected && c->c2b_len > 0) bev |= EPOLLOUT;
		}
		if (bev != c->backend_events) {
			struct epoll_event ev;
			memset(&ev, 0, sizeof(ev));
			ev.events = bev;
			ev.data.ptr = &c->backend_tag;
			if (epoll_ctl(w->epfd, EPOLL_CTL_MOD, c->backend_fd, &ev) == 0) c->backend_events = bev;
		}
	}
}

static inline int eb_is_cf_ip_hdr(const char *line, size_t len) {
	return len >= 17 && line[16] == ':' &&
	       (eb_rd64_le(line) | 0x2020202020002020ULL) == 0x656e6e6f632d6663ULL &&
	       (eb_rd64_le(line + 8) | 0x2020002020202020ULL) == 0x70692d676e697463ULL;
}

static int eb_hdr_is_ip_spoof(const char *line, size_t len, int is_cf) {
	if (len < 10) return 0;
	unsigned char c0 = (unsigned char)line[0] | 0x20u;
	if (c0 == 'x') {
		if (line[9] == ':') {
			return (eb_rd64_le(line) | 0x2000202020200020ULL) == 0x692d6c6165722d78ULL &&
			       (eb_rd32_le(line + 5) | 0x20200020u) == 0x70692d6cu; // "x-real-ip:"
		}
		return len >= 16 && line[15] == ':' &&
		       (eb_rd64_le(line) | 0x2020202020200020ULL) == 0x726177726f662d78ULL &&
		       (eb_rd32_le(line + 8) | 0x00202020u) == 0x2d646564u &&
		       (eb_rd32_le(line + 11) | 0x20202000u) == 0x726f662du; // "x-forwarded-for:"
	}
	if (c0 == 'f') {
		return line[9] == ':' && (eb_rd64_le(line) | 0x2020202020202020ULL) == 0x6564726177726f66ULL &&
		       (eb_rd32_le(line + 5) | 0x20202020u) == 0x64656472u; // "forwarded:"
	}
	if (c0 == 't') {
		return len >= 15 && line[14] == ':' &&
		       (eb_rd64_le(line) | 0x2020200020202020ULL) == 0x696c632d65757274ULL &&
		       (eb_rd32_le(line + 8) | 0x00202020u) == 0x2d746e65u &&
		       (eb_rd32_le(line + 10) | 0x20200020u) == 0x70692d74u; // "true-client-ip:"
	}
	if (!is_cf && c0 == 'c') return eb_is_cf_ip_hdr(line, len);
	return 0;
}

static inline size_t eb_fmt_ip_hdrs(char out[192], const char *ip, size_t ip_len) {
	static const char p1[] = "X-Real-IP: ";
	static const char p2[] = "\r\nX-Forwarded-For: ";
	memcpy(out, p1, sizeof(p1) - 1);
	size_t off = sizeof(p1) - 1;
	memcpy(out + off, ip, ip_len);
	off += ip_len;
	memcpy(out + off, p2, sizeof(p2) - 1);
	off += sizeof(p2) - 1;
	memcpy(out + off, ip, ip_len);
	off += ip_len;
	out[off++] = '\r';
	out[off++] = '\n';
	return off;
}

static int eb_path_has_traversal(const char *path) {
	if (strstr(path, "..") != NULL) return 1;
	if (strchr(path, '\\') != NULL) return 1;
	for (const char *p = path; *p; p++) {
		if (p[0] == '%' && p[1] == '2' && (p[2] == 'e' || p[2] == 'E' || p[2] == 'f' || p[2] == 'F')) {
			return 1;
		}
	}
	return 0;
}

static void eb_drive_https(eb_conn *c, int ev_role, uint32_t ev_mask, uint64_t now_ms) {
	if (c->closing) return;
	eb_worker *w = c->worker;
	hw_tls_edge_bridge *b = w->bridge;
	if (now_ms == 0) now_ms = hw_now_ms();
	if (c->tls_shutting_down) {
		int rc = c->tls ? hw_tls_tcp_shutdown(c->tls) : -1;
		if (rc >= 0 && !c->client_shut_wr && (!c->tls || !hw_tls_tcp_want_write(c->tls))) {
			(void)shutdown(c->client_fd, SHUT_WR);
			c->client_shut_wr = 1;
		}
		if (rc != 0 || (c->client_eof && c->client_shut_wr)) {
			eb_mark_dead(c);
			return;
		}
		eb_update_https_events(c);
		return;
	}
	if (c->tls && !hw_tls_tcp_is_handshake_done(c->tls)) {
		int hs = hw_tls_tcp_handshake(c->tls);
		if (hs < 0) {
			eb_mark_dead(c);
			return;
		}
		if (hs == 0) {
			eb_update_https_events(c);
			return;
		}
		c->last_active_ms = now_ms;
	}
	// Defer opening the loopback backend socket until TLS handshake completes so TLS floods
	// never consume backend worker slots or loopback ephemeral ports.
	if (c->backend_fd < 0 && b->cfg.backend_port > 0) {
		int in_prog = 0;
		int bfd = eb_connect_loopback(b->cfg.backend_port, &in_prog);
		if (bfd < 0) {
			eb_mark_dead(c);
			return;
		}
		c->backend_fd = bfd;
		c->backend_connecting = in_prog;
		struct epoll_event bev;
		memset(&bev, 0, sizeof(bev));
		bev.events = in_prog ? EPOLLOUT : EPOLLIN;
		bev.data.ptr = &c->backend_tag;
		c->backend_events = bev.events;
		epoll_ctl(w->epfd, EPOLL_CTL_ADD, bfd, &bev);
	}
	if (c->backend_connecting && c->backend_fd >= 0 && ev_role == EB_ROLE_HTTPS_BACKEND &&
	    (ev_mask & (EPOLLOUT | EPOLLERR | EPOLLHUP))) {
		int err = 0;
		socklen_t el = sizeof(err);
		if (getsockopt(c->backend_fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err != 0) {
			eb_mark_dead(c);
			return;
		}
		c->backend_connecting = 0;
		c->last_active_ms = now_ms;
	}

	// Client (TLS or plain HTTP) -> c2b_buf
	while (!c->client_eof && c->c2b_len < EB_BUF_CAP) {
		size_t tail_room = EB_BUF_CAP - c->c2b_off - c->c2b_len;
		if (c->c2b_off > 0 && (c->c2b_len == 0 || tail_room < EB_COMPACT_THRESH)) {
			if (c->c2b_len > 0) memmove(c->io.https.c2b_buf, c->io.https.c2b_buf + c->c2b_off, c->c2b_len);
			c->c2b_off = 0;
			c->c2b_scanned = 0;
			tail_room = EB_BUF_CAP - c->c2b_len;
		}
		ssize_t n = c->tls
		                ? hw_tls_tcp_read(c->tls, c->io.https.c2b_buf + c->c2b_off + c->c2b_len, tail_room)
		                : recv(c->client_fd, c->io.https.c2b_buf + c->c2b_off + c->c2b_len, tail_room, MSG_DONTWAIT);
		if (n > 0) {
			c->c2b_len += (size_t)n;
			c->last_active_ms = now_ms;
		} else if (n == 0) {
			c->client_eof = 1;
			if (c->half_closed_ms == 0) c->half_closed_ms = now_ms;
			break;
		} else {
			if (errno == EAGAIN || errno == EWOULDBLOCK) break;
			eb_mark_dead(c);
			return;
		}
	}
	// If peer sent FIN before sending any HTTP request bytes, tear down immediately to prevent CLOSE-WAIT buildup.
	if (c->client_eof && !c->ip_injected && c->c2b_len == 0) {
		eb_mark_dead(c);
		return;
	}

	// Inject verified client IP (CF-Connecting-IP ONLY from verified Cloudflare peers, else TCP peer IP)
	// right after the HTTP/1.1 request line, stripping any client-supplied forwarding headers first.
	if (!c->ip_injected && c->c2b_len > 0) {
		uint8_t *buf = c->io.https.c2b_buf + c->c2b_off;
		size_t hend = hw_http_head_end(buf, c->c2b_len, c->c2b_scanned);
		if (hend > 0) {
			c->ip_injected = 1;
			const char *use_ip = c->peer_ip;
			size_t use_ip_len = c->peer_ip_len;
			char cf_ip[64];
			size_t hbytes = hend;
			uint8_t *dst = buf;
			const uint8_t *cur = buf;
			const uint8_t *hlim = buf + hbytes;
			const uint8_t *first_nl = memchr(buf, '\n', hbytes);
			if (!first_nl) {
				eb_mark_dead(c);
				return;
			}
			size_t ins = (size_t)(first_nl - buf) + 1;
			dst += ins;
			cur += ins;
			// Single pass: strip client-supplied forwarding headers and extract CF-Connecting-IP if is_cf.
			while (cur < hlim) {
				const uint8_t *nl = memchr(cur, '\n', (size_t)(hlim - cur));
				size_t ll = nl ? (size_t)(nl - cur) + 1 : (size_t)(hlim - cur);
				if (c->is_cf && eb_is_cf_ip_hdr((const char *)cur, ll)) {
					size_t val_total = ll;
					if (val_total > 0 && cur[val_total - 1] == '\n') val_total--;
					if (val_total > 0 && cur[val_total - 1] == '\r') val_total--;
					if (val_total > 17) {
						const char *v = (const char *)cur + 17;
						size_t vl = val_total - 17;
						while (vl > 0 && (*v == ' ' || *v == '\t')) {
							v++;
							vl--;
						}
						while (vl > 0 && (v[vl - 1] == ' ' || v[vl - 1] == '\t')) vl--;
						if (vl > 0 && vl < sizeof(cf_ip)) {
							memcpy(cf_ip, v, vl);
							cf_ip[vl] = '\0';
							struct in_addr v4;
							struct in6_addr v6;
							if (inet_pton(AF_INET, cf_ip, &v4) == 1 || inet_pton(AF_INET6, cf_ip, &v6) == 1) {
								use_ip = cf_ip;
								use_ip_len = vl;
							}
						}
					}
				} else if (eb_hdr_is_ip_spoof((const char *)cur, ll, c->is_cf)) {
					cur += ll;
					continue;
				}
				if (dst != cur) memmove(dst, cur, ll);
				dst += ll;
				cur += ll;
			}
			size_t removed = (size_t)(hlim - dst);
			if (removed > 0) {
				size_t body_rem = c->c2b_len - hbytes;
				if (body_rem > 0) memmove(dst, hlim, body_rem);
				c->c2b_len -= removed;
			}
			if (use_ip_len > 0) {
				char hdr[192];
				size_t hlen = eb_fmt_ip_hdrs(hdr, use_ip, use_ip_len);
				if (c->c2b_len + hlen > EB_BUF_CAP) {
					eb_mark_dead(c);
					return;
				}
				size_t total = c->c2b_len + hlen;
				int sent_all = 0;
				// Fast path: scatter-write [req_line, injected_hdr, rest] directly to backend without memmove.
				if (!c->backend_connecting && c->backend_fd >= 0) {
					struct iovec iov[3];
					iov[0].iov_base = buf;
					iov[0].iov_len = ins;
					iov[1].iov_base = hdr;
					iov[1].iov_len = hlen;
					iov[2].iov_base = buf + ins;
					iov[2].iov_len = c->c2b_len - ins;
					ssize_t wn = writev(c->backend_fd, iov, 3);
					if (wn == (ssize_t)total) {
						c->c2b_off = 0;
						c->c2b_len = 0;
						c->last_active_ms = now_ms;
						sent_all = 1;
					} else if (wn > 0) {
						// Copy only the unsent suffix into c->io.https.c2b_buf.
						size_t skip = (size_t)wn;
						size_t rem_out = 0;
						uint8_t *out = c->io.https.c2b_buf;
						if (skip >= ins + hlen) {
							size_t s2 = skip - ins - hlen;
							size_t r2 = iov[2].iov_len - s2;
							memmove(out, (const uint8_t *)iov[2].iov_base + s2, r2);
							rem_out = r2;
						} else if (skip >= ins) {
							size_t s1 = skip - ins;
							size_t r1 = hlen - s1;
							size_t r2 = iov[2].iov_len;
							memmove(out + r1, iov[2].iov_base, r2);
							memcpy(out, hdr + s1, r1);
							rem_out = r1 + r2;
						} else {
							size_t r0 = ins - skip;
							size_t r2 = iov[2].iov_len;
							memmove(out + r0 + hlen, iov[2].iov_base, r2);
							if (skip > 0) memmove(out, buf + skip, r0);
							memcpy(out + r0, hdr, hlen);
							rem_out = r0 + hlen + r2;
						}
						c->c2b_off = 0;
						c->c2b_len = rem_out;
						c->last_active_ms = now_ms;
						sent_all = 1;
					} else if (errno != EAGAIN && errno != EWOULDBLOCK) {
						eb_mark_dead(c);
						return;
					}
				}
				if (!sent_all) {
					if (c->c2b_off > 0) {
						memmove(c->io.https.c2b_buf, buf, c->c2b_len);
						c->c2b_off = 0;
					}
					memmove(c->io.https.c2b_buf + ins + hlen, c->io.https.c2b_buf + ins, c->c2b_len - ins);
					memcpy(c->io.https.c2b_buf + ins, hdr, hlen);
					c->c2b_len = total;
				}
			}
		} else if (c->c2b_len == EB_BUF_CAP) {
			if (!c->is_loopback && !c->is_cf) {
				eb_ip_note_violation(w, c->peer_ip, c->peer_ip_len, now_ms, "oversize http head");
			}
			eb_mark_dead(c);
			return;
		} else {
			c->c2b_scanned = c->c2b_len > 3 ? c->c2b_len - 3 : 0;
		}
	}
	if (c->client_eof && !c->ip_injected) {
		eb_mark_dead(c);
		return;
	}

	// c2b_buf -> backend_fd
	while (c->ip_injected && !c->backend_connecting && c->backend_fd >= 0 && c->c2b_len > 0) {
		ssize_t n = send(c->backend_fd, c->io.https.c2b_buf + c->c2b_off, c->c2b_len, MSG_NOSIGNAL | MSG_DONTWAIT);
		if (n > 0) {
			c->c2b_off += (size_t)n;
			c->c2b_len -= (size_t)n;
			if (c->c2b_len == 0) c->c2b_off = 0;
			c->last_active_ms = now_ms;
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			break;
		} else {
			eb_mark_dead(c);
			return;
		}
	}
	if (c->client_eof && c->c2b_len == 0 && !c->backend_connecting && c->backend_fd >= 0 && !c->backend_shut_wr) {
		c->backend_shut_wr = 1;
		(void)shutdown(c->backend_fd, SHUT_WR);
	}

	// backend_fd -> b2c_buf
	while (!c->backend_connecting && !c->backend_eof && c->backend_fd >= 0 && c->b2c_len < EB_BUF_CAP) {
		size_t tail_room = EB_BUF_CAP - c->b2c_off - c->b2c_len;
		if (c->b2c_off > 0 && (c->b2c_len == 0 || tail_room < EB_COMPACT_THRESH)) {
			if (c->b2c_len > 0) memmove(c->io.https.b2c_buf, c->io.https.b2c_buf + c->b2c_off, c->b2c_len);
			c->b2c_off = 0;
			tail_room = EB_BUF_CAP - c->b2c_len;
		}
		ssize_t n = recv(c->backend_fd, c->io.https.b2c_buf + c->b2c_off + c->b2c_len, tail_room, MSG_DONTWAIT);
		if (n > 0) {
			if (!c->resp_checked) {
				size_t need = sizeof(c->resp_head) - c->resp_head_len;
				size_t take = (size_t)n < need ? (size_t)n : need;
				memcpy(c->resp_head + c->resp_head_len, c->io.https.b2c_buf + c->b2c_off + c->b2c_len, take);
				c->resp_head_len += take;
				if (c->resp_head_len == sizeof(c->resp_head)) {
					c->resp_checked = 1;
					if (memcmp(c->resp_head, "HTTP/1.1 101", 12) == 0) {
						c->is_upgraded = 1;
					}
				}
			}
			c->b2c_len += (size_t)n;
			c->last_active_ms = now_ms;
		} else if (n == 0) {
			c->backend_eof = 1;
			if (c->half_closed_ms == 0) c->half_closed_ms = now_ms;
			break;
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			break;
		} else {
			eb_mark_dead(c);
			return;
		}
	}

	// b2c_buf -> Client (TLS or plain HTTP)
	while (c->b2c_len > 0) {
		ssize_t n = c->tls
		                ? hw_tls_tcp_write(c->tls, c->io.https.b2c_buf + c->b2c_off, c->b2c_len)
		                : send(c->client_fd, c->io.https.b2c_buf + c->b2c_off, c->b2c_len, MSG_NOSIGNAL | MSG_DONTWAIT);
		if (n > 0) {
			c->b2c_off += (size_t)n;
			c->b2c_len -= (size_t)n;
			if (c->b2c_len == 0) c->b2c_off = 0;
			c->last_active_ms = now_ms;
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			break;
		} else {
			eb_mark_dead(c);
			return;
		}
	}

	if (c->backend_eof && c->b2c_len == 0) {
		if (c->tls && hw_tls_tcp_is_handshake_done(c->tls)) {
			if (c->backend_fd >= 0) {
				close(c->backend_fd);
				c->backend_fd = -1;
				c->backend_events = 0;
			}
			c->tls_shutting_down = 1;
			c->half_closed_ms = now_ms;
			int rc = hw_tls_tcp_shutdown(c->tls);
			if (rc >= 0 && !c->client_shut_wr && !hw_tls_tcp_want_write(c->tls)) {
				(void)shutdown(c->client_fd, SHUT_WR);
				c->client_shut_wr = 1;
			}
			if (rc != 0 || (c->client_eof && c->client_shut_wr)) {
				eb_mark_dead(c);
				return;
			}
			eb_update_https_events(c);
			return;
		}
		eb_mark_dead(c);
		return;
	}
	eb_update_https_events(c);
}

static int eb_parse_http_head(const char *req, size_t len, char *host, size_t host_cap, char *uri, size_t uri_cap,
                              size_t *uri_len_out) {
	host[0] = '\0';
	if (uri_cap == 0 || host_cap == 0) return -1;
	uri[0] = '\0';
	*uri_len_out = 0;
	if (memchr(req, '\0', len) != NULL) return -1;

	// Request line must end with CRLF (reject bare LF and embedded CR).
	const char *first_nl = memchr(req, '\n', len);
	if (!first_nl || first_nl == req || first_nl[-1] != '\r') return -1;
	size_t req_line_len = (size_t)(first_nl - 1 - req);
	if (memchr(req, '\r', req_line_len) != NULL) return -1;

	const char *sp1 = memchr(req, ' ', req_line_len);
	if (!sp1 || sp1 == req) return -1;
	const char *u = sp1 + 1;
	size_t rem = req_line_len - (size_t)(u - req);
	const char *sp2 = memchr(u, ' ', rem);
	if (!sp2 || sp2 == u) return -1;
	size_t ul = (size_t)(sp2 - u);
	if (ul >= uri_cap) return -1;
	memcpy(uri, u, ul);
	uri[ul] = '\0';
	*uri_len_out = ul;

	const char *p = first_nl + 1;
	const char *end = req + len;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		if (!nl || nl == p || nl[-1] != '\r') return -1;
		size_t ll = (size_t)(nl - 1 - p);
		if (memchr(p, '\r', ll) != NULL) return -1;
		if (ll == 0) break; // end of headers
		if (ll > 5 && p[4] == ':' && (eb_rd32_le(p) | 0x20202020u) == 0x74736f68u) {
			const char *v = p + 5;
			size_t vl = ll - 5;
			while (vl > 0 && (*v == ' ' || *v == '\t')) {
				v++;
				vl--;
			}
			while (vl > 0 && (v[vl - 1] == ' ' || v[vl - 1] == '\t')) vl--;
			if (vl >= host_cap) return -1;
			memcpy(host, v, vl);
			host[vl] = '\0';
		}
		p = nl + 1;
	}
	return 0;
}

static void eb_set_http80_bad_request(eb_conn *c) {
	static const char bad_req[] = "HTTP/1.1 400 Bad Request\r\n"
	                              "Content-Type: text/plain\r\n"
	                              "X-Content-Type-Options: nosniff\r\n"
	                              "Content-Length: 11\r\n"
	                              "Connection: close\r\n"
	                              "\r\n"
	                              "Bad Request";
	size_t blen = sizeof(bad_req) - 1;
	memcpy(c->io.http80.resp, bad_req, blen);
	c->http_resp_len = blen;
	c->http_resp_off = 0;
}

static void eb_set_http80_forbidden(eb_conn *c) {
	static const char forbidden[] = "HTTP/1.1 403 Forbidden\r\n"
	                                "Content-Type: text/plain\r\n"
	                                "X-Content-Type-Options: nosniff\r\n"
	                                "Content-Length: 9\r\n"
	                                "Connection: close\r\n"
	                                "\r\n"
	                                "Forbidden";
	size_t flen = sizeof(forbidden) - 1;
	memcpy(c->io.http80.resp, forbidden, flen);
	c->http_resp_len = flen;
	c->http_resp_off = 0;
}

static const char *eb_strip_v4_mapped(const char *ip) {
	if (ip && strncmp(ip, "::ffff:", 7) == 0 && strchr(ip + 7, '.') != NULL) return ip + 7;
	return ip;
}

static int eb_ip_equal(const char *a, const char *b) {
	if (!a || !b || !a[0] || !b[0]) return 0;
	const char *na = eb_strip_v4_mapped(a);
	const char *nb = eb_strip_v4_mapped(b);
	if (strcmp(na, nb) == 0) return 1;
	struct in_addr a4, b4;
	if (inet_pton(AF_INET, na, &a4) == 1 && inet_pton(AF_INET, nb, &b4) == 1) {
		return a4.s_addr == b4.s_addr;
	}
	struct in6_addr a6, b6;
	if (inet_pton(AF_INET6, na, &a6) == 1 && inet_pton(AF_INET6, nb, &b6) == 1) {
		return memcmp(&a6, &b6, sizeof(a6)) == 0;
	}
	return 0;
}

static int eb_speedtest_peer_allowed(const hw_tls_edge_bridge *b, const eb_conn *c) {
	if (!c) return 0;
	if (c->is_loopback) return 1;
	if (!c->peer_ip[0]) return 0;
	if (b) {
		int n = b->cfg.self_ip_count;
		if (n > 16) n = 16;
		for (int i = 0; i < n; i++) {
			if (eb_ip_equal(c->peer_ip, b->cfg.self_ips[i])) return 1;
		}
	}
	struct sockaddr_storage ss = {0};
	socklen_t sl = sizeof(ss);
	if (c->client_fd >= 0 && getsockname(c->client_fd, (struct sockaddr *)&ss, &sl) == 0) {
		char local_ip[64] = "";
		if (ss.ss_family == AF_INET) {
			const struct sockaddr_in *s4 = (const struct sockaddr_in *)&ss;
			if (s4->sin_addr.s_addr != htonl(INADDR_ANY)) {
				(void)inet_ntop(AF_INET, &s4->sin_addr, local_ip, sizeof(local_ip));
			}
		} else if (ss.ss_family == AF_INET6) {
			const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)&ss;
			if (!IN6_IS_ADDR_UNSPECIFIED(&s6->sin6_addr)) {
				(void)inet_ntop(AF_INET6, &s6->sin6_addr, local_ip, sizeof(local_ip));
			}
		}
		if (local_ip[0] && eb_ip_equal(c->peer_ip, local_ip)) return 1;
	}
	return 0;
}

static int eb_http80_strip_hdr(const char *line, size_t len) {
	if (eb_hdr_is_ip_spoof(line, len, 0)) return 1;
	if (len >= 11 && line[10] == ':') {
		unsigned char c0 = (unsigned char)line[0] | 0x20u;
		if (c0 == 'c') {
			return (eb_rd64_le(line) | 0x2020202020202020ULL) == 0x697463656e6e6f63ULL &&
			       (eb_rd32_le(line + 6) | 0x20202020u) == 0x6e6f6974u; // "connection"
		}
		if (c0 == 'k') {
			return (eb_rd64_le(line) | 0x2020200020202020ULL) == 0x696c612d7065656bULL &&
			       (eb_rd32_le(line + 6) | 0x20202020u) == 0x6576696cu; // "keep-alive"
		}
	}
	return 0;
}

static void eb_drive_http80(eb_conn *c, uint64_t now_ms) {
	if (c->closing) return;
	eb_worker *w = c->worker;
	hw_tls_edge_bridge *b = w->bridge;
	if (c->http_resp_len == 0) {
		while (c->http_req_len < EB_HTTP_REQ_CAP - 1) {
			ssize_t n = recv(c->client_fd, c->io.http80.req + c->http_req_len, EB_HTTP_REQ_CAP - 1 - c->http_req_len,
			                 MSG_DONTWAIT);
			if (n > 0) {
				c->http_req_len += (size_t)n;
				c->io.http80.req[c->http_req_len] = '\0';
			} else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
				break;
			} else {
				eb_mark_dead(c);
				return;
			}
		}
		if (c->http_req_len > c->http80_nul_scanned) {
			if (memchr(c->io.http80.req + c->http80_nul_scanned, '\0', c->http_req_len - c->http80_nul_scanned) !=
			    NULL) {
				eb_set_http80_bad_request(c);
				goto send_resp;
			}
			c->http80_nul_scanned = c->http_req_len;
		}
		size_t hend = hw_http_head_end((const uint8_t *)c->io.http80.req, c->http_req_len, c->http80_scanned);
		if (hend == 0) {
			if (c->http_req_len >= EB_HTTP_REQ_CAP - 1) {
				eb_mark_dead(c);
				return;
			}
			c->http80_scanned = c->http_req_len > 3 ? c->http_req_len - 3 : 0;
			return;
		}
		size_t head_len = hend;
		const char *head_end = c->io.http80.req + (hend - 4);
		char host[256], uri[1024], path[1024];
		size_t uri_len = 0;
		if (eb_parse_http_head(c->io.http80.req, head_len, host, sizeof(host), uri, sizeof(uri), &uri_len) != 0) {
			eb_set_http80_bad_request(c);
			goto send_resp;
		}
		memcpy(path, uri, uri_len + 1);
		char *q = memchr(path, '?', uri_len);
		if (q) *q = '\0';

		// Plain HTTP /speedtest/ requests (wisp.baby gcore speedtest dials http://<ip>:80/speedtest/range/...)
		// bridge directly to the local holywisp backend with Host rewritten to wisp.baby, Connection: close,
		// and verified peer IP stamped. Only loopback and the box's own self-IPs may use it.
		if (strncmp(path, "/speedtest/", 11) == 0 && b->cfg.backend_port > 0) {
			if (eb_path_has_traversal(path)) {
				eb_set_http80_bad_request(c);
				goto send_resp;
			}
			if (!eb_speedtest_peer_allowed(b, c)) {
				eb_set_http80_forbidden(c);
				goto send_resp;
			}
			int in_prog = 0;
			int bfd = eb_connect_loopback(b->cfg.backend_port, &in_prog);
			if (bfd >= 0) {
				// Copy http80.req to stack before writing into unioned io.https.c2b_buf.
				char raw_req[EB_HTTP_REQ_CAP];
				size_t raw_len = c->http_req_len;
				size_t head_off = (size_t)(head_end - c->io.http80.req);
				memcpy(raw_req, c->io.http80.req, raw_len);

				size_t out_n = 0;
				const char *p = raw_req;
				const char *end = raw_req + raw_len;
				const char *hlim = raw_req + head_off + 2; // end of last header line, before final "\r\n"
				int host_seen = 0;
				int first_line = 1;
				while (p < hlim && out_n < EB_BUF_CAP) {
					const char *nl = memchr(p, '\n', (size_t)(hlim - p));
					size_t ll = nl ? (size_t)(nl - p) + 1 : (size_t)(hlim - p);
					if (!first_line && eb_http80_strip_hdr(p, ll)) {
						p += ll;
						continue;
					}
					if (!first_line && ll > 5 && p[4] == ':' && (eb_rd32_le(p) | 0x20202020u) == 0x74736f68u) {
						static const char wb[] = "Host: wisp.baby\r\n";
						if (out_n + sizeof(wb) - 1 <= EB_BUF_CAP) {
							memcpy(c->io.https.c2b_buf + out_n, wb, sizeof(wb) - 1);
							out_n += sizeof(wb) - 1;
						}
						host_seen = 1;
					} else if (out_n + ll <= EB_BUF_CAP) {
						memcpy(c->io.https.c2b_buf + out_n, p, ll);
						out_n += ll;
					}
					if (first_line) {
						first_line = 0;
						if (c->peer_ip_len > 0) {
							char xrip[192];
							size_t xn = eb_fmt_ip_hdrs(xrip, c->peer_ip, c->peer_ip_len);
							if (out_n + xn <= EB_BUF_CAP) {
								memcpy(c->io.https.c2b_buf + out_n, xrip, xn);
								out_n += xn;
							}
						}
					}
					p += ll;
				}
				if (!host_seen && out_n + 17 <= EB_BUF_CAP) {
					memcpy(c->io.https.c2b_buf + out_n, "Host: wisp.baby\r\n", 17);
					out_n += 17;
				}
				static const char conn_close[] = "Connection: close\r\n";
				if (out_n + sizeof(conn_close) - 1 <= EB_BUF_CAP) {
					memcpy(c->io.https.c2b_buf + out_n, conn_close, sizeof(conn_close) - 1);
					out_n += sizeof(conn_close) - 1;
				}
				if (out_n + 2 <= EB_BUF_CAP) {
					memcpy(c->io.https.c2b_buf + out_n, "\r\n", 2);
					out_n += 2;
				}
				const char *body_start = raw_req + head_off + 4;
				if (body_start < end) {
					size_t rem = (size_t)(end - body_start);
					if (out_n + rem > EB_BUF_CAP) rem = EB_BUF_CAP - out_n;
					memcpy(c->io.https.c2b_buf + out_n, body_start, rem);
					out_n += rem;
				}
				c->c2b_off = 0;
				c->c2b_len = out_n;
				c->backend_fd = bfd;
				c->backend_connecting = in_prog;
				c->ip_injected = 1;
				c->client_tag.role = EB_ROLE_HTTPS_CLIENT;
				c->backend_tag.role = EB_ROLE_HTTPS_BACKEND;
				c->backend_tag.conn = c;
				struct epoll_event bev;
				memset(&bev, 0, sizeof(bev));
				bev.events = in_prog ? EPOLLOUT : EPOLLIN;
				bev.data.ptr = &c->backend_tag;
				c->backend_events = bev.events;
				epoll_ctl(w->epfd, EPOLL_CTL_ADD, bfd, &bev);
				eb_drive_https(c, 0, 0, now_ms);
				return;
			}
		}
		size_t rlen = 0;
		int rc = hw_edge_handle_http80(b->cfg.disp, host, path, uri, c->io.http80.resp, sizeof(c->io.http80.resp),
		                               &rlen);
		if (rc < 0) {
			eb_set_http80_bad_request(c);
		} else if (rc == 0 || rlen == 0) {
			static const char p1[] = "HTTP/1.1 301 Moved Permanently\r\nLocation: https://";
			static const char p2[] = "\r\nX-Content-Type-Options: nosniff\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
			const char *h = host[0] ? host : "localhost";
			size_t hlen = strlen(h);
			size_t ulen = strlen(uri);
			size_t need = (sizeof(p1) - 1) + hlen + ulen + (sizeof(p2) - 1);
			if (need >= sizeof(c->io.http80.resp)) {
				eb_set_http80_bad_request(c);
			} else {
				char *dst = c->io.http80.resp;
				memcpy(dst, p1, sizeof(p1) - 1);
				dst += sizeof(p1) - 1;
				memcpy(dst, h, hlen);
				dst += hlen;
				memcpy(dst, uri, ulen);
				dst += ulen;
				memcpy(dst, p2, sizeof(p2) - 1);
				dst += sizeof(p2) - 1;
				*dst = '\0';
				c->http_resp_len = need;
				c->http_resp_off = 0;
			}
		} else {
			c->http_resp_len = rlen;
			c->http_resp_off = 0;
		}
	send_resp:;
		if (c->client_events != EPOLLOUT) {
			struct epoll_event ev;
			memset(&ev, 0, sizeof(ev));
			ev.events = EPOLLOUT;
			ev.data.ptr = &c->client_tag;
			if (epoll_ctl(w->epfd, EPOLL_CTL_MOD, c->client_fd, &ev) == 0) c->client_events = EPOLLOUT;
		}
	}
	while (c->http_resp_off < c->http_resp_len) {
		ssize_t n = send(c->client_fd, c->io.http80.resp + c->http_resp_off, c->http_resp_len - c->http_resp_off,
		                 MSG_NOSIGNAL | MSG_DONTWAIT);
		if (n > 0) {
			c->http_resp_off += (size_t)n;
		} else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			return;
		} else {
			eb_mark_dead(c);
			return;
		}
	}
	eb_mark_dead(c);
}

static void eb_accept_https(eb_worker *w) {
	hw_tls_edge_bridge *b = w->bridge;
	uint64_t now_ms = hw_now_ms();
	for (;;) {
		struct sockaddr_storage ss = {0};
		socklen_t sl = sizeof(ss);
		int cfd = accept4(w->https_listen_fd, (struct sockaddr *)&ss, &sl, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (cfd < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return;
			return;
		}
		char peer_ip[64];
		size_t peer_ip_len = 0;
		eb_ip_slot *ip_slot = NULL;
		int is_cf = 0, is_lb = 0;
		if (!eb_admit_peer(w, (const struct sockaddr *)&ss, peer_ip, &peer_ip_len, &ip_slot, &is_cf, &is_lb, now_ms)) {
			close(cfd);
			continue;
		}
		int one = 1;
		(void)setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
		(void)setsockopt(cfd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
		hw_sys_keepalive(cfd, 30, 10, 3);
		hw_tls_tcp_conn *tls = hw_tls_tcp_conn_new(b->cfg.tls_ctx, cfd);
		eb_conn *c = tls ? malloc(sizeof(*c)) : NULL;
		if (!tls || !c) {
			if (tls) hw_tls_tcp_free(tls);
			free(c);
			if (w->active_conns > 0) w->active_conns--;
			atomic_fetch_sub_explicit(&b->total_conns, 1, memory_order_relaxed);
			if (ip_slot && ip_slot->active > 0) {
				ip_slot->active--;
				if (ip_slot->active == 0 && ip_slot->violations == 0) ip_slot->ip[0] = EB_IP_TOMB;
			}
			close(cfd);
			continue;
		}
		memset(c, 0, offsetof(eb_conn, io));
		c->worker = w;
		c->client_fd = cfd;
		c->backend_fd = -1; // deferred until TLS handshake completes
		c->client_events = EPOLLIN;
		c->tls = tls;
		c->ip_slot = ip_slot;
		c->is_cf = is_cf;
		c->is_loopback = is_lb;
		c->counted_ip = ip_slot != NULL ? 1 : 0;
		c->created_ms = now_ms;
		c->last_active_ms = now_ms;
		c->peer_ip_len = peer_ip_len;
		if (peer_ip_len > 0) {
			memcpy(c->peer_ip, peer_ip, peer_ip_len + 1);
		} else {
			c->peer_ip[0] = '\0';
		}
		c->client_tag.role = EB_ROLE_HTTPS_CLIENT;
		c->client_tag.conn = c;
		c->backend_tag.role = EB_ROLE_HTTPS_BACKEND;
		c->backend_tag.conn = c;
		c->next = w->conns;
		if (w->conns) w->conns->prev = c;
		w->conns = c;

		struct epoll_event ev;
		memset(&ev, 0, sizeof(ev));
		ev.events = EPOLLIN;
		ev.data.ptr = &c->client_tag;
		epoll_ctl(w->epfd, EPOLL_CTL_ADD, cfd, &ev);
		eb_drive_https(c, 0, 0, now_ms);
	}
}

static void eb_accept_http80(eb_worker *w) {
	hw_tls_edge_bridge *b = w->bridge;
	uint64_t now_ms = hw_now_ms();
	for (;;) {
		struct sockaddr_storage ss = {0};
		socklen_t sl = sizeof(ss);
		int cfd = accept4(w->http_listen_fd, (struct sockaddr *)&ss, &sl, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (cfd < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return;
			return;
		}
		char peer_ip[64];
		size_t peer_ip_len = 0;
		eb_ip_slot *ip_slot = NULL;
		int is_cf = 0, is_lb = 0;
		if (!eb_admit_peer(w, (const struct sockaddr *)&ss, peer_ip, &peer_ip_len, &ip_slot, &is_cf, &is_lb, now_ms)) {
			close(cfd);
			continue;
		}
		eb_conn *c = malloc(sizeof(*c));
		if (!c) {
			if (w->active_conns > 0) w->active_conns--;
			atomic_fetch_sub_explicit(&b->total_conns, 1, memory_order_relaxed);
			if (ip_slot && ip_slot->active > 0) {
				ip_slot->active--;
				if (ip_slot->active == 0 && ip_slot->violations == 0) ip_slot->ip[0] = EB_IP_TOMB;
			}
			close(cfd);
			continue;
		}
		memset(c, 0, offsetof(eb_conn, io));
		c->worker = w;
		c->client_fd = cfd;
		c->backend_fd = -1;
		c->client_events = EPOLLIN;
		c->ip_slot = ip_slot;
		c->is_cf = is_cf;
		c->is_loopback = is_lb;
		c->counted_ip = ip_slot != NULL ? 1 : 0;
		c->created_ms = now_ms;
		c->last_active_ms = now_ms;
		c->peer_ip_len = peer_ip_len;
		if (peer_ip_len > 0) {
			memcpy(c->peer_ip, peer_ip, peer_ip_len + 1);
		} else {
			c->peer_ip[0] = '\0';
		}
		c->client_tag.role = EB_ROLE_HTTP80;
		c->client_tag.conn = c;
		c->next = w->conns;
		if (w->conns) w->conns->prev = c;
		w->conns = c;

		struct epoll_event ev;
		memset(&ev, 0, sizeof(ev));
		ev.events = EPOLLIN;
		ev.data.ptr = &c->client_tag;
		epoll_ctl(w->epfd, EPOLL_CTL_ADD, cfd, &ev);
	}
}

static void eb_sweep_timeouts(eb_worker *w, uint64_t now_ms) {
	hw_tls_edge_bridge *b = w->bridge;
	uint64_t hs_tmo = (uint64_t)(b->cfg.handshake_timeout_ms > 0 ? b->cfg.handshake_timeout_ms : EB_DEF_HS_TMO_MS);
	uint64_t hc_tmo = (uint64_t)(b->cfg.half_close_timeout_ms > 0 ? b->cfg.half_close_timeout_ms : EB_DEF_HCLOSE_MS);
	uint64_t idle_tmo = (uint64_t)(b->cfg.idle_timeout_ms > 0 ? b->cfg.idle_timeout_ms : EB_DEF_IDLE_MS);
	for (eb_conn *c = w->conns; c;) {
		eb_conn *next = c->next;
		if (c->closing) {
			c = next;
			continue;
		}
		if (c->tls_shutting_down) {
			if (now_ms - c->half_closed_ms > EB_DEF_SHUTDOWN_MS) eb_mark_dead(c);
		} else if (c->tls && !hw_tls_tcp_is_handshake_done(c->tls)) {
			if (now_ms - c->created_ms > hs_tmo) eb_mark_dead(c);
		} else if (c->tls && !c->ip_injected) {
			if (c->c2b_len > 0) {
				if (now_ms - c->created_ms > hs_tmo) {
					if (!c->is_loopback && !c->is_cf) {
						eb_ip_note_violation(w, c->peer_ip, c->peer_ip_len, now_ms, "https slowloris timeout");
					}
					eb_mark_dead(c);
				}
			} else if (now_ms - c->created_ms > EB_DEF_PRECONN_MS) {
				eb_mark_dead(c);
			}
		} else if (c->client_tag.role == EB_ROLE_HTTP80 && c->http_resp_len == 0 && now_ms - c->created_ms > hs_tmo) {
			if (!c->is_loopback && !c->is_cf) {
				eb_ip_note_violation(w, c->peer_ip, c->peer_ip_len, now_ms, "http80 slowloris timeout");
			}
			eb_mark_dead(c);
		} else if ((c->half_closed_ms > 0 && now_ms - c->half_closed_ms > hc_tmo) ||
		           (!c->is_upgraded && now_ms - c->last_active_ms > idle_tmo)) {
			eb_mark_dead(c);
		}
		c = next;
	}
}

static void *eb_thread_main(void *ud) {
	eb_worker *w = ud;
	hw_tls_edge_bridge *b = w->bridge;
	struct epoll_event evs[EB_MAX_EVENTS];
	while (!atomic_load_explicit(&b->stop_req, memory_order_relaxed)) {
		int n = epoll_wait(w->epfd, evs, EB_MAX_EVENTS, 250);
		if (n < 0) {
			if (errno == EINTR) continue;
			break;
		}
		uint64_t now_ms = hw_now_ms();
		for (int i = 0; i < n; i++) {
			void *ptr = evs[i].data.ptr;
			if (ptr == &w->wake_fd) {
				uint64_t v = 0;
				ssize_t rr = read(w->wake_fd, &v, sizeof(v));
				(void)rr;
				continue;
			}
			if (ptr == &w->https_listen_fd) {
				eb_accept_https(w);
				continue;
			}
			if (ptr == &w->http_listen_fd) {
				eb_accept_http80(w);
				continue;
			}
			eb_fd_tag *tag = ptr;
			if (!tag || !tag->conn || tag->conn->closing) continue;
			if (tag->role == EB_ROLE_HTTP80) {
				eb_drive_http80(tag->conn, now_ms);
			} else {
				eb_drive_https(tag->conn, (int)tag->role, evs[i].events, now_ms);
			}
		}
		if (now_ms - w->last_sweep_ms >= 1000) {
			w->last_sweep_ms = now_ms;
			eb_sweep_timeouts(w, now_ms);
		}
		if (w->id == 0 && b->cfg.dos && now_ms - w->last_ban_sweep_ms >= 10000) {
			w->last_ban_sweep_ms = now_ms;
			hw_dos_ban_sweep(b->cfg.dos, now_ms);
		}
		eb_reap_dead(w);
	}
	return NULL;
}

hw_tls_edge_bridge *hw_tls_edge_bridge_start(const hw_tls_edge_bridge_config *cfg) {
	if (!cfg || (cfg->http_port == 0 && cfg->https_port == 0)) return NULL;
	if (cfg->https_port > 0 && (!cfg->tls_ctx || cfg->backend_port == 0)) return NULL;
	hw_tls_edge_bridge *b = calloc(1, sizeof(*b));
	if (!b) return NULL;
	b->cfg = *cfg;

	long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
	int nworkers = (ncpu > 0) ? (int)ncpu : EB_MIN_WORKERS;
	if (nworkers < EB_MIN_WORKERS) nworkers = EB_MIN_WORKERS;
	if (nworkers > EB_MAX_WORKERS) nworkers = EB_MAX_WORKERS;

	b->workers = calloc((size_t)nworkers, sizeof(*b->workers));
	if (!b->workers) {
		free(b);
		return NULL;
	}
	b->nworkers = nworkers;
	for (int i = 0; i < nworkers; i++) {
		eb_worker *w = &b->workers[i];
		w->bridge = b;
		w->id = i;
		w->epfd = -1;
		w->wake_fd = -1;
		w->http_listen_fd = -1;
		w->https_listen_fd = -1;
	}

	for (int i = 0; i < nworkers; i++) {
		eb_worker *w = &b->workers[i];
		w->ip_tab = calloc(EB_IP_BUCKETS, sizeof(*w->ip_tab));
		w->epfd = epoll_create1(EPOLL_CLOEXEC);
		w->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
		if (!w->ip_tab || w->epfd < 0 || w->wake_fd < 0) goto fail;

		struct epoll_event ev;
		memset(&ev, 0, sizeof(ev));
		ev.events = EPOLLIN;
		ev.data.ptr = &w->wake_fd;
		if (epoll_ctl(w->epfd, EPOLL_CTL_ADD, w->wake_fd, &ev) != 0) goto fail;

		if (cfg->https_port > 0) {
			uint16_t port = (i == 0) ? cfg->https_port : b->bound_https_port;
			w->https_listen_fd = eb_listen_tcp(cfg->bind_host, port, (i == 0) ? &b->bound_https_port : NULL);
			if (w->https_listen_fd < 0) {
				HW_ERROR("edge", "tls_edge_bridge: failed to bind https port %u (worker %d): %s", port, i,
				         strerror(errno));
				goto fail;
			}
			memset(&ev, 0, sizeof(ev));
			ev.events = EPOLLIN;
			ev.data.ptr = &w->https_listen_fd;
			if (epoll_ctl(w->epfd, EPOLL_CTL_ADD, w->https_listen_fd, &ev) != 0) goto fail;
		}
		if (cfg->http_port > 0) {
			uint16_t port = (i == 0) ? cfg->http_port : b->bound_http_port;
			w->http_listen_fd = eb_listen_tcp(cfg->bind_host, port, (i == 0) ? &b->bound_http_port : NULL);
			if (w->http_listen_fd < 0) {
				HW_ERROR("edge", "tls_edge_bridge: failed to bind http port %u (worker %d): %s", port, i,
				         strerror(errno));
				goto fail;
			}
			memset(&ev, 0, sizeof(ev));
			ev.events = EPOLLIN;
			ev.data.ptr = &w->http_listen_fd;
			if (epoll_ctl(w->epfd, EPOLL_CTL_ADD, w->http_listen_fd, &ev) != 0) goto fail;
		}
	}

	for (int i = 0; i < nworkers; i++) {
		eb_worker *w = &b->workers[i];
		if (pthread_create(&w->thread, NULL, eb_thread_main, w) != 0) goto fail;
		w->thread_started = 1;
	}
	HW_INFO("edge", "tls_edge_bridge listening (%d workers): http=%u https=%u -> backend=127.0.0.1:%u", b->nworkers,
	        b->bound_http_port, b->bound_https_port, cfg->backend_port);
	return b;

fail:
	hw_tls_edge_bridge_stop(b);
	return NULL;
}

uint16_t hw_tls_edge_bridge_http_port(const hw_tls_edge_bridge *b) {
	return b ? b->bound_http_port : 0;
}

uint16_t hw_tls_edge_bridge_https_port(const hw_tls_edge_bridge *b) {
	return b ? b->bound_https_port : 0;
}

void hw_tls_edge_bridge_stop(hw_tls_edge_bridge *b) {
	if (!b) return;
	atomic_store_explicit(&b->stop_req, 1, memory_order_release);
	for (int i = 0; i < b->nworkers; i++) {
		eb_worker *w = &b->workers[i];
		if (w->wake_fd >= 0) {
			uint64_t one = 1;
			ssize_t wr = write(w->wake_fd, &one, sizeof(one));
			(void)wr;
		}
	}
	for (int i = 0; i < b->nworkers; i++) {
		eb_worker *w = &b->workers[i];
		if (w->thread_started) pthread_join(w->thread, NULL);
		while (w->conns) eb_mark_dead(w->conns);
		eb_reap_dead(w);
		if (w->http_listen_fd >= 0) close(w->http_listen_fd);
		if (w->https_listen_fd >= 0) close(w->https_listen_fd);
		if (w->wake_fd >= 0) close(w->wake_fd);
		if (w->epfd >= 0) close(w->epfd);
		free(w->ip_tab);
	}
	free(b->workers);
	free(b);
}

#else // !(defined(__linux__) && defined(HW_HAVE_OPENSSL))

#include <errno.h>

hw_tls_edge_bridge *hw_tls_edge_bridge_start(const hw_tls_edge_bridge_config *cfg) {
	(void)cfg;
	errno = ENOSYS;
	return NULL;
}

uint16_t hw_tls_edge_bridge_http_port(const hw_tls_edge_bridge *b) {
	(void)b;
	return 0;
}

uint16_t hw_tls_edge_bridge_https_port(const hw_tls_edge_bridge *b) {
	(void)b;
	return 0;
}

void hw_tls_edge_bridge_stop(hw_tls_edge_bridge *b) {
	(void)b;
}

#endif
