/*
 * server/upstream.h implementation: upstream backend pools, weighted RR / least-conn / consistent
 * IP-hash load balancing with passive failover, per-worker idle keepalive fd pool, and HTTP/1.1
 * upstream request serialization with spoof-resistant client IP stamping.
 */
#include "upstream.h"

#include "holywisp/hw.h"
#include "holywisp/loop.h"

#include <ctype.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>

void hw_upstream_pool_init(hw_upstream_pool *pool, const char *name) {
	memset(pool, 0, sizeof(*pool));
	if (name) snprintf(pool->name, sizeof(pool->name), "%s", name);
	pool->lb_mode = HW_LB_RR;
	pool->keepalive_max = 32;
	pool->health_timeout_ms = 2000;
	atomic_init(&pool->rr_cursor, 0);
}

int hw_upstream_backend_resolve(hw_upstream_backend *b) {
	if (!b || !b->host[0] || b->port == 0) return -1;

	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	if (inet_pton(AF_INET, b->host, &sin.sin_addr) == 1) {
		sin.sin_family = AF_INET;
		sin.sin_port = htons(b->port);
		memcpy(&b->addr, &sin, sizeof(sin));
		b->addr_len = (socklen_t)sizeof(sin);
		b->resolved = 1;
		return 0;
	}

	struct sockaddr_in6 sin6;
	memset(&sin6, 0, sizeof(sin6));
	if (inet_pton(AF_INET6, b->host, &sin6.sin6_addr) == 1) {
		sin6.sin6_family = AF_INET6;
		sin6.sin6_port = htons(b->port);
		memcpy(&b->addr, &sin6, sizeof(sin6));
		b->addr_len = (socklen_t)sizeof(sin6);
		b->resolved = 1;
		return 0;
	}

	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_family = AF_UNSPEC;

	char port_str[16];
	snprintf(port_str, sizeof(port_str), "%u", (unsigned)b->port);
	struct addrinfo *res = NULL;
	if (getaddrinfo(b->host, port_str, &hints, &res) != 0 || !res) return -1;

	int ok = -1;
	if (res->ai_addrlen <= sizeof(b->addr)) {
		memcpy(&b->addr, res->ai_addr, res->ai_addrlen);
		b->addr_len = (socklen_t)res->ai_addrlen;
		b->resolved = 1;
		ok = 0;
	}
	freeaddrinfo(res);
	return ok;
}

int hw_upstream_pool_add_backend(hw_upstream_pool *pool, const char *host, uint16_t port, int weight, int max_fails,
                                 int fail_timeout_s, int backup) {
	if (!pool || !host || !*host || port == 0) return -1;
	if (pool->backend_count >= HW_UPSTREAM_MAX_BACKENDS) return -1;
	if (strlen(host) >= sizeof(pool->backends[0].host)) return -1;

	hw_upstream_backend *b = &pool->backends[pool->backend_count];
	memset(b, 0, sizeof(*b));
	snprintf(b->host, sizeof(b->host), "%s", host);
	b->port = port;
	b->weight = weight > 0 ? weight : 1;
	b->max_fails = max_fails >= 0 ? max_fails : 1;
	b->fail_timeout_s = fail_timeout_s > 0 ? fail_timeout_s : 10;
	b->backup = backup ? 1 : 0;
	atomic_init(&b->healthy, 1);
	atomic_init(&b->active_conns, 0);
	atomic_init(&b->fails, 0);
	atomic_init(&b->fail_until_ms, 0);

	// Best-effort numeric IP resolution immediately; DNS names can resolve later without blocking parse.
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	if (inet_pton(AF_INET, host, &sin.sin_addr) == 1) {
		sin.sin_family = AF_INET;
		sin.sin_port = htons(port);
		memcpy(&b->addr, &sin, sizeof(sin));
		b->addr_len = (socklen_t)sizeof(sin);
		b->resolved = 1;
	} else {
		struct sockaddr_in6 sin6;
		memset(&sin6, 0, sizeof(sin6));
		if (inet_pton(AF_INET6, host, &sin6.sin6_addr) == 1) {
			sin6.sin6_family = AF_INET6;
			sin6.sin6_port = htons(port);
			memcpy(&b->addr, &sin6, sizeof(sin6));
			b->addr_len = (socklen_t)sizeof(sin6);
			b->resolved = 1;
		}
	}

	pool->backend_count++;
	return 0;
}

