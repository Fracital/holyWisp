/*
 * server/redis_cert.h implementation: RESP2/RESP3 codec, thread-safe pipelined Redis client
 * (TCP & UNIX sockets), pub/sub subscriber loop, LRU SNI certificate cache, and ACME HTTP-01 store.
 */
#include "redis_cert.h"

#include "holywisp/ecc.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/smap.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#if defined(__linux__) || defined(__APPLE__)
#include <sys/un.h>
#endif

#define RESP_MAX_DEPTH    16
#define RESP_MAX_BULK     (16u * 1024u * 1024u)
#define RESP_MAX_ELEMS    65536u
#define ACME_LOCAL_MAX    64
#define ACME_LOCAL_TTL_MS 60000u

// ---- RESP2 / RESP3 wire codec ----------------------------------------------------------------

static int buf_append_printf_u64(hw_buf *out, char prefix, uint64_t val) {
	char tmp[32];
	int n = snprintf(tmp, sizeof(tmp), "%c%llu\r\n", prefix, (unsigned long long)val);
	if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
	return hw_buf_append(out, tmp, (size_t)n);
}

int hw_resp_encode_cmd(hw_buf *out, int argc, const char *const *argv, const size_t *argv_len) {
	if (!out || argc <= 0 || !argv) return -1;
	if (buf_append_printf_u64(out, '*', (uint64_t)argc) != 0) return -1;
	for (int i = 0; i < argc; i++) {
		if (!argv[i] && (!argv_len || argv_len[i] > 0)) return -1;
		size_t alen = argv_len ? argv_len[i] : strlen(argv[i]);
		if (buf_append_printf_u64(out, '$', (uint64_t)alen) != 0) return -1;
		if (alen > 0 && hw_buf_append(out, argv[i], alen) != 0) return -1;
		if (hw_buf_append(out, "\r\n", 2) != 0) return -1;
	}
	return 0;
}

void hw_resp_value_free(hw_resp_value *v) {
	if (!v) return;
	free(v->str);
	if (v->elems) {
		size_t total = (v->type == HW_RESP_MAP) ? (v->count * 2) : v->count;
		for (size_t i = 0; i < total; i++) hw_resp_value_free(&v->elems[i]);
		free(v->elems);
	}
	memset(v, 0, sizeof(*v));
}

static int find_crlf(const uint8_t *buf, size_t len, size_t *pos_out) {
	for (size_t i = 0; i + 1 < len; i++) {
		if (buf[i] == '\r' && buf[i + 1] == '\n') {
			*pos_out = i;
			return 1;
		}
	}
	return 0;
}

static int parse_i64_line(const uint8_t *buf, size_t line_len, int64_t *out) {
	if (line_len == 0 || line_len > 24) return -1;
	size_t i = 0;
	int neg = 0;
	if (buf[0] == '-') {
		neg = 1;
		i = 1;
	} else if (buf[0] == '+') {
		i = 1;
	}
	if (i >= line_len) return -1;
	uint64_t acc = 0;
	for (; i < line_len; i++) {
		if (buf[i] < '0' || buf[i] > '9') return -1;
		uint64_t digit = (uint64_t)(buf[i] - '0');
		if (acc > (UINT64_MAX - digit) / 10) return -1;
		acc = acc * 10 + digit;
	}
	if (neg) {
		if (acc > (uint64_t)INT64_MAX + 1u) return -1;
		*out = (acc == (uint64_t)INT64_MAX + 1u) ? INT64_MIN : -(int64_t)acc;
	} else {
		if (acc > (uint64_t)INT64_MAX) return -1;
		*out = (int64_t)acc;
	}
	return 0;
}

static int resp_parse_depth(const uint8_t *buf, size_t len, int depth, hw_resp_value *out, size_t *consumed) {
	if (depth > RESP_MAX_DEPTH) return -1;
	if (len == 0) return 0;

	memset(out, 0, sizeof(*out));
	uint8_t tag = buf[0];
	size_t crlf = 0;
	if (!find_crlf(buf + 1, len - 1, &crlf)) return 0;
	size_t line_start = 1;
	size_t after_line = 1 + crlf + 2;

	switch (tag) {
	case '+':
	case '-': {
		out->type = (tag == '+') ? HW_RESP_SIMPLE_STRING : HW_RESP_ERROR;
		out->str = malloc(crlf + 1);
		if (!out->str) return -1;
		if (crlf > 0) memcpy(out->str, buf + line_start, crlf);
		out->str[crlf] = '\0';
		out->len = crlf;
		*consumed = after_line;
		return 1;
	}
	case ':': {
		int64_t val = 0;
		if (parse_i64_line(buf + line_start, crlf, &val) != 0) return -1;
		out->type = HW_RESP_INTEGER;
		out->integer = val;
		*consumed = after_line;
		return 1;
	}
	case '_': {
		if (crlf != 0) return -1;
		out->type = HW_RESP_NULL;
		*consumed = after_line;
		return 1;
	}
	case '#': {
		if (crlf != 1 || (buf[line_start] != 't' && buf[line_start] != 'f')) return -1;
		out->type = HW_RESP_BOOL;
		out->integer = (buf[line_start] == 't') ? 1 : 0;
		*consumed = after_line;
		return 1;
	}
	case ',': {
		if (crlf == 0 || crlf > 64) return -1;
		out->type = HW_RESP_DOUBLE;
		out->str = malloc(crlf + 1);
		if (!out->str) return -1;
		memcpy(out->str, buf + line_start, crlf);
		out->str[crlf] = '\0';
		out->len = crlf;
		char *end = NULL;
		out->number = strtod(out->str, &end);
		if (!end || *end != '\0') {
			// Accept RESP3 inf / -inf / nan as strings even if strtod behaves differently.
			if (strcmp(out->str, "inf") != 0 && strcmp(out->str, "-inf") != 0 && strcmp(out->str, "nan") != 0) {
				hw_resp_value_free(out);
				return -1;
			}
		}
		*consumed = after_line;
		return 1;
	}
	case '$':
	case '!':
	case '=': {
		int64_t blen = 0;
		if (parse_i64_line(buf + line_start, crlf, &blen) != 0) return -1;
		if (blen < 0) {
			if (tag != '$' || blen != -1) return -1;
			out->type = HW_RESP_NULL;
			*consumed = after_line;
			return 1;
		}
		if ((uint64_t)blen > RESP_MAX_BULK) return -1;
		size_t need = after_line + (size_t)blen + 2;
		if (len < need) return 0;
		if (buf[after_line + (size_t)blen] != '\r' || buf[after_line + (size_t)blen + 1] != '\n') return -1;
		if (tag == '=') {
			if (blen < 4 || buf[after_line + 3] != ':') return -1;
			out->type = HW_RESP_VERBATIM;
			memcpy(out->verbatim_fmt, buf + after_line, 3);
			out->verbatim_fmt[3] = '\0';
			size_t pay_len = (size_t)blen - 4;
			out->str = malloc(pay_len + 1);
			if (!out->str) return -1;
			if (pay_len > 0) memcpy(out->str, buf + after_line + 4, pay_len);
			out->str[pay_len] = '\0';
			out->len = pay_len;
		} else {
			out->type = (tag == '!') ? HW_RESP_ERROR : HW_RESP_BULK_STRING;
			out->str = malloc((size_t)blen + 1);
			if (!out->str) return -1;
			if (blen > 0) memcpy(out->str, buf + after_line, (size_t)blen);
			out->str[blen] = '\0';
			out->len = (size_t)blen;
		}
		*consumed = need;
		return 1;
	}
	case '*':
	case '~':
	case '>':
	case '%': {
		int64_t cnt = 0;
		if (parse_i64_line(buf + line_start, crlf, &cnt) != 0) return -1;
		if (cnt < 0) {
			if (tag != '*' || cnt != -1) return -1;
			out->type = HW_RESP_NULL;
			*consumed = after_line;
			return 1;
		}
		if ((uint64_t)cnt > RESP_MAX_ELEMS) return -1;
		int is_map = (tag == '%');
		size_t total = is_map ? ((size_t)cnt * 2u) : (size_t)cnt;
		out->type = is_map ? HW_RESP_MAP : HW_RESP_ARRAY;
		out->count = (size_t)cnt;
		if (total > 0) {
			out->elems = calloc(total, sizeof(hw_resp_value));
			if (!out->elems) return -1;
		}
		size_t pos = after_line;
		for (size_t i = 0; i < total; i++) {
			size_t sub_used = 0;
			int rc = resp_parse_depth(buf + pos, len - pos, depth + 1, &out->elems[i], &sub_used);
			if (rc <= 0) {
				hw_resp_value_free(out);
				return rc;
			}
			pos += sub_used;
		}
		*consumed = pos;
		return 1;
	}
	default:
		return -1;
	}
}

