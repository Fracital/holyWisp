/*
 * server/rproxy.c - non-blocking HTTP/1.1 and WebSocket/HMR reverse proxy session.
 */
#include "rproxy.h"

#include "holywisp/buf.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"

#include "hdr_norm.h"
#include "tls_tcp.h"

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/uio.h>

#define RPROXY_REQ_HEAD_INLINE    2048U
#define RPROXY_EXTRA_HDR_INLINE   512U
#define RPROXY_REQ_HEAD_CAP       16384U
#define RPROXY_MAX_RESP_HEAD      16384U
#define RPROXY_READ_CHUNK         (32U * 1024U)
#define RPROXY_MAX_RETRIES        4
#define RPROXY_SPLICE_THRESH      (64ULL * 1024ULL)
#define RPROXY_SPLICE_PIPE_WANT   (256U * 1024U)
#define RPROXY_SPLICE_PIPE_MIN    (64U * 1024U)
#define RPROXY_TLS_PIPE_CACHE     16
#define RPROXY_TLS_PIPE_MAX       32
#define RPROXY_TLS_OBJ_MAX        64
#define RPROXY_SPLICE_RETRY_MS    2000ULL
#define RPROXY_CB_SLOTS           64U
#define RPROXY_CB_FAIL_THRESH     3U
#define RPROXY_CB_COOLDOWN_MS     5000ULL
#define RPROXY_CB_MAX_COOLDOWN_MS 30000ULL

enum rproxy_state {
	RPROXY_INIT = 0,
	RPROXY_CONNECTING,
	RPROXY_TLS_HANDSHAKE,
	RPROXY_PROXYING,
	RPROXY_TUNNEL,
	RPROXY_DRAIN_CLIENT,
	RPROXY_DONE
};

enum rproxy_body_mode {
	BODY_NONE = 0,
	BODY_CL,
	BODY_CHUNKED,
	BODY_EOF
};

enum chunk_state {
	CHUNK_SIZE_START = 0,
	CHUNK_SIZE_HEX,
	CHUNK_EXT,
	CHUNK_SIZE_LF,
	CHUNK_DATA,
	CHUNK_DATA_CR,
	CHUNK_DATA_LF,
	CHUNK_TRAILER_START,
	CHUNK_TRAILER_LINE,
	CHUNK_TRAILER_LINE_LF,
	CHUNK_TRAILER_FINAL_LF,
	CHUNK_DONE,
	CHUNK_ERR
};

typedef struct chunk_scanner {
	enum chunk_state state;
	uint64_t rem;
} chunk_scanner;

struct hw_rproxy {
	hw_loop *loop;
	struct hw_rproxy *pool_next;
	struct hw_rproxy **freelist;
	int *freelist_n;
	hw_upstream_table *upstreams_ref; // holds pool/backend alive across live SIGHUP reload
	int upstreams_cached;             // 1: borrowed from g_rproxy_tls.ups_tbl (no atomic ref/unref)
	int from_tls_pool;                // 1: allocated via g_rproxy_tls fallback freelist
	hw_upstream_pool *pool;
	hw_up_keepalive_pool *ka_pool;
	hw_upstream_backend *backend;

	int client_fd;
	int client_registered;
	int external_client_fd;
	unsigned client_events;
	hw_tls_tcp_conn *client_tls;

	int up_fd;
	int up_registered;
	unsigned up_events;
	hw_tls_tcp_conn *up_tls;
	hw_tls_tcp_ctx *tls_ctx;
	int use_tls;
	char *extra_resp_headers;

	enum rproxy_state state;
	int starting; // 1 while inside hw_rproxy_start; defers on_done via done_timer

	// Formatted HTTP/1.1 request head (retained for connect/stale-keepalive retries).
	char *req_head;
	size_t req_head_len;
	size_t req_head_off;

	// Staged pipelined bytes for an upgrade request, held until upstream confirms 101.
	uint8_t *upgrade_buf;
	size_t upgrade_len;

	// Streaming buffers (bounded by buf_high_water for proxy_buffering off).
	hw_buf c2u;      // client -> upstream body/tunnel bytes
	hw_buf u2c;      // upstream -> client response/tunnel bytes
	hw_buf head_buf; // upstream response head staging buffer until CRLFCRLF
	size_t head_scanned;

	// Zero-copy relay pipe for bulk plaintext upstream->client bodies (> 64 KiB).
	int splice_pipe[2];
	size_t splice_pipe_size;
	size_t splice_pipe_pending;
	int splice_disabled;

	// Request body tracking.
	enum rproxy_body_mode req_body_mode;
	uint64_t req_body_rem;
	uint64_t req_body_received;
	uint64_t body_bytes_sent;
	chunk_scanner req_chunk;
	int req_body_done;
	int req_is_head;
	int req_is_upgrade;

	// Response head and body tracking.
	int resp_head_done;
	int resp_status;
	enum rproxy_body_mode resp_body_mode;
	uint64_t resp_body_rem;
	chunk_scanner resp_chunk;
	int resp_body_done;
	int resp_extra_bytes;
	uint64_t resp_bytes_received;
	uint64_t resp_bytes_sent;
	int up_keepalive;
	int up_reused;
	int up_force_fresh;
	int stale_ka_retried;
	int upgraded;
	int ws_close_sent;
	int client_keepalive;
	int client_keepalive_sent;
	int sent_error;
	int client_trailing_lost;
	size_t initial_body_consumed;

	// EOF / error flags.
	int client_eof;
	int client_read_paused;
	int up_read_paused;
	int up_eof;
	int up_err;
	int last_fail_timeout;
	int last_errno;
	const char *fail_stage;
	char last_target[272];

	// Configuration & limits.
	uint64_t max_body_size;
	uint64_t connect_timeout_ms;
	uint64_t io_timeout_ms;
	uint64_t active_timeout_ms;
	size_t buf_high_water;
	int max_attempts;
	int attempts;
	int retries;
	int disable_keepalive;
	int external_timeout;

	// Timers.
	uint64_t last_activity_ms;
	hw_timer *timer;
	hw_timer *done_timer;

	// Completion callback.
	hw_rproxy_done_cb on_done;
	void *ud;
	int done_status;
	int done_called;

	// Inline buffers kept at the end so hw_rproxy_start avoids zeroing them per request.
	char req_head_inline[RPROXY_REQ_HEAD_INLINE];
	char extra_resp_inline[RPROXY_EXTRA_HDR_INLINE];
	char tls_sni[256];
	char client_ip[64];
};

// Forward declarations for mutual recursion between event callbacks and state transitions.
static void rproxy_client_cb(hw_loop *loop, int fd, unsigned events, void *ud);
static void rproxy_up_cb(hw_loop *loop, int fd, unsigned events, void *ud);
static void rproxy_timer_cb(hw_loop *loop, void *ud);
static int rproxy_connect_next(hw_rproxy *rp);
static void rproxy_sync_events(hw_rproxy *rp);

// ---- Incremental HTTP/1.1 chunked transfer-encoding scanner ------------------------------------

static int hex_val(uint8_t c) {
	if (c >= '0' && c <= '9') return (int)(c - '0');
	if (c >= 'a' && c <= 'f') return (int)(c - 'a') + 10;
	if (c >= 'A' && c <= 'F') return (int)(c - 'A') + 10;
	return -1;
}

// Advance chunked framing over data[0..len). Returns bytes consumed up to CHUNK_DONE (or len).
static size_t chunk_scan(chunk_scanner *cs, const uint8_t *data, size_t len) {
	size_t i = 0;
	while (i < len && cs->state != CHUNK_DONE && cs->state != CHUNK_ERR) {
		uint8_t c = data[i];
		switch (cs->state) {
		case CHUNK_SIZE_START: {
			int v = hex_val(c);
			if (v < 0) {
				cs->state = CHUNK_ERR;
				return i;
			}
			cs->rem = (uint64_t)v;
			cs->state = CHUNK_SIZE_HEX;
			i++;
			break;
		}
		case CHUNK_SIZE_HEX: {
			int v = hex_val(c);
			if (v >= 0) {
				if (cs->rem > (UINT64_MAX - (uint64_t)v) / 16ULL) {
					cs->state = CHUNK_ERR;
					return i;
				}
				cs->rem = (cs->rem << 4) | (uint64_t)v;
				i++;
			} else if (c == ';') {
				cs->state = CHUNK_EXT;
				i++;
			} else if (c == '\r') {
				cs->state = CHUNK_SIZE_LF;
				i++;
			} else {
				cs->state = CHUNK_ERR;
				return i;
			}
			break;
		}
		case CHUNK_EXT:
			if (c == '\r') {
				cs->state = CHUNK_SIZE_LF;
			} else if (c == '\n') {
				cs->state = CHUNK_ERR;
				return i;
			}
			i++;
			break;
		case CHUNK_SIZE_LF:
			if (c != '\n') {
				cs->state = CHUNK_ERR;
				return i;
			}
			cs->state = (cs->rem == 0) ? CHUNK_TRAILER_START : CHUNK_DATA;
			i++;
			break;
		case CHUNK_DATA: {
			size_t avail = len - i;
			size_t take = (cs->rem < (uint64_t)avail) ? (size_t)cs->rem : avail;
			cs->rem -= (uint64_t)take;
			i += take;
			if (cs->rem == 0) cs->state = CHUNK_DATA_CR;
			break;
		}
		case CHUNK_DATA_CR:
			if (c == '\r') {
				cs->state = CHUNK_DATA_LF;
				i++;
			} else {
				cs->state = CHUNK_ERR;
				return i;
			}
			break;
		case CHUNK_DATA_LF:
			if (c != '\n') {
				cs->state = CHUNK_ERR;
				return i;
			}
			cs->state = CHUNK_SIZE_START;
			i++;
			break;
		case CHUNK_TRAILER_START:
			if (c == '\r') {
				cs->state = CHUNK_TRAILER_FINAL_LF;
				i++;
			} else if (c == '\n') {
				cs->state = CHUNK_ERR;
				return i;
			} else {
				cs->state = CHUNK_TRAILER_LINE;
				i++;
			}
			break;
		case CHUNK_TRAILER_LINE:
			if (c == '\r') {
				cs->state = CHUNK_TRAILER_LINE_LF;
			} else if (c == '\n') {
				cs->state = CHUNK_ERR;
				return i;
			}
			i++;
			break;
		case CHUNK_TRAILER_LINE_LF:
			if (c != '\n') {
				cs->state = CHUNK_ERR;
				return i;
			}
			cs->state = CHUNK_TRAILER_START;
			i++;
			break;
		case CHUNK_TRAILER_FINAL_LF:
			if (c != '\n') {
				cs->state = CHUNK_ERR;
				return i;
			}
			cs->state = CHUNK_DONE;
			i++;
			break;
		case CHUNK_DONE:
		case CHUNK_ERR:
			return i;
		}
	}
	return i;
}

// ---- Header & integer helpers -----------------------------------------------------------------

static const uint8_t RP_ASCII_LOWER_LUT[256] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
    0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,
    0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f,
    0x40, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',
    'p',  'q',  'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x5b, 0x5c, 0x5d, 0x5e, 0x5f,
    0x60, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',
    'p',  'q',  'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x7b, 0x7c, 0x7d, 0x7e, 0x7f,
    0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f,
    0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f,
    0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf,
    0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf,
    0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xcb, 0xcc, 0xcd, 0xce, 0xcf,
    0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf,
    0xe0, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xed, 0xee, 0xef,
    0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
};

static inline int rp_eq_ci_lit_lc(const char *a, const char *lit_lc, size_t len) {
	for (size_t i = 0; i < len; i++) {
		if (RP_ASCII_LOWER_LUT[(unsigned char)a[i]] != (unsigned char)lit_lc[i]) return 0;
	}
	return 1;
}

static inline int rp_eq_ci_cstr_lc(const char *a, const char *lit_lc, size_t len) {
	return rp_eq_ci_lit_lc(a, lit_lc, len) && a[len] == '\0';
}

static inline size_t rp_fmt_u32(char *dst, uint32_t v) {
	char tmp[10];
	size_t n = 0;
	do {
		tmp[n++] = (char)('0' + (v % 10U));
		v /= 10U;
	} while (v != 0);
	for (size_t i = 0; i < n; i++) dst[i] = tmp[n - 1 - i];
	return n;
}

static int parse_u64_strict(const char *s, size_t len, uint64_t *out) {
	while (len > 0 && (*s == ' ' || *s == '\t')) {
		s++;
		len--;
	}
	while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) len--;
	if (len == 0) return -1;

	uint64_t v = 0;
	for (size_t i = 0; i < len; i++) {
		if (s[i] < '0' || s[i] > '9') return -1;
		uint64_t d = (uint64_t)(s[i] - '0');
		if (v > (UINT64_MAX - d) / 10ULL) return -1;
		v = v * 10ULL + d;
	}
	*out = v;
	return 0;
}

// ---- Resource & lifecycle management ----------------------------------------------------------

static inline uint64_t rproxy_now_ms(const hw_rproxy *rp) {
	if (rp && rp->loop) {
		uint64_t us = hw_loop_now_us(rp->loop);
		if (us > 0) return us / 1000ULL;
	}
	return hw_now_ms();
}

// ---- Passive circuit-breaker cooldown table (per-backend fail_count + cooldown_until_ms) ------

typedef struct rproxy_cb_entry {
	_Atomic uintptr_t key;
	_Atomic uint32_t fail_count;
	_Atomic uint64_t cooldown_until_ms;
} rproxy_cb_entry;