hw_upstream_table *hw_upstream_table_new(int count) {
	hw_upstream_table *t = calloc(1, sizeof(*t));
	if (!t) return NULL;
	atomic_init(&t->refs, 1);
	if (count > 0) {
		t->pools = calloc((size_t)count, sizeof(*t->pools));
		if (!t->pools) {
			free(t);
			return NULL;
		}
		t->count = count;
	}
	return t;
}

hw_upstream_table *hw_upstream_table_ref(hw_upstream_table *t) {
	if (!t) return NULL;
	atomic_fetch_add_explicit(&t->refs, 1, memory_order_relaxed);
	return t;
}

void hw_upstream_table_unref(hw_upstream_table *t) {
	if (!t) return;
	if (atomic_fetch_sub_explicit(&t->refs, 1, memory_order_acq_rel) == 1) {
		free(t->pools);
		free(t);
	}
}

hw_upstream_pool *hw_upstream_table_find(hw_upstream_table *t, const char *name) {
	if (!t || !name || !*name) return NULL;
	for (int i = 0; i < t->count; i++) {
		if (strcmp(t->pools[i].name, name) == 0) return &t->pools[i];
	}
	return NULL;
}

const hw_upstream_pool *hw_upstream_table_find_const(const hw_upstream_table *t, const char *name) {
	if (!t || !name || !*name) return NULL;
	for (int i = 0; i < t->count; i++) {
		if (strcmp(t->pools[i].name, name) == 0) return &t->pools[i];
	}
	return NULL;
}

int hw_upstream_backend_available(const hw_upstream_backend *b, uint64_t now_ms) {
	if (!b) return 0;
	if (b->max_fails == 0) return 1;
	if (atomic_load_explicit(&b->healthy, memory_order_acquire) != 0) return 1;
	uint64_t until = atomic_load_explicit(&b->fail_until_ms, memory_order_acquire);
	return until > 0 && now_ms >= until;
}

void hw_upstream_mark_fail(hw_upstream_backend *b) {
	if (!b || b->max_fails == 0) return;
	int fails = atomic_fetch_add_explicit(&b->fails, 1, memory_order_acq_rel) + 1;
	if (fails >= b->max_fails) {
		uint64_t until = hw_now_ms() + (uint64_t)b->fail_timeout_s * 1000ULL;
		atomic_store_explicit(&b->fail_until_ms, until, memory_order_release);
		atomic_store_explicit(&b->healthy, 0, memory_order_release);
	}
}

void hw_upstream_mark_ok(hw_upstream_backend *b) {
	if (!b) return;
	atomic_store_explicit(&b->fails, 0, memory_order_release);
	atomic_store_explicit(&b->fail_until_ms, 0, memory_order_release);
	atomic_store_explicit(&b->healthy, 1, memory_order_release);
}

void hw_upstream_conn_acquire(hw_upstream_backend *b) {
	if (!b) return;
	atomic_fetch_add_explicit(&b->active_conns, 1, memory_order_relaxed);
}

void hw_upstream_conn_release(hw_upstream_backend *b) {
	if (!b) return;
	int cur = atomic_load_explicit(&b->active_conns, memory_order_relaxed);
	while (cur > 0) {
		if (atomic_compare_exchange_weak_explicit(&b->active_conns, &cur, cur - 1, memory_order_relaxed,
		                                          memory_order_relaxed)) {
			break;
		}
	}
}

static uint64_t fnv1a_update(uint64_t h, const void *data, size_t len) {
	const uint8_t *p = data;
	for (size_t i = 0; i < len; i++) {
		h ^= (uint64_t)p[i];
		h *= 1099511628211ULL;
	}
	return h;
}

