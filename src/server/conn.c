/*
 * One client connection: HTTP upgrade, WebSocket framing, Wisp packet dispatch, the outbound queue
 * toward the client, connection-level backpressure, and the per-client half of the security policy
 * (connect-rate and concurrency limits, bandwidth throttling, flood-violation counting, password
 * auth, reputation). The per-destination half lives in stream.c.
 *
 * Re-entrancy rule: any call that queues bytes to the client may end up in conn_close(). After
 * such a call the caller checks c->closing and returns; the hw_conn itself stays valid until the
 * next loop iteration (conn_free_task), its streams do not.
 */
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"
#include "holywisp/webtransport.h"
#include "holywisp/wisp.h"
#include "holywisp/ws.h"

#include "../apps/rcc_rooms.h"
#include "asset_cache.h"
#include "byod_router.h"
#include "cf_ips.h"
#include "dev_hmr.h"
#include "git_sync.h"
#include "hdr_norm.h"
#include "holt_guard.h"
#include "holywisp_webclient.h" // generated: hw_webclient_html[], hw_webclient_html_len
#include "internal.h"
#include "js_host.h"
#include "knet_bridge.h"
#include "nextjs.h"
#include "rproxy.h"
#include "runtime_ctrl.h"
#include "site.h"
#include "stomp_edge.h"
#include "tls_tcp.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <arpa/inet.h>

#ifndef CONN_MAX_READ_PER_EVENT
#define CONN_MAX_READ_PER_EVENT (1024 * 1024)
#endif
#define CONN_WINDOW_MIN 4 // packets granted per CONTINUE however many streams share a client
// What a connection offers each recv until its HTTP head is complete: a head is at most
// HW_HTTP_MAX_REQUEST, and a connection that has sent none of it should not hold 64 KiB.
#define CONN_HEAD_CHUNK 4096
// A busy client's recv room grows from HW_READ_CHUNK to about two of its frames, and at least to
// 256 KiB, more only for a client that sends very large ones. A big room on every connection
// costs throughput as soon as many connections are busy at once.
// Measured on the bench host (an 8-CPU container), 2026-11-17: 256 KiB instead of 128 KiB made one busy stream 5%
// cheaper per server CPU second and ten streams 3.5 to 4%, and lost no row. The gain is in TCP
// segments, not in the syscalls saved: a write to the remote carries about seven 64 KiB packets
// instead of three, each write ends in a short segment, and the server sent 5% fewer segments per
// MiB. 512 KiB and 1 MiB won the one-stream row the same and lost 5 to 6% with ten streams: their
// half-megabyte writes per stream went out in more and smaller segments, apparently because they
// outgrew the remotes' receive windows. A busy connection holds up to about 0.4 MiB more for it
// (peak RSS at 8 connections x 4 streams: 7 to 10 MiB); an idle one nothing.
#define CONN_READ_CHUNK_INIT (16 * 1024)
#define CONN_READ_CHUNK_BASE (256 * 1024)
#define CONN_READ_CHUNK_MAX  (512 * 1024)
// A DATA frame at least this large is forwarded piece by piece while it arrives instead of being
// reassembled first: the stream sees the same bytes sooner and they stay cache-warm.
#define CONN_PT_MIN        (128 * 1024)
#define CONN_PT_STREAM_MIN (32 * 1024) // stream >=32 KiB partial DATA frames in-place (zero c->rbuf memmove)
// Drained wbuf/pri return immediately to buf.c's thread-local slab (0 B held on idle/quiet conns,
// 0 malloc/free on steady-state reuse); non-empty backlogged wbufs trim down to 4 KiB floor.
#define CONN_WBUF_KEEP     0
#define CONN_WBUF_TRIM_MIN (4 * 1024)
#define CONN_PRI_KEEP      0
// The most payload one DATA packet toward the client carries, whatever max-message-size allows.
// A WebSocket message is handed to the application whole, so the client has to hold all of it:
// megabyte packets (a relay pipe holds that much) made its buffer outgrow its cache and cost the
// client and the echo behind it 20 to 40% more per byte, while the server saved nothing by them.
// On the bench VM 128 KiB won the multi-connection rows by 8 to 9% and lost none.
#define CONN_FRAME_MAX HW_FRAME_MAX
// Frames are not written one by one while the queue is smaller than this: they wait for the end of
// the loop's batch and leave in one send (conn_kick). Anything larger is worth its own write.
#define CONN_DEFER_MAX (64 * 1024)

#define HW_APP_MAX_BODY        (128u * 1024u * 1024u)
#define CONN_HTTP_MAX_REQS     100000u
#define CONN_HTTP_KEEPALIVE_MS 65000ULL
#define CONN_ASSET_CACHE_MAX   (256u * 1024u)

static inline void conn_release_file_fd(hw_conn *c) {
	if (c->file_fd < 0) return;
	if (c->file_cache_slot >= 0 && c->file_cache_slot < HW_OPEN_FILE_CACHE_SLOTS) {
		hw_open_file_slot *sf = &c->w->open_files[c->file_cache_slot];
		if (sf->in_use > 0) sf->in_use--;
		if (sf->stale && sf->in_use == 0 && sf->fd >= 0) {
			close(sf->fd);
			sf->fd = -1;
			sf->stale = 0;
			sf->key[0] = '\0';
		}
	} else {
		close(c->file_fd);
	}
	c->file_fd = -1;
	c->file_cache_slot = -1;
}

#define APP_WS_PATH_MAX        511u
#define APP_WS_QUERY_MAX       4095u
#define APP_WS_BEARER_MAX      4095u
#define APP_WS_LICENSE_MAX     255u
#define APP_WS_REASON_MAX      127u
#define APP_WS_MAX_QUEUE_BYTES (8u * 1024u * 1024u)

typedef struct hw_app_ws_state {
	hw_app_ws_conn conn;
	const hw_app_registry *reg;
	struct hw_nextjs_app *nextjs;
	struct hw_js_host_ctx *js_host;
	hw_site_table *sites_ref;
	hw_loop *loop;
	pthread_t owner_tid;
	_Atomic int refs;
	_Atomic int closed;
	_Atomic size_t queued_bytes;
	int frag_is_text;
	uint8_t in_open;
	uint8_t rejected_on_open;
	uint16_t open_close_code;
	char open_close_reason[128];
	char str_buf[]; // tightly packed NUL-terminated path, query, bearer, license
} hw_app_ws_state;

typedef struct hw_js_stream_state {
	hw_conn *conn;
	hw_loop *loop;
	pthread_t owner_tid;
	_Atomic int refs;
	_Atomic int closed;
	_Atomic int started;
	_Atomic int ended;
	int is_head;
	char sec_hdrs[2048];
} hw_js_stream_state;

typedef struct js_stream_post_msg {
	hw_js_stream_state *st;
	size_t len;
	uint8_t kind; // 0 = head, 1 = chunk, 2 = end
	uint8_t ok;
	uint8_t data[];
} js_stream_post_msg;

typedef struct app_ws_post_msg {
	hw_app_ws_state *aws;
	size_t len;
	enum hw_app_ws_opcode op;
	uint16_t close_code;
	uint8_t do_close;
	uint8_t payload[]; // data[len] for send, or NUL-terminated close_reason for close
} app_ws_post_msg;

#define APP_SSE_DEFAULT_KEEPALIVE_MS 15000u

typedef struct hw_app_sse_state {
	hw_app_sse_stream stream;
	hw_conn *conn;
	hw_loop *loop;
	hw_timer *keepalive_timer;
	hw_app_sse_close_cb on_close;
	_Atomic int refs;
	_Atomic int closed;
	struct hw_app_sse_state *prev;
	struct hw_app_sse_state *next;
} hw_app_sse_state;

typedef struct app_sse_post_msg {
	hw_app_sse_state *sse;
	size_t len;
	uint8_t do_close;
	uint8_t payload[];
} app_sse_post_msg;

static pthread_mutex_t g_sse_mu = PTHREAD_MUTEX_INITIALIZER;
static hw_app_sse_state *g_sse_head = NULL;
static _Atomic size_t g_sse_active_count = 0;

static void app_sse_ref(hw_app_sse_state *s) {
	if (s) atomic_fetch_add_explicit(&s->refs, 1, memory_order_relaxed);
}

static void app_sse_unref(hw_app_sse_state *s) {
	if (!s) return;
	if (atomic_fetch_sub_explicit(&s->refs, 1, memory_order_acq_rel) == 1) {
		free(s);
	}
}

static int conn_sse_is_active(const hw_conn *c) {
	if (atomic_load_explicit(&g_sse_active_count, memory_order_relaxed) == 0) return 0;
	int found = 0;
	pthread_mutex_lock(&g_sse_mu);
	for (hw_app_sse_state *s = g_sse_head; s; s = s->next) {
		if (s->conn == c && !atomic_load_explicit(&s->closed, memory_order_acquire)) {
			found = 1;
			break;
		}
	}
	pthread_mutex_unlock(&g_sse_mu);
	return found;
}

static void conn_sse_close_for_conn(hw_conn *c) {
	if (atomic_load_explicit(&g_sse_active_count, memory_order_relaxed) == 0) return;
	hw_app_sse_state *found = NULL;
	pthread_mutex_lock(&g_sse_mu);
	for (hw_app_sse_state *s = g_sse_head; s; s = s->next) {
		if (s->conn == c) {
			if (s->prev)
				s->prev->next = s->next;
			else
				g_sse_head = s->next;
			if (s->next) s->next->prev = s->prev;
			s->prev = s->next = NULL;
			s->conn = NULL;
			atomic_fetch_sub_explicit(&g_sse_active_count, 1, memory_order_relaxed);
			found = s;
			break;
		}
	}
	pthread_mutex_unlock(&g_sse_mu);
	if (!found) return;
	atomic_store_explicit(&found->closed, 1, memory_order_release);
	if (found->keepalive_timer) {
		hw_loop_cancel_timer(found->loop, found->keepalive_timer);
		found->keepalive_timer = NULL;
	}
	if (found->on_close) {
		found->on_close(found->stream.app_ud, &found->stream);
		found->on_close = NULL;
	}
	found->stream.transport_ud = NULL;
	app_sse_unref(found);
}

static void app_sse_post_cb(hw_loop *loop, void *ud) {
	(void)loop;
	app_sse_post_msg *m = (app_sse_post_msg *)ud;
	hw_app_sse_state *s = m->sse;
	if (!atomic_load_explicit(&s->closed, memory_order_acquire) && s->conn && !s->conn->closing) {
		hw_conn *c = s->conn;
		if (m->do_close) {
			conn_close(c);
		} else if (m->len > 0) {
			if (hw_buf_append(&c->wbuf, m->payload, m->len) == 0) {
				conn_flush(c);
			} else {
				conn_close(c);
			}
		}
	}
	free(m);
	app_sse_unref(s);
}

static int conn_app_sse_send(hw_app_sse_stream *stream, const void *data, size_t len) {
	if (!stream || (len > 0 && !data)) return -1;
	hw_app_sse_state *s = (hw_app_sse_state *)stream;
	if (atomic_load_explicit(&s->closed, memory_order_acquire)) return -1;
	app_sse_post_msg *m = malloc(sizeof(*m) + len);
	if (!m) return -1;
	m->sse = s;
	m->len = len;
	m->do_close = 0;
	if (len > 0) memcpy(m->payload, data, len);
	app_sse_ref(s);
	if (hw_loop_post(s->loop, app_sse_post_cb, m) != 0) {
		free(m);
		app_sse_unref(s);
		return -1;
	}
	return 0;
}

static void conn_app_sse_close(hw_app_sse_stream *stream) {
	if (!stream) return;
	hw_app_sse_state *s = (hw_app_sse_state *)stream;
	if (atomic_load_explicit(&s->closed, memory_order_acquire)) return;
	app_sse_post_msg *m = malloc(sizeof(*m));
	if (!m) return;
	m->sse = s;
	m->len = 0;
	m->do_close = 1;
	app_sse_ref(s);
	if (hw_loop_post(s->loop, app_sse_post_cb, m) != 0) {
		free(m);
		app_sse_unref(s);
	}
}

static void app_sse_keepalive_cb(hw_loop *loop, void *ud) {
	(void)loop;
	hw_app_sse_state *s = (hw_app_sse_state *)ud;
	if (atomic_load_explicit(&s->closed, memory_order_acquire) || !s->conn || s->conn->closing) return;
	static const char ka[] = ": keepalive\n\n";
	if (hw_buf_append(&s->conn->wbuf, ka, sizeof(ka) - 1) == 0) {
		conn_flush(s->conn);
	} else {
		conn_close(s->conn);
	}
}

#define CONN_POOL_MAX  64
#define SPIPE_POOL_MAX 64

typedef struct conn_tls_pools {
	hw_conn *conns;
	hw_spipe *spipes;
	uint8_t conn_n;
	uint8_t spipe_n;
	uint8_t registered; // 0: unregistered, 1: active, 2: tearing down
} conn_tls_pools;

static _Thread_local conn_tls_pools g_conn_tls;
static pthread_once_t g_conn_tls_once = PTHREAD_ONCE_INIT;
static pthread_key_t g_conn_tls_key;

static void conn_tls_drain(conn_tls_pools *p) {
	p->registered = 2;
	while (p->conns) {
		hw_conn *next = p->conns->lnext;
		free(p->conns);
		p->conns = next;
	}
	p->conn_n = 0;
	while (p->spipes) {
		hw_spipe *next;
		memcpy(&next, (const void *)p->spipes, sizeof(hw_spipe *));
		free(p->spipes);
		p->spipes = next;
	}
	p->spipe_n = 0;
}

static void conn_tls_destroy(void *ud) {
	conn_tls_drain((conn_tls_pools *)ud);
}

static void conn_tls_atexit(void) {
	conn_tls_drain(&g_conn_tls);
}

static void conn_tls_key_init(void) {
	(void)pthread_key_create(&g_conn_tls_key, conn_tls_destroy);
	(void)atexit(conn_tls_atexit);
}

static inline void conn_tls_register(void) {
	if (g_conn_tls.registered == 0) {
		pthread_once(&g_conn_tls_once, conn_tls_key_init);
		(void)pthread_setspecific(g_conn_tls_key, &g_conn_tls);
		g_conn_tls.registered = 1;
	}
}

static hw_conn *conn_alloc(void) {
	hw_conn *c = g_conn_tls.conns;
	if (c) {
		g_conn_tls.conns = c->lnext;
		g_conn_tls.conn_n--;
		memset(c, 0, sizeof(*c));
		return c;
	}
	return calloc(1, sizeof(*c));
}

static void conn_free_mem(hw_conn *c) {
	if (!c) return;
	if (g_conn_tls.registered != 2 && g_conn_tls.conn_n < CONN_POOL_MAX) {
		conn_tls_register();
		c->lnext = g_conn_tls.conns;
		g_conn_tls.conns = c;
		g_conn_tls.conn_n++;
		return;
	}
	free(c);
}

static hw_spipe *spipe_alloc(void) {
	hw_spipe *p = g_conn_tls.spipes;
	if (p) {
		hw_spipe *next;
		memcpy(&next, (const void *)p, sizeof(hw_spipe *));
		g_conn_tls.spipes = next;
		g_conn_tls.spipe_n--;
		memset(p, 0, sizeof(*p));
		return p;
	}
	return calloc(1, sizeof(*p));
}

static void spipe_free_mem(hw_spipe *p) {
	if (!p) return;
	if (g_conn_tls.registered != 2 && g_conn_tls.spipe_n < SPIPE_POOL_MAX) {
		conn_tls_register();
		memcpy((void *)p, &g_conn_tls.spipes, sizeof(hw_spipe *));
		g_conn_tls.spipes = p;
		g_conn_tls.spipe_n++;
		return;
	}
	free(p);
}

static void app_ws_ref(hw_app_ws_state *aws) {
	if (aws) atomic_fetch_add_explicit(&aws->refs, 1, memory_order_relaxed);
}

static void app_ws_unref(hw_app_ws_state *aws) {
	if (!aws) return;
	if (atomic_fetch_sub_explicit(&aws->refs, 1, memory_order_acq_rel) == 1) {
		if (aws->sites_ref) hw_site_table_unref_async(aws->sites_ref);
		free(aws);
	}
}

static void conn_io_cb(hw_loop *loop, int fd, unsigned events, void *ud);
static void conn_process(hw_conn *c);
static void conn_http_reset(hw_conn *c, int from_rproxy);
static void marks_free(hw_conn *c);

// ---------------------------------------------------------------------------------- lifecycle

static int free_sigdet_visit(const char *key, void *value, void *ud) {
	free(value);
	return 0;
}

static void conn_unlink(hw_conn *c) {
	if (c->lprev) {
		c->lprev->lnext = c->lnext;
	} else if (c->w->conns == c) {
		c->w->conns = c->lnext;
	}
	if (c->lnext) c->lnext->lprev = c->lprev;
	c->lprev = c->lnext = NULL;
}

static void conn_release(hw_conn *c) {
	atomic_fetch_sub(&c->w->placement, HW_WORKER_LOAD_ONE | (c->udp_counted ? HW_WORKER_UDP_ONE : 0));
	if (c->tls) {
		hw_tls_tcp_free(c->tls);
		c->tls = NULL;
	}
	free(c->move_pkt);
	hw_buf_free(&c->rbuf);
	hw_buf_free(&c->wbuf);
	free(c->marks);
	hw_buf_free(&c->frag);
	hw_buf_free(&c->pri);
	hw_map_free(&c->streams);
	hw_smap_each(&c->sigdets, free_sigdet_visit, NULL);
	hw_smap_free(&c->sigdets);
	conn_free_mem(c);
}

static void conn_free_task(hw_loop *loop, void *ud) {
	hw_conn *c = ud;
	conn_unlink(c);
	conn_release(c);
}

// Called by hw_server_free after the worker threads have joined: tear down whatever is still open
// and free it in place, since no loop will run the deferred free.
void conn_shutdown_free(hw_conn *c) {
	if (!c->closing) conn_close(c); // posts a free task that will never run; we free below instead
	conn_unlink(c);
	conn_release(c);
}

static void handshake_timeout_cb(hw_loop *loop, void *ud) {
	hw_conn *c = ud;
	c->handshake_timer = NULL;
	HW_DEBUG("conn", "%s: handshake timeout", c->peer);
	conn_close(c);
}

static void conn_enter_http_reply(hw_conn *c) {
	// Cancel handshake_timer once the HTTP response begins so slow sendfile transfers
	// and SSE streams are not cut off at handshake_timeout_ms (10 s).
	if (c->handshake_timer) {
		hw_loop_cancel_timer(c->w->loop, c->handshake_timer);
		c->handshake_timer = NULL;
	}
	c->state = CONN_HTTP_REPLY;
	HW_WSTAT_ADD(c->w->st.http_replies, 1);
}

// Connections that have not sent their whole HTTP head are counted by nothing at upgrade time, and
// a client that opens them and sends nothing holds a descriptor each until the handshake timeout:
// enough of them push accept into EMFILE for everyone. max-handshakes-per-ip bounds how many one
// address holds at once. It is counted by the socket's peer, from accept, before a byte is read,
// so a trusted proxy (every client behind it has its address) is not counted at all. 0: refused.
static int conn_head_admit(hw_conn *c) {
	hw_server *srv = c->w->server;
	const hw_server_config *cfg = &srv->cfg;
	if (!srv->heads_per_ip) return 1;
	if (hw_cidr_any_contains(cfg->trusted_proxies, cfg->trusted_proxy_count, (const struct sockaddr *)&c->peer_addr)) {
		return 1;
	}
	int r = hw_gauge_acquire(srv->heads_per_ip, c->ip);
	if (r == 0) return 0;
	c->head_slot = r == 1;
	return 1;
}

// The head is in (or the connection is going): its slot goes back, under the key it was taken by,
// before the trusted headers can change c->ip.
static void conn_head_done(hw_conn *c) {
	if (!c->head_slot) return;
	hw_gauge_release(c->w->server->heads_per_ip, c->ip);
	c->head_slot = 0;
}

static uint32_t conn_pick_egress_src(const hw_server *srv) {
	if (!srv || srv->cfg.egress_source_count <= 0) return 0;
	static _Atomic uint32_t rr;
	uint32_t n = (uint32_t)srv->cfg.egress_source_count;
	return srv->cfg.egress_sources[atomic_fetch_add_explicit(&rr, 1u, memory_order_relaxed) % n];
}

static void conn_accept_impl(hw_worker *w, int fd, const struct sockaddr *peer, int is_tls) {
	hw_conn *c = conn_alloc();
	if (!c) {
		atomic_fetch_sub(&w->placement, HW_WORKER_LOAD_ONE);
		close(fd);
		return;
	}
	c->w = w;
	c->fd = fd;
	c->file_fd = -1;
	c->file_cache_slot = -1;
	c->state = CONN_HTTP;
	// One source address for the whole connection, so a service that binds a session to the address
	// that created it sees the same one for every stream on this connection.
	c->egress_src = conn_pick_egress_src(w->server);
	c->stream_cap = w->server->cfg.max_streams_per_conn;
	c->read_chunk =
	    CONN_READ_CHUNK_INIT; // starts compact for small/churn traffic; doubles on full reads in conn_read()
	hw_buf_init(&c->rbuf);
	hw_buf_init(&c->wbuf);
	hw_buf_init(&c->frag);
	hw_buf_init(&c->pri);
	hw_map_init(&c->streams);
	hw_smap_init(&c->sigdets);
	memcpy(&c->peer_addr, peer, peer->sa_family == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6));
	c->is_cf = hw_cf_is_cloudflare_ip((const struct sockaddr *)&c->peer_addr) ? 1 : 0;
	hw_addr_str(peer, c->peer, sizeof(c->peer));
	// Policy IP defaults to the socket peer; the upgrade may replace it from a trusted header.
	hw_addr_ip_str(peer, c->ip, sizeof(c->ip));
	if (!conn_head_admit(c)) {
		if (!is_tls) {
			static const char busy[] =
			    "HTTP/1.1 429 Too Many Requests\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
			ssize_t r = send(fd, busy, sizeof(busy) - 1, HW_MSG_NOSIGNAL | MSG_DONTWAIT); // best effort
			(void)r;
		}
		HW_DEBUG("conn", "%s: refused, too many connections still in their HTTP head", c->peer);
		HW_STAT_INC(w->server, refused_connection_limit);
		atomic_fetch_sub(&w->placement, HW_WORKER_LOAD_ONE);
		close(fd);
		conn_free_mem(c);
		return;
	}
	server_tune_socket(w->server, fd, 1);
	int one = 1;
	setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one)); // at the kernel's timers
	if (w->server->client_rcvbuf > 0) {
		setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &w->server->client_rcvbuf, sizeof(w->server->client_rcvbuf));
		setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &w->server->client_rcvbuf, sizeof(w->server->client_rcvbuf));
	}
#ifdef TCP_QUICKACK
	if (!w->server->cfg.tcp_quickack) setsockopt(fd, IPPROTO_TCP, TCP_QUICKACK, &one, sizeof(one));
#endif
	if (is_tls) {
		c->tls = hw_tls_tcp_conn_new(w->server->edge_tls_ctx, fd);
		if (!c->tls) {
			conn_head_done(c);
			atomic_fetch_sub(&w->placement, HW_WORKER_LOAD_ONE);
			close(fd);
			conn_free_mem(c);
			return;
		}
	}
	unsigned init_ev = hw_loop_has_edge() ? (HW_EV_READ | HW_EV_WRITE | HW_EV_EDGE) : HW_EV_READ;
	if (hw_loop_add_fd(w->loop, fd, init_ev, conn_io_cb, c) != 0) {
		HW_WARN("conn", "%s: cannot watch fd: %s", c->peer, strerror(errno));
		if (c->tls) hw_tls_tcp_free(c->tls);
		conn_head_done(c);
		atomic_fetch_sub(&w->placement, HW_WORKER_LOAD_ONE);
		close(fd);
		conn_free_mem(c);
		return;
	}
	c->handshake_timer = hw_loop_add_timer(w->loop, (uint64_t)w->server->cfg.handshake_timeout_ms, 0,
	                                       handshake_timeout_cb, c);
	c->lnext = w->conns;
	if (w->conns) w->conns->lprev = c;
	w->conns = c;
	atomic_fetch_add_explicit(&w->server->connections_total, 1, memory_order_relaxed);
	atomic_fetch_add_explicit(&w->server->connections_active, 1, memory_order_relaxed);
	HW_DEBUG("conn", "%s: accepted on worker %d%s", c->peer, w->index, is_tls ? " (tls)" : "");
}

void conn_accept(hw_worker *w, int fd, const struct sockaddr *peer) {
	conn_accept_impl(w, fd, peer, 0);
}

void conn_accept_tls(hw_worker *w, int fd, const struct sockaddr *peer) {
	conn_accept_impl(w, fd, peer, 1);
}

#define HW_WB_FLUSH_BYTES (1024ULL * 1024ULL)

static inline void conn_wb_add_out(hw_conn *c, uint64_t n) {
	HW_WSTAT_ADD(c->w->bytes_out, n);
	if (c->wb_counted && n > 0) {
		HW_WSTAT_ADD(c->w->st.wb_dom_bytes_out[c->wb_dom], n);
		c->wb_unflushed_bytes += n;
		if (c->wb_unflushed_bytes >= HW_WB_FLUSH_BYTES) {
			uint64_t flushed = c->wb_unflushed_bytes;
			c->wb_unflushed_bytes = 0;
			hw_wispbaby_record_client(c->ip, flushed, 0);
		}
	}
}

static inline void conn_wb_add_in(hw_conn *c, uint64_t n) {
	HW_WSTAT_ADD(c->w->bytes_in, n);
	if (c->wb_counted && n > 0) {
		HW_WSTAT_ADD(c->w->st.wb_dom_bytes_in[c->wb_dom], n);
		c->wb_unflushed_bytes += n;
		if (c->wb_unflushed_bytes >= HW_WB_FLUSH_BYTES) {
			uint64_t flushed = c->wb_unflushed_bytes;
			c->wb_unflushed_bytes = 0;
			hw_wispbaby_record_client(c->ip, flushed, 0);
		}
	}
}

static int close_stream_visit(uint32_t key, void *value, void *ud) {
	stream_close(value, HW_CLOSE_UNKNOWN, 0);
	return 0;
}

void conn_close(hw_conn *c) {
	if (c->closing) return;
	c->closing = 1;
	c->state = CONN_CLOSED;
	if (c->handshake_timer) {
		hw_loop_cancel_timer(c->w->loop, c->handshake_timer);
		c->handshake_timer = NULL;
	}
	if (c->throttle_timer) {
		hw_loop_cancel_timer(c->w->loop, c->throttle_timer);
		c->throttle_timer = NULL;
	}
	if (c->auth_req) {
		auth_cancel(c->auth_req);
		c->auth_req = NULL;
	}
	if (c->rproxy) {
		hw_rproxy_free(c->rproxy);
		c->rproxy = NULL;
	}
	if (c->knet_raw) {
		if (c->knet_raw->udp_fd >= 0) hw_loop_forget_fd(c->w->loop, c->knet_raw->udp_fd);
		hw_knet_raw_session_free(c->knet_raw);
		free(c->knet_raw);
		c->knet_raw = NULL;
	}
	if (c->knet_br) {
		hw_knet_bridge_free(c->knet_br);
		free(c->knet_br);
		c->knet_br = NULL;
	}
	if (c->app_ws) {
		hw_app_ws_state *aws = c->app_ws;
		c->app_ws = NULL;
		atomic_store_explicit(&aws->closed, 1, memory_order_release);
		if (aws->nextjs) {
			if (aws->js_host) hw_js_host_unregister_server_ws(aws->js_host, aws->conn.conn_id);
			hw_nextjs_ws_close(aws->nextjs, aws->conn.conn_id, 1001, NULL);
		} else {
			hw_app_ws_frame cf = {.opcode = HW_APP_WS_CLOSE, .data = NULL, .len = 0};
			(void)hw_app_registry_dispatch_ws(aws->reg, &aws->conn, &cf);
		}
		aws->conn.transport_ud = NULL;
		app_ws_unref(aws);
	}
	if (c->js_stream) {
		hw_js_stream_state *js = c->js_stream;
		c->js_stream = NULL;
		atomic_store_explicit(&js->closed, 1, memory_order_release);
		js->conn = NULL;
		if (atomic_fetch_sub_explicit(&js->refs, 1, memory_order_acq_rel) == 1) free(js);
	}
	conn_sse_close_for_conn(c);
	if (c->wisp_sites_ref) {
		hw_site_table_unref_async(c->wisp_sites_ref);
		c->wisp_sites_ref = NULL;
		c->wisp_site = NULL;
	}
	if (c->tls) {
		hw_tls_tcp_free(c->tls);
		c->tls = NULL;
	}
	if (c->fd >= 0) {
		hw_loop_forget_fd(c->w->loop, c->fd);
		close(c->fd);
		c->fd = -1;
	}
	conn_release_file_fd(c);
	c->file_rem = 0;
	vlan_conn_close(c); // out of the room first, so nothing new is routed to it while its streams close
	hw_map_each(&c->streams, close_stream_visit, NULL);
	vlan_conn_free(c);
	marks_free(c); // after the streams: every pipe still queued is an orphan now
	if (c->wt) {
		// What the streams' closing queued is on its way first: the session closes behind it.
		wt_session *s = c->wt;
		c->wt = NULL;
		wt_conn_detach(s, c->wt_code);
	}
	if (c->conn_slot) {
		hw_semaphore_release(&c->w->server->connections);
		c->conn_slot = 0;
	}
	if (c->ip_slot) {
		hw_gauge_release(c->w->server->conns_per_ip, c->ip);
		c->ip_slot = 0;
	}
	conn_head_done(c);
	if (c->budget_held) { // taken under this c->ip: it does not change after the upgrade
		hw_budget_give(c->w->server->queue_budget, c->ip, c->budget_held);
		c->budget_held = 0;
	}
	atomic_fetch_sub_explicit(&c->w->server->connections_active, 1, memory_order_relaxed);
	if (c->ws_counted) atomic_fetch_sub_explicit(&c->w->server->ws_connections_active, 1, memory_order_relaxed);
	if (c->wb_counted) {
		if (c->wb_unflushed_bytes > 0) {
			uint64_t flushed = c->wb_unflushed_bytes;
			c->wb_unflushed_bytes = 0;
			hw_wispbaby_record_client(c->ip, flushed, 0);
		}
		hw_wispbaby_record_client_close(c->ip);
		HW_WSTAT_ADD(c->w->st.wb_dom_sessions_closed[c->wb_dom], 1);
		c->wb_counted = 0;
	}
	HW_DEBUG("conn", "%s: closed", c->peer);
	hw_loop_post(c->w->loop, conn_free_task, c);
}

// ---------------------------------------------------------------------------------- policy helpers

// A score that rises into a higher tier is said once, when it does: WARN changes nothing else, so
// this line is what it is for, and THROTTLE and STRICT are otherwise only seen when applied. A
// client can make its own score rise as often as it likes once decay has lowered it, so limited.
void conn_rep_source(hw_conn *c, enum hw_rep_event e) {
	if (!c->w->server->reputation) return;
	enum hw_rep_tier rose = hw_reputation_add_source(c->w->server->reputation, c->ip, e);
	if (rose != HW_TIER_NORMAL) {
		HW_WARN_LIMITED("reputation", "%s: entered tier %s (%s)", c->ip, hw_rep_tier_name(rose), hw_rep_event_name(e));
	}
}

void conn_rep_dest(hw_conn *c, const char *dest, enum hw_rep_event e) {
	if (!c->w->server->reputation) return;
	enum hw_rep_tier rose = hw_reputation_add_dest(c->w->server->reputation, dest, e, c->ip);
	if (rose != HW_TIER_NORMAL) {
		HW_WARN_LIMITED("reputation", "destination %s: entered tier %s (%s, from %s)", dest, hw_rep_tier_name(rose),
		                hw_rep_event_name(e), c->ip);
	}
}

int conn_violation(hw_conn *c, const char *reason) {
	int limit = c->w->server->cfg.flood.ws_close_after_violations;
	conn_rep_source(c, HW_REP_PROTOCOL_VIOLATION);
	if (limit <= 0) return 0;
	if (++c->violations >= limit) {
		HW_WARN_LIMITED("flood", "%s: closing after %d violations (last: %s)", c->peer, c->violations, reason);
		HW_STAT_INC(c->w->server, ws_closed_violations);
		conn_close(c);
		return 1;
	}
	return 0;
}

// Reads from the client stop for five reasons: the bandwidth throttle, too much queued toward slow
// remotes (conn-queue-max), too much queued toward the client itself, which is a client that sends
// but does not read (conn_backpressure), the server-wide queue budget or its per-IP share spent
// (conn_budget_sync), and a plain HTTP reply on its way out, after which nothing the client sends
// is wanted (reading it would only grow rbuf).
static int conn_reads_stopped(const hw_conn *c) {
	return c->throttled || c->read_paused || c->wr_stalled || c->budget_paused || c->state == CONN_HTTP_REPLY ||
	       c->state == CONN_RPROXY;
}

// The client socket's event mask follows that and one more bit: writes are wanted while wbuf (or
// a pipe) has bytes.
static void conn_apply_events(hw_conn *c) {
	if (c->closing) return;
	if (c->wt) {
		// A session's reads are QUIC credit: withholding it is what not reading a socket is.
		wt_conn_pause(c->wt, conn_reads_stopped(c));
		return;
	}
	if (c->fd < 0) return;
	int edge = hw_loop_has_edge();
	unsigned ev = edge ? (HW_EV_WRITE | HW_EV_EDGE) : (c->write_armed ? HW_EV_WRITE : 0);
	int reading = !conn_reads_stopped(c);
	if (reading || (edge && c->state == CONN_HTTP_REPLY) || conn_sse_is_active(c) ||
	    (c->tls && hw_tls_tcp_write_want_read(c->tls))) {
		ev |= HW_EV_READ;
	}
	if (!edge && c->tls && (hw_tls_tcp_want_write(c->tls) || hw_tls_tcp_read_want_write(c->tls))) ev |= HW_EV_WRITE;
	hw_loop_mod_fd(c->w->loop, c->fd, ev);
	// Edge-triggered, defer a read if an edge arrived while reads were paused (or always on WS resume).
	if (edge && reading && (c->state == CONN_WS || c->read_edge_missed)) {
		c->read_edge_missed = 0;
		hw_loop_defer_fd(c->w->loop, c->fd, HW_EV_READ);
	}
}

static int pause_visit(uint32_t key, void *value, void *ud) {
	stream_pause(value);
	return 0;
}

static int resume_visit(uint32_t key, void *value, void *ud) {
	hw_stream *s = value;
	if (!(s->conn->lane_paused >> s->lane & 1u)) stream_resume(s); // its lane's queue holds it still
	return 0;
}

// The streams read from their remotes unless the client's send queue is over its mark, the
// connection is over its bandwidth or it may not queue more (the queue budget). `paused` is what
// stream.c looks at; this keeps it and every stream's read interest equal to the three reasons.
static void conn_sync_streams(hw_conn *c) {
	int want = c->bp_paused || c->throttled || c->budget_paused;
	if (want == c->paused) return;
	c->paused = want;
	hw_map_each(&c->streams, want ? pause_visit : resume_visit, NULL);
}

static void throttle_wake_cb(hw_loop *loop, void *ud) {
	hw_conn *c = ud;
	c->throttle_timer = NULL;
	// Charges made while it waited moved the end later: wait for that instead. A timer that cannot
	// be made lets the connection go (fail open on allocation, as the limiter does).
	uint64_t now = hw_loop_now_us(loop) / 1000ULL;
	if (now == 0) now = hw_now_ms();
	if (c->throttle_until > now) {
		c->throttle_timer = hw_loop_add_timer(loop, c->throttle_until - now, 0, throttle_wake_cb, c);
		if (c->throttle_timer) return;
	}
	c->throttled = 0;
	conn_apply_events(c);
	conn_sync_streams(c);
}