static rproxy_cb_entry g_rproxy_cb[RPROXY_CB_SLOTS];

static size_t rproxy_cb_hash(const hw_upstream_backend *b) {
	uintptr_t v = (uintptr_t)b;
	v ^= v >> 16;
	v *= (uintptr_t)0x45d9f3bU;
	v ^= v >> 16;
	return (size_t)(v & (RPROXY_CB_SLOTS - 1U));
}

static rproxy_cb_entry *rproxy_cb_lookup(const hw_upstream_backend *b, int create) {
	if (!b) return NULL;
	uintptr_t k = (uintptr_t)b;
	size_t idx = rproxy_cb_hash(b);
	for (size_t probe = 0; probe < 8; probe++) {
		rproxy_cb_entry *e = &g_rproxy_cb[(idx + probe) & (RPROXY_CB_SLOTS - 1U)];
		uintptr_t cur = atomic_load_explicit(&e->key, memory_order_acquire);
		if (cur == k) return e;
		if (cur == 0 && create) {
			uintptr_t expected = 0;
			if (atomic_compare_exchange_strong_explicit(&e->key, &expected, k, memory_order_acq_rel,
			                                            memory_order_acquire)) {
				return e;
			}
			if (expected == k) return e;
		}
	}
	if (!create) return NULL;
	// Evict primary slot on full probe chain.
	rproxy_cb_entry *e = &g_rproxy_cb[idx];
	atomic_store_explicit(&e->fail_count, 0, memory_order_relaxed);
	atomic_store_explicit(&e->cooldown_until_ms, 0, memory_order_relaxed);
	atomic_store_explicit(&e->key, k, memory_order_release);
	return e;
}

static int rproxy_cb_in_cooldown(const hw_upstream_backend *b, uint64_t now_ms) {
	if (!b || b->max_fails == 0) return 0;
	rproxy_cb_entry *e = rproxy_cb_lookup(b, 0);
	if (!e) return 0;
	uint64_t until = atomic_load_explicit(&e->cooldown_until_ms, memory_order_acquire);
	return (until > 0 && now_ms < until) ? 1 : 0;
}

static void rproxy_cb_record_fail(hw_upstream_backend *b, uint64_t now_ms) {
	if (!b || b->max_fails == 0) return;
	rproxy_cb_entry *e = rproxy_cb_lookup(b, 1);
	if (!e) return;
	uint32_t fails = atomic_fetch_add_explicit(&e->fail_count, 1, memory_order_acq_rel) + 1U;
	uint32_t thresh = (b->max_fails > 0 && (uint32_t)b->max_fails < RPROXY_CB_FAIL_THRESH) ? (uint32_t)b->max_fails
	                                                                                       : RPROXY_CB_FAIL_THRESH;
	if (fails >= thresh) {
		uint32_t exp = fails - thresh;
		if (exp > 3U) exp = 3U;
		uint64_t base_ms = (b->fail_timeout_s > 0) ? (uint64_t)b->fail_timeout_s * 1000ULL : RPROXY_CB_COOLDOWN_MS;
		if (base_ms > RPROXY_CB_COOLDOWN_MS) base_ms = RPROXY_CB_COOLDOWN_MS;
		uint64_t cd = base_ms << exp;
		if (cd > RPROXY_CB_MAX_COOLDOWN_MS) cd = RPROXY_CB_MAX_COOLDOWN_MS;
		atomic_store_explicit(&e->cooldown_until_ms, now_ms + cd, memory_order_release);
	}
}

static void rproxy_cb_record_ok(hw_upstream_backend *b) {
	if (!b) return;
	rproxy_cb_entry *e = rproxy_cb_lookup(b, 0);
	if (!e) return;
	if (atomic_load_explicit(&e->fail_count, memory_order_relaxed) != 0) {
		atomic_store_explicit(&e->fail_count, 0, memory_order_relaxed);
	}
	if (atomic_load_explicit(&e->cooldown_until_ms, memory_order_relaxed) != 0) {
		atomic_store_explicit(&e->cooldown_until_ms, 0, memory_order_release);
	}
}

// ---- Per-worker thread-local pools (splice pipes, fallback hw_rproxy freelist, upstream ref) --

typedef struct rproxy_pipe_slot {
	int fd[2];
	size_t size;
} rproxy_pipe_slot;

typedef struct rproxy_tls_pool {
	rproxy_pipe_slot pipes[RPROXY_TLS_PIPE_CACHE];
	int pipe_n;
	int pipes_open;
	hw_rproxy *rp_free;
	int rp_free_n;
	hw_upstream_table *ups_tbl;
	uint32_t ups_active;
	int registered; // 0 = unregistered, 1 = key registered, 2 = tearing down
} rproxy_tls_pool;

static _Thread_local rproxy_tls_pool g_rproxy_tls;
static pthread_once_t g_rproxy_tls_once = PTHREAD_ONCE_INIT;
static pthread_key_t g_rproxy_tls_key;

static void rproxy_tls_drain(rproxy_tls_pool *p) {
	for (int i = 0; i < p->pipe_n; i++) {
		close(p->pipes[i].fd[0]);
		close(p->pipes[i].fd[1]);
	}
	if (p->pipes_open >= p->pipe_n) {
		p->pipes_open -= p->pipe_n;
	} else {
		p->pipes_open = 0;
	}
	p->pipe_n = 0;
	while (p->rp_free) {
		hw_rproxy *next = p->rp_free->pool_next;
		free(p->rp_free);
		p->rp_free = next;
	}
	p->rp_free_n = 0;
	if (p->ups_tbl && p->ups_active == 0) {
		hw_upstream_table_unref(p->ups_tbl);
		p->ups_tbl = NULL;
	}
}

static void rproxy_tls_dtor(void *ptr) {
	rproxy_tls_pool *p = ptr;
	p->registered = 2;
	rproxy_tls_drain(p);
}

static void rproxy_tls_key_init(void) {
	pthread_key_create(&g_rproxy_tls_key, rproxy_tls_dtor);
}

static inline void rproxy_tls_ensure(void) {
	if (__builtin_expect(g_rproxy_tls.registered == 0, 0)) {
		pthread_once(&g_rproxy_tls_once, rproxy_tls_key_init);
		if (pthread_setspecific(g_rproxy_tls_key, &g_rproxy_tls) == 0) {
			g_rproxy_tls.registered = 1;
		}
	}
}

