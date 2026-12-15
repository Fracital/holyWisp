/*
 * server/tls_edge_bridge.c - non-blocking epoll TCP :443 TLS terminator and :80 HTTP handler.
 */
#include "tls_edge_bridge.h"

#if defined(__linux__) && defined(HW_HAVE_OPENSSL)

#include "holywisp/log.h"
#include "holywisp/net.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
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

#define EB_MAX_EVENTS   64
#define EB_BUF_CAP      32768
#define EB_HTTP_REQ_CAP 8192

typedef enum {
	EB_ROLE_HTTPS_CLIENT = 1,
	EB_ROLE_HTTPS_BACKEND = 2,
	EB_ROLE_HTTP80 = 3,
} eb_role;

typedef struct eb_conn eb_conn;

typedef struct eb_fd_tag {
	eb_role role;
	eb_conn *conn;
} eb_fd_tag;

struct eb_conn {
	hw_tls_edge_bridge *bridge;
	int client_fd;
	int backend_fd;
	hw_tls_tcp_conn *tls;
	eb_fd_tag client_tag;
	eb_fd_tag backend_tag;
	uint8_t c2b_buf[EB_BUF_CAP];
	size_t c2b_off;
	size_t c2b_len;
	uint8_t b2c_buf[EB_BUF_CAP];
	size_t b2c_off;
	size_t b2c_len;
	char http_req[EB_HTTP_REQ_CAP];
	size_t http_req_len;
	char http_resp[EB_HTTP_REQ_CAP];
	size_t http_resp_off;
	size_t http_resp_len;
	int client_eof;
	int backend_eof;
	int backend_connecting;
	int closing;
	char peer_ip[64];
	int ip_injected;
	eb_conn *next;
	eb_conn *prev;
	eb_conn *dead_next;
};

struct hw_tls_edge_bridge {
	hw_tls_edge_bridge_config cfg;
	int epfd;
	int wake_fd;
	int http_listen_fd;
	int https_listen_fd;
	uint16_t bound_http_port;
	uint16_t bound_https_port;
	atomic_int stop_req;
	pthread_t thread;
	int thread_started;
	eb_conn *conns;
	eb_conn *dead;
};