void conn_charge_bandwidth(hw_conn *c, size_t bytes) {
	hw_server *srv = c->w->server;
	if (!srv->bandwidth || c->closing) return;
	// The limiter is the process's (one virtual clock per client address, whatever worker its
	// connections are on), so a charge takes its lock and hashes the address. It is not paid per
	// packet: the connection buys bw_quantum bytes (10 ms of the rate) at a time and spends them
	// here, so a client of small packets costs one lookup per quantum, not one per packet. What is
	// bought and not spent is charged anyway: the limit is as strict as before, never looser, and
	// off by at most a quantum per connection.
	if (bytes <= c->bw_credit) {
		c->bw_credit -= bytes;
		return;
	}
	size_t need = bytes - c->bw_credit;
	size_t buy = need > srv->bw_quantum ? need : srv->bw_quantum;
	c->bw_credit = buy - need;
	// Charged even while paused: the bytes of a pass that was under way when the pause began still
	// moved, and skipping them made every pause too short (and a download free, since its bytes
	// arrive while the client's reads are the only thing stopped).
	uint64_t wait = hw_bandwidth_charge(srv->bandwidth, c->ip, buy);
	if (wait == 0) return;
	// Both directions stop until the virtual clock catches up: reads from the client, and reads
	// from every remote. Nothing is dropped; what is queued still drains. A pause under way is
	// lengthened, not re-armed: its timer looks at throttle_until when it fires.
	uint64_t now_ms = hw_loop_now_us(c->w->loop) / 1000ULL;
	if (now_ms == 0) now_ms = hw_now_ms();
	uint64_t until = now_ms + wait;
	if (until > c->throttle_until) c->throttle_until = until;
	if (!c->throttle_timer) c->throttle_timer = hw_loop_add_timer(c->w->loop, wait, 0, throttle_wake_cb, c);
	if (c->throttled || !c->throttle_timer) return;
	c->throttled = 1;
	conn_apply_events(c);
	conn_sync_streams(c);
}

// One stream on a connection may have the whole advertised window in flight; ten streams with
// the whole window each would make the server buffer tens of megabytes toward slow remotes and
// pay for it in copies. The budget (upload-window, by default the client's own send-queue mark)
// keeps the sum near one pipeline, which is plenty for one stream and keeps many streams on the
// fast path. It is its own key because the mark is also how long a small reply waits behind a
// download, and a short queue there is not a reason for a slow upload.
//
// The budget is shared by the streams that upload, not by every stream open: a browser keeps
// dozens of idle keep-alive sockets and UDP streams on one connection, and dividing by them gave
// an upload beside 30 idle streams 4 packets per refill where it should have had 128. A stream
// counts from the window it spends for UPLOAD_ACTIVE_MS to twice that (two periods, so that no
// stream drops out at a period's edge), and for as long as its refill is held behind a slow
// remote, which is when it holds the server's memory. Each share is in packets of the size that
// stream sends, not the connection's average, which a stream of small packets would drag down.
// O(1): a stream is in one of three counts, and a new period moves the current one to the last.
#define UPLOAD_ACTIVE_MS 2000

static void conn_upload_unlink(hw_conn *c, hw_stream *s) {
	if (s->up_held) {
		c->up_held--;
		s->up_held = 0;
	} else if (s->up_epoch != 0 && s->up_epoch == c->up_epoch) {
		c->up_cur--;
	} else if (s->up_epoch != 0 && s->up_epoch + 1 == c->up_epoch) {
		c->up_prev--;
	}
	s->up_epoch = 0;
}

static void conn_upload_mark(hw_conn *c, hw_stream *s) {
	uint64_t epoch = (hw_loop_now_us(c->w->loop) / 1000) / UPLOAD_ACTIVE_MS + 2; // never 0 or 1: 0 is "never"
	conn_upload_unlink(c, s);
	if (epoch != c->up_epoch) {
		c->up_prev = epoch == c->up_epoch + 1 ? c->up_cur : 0;
		c->up_cur = 0;
		c->up_epoch = epoch;
	}
	s->up_epoch = epoch;
	c->up_cur++;
}

void conn_upload_hold(hw_conn *c, hw_stream *s, int held) {
	if (!held) {
		conn_upload_mark(c, s);
		return;
	}
	conn_upload_unlink(c, s);
	s->up_held = 1;
	c->up_held++;
}

void conn_upload_forget(hw_conn *c, hw_stream *s) {
	conn_upload_unlink(c, s);
}

uint32_t conn_window(hw_conn *c, hw_stream *s) {
	const hw_server *srv = c->w->server;
	conn_upload_mark(c, s);
	size_t streams = (size_t)c->up_cur + c->up_prev + c->up_held; // s is one of them
	size_t pkt = s->pkt_avg ? s->pkt_avg : c->pkt_avg ? c->pkt_avg : 64 * 1024;
	size_t w = cfg_upload_window(&srv->cfg) / streams / pkt;
	if (w < CONN_WINDOW_MIN) w = CONN_WINDOW_MIN;
	if (w > srv->window) w = srv->window;
	return (uint32_t)w;
}

// ---- the queue budget
//
// Every queue is bounded per stream or per connection, and the connections of one address only
// by max-concurrent-connections-per-ip, which is thousands: on their own, one address could make
// the server hold that many times conn-queue-max. server-queue-max bounds what every connection
// together queues toward its client and its remotes, and server-queue-max-per-ip what those of
// one client address do, so that no address can take the whole of it.
//
// The budget is shared by all workers and locked, so a connection takes and gives back whole
// chunks of it, never bytes: it holds what it queues rounded down to a chunk, takes a chunk when
// its queues pass the next one and gives back only once they are a chunk below what it holds,
// or all of it once they are under one chunk.
// Below one chunk it never touches the lock, and a queue swinging between the backpressure marks
// costs a few locked operations per megabyte that moves. What a connection queues uncounted is
// under one chunk.
//
// A refused take is a pause, never a drop: the connection stops reading its client and its
// remotes (conn_reads_stopped, conn_sync_streams), and everything it has queued still drains.
// It goes on as soon as it can take again or its own queues have drained to what it holds, so
// it needs no timer: draining is what calls this. A connection whose peers never read is held
// for as long as they do not, and closed by client-write-timeout-s for its client.
#define BUDGET_CHUNK (1024 * 1024)

static void conn_budget_sync(hw_conn *c) {
	hw_budget *b = c->w->server->queue_budget;
	// Only an upgraded connection: c->ip may still change before that, and an HTTP reply is small.
	if (!b || c->closing || c->state != CONN_WS) return;
	uint64_t queued = (uint64_t)c->queued_out + c->q_client;
	uint64_t want = queued / BUDGET_CHUNK * BUDGET_CHUNK;
	int pause = 0;
	if (want > c->budget_held) {
		int r = hw_budget_take(b, c->ip, want - c->budget_held);
		if (r == 1) {
			c->budget_held = want;
		} else if (r == 0) {
			pause = 1;
		} // -1: no memory for the count, let through uncounted (fail open)
	} else if (c->budget_held > want + BUDGET_CHUNK || (want == 0 && c->budget_held > 0)) {
		// One chunk is kept against a queue that swings, but not by a queue that has drained:
		// idle connections would hold a chunk each of their address's share.
		uint64_t keep = want ? want + BUDGET_CHUNK : 0;
		hw_budget_give(b, c->ip, c->budget_held - keep);
		c->budget_held = keep;
	}
	if (pause == c->budget_paused) return;
	c->budget_paused = pause;
	if (pause) {
		HW_DEBUG("conn", "%s (%s): %llu bytes queued, over the queue budget: pausing", c->peer, c->ip,
		         (unsigned long long)queued);
		HW_STAT_INC(c->w->server, queue_budget_pauses);
	}
	conn_apply_events(c);
	conn_sync_streams(c);
}

// The same budget in bytes for upload credit, which needs no packet size: a stream may have this
// much queued or in flight toward its remote past what reached it.
uint64_t conn_upload_budget(const hw_conn *c) {
	size_t streams = hw_map_count(&c->streams);
	size_t b = cfg_upload_window(&c->w->server->cfg) / (streams ? streams : 1);
	if (b < UPLOAD_BUDGET_MIN) b = UPLOAD_BUDGET_MIN;
	if (b > c->up_window) b = c->up_window;
	return b;
}

void conn_queue_add(hw_conn *c, size_t n) {
	c->queued_out += n;
	if (!c->read_paused && c->queued_out > c->w->server->cfg.conn_queue_max) {
		HW_DEBUG("conn", "%s: %zu bytes queued toward remotes, pausing reads", c->peer, c->queued_out);
		c->read_paused = 1;
		conn_apply_events(c);
	}
	if (c->w->server->queue_budget) conn_budget_sync(c);
}

void conn_queue_sub(hw_conn *c, size_t n) {
	c->queued_out -= n < c->queued_out ? n : c->queued_out;
	if (c->read_paused && c->queued_out < c->w->server->cfg.conn_queue_max / 2) {
		c->read_paused = 0;
		conn_apply_events(c);
	}
	if (c->w->server->queue_budget) conn_budget_sync(c);
}

// ---------------------------------------------------------------------------------- writing

static int arm_write(hw_conn *c, int on) {
	if (c->write_armed == on) return 0;
	c->write_armed = on;
	// Edge-triggered, the mask holds WRITE whatever this says, and conn_apply_events would defer
	// a read at every short write.
	if (!hw_loop_has_edge() || c->wt) conn_apply_events(c);
	return 0;
}

// ---- relay pipes
//
// The kernel charges pipe memory to the user and, past fs.pipe-user-pages-soft, hands out pipes of
// two pages that cannot be enlarged. A pipe that small turns every splice into an 8 KiB relay, far
// slower than copying, so anything under PIPE_MIN is refused and the stream copies instead (and
// the worker waits a while before asking again: the pressure may come from other processes of
// the same user, or from this server's own bulk streams). A pipe costs two descriptors and is
// opened only when a stream goes bulk. It is given back when the stream stops being bulk
// (stream_read) or has not filled it for a whole sweep (conn_sweep_pipes): a pipe kept for the
// stream's life was 1 MiB of that budget for every connection that once downloaded something,
// and 64 of them on a stock limit made every later download on the box copy.
#define PIPE_WANT_BULK (1024 * 1024)
#define PIPE_WANT      (512 * 1024)
#define PIPE_MIN       (256 * 1024)
#define PIPE_RETRY_MS  2000
#define PIPE_FILLS     4 // splices per frame: a socket hands a large backlog over in pieces

static hw_spipe *spipe_open(hw_worker *w, hw_stream *s) {
	uint64_t now = hw_loop_now_us(w->loop) / 1000ULL;
	if (now == 0) now = hw_now_ms();
	if (now < w->pipe_retry_ms) return NULL;
	hw_spipe *p = spipe_alloc();
	if (!p) return NULL;
	int want = atomic_load_explicit(&w->server->relay_pipes, memory_order_relaxed) < 64 ? PIPE_WANT_BULK : PIPE_WANT;
	if (hw_sys_relay_pipe(p->fd, want, PIPE_MIN, &p->size) != 0) {
		// ENOBUFS is the pipe memory limit (fs.pipe-user-pages-soft); ENOTSUP a kernel that does
		// not splice. Log at INFO once a minute when refused so operators notice (O2).
		if (errno != ENOTSUP && now >= w->pipe_warn_ms) {
			w->pipe_warn_ms = now + 60000;
			HW_INFO("server", "worker %d: relay pipe refused (%s); copying (check fs.pipe-user-pages-soft)", w->index,
			        strerror(errno));
		} else {
			HW_DEBUG("server", "worker %d: no relay pipe of %d bytes (%s); copying", w->index, PIPE_MIN,
			         strerror(errno));
		}
		spipe_free_mem(p);
		w->pipe_retry_ms = now + PIPE_RETRY_MS;
		return NULL;
	}
	p->stream = s;
	atomic_fetch_add_explicit(&w->server->relay_pipes, 1, memory_order_relaxed);
	return p;
}

static void spipe_free(hw_server *srv, hw_spipe *p) {
	close(p->fd[0]);
	close(p->fd[1]);
	spipe_free_mem(p);
	atomic_fetch_sub_explicit(&srv->relay_pipes, 1, memory_order_relaxed);
}

void conn_pipe_drop(hw_stream *s) {
	hw_spipe *p = s->pipe;
	if (!p) return;
	s->pipe = NULL;
	s->conn->pipes_held--;
	if (p->pending > 0) {
		p->stream = NULL; // its payload is already framed on the wire: the queue finishes and frees it
	} else {
		spipe_free(s->conn->w->server, p);
	}
}

static int pipe_idle_visit(uint32_t key, void *value, void *ud) {
	(void)key;
	(void)ud;
	hw_stream *s = value;
	if (!s->pipe) return 0;
	// A pipe with a payload in it is busy whatever the stream did since; the stream is parked on it.
	if (!s->pipe_used && s->pipe->pending == 0) conn_pipe_drop(s);
	s->pipe_used = 0;
	return 0;
}

// The streams that have not filled their pipe since the last sweep give it back. One that goes
// bulk again opens another (a pipe2 and a fcntl, once per busy spell, not per read).
static void conn_sweep_pipes(hw_conn *c) {
	if (c->pipes_held > 0) hw_map_each(&c->streams, pipe_idle_visit, NULL);
}

static int mark_push(hw_conn *c, hw_spipe *p, size_t n) {
	if (c->mark_count == c->mark_cap) {
		size_t cap = c->mark_cap ? c->mark_cap * 2 : 8;
		hw_pipe_mark *m = malloc(cap * sizeof(*m));
		if (!m) return -1;
		for (size_t i = 0; i < c->mark_count; i++) m[i] = c->marks[(c->mark_head + i) % c->mark_cap];
		free(c->marks);
		c->marks = m;
		c->mark_head = 0;
		c->mark_cap = cap;
	}
	hw_pipe_mark *m = &c->marks[(c->mark_head + c->mark_count) % c->mark_cap];
	m->at = c->wsent + hw_buf_avail(&c->wbuf);
	m->n = n;
	m->p = p;
	c->mark_count++;
	c->pipe_bytes += n;
	p->pending += n;
	return 0;
}

// The head mark's payload is on the wire (or the connection is going away, and m->n of it never
// will be). A pipe whose stream has closed is freed with the last payload owed from it.
static void mark_pop(hw_conn *c) {
	hw_pipe_mark *m = &c->marks[c->mark_head];
	hw_spipe *p = m->p;
	c->pipe_bytes -= m->n;
	c->mark_head = (c->mark_head + 1) % c->mark_cap;
	c->mark_count--;
	p->pending -= m->n;
	if (!p->stream) {
		if (p->pending == 0) spipe_free(c->w->server, p);
	} else if (!c->closing && (!c->write_armed || p->pending <= p->size / 4)) {
		stream_unpark(p->stream);
	}
}

static void marks_free(hw_conn *c) {
	while (c->mark_count > 0) mark_pop(c);
}

// Where the next frame queued in wbuf will begin, in wsent's count.
static uint64_t conn_wbuf_end(const hw_conn *c) {
	return c->wsent + hw_buf_avail(&c->wbuf);
}

// Everything queued toward the client: the write buffer plus the payloads still in pipes.
static size_t conn_queued(const hw_conn *c) {
	if (c->wt) return wt_conn_queued(c->wt); // the session's queue stands in for wbuf
	return hw_buf_avail(&c->wbuf) + c->pipe_bytes + hw_buf_avail(&c->pri);
}

size_t conn_queued_bytes(const hw_conn *c) {
	return conn_queued(c);
}

typedef struct {
	uint32_t lanes;
	int pause;
} lane_visit_arg;

static int lane_visit(uint32_t key, void *value, void *ud) {
	hw_stream *s = value;
	const lane_visit_arg *a = ud;
	if (!(a->lanes >> s->lane & 1u)) return 0;
	if (a->pause) {
		stream_pause(s);
	} else if (!s->conn->paused) {
		stream_resume(s);
	}
	return 0;
}

// WebTransport with lanes: each lane's own queue pauses the remotes of the streams on it past the
// high-water mark and resumes them under a quarter of it, so a lane that waits for the client's
// credit (or a lost packet) holds up only its own streams. The session's mark, past which every
// stream pauses as on a WebSocket, is the open lanes' marks together. Lane 0 alone is the
// WebSocket rule, and nothing pauses per lane. Returns the session's mark.
static size_t conn_wt_lane_marks(hw_conn *c, size_t high) {
	uint32_t open = wt_conn_lanes(c->wt);
	uint32_t want = 0;
	size_t n = 0;
	if (open & ~1u) {
		for (int i = 0; i < HW_WT_LANES_MAX; i++) {
			uint32_t bit = 1u << i;
			if (!(open & bit)) continue;
			n++;
			size_t q = wt_conn_lane_queued(c->wt, i);
			if (q > high || ((c->lane_paused & bit) && q >= high / 4)) want |= bit;
		}
	}
	if (want != c->lane_paused) {
		lane_visit_arg on = {want & ~c->lane_paused, 1};
		lane_visit_arg off = {c->lane_paused & ~want, 0};
		c->lane_paused = want;
		if (on.lanes) hw_map_each(&c->streams, lane_visit, &on);
		if (off.lanes) hw_map_each(&c->streams, lane_visit, &off);
	}
	return n ? n * high : high;
}

static void conn_backpressure(hw_conn *c) {
	size_t queued = conn_queued(c);
	size_t high = c->w->server->cfg.ws_write_high_water;
	c->q_client = queued;
	conn_budget_sync(c);
	if (c->closing) return;
	if (c->wt) high = conn_wt_lane_marks(c, high);
	if (!c->bp_paused && queued > high) {
		c->bp_paused = 1;
		conn_sync_streams(c);
	} else if (c->bp_paused && queued < high / 4) {
		c->bp_paused = 0;
		conn_sync_streams(c);
	}
	// Pausing the remotes bounds what they add, not what the client makes the server say: every
	// ping is answered and every refused CONNECT gets a CLOSE, so a client that sends those and
	// never reads would grow this queue without limit. At twice the mark the server stops
	// listening to it until it has read down to the mark. No reply is larger than what caused it,
	// so the overshoot is one read. A client that never reads again is closed by the sweep.
	if (!c->wr_stalled && queued > 2 * high) {
		HW_DEBUG("conn", "%s: %zu bytes queued for a client that is not reading, pausing its reads", c->peer, queued);
		c->wr_stalled = 1;
		conn_apply_events(c);
	} else if (c->wr_stalled && queued <= high) {
		c->wr_stalled = 0;
		conn_apply_events(c);
	}
}

static void ws_fail(hw_conn *c, uint16_t code);

void conn_sweep(hw_worker *w) {
	const hw_server_config *cfg = &w->server->cfg;
	uint64_t now = hw_loop_now_us(w->loop) / 1000ULL;
	if (now == 0) now = hw_now_ms();
	uint64_t write_ms = (uint64_t)cfg->client_write_timeout_s * 1000;
	uint64_t idle_ms = (uint64_t)cfg->idle_timeout_s * 1000;
	hw_conn *next;
	for (hw_conn *c = w->conns; c; c = next) {
		next = c->lnext; // conn_close leaves the list alone: the connection is unlinked when it is freed
		if (c->closing) continue;
		if (c->state == CONN_HTTP && c->http_ka_deadline_ms > 0 && now >= c->http_ka_deadline_ms) {
			HW_DEBUG("conn", "%s: keep-alive timeout", c->peer);
			conn_close(c);
			continue;
		}
		if (c->state == CONN_RPROXY && c->rproxy) {
			hw_rproxy_check_timeout(c->rproxy, now);
			if (c->closing) continue;
		}
		int idle_sweep = !c->heard && !c->wrote;
		if (c->heard || c->active_ms == 0) c->active_ms = now;
		c->heard = 0;
		if (c->wrote || (conn_queued(c) == 0 && c->file_rem == 0)) {
			c->stall_ms = 0;
		} else if (c->stall_ms == 0) {
			c->stall_ms = now;
		} else if (write_ms > 0 && now - c->stall_ms >= write_ms) {
			HW_INFO("conn", "%s: closing, %llu bytes queued and the client has read nothing for %d s", c->peer,
			        (unsigned long long)(conn_queued(c) + c->file_rem), cfg->client_write_timeout_s);
			conn_close(c);
			continue;
		}
		c->wrote = 0;
		conn_sweep_pipes(c);
		// Reclaim empty buffers on all drained connections (including lightly active and WT
		// sessions) so 50k quiet clients hold ~1.5 KiB each; trim oversized backlogged wbufs.
		if (c->mark_count == 0) {
			if (hw_buf_avail(&c->rbuf) == 0) hw_buf_shrink(&c->rbuf, 0);
			if (hw_buf_avail(&c->wbuf) == 0) {
				hw_buf_shrink(&c->wbuf, 0);
			} else {
				hw_buf_trim(&c->wbuf, CONN_WBUF_TRIM_MIN);
			}
			if (hw_buf_avail(&c->pri) == 0) hw_buf_shrink(&c->pri, 0);
			if (!c->frag_active && hw_buf_avail(&c->frag) == 0) hw_buf_shrink(&c->frag, 0);
			if (idle_sweep && c->read_chunk > CONN_READ_CHUNK_INIT) c->read_chunk = CONN_READ_CHUNK_INIT;
		}
		if (idle_ms > 0 && c->state == CONN_WS && hw_map_count(&c->streams) == 0 && now - c->active_ms >= idle_ms) {
			HW_DEBUG("conn", "%s: idle for %d s with no streams, closing", c->peer, cfg->idle_timeout_s);
			ws_fail(c, 1001);
		}
	}
}

// A drain's pass over the worker's connections (hw_server_drain), every DRAIN_TICK_MS. A WebSocket
// or WebTransport session with no stream open whose client has sent nothing for DRAIN_IDLE_MS is
// closed with 1001: it holds nothing that a close would lose, and its client reconnects to
// whichever server has the port by then. With `final` (the drain's time is up) every connection
// is closed: with 1001 where nothing is queued for it, since ws_fail writes its frame straight to
// the socket and it must not land inside a frame begun; plainly otherwise. A connection still in
// its HTTP head is left to its handshake timeout, unless `final`.
void conn_drain(hw_worker *w, int final) {
	uint64_t now = hw_now_ms();
	hw_conn *next;
	for (hw_conn *c = w->conns; c; c = next) {
		next = c->lnext;
		if (c->closing) continue;
		// What conn_sweep does with these, sooner: the client was heard since the last look.
		if (c->heard || c->active_ms == 0) c->active_ms = now;
		c->heard = 0;
		if (final) {
			if (c->state == CONN_WS && (c->wt || conn_queued(c) == 0)) {
				ws_fail(c, 1012);
			} else if (c->state == CONN_RPROXY && c->rproxy && hw_rproxy_upgraded(c->rproxy)) {
				(void)hw_rproxy_ws_close(c->rproxy, 1001, "going away", 1);
				conn_close(c);
			} else {
				conn_close(c);
			}
			continue;
		}
		if (c->state == CONN_HTTP && c->http_reqs > 0 && hw_buf_avail(&c->rbuf) == 0 &&
		    now - c->active_ms >= DRAIN_IDLE_MS) {
			HW_DEBUG("conn", "%s: draining, closing idle keep-alive http", c->peer);
			conn_close(c);
			continue;
		}
		if (c->state == CONN_RPROXY && c->rproxy && hw_rproxy_upgraded(c->rproxy)) {
			if (hw_rproxy_ws_close_sent(c->rproxy)) {
				conn_close(c);
			} else {
				uint64_t last_act = hw_rproxy_last_activity_ms(c->rproxy);
				if (last_act == 0) last_act = c->active_ms;
				if (now >= last_act && now - last_act >= DRAIN_IDLE_MS) {
					HW_DEBUG("conn", "%s: draining, closing idle upgraded rproxy ws", c->peer);
					(void)hw_rproxy_ws_close(c->rproxy, 1001, "going away", 0);
				}
			}
			continue;
		}
		if (c->state == CONN_WS && c->knet_raw_mode) {
			HW_DEBUG("conn", "%s: draining, closing raw knet ws", c->peer);
			ws_fail(c, 1012);
			continue;
		}
		if (c->state == CONN_WS && hw_map_count(&c->streams) == 0 && now - c->active_ms >= DRAIN_IDLE_MS) {
			HW_DEBUG("conn", "%s: draining, and no streams: closing", c->peer);
			ws_fail(c, 1001);
		}
	}
}

void conn_worker_stop(hw_worker *w) {
	uint8_t frame[HW_WS_MAX_HEADER + 2];
	size_t hlen = hw_ws_write_header(frame, 1, HW_WS_CLOSE, 2, NULL);
	frame[hlen] = (uint8_t)(1012 >> 8);
	frame[hlen + 1] = (uint8_t)1012;
	for (hw_conn *c = w->conns; c; c = c->lnext) {
		if (c->closing || c->wt || c->fd < 0) continue;
		if (c->state == CONN_RPROXY && c->rproxy && hw_rproxy_upgraded(c->rproxy)) {
			(void)hw_rproxy_ws_close(c->rproxy, 1001, "going away", 1);
			continue;
		}
		if (c->state != CONN_WS) continue;
		ssize_t r = c->tls ? hw_tls_tcp_write(c->tls, frame, hlen + 2)
		                   : hw_sys_send(c->fd, frame, hlen + 2, HW_MSG_NOSIGNAL | MSG_DONTWAIT);
		(void)r;
		if (c->tls) (void)hw_tls_tcp_shutdown(c->tls);
		shutdown(c->fd, SHUT_WR);
	}
	free(w->http_req_scratch);
	w->http_req_scratch = NULL;
}

// The heartbeat's sums over the worker's connections: their open streams and the bytes they hold
// queued in both directions.
void conn_tally(hw_worker *w, uint64_t *streams, uint64_t *queued) {
	uint64_t n = 0, q = 0;
	for (hw_conn *c = w->conns; c; c = c->lnext) {
		if (c->closing) continue;
		n += hw_map_count(&c->streams);
		q += (uint64_t)c->queued_out + c->q_client;
	}
	*streams = n;
	*queued = q;
}

// The wire length of a frame the server wrote (hw_ws_write_header: unmasked, the shortest length
// form), from its header, which wbuf always holds whole.
static uint64_t frame_wire_len(const uint8_t *p) {
	uint8_t code = p[1] & 0x7f;
	if (code < 126) return 2 + (uint64_t)code;
	if (code == 126) return 4 + ((uint64_t)p[2] << 8 | p[3]);
	uint64_t n = 0;
	for (int i = 0; i < 8; i++) n = n << 8 | p[2 + i];
	return 10 + n;
}

// n bytes from the head of wbuf have just been sent (they are still in it): move fr_end over the
// frames they began. Only the head mark can lie inside one of them, since a send stops at it, and
// a frame with a mark inside ends its part in wbuf there: its payload follows from the pipe. One
// header read per frame, and none for the bytes of a frame already begun.
static void conn_frames_walk(hw_conn *c, size_t n) {
	if (c->state != CONN_WS) return; // the HTTP head is not frames; http_process sets fr_end past it
	uint64_t to = c->wsent + n;
	const hw_pipe_mark *m = c->mark_count ? &c->marks[c->mark_head] : NULL;
	size_t avail = hw_buf_avail(&c->wbuf);
	if (c->fr_end < c->wsent) {
		// A writer moved wsent without fr_end. The offset below would wrap and read before wbuf.
		HW_WARN_LIMITED("conn", "%s: frame walk behind the queue by %llu bytes", c->peer,
		                (unsigned long long)(c->wsent - c->fr_end));
		c->fr_end = c->wsent;
	}
	while (c->fr_end < to) {
		// Every header lies whole inside wbuf and every frame moves fr_end forward. Should either
		// fail, the walk stops at what was sent instead of reading past wbuf, or taking a length
		// from outside it that wraps fr_end and keeps the walk going without end.
		size_t off = (size_t)(c->fr_end - c->wsent);
		const uint8_t *p = hw_buf_head(&c->wbuf) + off;
		size_t code = off + 2 <= avail ? (size_t)(p[1] & 0x7f) : 0;
		size_t hlen = code == 127 ? 10 : code == 126 ? 4 : 2;
		uint64_t len = off + hlen <= avail ? frame_wire_len(p) : 0;
		if (len < hlen || c->fr_end + len <= c->fr_end) {
			HW_WARN_LIMITED("conn", "%s: no frame header %llu bytes into the queue", c->peer, (unsigned long long)off);
			c->fr_end = to;
			return;
		}
		uint64_t end = c->fr_end + len;
		if (m && m->at > c->fr_end && m->at < end) end = m->at;
		c->fr_end = end;
	}
}

// The queue is wbuf with pipe payloads spliced in at the marks: bytes are sent from wbuf until
// the head mark's position, then that pipe is emptied into the socket, and so on. A frame header
// is always the last thing in wbuf before its mark, so frames never interleave.
//
// pri goes ahead of all that at the next frame boundary: where the frame under way has ended in
// wbuf and no pipe payload is owed at that point (a mark at wsent is the middle of a frame). Once a
// frame of pri has begun, pri is sent to its end before anything else.
//
// After a short write or a large splice the loops here and in conn_splice_data ask the kernel
// again, and about one call in eight comes back EAGAIN. That looks like waste and is not: taking
// the retries out (stop at the first short result, let epoll report the rest) removed 11% of the
// syscalls and made one busy connection 3 to 4% slower, because the retry that does find bytes
// saves a whole trip through epoll_wait.
void conn_flush(hw_conn *c) {
	if (c->closing) return;
	if (c->wt) {
		wt_conn_flush(c->wt);
		conn_backpressure(c);
		return;
	}
	for (;;) {
		size_t avail = hw_buf_avail(&c->wbuf);
		hw_pipe_mark *m = c->mark_count ? &c->marks[c->mark_head] : NULL;
		size_t ahead = hw_buf_avail(&c->pri);
		ssize_t n;
		if (!c->tls_wpend_len && ahead > 0 &&
		    (c->pri_mid || (!(m && m->at == c->wsent) && (c->fr_end <= c->wsent || avail == 0)))) {
			if (c->tls) {
				n = hw_tls_tcp_write(c->tls, hw_buf_head(&c->pri), ahead);
				if (n > 0) {
					size_t took = (size_t)n;
					hw_buf_consume(&c->pri, took);
					c->pri_mid = took < ahead;
					c->wrote = 1;
					continue;
				}
			} else {
				// pri, and behind it in the same call what wbuf holds up to its head mark: what goes
				// ahead costs no syscall of its own. When nothing follows, plain send() avoids
				// msghdr/iovec setup in the kernel.
				size_t more = avail;
				if (m && m->at - c->wsent < more) more = (size_t)(m->at - c->wsent);
				int flags = HW_MSG_NOSIGNAL | MSG_DONTWAIT;
				if (more == 0) {
					n = hw_sys_send(c->fd, hw_buf_head(&c->pri), ahead, flags);
				} else {
					struct iovec iov[2] = {
					    {.iov_base = (void *)(uintptr_t)hw_buf_head(&c->pri), .iov_len = ahead},
					    {.iov_base = (void *)(uintptr_t)hw_buf_head(&c->wbuf), .iov_len = more},
					};
					struct msghdr mh = {.msg_iov = iov, .msg_iovlen = 2};
					if (m && m->at - c->wsent == more) flags |= HW_MSG_MORE;
					n = hw_sys_sendmsg(c->fd, &mh, flags);
				}
				if (n > 0) {
					size_t took = (size_t)n < ahead ? (size_t)n : ahead;
					hw_buf_consume(&c->pri, took);
					c->pri_mid = took < ahead;
					size_t rest = (size_t)n - took;
					if (rest > 0) {
						conn_frames_walk(c, rest);
						hw_buf_consume(&c->wbuf, rest);
						c->wsent += (uint64_t)rest;
					}
					c->wrote = 1;
					continue;
				}
			}
		} else if (m && m->at == c->wsent) {
			// With a frame behind this payload, the payload's last partial segment waits for it
			// instead of leaving alone: on loopback a 128 KiB frame was two full segments and a
			// short third one, every frame.
			int more = hw_buf_avail(&c->wbuf) > 0 || c->mark_count > 1;
			n = hw_sys_splice(m->p->fd[0], c->fd, m->n, more);
			if (n > 0) {
				m->n -= (size_t)n;
				m->p->pending -= (size_t)n;
				c->pipe_bytes -= (size_t)n;
				c->wrote = 1;
				if (m->n == 0) mark_pop(c);
				continue;
			}
			if (n == 0) {
				// The pipe holds less than was promised in the frame header. That cannot be
				// repaired on the wire.
				HW_WARN("conn", "%s: relay pipe ran dry with %zu bytes owed", c->peer, m->n);
				conn_close(c);
				return;
			}
		} else if (avail > 0) {
			size_t want = avail;
			int flags = HW_MSG_NOSIGNAL | MSG_DONTWAIT;
			if (m && m->at - c->wsent <= want) {
				want = (size_t)(m->at - c->wsent);
				flags |= HW_MSG_MORE; // a payload follows from its pipe
			}
			if (ahead > 0 && c->fr_end - c->wsent < want) {
				want = (size_t)(c->fr_end - c->wsent); // to the end of this frame: pri goes next
				flags &= ~HW_MSG_MORE;
			}
			if (c->tls && c->tls_wpend_len > 0 && c->tls_wpend_len <= avail) {
				want = c->tls_wpend_len;
				flags &= ~HW_MSG_MORE;
			} else if (c->file_fd >= 0 && c->file_rem > 0) {
				flags |= HW_MSG_MORE;
			}
			n = c->tls ? hw_tls_tcp_write(c->tls, hw_buf_head(&c->wbuf), want)
			           : hw_sys_send(c->fd, hw_buf_head(&c->wbuf), want, flags);
			if (n > 0) {
				c->tls_wpend_len = 0;
				if ((size_t)n == avail && ahead == 0 && !m && c->file_fd < 0) {
					hw_buf_consume(&c->wbuf, (size_t)n);
					c->wsent += (uint64_t)n;
					c->fr_end = c->wsent;
					c->wrote = 1;
					break;
				}
				conn_frames_walk(c, (size_t)n);
				hw_buf_consume(&c->wbuf, (size_t)n);
				c->wsent += (uint64_t)n;
				c->wrote = 1;
				continue;
			}
		} else if (c->file_fd >= 0 && c->file_rem > 0) {
			if (c->tls) {
				// Avoid sendfile() on kTLS sockets: on Linux 6.12 txconf: sw, sendfile()
				// passes MSG_MORE per 16 KiB record and stalls ~208 ms whenever 16406 B < MSS
				// (0.1 MB/s vs 65.3 MB/s pread + write on frvr loopback).
				if (!c->w->scratch) {
					c->w->scratch = malloc(HW_READ_CHUNK);
					if (!c->w->scratch) {
						conn_close(c);
						return;
					}
				}
				size_t chunk = c->file_rem > HW_READ_CHUNK ? HW_READ_CHUNK : (size_t)c->file_rem;
				ssize_t nr = pread(c->file_fd, c->w->scratch, chunk, (off_t)c->file_off);
				if (nr > 0) {
					n = hw_tls_tcp_write(c->tls, c->w->scratch, (size_t)nr);
					if (n > 0) c->file_off += (uint64_t)n;
				} else if (nr < 0 && errno == EINTR) {
					continue;
				} else {
					n = 0;
				}
			} else {
				n = hw_sys_sendfile(c->fd, c->file_fd, &c->file_off, (size_t)c->file_rem);
			}
			if (n > 0) {
				c->file_rem -= (uint64_t)n;
				c->wrote = 1;
				if (c->file_rem == 0) {
					conn_release_file_fd(c);
					break;
				}
				continue;
			}
			if (n == 0) {
				if (c->file_rem > 0) c->http_keepalive = 0;
				conn_release_file_fd(c);
				c->file_rem = 0;
				break;
			}
		} else {
			break;
		}
		if (n < 0 && errno == EINTR) continue;
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			if (c->tls && avail > 0 && c->tls_wpend_len == 0 && !(ahead > 0 && c->pri_mid) &&
			    !(m && m->at == c->wsent)) {
				// Recompute `want` would be messy; preserve OpenSSL's exact wpend size via c->tls_wpend_len.
				size_t pwant = avail;
				if (m && m->at - c->wsent <= pwant) pwant = (size_t)(m->at - c->wsent);
				if (ahead > 0 && c->fr_end - c->wsent < pwant) pwant = (size_t)(c->fr_end - c->wsent);
				c->tls_wpend_len = pwant;
			}
			arm_write(c, 1);
			conn_backpressure(c);
			return;
		}
		HW_DEBUG("conn", "%s: send: %s", c->peer, strerror(errno));
		conn_close(c);
		return;
	}
	arm_write(c, 0);
	if (c->wbuf.cap > CONN_WBUF_KEEP) hw_buf_shrink(&c->wbuf, CONN_WBUF_KEEP);
	if (c->pri.cap > CONN_PRI_KEEP) hw_buf_shrink(&c->pri, CONN_PRI_KEEP);
	if (c->bp_paused || c->wr_stalled || c->budget_held || c->pipe_bytes > 0 || hw_buf_avail(&c->wbuf) > 0 ||
	    hw_buf_avail(&c->pri) > 0) {
		conn_backpressure(c);
	}
	if (c->state == CONN_HTTP_REPLY && c->file_fd < 0) {
		if (conn_sse_is_active(c)) return;
		if (c->http_keepalive) {
			conn_http_reset(c, 0);
		} else {
			conn_close(c);
		}
	}
}