int hw_resp_parse(const uint8_t *buf, size_t len, hw_resp_value *out, size_t *consumed) {
	if (!buf || !out || !consumed) return -1;
	return resp_parse_depth(buf, len, 0, out, consumed);
}

// ---- Redis client ----------------------------------------------------------------------------

struct hw_redis {
	pthread_mutex_t mu;
	hw_redis_config cfg;
	int fd;
	hw_buf rx;
	hw_buf tx;
	uint64_t next_retry_ms;
	int cur_backoff_ms;
};

void hw_redis_config_defaults(hw_redis_config *cfg) {
	memset(cfg, 0, sizeof(*cfg));
	snprintf(cfg->host, sizeof(cfg->host), "127.0.0.1");
	cfg->port = 6379;
	cfg->connect_timeout_ms = 2000;
	cfg->io_timeout_ms = 2000;
	cfg->backoff_min_ms = 100;
	cfg->backoff_max_ms = 5000;
}

int hw_redis_parse_url(const char *url, hw_redis_config *cfg) {
	if (!url || !*url || !cfg) return -1;

	if (strncmp(url, "unix://", 7) == 0 || strncmp(url, "redis+unix://", 13) == 0) {
		const char *p = (url[0] == 'u') ? (url + 7) : (url + 13);
		if (!*p || strlen(p) >= sizeof(cfg->unix_path)) return -1;
		snprintf(cfg->unix_path, sizeof(cfg->unix_path), "%s", p);
		cfg->host[0] = '\0';
		cfg->port = 0;
		return 0;
	}

	const char *p = url;
	if (strncmp(p, "redis://", 8) == 0) p += 8;

	// Optional user:pass@ or :pass@
	const char *at = strchr(p, '@');
	const char *slash = strchr(p, '/');
	if (at && (!slash || at < slash)) {
		const char *colon = memchr(p, ':', (size_t)(at - p));
		if (colon) {
			size_t ulen = (size_t)(colon - p);
			size_t plen = (size_t)(at - colon - 1);
			if (ulen >= sizeof(cfg->username) || plen >= sizeof(cfg->password)) return -1;
			if (ulen > 0) {
				memcpy(cfg->username, p, ulen);
				cfg->username[ulen] = '\0';
			}
			if (plen > 0) {
				memcpy(cfg->password, colon + 1, plen);
				cfg->password[plen] = '\0';
			}
		} else {
			size_t plen = (size_t)(at - p);
			if (plen >= sizeof(cfg->password)) return -1;
			memcpy(cfg->password, p, plen);
			cfg->password[plen] = '\0';
		}
		p = at + 1;
	}

	const char *host_end = slash ? slash : (p + strlen(p));
	const char *port_str = NULL;

	if (*p == '[') {
		const char *rb = memchr(p, ']', (size_t)(host_end - p));
		if (!rb) return -1;
		const char *host_start = p + 1;
		size_t hlen = (size_t)(rb - host_start);
		if (hlen == 0 || hlen >= sizeof(cfg->host)) return -1;
		memcpy(cfg->host, host_start, hlen);
		cfg->host[hlen] = '\0';
		if (rb + 1 < host_end) {
			if (rb[1] != ':') return -1;
			port_str = rb + 2;
		}
	} else {
		const char *colon = memchr(p, ':', (size_t)(host_end - p));
		size_t hlen = colon ? (size_t)(colon - p) : (size_t)(host_end - p);
		if (hlen == 0 || hlen >= sizeof(cfg->host)) return -1;
		memcpy(cfg->host, p, hlen);
		cfg->host[hlen] = '\0';
		if (colon) port_str = colon + 1;
	}

	if (port_str) {
		size_t plen = (size_t)(host_end - port_str);
		if (plen == 0 || plen > 5) return -1;
		unsigned long port = 0;
		for (size_t i = 0; i < plen; i++) {
			if (port_str[i] < '0' || port_str[i] > '9') return -1;
			port = port * 10 + (unsigned long)(port_str[i] - '0');
		}
		if (port == 0 || port > 65535) return -1;
		cfg->port = (uint16_t)port;
	} else if (cfg->port == 0) {
		cfg->port = 6379;
	}

	if (slash && slash[1]) {
		char *end = NULL;
		long db = strtol(slash + 1, &end, 10);
		if (!end || *end != '\0' || db < 0 || db > 1024) return -1;
		cfg->db = (int)db;
	}
	cfg->unix_path[0] = '\0';
	return 0;
}

static int poll_fd_wait(int fd, short events, int timeout_ms) {
	struct pollfd pfd;
	pfd.fd = fd;
	pfd.events = events;
	pfd.revents = 0;
	uint64_t deadline = hw_now_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 1);
	for (;;) {
		uint64_t now = hw_now_ms();
		if (now >= deadline) {
			errno = ETIMEDOUT;
			return 0;
		}
		int rem = (int)(deadline - now);
		int rc = poll(&pfd, 1, rem);
		if (rc < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		return rc;
	}
}

static int connect_nonblock_wait(int fd, const struct sockaddr *sa, socklen_t salen, int timeout_ms) {
	int rc = connect(fd, sa, salen);
	if (rc == 0) return 0;
	if (errno != EINPROGRESS) return -1;
	int pr = poll_fd_wait(fd, POLLOUT, timeout_ms);
	if (pr <= 0) return -1;
	int soerr = 0;
	socklen_t slen = sizeof(soerr);
	if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) != 0) return -1;
	if (soerr != 0) {
		errno = soerr;
		return -1;
	}
	return 0;
}

static int redis_dial_socket(const hw_redis_config *cfg) {
	int timeout_ms = cfg->connect_timeout_ms > 0 ? cfg->connect_timeout_ms : 2000;

	if (cfg->unix_path[0]) {
#if defined(__linux__) || defined(__APPLE__)
		struct sockaddr_un sun;
		memset(&sun, 0, sizeof(sun));
		if (strlen(cfg->unix_path) >= sizeof(sun.sun_path)) {
			errno = ENAMETOOLONG;
			return -1;
		}
		sun.sun_family = AF_UNIX;
		memcpy(sun.sun_path, cfg->unix_path, strlen(cfg->unix_path) + 1);
		int fd = hw_sys_socket(AF_UNIX, SOCK_STREAM, 0, 1);
		if (fd < 0) return -1;
		if (connect_nonblock_wait(fd, (const struct sockaddr *)&sun, sizeof(sun), timeout_ms) != 0) {
			close(fd);
			return -1;
		}
		return fd;
#else
		errno = EAFNOSUPPORT;
		return -1;
#endif
	}

	char port_buf[16];
	snprintf(port_buf, sizeof(port_buf), "%u", (unsigned)(cfg->port ? cfg->port : 6379));
	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_family = AF_UNSPEC;

	struct addrinfo *res = NULL;
	const char *host = cfg->host[0] ? cfg->host : "127.0.0.1";
	if (getaddrinfo(host, port_buf, &hints, &res) != 0 || !res) return -1;

	int fd = -1;
	for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
		int s = hw_sys_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol, 1);
		if (s < 0) continue;
		int one = 1;
		(void)setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
		if (connect_nonblock_wait(s, ai->ai_addr, ai->ai_addrlen, timeout_ms) == 0) {
			fd = s;
			break;
		}
		close(s);
	}
	freeaddrinfo(res);
	return fd;
}

static int send_all_timeout(int fd, const uint8_t *data, size_t len, int timeout_ms) {
	size_t off = 0;
	uint64_t deadline = hw_now_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 2000);
	while (off < len) {
		ssize_t w = hw_sys_send(fd, data + off, len - off, HW_MSG_NOSIGNAL);
		if (w > 0) {
			off += (size_t)w;
			continue;
		}
		if (w < 0 && (errno == EINTR)) continue;
		if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			uint64_t now = hw_now_ms();
			if (now >= deadline) {
				errno = ETIMEDOUT;
				return -1;
			}
			int pr = poll_fd_wait(fd, POLLOUT, (int)(deadline - now));
			if (pr <= 0) return -1;
			continue;
		}
		return -1;
	}
	return 0;
}

