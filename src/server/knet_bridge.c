/*
 * server/knet_bridge.h implementation: KrunkNative KNET_CONNECT_RESPONSE verified client IP
 * injection, loopback port-range allowlist, and same-address-space local UDP dispatch.
 */
#include "knet_bridge.h"

#include "holywisp/sys.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/uio.h>

int hw_knet_rewrite_connect(const uint8_t *in, size_t in_len, const char *client_ip, uint8_t *out, size_t out_cap,
                            size_t *out_len) {
	if (!in || in_len < HW_KNET_CONNECT_BASE_LEN || in[0] != HW_KNET_CONNECT_RESPONSE) return 0;

	if (!client_ip || !out || !out_len) return -1;

	size_t ip_len = strlen(client_ip);
	if (ip_len == 0 || ip_len > HW_KNET_FORWARDED_MAX) return -1;

	size_t needed = HW_KNET_CONNECT_BASE_LEN + 1 + ip_len;
	if (out_cap < needed) return -1;

	// Preserve [type=0x03][salt 4B][cookie 8B] and replace any client-supplied forwarded IP.
	if (out != in) memmove(out, in, HW_KNET_CONNECT_BASE_LEN);
	out[HW_KNET_CONNECT_BASE_LEN] = (uint8_t)ip_len;
	// NOLINTNEXTLINE(bugprone-not-null-terminated-result) -- length-prefixed wire field, not NUL-terminated
	memcpy(out + HW_KNET_CONNECT_BASE_LEN + 1, client_ip, ip_len);
	*out_len = needed;
	return 1;
}

static int parse_u16_strict(const char *s, size_t n, uint16_t *out) {
	if (n == 0 || n > 5) return -1;
	unsigned long val = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] < '0' || s[i] > '9') return -1;
		val = val * 10 + (unsigned long)(s[i] - '0');
		if (val > 65535) return -1;
	}
	if (val == 0) return -1;
	*out = (uint16_t)val;
	return 0;
}

int hw_knet_parse_port_range(const char *spec, hw_knet_port_range *out) {
	if (!spec || !*spec || !out) return -1;
	const char *dash = strchr(spec, '-');
	uint16_t lo = 0;
	uint16_t hi = 0;
	if (!dash) {
		if (parse_u16_strict(spec, strlen(spec), &lo) != 0) return -1;
		hi = lo;
	} else {
		size_t left_len = (size_t)(dash - spec);
		const char *right = dash + 1;
		if (parse_u16_strict(spec, left_len, &lo) != 0) return -1;
		if (parse_u16_strict(right, strlen(right), &hi) != 0) return -1;
		if (lo > hi) return -1;
	}
	out->lo = lo;
	out->hi = hi;
	return 0;
}

int hw_knet_port_allowed(uint16_t port, const hw_knet_port_range *ranges, size_t count) {
	if (!ranges || count == 0 || port == 0) return 0;
	for (size_t i = 0; i < count; i++) {
		if (port >= ranges[i].lo && port <= ranges[i].hi) return 1;
	}
	return 0;
}

void hw_knet_bridge_init(hw_knet_bridge *b) {
	memset(b, 0, sizeof(*b));
	pthread_mutex_init(&b->mu, NULL);
}

void hw_knet_bridge_free(hw_knet_bridge *b) {
	if (!b) return;
	pthread_mutex_destroy(&b->mu);
	memset(b, 0, sizeof(*b));
}

int hw_knet_bridge_allow_range(hw_knet_bridge *b, uint16_t lo, uint16_t hi) {
	if (!b || lo == 0 || lo > hi) return -1;
	pthread_mutex_lock(&b->mu);
	if (b->range_count >= HW_KNET_MAX_PORT_RANGES) {
		pthread_mutex_unlock(&b->mu);
		return -1;
	}
	b->ranges[b->range_count].lo = lo;
	b->ranges[b->range_count].hi = hi;
	b->range_count++;
	pthread_mutex_unlock(&b->mu);
	return 0;
}

int hw_knet_bridge_port_allowed(hw_knet_bridge *b, uint16_t port) {
	if (!b) return 0;
	pthread_mutex_lock(&b->mu);
	int ok = hw_knet_port_allowed(port, b->ranges, b->range_count);
	pthread_mutex_unlock(&b->mu);
	return ok;
}

static int knet_valid_route(uint8_t route) {
	return route == HW_GAME_ROUTE_KNET || route == HW_GAME_ROUTE_RCC;
}

static hw_knet_bridge g_knet_global;
static _Atomic size_t g_knet_global_handler_count = 0;

int hw_knet_bridge_register_route(hw_knet_bridge *b, uint8_t route, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn,
                                  void *ud) {
	if (!b || !fn || lo == 0 || lo > hi) return -1;
	if (route != 0 && !knet_valid_route(route)) return -1;
	pthread_mutex_lock(&b->mu);
	if (b->handler_count >= HW_KNET_MAX_HANDLERS) {
		pthread_mutex_unlock(&b->mu);
		return -1;
	}
	b->handlers[b->handler_count].lo = lo;
	b->handlers[b->handler_count].hi = hi;
	b->handlers[b->handler_count].route = route;
	b->handlers[b->handler_count].fn = fn;
	b->handlers[b->handler_count].ud = ud;
	b->handler_count++;
	if (b == &g_knet_global) {
		atomic_store_explicit(&g_knet_global_handler_count, b->handler_count, memory_order_release);
	}
	pthread_mutex_unlock(&b->mu);
	return 0;
}