static inline void rproxy_copy_str(char *dst, size_t cap, const char *src) {
	size_t n = strlen(src);
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

// ---- Zero-copy splice pipe helpers for bulk plaintext upstream->client bodies -----------------

static _Atomic uint64_t g_rproxy_splice_retry_ms = 0;

static void rproxy_splice_close(hw_rproxy *rp) {
	if (rp->splice_pipe[0] >= 0) {
		if (rp->splice_pipe_pending == 0 && rp->splice_pipe[1] >= 0 && g_rproxy_tls.registered == 1 &&
		    g_rproxy_tls.pipe_n < RPROXY_TLS_PIPE_CACHE) {
			rproxy_pipe_slot *slot = &g_rproxy_tls.pipes[g_rproxy_tls.pipe_n++];
			slot->fd[0] = rp->splice_pipe[0];
			slot->fd[1] = rp->splice_pipe[1];
			slot->size = rp->splice_pipe_size;
		} else {
			close(rp->splice_pipe[0]);
			if (rp->splice_pipe[1] >= 0) close(rp->splice_pipe[1]);
			if (g_rproxy_tls.pipes_open > 0) g_rproxy_tls.pipes_open--;
		}
		rp->splice_pipe[0] = -1;
		rp->splice_pipe[1] = -1;
		rp->splice_pipe_size = 0;
		rp->splice_pipe_pending = 0;
	}
}

static int rproxy_splice_open(hw_rproxy *rp) {
	if (rp->splice_pipe[0] >= 0) return 0;
	if (rp->splice_disabled) return -1;
	rproxy_tls_ensure();
	if (g_rproxy_tls.pipe_n > 0) {
		rproxy_pipe_slot *slot = &g_rproxy_tls.pipes[--g_rproxy_tls.pipe_n];
		rp->splice_pipe[0] = slot->fd[0];
		rp->splice_pipe[1] = slot->fd[1];
		rp->splice_pipe_size = slot->size;
		rp->splice_pipe_pending = 0;
		return 0;
	}
	uint64_t now = rproxy_now_ms(rp);
	uint64_t retry_ms = atomic_load_explicit(&g_rproxy_splice_retry_ms, memory_order_relaxed);
	if (now < retry_ms) return -1;
	if (g_rproxy_tls.pipes_open >= RPROXY_TLS_PIPE_MAX) return -1;

	int fds[2] = {-1, -1};
	size_t psz = 0;
	if (hw_sys_relay_pipe(fds, RPROXY_SPLICE_PIPE_WANT, RPROXY_SPLICE_PIPE_MIN, &psz) != 0) {
		if (errno == ENOTSUP) rp->splice_disabled = 1;
		atomic_store_explicit(&g_rproxy_splice_retry_ms, now + RPROXY_SPLICE_RETRY_MS, memory_order_relaxed);
		return -1;
	}
	rp->splice_pipe[0] = fds[0];
	rp->splice_pipe[1] = fds[1];
	rp->splice_pipe_size = psz;
	rp->splice_pipe_pending = 0;
	g_rproxy_tls.pipes_open++;
	return 0;
}

static inline int rproxy_can_splice(const hw_rproxy *rp) {
	return (!rp->splice_disabled && !rp->use_tls && !rp->up_tls && !rp->client_tls && rp->state == RPROXY_PROXYING &&
	        rp->resp_head_done && !rp->resp_body_done && rp->resp_body_mode == BODY_CL &&
	        rp->resp_body_rem > RPROXY_SPLICE_THRESH);
}

static void rproxy_cancel_timer(hw_rproxy *rp) {
	rp->active_timeout_ms = 0;
	if (rp->timer) {
		hw_loop_cancel_timer(rp->loop, rp->timer);
		rp->timer = NULL;
	}
}

static void rproxy_arm_timer(hw_rproxy *rp, uint64_t delay_ms) {
	rproxy_cancel_timer(rp);
	if (delay_ms == 0) return;
	if (rp->external_timeout && delay_ms >= 10000ULL &&
	    (rp->state == RPROXY_PROXYING || rp->state == RPROXY_TUNNEL || rp->state == RPROXY_DRAIN_CLIENT)) {
		rp->active_timeout_ms = delay_ms;
		return;
	}
	rp->timer = hw_loop_add_timer(rp->loop, delay_ms, 0, rproxy_timer_cb, rp);
}

static inline ssize_t rproxy_client_send(hw_rproxy *rp, const void *buf, size_t len) {
	if (rp->client_tls) return hw_tls_tcp_write(rp->client_tls, buf, len);
	return hw_sys_send(rp->client_fd, buf, len, HW_MSG_NOSIGNAL);
}

static inline ssize_t rproxy_client_recv(hw_rproxy *rp, void *buf, size_t len, int flags) {
	if (rp->client_tls) return hw_tls_tcp_read(rp->client_tls, buf, len);
	return hw_sys_recv(rp->client_fd, buf, len, flags);
}

static void rproxy_detach_client(hw_rproxy *rp) {
	if (rp->client_registered && rp->client_fd >= 0) {
		if (!rp->external_client_fd) hw_loop_del_fd(rp->loop, rp->client_fd);
		rp->client_registered = 0;
		rp->client_events = 0;
	}
}

// Detach and either park (when park_keepalive != 0 and eligible) or close up_fd.
static void rproxy_release_upstream(hw_rproxy *rp, int park_keepalive) {
	int fd = rp->up_fd;
	rp->up_fd = -1;

	hw_tls_tcp_conn *up_tls = rp->up_tls;
	rp->up_tls = NULL;
	if (up_tls) hw_tls_tcp_free(up_tls);

	hw_upstream_backend *b = rp->backend;
	rp->backend = NULL;

	int will_park = (fd >= 0 && park_keepalive && rp->ka_pool && b && b->resolved && rp->up_keepalive &&
	                 !rp->disable_keepalive && !rp->req_is_upgrade && !rp->upgraded && rp->req_body_done &&
	                 rp->body_bytes_sent == 0 && !rp->up_err && !rp->up_eof && !rp->resp_extra_bytes);
	int pooled_loop = (will_park && rp->ka_pool->loop == rp->loop && rp->up_registered);

	if (rp->up_registered && fd >= 0) {
		if (pooled_loop) {
			if (!hw_loop_has_edge() && rp->up_events != HW_EV_READ) hw_loop_mod_fd(rp->loop, fd, HW_EV_READ);
		} else if (will_park) {
			hw_loop_del_fd(rp->loop, fd);
		} else {
			hw_loop_forget_fd(rp->loop, fd);
		}
		rp->up_registered = 0;
		rp->up_events = 0;
		rp->up_read_paused = 0;
	}

	if (fd >= 0) {
		if (will_park) {
			hw_up_keepalive_put(rp->ka_pool, fd, (const struct sockaddr *)&b->addr, b->addr_len);
		} else {
			close(fd);
		}
	}

	if (b) hw_upstream_conn_release(b);
}

static void rproxy_done_timer_cb(hw_loop *loop, void *ud) {
	(void)loop;
	hw_rproxy *rp = ud;
	rp->done_timer = NULL;
	if (rp->done_called) return;
	rp->done_called = 1;
	if (rp->on_done) rp->on_done(rp, rp->done_status, rp->ud);
}

static void rproxy_finish(hw_rproxy *rp, int status) {
	if (rp->state == RPROXY_DONE) return;
	rp->state = RPROXY_DONE;
	rp->done_status = status;

	rproxy_cancel_timer(rp);
	rproxy_splice_close(rp);
	rproxy_detach_client(rp);
	if (rp->upgraded && rp->client_fd >= 0) shutdown(rp->client_fd, SHUT_WR);
	rproxy_release_upstream(rp, status == 0 && rp->resp_body_done);

	if (rp->starting) {
		// Never invoke on_done synchronously before hw_rproxy_start() returns.
		if (!rp->done_timer && rp->on_done) {
			rp->done_timer = hw_loop_add_timer(rp->loop, 0, 0, rproxy_done_timer_cb, rp);
		}
		return;
	}

	if (!rp->done_called) {
		rp->done_called = 1;
		if (rp->on_done) rp->on_done(rp, status, rp->ud);
	}
}

static void rproxy_set_fail(hw_rproxy *rp, const char *stage, int err) {
	rp->fail_stage = stage;
	rp->last_errno = err;
}

static void rproxy_note_target(hw_rproxy *rp, const hw_upstream_backend *b) {
	if (!b || !b->host[0]) {
		memcpy(rp->last_target, "none:0", 7);
		return;
	}
	size_t hlen = strlen(b->host);
	// Reserve room for ":65535\0" (7 bytes).
	if (hlen > sizeof(rp->last_target) - 7) hlen = sizeof(rp->last_target) - 7;
	memcpy(rp->last_target, b->host, hlen);
	rp->last_target[hlen] = ':';
	size_t plen = rp_fmt_u32(rp->last_target + hlen + 1, (uint32_t)b->port);
	rp->last_target[hlen + 1 + plen] = '\0';
}

static int extra_has_hdr_lc(const char *hdrs, const char *name_lc, size_t nlen) {
	if (!hdrs || !*hdrs) return 0;
	const char *p = hdrs;
	while (*p) {
		if (rp_eq_ci_lit_lc(p, name_lc, nlen) && p[nlen] == ':') return 1;
		const char *nl = strchr(p, '\n');
		if (!nl) break;
		p = nl + 1;
	}
	return 0;
}

static size_t rp_build_error_resp(char *resp, size_t cap, int code, const char *reason, const char *extra) {
	static const char pfx[] = "HTTP/1.1 ";
	static const char ct[] = "\r\nContent-Type: text/plain; charset=utf-8\r\n";
	static const char xcto[] = "X-Content-Type-Options: nosniff\r\n";
	static const char cl[] = "Content-Length: ";
	static const char tail[] = "\r\nConnection: close\r\n\r\n";

	size_t rlen = strlen(reason);
	char body[128];
	size_t blen = rp_fmt_u32(body, (uint32_t)code);
	if (blen + 1 + rlen + 1 > sizeof(body)) rlen = sizeof(body) - blen - 2;
	body[blen++] = ' ';
	memcpy(body + blen, reason, rlen);
	blen += rlen;
	body[blen++] = '\n';

	size_t elen = (extra && extra[0]) ? strlen(extra) : 0;
	int need_xcto = !(elen > 0 && extra_has_hdr_lc(extra, "x-content-type-options", 22));
	char code_s[10];
	size_t codelen = rp_fmt_u32(code_s, (uint32_t)code);
	char blen_s[10];
	size_t blens = rp_fmt_u32(blen_s, (uint32_t)blen);

	size_t need = (sizeof(pfx) - 1) + codelen + 1 + rlen + (sizeof(ct) - 1) + (need_xcto ? (sizeof(xcto) - 1) : 0) +
	              elen + (sizeof(cl) - 1) + blens + (sizeof(tail) - 1) + blen;
	if (need >= cap && elen > 0) {
		elen = 0;
		need_xcto = 1;
		need = (sizeof(pfx) - 1) + codelen + 1 + rlen + (sizeof(ct) - 1) + (sizeof(xcto) - 1) + (sizeof(cl) - 1) +
		       blens + (sizeof(tail) - 1) + blen;
	}
	if (need >= cap) return 0;

	char *p = resp;
	memcpy(p, pfx, sizeof(pfx) - 1);
	p += sizeof(pfx) - 1;
	memcpy(p, code_s, codelen);
	p += codelen;
	*p++ = ' ';
	memcpy(p, reason, rlen);
	p += rlen;
	memcpy(p, ct, sizeof(ct) - 1);
	p += sizeof(ct) - 1;
	if (need_xcto) {
		memcpy(p, xcto, sizeof(xcto) - 1);
		p += sizeof(xcto) - 1;
	}
	if (elen > 0) {
		memcpy(p, extra, elen);
		p += elen;
	}
	memcpy(p, cl, sizeof(cl) - 1);
	p += sizeof(cl) - 1;
	memcpy(p, blen_s, blens);
	p += blens;
	memcpy(p, tail, sizeof(tail) - 1);
	p += sizeof(tail) - 1;
	memcpy(p, body, blen);
	p += blen;
	return (size_t)(p - resp);
}

// Queue a synthetic HTTP/1.1 error reply to client_fd when no upstream bytes have been sent yet.
static void rproxy_send_error(hw_rproxy *rp, int code, const char *reason) {
	if (code >= 500) {
		const char *target = rp->last_target[0] ? rp->last_target : "none:0";
		int err = rp->last_errno;
		HW_WARN("rproxy", "%d %s stage=%s target=%s attempt=%d/%d reused=%d errno=%d (%s)", code, reason,
		        rp->fail_stage ? rp->fail_stage : "unknown", target, rp->attempts, rp->max_attempts, rp->up_reused, err,
		        err ? strerror(err) : "none");
	}
	rproxy_release_upstream(rp, 0);
	if (rp->resp_bytes_sent > 0) {
		rproxy_finish(rp, HW_ERR_IO);
		return;
	}

	const char *extra = (rp->extra_resp_headers && rp->extra_resp_headers[0]) ? rp->extra_resp_headers : "";
	char resp[4096];
	size_t rlen = rp_build_error_resp(resp, sizeof(resp), code, reason, extra);
	if (rlen == 0) {
		rproxy_finish(rp, HW_ERR_IO);
		return;
	}

	hw_buf_clear(&rp->u2c);
	if (hw_buf_append(&rp->u2c, resp, rlen) != 0) {
		rproxy_finish(rp, HW_ERR_NOMEM);
		return;
	}

	rp->resp_status = code;
	rp->sent_error = 1;
	rp->client_keepalive_sent = 0;
	rp->state = RPROXY_DRAIN_CLIENT;
	rproxy_arm_timer(rp, rp->io_timeout_ms);

	// Try immediate flush; if it completes, finish cleanly.
	while (hw_buf_avail(&rp->u2c) > 0) {
		ssize_t n = rproxy_client_send(rp, hw_buf_head(&rp->u2c), hw_buf_avail(&rp->u2c));
		if (n > 0) {
			hw_buf_consume(&rp->u2c, (size_t)n);
			rp->resp_bytes_sent += (uint64_t)n;
		} else if (n < 0 && errno == EINTR) {
			continue;
		} else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			rproxy_sync_events(rp);
			return;
		} else {
			rproxy_finish(rp, HW_ERR_IO);
			return;
		}
	}

	rproxy_finish(rp, 0);
}

// ---- Loop event synchronization ---------------------------------------------------------------

static void rproxy_sync_events(hw_rproxy *rp) {
	if (rp->state == RPROXY_DONE) return;

	if (rp->client_registered && rp->client_fd >= 0) {
		if (rp->external_client_fd && hw_loop_has_edge()) {
			// Caller keeps HW_EV_READ | HW_EV_WRITE | HW_EV_EDGE armed on client_fd: zero epoll_ctl needed.
			int want_rd = (rp->state != RPROXY_DRAIN_CLIENT && !rp->client_eof && !rp->client_read_paused &&
			               !(rp->req_is_upgrade && !rp->upgraded) && hw_buf_avail(&rp->c2u) < rp->buf_high_water);
			if (!want_rd) {
				rp->client_events &= ~HW_EV_READ;
			} else if (!(rp->client_events & HW_EV_READ)) {
				rp->client_events |= HW_EV_READ;
				hw_loop_defer_fd(rp->loop, rp->client_fd, HW_EV_READ);
			}
		} else {
			unsigned want = rp->external_client_fd ? HW_EV_EDGE : 0U;
			if (!hw_loop_has_edge() || !rp->external_client_fd) want = 0U;
			if (hw_buf_avail(&rp->u2c) > 0 || rp->splice_pipe_pending > 0) want |= HW_EV_WRITE;
			if (rp->state != RPROXY_DRAIN_CLIENT && !rp->client_eof && !rp->client_read_paused &&
			    !(rp->req_is_upgrade && !rp->upgraded) && hw_buf_avail(&rp->c2u) < rp->buf_high_water) {
				want |= HW_EV_READ;
			}
			if (rp->client_tls && hw_tls_tcp_want_write(rp->client_tls)) want |= HW_EV_WRITE;
			if (want != rp->client_events) {
				rp->client_events = want;
				hw_loop_mod_fd(rp->loop, rp->client_fd, want);
			}
		}
	}

	if (rp->up_registered && rp->up_fd >= 0) {
		size_t queued = hw_buf_avail(&rp->u2c) + rp->splice_pipe_pending;
		size_t hi = rp->splice_pipe[0] >= 0 ? rp->splice_pipe_size : rp->buf_high_water;
		if (hw_loop_has_edge()) {
			int backpressured = ((rp->state == RPROXY_PROXYING || rp->state == RPROXY_TUNNEL) && !rp->up_eof &&
			                     !rp->resp_body_done && queued >= hi);
			if (backpressured) {
				rp->up_read_paused = 1;
			} else if (rp->up_read_paused && !rp->up_eof && !rp->resp_body_done) {
				rp->up_read_paused = 0;
				hw_loop_defer_fd(rp->loop, rp->up_fd, HW_EV_READ);
			}
		} else {
			unsigned want = 0;
			if (rp->state == RPROXY_CONNECTING) {
				want = HW_EV_WRITE;
			} else if (rp->state == RPROXY_TLS_HANDSHAKE) {
				want = (rp->up_tls && hw_tls_tcp_want_write(rp->up_tls)) ? HW_EV_WRITE : HW_EV_READ;
			} else if (rp->state == RPROXY_PROXYING || rp->state == RPROXY_TUNNEL) {
				if (rp->req_head_off < rp->req_head_len || hw_buf_avail(&rp->c2u) > 0) want |= HW_EV_WRITE;
				if (!rp->up_eof && !rp->resp_body_done && queued < hi) {
					want |= HW_EV_READ;
				}
				if (rp->up_tls) {
					if (hw_tls_tcp_want_write(rp->up_tls)) want |= HW_EV_WRITE;
					if (hw_tls_tcp_want_read(rp->up_tls)) want |= HW_EV_READ;
				}
			}
			if (want != rp->up_events) {
				rp->up_events = want;
				hw_loop_mod_fd(rp->loop, rp->up_fd, want);
			}
		}
	}
}

// ---- Upstream response body framing tracker ---------------------------------------------------

static size_t rproxy_track_resp_body(hw_rproxy *rp, const uint8_t *data, size_t len) {
	if (len == 0) return 0;
	if (rp->state == RPROXY_TUNNEL) return len;
	if (rp->resp_body_done) {
		rp->resp_extra_bytes = 1;
		return 0;
	}

	if (rp->resp_body_mode == BODY_CL) {
		if ((uint64_t)len >= rp->resp_body_rem) {
			size_t keep = (size_t)rp->resp_body_rem;
			if ((uint64_t)len > rp->resp_body_rem) rp->resp_extra_bytes = 1;
			rp->resp_body_rem = 0;
			rp->resp_body_done = 1;
			return keep;
		}
		rp->resp_body_rem -= (uint64_t)len;
		return len;
	}
	if (rp->resp_body_mode == BODY_CHUNKED) {
		size_t used = chunk_scan(&rp->resp_chunk, data, len);
		if (rp->resp_chunk.state == CHUNK_DONE) {
			rp->resp_body_done = 1;
			if (used < len) rp->resp_extra_bytes = 1;
			return used;
		}
		if (rp->resp_chunk.state == CHUNK_ERR) {
			rp->up_keepalive = 0;
			rp->resp_body_mode = BODY_EOF;
			return len;
		}
		return used;
	}
	return len;
}

// ---- Flushing helpers -------------------------------------------------------------------------