static int recv_one_resp(int fd, hw_buf *rx, int timeout_ms, hw_resp_value *out) {
	uint64_t deadline = hw_now_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 2000);
	for (;;) {
		if (hw_buf_avail(rx) > 0) {
			size_t used = 0;
			int pr = hw_resp_parse(hw_buf_head(rx), hw_buf_avail(rx), out, &used);
			if (pr > 0) {
				hw_buf_consume(rx, used);
				return 0;
			}
			if (pr < 0) return -1;
		}
		if (hw_buf_avail(rx) >= (2U * 1024U * 1024U)) {
			errno = EMSGSIZE;
			return -1;
		}
		if (hw_buf_reserve(rx, 4096) != 0) return -1;
		ssize_t r = hw_sys_recv(fd, hw_buf_tail(rx), hw_buf_room(rx), 0);
		if (r > 0) {
			hw_buf_commit(rx, (size_t)r);
			continue;
		}
		if (r == 0) {
			errno = ECONNRESET;
			return -1;
		}
		if (errno == EINTR) continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK) {
			uint64_t now = hw_now_ms();
			if (now >= deadline) {
				errno = ETIMEDOUT;
				return -1;
			}
			int pr = poll_fd_wait(fd, POLLIN, (int)(deadline - now));
			if (pr <= 0) return -1;
			continue;
		}
		return -1;
	}
}

static int redis_handshake(int fd, hw_buf *rx, const hw_redis_config *cfg) {
	int io_ms = cfg->io_timeout_ms > 0 ? cfg->io_timeout_ms : 2000;
	hw_buf tx;
	hw_buf_init(&tx);

	if (cfg->password[0]) {
		const char *argv[3];
		int argc = 0;
		argv[argc++] = "AUTH";
		if (cfg->username[0]) argv[argc++] = cfg->username;
		argv[argc++] = cfg->password;
		if (hw_resp_encode_cmd(&tx, argc, argv, NULL) != 0 ||
		    send_all_timeout(fd, hw_buf_head(&tx), hw_buf_avail(&tx), io_ms) != 0) {
			hw_memzero(tx.data, tx.cap);
			hw_buf_free(&tx);
			return -1;
		}
		hw_resp_value rep;
		if (recv_one_resp(fd, rx, io_ms, &rep) != 0) {
			hw_memzero(tx.data, tx.cap);
			hw_buf_free(&tx);
			return -1;
		}
		int ok = (rep.type != HW_RESP_ERROR);
		hw_resp_value_free(&rep);
		if (!ok) {
			hw_memzero(tx.data, tx.cap);
			hw_buf_free(&tx);
			return -1;
		}
		hw_memzero(tx.data, tx.cap);
		hw_buf_clear(&tx);
	}

	if (cfg->db > 0) {
		char db_str[16];
		snprintf(db_str, sizeof(db_str), "%d", cfg->db);
		const char *argv[2] = {"SELECT", db_str};
		if (hw_resp_encode_cmd(&tx, 2, argv, NULL) != 0 ||
		    send_all_timeout(fd, hw_buf_head(&tx), hw_buf_avail(&tx), io_ms) != 0) {
			hw_buf_free(&tx);
			return -1;
		}
		hw_resp_value rep;
		if (recv_one_resp(fd, rx, io_ms, &rep) != 0) {
			hw_buf_free(&tx);
			return -1;
		}
		int ok = (rep.type != HW_RESP_ERROR);
		hw_resp_value_free(&rep);
		if (!ok) {
			hw_buf_free(&tx);
			return -1;
		}
	}

	hw_buf_free(&tx);
	return 0;
}

static void redis_close_locked(hw_redis *r) {
	if (r->fd >= 0) {
		close(r->fd);
		r->fd = -1;
	}
	hw_memzero(r->rx.data, r->rx.cap);
	hw_memzero(r->tx.data, r->tx.cap);
	hw_buf_clear(&r->rx);
	hw_buf_clear(&r->tx);
}

static int redis_ensure_connected_locked(hw_redis *r) {
	if (r->fd >= 0) return 0;
	uint64_t now = hw_now_ms();
	if (r->next_retry_ms > 0 && now < r->next_retry_ms) return -1;

	int fd = redis_dial_socket(&r->cfg);
	if (fd < 0) {
		int min_b = r->cfg.backoff_min_ms > 0 ? r->cfg.backoff_min_ms : 100;
		int max_b = r->cfg.backoff_max_ms > 0 ? r->cfg.backoff_max_ms : 5000;
		if (r->cur_backoff_ms < min_b) {
			r->cur_backoff_ms = min_b;
		} else if (r->cur_backoff_ms < max_b) {
			r->cur_backoff_ms = HW_MIN(r->cur_backoff_ms * 2, max_b);
		}
		r->next_retry_ms = hw_now_ms() + (uint64_t)r->cur_backoff_ms;
		return -1;
	}

	hw_buf_clear(&r->rx);
	if (redis_handshake(fd, &r->rx, &r->cfg) != 0) {
		close(fd);
		r->next_retry_ms = hw_now_ms() + (uint64_t)(r->cfg.backoff_min_ms > 0 ? r->cfg.backoff_min_ms : 100);
		return -1;
	}

	r->fd = fd;
	r->cur_backoff_ms = 0;
	r->next_retry_ms = 0;
	return 0;
}

hw_redis *hw_redis_new(const hw_redis_config *cfg) {
	if (!cfg) return NULL;
	hw_redis *r = calloc(1, sizeof(*r));
	if (!r) return NULL;
	r->cfg = *cfg;
	if (r->cfg.url[0] && hw_redis_parse_url(r->cfg.url, &r->cfg) != 0) {
		hw_memzero(r->cfg.password, sizeof(r->cfg.password));
		hw_memzero(r->cfg.url, sizeof(r->cfg.url));
		free(r);
		return NULL;
	}
	if (r->cfg.connect_timeout_ms <= 0) r->cfg.connect_timeout_ms = 2000;
	if (r->cfg.io_timeout_ms <= 0) r->cfg.io_timeout_ms = 2000;
	if (r->cfg.backoff_min_ms <= 0) r->cfg.backoff_min_ms = 100;
	if (r->cfg.backoff_max_ms <= 0) r->cfg.backoff_max_ms = 5000;
	r->fd = -1;
	pthread_mutex_init(&r->mu, NULL);
	hw_buf_init(&r->rx);
	hw_buf_init(&r->tx);
	return r;
}

void hw_redis_free(hw_redis *r) {
	if (!r) return;
	pthread_mutex_lock(&r->mu);
	redis_close_locked(r);
	pthread_mutex_unlock(&r->mu);
	hw_memzero(r->rx.data, r->rx.cap);
	hw_memzero(r->tx.data, r->tx.cap);
	hw_buf_free(&r->rx);
	hw_buf_free(&r->tx);
	pthread_mutex_destroy(&r->mu);
	hw_memzero(r->cfg.password, sizeof(r->cfg.password));
	hw_memzero(r->cfg.url, sizeof(r->cfg.url));
	free(r);
}

static int redis_pipeline_locked(hw_redis *r, const hw_redis_cmd_spec *cmds, size_t count, hw_resp_value *outs) {
	for (int attempt = 0; attempt < 2; attempt++) {
		if (redis_ensure_connected_locked(r) != 0) return -1;

		hw_buf_clear(&r->tx);
		for (size_t i = 0; i < count; i++) {
			if (hw_resp_encode_cmd(&r->tx, cmds[i].argc, cmds[i].argv, cmds[i].argv_len) != 0) return -1;
		}
		if (send_all_timeout(r->fd, hw_buf_head(&r->tx), hw_buf_avail(&r->tx), r->cfg.io_timeout_ms) != 0) {
			redis_close_locked(r);
			r->next_retry_ms = 0; // allow immediate single retry on stale keepalive socket
			continue;
		}

		size_t got = 0;
		int fail = 0;
		for (; got < count; got++) {
			if (recv_one_resp(r->fd, &r->rx, r->cfg.io_timeout_ms, &outs[got]) != 0) {
				fail = 1;
				break;
			}
		}
		if (!fail) return 0;

		for (size_t j = 0; j < got; j++) hw_resp_value_free(&outs[j]);
		redis_close_locked(r);
		if (got > 0) return -1; // partial reply already consumed; do not re-execute non-idempotent pipeline
		r->next_retry_ms = 0;
	}
	return -1;
}