int hw_knet_bridge_register(hw_knet_bridge *b, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn, void *ud) {
	return hw_knet_bridge_register_route(b, 0, lo, hi, fn, ud);
}

int hw_knet_bridge_unregister(hw_knet_bridge *b, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn) {
	if (!b || !fn) return 0;
	pthread_mutex_lock(&b->mu);
	for (size_t i = 0; i < b->handler_count; i++) {
		if (b->handlers[i].lo == lo && b->handlers[i].hi == hi && b->handlers[i].fn == fn) {
			size_t tail = b->handler_count - i - 1;
			if (tail > 0) memmove(&b->handlers[i], &b->handlers[i + 1], tail * sizeof(b->handlers[0]));
			b->handler_count--;
			if (b == &g_knet_global) {
				atomic_store_explicit(&g_knet_global_handler_count, b->handler_count, memory_order_release);
			}
			pthread_mutex_unlock(&b->mu);
			return 1;
		}
	}
	pthread_mutex_unlock(&b->mu);
	return 0;
}

// ---- 64-shard cache-line-aligned open-addressed conn_id -> tx_slot hash table ---------------
// Each shard owns its own mutex + condvar so teardown (in_flight/closing) is race-free with
// zero global lock and O(1) lookup, scaling to 100k+ concurrent players.

#define HW_KNET_TX_SHARD_INIT_CAP 64u

enum {
	HW_KNET_SLOT_EMPTY = 0,
	HW_KNET_SLOT_LIVE = 1,
	HW_KNET_SLOT_TOMB = 2,
};

typedef struct hw_knet_conn_tx_slot {
	uint64_t conn_id;
	hw_knet_conn_tx_fn fn;
	void *ud;
	uint32_t in_flight;
	uint8_t state;
	uint8_t closing;
} hw_knet_conn_tx_slot;

typedef struct hw_knet_tx_shard {
	_Alignas(64) pthread_mutex_t mu;
	pthread_cond_t cv;
	hw_knet_conn_tx_slot *slots;
	size_t cap;   // 0 until first bind in this shard, then power of 2
	size_t count; // LIVE entries
	size_t used;  // LIVE + TOMB entries
} hw_knet_tx_shard;

_Static_assert(sizeof(hw_knet_tx_shard) % 64 == 0, "hw_knet_tx_shard must be cache-line aligned");
_Static_assert((HW_KNET_TX_SHARDS & (HW_KNET_TX_SHARDS - 1)) == 0, "HW_KNET_TX_SHARDS must be power of two");

static inline void knet_copy_str_trunc(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strnlen(src, cap - 1);
	if (n > 0) memcpy(dst, src, n);
	dst[n] = '\0';
}

static int knet_parse_ipv4_strict(const char *s, struct in_addr *out) {
	uint32_t octets[4];
	const unsigned char *p = (const unsigned char *)s;
	for (int i = 0; i < 4; i++) {
		unsigned char c = *p;
		if (c < '0' || c > '9') return 0;
		uint32_t v = (uint32_t)(c - '0');
		p++;
		if (v == 0) {
			if (*p >= '0' && *p <= '9') return 0;
		} else if (*p >= '0' && *p <= '9') {
			v = v * 10u + (uint32_t)(*p - '0');
			p++;
			if (*p >= '0' && *p <= '9') {
				v = v * 10u + (uint32_t)(*p - '0');
				p++;
				if (v > 255u) return 0;
			}
		}
		octets[i] = v;
		if (i < 3) {
			if (*p != '.') return 0;
			p++;
		} else if (*p != '\0') {
			return 0;
		}
	}
	out->s_addr = htonl((octets[0] << 24) | (octets[1] << 16) | (octets[2] << 8) | octets[3]);
	return 1;
}

static pthread_once_t g_knet_once = PTHREAD_ONCE_INIT;

static pthread_once_t g_knet_tx_once = PTHREAD_ONCE_INIT;
static hw_knet_tx_shard g_knet_tx_shards[HW_KNET_TX_SHARDS];
static _Atomic size_t g_knet_tx_max_conns = HW_KNET_TX_DEFAULT_MAX_CONNS;
static _Atomic size_t g_knet_tx_total = 0;

static pthread_once_t g_knet_caps_once = PTHREAD_ONCE_INIT;
static hw_knet_udp_caps g_knet_caps;

static void init_global_knet_bridge(void) {
	hw_knet_bridge_init(&g_knet_global);
}

static void init_knet_tx_shards(void) {
	for (size_t i = 0; i < HW_KNET_TX_SHARDS; i++) {
		pthread_mutex_init(&g_knet_tx_shards[i].mu, NULL);
		pthread_cond_init(&g_knet_tx_shards[i].cv, NULL);
		g_knet_tx_shards[i].slots = NULL;
		g_knet_tx_shards[i].cap = 0;
		g_knet_tx_shards[i].count = 0;
		g_knet_tx_shards[i].used = 0;
	}
}

static inline void knet_tx_ensure_init(void) {
	pthread_once(&g_knet_tx_once, init_knet_tx_shards);
}

static inline uint64_t knet_hash_u64(uint64_t x) {
	x ^= x >> 30;
	x *= 0xbf58476d1ce4e5b9ULL;
	x ^= x >> 27;
	x *= 0x94d049bb133111ebULL;
	x ^= x >> 31;
	return x;
}