static uint64_t splitmix64(uint64_t x) {
	x += 0x9e3779b97f4a7c15ULL;
	x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
	x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
	return x ^ (x >> 31);
}

// Rendezvous (HRW) score for consistent IP hashing with weight support.
static uint64_t hrw_score(const char *client_ip, const hw_upstream_backend *b) {
	const char *ip = (client_ip && *client_ip) ? client_ip : "0.0.0.0";
	uint64_t base = 14695981039346656037ULL;
	base = fnv1a_update(base, ip, strlen(ip));
	base = fnv1a_update(base, "|", 1);
	base = fnv1a_update(base, b->host, strlen(b->host));
	uint16_t port_le = b->port;
	base = fnv1a_update(base, &port_le, sizeof(port_le));

	int vnodes = b->weight > 0 ? b->weight : 1;
	if (vnodes > 16) vnodes = 16;
	uint64_t best = 0;
	for (int v = 0; v < vnodes; v++) {
		uint64_t s = splitmix64(base ^ ((uint64_t)(v + 1) * 0x9e3779b97f4a7c15ULL));
		if (s > best) best = s;
	}
	return best;
}

static hw_upstream_backend *pick_from_tier(hw_upstream_pool *pool, const char *client_ip, int want_backup,
                                           uint64_t now_ms) {
	int cand[HW_UPSTREAM_MAX_BACKENDS];
	int ncand = 0;
	uint64_t total_weight = 0;

	for (int i = 0; i < pool->backend_count; i++) {
		const hw_upstream_backend *b = &pool->backends[i];
		if ((b->backup != 0) != (want_backup != 0)) continue;
		if (!hw_upstream_backend_available(b, now_ms)) continue;
		cand[ncand++] = i;
		total_weight += (uint64_t)(b->weight > 0 ? b->weight : 1);
	}
	if (ncand == 0) return NULL;
	if (ncand == 1) return &pool->backends[cand[0]];

	if (pool->lb_mode == HW_LB_LEAST_CONN) {
		uint64_t start = atomic_fetch_add_explicit(&pool->rr_cursor, 1, memory_order_relaxed) % (uint64_t)ncand;
		int best_idx = cand[(size_t)start];
		int best_ac = atomic_load_explicit(&pool->backends[best_idx].active_conns, memory_order_relaxed);
		int best_w = pool->backends[best_idx].weight > 0 ? pool->backends[best_idx].weight : 1;

		for (int k = 1; k < ncand; k++) {
			int idx = cand[((size_t)start + (size_t)k) % (size_t)ncand];
			int ac = atomic_load_explicit(&pool->backends[idx].active_conns, memory_order_relaxed);
			int w = pool->backends[idx].weight > 0 ? pool->backends[idx].weight : 1;
			// Compare ac/w < best_ac/best_w without floating point.
			int64_t lhs = (int64_t)ac * (int64_t)best_w;
			int64_t rhs = (int64_t)best_ac * (int64_t)w;
			if (lhs < rhs || (lhs == rhs && ac < best_ac)) {
				best_idx = idx;
				best_ac = ac;
				best_w = w;
			}
		}
		return &pool->backends[best_idx];
	}

	if (pool->lb_mode == HW_LB_IP_HASH) {
		int best_idx = cand[0];
		uint64_t best_score = hrw_score(client_ip, &pool->backends[best_idx]);
		for (int k = 1; k < ncand; k++) {
			int idx = cand[k];
			uint64_t s = hrw_score(client_ip, &pool->backends[idx]);
			if (s > best_score) {
				best_score = s;
				best_idx = idx;
			}
		}
		return &pool->backends[best_idx];
	}

	// Default: weighted round-robin.
	uint64_t slot = atomic_fetch_add_explicit(&pool->rr_cursor, 1, memory_order_relaxed) % total_weight;
	for (int k = 0; k < ncand; k++) {
		hw_upstream_backend *b = &pool->backends[cand[k]];
		uint64_t w = (uint64_t)(b->weight > 0 ? b->weight : 1);
		if (slot < w) return b;
		slot -= w;
	}
	return &pool->backends[cand[0]];
}