static void conn_kick(hw_conn *c) {
	if (c->closing) return;
	if (c->write_armed && !c->wt) {
		conn_backpressure(c);
		return;
	}
	if (hw_buf_avail(&c->wbuf) >= CONN_DEFER_MAX || c->pipe_bytes >= 4 * c->w->frame_max || c->write_armed) {
		conn_flush(c);
		return;
	}
	if (!c->flush_queued) {
		c->flush_queued = 1;
		c->flush_next = c->w->flush_head;
		c->w->flush_head = c;
	}
}

// Every connection on the list is still allocated: one that closed during this batch is freed by a
// task posted to the next iteration, and the list is emptied here before that task can run.
void conn_batch_end(hw_loop *loop, void *ud) {
	hw_worker *w = ud;
	hw_conn *c = w->flush_head;
	w->flush_head = NULL;
	while (c) {
		hw_conn *next = c->flush_next;
		c->flush_queued = 0;
		c->flush_next = NULL;
		conn_flush(c); // returns at once when the connection is closing
		c = next;
	}
	// Promote before this call's closes join tcp_pool_wait. After them, a socket closed during
	// a pass went wait -> ready in that pass's call and ready -> pool in the next pass's first
	// call, which runs before its epoll_wait when posted tasks ran: the disconnect's HUP edge was
	// still queued and reached the stream the socket was rebound to.
	uint64_t iter = hw_loop_iterations(loop);
	if (iter != w->tcp_pool_iter) {
		w->tcp_pool_iter = iter;
		if (w->tcp_pool_ready_n > 0) {
			int n = w->tcp_pool_ready_n;
			w->tcp_pool_ready_n = 0;
			for (int i = 0; i < n; i++) {
				if (w->tcp_pool_n < HW_TCP_POOL_MAX) {
					w->tcp_pool[w->tcp_pool_n++] = w->tcp_pool_ready[i];
				} else {
					close(w->tcp_pool_ready[i]);
				}
			}
		}
		if (w->tcp_pool_wait_n > 0) {
			int n = w->tcp_pool_wait_n;
			w->tcp_pool_wait_n = 0;
			for (int i = 0; i < n; i++) {
				w->tcp_pool_ready[w->tcp_pool_ready_n++] = w->tcp_pool_wait[i];
			}
		}
	}
	if (w->tcp_close_n > 0) {
		int n = w->tcp_close_n;
		w->tcp_close_n = 0;
		if (n >= 2 && !w->uring_tried) {
			w->uring_tried = 1;
			w->uring = hw_sys_uring_new();
		}
		uint8_t reused[HW_TCP_POOL_MAX];
		hw_sys_tcp_reset_reuse_batch(w->uring, w->tcp_close_batch, n, reused);
		for (int i = 0; i < n; i++) {
			if (reused[i]) {
				if (w->tcp_pool_wait_n < HW_TCP_POOL_MAX) {
					w->tcp_pool_wait[w->tcp_pool_wait_n++] = w->tcp_close_batch[i];
				} else {
					close(w->tcp_close_batch[i]);
				}
			}
		}
	}
}

// The payload of one DATA packet toward this client: within max-message-size and the worker's frame
// cap (worker_frame_cap in server.c), or CONN_FRAME_MAX for a WebTransport session.
size_t conn_frame_payload_max(const hw_conn *c) {
	size_t max = c->w->server->cfg.max_message_size - HW_WISP_HEADER_LEN;
	size_t cap = c->wt ? CONN_FRAME_MAX : (c->pkt_avg >= CONN_PT_MIN ? HW_FRAME_BUSY_MAX : c->w->frame_max);
	if (max > cap) max = cap;
	return max < 1 ? 1 : max;
}

static size_t frame_payload_max(const hw_conn *c) {
	return conn_frame_payload_max(c);
}

ssize_t conn_splice_data(hw_conn *c, hw_stream *s, size_t max) {
	if (c->throttled || c->wt || c->tls) return -2; // a TLS/WT session's bytes are copied, never spliced
	hw_spipe *p = s->pipe;
	if (!p) {
		p = s->pipe = spipe_open(c->w, s);
		if (!p) return -2;
		c->pipes_held++;
	}
	// Flush the pipe before parking if the client socket is not backed up (!write_armed), avoiding
	// redundant epoll_ctl park/unpark cycles when a single stream fills its 1 MiB pipe mid-event.
	if (p->pending + HW_READ_CHUNK > p->size && !c->write_armed) {
		conn_flush(c);
		if (c->closing) return -1;
	}
	if (p->pending + HW_READ_CHUNK > p->size || (p->pending >= p->size / 2 && c->write_armed)) return -3;
	s->pipe_used = 1;
	size_t cap = frame_payload_max(c);
	if (cap > p->size - p->pending) cap = p->size - p->pending;
	if (cap > max) cap = max; // the stream's credit: never a byte more is taken from the remote
	int fills = cap > HW_FRAME_MAX ? 6 : PIPE_FILLS;
	size_t got = 0;
	for (int i = 0; i < fills && got < cap; i++) {
		ssize_t n = hw_sys_splice(s->fd, p->fd[1], cap - got, 0);
		if (n > 0) {
			got += (size_t)n;
			if ((size_t)n < HW_READ_CHUNK) break; // a small piece: the socket is drained
			continue;
		}
		if (got > 0) break; // EOF or an error after some bytes: the next call reports it
		if (n < 0 && (errno == EINVAL || errno == ENOSYS)) return -2; // not spliceable: copy instead
		return n;
	}

	uint8_t hdr[HW_WS_MAX_HEADER + HW_WISP_HEADER_LEN];
	size_t hlen = hw_ws_write_header(hdr, 1, HW_WS_BINARY, HW_WISP_HEADER_LEN + (uint64_t)got, NULL);
	hw_wisp_write_header(hdr + hlen, HW_WISP_DATA, s->id);
	hlen += HW_WISP_HEADER_LEN;
	if (hw_buf_append(&c->wbuf, hdr, hlen) != 0 || mark_push(c, p, got) != 0) {
		// The payload is in the pipe but cannot be framed: nothing sane can follow on this stream.
		conn_close(c);
		return (ssize_t)got;
	}
	s->q_end = conn_wbuf_end(c); // the mark's position: the payload is owed there
	conn_wb_add_out(c, (uint64_t)got);
	conn_charge_bandwidth(c, got);
	conn_kick(c);
	return (ssize_t)got;
}

ssize_t conn_recv_data(hw_conn *c, hw_stream *s, size_t max) {
	if (c->closing || c->wt) return -2;
	size_t fmax = frame_payload_max(c);
	if (max > fmax) max = fmax;
	if (max == 0) return -2;
	// Reserve the exact WS header size needed for the maximum possible payload:
	//   max <= 120   -> 2B WS + 5B Wisp =  7B (plen <= 125; zero memmove)
	//   max <= 65530 -> 4B WS + 5B Wisp =  9B (plen <= 65535)
	//   max > 65530  -> 10B WS + 5B Wisp = 15B (plen > 65535)
	size_t hdr_res = (max <= 120) ? 2u : (max <= 65530 ? 4u : 10u);
	size_t total_res = hdr_res + HW_WISP_HEADER_LEN;
	if (hw_buf_reserve(&c->wbuf, total_res + max) != 0) {
		conn_close(c);
		return -1;
	}
	uint8_t *dst = hw_buf_tail(&c->wbuf);
	ssize_t n = hw_sys_recv(s->fd, dst + total_res, max, MSG_DONTWAIT);
	if (n < 0 || (n == 0 && s->type != HW_STREAM_UDP)) return n;
	size_t plen = HW_WISP_HEADER_LEN + (size_t)n;
	size_t ws_hlen = (plen <= 125) ? 2u : (plen <= 65535 ? 4u : 10u);
	if (ws_hlen == hdr_res) {
		hw_ws_write_header(dst, 1, HW_WS_BINARY, plen, NULL);
		dst[ws_hlen] = HW_WISP_DATA;
		hw_put_le32(dst + ws_hlen + 1, s->id);
		hw_buf_commit(&c->wbuf, total_res + (size_t)n);
	} else {
		size_t lead = hdr_res - ws_hlen;
		if (hw_buf_avail(&c->wbuf) == 0) {
			hw_ws_write_header(dst + lead, 1, HW_WS_BINARY, plen, NULL);
			dst[lead + ws_hlen] = HW_WISP_DATA;
			hw_put_le32(dst + lead + ws_hlen + 1, s->id);
			c->wbuf.off = c->wbuf.len + lead;
			c->wbuf.len += total_res + (size_t)n;
		} else {
			hw_ws_write_header(dst, 1, HW_WS_BINARY, plen, NULL);
			dst[ws_hlen] = HW_WISP_DATA;
			hw_put_le32(dst + ws_hlen + 1, s->id);
			memmove(dst + ws_hlen + HW_WISP_HEADER_LEN, dst + total_res, (size_t)n);
			hw_buf_commit(&c->wbuf, ws_hlen + plen);
		}
	}
	s->q_end = conn_wbuf_end(c);
	conn_wb_add_out(c, (uint64_t)n);
	conn_charge_bandwidth(c, (size_t)n);
	conn_kick(c);
	return n;
}

// Reserve room for a frame header + payload of `len` and write the header. Returns the payload
// pointer or NULL (ENOMEM; the connection is closed).
static uint8_t *frame_begin(hw_conn *c, size_t len) {
	size_t hlen = hw_ws_header_len(len, 0);
	if (hw_buf_reserve(&c->wbuf, hlen + len) != 0) {
		conn_close(c);
		return NULL;
	}
	uint8_t *p = hw_buf_tail(&c->wbuf);
	hw_ws_write_header(p, 1, HW_WS_BINARY, len, NULL);
	hw_buf_commit(&c->wbuf, hlen + len);
	return p + hlen;
}

// The lane a packet for stream id goes on over WebTransport: stream 0's is lane 0, an open
// stream's is its own, and one for a stream that is not open (the CLOSE that refuses a CONNECT)
// goes where the packet that caused it came from.
static int conn_wt_lane(hw_conn *c, uint32_t id) {
	if (id == 0) return 0;
	const hw_stream *s = conn_find_stream(c, id);
	return s ? s->lane : c->rx_lane;
}

static int conn_wt_send_packet(hw_conn *c, const uint8_t *packet, size_t len, int lane) {
	if (wt_conn_send(c->wt, lane, packet, len, 0) != 0) {
		conn_close(c);
		return -1;
	}
	conn_kick(c);
	return 0;
}

int conn_send_packet(hw_conn *c, const uint8_t *packet, size_t len) {
	if (c->closing) return -1;
	if (c->wt) {
		// A CLOSE on stream 0 ends the connection: the session's close carries its reason as the code,
		// as it carries ws_fail's, so a page that missed the packet still learns why.
		if (!c->wt_code && len > HW_WISP_HEADER_LEN && packet[0] == HW_WISP_CLOSE && hw_le32(packet + 1) == 0) {
			c->wt_code = packet[HW_WISP_HEADER_LEN];
		}
		return conn_wt_send_packet(c, packet, len, conn_wt_lane(c, hw_le32(packet + 1)));
	}
	uint8_t *p = frame_begin(c, len);
	if (!p) return -1;
	memcpy(p, packet, len);
	conn_kick(c);
	return c->closing ? -1 : 0;
}

// The same over a WebTransport session: each packet laid out whole for hw_wt, and a UDP stream's
// sent as a datagram where it fits one, so that a lost one is lost and holds nothing up.
static int conn_wt_send_data_no_kick(hw_conn *c, hw_stream *s, const uint8_t *data, size_t len) {
	int unreliable = s && s->type == HW_STREAM_UDP;
	int lane = s ? s->lane : c->rx_lane;
	size_t max = frame_payload_max(c);
	if (max > HW_WT_SCRATCH_LEN - HW_WISP_HEADER_LEN) max = HW_WT_SCRATCH_LEN - HW_WISP_HEADER_LEN;
	do {
		size_t n = len < max ? len : max;
		uint8_t *p = wt_conn_scratch(c->wt);
		hw_wisp_write_header(p, HW_WISP_DATA, s->id);
		memcpy(p + HW_WISP_HEADER_LEN, data, n);
		if (wt_conn_send(c->wt, lane, p, HW_WISP_HEADER_LEN + n, unreliable) != 0) {
			conn_close(c);
			return -1;
		}
		data += n;
		len -= n;
	} while (len > 0);
	return c->closing ? -1 : 0;
}

static int conn_wt_send_data(hw_conn *c, hw_stream *s, const uint8_t *data, size_t len) {
	size_t total = len;
	if (conn_wt_send_data_no_kick(c, s, data, len) != 0) return -1;
	conn_wb_add_out(c, total);
	conn_charge_bandwidth(c, total);
	conn_kick(c);
	return c->closing ? -1 : 0;
}

int conn_send_data(hw_conn *c, hw_stream *s, const uint8_t *data, size_t len) {
	if (c->closing) return -1;
	if (c->wt) return conn_wt_send_data(c, s, data, len);
	// One remote read may be larger than a packet may carry: it goes out as several DATA packets,
	// each within max-message-size, so a strict peer never sees an oversize frame.
	size_t max = frame_payload_max(c);
	size_t total = len;
	size_t nframes = len == 0 ? 1 : (len + max - 1) / max;
	if (hw_buf_reserve(&c->wbuf, total + nframes * (HW_WS_MAX_HEADER + HW_WISP_HEADER_LEN)) != 0) {
		conn_close(c);
		return -1;
	}
	uint8_t *dst = hw_buf_tail(&c->wbuf);
	uint8_t *cur = dst;
	do {
		size_t n = len < max ? len : max;
		size_t plen = HW_WISP_HEADER_LEN + n;
		cur[0] = (uint8_t)(0x80u | HW_WS_BINARY);
		if (plen <= 125) {
			cur[1] = (uint8_t)plen;
			cur += 2;
		} else if (plen <= 65535) {
			cur[1] = 126;
			cur[2] = (uint8_t)(plen >> 8);
			cur[3] = (uint8_t)plen;
			cur += 4;
		} else {
			cur[1] = 127;
			uint64_t be = __builtin_bswap64((uint64_t)plen);
			memcpy(cur + 2, &be, 8);
			cur += 10;
		}
		cur[0] = HW_WISP_DATA;
		hw_put_le32(cur + 1, s->id);
		cur += HW_WISP_HEADER_LEN;
		if (n) {
			memcpy(cur, data, n);
			cur += n;
		}
		data += n;
		len -= n;
	} while (len > 0);
	hw_buf_commit(&c->wbuf, (size_t)(cur - dst));
	s->q_end = conn_wbuf_end(c);
	conn_wb_add_out(c, total);
	conn_charge_bandwidth(c, total);
	conn_kick(c);
	return c->closing ? -1 : 0;
}

// Batched UDP datagrams toward the client: packs all `count` frames into c->wbuf in one pass,
// bumping bytes_out, bandwidth and conn_kick once so a 32-datagram burst leaves in a single send().
int conn_send_data_batch(hw_conn *c, hw_stream *s, uint8_t *const *bufs, const size_t *lens, int count,
                         int has_headroom) {
	if (c->closing || count <= 0) return c->closing ? -1 : 0;
	if (c->wt) {
		size_t total = 0;
		for (int i = 0; i < count; i++) {
			total += lens[i];
			if (conn_wt_send_data_no_kick(c, s, bufs[i], lens[i]) != 0) return -1;
		}
		conn_wb_add_out(c, total);
		conn_charge_bandwidth(c, total);
		conn_kick(c);
		return c->closing ? -1 : 0;
	}
	size_t max = frame_payload_max(c);
	// Zero-copy scatter-gather fast path: when the client socket has no queued writes and each
	// datagram buffer has 16 bytes of headroom, stamp the WS+Wisp header directly in front of each
	// datagram and send the whole batch in one sendmsg() without copying through c->wbuf.
	if (has_headroom && !c->tls && count <= HW_SYS_BATCH_MAX && hw_buf_avail(&c->wbuf) == 0 &&
	    hw_buf_avail(&c->pri) == 0 && c->mark_count == 0) {
		int single_frame = 1;
		for (int i = 0; i < count; i++) {
			if (lens[i] > max) {
				single_frame = 0;
				break;
			}
		}
		if (single_frame) {
			struct iovec iov[HW_SYS_BATCH_MAX];
			size_t total_wire = 0, total_payload = 0;
			for (int i = 0; i < count; i++) {
				size_t len = lens[i];
				size_t plen = HW_WISP_HEADER_LEN + len;
				size_t wslen = plen <= 125 ? 2 : (plen <= 65535 ? 4 : 10);
				size_t hlen = wslen + HW_WISP_HEADER_LEN;
				uint8_t *hdr = bufs[i] - hlen;
				hdr[0] = (uint8_t)(0x80u | HW_WS_BINARY);
				if (plen <= 125) {
					hdr[1] = (uint8_t)plen;
				} else if (plen <= 65535) {
					hdr[1] = 126;
					hdr[2] = (uint8_t)(plen >> 8);
					hdr[3] = (uint8_t)plen;
				} else {
					hdr[1] = 127;
					uint64_t be = __builtin_bswap64((uint64_t)plen);
					memcpy(hdr + 2, &be, 8);
				}
				hdr[wslen] = HW_WISP_DATA;
				hw_put_le32(hdr + wslen + 1, s->id);
				iov[i].iov_base = hdr;
				iov[i].iov_len = hlen + len;
				total_wire += hlen + len;
				total_payload += len;
			}
			ssize_t r;
			if (count == 1) {
				do {
					r = hw_sys_send(c->fd, iov[0].iov_base, iov[0].iov_len, HW_MSG_NOSIGNAL | MSG_DONTWAIT);
				} while (r < 0 && errno == EINTR);
			} else {
				struct msghdr mh = {.msg_iov = iov, .msg_iovlen = (size_t)count};
				do {
					r = hw_sys_sendmsg(c->fd, &mh, HW_MSG_NOSIGNAL | MSG_DONTWAIT);
				} while (r < 0 && errno == EINTR);
			}
			size_t sent = 0;
			uint64_t start = c->wsent;
			if (r > 0) {
				sent = (size_t)r;
				c->wsent += (uint64_t)sent;
				c->wrote = 1;
			} else if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
				conn_close(c);
				return -1;
			}
			// fr_end is where conn_frames_walk reads the next header, as an offset from wbuf's
			// head (fr_end - wsent): left behind wsent, that subtraction wrapped and the walk read
			// before wbuf (SIGSEGV on the edge, 2026-12-11). With wbuf empty it is wsent, unless
			// the cut fell inside a frame: then the end of that frame, which the copied tail
			// finishes, so pri waits for that frame alone.
			c->fr_end = c->wsent;
			for (int i = 0; i < count; i++) {
				uint64_t end = start + iov[i].iov_len;
				if (end > c->wsent) {
					if (start < c->wsent) c->fr_end = end;
					break;
				}
				start = end;
			}
			if (sent == total_wire) {
				s->q_end = c->wsent;
				conn_wb_add_out(c, total_payload);
				conn_charge_bandwidth(c, total_payload);
				return 0;
			}
			// Partial write or EAGAIN: copy only the unsent tail into c->wbuf and arm write.
			size_t rem = total_wire - sent;
			if (hw_buf_reserve(&c->wbuf, rem) != 0) {
				conn_close(c);
				return -1;
			}
			uint8_t *dst = hw_buf_tail(&c->wbuf);
			size_t skip = sent;
			for (int i = 0; i < count; i++) {
				if (skip >= iov[i].iov_len) {
					skip -= iov[i].iov_len;
					continue;
				}
				size_t take = iov[i].iov_len - skip;
				memcpy(dst, (const uint8_t *)iov[i].iov_base + skip, take);
				dst += take;
				skip = 0;
			}
			hw_buf_commit(&c->wbuf, rem);
			s->q_end = conn_wbuf_end(c);
			conn_wb_add_out(c, total_payload);
			conn_charge_bandwidth(c, total_payload);
			conn_kick(c);
			return c->closing ? -1 : 0;
		}
	}
	size_t total = 0;
	size_t reserve = 0;
	for (int i = 0; i < count; i++) {
		size_t len = lens[i];
		total += len;
		size_t nframes = len == 0 ? 1 : (len + max - 1) / max;
		reserve += len + nframes * (HW_WS_MAX_HEADER + HW_WISP_HEADER_LEN);
	}
	if (hw_buf_reserve(&c->wbuf, reserve) != 0) {
		conn_close(c);
		return -1;
	}
	uint8_t *dst = hw_buf_tail(&c->wbuf);
	uint8_t *cur = dst;
	for (int i = 0; i < count; i++) {
		if (i + 1 < count) __builtin_prefetch(bufs[i + 1], 0, 1);
		const uint8_t *data = bufs[i];
		size_t len = lens[i];
		do {
			size_t n = len < max ? len : max;
			size_t plen = HW_WISP_HEADER_LEN + n;
			cur[0] = (uint8_t)(0x80u | HW_WS_BINARY);
			if (plen <= 125) {
				cur[1] = (uint8_t)plen;
				cur += 2;
			} else if (plen <= 65535) {
				cur[1] = 126;
				cur[2] = (uint8_t)(plen >> 8);
				cur[3] = (uint8_t)plen;
				cur += 4;
			} else {
				cur[1] = 127;
				uint64_t be = __builtin_bswap64((uint64_t)plen);
				memcpy(cur + 2, &be, 8);
				cur += 10;
			}
			cur[0] = HW_WISP_DATA;
			hw_put_le32(cur + 1, s->id);
			cur += HW_WISP_HEADER_LEN;
			if (n) {
				memcpy(cur, data, n);
				cur += n;
			}
			data += n;
			len -= n;
		} while (len > 0);
	}
	hw_buf_commit(&c->wbuf, (size_t)(cur - dst));
	s->q_end = conn_wbuf_end(c);
	conn_wb_add_out(c, total);
	conn_charge_bandwidth(c, total);
	conn_kick(c);
	return c->closing ? -1 : 0;
}

// Whether a frame of the stream's own is still queued toward the client: one in wbuf, or the
// payload of its last one still owed from its pipe (the head mark at q_end, which is where that
// frame's header ends).
static int conn_stream_queued(const hw_conn *c, const hw_stream *s) {
	if (s->q_end > c->wsent) return 1;
	return s->q_end == c->wsent && c->mark_count > 0 && c->marks[c->mark_head].at == c->wsent;
}

// Whether a frame the client is waiting on may go ahead of what is queued for it (pri): on a
// WebSocket, once the opening is over. Every pong goes there, an empty queue or not, so two never
// swap; a CONTINUE goes there unless its stream has a frame queued (conn_send_continue).
static int conn_ahead(const hw_conn *c) {
	return !c->wt && c->state == CONN_WS && c->handshake_done;
}

// Queue a frame on pri in a single reserve+commit. It never waits behind the download that fills
// wbuf, only for the end of the frame being sent (at most CONN_FRAME_MAX of payload): a refill
// CONTINUE behind 2 MiB of queue cost that upload 2 MiB of the client's downlink per round trip.
static int conn_send_ahead(hw_conn *c, uint8_t opcode, const uint8_t *payload, size_t len) {
	size_t hlen = hw_ws_header_len(len, 0);
	if (hw_buf_reserve(&c->pri, hlen + len) != 0) {
		conn_close(c);
		return -1;
	}
	uint8_t *dst = hw_buf_tail(&c->pri);
	hw_ws_write_header(dst, 1, opcode, len, NULL);
	if (len > 0) memcpy(dst + hlen, payload, len);
	hw_buf_commit(&c->pri, hlen + len);
	conn_kick(c);
	return c->closing ? -1 : 0;
}

// Zero-alloc direct send for small Wisp control frames (CONTINUE, UPLOAD_CREDIT) when the wire
// is idle: writes straight from the stack via send(), falling back to c->pri only on partial
// write or EAGAIN. Avoids buf.c slab alloc/free, conn_kick, conn_flush, and sendmsg setup.
static int conn_send_small_direct(hw_conn *c, const uint8_t *pkt, size_t len) {
	uint8_t frame[HW_WS_MAX_HEADER + HW_WISP_HEADER_LEN + 8];
	size_t hlen = hw_ws_write_header(frame, 1, HW_WS_BINARY, len, NULL);
	memcpy(frame + hlen, pkt, len);
	size_t total = hlen + len;
	size_t off = 0;
	for (;;) {
		ssize_t n = hw_sys_send(c->fd, frame + off, total - off, HW_MSG_NOSIGNAL | MSG_DONTWAIT);
		if (n > 0) {
			off += (size_t)n;
			c->wrote = 1;
			if (off == total) {
				if (c->bp_paused || c->wr_stalled || c->budget_held) conn_backpressure(c);
				return c->closing ? -1 : 0;
			}
			continue;
		}
		if (n < 0 && errno == EINTR) continue;
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			if (hw_buf_append(&c->pri, frame + off, total - off) != 0) {
				conn_close(c);
				return -1;
			}
			c->pri_mid = off > 0;
			arm_write(c, 1);
			conn_backpressure(c);
			return c->closing ? -1 : 0;
		}
		HW_DEBUG("conn", "%s: send: %s", c->peer, strerror(errno));
		conn_close(c);
		return -1;
	}
}

// A CONTINUE is the one small frame that does not wait for the end of the batch: the client has
// stopped sending on that stream until it arrives, so every microsecond it sits in the queue is a
// microsecond of idle pipeline (deferring it measurably slowed a connection with ten busy streams).
// For the same reason it goes ahead of a queued download (conn_ahead), but only of other streams':
// while a frame of the stream's own is queued, its CONTINUE joins the back of the queue, as every
// frame did before, and sets q_end, so the stream's next CONTINUE waits for this one and two never
// swap. A stream whose upload comes back to it (an echo, a request and its answer) is then paced by
// how fast the client takes its download: ahead of its own data, the credit only piled more of the
// upload into a loop the client could not drain (wisp-js, 5 connections of 10 echoed streams: 5%
// less throughput, 9% more CPU per byte). The stream-0 CONTINUE of the opening never goes ahead.
int conn_send_continue_queued(hw_conn *c, uint32_t stream_id, uint32_t remaining) {
	uint8_t pkt[HW_WISP_HEADER_LEN + 4];
	size_t n = hw_wisp_build_continue(pkt, stream_id, remaining);
	hw_stream *s = stream_id != 0 && conn_ahead(c) ? conn_find_stream(c, stream_id) : NULL;
	if (s && !conn_stream_queued(c, s)) {
		if (conn_send_ahead(c, HW_WS_BINARY, pkt, n) != 0) return -1;
	} else {
		if (conn_send_packet(c, pkt, n) != 0) return -1; // closed: s is gone
		if (s) s->q_end = conn_wbuf_end(c);
	}
	return c->closing ? -1 : 0;
}

int conn_send_continue(hw_conn *c, uint32_t stream_id, uint32_t remaining) {
	if (!c->closing && !c->wt && !c->tls && !c->write_armed && c->fd >= 0 && hw_buf_avail(&c->wbuf) == 0 &&
	    hw_buf_avail(&c->pri) == 0 && c->mark_count == 0) {
		uint8_t pkt[HW_WISP_HEADER_LEN + 4];
		size_t n = hw_wisp_build_continue(pkt, stream_id, remaining);
		return conn_send_small_direct(c, pkt, n);
	}
	if (conn_send_continue_queued(c, stream_id, remaining) != 0) return -1;
	if (!c->write_armed) conn_flush(c);
	return c->closing ? -1 : 0;
}

void conn_flush_now(hw_conn *c) {
	if (!c->closing && !c->write_armed && !c->wt &&
	    (hw_buf_avail(&c->wbuf) > 0 || hw_buf_avail(&c->pri) > 0 || c->mark_count > 0)) {
		conn_flush(c);
	}
}

int conn_send_upload_credit(hw_conn *c, uint32_t stream_id, uint64_t limit) {
	uint8_t pkt[HW_WISP_HEADER_LEN + 8];
	size_t n = hw_wisp_build_upload_credit(pkt, stream_id, limit);
	if (!c->closing && !c->wt && !c->tls && !c->write_armed && c->fd >= 0 && hw_buf_avail(&c->wbuf) == 0 &&
	    hw_buf_avail(&c->pri) == 0 && c->mark_count == 0) {
		return conn_send_small_direct(c, pkt, n);
	}
	if (conn_send_packet(c, pkt, n) != 0) return -1;
	if (!c->write_armed) conn_flush(c);
	return c->closing ? -1 : 0;
}

int conn_send_close(hw_conn *c, uint32_t stream_id, uint8_t reason) {
	// For a stream other than 0, this is a CONNECT refused before it was a stream: a stream's own
	// CLOSE goes through conn_send_close_lane, and is counted by stream_close.
	if (stream_id != 0) HW_WSTAT_ADD(c->w->st.stream_refused[stats_reason(reason)], 1);
	uint8_t pkt[HW_WISP_HEADER_LEN + 1];
	return conn_send_packet(c, pkt, hw_wisp_build_close(pkt, stream_id, reason));
}

int conn_send_close_lane(hw_conn *c, uint32_t stream_id, uint8_t reason, int lane) {
	uint8_t pkt[HW_WISP_HEADER_LEN + 1];
	size_t n = hw_wisp_build_close(pkt, stream_id, reason);
	if (c->wt && !c->closing) return conn_wt_send_packet(c, pkt, n, lane);
	return conn_send_packet(c, pkt, n);
}

// A control frame (a pong) goes ahead of a queued download, as a refill CONTINUE does: a client
// that pings to measure the path, or to keep it, would otherwise measure the queue.
static void send_control(hw_conn *c, uint8_t opcode, const uint8_t *payload, size_t len) {
	if (conn_ahead(c)) {
		conn_send_ahead(c, opcode, payload, len);
		return;
	}
	size_t hlen = hw_ws_header_len(len, 0);
	if (hw_buf_reserve(&c->wbuf, hlen + len) != 0) {
		conn_close(c);
		return;
	}
	uint8_t *dst = hw_buf_tail(&c->wbuf);
	hw_ws_write_header(dst, 1, opcode, len, NULL);
	if (len > 0) memcpy(dst + hlen, payload, len);
	hw_buf_commit(&c->wbuf, hlen + len);
	conn_kick(c);
}

static void ws_fail(hw_conn *c, uint16_t code) {
	if (c->wt) {
		c->wt_code = code; // the session's close carries the code the WebSocket's would
		conn_close(c);
		return;
	}
	uint8_t payload[2] = {(uint8_t)(code >> 8), (uint8_t)code};
	HW_DEBUG("conn", "%s: websocket close %u", c->peer, code);
	uint8_t frame[HW_WS_MAX_HEADER + 2];
	size_t hlen = hw_ws_write_header(frame, 1, HW_WS_CLOSE, 2, NULL);
	memcpy(frame + hlen, payload, 2);
	ssize_t r = c->tls ? hw_tls_tcp_write(c->tls, frame, hlen + 2)
	                   : send(c->fd, frame, hlen + 2, HW_MSG_NOSIGNAL | MSG_DONTWAIT);
	(void)r;
	conn_close(c);
}

// ---------------------------------------------------------------------------------- HTTP

static void conn_http_reset(hw_conn *c, int from_rproxy) {
	if (c->closing || c->fd < 0) return;
	c->state = CONN_HTTP;
	c->http_keepalive = 0;
	c->http_reqs++;
	c->head_scanned = 0;
	c->wsent = 0;
	c->fr_end = 0;
	conn_release_file_fd(c);
	c->file_off = 0;
	c->file_rem = 0;
	c->write_armed = 0;
	c->tls_wpend_len = 0;
	if (c->handshake_timer) {
		hw_loop_cancel_timer(c->w->loop, c->handshake_timer);
		c->handshake_timer = NULL;
	}
	uint64_t now_ka = hw_loop_now_us(c->w->loop) / 1000ULL;
	if (now_ka == 0) now_ka = hw_now_ms();
	c->http_ka_deadline_ms = now_ka + CONN_HTTP_KEEPALIVE_MS;
	if (from_rproxy) {
		unsigned init_ev = hw_loop_has_edge() ? (HW_EV_READ | HW_EV_WRITE | HW_EV_EDGE) : HW_EV_READ;
		if (hw_loop_add_fd(c->w->loop, c->fd, init_ev, conn_io_cb, c) != 0) {
			conn_close(c);
			return;
		}
		if (hw_loop_has_edge()) hw_loop_defer_fd(c->w->loop, c->fd, HW_EV_READ);
	} else if (!c->in_http_process || !hw_loop_has_edge() || c->read_edge_missed) {
		conn_apply_events(c);
	}
	if (!c->in_http_process && hw_buf_avail(&c->rbuf) > 0) conn_process(c);
}

// Lightweight memcpy-based HTTP header formatter (avoids snprintf on hot paths).
typedef struct hdr_writer {
	char *buf;
	size_t cap;
	size_t len;
	int err;
} hdr_writer;

static inline void hw_w_init(hdr_writer *w, char *buf, size_t cap) {
	w->buf = buf;
	w->cap = cap;
	w->len = 0;
	w->err = 0;
}

static inline void hw_w_bytes(hdr_writer *w, const void *src, size_t n) {
	if (w->err || n == 0) return;
	if (n > w->cap - w->len) {
		w->err = 1;
		return;
	}
	memcpy(w->buf + w->len, src, n);
	w->len += n;
}

static inline void hw_w_str(hdr_writer *w, const char *s) {
	if (w->err || !s || !s[0]) return;
	hw_w_bytes(w, s, strlen(s));
}

#define HW_W_LIT(w, lit) hw_w_bytes((w), (lit), sizeof(lit) - 1u)

static inline void hw_w_u64(hdr_writer *w, uint64_t v) {
	if (w->err) return;
	char tmp[24];
	char *p = tmp + sizeof(tmp);
	do {
		*--p = (char)('0' + (v % 10u));
		v /= 10u;
	} while (v != 0);
	hw_w_bytes(w, p, (size_t)(tmp + sizeof(tmp) - p));
}