static hw_knet_conn_tx_slot *knet_shard_find(hw_knet_tx_shard *sh, uint64_t conn_id, uint64_t h) {
	if (!sh->slots || sh->cap == 0) return NULL;
	size_t mask = sh->cap - 1;
	size_t idx = (size_t)(h >> 6) & mask;
	for (size_t step = 0; step < sh->cap; step++) {
		hw_knet_conn_tx_slot *sl = &sh->slots[idx];
		if (sl->state == HW_KNET_SLOT_EMPTY) return NULL;
		if (sl->state == HW_KNET_SLOT_LIVE && sl->conn_id == conn_id) return sl;
		idx = (idx + 1) & mask;
	}
	return NULL;
}

static int knet_shard_rehash(hw_knet_tx_shard *sh, size_t new_cap) {
	hw_knet_conn_tx_slot *ns = calloc(new_cap, sizeof(*ns));
	if (!ns) return -1;
	size_t mask = new_cap - 1;
	size_t live = 0;
	for (size_t i = 0; i < sh->cap; i++) {
		if (sh->slots[i].state != HW_KNET_SLOT_LIVE) continue;
		uint64_t h = knet_hash_u64(sh->slots[i].conn_id);
		size_t idx = (size_t)(h >> 6) & mask;
		while (ns[idx].state == HW_KNET_SLOT_LIVE) idx = (idx + 1) & mask;
		ns[idx] = sh->slots[i];
		live++;
	}
	free(sh->slots);
	sh->slots = ns;
	sh->cap = new_cap;
	sh->count = live;
	sh->used = live;
	return 0;
}

static void probe_knet_udp_caps_once(void) {
	g_knet_caps.probed = 1;
	g_knet_caps.has_gso = hw_sys_has_udp_gso() ? 1 : 0;
	g_knet_caps.has_gro = 0;
	int fd = hw_sys_socket(AF_INET, SOCK_DGRAM, 0, 1);
	if (fd >= 0) {
		g_knet_caps.has_gro = hw_sys_udp_gro(fd) ? 1 : 0;
		close(fd);
	}
}

hw_knet_udp_caps hw_knet_probe_udp_caps(void) {
	pthread_once(&g_knet_caps_once, probe_knet_udp_caps_once);
	hw_knet_udp_caps c = g_knet_caps;
	c.has_gso = hw_sys_has_udp_gso() ? 1 : 0;
	return c;
}

hw_knet_bridge *hw_knet_bridge_global(void) {
	pthread_once(&g_knet_once, init_global_knet_bridge);
	return &g_knet_global;
}

void hw_knet_bridge_set_max_conns(size_t max_conns) {
	atomic_store_explicit(&g_knet_tx_max_conns, max_conns, memory_order_relaxed);
}

size_t hw_knet_bridge_max_conns(void) {
	return atomic_load_explicit(&g_knet_tx_max_conns, memory_order_relaxed);
}

size_t hw_knet_bridge_active_conns(void) {
	return atomic_load_explicit(&g_knet_tx_total, memory_order_relaxed);
}

int hw_knet_bridge_bind_conn_tx(uint64_t conn_id, hw_knet_conn_tx_fn tx_fn, void *ud) {
	if (conn_id == 0 || !tx_fn) return -1;
	knet_tx_ensure_init();
	uint64_t h = knet_hash_u64(conn_id);
	hw_knet_tx_shard *sh = &g_knet_tx_shards[h & (HW_KNET_TX_SHARDS - 1)];

	pthread_mutex_lock(&sh->mu);
	for (;;) {
		hw_knet_conn_tx_slot *ex = knet_shard_find(sh, conn_id, h);
		if (!ex) break;
		if (!ex->closing) {
			ex->fn = tx_fn;
			ex->ud = ud;
			pthread_mutex_unlock(&sh->mu);
			return 0;
		}
		pthread_cond_wait(&sh->cv, &sh->mu);
	}

	size_t max_conns = atomic_load_explicit(&g_knet_tx_max_conns, memory_order_relaxed);
	if (max_conns > 0 && atomic_load_explicit(&g_knet_tx_total, memory_order_relaxed) >= max_conns) {
		pthread_mutex_unlock(&sh->mu);
		return -1;
	}

	if (sh->cap == 0) {
		if (knet_shard_rehash(sh, HW_KNET_TX_SHARD_INIT_CAP) != 0) {
			pthread_mutex_unlock(&sh->mu);
			return -1;
		}
	} else if ((sh->used + 1) * 10 >= sh->cap * 7) {
		size_t new_cap = (sh->count * 10 >= sh->cap * 4) ? (sh->cap * 2) : sh->cap;
		if (knet_shard_rehash(sh, new_cap) != 0) {
			pthread_mutex_unlock(&sh->mu);
			return -1;
		}
	}

	size_t mask = sh->cap - 1;
	size_t idx = (size_t)(h >> 6) & mask;
	hw_knet_conn_tx_slot *dst = NULL;
	for (size_t step = 0; step < sh->cap; step++) {
		hw_knet_conn_tx_slot *sl = &sh->slots[idx];
		if (sl->state != HW_KNET_SLOT_LIVE) {
			dst = sl;
			break;
		}
		idx = (idx + 1) & mask;
	}
	if (!dst) {
		pthread_mutex_unlock(&sh->mu);
		return -1;
	}
	if (dst->state == HW_KNET_SLOT_EMPTY) sh->used++;
	dst->conn_id = conn_id;
	dst->fn = tx_fn;
	dst->ud = ud;
	dst->in_flight = 0;
	dst->closing = 0;
	dst->state = HW_KNET_SLOT_LIVE;
	sh->count++;
	atomic_fetch_add_explicit(&g_knet_tx_total, 1, memory_order_relaxed);
	pthread_mutex_unlock(&sh->mu);
	return 0;
}