hw_upstream_backend *hw_upstream_pick(hw_upstream_pool *pool, const char *client_ip) {
	if (!pool || pool->backend_count <= 0) return NULL;
	if (pool->backend_count == 1) {
		hw_upstream_backend *b = &pool->backends[0];
		if (!b->backup && atomic_load_explicit(&b->healthy, memory_order_relaxed)) return b;
	}
	uint64_t now = hw_now_ms();
	hw_upstream_backend *b = pick_from_tier(pool, client_ip, 0, now);
	if (b) return b;
	return pick_from_tier(pool, client_ip, 1, now);
}

// ---- Per-worker idle keepalive fd pool --------------------------------------------------------

static int sockaddr_equal(const struct sockaddr *a, socklen_t alen, const struct sockaddr *b, socklen_t blen) {
	if (!a || !b || a->sa_family != b->sa_family) return 0;
	if (a->sa_family == AF_INET) {
		if (alen < (socklen_t)sizeof(struct sockaddr_in) || blen < (socklen_t)sizeof(struct sockaddr_in)) return 0;
		const struct sockaddr_in *sa = (const struct sockaddr_in *)a;
		const struct sockaddr_in *sb = (const struct sockaddr_in *)b;
		return sa->sin_port == sb->sin_port && memcmp(&sa->sin_addr, &sb->sin_addr, sizeof(sa->sin_addr)) == 0;
	}
	if (a->sa_family == AF_INET6) {
		if (alen < (socklen_t)sizeof(struct sockaddr_in6) || blen < (socklen_t)sizeof(struct sockaddr_in6)) return 0;
		const struct sockaddr_in6 *sa = (const struct sockaddr_in6 *)a;
		const struct sockaddr_in6 *sb = (const struct sockaddr_in6 *)b;
		return sa->sin6_port == sb->sin6_port && memcmp(&sa->sin6_addr, &sb->sin6_addr, sizeof(sa->sin6_addr)) == 0 &&
		       sa->sin6_scope_id == sb->sin6_scope_id;
	}
	return alen == blen && memcmp(a, b, (size_t)alen) == 0;
}

static void ka_remove_at(hw_up_keepalive_pool *kp, int idx) {
	for (int i = idx; i + 1 < kp->count; i++) kp->slots[i] = kp->slots[i + 1];
	kp->count--;
}

static void ka_close_fd(hw_up_keepalive_pool *kp, int fd) {
	if (fd < 0) return;
	if (kp && kp->loop) hw_loop_forget_fd(kp->loop, fd);
	close(fd);
}

static void ka_idle_cb(hw_loop *loop, int fd, unsigned events, void *ud) {
	hw_up_keepalive_pool *kp = ud;
	if (!(events & (HW_EV_READ | HW_EV_HUP | HW_EV_RDHUP | HW_EV_ERROR))) return;
	hw_loop_forget_fd(loop, fd);
	close(fd);
	if (!kp) return;
	for (int i = 0; i < kp->count; i++) {
		if (kp->slots[i].fd == fd) {
			ka_remove_at(kp, i);
			break;
		}
	}
}

static void ka_evict_expired(hw_up_keepalive_pool *kp, uint64_t now) {
	if (kp->idle_ttl_ms == 0 || kp->count == 0) return;
	// slots[] is append-ordered oldest-first: skip full scan when the oldest slot is still fresh.
	if (now >= kp->slots[0].idle_since_ms && (now - kp->slots[0].idle_since_ms) < kp->idle_ttl_ms) return;
	int dst = 0;
	for (int i = 0; i < kp->count; i++) {
		if (now >= kp->slots[i].idle_since_ms && (now - kp->slots[i].idle_since_ms) >= kp->idle_ttl_ms) {
			ka_close_fd(kp, kp->slots[i].fd);
		} else {
			if (dst != i) kp->slots[dst] = kp->slots[i];
			dst++;
		}
	}
	kp->count = dst;
}