static inline void hw_copy_cstr(char *dst, size_t cap, const char *src) {
	if (cap == 0) return;
	if (!src || !src[0]) {
		dst[0] = '\0';
		return;
	}
	size_t n = strlen(src);
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

// Match a header name strictly at the start of a header line (case-insensitive).
static int hdr_block_has(const char *extra, const char *name_colon) {
	if (!extra || !extra[0] || !name_colon) return 0;
	unsigned char c0 = (unsigned char)name_colon[0] | 0x20u;
	size_t nlen = strlen(name_colon);
	const char *p = extra;
	while (*p) {
		if (((unsigned char)*p | 0x20u) == c0 && strncasecmp(p, name_colon, nlen) == 0) return 1;
		const char *nl = strchr(p, '\n');
		if (!nl) break;
		p = nl + 1;
	}
	return 0;
}

// `extra` is zero or more complete header lines, each ending in CRLF.
static void http_reply_x(hw_conn *c, int status, const char *reason, const char *ctype, const char *extra,
                         const void *body, size_t blen) {
	if (status >= 400) c->http_keepalive = 0;
	int has_nosniff = hdr_block_has(extra, "X-Content-Type-Options:");
	int has_cc = hdr_block_has(extra, "Cache-Control:");
	char head[10240];
	hdr_writer hw;
	hw_w_init(&hw, head, sizeof(head));
	HW_W_LIT(&hw, "HTTP/1.1 ");
	hw_w_u64(&hw, status > 0 ? (uint64_t)status : 0u);
	HW_W_LIT(&hw, " ");
	hw_w_str(&hw, reason);
	HW_W_LIT(&hw, "\r\nContent-Type: ");
	hw_w_str(&hw, ctype);
	HW_W_LIT(&hw, "\r\nContent-Length: ");
	hw_w_u64(&hw, (uint64_t)blen);
	HW_W_LIT(&hw, "\r\n");
	if (!has_cc) HW_W_LIT(&hw, "Cache-Control: no-store\r\n");
	if (!has_nosniff) HW_W_LIT(&hw, "X-Content-Type-Options: nosniff\r\n");
	hw_w_str(&hw, extra);
	if (c->http_keepalive) {
		HW_W_LIT(&hw, "Connection: keep-alive\r\n\r\n");
	} else {
		HW_W_LIT(&hw, "Connection: close\r\n\r\n");
	}
	if (hw.err || hw.len == 0 || hw_buf_append(&c->wbuf, head, hw.len) != 0 ||
	    hw_buf_append(&c->wbuf, body, blen) != 0) {
		conn_close(c);
		return;
	}
	conn_enter_http_reply(c);
	conn_flush(c);
	if (!c->closing && c->state == CONN_HTTP_REPLY) conn_apply_events(c);
}

static void http_reply_n(hw_conn *c, int status, const char *reason, const char *ctype, const void *body, size_t blen) {
	http_reply_x(c, status, reason, ctype, "", body, blen);
}

static void http_reply(hw_conn *c, int status, const char *reason, const char *ctype, const char *body) {
	http_reply_n(c, status, reason, ctype, body, strlen(body));
}

static void stats_reply(hw_conn *c) {
	hw_buf body;
	hw_buf_init(&body);
	if (stats_json(c->w, &body) != 0) {
		http_reply(c, 503, "Service Unavailable", "text/plain; charset=utf-8", "no memory for the stats\n");
	} else {
		http_reply_n(c, 200, "OK", "application/json", hw_buf_head(&body), hw_buf_avail(&body));
	}
	hw_buf_free(&body);
}

static int ct_equal(const char *a, const char *b, size_t n);

// Fill c->ip from the trusted-proxy headers when the peer is a trusted proxy.
// Who the client is, from the trusted headers when a trusted proxy sent the request. 0, or -1 when
// the request cannot be believed either way and is to be refused.
static int resolve_real_ip(hw_conn *c, const hw_http_request *req) {
	if (c->ip_pinned) return 0;
	const hw_server_config *cfg = &c->w->server->cfg;
	if (!cfg->parse_real_ip) return 0;
	const struct sockaddr *peer = (const struct sockaddr *)&c->peer_addr;
	int is_cf = c->is_cf;
	if (is_cf) {
		const char *cf_ip = hw_http_header_get(req, "CF-Connecting-IP");
		if (cf_ip && *cf_ip) {
			struct in_addr v4;
			struct in6_addr v6;
			if (inet_pton(AF_INET, cf_ip, &v4) == 1) {
				if (inet_ntop(AF_INET, &v4, c->ip, sizeof(c->ip))) return 0;
			} else if (inet_pton(AF_INET6, cf_ip, &v6) == 1) {
				if (inet_ntop(AF_INET6, &v6, c->ip, sizeof(c->ip))) return 0;
			}
		}
	}
	if (cfg->trusted_proxy_count == 0) return 0;
	if (cfg->trusted_proxy_secret[0]) {
		// The proxy's address alone is not proof (see trusted_proxy_secret): without the secret the
		// request is treated as coming from the peer itself.
		const char *got = hw_http_header_get(req, "X-HolyWisp-Proxy-Secret");
		size_t want = strlen(cfg->trusted_proxy_secret);
		if (!got || strlen(got) != want || !ct_equal(got, cfg->trusted_proxy_secret, want)) return 0;
	}
	int from_proxy = hw_cidr_any_contains(cfg->trusted_proxies, cfg->trusted_proxy_count, peer);
	// Every instance of each trusted header, in the order of the request: a proxy that appends
	// its own line after the client's must be read last, not dropped for the client's first one.
	const char *values[HW_MAX_TRUSTED_HEADERS][HW_HTTP_MAX_HEADERS];
	hw_real_ip_header headers[HW_MAX_TRUSTED_HEADERS];
	int hcount = 0;
	for (int i = 0; i < cfg->trusted_header_count; i++) {
		// Never accept CF-Connecting-IP from non-Cloudflare peers.
		if (!is_cf && strcasecmp(cfg->trusted_headers[i], "CF-Connecting-IP") == 0) continue;
		int cut = 0;
		headers[hcount].values = values[hcount];
		headers[hcount].count = hw_http_header_all(req, cfg->trusted_headers[i], values[hcount], HW_HTTP_MAX_HEADERS,
		                                           &cut);
		// A trusted header with a cut value has lost its end, and the end is where the proxy wrote
		// the real address: what is left is the client's own text. From a trusted proxy that is a
		// request whose client cannot be known, and counting it as the proxy itself would give it
		// the proxy's allowance and its clean record: it is refused. From anyone else the header
		// means nothing anyway.
		if (cut && from_proxy) return -1;
		if (cut) return 0;
		hcount++;
	}
	hw_real_ip(peer, cfg->trusted_proxies, cfg->trusted_proxy_count, headers, hcount, c->ip);
	if (from_proxy && hw_addr_classify(peer) == HW_ADDR_LOOPBACK) c->ip_pinned = 1;
	return 0;
}

// Apply reputation tier to the connection: STRICT refuses, THROTTLE tightens the stream cap.
// Returns 0 to continue, -1 when the connection was refused.
static int apply_reputation(hw_conn *c) {
	hw_reputation *rep = c->w->server->reputation;
	if (!rep) return 0;
	int score = hw_reputation_source_score(rep, c->ip);
	c->tier = hw_reputation_tier(rep, score);
	if (c->tier == HW_TIER_STRICT) {
		HW_WARN_LIMITED("reputation", "%s: refused, score %d (strict)", c->ip, score);
		HW_STAT_INC(c->w->server, refused_reputation);
		return -1;
	}
	if (c->tier >= HW_TIER_THROTTLE) {
		int capped = c->w->server->cfg.max_streams_per_conn;
		c->stream_cap = capped > 0 ? (capped < 16 ? capped : 16) : 16;
		HW_INFO_LIMITED("reputation", "%s: throttled, score %d, stream cap %d", c->ip, score, c->stream_cap);
	}
	return 0;
}

static void send_server_info(hw_conn *c) {
	const hw_server_config *cfg = &c->w->server->cfg;
	uint8_t pkt[HW_WISP_HEADER_LEN + 2 + 5 + 6 + 5 + sizeof(cfg->motd) + 5 + 6 + 5 + 9 + 9 + 7 + 12];
	size_t n = hw_wisp_build_info(pkt, HW_WISP_MAJOR, HW_WISP_MINOR);
	if (cfg->allow_udp) n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_UDP, NULL, 0);
	// Stream-open confirmation is always honoured (stream_connected), so it is always offered: a
	// client that enables it only on the server's word (moonbeam) otherwise never asks for it.
	n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_STREAM_CONFIRM, NULL, 0);
	if (cfg->password_user_count > 0) {
		uint8_t required = cfg->password_required ? 1 : 0;
		n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_PASSWORD, &required, 1);
	}
	if (cfg->motd[0]) {
		n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_MOTD, cfg->motd, (uint32_t)strlen(cfg->motd));
	}
	if (c->wt && wt_conn_lanes_offered(c->wt) >= 2) {
		uint8_t lanes = (uint8_t)wt_conn_lanes_offered(c->wt);
		n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_LANES, &lanes, 1);
	}
	if (cfg->stream_credit) {
		n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_CREDIT, NULL, 0);
		c->credit_offered = 1;
	}
	// The stream cap as admission left it (apply_reputation runs before this on both transports),
	// so a client need not find it by being refused 0x49 (docs/extensions.md).
	uint8_t cap[4];
	hw_put_le32(cap, c->stream_cap > 0 ? (uint32_t)c->stream_cap : 0);
	n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_STREAM_LIMIT, cap, sizeof(cap));
	uint32_t up_window = c->w->server->upload_credit_window;
	if (up_window) {
		uint8_t meta[4];
		hw_put_le32(meta, up_window);
		n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_UPLOAD_CREDIT, meta, sizeof(meta));
		c->up_offered = 1;
	}
	if (c->w->policy->transparent_domains.count > 0 && c->w->server->thttp) {
		uint8_t meta[2] = {HW_THTTP_EXT_VERSION,
		                   (uint8_t)((thttp_has_h3() ? HW_THTTP_FLAG_H3 : 0) | HW_THTTP_FLAG_STREAMING)};
		n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_TRANSPARENT_HTTP, meta, sizeof(meta));
		c->thttp_offered = 1;
	}
	if (c->w->server->vlan && c->credit_offered && c->up_offered && n + 5 + 7 <= sizeof(pkt)) {
		uint8_t meta[7];
		vlan_info_meta(c->w->server, meta);
		n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_VLAN, meta, sizeof(meta));
		c->vlan_offered = 1;
	}
	if (hw_stomp_edge_is_loaded(hw_stomp_edge_global()) && n + 5 + 2 <= sizeof(pkt)) {
		uint8_t meta[2] = {HW_PB_EXT_VERSION, HW_PB_FLAG_COMPRESS | HW_PB_FLAG_STREAMING};
		n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_PAGE_BUNDLE, meta, sizeof(meta));
		c->pb_offered = 1;
	}
	conn_send_packet(c, pkt, n);
}

static void handshake_done(hw_conn *c) {
	c->handshake_done = 1;
	if (c->handshake_timer) {
		hw_loop_cancel_timer(c->w->loop, c->handshake_timer);
		c->handshake_timer = NULL;
	}
	if (!c->continue_sent) conn_send_continue(c, 0, c->w->server->window);
	if (c->wt && !c->closing) wt_conn_release(c->wt); // the lanes held until now
}

// Returns 1 to keep parsing rbuf, 0 to wait for more bytes (or because the conn is closing).
// The page reads window.HOLYWISP_CONFIG.wisp for its default server; inject it before </head> so
// it is defined by the time the page's own script runs. The URL was validated to be safe inside a
// script string literal (hw_server_config_validate).
int webclient_page_build(hw_server *s) {
	const char *url = s->cfg.webclient_wisp_url;
	if (!url[0]) return 0;
	static const char marker[] = "</head>";
	const char *html = (const char *)hw_webclient_html;
	const char *at = memmem(html, hw_webclient_html_len, marker, sizeof(marker) - 1);
	if (!at) {
		errno = EINVAL;
		return -1;
	}
	char script[512];
	int n = snprintf(script, sizeof(script),
	                 "\t\t<script>\n\t\t\twindow.HOLYWISP_CONFIG = { wisp: \"%s\" };\n\t\t</script>\n\t", url);
	if (n < 0 || (size_t)n >= sizeof(script)) {
		errno = EINVAL;
		return -1;
	}
	size_t head = (size_t)(at - html);
	size_t total = hw_webclient_html_len + (size_t)n;
	uint8_t *page = malloc(total);
	if (!page) return -1;
	memcpy(page, html, head);
	memcpy(page + head, script, (size_t)n);
	memcpy(page + head + (size_t)n, html + head, hw_webclient_html_len - head);
	s->webclient_page = page;
	s->webclient_page_len = total;
	return 0;
}

// A browser names the page that opened the connection, and cannot be made to lie about it. With
// allow-origin set, a page that is not on the list may not use this relay from its visitors'
// addresses (and so cannot spend their rate limits or their reputation). A client that sends
// no Origin is not a browser, and is not stopped by this: it speaks for itself.
static int origin_allowed(const hw_policy *p, const char *origin) {
	if (p->allow_origin_count == 0 || origin == NULL) return 1;
	for (int i = 0; i < p->allow_origin_count; i++) {
		if (strcasecmp(origin, p->allow_origins[i]) == 0) return 1;
	}
	return 0;
}

enum admit {
	ADMIT_OK = 0,
	ADMIT_RATE,       // connections-limit-per-ip in connection-window-s
	ADMIT_REPUTATION, // a STRICT source
	ADMIT_PER_IP,     // max-concurrent-connections-per-ip
	ADMIT_CAPACITY    // max-concurrent-connections
};

// The connection-level checks after the origin and the client's address, in this order, for the
// WebSocket upgrade and the WebTransport CONNECT alike. On ADMIT_OK the connection holds its slots.
static enum admit conn_admit(hw_conn *c) {
	hw_server *srv = c->w->server;
	if (srv->conn_rate && !hw_window_allow(srv->conn_rate, c->ip)) {
		HW_STAT_INC(srv, refused_connection_rate);
		return ADMIT_RATE;
	}
	if (apply_reputation(c) != 0) return ADMIT_REPUTATION;
	// Concurrent connections from one address, so that no single client can hold every slot of the
	// server-wide cap below. Refused like the rate limit is.
	int ip_slot = hw_gauge_acquire(srv->conns_per_ip, c->ip);
	if (ip_slot == 0) {
		HW_STAT_INC(srv, refused_connection_limit);
		return ADMIT_PER_IP;
	}
	c->ip_slot = ip_slot == 1;
	if (!hw_semaphore_try(&srv->connections)) {
		HW_STAT_INC(srv, refused_connection_limit);
		return ADMIT_CAPACITY;
	}
	c->conn_slot = 1;
	return ADMIT_OK;
}

static void wt_json_reply(hw_conn *c) {
	char body[512];
	size_t n = wt_json(c->w, body, sizeof(body));
	// Any page may read it: the hashes are what the server shows every client anyway.
	http_reply_x(c, 200, "OK", "application/json", "Access-Control-Allow-Origin: *\r\n", body, n);
}

// Whether a request target names path: the whole path, with or without a query string. A query
// is the caller's (a cache buster on /health, a page's ?q on /), never a different resource.
static inline int path_is(const char *target, const char *path) {
	if (target[0] != path[0]) return 0;
	if (path[0] && path[1] && target[1] != path[1]) return 0;
	size_t n = strlen(path);
	return strncmp(target, path, n) == 0 && (target[n] == '\0' || target[n] == '?');
}

static const char *http_status_reason(int status) {
	switch (status) {
	case 200:
		return "OK";
	case 201:
		return "Created";
	case 204:
		return "No Content";
	case 206:
		return "Partial Content";
	case 301:
		return "Moved Permanently";
	case 302:
		return "Found";
	case 304:
		return "Not Modified";
	case 307:
		return "Temporary Redirect";
	case 308:
		return "Permanent Redirect";
	case 400:
		return "Bad Request";
	case 401:
		return "Unauthorized";
	case 403:
		return "Forbidden";
	case 404:
		return "Not Found";
	case 405:
		return "Method Not Allowed";
	case 409:
		return "Conflict";
	case 413:
		return "Payload Too Large";
	case 416:
		return "Range Not Satisfiable";
	case 422:
		return "Unprocessable Entity";
	case 429:
		return "Too Many Requests";
	case 500:
		return "Internal Server Error";
	case 502:
		return "Bad Gateway";
	case 503:
		return "Service Unavailable";
	default:
		return "OK";
	}
}

static int conn_app_ws_send(hw_app_ws_conn *wc, enum hw_app_ws_opcode op, const uint8_t *data, size_t len);
static void conn_app_ws_close(hw_app_ws_conn *wc, uint16_t code, const char *reason);

static int conn_js_ws_send_cb(void *ud, int is_binary, const uint8_t *data, size_t len) {
	return conn_app_ws_send((hw_app_ws_conn *)ud, is_binary ? HW_APP_WS_BINARY : HW_APP_WS_TEXT, data, len);
}

static void conn_js_ws_close_cb(void *ud, uint16_t code, const char *reason) {
	conn_app_ws_close((hw_app_ws_conn *)ud, code, reason);
}

static int js_ws_path_matches(const hw_site *site, const char *path) {
	if (!site || !path || !path[0]) return 0;
	if (site->js_ws_route_count > 0) {
		for (int i = 0; i < site->js_ws_route_count; i++) {
			const char *pat = site->js_ws_routes[i];
			size_t plen = strlen(pat);
			if (plen == 0) continue;
			if (strcmp(path, pat) == 0) return 1;
			if (strncmp(path, pat, plen) == 0 && (pat[plen - 1] == '/' || path[plen] == '/')) return 1;
		}
		return 0;
	}
	return strcmp(path, "/ws") == 0 || strncmp(path, "/ws/", 4) == 0 || strcmp(path, "/api/ws") == 0 ||
	       strncmp(path, "/api/ws/", 8) == 0;
}

static void js_stream_unref(hw_js_stream_state *js) {
	if (!js) return;
	if (atomic_fetch_sub_explicit(&js->refs, 1, memory_order_acq_rel) == 1) free(js);
}

static void js_stream_apply_local(hw_js_stream_state *js, uint8_t kind, uint8_t ok, const uint8_t *data, size_t len) {
	if (atomic_load_explicit(&js->closed, memory_order_acquire) || !js->conn || js->conn->closing) return;
	hw_conn *c = js->conn;
	if (kind == 0) {
		if (len > 0) (void)hw_buf_append(&c->wbuf, data, len);
		c->state = CONN_HTTP_REPLY;
		c->fr_end = c->wsent + hw_buf_avail(&c->wbuf);
		conn_flush(c);
	} else if (kind == 1) {
		if (!js->is_head && len > 0) {
			static const char HEX[] = "0123456789abcdef";
			char chdr[20];
			char *hp = chdr + sizeof(chdr);
			*--hp = '\n';
			*--hp = '\r';
			size_t v = len;
			do {
				*--hp = HEX[v & 0x0fu];
				v >>= 4;
			} while (v != 0);
			(void)hw_buf_append(&c->wbuf, hp, (size_t)(chdr + sizeof(chdr) - hp));
			(void)hw_buf_append(&c->wbuf, data, len);
			(void)hw_buf_append(&c->wbuf, "\r\n", 2);
			c->fr_end = c->wsent + hw_buf_avail(&c->wbuf);
			conn_flush(c);
		}
	} else {
		(void)ok;
		(void)hw_buf_append(&c->wbuf, "0\r\n\r\n", 5);
		c->fr_end = c->wsent + hw_buf_avail(&c->wbuf);
		c->http_keepalive = 0;
		conn_flush(c);
		if (!c->closing && c->js_stream == js) {
			c->js_stream = NULL;
			atomic_store_explicit(&js->closed, 1, memory_order_release);
			js->conn = NULL;
			js_stream_unref(js);
		}
	}
}

static void js_stream_post_cb(hw_loop *loop, void *ud) {
	(void)loop;
	js_stream_post_msg *m = (js_stream_post_msg *)ud;
	js_stream_apply_local(m->st, m->kind, m->ok, m->data, m->len);
	js_stream_unref(m->st);
	free(m);
}

static inline int str_has_crlf(const char *s) {
	for (; *s; s++) {
		if (*s == '\r' || *s == '\n') return 1;
	}
	return 0;
}

static inline int str_has_crlf_colon(const char *s) {
	for (; *s; s++) {
		if (*s == '\r' || *s == '\n' || *s == ':') return 1;
	}
	return 0;
}

static int js_stream_dispatch(hw_js_stream_state *js, uint8_t kind, uint8_t ok, const uint8_t *data, size_t len) {
	if (!js || atomic_load_explicit(&js->closed, memory_order_acquire)) return -1;
	if (pthread_equal(pthread_self(), js->owner_tid)) {
		js_stream_apply_local(js, kind, ok, data, len);
		return atomic_load_explicit(&js->closed, memory_order_acquire) ? -1 : 0;
	}
	js_stream_post_msg *m = malloc(sizeof(*m) + len);
	if (!m) return -1;
	m->st = js;
	m->len = len;
	m->kind = kind;
	m->ok = ok;
	if (len > 0 && data) memcpy(m->data, data, len);
	atomic_fetch_add_explicit(&js->refs, 1, memory_order_relaxed);
	if (hw_loop_post(js->loop, js_stream_post_cb, m) != 0) {
		js_stream_unref(js);
		free(m);
		return -1;
	}
	return 0;
}

static int conn_js_stream_head(void *ud, int status, const char *content_type, const hw_js_hdr *headers,
                               size_t header_count) {
	hw_js_stream_state *js = (hw_js_stream_state *)ud;
	if (!js || atomic_load_explicit(&js->closed, memory_order_acquire)) return -1;
	int expected = 0;
	if (!atomic_compare_exchange_strong_explicit(&js->started, &expected, 1, memory_order_acq_rel,
	                                             memory_order_acquire)) {
		return -1;
	}
	const char *ct = (content_type && content_type[0] && !str_has_crlf(content_type))
	                     ? content_type
	                     : "text/plain; charset=utf-8";
	int st_code = status > 0 ? status : 200;
	char head[8192];
	hdr_writer hw;
	hw_w_init(&hw, head, sizeof(head));
	HW_W_LIT(&hw, "HTTP/1.1 ");
	hw_w_u64(&hw, (uint64_t)st_code);
	HW_W_LIT(&hw, " ");
	hw_w_str(&hw, http_status_reason(st_code));
	HW_W_LIT(&hw, "\r\nContent-Type: ");
	hw_w_str(&hw, ct);
	HW_W_LIT(&hw, "\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n");
	hw_w_str(&hw, js->sec_hdrs);
	if (hw.err) return -1;
	for (size_t i = 0; i < header_count && hw.len + 8 < hw.cap; i++) {
		const char *hn_s = headers[i].name;
		const char *hv_s = headers[i].value;
		if (!hn_s[0] || str_has_crlf_colon(hn_s) || str_has_crlf(hv_s)) {
			continue;
		}
		unsigned char hc0 = (unsigned char)hn_s[0] | 0x20u;
		if ((hc0 == 'c' && (strcasecmp(hn_s, "Content-Length") == 0 || strcasecmp(hn_s, "Connection") == 0)) ||
		    (hc0 == 't' && strcasecmp(hn_s, "Transfer-Encoding") == 0)) {
			continue;
		}
		size_t saved = hw.len;
		hw_w_str(&hw, hn_s);
		HW_W_LIT(&hw, ": ");
		hw_w_str(&hw, hv_s);
		HW_W_LIT(&hw, "\r\n");
		if (hw.err || hw.len >= hw.cap) {
			hw.len = saved;
			hw.err = 0;
			break;
		}
	}
	HW_W_LIT(&hw, "\r\n");
	if (hw.err) return -1;
	return js_stream_dispatch(js, 0, 1, (const uint8_t *)head, hw.len);
}

static int conn_js_stream_write(void *ud, const uint8_t *chunk, size_t len) {
	hw_js_stream_state *js = (hw_js_stream_state *)ud;
	if (!js || atomic_load_explicit(&js->closed, memory_order_acquire)) return -1;
	if (!atomic_load_explicit(&js->started, memory_order_acquire)) return -1;
	if (len == 0) return 0;
	return js_stream_dispatch(js, 1, 1, chunk, len);
}

static void conn_js_stream_end(void *ud, int ok) {
	hw_js_stream_state *js = (hw_js_stream_state *)ud;
	if (!js) return;
	int expected = 0;
	if (!atomic_compare_exchange_strong_explicit(&js->ended, &expected, 1, memory_order_acq_rel,
	                                             memory_order_acquire)) {
		return;
	}
	if (atomic_load_explicit(&js->started, memory_order_acquire) &&
	    !atomic_load_explicit(&js->closed, memory_order_acquire)) {
		(void)js_stream_dispatch(js, 2, ok ? 1 : 0, NULL, 0);
	}
}

static int conn_app_ws_send_local(hw_conn *c, enum hw_app_ws_opcode op, const uint8_t *data, size_t len) {
	if (!c || c->closing) return -1;
	if (len > 0 && !data) return -1;
	uint8_t ws_op = HW_WS_BINARY;
	if (op == HW_APP_WS_TEXT) {
		ws_op = HW_WS_TEXT;
	} else if (op == HW_APP_WS_CLOSE) {
		ws_op = HW_WS_CLOSE;
	} else if (op == HW_APP_WS_PING) {
		ws_op = HW_WS_PING;
	} else if (op == HW_APP_WS_PONG) {
		ws_op = HW_WS_PONG;
	}
	if (op != HW_APP_WS_CLOSE && hw_buf_avail(&c->wbuf) + len > APP_WS_MAX_QUEUE_BYTES) return -1;
	uint8_t hdr[HW_WS_MAX_HEADER];
	size_t hlen = hw_ws_write_header(hdr, 1, ws_op, len, NULL);
	size_t saved = c->wbuf.len;
	if (hw_buf_append(&c->wbuf, hdr, hlen) != 0) return -1;
	if (len > 0 && hw_buf_append(&c->wbuf, data, len) != 0) {
		c->wbuf.len = saved;
		return -1;
	}
	c->fr_end = c->wsent + hw_buf_avail(&c->wbuf);
	conn_flush(c);
	return 0;
}

static void conn_app_ws_close_local(hw_conn *c, uint16_t code, const char *reason) {
	if (!c || c->closing) return;
	uint8_t payload[128];
	payload[0] = (uint8_t)(code >> 8);
	payload[1] = (uint8_t)(code & 0xffu);
	size_t plen = 2;
	if (reason && reason[0]) {
		size_t rlen = strlen(reason);
		if (rlen > 123) rlen = 123; // RFC 6455 §5.5: control frame payload <= 125 bytes (2 + 123)
		memcpy(payload + 2, reason, rlen);
		plen += rlen;
	}
	(void)conn_app_ws_send_local(c, HW_APP_WS_CLOSE, payload, plen);
	conn_close(c);
}

static void app_ws_post_cb(hw_loop *loop, void *ud) {
	(void)loop;
	app_ws_post_msg *m = (app_ws_post_msg *)ud;
	hw_app_ws_state *aws = m->aws;
	if (!atomic_load_explicit(&aws->closed, memory_order_acquire) && aws->conn.transport_ud) {
		hw_conn *c = (hw_conn *)aws->conn.transport_ud;
		if (m->do_close) {
			conn_app_ws_close_local(c, m->close_code, m->len > 0 ? (const char *)m->payload : NULL);
		} else {
			(void)conn_app_ws_send_local(c, m->op, m->len > 0 ? m->payload : NULL, m->len);
		}
	}
	if (!m->do_close && m->len > 0) {
		atomic_fetch_sub_explicit(&aws->queued_bytes, m->len, memory_order_relaxed);
	}
	free(m);
	app_ws_unref(aws);
}

static int conn_app_ws_send(hw_app_ws_conn *wc, enum hw_app_ws_opcode op, const uint8_t *data, size_t len) {
	if (!wc || (len > 0 && !data)) return -1;
	hw_app_ws_state *aws = (hw_app_ws_state *)wc;
	if (atomic_load_explicit(&aws->closed, memory_order_acquire)) return -1;
	if (len > APP_WS_MAX_QUEUE_BYTES) return -1;
	if (len > 0) {
		size_t cur = atomic_load_explicit(&aws->queued_bytes, memory_order_relaxed);
		for (;;) {
			if (cur > APP_WS_MAX_QUEUE_BYTES || len > APP_WS_MAX_QUEUE_BYTES - cur) return -1;
			if (atomic_compare_exchange_weak_explicit(&aws->queued_bytes, &cur, cur + len, memory_order_relaxed,
			                                          memory_order_relaxed)) {
				break;
			}
		}
	}
	// Always defer via hw_loop_post so callers holding a peer-table mutex never re-enter
	// conn_flush() -> conn_close() -> HW_APP_WS_CLOSE synchronously on the same stack.
	app_ws_post_msg *m = malloc(sizeof(*m) + len);
	if (!m) {
		if (len > 0) atomic_fetch_sub_explicit(&aws->queued_bytes, len, memory_order_relaxed);
		return -1;
	}
	m->aws = aws;
	m->len = len;
	m->op = op;
	m->close_code = 0;
	m->do_close = 0;
	if (len > 0) memcpy(m->payload, data, len);
	app_ws_ref(aws);
	if (hw_loop_post(aws->loop, app_ws_post_cb, m) != 0) {
		if (len > 0) atomic_fetch_sub_explicit(&aws->queued_bytes, len, memory_order_relaxed);
		free(m);
		app_ws_unref(aws);
		return -1;
	}
	return 0;
}

static void conn_app_ws_close(hw_app_ws_conn *wc, uint16_t code, const char *reason) {
	if (!wc) return;
	hw_app_ws_state *aws = (hw_app_ws_state *)wc;
	if (atomic_load_explicit(&aws->closed, memory_order_acquire)) return;
	if (aws->in_open) {
		// Synchronous refusal during HW_APP_WS_OPEN: record code/reason so the upgrade path
		// rewinds the queued 101 Switching Protocols response and replies with HTTP 403/401/400/503.
		aws->rejected_on_open = 1;
		aws->open_close_code = code;
		if (reason && reason[0]) {
			snprintf(aws->open_close_reason, sizeof(aws->open_close_reason), "%s", reason);
		} else {
			aws->open_close_reason[0] = '\0';
		}
		atomic_store_explicit(&aws->closed, 1, memory_order_release);
		return;
	}
	size_t rlen = (reason && reason[0]) ? strlen(reason) : 0;
	if (rlen > APP_WS_REASON_MAX) rlen = APP_WS_REASON_MAX;
	app_ws_post_msg *m = malloc(sizeof(*m) + (rlen > 0 ? rlen + 1 : 0));
	if (!m) return;
	m->aws = aws;
	m->len = rlen;
	m->op = HW_APP_WS_CLOSE;
	m->close_code = code;
	m->do_close = 1;
	if (rlen > 0) {
		memcpy(m->payload, reason, rlen);
		m->payload[rlen] = '\0';
	}
	app_ws_ref(aws);
	if (hw_loop_post(aws->loop, app_ws_post_cb, m) != 0) {
		free(m);
		app_ws_unref(aws);
	}
}

static void conn_rproxy_done_cb(hw_rproxy *rp, int status, void *ud) {
	(void)status;
	hw_conn *c = ud;
	if (c->rproxy == rp) c->rproxy = NULL;
	int reuse = (!c->closing && c->http_keepalive && hw_rproxy_client_reusable(rp));
	int need_rd_kick = (hw_rproxy_client_read_paused(rp) || c->rproxy_rd_truncated) ? 1 : 0;
	c->rproxy_rd_truncated = 0;
	hw_rproxy_free(rp);
	if (reuse) {
		if (need_rd_kick) c->read_edge_missed = 1;
		conn_http_reset(c, 0);
	} else {
		conn_close(c);
	}
}

static void knet_raw_udp_cb(hw_loop *loop, int fd, unsigned events, void *ud) {
	(void)loop;
	(void)fd;
	(void)events;
	hw_conn *c = ud;
	if (!c || c->closing || !c->knet_raw) return;
	uint8_t pkt[65536];
	int sent_any = 0;
	for (int i = 0; i < 64 && !c->closing; i++) {
		ssize_t n = hw_knet_raw_recv_server_datagram(c->knet_raw, pkt, sizeof(pkt));
		if (n <= 0) break;
		c->active_ms = hw_loop_now_us(c->w->loop) / 1000;
		if (conn_send_packet(c, pkt, (size_t)n) != 0) return;
		sent_any = 1;
	}
	if (sent_any && !c->closing && !c->write_armed) conn_flush(c);
}

static void conn_start_rproxy(hw_conn *c, const hw_http_request *req, const hw_site_route *route,
                              const char *sec_hdrs) {
	hw_upstream_pool *pool = (c->w->upstreams && route && route->target[0])
	                             ? hw_upstream_table_find(c->w->upstreams, route->target)
	                             : NULL;
	if (!pool) {
		http_reply_x(c, 502, "Bad Gateway", "text/plain; charset=utf-8", sec_hdrs ? sec_hdrs : "",
		             "no upstream pool configured\n", 28);
		return;
	}
	c->http_ka_deadline_ms = 0;
	if (c->handshake_timer) {
		hw_loop_cancel_timer(c->w->loop, c->handshake_timer);
		c->handshake_timer = NULL;
	}
	// Keep c->fd registered on conn_io_cb and forward events directly to hw_rproxy (zero epoll_ctl).
	c->state = CONN_RPROXY;

	hw_rproxy_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.loop = c->w->loop;
	opts.upstreams = c->w->upstreams;
	opts.pool = pool;
	opts.ka_pool = &c->w->ka_pool;
	opts.freelist = &c->w->rproxy_pool;
	opts.freelist_n = &c->w->rproxy_pool_n;
	opts.external_timeout = 1;
	opts.client_fd = c->fd;
	opts.client_tls = c->tls;
	opts.external_client_fd = 1;
	opts.initial_client_events = hw_loop_has_edge() ? (HW_EV_READ | HW_EV_WRITE | HW_EV_EDGE)
	                                                : (HW_EV_READ | (c->write_armed ? HW_EV_WRITE : 0));
	char rewritten_path[sizeof(req->path)];
	if (route && route->proxy_path[0] && route->pattern[0]) {
		size_t pat_len = route->pattern_len > 0 ? route->pattern_len : strlen(route->pattern);
		if (strncmp(req->path, route->pattern, pat_len) == 0) {
			const char *tail = req->path + pat_len;
			size_t pp_len = strlen(route->proxy_path);
			// Avoid duplicating a slash when proxy_path ends with '/' and tail starts with '/'.
			if (pp_len > 0 && route->proxy_path[pp_len - 1] == '/' && tail[0] == '/') tail++;
			size_t tail_len = strlen(tail);
			if (pp_len + tail_len < sizeof(rewritten_path)) {
				memcpy(rewritten_path, route->proxy_path, pp_len);
				memcpy(rewritten_path + pp_len, tail, tail_len + 1);
				opts.path_override = rewritten_path;
			}
		}
	}
	opts.req = req;
	opts.initial_body = hw_buf_head(&c->rbuf);
	opts.initial_body_len = hw_buf_avail(&c->rbuf);
	opts.client_ip = c->ip;
	opts.scheme = (c->tls || hw_addr_classify((const struct sockaddr *)&c->peer_addr) == HW_ADDR_LOOPBACK) ? "https"
	                                                                                                       : "http";
	if (route) {
		opts.use_tls = route->proxy_tls;
		if (route->proxy_sni[0]) opts.tls_sni = route->proxy_sni;
		if (route->proxy_header_count > 0) {
			opts.set_headers = route->proxy_headers;
			opts.set_header_count = route->proxy_header_count;
		}
	}
	opts.tls_ctx = c->w->server->edge_tls_ctx;
	if (sec_hdrs && *sec_hdrs) opts.extra_resp_headers = sec_hdrs;
	opts.client_keepalive = (!req->is_websocket && c->http_keepalive) ? 1 : 0;
	if (req->is_websocket) {
		// Long-lived WebSocket / Vite HMR tunnels stay open for 30 minutes idle.
		opts.read_timeout_ms = 1800000ULL;
		opts.write_timeout_ms = 1800000ULL;
	}
	opts.on_done = conn_rproxy_done_cb;
	opts.ud = c;

	c->rproxy = hw_rproxy_start(&opts);
	if (!c->rproxy) {
		hw_buf_clear(&c->rbuf);
		conn_close(c);
		return;
	}
	size_t consumed = hw_rproxy_initial_consumed(c->rproxy);
	if (consumed > 0) {
		if (consumed > hw_buf_avail(&c->rbuf)) consumed = hw_buf_avail(&c->rbuf);
		hw_buf_consume(&c->rbuf, consumed);
	}
	HW_WSTAT_ADD(c->w->st.http_replies, 1);
	// Drain any request body bytes already buffered in OpenSSL (SSL_pending) or left in the kernel
	// socket when the header read filled rbuf; otherwise epoll_wait will never fire EPOLLIN for them.
	if (c->rproxy && (c->rproxy_rd_truncated || (c->tls && hw_tls_tcp_has_pending(c->tls)))) {
		hw_rproxy_on_client_event(c->rproxy, HW_EV_READ);
	}
}

static inline uint64_t l0_hash_str(const char *s, size_t len) {
	uint64_t h = 14695981039346656037ULL;
	for (size_t i = 0; i < len; i++) {
		h ^= (unsigned char)s[i];
		h *= 1099511628211ULL;
	}
	return h;
}

static hw_asset_entry *worker_l0_get(hw_worker *w, hw_asset_cache *ac, const char *key, size_t klen, uint64_t now_ms) {
	uint64_t h = l0_hash_str(key, klen);
	hw_asset_l0_slot *slot = &w->l0_assets[h & (HW_ASSET_L0_SLOTS - 1u)];
	hw_asset_entry *e = slot->entry;
	if (e && slot->hash == h && !atomic_load_explicit(&e->stale, memory_order_acquire) &&
	    (e->expires_ms == 0 || now_ms < e->expires_ms) && klen < sizeof(e->key) && memcmp(e->key, key, klen + 1) == 0) {
		return e;
	}
	hw_asset_entry *fresh = hw_asset_cache_get(ac, key, now_ms);
	if (!fresh) return NULL;
	if (slot->entry) hw_asset_entry_unref(slot->entry);
	slot->entry = fresh;
	slot->hash = h;
	return fresh;
}

