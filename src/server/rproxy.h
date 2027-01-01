/*
 * server/rproxy.h - non-blocking HTTP/1.1 and WebSocket/HMR reverse proxy session.
 *
 * Runs on a single worker's hw_loop. Connects to a backend selected from an hw_upstream_pool
 * (reusing idle sockets from an optional hw_up_keepalive_pool, with passive failover retries on
 * connect errors before any response byte is sent), formats the upstream HTTP/1.1 request via
 * hw_upstream_format_request(), streams request and response bodies with low-latency backpressure
 * (proxy_buffering off), switches to raw bidirectional pass-through on HTTP 101 Switching
 * Protocols, and returns clean idle upstream sockets to the keepalive pool on completion.
 *
 * Ownership: the caller owns client_fd (hw_rproxy registers it on loop while active and detaches
 * it before invoking on_done or in hw_rproxy_abort/free, but never calls close(client_fd)).
 */
#ifndef HOLYWISP_SERVER_RPROXY_H
#define HOLYWISP_SERVER_RPROXY_H

#include "holywisp/loop.h"
#include "holywisp/ws.h"

#include "upstream.h"

#include <stddef.h>
#include <stdint.h>

#define HW_RPROXY_DEFAULT_MAX_BODY   (64ULL * 1024ULL * 1024ULL) // 64 MiB
#define HW_RPROXY_DEFAULT_CONNECT_MS 5000ULL
#define HW_RPROXY_DEFAULT_READ_MS    60000ULL
#define HW_RPROXY_DEFAULT_WRITE_MS   60000ULL
#define HW_RPROXY_DEFAULT_BUF_HIGH   (64U * 1024U) // 64 KiB backpressure watermark (proxy_buffering off)

typedef struct hw_rproxy hw_rproxy;
struct hw_tls_tcp_ctx;
struct hw_tls_tcp_conn;

// Invoked once on the loop thread when the proxy session finishes or fails.
// All fds and timers owned by rp are already detached before this callback runs, so the caller
// may call hw_rproxy_free(rp) directly inside on_done.
// `status` is 0 on clean completion (response forwarded, synthetic HTTP error sent, or upgraded
// tunnel closed cleanly), or a negative HW_ERR_* code on mid-stream I/O/timeout failure.
typedef void (*hw_rproxy_done_cb)(hw_rproxy *rp, int status, void *ud);

typedef struct hw_rproxy_opts {
	hw_loop *loop;
	hw_upstream_table *upstreams;  // optional refcounted table owning `pool` (held for session life)
	hw_upstream_pool *pool;        // upstream backend pool (must outlive session)
	hw_up_keepalive_pool *ka_pool; // optional per-worker idle keepalive pool (may be NULL)
	int client_fd;                 // non-blocking client socket; caller retains close() ownership
	const hw_http_request *req;    // parsed HTTP/1.1 request head
	const uint8_t *initial_body;   // optional body/ws bytes already read past request head
	size_t initial_body_len;
	const char *upstream_path; // optional rewritten request target (NULL = use req->path)
	const char *path_override; // optional rewritten request target taking precedence over upstream_path
	const char *client_ip;     // verified client IP for X-Real-IP / X-Forwarded-For / IP-hash LB
	const char *scheme;        // "http" or "https" (NULL = "http")
	const hw_proxy_header *set_headers;
	int set_header_count;
	uint64_t max_body_size;             // 0 = HW_RPROXY_DEFAULT_MAX_BODY (64 MiB)
	uint64_t connect_timeout_ms;        // 0 = HW_RPROXY_DEFAULT_CONNECT_MS
	uint64_t read_timeout_ms;           // 0 = HW_RPROXY_DEFAULT_READ_MS
	uint64_t write_timeout_ms;          // 0 = HW_RPROXY_DEFAULT_WRITE_MS
	size_t buf_high_water;              // 0 = HW_RPROXY_DEFAULT_BUF_HIGH
	int max_retries;                    // 0 = auto (pool->backend_count, capped at 4)
	int disable_keepalive;              // 1 = send Connection: close upstream and never park fd
	int client_keepalive;               // 1 = emit Connection: keep-alive when response framing permits reuse
	int use_tls;                        // 1 = wrap upstream TCP socket in TLS (proxy_pass https://...)
	const char *tls_sni;                // optional SNI hostname for upstream TLS
	struct hw_tls_tcp_ctx *tls_ctx;     // optional shared TLS client context
	const char *extra_resp_headers;     // optional pre-formatted "Name: Value\r\n" response headers
	struct hw_tls_tcp_conn *client_tls; // optional server-side TLS state owning client_fd
	int external_client_fd;             // 1: caller keeps client_fd registered on loop and forwards events via
	                                    // hw_rproxy_on_client_event
	unsigned initial_client_events;     // initial loop mask already armed on client_fd when external_client_fd=1
	int external_timeout;               // 1: caller polls hw_rproxy_check_timeout() periodically (skips heap timer)
	struct hw_rproxy **freelist;        // optional per-worker object freelist
	int *freelist_n;
	hw_rproxy_done_cb on_done;
	void *ud;
} hw_rproxy_opts;

// Start a non-blocking reverse proxy session on opts->loop.
// Returns the session handle on success, or NULL on invalid arguments or allocation failure.
// on_done is never invoked synchronously before hw_rproxy_start returns.
hw_rproxy *hw_rproxy_start(const hw_rproxy_opts *opts);

// Deliver a loop event for client_fd when opts->external_client_fd was set.
void hw_rproxy_on_client_event(hw_rproxy *rp, unsigned events);

// Immediately tear down all loop watchers, timers, and upstream sockets without invoking on_done.
void hw_rproxy_abort(hw_rproxy *rp);

// Abort if still active and release all memory owned by rp. Safe with NULL.
void hw_rproxy_free(hw_rproxy *rp);

// Release all pooled hw_rproxy objects linked via opts->freelist on worker shutdown.
void hw_rproxy_freelist_drain(hw_rproxy *head);

// Periodic idle timeout check when opts->external_timeout is set.
void hw_rproxy_check_timeout(hw_rproxy *rp, uint64_t now_ms);

// Nonzero if rp paused reading from client_fd (e.g. pipelined bytes or TLS).
int hw_rproxy_client_read_paused(const hw_rproxy *rp);

// Session inspection helpers (valid until hw_rproxy_free).
int hw_rproxy_status_code(const hw_rproxy *rp);
int hw_rproxy_upgraded(const hw_rproxy *rp);
uint64_t hw_rproxy_last_activity_ms(const hw_rproxy *rp);
int hw_rproxy_ws_close_sent(const hw_rproxy *rp);
// Send an RFC 6455 close frame (e.g. 1001 Going Away) on an upgraded WebSocket client socket
// during graceful drain. Returns 1 if sent, 0 if deferred (queued bytes when !force) or already sent,
// or -1 if not an active upgraded WebSocket.
int hw_rproxy_ws_close(hw_rproxy *rp, uint16_t code, const char *reason, int force);
uint64_t hw_rproxy_bytes_in(const hw_rproxy *rp);
uint64_t hw_rproxy_bytes_out(const hw_rproxy *rp);
int hw_rproxy_retries(const hw_rproxy *rp);
int hw_rproxy_client_reusable(const hw_rproxy *rp);
size_t hw_rproxy_initial_consumed(const hw_rproxy *rp);

#endif