void hw_knet_bridge_unbind_conn_tx(uint64_t conn_id) {
	if (conn_id == 0) return;
	knet_tx_ensure_init();
	uint64_t h = knet_hash_u64(conn_id);
	hw_knet_tx_shard *sh = &g_knet_tx_shards[h & (HW_KNET_TX_SHARDS - 1)];

	pthread_mutex_lock(&sh->mu);
	hw_knet_conn_tx_slot *sl = knet_shard_find(sh, conn_id, h);
	if (!sl) {
		pthread_mutex_unlock(&sh->mu);
		return;
	}
	sl->closing = 1;
	// Wait for any in-flight send_to_conn callback on this shard to finish before caller frees ud (zero UAF).
	while (sl->in_flight > 0) {
		pthread_cond_wait(&sh->cv, &sh->mu);
		// Re-lookup in case another bind rehashed sh->slots while waiting.
		sl = knet_shard_find(sh, conn_id, h);
		if (!sl) {
			pthread_mutex_unlock(&sh->mu);
			return;
		}
	}
	sl->state = HW_KNET_SLOT_TOMB;
	sl->conn_id = 0;
	sl->fn = NULL;
	sl->ud = NULL;
	sl->in_flight = 0;
	sl->closing = 0;
	sh->count--;
	atomic_fetch_sub_explicit(&g_knet_tx_total, 1, memory_order_relaxed);
	pthread_cond_broadcast(&sh->cv);
	pthread_mutex_unlock(&sh->mu);
}

int hw_knet_bridge_send_to_conn(uint64_t conn_id, uint32_t stream_id, const uint8_t *data, size_t len) {
	if (conn_id == 0 || !data || len == 0) return -1;
	knet_tx_ensure_init();
	uint64_t h = knet_hash_u64(conn_id);
	hw_knet_tx_shard *sh = &g_knet_tx_shards[h & (HW_KNET_TX_SHARDS - 1)];

	hw_knet_conn_tx_fn fn = NULL;
	void *ud = NULL;
	pthread_mutex_lock(&sh->mu);
	hw_knet_conn_tx_slot *sl = knet_shard_find(sh, conn_id, h);
	if (sl && !sl->closing) {
		fn = sl->fn;
		ud = sl->ud;
		sl->in_flight++;
	}
	pthread_mutex_unlock(&sh->mu);
	if (!fn) return -1;

	int rc = fn(conn_id, stream_id, data, len, ud);

	pthread_mutex_lock(&sh->mu);
	sl = knet_shard_find(sh, conn_id, h);
	if (sl) {
		if (sl->in_flight > 0) sl->in_flight--;
		if (sl->closing && sl->in_flight == 0) pthread_cond_broadcast(&sh->cv);
	}
	pthread_mutex_unlock(&sh->mu);
	return rc;
}

static int knet_handler_matches(const hw_knet_handler_entry *e, uint8_t route, uint16_t port) {
	if (port < e->lo || port > e->hi) return 0;
	if (e->route == route) return 1;
	// Legacy handlers registered via hw_knet_bridge_register (route == 0) match HW_GAME_ROUTE_KNET only.
	if (e->route == 0 && route == HW_GAME_ROUTE_KNET) return 1;
	return 0;
}

int hw_knet_bridge_dispatch_route(hw_knet_bridge *b, uint8_t route, uint64_t conn_id, uint32_t stream_id,
                                  uint16_t target_port, const char *client_ip, const uint8_t *data, size_t len) {
	if (!b || !data || target_port == 0 || !knet_valid_route(route)) return 0;

	hw_knet_local_udp_fn fn = NULL;
	void *ud = NULL;

	pthread_mutex_lock(&b->mu);
	if (!hw_knet_port_allowed(target_port, b->ranges, b->range_count)) {
		pthread_mutex_unlock(&b->mu);
		return 0;
	}
	for (size_t i = 0; i < b->handler_count; i++) {
		if (knet_handler_matches(&b->handlers[i], route, target_port)) {
			fn = b->handlers[i].fn;
			ud = b->handlers[i].ud;
			break;
		}
	}
	pthread_mutex_unlock(&b->mu);

	// Fall back to process-wide global bridge (e.g. libkrunknative_hw.so or RCC in-process) after allowlist passed.
	if (!fn && b != &g_knet_global &&
	    atomic_load_explicit(&g_knet_global_handler_count, memory_order_acquire) > 0) {
		pthread_mutex_lock(&g_knet_global.mu);
		for (size_t i = 0; i < g_knet_global.handler_count; i++) {
			if (knet_handler_matches(&g_knet_global.handlers[i], route, target_port)) {
				fn = g_knet_global.handlers[i].fn;
				ud = g_knet_global.handlers[i].ud;
				break;
			}
		}
		pthread_mutex_unlock(&g_knet_global.mu);
	}

	if (!fn) return 0;

	if (route == HW_GAME_ROUTE_KNET) {
		uint8_t rewritten[HW_KNET_CONNECT_REWRITTEN_MAX];
		size_t rewritten_len = 0;
		int rw = hw_knet_rewrite_connect(data, len, client_ip, rewritten, sizeof(rewritten), &rewritten_len);
		if (rw < 0) return -1;
		if (rw == 1) {
			fn(conn_id, stream_id, target_port, client_ip, rewritten, rewritten_len, ud);
		} else {
			fn(conn_id, stream_id, target_port, client_ip, data, len, ud);
		}
	} else {
		fn(conn_id, stream_id, target_port, client_ip, data, len, ud);
	}
	return 1;
}