// Fast key builder matching hw_asset_normalize_key("<site_name>:<clean_path>:<enc>") without snprintf.
static inline size_t conn_asset_key(const char *site_name, const char *clean_path, const char *enc, char *out,
                                    size_t cap) {
	if (!site_name || !clean_path || cap == 0) return 0;
	size_t slen = strlen(site_name);
	const char *q = strchr(clean_path, '?');
	size_t plen = q ? (size_t)(q - clean_path) : strlen(clean_path);
	const char *e = (enc && *enc) ? enc : "raw";
	size_t elen = strlen(e);
	size_t total = slen + 1u + plen + 1u + elen;
	if (total >= cap) return 0;
	char *p = out;
	memcpy(p, site_name, slen);
	p += slen;
	*p++ = ':';
	memcpy(p, clean_path, plen);
	p += plen;
	*p++ = ':';
	memcpy(p, e, elen);
	p += elen;
	*p = '\0';
	return total;
}

static inline int site_has_static_sec_headers(const hw_site *site, const hw_site_route *route) {
	if (!site) return 0;
	if (route && route->header_count > 0) return 1;
	return site->coop[0] || site->coep[0] || site->corp[0] || site->hsts[0] || site->csp[0] ||
	       site->referrer_policy[0] || site->x_frame_options[0] || site->x_content_type_options[0] ||
	       site->cors_origin[0] || site->header_count > 0;
}

// Returns 1 if the site or matched route explicitly declares an Alt-Svc header (e.g. `add_header Alt-Svc "clear" always;`),
// so conn.c does not emit a duplicate automatic `Alt-Svc: h3=...` header alongside it.
static inline int site_has_alt_svc_header(const hw_site *site, const hw_site_route *route) {
	if (!site) return 0;
	for (int i = 0; i < site->header_count; i++) {
		if (((unsigned char)site->headers[i].name[0] | 0x20u) == 'a' &&
		    strcasecmp(site->headers[i].name, "Alt-Svc") == 0)
			return 1;
	}
	if (route && route->headers) {
		for (int i = 0; i < route->header_count; i++) {
			if (((unsigned char)route->headers[i].name[0] | 0x20u) == 'a' &&
			    strcasecmp(route->headers[i].name, "Alt-Svc") == 0)
				return 1;
		}
	}
	return 0;
}

// Global switch for automatic `Alt-Svc: h3` advertisement on static HTTPS responses:
// `HOLYWISP_ALT_SVC_H3=0|off|false|no|clear` disables it globally; unset or `1|on|true|yes`
// allows it only when the H3 listener for this vhost is confirmed live with a valid cert.
static int conn_alt_svc_h3_global_enabled(void) {
	static _Atomic int cached = -1;
	int v = atomic_load_explicit(&cached, memory_order_relaxed);
	if (v >= 0) return v;
	const char *env = getenv("HOLYWISP_ALT_SVC_H3");
	int on = 1;
	if (env && env[0]) {
		if (strcmp(env, "0") == 0 || strcasecmp(env, "off") == 0 || strcasecmp(env, "false") == 0 ||
		    strcasecmp(env, "no") == 0 || strcasecmp(env, "clear") == 0) {
			on = 0;
		}
	}
	atomic_store_explicit(&cached, on, memory_order_relaxed);
	return on;
}

// Safe gate for automatic `Alt-Svc: h3=":<port>"; ma=86400` advertisement:
// - Disabled globally when HOLYWISP_ALT_SVC_H3 is off.
// - Suppressed whenever the vhost sets an explicit `add_header Alt-Svc ...;` (e.g. `clear`).
// - Requires HTTPS (`c->tls != NULL`), a live worker WebTransport/H3 listener (`c->w->wt != NULL`
//   and `srv->wt_port > 0`), and a confirmed valid cert for this vhost on the H3 listener:
//   in edge multi-vhost mode (`srv->wt_sni_cache != NULL`), checks the in-memory SNI cache with
//   no Redis/ACME I/O; otherwise requires an explicit operator `webtransport-cert` (never an
//   ephemeral self-signed WebTransport cert).
static int conn_should_advertise_alt_svc_h3(const hw_conn *c, const hw_http_request *req, const hw_site *site,
                                            const hw_site_route *route) {
	if (!c || !c->w || !c->w->server || !req) return 0;
	const hw_server *srv = c->w->server;
	if (srv->wt_port == 0 || !c->w->wt || !c->tls) return 0;
	if (!conn_alt_svc_h3_global_enabled()) return 0;
	if (site_has_alt_svc_header(site, route)) return 0;
	if (srv->wt_sni_cache) {
		if (!req->host[0] || req->host[0] == '[') return 0;
		const char *colon = strchr(req->host, ':');
		size_t hlen = colon ? (size_t)(colon - req->host) : strlen(req->host);
		if (hlen == 0 || hlen >= 256) return 0;
		char sni[256];
		memcpy(sni, req->host, hlen);
		sni[hlen] = '\0';
		const hw_der *chain = NULL;
		size_t chain_len = 0;
		const uint8_t *key = NULL;
		if (wt_select_cert(srv->wt_sni_cache, NULL, NULL, NULL, sni, &chain, &chain_len, &key, NULL) == 1 &&
		    chain_len > 0) {
			return 1;
		}
		if (srv->edge_cert_cache) {
			hw_cached_cert *cc = NULL;
			if (hw_cert_cache_peek(srv->edge_cert_cache, sni, &cc) == 1 && cc) {
				int ok = cc->chain_len > 0;
				if (ok) hw_wt_sni_cache_seed(srv->wt_sni_cache, sni, cc);
				hw_cached_cert_unref(cc);
				return ok;
			}
		}
		return 0;
	}
	return srv->cfg.webtransport_cert[0] != '\0';
}

static int worker_open_file_find(hw_worker *w, const char *key, size_t klen, uint64_t now_ms) {
	for (int i = 0; i < HW_OPEN_FILE_CACHE_SLOTS; i++) {
		hw_open_file_slot *sf = &w->open_files[i];
		if (sf->fd < 0 || sf->stale) continue;
		if (sf->expires_ms > 0 && now_ms >= sf->expires_ms) {
			if (sf->in_use == 0) {
				close(sf->fd);
				sf->fd = -1;
				sf->key[0] = '\0';
				sf->key_len = 0;
				sf->head_valid = 0;
			} else {
				sf->stale = 1;
			}
			continue;
		}
		if (sf->key_len == klen && memcmp(sf->key, key, klen) == 0) return i;
	}
	return -1;
}

static int worker_open_file_put(hw_worker *w, const char *key, size_t klen, const hw_static_target *t,
                                const char *lm_date, uint64_t now_ms, const void *head_prefix, size_t head_prefix_len,
                                int head_ka_only) {
	if (!w || !key || klen == 0 || klen >= sizeof(w->open_files[0].key) || t->fd < 0) return -1;
	int chosen = -1;
	for (int i = 0; i < HW_OPEN_FILE_CACHE_SLOTS; i++) {
		hw_open_file_slot *sf = &w->open_files[i];
		if (sf->fd < 0) {
			chosen = i;
			break;
		}
		if (sf->in_use == 0) {
			if (chosen < 0 || sf->expires_ms < w->open_files[chosen].expires_ms) chosen = i;
		}
	}
	if (chosen < 0) return -1;
	hw_open_file_slot *sf = &w->open_files[chosen];
	if (sf->fd >= 0) close(sf->fd);
	memset(sf, 0, sizeof(*sf));
	sf->fd = t->fd;
	sf->in_use = 0;
	sf->stale = 0;
	memcpy(sf->key, key, klen + 1);
	sf->key_len = (uint16_t)klen;
	sf->size = t->size;
	sf->mtime = t->mtime;
	sf->expires_ms = now_ms + 5000ULL;
	hw_copy_cstr(sf->etag, sizeof(sf->etag), t->etag);
	if (lm_date && lm_date[0]) hw_copy_cstr(sf->lm_date, sizeof(sf->lm_date), lm_date);
	if (t->content_type) hw_copy_cstr(sf->content_type, sizeof(sf->content_type), t->content_type);
	if (t->content_encoding) hw_copy_cstr(sf->content_encoding, sizeof(sf->content_encoding), t->content_encoding);
	if (t->cache_control) hw_copy_cstr(sf->cache_control, sizeof(sf->cache_control), t->cache_control);
	if (head_prefix && head_prefix_len > 0 && head_prefix_len <= sizeof(sf->head_prefix)) {
		memcpy(sf->head_prefix, head_prefix, head_prefix_len);
		sf->head_prefix_len = (uint16_t)head_prefix_len;
		sf->head_valid = 1;
		sf->head_ka_only = head_ka_only ? 1 : 0;
	}
	return chosen;
}

static void http_serve_site(hw_conn *c, const hw_http_request *req, const hw_site *site, const hw_site_route *route,
                            size_t body_len) {
	int is_get = (req->method[0] == 'G' && req->method[1] == 'E' && req->method[2] == 'T' && req->method[3] == '\0');
	int is_head = !is_get && (req->method[0] == 'H' && req->method[1] == 'E' && req->method[2] == 'A' &&
	                          req->method[3] == 'D' && req->method[4] == '\0');
	int is_options = !is_get && !is_head && strcmp(req->method, "OPTIONS") == 0;

	// Single-pass scan over the request headers for all static-path headers (avoids 5-6 full
	// linear scans + strcasecmp calls per request).
	const char *origin = NULL;
	const char *range_hdr = NULL;
	const char *accept_enc = NULL;
	const char *inm = NULL;
	const char *ims = NULL;
	const char *if_range = NULL;
	for (int hi = 0; hi < req->header_count; hi++) {
		const char *hn = req->headers[hi].name;
		unsigned char c0 = (unsigned char)hn[0] | 0x20u;
		switch (c0) {
		case 'o':
			if (!origin && strcasecmp(hn, "Origin") == 0) origin = req->headers[hi].value;
			break;
		case 'r':
			if (!range_hdr && strcasecmp(hn, "Range") == 0) range_hdr = req->headers[hi].value;
			break;
		case 'a':
			if (!accept_enc && strcasecmp(hn, "Accept-Encoding") == 0) accept_enc = req->headers[hi].value;
			break;
		case 'i':
			if (!inm && strcasecmp(hn, "If-None-Match") == 0) {
				inm = req->headers[hi].value;
			} else if (!ims && strcasecmp(hn, "If-Modified-Since") == 0) {
				ims = req->headers[hi].value;
			} else if (!if_range && strcasecmp(hn, "If-Range") == 0) {
				if_range = req->headers[hi].value;
			}
			break;
		default:
			break;
		}
	}

	// Ultra-fast path for hot L0/L1 cached static GET 200 keep-alive hits with pre-built wire buffer,
	// and for worker open-file cache hits with pre-formatted response headers (e.g. 100 MB sendfile).
	// Skips hw_site_format_headers (snprintf) and target/etag/lm_hdr formatting completely.
	hw_asset_cache *ac = NULL;
	hw_asset_entry *cached = NULL;
	int open_cache_slot = -1;
	char cache_key[512] = "";
	size_t cache_key_len = 0;
	uint64_t cache_now_ms = 0;
	if ((is_get || is_head) && !range_hdr && !inm && !ims && (!route || route->action == HW_ACTION_STATIC) &&
	    site->mode != HW_SITE_NEXTJS && !(site->apps && hw_app_registry_count(site->apps) > 0) &&
	    !(site->hmr_enabled && site->hmr)) {
		ac = c->w->sites ? hw_site_table_asset_cache(c->w->sites) : NULL;
		const char *enc_pref = accept_enc ? hw_site_enc_pref(accept_enc) : "raw";
		cache_key_len = conn_asset_key(site->name, req->path, enc_pref, cache_key, sizeof(cache_key));
		if (cache_key_len > 0) {
			cache_now_ms = hw_loop_now_us(c->w->loop) / 1000;
			if (ac) cached = worker_l0_get(c->w, ac, cache_key, cache_key_len, cache_now_ms);
			if (cached && cached->wire_ka && is_get && c->http_keepalive && hw_buf_avail(&c->wbuf) == 0 &&
			    hw_buf_avail(&c->pri) == 0 && c->mark_count == 0) {
				conn_enter_http_reply(c);
				size_t woff = 0, wlen = cached->wire_ka_len;
				while (woff < wlen) {
					ssize_t sn = c->tls ? hw_tls_tcp_write(c->tls, cached->wire_ka + woff, wlen - woff)
					                    : hw_sys_send(c->fd, cached->wire_ka + woff, wlen - woff,
					                                  HW_MSG_NOSIGNAL | MSG_DONTWAIT);
					if (sn > 0) {
						c->tls_wpend_len = 0;
						woff += (size_t)sn;
						c->wrote = 1;
						continue;
					}
					if (sn < 0 && errno == EINTR) continue;
					if (sn < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
						if (hw_buf_append(&c->wbuf, cached->wire_ka + woff, wlen - woff) != 0) {
							conn_close(c);
							return;
						}
						if (c->tls && woff == 0) c->tls_wpend_len = wlen;
						arm_write(c, 1);
						conn_backpressure(c);
						conn_apply_events(c);
						return;
					}
					conn_close(c);
					return;
				}
				if (c->wbuf.cap > CONN_WBUF_KEEP) hw_buf_shrink(&c->wbuf, CONN_WBUF_KEEP);
				if (c->pri.cap > CONN_PRI_KEEP) hw_buf_shrink(&c->pri, CONN_PRI_KEEP);
				conn_http_reset(c, 0);
				return;
			}
			if (!cached) {
				open_cache_slot = worker_open_file_find(c->w, cache_key, cache_key_len, cache_now_ms);
				if (open_cache_slot >= 0 && route && route->etag_sha256 &&
				    c->w->open_files[open_cache_slot].etag[0] != '"') {
					open_cache_slot = -1;
				}
				if (open_cache_slot >= 0) {
					const hw_open_file_slot *sf = &c->w->open_files[open_cache_slot];
					if (sf->head_valid && (!sf->head_ka_only || c->http_keepalive)) {
						if (hw_buf_append(&c->wbuf, sf->head_prefix, sf->head_prefix_len) != 0) {
							conn_close(c);
							return;
						}
						if (!sf->head_ka_only) {
							const char *conn_hdr = c->http_keepalive ? "Connection: keep-alive\r\n\r\n"
							                                         : "Connection: close\r\n\r\n";
							size_t conn_len = c->http_keepalive ? 26u : 21u;
							if (hw_buf_append(&c->wbuf, conn_hdr, conn_len) != 0) {
								conn_close(c);
								return;
							}
						}
						if (!is_head && sf->size > 0) {
							c->file_fd = sf->fd;
							c->file_off = 0;
							c->file_rem = sf->size;
							c->file_cache_slot = open_cache_slot;
							c->w->open_files[open_cache_slot].in_use++;
						}
						conn_enter_http_reply(c);
						conn_flush(c);
						if (!c->closing && c->state == CONN_HTTP_REPLY) conn_apply_events(c);
						return;
					}
				}
			}
		}
	}

	char sec_hdrs[2048];
	size_t sec_hdrs_len = 0;
	sec_hdrs[0] = '\0';
	if (site_has_static_sec_headers(site, route)) {
		sec_hdrs_len = hw_site_format_headers_for_route(site, route, origin, is_options, sec_hdrs, sizeof(sec_hdrs));
	}

	int route_static_cors = route && route->action == HW_ACTION_STATIC &&
	                        hw_site_route_has_header(route, "Access-Control-Allow-Origin");
	if (is_options && (site->cors_origin[0] || route_static_cors)) {
		http_reply_x(c, 204, "No Content", "text/plain; charset=utf-8", sec_hdrs, "", 0);
		return;
	}
	if (route && route->action == HW_ACTION_REDIRECT) {
		char loc_buf[2048];
		const hw_server_config *cfg = &c->w->server->cfg;
		const struct sockaddr *peer = (const struct sockaddr *)&c->peer_addr;
		int trusted_peer = hw_cf_is_cloudflare_ip(peer) ||
		                   (cfg->trusted_proxy_count > 0 &&
		                    hw_cidr_any_contains(cfg->trusted_proxies, cfg->trusted_proxy_count, peer));
		const char *scheme = "https";
		if (trusted_peer) {
			const char *proto = hw_http_header_get(req, "X-Forwarded-Proto");
			if (proto) {
				if (strcasecmp(proto, "http") == 0) {
					scheme = "http";
				} else if (strcasecmp(proto, "https") == 0) {
					scheme = "https";
				}
			}
		}
		if (hw_site_expand_redirect(route->target, req->host, req->path, scheme, loc_buf, sizeof(loc_buf)) != 0) {
			http_reply(c, 400, "Bad Request", "text/plain; charset=utf-8", "invalid redirect target\n");
			return;
		}
		char extra[2560];
		hdr_writer rw;
		hw_w_init(&rw, extra, sizeof(extra) - 1);
		HW_W_LIT(&rw, "Location: ");
		hw_w_str(&rw, loc_buf);
		HW_W_LIT(&rw, "\r\n");
		hw_w_bytes(&rw, sec_hdrs, sec_hdrs_len);
		if (rw.err) {
			conn_close(c);
			return;
		}
		extra[rw.len] = '\0';
		http_reply_x(c, route->status_code, http_status_reason(route->status_code), "text/plain; charset=utf-8", extra,
		             "", 0);
		return;
	}
	if (route && route->action == HW_ACTION_STATUS) {
		const char *body = route->target;
		http_reply_x(c, route->status_code, http_status_reason(route->status_code), "text/plain; charset=utf-8",
		             sec_hdrs, body, strlen(body));
		return;
	}
	if (route && (route->action == HW_ACTION_WISP || route->action == HW_ACTION_KRUNK_RAW_UDP)) {
		// On a Wisp root mount (`wisp /`), plain HTTP GET/HEAD / serves the built-in webclient demo
		// when `serve-webclient = on` (e.g. https://holywisp.fracit.al/), while WS upgrades speak Wisp.
		if (route->action == HW_ACTION_WISP && c->w->server->cfg.serve_webclient && (is_get || is_head) &&
		    (strcmp(req->path, "/") == 0 || strncmp(req->path, "/?", 2) == 0)) {
			const hw_server *srv = c->w->server;
			const uint8_t *page = srv->webclient_page ? srv->webclient_page : hw_webclient_html;
			size_t page_len = srv->webclient_page ? srv->webclient_page_len : hw_webclient_html_len;
			http_reply_x(c, 200, "OK", "text/html; charset=utf-8", sec_hdrs, is_head ? "" : (const char *)page,
			             is_head ? 0 : page_len);
			return;
		}
		http_reply_x(c, 426, "Upgrade Required", "text/plain; charset=utf-8", sec_hdrs, "websocket upgrade required\n",
		             27);
		return;
	}
	// Dispatch in-process C11 app modules (`use wispbaby;`, `use powermouse;`, `use estrogen_gate;`)
	// before reverse-proxy and static file lookup so mounted endpoints (/live, /you, /where,
	// /speedtest/*, and pre-auth gates on proxy_pass routes) run in the same address space with
	// zero proxy hop. An app that returns 0 falls through to conn_start_rproxy or static handling.
	if (site->apps && hw_app_registry_count(site->apps) > 0) {
		char path_buf[512];
		const char *qmark = strchr(req->path, '?');
		const char *app_path = req->path;
		const char *app_query = NULL;
		if (qmark) {
			size_t plen = (size_t)(qmark - req->path);
			if (plen >= sizeof(path_buf)) plen = sizeof(path_buf) - 1;
			memcpy(path_buf, req->path, plen);
			path_buf[plen] = '\0';
			app_path = path_buf;
			app_query = qmark + 1;
		}
		hw_app_header hdrs[HW_HTTP_MAX_HEADERS];
		size_t hc = 0;
		for (int i = 0; i < req->header_count && hc < HW_HTTP_MAX_HEADERS; i++) {
			hdrs[hc].name = req->headers[i].name;
			hdrs[hc].value = req->headers[i].value;
			hc++;
		}
		hw_app_http_req areq;
		memset(&areq, 0, sizeof(areq));
		areq.method = req->method;
		areq.path = app_path;
		areq.query = app_query;
		areq.host = hw_http_header_get(req, "Host");
		areq.client_ip = c->ip;
		areq.headers = hdrs;
		areq.header_count = hc;
		areq.body = body_len > 0 ? hw_buf_head(&c->rbuf) : NULL;
		areq.body_len = body_len;

		hw_app_http_resp aresp;
		hw_app_http_resp_init(&aresp);
		int handled = hw_app_registry_dispatch_http(site->apps, &areq, &aresp);
		if (handled < 0) {
			http_reply_x(c, 500, "Internal Server Error", "application/json; charset=utf-8", sec_hdrs,
			             "{\"error\":\"internal error\"}\n", 27);
			hw_app_http_resp_free(&aresp);
			return;
		}
		if (handled == 1) {
			char extra[8192];
			extra[0] = '\0';
			size_t pos = 0;
			// Emit app-supplied headers FIRST so app Cache-Control, CORS, Content-Range,
			// Accept-Ranges, Vary, Origin-Agent-Cluster, and multiple Set-Cookie headers
			// always pass through intact and take precedence over site-level defaults.
			for (size_t i = 0; i < aresp.extra_header_count && pos + 4 < sizeof(extra); i++) {
				const char *hline = aresp.extra_headers[i];
				// Guard against CRLF response splitting or malformed header lines from app modules.
				const char *hcolon = strchr(hline, ':');
				if (!hcolon || hcolon == hline || strchr(hline, '\r') || strchr(hline, '\n')) continue;
				size_t hlen = strlen(hline);
				if (pos + hlen + 2 >= sizeof(extra)) break;
				memcpy(extra + pos, hline, hlen);
				pos += hlen;
				extra[pos++] = '\r';
				extra[pos++] = '\n';
				extra[pos] = '\0';
			}
			// Append site-level security/CORS headers only when the app did not already emit them.
			if (sec_hdrs[0]) {
				const char *sp = sec_hdrs;
				while (*sp && pos + 4 < sizeof(extra)) {
					const char *eol = strstr(sp, "\r\n");
					size_t llen = eol ? (size_t)(eol - sp) : strlen(sp);
					if (llen > 0) {
						const char *colon = memchr(sp, ':', llen);
						int dup = 0;
						if (colon && colon > sp && (size_t)(colon - sp) < 126) {
							char name_colon[128];
							size_t nlen = (size_t)(colon - sp) + 1;
							memcpy(name_colon, sp, nlen);
							name_colon[nlen] = '\0';
							if (hdr_block_has(extra, name_colon)) dup = 1;
						}
						if (!dup && pos + llen + 2 < sizeof(extra)) {
							memcpy(extra + pos, sp, llen);
							pos += llen;
							extra[pos++] = '\r';
							extra[pos++] = '\n';
							extra[pos] = '\0';
						}
					}
					if (!eol) break;
					sp = eol + 2;
				}
			}
			const char *ct = aresp.content_type[0] ? aresp.content_type : "application/octet-stream";
			if (strchr(ct, '\r') || strchr(ct, '\n')) ct = "application/octet-stream";
			if (aresp.file_fd >= 0) {
				int has_nosniff = hdr_block_has(extra, "X-Content-Type-Options:");
				int has_cc = hdr_block_has(extra, "Cache-Control:");
				if (aresp.status >= 400) c->http_keepalive = 0;
				char head[10240];
				hdr_writer hw;
				hw_w_init(&hw, head, sizeof(head));
				HW_W_LIT(&hw, "HTTP/1.1 ");
				hw_w_u64(&hw, aresp.status > 0 ? (uint64_t)aresp.status : 0u);
				HW_W_LIT(&hw, " ");
				hw_w_str(&hw, http_status_reason(aresp.status));
				HW_W_LIT(&hw, "\r\nContent-Type: ");
				hw_w_str(&hw, ct);
				HW_W_LIT(&hw, "\r\nContent-Length: ");
				hw_w_u64(&hw, (uint64_t)aresp.file_size);
				HW_W_LIT(&hw, "\r\n");
				if (!has_cc) HW_W_LIT(&hw, "Cache-Control: no-store\r\n");
				if (!has_nosniff) HW_W_LIT(&hw, "X-Content-Type-Options: nosniff\r\n");
				hw_w_str(&hw, extra);
				if (c->http_keepalive) {
					HW_W_LIT(&hw, "Connection: keep-alive\r\n\r\n");
				} else {
					HW_W_LIT(&hw, "Connection: close\r\n\r\n");
				}
				if (hw.err || hw.len == 0 || hw_buf_append(&c->wbuf, head, hw.len) != 0) {
					hw_app_http_resp_free(&aresp);
					conn_close(c);
					return;
				}
				if (!is_head && aresp.file_size > 0) {
					conn_release_file_fd(c);
					off_t cur = lseek(aresp.file_fd, 0, SEEK_CUR);
					c->file_fd = aresp.file_fd;
					c->file_off = cur > 0 ? (uint64_t)cur : 0;
					c->file_rem = aresp.file_size;
					c->file_cache_slot = -1;
					aresp.file_fd = -1; // ownership transferred to conn
				}
				hw_app_http_resp_free(&aresp);
				conn_enter_http_reply(c);
				conn_flush(c);
				if (!c->closing && c->state == CONN_HTTP_REPLY) conn_apply_events(c);
				return;
			}
			if (is_head && (aresp.has_head_len || aresp.body_len > 0)) {
				int has_nosniff = hdr_block_has(extra, "X-Content-Type-Options:");
				int has_cc = hdr_block_has(extra, "Cache-Control:");
				if (aresp.status >= 400) c->http_keepalive = 0;
				uint64_t head_cl = aresp.has_head_len ? aresp.head_content_length : (uint64_t)aresp.body_len;
				char head[10240];
				hdr_writer hw;
				hw_w_init(&hw, head, sizeof(head));
				HW_W_LIT(&hw, "HTTP/1.1 ");
				hw_w_u64(&hw, aresp.status > 0 ? (uint64_t)aresp.status : 0u);
				HW_W_LIT(&hw, " ");
				hw_w_str(&hw, http_status_reason(aresp.status));
				HW_W_LIT(&hw, "\r\nContent-Type: ");
				hw_w_str(&hw, ct);
				HW_W_LIT(&hw, "\r\nContent-Length: ");
				hw_w_u64(&hw, head_cl);
				HW_W_LIT(&hw, "\r\n");
				if (!has_cc) HW_W_LIT(&hw, "Cache-Control: no-store\r\n");
				if (!has_nosniff) HW_W_LIT(&hw, "X-Content-Type-Options: nosniff\r\n");
				hw_w_str(&hw, extra);
				if (c->http_keepalive) {
					HW_W_LIT(&hw, "Connection: keep-alive\r\n\r\n");
				} else {
					HW_W_LIT(&hw, "Connection: close\r\n\r\n");
				}
				if (hw.err || hw.len == 0 || hw_buf_append(&c->wbuf, head, hw.len) != 0) {
					hw_app_http_resp_free(&aresp);
					conn_close(c);
					return;
				}
				hw_app_http_resp_free(&aresp);
				conn_enter_http_reply(c);
				conn_flush(c);
				if (!c->closing && c->state == CONN_HTTP_REPLY) conn_apply_events(c);
				return;
			}
			if (aresp.sse_open && !is_head) {
				int has_nosniff = hdr_block_has(extra, "X-Content-Type-Options:");
				int has_cc = hdr_block_has(extra, "Cache-Control:");
				c->http_keepalive = 0;
				char head[10240];
				hdr_writer hw;
				hw_w_init(&hw, head, sizeof(head));
				HW_W_LIT(&hw, "HTTP/1.1 ");
				hw_w_u64(&hw, aresp.status > 0 ? (uint64_t)aresp.status : 200u);
				HW_W_LIT(&hw, " ");
				hw_w_str(&hw, http_status_reason(aresp.status > 0 ? aresp.status : 200));
				HW_W_LIT(&hw, "\r\nContent-Type: ");
				hw_w_str(&hw, ct);
				HW_W_LIT(&hw, "\r\n");
				if (!has_cc) HW_W_LIT(&hw, "Cache-Control: no-cache, no-store, no-transform\r\n");
				if (!has_nosniff) HW_W_LIT(&hw, "X-Content-Type-Options: nosniff\r\n");
				hw_w_str(&hw, extra);
				HW_W_LIT(&hw, "Connection: close\r\n\r\n");
				if (hw.err || hw.len == 0 || hw_buf_append(&c->wbuf, head, hw.len) != 0) {
					hw_app_http_resp_free(&aresp);
					conn_close(c);
					return;
				}
				if (aresp.body && aresp.body_len > 0 && hw_buf_append(&c->wbuf, aresp.body, aresp.body_len) != 0) {
					hw_app_http_resp_free(&aresp);
					conn_close(c);
					return;
				}
				hw_app_sse_state *sse = calloc(1, sizeof(*sse));
				if (!sse) {
					hw_app_http_resp_free(&aresp);
					conn_close(c);
					return;
				}
				sse->stream.send = conn_app_sse_send;
				sse->stream.close = conn_app_sse_close;
				sse->stream.transport_ud = c;
				sse->stream.app_ud = aresp.sse_ud;
				sse->conn = c;
				sse->loop = c->w->loop;
				sse->on_close = aresp.sse_close;
				atomic_init(&sse->refs, 1);
				atomic_init(&sse->closed, 0);
				uint64_t ka_ms = aresp.sse_keepalive_ms > 0 ? (uint64_t)aresp.sse_keepalive_ms
				                                            : (uint64_t)APP_SSE_DEFAULT_KEEPALIVE_MS;
				hw_app_sse_open_fn open_fn = aresp.sse_open;
				void *open_ud = aresp.sse_ud;
				hw_app_http_resp_free(&aresp);

				pthread_mutex_lock(&g_sse_mu);
				sse->next = g_sse_head;
				if (g_sse_head) g_sse_head->prev = sse;
				g_sse_head = sse;
				atomic_fetch_add_explicit(&g_sse_active_count, 1, memory_order_relaxed);
				pthread_mutex_unlock(&g_sse_mu);

				conn_enter_http_reply(c);
				conn_flush(c);
				if (c->closing) return;
				if (open_fn(open_ud, &sse->stream) != 0) {
					conn_close(c);
					return;
				}
				if (c->closing) return;
				sse->keepalive_timer = hw_loop_add_timer(c->w->loop, ka_ms, ka_ms, app_sse_keepalive_cb, sse);
				conn_apply_events(c);
				return;
			}
			http_reply_x(c, aresp.status, http_status_reason(aresp.status), ct, extra,
			             aresp.body ? (const char *)aresp.body : "", aresp.body_len);
			hw_app_http_resp_free(&aresp);
			return;
		}
		hw_app_http_resp_free(&aresp);
		// Default /health fallback when no app module claimed /health and no exact/proxy route owns it.
		if (!(route && (route->match == HW_ROUTE_EXACT || route->action == HW_ACTION_PROXY)) &&
		    path_is(req->path, "/health")) {
			http_reply(c, 200, "OK", "application/json", "{\"status\":\"ok\"}\n");
			return;
		}
	}

	// Forward reverse-proxy routes after app modules have had a chance to claim or reject them.
	if (route && route->action == HW_ACTION_PROXY) {
		conn_start_rproxy(c, req, route, sec_hdrs);
		return;
	}

	// Real-time CI webhook endpoint (`POST /_hw/webhook`) for 1-line GitHub repo sites.
	// Verifies X-Hub-Signature-256 in constant time and wakes the background git_sync thread (non-blocking!).
	if (site->git_sync && strcmp(req->method, "POST") == 0 &&
	    (strcmp(req->path, "/_hw/webhook") == 0 || strncmp(req->path, "/_hw/webhook?", 12) == 0)) {
		const char *sig = hw_http_header_get(req, "X-Hub-Signature-256");
		const uint8_t *wbody = body_len > 0 ? hw_buf_head(&c->rbuf) : NULL;
		size_t wlen = body_len;
		if (!sig || !hw_git_verify_webhook(site->git_sync_secret, wbody, wlen, sig)) {
			http_reply_x(c, 403, "Forbidden", "application/json; charset=utf-8", sec_hdrs,
			             "{\"error\":\"invalid webhook signature\"}\n", 38);
			return;
		}
		hw_git_sync_trigger(site->git_sync);
		http_reply_x(c, 202, "Accepted", "application/json; charset=utf-8", sec_hdrs, "{\"status\":\"queued\"}\n", 20);
		return;
	}

	// Full-site HMR endpoints (active only when `hmr = on` on this site).
	if (site->hmr_enabled && site->hmr && is_get) {
		if (strcmp(req->path, "/__holywisp_hmr.js") == 0) {
			size_t jlen = 0;
			const char *js = hw_dev_hmr_client_js(&jlen);
			char extra[2560];
			hdr_writer ew;
			hw_w_init(&ew, extra, sizeof(extra));
			HW_W_LIT(&ew, "Cache-Control: no-store\r\n");
			hw_w_str(&ew, sec_hdrs);
			extra[ew.err ? 0 : ew.len] = '\0';
			http_reply_x(c, 200, "OK", "application/javascript; charset=utf-8", extra, js, jlen);
			return;
		}
		if (strcmp(req->path, "/__holywisp_hmr") == 0 || strncmp(req->path, "/__holywisp_hmr?", 16) == 0) {
			char ev[1024];
			size_t ev_len = hw_dev_hmr_format_event(site->hmr, site->name, ev, sizeof(ev));
			char extra[2560];
			hdr_writer ew;
			hw_w_init(&ew, extra, sizeof(extra));
			HW_W_LIT(&ew, "Cache-Control: no-cache\r\n");
			hw_w_str(&ew, sec_hdrs);
			extra[ew.err ? 0 : ew.len] = '\0';
			http_reply_x(c, 200, "OK", "text/event-stream; charset=utf-8", extra, ev, ev_len);
			return;
		}
	}

	hw_static_target target;
	// Byte Range requests (Safari <audio>/<video> media playback) operate on the uncompressed file.
	if (range_hdr) accept_enc = NULL;
	const char *cached_lm_date = NULL;

	// Native Next.js backend mode (HW_SITE_NEXTJS): serves /_next/static/*, /_next/data/<BUILD_ID>/*.json,
	// pre-rendered HTML/RSC, and dynamic SSR/API routes via pluggable hw_js_runtime_v1.
	if (site->mode == HW_SITE_NEXTJS && site->nextjs) {
		const char *qmark = strchr(req->path, '?');
		hw_js_kv jhdrs[HW_JS_MAX_HEADERS];
		size_t jhc = 0;
		for (int i = 0; i < req->header_count && jhc < HW_JS_MAX_HEADERS; i++) {
			jhdrs[jhc].key = req->headers[i].name;
			jhdrs[jhc].value = req->headers[i].value;
			jhc++;
		}
		hw_js_request jreq;
		memset(&jreq, 0, sizeof(jreq));
		jreq.method = req->method;
		jreq.path = req->path;
		jreq.query = qmark ? qmark + 1 : NULL;
		jreq.host = hw_http_header_get(req, "Host");
		jreq.client_ip = c->ip;
		jreq.headers = jhdrs;
		jreq.header_count = jhc;
		jreq.body = body_len > 0 ? hw_buf_head(&c->rbuf) : NULL;
		jreq.body_len = body_len;

		hw_js_stream_state *jstream = calloc(1, sizeof(*jstream));
		if (jstream) {
			jstream->conn = c;
			jstream->loop = c->w->loop;
			jstream->owner_tid = pthread_self();
			atomic_init(&jstream->refs, 2); // 1 for conn, 1 for this call
			atomic_init(&jstream->closed, 0);
			atomic_init(&jstream->started, 0);
			atomic_init(&jstream->ended, 0);
			jstream->is_head = is_head;
			if (sec_hdrs[0]) snprintf(jstream->sec_hdrs, sizeof(jstream->sec_hdrs), "%s", sec_hdrs);
			c->js_stream = jstream;
			jreq.stream_head = conn_js_stream_head;
			jreq.stream_write = conn_js_stream_write;
			jreq.stream_end = conn_js_stream_end;
			jreq.stream_ud = jstream;
		}
		jreq.timeout_ms = site->js_exec_timeout_ms;

		hw_js_response jresp;
		hw_js_response_init(&jresp);
		char nj_err[256] = "";
		int nj_rc = hw_nextjs_handle_http(site->nextjs, &jreq, accept_enc, &target, &jresp, nj_err, sizeof(nj_err));
		if (jstream) {
			int was_started = atomic_load_explicit(&jstream->started, memory_order_acquire);
			if (was_started) {
				if (!atomic_load_explicit(&jstream->ended, memory_order_acquire)) {
					conn_js_stream_end(jstream, nj_rc == HW_NEXTJS_DYNAMIC);
				}
				js_stream_unref(jstream);
				hw_js_response_free(&jresp);
				if (target.fd >= 0) close(target.fd);
				return;
			}
			if (c->js_stream == jstream) {
				c->js_stream = NULL;
				atomic_store_explicit(&jstream->closed, 1, memory_order_release);
				jstream->conn = NULL;
				js_stream_unref(jstream);
			}
			js_stream_unref(jstream);
		}
		if (nj_rc == HW_NEXTJS_BAD_PATH) {
			hw_js_response_free(&jresp);
			http_reply_x(c, 400, "Bad Request", "text/plain; charset=utf-8", sec_hdrs, "bad path\n", 9);
			return;
		}
		if (nj_rc == HW_NEXTJS_ERROR) {
			hw_js_response_free(&jresp);
			http_reply_x(c, 500, "Internal Server Error", "application/json; charset=utf-8", sec_hdrs,
			             "{\"error\":\"nextjs runtime error\"}\n", 33);
			return;
		}
		if (nj_rc == HW_NEXTJS_DYNAMIC) {
			char extra[4096];
			hdr_writer ew;
			hw_w_init(&ew, extra, sizeof(extra) - 1);
			hw_w_bytes(&ew, sec_hdrs, sec_hdrs_len);
			if (ew.err) {
				ew.len = 0;
				ew.err = 0;
			}
			if (jresp.cache_control[0] && !str_has_crlf(jresp.cache_control)) {
				size_t saved = ew.len;
				HW_W_LIT(&ew, "Cache-Control: ");
				hw_w_str(&ew, jresp.cache_control);
				HW_W_LIT(&ew, "\r\n");
				if (ew.err) {
					ew.len = saved;
					ew.err = 0;
				}
			}
			for (size_t i = 0; i < jresp.extra_header_count && ew.len + 8 < ew.cap; i++) {
				const char *hn_s = jresp.extra_headers[i].name;
				const char *hv_s = jresp.extra_headers[i].value;
				if (!hn_s[0] || str_has_crlf_colon(hn_s) || str_has_crlf(hv_s)) {
					continue;
				}
				size_t saved = ew.len;
				hw_w_str(&ew, hn_s);
				HW_W_LIT(&ew, ": ");
				hw_w_str(&ew, hv_s);
				HW_W_LIT(&ew, "\r\n");
				if (ew.err) {
					ew.len = saved;
					ew.err = 0;
					break;
				}
			}
			extra[ew.len] = '\0';
			const char *ct = jresp.content_type[0] ? jresp.content_type : "text/html; charset=utf-8";
			if (str_has_crlf(ct)) ct = "text/html; charset=utf-8";
			http_reply_x(c, jresp.status, http_status_reason(jresp.status), ct, extra,
			             is_head ? "" : (jresp.body ? (const char *)jresp.body : ""), is_head ? 0 : jresp.body_len);
			hw_js_response_free(&jresp);
			return;
		}
		hw_js_response_free(&jresp);
		if (nj_rc == HW_NEXTJS_NOT_FOUND || target.fd < 0) {
			http_reply_x(c, 404, "Not Found", "text/plain; charset=utf-8", sec_hdrs, "not found\n", 10);
			return;
		}
		goto serve_static_target;
	}

	if (!is_head && !is_get) {
		char extra[2560];
		hdr_writer ew;
		hw_w_init(&ew, extra, sizeof(extra));
		HW_W_LIT(&ew, "Allow: GET, HEAD, OPTIONS\r\n");
		hw_w_bytes(&ew, sec_hdrs, sec_hdrs_len);
		if (!ew.err && ew.len < sizeof(extra)) {
			extra[ew.len] = '\0';
		} else {
			extra[0] = '\0';
		}
		http_reply_x(c, 405, "Method Not Allowed", "text/plain; charset=utf-8", extra, "method not allowed\n", 19);
		return;
	}

	if (!ac) ac = c->w->sites ? hw_site_table_asset_cache(c->w->sites) : NULL;
	int can_open_cache = (site->mode != HW_SITE_NEXTJS && (!route || route->action == HW_ACTION_STATIC) && !range_hdr &&
	                      cache_key_len == 0);
	if (cache_key_len == 0 && (ac || can_open_cache)) {
		const char *enc_pref = accept_enc ? hw_site_enc_pref(accept_enc) : "raw";
		cache_key_len = conn_asset_key(site->name, req->path, enc_pref, cache_key, sizeof(cache_key));
		if (cache_key_len > 0) {
			cache_now_ms = hw_loop_now_us(c->w->loop) / 1000;
			if (ac) cached = worker_l0_get(c->w, ac, cache_key, cache_key_len, cache_now_ms);
		}
	}
	if (cached && route && route->etag_sha256 && cached->etag[0] != '"') {
		hw_asset_entry_unref(cached);
		cached = NULL;
	}
	// Post-app zero-copy wire_ka fast path for static assets that fell through `site->apps` (return 0):
	// safe because all mounted app modules have already inspected and passed this request.
	if (cached && cached->wire_ka && is_get && !range_hdr && !inm && !ims && c->http_keepalive &&
	    hw_buf_avail(&c->wbuf) == 0 && hw_buf_avail(&c->pri) == 0 && c->mark_count == 0) {
		conn_enter_http_reply(c);
		size_t woff = 0, wlen = cached->wire_ka_len;
		while (woff < wlen) {
			ssize_t sn = c->tls ? hw_tls_tcp_write(c->tls, cached->wire_ka + woff, wlen - woff)
			                    : hw_sys_send(c->fd, cached->wire_ka + woff, wlen - woff,
			                                  HW_MSG_NOSIGNAL | MSG_DONTWAIT);
			if (sn > 0) {
				c->tls_wpend_len = 0;
				woff += (size_t)sn;
				c->wrote = 1;
				continue;
			}
			if (sn < 0 && errno == EINTR) continue;
			if (sn < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
				if (hw_buf_append(&c->wbuf, cached->wire_ka + woff, wlen - woff) != 0) {
					conn_close(c);
					return;
				}
				if (c->tls && woff == 0) c->tls_wpend_len = wlen;
				arm_write(c, 1);
				conn_backpressure(c);
				conn_apply_events(c);
				return;
			}
			conn_close(c);
			return;
		}
		if (c->wbuf.cap > CONN_WBUF_KEEP) hw_buf_shrink(&c->wbuf, CONN_WBUF_KEEP);
		if (c->pri.cap > CONN_PRI_KEEP) hw_buf_shrink(&c->pri, CONN_PRI_KEEP);
		conn_http_reset(c, 0);
		return;
	}
	if (cached) {
		memset(&target, 0, sizeof(target));
		target.status = 200;
		target.fd = -1;
		target.size = cached->len;
		target.mtime = cached->mtime;
		hw_copy_cstr(target.etag, sizeof(target.etag), cached->etag);
		target.content_type = cached->content_type;
		target.content_encoding = cached->content_encoding[0] ? cached->content_encoding : NULL;
		target.cache_control = cached->cache_control[0] ? cached->cache_control : NULL;
		target.vary_encoding = 1;
		cached_lm_date = cached->last_modified[0] ? cached->last_modified : NULL;
	} else {
		if (open_cache_slot < 0 && cache_key_len > 0 && (!route || route->action == HW_ACTION_STATIC) && !range_hdr) {
			if (cache_now_ms == 0) cache_now_ms = hw_loop_now_us(c->w->loop) / 1000;
			open_cache_slot = worker_open_file_find(c->w, cache_key, cache_key_len, cache_now_ms);
		}
		if (open_cache_slot >= 0 && route && route->etag_sha256 && c->w->open_files[open_cache_slot].etag[0] != '"') {
			open_cache_slot = -1;
		}
		if (open_cache_slot >= 0) {
			const hw_open_file_slot *sf = &c->w->open_files[open_cache_slot];
			memset(&target, 0, sizeof(target));
			target.status = 200;
			target.fd = sf->fd;
			target.size = sf->size;
			target.mtime = sf->mtime;
			hw_copy_cstr(target.etag, sizeof(target.etag), sf->etag);
			target.content_type = sf->content_type;
			target.content_encoding = sf->content_encoding[0] ? sf->content_encoding : NULL;
			target.cache_control = sf->cache_control[0] ? sf->cache_control : NULL;
			target.vary_encoding = 1;
			cached_lm_date = sf->lm_date[0] ? sf->lm_date : NULL;
		} else {
			const char *subroot = (route && route->action == HW_ACTION_STATIC && route->target[0]) ? route->target
			                                                                                       : NULL;
			const char *req_path = req->path;
			char stripped_path[4096];
			if (subroot && route->pattern[0] && strcmp(route->pattern, "/") != 0) {
				size_t plen = route->pattern_len ? route->pattern_len : strlen(route->pattern);
				if (strncmp(req->path, route->pattern, plen) == 0) {
					const char *rest = req->path + plen;
					size_t rlen = strlen(rest);
					size_t lead = rest[0] == '/' ? 0u : 1u;
					if (lead + rlen < sizeof(stripped_path)) {
						if (lead) stripped_path[0] = '/';
						memcpy(stripped_path + lead, rest, rlen + 1);
						req_path = stripped_path;
					}
				}
			}
			const char *cache_ov = route ? route->cache_control : NULL;
			if (hw_site_resolve_file(site, subroot, req_path, accept_enc, cache_ov, &target) != 0) {
				http_reply_x(c, 400, "Bad Request", "text/plain; charset=utf-8", sec_hdrs, "bad path\n", 9);
				return;
			}
			if (route && route->etag_sha256 && target.status == 200 && target.fd >= 0) {
				hw_static_apply_sha256_etag(&target);
			}
		}
	}
serve_static_target:
	if (!cached && target.fd < 0) {
		http_reply_x(c, 404, "Not Found", "text/plain; charset=utf-8", sec_hdrs, "not found\n", 10);
		return;
	}
	int need_norm = site->header_count > 0 || (route && route->header_count > 0) ||
	                (sec_hdrs_len > 0 && strstr(sec_hdrs, "Vary:") != NULL);
	char lm_date_buf[40] = "";
	const char *lm_val = cached_lm_date;
	if (!lm_val && target.mtime > 0) {
		if (hw_http_format_date(target.mtime, lm_date_buf, sizeof(lm_date_buf)) == 0) {
			lm_val = lm_date_buf;
		}
	}
	int not_modified = 0;
	if (target.status == 200) {
		if (inm) {
			not_modified = hw_etag_matches(inm, target.etag);
		} else if (ims && target.mtime > 0) {
			not_modified = hw_http_if_modified_since_304(ims, target.mtime);
		}
	}
	if (not_modified) {
		if (open_cache_slot < 0 && target.fd >= 0) close(target.fd);
		char head[3072];
		hdr_writer hw;
		hw_w_init(&hw, head, sizeof(head));
		HW_W_LIT(&hw, "HTTP/1.1 304 Not Modified\r\nETag: ");
		hw_w_str(&hw, target.etag);
		HW_W_LIT(&hw, "\r\n");
		if (lm_val && lm_val[0]) {
			HW_W_LIT(&hw, "Last-Modified: ");
			hw_w_str(&hw, lm_val);
			HW_W_LIT(&hw, "\r\n");
		}
		HW_W_LIT(&hw, "Cache-Control: ");
		hw_w_str(&hw, target.cache_control ? target.cache_control : "public, max-age=0");
		HW_W_LIT(&hw, "\r\nVary: Accept-Encoding\r\n");
		if (sec_hdrs_len > 0) hw_w_bytes(&hw, sec_hdrs, sec_hdrs_len);
		if (c->http_keepalive) {
			HW_W_LIT(&hw, "Connection: keep-alive\r\n\r\n");
		} else {
			HW_W_LIT(&hw, "Connection: close\r\n\r\n");
		}
		uint8_t norm304[3072];
		size_t norm304_len = 0;
		const void *out304 = head;
		size_t out304_len = !hw.err ? hw.len : 0;
		if (need_norm && out304_len > 0 &&
		    hw_hdr_normalize_http1_head((const uint8_t *)head, out304_len, norm304, sizeof(norm304), &norm304_len) ==
		        0) {
			out304 = norm304;
			out304_len = norm304_len;
		}
		if (out304_len == 0 || hw_buf_append(&c->wbuf, out304, out304_len) != 0) {
			conn_close(c);
			return;
		}
		conn_enter_http_reply(c);
		conn_flush(c);
		if (!c->closing && c->state == CONN_HTTP_REPLY) conn_apply_events(c);
		return;
	}

	uint64_t send_off = 0;
	uint64_t send_len = target.size;
	int status = target.status;
	char crange_hdr[96];
	size_t crange_len = 0;
	int range_allowed = !if_range || hw_http_if_range_matches(if_range, target.etag, target.mtime);
	if (status == 200 && range_hdr && range_allowed) {
		uint64_t rstart = 0, rend = 0;
		int rr = hw_parse_byte_range(range_hdr, target.size, &rstart, &rend);
		if (rr < 0) {
			if (open_cache_slot < 0 && target.fd >= 0) close(target.fd);
			char extra[2560];
			hdr_writer ew;
			hw_w_init(&ew, extra, sizeof(extra));
			HW_W_LIT(&ew, "Content-Range: bytes */");
			hw_w_u64(&ew, target.size);
			HW_W_LIT(&ew, "\r\n");
			hw_w_bytes(&ew, sec_hdrs, sec_hdrs_len);
			if (!ew.err && ew.len < sizeof(extra)) {
				extra[ew.len] = '\0';
			} else {
				extra[0] = '\0';
			}
			http_reply_x(c, 416, "Range Not Satisfiable", "text/plain; charset=utf-8", extra, "", 0);
			return;
		}
		if (rr == 1) {
			status = 206;
			send_off = rstart;
			send_len = rend - rstart + 1;
			hdr_writer rw;
			hw_w_init(&rw, crange_hdr, sizeof(crange_hdr));
			HW_W_LIT(&rw, "Content-Range: bytes ");
			hw_w_u64(&rw, rstart);
			HW_W_LIT(&rw, "-");
			hw_w_u64(&rw, rend);
			HW_W_LIT(&rw, "/");
			hw_w_u64(&rw, target.size);
			HW_W_LIT(&rw, "\r\n");
			if (!rw.err) crange_len = rw.len;
		}
	}

	// Zero-copy pre-built wire response fast path for hot L0/L1 static hits.
	if (cached && cached->wire_ka && !is_head && status == 200 && send_off == 0 && send_len == cached->len &&
	    c->http_keepalive && hw_buf_avail(&c->wbuf) == 0 && hw_buf_avail(&c->pri) == 0 && c->mark_count == 0) {
		conn_enter_http_reply(c);
		size_t woff = 0, wlen = cached->wire_ka_len;
		while (woff < wlen) {
			ssize_t sn = c->tls
			                 ? hw_tls_tcp_write(c->tls, cached->wire_ka + woff, wlen - woff)
			                 : hw_sys_send(c->fd, cached->wire_ka + woff, wlen - woff, HW_MSG_NOSIGNAL | MSG_DONTWAIT);
			if (sn > 0) {
				c->tls_wpend_len = 0;
				woff += (size_t)sn;
				c->wrote = 1;
				continue;
			}
			if (sn < 0 && errno == EINTR) continue;
			if (sn < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
				if (hw_buf_append(&c->wbuf, cached->wire_ka + woff, wlen - woff) != 0) {
					conn_close(c);
					return;
				}
				if (c->tls && woff == 0) c->tls_wpend_len = wlen;
				arm_write(c, 1);
				conn_backpressure(c);
				conn_apply_events(c);
				return;
			}
			conn_close(c);
			return;
		}
		if (c->wbuf.cap > CONN_WBUF_KEEP) hw_buf_shrink(&c->wbuf, CONN_WBUF_KEEP);
		if (c->pri.cap > CONN_PRI_KEEP) hw_buf_shrink(&c->pri, CONN_PRI_KEEP);
		conn_http_reset(c, 0);
		return;
	}

	if (status >= 400) c->http_keepalive = 0;
	char head[3584];
	uint8_t norm_head[3584];
	const void *out_head = NULL;
	size_t out_len = 0;
	size_t prefix_len = 0;
	int used_cached_head = 0;

	// Pre-formatted header fast path for open-file cache hits (e.g. 100 MB sendfile).
	if (open_cache_slot >= 0 && status == 200 && crange_len == 0 && send_off == 0 && send_len == target.size) {
		const hw_open_file_slot *sf = &c->w->open_files[open_cache_slot];
		if (sf->head_valid) {
			if (sf->head_ka_only) {
				if (c->http_keepalive) {
					out_head = sf->head_prefix;
					out_len = sf->head_prefix_len;
					used_cached_head = 1;
				}
			} else {
				hdr_writer hw;
				hw_w_init(&hw, head, sizeof(head));
				hw_w_bytes(&hw, sf->head_prefix, sf->head_prefix_len);
				if (c->http_keepalive) {
					HW_W_LIT(&hw, "Connection: keep-alive\r\n\r\n");
				} else {
					HW_W_LIT(&hw, "Connection: close\r\n\r\n");
				}
				if (!hw.err) {
					out_head = head;
					out_len = hw.len;
					used_cached_head = 1;
				}
			}
		}
	}

	if (!used_cached_head) {
		hdr_writer hw;
		hw_w_init(&hw, head, sizeof(head));
		if (status == 200) {
			HW_W_LIT(&hw, "HTTP/1.1 200 OK\r\nContent-Type: ");
		} else {
			HW_W_LIT(&hw, "HTTP/1.1 ");
			hw_w_u64(&hw, status > 0 ? (uint64_t)status : 0u);
			HW_W_LIT(&hw, " ");
			hw_w_str(&hw, http_status_reason(status));
			HW_W_LIT(&hw, "\r\nContent-Type: ");
		}
		hw_w_str(&hw, target.content_type);
		HW_W_LIT(&hw, "\r\nContent-Length: ");
		hw_w_u64(&hw, send_len);
		HW_W_LIT(&hw, "\r\nAccept-Ranges: bytes\r\n");
		if (crange_len > 0) hw_w_bytes(&hw, crange_hdr, crange_len);
		HW_W_LIT(&hw, "ETag: ");
		hw_w_str(&hw, target.etag);
		HW_W_LIT(&hw, "\r\n");
		if (lm_val && lm_val[0]) {
			HW_W_LIT(&hw, "Last-Modified: ");
			hw_w_str(&hw, lm_val);
			HW_W_LIT(&hw, "\r\n");
		}
		HW_W_LIT(&hw, "Cache-Control: ");
		hw_w_str(&hw, target.cache_control ? target.cache_control : "public, max-age=0");
		HW_W_LIT(&hw, "\r\n");
		if (target.content_encoding) {
			HW_W_LIT(&hw, "Content-Encoding: ");
			hw_w_str(&hw, target.content_encoding);
			HW_W_LIT(&hw, "\r\n");
		}
		HW_W_LIT(&hw, "Vary: Accept-Encoding\r\n");
		if (conn_should_advertise_alt_svc_h3(c, req, site, route)) {
			HW_W_LIT(&hw, "Alt-Svc: h3=\":");
			hw_w_u64(&hw, c->w->server->wt_port);
			HW_W_LIT(&hw, "\"; ma=86400\r\n");
		}
		if (sec_hdrs_len > 0) hw_w_bytes(&hw, sec_hdrs, sec_hdrs_len);
		prefix_len = !hw.err ? hw.len : 0;
		if (c->http_keepalive) {
			HW_W_LIT(&hw, "Connection: keep-alive\r\n\r\n");
		} else {
			HW_W_LIT(&hw, "Connection: close\r\n\r\n");
		}
		size_t norm_len = 0;
		out_head = head;
		out_len = !hw.err ? hw.len : 0;
		if (need_norm && out_len > 0 &&
		    hw_hdr_normalize_http1_head((const uint8_t *)head, out_len, norm_head, sizeof(norm_head), &norm_len) == 0) {
			out_head = norm_head;
			out_len = norm_len;
		}
	}

	// Populate L1 asset cache (with prebuilt keep-alive wire buffer) on miss for small files (<= 256 KiB).
	uint8_t *loaded_body = NULL;
	if (!cached && !is_head && ac && cache_key_len > 0 && target.status == 200 && target.fd >= 0 &&
	    target.size <= CONN_ASSET_CACHE_MAX) {
		size_t flen = (size_t)target.size;
		uint8_t *buf = flen > 0 ? malloc(flen) : NULL;
		if (flen == 0 || buf != NULL) {
			size_t got = 0;
			while (got < flen) {
				ssize_t nr = read(target.fd, buf + got, flen - got);
				if (nr < 0 && errno == EINTR) continue;
				if (nr <= 0) break;
				got += (size_t)nr;
			}
			if (got == flen) {
				close(target.fd);
				target.fd = -1;
				int wire_ok = (status == 200 && !range_hdr && c->http_keepalive && out_len > 0 &&
				               !hw_site_cors_varies(site));
				(void)hw_asset_cache_put_wire(ac, cache_key, buf, flen, target.etag, target.content_type,
				                              target.content_encoding ? target.content_encoding : "",
				                              target.cache_control ? target.cache_control : "public, max-age=0",
				                              target.mtime, cache_now_ms, wire_ok ? (const uint8_t *)out_head : NULL,
				                              wire_ok ? out_len : 0);
				loaded_body = buf;
			} else {
				free(buf);
				(void)lseek(target.fd, 0, SEEK_SET);
			}
		}
	} else if (!cached && !is_head && open_cache_slot < 0 && target.status == 200 && target.fd >= 0 &&
	           target.size > CONN_ASSET_CACHE_MAX && cache_key_len > 0 && !range_hdr &&
	           (!route || route->action == HW_ACTION_STATIC) && site->mode != HW_SITE_NEXTJS) {
		if (cache_now_ms == 0) cache_now_ms = hw_loop_now_us(c->w->loop) / 1000;
		const void *cache_hdr = NULL;
		size_t cache_hdr_len = 0;
		int cache_ka_only = 0;
		if (status == 200 && out_len > 0 && !hw_site_cors_varies(site)) {
			if (!need_norm && prefix_len > 0) {
				cache_hdr = head;
				cache_hdr_len = prefix_len;
				cache_ka_only = 0;
			} else if (c->http_keepalive) {
				cache_hdr = out_head;
				cache_hdr_len = out_len;
				cache_ka_only = 1;
			}
		}
		open_cache_slot = worker_open_file_put(c->w, cache_key, cache_key_len, &target, lm_date_buf, cache_now_ms,
		                                       cache_hdr, cache_hdr_len, cache_ka_only);
	}

	if (out_len == 0 || hw_buf_append(&c->wbuf, out_head, out_len) != 0) {
		if (open_cache_slot < 0 && target.fd >= 0) close(target.fd);
		free(loaded_body);
		conn_close(c);
		return;
	}
	if (cached) {
		if (!is_head && send_len > 0 && hw_buf_append(&c->wbuf, cached->data + send_off, (size_t)send_len) != 0) {
			conn_close(c);
			return;
		}
	} else if (loaded_body) {
		if (!is_head && send_len > 0 && hw_buf_append(&c->wbuf, loaded_body + send_off, (size_t)send_len) != 0) {
			free(loaded_body);
			conn_close(c);
			return;
		}
		free(loaded_body);
	} else if (!is_head && send_len > 0) {
		c->file_fd = target.fd;
		c->file_off = send_off;
		c->file_rem = send_len;
		c->file_cache_slot = open_cache_slot;
		if (open_cache_slot >= 0) c->w->open_files[open_cache_slot].in_use++;
	} else if (open_cache_slot < 0 && target.fd >= 0) {
		close(target.fd);
	}
	conn_enter_http_reply(c);
	conn_flush(c);
	if (!c->closing && c->state == CONN_HTTP_REPLY) conn_apply_events(c);
}