int hw_redis_pipeline(hw_redis *r, const hw_redis_cmd_spec *cmds, size_t count, hw_resp_value *outs) {
	if (!r || !cmds || count == 0 || !outs) return -1;
	memset(outs, 0, count * sizeof(*outs));
	pthread_mutex_lock(&r->mu);
	int rc = redis_pipeline_locked(r, cmds, count, outs);
	pthread_mutex_unlock(&r->mu);
	return rc;
}

int hw_redis_cmd(hw_redis *r, int argc, const char *const *argv, const size_t *argv_len, hw_resp_value *out) {
	if (!r || argc <= 0 || !argv || !out) return -1;
	hw_redis_cmd_spec spec = {argc, argv, argv_len};
	return hw_redis_pipeline(r, &spec, 1, out);
}

int hw_redis_get(hw_redis *r, const char *key, char **val_out, size_t *len_out) {
	if (!r || !key || !val_out || !len_out) return -1;
	*val_out = NULL;
	*len_out = 0;
	const char *argv[2] = {"GET", key};
	hw_resp_value rep;
	if (hw_redis_cmd(r, 2, argv, NULL, &rep) != 0) return -1;
	if (rep.type == HW_RESP_NULL) {
		hw_resp_value_free(&rep);
		return 0;
	}
	if (rep.type == HW_RESP_BULK_STRING || rep.type == HW_RESP_SIMPLE_STRING || rep.type == HW_RESP_VERBATIM) {
		*val_out = rep.str;
		*len_out = rep.len;
		rep.str = NULL;
		hw_resp_value_free(&rep);
		return 1;
	}
	hw_resp_value_free(&rep);
	return -1;
}

int hw_redis_mget(hw_redis *r, const char *const *keys, size_t count, char **vals_out, size_t *lens_out) {
	if (!r || !keys || count == 0 || !vals_out || !lens_out) return -1;
	memset(vals_out, 0, count * sizeof(*vals_out));
	memset(lens_out, 0, count * sizeof(*lens_out));

	const char **argv = malloc((count + 1) * sizeof(*argv));
	if (!argv) return -1;
	argv[0] = "MGET";
	for (size_t i = 0; i < count; i++) argv[i + 1] = keys[i];

	hw_resp_value rep;
	int rc = hw_redis_cmd(r, (int)(count + 1), argv, NULL, &rep);
	free(argv);
	if (rc != 0) return -1;
	if (rep.type != HW_RESP_ARRAY || rep.count != count) {
		hw_resp_value_free(&rep);
		return -1;
	}
	for (size_t i = 0; i < count; i++) {
		if (rep.elems[i].type == HW_RESP_BULK_STRING || rep.elems[i].type == HW_RESP_SIMPLE_STRING) {
			vals_out[i] = rep.elems[i].str;
			lens_out[i] = rep.elems[i].len;
			rep.elems[i].str = NULL;
		}
	}
	hw_resp_value_free(&rep);
	return 0;
}

int hw_redis_set(hw_redis *r, const char *key, const void *val, size_t len, uint64_t ttl_ms) {
	if (!r || !key || (!val && len > 0)) return -1;
	char ttl_str[32];
	const char *argv[5];
	size_t alen[5];
	int argc = 3;
	argv[0] = "SET";
	alen[0] = 3;
	argv[1] = key;
	alen[1] = strlen(key);
	argv[2] = val ? (const char *)val : "";
	alen[2] = len;
	if (ttl_ms > 0) {
		snprintf(ttl_str, sizeof(ttl_str), "%llu", (unsigned long long)ttl_ms);
		argv[3] = "PX";
		alen[3] = 2;
		argv[4] = ttl_str;
		alen[4] = strlen(ttl_str);
		argc = 5;
	}
	hw_resp_value rep;
	if (hw_redis_cmd(r, argc, argv, alen, &rep) != 0) return -1;
	int ok = (rep.type == HW_RESP_SIMPLE_STRING && rep.str && strcmp(rep.str, "OK") == 0);
	hw_resp_value_free(&rep);
	return ok ? 0 : -1;
}

int hw_redis_del(hw_redis *r, const char *key) {
	if (!r || !key) return -1;
	const char *argv[2] = {"DEL", key};
	hw_resp_value rep;
	if (hw_redis_cmd(r, 2, argv, NULL, &rep) != 0) return -1;
	int ret = (rep.type == HW_RESP_INTEGER) ? (int)rep.integer : -1;
	hw_resp_value_free(&rep);
	return ret;
}

int hw_redis_lock_acquire(hw_redis *r, const char *key, const char *token, uint64_t ttl_ms) {
	if (!r || !key || !token || !*token || ttl_ms == 0) return -1;
	char ttl_str[32];
	snprintf(ttl_str, sizeof(ttl_str), "%llu", (unsigned long long)ttl_ms);
	const char *argv[6] = {"SET", key, token, "NX", "PX", ttl_str};
	hw_resp_value rep;
	if (hw_redis_cmd(r, 6, argv, NULL, &rep) != 0) return -1;
	int ret = -1;
	if (rep.type == HW_RESP_SIMPLE_STRING && rep.str && strcmp(rep.str, "OK") == 0) {
		ret = 1;
	} else if (rep.type == HW_RESP_NULL) {
		ret = 0;
	}
	hw_resp_value_free(&rep);
	return ret;
}

int hw_redis_lock_release(hw_redis *r, const char *key, const char *token) {
	if (!r || !key || !token || !*token) return -1;

	// Hold the client mutex across WATCH -> GET -> MULTI/DEL/EXEC so no other thread interleaves
	// commands on the same Redis connection during the optimistic transaction.
	pthread_mutex_lock(&r->mu);
	const char *watch_argv[2] = {"WATCH", key};
	const char *get_argv[2] = {"GET", key};
	hw_redis_cmd_spec step1[2] = {{2, watch_argv, NULL}, {2, get_argv, NULL}};
	hw_resp_value rep1[2];
	if (redis_pipeline_locked(r, step1, 2, rep1) != 0) {
		pthread_mutex_unlock(&r->mu);
		return -1;
	}

	int owned = (rep1[0].type != HW_RESP_ERROR &&
	             (rep1[1].type == HW_RESP_BULK_STRING || rep1[1].type == HW_RESP_SIMPLE_STRING) && rep1[1].str &&
	             strcmp(rep1[1].str, token) == 0);
	hw_resp_value_free(&rep1[0]);
	hw_resp_value_free(&rep1[1]);

	if (!owned) {
		const char *unwatch_argv[1] = {"UNWATCH"};
		hw_redis_cmd_spec uw = {1, unwatch_argv, NULL};
		hw_resp_value urep;
		if (redis_pipeline_locked(r, &uw, 1, &urep) == 0) hw_resp_value_free(&urep);
		pthread_mutex_unlock(&r->mu);
		return 0;
	}

	const char *multi_argv[1] = {"MULTI"};
	const char *del_argv[2] = {"DEL", key};
	const char *exec_argv[1] = {"EXEC"};
	hw_redis_cmd_spec step2[3] = {{1, multi_argv, NULL}, {2, del_argv, NULL}, {1, exec_argv, NULL}};
	hw_resp_value rep2[3];
	if (redis_pipeline_locked(r, step2, 3, rep2) != 0) {
		pthread_mutex_unlock(&r->mu);
		return -1;
	}

	int ret = 0;
	if (rep2[2].type == HW_RESP_ARRAY && rep2[2].count >= 1 && rep2[2].elems[0].type == HW_RESP_INTEGER &&
	    rep2[2].elems[0].integer > 0) {
		ret = 1;
	} else if (rep2[2].type == HW_RESP_NULL) {
		ret = 0; // watched key changed concurrently
	} else {
		ret = -1;
	}
	for (int i = 0; i < 3; i++) hw_resp_value_free(&rep2[i]);
	pthread_mutex_unlock(&r->mu);
	return ret;
}

// ---- Pub/Sub subscriber ----------------------------------------------------------------------

struct hw_redis_sub {
	hw_redis_config cfg;
	char channel[128];
	hw_redis_sub_cb cb;
	void *ud;
	_Atomic int stop;
	int wake_fds[2];
	pthread_t th;
	int started;
};

static int sub_sleep_or_wake(hw_redis_sub *sub, int ms) {
	struct pollfd pfd;
	pfd.fd = sub->wake_fds[0];
	pfd.events = POLLIN;
	pfd.revents = 0;
	(void)poll(&pfd, 1, ms);
	return atomic_load(&sub->stop);
}