int hw_knet_bridge_dispatch(hw_knet_bridge *b, uint64_t conn_id, uint32_t stream_id, uint16_t target_port,
                            const char *client_ip, const uint8_t *data, size_t len) {
	return hw_knet_bridge_dispatch_route(b, HW_GAME_ROUTE_KNET, conn_id, stream_id, target_port, client_ip, data, len);
}

// ---- Zero-overhead raw UDP datagram mode (`krunk_raw_udp` / `/knet/`) -------------------------

int hw_knet_parse_port_query(const char *path_or_query, uint16_t *port_out) {
	if (!path_or_query || !port_out) return -1;
	const char *q = strchr(path_or_query, '?');
	const char *p = q ? q + 1 : path_or_query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
		if (seg_len > 5 && strncmp(p, "port=", 5) == 0) {
			return parse_u16_strict(p + 5, seg_len - 5, port_out);
		}
		if (!amp) break;
		p = amp + 1;
	}
	return -1;
}

static int knet_connect_loopback_udp(int fd, const char *host, uint16_t port) {
	struct sockaddr_in sin;
	sin.sin_family = AF_INET;
	sin.sin_port = htons(port);
	memset(sin.sin_zero, 0, sizeof(sin.sin_zero));
	const char *h = (host && *host) ? host : "127.0.0.1";
	if (!knet_parse_ipv4_strict(h, &sin.sin_addr)) {
		errno = EINVAL;
		return -1;
	}
	return hw_sys_connect(fd, (const struct sockaddr *)&sin, sizeof(sin));
}

int hw_knet_raw_session_init_route(hw_knet_raw_session *s, hw_knet_bridge *bridge, const char *target_host,
                                   uint16_t initial_port, const char *client_ip, uint64_t conn_id, uint8_t route,
                                   int tagged_wire) {
	if (!s || !bridge || !client_ip || !*client_ip || strlen(client_ip) > HW_KNET_FORWARDED_MAX ||
	    !knet_valid_route(route)) {
		errno = EINVAL;
		return -1;
	}
	memset(s, 0, sizeof(*s));
	s->udp_fd = -1;

	// Fail closed: reject any port outside the bridge's allowlist before opening a socket.
	if (!hw_knet_bridge_port_allowed(bridge, initial_port)) {
		errno = EACCES;
		return -1;
	}

	int fd = hw_sys_socket(AF_INET, SOCK_DGRAM, 0, 1);
	if (fd < 0) return -1;

	const char *host = (target_host && *target_host) ? target_host : "127.0.0.1";
	if (knet_connect_loopback_udp(fd, host, initial_port) != 0) {
		int saved = errno;
		close(fd);
		errno = saved;
		return -1;
	}

	s->bridge = bridge;
	s->udp_fd = fd;
	s->target_port = initial_port;
	s->route = route;
	s->tagged_wire = tagged_wire ? 1 : 0;
	if (route == HW_GAME_ROUTE_RCC) {
		// RCC requires explicit session/ticket admission before any delta packet is admitted.
		s->require_admission = 1;
		s->admitted = 0;
		s->bound_port = 0;
	} else {
		// Legacy /knet/ is admitted after fail-closed port allowlist + verified client_ip;
		// KNET_CONNECT_RESPONSE (0x03) packets are always IP-rewritten via hw_knet_rewrite_connect().
		s->require_admission = 0;
		s->admitted = 1;
		s->bound_port = initial_port;
	}
	s->conn_id = conn_id;
	knet_copy_str_trunc(s->target_host, sizeof(s->target_host), host);
	knet_copy_str_trunc(s->client_ip, sizeof(s->client_ip), client_ip);
	return 0;
}

int hw_knet_raw_session_init(hw_knet_raw_session *s, hw_knet_bridge *bridge, const char *target_host,
                             uint16_t initial_port, const char *client_ip, uint64_t conn_id) {
	return hw_knet_raw_session_init_route(s, bridge, target_host, initial_port, client_ip, conn_id, HW_GAME_ROUTE_KNET,
	                                      0);
}

int hw_knet_raw_admit(hw_knet_raw_session *s, uint64_t session_token, uint16_t port) {
	if (!s || !s->bridge || session_token == 0 || port == 0) {
		errno = EINVAL;
		return -1;
	}
	if (port != s->target_port || !hw_knet_bridge_port_allowed(s->bridge, port)) {
		errno = EACCES;
		return -1;
	}
	s->session_token = session_token;
	s->bound_port = port;
	s->admitted = 1;
	return 0;
}

int hw_knet_raw_enable_gro(hw_knet_raw_session *s) {
	if (!s || s->udp_fd < 0) return 0;
	if (s->gro_enabled) return 1;
	hw_knet_udp_caps caps = hw_knet_probe_udp_caps();
	if (!caps.has_gro) return 0;
	if (hw_sys_udp_gro(s->udp_fd)) {
		s->gro_enabled = 1;
		return 1;
	}
	return 0;
}