static int http_process(hw_conn *c) {
	const hw_server_config *cfg = &c->w->server->cfg;
	hw_server *srv = c->w->server;
	// Each read looks only at what is new: a head that arrives a byte at a time is scanned once.
	size_t avail = hw_buf_avail(&c->rbuf);
	size_t end = hw_http_head_end(hw_buf_head(&c->rbuf), avail, c->head_scanned);
	if (end == 0 && avail < HW_HTTP_MAX_REQUEST) {
		c->head_scanned = avail;
		return 0;
	}
	if (!c->w->http_req_scratch) {
		c->w->http_req_scratch = malloc(sizeof(*c->w->http_req_scratch));
		if (!c->w->http_req_scratch) {
			conn_head_done(c);
			http_reply(c, 503, "Service Unavailable", "text/plain; charset=utf-8", "out of memory\n");
			return 0;
		}
	}
	hw_http_request *req = c->w->http_req_scratch;
	int r = end > 0 ? hw_http_parse_request_head(hw_buf_head(&c->rbuf), end, req)
	                : hw_http_parse_request(hw_buf_head(&c->rbuf), avail, req);
	if (r < 0) { // HW_ERR_AGAIN cannot be: the head is whole, or too long to ever be
		conn_head_done(c);
		http_reply(c, 400, "Bad Request", "text/plain; charset=utf-8", "bad request\n");
		return 0;
	}

	// Single-pass scan: strip any client-supplied X-FRX-App header and record Transfer-Encoding,
	// Content-Length, and CF-Connecting-IP presence with first-byte pre-filters so common headers
	// (Host, Connection, User-Agent, Accept) never call strcasecmp.
	int has_te = 0;
	int cl_bad = 0;
	int cl_count = 0;
	const char *cl_hdr = NULL;
	int has_cf_ip = 0;
	for (int hi = 0; hi < req->header_count;) {
		const hw_http_header *h = &req->headers[hi];
		unsigned char c0 = (unsigned char)h->name[0] | 0x20u;
		if (c0 == 'x' && strcasecmp(h->name, "X-FRX-App") == 0) {
			for (int hj = hi; hj + 1 < req->header_count; hj++) req->headers[hj] = req->headers[hj + 1];
			req->header_count--;
			continue;
		}
		if (c0 == 't' && strcasecmp(h->name, "Transfer-Encoding") == 0) {
			has_te = 1;
		} else if (c0 == 'c') {
			unsigned char c1 = (unsigned char)h->name[1] | 0x20u;
			if (c1 == 'o' && ((unsigned char)h->name[2] | 0x20u) == 'n' && ((unsigned char)h->name[3] | 0x20u) == 't' &&
			    strcasecmp(h->name, "Content-Length") == 0) {
				if (h->cut || ++cl_count > 1) cl_bad = 1;
				cl_hdr = h->value;
			} else if (c1 == 'f' && strcasecmp(h->name, "CF-Connecting-IP") == 0) {
				has_cf_ip = 1;
			}
		}
		hi++;
	}

	const hw_site *site = c->w->sites ? hw_site_match_host(c->w->sites, req->host) : NULL;
	// BYOD domain routing (`linkroute:v1`): when Host matches no explicit server_name (falls back
	// to catch-all default_server), consult Redis BYOD router and dispatch to the target app's vhost
	// while preserving the original Host header verbatim.
	if (c->w->sites && c->w->server->edge_byod && req->host[0] && (!site || site->catch_all)) {
		char target[HW_BYOD_SITE_MAX];
		if (hw_byod_resolve(c->w->server->edge_byod, req->host, target, sizeof(target)) == 0) {
			const char *mapped_host = NULL;
			switch (target[0]) {
			case 'f':
				if (strcmp(target, "fracital") == 0) mapped_host = "fracit.al";
				break;
			case 's':
				if (strcmp(target, "stomp") == 0) {
					mapped_host = "stomp.fracit.al";
				} else if (strcmp(target, "splash") == 0) {
					mapped_host = "splash.internal";
				}
				break;
			case 'h':
				if (strcmp(target, "holy") == 0) mapped_host = "holyunb.locker";
				break;
			case 'a':
				if (strcmp(target, "abstract") == 0) {
					mapped_host = "abstracteducation.loan";
				} else if (strcmp(target, "achroma") == 0) {
					mapped_host = "achromaon.top";
				}
				break;
			default:
				break;
			}
			char internal_fallback[80];
			if (!mapped_host) {
				size_t tlen = strlen(target);
				int safe_target = tlen > 0 && tlen <= 64;
				for (size_t ti = 0; ti < tlen && safe_target; ti++) {
					char ch = target[ti];
					if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')) {
						safe_target = 0;
					}
				}
				if (safe_target) {
					memcpy(internal_fallback, target, tlen);
					memcpy(internal_fallback + tlen, ".internal", 10u);
					mapped_host = internal_fallback;
				}
			}
			if (mapped_host) {
				const hw_site *byod_site = hw_site_match_host(c->w->sites, mapped_host);
				if (byod_site && !byod_site->catch_all) {
					site = byod_site;
				}
			}
		}
	}
	const hw_site_route *route = site ? hw_site_match_route(site, req->path) : NULL;
	// Enforce server-level IP CIDR ACL (`allow`/`deny all`) before serving private sites.
	// Keep ACME HTTP-01 challenges reachable so automatic Let's Encrypt issuance still works.
	if (site && strncmp(req->path, "/.well-known/acme-challenge/", 28) != 0 &&
	    !hw_site_ip_allowed(site, (const struct sockaddr *)&c->peer_addr)) {
		conn_head_done(c);
		http_reply(c, 403, "Forbidden", "text/plain; charset=utf-8",
		           "forbidden: private service (wireguard/lan only)\n");
		return 0;
	}
	// Native Holt client guard (_cv cookie v0x03, cover/gate/scraper/referer checks) for HTML navigations.
	if (!req->is_websocket && site && site->holt_guard &&
	    (strcmp(req->method, "GET") == 0 || strcmp(req->method, "HEAD") == 0) && !hw_holt_is_bypass_path(req->path)) {
		const char *hg_secret = hw_holt_resolve_secret(site->holt_guard_secret);
		if (hg_secret) {
			const char *hg_ua = hw_http_header_get(req, "User-Agent");
			const char *hg_cookie = hw_http_header_get(req, "Cookie");
			const char *hg_referer = hw_http_header_get(req, "Referer");
			char cv_val[128];
			hw_holt_cv_result cv_res;
			int cv_ok = (hg_cookie && hw_holt_read_cv_cookie(hg_cookie, cv_val, sizeof(cv_val)) == 0 &&
			             hw_holt_open_cv_cookie(hg_secret, cv_val, hg_ua, 0, &cv_res) == 0);
			if (cv_ok && cv_res.kind == HW_HOLT_CV_PASS) {
				/* Verified pass cookie; continue to normal site/app dispatch. */
			} else if ((cv_ok && (cv_res.kind == HW_HOLT_CV_DTEMP || cv_res.kind == HW_HOLT_CV_DPERM)) ||
			           hw_holt_is_filter_vendor_referer(hg_referer) || hw_holt_is_obvious_scraper_ua(hg_ua)) {
				char cover_html[1024];
				int hlen = hw_holt_render_cover_html(cover_html, sizeof(cover_html));
				conn_head_done(c);
				http_reply_x(c, 200, "OK", "text/html; charset=utf-8",
				             "X-Holt-Guard: cover\r\nCache-Control: no-store\r\n", hlen > 0 ? cover_html : "",
				             hlen > 0 ? (size_t)hlen : 0);
				return 0;
			} else {
				char gate_html[1024];
				int hlen = hw_holt_render_gate_html(site->holt_guard_mount, gate_html, sizeof(gate_html));
				conn_head_done(c);
				http_reply_x(c, 200, "OK", "text/html; charset=utf-8",
				             "X-Holt-Guard: gate\r\nCache-Control: no-store\r\n", hlen > 0 ? gate_html : "",
				             hlen > 0 ? (size_t)hlen : 0);
				return 0;
			}
		}
	}
	// Server-side in-process Holt content filter enforcement (`holt_filter on;`):
	// runs before static/SPA/reverse-proxy dispatch so blocked hosts never trigger an upstream fetch.
	// Bypasses /_holt/*, /.well-known/*, /health, and static asset extensions; fails open on error.
	if (!req->is_websocket && site && site->holt_filter && site->apps && !hw_holt_is_bypass_path(req->path) &&
	    req->host[0]) {
		char check_host[256];
		size_t hlen_raw = strlen(req->host);
		const char *colon = (req->host[0] != '[') ? strchr(req->host, ':') : NULL;
		size_t copy_len = colon ? (size_t)(colon - req->host) : hlen_raw;
		if (copy_len > 0 && copy_len < sizeof(check_host)) {
			memcpy(check_host, req->host, copy_len);
			check_host[copy_len] = '\0';
			char filter_cat[160] = "";
			int frc = hw_app_registry_filter_check(site->apps, check_host, site->holt_filter_vendor, filter_cat,
			                                       sizeof(filter_cat));
			if (frc == 1) {
				char blocked_html[1536];
				int blen = hw_holt_render_blocked_html(check_host, filter_cat, blocked_html, sizeof(blocked_html));
				HW_STAT_INC(srv, blocked_filter);
				conn_head_done(c);
				http_reply_x(c, 403, "Forbidden", "text/html; charset=utf-8",
				             "X-Holt-Filter: blocked\r\nCache-Control: no-store\r\n",
				             blen > 0 ? blocked_html : "Access blocked\n", blen > 0 ? (size_t)blen : 15u);
				return 0;
			}
		}
	}

	// Bounded Content-Length multi-packet POST/PUT/PATCH body accumulation for non-proxy routes:
	// wait until the full body has arrived in c->rbuf (guarded by handshake_timer for Slow-POST
	// timeout protection), growing rbuf incrementally instead of pre-allocating on untrusted CL.
	size_t body_len = 0;
	if (!req->is_websocket && !(route && route->action == HW_ACTION_PROXY)) {
		if (has_te) {
			conn_head_done(c);
			http_reply(c, 400, "Bad Request", "text/plain; charset=utf-8", "transfer-encoding not supported\n");
			return 0;
		}
		if (cl_bad) {
			conn_head_done(c);
			http_reply(c, 400, "Bad Request", "text/plain; charset=utf-8", "invalid content-length\n");
			return 0;
		}
		if (cl_hdr) {
			if (!cl_hdr[0]) {
				conn_head_done(c);
				http_reply(c, 400, "Bad Request", "text/plain; charset=utf-8", "invalid content-length\n");
				return 0;
			}
			uint64_t cl = 0;
			for (const char *p = cl_hdr; *p; p++) {
				if (*p < '0' || *p > '9') {
					conn_head_done(c);
					http_reply(c, 400, "Bad Request", "text/plain; charset=utf-8", "invalid content-length\n");
					return 0;
				}
				uint64_t d = (uint64_t)(*p - '0');
				if (cl > (UINT64_MAX - d) / 10ULL) {
					conn_head_done(c);
					http_reply(c, 400, "Bad Request", "text/plain; charset=utf-8", "invalid content-length\n");
					return 0;
				}
				cl = cl * 10ULL + d;
			}
			uint64_t max_body = HW_APP_MAX_BODY;
			if (site && site->has_client_max_body_size && site->client_max_body_size > 0) {
				max_body = site->client_max_body_size;
			}
			if (route && route->has_client_max_body_size && route->client_max_body_size > 0) {
				max_body = route->client_max_body_size;
			}
			if (max_body > HW_APP_MAX_BODY) max_body = HW_APP_MAX_BODY;
			if (cl > max_body) {
				conn_head_done(c);
				http_reply(c, 413, "Payload Too Large", "text/plain; charset=utf-8", "payload too large\n");
				return 0;
			}
			// Guard against pre-auth 128MB PUT buffering DoS before app dispatch runs.
			if (strcmp(req->method, "PUT") == 0 && cl > (4u * 1024u * 1024u)) {
				const char *auth_hdr = hw_http_header_get(req, "Authorization");
				if (!auth_hdr || strncasecmp(auth_hdr, "Bearer ", 7) != 0) {
					conn_head_done(c);
					http_reply(c, 401, "Unauthorized", "text/plain; charset=utf-8", "authentication required\n");
					return 0;
				}
			}
			body_len = (size_t)cl;
			size_t need = (size_t)r + body_len;
			if (avail < need) {
				if (c->handshake_timer) {
					hw_loop_cancel_timer(c->w->loop, c->handshake_timer);
					c->handshake_timer = hw_loop_add_timer(c->w->loop, (uint64_t)c->w->server->cfg.handshake_timeout_ms,
					                                       0, handshake_timeout_cb, c);
				}
				return 0;
			}
		}
	}

	conn_head_done(c); // whole head (and Content-Length body if any) is in c->rbuf now
	hw_buf_consume(&c->rbuf, (size_t)r);

	if (resolve_real_ip(c, req) != 0) {
		c->http_keepalive = 0;
		http_reply(c, 400, "Bad Request", "text/plain; charset=utf-8", "forwarding header too long\n");
		return 0;
	}

	int cf_on_loopback = (has_cf_ip && hw_addr_classify((const struct sockaddr *)&c->peer_addr) == HW_ADDR_LOOPBACK);
	c->http_keepalive = (!req->is_websocket && !req->conn_close && (req->http_minor >= 1 || req->conn_keepalive) &&
	                     (c->http_reqs + 1 < CONN_HTTP_MAX_REQS) && !cf_on_loopback &&
	                     !atomic_load_explicit(&srv->draining, memory_order_relaxed))
	                        ? 1
	                        : 0;

	if (!req->is_websocket) {
		c->in_http_process = 1;
		int exact_override = route && route->match == HW_ROUTE_EXACT;
		int has_site_apps = (site && site->apps && hw_app_registry_count(site->apps) > 0);
		if (!exact_override && !has_site_apps && path_is(req->path, "/health")) {
			http_reply(c, 200, "OK", "application/json", "{\"status\":\"ok\"}\n");
		} else if (!exact_override && path_is(req->path, "/stats")) {
			stats_reply(c);
		} else if (!exact_override && c->w->wt && path_is(req->path, "/webtransport.json")) {
			wt_json_reply(c);
		} else if (srv->runtime_ctrl && strncmp(req->path, "/_hw/", 5) == 0) {
			int peer_loop = hw_addr_classify((const struct sockaddr *)&c->peer_addr) == HW_ADDR_LOOPBACK;
			int ip_loop = strcmp(c->ip, "127.0.0.1") == 0 || strcmp(c->ip, "::1") == 0;
			int has_fwd = hw_http_header_get(req, "X-Real-IP") != NULL ||
			              hw_http_header_get(req, "X-Forwarded-For") != NULL ||
			              hw_http_header_get(req, "CF-Connecting-IP") != NULL;
			if (!peer_loop || !ip_loop || has_fwd) {
				http_reply(c, 403, "Forbidden", "application/json", "{\"error\":\"loopback only\"}\n");
			} else {
				int st = 500;
				char *out = NULL;
				size_t olen = 0;
				const uint8_t *bp = body_len > 0 ? hw_buf_head(&c->rbuf) : NULL;
				(void)hw_runtime_ctrl_handle_http(srv->runtime_ctrl, req, bp, body_len, &st, &out, &olen);
				http_reply_n(c, st, http_status_reason(st), "application/json; charset=utf-8",
				             out ? out : "{\"error\":\"internal\"}\n", out ? olen : 21);
				free(out);
			}
		} else if (site) {
			http_serve_site(c, req, site, route, body_len);
		} else if (cfg->serve_webclient && path_is(req->path, "/")) {
			// Visiting the server in a browser shows the built-in web client (serve-webclient).
			if (srv->webclient_page) {
				http_reply_n(c, 200, "OK", "text/html; charset=utf-8", srv->webclient_page, srv->webclient_page_len);
			} else {
				http_reply_n(c, 200, "OK", "text/html; charset=utf-8", hw_webclient_html, hw_webclient_html_len);
			}
		} else if (cfg->non_ws_response[0]) {
			http_reply(c, 200, "OK", "text/plain; charset=utf-8", cfg->non_ws_response);
		} else {
			http_reply(c, 426, "Upgrade Required", "text/plain; charset=utf-8", "websocket upgrade required\n");
		}
		if (c->state != CONN_RPROXY && !c->closing && body_len > 0 && hw_buf_avail(&c->rbuf) >= body_len) {
			hw_buf_consume(&c->rbuf, body_len);
		}
		c->in_http_process = 0;
		return (c->state == CONN_HTTP && !c->closing && hw_buf_avail(&c->rbuf) > 0) ? 1 : 0;
	}

	if (route && route->action == HW_ACTION_STATUS) {
		const char *body = route->target;
		http_reply_x(c, route->status_code, http_status_reason(route->status_code), "text/plain; charset=utf-8", "",
		             body, strlen(body));
		return 0;
	}

	if (!origin_allowed(c->w->policy, hw_http_header_get(req, "Origin"))) {
		http_reply(c, 403, "Forbidden", "text/plain; charset=utf-8", "origin not allowed\n");
		return 0;
	}

	char retry[64];
	switch (conn_admit(c)) {
	case ADMIT_OK:
		break;
	case ADMIT_RATE: {
		hdr_writer rw;
		hw_w_init(&rw, retry, sizeof(retry) - 1);
		HW_W_LIT(&rw, "Retry-After: ");
		hw_w_u64(&rw, (uint64_t)(cfg->connection_window_s > 0 ? cfg->connection_window_s : 0));
		HW_W_LIT(&rw, "\r\n");
		retry[rw.err ? 0 : rw.len] = '\0';
		http_reply_x(c, 429, "Too Many Requests", "text/plain; charset=utf-8", retry, "rate limit\n", 11);
		return 0;
	}
	case ADMIT_REPUTATION:
		http_reply(c, 403, "Forbidden", "text/plain; charset=utf-8", "blocked\n");
		return 0;
	case ADMIT_PER_IP: {
		hdr_writer rw;
		hw_w_init(&rw, retry, sizeof(retry) - 1);
		HW_W_LIT(&rw, "Retry-After: ");
		hw_w_u64(&rw, (uint64_t)(cfg->connection_window_s > 0 ? cfg->connection_window_s : 10));
		HW_W_LIT(&rw, "\r\n");
		retry[rw.err ? 0 : rw.len] = '\0';
		http_reply_x(c, 429, "Too Many Requests", "text/plain; charset=utf-8", retry, "too many connections\n", 21);
		return 0;
	}
	case ADMIT_CAPACITY:
		http_reply(c, 503, "Service Unavailable", "text/plain; charset=utf-8", "at capacity\n");
		return 0;
	}

	if (route && route->action == HW_ACTION_PROXY) {
		conn_start_rproxy(c, req, route, NULL);
		return 0;
	}

	if (route && route->action == HW_ACTION_KRUNK_RAW_UDP) {
		uint16_t target_port = 0;
		if (hw_knet_parse_port_query(req->path, &target_port) != 0 || target_port < route->raw_port_lo ||
		    target_port > route->raw_port_hi) {
			http_reply(c, 403, "Forbidden", "text/plain; charset=utf-8", "port not allowed\n");
			return 0;
		}
		hw_knet_bridge *br = calloc(1, sizeof(*br));
		hw_knet_raw_session *rs = calloc(1, sizeof(*rs));
		if (!br || !rs) {
			free(br);
			free(rs);
			http_reply(c, 503, "Service Unavailable", "text/plain; charset=utf-8", "out of memory\n");
			return 0;
		}
		hw_knet_bridge_init(br);
		hw_knet_bridge_allow_range(br, route->raw_port_lo, route->raw_port_hi);
		if (hw_knet_raw_session_init(rs, br, route->target, target_port, c->ip, (uint64_t)(uintptr_t)c) != 0) {
			hw_knet_bridge_free(br);
			free(br);
			free(rs);
			http_reply(c, 502, "Bad Gateway", "text/plain; charset=utf-8", "udp backend unavailable\n");
			return 0;
		}
		if (hw_loop_add_fd(c->w->loop, rs->udp_fd, HW_EV_READ, knet_raw_udp_cb, c) != 0) {
			hw_knet_raw_session_free(rs);
			hw_knet_bridge_free(br);
			free(br);
			free(rs);
			http_reply(c, 502, "Bad Gateway", "text/plain; charset=utf-8", "loop attach failed\n");
			return 0;
		}
		char accept[HW_WS_ACCEPT_LEN + 1];
		hw_ws_accept_key(req->ws_key, accept);
		char head[512];
		hdr_writer hw;
		hw_w_init(&hw, head, sizeof(head));
		HW_W_LIT(&hw, "HTTP/1.1 101 Switching Protocols\r\n"
		              "Upgrade: websocket\r\n"
		              "Connection: Upgrade\r\n"
		              "Sec-WebSocket-Accept: ");
		hw_w_bytes(&hw, accept, HW_WS_ACCEPT_LEN);
		HW_W_LIT(&hw, "\r\n\r\n");
		if (hw.err || hw_buf_append(&c->wbuf, head, hw.len) != 0) {
			hw_loop_forget_fd(c->w->loop, rs->udp_fd);
			hw_knet_raw_session_free(rs);
			hw_knet_bridge_free(br);
			free(br);
			free(rs);
			conn_close(c);
			return 0;
		}
		c->knet_br = br;
		c->knet_raw = rs;
		c->knet_raw_mode = 1;
		c->state = CONN_WS;
		if (c->fd >= 0) (void)hw_sys_set_tcp_lowat(c->fd, 128 * 1024);
		c->fr_end = c->wsent + hw_buf_avail(&c->wbuf);
		c->handshake_done = 1;
		if (c->handshake_timer) {
			hw_loop_cancel_timer(c->w->loop, c->handshake_timer);
			c->handshake_timer = NULL;
		}
		c->ws_counted = 1;
		atomic_fetch_add_explicit(&srv->ws_connections_total, 1, memory_order_relaxed);
		atomic_fetch_add_explicit(&srv->ws_connections_active, 1, memory_order_relaxed);
		HW_DEBUG("conn", "%s (%s): websocket krunk_raw_udp -> %s:%u", c->peer, c->ip, route->target,
		         (unsigned)target_port);
		if (!c->closing && !c->write_armed) conn_flush(c);
		return !c->closing;
	}

	// Non-Wisp in-process C11 app WebSocket routes (`use holt;`, `use abulxt;`, etc.):
	// dispatch RFC 6455 upgrades directly to matching hw_app_module_v1::on_ws.
	// Explicit `wisp <path>` routes always stay on the Wisp handler and are never intercepted.
	if (site && site->apps && !(route && route->action == HW_ACTION_WISP)) {
		char ws_path[512];
		const char *qmark = strchr(req->path, '?');
		const char *app_path = req->path;
		const char *app_query = NULL;
		if (qmark) {
			size_t plen = (size_t)(qmark - req->path);
			if (plen >= sizeof(ws_path)) plen = sizeof(ws_path) - 1;
			memcpy(ws_path, req->path, plen);
			ws_path[plen] = '\0';
			app_path = ws_path;
			app_query = qmark + 1;
		}
		if (hw_app_registry_has_ws_mount(site->apps, app_path)) {
			if ((strncmp(app_path, "/rcc/rooms/", 11) == 0 || strcmp(app_path, "/wt-relay") == 0) &&
			    !hw_rcc_same_origin(hw_http_header_get(req, "Origin"), req->host)) {
				http_reply(c, 403, "Forbidden", "text/plain; charset=utf-8", "origin not allowed\n");
				return 0;
			}
			const char *auth = hw_http_header_get(req, "Authorization");
			const char *bearer_src = (auth && strncasecmp(auth, "Bearer ", 7) == 0) ? (auth + 7) : NULL;
			const char *lic = hw_http_header_get(req, "X-Holt-License");
			if (!lic) lic = hw_http_header_get(req, "X-License");
			size_t plen = strlen(app_path);
			if (plen > APP_WS_PATH_MAX) plen = APP_WS_PATH_MAX;
			size_t qlen = (app_query && app_query[0]) ? strlen(app_query) : 0;
			if (qlen > APP_WS_QUERY_MAX) qlen = APP_WS_QUERY_MAX;
			size_t blen = (bearer_src && bearer_src[0]) ? strlen(bearer_src) : 0;
			if (blen > APP_WS_BEARER_MAX) blen = APP_WS_BEARER_MAX;
			size_t llen = (lic && lic[0]) ? strlen(lic) : 0;
			if (llen > APP_WS_LICENSE_MAX) llen = APP_WS_LICENSE_MAX;
			size_t str_total = (plen + 1) + (qlen ? qlen + 1 : 0) + (blen ? blen + 1 : 0) + (llen ? llen + 1 : 0);
			hw_app_ws_state *aws = calloc(1, sizeof(*aws) + str_total);
			if (!aws) {
				http_reply(c, 503, "Service Unavailable", "text/plain; charset=utf-8", "out of memory\n");
				return 0;
			}
			char accept[HW_WS_ACCEPT_LEN + 1];
			hw_ws_accept_key(req->ws_key, accept);
			char head[512];
			hdr_writer hw;
			hw_w_init(&hw, head, sizeof(head));
			HW_W_LIT(&hw, "HTTP/1.1 101 Switching Protocols\r\n"
			              "Upgrade: websocket\r\n"
			              "Connection: Upgrade\r\n"
			              "Sec-WebSocket-Accept: ");
			hw_w_bytes(&hw, accept, HW_WS_ACCEPT_LEN);
			HW_W_LIT(&hw, "\r\n");
			if (req->ws_protocol[0]) {
				HW_W_LIT(&hw, "Sec-WebSocket-Protocol: ");
				hw_w_str(&hw, req->ws_protocol);
				HW_W_LIT(&hw, "\r\n");
			}
			HW_W_LIT(&hw, "\r\n");
			size_t wbuf_before = c->wbuf.len;
			if (hw.err || hw_buf_append(&c->wbuf, head, hw.len) != 0) {
				free(aws);
				conn_close(c);
				return 0;
			}
			char *sp = aws->str_buf;
			char *path_dst = sp;
			memcpy(path_dst, app_path, plen);
			path_dst[plen] = '\0';
			sp += plen + 1;
			char *query_dst = NULL;
			if (qlen > 0) {
				query_dst = sp;
				memcpy(query_dst, app_query, qlen);
				query_dst[qlen] = '\0';
				sp += qlen + 1;
			}
			char *bearer_dst = NULL;
			if (blen > 0) {
				bearer_dst = sp;
				memcpy(bearer_dst, bearer_src, blen);
				bearer_dst[blen] = '\0';
				sp += blen + 1;
			}
			char *lic_dst = NULL;
			if (llen > 0) {
				lic_dst = sp;
				memcpy(lic_dst, lic, llen);
				lic_dst[llen] = '\0';
			}

			aws->reg = site->apps;
			if (c->w->sites) {
				atomic_fetch_add_explicit(&c->w->sites->refs, 1, memory_order_relaxed);
				aws->sites_ref = c->w->sites;
			}
			aws->loop = c->w->loop;
			aws->owner_tid = pthread_self();
			atomic_init(&aws->refs, 1);
			atomic_init(&aws->closed, 0);
			aws->conn.conn_id = (uint64_t)(uintptr_t)c;
			aws->conn.path = path_dst;
			aws->conn.query = query_dst;
			aws->conn.client_ip = c->ip;
			aws->conn.bearer_token = bearer_dst;
			aws->conn.license_hdr = lic_dst;
			aws->conn.send = conn_app_ws_send;
			aws->conn.close = conn_app_ws_close;
			aws->conn.transport_ud = c;

			c->app_ws = aws;
			c->state = CONN_WS;
			aws->in_open = 1;
			hw_app_ws_frame of = {.opcode = HW_APP_WS_OPEN, .data = NULL, .len = 0};
			int open_rc = hw_app_registry_dispatch_ws(aws->reg, &aws->conn, &of);
			aws->in_open = 0;

			if (aws->rejected_on_open || open_rc < 0 || c->closing) {
				// Rewind queued 101 Switching Protocols bytes so zero 101 bytes ever reach the wire.
				c->wbuf.len = wbuf_before;
				c->app_ws = NULL;
				c->state = CONN_HTTP;
				c->closing = 0;
				uint16_t code = aws->open_close_code;
				char body[160];
				if (aws->open_close_reason[0]) {
					snprintf(body, sizeof(body), "%s\n", aws->open_close_reason);
				} else {
					memcpy(body, "forbidden\n", 11u);
				}
				app_ws_unref(aws);
				int http_status = 403;
				const char *http_text = "Forbidden";
				if (code == 4001) {
					http_status = 401;
					http_text = "Unauthorized";
				} else if (code == 1013) {
					http_status = 503;
					http_text = "Service Unavailable";
				} else if (code == 1008 || code == 4000) {
					http_status = 400;
					http_text = "Bad Request";
				}
				http_reply(c, http_status, http_text, "text/plain; charset=utf-8", body);
				return 0;
			}

			if (c->fd >= 0) (void)hw_sys_set_tcp_lowat(c->fd, 128 * 1024);
			c->fr_end = c->wsent + hw_buf_avail(&c->wbuf);
			c->handshake_done = 1;
			if (c->handshake_timer) {
				hw_loop_cancel_timer(c->w->loop, c->handshake_timer);
				c->handshake_timer = NULL;
			}
			c->ws_counted = 1;
			atomic_fetch_add_explicit(&srv->ws_connections_total, 1, memory_order_relaxed);
			atomic_fetch_add_explicit(&srv->ws_connections_active, 1, memory_order_relaxed);
			if (!c->closing && !c->write_armed) conn_flush(c);
			return !c->closing;
		}
	}

	// Incoming RFC 6455 WebSocket routes handled by a JS/V8 runtime plugin (on_ws_open/message/close).
	if (site && site->mode == HW_SITE_NEXTJS && site->nextjs && hw_nextjs_has_ws_support(site->nextjs) &&
	    !(route && route->action == HW_ACTION_WISP)) {
		char jws_path[512];
		const char *qmark = strchr(req->path, '?');
		const char *app_path = req->path;
		const char *app_query = NULL;
		if (qmark) {
			size_t plen = (size_t)(qmark - req->path);
			if (plen >= sizeof(jws_path)) plen = sizeof(jws_path) - 1;
			memcpy(jws_path, req->path, plen);
			jws_path[plen] = '\0';
			app_path = jws_path;
			app_query = qmark + 1;
		}
		if (js_ws_path_matches(site, app_path)) {
			size_t plen = strlen(app_path);
			if (plen > APP_WS_PATH_MAX) plen = APP_WS_PATH_MAX;
			size_t qlen = (app_query && app_query[0]) ? strlen(app_query) : 0;
			if (qlen > APP_WS_QUERY_MAX) qlen = APP_WS_QUERY_MAX;
			size_t str_total = (plen + 1) + (qlen ? qlen + 1 : 0);
			hw_app_ws_state *aws = calloc(1, sizeof(*aws) + str_total);
			if (!aws) {
				http_reply(c, 503, "Service Unavailable", "text/plain; charset=utf-8", "out of memory\n");
				return 0;
			}
			char accept[HW_WS_ACCEPT_LEN + 1];
			hw_ws_accept_key(req->ws_key, accept);
			char head[512];
			hdr_writer hw;
			hw_w_init(&hw, head, sizeof(head));
			HW_W_LIT(&hw, "HTTP/1.1 101 Switching Protocols\r\n"
			              "Upgrade: websocket\r\n"
			              "Connection: Upgrade\r\n"
			              "Sec-WebSocket-Accept: ");
			hw_w_bytes(&hw, accept, HW_WS_ACCEPT_LEN);
			HW_W_LIT(&hw, "\r\n");
			if (req->ws_protocol[0]) {
				HW_W_LIT(&hw, "Sec-WebSocket-Protocol: ");
				hw_w_str(&hw, req->ws_protocol);
				HW_W_LIT(&hw, "\r\n");
			}
			HW_W_LIT(&hw, "\r\n");
			size_t wbuf_before = c->wbuf.len;
			if (hw.err || hw_buf_append(&c->wbuf, head, hw.len) != 0) {
				free(aws);
				conn_close(c);
				return 0;
			}
			char *path_dst = aws->str_buf;
			memcpy(path_dst, app_path, plen);
			path_dst[plen] = '\0';
			char *query_dst = NULL;
			if (qlen > 0) {
				query_dst = path_dst + plen + 1;
				memcpy(query_dst, app_query, qlen);
				query_dst[qlen] = '\0';
			}

			aws->nextjs = site->nextjs;
			aws->js_host = site->js_host;
			if (c->w->sites) {
				atomic_fetch_add_explicit(&c->w->sites->refs, 1, memory_order_relaxed);
				aws->sites_ref = c->w->sites;
			}
			aws->loop = c->w->loop;
			aws->owner_tid = pthread_self();
			atomic_init(&aws->refs, 1);
			atomic_init(&aws->closed, 0);
			aws->conn.conn_id = (uint64_t)(uintptr_t)c;
			aws->conn.path = path_dst;
			aws->conn.query = query_dst;
			aws->conn.client_ip = c->ip;
			aws->conn.send = conn_app_ws_send;
			aws->conn.close = conn_app_ws_close;
			aws->conn.transport_ud = c;

			if (aws->js_host) {
				(void)hw_js_host_register_server_ws(aws->js_host, aws->conn.conn_id, conn_js_ws_send_cb,
				                                    conn_js_ws_close_cb, &aws->conn);
			}
			c->app_ws = aws;
			c->state = CONN_WS;
			aws->in_open = 1;
			hw_js_kv jhdrs[HW_JS_MAX_HEADERS];
			size_t jhc = 0;
			for (int hi = 0; hi < req->header_count && jhc < HW_JS_MAX_HEADERS; hi++) {
				jhdrs[jhc].key = req->headers[hi].name;
				jhdrs[jhc].value = req->headers[hi].value;
				jhc++;
			}
			char ws_err[256] = "";
			int open_rc = hw_nextjs_ws_open(aws->nextjs, aws->conn.conn_id, path_dst, query_dst, c->ip, jhdrs, jhc,
			                                ws_err, sizeof(ws_err));
			aws->in_open = 0;
			if (aws->rejected_on_open || open_rc < 0 || c->closing) {
				if (aws->js_host) hw_js_host_unregister_server_ws(aws->js_host, aws->conn.conn_id);
				c->wbuf.len = wbuf_before;
				c->app_ws = NULL;
				c->state = CONN_HTTP;
				c->closing = 0;
				uint16_t code = aws->open_close_code;
				char body[160];
				snprintf(body, sizeof(body), "%s\n", aws->open_close_reason[0] ? aws->open_close_reason : "forbidden");
				app_ws_unref(aws);
				int http_status = 403;
				const char *http_text = "Forbidden";
				if (code == 4001) {
					http_status = 401;
					http_text = "Unauthorized";
				} else if (code == 1013) {
					http_status = 503;
					http_text = "Service Unavailable";
				} else if (code == 1008 || code == 4000) {
					http_status = 400;
					http_text = "Bad Request";
				}
				http_reply(c, http_status, http_text, "text/plain; charset=utf-8", body);
				return 0;
			}
			if (c->fd >= 0) (void)hw_sys_set_tcp_lowat(c->fd, 128 * 1024);
			c->fr_end = c->wsent + hw_buf_avail(&c->wbuf);
			c->handshake_done = 1;
			if (c->handshake_timer) {
				hw_loop_cancel_timer(c->w->loop, c->handshake_timer);
				c->handshake_timer = NULL;
			}
			c->ws_counted = 1;
			atomic_fetch_add_explicit(&srv->ws_connections_total, 1, memory_order_relaxed);
			atomic_fetch_add_explicit(&srv->ws_connections_active, 1, memory_order_relaxed);
			if (!c->closing && !c->write_armed) conn_flush(c);
			return !c->closing;
		}
	}

	// Stateless Holt Wisp handshake ticket verification (/s/<ticket>, holt-wisp-v1).
	if (site && site->holt_wisp_ticket) {
		const char *hg_secret = hw_holt_resolve_secret(site->holt_guard_secret);
		if (hg_secret) {
			char ticket[300];
			hw_holt_ticket_result tres;
			if (!hw_holt_extract_wisp_ticket(req->path, ticket, sizeof(ticket))) {
				http_reply(c, 403, "Forbidden", "text/plain; charset=utf-8", "wisp ticket rejected: missing\n");
				return 0;
			}
			hw_holt_verify_wisp_ticket(ticket, hg_secret, hw_http_header_get(req, "User-Agent"), c->ip,
			                           site->holt_wisp_check_ip, 0, &tres);
			if (!tres.ok) {
				char msg[96];
				snprintf(msg, sizeof(msg), "wisp ticket rejected: %s\n", tres.reason[0] ? tres.reason : "invalid");
				http_reply(c, 403, "Forbidden", "text/plain; charset=utf-8", msg);
				return 0;
			}
		}
	}

	// Wisp v2 is opted into by offering any Sec-WebSocket-Protocol at all, not a fixed name: the
	// spec does not name one, wispurr treats a non-empty header as v2, and epoxy sends a random
	// UUID as the subprotocol. Whatever was offered is echoed verbatim; a browser fails the
	// handshake if the token it asked for does not come back.
	int v2 = cfg->enable_v2 && req->ws_protocol[0] != '\0';
	if (cfg->password_required && !v2) {
		http_reply(c, 426, "Upgrade Required", "text/plain; charset=utf-8", "wisp-v2 with authentication required\n");
		return 0;
	}
	char accept[HW_WS_ACCEPT_LEN + 1];
	hw_ws_accept_key(req->ws_key, accept);
	char head[512];
	hdr_writer hw;
	hw_w_init(&hw, head, sizeof(head));
	HW_W_LIT(&hw, "HTTP/1.1 101 Switching Protocols\r\n"
	              "Upgrade: websocket\r\n"
	              "Connection: Upgrade\r\n"
	              "Sec-WebSocket-Accept: ");
	hw_w_bytes(&hw, accept, HW_WS_ACCEPT_LEN);
	HW_W_LIT(&hw, "\r\n");
	if (v2) {
		HW_W_LIT(&hw, "Sec-WebSocket-Protocol: ");
		hw_w_str(&hw, req->ws_protocol);
		HW_W_LIT(&hw, "\r\n");
	}
	HW_W_LIT(&hw, "\r\n");
	if (hw.err || hw_buf_append(&c->wbuf, head, hw.len) != 0) {
		conn_close(c);
		return 0;
	}
	c->state = CONN_WS;
	if (site && site->holt_filter && site->apps && c->w->sites) {
		atomic_fetch_add_explicit(&c->w->sites->refs, 1, memory_order_relaxed);
		c->wisp_sites_ref = c->w->sites;
		c->wisp_site = site;
	}
	if (c->fd >= 0) (void)hw_sys_set_tcp_lowat(c->fd, 128 * 1024);
	c->fr_end = c->wsent + hw_buf_avail(&c->wbuf); // the head is no frame: the first one starts here
	c->is_v2 = v2;
	// A WebSocket, as /stats counts them apart from the HTTP polls on the same port.
	c->ws_counted = 1;
	atomic_fetch_add_explicit(&srv->ws_connections_total, 1, memory_order_relaxed);
	atomic_fetch_add_explicit(&srv->ws_connections_active, 1, memory_order_relaxed);
	c->wb_dom = (uint8_t)hw_wb_classify_host(c->w, req->host);
	c->wb_counted = 1;
	HW_WSTAT_ADD(c->w->st.wb_dom_sessions_opened[c->wb_dom], 1);
	hw_wispbaby_record_client(c->ip, 0, 1);
	// c->ip is no address only for a peer that is none (a Unix socket): it then has no key.
	if (cfg->proxy_client_key) {
		hw_warp_client_key(srv->client_key_secret, srv->client_key_secret_len, c->ip, c->client_key);
	}
	HW_DEBUG("conn", "%s (%s): websocket %s", c->peer, c->ip, v2 ? "wisp-v2" : "wisp-v1");
	if (v2) {
		send_server_info(c);
		// The stream-0 CONTINUE goes with the INFO, a round trip before the client's, so v2 costs
		// no more to open than v1 (stream credit needs v2). The client's INFO is still handled
		// before anything else it sends (handle_message), and with no password users that is
		// done at once, in order, behind it. With one, the INFO may wait for an auth thread, and
		// what follows it would be dropped meanwhile: the CONTINUE then waits for it as before.
		if (!c->closing && cfg->password_user_count == 0) {
			c->continue_sent = 1;
			conn_send_continue(c, 0, srv->window);
		}
	} else {
		handshake_done(c);
	}
	return !c->closing;
}