static int fd_is_idle_alive(int fd) {
	struct pollfd pfd;
	pfd.fd = fd;
	pfd.events = POLLIN;
	pfd.revents = 0;
	int r = poll(&pfd, 1, 0);
	if (r < 0) return 0;
	// Any readability (EOF or unexpected bytes) or error/hup means this idle fd cannot be reused.
	if (r > 0 && (pfd.revents & (POLLIN | POLLERR | POLLHUP | POLLNVAL))) return 0;
	return 1;
}

void hw_up_keepalive_init(hw_up_keepalive_pool *kp, int max_idle, uint64_t idle_ttl_ms) {
	memset(kp, 0, sizeof(*kp));
	if (max_idle < 0) max_idle = 0;
	if (max_idle > HW_UPSTREAM_KA_MAX) max_idle = HW_UPSTREAM_KA_MAX;
	kp->max_idle = max_idle;
	kp->idle_ttl_ms = idle_ttl_ms > 0 ? idle_ttl_ms : 60000ULL;
}

void hw_up_keepalive_set_loop(hw_up_keepalive_pool *kp, hw_loop *loop) {
	if (kp) kp->loop = loop;
}

int hw_up_keepalive_get(hw_up_keepalive_pool *kp, const struct sockaddr *addr, socklen_t addr_len) {
	if (!kp || !addr || addr_len == 0) return -1;
	uint64_t now = kp->loop ? (hw_loop_now_us(kp->loop) / 1000) : hw_now_ms();
	ka_evict_expired(kp, now);

	// LIFO: most recently parked socket is warmest.
	for (int i = kp->count - 1; i >= 0; i--) {
		if (!sockaddr_equal((const struct sockaddr *)&kp->slots[i].addr, kp->slots[i].addr_len, addr, addr_len)) {
			continue;
		}
		int fd = kp->slots[i].fd;
		uint64_t idle_since = kp->slots[i].idle_since_ms;
		ka_remove_at(kp, i);
		// Skip poll() liveness probe for sockets parked < 100 ms (and ka_idle_cb watches parked fds on loop).
		if ((now >= idle_since && (now - idle_since) < 100ULL) || fd_is_idle_alive(fd)) return fd;
		ka_close_fd(kp, fd);
	}
	return -1;
}

int hw_up_keepalive_put(hw_up_keepalive_pool *kp, int fd, const struct sockaddr *addr, socklen_t addr_len) {
	if (fd < 0) return -1;
	if (!kp || !addr || addr_len == 0 || addr_len > (socklen_t)sizeof(kp->slots[0].addr) || kp->max_idle <= 0) {
		ka_close_fd(kp, fd);
		return -1;
	}
	uint64_t now = kp->loop ? (hw_loop_now_us(kp->loop) / 1000) : hw_now_ms();
	ka_evict_expired(kp, now);

	if (kp->count >= kp->max_idle) {
		ka_close_fd(kp, kp->slots[0].fd);
		ka_remove_at(kp, 0);
	}
	if (kp->loop) hw_loop_rebind_fd(kp->loop, fd, ka_idle_cb, kp);
	hw_up_ka_slot *s = &kp->slots[kp->count++];
	s->fd = fd;
	memset(&s->addr, 0, sizeof(s->addr));
	memcpy(&s->addr, addr, (size_t)addr_len);
	s->addr_len = addr_len;
	s->idle_since_ms = now;
	return 0;
}

void hw_up_keepalive_drain(hw_up_keepalive_pool *kp) {
	if (!kp) return;
	for (int i = 0; i < kp->count; i++) ka_close_fd(kp, kp->slots[i].fd);
	kp->count = 0;
}

// ---- HTTP/1.1 upstream request serializer -----------------------------------------------------

static int str_safe_line(const char *s) {
	if (!s) return 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '\r' || c == '\n' || c < 0x20 || c == 0x7f) return 0;
	}
	return 1;
}