static void *redis_sub_thread(void *arg) {
	hw_redis_sub *sub = (hw_redis_sub *)arg;
	void *tstack = hw_sys_thread_begin("hw-redis-sub");
	int backoff = sub->cfg.backoff_min_ms > 0 ? sub->cfg.backoff_min_ms : 100;
	int max_backoff = sub->cfg.backoff_max_ms > 0 ? sub->cfg.backoff_max_ms : 5000;

	hw_buf rx;
	hw_buf tx;
	hw_buf_init(&rx);
	hw_buf_init(&tx);

	while (!atomic_load(&sub->stop)) {
		int fd = redis_dial_socket(&sub->cfg);
		if (fd < 0) {
			if (sub_sleep_or_wake(sub, backoff)) break;
			backoff = HW_MIN(backoff * 2, max_backoff);
			continue;
		}
		hw_buf_clear(&rx);
		hw_buf_clear(&tx);
		if (redis_handshake(fd, &rx, &sub->cfg) != 0) {
			close(fd);
			if (sub_sleep_or_wake(sub, backoff)) break;
			backoff = HW_MIN(backoff * 2, max_backoff);
			continue;
		}

		const char *argv[2] = {"SUBSCRIBE", sub->channel};
		if (hw_resp_encode_cmd(&tx, 2, argv, NULL) != 0 ||
		    send_all_timeout(fd, hw_buf_head(&tx), hw_buf_avail(&tx), sub->cfg.io_timeout_ms) != 0) {
			close(fd);
			if (sub_sleep_or_wake(sub, backoff)) break;
			backoff = HW_MIN(backoff * 2, max_backoff);
			continue;
		}
		backoff = sub->cfg.backoff_min_ms > 0 ? sub->cfg.backoff_min_ms : 100;

		while (!atomic_load(&sub->stop)) {
			// Drain any already-buffered frames first.
			int proto_err = 0;
			while (hw_buf_avail(&rx) > 0) {
				hw_resp_value msg;
				size_t used = 0;
				int pr = hw_resp_parse(hw_buf_head(&rx), hw_buf_avail(&rx), &msg, &used);
				if (pr == 0) break;
				if (pr < 0) {
					proto_err = 1;
					break;
				}
				hw_buf_consume(&rx, used);
				if (msg.type == HW_RESP_ARRAY && msg.count >= 3 &&
				    (msg.elems[0].type == HW_RESP_BULK_STRING || msg.elems[0].type == HW_RESP_SIMPLE_STRING) &&
				    msg.elems[0].str && strcmp(msg.elems[0].str, "message") == 0 && msg.elems[1].str &&
				    msg.elems[2].str) {
					sub->cb(msg.elems[1].str, msg.elems[2].str, msg.elems[2].len, sub->ud);
				}
				hw_resp_value_free(&msg);
			}
			if (proto_err) break;

			struct pollfd pfds[2];
			pfds[0].fd = fd;
			pfds[0].events = POLLIN;
			pfds[0].revents = 0;
			pfds[1].fd = sub->wake_fds[0];
			pfds[1].events = POLLIN;
			pfds[1].revents = 0;
			int pr = poll(pfds, 2, 1000);
			if (pr < 0) {
				if (errno == EINTR) continue;
				break;
			}
			if (pfds[1].revents & POLLIN) break;
			if (pr == 0) continue;
			if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) break;
			if (pfds[0].revents & POLLIN) {
				// Cap pub/sub RX buffer at 2 MiB (matching recv_one_resp) and reconnect on overflow.
				if (hw_buf_avail(&rx) >= (2U * 1024U * 1024U)) break;
				if (hw_buf_reserve(&rx, 4096) != 0) break;
				ssize_t r = hw_sys_recv(fd, hw_buf_tail(&rx), hw_buf_room(&rx), 0);
				if (r > 0) {
					hw_buf_commit(&rx, (size_t)r);
				} else if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
					break;
				}
			}
		}
		close(fd);
	}

	hw_memzero(rx.data, rx.cap);
	hw_memzero(tx.data, tx.cap);
	hw_buf_free(&rx);
	hw_buf_free(&tx);
	hw_sys_thread_end(tstack);
	return NULL;
}

hw_redis_sub *hw_redis_sub_start(const hw_redis_config *cfg, const char *channel, hw_redis_sub_cb cb, void *ud) {
	if (!cfg || !channel || !*channel || !cb) return NULL;
	hw_redis_sub *sub = calloc(1, sizeof(*sub));
	if (!sub) return NULL;
	sub->cfg = *cfg;
	if (sub->cfg.url[0] && hw_redis_parse_url(sub->cfg.url, &sub->cfg) != 0) {
		hw_memzero(sub->cfg.password, sizeof(sub->cfg.password));
		hw_memzero(sub->cfg.url, sizeof(sub->cfg.url));
		free(sub);
		return NULL;
	}
	if (sub->cfg.connect_timeout_ms <= 0) sub->cfg.connect_timeout_ms = 2000;
	if (sub->cfg.io_timeout_ms <= 0) sub->cfg.io_timeout_ms = 2000;
	if (sub->cfg.backoff_min_ms <= 0) sub->cfg.backoff_min_ms = 100;
	if (sub->cfg.backoff_max_ms <= 0) sub->cfg.backoff_max_ms = 5000;
	snprintf(sub->channel, sizeof(sub->channel), "%s", channel);
	sub->cb = cb;
	sub->ud = ud;
	if (pipe(sub->wake_fds) != 0) {
		hw_memzero(sub->cfg.password, sizeof(sub->cfg.password));
		hw_memzero(sub->cfg.url, sizeof(sub->cfg.url));
		free(sub);
		return NULL;
	}
	(void)hw_set_nonblock(sub->wake_fds[0]);
	(void)hw_set_nonblock(sub->wake_fds[1]);
	(void)hw_set_cloexec(sub->wake_fds[0]);
	(void)hw_set_cloexec(sub->wake_fds[1]);
	if (pthread_create(&sub->th, NULL, redis_sub_thread, sub) != 0) {
		close(sub->wake_fds[0]);
		close(sub->wake_fds[1]);
		hw_memzero(sub->cfg.password, sizeof(sub->cfg.password));
		hw_memzero(sub->cfg.url, sizeof(sub->cfg.url));
		free(sub);
		return NULL;
	}
	sub->started = 1;
	return sub;
}

void hw_redis_sub_stop(hw_redis_sub *sub) {
	if (!sub) return;
	atomic_store(&sub->stop, 1);
	uint8_t byte = 1;
	ssize_t ignored = write(sub->wake_fds[1], &byte, 1);
	(void)ignored;
	if (sub->started) pthread_join(sub->th, NULL);
	close(sub->wake_fds[0]);
	close(sub->wake_fds[1]);
	hw_memzero(sub->cfg.password, sizeof(sub->cfg.password));
	hw_memzero(sub->cfg.url, sizeof(sub->cfg.url));
	free(sub);
}

// ---- PEM & JSON cert blob parsing ------------------------------------------------------------

void hw_cached_cert_ref(hw_cached_cert *cert) {
	if (cert) atomic_fetch_add_explicit(&cert->refs, 1, memory_order_relaxed);
}

void hw_cached_cert_unref(hw_cached_cert *cert) {
	if (!cert) return;
	if (atomic_fetch_sub_explicit(&cert->refs, 1, memory_order_acq_rel) == 1) {
		for (size_t i = 0; i < cert->chain_len; i++) hw_der_free(&cert->chain[i]);
		hw_memzero(cert->priv_key, sizeof(cert->priv_key));
		free(cert);
	}
}