// ---------------------------------------------------------------------------------- Wisp

// Constant-time byte compare.
static int ct_equal(const char *a, const char *b, size_t n) {
	unsigned diff = 0;
	for (size_t i = 0; i < n; i++) diff |= (unsigned)((unsigned char)a[i] ^ (unsigned char)b[i]);
	return diff == 0;
}

// How a password offered in INFO stands against the configured users. A plain stored password is
// compared here and now. A hashed one is not: crypt(3) is slow by design, so it goes to the auth
// threads and the answer comes back to info_finish through auth_done.
enum {
	PASS_BAD = 0,
	PASS_OK,
	PASS_PENDING, // c->auth_req is set
	PASS_BUSY     // too many checks waiting: turned away, and not held against the client
};

static void info_finish(hw_conn *c, int tried, int ok);

static void auth_done(hw_loop *loop, int ok, void *ud) {
	hw_conn *c = ud;
	c->auth_req = NULL;
	info_finish(c, 1, ok);
}

static int password_check(hw_conn *c, const char *user, size_t ulen, const char *pass, size_t plen) {
	const hw_server_config *cfg = &c->w->server->cfg;
	hw_auth *auth = c->w->server->auth;
	char userz[64], passz[256];
	if (ulen >= sizeof(userz) || plen >= sizeof(passz)) return PASS_BAD;
	memcpy(userz, user, ulen);
	userz[ulen] = '\0';
	memcpy(passz, pass, plen);
	passz[plen] = '\0';
	const hw_password_user *found = NULL;
	const hw_password_user *hashed = NULL; // any user with a hash, for the cost of a name that is not there
	for (int i = 0; i < cfg->password_user_count; i++) {
		const hw_password_user *u = &cfg->password_users[i];
		if (!hashed && u->pass[0] == '$') hashed = u;
		if (!found && strcmp(u->user, userz) == 0) found = u;
	}
	if (found && found->pass[0] != '$') {
		size_t sl = strlen(found->pass);
		return sl == plen && ct_equal(found->pass, passz, sl) ? PASS_OK : PASS_BAD;
	}
	// A hashed user, or nobody. Nobody is hashed too when hashes are in use at all, against some
	// user's salt, so that the time the answer takes does not say which names exist.
	const hw_password_user *with = found ? found : hashed;
	if (!with || !auth) return PASS_BAD;
	c->auth_req = auth_check(auth, c->w->loop, passz, with->pass, found != NULL, auth_done, c);
	return c->auth_req ? PASS_PENDING : PASS_BUSY;
}

// The rest of the INFO exchange, once the password (if one was offered: `tried`) has its answer.
static void info_finish(hw_conn *c, int tried, int ok) {
	const hw_server_config *cfg = &c->w->server->cfg;
	if (tried && !ok) {
		// The name is not logged: it is whatever the client typed, and a failed login is where a
		// password typed into the wrong field ends up.
		HW_INFO("auth", "%s: bad password", c->peer);
		HW_STAT_INC(c->w->server, auth_failures);
		conn_rep_source(c, HW_REP_AUTH_FAILURE);
		conn_send_close(c, 0, HW_CLOSE_AUTH_BAD_PASSWORD);
		conn_flush(c); // the CLOSE is deferred like any small frame: write it before the socket goes
		conn_close(c);
		return;
	}
	if (tried) c->authenticated = 1;
	if (cfg->password_required && !c->authenticated) {
		HW_STAT_INC(c->w->server, auth_failures);
		conn_rep_source(c, HW_REP_AUTH_FAILURE);
		conn_send_close(c, 0, HW_CLOSE_AUTH_REQUIRED);
		conn_flush(c);
		conn_close(c);
		return;
	}
	handshake_done(c);
}

static void handle_info(hw_conn *c, const hw_wisp_packet *p) {
	const hw_server_config *cfg = &c->w->server->cfg;
	hw_wisp_info info;
	if (c->auth_req) return; // a second INFO while the first one's password is being checked
	if (hw_wisp_parse_info(p, &info) != 0 || info.major != HW_WISP_MAJOR) {
		HW_DEBUG("conn", "%s: incompatible client INFO", c->peer);
		conn_send_close(c, 0, HW_CLOSE_INCOMPATIBLE);
		conn_flush(c); // the CLOSE is deferred like any small frame: write it before the socket goes
		conn_close(c);
		return;
	}
	c->stream_confirm = info.has_stream_confirm;
	// Stream credit is on when both INFOs name it; a client's 0xE2 without a window is no 0xE2.
	if (c->credit_offered && info.has_credit_window) {
		c->credit_window = info.credit_window > HW_WISP_CREDIT_MIN ? info.credit_window : HW_WISP_CREDIT_MIN;
	}
	// Upload credit likewise: the client's meta is empty, and the window is the server's.
	if (c->up_offered && info.has_upload_credit) c->up_window = c->w->server->upload_credit_window;
	if (c->thttp_offered && info.has_transparent_http) c->thttp_negotiated = 1;
	if (c->pb_offered && info.has_page_bundle) c->pb_negotiated = 1;
	// The virtual LAN is paced by both credits in bytes, so it takes all three in the same INFO.
	if (c->vlan_offered && info.has_vlan && info.vlan_version == HW_VLAN_VERSION && c->credit_window && c->up_window) {
		vlan_conn_start(c, info.vlan_flags);
	}
	if (cfg->password_user_count > 0 && info.has_password && info.user) {
		int r = password_check(c, info.user, info.user_len, info.pass, info.pass_len);
		if (r == PASS_PENDING) return; // auth_done carries on
		if (r == PASS_BUSY) {
			conn_send_close(c, 0, HW_CLOSE_THROTTLED);
			conn_flush(c);
			conn_close(c);
			return;
		}
		info_finish(c, 1, r == PASS_OK);
		return;
	}
	info_finish(c, 0, 0);
}

// A destination is a hostname or an address literal, and both are made of these bytes. Anything
// else is refused before it can reach a resolver, a log line or an upstream proxy's request line
// (a space or a line break in the host of an HTTP CONNECT is a second request).
static int host_chars_ok(const char *host, size_t len) {
	static const uint8_t ok_tbl[256] = {
	    ['-'] = 1, ['.'] = 1, ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1,
	    ['8'] = 1, ['9'] = 1, [':'] = 1, ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1,
	    ['H'] = 1, ['I'] = 1, ['J'] = 1, ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1,
	    ['R'] = 1, ['S'] = 1, ['T'] = 1, ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1, ['['] = 1,
	    [']'] = 1, ['_'] = 1, ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1,
	    ['i'] = 1, ['j'] = 1, ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1,
	    ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
	};
	for (size_t i = 0; i < len; i++) {
		if (!ok_tbl[(unsigned char)host[i]]) return 0;
	}
	return 1;
}

// Per-source connect rate (flood protection): counts every CONNECT from this client IP that would
// otherwise open a stream, a terminal's included. 0 when it was refused (and the connection may
// be closing).
static int connect_rate_ok(hw_conn *c, uint32_t id) {
	hw_server *srv = c->w->server;
	if (!srv->per_source || hw_window_allow(srv->per_source, c->ip)) return 1;
	HW_STAT_INC(srv, throttled_source);
	conn_rep_source(c, HW_REP_BURST_RATE);
	HW_DEBUG("flood", "%s: per-source connect rate", c->ip);
	conn_violation(c, "per_source_rate");
	if (c->closing) return 0;
	conn_send_close(c, id, HW_CLOSE_THROTTLED);
	return 0;
}