// Returns 1 if rp finished (caller must return immediately), 0 otherwise.
static int rproxy_flush_client(hw_rproxy *rp) {
	while (hw_buf_avail(&rp->u2c) > 0) {
		ssize_t n = rproxy_client_send(rp, hw_buf_head(&rp->u2c), hw_buf_avail(&rp->u2c));
		if (n > 0) {
			hw_buf_consume(&rp->u2c, (size_t)n);
			rp->resp_bytes_sent += (uint64_t)n;
			rp->last_activity_ms = rproxy_now_ms(rp);
		} else if (n < 0 && errno == EINTR) {
			continue;
		} else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			break;
		} else {
			rproxy_finish(rp, HW_ERR_IO);
			return 1;
		}
	}

	if (hw_buf_avail(&rp->u2c) == 0 && rp->splice_pipe_pending > 0 && rp->splice_pipe[0] >= 0) {
		while (rp->splice_pipe_pending > 0) {
			int more = (!rp->resp_body_done && rp->resp_body_rem > 0) ? 1 : 0;
			ssize_t n = hw_sys_splice(rp->splice_pipe[0], rp->client_fd, rp->splice_pipe_pending, more);
			if (n > 0) {
				rp->splice_pipe_pending -= (size_t)n;
				rp->resp_bytes_sent += (uint64_t)n;
				rp->last_activity_ms = rproxy_now_ms(rp);
			} else if (n < 0 && errno == EINTR) {
				continue;
			} else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
				break;
			} else if (n < 0 && (errno == EINVAL || errno == ENOSYS)) {
				// client_fd is not spliceable (e.g., non-TCP socket): drain pipe into u2c and disable splice.
				rp->splice_disabled = 1;
				while (rp->splice_pipe_pending > 0) {
					size_t take = rp->splice_pipe_pending;
					if (take > RPROXY_READ_CHUNK) take = RPROXY_READ_CHUNK;
					if (hw_buf_reserve(&rp->u2c, take) != 0) {
						rproxy_finish(rp, HW_ERR_NOMEM);
						return 1;
					}
					ssize_t rn = read(rp->splice_pipe[0], hw_buf_tail(&rp->u2c), take);
					if (rn > 0) {
						hw_buf_commit(&rp->u2c, (size_t)rn);
						rp->splice_pipe_pending -= (size_t)rn;
					} else if (rn < 0 && errno == EINTR) {
						continue;
					} else {
						rproxy_finish(rp, HW_ERR_IO);
						return 1;
					}
				}
				rproxy_splice_close(rp);
				return rproxy_flush_client(rp);
			} else {
				rproxy_finish(rp, HW_ERR_IO);
				return 1;
			}
		}
	}

	if (hw_buf_avail(&rp->u2c) == 0 && rp->splice_pipe_pending == 0) {
		hw_buf_shrink(&rp->u2c, RPROXY_READ_CHUNK);
		if (rp->state == RPROXY_DRAIN_CLIENT) {
			rproxy_finish(rp, 0);
			return 1;
		}
		if (rp->state == RPROXY_TUNNEL && rp->up_eof) {
			rproxy_finish(rp, 0);
			return 1;
		}
	}
	return 0;
}

// Retry on another backend (or fresh socket after stale keepalive) if no response byte arrived.
// Returns 1 if rp finished or reconnected (caller must return immediately).
static int rproxy_retry_or_fail(hw_rproxy *rp, int timed_out) {
	int was_reused = rp->up_reused;
	hw_upstream_backend *b = rp->backend;

	rp->up_err = 1;
	rp->last_fail_timeout = timed_out;
	rproxy_release_upstream(rp, 0);

	// Do not penalize backend health for a closed idle keepalive socket.
	if (b && !was_reused) {
		hw_upstream_mark_fail(b);
		rproxy_cb_record_fail(b, rproxy_now_ms(rp));
	}

	int can_retry = (rp->resp_bytes_received == 0 && rp->resp_bytes_sent == 0 && rp->body_bytes_sent == 0);
	if (was_reused && !rp->stale_ka_retried && can_retry) {
		rp->stale_ka_retried = 1;
		rp->up_force_fresh = 1;
		if (rp->attempts > 0) rp->attempts--;
		rp->req_head_off = 0;
		rp->head_scanned = 0;
		hw_buf_clear(&rp->head_buf);
		rp->up_err = 0;
		rp->up_eof = 0;
		rproxy_connect_next(rp);
		return 1;
	}
	if (can_retry && rp->attempts < rp->max_attempts) {
		rp->req_head_off = 0;
		rp->head_scanned = 0;
		hw_buf_clear(&rp->head_buf);
		rp->up_err = 0;
		rp->up_eof = 0;
		if (!was_reused) rp->retries++;
		rproxy_connect_next(rp);
		return 1;
	}

	if (rp->resp_bytes_sent == 0) {
		if (timed_out) {
			rproxy_send_error(rp, 504, "Gateway Timeout");
		} else {
			rproxy_send_error(rp, 502, "Bad Gateway");
		}
	} else {
		rproxy_finish(rp, timed_out ? HW_ERR_TIMEOUT : HW_ERR_IO);
	}
	return 1;
}

static ssize_t rproxy_up_send(hw_rproxy *rp, const void *buf, size_t len) {
	if (rp->up_tls) return hw_tls_tcp_write(rp->up_tls, buf, len);
	return hw_sys_send(rp->up_fd, buf, len, HW_MSG_NOSIGNAL);
}

static ssize_t rproxy_up_recv(hw_rproxy *rp, void *buf, size_t len) {
	if (rp->up_tls) return hw_tls_tcp_read(rp->up_tls, buf, len);
	return hw_sys_recv(rp->up_fd, buf, len, 0);
}

// Returns 1 if rp finished or retried (caller must return immediately), 0 otherwise.
static int rproxy_flush_up(hw_rproxy *rp) {
	if (rp->up_fd < 0 || (rp->state != RPROXY_PROXYING && rp->state != RPROXY_TUNNEL)) return 0;

	// Batch request head + initial body into one sendmsg when both are ready on a plaintext socket.
	if (!rp->up_tls && rp->req_head_off < rp->req_head_len && hw_buf_avail(&rp->c2u) > 0) {
		size_t hrem = rp->req_head_len - rp->req_head_off;
		size_t brem = hw_buf_avail(&rp->c2u);
		struct iovec iov[2];
		iov[0].iov_base = rp->req_head + rp->req_head_off;
		iov[0].iov_len = hrem;
		iov[1].iov_base = (void *)hw_buf_head(&rp->c2u);
		iov[1].iov_len = brem;
		struct msghdr msg;
		memset(&msg, 0, sizeof(msg));
		msg.msg_iov = iov;
		msg.msg_iovlen = 2;
		for (;;) {
			ssize_t n = hw_sys_sendmsg(rp->up_fd, &msg, HW_MSG_NOSIGNAL);
			if (n > 0) {
				size_t sent = (size_t)n;
				rp->last_activity_ms = rproxy_now_ms(rp);
				if (sent < hrem) {
					rp->req_head_off += sent;
					return 0;
				}
				rp->req_head_off += hrem;
				sent -= hrem;
				if (sent > 0) {
					hw_buf_consume(&rp->c2u, sent);
					rp->body_bytes_sent += (uint64_t)sent;
				}
				break;
			}
			if (n < 0 && errno == EINTR) continue;
			if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
			rproxy_set_fail(rp, "send_req_head_body", n < 0 ? errno : 0);
			return rproxy_retry_or_fail(rp, 0);
		}
	}

	// First flush any remaining formatted HTTP/1.1 request head.
	while (rp->req_head_off < rp->req_head_len) {
		size_t rem = rp->req_head_len - rp->req_head_off;
		ssize_t n = rproxy_up_send(rp, rp->req_head + rp->req_head_off, rem);
		if (n > 0) {
			rp->req_head_off += (size_t)n;
			rp->last_activity_ms = rproxy_now_ms(rp);
		} else if (n < 0 && errno == EINTR) {
			continue;
		} else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			return 0;
		} else {
			rproxy_set_fail(rp, "send_req_head", n < 0 ? errno : 0);
			return rproxy_retry_or_fail(rp, 0);
		}
	}

	// Then flush queued request body or WebSocket/HMR tunnel bytes.
	while (hw_buf_avail(&rp->c2u) > 0) {
		ssize_t n = rproxy_up_send(rp, hw_buf_head(&rp->c2u), hw_buf_avail(&rp->c2u));
		if (n > 0) {
			hw_buf_consume(&rp->c2u, (size_t)n);
			rp->body_bytes_sent += (uint64_t)n;
			rp->last_activity_ms = rproxy_now_ms(rp);
		} else if (n < 0 && errno == EINTR) {
			continue;
		} else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			return 0;
		} else {
			rproxy_set_fail(rp, "send_req_body", n < 0 ? errno : 0);
			return rproxy_retry_or_fail(rp, 0);
		}
	}

	hw_buf_shrink(&rp->c2u, RPROXY_READ_CHUNK);

	if (rp->state == RPROXY_TUNNEL && rp->client_eof && rp->up_fd >= 0) {
		shutdown(rp->up_fd, SHUT_WR);
	}
	return 0;
}

// ---- Upstream & client read handlers ----------------------------------------------------------

static void rproxy_apply_head_meta(hw_rproxy *rp, const hw_rproxy_head_meta *meta) {
	rp->resp_status = meta->status;
	rp->up_keepalive = meta->up_keepalive;
	rp->client_keepalive_sent = meta->client_keepalive;
	if (rp->req_is_head || meta->status == 204 || meta->status == 304) {
		rp->resp_body_mode = BODY_NONE;
		rp->resp_body_done = 1;
	} else if (meta->te_chunked) {
		rp->resp_body_mode = BODY_CHUNKED;
		memset(&rp->resp_chunk, 0, sizeof(rp->resp_chunk));
		rp->resp_chunk.state = CHUNK_SIZE_START;
	} else if (meta->has_cl) {
		rp->resp_body_mode = BODY_CL;
		rp->resp_body_rem = meta->cl;
		if (meta->cl == 0) rp->resp_body_done = 1;
	} else {
		rp->resp_body_mode = BODY_EOF;
		rp->up_keepalive = 0;
	}
}