static int str_safe_token(const char *s) {
	if (!s || !*s) return 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c <= ' ' || c >= 0x7f || c == ':' || c == '\r' || c == '\n') return 0;
	}
	return 1;
}

static int is_spoofable_or_hop_header(const char *name) {
	switch ((unsigned char)name[0] | 0x20) {
	case 'c':
		return strcasecmp(name, "Connection") == 0 || strcasecmp(name, "CF-Connecting-IP") == 0;
	case 'f':
		return strcasecmp(name, "Forwarded") == 0;
	case 'k':
		return strcasecmp(name, "Keep-Alive") == 0;
	case 'p':
		return strcasecmp(name, "Proxy-Connection") == 0 || strcasecmp(name, "Proxy-Authenticate") == 0 ||
		       strcasecmp(name, "Proxy-Authorization") == 0;
	case 't':
		return strcasecmp(name, "TE") == 0 || strcasecmp(name, "Trailer") == 0 ||
		       strcasecmp(name, "True-Client-IP") == 0;
	case 'u':
		return strcasecmp(name, "Upgrade") == 0;
	case 'x':
		return strcasecmp(name, "X-Real-IP") == 0 || strcasecmp(name, "X-Forwarded-For") == 0 ||
		       strcasecmp(name, "X-Forwarded-Proto") == 0 || strcasecmp(name, "X-Forwarded-Host") == 0 ||
		       strcasecmp(name, "X-BYOD-Token") == 0;
	default:
		return 0;
	}
}

static int is_protected_end_to_end(const char *name) {
	return strcasecmp(name, "Content-Length") == 0 || strcasecmp(name, "Transfer-Encoding") == 0 ||
	       strcasecmp(name, "Host") == 0;
}

// Check whether `name` is nominated as a hop-by-hop header in any Connection header of `req` (RFC 9110 Section 7.6.1).
static int is_connection_nominated(const hw_http_request *req, const char *name) {
	size_t nlen = strlen(name);
	for (int i = 0; i < req->header_count; i++) {
		if (strcasecmp(req->headers[i].name, "Connection") != 0) continue;
		const char *p = req->headers[i].value;
		while (*p) {
			while (*p == ' ' || *p == '\t' || *p == ',') p++;
			const char *start = p;
			while (*p && *p != ',') p++;
			const char *end = p;
			while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
			if ((size_t)(end - start) == nlen && strncasecmp(start, name, nlen) == 0) return 1;
		}
	}
	return 0;
}

static int has_override(const hw_proxy_header *set_headers, int count, const char *name) {
	for (int i = 0; i < count; i++) {
		if (strcasecmp(set_headers[i].name, name) == 0) return 1;
	}
	return 0;
}

static int buf_append(char *out, size_t cap, size_t *pos, const char *s, size_t n) {
	if (*pos >= cap || n >= cap - *pos) return -1;
	memcpy(out + *pos, s, n);
	*pos += n;
	out[*pos] = '\0';
	return 0;
}

static int buf_append_hdr(char *out, size_t cap, size_t *pos, const char *name, const char *val) {
	if (!str_safe_token(name) || !str_safe_line(val)) return -1;
	size_t nlen = strlen(name);
	size_t vlen = strlen(val);
	if (buf_append(out, cap, pos, name, nlen) != 0) return -1;
	if (buf_append(out, cap, pos, ": ", 2) != 0) return -1;
	if (buf_append(out, cap, pos, val, vlen) != 0) return -1;
	if (buf_append(out, cap, pos, "\r\n", 2) != 0) return -1;
	return 0;
}

static void extract_host_no_port(const char *host, char *dst, size_t cap) {
	if (!host || !*host) {
		dst[0] = '\0';
		return;
	}
	size_t len;
	if (host[0] == '[') {
		const char *rb = strchr(host, ']');
		len = rb ? (size_t)(rb - host + 1) : strlen(host);
	} else {
		const char *colon = strchr(host, ':');
		len = colon ? (size_t)(colon - host) : strlen(host);
	}
	if (len >= cap) len = cap - 1;
	memcpy(dst, host, len);
	dst[len] = '\0';
}