static int knet_raw_unwrap_checked(const hw_knet_raw_session *s, const uint8_t *pkt, size_t len, uint8_t *route_out,
                                   const uint8_t **payload_out, size_t *payload_len_out) {
	if (!pkt || len == 0) {
		errno = EINVAL;
		return -1;
	}
	uint8_t route = s->route;
	const uint8_t *payload = pkt;
	size_t payload_len = len;
	if (s->tagged_wire) {
		if (len < 2 || !knet_valid_route(pkt[0])) {
			errno = EINVAL;
			return -1;
		}
		route = pkt[0];
		payload = pkt + 1;
		payload_len = len - 1;
	}
	// Admission before deltas: on RCC (or any admission-gated session), reject packets until
	// a verified session/ticket token is bound to the active target_port.
	if (s->require_admission || route == HW_GAME_ROUTE_RCC) {
		int is_knet_connect = (route == HW_GAME_ROUTE_KNET && payload_len >= HW_KNET_CONNECT_BASE_LEN &&
		                       payload[0] == HW_KNET_CONNECT_RESPONSE);
		if (!is_knet_connect && (!s->admitted || s->bound_port != s->target_port || s->session_token == 0)) {
			errno = EACCES;
			return -1;
		}
	}
	*route_out = route;
	*payload_out = payload;
	*payload_len_out = payload_len;
	return 0;
}

static int knet_raw_unwrap_and_check(const hw_knet_raw_session *s, const uint8_t *pkt, size_t len, uint8_t *route_out,
                                     const uint8_t **payload_out, size_t *payload_len_out) {
	if (!s || !s->bridge || !pkt || len == 0) {
		errno = EINVAL;
		return -1;
	}
	if (!hw_knet_bridge_port_allowed(s->bridge, s->target_port)) {
		errno = EACCES;
		return -1;
	}
	return knet_raw_unwrap_checked(s, pkt, len, route_out, payload_out, payload_len_out);
}

int hw_knet_raw_on_client_datagram(hw_knet_raw_session *s, const uint8_t *pkt, size_t len) {
	uint8_t route = 0;
	const uint8_t *payload = NULL;
	size_t payload_len = 0;
	if (knet_raw_unwrap_and_check(s, pkt, len, &route, &payload, &payload_len) != 0) return -1;

	// Same-address-space in-process hook first (zero loopback socket copy).
	int disp = hw_knet_bridge_dispatch_route(s->bridge, route, s->conn_id, 0, s->target_port, s->client_ip, payload,
	                                         payload_len);
	if (disp < 0) return -1;
	if (disp == 1) {
		s->pkts_in++;
		return 0;
	}

	if (s->udp_fd < 0) {
		errno = EBADF;
		return -1;
	}

	const uint8_t *send_buf = payload;
	size_t send_len = payload_len;
	uint8_t rewritten[HW_KNET_CONNECT_REWRITTEN_MAX];
	if (route == HW_GAME_ROUTE_KNET) {
		size_t rewritten_len = 0;
		int rw = hw_knet_rewrite_connect(payload, payload_len, s->client_ip, rewritten, sizeof(rewritten),
		                                 &rewritten_len);
		if (rw < 0) return -1;
		if (rw == 1) {
			send_buf = rewritten;
			send_len = rewritten_len;
		}
	}
	ssize_t n = hw_sys_send(s->udp_fd, send_buf, send_len, HW_MSG_NOSIGNAL);
	if (n < 0) return -1;
	s->pkts_in++;
	return 0;
}