// Returns 1 if rp finished or retried (caller must return immediately), 0 otherwise.
static int rproxy_up_read(hw_rproxy *rp) {
	// Zero-alloc stack fast-path for typical HTTP/1.1 keep-alive backend response heads (<= 2 KiB).
	// Keeps initial recv small (2 KiB) so bulk responses leave ~254 KiB in the kernel for zero-copy
	// splice(), and uses scatter-gather sendmsg() to avoid copying the initial body tail.
	if (!rp->resp_head_done && hw_buf_avail(&rp->head_buf) == 0 && !rp->use_tls) {
		uint8_t rx[2048];
		ssize_t n = rproxy_up_recv(rp, rx, sizeof(rx));
		if (n > 0) {
			rp->resp_bytes_received += (uint64_t)n;
			rp->last_activity_ms = rproxy_now_ms(rp);
			size_t end = hw_http_head_end(rx, (size_t)n, 0);
			if (end > 0 && end <= 2048) {
				hw_rproxy_head_meta meta;
				int bad_framing = 0;
				size_t norm_len = 0;
				uint8_t out[4096];
				int keep_client_ok =
				    (rp->client_keepalive && !rp->client_eof && !rp->resp_extra_bytes && !rp->client_trailing_lost) ? 1
				                                                                                                    : 0;
				int hrc = hw_hdr_rewrite_rproxy_head(rx, end, rp->extra_resp_headers, rp->req_is_head,
				                                     rp->req_is_upgrade, keep_client_ok, out, sizeof(out), &norm_len,
				                                     &meta, &bad_framing);
				if (hrc < 0 && bad_framing) {
					rproxy_set_fail(rp, "resp_head_framing", 0);
					return rproxy_retry_or_fail(rp, 0);
				}
				if (hrc < 0 && !bad_framing) {
					rp->up_keepalive = 0;
					rproxy_set_fail(rp, "resp_head_rewrite", 0);
					rproxy_send_error(rp, 502, "Bad Gateway");
					return 1;
				}
				if (hrc == 0) {
					rproxy_apply_head_meta(rp, &meta);
					rp->resp_head_done = 1;
					if (rp->backend) {
						if (meta.status == 502 || meta.status == 503) {
							rproxy_cb_record_fail(rp->backend, rproxy_now_ms(rp));
						} else {
							hw_upstream_mark_ok(rp->backend);
							rproxy_cb_record_ok(rp->backend);
						}
					}
					size_t tail = (size_t)n - end;
					size_t keep = 0;
					if (tail > 0) {
						if (rp->resp_body_done) {
							rp->resp_extra_bytes = 1;
						} else {
							keep = rproxy_track_resp_body(rp, rx + end, tail);
						}
					}
					if (!rp->client_tls && keep > 0) {
						size_t total = norm_len + keep;
						size_t off = 0;
						int more = (!rp->resp_body_done && rp->resp_body_rem > 0) ? HW_MSG_MORE : 0;
						struct iovec iov[2];
						struct msghdr msg;
						memset(&msg, 0, sizeof(msg));
						msg.msg_iov = iov;
						while (off < total) {
							if (off < norm_len) {
								iov[0].iov_base = out + off;
								iov[0].iov_len = norm_len - off;
								iov[1].iov_base = rx + end;
								iov[1].iov_len = keep;
								msg.msg_iovlen = 2;
							} else {
								iov[0].iov_base = rx + end + (off - norm_len);
								iov[0].iov_len = total - off;
								msg.msg_iovlen = 1;
							}
							ssize_t sent = hw_sys_sendmsg(rp->client_fd, &msg, HW_MSG_NOSIGNAL | more);
							if (sent > 0) {
								off += (size_t)sent;
								rp->resp_bytes_sent += (uint64_t)sent;
								continue;
							}
							if (sent < 0 && errno == EINTR) continue;
							if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
							rproxy_finish(rp, HW_ERR_IO);
							return 1;
						}
						if (off == total) {
							if (rp->resp_body_done) {
								rproxy_release_upstream(rp, 1);
								rproxy_finish(rp, 0);
								return 1;
							}
							goto after_head_fast;
						}
						if (off < norm_len) {
							if (hw_buf_append(&rp->u2c, out + off, norm_len - off) != 0 ||
							    hw_buf_append(&rp->u2c, rx + end, keep) != 0) {
								rproxy_finish(rp, HW_ERR_NOMEM);
								return 1;
							}
						} else if (hw_buf_append(&rp->u2c, rx + end + (off - norm_len), total - off) != 0) {
							rproxy_finish(rp, HW_ERR_NOMEM);
							return 1;
						}
						if (rp->resp_body_done) {
							rproxy_release_upstream(rp, 1);
							rp->state = RPROXY_DRAIN_CLIENT;
							return 0;
						}
						goto after_head_fast;
					}
					if (norm_len + keep <= sizeof(out)) {
						if (keep > 0) memcpy(out + norm_len, rx + end, keep);
						size_t total = norm_len + keep;
						size_t off = 0;
						while (off < total) {
							ssize_t sent = rproxy_client_send(rp, out + off, total - off);
							if (sent > 0) {
								off += (size_t)sent;
								rp->resp_bytes_sent += (uint64_t)sent;
								continue;
							}
							if (sent < 0 && errno == EINTR) continue;
							if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
							rproxy_finish(rp, HW_ERR_IO);
							return 1;
						}
						if (off == total) {
							if (rp->resp_body_done) {
								rproxy_release_upstream(rp, 1);
								rproxy_finish(rp, 0);
								return 1;
							}
							goto after_head_fast;
						}
						if (hw_buf_append(&rp->u2c, out + off, total - off) != 0) {
							rproxy_finish(rp, HW_ERR_NOMEM);
							return 1;
						}
						if (rp->resp_body_done) {
							rproxy_release_upstream(rp, 1);
							rp->state = RPROXY_DRAIN_CLIENT;
							return 0;
						}
						goto after_head_fast;
					}
					if (hw_buf_append(&rp->u2c, out, norm_len) != 0 ||
					    (keep > 0 && hw_buf_append(&rp->u2c, rx + end, keep) != 0)) {
						rproxy_finish(rp, HW_ERR_NOMEM);
						return 1;
					}
					if (rproxy_flush_client(rp)) return 1;
					if (rp->resp_body_done) {
						rproxy_release_upstream(rp, 1);
						rp->state = RPROXY_DRAIN_CLIENT;
						if (hw_buf_avail(&rp->u2c) == 0) {
							rproxy_finish(rp, 0);
							return 1;
						}
						return 0;
					}
					goto after_head_fast;
				}
			}
			// Fallback to general loop for partial heads, >2 KiB heads, 1xx, or 101 upgrades.
			if (hw_buf_append(&rp->head_buf, rx, (size_t)n) != 0) {
				rproxy_finish(rp, HW_ERR_NOMEM);
				return 1;
			}
		} else if (n == 0) {
			rp->up_eof = 1;
			rproxy_set_fail(rp, "recv_resp_eof_fast", 0);
			return rproxy_retry_or_fail(rp, 0);
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			return 0;
		} else if (errno != EINTR) {
			rproxy_set_fail(rp, "recv_resp_err_fast", errno);
			return rproxy_retry_or_fail(rp, 0);
		}
	}

	if (!rp->resp_head_done) {
		for (;;) {
			if (hw_buf_avail(&rp->head_buf) == 0) {
				if (hw_buf_reserve(&rp->head_buf, 4096U) != 0) {
					rproxy_finish(rp, HW_ERR_NOMEM);
					return 1;
				}
			} else if (hw_buf_avail(&rp->head_buf) >= RPROXY_MAX_RESP_HEAD) {
				rproxy_set_fail(rp, "resp_head_too_large", 0);
				return rproxy_retry_or_fail(rp, 0);
			}
			// Fall through directly if head_buf was already seeded with a complete 1xx/101 head.
			size_t seeded_avail = hw_buf_avail(&rp->head_buf);
			ssize_t n = 0;
			int skip_recv = 0;
			size_t seeded_end = 0;
			if (seeded_avail > 0) {
				seeded_end = hw_http_head_end(hw_buf_head(&rp->head_buf), seeded_avail, 0);
				if (seeded_end > 0) skip_recv = 1;
			}
			if (!skip_recv) {
				size_t room = RPROXY_MAX_RESP_HEAD - seeded_avail;
				if (room > 4096U) room = 4096U;
				if (hw_buf_reserve(&rp->head_buf, room) != 0) {
					rproxy_finish(rp, HW_ERR_NOMEM);
					return 1;
				}
				n = rproxy_up_recv(rp, hw_buf_tail(&rp->head_buf), room);
			}
			if (skip_recv || n > 0) {
				if (!skip_recv) {
					hw_buf_commit(&rp->head_buf, (size_t)n);
					rp->resp_bytes_received += (uint64_t)n;
					rp->last_activity_ms = rproxy_now_ms(rp);
				}

				// Check if one or more complete heads arrived (handles 100 Continue + final head).
				while (!rp->resp_head_done) {
					size_t avail = hw_buf_avail(&rp->head_buf);
					size_t end =
					    seeded_end ? seeded_end : hw_http_head_end(hw_buf_head(&rp->head_buf), avail, rp->head_scanned);
					seeded_end = 0;
					if (end == 0) {
						rp->head_scanned = avail;
						break;
					}
					// Single-pass parse, framing check, Connection/Keep-Alive/Strip, extra_hdrs splice,
					// and normalization via hw_hdr_rewrite_rproxy_head (eliminates redundant pre-parse).
					uint8_t norm_head[RPROXY_MAX_RESP_HEAD + 256];
					hw_rproxy_head_meta meta;
					int bad_framing = 0;
					size_t norm_len = 0;
					int keep_client = (rp->client_keepalive && !rp->client_eof && !rp->resp_extra_bytes &&
					                   !rp->client_trailing_lost)
					                      ? 1
					                      : 0;
					int hrc = hw_hdr_rewrite_rproxy_head(hw_buf_head(&rp->head_buf), end, rp->extra_resp_headers,
					                                     rp->req_is_head, rp->req_is_upgrade, keep_client, norm_head,
					                                     sizeof(norm_head), &norm_len, &meta, &bad_framing);
					if (hrc < 0 && bad_framing) {
						rp->up_keepalive = 0;
						rproxy_set_fail(rp, "resp_head_parse", 0);
						return rproxy_retry_or_fail(rp, 0);
					}
					if (hrc < 0) {
						rp->up_keepalive = 0;
						rproxy_set_fail(rp, "resp_head_rewrite_slow", 0);
						rproxy_send_error(rp, 502, "Bad Gateway");
						return 1;
					}
					const uint8_t *emit_ptr = hw_buf_head(&rp->head_buf);
					size_t emit_len = end;
					int pr = 0;
					if (hrc == 1) {
						rp->resp_status = meta.status;
						if (meta.status == 101 && rp->req_is_upgrade) {
							rp->upgraded = 1;
							rp->up_keepalive = 0;
							rp->resp_body_mode = BODY_EOF;
							rp->resp_body_done = 0;
						} else {
							pr = 1;
						}
					} else {
						rproxy_apply_head_meta(rp, &meta);
						emit_ptr = norm_head;
						emit_len = norm_len;
						keep_client = meta.client_keepalive;
					}
					int head_deferred_send = 0;
					if (pr == 0 && !rp->upgraded && !rp->client_tls && hw_buf_avail(&rp->u2c) == 0 &&
					    rp->splice_pipe_pending == 0 && hw_buf_avail(&rp->head_buf) > end) {
						// Coalesce normalized final head + initial body tail into one sendmsg below.
						head_deferred_send = 1;
					} else if (hw_buf_avail(&rp->u2c) == 0 && rp->splice_pipe_pending == 0) {
						size_t off = 0;
						while (off < emit_len) {
							ssize_t sent = rproxy_client_send(rp, emit_ptr + off, emit_len - off);
							if (sent > 0) {
								off += (size_t)sent;
								rp->resp_bytes_sent += (uint64_t)sent;
								rp->last_activity_ms = rproxy_now_ms(rp);
								continue;
							}
							if (sent < 0 && errno == EINTR) continue;
							if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
							rproxy_finish(rp, HW_ERR_IO);
							return 1;
						}
						if (off < emit_len && hw_buf_append(&rp->u2c, emit_ptr + off, emit_len - off) != 0) {
							rproxy_finish(rp, HW_ERR_NOMEM);
							return 1;
						}
					} else if (hw_buf_append(&rp->u2c, emit_ptr, emit_len) != 0) {
						rproxy_finish(rp, HW_ERR_NOMEM);
						return 1;
					}
					if (pr == 0 && !rp->upgraded) rp->client_keepalive_sent = keep_client;
					hw_buf_consume(&rp->head_buf, end);
					rp->head_scanned = 0;

					if (pr == 1) {
						// Interim 1xx head forwarded; keep scanning for the final head.
						continue;
					}

					// Final head (or 101 Switching Protocols) received.
					rp->resp_head_done = 1;
					if (rp->backend) {
						if (rp->resp_status == 502 || rp->resp_status == 503) {
							rproxy_cb_record_fail(rp->backend, rproxy_now_ms(rp));
						} else {
							hw_upstream_mark_ok(rp->backend);
							rproxy_cb_record_ok(rp->backend);
						}
					}
					if (rp->upgraded) {
						rp->state = RPROXY_TUNNEL;
						rp->client_read_paused = 0;
						if (rp->upgrade_buf && rp->upgrade_len > 0) {
							if (hw_buf_append(&rp->c2u, rp->upgrade_buf, rp->upgrade_len) != 0) {
								rproxy_finish(rp, HW_ERR_NOMEM);
								return 1;
							}
							free(rp->upgrade_buf);
							rp->upgrade_buf = NULL;
							rp->upgrade_len = 0;
						}
					}

					// Forward any body or WebSocket frame bytes that arrived right behind the head.
					size_t tail = hw_buf_avail(&rp->head_buf);
					if (head_deferred_send) {
						const uint8_t *tptr = hw_buf_head(&rp->head_buf);
						size_t keep = 0;
						if (rp->resp_body_done) {
							rp->resp_extra_bytes = 1;
						} else {
							keep = rproxy_track_resp_body(rp, tptr, tail);
						}
						if (keep > 0) {
							size_t total = emit_len + keep;
							size_t off = 0;
							int more = (!rp->resp_body_done && rp->resp_body_rem > 0) ? HW_MSG_MORE : 0;
							struct iovec iov[2];
							struct msghdr msg;
							memset(&msg, 0, sizeof(msg));
							msg.msg_iov = iov;
							while (off < total) {
								if (off < emit_len) {
									iov[0].iov_base = (void *)(emit_ptr + off);
									iov[0].iov_len = emit_len - off;
									iov[1].iov_base = (void *)tptr;
									iov[1].iov_len = keep;
									msg.msg_iovlen = 2;
								} else {
									iov[0].iov_base = (void *)(tptr + (off - emit_len));
									iov[0].iov_len = total - off;
									msg.msg_iovlen = 1;
								}
								ssize_t sent = hw_sys_sendmsg(rp->client_fd, &msg, HW_MSG_NOSIGNAL | more);
								if (sent > 0) {
									off += (size_t)sent;
									rp->resp_bytes_sent += (uint64_t)sent;
									rp->last_activity_ms = rproxy_now_ms(rp);
									continue;
								}
								if (sent < 0 && errno == EINTR) continue;
								if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
								rproxy_finish(rp, HW_ERR_IO);
								return 1;
							}
							if (off < emit_len) {
								if (hw_buf_append(&rp->u2c, emit_ptr + off, emit_len - off) != 0 ||
								    hw_buf_append(&rp->u2c, tptr, keep) != 0) {
									rproxy_finish(rp, HW_ERR_NOMEM);
									return 1;
								}
							} else if (off < total && hw_buf_append(&rp->u2c, tptr + (off - emit_len), total - off) != 0) {
								rproxy_finish(rp, HW_ERR_NOMEM);
								return 1;
							}
						} else {
							size_t off = 0;
							while (off < emit_len) {
								ssize_t sent = rproxy_client_send(rp, emit_ptr + off, emit_len - off);
								if (sent > 0) {
									off += (size_t)sent;
									rp->resp_bytes_sent += (uint64_t)sent;
									rp->last_activity_ms = rproxy_now_ms(rp);
									continue;
								}
								if (sent < 0 && errno == EINTR) continue;
								if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
								rproxy_finish(rp, HW_ERR_IO);
								return 1;
							}
							if (off < emit_len && hw_buf_append(&rp->u2c, emit_ptr + off, emit_len - off) != 0) {
								rproxy_finish(rp, HW_ERR_NOMEM);
								return 1;
							}
						}
					} else if (tail > 0) {
						if (!rp->upgraded && rp->resp_body_done) {
							// Extra bytes behind HEAD/204/304/CL:0: do not forward or reuse socket.
							rp->resp_extra_bytes = 1;
						} else {
							size_t keep = rp->upgraded ? tail
							                           : rproxy_track_resp_body(rp, hw_buf_head(&rp->head_buf), tail);
							if (keep > 0 && hw_buf_append(&rp->u2c, hw_buf_head(&rp->head_buf), keep) != 0) {
								rproxy_finish(rp, HW_ERR_NOMEM);
								return 1;
							}
						}
					}
					hw_buf_free(&rp->head_buf);
				}

				if (rproxy_flush_client(rp)) return 1;
				if (rp->upgraded && hw_buf_avail(&rp->c2u) > 0) {
					if (rproxy_flush_up(rp)) return 1;
				}

				if (rp->resp_head_done && rp->resp_body_done) {
					rproxy_release_upstream(rp, 1);
					rp->state = RPROXY_DRAIN_CLIENT;
					if (hw_buf_avail(&rp->u2c) == 0 && rp->splice_pipe_pending == 0) {
						rproxy_finish(rp, 0);
						return 1;
					}
					return 0;
				}
				if (rp->resp_head_done) break;
			} else if (n == 0) {
				rp->up_eof = 1;
				rproxy_set_fail(rp, "recv_resp_eof", 0);
				return rproxy_retry_or_fail(rp, 0);
			} else if (errno == EINTR) {
				continue;
			} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
				return 0;
			} else {
				rproxy_set_fail(rp, "recv_resp_err", errno);
				return rproxy_retry_or_fail(rp, 0);
			}
		}
	}