// Extract a JSON string value for a given key name (e.g. "cert", "fullchain_pem"), unescaping
// standard escapes (\n, \r, \t, \\, \", \/). Returns malloc'd NUL-terminated string or NULL.
static char *json_extract_string(const char *json, size_t len, const char *key, size_t *out_len) {
	size_t klen = strlen(key);
	size_t i = 0;
	while (i < len) {
		if (json[i] != '"') {
			i++;
			continue;
		}
		size_t kstart = i + 1;
		i++;
		while (i < len && json[i] != '"') {
			if (json[i] == '\\' && i + 1 < len) i++;
			i++;
		}
		if (i >= len) break;
		size_t found_klen = i - kstart;
		i++; // skip closing quote
		while (i < len && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) i++;
		if (i >= len || json[i] != ':') continue;
		i++;
		while (i < len && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) i++;
		if (found_klen == klen && memcmp(json + kstart, key, klen) == 0 && i < len && json[i] == '"') {
			i++; // opening quote of value
			hw_buf out;
			hw_buf_init(&out);
			while (i < len && json[i] != '"') {
				char ch = json[i++];
				if (ch == '\\' && i < len) {
					char esc = json[i++];
					if (esc == 'n') {
						ch = '\n';
					} else if (esc == 'r') {
						ch = '\r';
					} else if (esc == 't') {
						ch = '\t';
					} else {
						ch = esc;
					}
				}
				if (hw_buf_append_u8(&out, (uint8_t)ch) != 0) {
					hw_buf_free(&out);
					return NULL;
				}
			}
			if (i >= len || json[i] != '"' || hw_buf_append_u8(&out, 0) != 0) {
				hw_buf_free(&out);
				return NULL;
			}
			size_t vlen = hw_buf_avail(&out) - 1;
			char *res = (char *)out.data;
			*out_len = vlen;
			return res;
		}
	}
	return NULL;
}

static hw_cached_cert *parse_pem_pair(const char *cert_pem, size_t cert_len, const char *key_pem, size_t key_len) {
	hw_cached_cert *cc = calloc(1, sizeof(*cc));
	if (!cc) return NULL;
	atomic_init(&cc->refs, 1);

	if (hw_cert_load_chain(cert_pem, cert_len, cc->chain, HW_CERT_CHAIN_MAX, &cc->chain_len) != 0 ||
	    cc->chain_len == 0) {
		hw_cached_cert_unref(cc);
		return NULL;
	}
	if (hw_cert_load_p256_key(key_pem, key_len, cc->priv_key) != 0) {
		hw_cached_cert_unref(cc);
		return NULL;
	}
	// Verify private key corresponds to the leaf certificate's P-256 public key.
	uint8_t leaf_pub[HW_P256_PUB_LEN];
	uint8_t derived_pub[HW_P256_PUB_LEN];
	if (hw_cert_p256_pubkey(cc->chain[0].der, cc->chain[0].len, leaf_pub) != 0 ||
	    hw_p256_public(cc->priv_key, derived_pub) != 0 || memcmp(leaf_pub, derived_pub, HW_P256_PUB_LEN) != 0) {
		hw_cached_cert_unref(cc);
		return NULL;
	}
	(void)hw_cert_not_after(cc->chain[0].der, cc->chain[0].len, &cc->not_after);
	return cc;
}

hw_cached_cert *hw_cert_parse_blob(const char *blob, size_t len) {
	if (!blob || len == 0) return NULL;

	// Skip leading whitespace to distinguish JSON object from plain PEM bundle.
	size_t off = 0;
	while (off < len && (blob[off] == ' ' || blob[off] == '\t' || blob[off] == '\r' || blob[off] == '\n')) off++;
	if (off < len && blob[off] == '{') {
		static const char *const cert_keys[] = {"fullchain_pem", "cert_pem", "cert", "certificate"};
		static const char *const key_keys[] = {"privkey_pem", "key_pem", "key", "private_key"};
		char *cert_pem = NULL;
		size_t cert_len = 0;
		char *key_pem = NULL;
		size_t key_len = 0;

		for (size_t i = 0; i < HW_ARRAY_LEN(cert_keys) && !cert_pem; i++) {
			cert_pem = json_extract_string(blob + off, len - off, cert_keys[i], &cert_len);
		}
		for (size_t i = 0; i < HW_ARRAY_LEN(key_keys) && !key_pem; i++) {
			key_pem = json_extract_string(blob + off, len - off, key_keys[i], &key_len);
		}

		hw_cached_cert *cc = NULL;
		if (cert_pem && key_pem) cc = parse_pem_pair(cert_pem, cert_len, key_pem, key_len);
		hw_memzero(key_pem, key_len);
		free(cert_pem);
		free(key_pem);
		return cc;
	}

	return parse_pem_pair(blob, len, blob, len);
}

// ---- LRU SNI certificate cache + ACME HTTP-01 store ------------------------------------------

typedef struct cert_entry {
	char sni[256];
	hw_cached_cert *cert; // NULL for negative-cache entry
	uint64_t expires_at_ms;
	struct cert_entry *lru_prev;
	struct cert_entry *lru_next;
	struct cert_entry *hash_next;
} cert_entry;

typedef struct acme_entry {
	char token[128];
	char key_auth[256];
	uint64_t expires_at_ms;
} acme_entry;

struct hw_cert_cache {
	hw_cert_cache_config cfg;
	hw_redis *redis;
	hw_redis_sub *sub;

	pthread_mutex_t mu;
	cert_entry **buckets;
	size_t bucket_count;
	cert_entry *lru_head; // MRU
	cert_entry *lru_tail; // LRU
	size_t count;

	acme_entry acme[ACME_LOCAL_MAX];
	size_t acme_count;

	hw_cert_cache_invalidate_cb on_invalidate;
	void *on_invalidate_ud;
};

static uint64_t fnv1a_str(const char *s) {
	return hw_hash_bytes(s, strlen(s));
}

// Strict RFC 1035/6066 DNS hostname normalization: prevents Redis keyspace injection via ':', '*',
// spaces, or control bytes in SNI or ACME lock domain names.
static int normalize_sni(const char *in, char out[256]) {
	if (!in || !*in) return -1;
	size_t n = strlen(in);
	while (n > 0 && in[n - 1] == '.') n--;
	if (n == 0 || n >= 254) return -1;
	size_t label_len = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)in[i];
		if (ch == '.') {
			if (label_len == 0 || out[i - 1] == '-') return -1;
			out[i] = '.';
			label_len = 0;
		} else if (isalnum(ch) || ch == '-') {
			if (label_len == 0 && ch == '-') return -1;
			if (++label_len > 63) return -1;
			out[i] = (char)tolower(ch);
		} else {
			return -1;
		}
	}
	if (label_len == 0 || out[n - 1] == '-') return -1;
	out[n] = '\0';
	return 0;
}

// Strict RFC 8555 Section 8.3 base64url ACME token validation (prevents Redis keyspace traversal).
static int acme_token_valid(const char *tok) {
	if (!tok || !*tok) return 0;
	size_t n = 0;
	for (const char *p = tok; *p; p++, n++) {
		unsigned char ch = (unsigned char)*p;
		if (!(isalnum(ch) || ch == '-' || ch == '_')) return 0;
		if (n >= 127) return 0;
	}
	return n > 0;
}

static int acme_key_auth_valid(const char *ka) {
	if (!ka || !*ka) return 0;
	for (const char *p = ka; *p; p++) {
		unsigned char ch = (unsigned char)*p;
		if (ch <= 0x20 || ch >= 0x7f) return 0;
	}
	return 1;
}

static void lru_unlink(hw_cert_cache *c, cert_entry *e) {
	if (e == c->lru_head) {
		c->lru_head = e->lru_next;
	} else if (e->lru_prev) {
		e->lru_prev->lru_next = e->lru_next;
	}
	if (e == c->lru_tail) {
		c->lru_tail = e->lru_prev;
	} else if (e->lru_next) {
		e->lru_next->lru_prev = e->lru_prev;
	}
	e->lru_prev = NULL;
	e->lru_next = NULL;
}

static void lru_push_front(hw_cert_cache *c, cert_entry *e) {
	e->lru_prev = NULL;
	e->lru_next = c->lru_head;
	if (c->lru_head) {
		c->lru_head->lru_prev = e;
	} else {
		c->lru_tail = e;
	}
	c->lru_head = e;
}

static void entry_remove_locked(hw_cert_cache *c, cert_entry *e) {
	lru_unlink(c, e);
	size_t idx = (size_t)(fnv1a_str(e->sni) & (c->bucket_count - 1));
	cert_entry **pp = &c->buckets[idx];
	while (*pp) {
		if (*pp == e) {
			*pp = e->hash_next;
			break;
		}
		pp = &(*pp)->hash_next;
	}
	hw_cached_cert_unref(e->cert);
	free(e);
	c->count--;
}

static cert_entry *entry_find_locked(hw_cert_cache *c, const char *sni) {
	size_t idx = (size_t)(fnv1a_str(sni) & (c->bucket_count - 1));
	for (cert_entry *e = c->buckets[idx]; e; e = e->hash_next) {
		if (strcmp(e->sni, sni) == 0) return e;
	}
	return NULL;
}

