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
static inline uint64_t hrw_ip_seed(const char *client_ip) {
	const char *ip = (client_ip && *client_ip) ? client_ip : "0.0.0.0";
	uint64_t base = 14695981039346656037ULL;
	base = fnv1a_update(base, ip, strlen(ip));
	return fnv1a_update(base, "|", 1);
}

static uint64_t hrw_score(uint64_t ip_seed, const hw_upstream_backend *b) {
	uint64_t base = ip_seed;
	for (const char *p = b->host; *p; p++) {
		base ^= (uint64_t)(unsigned char)*p;
		base *= 1099511628211ULL;
	}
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
		uint64_t ip_seed = hrw_ip_seed(client_ip);
		int best_idx = cand[0];
		uint64_t best_score = hrw_score(ip_seed, &pool->backends[best_idx]);
		for (int k = 1; k < ncand; k++) {
			int idx = cand[k];
			uint64_t s = hrw_score(ip_seed, &pool->backends[idx]);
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
	int n = pool->backend_count;
	if (n == 1) {
		hw_upstream_backend *b = &pool->backends[0];
		if (!b->backup && atomic_load_explicit(&b->healthy, memory_order_relaxed)) return b;
	}
	// Fast path: if all primary backends are healthy, avoid hw_now_ms() and cand[] copying.
	if (pool->lb_mode == HW_LB_RR || pool->lb_mode == HW_LB_IP_HASH) {
		uint64_t total_w = 0;
		int all_primary_ok = 1;
		for (int i = 0; i < n; i++) {
			const hw_upstream_backend *b = &pool->backends[i];
			if (b->backup || (b->max_fails != 0 && !atomic_load_explicit(&b->healthy, memory_order_acquire))) {
				all_primary_ok = 0;
				break;
			}
			total_w += (uint64_t)(b->weight > 0 ? b->weight : 1);
		}
		if (HW_LIKELY(all_primary_ok && total_w > 0)) {
			if (pool->lb_mode == HW_LB_RR) {
				uint64_t slot = atomic_fetch_add_explicit(&pool->rr_cursor, 1, memory_order_relaxed) % total_w;
				for (int i = 0; i < n; i++) {
					hw_upstream_backend *b = &pool->backends[i];
					uint64_t w = (uint64_t)(b->weight > 0 ? b->weight : 1);
					if (slot < w) return b;
					slot -= w;
				}
				return &pool->backends[0];
			}
			uint64_t ip_seed = hrw_ip_seed(client_ip);
			int best_idx = 0;
			uint64_t best_score = hrw_score(ip_seed, &pool->backends[0]);
			for (int i = 1; i < n; i++) {
				uint64_t s = hrw_score(ip_seed, &pool->backends[i]);
				if (s > best_score) {
					best_score = s;
					best_idx = i;
				}
			}
			return &pool->backends[best_idx];
		}
	}
	uint64_t now = hw_now_ms();
	hw_upstream_backend *b = pick_from_tier(pool, client_ip, 0, now);
	if (b) return b;
	return pick_from_tier(pool, client_ip, 1, now);
}

// ---- Per-worker idle keepalive fd pool --------------------------------------------------------

static inline int sockaddr_equal(const struct sockaddr *a, socklen_t alen, const struct sockaddr *b, socklen_t blen) {
	if (!a || !b || a->sa_family != b->sa_family) return 0;
	if (a->sa_family == AF_INET) {
		if (alen < (socklen_t)sizeof(struct sockaddr_in) || blen < (socklen_t)sizeof(struct sockaddr_in)) return 0;
		const struct sockaddr_in *sa = (const struct sockaddr_in *)a;
		const struct sockaddr_in *sb = (const struct sockaddr_in *)b;
		return sa->sin_port == sb->sin_port && sa->sin_addr.s_addr == sb->sin_addr.s_addr;
	}
	if (a->sa_family == AF_INET6) {
		if (alen < (socklen_t)sizeof(struct sockaddr_in6) || blen < (socklen_t)sizeof(struct sockaddr_in6)) return 0;
		const struct sockaddr_in6 *sa = (const struct sockaddr_in6 *)a;
		const struct sockaddr_in6 *sb = (const struct sockaddr_in6 *)b;
		uint64_t a0, a1, b0, b1;
		memcpy(&a0, &sa->sin6_addr, 8);
		memcpy(&a1, sa->sin6_addr.s6_addr + 8, 8);
		memcpy(&b0, &sb->sin6_addr, 8);
		memcpy(&b1, sb->sin6_addr.s6_addr + 8, 8);
		return sa->sin6_port == sb->sin6_port && a0 == b0 && a1 == b1 && sa->sin6_scope_id == sb->sin6_scope_id;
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
		ka_remove_at(kp, i);
		// Always probe socket liveness before handing out a parked keepalive fd.
		if (fd_is_idle_alive(fd)) return fd;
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

// 1 for bytes allowed in an HTTP header value / request-line field (not CR, LF, CTL, DEL).
static const uint8_t UP_SAFE_LINE[256] = {
    [0x20] = 1, [0x21] = 1, [0x22] = 1, [0x23] = 1, [0x24] = 1, [0x25] = 1, [0x26] = 1, [0x27] = 1, [0x28] = 1,
    [0x29] = 1, [0x2a] = 1, [0x2b] = 1, [0x2c] = 1, [0x2d] = 1, [0x2e] = 1, [0x2f] = 1, [0x30] = 1, [0x31] = 1,
    [0x32] = 1, [0x33] = 1, [0x34] = 1, [0x35] = 1, [0x36] = 1, [0x37] = 1, [0x38] = 1, [0x39] = 1, [0x3a] = 1,
    [0x3b] = 1, [0x3c] = 1, [0x3d] = 1, [0x3e] = 1, [0x3f] = 1, [0x40] = 1, [0x41] = 1, [0x42] = 1, [0x43] = 1,
    [0x44] = 1, [0x45] = 1, [0x46] = 1, [0x47] = 1, [0x48] = 1, [0x49] = 1, [0x4a] = 1, [0x4b] = 1, [0x4c] = 1,
    [0x4d] = 1, [0x4e] = 1, [0x4f] = 1, [0x50] = 1, [0x51] = 1, [0x52] = 1, [0x53] = 1, [0x54] = 1, [0x55] = 1,
    [0x56] = 1, [0x57] = 1, [0x58] = 1, [0x59] = 1, [0x5a] = 1, [0x5b] = 1, [0x5c] = 1, [0x5d] = 1, [0x5e] = 1,
    [0x5f] = 1, [0x60] = 1, [0x61] = 1, [0x62] = 1, [0x63] = 1, [0x64] = 1, [0x65] = 1, [0x66] = 1, [0x67] = 1,
    [0x68] = 1, [0x69] = 1, [0x6a] = 1, [0x6b] = 1, [0x6c] = 1, [0x6d] = 1, [0x6e] = 1, [0x6f] = 1, [0x70] = 1,
    [0x71] = 1, [0x72] = 1, [0x73] = 1, [0x74] = 1, [0x75] = 1, [0x76] = 1, [0x77] = 1, [0x78] = 1, [0x79] = 1,
    [0x7a] = 1, [0x7b] = 1, [0x7c] = 1, [0x7d] = 1, [0x7e] = 1, [0x80] = 1, [0x81] = 1, [0x82] = 1, [0x83] = 1,
    [0x84] = 1, [0x85] = 1, [0x86] = 1, [0x87] = 1, [0x88] = 1, [0x89] = 1, [0x8a] = 1, [0x8b] = 1, [0x8c] = 1,
    [0x8d] = 1, [0x8e] = 1, [0x8f] = 1, [0x90] = 1, [0x91] = 1, [0x92] = 1, [0x93] = 1, [0x94] = 1, [0x95] = 1,
    [0x96] = 1, [0x97] = 1, [0x98] = 1, [0x99] = 1, [0x9a] = 1, [0x9b] = 1, [0x9c] = 1, [0x9d] = 1, [0x9e] = 1,
    [0x9f] = 1, [0xa0] = 1, [0xa1] = 1, [0xa2] = 1, [0xa3] = 1, [0xa4] = 1, [0xa5] = 1, [0xa6] = 1, [0xa7] = 1,
    [0xa8] = 1, [0xa9] = 1, [0xaa] = 1, [0xab] = 1, [0xac] = 1, [0xad] = 1, [0xae] = 1, [0xaf] = 1, [0xb0] = 1,
    [0xb1] = 1, [0xb2] = 1, [0xb3] = 1, [0xb4] = 1, [0xb5] = 1, [0xb6] = 1, [0xb7] = 1, [0xb8] = 1, [0xb9] = 1,
    [0xba] = 1, [0xbb] = 1, [0xbc] = 1, [0xbd] = 1, [0xbe] = 1, [0xbf] = 1, [0xc0] = 1, [0xc1] = 1, [0xc2] = 1,
    [0xc3] = 1, [0xc4] = 1, [0xc5] = 1, [0xc6] = 1, [0xc7] = 1, [0xc8] = 1, [0xc9] = 1, [0xca] = 1, [0xcb] = 1,
    [0xcc] = 1, [0xcd] = 1, [0xce] = 1, [0xcf] = 1, [0xd0] = 1, [0xd1] = 1, [0xd2] = 1, [0xd3] = 1, [0xd4] = 1,
    [0xd5] = 1, [0xd6] = 1, [0xd7] = 1, [0xd8] = 1, [0xd9] = 1, [0xda] = 1, [0xdb] = 1, [0xdc] = 1, [0xdd] = 1,
    [0xde] = 1, [0xdf] = 1, [0xe0] = 1, [0xe1] = 1, [0xe2] = 1, [0xe3] = 1, [0xe4] = 1, [0xe5] = 1, [0xe6] = 1,
    [0xe7] = 1, [0xe8] = 1, [0xe9] = 1, [0xea] = 1, [0xeb] = 1, [0xec] = 1, [0xed] = 1, [0xee] = 1, [0xef] = 1,
    [0xf0] = 1, [0xf1] = 1, [0xf2] = 1, [0xf3] = 1, [0xf4] = 1, [0xf5] = 1, [0xf6] = 1, [0xf7] = 1, [0xf8] = 1,
    [0xf9] = 1, [0xfa] = 1, [0xfb] = 1, [0xfc] = 1, [0xfd] = 1, [0xfe] = 1, [0xff] = 1,
};

// 1 for bytes allowed in an HTTP header name / method token (0x21..0x7e excluding ':').
static const uint8_t UP_SAFE_TOKEN[256] = {
    [0x21] = 1, [0x22] = 1, [0x23] = 1, [0x24] = 1, [0x25] = 1, [0x26] = 1, [0x27] = 1, [0x28] = 1, [0x29] = 1,
    [0x2a] = 1, [0x2b] = 1, [0x2c] = 1, [0x2d] = 1, [0x2e] = 1, [0x2f] = 1, [0x30] = 1, [0x31] = 1, [0x32] = 1,
    [0x33] = 1, [0x34] = 1, [0x35] = 1, [0x36] = 1, [0x37] = 1, [0x38] = 1, [0x39] = 1, [0x3b] = 1, [0x3c] = 1,
    [0x3d] = 1, [0x3e] = 1, [0x3f] = 1, [0x40] = 1, [0x41] = 1, [0x42] = 1, [0x43] = 1, [0x44] = 1, [0x45] = 1,
    [0x46] = 1, [0x47] = 1, [0x48] = 1, [0x49] = 1, [0x4a] = 1, [0x4b] = 1, [0x4c] = 1, [0x4d] = 1, [0x4e] = 1,
    [0x4f] = 1, [0x50] = 1, [0x51] = 1, [0x52] = 1, [0x53] = 1, [0x54] = 1, [0x55] = 1, [0x56] = 1, [0x57] = 1,
    [0x58] = 1, [0x59] = 1, [0x5a] = 1, [0x5b] = 1, [0x5c] = 1, [0x5d] = 1, [0x5e] = 1, [0x5f] = 1, [0x60] = 1,
    [0x61] = 1, [0x62] = 1, [0x63] = 1, [0x64] = 1, [0x65] = 1, [0x66] = 1, [0x67] = 1, [0x68] = 1, [0x69] = 1,
    [0x6a] = 1, [0x6b] = 1, [0x6c] = 1, [0x6d] = 1, [0x6e] = 1, [0x6f] = 1, [0x70] = 1, [0x71] = 1, [0x72] = 1,
    [0x73] = 1, [0x74] = 1, [0x75] = 1, [0x76] = 1, [0x77] = 1, [0x78] = 1, [0x79] = 1, [0x7a] = 1, [0x7b] = 1,
    [0x7c] = 1, [0x7d] = 1, [0x7e] = 1,
};

static inline int ascii_ieq_n(const char *a, const char *b, size_t n) {
	return strncasecmp(a, b, n) == 0;
}

static inline int is_spoofable_or_hop_header(const char *name, size_t nlen) {
	if (nlen < 2 || nlen > 19) return 0;
	switch ((unsigned char)name[0] | 0x20) {
	case 'c':
		return (nlen == 10 && ascii_ieq_n(name, "connection", 10)) ||
		       (nlen == 16 && ascii_ieq_n(name, "cf-connecting-ip", 16));
	case 'f':
		return nlen == 9 && ascii_ieq_n(name, "forwarded", 9);
	case 'k':
		return nlen == 10 && ascii_ieq_n(name, "keep-alive", 10);
	case 'p':
		return (nlen == 16 && ascii_ieq_n(name, "proxy-connection", 16)) ||
		       (nlen == 18 && ascii_ieq_n(name, "proxy-authenticate", 18)) ||
		       (nlen == 19 && ascii_ieq_n(name, "proxy-authorization", 19));
	case 't':
		return (nlen == 2 && ascii_ieq_n(name, "te", 2)) || (nlen == 7 && ascii_ieq_n(name, "trailer", 7)) ||
		       (nlen == 14 && ascii_ieq_n(name, "true-client-ip", 14));
	case 'u':
		return nlen == 7 && ascii_ieq_n(name, "upgrade", 7);
	case 'x':
		if (nlen == 9) return ascii_ieq_n(name, "x-real-ip", 9);
		if (nlen == 12) return ascii_ieq_n(name, "x-byod-token", 12);
		if (nlen == 15) return ascii_ieq_n(name, "x-forwarded-for", 15);
		if (nlen == 16) return ascii_ieq_n(name, "x-forwarded-host", 16);
		if (nlen == 17) return ascii_ieq_n(name, "x-forwarded-proto", 17);
		return 0;
	default:
		return 0;
	}
}

static inline int is_protected_end_to_end(const char *name, size_t nlen) {
	if (nlen == 4) return ascii_ieq_n(name, "host", 4);
	if (nlen == 14) return ascii_ieq_n(name, "content-length", 14);
	if (nlen == 17) return ascii_ieq_n(name, "transfer-encoding", 17);
	return 0;
}

// Check whether `name` is nominated as a hop-by-hop header in any Connection header of `req` (RFC 9110 Section 7.6.1).
static int is_connection_nominated(const hw_http_request *req, const char *name, size_t nlen) {
	unsigned char n0 = nlen ? ((unsigned char)name[0] | 0x20u) : 0u;
	for (int i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		if (((unsigned char)hn[0] | 0x20u) != 'c' || strcasecmp(hn, "Connection") != 0) continue;
		const char *p = req->headers[i].value;
		while (*p) {
			while (*p == ' ' || *p == '\t' || *p == ',') p++;
			const char *start = p;
			while (*p && *p != ',') p++;
			const char *end = p;
			while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
			if ((size_t)(end - start) == nlen && (nlen == 0 || ((unsigned char)start[0] | 0x20u) == n0) &&
			    strncasecmp(start, name, nlen) == 0) {
				return 1;
			}
		}
	}
	return 0;
}

enum {
	OVR_HOST = 1u << 0,
	OVR_X_REAL_IP = 1u << 1,
	OVR_XFF = 1u << 2,
	OVR_XFP = 1u << 3,
	OVR_UPGRADE = 1u << 4,
	OVR_CONNECTION = 1u << 5,
};

static inline uint32_t known_header_bit(const char *name, size_t nlen) {
	switch (nlen) {
	case 4:
		return ascii_ieq_n(name, "host", 4) ? OVR_HOST : 0u;
	case 7:
		return ascii_ieq_n(name, "upgrade", 7) ? OVR_UPGRADE : 0u;
	case 9:
		return ascii_ieq_n(name, "x-real-ip", 9) ? OVR_X_REAL_IP : 0u;
	case 10:
		return ascii_ieq_n(name, "connection", 10) ? OVR_CONNECTION : 0u;
	case 15:
		return ascii_ieq_n(name, "x-forwarded-for", 15) ? OVR_XFF : 0u;
	case 17:
		return ascii_ieq_n(name, "x-forwarded-proto", 17) ? OVR_XFP : 0u;
	default:
		return 0u;
	}
}

static inline int has_override_fast(const hw_proxy_header *set_headers, const size_t *set_lens, int count,
                                    uint32_t set_len_mask, const char *name, size_t nlen) {
	if (count == 0) return 0;
	if (nlen < 32 && !(set_len_mask & (1u << nlen))) return 0;
	unsigned char n0 = nlen ? ((unsigned char)name[0] | 0x20u) : 0u;
	for (int i = 0; i < count; i++) {
		size_t slen = set_lens ? set_lens[i] : strlen(set_headers[i].name);
		if (slen == nlen && (nlen == 0 || ((unsigned char)set_headers[i].name[0] | 0x20u) == n0) &&
		    strncasecmp(set_headers[i].name, name, nlen) == 0) {
			return 1;
		}
	}
	return 0;
}

static inline int buf_append_raw(char *out, size_t cap, size_t *pos, const char *s, size_t n) {
	if (HW_UNLIKELY(*pos >= cap || n >= cap - *pos)) return -1;
	memcpy(out + *pos, s, n);
	*pos += n;
	return 0;
}

// Single-pass validate-and-copy for HTTP token (method / header name).
static inline int buf_append_token(char *out, size_t cap, size_t *pos, const char *s) {
	size_t p = *pos;
	if (HW_UNLIKELY(p >= cap)) return -1;
	size_t avail = cap - p - 1;
	size_t i = 0;
	for (;;) {
		unsigned char c = (unsigned char)s[i];
		if (c == '\0') break;
		if (HW_UNLIKELY(!UP_SAFE_TOKEN[c] || i >= avail)) return -1;
		out[p + i] = (char)c;
		i++;
	}
	if (HW_UNLIKELY(i == 0)) return -1;
	*pos = p + i;
	return 0;
}

// Single-pass validate-and-copy for HTTP line value (header value / client_ip / scheme).
// Fast-paths 8-byte pure printable ASCII (0x20..0x7e) chunks with SWAR.
static inline int buf_append_line(char *out, size_t cap, size_t *pos, const char *s) {
	size_t p = *pos;
	if (HW_UNLIKELY(p >= cap)) return -1;
	size_t avail = cap - p - 1;
	size_t vlen = strlen(s);
	if (HW_UNLIKELY(vlen > avail)) return -1;
	size_t i = 0;
	while (i + 8u <= vlen) {
		uint64_t w;
		memcpy(&w, s + i, 8);
		uint64_t bad = (w | (w - 0x2020202020202020ULL) | (w + 0x0101010101010101ULL)) & 0x8080808080808080ULL;
		if (HW_UNLIKELY(bad != 0)) {
			// Either >= 0x80 (allowed) or control/DEL (rejected): verify byte-by-byte.
			for (size_t j = 0; j < 8u; j++) {
				unsigned char c = (unsigned char)s[i + j];
				if (HW_UNLIKELY(!UP_SAFE_LINE[c])) return -1;
				out[p + i + j] = (char)c;
			}
		} else {
			memcpy(out + p + i, &w, 8);
		}
		i += 8u;
	}
	for (; i < vlen; i++) {
		unsigned char c = (unsigned char)s[i];
		if (HW_UNLIKELY(!UP_SAFE_LINE[c])) return -1;
		out[p + i] = (char)c;
	}
	*pos = p + vlen;
	return 0;
}

// Single-pass validate-and-copy for a known-safe literal prefix + validated value + "\r\n".
static inline int buf_append_hdr_known(char *out, size_t cap, size_t *pos, const char *prefix, size_t plen,
                                       const char *val) {
	if (HW_UNLIKELY(buf_append_raw(out, cap, pos, prefix, plen) != 0)) return -1;
	if (HW_UNLIKELY(buf_append_line(out, cap, pos, val) != 0)) return -1;
	if (HW_UNLIKELY(*pos + 2u >= cap)) return -1;
	out[(*pos)++] = '\r';
	out[(*pos)++] = '\n';
	return 0;
}

static inline int buf_append_hdr(char *out, size_t cap, size_t *pos, const char *name, size_t nlen, const char *val) {
	if (HW_UNLIKELY(nlen == 0 || *pos >= cap || nlen + 4u >= cap - *pos)) return -1;
	size_t p = *pos;
	for (size_t i = 0; i < nlen; i++) {
		unsigned char c = (unsigned char)name[i];
		if (HW_UNLIKELY(!UP_SAFE_TOKEN[c])) return -1;
		out[p + i] = (char)c;
	}
	p += nlen;
	out[p++] = ':';
	out[p++] = ' ';
	*pos = p;
	if (HW_UNLIKELY(buf_append_line(out, cap, pos, val) != 0)) return -1;
	if (HW_UNLIKELY(*pos + 2u >= cap)) return -1;
	out[(*pos)++] = '\r';
	out[(*pos)++] = '\n';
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
                              const char *host_no_port, const char *upg, const char *conn_upg, char *dst, size_t cap) {
	size_t pos = 0;
	const char *ip = (client_ip && *client_ip) ? client_ip : "";
	const char *sch = (scheme && *scheme) ? scheme : "http";

	const char *p = tmpl;
	while (*p) {
		const char *dollar = strchr(p, '$');
		if (!dollar) {
			size_t tail = strlen(p);
			if (buf_append_raw(dst, cap, &pos, p, tail) != 0) return -1;
			break;
		}
		if (dollar > p) {
			if (buf_append_raw(dst, cap, &pos, p, (size_t)(dollar - p)) != 0) return -1;
		}
		p = dollar;
		if (p[1] == '{') {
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
						if (buf_append_raw(dst, cap, &pos, ev, strlen(ev)) != 0) return -1;
					}
					p = vend + 1;
					continue;
				}
			}
		}
		const char *vstart = p + 1;
		const char *vend = vstart;
		while (*vend && (isalnum((unsigned char)*vend) || *vend == '_')) vend++;
		size_t vlen = (size_t)(vend - vstart);
		const char *rep = NULL;
		switch (vlen) {
		case 4:
			if (memcmp(vstart, "host", 4) == 0) rep = host_no_port;
			break;
		case 6:
			if (memcmp(vstart, "scheme", 6) == 0) rep = sch;
			break;
		case 9:
			if (memcmp(vstart, "http_host", 9) == 0) rep = req->host;
			break;
		case 11:
			if (memcmp(vstart, "remote_addr", 11) == 0) {
				rep = ip;
			} else if (memcmp(vstart, "request_uri", 11) == 0) {
				rep = req->path;
			}
			break;
		case 12:
			if (memcmp(vstart, "http_upgrade", 12) == 0) rep = upg;
			break;
		case 18:
			if (memcmp(vstart, "connection_upgrade", 18) == 0) rep = conn_upg;
			break;
		case 25:
			// Always use the verified client_ip rather than trusting client-supplied XFF.
			if (memcmp(vstart, "proxy_add_x_forwarded_for", 25) == 0) rep = ip;
			break;
		default:
			break;
		}
		if (rep) {
			if (buf_append_raw(dst, cap, &pos, rep, strlen(rep)) != 0) return -1;
			p = vend;
			continue;
		}
		if (buf_append_raw(dst, cap, &pos, p, 1) != 0) return -1;
		p++;
	}
	dst[pos] = '\0';
	return 0;
}