after_head_fast:
	// Zero-copy splice fast-path for bulk plaintext Content-Length bodies (> 64 KiB).
	if (rproxy_can_splice(rp) && (rp->splice_pipe[0] >= 0 || rproxy_splice_open(rp) == 0)) {
		while (!rp->resp_body_done && !rp->up_eof && rp->splice_pipe[0] >= 0) {
			if (rp->splice_pipe_pending > 0 && hw_buf_avail(&rp->u2c) == 0) {
				if (rproxy_flush_client(rp)) return 1;
			}
			if (rp->splice_pipe_pending >= rp->splice_pipe_size) break;
			size_t room = rp->splice_pipe_size - rp->splice_pipe_pending;
			if ((uint64_t)room > rp->resp_body_rem) room = (size_t)rp->resp_body_rem;
			if (room == 0) break;

			ssize_t n = hw_sys_splice(rp->up_fd, rp->splice_pipe[1], room, 0);
			if (n > 0) {
				rp->resp_bytes_received += (uint64_t)n;
				rp->last_activity_ms = rproxy_now_ms(rp);
				rp->splice_pipe_pending += (size_t)n;
				rp->resp_body_rem -= (uint64_t)n;
				if (rp->resp_body_rem == 0) rp->resp_body_done = 1;

				if (rproxy_flush_client(rp)) return 1;

				if (rp->resp_body_done) {
					rproxy_release_upstream(rp, 1);
					rp->state = RPROXY_DRAIN_CLIENT;
					if (hw_buf_avail(&rp->u2c) == 0 && rp->splice_pipe_pending == 0) {
						rproxy_finish(rp, 0);
						return 1;
					}
					return 0;
				}
			} else if (n == 0) {
				rp->up_eof = 1;
				rproxy_release_upstream(rp, 0);
				rproxy_finish(rp, HW_ERR_CLOSED);
				return 1;
			} else if (errno == EINTR) {
				continue;
			} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
				break;
			} else if (errno == EINVAL || errno == ENOSYS) {
				// Non-spliceable descriptor pair: fall back cleanly to buffered copy path.
				rp->splice_disabled = 1;
				if (rp->splice_pipe_pending == 0) rproxy_splice_close(rp);
				break;
			} else {
				rproxy_release_upstream(rp, 0);
				rproxy_finish(rp, HW_ERR_IO);
				return 1;
			}
		}
		if (!rp->splice_disabled) {
			if (rp->splice_pipe_pending > 0 && hw_buf_avail(&rp->u2c) == 0) {
				if (rproxy_flush_client(rp)) return 1;
			}
			return 0;
		}
	}

	// Body or upgraded WebSocket/HMR tunnel streaming (proxy_buffering off).
	while (!rp->resp_body_done && !rp->up_eof && hw_buf_avail(&rp->u2c) < rp->buf_high_water) {
		size_t want = rp->buf_high_water - hw_buf_avail(&rp->u2c);
		if (want > RPROXY_READ_CHUNK) want = RPROXY_READ_CHUNK;
		if (hw_buf_reserve(&rp->u2c, want) != 0) {
			rproxy_finish(rp, HW_ERR_NOMEM);
			return 1;
		}
		uint8_t *dst = hw_buf_tail(&rp->u2c);
		ssize_t n = rproxy_up_recv(rp, dst, want);
		if (n > 0) {
			rp->resp_bytes_received += (uint64_t)n;
			rp->last_activity_ms = rproxy_now_ms(rp);

			size_t keep = (rp->state != RPROXY_TUNNEL) ? rproxy_track_resp_body(rp, dst, (size_t)n) : (size_t)n;
			if (keep > 0) hw_buf_commit(&rp->u2c, keep);

			if (rproxy_flush_client(rp)) return 1;

			if (rp->resp_body_done) {
				rproxy_release_upstream(rp, 1);
				rp->state = RPROXY_DRAIN_CLIENT;
				if (hw_buf_avail(&rp->u2c) == 0 && rp->splice_pipe_pending == 0) {
					rproxy_finish(rp, 0);
					return 1;
				}
				return 0;
			}
		} else if (n == 0) {
			rp->up_eof = 1;
			if (rp->state == RPROXY_TUNNEL || rp->resp_body_mode == BODY_EOF) {
				rproxy_release_upstream(rp, 0);
				rp->state = RPROXY_DRAIN_CLIENT;
				if (hw_buf_avail(&rp->u2c) == 0) {
					rproxy_finish(rp, 0);
					return 1;
				}
				return 0;
			}
			// Premature EOF before Content-Length or terminating chunk completed.
			rproxy_release_upstream(rp, 0);
			rproxy_finish(rp, HW_ERR_CLOSED);
			return 1;
		} else if (errno == EINTR) {
			continue;
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			break;
		} else {
			rproxy_release_upstream(rp, 0);
			rproxy_finish(rp, HW_ERR_IO);
			return 1;
		}
	}
	return 0;
}

// Returns 1 if rp finished (caller must return immediately), 0 otherwise.
static int rproxy_client_read(hw_rproxy *rp) {
	while (!rp->client_eof && !rp->client_read_paused && !(rp->req_is_upgrade && !rp->upgraded) &&
	       hw_buf_avail(&rp->c2u) < rp->buf_high_water) {
		size_t want = rp->buf_high_water - hw_buf_avail(&rp->c2u);
		if (want > RPROXY_READ_CHUNK) want = RPROXY_READ_CHUNK;

		if (rp->state != RPROXY_TUNNEL && rp->req_body_done && !rp->req_is_upgrade) {
			if (rp->client_tls) {
				// SSL_read cannot peek without consuming buffered records; pause client reads until reset.
				rp->client_read_paused = 1;
				return 0;
			}
			// Request body is complete; probe with a 1-byte peek only to detect client disconnect.
			uint8_t probe = 0;
			ssize_t pn = hw_sys_recv(rp->client_fd, &probe, 1, MSG_PEEK);
			if (pn == 0) {
				rp->client_eof = 1;
				rproxy_finish(rp, HW_ERR_CLOSED);
				return 1;
			}
			if (pn > 0) {
				// Pipelined bytes for a subsequent request: pause client reads until done.
				rp->client_read_paused = 1;
			} else if (pn < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
				rproxy_finish(rp, HW_ERR_IO);
				return 1;
			}
			return 0;
		}

		if (rp->state != RPROXY_TUNNEL && rp->req_body_mode == BODY_CL) {
			if (rp->req_body_rem == 0) {
				rp->req_body_done = 1;
				continue;
			}
			if ((uint64_t)want > rp->req_body_rem) want = (size_t)rp->req_body_rem;
		}

		if (hw_buf_reserve(&rp->c2u, want) != 0) {
			rproxy_finish(rp, HW_ERR_NOMEM);
			return 1;
		}
		uint8_t *dst = hw_buf_tail(&rp->c2u);
		ssize_t n = rproxy_client_recv(rp, dst, want, 0);
		if (n > 0) {
			rp->last_activity_ms = rproxy_now_ms(rp);
			if (rp->state != RPROXY_TUNNEL && !rp->req_is_upgrade) {
				rp->req_body_received += (uint64_t)n;
				if (rp->req_body_received > rp->max_body_size) {
					rproxy_send_error(rp, 413, "Content Too Large");
					return 1;
				}
				if (rp->req_body_mode == BODY_CL) {
					rp->req_body_rem -= (uint64_t)n;
					if (rp->req_body_rem == 0) rp->req_body_done = 1;
				} else if (rp->req_body_mode == BODY_CHUNKED) {
					size_t used = chunk_scan(&rp->req_chunk, dst, (size_t)n);
					if (rp->req_chunk.state == CHUNK_DONE) {
						rp->req_body_done = 1;
						if (used < (size_t)n) {
							// Never forward unframed trailing bytes past terminating chunk.
							n = (ssize_t)used;
							rp->disable_keepalive = 1;
							rp->client_read_paused = 1;
							rp->client_trailing_lost = 1;
						}
					} else if (rp->req_chunk.state == CHUNK_ERR) {
						rproxy_send_error(rp, 400, "Bad Request");
						return 1;
					}
				}
			}
			hw_buf_commit(&rp->c2u, (size_t)n);
			if (rproxy_flush_up(rp)) return 1;
		} else if (n == 0) {
			rp->client_eof = 1;
			if (rp->state == RPROXY_TUNNEL) {
				if (hw_buf_avail(&rp->c2u) == 0 && rp->up_fd >= 0) shutdown(rp->up_fd, SHUT_WR);
				return 0;
			}
			rproxy_finish(rp, HW_ERR_CLOSED);
			return 1;
		} else if (errno == EINTR) {
			continue;
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			break;
		} else {
			rproxy_finish(rp, HW_ERR_IO);
			return 1;
		}
	}
	return 0;
}

// ---- Event loop callbacks ---------------------------------------------------------------------

static void rproxy_client_cb(hw_loop *loop, int fd, unsigned events, void *ud) {
	(void)loop;
	(void)fd;
	hw_rproxy *rp = ud;
	if (rp->state == RPROXY_DONE) return;

	if (events & HW_EV_ERROR) {
		rproxy_finish(rp, HW_ERR_IO);
		return;
	}
	if (events & HW_EV_WRITE) {
		if (rproxy_flush_client(rp)) return;
	}
	if ((events & (HW_EV_READ | HW_EV_HUP | HW_EV_RDHUP)) && rp->state != RPROXY_DRAIN_CLIENT) {
		if (rproxy_client_read(rp)) return;
	}
	rproxy_sync_events(rp);
}

void hw_rproxy_on_client_event(hw_rproxy *rp, unsigned events) {
	if (!rp || rp->state == RPROXY_DONE) return;
	rproxy_client_cb(rp->loop, rp->client_fd, events, rp);
}

static int rproxy_drive_tls_handshake(hw_rproxy *rp) {
	if (!rp->up_tls) {
		rp->up_tls = hw_tls_tcp_client_connect(rp->tls_ctx, rp->up_fd, rp->tls_sni[0] ? rp->tls_sni : NULL);
		if (!rp->up_tls) {
			rproxy_set_fail(rp, "tls_connect", errno);
			rproxy_retry_or_fail(rp, 0);
			return 1;
		}
	}
	int hrc = hw_tls_tcp_handshake(rp->up_tls);
	if (hrc == 1) {
		rp->state = RPROXY_PROXYING;
		rp->last_activity_ms = rproxy_now_ms(rp);
		rproxy_arm_timer(rp, rp->io_timeout_ms);
		if (rproxy_flush_up(rp)) return 1;
		rproxy_sync_events(rp);
		return 0;
	}
	if (hrc == 0) {
		rp->state = RPROXY_TLS_HANDSHAKE;
		rproxy_sync_events(rp);
		return 0;
	}
	rproxy_set_fail(rp, "tls_handshake", errno);
	rproxy_retry_or_fail(rp, 0);
	return 1;
}

static void rproxy_up_cb(hw_loop *loop, int fd, unsigned events, void *ud) {
	(void)loop;
	hw_rproxy *rp = ud;
	if (rp->state == RPROXY_DONE) return;

	if (rp->state == RPROXY_CONNECTING) {
		int so_err = 0;
		socklen_t so_len = (socklen_t)sizeof(so_err);
		if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &so_len) != 0) so_err = errno;
		if (so_err != 0 || (events & (HW_EV_ERROR | HW_EV_HUP))) {
			rproxy_set_fail(rp, "connect_async", so_err);
			rproxy_retry_or_fail(rp, 0);
			return;
		}

		// Non-blocking connect succeeded.
		if (rp->backend) hw_upstream_mark_ok(rp->backend);
		if (rp->use_tls) {
			rproxy_drive_tls_handshake(rp);
			return;
		}
		rp->state = RPROXY_PROXYING;
		rp->last_activity_ms = rproxy_now_ms(rp);
		rproxy_arm_timer(rp, rp->io_timeout_ms);

		if (rproxy_flush_up(rp)) return;
		rproxy_sync_events(rp);
		return;
	}

	if (rp->state == RPROXY_TLS_HANDSHAKE) {
		if (events & (HW_EV_ERROR | HW_EV_HUP)) {
			rproxy_set_fail(rp, "tls_handshake_ev", 0);
			rproxy_retry_or_fail(rp, 0);
			return;
		}
		rproxy_drive_tls_handshake(rp);
		return;
	}

	if (events & HW_EV_ERROR) {
		if (!rp->resp_head_done && rp->resp_bytes_received == 0) {
			int so_err = 0;
			socklen_t so_len = (socklen_t)sizeof(so_err);
			if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &so_len) != 0) so_err = errno;
			rproxy_set_fail(rp, "up_ev_error", so_err);
			rproxy_retry_or_fail(rp, 0);
		} else {
			rproxy_release_upstream(rp, 0);
			rproxy_finish(rp, HW_ERR_IO);
		}
		return;
	}

	if (events & HW_EV_WRITE) {
		if (rproxy_flush_up(rp)) return;
	}
	if (events & (HW_EV_READ | HW_EV_HUP | HW_EV_RDHUP)) {
		if (rproxy_up_read(rp)) return;
	}
	rproxy_sync_events(rp);
}