static void on_invalidation_msg(const char *channel, const char *msg, size_t msg_len, void *ud) {
	(void)channel;
	hw_cert_cache *c = (hw_cert_cache *)ud;
	if (!msg || msg_len == 0) return;
	char sni[256];
	size_t copy_len = HW_MIN(msg_len, sizeof(sni) - 1);
	memcpy(sni, msg, copy_len);
	sni[copy_len] = '\0';
	hw_cert_cache_invalidate(c, sni);
	pthread_mutex_lock(&c->mu);
	hw_cert_cache_invalidate_cb cb = c->on_invalidate;
	void *cb_ud = c->on_invalidate_ud;
	pthread_mutex_unlock(&c->mu);
	if (cb) cb(cb_ud, sni);
}

void hw_cert_cache_set_invalidate_cb(hw_cert_cache *c, hw_cert_cache_invalidate_cb cb, void *ud) {
	if (!c) return;
	pthread_mutex_lock(&c->mu);
	c->on_invalidate = cb;
	c->on_invalidate_ud = ud;
	pthread_mutex_unlock(&c->mu);
}

void hw_cert_cache_config_defaults(hw_cert_cache_config *cfg) {
	memset(cfg, 0, sizeof(*cfg));
	hw_redis_config_defaults(&cfg->redis);
	cfg->max_entries = 1024;
	cfg->ttl_s = 300;
	cfg->negative_ttl_s = 30;
	snprintf(cfg->key_pattern, sizeof(cfg->key_pattern), "holywisp:cert:%%s");
	snprintf(cfg->acme_key_pattern, sizeof(cfg->acme_key_pattern), "holywisp:acme:%%s");
	snprintf(cfg->lock_key_pattern, sizeof(cfg->lock_key_pattern), "holywisp:acme:lock:%%s");
	snprintf(cfg->invalidation_channel, sizeof(cfg->invalidation_channel), "holywisp:cert:invalidate");
}

static size_t next_pow2(size_t n) {
	size_t p = 16;
	while (p < n && p < (1u << 20)) p <<= 1;
	return p;
}

hw_cert_cache *hw_cert_cache_new(const hw_cert_cache_config *cfg) {
	if (!cfg) return NULL;
	hw_cert_cache *c = calloc(1, sizeof(*c));
	if (!c) return NULL;
	c->cfg = *cfg;
	if (c->cfg.max_entries == 0) c->cfg.max_entries = 1024;
	if (c->cfg.ttl_s == 0) c->cfg.ttl_s = 300;
	if (c->cfg.negative_ttl_s == 0) c->cfg.negative_ttl_s = 30;
	if (!c->cfg.key_pattern[0]) snprintf(c->cfg.key_pattern, sizeof(c->cfg.key_pattern), "holywisp:cert:%%s");
	if (!c->cfg.acme_key_pattern[0]) {
		snprintf(c->cfg.acme_key_pattern, sizeof(c->cfg.acme_key_pattern), "holywisp:acme:%%s");
	}
	if (!c->cfg.lock_key_pattern[0]) {
		snprintf(c->cfg.lock_key_pattern, sizeof(c->cfg.lock_key_pattern), "holywisp:acme:lock:%%s");
	}

	c->redis = hw_redis_new(&c->cfg.redis);
	if (!c->redis) {
		hw_memzero(c->cfg.redis.password, sizeof(c->cfg.redis.password));
		hw_memzero(c->cfg.redis.url, sizeof(c->cfg.redis.url));
		free(c);
		return NULL;
	}
	c->bucket_count = next_pow2(c->cfg.max_entries * 2);
	c->buckets = calloc(c->bucket_count, sizeof(*c->buckets));
	if (!c->buckets) {
		hw_redis_free(c->redis);
		hw_memzero(c->cfg.redis.password, sizeof(c->cfg.redis.password));
		hw_memzero(c->cfg.redis.url, sizeof(c->cfg.redis.url));
		free(c);
		return NULL;
	}
	pthread_mutex_init(&c->mu, NULL);

	if (c->cfg.invalidation_channel[0]) {
		c->sub = hw_redis_sub_start(&c->cfg.redis, c->cfg.invalidation_channel, on_invalidation_msg, c);
	}
	return c;
}

void hw_cert_cache_free(hw_cert_cache *c) {
	if (!c) return;
	if (c->sub) hw_redis_sub_stop(c->sub);
	pthread_mutex_lock(&c->mu);
	while (c->lru_head) entry_remove_locked(c, c->lru_head);
	pthread_mutex_unlock(&c->mu);
	pthread_mutex_destroy(&c->mu);
	free(c->buckets);
	hw_redis_free(c->redis);
	hw_memzero(c->cfg.redis.password, sizeof(c->cfg.redis.password));
	hw_memzero(c->cfg.redis.url, sizeof(c->cfg.redis.url));
	free(c);
}