static void handle_connect(hw_conn *c, const hw_wisp_packet *p) {
	const hw_server_config *cfg = &c->w->server->cfg;
	hw_wisp_connect req;
	// A CLOSE for stream 0 would end the whole connection, so a CONNECT on it gets no reply at all.
	if (p->stream_id == 0) return;
	// A Twisp stream's "host" is its command line, held to a bound of its own; a NUL is refused in
	// either, since nothing past it would reach a resolver or an exec.
	int parsed = hw_wisp_parse_connect(p, &req) == 0;
	size_t host_max = parsed && req.stream_type == HW_STREAM_TERM ? HW_TWISP_CMD_MAX : HW_WISP_HOST_MAX;
	if (!parsed || req.host_len == 0 || req.host_len > host_max || memchr(req.host, '\0', req.host_len)) {
		conn_send_close(c, p->stream_id, HW_CLOSE_INVALID_INFO);
		return;
	}
	hw_stream *dup = conn_find_stream(c, p->stream_id);
	if (dup) {
		// The CLOSE this earns names the id, so the client now believes that stream is gone. It
		// is closed here too: left open, it would relay for an id the client no longer knows.
		HW_DEBUG("conn", "%s: duplicate stream %u", c->peer, p->stream_id);
		stream_close(dup, HW_CLOSE_INVALID_INFO, 1);
		return;
	}
	if (c->vlan && (p->stream_id & HW_VLAN_SERVER_ID)) {
		conn_send_close(c, p->stream_id, HW_CLOSE_INVALID_INFO); // those ids are the server's (ACCEPT)
		return;
	}
	if (c->stream_cap > 0 && hw_map_count(&c->streams) >= (size_t)c->stream_cap) {
		// A browser opens many concurrent streams over one multiplexor as a matter of course (one
		// page's subresources, a challenge that fans out dozens of XHRs); refusing the ones past the
		// cap is back-pressure on that client, not a protocol violation. Counting it as one closed
		// the whole connection once the burst passed ws-close-after-violations and drove the source's
		// reputation to STRICT, so a client throttled to a low cap lost every in-flight stream the
		// moment a page burst (its epoxy reported Wisp(MuxTaskEnded)) and then had its reconnect
		// refused. Refuse the one stream and leave the connection and the client's standing alone.
		HW_STAT_INC(c->w->server, throttled_source);
		conn_send_close(c, p->stream_id, HW_CLOSE_THROTTLED);
		return;
	}

	// Twisp terminal stream: off unless explicitly enabled, v2, and authenticated. Each gate also
	// feeds reputation, since probing it is a strong abuse signal.
	if (req.stream_type == HW_STREAM_TERM) {
		if (!cfg->enable_twisp) {
			// Nothing to probe: the feature does not exist on this server. Asking is not abuse, and
			// scoring it let any page spend its visitors' reputation here with one packet.
			conn_send_close(c, p->stream_id, HW_CLOSE_BLOCKED);
			return;
		}
		if (!c->is_v2 || !c->authenticated) {
			HW_WARN_LIMITED("twisp", "%s: terminal stream refused (v2=%d auth=%d)", c->peer, c->is_v2,
			                c->authenticated);
			conn_rep_source(c, HW_REP_TWISP_NO_AUTH);
			conn_send_close(c, p->stream_id, HW_CLOSE_BLOCKED);
			return;
		}
		// The same per-CONNECT rate as a TCP or UDP stream: a PTY and a process cost more than a
		// socket, and an authenticated client is still one client.
		if (!connect_rate_ok(c, p->stream_id)) return;
		twisp_open(c, p->stream_id, req.host, req.host_len);
		return;
	}

	if (req.stream_type == HW_STREAM_HTTP) {
		if (!c->w->server->thttp || c->w->policy->transparent_domains.count == 0) {
			conn_send_close(c, p->stream_id, HW_CLOSE_BLOCKED);
			return;
		}
		if (!c->is_v2 || !c->thttp_negotiated) {
			conn_send_close(c, p->stream_id, HW_CLOSE_INVALID_INFO);
			return;
		}
		if (!host_chars_ok(req.host, req.host_len)) {
			conn_send_close(c, p->stream_id, HW_CLOSE_INVALID_INFO);
			return;
		}
		// Only allowlisted hosts (or opt-in wildcard "*") may use transparent HTTP/S streams;
		// every other host is refused so normal browsing stays strictly E2E encrypted on TCP/UDP.
		// All egress/SSRF/private-IP checks still run in stream_open()/thttp_submit().
		if (!hw_hostlist_allows_wildcard(&c->w->policy->transparent_domains, req.host, req.host_len)) {
			HW_INFO_LIMITED("thttp", "%s: transparent HTTP blocked for non-allowlisted %.*s:%u", c->ip,
			                (int)req.host_len, req.host, req.port);
			HW_STAT_INC(c->w->server, blocked_filter);
			conn_send_close(c, p->stream_id, HW_CLOSE_BLOCKED);
			return;
		}
		if (!connect_rate_ok(c, p->stream_id)) return;
		stream_open(c, p->stream_id, HW_STREAM_HTTP, req.host, req.host_len, req.port);
		return;
	}

	if (req.stream_type == HW_STREAM_PAGE_BUNDLE) {
		if (!hw_stomp_edge_is_loaded(hw_stomp_edge_global())) {
			conn_send_close(c, p->stream_id, HW_CLOSE_BLOCKED);
			return;
		}
		if (!c->is_v2 || !c->pb_negotiated) {
			conn_send_close(c, p->stream_id, HW_CLOSE_INVALID_INFO);
			return;
		}
		if (!connect_rate_ok(c, p->stream_id)) return;
		stream_open(c, p->stream_id, HW_STREAM_PAGE_BUNDLE, req.host, req.host_len, req.port);
		return;
	}

	if ((req.stream_type == HW_STREAM_TCP && !cfg->allow_tcp) ||
	    (req.stream_type == HW_STREAM_UDP && !cfg->allow_udp)) {
		conn_send_close(c, p->stream_id, HW_CLOSE_BLOCKED);
		return;
	}
	if (req.stream_type != HW_STREAM_TCP && req.stream_type != HW_STREAM_UDP) {
		conn_send_close(c, p->stream_id, HW_CLOSE_INVALID_INFO);
		return;
	}
	if (!host_chars_ok(req.host, req.host_len)) {
		conn_send_close(c, p->stream_id, HW_CLOSE_INVALID_INFO);
		return;
	}
	if (!connect_rate_ok(c, p->stream_id)) return;
	// An address of the virtual LAN is routed to a member, before the filters and the egress
	// policy: nothing is dialled for it.
	if (c->vlan && vlan_connect(c, p->stream_id, req.stream_type, req.host, req.host_len, req.port)) return;
	stream_open(c, p->stream_id, req.stream_type, req.host, req.host_len, req.port);
}

static void handle_resize(hw_conn *c, const hw_wisp_packet *p) {
	if (p->payload_len < 4) return;
	hw_stream *s = conn_find_stream(c, p->stream_id);
	if (s && s->type == HW_STREAM_TERM) twisp_resize(s, hw_le16(p->payload), hw_le16(p->payload + 2));
}

// CREDIT: the client lets a stream send it more. It is ignored where it cannot apply (a session
// without stream credit, stream 0, a stream that is not open or is UDP, a short payload, a limit
// that is not higher), so a duplicate or one overtaken by a later one changes nothing. A stream
// held by nothing else reads again.
static void handle_credit(hw_conn *c, const hw_wisp_packet *p) {
	uint64_t limit;
	if (!c->credit_window || p->stream_id == 0 || hw_wisp_parse_credit(p, &limit) != 0) return;
	hw_stream *s = conn_find_stream(c, p->stream_id);
	if (!s || s->type == HW_STREAM_UDP || limit <= s->credit_limit) return;
	s->credit_limit = limit;
	if (!conn_stream_paused(c, s)) stream_resume(s); // a parked one goes on when its pipe has room
}

// ---- Re-homing a UDP connection
//
// A connection is placed once more at its first stream, when it is known whether it is a UDP one
// (the policy and its numbers are server_udp_home's). The CONNECT that decides it is not handled
// here but copied; once the pass over the read buffer has stopped behind it, the connection is
// taken off this loop and given to the other worker, which registers its socket and handles that
// CONNECT first, then the rest of the buffer. Of a connection, only its socket's registration,
// its place on the conns list and the flush list, its timers and the load counts are its worker's
// (everything else it touches is process-wide or reached through c->w when used), so it moves
// only where none of those holds anything a move would have to carry: no stream, no timer (the
// handshake's or the bandwidth pause's), no password check under way, no pipe, nothing queued
// toward the client, and no fragmented message or streaming DATA frame under way. An incomplete
// ordinary following frame is fine: its bytes stay in rbuf and parsing resumes on the new loop.
// What can pass waits for the next CONNECT; a connection whose first stream is not UDP is never
// moved, and nor is a WebTransport session (its datagrams are steered to its worker by connection
// ID).
static void flush_unlink(hw_conn *c) {
	if (!c->flush_queued) return;
	for (hw_conn **p = &c->w->flush_head; *p; p = &(*p)->flush_next) {
		if (*p == c) {
			*p = c->flush_next;
			break;
		}
	}
	c->flush_queued = 0;
	c->flush_next = NULL;
}

// 1 when the CONNECT p (whole packet `data`) is not to be handled now: it is going to another
// worker with the connection (c->move_to, which conn_read acts on), or the connection is closing.
static int conn_rehome_due(hw_conn *c, const hw_wisp_packet *p, const uint8_t *data, size_t len) {
	if (c->placed || c->wt || c->fd < 0 || c->w->server->nworkers < 2) return 0;
	if (p->stream_id == 0 || p->payload_len < 1 || !c->w->server->cfg.allow_udp) return 0;
	if (p->payload[0] != HW_STREAM_UDP || hw_map_count(&c->streams) > 0) {
		c->placed = 1; // not a UDP connection, or not only one: it stays where it is
		return 0;
	}
	if (c->auth_req || c->handshake_timer || c->throttle_timer || c->throttled || c->frag_active || c->pt_left ||
	    c->mark_count || c->pipes_held) {
		return 0;
	}
	if (hw_buf_avail(&c->wbuf) || hw_buf_avail(&c->pri)) conn_flush(c);
	if (c->closing) return 1; // nothing is opened for a connection that is going
	if (hw_buf_avail(&c->wbuf) || hw_buf_avail(&c->pri) || c->write_armed || len == 0) return 0;
	uint8_t *copy = malloc(len);
	if (!copy) return 0;
	c->placed = 1;
	c->udp_counted = 1;
	hw_worker *to = server_udp_home(c->w);
	if (!to) {
		free(copy);
		return 0;
	}
	memcpy(copy, data, len);
	flush_unlink(c);
	c->move_to = to;
	c->move_pkt = copy;
	c->move_len = len;
	return 1;
}

static void handle_message(hw_conn *c, const uint8_t *data, size_t len);

// Loop thread of the worker the connection now belongs to: the CONNECT it was moved for, then
// whatever the client sent behind it.
static void conn_resume(hw_conn *c) {
	uint8_t *pkt = c->move_pkt;
	size_t len = c->move_len;
	c->move_pkt = NULL;
	c->move_len = 0;
	handle_message(c, pkt, len);
	free(pkt);
	if (!c->closing) conn_process(c);
	if (!c->closing) conn_apply_events(c);
}

// conn_read, with nothing of the connection's on the stack below it.
static void conn_rehome(hw_conn *c) {
	hw_worker *from = c->w, *to = c->move_to;
	c->move_to = NULL;
	hw_loop_del_fd(from->loop, c->fd);
	conn_unlink(c);
	c->w = to;
	if (server_hand_conn(to, c)) {
		atomic_fetch_sub(&from->placement, HW_WORKER_LOAD_ONE); // c is the other worker's now: never touched here again
		HW_DEBUG("conn", "worker %d: UDP connection moved to worker %d", from->index, to->index);
		return;
	}
	// Not given: it stays, and is this worker's UDP connection instead.
	c->w = from;
	server_udp_home_undo(from, to);
	conn_arrive(from, c);
}

void conn_arrive(hw_worker *w, hw_conn *c) {
	c->w = w;
	c->lprev = NULL;
	c->lnext = w->conns;
	if (w->conns) w->conns->lprev = c;
	w->conns = c;
	unsigned init_ev = hw_loop_has_edge() ? (HW_EV_READ | HW_EV_WRITE | HW_EV_EDGE) : HW_EV_READ;
	if (hw_loop_add_fd(w->loop, c->fd, init_ev, conn_io_cb, c) != 0) {
		HW_WARN("conn", "%s: cannot watch fd: %s", c->peer, strerror(errno));
		conn_close(c);
		return;
	}
	conn_resume(c);
}

static void handle_message(hw_conn *c, const uint8_t *data, size_t len) {
	if (c->app_ws) {
		c->active_ms = hw_loop_now_us(c->w->loop) / 1000;
		int is_text = c->app_ws->frag_is_text;
		c->app_ws->frag_is_text = 0;
		if (c->app_ws->nextjs) {
			char ws_err[256] = "";
			if (hw_nextjs_ws_message(c->app_ws->nextjs, c->app_ws->conn.conn_id, is_text ? 0 : 1, data, len, ws_err,
			                         sizeof(ws_err)) < 0) {
				conn_app_ws_close_local(c, 1011, "runtime error");
			}
		} else {
			hw_app_ws_frame af = {
			    .opcode = is_text ? HW_APP_WS_TEXT : HW_APP_WS_BINARY,
			    .data = data,
			    .len = len,
			};
			(void)hw_app_registry_dispatch_ws(c->app_ws->reg, &c->app_ws->conn, &af);
		}
		return;
	}
	if (c->knet_raw_mode && c->knet_raw) {
		c->active_ms = hw_loop_now_us(c->w->loop) / 1000;
		(void)hw_knet_raw_on_client_datagram(c->knet_raw, data, len);
		return;
	}
	hw_wisp_packet p;
	if (hw_wisp_parse(data, len, &p) != 0) return; // runt packet: ignored, like other servers do

	if (c->is_v2 && !c->handshake_done) {
		if (p.type == HW_WISP_INFO && p.stream_id == 0) {
			handle_info(c, &p);
		} else if (p.type == HW_WISP_CLOSE && p.stream_id == 0) {
			conn_close(c);
		}
		return;
	}

	if (p.type == HW_WISP_CREDIT) {
		// Not behind the batch flush below: a CREDIT opens and closes nothing, writes nothing and
		// only arms a stream's read interest, while the batch is bytes toward a remote. Flushing for
		// it would cut an upload's batch at every grant for a download on the same connection.
		handle_credit(c, &p);
		return;
	}
	if (p.type != HW_WISP_DATA && c->w->batch_n > 0) {
		// Anything else may open, close or resize a stream: batched DATA goes out first, in order.
		stream_batch_flush(c->w);
		if (c->closing) return;
	}
	switch (p.type) {
	case HW_WISP_DATA: {
		hw_stream *s = conn_find_stream(c, p.stream_id);
		if (!s) return; // raced with our CLOSE
		conn_wb_add_in(c, p.payload_len);
		conn_charge_bandwidth(c, p.payload_len);
		c->pkt_avg = c->pkt_avg ? (c->pkt_avg * 7 + p.payload_len) / 8 : p.payload_len;
		s->pkt_avg = s->pkt_avg ? (s->pkt_avg * 7 + p.payload_len) / 8 : p.payload_len;
		stream_on_data(s, p.payload, p.payload_len);
		break;
	}
	case HW_WISP_CONNECT:
		if (conn_rehome_due(c, &p, data, len)) return; // handled by the worker it goes to
		handle_connect(c, &p);
		break;
	case HW_WISP_CLOSE: {
		if (p.stream_id == 0) {
			conn_close(c);
			return;
		}
		hw_stream *s = conn_find_stream(c, p.stream_id);
		if (s && s->vlan && p.payload_len >= 1) vlan_stream_client_close(s, p.payload[0]);
		if (s) stream_close(s, HW_CLOSE_VOLUNTARY, 0);
		break;
	}
	case HW_WISP_VLAN:
		vlan_on_packet(c, &p);
		break;
	case HW_WISP_TWISP_RESIZE:
		handle_resize(c, &p);
		break;
	case HW_WISP_CONTINUE:
	case HW_WISP_INFO:
	default:
		break;
	}
}

// ---------------------------------------------------------------------------------- WebSocket

static int ws_frames(hw_conn *c) {
	const hw_server_config *cfg = &c->w->server->cfg;
	while (!c->closing) {
		size_t avail = hw_buf_avail(&c->rbuf);
		if (c->pt_left > 0) {
			// The rest of a large DATA frame: unmask what is here and hand it on.
			if (avail == 0) return 0;
			size_t n = avail < c->pt_left ? avail : c->pt_left;
			uint8_t *p = c->rbuf.data + c->rbuf.off;
			hw_ws_mask(p, n, c->pt_mask, c->pt_off);
			c->pt_off = (c->pt_off + n) & 3;
			c->pt_left -= n;
			hw_stream *s = conn_find_stream(c, c->pt_stream);
			if (s) { // otherwise it closed mid-frame and the rest is dropped, like a late packet
				conn_wb_add_in(c, n);
				conn_charge_bandwidth(c, n);
				stream_on_data_part(s, p, n, c->pt_left == 0);
				if (c->closing) return 0;
			}
			hw_buf_consume(&c->rbuf, n);
			continue;
		}
		// Inline fast path for complete masked FIN binary frames (99.9% of Wisp traffic).
		const uint8_t *rp = hw_buf_head(&c->rbuf);
		if (!c->frag_active && avail >= 6 && rp[0] == 0x82 && (rp[1] & 0x80)) {
			uint8_t code = rp[1] & 0x7fu;
			size_t hlen = 0, plen = 0;
			if (code <= 125) {
				hlen = 6;
				plen = code;
			} else if (code == 126 && avail >= 8) {
				plen = ((size_t)rp[2] << 8) | rp[3];
				if (plen >= 126) hlen = 8;
			} else if (code == 127 && avail >= 14 && !(rp[2] & 0x80)) {
				uint64_t be;
				memcpy(&be, rp + 2, 8);
				uint64_t len64 = __builtin_bswap64(be);
				if (len64 >= 65536 && len64 <= cfg->max_message_size) {
					plen = (size_t)len64;
					hlen = 14;
				}
			}
			if (hlen && plen <= cfg->max_message_size && avail >= hlen + plen) {
				uint8_t mask[4];
				memcpy(mask, rp + hlen - 4, 4);
				uint8_t *payload = c->rbuf.data + c->rbuf.off + hlen;
				if (plen <= 32) {
					uint32_t m32;
					memcpy(&m32, mask, 4);
					uint64_t m64 = (uint64_t)m32 | ((uint64_t)m32 << 32);
					size_t i = 0;
					for (; i + 8 <= plen; i += 8) {
						uint64_t v;
						memcpy(&v, payload + i, 8);
						v ^= m64;
						memcpy(payload + i, &v, 8);
					}
					if (i + 4 <= plen) {
						uint32_t v;
						memcpy(&v, payload + i, 4);
						v ^= m32;
						memcpy(payload + i, &v, 4);
						i += 4;
					}
					for (; i < plen; i++) payload[i] ^= mask[i & 3];
				} else {
					hw_ws_mask(payload, plen, mask, 0);
				}
				handle_message(c, payload, plen);
				if (c->closing) return 0;
				hw_buf_consume(&c->rbuf, hlen + plen);
				// Whole frames already in rbuf are handled even with reads stopped, as the general path
				// does: resuming reads only processes after a recv, so frames left here waited for the
				// client to send more, and a client waiting on the CONTINUE they earn never would.
				if (c->move_to) {
					stream_batch_flush(c->w);
					return 0;
				}
				continue;
			}
		}
		hw_ws_frame f;
		int r = hw_ws_parse_header(rp, avail, &f);
		if (r == HW_ERR_AGAIN) return 0;
		if (r < 0 || !f.masked) {
			ws_fail(c, 1002);
			return 0;
		}
		if (f.payload_len > cfg->max_message_size) {
			ws_fail(c, 1009);
			return 0;
		}
		size_t total = f.header_len + (size_t)f.payload_len;
		if (avail < total && !c->app_ws && !c->knet_raw_mode && f.opcode == HW_WS_BINARY && f.fin && !c->frag_active &&
		    f.payload_len >= CONN_PT_STREAM_MIN && avail >= f.header_len + HW_WISP_HEADER_LEN &&
		    (!c->is_v2 || c->handshake_done)) {
			uint8_t wh[HW_WISP_HEADER_LEN];
			memcpy(wh, c->rbuf.data + c->rbuf.off + f.header_len, sizeof(wh));
			hw_ws_mask(wh, sizeof(wh), f.mask, 0);
			if (wh[0] == HW_WISP_DATA) {
				uint32_t psid = hw_le32(wh + 1);
				hw_stream *ps = conn_find_stream(c, psid);
				// Never split a UDP datagram across pass-through chunks (UDP is datagram-framed).
				if (!ps || ps->type != HW_STREAM_UDP) {
					c->pt_stream = psid;
					c->pt_left = (size_t)f.payload_len - HW_WISP_HEADER_LEN;
					memcpy(c->pt_mask, f.mask, sizeof(c->pt_mask));
					c->pt_off = HW_WISP_HEADER_LEN & 3;
					c->pkt_avg = c->pkt_avg ? (c->pkt_avg * 7 + c->pt_left) / 8 : c->pt_left;
					if (ps) ps->pkt_avg = ps->pkt_avg ? (ps->pkt_avg * 7 + c->pt_left) / 8 : c->pt_left;
					hw_buf_consume(&c->rbuf, f.header_len + HW_WISP_HEADER_LEN);
					continue;
				}
			}
		}
		if (avail < total) {
			stream_batch_flush(c->w);
			if (c->closing) return 0;
			if (hw_buf_reserve(&c->rbuf, total - avail) != 0) conn_close(c);
			return 0;
		}
		uint8_t *payload = c->rbuf.data + c->rbuf.off + f.header_len;
		size_t len = (size_t)f.payload_len;
		hw_ws_mask(payload, len, f.mask, 0);

		switch (f.opcode) {
		case HW_WS_BINARY:
			if (c->frag_active) {
				ws_fail(c, 1002);
				return 0;
			}
			if (f.fin) {
				handle_message(c, payload, len);
			} else {
				c->frag_active = 1;
				c->frag_count = 0;
				if (hw_buf_append(&c->frag, payload, len) != 0) conn_close(c);
			}
			break;
		case HW_WS_CONTINUATION:
			if (!c->frag_active) {
				ws_fail(c, 1002);
				return 0;
			}
			if (++c->frag_count > 128) {
				ws_fail(c, 1009);
				return 0;
			}
			if (hw_buf_avail(&c->frag) + len > cfg->max_message_size) {
				ws_fail(c, 1009);
				return 0;
			}
			if (hw_buf_append(&c->frag, payload, len) != 0) {
				conn_close(c);
				return 0;
			}
			if (f.fin) {
				c->frag_active = 0;
				c->frag_count = 0;
				handle_message(c, hw_buf_head(&c->frag), hw_buf_avail(&c->frag));
				stream_batch_flush(c->w); // the payload lives in frag, which is about to be reused
				hw_buf_clear(&c->frag);
			}
			break;
		case HW_WS_PING:
			send_control(c, HW_WS_PONG, payload, len);
			break;
		case HW_WS_PONG:
			if (c->app_ws && !c->app_ws->nextjs) {
				c->active_ms = hw_loop_now_us(c->w->loop) / 1000;
				hw_app_ws_frame af = {
				    .opcode = HW_APP_WS_PONG,
				    .data = payload,
				    .len = len,
				};
				(void)hw_app_registry_dispatch_ws(c->app_ws->reg, &c->app_ws->conn, &af);
			}
			break;
		case HW_WS_CLOSE: {
			uint16_t code = 1000;
			if (len == 1) {
				ws_fail(c, 1002);
				return 0;
			}
			if (len >= 2) {
				code = (uint16_t)(payload[0] << 8 | payload[1]);
				int valid = (code >= 1000 && code <= 1003) || (code >= 1007 && code <= 1011) ||
				            (code >= 3000 && code <= 4999);
				if (!valid) {
					ws_fail(c, 1002);
					return 0;
				}
			}
			ws_fail(c, code);
			return 0;
		}
		case HW_WS_TEXT:
			if (c->app_ws) {
				if (c->frag_active) {
					ws_fail(c, 1002);
					return 0;
				}
				if (f.fin) {
					c->app_ws->frag_is_text = 1;
					handle_message(c, payload, len);
				} else {
					c->frag_active = 1;
					c->frag_count = 0;
					c->app_ws->frag_is_text = 1;
					if (hw_buf_append(&c->frag, payload, len) != 0) conn_close(c);
				}
				break;
			}
			ws_fail(c, 1003);
			return 0;
		default:
			ws_fail(c, 1002);
			return 0;
		}
		if (c->closing) return 0;
		hw_buf_consume(&c->rbuf, total);
		if (c->move_to) return 0; // the rest is read on the worker it goes to
	}
	return 0;
}

// DATA payloads are handed to their streams as pointers into rbuf (stream_on_data batches them),
// so the batch is flushed before rbuf can be compacted or grown, and before returning.
static int ws_process(hw_conn *c) {
	int r = ws_frames(c);
	stream_batch_flush(c->w);
	return r;
}

static void conn_process(hw_conn *c) {
	for (;;) {
		if (c->closing) return;
		if (c->state == CONN_HTTP) {
			if (!http_process(c)) return;
		} else if (c->state == CONN_WS) {
			if (!ws_process(c)) return;
		} else {
			return; // CONN_HTTP_REPLY: whatever else the client sends is ignored
		}
	}
}

// rd_backlog is set while a read event ends at its budget with the client's bytes still coming
// (its last recv filled the room) and its packets are under CONN_PT_MIN, and cleared by one that
// drains the socket or stops reading (stream_read_budget says why).
static void conn_read(hw_conn *c, unsigned events) {
	size_t total = 0;
	c->rd_backlog = 0;
	while (!c->closing && !conn_reads_stopped(c) && total < CONN_MAX_READ_PER_EVENT) {
		int head = c->state == CONN_HTTP; // a head is small: no room for frames until it is in
		size_t reserve = head ? ((c->head_scanned > 0 || hw_buf_avail(&c->rbuf) >= CONN_HEAD_CHUNK) ? (64u * 1024u)
		                                                                                            : CONN_HEAD_CHUNK)
		                      : ((c->tls && c->read_chunk < 65536u) ? 65536u : c->read_chunk);
		if (hw_buf_reserve(&c->rbuf, reserve) != 0) {
			conn_close(c);
			return;
		}
		size_t room = hw_buf_room(&c->rbuf);
		ssize_t n = c->tls ? hw_tls_tcp_read(c->tls, hw_buf_tail(&c->rbuf), room)
		                   : hw_sys_recv(c->fd, hw_buf_tail(&c->rbuf), room, MSG_DONTWAIT);
		if (n == 0) {
			conn_close(c);
			return;
		}
		if (n < 0) {
			if (errno == EINTR) continue;
			if (errno != EAGAIN && errno != EWOULDBLOCK) {
				HW_DEBUG("conn", "%s: recv: %s", c->peer, strerror(errno));
				conn_close(c);
				return;
			}
			if (hw_buf_avail(&c->rbuf) == 0) hw_buf_shrink(&c->rbuf, 0);
			c->rd_backlog = 0;
			return;
		}
		hw_buf_commit(&c->rbuf, (size_t)n);
		total += (size_t)n;
		c->heard = 1;
		conn_process(c);
		if (c->closing) return;
		if (c->state == CONN_RPROXY) {
			if ((size_t)n == room || (c->tls && hw_tls_tcp_has_pending(c->tls))) c->rproxy_rd_truncated = 1;
			return;
		}
		if (c->move_to) {
			conn_rehome(c);
			return;
		}
		if (c->tls && hw_tls_tcp_has_pending(c->tls)) continue;
		if (c->tls)
			continue; // SSL_read returns at most one TLS record (~16 KiB) < room; drain until EAGAIN for EPOLLET
		if (head && (size_t)n == room) continue; // more of the head, or frames behind it
		if ((size_t)n == room) {
			// The client is sending faster than one read takes: offer more room next time, so a
			// burst of frames arrives in one recv and leaves in one write per stream.
			size_t limit = 2 * c->pkt_avg;
			if (limit < CONN_READ_CHUNK_BASE) limit = CONN_READ_CHUNK_BASE;
			if (limit > CONN_READ_CHUNK_MAX) limit = CONN_READ_CHUNK_MAX;
			if (c->read_chunk < limit) c->read_chunk *= 2;
			c->rd_backlog = c->pkt_avg < CONN_PT_MIN; // see stream_read_budget
			continue;
		}
		if (!head && (size_t)n < c->read_chunk / 4 && c->read_chunk > CONN_READ_CHUNK_INIT) {
			c->read_chunk /= 2;
		}
		if (hw_loop_has_edge() && (events & HW_EV_RDHUP)) continue;
		if (hw_buf_avail(&c->rbuf) == 0) hw_buf_shrink(&c->rbuf, 0);
		c->rd_backlog = 0;
		return; // drained
	}
	if (conn_reads_stopped(c)) {
		c->rd_backlog = 0; // nothing is read meanwhile: no one to yield to
	} else if (!c->closing && hw_loop_has_edge()) {
		// Stopped at CONN_MAX_READ_PER_EVENT without draining: schedule next iteration without epoll_ctl.
		hw_loop_defer_fd(c->w->loop, c->fd, HW_EV_READ);
	}
}

static void conn_io_cb(hw_loop *loop, int fd, unsigned events, void *ud) {
	hw_conn *c = ud;
	if (c->closing) return;
	if (c->state == CONN_RPROXY && c->rproxy) {
		hw_rproxy_on_client_event(c->rproxy, events);
		return;
	}
	int hs_just_done = 0;
	if (c->tls && !hw_tls_tcp_is_handshake_done(c->tls)) {
		int hs = hw_tls_tcp_handshake(c->tls);
		if (hs < 0) {
			conn_close(c);
			return;
		}
		if (hs == 0) {
			arm_write(c, hw_tls_tcp_want_write(c->tls));
			return;
		}
		arm_write(c, 0);
		hs_just_done = 1;
	}
	if (((events & HW_EV_WRITE) || (c->tls && (events & HW_EV_READ) && hw_tls_tcp_write_want_read(c->tls))) &&
	    (c->write_armed || hw_buf_avail(&c->wbuf) > 0 || hw_buf_avail(&c->pri) > 0 || c->mark_count > 0 ||
	     (c->file_fd >= 0 && c->file_rem > 0))) {
		conn_flush(c);
	}
	if (c->closing) return;
	int tls_rww = c->tls && (events & HW_EV_WRITE) && hw_tls_tcp_read_want_write(c->tls);
	if (!hs_just_done && !tls_rww && !(events & (HW_EV_READ | HW_EV_HUP | HW_EV_ERROR))) return;
	if (!conn_reads_stopped(c)) {
		conn_read(c, events);
	} else {
		if (events & HW_EV_READ) c->read_edge_missed = 1;
		if (events & (HW_EV_HUP | HW_EV_ERROR)) {
			// The client's socket is dead while its reads are paused. Nothing can clear that
			// level-triggered condition but closing, and there is no one left to relay for.
			HW_DEBUG("conn", "%s: hung up while paused", c->peer);
			conn_close(c);
		} else if (conn_sse_is_active(c)) {
			if (events & HW_EV_RDHUP) {
				HW_DEBUG("conn", "%s: SSE client half-closed", c->peer);
				conn_close(c);
			} else if ((events & HW_EV_READ) && !c->tls && c->fd >= 0) {
				uint8_t b = 0;
				ssize_t pn = hw_sys_recv(c->fd, &b, 1, MSG_PEEK | MSG_DONTWAIT);
				if (pn == 0 || (pn < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
					HW_DEBUG("conn", "%s: SSE client disconnected", c->peer);
					conn_close(c);
				}
			}
		}
	}
}

// ---------------------------------------------------------------------------------- WebTransport
//
// A session is a connection without a socket: wt_listener.c hands over each Wisp packet whole
// (conn_wt_packet, the WebTransport ws_process), and what the connection sends goes to the
// session (the c->wt branches of conn_send_packet, conn_send_data and conn_flush). Everything
// between, from handle_message on, is the WebSocket path's.

hw_conn *conn_wt_new(hw_worker *w, wt_session *s, const struct sockaddr *peer) {
	hw_conn *c = conn_alloc();
	if (!c) return NULL;
	c->w = w;
	c->wt = s;
	c->fd = -1;
	c->file_fd = -1;
	c->file_cache_slot = -1;
	c->state = CONN_HTTP;
	c->egress_src = conn_pick_egress_src(w->server);
	c->stream_cap = w->server->cfg.max_streams_per_conn;
	c->read_chunk =
	    CONN_READ_CHUNK_INIT; // starts compact for small/churn traffic; doubles on full reads in conn_read()
	hw_buf_init(&c->rbuf);
	hw_buf_init(&c->wbuf);
	hw_buf_init(&c->frag);
	hw_buf_init(&c->pri);
	hw_map_init(&c->streams);
	hw_smap_init(&c->sigdets);
	memcpy(&c->peer_addr, peer, peer->sa_family == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6));
	c->is_cf = hw_cf_is_cloudflare_ip((const struct sockaddr *)&c->peer_addr) ? 1 : 0;
	hw_addr_str(peer, c->peer, sizeof(c->peer));
	// The UDP peer is the client: there is no proxy in front of this listener, and no header of
	// the CONNECT is ever taken for an address.
	hw_addr_ip_str(peer, c->ip, sizeof(c->ip));
	// Until the opening is over, as on a WebSocket: a v2 client that never sends its INFO goes.
	c->handshake_timer = hw_loop_add_timer(w->loop, (uint64_t)w->server->cfg.handshake_timeout_ms, 0,
	                                       handshake_timeout_cb, c);
	c->lnext = w->conns;
	if (w->conns) w->conns->lprev = c;
	w->conns = c;
	atomic_fetch_add(&w->placement, HW_WORKER_LOAD_ONE);
	atomic_fetch_add_explicit(&w->server->connections_total, 1, memory_order_relaxed);
	atomic_fetch_add_explicit(&w->server->connections_active, 1, memory_order_relaxed);
	return c;
}

int conn_wt_admit(hw_conn *c, const char *origin, const char *protocols) {
	const hw_server_config *cfg = &c->w->server->cfg;
	hw_server *srv = c->w->server;
	if (!origin_allowed(c->w->policy, origin)) return 403;
	switch (conn_admit(c)) {
	case ADMIT_OK:
		break;
	case ADMIT_RATE:
	case ADMIT_PER_IP:
		return 429;
	case ADMIT_REPUTATION:
		return 403;
	case ADMIT_CAPACITY:
		return 503;
	}
	// The WebSocket rule: offering any protocol at all is the v2 opt-in.
	int v2 = cfg->enable_v2 && protocols != NULL;
	if (cfg->password_required && !v2) return 426;
	c->state = CONN_WS;
	c->is_v2 = v2;
	if (cfg->proxy_client_key) {
		hw_warp_client_key(srv->client_key_secret, srv->client_key_secret_len, c->ip, c->client_key);
	}
	HW_DEBUG("conn", "%s: webtransport %s", c->peer, v2 ? "wisp-v2" : "wisp-v1");
	return 200;
}

void conn_wt_open(hw_conn *c) {
	if (c->closing) return;
	if (!c->is_v2) {
		handshake_done(c);
		return;
	}
	send_server_info(c);
	if (c->closing || !wt_conn_server_stream(c->wt)) return;
	// The server opened lane 0, so nothing of the client's can have come first: its first packet
	// must be its INFO (conn_wt_packet), and hw_wt delivers nothing else until the handshake is
	// done. So the stream-0 CONTINUE can go now, with the INFO, a round trip before the client's,
	// unless a password has to be checked before the client may go on.
	c->wt_info_first = 1;
	if (!c->w->server->cfg.password_required) {
		c->continue_sent = 1;
		conn_send_continue(c, 0, c->w->server->window);
	}
}

void conn_wt_packet(hw_conn *c, const uint8_t *data, size_t len, int lane) {
	if (c->closing) return;
	c->heard = 1;
	if (lane >= 0) {
		c->rx_lane = lane;
		if (c->wt_info_first) {
			c->wt_info_first = 0;
			hw_wisp_packet p;
			if (hw_wisp_parse(data, len, &p) != 0 || p.type != HW_WISP_INFO || p.stream_id != 0) {
				HW_DEBUG("conn", "%s: the client's first packet is not its INFO", c->peer);
				conn_send_close(c, 0, HW_CLOSE_INCOMPATIBLE);
				conn_flush(c);
				conn_close(c);
				return;
			}
		}
	} else {
		// A datagram may be lost or overtake the stream, so only what tolerates that is taken
		// from one: DATA for a UDP stream. A CLOSE or a CONNECT there would be a race.
		hw_wisp_packet p;
		hw_stream *s = NULL;
		if (c->handshake_done && hw_wisp_parse(data, len, &p) == 0 && p.type == HW_WISP_DATA) {
			s = conn_find_stream(c, p.stream_id);
		}
		if (!s || s->type != HW_STREAM_UDP) {
			atomic_fetch_add_explicit(&c->w->server->wt_dropped, 1, memory_order_relaxed);
			return;
		}
	}
	handle_message(c, data, len);
	// The packet's bytes are the session's and only valid now: what was batched goes out first.
	stream_batch_flush(c->w);
}

void conn_wt_progress(hw_conn *c) {
	if (!c->closing) conn_backpressure(c);
}