static void rproxy_timer_cb(hw_loop *loop, void *ud) {
	(void)loop;
	hw_rproxy *rp = ud;
	rp->timer = NULL;
	if (rp->state == RPROXY_DONE) return;

	if (rp->state == RPROXY_CONNECTING || rp->state == RPROXY_TLS_HANDSHAKE) {
		rproxy_set_fail(rp, "connect_timeout", ETIMEDOUT);
		rproxy_retry_or_fail(rp, 1);
		return;
	}

	uint64_t now = rproxy_now_ms(rp);
	uint64_t deadline = rp->last_activity_ms + rp->io_timeout_ms;
	if (now < deadline) {
		rproxy_arm_timer(rp, deadline - now);
		return;
	}

	if (rp->resp_bytes_sent == 0 && rp->state != RPROXY_DRAIN_CLIENT) {
		if (rp->backend) rproxy_cb_record_fail(rp->backend, now);
		rproxy_set_fail(rp, "io_timeout", ETIMEDOUT);
		rproxy_send_error(rp, 504, "Gateway Timeout");
	} else {
		rproxy_finish(rp, HW_ERR_TIMEOUT);
	}
}

void hw_rproxy_check_timeout(hw_rproxy *rp, uint64_t now_ms) {
	if (!rp || rp->state == RPROXY_DONE || !rp->external_timeout || rp->timer || rp->active_timeout_ms == 0) return;
	uint64_t deadline = rp->last_activity_ms + rp->active_timeout_ms;
	if (now_ms < deadline) return;
	if (rp->resp_bytes_sent == 0 && rp->state != RPROXY_DRAIN_CLIENT) {
		if (rp->backend) rproxy_cb_record_fail(rp->backend, now_ms);
		rproxy_set_fail(rp, "external_timeout", ETIMEDOUT);
		rproxy_send_error(rp, 504, "Gateway Timeout");
	} else {
		rproxy_finish(rp, HW_ERR_TIMEOUT);
	}
}

int hw_rproxy_client_read_paused(const hw_rproxy *rp) {
	return rp ? rp->client_read_paused : 0;
}

// ---- Backend selection & connect with automatic failover --------------------------------------

static int rproxy_connect_next(hw_rproxy *rp) {
	uint64_t now_ms = rproxy_now_ms(rp);
	while (rp->attempts < rp->max_attempts) {
		hw_upstream_backend *b = hw_upstream_pick(rp->pool, rp->client_ip);
		if (!b) break;

		// Passive circuit-breaker cooldown: skip a backend in cooldown if another healthy backend exists.
		if (rp->pool->backend_count > 1 && rproxy_cb_in_cooldown(b, now_ms)) {
			hw_upstream_backend *alt = NULL;
			int max_probes = rp->pool->backend_count;
			for (int p = 0; p < max_probes; p++) {
				hw_upstream_backend *cand = hw_upstream_pick(rp->pool, rp->client_ip);
				if (cand && !rproxy_cb_in_cooldown(cand, now_ms)) {
					alt = cand;
					break;
				}
			}
			if (alt) b = alt;
		}

		if (!b->resolved && hw_upstream_backend_resolve(b) != 0) {
			rproxy_note_target(rp, b);
			rproxy_set_fail(rp, "resolve", errno);
			hw_upstream_mark_fail(b);
			rproxy_cb_record_fail(b, now_ms);
			rp->attempts++;
			rp->retries++;
			continue;
		}

		rp->attempts++;
		rp->backend = b;
		rproxy_note_target(rp, b);
		hw_upstream_conn_acquire(b);

		// Try reusing a warm idle keepalive fd for non-upgrade HTTP/1.1 requests without a body.
		int fd = -1;
		if (!rp->disable_keepalive && !rp->req_is_upgrade && !rp->up_force_fresh && rp->req_body_mode == BODY_NONE &&
		    rp->ka_pool) {
			fd = hw_up_keepalive_get(rp->ka_pool, (const struct sockaddr *)&b->addr, b->addr_len);
		}

		if (fd >= 0) {
			int pooled_loop = (rp->ka_pool && rp->ka_pool->loop == rp->loop);
			unsigned up_ev = hw_loop_has_edge() ? (HW_EV_READ | HW_EV_WRITE | HW_EV_EDGE) : HW_EV_READ;
			rp->up_fd = fd;
			rp->up_reused = 1;
			rp->state = RPROXY_PROXYING;
			rp->last_activity_ms = rproxy_now_ms(rp);
			if (pooled_loop) {
				hw_loop_rebind_fd(rp->loop, fd, rproxy_up_cb, rp);
				rp->up_registered = 1;
				rp->up_events = up_ev;
			}
			if (rproxy_flush_up(rp)) return 0;
			if (!pooled_loop) {
				if (!hw_loop_has_edge() && (rp->req_head_off < rp->req_head_len || hw_buf_avail(&rp->c2u) > 0)) {
					up_ev |= HW_EV_WRITE;
				}
				if (hw_loop_add_fd(rp->loop, fd, up_ev, rproxy_up_cb, rp) != 0) {
					rproxy_set_fail(rp, "loop_add_reused", errno);
					rproxy_release_upstream(rp, 0);
					rproxy_send_error(rp, 502, "Bad Gateway");
					return -1;
				}
				rp->up_registered = 1;
				rp->up_events = up_ev;
			}
			rproxy_arm_timer(rp, rp->io_timeout_ms);
			rproxy_sync_events(rp);
			return 0;
		}

		fd = hw_sys_socket(b->addr.ss_family, SOCK_STREAM, 0, 1);
		if (fd < 0) {
			rproxy_set_fail(rp, "socket", errno);
			rproxy_release_upstream(rp, 0);
			rproxy_send_error(rp, 502, "Bad Gateway");
			return -1;
		}

		int one = 1;
		setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

		int rc = hw_sys_connect(fd, (const struct sockaddr *)&b->addr, b->addr_len);
		if (rc == 0) {
			unsigned up_ev = hw_loop_has_edge() ? (HW_EV_READ | HW_EV_WRITE | HW_EV_EDGE) : (HW_EV_READ | HW_EV_WRITE);
			rp->up_fd = fd;
			rp->up_reused = 0;
			hw_upstream_mark_ok(b);
			rp->last_activity_ms = rproxy_now_ms(rp);
			if (hw_loop_add_fd(rp->loop, fd, up_ev, rproxy_up_cb, rp) != 0) {
				rproxy_set_fail(rp, "loop_add_connected", errno);
				rproxy_release_upstream(rp, 0);
				rproxy_send_error(rp, 502, "Bad Gateway");
				return -1;
			}
			rp->up_registered = 1;
			rp->up_events = up_ev;
			if (rp->use_tls) {
				rproxy_arm_timer(rp, rp->connect_timeout_ms);
				rproxy_drive_tls_handshake(rp);
				return 0;
			}
			rp->state = RPROXY_PROXYING;
			rproxy_arm_timer(rp, rp->io_timeout_ms);
			if (rproxy_flush_up(rp)) return 0;
			rproxy_sync_events(rp);
			return 0;
		}

		if (errno == EINPROGRESS) {
			unsigned up_ev = hw_loop_has_edge() ? (HW_EV_READ | HW_EV_WRITE | HW_EV_EDGE) : HW_EV_WRITE;
			rp->up_fd = fd;
			rp->up_reused = 0;
			rp->state = RPROXY_CONNECTING;
			if (hw_loop_add_fd(rp->loop, fd, up_ev, rproxy_up_cb, rp) != 0) {
				rproxy_set_fail(rp, "loop_add_connecting", errno);
				rproxy_release_upstream(rp, 0);
				rproxy_send_error(rp, 502, "Bad Gateway");
				return -1;
			}
			rp->up_registered = 1;
			rp->up_events = up_ev;
			rproxy_arm_timer(rp, rp->connect_timeout_ms);
			rproxy_sync_events(rp);
			return 0;
		}

		// Immediate connect error (e.g. ECONNREFUSED on loopback): mark failed and fail over.
		rproxy_set_fail(rp, "connect_sync", errno);
		close(fd);
		rp->backend = NULL;
		hw_upstream_conn_release(b);
		hw_upstream_mark_fail(b);
		rproxy_cb_record_fail(b, now_ms);
		if (rp->attempts < rp->max_attempts) rp->retries++;
	}

	if (rp->last_fail_timeout) {
		rproxy_send_error(rp, 504, "Gateway Timeout");
	} else {
		rproxy_send_error(rp, 502, "Bad Gateway");
	}
	return -1;
}

// ---- Public API -------------------------------------------------------------------------------