// Expand Nginx variables inside a proxy_set_header value.
static int expand_proxy_value(const char *tmpl, const hw_http_request *req, const char *client_ip, const char *scheme,
                              char *dst, size_t cap) {
	size_t pos = 0;
	dst[0] = '\0';
	const char *ip = (client_ip && *client_ip) ? client_ip : "";
	const char *sch = (scheme && *scheme) ? scheme : "http";
	const char *upg = hw_http_header_get(req, "Upgrade");
	if (!upg) upg = req->is_websocket ? "websocket" : "";
	const char *conn_upg = (req->is_websocket || (upg && *upg)) ? "upgrade" : "close";
	char host_no_port[256];
	extract_host_no_port(req->host, host_no_port, sizeof(host_no_port));

	for (const char *p = tmpl; *p;) {
		if (*p == '$' && p[1] == '{') {
			const char *vstart = p + 2;
			const char *vend = strchr(vstart, '}');
			if (vend && vend > vstart && (size_t)(vend - vstart) < 64) {
				char ename[64];
				size_t elen = (size_t)(vend - vstart);
				int valid = 1;
				for (size_t ei = 0; ei < elen; ei++) {
					unsigned char ec = (unsigned char)vstart[ei];
					if (!(isalnum(ec) || ec == '_')) valid = 0;
				}
				if (valid) {
					memcpy(ename, vstart, elen);
					ename[elen] = '\0';
					const char *ev = getenv(ename);
					if (ev && *ev) {
						if (buf_append(dst, cap, &pos, ev, strlen(ev)) != 0) return -1;
					}
					p = vend + 1;
					continue;
				}
			}
		}
		if (*p == '$') {
			const char *vstart = p + 1;
			const char *vend = vstart;
			while (*vend && (isalnum((unsigned char)*vend) || *vend == '_')) vend++;
			size_t vlen = (size_t)(vend - vstart);
			const char *rep = NULL;
			if ((vlen == 11 && strncmp(vstart, "remote_addr", 11) == 0) ||
			    (vlen == 25 && strncmp(vstart, "proxy_add_x_forwarded_for", 25) == 0)) {
				// Always use the verified client_ip rather than trusting client-supplied XFF.
				rep = ip;
			} else if (vlen == 4 && strncmp(vstart, "host", 4) == 0) {
				rep = host_no_port;
			} else if (vlen == 9 && strncmp(vstart, "http_host", 9) == 0) {
				rep = req->host;
			} else if (vlen == 6 && strncmp(vstart, "scheme", 6) == 0) {
				rep = sch;
			} else if (vlen == 11 && strncmp(vstart, "request_uri", 11) == 0) {
				rep = req->path;
			} else if (vlen == 12 && strncmp(vstart, "http_upgrade", 12) == 0) {
				rep = upg;
			} else if (vlen == 18 && strncmp(vstart, "connection_upgrade", 18) == 0) {
				rep = conn_upg;
			}
			if (rep) {
				if (buf_append(dst, cap, &pos, rep, strlen(rep)) != 0) return -1;
				p = vend;
				continue;
			}
		}
		if (buf_append(dst, cap, &pos, p, 1) != 0) return -1;
		p++;
	}
	return 0;
}