size_t hw_upstream_format_request(const hw_http_request *req, const char *upstream_path, const char *client_ip,
                                  const char *scheme, const hw_proxy_header *set_headers, int set_header_count,
                                  int keepalive, char *out, size_t cap) {
	if (HW_UNLIKELY(!req || !out || cap == 0 || !req->method[0])) return 0;
	out[0] = '\0';
	const char *path = (upstream_path && *upstream_path) ? upstream_path : req->path;
	if (HW_UNLIKELY(!path || !*path || (path[0] != '/' && strcmp(path, "*") != 0))) return 0;
	const char *sch = (scheme && *scheme) ? scheme : "http";

	size_t pos = 0;

	// Request line: METHOD SP path SP HTTP/1.1 CRLF (single-pass validate + copy).
	if (HW_UNLIKELY(buf_append_token(out, cap, &pos, req->method) != 0)) return 0;
	if (HW_UNLIKELY(buf_append_raw(out, cap, &pos, " ", 1) != 0)) return 0;
	{
		size_t avail = cap - pos - 1;
		size_t i = 0;
		for (;;) {
			unsigned char ch = (unsigned char)path[i];
			if (ch == '\0') break;
			if (HW_UNLIKELY(ch <= 0x20 || ch == 0x7f || i >= avail)) return 0;
			out[pos + i] = (char)ch;
			i++;
		}
		pos += i;
	}
	if (HW_UNLIKELY(buf_append_raw(out, cap, &pos, " HTTP/1.1\r\n", 11) != 0)) return 0;

	// Validate client_ip / scheme once.
	if (client_ip && *client_ip) {
		for (const char *p = client_ip; *p; p++) {
			if (HW_UNLIKELY(!UP_SAFE_LINE[(unsigned char)*p])) return 0;
		}
	}
	for (const char *p = sch; *p; p++) {
		if (HW_UNLIKELY(!UP_SAFE_LINE[(unsigned char)*p])) return 0;
	}

	// Precompute override bitmask and header-name lengths once so inner loops skip strcasecmp.
	uint32_t ovr_mask = 0;
	uint32_t set_len_mask = 0;
	size_t set_lens_buf[HW_UPSTREAM_MAX_HEADERS];
	size_t *set_lens = (set_header_count <= HW_UPSTREAM_MAX_HEADERS) ? set_lens_buf : NULL;
	int need_var_expand = 0;
	for (int i = 0; i < set_header_count; i++) {
		size_t slen = strlen(set_headers[i].name);
		if (set_lens) set_lens[i] = slen;
		if (slen < 32) set_len_mask |= (1u << slen);
		ovr_mask |= known_header_bit(set_headers[i].name, slen);
		if (!need_var_expand && strchr(set_headers[i].value, '$') != NULL) need_var_expand = 1;
	}

	int need_conn_scan = 0;
	for (int i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		if ((hn[0] | 0x20) == 'c' && (hn[1] | 0x20) == 'o' && (hn[2] | 0x20) == 'n' &&
		    strcasecmp(hn, "Connection") == 0) {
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
		size_t nlen = strlen(h->name);
		if (is_spoofable_or_hop_header(h->name, nlen)) continue;
		if (HW_UNLIKELY(need_conn_scan && !is_protected_end_to_end(h->name, nlen) &&
		                is_connection_nominated(req, h->name, nlen))) {
			continue;
		}
		if (set_header_count > 0 && has_override_fast(set_headers, set_lens, set_header_count, set_len_mask, h->name, nlen)) {
			continue;
		}
		if (nlen == 4 && ascii_ieq_n(h->name, "host", 4)) saw_host = 1;
		if (HW_UNLIKELY(buf_append_hdr(out, cap, &pos, h->name, nlen, h->value) != 0)) return 0;
	}

	if (!saw_host && req->host[0] && !(ovr_mask & OVR_HOST)) {
		if (HW_UNLIKELY(buf_append_hdr_known(out, cap, &pos, "Host: ", 6, req->host) != 0)) return 0;
	}

	// Stamp verified client IP headers unless explicitly overridden by proxy_set_header.
	if (client_ip && *client_ip) {
		if (!(ovr_mask & OVR_X_REAL_IP)) {
			if (HW_UNLIKELY(buf_append_hdr_known(out, cap, &pos, "X-Real-IP: ", 11, client_ip) != 0)) return 0;
		}
		if (!(ovr_mask & OVR_XFF)) {
			if (HW_UNLIKELY(buf_append_hdr_known(out, cap, &pos, "X-Forwarded-For: ", 17, client_ip) != 0)) return 0;
		}
	}
	if (!(ovr_mask & OVR_XFP)) {
		if (HW_UNLIKELY(buf_append_hdr_known(out, cap, &pos, "X-Forwarded-Proto: ", 19, sch) != 0)) return 0;
	}

	// Emit proxy_set_header overrides (empty expanded value suppresses the header).
	if (set_header_count > 0) {
		char host_no_port[256];
		const char *upg = "";
		const char *conn_upg = "close";
		if (need_var_expand) {
			extract_host_no_port(req->host, host_no_port, sizeof(host_no_port));
			upg = hw_http_header_get(req, "Upgrade");
			if (!upg) upg = req->is_websocket ? "websocket" : "";
			conn_upg = (req->is_websocket || (upg && *upg)) ? "upgrade" : "close";
		} else {
			host_no_port[0] = '\0';
		}
		for (int i = 0; i < set_header_count; i++) {
			size_t slen = set_lens ? set_lens[i] : strlen(set_headers[i].name);
			if (need_var_expand && strchr(set_headers[i].value, '$') != NULL) {
				char expanded[1024];
				if (expand_proxy_value(set_headers[i].value, req, client_ip, sch, host_no_port, upg, conn_upg, expanded,
				                       sizeof(expanded)) != 0) {
					return 0;
				}
				if (!expanded[0]) continue;
				if (HW_UNLIKELY(buf_append_hdr(out, cap, &pos, set_headers[i].name, slen, expanded) != 0)) return 0;
			} else {
				if (!set_headers[i].value[0]) continue;
				if (HW_UNLIKELY(buf_append_hdr(out, cap, &pos, set_headers[i].name, slen, set_headers[i].value) != 0)) {
					return 0;
				}
			}
		}
	}

	// WebSocket Upgrade / Connection pass-through or HTTP/1.1 keep-alive / close.
	if (req->is_websocket) {
		if (!(ovr_mask & OVR_UPGRADE)) {
			if (HW_UNLIKELY(buf_append_raw(out, cap, &pos, "Upgrade: websocket\r\n", 20) != 0)) return 0;
		}
		if (!(ovr_mask & OVR_CONNECTION)) {
			if (HW_UNLIKELY(buf_append_raw(out, cap, &pos, "Connection: upgrade\r\n", 21) != 0)) return 0;
		}
	} else {
		if (!(ovr_mask & OVR_CONNECTION)) {
			if (keepalive) {
				if (HW_UNLIKELY(buf_append_raw(out, cap, &pos, "Connection: keep-alive\r\n", 24) != 0)) return 0;
			} else {
				if (HW_UNLIKELY(buf_append_raw(out, cap, &pos, "Connection: close\r\n", 19) != 0)) return 0;
			}
		}
	}

	if (HW_UNLIKELY(buf_append_raw(out, cap, &pos, "\r\n", 2) != 0)) return 0;
	out[pos] = '\0';
	return pos;
}