int hw_knet_raw_send_batch(hw_knet_raw_session *s, const uint8_t *const *pkts, const size_t *lens, size_t count) {
	if (!s || !s->bridge || (!pkts && count > 0) || (!lens && count > 0)) {
		errno = EINVAL;
		return -1;
	}
	if (count == 0) return 0;

	// Hoist allowlist check + handler lookup once per batch (target_port is invariant during send_batch).
	hw_knet_local_udp_fn h_knet = NULL, h_rcc = NULL;
	void *u_knet = NULL, *u_rcc = NULL;
	pthread_mutex_lock(&s->bridge->mu);
	if (!hw_knet_port_allowed(s->target_port, s->bridge->ranges, s->bridge->range_count)) {
		pthread_mutex_unlock(&s->bridge->mu);
		errno = EACCES;
		return -1;
	}
	for (size_t i = 0; i < s->bridge->handler_count; i++) {
		if (!h_knet && knet_handler_matches(&s->bridge->handlers[i], HW_GAME_ROUTE_KNET, s->target_port)) {
			h_knet = s->bridge->handlers[i].fn;
			u_knet = s->bridge->handlers[i].ud;
		}
		if (!h_rcc && knet_handler_matches(&s->bridge->handlers[i], HW_GAME_ROUTE_RCC, s->target_port)) {
			h_rcc = s->bridge->handlers[i].fn;
			u_rcc = s->bridge->handlers[i].ud;
		}
		if (h_knet && h_rcc) break;
	}
	pthread_mutex_unlock(&s->bridge->mu);
	if ((!h_knet || !h_rcc) && s->bridge != &g_knet_global &&
	    atomic_load_explicit(&g_knet_global_handler_count, memory_order_acquire) > 0) {
		pthread_mutex_lock(&g_knet_global.mu);
		for (size_t i = 0; i < g_knet_global.handler_count; i++) {
			if (!h_knet && knet_handler_matches(&g_knet_global.handlers[i], HW_GAME_ROUTE_KNET, s->target_port)) {
				h_knet = g_knet_global.handlers[i].fn;
				u_knet = g_knet_global.handlers[i].ud;
			}
			if (!h_rcc && knet_handler_matches(&g_knet_global.handlers[i], HW_GAME_ROUTE_RCC, s->target_port)) {
				h_rcc = g_knet_global.handlers[i].fn;
				u_rcc = g_knet_global.handlers[i].ud;
			}
			if (h_knet && h_rcc) break;
		}
		pthread_mutex_unlock(&g_knet_global.mu);
	}

	int total_sent = 0;
	size_t off = 0;
	while (off < count) {
		size_t chunk = count - off;
		if (chunk > HW_SYS_BATCH_MAX) chunk = HW_SYS_BATCH_MAX;

		struct iovec iov[HW_SYS_BATCH_MAX];
		uint8_t rewritten[HW_SYS_BATCH_MAX][HW_KNET_CONNECT_REWRITTEN_MAX];
		size_t n_iov = 0;

		for (size_t i = 0; i < chunk; i++) {
			uint8_t route = 0;
			const uint8_t *payload = NULL;
			size_t payload_len = 0;
			if (knet_raw_unwrap_checked(s, pkts[off + i], lens[off + i], &route, &payload, &payload_len) != 0) {
				if (total_sent > 0) return total_sent;
				return -1;
			}
			hw_knet_local_udp_fn fn = (route == HW_GAME_ROUTE_KNET) ? h_knet : h_rcc;
			void *ud = (route == HW_GAME_ROUTE_KNET) ? u_knet : u_rcc;
			if (fn) {
				if (route == HW_GAME_ROUTE_KNET) {
					size_t rw_len = 0;
					int rw = hw_knet_rewrite_connect(payload, payload_len, s->client_ip, rewritten[n_iov],
					                                 sizeof(rewritten[n_iov]), &rw_len);
					if (rw < 0) {
						if (total_sent > 0) return total_sent;
						return -1;
					}
					if (rw == 1) {
						fn(s->conn_id, 0, s->target_port, s->client_ip, rewritten[n_iov], rw_len, ud);
					} else {
						fn(s->conn_id, 0, s->target_port, s->client_ip, payload, payload_len, ud);
					}
				} else {
					fn(s->conn_id, 0, s->target_port, s->client_ip, payload, payload_len, ud);
				}
				s->pkts_in++;
				total_sent++;
				continue;
			}
			const uint8_t *send_buf = payload;
			size_t send_len = payload_len;
			if (route == HW_GAME_ROUTE_KNET) {
				size_t rw_len = 0;
				int rw = hw_knet_rewrite_connect(payload, payload_len, s->client_ip, rewritten[n_iov],
				                                 sizeof(rewritten[n_iov]), &rw_len);
				if (rw < 0) {
					if (total_sent > 0) return total_sent;
					return -1;
				}
				if (rw == 1) {
					send_buf = rewritten[n_iov];
					send_len = rw_len;
				}
			}
			iov[n_iov].iov_base = (void *)(uintptr_t)send_buf;
			iov[n_iov].iov_len = send_len;
			n_iov++;
		}

		if (n_iov > 0) {
			if (s->udp_fd < 0) {
				errno = EBADF;
				return total_sent > 0 ? total_sent : -1;
			}
			// Connected UDP socket (single destination): hw_sys_send_batch_connected coalesces
			// equal-sized runs with UDP_SEGMENT (GSO) and falls back cleanly to sendmmsg().
			size_t sent_iov = 0;
			while (sent_iov < n_iov) {
				int r = hw_sys_send_batch_connected(s->udp_fd, &iov[sent_iov], n_iov - sent_iov);
				if (r < 0) {
					if (total_sent > 0) return total_sent;
					return -1;
				}
				if (r == 0) break;
				sent_iov += (size_t)r;
				s->pkts_in += (uint64_t)r;
				total_sent += r;
			}
		}
		off += chunk;
	}
	return total_sent;
}

int hw_knet_raw_on_control(hw_knet_raw_session *s, const uint8_t *ctrl, size_t len) {
	if (!s || !s->bridge || !ctrl || len != 2) {
		errno = EINVAL;
		return -1;
	}
	uint16_t new_port = (uint16_t)((uint16_t)ctrl[0] | ((uint16_t)ctrl[1] << 8));
	if (!hw_knet_bridge_port_allowed(s->bridge, new_port)) {
		errno = EACCES;
		return -1;
	}
	if (new_port == s->target_port) return 0;

	if (s->udp_fd >= 0 && knet_connect_loopback_udp(s->udp_fd, s->target_host, new_port) != 0) {
		return -1;
	}
	s->target_port = new_port;
	if (s->require_admission) {
		// Switching lobbies invalidates prior lobby admission until re-bound via hw_knet_raw_admit().
		s->admitted = 0;
		s->bound_port = 0;
	} else {
		s->bound_port = new_port;
	}
	s->switches++;
	return 0;
}

ssize_t hw_knet_raw_recv_server_datagram(hw_knet_raw_session *s, uint8_t *out, size_t cap) {
	if (!s || s->udp_fd < 0 || !out || cap == 0) {
		errno = EINVAL;
		return -1;
	}
	ssize_t n = hw_sys_recv(s->udp_fd, out, cap, MSG_DONTWAIT);
	if (n > 0) {
		s->pkts_out++;
		return n;
	}
	if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return 0;
	return -1;
}

#define HW_KNET_RAW_DGRAM_MAX 1500u