hw_rproxy *hw_rproxy_start(const hw_rproxy_opts *opts) {
	if (!opts || !opts->loop || !opts->pool || opts->client_fd < 0 || !opts->req) return NULL;

	hw_rproxy *rp = NULL;
	int from_tls = 0;
	if (opts->freelist && *opts->freelist) {
		rp = *opts->freelist;
		*opts->freelist = rp->pool_next;
		if (opts->freelist_n && *opts->freelist_n > 0) (*opts->freelist_n)--;
	} else if (!opts->freelist && g_rproxy_tls.rp_free) {
		rp = g_rproxy_tls.rp_free;
		g_rproxy_tls.rp_free = rp->pool_next;
		if (g_rproxy_tls.rp_free_n > 0) g_rproxy_tls.rp_free_n--;
		from_tls = 1;
	} else {
		rp = malloc(sizeof(*rp));
		if (!rp) return NULL;
		from_tls = opts->freelist ? 0 : 1;
	}
	memset(rp, 0, offsetof(hw_rproxy, req_head_inline));
	rp->tls_sni[0] = '\0';
	rp->client_ip[0] = '\0';

	rp->loop = opts->loop;
	rp->freelist = opts->freelist;
	rp->freelist_n = opts->freelist_n;
	rp->from_tls_pool = from_tls;
	rp->external_timeout = opts->external_timeout ? 1 : 0;
	if (opts->upstreams) {
		if (opts->freelist) {
			rproxy_tls_ensure();
			if (g_rproxy_tls.ups_tbl == opts->upstreams) {
				g_rproxy_tls.ups_active++;
				rp->upstreams_ref = opts->upstreams;
				rp->upstreams_cached = 1;
			} else if (g_rproxy_tls.ups_tbl == NULL) {
				g_rproxy_tls.ups_tbl = hw_upstream_table_ref(opts->upstreams);
				g_rproxy_tls.ups_active = 1;
				rp->upstreams_ref = opts->upstreams;
				rp->upstreams_cached = 1;
			} else if (g_rproxy_tls.ups_active == 0) {
				hw_upstream_table_unref(g_rproxy_tls.ups_tbl);
				g_rproxy_tls.ups_tbl = hw_upstream_table_ref(opts->upstreams);
				g_rproxy_tls.ups_active = 1;
				rp->upstreams_ref = opts->upstreams;
				rp->upstreams_cached = 1;
			} else {
				rp->upstreams_ref = hw_upstream_table_ref(opts->upstreams);
			}
		} else {
			rp->upstreams_ref = hw_upstream_table_ref(opts->upstreams);
		}
	}
	rp->pool = opts->pool;
	rp->ka_pool = opts->ka_pool;
	rp->client_fd = opts->client_fd;
	rp->external_client_fd = opts->external_client_fd ? 1 : 0;
	rp->client_tls = opts->client_tls;
	rp->up_fd = -1;
	rp->splice_pipe[0] = -1;
	rp->splice_pipe[1] = -1;
	rp->on_done = opts->on_done;
	rp->ud = opts->ud;
	rp->disable_keepalive = opts->disable_keepalive ? 1 : 0;
	rp->use_tls = opts->use_tls ? 1 : 0;
	rp->tls_ctx = opts->tls_ctx;
	if (opts->tls_sni && *opts->tls_sni) {
		rproxy_copy_str(rp->tls_sni, sizeof(rp->tls_sni), opts->tls_sni);
	}
	if (opts->extra_resp_headers && *opts->extra_resp_headers) {
		size_t elen = strlen(opts->extra_resp_headers);
		if (elen < sizeof(rp->extra_resp_inline)) {
			rp->extra_resp_headers = rp->extra_resp_inline;
		} else {
			rp->extra_resp_headers = malloc(elen + 1);
			if (!rp->extra_resp_headers) goto fail;
		}
		memcpy(rp->extra_resp_headers, opts->extra_resp_headers, elen + 1);
	}
	if (rp->use_tls) {
		// Never park or reuse plain-TCP keepalive sockets for TLS upstreams.
		rp->disable_keepalive = 1;
	}

	rp->max_body_size = opts->max_body_size > 0 ? opts->max_body_size : HW_RPROXY_DEFAULT_MAX_BODY;
	rp->connect_timeout_ms = opts->connect_timeout_ms > 0 ? opts->connect_timeout_ms : HW_RPROXY_DEFAULT_CONNECT_MS;
	uint64_t rto = opts->read_timeout_ms > 0 ? opts->read_timeout_ms : HW_RPROXY_DEFAULT_READ_MS;
	uint64_t wto = opts->write_timeout_ms > 0 ? opts->write_timeout_ms : HW_RPROXY_DEFAULT_WRITE_MS;
	rp->io_timeout_ms = rto > wto ? rto : wto;
	rp->buf_high_water = opts->buf_high_water > 0 ? opts->buf_high_water : HW_RPROXY_DEFAULT_BUF_HIGH;

	int max_att = opts->max_retries > 0 ? opts->max_retries + 1 : opts->pool->backend_count;
	if (max_att < 2) max_att = 2;
	if (max_att > RPROXY_MAX_RETRIES + 1) max_att = RPROXY_MAX_RETRIES + 1;
	rp->max_attempts = max_att;

	if (opts->client_ip && *opts->client_ip) {
		rproxy_copy_str(rp->client_ip, sizeof(rp->client_ip), opts->client_ip);
	}

	hw_buf_init(&rp->c2u);
	hw_buf_init(&rp->u2c);
	hw_buf_init(&rp->head_buf);

	rp->req_is_head = rp_eq_ci_cstr_lc(opts->req->method, "head", 4);
	rp->req_is_upgrade = opts->req->is_websocket ? 1 : 0;
	rp->client_keepalive = (opts->client_keepalive && !rp->req_is_upgrade) ? 1 : 0;

	// Format upstream HTTP/1.1 request head (inline buffer for typical heads, malloc for larger).
	int want_ka = (!rp->disable_keepalive && !rp->req_is_upgrade);
	const char *eff_path = (opts->path_override && opts->path_override[0]) ? opts->path_override : opts->upstream_path;
	rp->req_head = rp->req_head_inline;
	rp->req_head_len = hw_upstream_format_request(opts->req, eff_path, opts->client_ip, opts->scheme,
	                                              opts->set_headers, opts->set_header_count, want_ka, rp->req_head,
	                                              sizeof(rp->req_head_inline));
	if (rp->req_head_len == 0) {
		rp->req_head = malloc(RPROXY_REQ_HEAD_CAP);
		if (!rp->req_head) goto fail;
		rp->req_head_len = hw_upstream_format_request(opts->req, eff_path, opts->client_ip, opts->scheme,
		                                              opts->set_headers, opts->set_header_count, want_ka, rp->req_head,
		                                              RPROXY_REQ_HEAD_CAP);
		if (rp->req_head_len == 0) goto fail;
	}

	// Determine client request body framing strictly (RFC 9112 smuggling defense).
	int te_count = 0, cl_count = 0;
	int te_chunked = 0;
	const char *cl_hdr = NULL;
	int body_too_large = 0;
	int bad_cl = 0;

	for (int hi = 0; hi < opts->req->header_count; hi++) {
		const hw_http_header *h = &opts->req->headers[hi];
		unsigned char c0 = RP_ASCII_LOWER_LUT[(unsigned char)h->name[0]];
		if (c0 == 't' && rp_eq_ci_cstr_lc(h->name, "transfer-encoding", 17)) {
			te_count++;
			if (!h->cut && te_count == 1 && rp_eq_ci_cstr_lc(h->value, "chunked", 7)) {
				te_chunked = 1;
			} else {
				bad_cl = 1;
			}
		} else if (c0 == 'c' && rp_eq_ci_cstr_lc(h->name, "content-length", 14)) {
			cl_count++;
			if (h->cut || cl_count > 1) {
				bad_cl = 1;
			} else {
				cl_hdr = h->value;
			}
		}
	}
	if (te_count > 0 && cl_count > 0) bad_cl = 1;
	if (rp->req_is_upgrade && (te_count > 0 || cl_count > 0)) bad_cl = 1;

	if (!bad_cl && te_chunked) {
		rp->req_body_mode = BODY_CHUNKED;
		rp->req_chunk.state = CHUNK_SIZE_START;
	} else if (!bad_cl && cl_hdr && *cl_hdr) {
		uint64_t cl = 0;
		if (parse_u64_strict(cl_hdr, strlen(cl_hdr), &cl) != 0) {
			bad_cl = 1;
		} else if (cl > rp->max_body_size) {
			body_too_large = 1;
		} else if (cl == 0) {
			rp->req_body_mode = BODY_NONE;
			rp->req_body_done = 1;
		} else {
			rp->req_body_mode = BODY_CL;
			rp->req_body_rem = cl;
		}
	} else {
		rp->req_body_mode = BODY_NONE;
		rp->req_body_done = 1;
	}

	// Hold client reads on upgrade requests until upstream confirms 101 Switching Protocols.
	if (rp->req_is_upgrade) rp->client_read_paused = 1;

	// Register client_fd on the event loop unless the caller owns the loop registration.
	unsigned init_client_ev = rp->client_read_paused ? 0U : HW_EV_READ;
	if (rp->external_client_fd) {
		rp->client_registered = 1;
		rp->client_events = opts->initial_client_events;
	} else {
		if (hw_loop_add_fd(rp->loop, rp->client_fd, init_client_ev, rproxy_client_cb, rp) != 0) goto fail;
		rp->client_registered = 1;
		rp->client_events = init_client_ev;
	}

	rp->starting = 1;
	rp->last_activity_ms = rproxy_now_ms(rp);

	if (bad_cl) {
		rproxy_send_error(rp, 400, "Bad Request");
		rp->starting = 0;
		return rp;
	}
	if (body_too_large) {
		rproxy_send_error(rp, 413, "Content Too Large");
		rp->starting = 0;
		return rp;
	}

	// Stage any initial body or pipelined WebSocket bytes read past the request head.
	if (opts->initial_body && opts->initial_body_len > 0) {
		if (rp->req_is_upgrade) {
			// Hold pipelined tunnel bytes until upstream confirms 101 Switching Protocols.
			rp->upgrade_buf = malloc(opts->initial_body_len);
			if (!rp->upgrade_buf) {
				rproxy_detach_client(rp);
				goto fail;
			}
			memcpy(rp->upgrade_buf, opts->initial_body, opts->initial_body_len);
			rp->upgrade_len = opts->initial_body_len;
			rp->initial_body_consumed = opts->initial_body_len;
		} else {
			size_t take = opts->initial_body_len;
			if (rp->req_body_mode == BODY_CL) {
				if ((uint64_t)take > rp->req_body_rem) take = (size_t)rp->req_body_rem;
				rp->req_body_rem -= (uint64_t)take;
				if (rp->req_body_rem == 0) rp->req_body_done = 1;
			} else if (rp->req_body_mode == BODY_CHUNKED) {
				size_t used = chunk_scan(&rp->req_chunk, opts->initial_body, take);
				if (rp->req_chunk.state == CHUNK_DONE) {
					rp->req_body_done = 1;
					if (used < take) {
						take = used;
						rp->disable_keepalive = 1;
						rp->client_read_paused = 1;
					}
				} else if (rp->req_chunk.state == CHUNK_ERR) {
					rproxy_send_error(rp, 400, "Bad Request");
					rp->starting = 0;
					return rp;
				}
			} else if (rp->req_body_mode == BODY_NONE) {
				take = 0;
			}

			if (take > 0) {
				rp->req_body_received += (uint64_t)take;
				if (rp->req_body_received > rp->max_body_size) {
					rproxy_send_error(rp, 413, "Content Too Large");
					rp->starting = 0;
					return rp;
				}
				if (hw_buf_append(&rp->c2u, opts->initial_body, take) != 0) {
					rproxy_detach_client(rp);
					goto fail;
				}
				rp->initial_body_consumed = take;
			}
		}
	}

	rproxy_connect_next(rp);
	rp->starting = 0;
	return rp;

fail:
	if (rp->upstreams_cached) {
		if (g_rproxy_tls.ups_active > 0) g_rproxy_tls.ups_active--;
	} else if (rp->upstreams_ref) {
		hw_upstream_table_unref(rp->upstreams_ref);
	}
	if (rp->req_head && rp->req_head != rp->req_head_inline) free(rp->req_head);
	free(rp->upgrade_buf);
	if (rp->extra_resp_headers && rp->extra_resp_headers != rp->extra_resp_inline) free(rp->extra_resp_headers);
	if (rp->c2u.data) hw_buf_free(&rp->c2u);
	if (rp->u2c.data) hw_buf_free(&rp->u2c);
	if (rp->head_buf.data) hw_buf_free(&rp->head_buf);
	free(rp);
	return NULL;
}

void hw_rproxy_abort(hw_rproxy *rp) {
	if (!rp) return;
	rp->state = RPROXY_DONE;
	rp->done_called = 1;
	rproxy_cancel_timer(rp);
	rproxy_splice_close(rp);
	if (rp->done_timer) {
		hw_loop_cancel_timer(rp->loop, rp->done_timer);
		rp->done_timer = NULL;
	}
	rproxy_detach_client(rp);
	rproxy_release_upstream(rp, 0);
}

void hw_rproxy_free(hw_rproxy *rp) {
	if (!rp) return;
	hw_rproxy_abort(rp);
	if (rp->upstreams_cached) {
		if (g_rproxy_tls.ups_active > 0) g_rproxy_tls.ups_active--;
		rp->upstreams_cached = 0;
	} else if (rp->upstreams_ref) {
		hw_upstream_table_unref(rp->upstreams_ref);
	}
	rp->upstreams_ref = NULL;
	if (rp->req_head && rp->req_head != rp->req_head_inline) free(rp->req_head);
	rp->req_head = NULL;
	if (rp->upgrade_buf) {
		free(rp->upgrade_buf);
		rp->upgrade_buf = NULL;
	}
	if (rp->extra_resp_headers && rp->extra_resp_headers != rp->extra_resp_inline) free(rp->extra_resp_headers);
	rp->extra_resp_headers = NULL;
	if (rp->c2u.data) hw_buf_free(&rp->c2u);
	if (rp->u2c.data) hw_buf_free(&rp->u2c);
	if (rp->head_buf.data) hw_buf_free(&rp->head_buf);
	if (rp->freelist && rp->freelist_n && *rp->freelist_n < 64) {
		rp->pool_next = *rp->freelist;
		*rp->freelist = rp;
		(*rp->freelist_n)++;
		return;
	}
	if (rp->from_tls_pool && g_rproxy_tls.registered == 1 && g_rproxy_tls.rp_free_n < RPROXY_TLS_OBJ_MAX) {
		rp->pool_next = g_rproxy_tls.rp_free;
		g_rproxy_tls.rp_free = rp;
		g_rproxy_tls.rp_free_n++;
		return;
	}
	free(rp);
}

void hw_rproxy_freelist_drain(hw_rproxy *head) {
	while (head) {
		hw_rproxy *next = head->pool_next;
		free(head);
		head = next;
	}
	rproxy_tls_drain(&g_rproxy_tls);
}

int hw_rproxy_status_code(const hw_rproxy *rp) {
	return rp ? rp->resp_status : 0;
}

int hw_rproxy_upgraded(const hw_rproxy *rp) {
	return rp ? rp->upgraded : 0;
}

uint64_t hw_rproxy_last_activity_ms(const hw_rproxy *rp) {
	return rp ? rp->last_activity_ms : 0;
}

int hw_rproxy_ws_close_sent(const hw_rproxy *rp) {
	return rp ? rp->ws_close_sent : 0;
}

int hw_rproxy_ws_close(hw_rproxy *rp, uint16_t code, const char *reason, int force) {
	if (!rp || !rp->upgraded || rp->state != RPROXY_TUNNEL || rp->client_fd < 0) return -1;
	if (rp->ws_close_sent) return 0;
	if (!force && (hw_buf_avail(&rp->u2c) > 0 || rp->splice_pipe_pending > 0)) return 0;

	uint8_t frame[HW_WS_MAX_HEADER + 2 + 64];
	size_t rlen = reason ? strlen(reason) : 0;
	if (rlen > 64) rlen = 64;
	size_t plen = 2 + rlen;
	size_t hlen = hw_ws_write_header(frame, 1, HW_WS_CLOSE, plen, NULL);
	frame[hlen] = (uint8_t)(code >> 8);
	frame[hlen + 1] = (uint8_t)(code & 0xff);
	if (rlen > 0) memcpy(frame + hlen + 2, reason, rlen);

	ssize_t r = rp->client_tls ? hw_tls_tcp_write(rp->client_tls, frame, hlen + plen)
	                           : hw_sys_send(rp->client_fd, frame, hlen + plen, HW_MSG_NOSIGNAL | MSG_DONTWAIT);
	if (r <= 0 && !force && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
	rp->ws_close_sent = 1;
	if (rp->client_tls) (void)hw_tls_tcp_shutdown(rp->client_tls);
	shutdown(rp->client_fd, SHUT_WR);
	return 1;
}

uint64_t hw_rproxy_bytes_in(const hw_rproxy *rp) {
	return rp ? rp->body_bytes_sent : 0;
}

uint64_t hw_rproxy_bytes_out(const hw_rproxy *rp) {
	return rp ? rp->resp_bytes_sent : 0;
}

int hw_rproxy_retries(const hw_rproxy *rp) {
	return rp ? rp->retries : 0;
}

int hw_rproxy_client_reusable(const hw_rproxy *rp) {
	if (!rp) return 0;
	return rp->state == RPROXY_DONE && rp->done_status == 0 && rp->client_keepalive_sent && !rp->sent_error &&
	       !rp->upgraded && rp->req_body_done && rp->resp_head_done && rp->resp_body_done &&
	       rp->resp_body_mode != BODY_EOF && !rp->client_eof && !rp->resp_extra_bytes && !rp->client_trailing_lost &&
	       hw_buf_avail(&rp->u2c) == 0 && rp->splice_pipe_pending == 0;
}

size_t hw_rproxy_initial_consumed(const hw_rproxy *rp) {
	return rp ? rp->initial_body_consumed : 0;
}