static int eb_set_nonblock(int fd) {
	int flags = fcntl(fd, F_GETFL, 0);
	if (flags < 0) return -1;
	return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static int eb_listen_tcp(const char *host, uint16_t port, uint16_t *out_port) {
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	int one = 1;
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_port = htons(port);
	if (host && *host && strcmp(host, "0.0.0.0") != 0 && strcmp(host, "::") != 0) {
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
	hw_tls_edge_bridge *b = c->bridge;
	if (c->client_fd >= 0) {
		epoll_ctl(b->epfd, EPOLL_CTL_DEL, c->client_fd, NULL);
	}
	if (c->backend_fd >= 0) {
		epoll_ctl(b->epfd, EPOLL_CTL_DEL, c->backend_fd, NULL);
	}
	if (c->prev) {
		c->prev->next = c->next;
	} else {
		b->conns = c->next;
	}
	if (c->next) c->next->prev = c->prev;
	c->prev = c->next = NULL;
	c->dead_next = b->dead;
	b->dead = c;
}

static void eb_reap_dead(hw_tls_edge_bridge *b) {
	eb_conn *c = b->dead;
	b->dead = NULL;
	while (c) {
		eb_conn *next = c->dead_next;
		if (c->tls) hw_tls_tcp_free(c->tls);
		if (c->client_fd >= 0) close(c->client_fd);
		if (c->backend_fd >= 0) close(c->backend_fd);
		free(c);
		c = next;
	}
}

static void eb_update_https_events(eb_conn *c) {
	if (c->closing) return;
	hw_tls_edge_bridge *b = c->bridge;
	uint32_t cev = 0;
	if (c->tls && !hw_tls_tcp_is_handshake_done(c->tls)) {
		cev = EPOLLIN;
		if (hw_tls_tcp_want_write(c->tls)) cev |= EPOLLOUT;
	} else {
		if (!c->client_eof && c->c2b_len < EB_BUF_CAP) cev |= EPOLLIN;
		if (c->b2c_len > 0 || (c->tls && hw_tls_tcp_want_write(c->tls))) cev |= EPOLLOUT;
	}
	struct epoll_event ev;
	memset(&ev, 0, sizeof(ev));
	ev.events = cev;
	ev.data.ptr = &c->client_tag;
	epoll_ctl(b->epfd, EPOLL_CTL_MOD, c->client_fd, &ev);

	if (c->backend_fd >= 0) {
		uint32_t bev = 0;
		if (c->backend_connecting) {
			bev = EPOLLOUT;
		} else {
			if (!c->backend_eof && c->b2c_len < EB_BUF_CAP) bev |= EPOLLIN;
			if (c->c2b_len > 0) bev |= EPOLLOUT;
		}
		memset(&ev, 0, sizeof(ev));
		ev.events = bev;
		ev.data.ptr = &c->backend_tag;
		epoll_ctl(b->epfd, EPOLL_CTL_MOD, c->backend_fd, &ev);
	}
}

static void eb_drive_https(eb_conn *c) {
	if (c->closing) return;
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
	}
	if (c->backend_connecting && c->backend_fd >= 0) {
		int err = 0;
		socklen_t el = sizeof(err);
		if (getsockopt(c->backend_fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err != 0) {
			eb_mark_dead(c);
			return;
		}
		c->backend_connecting = 0;
	}

	// Client (TLS or plain HTTP) -> c2b_buf
	while (!c->client_eof && c->c2b_len < EB_BUF_CAP) {
		if (c->c2b_off > 0) {
			memmove(c->c2b_buf, c->c2b_buf + c->c2b_off, c->c2b_len);
			c->c2b_off = 0;
		}
		ssize_t n = c->tls ? hw_tls_tcp_read(c->tls, c->c2b_buf + c->c2b_len, EB_BUF_CAP - c->c2b_len)
		                   : recv(c->client_fd, c->c2b_buf + c->c2b_len, EB_BUF_CAP - c->c2b_len, MSG_DONTWAIT);
		if (n > 0) {
			c->c2b_len += (size_t)n;
		} else if (n == 0) {
			c->client_eof = 1;
			break;
		} else {
			if (errno == EAGAIN || errno == EWOULDBLOCK) break;
			eb_mark_dead(c);
			return;
		}
	}

	// Inject verified client IP (CF-Connecting-IP when present, else TCP peer IP) right after
	// the HTTP/1.1 request line so backend conn.c resolve_real_ip() sees the real client IP
	// instead of loopback 127.0.0.1.
	if (!c->ip_injected && c->c2b_len > 0) {
		const uint8_t *buf = c->c2b_buf + c->c2b_off;
		const uint8_t *head_end = NULL;
		for (size_t i = 0; i + 3 < c->c2b_len; i++) {
			if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
				head_end = buf + i;
				break;
			}
		}
		if (head_end) {
			c->ip_injected = 1;
			const char *use_ip = c->peer_ip;
			char cf_ip[64];
			cf_ip[0] = '\0';
			const char *p = (const char *)buf;
			const char *end = (const char *)head_end;
			while (p < end) {
				const char *nl = memchr(p, '\n', (size_t)(end - p));
				if (!nl) break;
				size_t ll = (size_t)(nl - p);
				if (ll > 0 && p[ll - 1] == '\r') ll--;
				if (ll > 17 && strncasecmp(p, "CF-Connecting-IP:", 17) == 0) {
					const char *v = p + 17;
					size_t vl = ll - 17;
					while (vl > 0 && (*v == ' ' || *v == '\t')) {
						v++;
						vl--;
					}
					while (vl > 0 && (v[vl - 1] == ' ' || v[vl - 1] == '\t')) vl--;
					if (vl > 0 && vl < sizeof(cf_ip)) {
						memcpy(cf_ip, v, vl);
						cf_ip[vl] = '\0';
						use_ip = cf_ip;
					}
					break;
				}
				p = nl + 1;
			}
			if (use_ip[0]) {
				const uint8_t *eol = memchr(buf, '\n', (size_t)(head_end - buf));
				if (eol) {
					char hdr[96];
					int hlen = snprintf(hdr, sizeof(hdr), "X-Real-IP: %s\r\n", use_ip);
					if (hlen > 0 && c->c2b_len + (size_t)hlen <= EB_BUF_CAP) {
						if (c->c2b_off > 0) {
							memmove(c->c2b_buf, c->c2b_buf + c->c2b_off, c->c2b_len);
							c->c2b_off = 0;
						}
						size_t ins = (size_t)(eol - buf) + 1;
						memmove(c->c2b_buf + ins + (size_t)hlen, c->c2b_buf + ins, c->c2b_len - ins);
						memcpy(c->c2b_buf + ins, hdr, (size_t)hlen);
						c->c2b_len += (size_t)hlen;
					}
				}
			}
		}
	}

	// c2b_buf -> backend_fd
	while (!c->backend_connecting && c->backend_fd >= 0 && c->c2b_len > 0) {
		ssize_t n = send(c->backend_fd, c->c2b_buf + c->c2b_off, c->c2b_len, MSG_NOSIGNAL | MSG_DONTWAIT);
		if (n > 0) {
			c->c2b_off += (size_t)n;
			c->c2b_len -= (size_t)n;
			if (c->c2b_len == 0) c->c2b_off = 0;
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			break;
		} else {
			eb_mark_dead(c);
			return;
		}
	}
	if (c->client_eof && c->c2b_len == 0 && !c->backend_connecting && c->backend_fd >= 0) {
		shutdown(c->backend_fd, SHUT_WR);
	}

	// backend_fd -> b2c_buf
	while (!c->backend_connecting && !c->backend_eof && c->backend_fd >= 0 && c->b2c_len < EB_BUF_CAP) {
		if (c->b2c_off > 0) {
			memmove(c->b2c_buf, c->b2c_buf + c->b2c_off, c->b2c_len);
			c->b2c_off = 0;
		}
		ssize_t n = recv(c->backend_fd, c->b2c_buf + c->b2c_len, EB_BUF_CAP - c->b2c_len, MSG_DONTWAIT);
		if (n > 0) {
			c->b2c_len += (size_t)n;
		} else if (n == 0) {
			c->backend_eof = 1;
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
		ssize_t n = c->tls ? hw_tls_tcp_write(c->tls, c->b2c_buf + c->b2c_off, c->b2c_len)
		                   : send(c->client_fd, c->b2c_buf + c->b2c_off, c->b2c_len, MSG_NOSIGNAL | MSG_DONTWAIT);
		if (n > 0) {
			c->b2c_off += (size_t)n;
			c->b2c_len -= (size_t)n;
			if (c->b2c_len == 0) c->b2c_off = 0;
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			break;
		} else {
			eb_mark_dead(c);
			return;
		}
	}

	if ((c->backend_eof && c->b2c_len == 0) || (c->client_eof && c->backend_eof)) {
		eb_mark_dead(c);
		return;
	}
	eb_update_https_events(c);
}

static void eb_parse_http_head(const char *req, size_t len, char *host, size_t host_cap, char *uri, size_t uri_cap) {
	host[0] = '\0';
	snprintf(uri, uri_cap, "/");
	const char *sp1 = memchr(req, ' ', len);
	if (sp1) {
		const char *u = sp1 + 1;
		size_t rem = len - (size_t)(u - req);
		const char *sp2 = memchr(u, ' ', rem);
		if (sp2 && sp2 > u) {
			size_t ul = (size_t)(sp2 - u);
			if (ul >= uri_cap) ul = uri_cap - 1;
			memcpy(uri, u, ul);
			uri[ul] = '\0';
		}
	}
	const char *p = req;
	const char *end = req + len;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		if (!nl) break;
		size_t ll = (size_t)(nl - p);
		if (ll > 0 && p[ll - 1] == '\r') ll--;
		if (ll > 5 && strncasecmp(p, "Host:", 5) == 0) {
			const char *v = p + 5;
			size_t vl = ll - 5;
			while (vl > 0 && (*v == ' ' || *v == '\t')) {
				v++;
				vl--;
			}
			if (vl >= host_cap) vl = host_cap - 1;
			memcpy(host, v, vl);
			host[vl] = '\0';
			break;
		}
		p = nl + 1;
	}
}

static void eb_drive_http80(eb_conn *c) {
	if (c->closing) return;
	if (c->http_resp_len == 0) {
		while (c->http_req_len < EB_HTTP_REQ_CAP - 1) {
			ssize_t n = recv(c->client_fd, c->http_req + c->http_req_len, EB_HTTP_REQ_CAP - 1 - c->http_req_len,
			                 MSG_DONTWAIT);
			if (n > 0) {
				c->http_req_len += (size_t)n;
				c->http_req[c->http_req_len] = '\0';
			} else if (n == 0) {
				eb_mark_dead(c);
				return;
			} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
				break;
			} else {
				eb_mark_dead(c);
				return;
			}
		}
		if (!strstr(c->http_req, "\r\n\r\n")) {
			if (c->http_req_len >= EB_HTTP_REQ_CAP - 1) eb_mark_dead(c);
			return;
		}
		char host[256], uri[1024], path[1024];
		eb_parse_http_head(c->http_req, c->http_req_len, host, sizeof(host), uri, sizeof(uri));
		snprintf(path, sizeof(path), "%s", uri);
		char *q = strchr(path, '?');
		if (q) *q = '\0';

		// Plain HTTP /speedtest/ requests (wisp.baby gcore speedtest dials http://<ip>:80/speedtest/range/...)
		// bridge directly to the local holywisp backend with Host rewritten to wisp.baby.
		if (strncmp(path, "/speedtest/", 11) == 0 && c->bridge->cfg.backend_port > 0) {
			int in_prog = 0;
			int bfd = eb_connect_loopback(c->bridge->cfg.backend_port, &in_prog);
			if (bfd >= 0) {
				size_t out_n = 0;
				const char *p = c->http_req;
				const char *end = c->http_req + c->http_req_len;
				const char *head_end = strstr(c->http_req, "\r\n\r\n");
				const char *hlim = head_end ? head_end + 4 : end;
				int host_seen = 0;
				while (p < hlim && out_n < EB_BUF_CAP) {
					const char *nl = memchr(p, '\n', (size_t)(hlim - p));
					size_t ll = nl ? (size_t)(nl - p) + 1 : (size_t)(hlim - p);
					if (ll > 5 && strncasecmp(p, "Host:", 5) == 0) {
						static const char wb[] = "Host: wisp.baby\r\n";
						if (out_n + sizeof(wb) - 1 <= EB_BUF_CAP) {
							memcpy(c->c2b_buf + out_n, wb, sizeof(wb) - 1);
							out_n += sizeof(wb) - 1;
						}
						host_seen = 1;
					} else if (out_n + ll <= EB_BUF_CAP) {
						memcpy(c->c2b_buf + out_n, p, ll);
						out_n += ll;
					}
					p += ll;
				}
				if (!host_seen && out_n + 17 <= EB_BUF_CAP) {
					memcpy(c->c2b_buf + out_n, "Host: wisp.baby\r\n", 17);
					out_n += 17;
				}
				if (hlim < end) {
					size_t rem = (size_t)(end - hlim);
					if (out_n + rem > EB_BUF_CAP) rem = EB_BUF_CAP - out_n;
					memcpy(c->c2b_buf + out_n, hlim, rem);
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
				epoll_ctl(c->bridge->epfd, EPOLL_CTL_ADD, bfd, &bev);
				eb_drive_https(c);
				return;
			}
		}
		size_t rlen = 0;
		int rc = hw_edge_handle_http80(c->bridge->cfg.disp, host, path, uri, c->http_resp, sizeof(c->http_resp), &rlen);
		if (rc <= 0 || rlen == 0) {
			rlen = (size_t)snprintf(c->http_resp, sizeof(c->http_resp),
			                        "HTTP/1.1 301 Moved Permanently\r\nLocation: https://%s%s\r\n"
			                        "Content-Length: 0\r\nConnection: close\r\n\r\n",
			                        host[0] ? host : "localhost", uri);
		}
		c->http_resp_len = rlen;
		c->http_resp_off = 0;
		struct epoll_event ev;
		memset(&ev, 0, sizeof(ev));
		ev.events = EPOLLOUT;
		ev.data.ptr = &c->client_tag;
		epoll_ctl(c->bridge->epfd, EPOLL_CTL_MOD, c->client_fd, &ev);
	}
	while (c->http_resp_off < c->http_resp_len) {
		ssize_t n = send(c->client_fd, c->http_resp + c->http_resp_off, c->http_resp_len - c->http_resp_off,
		                 MSG_NOSIGNAL | MSG_DONTWAIT);
		if (n > 0) {
			c->http_resp_off += (size_t)n;
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			return;
		} else {
			eb_mark_dead(c);
			return;
		}
	}
	eb_mark_dead(c);
}

static void eb_accept_https(hw_tls_edge_bridge *b) {
	for (;;) {
		struct sockaddr_storage ss;
		socklen_t sl = sizeof(ss);
		int cfd = accept4(b->https_listen_fd, (struct sockaddr *)&ss, &sl, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (cfd < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return;
			return;
		}
		int one = 1;
		(void)setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
		hw_tls_tcp_conn *tls = hw_tls_tcp_conn_new(b->cfg.tls_ctx, cfd);
		if (!tls) {
			close(cfd);
			continue;
		}
		int in_prog = 0;
		int bfd = eb_connect_loopback(b->cfg.backend_port, &in_prog);
		if (bfd < 0) {
			hw_tls_tcp_free(tls);
			close(cfd);
			continue;
		}
		eb_conn *c = calloc(1, sizeof(*c));
		if (!c) {
			hw_tls_tcp_free(tls);
			close(cfd);
			close(bfd);
			continue;
		}
		c->bridge = b;
		c->client_fd = cfd;
		c->backend_fd = bfd;
		c->tls = tls;
		c->backend_connecting = in_prog;
		if (ss.ss_family == AF_INET) {
			const struct sockaddr_in *s4 = (const struct sockaddr_in *)&ss;
			(void)inet_ntop(AF_INET, &s4->sin_addr, c->peer_ip, sizeof(c->peer_ip));
		} else if (ss.ss_family == AF_INET6) {
			const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)&ss;
			(void)inet_ntop(AF_INET6, &s6->sin6_addr, c->peer_ip, sizeof(c->peer_ip));
		}
		c->client_tag.role = EB_ROLE_HTTPS_CLIENT;
		c->client_tag.conn = c;
		c->backend_tag.role = EB_ROLE_HTTPS_BACKEND;
		c->backend_tag.conn = c;
		c->next = b->conns;
		if (b->conns) b->conns->prev = c;
		b->conns = c;

		struct epoll_event ev;
		memset(&ev, 0, sizeof(ev));
		ev.events = EPOLLIN;
		ev.data.ptr = &c->client_tag;
		epoll_ctl(b->epfd, EPOLL_CTL_ADD, cfd, &ev);
		memset(&ev, 0, sizeof(ev));
		ev.events = in_prog ? EPOLLOUT : EPOLLIN;
		ev.data.ptr = &c->backend_tag;
		epoll_ctl(b->epfd, EPOLL_CTL_ADD, bfd, &ev);
		eb_drive_https(c);
	}
}

static void eb_accept_http80(hw_tls_edge_bridge *b) {
	for (;;) {
		int cfd = accept4(b->http_listen_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (cfd < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return;
			return;
		}
		eb_conn *c = calloc(1, sizeof(*c));
		if (!c) {
			close(cfd);
			continue;
		}
		c->bridge = b;
		c->client_fd = cfd;
		c->backend_fd = -1;
		c->client_tag.role = EB_ROLE_HTTP80;
		c->client_tag.conn = c;
		c->next = b->conns;
		if (b->conns) b->conns->prev = c;
		b->conns = c;

		struct epoll_event ev;
		memset(&ev, 0, sizeof(ev));
		ev.events = EPOLLIN;
		ev.data.ptr = &c->client_tag;
		epoll_ctl(b->epfd, EPOLL_CTL_ADD, cfd, &ev);
	}
}

static void *eb_thread_main(void *ud) {
	hw_tls_edge_bridge *b = ud;
	struct epoll_event evs[EB_MAX_EVENTS];
	while (!atomic_load(&b->stop_req)) {
		int n = epoll_wait(b->epfd, evs, EB_MAX_EVENTS, 250);
		if (n < 0) {
			if (errno == EINTR) continue;
			break;
		}
		for (int i = 0; i < n; i++) {
			void *ptr = evs[i].data.ptr;
			if (ptr == &b->wake_fd) {
				uint64_t v = 0;
				ssize_t rr = read(b->wake_fd, &v, sizeof(v));
				(void)rr;
				continue;
			}
			if (ptr == &b->https_listen_fd) {
				eb_accept_https(b);
				continue;
			}
			if (ptr == &b->http_listen_fd) {
				eb_accept_http80(b);
				continue;
			}
			eb_fd_tag *tag = ptr;
			if (!tag || !tag->conn || tag->conn->closing) continue;
			if (tag->role == EB_ROLE_HTTP80) {
				eb_drive_http80(tag->conn);
			} else {
				eb_drive_https(tag->conn);
			}
		}
		eb_reap_dead(b);
	}
	return NULL;
}

hw_tls_edge_bridge *hw_tls_edge_bridge_start(const hw_tls_edge_bridge_config *cfg) {
	if (!cfg || (cfg->http_port == 0 && cfg->https_port == 0)) return NULL;
	if (cfg->https_port > 0 && (!cfg->tls_ctx || cfg->backend_port == 0)) return NULL;
	hw_tls_edge_bridge *b = calloc(1, sizeof(*b));
	if (!b) return NULL;
	b->cfg = *cfg;
	b->epfd = epoll_create1(EPOLL_CLOEXEC);
	b->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	b->http_listen_fd = -1;
	b->https_listen_fd = -1;
	if (b->epfd < 0 || b->wake_fd < 0) goto fail;

	struct epoll_event ev;
	memset(&ev, 0, sizeof(ev));
	ev.events = EPOLLIN;
	ev.data.ptr = &b->wake_fd;
	if (epoll_ctl(b->epfd, EPOLL_CTL_ADD, b->wake_fd, &ev) != 0) goto fail;

	if (cfg->https_port > 0) {
		b->https_listen_fd = eb_listen_tcp(cfg->bind_host, cfg->https_port, &b->bound_https_port);
		if (b->https_listen_fd < 0) {
			HW_ERROR("edge", "tls_edge_bridge: failed to bind https port %u: %s", cfg->https_port, strerror(errno));
			goto fail;
		}
		memset(&ev, 0, sizeof(ev));
		ev.events = EPOLLIN;
		ev.data.ptr = &b->https_listen_fd;
		if (epoll_ctl(b->epfd, EPOLL_CTL_ADD, b->https_listen_fd, &ev) != 0) goto fail;
		(void)eb_set_nonblock(b->https_listen_fd);
	}
	if (cfg->http_port > 0) {
		b->http_listen_fd = eb_listen_tcp(cfg->bind_host, cfg->http_port, &b->bound_http_port);
		if (b->http_listen_fd < 0) {
			HW_ERROR("edge", "tls_edge_bridge: failed to bind http port %u: %s", cfg->http_port, strerror(errno));
			goto fail;
		}
		memset(&ev, 0, sizeof(ev));
		ev.events = EPOLLIN;
		ev.data.ptr = &b->http_listen_fd;
		if (epoll_ctl(b->epfd, EPOLL_CTL_ADD, b->http_listen_fd, &ev) != 0) goto fail;
	}
	if (pthread_create(&b->thread, NULL, eb_thread_main, b) != 0) goto fail;
	b->thread_started = 1;
	HW_INFO("edge", "tls_edge_bridge listening: http=%u https=%u -> backend=127.0.0.1:%u", b->bound_http_port,
	        b->bound_https_port, cfg->backend_port);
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
	atomic_store(&b->stop_req, 1);
	if (b->wake_fd >= 0) {
		uint64_t one = 1;
		ssize_t wr = write(b->wake_fd, &one, sizeof(one));
		(void)wr;
	}
	if (b->thread_started) pthread_join(b->thread, NULL);
	while (b->conns) eb_mark_dead(b->conns);
	eb_reap_dead(b);
	if (b->http_listen_fd >= 0) close(b->http_listen_fd);
	if (b->https_listen_fd >= 0) close(b->https_listen_fd);
	if (b->wake_fd >= 0) close(b->wake_fd);
	if (b->epfd >= 0) close(b->epfd);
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