static int format_key(const char *pattern, const char *arg, char *out, size_t cap) {
	const char *pct = strstr(pattern, "%s");
	int n;
	if (pct) {
		size_t pre = (size_t)(pct - pattern);
		n = snprintf(out, cap, "%.*s%s%s", (int)pre, pattern, arg, pct + 2);
	} else {
		n = snprintf(out, cap, "%s%s", pattern, arg);
	}
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

static int fetch_cert_from_redis(hw_cert_cache *c, const char *sni, hw_cached_cert **out) {
	*out = NULL;
	const char *patterns[2] = {c->cfg.key_pattern, c->cfg.fallback_key_pattern[0] ? c->cfg.fallback_key_pattern : NULL};

	for (int i = 0; i < 2; i++) {
		if (!patterns[i]) continue;
		char key[384];
		if (format_key(patterns[i], sni, key, sizeof(key)) != 0) continue;
		char *val = NULL;
		size_t vlen = 0;
		int rc = hw_redis_get(c->redis, key, &val, &vlen);
		if (rc < 0) return -1;
		if (rc == 0) continue;
		hw_cached_cert *cc = hw_cert_parse_blob(val, vlen);
		hw_memzero(val, vlen);
		free(val);
		if (cc) {
			*out = cc;
			return 1;
		}
	}
	return 0;
}

int hw_cert_cache_peek(hw_cert_cache *c, const char *sni, hw_cached_cert **out) {
	if (!c || !sni || !out) return -1;
	*out = NULL;

	char norm[256];
	if (normalize_sni(sni, norm) != 0) return -1;

	uint64_t now = hw_now_ms();
	pthread_mutex_lock(&c->mu);
	cert_entry *e = entry_find_locked(c, norm);
	if (e && now < e->expires_at_ms && e->cert) {
		lru_unlink(c, e);
		lru_push_front(c, e);
		hw_cached_cert_ref(e->cert);
		*out = e->cert;
		pthread_mutex_unlock(&c->mu);
		return 1;
	}
	pthread_mutex_unlock(&c->mu);
	return 0;
}

int hw_cert_cache_get(hw_cert_cache *c, const char *sni, hw_cached_cert **out) {
	if (!c || !sni || !out) return -1;
	*out = NULL;

	char norm[256];
	if (normalize_sni(sni, norm) != 0) return -1;

	uint64_t now = hw_now_ms();
	pthread_mutex_lock(&c->mu);
	cert_entry *e = entry_find_locked(c, norm);
	if (e) {
		if (now < e->expires_at_ms) {
			lru_unlink(c, e);
			lru_push_front(c, e);
			if (!e->cert) {
				pthread_mutex_unlock(&c->mu);
				return 0; // negative cache hit
			}
			hw_cached_cert_ref(e->cert);
			*out = e->cert;
			pthread_mutex_unlock(&c->mu);
			return 1;
		}
		entry_remove_locked(c, e);
	}
	pthread_mutex_unlock(&c->mu);

	// Perform Redis network I/O outside the cache lock.
	hw_cached_cert *fetched = NULL;
	int frc = fetch_cert_from_redis(c, norm, &fetched);
	if (frc < 0) return -1;

	now = hw_now_ms();
	uint64_t ttl_ms = (uint64_t)(fetched ? c->cfg.ttl_s : c->cfg.negative_ttl_s) * 1000ULL;
	if (fetched) fetched->expires_at_ms = now + ttl_ms;

	pthread_mutex_lock(&c->mu);
	cert_entry *existing = entry_find_locked(c, norm);
	if (existing) entry_remove_locked(c, existing);

	while (c->count >= c->cfg.max_entries && c->lru_tail) entry_remove_locked(c, c->lru_tail);

	cert_entry *ne = calloc(1, sizeof(*ne));
	if (ne) {
		snprintf(ne->sni, sizeof(ne->sni), "%s", norm);
		ne->cert = fetched; // cache takes ownership of initial ref
		ne->expires_at_ms = now + ttl_ms;
		size_t idx = (size_t)(fnv1a_str(ne->sni) & (c->bucket_count - 1));
		ne->hash_next = c->buckets[idx];
		c->buckets[idx] = ne;
		lru_push_front(c, ne);
		c->count++;
		if (fetched) hw_cached_cert_ref(fetched); // extra ref for caller
	}
	pthread_mutex_unlock(&c->mu);

	if (fetched) {
		*out = fetched;
		return 1;
	}
	return 0;
}

void hw_cert_cache_invalidate(hw_cert_cache *c, const char *sni) {
	if (!c) return;
	pthread_mutex_lock(&c->mu);
	if (!sni || strcmp(sni, "*") == 0) {
		while (c->lru_head) entry_remove_locked(c, c->lru_head);
	} else {
		char norm[256];
		if (normalize_sni(sni, norm) == 0) {
			cert_entry *e = entry_find_locked(c, norm);
			if (e) entry_remove_locked(c, e);
		}
	}
	pthread_mutex_unlock(&c->mu);
}

int hw_cert_cache_publish_invalidation(hw_cert_cache *c, const char *sni) {
	if (!c) return -1;
	hw_cert_cache_invalidate(c, sni);
	if (!c->cfg.invalidation_channel[0] || !c->redis) return 0;

	char norm[256];
	const char *msg = "*";
	if (sni && strcmp(sni, "*") != 0) {
		if (normalize_sni(sni, norm) != 0) return -1;
		msg = norm;
	}
	const char *argv[3] = {"PUBLISH", c->cfg.invalidation_channel, msg};
	hw_resp_value rep;
	memset(&rep, 0, sizeof(rep));
	if (hw_redis_cmd(c->redis, 3, argv, NULL, &rep) != 0) return -1;
	int ok = (rep.type != HW_RESP_ERROR);
	hw_resp_value_free(&rep);
	return ok ? 0 : -1;
}

hw_redis *hw_cert_cache_redis(hw_cert_cache *c) {
	return c ? c->redis : NULL;
}

size_t hw_cert_cache_size(hw_cert_cache *c) {
	if (!c) return 0;
	pthread_mutex_lock(&c->mu);
	size_t n = c->count;
	pthread_mutex_unlock(&c->mu);
	return n;
}

// ---- ACME HTTP-01 challenge token store ------------------------------------------------------

static void acme_local_put_locked(hw_cert_cache *c, const char *token, const char *key_auth, uint64_t expires_at_ms) {
	for (size_t i = 0; i < c->acme_count; i++) {
		if (strcmp(c->acme[i].token, token) == 0) {
			snprintf(c->acme[i].key_auth, sizeof(c->acme[i].key_auth), "%s", key_auth);
			c->acme[i].expires_at_ms = expires_at_ms;
			return;
		}
	}
	size_t slot = c->acme_count;
	if (slot >= ACME_LOCAL_MAX) {
		// Evict oldest slot 0.
		memmove(&c->acme[0], &c->acme[1], (ACME_LOCAL_MAX - 1) * sizeof(c->acme[0]));
		slot = ACME_LOCAL_MAX - 1;
	} else {
		c->acme_count++;
	}
	snprintf(c->acme[slot].token, sizeof(c->acme[slot].token), "%s", token);
	snprintf(c->acme[slot].key_auth, sizeof(c->acme[slot].key_auth), "%s", key_auth);
	c->acme[slot].expires_at_ms = expires_at_ms;
}

static void acme_local_del_locked(hw_cert_cache *c, const char *token) {
	for (size_t i = 0; i < c->acme_count; i++) {
		if (strcmp(c->acme[i].token, token) == 0) {
			size_t tail = c->acme_count - i - 1;
			if (tail > 0) memmove(&c->acme[i], &c->acme[i + 1], tail * sizeof(c->acme[0]));
			c->acme_count--;
			return;
		}
	}
}

int hw_cert_cache_acme_set(hw_cert_cache *c, const char *token, const char *key_auth, uint64_t ttl_ms) {
	if (!c || !acme_token_valid(token) || !acme_key_auth_valid(key_auth)) return -1;
	if (strlen(token) >= sizeof(c->acme[0].token) || strlen(key_auth) >= sizeof(c->acme[0].key_auth)) return -1;
	uint64_t eff_ttl = ttl_ms > 0 ? ttl_ms : 300000ULL;

	char key[384];
	if (format_key(c->cfg.acme_key_pattern, token, key, sizeof(key)) != 0) return -1;
	if (hw_redis_set(c->redis, key, key_auth, strlen(key_auth), eff_ttl) != 0) return -1;

	uint64_t local_ttl = HW_MIN(eff_ttl, (uint64_t)ACME_LOCAL_TTL_MS);
	pthread_mutex_lock(&c->mu);
	acme_local_put_locked(c, token, key_auth, hw_now_ms() + local_ttl);
	pthread_mutex_unlock(&c->mu);
	return 0;
}

int hw_cert_cache_acme_get(hw_cert_cache *c, const char *token, char *out, size_t out_cap) {
	if (!c || !acme_token_valid(token) || !out || out_cap == 0) return -1;
	out[0] = '\0';

	uint64_t now = hw_now_ms();
	pthread_mutex_lock(&c->mu);
	for (size_t i = 0; i < c->acme_count; i++) {
		if (strcmp(c->acme[i].token, token) == 0) {
			if (now < c->acme[i].expires_at_ms) {
				if (strlen(c->acme[i].key_auth) >= out_cap) {
					pthread_mutex_unlock(&c->mu);
					return -1;
				}
				snprintf(out, out_cap, "%s", c->acme[i].key_auth);
				pthread_mutex_unlock(&c->mu);
				return 1;
			}
			acme_local_del_locked(c, token);
			break;
		}
	}
	pthread_mutex_unlock(&c->mu);

	char key[384];
	if (format_key(c->cfg.acme_key_pattern, token, key, sizeof(key)) != 0) return -1;
	char *val = NULL;
	size_t vlen = 0;
	int rc = hw_redis_get(c->redis, key, &val, &vlen);
	if (rc <= 0) return rc;
	if (vlen >= out_cap) {
		free(val);
		return -1;
	}
	memcpy(out, val, vlen);
	out[vlen] = '\0';

	if (strlen(token) < sizeof(c->acme[0].token) && vlen < sizeof(c->acme[0].key_auth)) {
		pthread_mutex_lock(&c->mu);
		acme_local_put_locked(c, token, out, hw_now_ms() + ACME_LOCAL_TTL_MS);
		pthread_mutex_unlock(&c->mu);
	}
	free(val);
	return 1;
}

int hw_cert_cache_acme_del(hw_cert_cache *c, const char *token) {
	if (!c || !acme_token_valid(token)) return -1;
	pthread_mutex_lock(&c->mu);
	acme_local_del_locked(c, token);
	pthread_mutex_unlock(&c->mu);

	char key[384];
	if (format_key(c->cfg.acme_key_pattern, token, key, sizeof(key)) != 0) return -1;
	return hw_redis_del(c->redis, key) >= 0 ? 0 : -1;
}

int hw_cert_cache_lock_acquire(hw_cert_cache *c, const char *domain, const char *token, uint64_t ttl_ms) {
	if (!c || !domain || !*domain || !token || !*token) return -1;
	char norm[256];
	if (normalize_sni(domain, norm) != 0) return -1;
	char key[384];
	if (format_key(c->cfg.lock_key_pattern, norm, key, sizeof(key)) != 0) return -1;
	return hw_redis_lock_acquire(c->redis, key, token, ttl_ms);
}

int hw_cert_cache_lock_release(hw_cert_cache *c, const char *domain, const char *token) {
	if (!c || !domain || !*domain || !token || !*token) return -1;
	char norm[256];
	if (normalize_sni(domain, norm) != 0) return -1;
	char key[384];
	if (format_key(c->cfg.lock_key_pattern, norm, key, sizeof(key)) != 0) return -1;
	return hw_redis_lock_release(c->redis, key, token);
}