int hw_knet_raw_drain_server(hw_knet_raw_session *s, hw_knet_raw_rx_cb cb, void *ud, size_t max_pkts) {
	if (!s || s->udp_fd < 0 || !cb) {
		errno = EINVAL;
		return -1;
	}
	if (max_pkts == 0) return 0;

	int delivered = 0;

	if (s->gro_enabled) {
		// UDP_GRO path: one recvmmsg() slot of HW_SYS_GRO_SLOT (64 KiB) coalesces up to 64
		// segments from the connected game server into a single syscall, then splits by segment.
		uint8_t gro_buf[1 + HW_SYS_GRO_SLOT];
		while ((size_t)delivered < max_pkts) {
			hw_sys_dgram dg;
			dg.buf = gro_buf + 1;
			dg.cap = HW_SYS_GRO_SLOT;
			dg.len = 0;
			dg.segment = 0;
			dg.addr_len = 0;
			dg.alone = 0;
			int n = hw_sys_recv_batch(s->udp_fd, &dg, 1);
			if (n < 0) {
				if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
				return delivered > 0 ? delivered : -1;
			}
			if (n == 0 || dg.len == 0) break;
			size_t seg = (dg.segment > 0 && dg.segment <= dg.len) ? dg.segment : dg.len;
			size_t pos = 0;
			while (pos < dg.len && (size_t)delivered < max_pkts) {
				size_t slen = dg.len - pos;
				if (slen > seg) slen = seg;
				s->pkts_out++;
				delivered++;
				if (s->tagged_wire) {
					uint8_t *seg_ptr = dg.buf + pos;
					uint8_t saved = *(seg_ptr - 1);
					*(seg_ptr - 1) = s->route;
					int rc = cb(s->route, seg_ptr - 1, slen + 1, ud);
					*(seg_ptr - 1) = saved;
					if (rc != 0) return delivered;
				} else {
					if (cb(s->route, dg.buf + pos, slen, ud) != 0) return delivered;
				}
				pos += slen;
			}
		}
		return delivered;
	}

	// Standard batched recvmmsg() path: 1 byte headroom per slot for zero-copy route tagging.
	uint8_t bufs[HW_SYS_BATCH_MAX][1 + HW_KNET_RAW_DGRAM_MAX];
	hw_sys_dgram dgs[HW_SYS_BATCH_MAX];
	while ((size_t)delivered < max_pkts) {
		size_t want = max_pkts - (size_t)delivered;
		if (want > HW_SYS_BATCH_MAX) want = HW_SYS_BATCH_MAX;
		for (size_t i = 0; i < want; i++) {
			dgs[i].buf = bufs[i] + 1;
			dgs[i].cap = HW_KNET_RAW_DGRAM_MAX;
			dgs[i].len = 0;
			dgs[i].segment = 0;
			dgs[i].addr_len = 0;
		}
		int n = hw_sys_recv_batch_connected(s->udp_fd, dgs, want);
		if (n < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
			return delivered > 0 ? delivered : -1;
		}
		if (n == 0) break;
		for (int i = 0; i < n; i++) {
			if (dgs[i].len == 0) continue;
			s->pkts_out++;
			delivered++;
			if (s->tagged_wire) {
				bufs[i][0] = s->route;
				if (cb(s->route, bufs[i], dgs[i].len + 1, ud) != 0) return delivered;
			} else {
				if (cb(s->route, dgs[i].buf, dgs[i].len, ud) != 0) return delivered;
			}
		}
		if ((size_t)n < want) break;
	}
	return delivered;
}

int hw_knet_send_multi_peer_batch(int fd, const hw_knet_peer_dgram *dgrams, size_t count) {
	if (fd < 0 || (!dgrams && count > 0)) {
		errno = EINVAL;
		return -1;
	}
	if (count == 0) return 0;

	int total_sent = 0;
	size_t off = 0;
	while (off < count) {
		size_t chunk = count - off;
		if (chunk > HW_SYS_BATCH_MAX) chunk = HW_SYS_BATCH_MAX;
		hw_sys_dgram d[HW_SYS_BATCH_MAX];
		for (size_t i = 0; i < chunk; i++) {
			const hw_knet_peer_dgram *p = &dgrams[off + i];
			if (!p->data || p->len == 0 || !p->addr || p->addr_len == 0 || p->addr_len > sizeof(d[i].addr)) {
				errno = EINVAL;
				return total_sent > 0 ? total_sent : -1;
			}
			d[i].buf = (uint8_t *)(uintptr_t)p->data;
			d[i].cap = 0;
			d[i].len = p->len;
			d[i].segment = 0;
			memcpy(&d[i].addr, p->addr, p->addr_len);
			d[i].addr_len = (socklen_t)p->addr_len;
			// Multi-peer fan-out across distinct player IPs MUST NOT coalesce with UDP_SEGMENT (GSO).
			d[i].alone = 1;
		}
		int r = hw_sys_send_batch(fd, d, chunk);
		if (r < 0) return total_sent > 0 ? total_sent : -1;
		total_sent += r;
		if ((size_t)r < chunk) break;
		off += chunk;
	}
	return total_sent;
}

void hw_knet_raw_session_free(hw_knet_raw_session *s) {
	if (!s) return;
	if (s->udp_fd >= 0) {
		close(s->udp_fd);
		s->udp_fd = -1;
	}
	s->bridge = NULL;
	s->target_port = 0;
	s->bound_port = 0;
	s->admitted = 0;
	s->gro_enabled = 0;
	s->session_token = 0;
}