size_t hw_upstream_format_request(const hw_http_request *req, const char *upstream_path, const char *client_ip,
                                  const char *scheme, const hw_proxy_header *set_headers, int set_header_count,
                                  int keepalive, char *out, size_t cap) {
	if (!req || !out || cap == 0 || !req->method[0]) return 0;
	const char *path = (upstream_path && *upstream_path) ? upstream_path : req->path;
	if (!path || !*path || !str_safe_token(req->method) || (path[0] != '/' && strcmp(path, "*") != 0)) return 0;
	for (const char *pp = path; *pp; pp++) {
		unsigned char ch = (unsigned char)*pp;
		if (ch <= 0x20 || ch == 0x7f) return 0; // no spaces or control chars in request-target
	}
	if (client_ip && *client_ip && !str_safe_line(client_ip)) return 0;
	const char *sch = (scheme && *scheme) ? scheme : "http";
	if (!str_safe_line(sch)) return 0;

	size_t pos = 0;
	out[0] = '\0';

	// Request line: METHOD SP path SP HTTP/1.1 CRLF
	if (buf_append(out, cap, &pos, req->method, strlen(req->method)) != 0 || buf_append(out, cap, &pos, " ", 1) != 0 ||
	    buf_append(out, cap, &pos, path, strlen(path)) != 0 || buf_append(out, cap, &pos, " HTTP/1.1\r\n", 11) != 0) {
		return 0;
	}

	int need_conn_scan = 0;
	for (int i = 0; i < req->header_count; i++) {
		if (strcasecmp(req->headers[i].name, "Connection") == 0) {
			const char *cv = req->headers[i].value;
			if (strcasecmp(cv, "keep-alive") != 0 && strcasecmp(cv, "close") != 0) {
				need_conn_scan = 1;
				break;
			}
		}
	}

	int saw_host = 0;
	for (int i = 0; i < req->header_count; i++) {
		const hw_http_header *h = &req->headers[i];
		if (is_spoofable_or_hop_header(h->name)) continue;
		if (need_conn_scan && !is_protected_end_to_end(h->name) && is_connection_nominated(req, h->name)) continue;
		if (has_override(set_headers, set_header_count, h->name)) continue;
		if (strcasecmp(h->name, "Host") == 0) saw_host = 1;
		if (buf_append_hdr(out, cap, &pos, h->name, h->value) != 0) return 0;
	}

	if (!saw_host && req->host[0] && !has_override(set_headers, set_header_count, "Host")) {
		if (buf_append_hdr(out, cap, &pos, "Host", req->host) != 0) return 0;
	}

	// Stamp verified client IP headers unless explicitly overridden by proxy_set_header.
	if (client_ip && *client_ip) {
		if (!has_override(set_headers, set_header_count, "X-Real-IP")) {
			if (buf_append_hdr(out, cap, &pos, "X-Real-IP", client_ip) != 0) return 0;
		}
		if (!has_override(set_headers, set_header_count, "X-Forwarded-For")) {
			if (buf_append_hdr(out, cap, &pos, "X-Forwarded-For", client_ip) != 0) return 0;
		}
	}
	if (!has_override(set_headers, set_header_count, "X-Forwarded-Proto")) {
		if (buf_append_hdr(out, cap, &pos, "X-Forwarded-Proto", sch) != 0) return 0;
	}

	// Emit proxy_set_header overrides (empty expanded value suppresses the header).
	for (int i = 0; i < set_header_count; i++) {
		char expanded[1024];
		if (expand_proxy_value(set_headers[i].value, req, client_ip, sch, expanded, sizeof(expanded)) != 0) return 0;
		if (!expanded[0]) continue;
		if (buf_append_hdr(out, cap, &pos, set_headers[i].name, expanded) != 0) return 0;
	}

	// WebSocket Upgrade / Connection pass-through or HTTP/1.1 keep-alive / close.
	if (req->is_websocket) {
		if (!has_override(set_headers, set_header_count, "Upgrade")) {
			if (buf_append_hdr(out, cap, &pos, "Upgrade", "websocket") != 0) return 0;
		}
		if (!has_override(set_headers, set_header_count, "Connection")) {
			if (buf_append_hdr(out, cap, &pos, "Connection", "upgrade") != 0) return 0;
		}
	} else {
		if (!has_override(set_headers, set_header_count, "Connection")) {
			if (buf_append_hdr(out, cap, &pos, "Connection", keepalive ? "keep-alive" : "close") != 0) return 0;
		}
	}

	if (buf_append(out, cap, &pos, "\r\n", 2) != 0) return 0;
	return pos;
}
