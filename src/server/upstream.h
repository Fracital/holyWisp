/*
 * server/upstream.h - reverse proxy upstream backend pools, load balancing with passive failover,
 * per-worker idle keepalive fd pool, and HTTP/1.1 upstream request serializer.
 */
#ifndef HOLYWISP_SERVER_UPSTREAM_H
#define HOLYWISP_SERVER_UPSTREAM_H

#include "holywisp/ws.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include <sys/socket.h>

#define HW_UPSTREAM_MAX_BACKENDS 64
#define HW_UPSTREAM_MAX_POOLS    64
#define HW_UPSTREAM_KA_MAX       128
#define HW_UPSTREAM_MAX_HEADERS  32

enum hw_upstream_lb {
	HW_LB_RR = 0,
	HW_LB_LEAST_CONN,
	HW_LB_IP_HASH
};

typedef struct hw_proxy_header {
	char name[64];
	char value[512];
} hw_proxy_header;

typedef struct hw_upstream_backend {
	char host[256];
	uint16_t port;
	int weight;         // >= 1 (default 1)
	int max_fails;      // >= 0 (default 1; 0 disables passive failure tracking)
	int fail_timeout_s; // >= 1 (default 10)
	int backup;         // 1 when only used if all primary backends are unavailable
	struct sockaddr_storage addr;
	socklen_t addr_len;
	int resolved; // 1 when addr holds a resolved socket address
	_Atomic int healthy;
	_Atomic int active_conns;
	_Atomic int fails;
	_Atomic uint64_t fail_until_ms;
} hw_upstream_backend;

typedef struct hw_upstream_pool {
	char name[64];
	enum hw_upstream_lb lb_mode;
	hw_upstream_backend backends[HW_UPSTREAM_MAX_BACKENDS];
	int backend_count;
	int keepalive_max;
	char health_path[256];
	int health_interval_ms;
	int health_timeout_ms;
	_Atomic uint64_t rr_cursor;
} hw_upstream_pool;

// Immutable-topology, reference-counted table of upstream pools shared across workers.
// Backend health and active_conns fields are atomic and updated in place.
typedef struct hw_upstream_table {
	_Atomic int refs;
	hw_upstream_pool *pools;
	int count;
} hw_upstream_table;

typedef struct hw_up_ka_slot {
	int fd;
	struct sockaddr_storage addr;
	socklen_t addr_len;
	uint64_t idle_since_ms;
} hw_up_ka_slot;

typedef struct hw_loop hw_loop;

// Single-threaded per-worker pool of idle keepalive connections to upstream backends.
typedef struct hw_up_keepalive_pool {
	hw_up_ka_slot slots[HW_UPSTREAM_KA_MAX];
	int count;
	int max_idle;
	uint64_t idle_ttl_ms;
	hw_loop *loop;
} hw_up_keepalive_pool;

void hw_upstream_pool_init(hw_upstream_pool *pool, const char *name);
int hw_upstream_pool_add_backend(hw_upstream_pool *pool, const char *host, uint16_t port, int weight, int max_fails,
                                 int fail_timeout_s, int backup);
int hw_upstream_backend_resolve(hw_upstream_backend *b);

hw_upstream_table *hw_upstream_table_new(int count);
hw_upstream_table *hw_upstream_table_ref(hw_upstream_table *t);
void hw_upstream_table_unref(hw_upstream_table *t);
hw_upstream_pool *hw_upstream_table_find(hw_upstream_table *t, const char *name);
const hw_upstream_pool *hw_upstream_table_find_const(const hw_upstream_table *t, const char *name);

// Select a backend from `pool` according to `pool->lb_mode` (weighted RR, least-conn, or
// consistent IP-hash), failing over to healthy primary backends and then backup backends.
// Returns NULL if no backend is available.
hw_upstream_backend *hw_upstream_pick(hw_upstream_pool *pool, const char *client_ip);

// Passive health and in-flight connection tracking.
int hw_upstream_backend_available(const hw_upstream_backend *b, uint64_t now_ms);
void hw_upstream_mark_fail(hw_upstream_backend *b);
void hw_upstream_mark_ok(hw_upstream_backend *b);
void hw_upstream_conn_acquire(hw_upstream_backend *b);
void hw_upstream_conn_release(hw_upstream_backend *b);

// Per-worker idle keepalive fd pool.
void hw_up_keepalive_init(hw_up_keepalive_pool *kp, int max_idle, uint64_t idle_ttl_ms);
void hw_up_keepalive_set_loop(hw_up_keepalive_pool *kp, hw_loop *loop);
// Pop a live idle fd connected to `addr`, or return -1 on miss. Evicts expired or closed fds.
int hw_up_keepalive_get(hw_up_keepalive_pool *kp, const struct sockaddr *addr, socklen_t addr_len);
// Park an idle fd connected to `addr`. Evicts the oldest slot if full; closes `fd` on error.
int hw_up_keepalive_put(hw_up_keepalive_pool *kp, int fd, const struct sockaddr *addr, socklen_t addr_len);
// Close every parked fd and empty the pool.
void hw_up_keepalive_drain(hw_up_keepalive_pool *kp);

// Serialize an HTTP/1.1 upstream request head into `out[0..cap)`.
// Strips spoofable client X-Real-IP / X-Forwarded-For / X-Forwarded-Proto / X-Forwarded-Host /
// Forwarded headers and hop-by-hop headers, stamps verified `client_ip`, applies `set_headers`
// overrides (expanding $remote_addr, $proxy_add_x_forwarded_for, $host, $http_host, $scheme,
// $request_uri, $http_upgrade, $connection_upgrade), and emits Upgrade / Connection: upgrade
// for WebSocket pass-through. Returns bytes written (excluding NUL), or 0 on error/overflow.
size_t hw_upstream_format_request(const hw_http_request *req, const char *upstream_path, const char *client_ip,
                                  const char *scheme, const hw_proxy_header *set_headers, int set_header_count,
                                  int keepalive, char *out, size_t cap);

#endif
