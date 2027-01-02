/*
 * One relayed stream: resolve, apply the per-destination policy, connect (directly or through the
 * upstream proxy, trying each resolved address in turn), then shovel bytes both ways. Toward the
 * remote, bytes queue in s->out until the socket takes them; toward the client, they go straight
 * into the connection's write queue. Terminal (Twisp) streams arrive here already "connected" with
 * a PTY master as the fd and are relayed the same way.
 *
 * Re-entrancy rule: stream_close() frees the stream, and anything that writes to the client may
 * close the connection, which frees every stream. Callers read `hw_conn *c = s->conn` first and
 * test c->closing afterwards instead of touching s again. c->closing says nothing about a stream
 * that was closed alone: a function that can do that (stream_flush, stream_connected,
 * signature_record) reports it in its result, and its caller tests the result, never s->state.
 */
#include "holywisp/hosts.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"
#include "holywisp/thttp.h"
#include "holywisp/warp.h"
#include "holywisp/wisp.h"

#include "internal.h"
#include "runtime_ctrl.h"
#include "site.h"
#include "stomp_edge.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>

#ifndef STREAM_MAX_READS_PER_EVENT
#define STREAM_MAX_READS_PER_EVENT 4
#define STREAM_OUT_KEEP            0 // drained s->out returns to buf.c's thread-local slab (0 B idle, 0 mallocs on reuse)
#endif
#define STREAM_UDP_SLOTS    32 // datagrams one UDP stream read takes (stream_read_udp)
#define STREAM_UDP_HEADROOM 16 // room before each slot for WS+Wisp header (zero-copy sendmsg)
// TCP keepalive toward a remote: the first probe after this long idle, then one per interval, and
// the remote is given up on (ETIMEDOUT, CLOSE 0x47) after `count` go unanswered. A stream gets it
// from the worker's sweep, one to two sweeps after it opened (stream_keepalive_sweep).
#define STREAM_KEEPALIVE_IDLE_S     60
#define STREAM_KEEPALIVE_INTERVAL_S 15
#define STREAM_KEEPALIVE_COUNT      4

static void stream_io_cb(hw_loop *loop, int fd, unsigned events, void *ud);
static void stream_connect_next(hw_stream *s, int last_errno);
static int stream_flush(hw_stream *s);
static void begin_dial(hw_stream *s);

static uint8_t map_errno(int err) {
	switch (err) {
	case ECONNREFUSED:
		return HW_CLOSE_REFUSED;
	case ETIMEDOUT:
		return HW_CLOSE_NO_RESPONSE;
	case ENETUNREACH:
	case EHOSTUNREACH:
	case EADDRNOTAVAIL:
	case EAFNOSUPPORT:
		return HW_CLOSE_UNREACHABLE;
	default:
		return HW_CLOSE_NETWORK_ERROR;
	}
}

// The same for a stream that is open: a remote that stops answering now (retransmissions or
// keepalive probes unanswered) timed out a transfer, the spec's 0x47. 0x43 is a stream that never
// opened, and a client that shows reasons would blame the dial.
static uint8_t open_errno(int err) {
	return err == ETIMEDOUT ? HW_CLOSE_TRANSFER_TIMEOUT : map_errno(err);
}

static int stream_uses_proxy(const hw_stream *s) {
	return s->via_proxy;
}

// Whether a TCP stream with these addresses goes through the proxy: always, unless proxy-only-to
// names the addresses that do. One match is enough; addrs[0] is then made that address, which is
// the one the destination limits are counted against (and a literal one is what the proxy gets).
static int stream_route_proxy(hw_stream *s) {
	const hw_server *srv = s->conn->w->server;
	if (srv->proxy.kind == PROXY_NONE || s->type != HW_STREAM_TCP) return 0;
	const hw_server_config *cfg = &srv->cfg;
	if (cfg->proxy_only_to_count == 0 && cfg->proxy_hosts.count == 0) return 1;
	hw_stream_dial *d = s->dial;
	if (cfg->proxy_hosts.count > 0 && d && hw_hostlist_allows(&cfg->proxy_hosts, d->host, strlen(d->host))) {
		return 1;
	}
	if (cfg->proxy_only_to_count > 0) {
		for (int i = 0; i < d->naddrs; i++) {
			if (!hw_cidr_any_contains(cfg->proxy_only_to, cfg->proxy_only_to_count,
			                          (const struct sockaddr *)&d->addrs[i])) {
				continue;
			}
			if (i > 0) {
				memcpy(&d->addrs[0], &d->addrs[i], d->addr_lens[i]);
				d->addr_lens[0] = d->addr_lens[i];
			}
			return 1;
		}
	}
	return 0;
}

// Lazily apply TCP_NODELAY on the 2nd send(): Nagle never delays the 1st write on a fresh socket
// (packets_out == 0), so 1-write churn streams pay zero setsockopt(TCP_NODELAY) syscalls.
static inline void stream_ensure_nodelay(hw_stream *s) {
	if (!s->wrote_once) {
		s->wrote_once = 1;
		return;
	}
	if (!s->nodelay_set) {
		s->nodelay_set = 1;
		if (s->conn->w->server->cfg.tcp_nodelay) {
			int one = 1;
			setsockopt(s->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
		}
	}
}

// A terminal stream's fd is a PTY master, not a socket, so it takes read()/write(), not
// recv()/send(). Both ends are non-blocking, so the EAGAIN handling is identical.
static ssize_t stream_send(hw_stream *s, const void *buf, size_t len) {
	if (s->type == HW_STREAM_TERM) return write(s->fd, buf, len);
	if (s->type == HW_STREAM_TCP) stream_ensure_nodelay(s);
	return hw_sys_send(s->fd, buf, len, HW_MSG_NOSIGNAL | MSG_DONTWAIT);
}

static ssize_t stream_recv(hw_stream *s, void *buf, size_t len) {
	if (s->type == HW_STREAM_TERM) return read(s->fd, buf, len);
	return hw_sys_recv(s->fd, buf, len, MSG_DONTWAIT);
}

static int stream_update_events(hw_stream *s) {
	if (s->edge) {
		if (s->detached) {
			if (!s->read_armed) return 0;
			s->detached = 0;
			return hw_loop_add_fd(s->conn->w->loop, s->fd, HW_EV_READ | HW_EV_WRITE | HW_EV_EDGE, stream_io_cb, s);
		}
		return 0;
	}
	unsigned ev = hw_buf_avail(&s->out) > 0 ? HW_EV_WRITE : 0;
	if (s->read_armed) ev |= HW_EV_READ;
	if (s->detached) {
		// The socket hung up while its reads were paused and was taken off the loop
		// (stream_io_cb). It goes back when the stream may read again: that read finds what the
		// remote left, then the end or the error, and closes the stream.
		if (!s->read_armed) return 0;
		s->detached = 0;
		return hw_loop_add_fd(s->conn->w->loop, s->fd, ev, stream_io_cb, s);
	}
	return hw_loop_mod_fd(s->conn->w->loop, s->fd, ev);
}

// ---------------------------------------------------------------------------------- lifecycle

// udp-recv-buffer: a UDP stream's socket gets a receive buffer that holds what its remote answers
// at once. The kernel's default (208 KiB on a stock Linux, which it counts in datagrams' true size:
// about 80 of 1200 bytes on loopback) dropped half of a window of 256 datagrams that came back in
// a burst, all of it here, after the remote. The memory is the kernel's, taken only while
// datagrams wait to be read, but up to the buffer can wait on every stream: one connection's UDP
// streams together ask for at most udp-recv-buffer-per-conn, with process-wide and per-IP budgets
// reserved once on creation and returned on close. Past any cap, a stream keeps the kernel's
// default. The same buffer is asked for every address a stream tries, counted once.
static void stream_udp_buffer(hw_stream *s) {
	hw_conn *c = s->conn;
	hw_server *srv = c->w->server;
	const hw_server_config *cfg = &srv->cfg;
	if (!s->rcvbuf) {
		size_t ask = cfg->udp_recv_buffer;
		if (ask == 0 || c->udp_rcvbuf + ask > cfg->udp_recv_buffer_per_conn) return;
		// Acquiring the shared budget costs one lock per stream, never per packet. Failure to
		// reserve (including an allocation failure) just leaves the socket at its default size.
		if (srv->udp_buffer_budget && hw_budget_take(srv->udp_buffer_budget, c->ip, ask) != 1) return;
		s->rcvbuf = ask;
		c->udp_rcvbuf += ask;
	}
	hw_sys_recv_buffer(s->fd, (int)s->rcvbuf); // the key's range keeps it an int
}

// A TCP connect in progress holds one of the server's in-flight slots and one of its client
// address's. Both are held from the dial until the connect resolves (success, failure, timeout).
// Returns 0 with both held, or the reason there is none: 1 the server-wide cap, 2 this client's.
static int syn_acquire(hw_stream *s) {
	hw_conn *c = s->conn;
	hw_server *srv = c->w->server;
	if (s->syn_held) return 0;
	int mine = hw_gauge_acquire(srv->syns_per_ip, c->ip);
	if (mine == 0) return 2;
	if (!hw_semaphore_try(&srv->in_flight_syns)) {
		if (mine == 1) hw_gauge_release(srv->syns_per_ip, c->ip);
		return 1;
	}
	s->syn_held = 1;
	s->syn_ip_held = mine == 1;
	return 0;
}

static void syn_release(hw_stream *s) {
	hw_server *srv = s->conn->w->server;
	if (!s->syn_held) return;
	hw_semaphore_release(&srv->in_flight_syns);
	if (s->syn_ip_held) hw_gauge_release(srv->syns_per_ip, s->conn->ip);
	s->syn_held = 0;
	s->syn_ip_held = 0;
}

static hw_stream *stream_alloc(hw_worker *w) {
	if (!w->stream_slab) {
		w->stream_slab = calloc(HW_STREAM_SLAB_LEN, sizeof(hw_stream));
		if (w->stream_slab) w->stream_slab_free = ~UINT64_C(0);
	}
	if (w->stream_slab && w->stream_slab_free) {
		int idx = __builtin_ctzll(w->stream_slab_free);
		w->stream_slab_free &= w->stream_slab_free - 1;
		hw_stream *s = &w->stream_slab[idx];
		memset(s, 0, sizeof(*s));
		return s;
	}
	hw_stream *s = w->stream_pool;
	if (s) {
		w->stream_pool = s->ka_next;
		w->stream_pool_n--;
		memset(s, 0, sizeof(*s));
		return s;
	}
	return calloc(1, sizeof(*s));
}

static void stream_recycle(hw_worker *w, hw_stream *s) {
	hw_buf_free(&s->out); // returns backing block to buf.c's thread-local slab (0 B pinned on idle pool)
	if (w->stream_slab && s >= w->stream_slab && s < w->stream_slab + HW_STREAM_SLAB_LEN) {
		size_t idx = (size_t)(s - w->stream_slab);
		w->stream_slab_free |= UINT64_C(1) << idx;
		return;
	}
	if (w->stream_pool_n < HW_STREAM_POOL_MAX) {
		s->ka_next = w->stream_pool;
		w->stream_pool = s;
		w->stream_pool_n++;
		return;
	}
	free(s);
}

static hw_stream_dial *dial_alloc(hw_worker *w) {
	hw_stream_dial *d = w->dial_pool;
	if (d) {
		w->dial_pool = d->pool_next;
		w->dial_pool_n--;
		d->pool_next = NULL;
		d->naddrs = 0;
		d->addr_idx = 0;
		d->dest[0] = '\0';
		d->host[0] = '\0';
		d->thttp_ip[0] = '\0';
		d->literal_host = 0;
		d->proxy_phase = PROXY_PHASE_GREETING;
		hw_buf_init(&d->pin);
		return d;
	}
	return calloc(1, sizeof(*d));
}

static void dial_recycle(hw_worker *w, hw_stream_dial *d) {
	if (!d) return;
	hw_buf_free(&d->pin);
	if (w->dial_pool_n < HW_DIAL_POOL_MAX) {
		d->pool_next = w->dial_pool;
		w->dial_pool = d;
		w->dial_pool_n++;
		return;
	}
	free(d);
}

void stream_pools_free(hw_worker *w) {
	if (w->stream_slab) {
		for (int i = 0; i < HW_STREAM_SLAB_LEN; i++) hw_buf_free(&w->stream_slab[i].out);
		free(w->stream_slab);
		w->stream_slab = NULL;
		w->stream_slab_free = 0;
	}
	while (w->stream_pool) {
		hw_stream *s = w->stream_pool;
		w->stream_pool = s->ka_next;
		hw_buf_free(&s->out);
		free(s);
	}
	w->stream_pool_n = 0;
	while (w->dial_pool) {
		hw_stream_dial *d = w->dial_pool;
		w->dial_pool = d->pool_next;
		free(d);
	}
	w->dial_pool_n = 0;
	for (int i = 0; i < w->tcp_pool_n; i++) close(w->tcp_pool[i]);
	w->tcp_pool_n = 0;
	for (int i = 0; i < w->tcp_pool_ready_n; i++) close(w->tcp_pool_ready[i]);
	w->tcp_pool_ready_n = 0;
	for (int i = 0; i < w->tcp_pool_wait_n; i++) close(w->tcp_pool_wait[i]);
	w->tcp_pool_wait_n = 0;
	for (int i = 0; i < w->tcp_close_n; i++) close(w->tcp_close_batch[i]);
	w->tcp_close_n = 0;
	hw_sys_uring_free(w->uring);
	w->uring = NULL;
}

hw_stream *stream_new(hw_conn *c, uint32_t id, uint8_t type, const char *host, size_t host_len, uint16_t port) {
	hw_stream *s = stream_alloc(c->w);
	if (!s) {
		conn_send_close(c, id, HW_CLOSE_UNKNOWN);
		return NULL;
	}
	hw_stream_dial *d = dial_alloc(c->w);
	if (!d) {
		stream_recycle(c->w, s);
		conn_send_close(c, id, HW_CLOSE_UNKNOWN);
		return NULL;
	}
	s->dial = d;
	s->conn = c;
	s->id = id;
	s->type = type;
	s->fd = -1;
	s->pid = -1;
	s->port = port;
	s->lane = c->rx_lane;
	s->remaining = c->w->server->window;
	// Stream credit counts what a TCP or terminal stream sends the client; UDP is never counted.
	s->credit_limit = c->credit_window && type != HW_STREAM_UDP ? c->credit_window : UINT64_MAX;
	// Upload credit likewise counts what a TCP or terminal stream takes from the client.
	s->up_limit = c->up_window && type != HW_STREAM_UDP ? c->up_window : 0;
	if (host_len >= sizeof(d->host)) host_len = sizeof(d->host) - 1;
	memcpy(d->host, host, host_len);
	d->host[host_len] = '\0';
	if (hw_map_put(&c->streams, id, s) != 0) {
		hw_buf_free(&s->out);
		dial_recycle(c->w, d);
		stream_recycle(c->w, s);
		conn_send_close(c, id, HW_CLOSE_UNKNOWN);
		return NULL;
	}
	c->scache_ptr[id & 63u] = s;
	HW_WSTAT_ADD(c->w->st.streams_opened, 1);
	return s;
}

hw_stream *stream_new_vlan(hw_conn *c, uint32_t id, uint8_t type, int lane) {
	hw_stream *s = stream_alloc(c->w);
	if (!s) return NULL;
	s->conn = c;
	s->id = id;
	s->type = type;
	s->fd = -1;
	s->pid = -1;
	s->lane = lane;
	s->state = STREAM_OPEN;
	s->remaining = c->w->server->window;
	s->credit_limit = c->credit_window && type != HW_STREAM_UDP ? c->credit_window : UINT64_MAX;
	s->up_limit = c->up_window && type != HW_STREAM_UDP ? c->up_window : 0;
	if (hw_map_put(&c->streams, id, s) != 0) {
		stream_recycle(c->w, s);
		return NULL;
	}
	c->scache_ptr[id & 63u] = s;
	HW_WSTAT_ADD(c->w->st.streams_opened, 1);
	return s;
}

// Whether the socket toward the remote may be reset when it is closed, which spares this host a
// connection in TIME_WAIT and a local port for every stream that ends (hw_sys_close_reset). Only
// where a reset cannot cost the remote anything the client sent: the client itself ended the
// stream (its CLOSE, or its connection), the remote has spoken since the client last did, so it
// has read what it was answering, and nothing is waiting here to be written. The kernel adds its
// own condition: every byte written has been acknowledged. Never toward an upstream proxy, which
// may still be holding bytes for the destination. A stream the remote ended, or one the server
// closes for a reason of its own, is closed in the ordinary way.
static int stream_may_reset(const hw_stream *s, int send_close) {
	return !send_close && s->type == HW_STREAM_TCP && !s->is_ws_handoff && s->heard && hw_buf_avail(&s->out) == 0 &&
	       !stream_uses_proxy(s);
}

// Why the stream ended, for /stats: the reason the server sends, before or after the stream opened,
// or the client's own doing (send_close 0: its CLOSE, or its connection ending, which has set
// c->closing before it closes its streams).
static void stream_count_end(const hw_stream *s, int was_open, uint8_t reason, int send_close) {
	hw_worker_stats *ws = &s->conn->w->st;
	_Atomic uint64_t *n;
	if (!send_close) {
		n = s->conn->closing ? &ws->stream_conn_closed[was_open] : &ws->stream_client_closed[was_open];
	} else {
		n = was_open ? &ws->stream_ended[stats_reason(reason)] : &ws->stream_failed[stats_reason(reason)];
	}
	HW_WSTAT_ADD(*n, 1);
}

// ---------------------------------------------------------------------------------- keepalive

// The kernel's own keepalive waits two hours before its first probe, and a remote that vanished
// without a word (a NAT that forgot the flow, a host gone) held an idle stream's slot that long.
// Probes cost an idle stream one packet a minute, and a dead one is closed 0x47 about two minutes
// after it went quiet; the client library's sockets use the same timers. But the four setsockopt
// calls (SO_KEEPALIVE and the three timers, 1.6 us) cost streams that open, echo a byte and close
// 6% of their rate and 8% of their rate per CPU second, and such a stream is over long before a
// probe could be due. So a stream that opens goes on a list of its worker's, and the worker's
// sweep arms the streams of the list before the current one: a stream gets keepalive one to two
// sweeps after it opened (5 to 10 s at the default SWEEP_MS), its first probe is due at most 60 s
// after that, and a stream that closes first only leaves the list. Idle is counted from what the
// remote last sent.

static void keepalive_link(hw_stream *s) {
	hw_worker *w = s->conn->w;
	hw_stream **head = &w->keepalive_new[w->keepalive_cur];
	s->ka_list = (uint8_t)(w->keepalive_cur + 1);
	s->ka_prev = NULL;
	s->ka_next = *head;
	if (*head) (*head)->ka_prev = s;
	*head = s;
}

static void connect_timeout_fire(hw_stream *s);

static void connect_sweep_cb(hw_loop *loop, void *ud) {
	hw_worker *w = ud;
	w->ct_timer = NULL;
	uint64_t now = hw_loop_now_us(loop) / 1000ULL;
	if (now == 0) now = hw_now_ms();
	while (w->ct_head && w->ct_head->ct_deadline_ms <= now) {
		hw_stream *s = w->ct_head;
		w->ct_head = s->ka_next;
		if (w->ct_head) {
			w->ct_head->ka_prev = NULL;
		} else {
			w->ct_tail = NULL;
		}
		s->ka_prev = s->ka_next = NULL;
		s->ka_list = 0;
		connect_timeout_fire(s);
	}
	// A stream that went on to its next address was linked again above, and ct_link armed a timer
	// then. Kept beside the one below, it was a second sweep chain that re-armed itself for as long
	// as the list was not empty, one more per such sweep: timers without end on a busy worker.
	if (w->ct_timer) {
		hw_loop_cancel_timer(loop, w->ct_timer);
		w->ct_timer = NULL;
	}
	if (w->ct_head) {
		uint64_t rem = w->ct_head->ct_deadline_ms > now ? w->ct_head->ct_deadline_ms - now : 1;
		w->ct_timer = hw_loop_add_timer(loop, rem, 0, connect_sweep_cb, w);
	}
}

static void ct_link(hw_stream *s, uint64_t deadline_ms, uint64_t timeout_ms) {
	hw_worker *w = s->conn->w;
	s->ct_deadline_ms = deadline_ms;
	s->ka_list = 3;
	s->ka_prev = w->ct_tail;
	s->ka_next = NULL;
	if (w->ct_tail) {
		w->ct_tail->ka_next = s;
	} else {
		w->ct_head = s;
	}
	w->ct_tail = s;
	if (!w->ct_timer) {
		w->ct_timer = hw_loop_add_timer(w->loop, timeout_ms > 0 ? timeout_ms : 1, 0, connect_sweep_cb, w);
	}
}

static void ct_unlink(hw_stream *s) {
	if (s->ka_list != 3) return;
	hw_worker *w = s->conn->w;
	if (s->ka_prev) {
		s->ka_prev->ka_next = s->ka_next;
	} else {
		w->ct_head = s->ka_next;
	}
	if (s->ka_next) {
		s->ka_next->ka_prev = s->ka_prev;
	} else {
		w->ct_tail = s->ka_prev;
	}
	s->ka_prev = s->ka_next = NULL;
	s->ka_list = 0;
}

static void keepalive_unlink(hw_stream *s) {
	if (!s->ka_list || s->ka_list == 3) return;
	hw_worker *w = s->conn->w;
	if (s->ka_prev) {
		s->ka_prev->ka_next = s->ka_next;
	} else {
		w->keepalive_new[s->ka_list - 1] = s->ka_next;
	}
	if (s->ka_next) s->ka_next->ka_prev = s->ka_prev;
	s->ka_prev = s->ka_next = NULL;
	s->ka_list = 0;
}

void stream_keepalive_sweep(hw_worker *w) {
	int older = !w->keepalive_cur;
	int one = 1;
	hw_stream *next;
	for (hw_stream *s = w->keepalive_new[older]; s; s = next) {
		next = s->ka_next;
		s->ka_prev = s->ka_next = NULL;
		s->ka_list = 0;
		s->poolable = 0;
		setsockopt(s->fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
		hw_sys_keepalive(s->fd, STREAM_KEEPALIVE_IDLE_S, STREAM_KEEPALIVE_INTERVAL_S, STREAM_KEEPALIVE_COUNT);
	}
	w->keepalive_new[older] = NULL;
	w->keepalive_cur = older; // empty now, so it takes the streams that open before the next sweep
}

// ---- HW_STREAM_PAGE_BUNDLE (0x05): STomp 1-RTT server-side page bundler offload ---------------

typedef struct pb_stream_job {
	hw_stream *s;
	hw_loop *loop;
	_Atomic int cancelled;
	_Atomic int refs;
} pb_stream_job;

typedef struct pb_chunk_msg {
	pb_stream_job *job;
	uint8_t *data;
	size_t len;
	int is_final;
	int is_done;
	int rc;
} pb_chunk_msg;

static void pb_job_ref(pb_stream_job *j) {
	atomic_fetch_add_explicit(&j->refs, 1, memory_order_relaxed);
}

static void pb_job_unref(pb_stream_job *j) {
	if (atomic_fetch_sub_explicit(&j->refs, 1, memory_order_acq_rel) == 1) free(j);
}

static void pb_cancel_stream(hw_stream *s) {
	pb_stream_job *j = (pb_stream_job *)s->pb_job;
	if (!j) return;
	atomic_store_explicit(&j->cancelled, 1, memory_order_release);
	j->s = NULL;
	s->pb_job = NULL;
	pb_job_unref(j);
}

static void pb_deliver_cb(hw_loop *loop, void *ud) {
	(void)loop;
	pb_chunk_msg *m = (pb_chunk_msg *)ud;
	pb_stream_job *j = m->job;
	if (!atomic_load_explicit(&j->cancelled, memory_order_acquire) && j->s && j->s->state == STREAM_OPEN) {
		hw_stream *s = j->s;
		if (!m->is_done) {
			if (m->data && m->len > 0) (void)conn_send_data(s->conn, s, m->data, m->len);
			if (m->is_final && s->state == STREAM_OPEN) {
				pb_cancel_stream(s);
				stream_close(s, HW_CLOSE_VOLUNTARY, 1);
			}
		} else if (s->state == STREAM_OPEN) {
			uint8_t reason = m->rc == 0 ? HW_CLOSE_VOLUNTARY : HW_CLOSE_NETWORK_ERROR;
			pb_cancel_stream(s);
			stream_close(s, reason, 1);
		}
	}
	free(m->data);
	free(m);
	pb_job_unref(j);
}

static int pb_emit_cb(void *ud, const uint8_t *chunk, size_t len, int is_final) {
	pb_stream_job *j = (pb_stream_job *)ud;
	if (atomic_load_explicit(&j->cancelled, memory_order_acquire)) return -1;
	pb_chunk_msg *m = calloc(1, sizeof(*m));
	if (!m) return -1;
	if (chunk && len > 0) {
		m->data = malloc(len);
		if (!m->data) {
			free(m);
			return -1;
		}
		memcpy(m->data, chunk, len);
		m->len = len;
	}
	m->job = j;
	m->is_final = is_final;
	pb_job_ref(j);
	if (hw_loop_post(j->loop, pb_deliver_cb, m) != 0) {
		free(m->data);
		free(m);
		pb_job_unref(j);
		return -1;
	}
	return 0;
}

static void pb_done_cb(void *ud, int rc, const char *err) {
	(void)err;
	pb_stream_job *j = (pb_stream_job *)ud;
	pb_chunk_msg *m = calloc(1, sizeof(*m));
	if (m) {
		m->job = j;
		m->is_done = 1;
		m->rc = rc;
		pb_job_ref(j);
		if (hw_loop_post(j->loop, pb_deliver_cb, m) != 0) {
			free(m);
			pb_job_unref(j);
		}
	}
	pb_job_unref(j); // Drop worker thread's ref.
}

static int stream_pb_on_data(hw_stream *s, const uint8_t *data, size_t len) {
	if (s->pb_submitted) return 0;
	if (hw_buf_avail(&s->out) + len > HW_PB_MAX_REQ_BYTES) {
		stream_close(s, HW_CLOSE_THROTTLED, 1);
		return -1;
	}
	if (len > 0) {
		if (hw_buf_append(&s->out, data, len) != 0) {
			stream_close(s, HW_CLOSE_UNKNOWN, 1);
			return -1;
		}
		conn_queue_add(s->conn, len);
	}
	size_t req_len = 0;
	int ready = hw_stomp_edge_req_complete(hw_buf_head(&s->out), hw_buf_avail(&s->out), &req_len);
	if (ready < 0) {
		stream_close(s, HW_CLOSE_INVALID_INFO, 1);
		return -1;
	}
	if (ready == 0) return 0;

	hw_stomp_edge_mgr *mgr = hw_stomp_edge_global();
	if (!hw_stomp_edge_is_loaded(mgr)) {
		stream_close(s, HW_CLOSE_BLOCKED, 1);
		return -1;
	}
	pb_stream_job *j = calloc(1, sizeof(*j));
	if (!j) {
		stream_close(s, HW_CLOSE_UNKNOWN, 1);
		return -1;
	}
	j->s = s;
	j->loop = s->conn->w->loop;
	atomic_init(&j->cancelled, 0);
	atomic_init(&j->refs, 2); // 1 for stream, 1 for stomp_edge worker thread
	s->pb_job = j;
	s->pb_submitted = 1;

	int rc = hw_stomp_edge_submit(mgr, hw_buf_head(&s->out), req_len, s->conn->ip, pb_emit_cb, pb_done_cb, j);
	size_t avail = hw_buf_avail(&s->out);
	hw_buf_consume(&s->out, avail);
	conn_queue_sub(s->conn, avail);
	if (rc != 0) {
		pb_cancel_stream(s);
		pb_job_unref(j); // Drop unsubmitted worker ref
		stream_close(s, HW_CLOSE_THROTTLED, 1);
		return -1;
	}
	return 0;
}

void stream_close(hw_stream *s, uint8_t reason, int send_close) {
	hw_conn *c = s->conn;
	if (s->state == STREAM_CLOSED) return;
	keepalive_unlink(s);
	ct_unlink(s);
	stream_count_end(s, s->state == STREAM_OPEN, reason, send_close);
	s->state = STREAM_CLOSED;
	if (s->connect_timer) {
		hw_loop_cancel_timer(c->w->loop, s->connect_timer);
		s->connect_timer = NULL;
	}
	if (s->resolve) {
		hw_resolve_cancel(s->resolve);
		s->resolve = NULL;
	}
	syn_release(s);
	if (s->type == HW_STREAM_TERM) twisp_kill(s);
	if (s->thttp_req) {
		thttp_cancel(s->thttp_req);
		s->thttp_req = NULL;
	}
	if (s->pb_job) pb_cancel_stream(s);
	if (s->vlan) vlan_stream_gone(s, reason, send_close);
	if (s->fd >= 0) {
		hw_worker *w = c->w;
		int reset = stream_may_reset(s, send_close);
		if (s->poolable && !s->bulk && !s->detached && reset && w->tcp_close_n < HW_TCP_POOL_MAX &&
		    w->tcp_pool_n + w->tcp_pool_ready_n + w->tcp_pool_wait_n + w->tcp_close_n < HW_TCP_POOL_MAX) {
			hw_loop_park_fd(w->loop, s->fd);
			w->tcp_close_batch[w->tcp_close_n++] = s->fd;
		} else {
			hw_loop_forget_fd(c->w->loop, s->fd);
			if (reset) {
				hw_sys_close_reset(s->fd);
			} else {
				close(s->fd);
			}
		}
		s->fd = -1;
	}
	if (s->stomp_gen) {
		hw_stomp_edge_ws_release(s->stomp_gen);
		s->stomp_gen = NULL;
	}
	if (c->scache_ptr[s->id & 63u] == s) c->scache_ptr[s->id & 63u] = NULL;
	hw_map_remove(&c->streams, s->id);
	HW_WSTAT_ADD(c->w->st.streams_closed, 1);
	HW_DEBUG("stream", "%s: stream %u closed: %s", c->peer, s->id, hw_close_reason_str(reason));
	size_t out_avail = hw_buf_avail(&s->out);
	if (out_avail) conn_queue_sub(c, out_avail);
	c->udp_rcvbuf -= s->rcvbuf;
	if (s->rcvbuf && c->w->server->udp_buffer_budget) hw_budget_give(c->w->server->udp_buffer_budget, c->ip, s->rcvbuf);
	if (s->up_held || s->up_epoch) conn_upload_forget(c, s);
	if (s->pipe) conn_pipe_drop(s);
	if (s->batched) { // bytes batched for a stream that is going away are dropped
		uint8_t left = s->batched;
		for (int i = 0; i < c->w->batch_n; i++) {
			if (c->w->batch_of[i] == s) {
				c->w->batch_of[i] = NULL;
				if (--left == 0) break;
			}
		}
		s->batched = 0;
	}
	if (s->dial) {
		dial_recycle(c->w, s->dial);
		s->dial = NULL;
	}
	uint32_t id = s->id;
	int lane = s->lane;
	stream_recycle(c->w, s);
	if (send_close) conn_send_close_lane(c, id, reason, lane);
}

void stream_pause(hw_stream *s) {
	if (s->state != STREAM_OPEN) return;
	if (s->type == HW_STREAM_HTTP) {
		if (s->thttp_req) thttp_set_paused(s->thttp_req, 1);
		return;
	}
	if (s->type == HW_STREAM_PAGE_BUNDLE) return;
	if (!s->read_armed) return;
	s->read_armed = 0;
	if (!s->edge) stream_update_events(s);
}

void stream_resume(hw_stream *s) {
	if (s->vlan) {
		vlan_stream_resume(s); // no socket: what waits for its credit or its connection goes on
		return;
	}
	if (s->parked) return;             // its pipe is full: stream_unpark resumes it
	if (stream_credit_held(s)) return; // its credit is spent: the CREDIT that raises it resumes it
	if (s->state != STREAM_OPEN) return;
	if (s->type == HW_STREAM_HTTP) {
		if (s->thttp_req) thttp_set_paused(s->thttp_req, 0);
		return;
	}
	if (s->type == HW_STREAM_PAGE_BUNDLE) return;
	if (s->read_armed) return;
	s->read_armed = 1;
	if (s->edge && !s->detached) {
		// EPOLLET keeps HW_EV_READ armed while paused; defer a read (with RDHUP so a short read
		// still checks for an EOF edge that arrived while paused) without an epoll_ctl(MOD) syscall.
		hw_loop_defer_fd(s->conn->w->loop, s->fd, HW_EV_READ | HW_EV_RDHUP);
		return;
	}
	stream_update_events(s);
}

void stream_park(hw_stream *s) {
	s->parked = 1;
	if (s->state != STREAM_OPEN || !s->read_armed) return;
	s->read_armed = 0;
	if (!s->edge) stream_update_events(s);
}

void stream_unpark(hw_stream *s) {
	if (!s->parked) return;
	s->parked = 0;
	if (!conn_stream_paused(s->conn, s)) stream_resume(s);
}

// ---------------------------------------------------------------------------------- SYN signature

// A connection keeps a record for the destinations it dialled most recently, and no more than
// this many: the records are 2 KiB each and a client can name a new destination with every
// CONNECT. A flood has to keep returning to its target, so its record is never the oldest.
#define SIGDET_MAX_PER_CONN 32

typedef struct sigdet_oldest {
	const char *key;
	hw_sigdet *d;
} sigdet_oldest;

static int sigdet_oldest_visit(const char *key, void *value, void *ud) {
	sigdet_oldest *o = ud;
	hw_sigdet *d = value;
	if (!o->d || hw_sigdet_last(d) < hw_sigdet_last(o->d)) {
		o->key = key;
		o->d = d;
	}
	return 0;
}

static hw_sigdet *sigdet_for(hw_conn *c, const char *dest) {
	hw_sigdet *d = hw_smap_get(&c->sigdets, dest);
	if (d) return d;
	if (hw_smap_count(&c->sigdets) >= SIGDET_MAX_PER_CONN) {
		// Reuse the record that has gone longest without a sample for the new destination.
		sigdet_oldest o = {0};
		hw_smap_each(&c->sigdets, sigdet_oldest_visit, &o);
		if (!o.d) return NULL;
		hw_smap_remove(&c->sigdets, o.key);
		memset(o.d, 0, sizeof(*o.d));
		if (hw_smap_put(&c->sigdets, dest, o.d) != 0) {
			free(o.d);
			return NULL;
		}
		return o.d;
	}
	d = calloc(1, sizeof(*d));
	if (!d || hw_smap_put(&c->sigdets, dest, d) != 0) {
		free(d);
		return NULL;
	}
	return d;
}

// Record a connect outcome against the SYN-flood signature and act on a match. Returns 1 when the
// match closed the whole connection: `s` is freed then, and the caller returns without reading it.
// The result may not be dropped (the connect timeout did, and read the stream it had lost).
HW_MUST_USE static int signature_record(hw_stream *s, int ok) {
	hw_conn *c = s->conn;
	const hw_flood_config *f = &c->w->server->cfg.flood;
	if (!f->enabled || !f->syn_signature_enabled || s->type != HW_STREAM_TCP) return 0;
	hw_sigdet *d = sigdet_for(c, s->dial->dest);
	if (!d) return 0;
	uint64_t now_ms = hw_loop_now_us(c->w->loop) / 1000ULL;
	if (now_ms == 0) now_ms = hw_now_ms();
	hw_sigdet_record(d, ok, now_ms, (uint64_t)f->syn_signature_window_ms);
	if (!hw_sigdet_match(d, f->syn_signature_min_samples, f->syn_signature_failed_ratio)) return 0;
	HW_WARN_LIMITED("flood", "%s: SYN-flood signature matched for %s; closing", c->ip, s->dial->dest);
	HW_STAT_INC(c->w->server, syn_signatures);
	conn_rep_source(c, HW_REP_SYN_SIGNATURE);
	conn_rep_dest(c, s->dial->dest, HW_REP_SYN_SIGNATURE);
	conn_close(c);
	return 1;
}

// ---------------------------------------------------------------------------------- timing
//
// Each stream is timed through its steps for /stats, with one clock reading per step and none per
// packet but a flag test: s->t_us is when the step being timed began. Resolving runs from the
// lookup to its answer; connecting from the first dial to open (the addresses that failed and the
// proxy's handshake included); the first remote byte from open or, when the client's first DATA
// comes later, from that DATA, so that a remote that only answers is not charged for the client's
// silence. A terminal is not timed.

static void stream_time_data(hw_stream *s) {
	s->timed |= STREAM_TIMED_DATA;
	if (s->state == STREAM_OPEN && !(s->timed & STREAM_TIMED_FIRST)) s->t_us = hw_loop_now_us(s->conn->w->loop);
}

void stream_time_first(hw_stream *s) {
	if (s->timed & STREAM_TIMED_FIRST) return;
	s->timed |= STREAM_TIMED_FIRST;
	hw_worker_stats *ws = &s->conn->w->st;
	uint64_t now = hw_loop_now_us(s->conn->w->loop);
	uint64_t took = now >= s->t_us ? now - s->t_us : 0;
	int slot = s->warp_slot - 1;
	if (s->type == HW_STREAM_UDP) {
		stats_hist_add_fast(&ws->udp_first, took);
		if (slot >= 0) stats_hist_add_fast(&ws->tun[slot].udp_first, took);
	} else {
		stats_hist_add_fast(s->via_proxy ? &ws->proxied_first : &ws->tcp_first, took);
		if (slot >= 0) stats_hist_add_fast(&ws->tun[slot].tcp_first, took);
	}
}

// The stream is open: how long its connect took, and from now on the wait for the first byte.
static void stream_time_open(hw_stream *s) {
	if (s->type == HW_STREAM_TERM) {
		s->timed |= STREAM_TIMED_FIRST;
		return;
	}
	uint64_t now = hw_loop_now_us(s->conn->w->loop);
	if (s->type == HW_STREAM_TCP) {
		hw_worker_stats *ws = &s->conn->w->st;
		uint64_t took = now >= s->t_us ? now - s->t_us : 0;
		stats_hist_add_fast(s->via_proxy ? &ws->proxied_connect : &ws->tcp_connect, took);
		if (s->warp_slot) stats_hist_add_fast(&ws->tun[s->warp_slot - 1].tcp_connect, took);
	}
	s->t_us = now;
}

// A TCP connect toward one address failed (refused, unreachable, timed out): held against the
// tunnel its socket was marked for, if any.
static void stream_dial_failed(const hw_stream *s) {
	if (s->type == HW_STREAM_TCP && s->warp_slot) {
		HW_WSTAT_ADD(s->conn->w->st.tun[s->warp_slot - 1].tcp_connect_failed, 1);
	}
}

// ---------------------------------------------------------------------------------- connecting

void stream_adopt(hw_stream *s, int fd) {
	hw_conn *c = s->conn;
	s->fd = fd;
	if (hw_loop_add_fd(c->w->loop, fd, 0, stream_io_cb, s) != 0) {
		stream_close(s, HW_CLOSE_NETWORK_ERROR, 1);
		return;
	}
	(void)stream_connected(s);
}

// The largest DATA payload a client may send, which a window is counted in (server_ingress_window).
static size_t stream_max_payload(const hw_server_config *cfg) {
	return cfg->max_message_size > HW_WISP_HEADER_LEN ? cfg->max_message_size - HW_WISP_HEADER_LEN : 1;
}

int stream_connected(hw_stream *s) {
	hw_conn *c = s->conn;
	syn_release(s);
	ct_unlink(s);
	if (s->connect_timer) {
		hw_loop_cancel_timer(c->w->loop, s->connect_timer);
		s->connect_timer = NULL;
	}
	s->state = STREAM_OPEN;
	stream_time_open(s);
	if (s->type == HW_STREAM_TCP && !s->is_ws_handoff) {
		const hw_server_config *cfg = &c->w->server->cfg;
		if (cfg->tcp_quickack || cfg->socket_buffer_size > 0) {
			server_tune_socket(c->w->server, s->fd, 1);
			s->nodelay_set = 1;
		}
		keepalive_link(s); // keepalive comes with the sweep, if the stream lives that long
	}
	s->read_armed = !conn_stream_paused(c, s);
	// With client data already queued, stream_flush below sets the event mask once it knows what
	// is left; setting it here as well would be a second epoll_ctl for every such stream.
	if (hw_buf_avail(&s->out) == 0 && stream_update_events(s) != 0) {
		stream_close(s, HW_CLOSE_NETWORK_ERROR, 1);
		return -1;
	}
	conn_rep_source(c, HW_REP_SUCCESSFUL_STREAM);
	HW_DEBUG("stream", "%s: stream %u open to %s:%u", c->peer, s->id, s->dial ? s->dial->host : "", s->port);
	// Dial and proxy-handshake state is no longer needed once the stream is open.
	if (s->dial) {
		dial_recycle(c->w, s->dial);
		s->dial = NULL;
	}
	// The spec's confirmation is for a connected TCP socket, as wispurr sends it. A UDP stream has
	// no connection to confirm and no CONTINUE window, and a client is not waiting for one.
	if (c->stream_confirm && s->type == HW_STREAM_TCP) {
		// A client sets its credit to this value, so what it sent after the packets counted here
		// and before it reads this is spent twice on its side and once on ours: it may send up to
		// this many packets past the window stream-queue-max is sized for. No later CONTINUE can
		// find more in flight than that, so the stream's queue has room for them, for its life.
		if (!s->up_limit) s->out_slack = (size_t)s->remaining * stream_max_payload(&c->w->server->cfg);
		conn_send_continue(c, s->id, s->remaining);
		if (c->closing) return -1;
	}
	return stream_flush(s); // what the client sent while the dial was in progress
}

// The stream is still waiting for something other than a connect when its time is up: a name
// that has not resolved, or a proxy that has not answered.
static void open_timeout_cb(hw_loop *loop, void *ud) {
	hw_stream *s = ud;
	s->connect_timer = NULL;
	HW_DEBUG("stream", "%s: stream %u to %s:%u: no answer while %s", s->conn->peer, s->id, s->dial ? s->dial->host : "",
	         s->port, s->state == STREAM_RESOLVING ? "resolving" : "asking the proxy");
	stream_close(s, s->state == STREAM_RESOLVING ? HW_CLOSE_UNREACHABLE : HW_CLOSE_NO_RESPONSE, 1);
}

// A TCP connect (direct or to the proxy) completed. Start the proxy handshake or open directly.
// Returns 0 if the stream is still alive and open/handshaking, -1 if it was closed.
static int connect_succeeded(hw_stream *s) {
	hw_conn *c = s->conn;
	if (stream_uses_proxy(s)) {
		s->state = STREAM_PROXY;
		s->read_armed = 1;
		// Only READ during the handshake: any client data already in s->out must wait until the
		// tunnel is up, and arming WRITE here would busy-loop the worker on the writable socket.
		if (hw_loop_mod_fd(c->w->loop, s->fd, HW_EV_READ) != 0) {
			stream_close(s, HW_CLOSE_NETWORK_ERROR, 1);
			return -1;
		}
		// The proxy gets as long to answer as a remote gets to accept: a proxy that takes the
		// connection and then says nothing would otherwise hold the stream for good.
		s->connect_timer = hw_loop_add_timer(c->w->loop, (uint64_t)c->w->server->cfg.connect_timeout_ms, 0,
		                                     open_timeout_cb, s);
		proxy_start(s); // closes the stream itself on a write error
		return -1;
	}
	return stream_connected(s);
}

static void connect_timeout_fire(hw_stream *s) {
	s->connect_timer = NULL;
	stream_dial_failed(s);
	syn_release(s);
	hw_loop_del_fd(s->conn->w->loop, s->fd);
	close(s->fd);
	s->fd = -1;
	if (signature_record(s, 0)) return; // the match closed the connection, and s went with it
	stream_connect_next(s, ETIMEDOUT);
}

static void connect_timeout_cb(hw_loop *loop, void *ud) {
	(void)loop;
	connect_timeout_fire((hw_stream *)ud);
}

// Per-destination policy for the address about to be dialled (s->dest): rate caps and destination
// reputation. Returns 0 to dial it, or the close reason that address is refused with.
//
// A hit here is not held against the client that ran into it. The caps are per destination and
// shared by every client, so the one that finds a window full is as likely to be a bystander as
// the cause, and a client cannot know what the server has learned about a destination. Counting
// these let one client get others closed and banned, and (by scoring the destination for its own
// popularity) get any destination refused for everyone, for hours. The client that floods is
// counted where it can be told apart: by its own connect rate, in handle_connect.
static uint8_t dest_policy(hw_stream *s) {
	hw_conn *c = s->conn;
	hw_server *srv = c->w->server;
	const char *dest = s->dial->dest;
	if (srv->per_dest_sec && !hw_window_allow(srv->per_dest_sec, dest)) {
		HW_STAT_INC(srv, throttled_dest);
		return HW_CLOSE_THROTTLED;
	}
	if (srv->per_dest_min && !hw_window_allow(srv->per_dest_min, dest)) {
		HW_STAT_INC(srv, throttled_dest);
		return HW_CLOSE_THROTTLED;
	}
	if (srv->reputation) {
		int score = hw_reputation_dest_score(srv->reputation, dest);
		if (hw_reputation_tier(srv->reputation, score) == HW_TIER_STRICT) {
			HW_WARN_LIMITED("reputation", "%s: destination %s refused (score %d)", c->ip, dest, score);
			conn_rep_source(c, HW_REP_KNOWN_BAD_DEST); // weighed 0 unless the operator says otherwise
			return HW_CLOSE_BLOCKED;
		}
	}
	return 0;
}

static void stream_dest_set(hw_stream *s, const struct sockaddr *sa) {
	const hw_server *srv = s->conn->w->server;
	if (!srv->per_dest_sec && !srv->per_dest_min && !srv->reputation &&
	    !(srv->cfg.flood.enabled && srv->cfg.flood.syn_signature_enabled)) {
		return;
	}
	char ipbuf[HW_IP_STR_LEN];
	hw_addr_ip_str(sa, ipbuf, sizeof(ipbuf));
	size_t iplen = strlen(ipbuf);
	char *dst = s->dial->dest;
	size_t cap = sizeof(s->dial->dest);
	if (iplen + 7 > cap) {
		snprintf(dst, cap, "%s:%u", ipbuf, s->port);
		return;
	}
	memcpy(dst, ipbuf, iplen);
	dst[iplen++] = ':';
	char num[6];
	int nlen = 0;
	unsigned p = s->port;
	do {
		num[nlen++] = (char)('0' + (p % 10u));
		p /= 10u;
	} while (p != 0);
	while (nlen > 0) dst[iplen++] = num[--nlen];
	dst[iplen] = '\0';
}

// WARP (udp-warp-marks): mark the socket for the tunnel the edge router sends this stream's site
// through (holywisp/warp.h), so a site's UDP and TCP leave from one exit. The key is the site of
// the name, or for an IP literal the address as inet_ntop writes it, which is what the router is
// handed for one; with a client key, "key/site". For UDP, no usable state (no file, a stale one,
// no capability) is UDP as before: unmarked. For TCP (tcp-warp) it follows tcp-warp-fallback, as
// a stream the router could not mark would: the router is the one that keeps the state fresh.
// 0: dial it (marked, or unmarked by the fallback). -1: refuse it.
static int stream_warp_mark(hw_stream *s, const struct sockaddr *sa) {
	if (s->internal_direct) return 0; // internal-route bypasses WARP completely
	hw_worker *w = s->conn->w;
	hw_server *srv = w->server;
	int tcp = s->type == HW_STREAM_TCP;
	// A name kept off WARP goes out unmarked, whatever the state, the capability or the fallback
	// say: the router dials its TCP the same way. An IP literal is never on the list.
	if (!s->dial->literal_host &&
	    hw_hostlist_allows(&w->policy->warp_bypass_hosts, s->dial->host, strlen(s->dial->host))) {
		if (tcp) {
			HW_WSTAT_ADD(w->st.tcp_warp_bypassed, 1);
		} else {
			HW_WSTAT_ADD(w->st.udp_warp_bypassed, 1);
		}
		return 0;
	}
	const hw_warp_state *st = srv->warp_on ? w->warp : NULL;
	if (!st && !tcp) {
		HW_WSTAT_ADD(w->st.udp_warp_direct, 1);
		return 0;
	}
	int v6 = sa->sa_family == AF_INET6;
	const hw_warp_tunnel *t = NULL;
	if (st) {
		char site[256], key[HW_WARP_CLIENT_KEY_LEN + 1 + sizeof(site)];
		if (s->dial->literal_host) {
			const void *a = v6 ? (const void *)&((const struct sockaddr_in6 *)sa)->sin6_addr
			                   : (const void *)&((const struct sockaddr_in *)sa)->sin_addr;
			if (!inet_ntop(sa->sa_family, a, site, sizeof(site))) site[0] = '\0';
		} else if (hw_warp_site_key(s->dial->host, site, sizeof(site)) != 0) {
			site[0] = '\0'; // cannot happen: the host and its site fit in the same 256 bytes
		}
		hw_warp_stream_key(s->conn->client_key, site, key, sizeof(key)); // it fits: the buffer is sized for it
		t = hw_warp_pick(st, v6, key);
	}
	if (t && hw_sys_set_mark(s->fd, t->mark) == 0) {
		if (tcp) {
			HW_WSTAT_ADD(w->st.tcp_warp_marked, 1);
		} else {
			HW_WSTAT_ADD(w->st.udp_warp_marked, 1);
		}
		// Which of udp-warp-marks it is, for the per-tunnel stats: the state holds no other marks
		// (hw_warp_state_restrict).
		for (int i = 0; i < srv->cfg.udp_warp_mark_count && i < HW_WARP_MAX_TUNNELS; i++) {
			if (srv->cfg.udp_warp_marks[i] != t->mark) continue;
			s->warp_slot = (uint8_t)(i + 1);
			HW_WSTAT_ADD(*(tcp ? &w->st.tun[i].tcp_streams : &w->st.tun[i].udp_streams), 1);
			break;
		}
		return 0;
	}
	const char *why = t ? "cannot mark a socket" : st ? "no healthy WARP tunnel" : "no usable WARP state";
	const char *proto = tcp ? "TCP" : "UDP";
	int direct = tcp ? srv->cfg.tcp_warp_fallback_direct : srv->cfg.udp_warp_fallback_direct;
	uint64_t now = hw_loop_now_us(w->loop) / 1000ULL;
	if (now == 0) now = hw_now_ms();
	int warn = now - w->warp_warned_ms >= 60000 || w->warp_warned_ms == 0;
	if (warn) w->warp_warned_ms = now;
	if (direct) {
		if (warn) {
			HW_WARN("warp", "%s for %s: %s goes out unmarked (%s-warp-fallback direct)", why, v6 ? "IPv6" : "IPv4",
			        proto, tcp ? "tcp" : "udp");
		}
		if (tcp) {
			HW_WSTAT_ADD(w->st.tcp_warp_direct, 1);
		} else {
			HW_WSTAT_ADD(w->st.udp_warp_direct, 1);
		}
		return 0;
	}
	if (warn) {
		HW_WARN("warp", "%s for %s: %s streams are refused (%s-warp-fallback refuse)", why, v6 ? "IPv6" : "IPv4", proto,
		        tcp ? "tcp" : "udp");
	}
	if (tcp) {
		HW_WSTAT_ADD(w->st.tcp_warp_refused, 1);
	} else {
		HW_WSTAT_ADD(w->st.udp_warp_refused, 1);
	}
	return -1;
}

// How long one connect may take: connect-timeout-ms, but no more than family-fallback-ms while an
// address of the other family is still to be tried (the sequential, never racing, fallback the
// edge router does: TCP and UDP must not land on two families).
int stream_attempt_timeout_ms(const hw_stream *s, const struct sockaddr *sa) {
	const hw_server_config *cfg = &s->conn->w->server->cfg;
	int t = cfg->connect_timeout_ms;
	if (s->via_proxy || !s->dial || cfg->family_fallback_ms <= 0 || cfg->family_fallback_ms >= t) return t;
	for (int i = s->dial->addr_idx; i < s->dial->naddrs; i++) {
		if (s->dial->addrs[i].ss_family != sa->sa_family) return cfg->family_fallback_ms;
	}
	return t;
}

// Try the next resolved address. With the proxy on, "the address" is the proxy and we try it once.
// Each address is put to the destination policy before it is dialled, not only the first: the
// limits are per address, and a name that resolves to several would otherwise be counted against
// one and connected to another.
static void stream_connect_next(hw_stream *s, int last_errno) {
	hw_conn *c = s->conn;
	hw_server *srv = c->w->server;
	hw_stream_dial *d = s->dial;
	if (!d) {
		stream_close(s, map_errno(last_errno), 1);
		return;
	}
	int proxying = stream_uses_proxy(s);
	int warp_refused = 0; // the last address tried was refused for want of a WARP tunnel
	for (;;) {
		const struct sockaddr *sa;
		socklen_t sl;
		s->warp_slot = 0; // this attempt's socket is marked for no tunnel until stream_warp_mark says
		if (proxying) {
			if (d->addr_idx >= 1) break; // one shot at the proxy
			d->addr_idx = 1;             // target for proxy_start is addrs[0]
			stream_dest_set(s, (const struct sockaddr *)&d->addrs[0]);
			sa = (const struct sockaddr *)&srv->proxy.addr;
			sl = srv->proxy.addr_len;
		} else {
			if (d->addr_idx >= d->naddrs) break;
			sa = (const struct sockaddr *)&d->addrs[d->addr_idx];
			sl = d->addr_lens[d->addr_idx];
			d->addr_idx++;
			stream_dest_set(s, sa);
		}
		uint8_t denied = dest_policy(s);
		if (denied) {
			s->denied = denied;
			continue;
		}
		int socktype = s->type == HW_STREAM_UDP ? SOCK_DGRAM : SOCK_STREAM;
		s->fd = hw_socket_nb(sa->sa_family, socktype, 0);
		if (s->fd < 0) {
			last_errno = errno;
			continue;
		}
		// Pinned source: every stream of this connection leaves from one address. A pinned source is
		// IPv4, so a v6 destination keeps the kernel's choice rather than failing the dial.
		if (c->egress_src && sa->sa_family == AF_INET && hw_bind_src_v4(s->fd, c->egress_src) != 0) {
			last_errno = errno;
			close(s->fd);
			s->fd = -1;
			continue;
		}
		int mark = s->type == HW_STREAM_UDP ? srv->warp_on : !proxying && srv->cfg.tcp_warp;
		if (mark && stream_warp_mark(s, sa) != 0) {
			close(s->fd);
			s->fd = -1;
			if (s->type == HW_STREAM_TCP) {
				// The next address may be of the other family, whose tunnels may be up: the router
				// goes on to it too. Failing them all is 0x42, its REP_UNREACH.
				last_errno = ENETUNREACH;
				warp_refused = 1;
				continue;
			}
			// 0x42, as a TCP stream gets then: the router answers REP_UNREACH when it cannot dial.
			stream_close(s, HW_CLOSE_UNREACHABLE, 1);
			return;
		}
		if (s->type == HW_STREAM_UDP) stream_udp_buffer(s);
		if (s->type == HW_STREAM_TCP) {
			int full = syn_acquire(s);
			if (full) {
				HW_STAT_INC(srv, throttled_syns);
				close(s->fd);
				s->fd = -1;
				// Only the client's own cap is the client's doing. The server-wide one is full
				// because of everyone, and whoever arrives last is not to blame for it.
				if (full == 2) {
					conn_violation(c, "in_flight_syns_per_ip");
					if (c->closing) return;
				}
				stream_close(s, HW_CLOSE_THROTTLED, 1);
				return;
			}
		}
		s->denied = 0; // an address is being dialled: the stream ends with what the dial finds
		warp_refused = 0;
		int r = hw_sys_connect(s->fd, sa, sl);
		last_errno = r == 0 ? 0 : errno;
		if (r == 0 || last_errno == EINPROGRESS) {
			// The socket joins the loop only now, with the interest it needs: on Linux epoll with
			// HW_EV_EDGE, register READ|WRITE|EDGE once so connect completion needs zero epoll_ctl(MOD).
			int use_edge = hw_loop_has_edge() && s->type == HW_STREAM_TCP && !s->via_proxy;
			unsigned init_ev;
			if (use_edge) {
				init_ev = HW_EV_READ | HW_EV_WRITE | HW_EV_EDGE;
			} else {
				init_ev = r == 0 ? (!s->via_proxy && !conn_stream_paused(c, s) ? HW_EV_READ : 0) : HW_EV_WRITE;
			}
			s->edge = (uint8_t)use_edge;
			if (hw_loop_add_fd(c->w->loop, s->fd, init_ev, stream_io_cb, s) == 0) {
				if (r == 0) {
					if (signature_record(s, 1)) return;
					connect_succeeded(s);
					return;
				}
				s->state = STREAM_CONNECTING;
				int tms = stream_attempt_timeout_ms(s, sa);
				if (tms == srv->cfg.connect_timeout_ms) {
					uint64_t now_ms = hw_loop_now_us(c->w->loop) / 1000;
					ct_link(s, now_ms + (uint64_t)tms, (uint64_t)tms);
				} else {
					s->connect_timer = hw_loop_add_timer(c->w->loop, (uint64_t)tms, 0, connect_timeout_cb, s);
				}
				return;
			}
			last_errno = errno;
		}
		stream_dial_failed(s);
		syn_release(s);
		close(s->fd);
		s->fd = -1;
	}
	if (s->stomp_gen) {
		hw_stomp_edge_ws_release(s->stomp_gen);
		s->stomp_gen = NULL;
	}
	if (s->denied) {
		// Nothing was dialled after the policy refused an address: that refusal is the answer.
		stream_close(s, s->denied, 1);
		return;
	}
	if (warp_refused) {
		// No SYN left for it: the tunnels are down, which is nothing the client did, so it is not
		// a failed dial for the SYN signature either.
		stream_close(s, HW_CLOSE_UNREACHABLE, 1);
		return;
	}
	if (signature_record(s, 0)) return;
	HW_DEBUG("stream", "%s: stream %u to %s:%u failed: %s", c->peer, s->id, d->host, s->port, strerror(last_errno));
	if (srv->cfg.flood.log_blocked_dials) {
		HW_INFO("flood", "%s: dial to %s:%u failed: %s", c->ip, d->host, s->port, strerror(last_errno));
	}
	stream_close(s, map_errno(last_errno), 1);
}

static void thttp_data_cb(hw_loop *loop, const uint8_t *data, size_t len, void *ud) {
	hw_stream *s = ud;
	hw_conn *c = s->conn;
	if (c->closing || s->state == STREAM_CLOSED) return;
	s->heard = 1;
	s->credit_sent += (uint64_t)len;
	conn_send_data(c, s, data, len);
	if (stream_credit_held(s)) stream_pause(s);
}

static void thttp_done_cb(hw_loop *loop, uint8_t close_reason, void *ud) {
	hw_stream *s = ud;
	hw_conn *c = s->conn;
	if (c->closing || s->state == STREAM_CLOSED) return;
	s->thttp_req = NULL;
	stream_close(s, close_reason, 1);
}

static void stream_thttp_fail(hw_stream *s, uint16_t code, const char *msg, uint8_t reason) {
	hw_conn *c = s->conn;
	hw_buf b;
	hw_buf_init(&b);
	if (hw_thttp_append_error(&b, code, msg) == 0) {
		conn_send_data(c, s, hw_buf_head(&b), hw_buf_avail(&b));
	}
	hw_buf_free(&b);
	if (!c->closing) stream_close(s, reason, 1);
}

// Feed client DATA bytes for a transparent HTTP/S stream into its TLV parser. Returns 0 if still
// alive, -1 if closed.
static int stream_thttp_on_data(hw_stream *s, const uint8_t *data, size_t len) {
	hw_conn *c = s->conn;
	hw_stream_dial *d = s->dial;
	const hw_server_config *cfg = &c->w->server->cfg;
	size_t body_frame_max = cfg->max_message_size > HW_THTTP_MAX_HEAD ? cfg->max_message_size : HW_THTTP_MAX_HEAD;
	if (len > 0) {
		size_t cap = s->thttp_head_seen ? body_frame_max + HW_THTTP_FRAME_HDR_LEN
		                                : HW_THTTP_MAX_HEAD + HW_THTTP_FRAME_HDR_LEN;
		if (hw_buf_avail(&d->pin) + len > cap) {
			stream_thttp_fail(s, 413, "transparent HTTP frame too large", HW_CLOSE_THROTTLED);
			return -1;
		}
		if (hw_buf_append(&d->pin, data, len) != 0) {
			stream_close(s, HW_CLOSE_UNKNOWN, 1);
			return -1;
		}
	}
	for (;;) {
		size_t max_pay = s->thttp_head_seen ? body_frame_max : HW_THTTP_MAX_HEAD;
		uint8_t ftype = 0;
		const uint8_t *pay = NULL;
		size_t plen = 0;
		ssize_t used = hw_thttp_frame_parse(hw_buf_head(&d->pin), hw_buf_avail(&d->pin), max_pay, &ftype, &pay, &plen);
		if (used == 0) return 0;
		if (used < 0) {
			stream_thttp_fail(s, 400, "malformed transparent HTTP frame", HW_CLOSE_INVALID_INFO);
			return -1;
		}
		if (ftype == HW_THTTP_REQ_HEAD) {
			if (s->thttp_head_seen) {
				stream_thttp_fail(s, 400, "duplicate REQ_HEAD frame", HW_CLOSE_INVALID_INFO);
				return -1;
			}
			hw_thttp_req_head head;
			if (hw_thttp_parse_req_head(pay, plen, &head) != 0) {
				stream_thttp_fail(s, 400, "invalid transparent HTTP request head", HW_CLOSE_INVALID_INFO);
				return -1;
			}
			s->thttp_head_seen = 1;
			s->thttp_req_done = (head.flags & HW_THTTP_REQ_END_STREAM) != 0;
			s->thttp_req = thttp_submit(c->w->server->thttp, c->w->loop, d->host, s->port, d->thttp_ip, c->ip, &head,
			                            thttp_data_cb, thttp_done_cb, s);
			if (!s->thttp_req) {
				stream_thttp_fail(s, 503, "transparent HTTP engine busy", HW_CLOSE_THROTTLED);
				return -1;
			}
		} else if (ftype == HW_THTTP_REQ_BODY) {
			if (!s->thttp_head_seen || s->thttp_req_done || !s->thttp_req) {
				stream_thttp_fail(s, 400, "unexpected REQ_BODY frame", HW_CLOSE_INVALID_INFO);
				return -1;
			}
			if (thttp_push_body(s->thttp_req, pay, plen) != 0) {
				stream_thttp_fail(s, 500, "out of memory buffering request body", HW_CLOSE_UNKNOWN);
				return -1;
			}
		} else if (ftype == HW_THTTP_REQ_END) {
			if (!s->thttp_head_seen || s->thttp_req_done || !s->thttp_req) {
				stream_thttp_fail(s, 400, "unexpected REQ_END frame", HW_CLOSE_INVALID_INFO);
				return -1;
			}
			s->thttp_req_done = 1;
			thttp_end_body(s->thttp_req);
		} else {
			stream_thttp_fail(s, 400, "unknown transparent HTTP frame type", HW_CLOSE_INVALID_INFO);
			return -1;
		}
		hw_buf_consume(&d->pin, (size_t)used);
	}
}

static void begin_dial(hw_stream *s) {
	s->t_us = hw_loop_now_us(s->conn->w->loop);
	if (s->type == HW_STREAM_HTTP) {
		hw_conn *c = s->conn;
		hw_stream_dial *d = s->dial;
		// Check destination rate/reputation policy on the verified resolved IP, bypass WARP
		// completely (no SO_MARK), and hand off to the pooled HTTP/3+H2+H1.1 engine once REQ_HEAD arrives.
		stream_dest_set(s, (const struct sockaddr *)&d->addrs[0]);
		uint8_t deny = dest_policy(s);
		if (deny) {
			stream_close(s, deny, 1);
			return;
		}
		hw_addr_ip_str((const struct sockaddr *)&d->addrs[0], d->thttp_ip, sizeof(d->thttp_ip));
		s->state = STREAM_OPEN;
		if (c->stream_confirm) {
			conn_send_continue(c, s->id, s->remaining);
			if (c->closing) return;
		}
		size_t queued = hw_buf_avail(&s->out);
		if (queued > 0) {
			uint8_t *copy = malloc(queued);
			if (!copy) {
				stream_close(s, HW_CLOSE_UNKNOWN, 1);
				return;
			}
			memcpy(copy, hw_buf_head(&s->out), queued);
			hw_buf_consume(&s->out, queued);
			conn_queue_sub(c, queued);
			int rc = stream_thttp_on_data(s, copy, queued);
			free(copy);
			if (rc != 0) return;
		}
		return;
	}
	s->via_proxy = s->internal_direct ? 0 : stream_route_proxy(s);
	if (s->type == HW_STREAM_TCP && s->conn->w->server->proxy.kind != PROXY_NONE) {
		if (s->via_proxy) {
			HW_WSTAT_ADD(s->conn->w->st.tcp_proxied, 1);
		} else {
			HW_WSTAT_ADD(s->conn->w->st.tcp_direct, 1);
		}
	}
	stream_connect_next(s, EHOSTUNREACH);
}

static int addr_ip_equal(const struct sockaddr *a, const struct sockaddr *b) {
	if (a->sa_family != b->sa_family) return 0;
	if (a->sa_family == AF_INET) {
		return memcmp(&((const struct sockaddr_in *)a)->sin_addr, &((const struct sockaddr_in *)b)->sin_addr,
		              sizeof(struct in_addr)) == 0;
	}
	if (a->sa_family == AF_INET6) {
		return memcmp(&((const struct sockaddr_in6 *)a)->sin6_addr, &((const struct sockaddr_in6 *)b)->sin6_addr,
		              sizeof(struct in6_addr)) == 0;
	}
	return 0;
}

static void resolve_cb(hw_loop *loop, int gai_err, const hw_dns_result *res, void *ud) {
	hw_stream *s = ud;
	hw_conn *c = s->conn;
	hw_stream_dial *d = s->dial;
	s->resolve = NULL;
	uint64_t now_us = hw_loop_now_us(loop);
	if (now_us == 0) now_us = hw_now_us();
	stats_hist_add_fast(&c->w->st.resolve, now_us >= s->t_us ? now_us - s->t_us : 0);
	if (s->connect_timer) {
		hw_loop_cancel_timer(loop, s->connect_timer);
		s->connect_timer = NULL;
	}
	if (gai_err != 0) {
		HW_DEBUG("stream", "%s: stream %u: resolve %s: %s", c->peer, s->id, d->host, gai_strerror(gai_err));
		stream_close(s, HW_CLOSE_UNREACHABLE, 1);
		return;
	}
	const hw_server *srv = c->w->server;
	// Tier 2 (auto self-IP detection): if DNS resolved to any configured edge self-IP and the
	// target port is a local HTTP/HTTPS edge listener, short-circuit straight to 127.0.0.1:<port>
	// instead of hairpinning out through WARP/public NAT.
	if (s->type == HW_STREAM_TCP && srv->self_addr_count > 0 &&
	    ((srv->cfg.http_port != 0 && s->port == srv->cfg.http_port) ||
	     (srv->cfg.https_port != 0 && s->port == srv->cfg.https_port))) {
		int is_self = 0;
		for (int i = 0; i < res->count && !is_self; i++) {
			const struct sockaddr *sa = (const struct sockaddr *)&res->addrs[i];
			for (int j = 0; j < srv->self_addr_count; j++) {
				if (addr_ip_equal(sa, (const struct sockaddr *)&srv->self_addrs[j])) {
					is_self = 1;
					break;
				}
			}
		}
		if (is_self) {
			const hw_site *t2_site = c->w->sites ? hw_site_match_host(c->w->sites, d->host) : NULL;
			if (t2_site && (t2_site->ip_deny_all || t2_site->ip_allow_count > 0)) {
				HW_STAT_INC(c->w->server, blocked_filter);
				stream_close(s, HW_CLOSE_BLOCKED, 1);
				return;
			}
			struct sockaddr_storage lo;
			socklen_t lolen = 0;
			if (hw_addr_parse("127.0.0.1", s->port, &lo, &lolen) == 1) {
				s->internal_direct = 1;
				memcpy(&d->addrs[0], &lo, lolen);
				d->addr_lens[0] = lolen;
				d->naddrs = 1;
				begin_dial(s);
				return;
			}
		}
	}
	// An address on proxy-only-to that a name resolved to is not a destination: it is how a router's
	// name gate says "this name is mine", the stream goes to the proxy by name (stream_route_proxy
	// always takes it), and the proxy resolves the name itself and does its own check. So it is not
	// held to the address classes here; on the edge that address is the relay's, a private one, and
	// checking it refused every name the gate answered with it (0x48). A literal IP never comes
	// through here, and UDP and every other address still get the check.
	int gate_sink = s->type == HW_STREAM_TCP && srv->proxy.kind != PROXY_NONE && srv->cfg.proxy_only_to_count > 0;
	enum hw_addr_class blocked = HW_ADDR_PUBLIC;
	int any_blocked = 0;
	for (int i = 0; i < res->count && d->naddrs < HW_STREAM_MAX_ADDRS; i++) {
		const struct sockaddr *sa = (const struct sockaddr *)&res->addrs[i];
		if (gate_sink && hw_cidr_any_contains(srv->cfg.proxy_only_to, srv->cfg.proxy_only_to_count, sa)) {
			memcpy(&d->addrs[d->naddrs], &res->addrs[i], res->lens[i]);
			d->addr_lens[d->naddrs] = res->lens[i];
			d->naddrs++;
			continue;
		}
		if (egress_allowed(&c->w->server->cfg, sa, &blocked) != 0) {
			any_blocked = 1;
			continue;
		}
		memcpy(&d->addrs[d->naddrs], &res->addrs[i], res->lens[i]);
		d->addr_lens[d->naddrs] = res->lens[i];
		d->naddrs++;
	}
	if (d->naddrs == 0) {
		if (any_blocked) {
			HW_INFO_LIMITED("egress", "%s: blocked %s:%u (%s)", c->ip, d->host, s->port, hw_addr_class_str(blocked));
			HW_STAT_INC(c->w->server, blocked_egress);
			conn_rep_source(c, HW_REP_PRIVATE_EGRESS);
		}
		stream_close(s, any_blocked ? HW_CLOSE_BLOCKED : HW_CLOSE_UNREACHABLE, 1);
		return;
	}
	begin_dial(s);
}

// Host/port allow and block lists (the worker's policy). Returns 0 when the target is permitted.
static int filter_ok(const hw_policy *p, const char *host, size_t host_len, uint16_t port) {
	if (p->allow_hosts.count > 0) {
		if (!hw_hostlist_allows(&p->allow_hosts, host, host_len)) return -1;
	} else if (p->block_hosts.count > 0 && hw_hostlist_blocks(&p->block_hosts, host, host_len)) {
		return -1;
	}
	if (p->allow_ports.count > 0) {
		if (!hw_portset_has(&p->allow_ports, port)) return -1;
	} else if (p->block_ports.count > 0 && hw_portset_has(&p->block_ports, port)) {
		return -1;
	}
	return 0;
}

// Fast length-bounded canonical IPv4 parser (avoids strlen + hw_addr_parse + dial_alloc on
// direct IPv4 TCP connects).
static int parse_ipv4_n(const char *s, size_t len, struct in_addr *addr) {
	uint8_t oct[4];
	size_t p = 0;
	for (int i = 0; i < 4; i++) {
		if (p >= len || s[p] < '0' || s[p] > '9') return 0;
		unsigned v = (unsigned)(s[p++] - '0');
		if (v == 0) {
			if (p < len && s[p] >= '0' && s[p] <= '9') return 0;
		} else {
			while (p < len && s[p] >= '0' && s[p] <= '9') {
				v = v * 10u + (unsigned)(s[p++] - '0');
				if (v > 255u) return 0;
			}
		}
		oct[i] = (uint8_t)v;
		if (i < 3) {
			if (p >= len || s[p] != '.') return 0;
			p++;
		}
	}
	if (p != len) return 0;
	memcpy(&addr->s_addr, oct, 4);
	return 1;
}

// Match an internal-route shortcut (exact host, "*.suffix", or virtual IP, with optional port).
static const hw_internal_route *match_internal_route(const hw_server_config *cfg, const char *host, size_t host_len,
                                                     uint16_t port) {
	if (!cfg || cfg->internal_route_count <= 0 || !host || host_len == 0) return NULL;
	unsigned char host_last = (unsigned char)host[host_len - 1] | 0x20u;
	for (int i = 0; i < cfg->internal_route_count; i++) {
		const hw_internal_route *r = &cfg->internal_routes[i];
		if (r->match_port != 0 && r->match_port != port) continue;
		size_t plen = strlen(r->pattern);
		if (plen == 0 || ((unsigned char)r->pattern[plen - 1] | 0x20u) != host_last) continue;
		if (plen >= 2 && r->pattern[0] == '*' && r->pattern[1] == '.') {
			const char *suf = r->pattern + 1; // includes leading '.'
			size_t slen = plen - 1;
			if (host_len > slen && strncasecmp(host + host_len - slen, suf, slen) == 0) return r;
		} else if (host_len == plen && strncasecmp(host, r->pattern, plen) == 0) {
			return r;
		}
	}
	return NULL;
}

void stream_open(hw_conn *c, uint32_t id, uint8_t type, const char *host, size_t host_len, uint16_t port) {
	hw_server *srv = c->w->server;
	const hw_server_config *cfg = &srv->cfg;
	if (type == HW_STREAM_PAGE_BUNDLE) {
		hw_stream *s = stream_new(c, id, HW_STREAM_PAGE_BUNDLE, "pb", 2, 0);
		if (!s) return;
		s->state = STREAM_OPEN;
		if (c->stream_confirm) conn_send_continue(c, s->id, s->remaining);
		return;
	}
	if (port == 0) {
		conn_send_close(c, id, HW_CLOSE_INVALID_INFO);
		return;
	}
	// Pre-connected multi-channel handoffs from libstomp_edge.so:
	//   <32-hex>.(ws|media|rtc|wasm|snap|worker)-handoff.stomp.internal
	// Intercept before internal routes, filters, DNS, and egress so tokens never leak to DNS.
	static const char handoff_base[] = "-handoff.stomp.internal";
	const size_t handoff_base_len = sizeof(handoff_base) - 1;
	if (host_len > handoff_base_len && (((unsigned char)host[host_len - 1] | 0x20u) == 'l') &&
	    strncasecmp(host + host_len - handoff_base_len, handoff_base, handoff_base_len) == 0) {
		uint32_t hkind = 0;
		size_t kind_len = 0;
		const char *tail = host + 32;
		if (host_len > 33 && host[32] == '.') {
			const char *k = tail + 1;
			size_t klen = host_len - 33 - handoff_base_len;
			switch (klen) {
			case 2:
				if (strncasecmp(k, "ws", 2) == 0) hkind = HW_STOMP_HANDOFF_WS;
				break;
			case 3:
				if (strncasecmp(k, "rtc", 3) == 0) hkind = HW_STOMP_HANDOFF_WEBRTC;
				break;
			case 4:
				if (((unsigned char)k[0] | 0x20u) == 'w' && strncasecmp(k, "wasm", 4) == 0) {
					hkind = HW_STOMP_HANDOFF_WASM;
				} else if (((unsigned char)k[0] | 0x20u) == 's' && strncasecmp(k, "snap", 4) == 0) {
					hkind = HW_STOMP_HANDOFF_SNAPSHOT;
				}
				break;
			case 5:
				if (strncasecmp(k, "media", 5) == 0) hkind = HW_STOMP_HANDOFF_MEDIA;
				break;
			case 6:
				if (strncasecmp(k, "worker", 6) == 0) hkind = HW_STOMP_HANDOFF_WORKER;
				break;
			default:
				break;
			}
			kind_len = klen;
		}
		int type_ok = (type == HW_STREAM_TCP) || (type == HW_STREAM_UDP && hkind == HW_STOMP_HANDOFF_WEBRTC);
		if (hkind == 0 || kind_len == 0 || !type_ok) {
			conn_send_close(c, id, HW_CLOSE_UNREACHABLE);
			return;
		}
		char token[33];
		memcpy(token, host, 32);
		token[32] = '\0';
		int handoff_fd = -1;
		uint32_t hflags = 0;
		void *handoff_gen = NULL;
		if (hw_stomp_edge_handoff_take(hw_stomp_edge_global(), hkind, token, NULL, &handoff_fd, &hflags, NULL, 0,
		                               &handoff_gen) != 0) {
			conn_send_close(c, id, HW_CLOSE_UNREACHABLE);
			return;
		}
		int is_dgram = (hflags & HW_STOMP_HANDOFF_FLAG_DGRAM) != 0;
		if ((type == HW_STREAM_UDP) != is_dgram) {
			close(handoff_fd);
			hw_stomp_edge_ws_release(handoff_gen);
			conn_send_close(c, id, HW_CLOSE_UNREACHABLE);
			return;
		}
		hw_stream *s = stream_new(c, id, type, host, host_len, port);
		if (!s) {
			close(handoff_fd);
			hw_stomp_edge_ws_release(handoff_gen);
			return;
		}
		s->stomp_gen = handoff_gen;
		s->is_ws_handoff = 1;
		s->nodelay_set = 1;
		s->t_us = hw_loop_now_us(c->w->loop);
		stream_adopt(s, handoff_fd);
		return;
	}
	// Zero-hop internal/local shortcut (e.g. krunk.io -> 172.16.5.47, 10.77.0.1 -> 127.0.0.1):
	// bypasses WARP, upstream proxy, DNS, and private-IP egress block to dial directly over vmbr1/lo.
	const hw_internal_route *ir = match_internal_route(cfg, host, host_len, port);
	if (ir) {
		uint16_t dial_port = ir->target_port ? ir->target_port : port;
		struct sockaddr_storage ss;
		socklen_t sl = 0;
		if (hw_addr_parse(ir->target_host, dial_port, &ss, &sl) != 1) {
			conn_send_close(c, id, HW_CLOSE_UNREACHABLE);
			return;
		}
		hw_stream *s = stream_new(c, id, type, ir->target_host, strlen(ir->target_host), dial_port);
		if (!s) return;
		s->internal_direct = 1;
		s->dial->literal_host = 1;
		memcpy(&s->dial->addrs[0], &ss, sl);
		s->dial->addr_lens[0] = sl;
		s->dial->naddrs = 1;
		begin_dial(s);
		return;
	}
	if (filter_ok(c->w->policy, host, host_len, port) != 0 ||
	    (cfg->block_adult_hosts.count > 0 && hw_hostlist_blocks(&cfg->block_adult_hosts, host, host_len))) {
		HW_INFO_LIMITED("filter", "%s: blocked %.*s:%u", c->ip, (int)host_len, host, port);
		HW_STAT_INC(srv, blocked_filter);
		conn_send_close(c, id, HW_CLOSE_BLOCKED);
		return;
	}
	// Server-side in-process Holt content filter enforcement for Wisp proxy streams:
	// blocks before DNS resolution or upstream dial; fails open on filter engine error (-1).
	if (c->wisp_site && c->wisp_site->holt_filter && c->wisp_site->apps && host && host_len > 0 && host_len < 256) {
		char fhost[256];
		memcpy(fhost, host, host_len);
		fhost[host_len] = '\0';
		char fcat[160] = "";
		if (hw_app_registry_filter_check(c->wisp_site->apps, fhost, c->wisp_site->holt_filter_vendor, fcat,
		                                 sizeof(fcat)) == 1) {
			HW_INFO_LIMITED("filter", "%s: holt_filter blocked %s:%u (%s)", c->ip, fhost, port,
			                fcat[0] ? fcat : "blocked");
			HW_STAT_INC(srv, blocked_filter);
			conn_send_close(c, id, HW_CLOSE_BLOCKED);
			return;
		}
	}
	// Tier 1 (pre-DNS local-only fallback): when no edge self-IPs are configured, exact
	// (non-wildcard, non-catch-all) vhosts short-circuit to 127.0.0.1:<port>. When self_addrs
	// ARE configured (production edge), defer to Tier 2 (post-DNS self-IP verification) so
	// externally-hosted or Cloudflare-proxied hostnames are never hijacked to loopback.
	const hw_site *t1_site =
	    (type == HW_STREAM_TCP && c->w->sites && srv->self_addr_count == 0 &&
	     ((cfg->http_port != 0 && port == cfg->http_port) || (cfg->https_port != 0 && port == cfg->https_port)))
	        ? hw_site_match_explicit_host(c->w->sites, host, host_len)
	        : NULL;
	if (t1_site != NULL && !t1_site->ip_deny_all && t1_site->ip_allow_count == 0) {
		struct sockaddr_storage ss;
		socklen_t sl = 0;
		if (hw_addr_parse("127.0.0.1", port, &ss, &sl) == 1) {
			hw_stream *s = stream_new(c, id, type, "127.0.0.1", 9, port);
			if (!s) return;
			s->internal_direct = 1;
			s->dial->literal_host = 1;
			memcpy(&s->dial->addrs[0], &ss, sl);
			s->dial->addr_lens[0] = sl;
			s->dial->naddrs = 1;
			begin_dial(s);
			return;
		}
	}
	if (type == HW_STREAM_UDP && srv->proxy.kind != PROXY_NONE && !cfg->proxy_udp_direct) {
		// SOCKS5 UDP associate is not implemented; refuse rather than leak around the proxy unless
		// the operator asked for exactly that (proxy-udp = direct).
		conn_send_close(c, id, HW_CLOSE_BLOCKED);
		return;
	}
	// Never leak shady/proxy-routed domains out direct UDP around the SOCKS5/Mullvad relay.
	if (type == HW_STREAM_UDP && srv->proxy.kind != PROXY_NONE && cfg->proxy_hosts.count > 0 &&
	    hw_hostlist_allows(&cfg->proxy_hosts, host, host_len)) {
		HW_INFO_LIMITED("filter", "%s: blocked direct UDP to proxy-host %.*s:%u", c->ip, (int)host_len, host, port);
		HW_STAT_INC(srv, blocked_filter);
		conn_send_close(c, id, HW_CLOSE_BLOCKED);
		return;
	}
	// Fast path for direct literal-IPv4 TCP connects without proxy/WARP/dest-limiters: skips
	// 1.75 KiB hw_stream_dial alloc/recycle, host copy, and hw_addr_parse.
	// tcp_warp, not warp_on: with WARP asked for and off (no CAP_NET_ADMIN), tcp-warp-fallback
	// decides, and only the dial path below applies it.
	if (type == HW_STREAM_TCP && cfg->allow_direct_ip && srv->proxy.kind == PROXY_NONE && !srv->warp_on &&
	    !cfg->tcp_warp && !srv->per_dest_sec && !srv->per_dest_min && !srv->reputation && !cfg->flood.enabled &&
	    !srv->syns_per_ip && srv->in_flight_syns.max <= 0 && host_len >= 7 && host_len <= 15 && host[0] >= '0' &&
	    host[0] <= '9') {
		struct in_addr a4;
		if (parse_ipv4_n(host, host_len, &a4)) {
			struct sockaddr_in v4;
			memset(&v4, 0, sizeof(v4));
			v4.sin_family = AF_INET;
			v4.sin_port = htons(port);
			v4.sin_addr = a4;
			if (!c->w->has_egress_ok_v4 || c->w->last_egress_ok_v4 != a4.s_addr) {
				enum hw_addr_class why;
				if (egress_allowed(cfg, (struct sockaddr *)&v4, &why) != 0) {
					HW_INFO_LIMITED("egress", "%s: blocked %.*s:%u (%s)", c->ip, (int)host_len, host, port,
					                hw_addr_class_str(why));
					HW_STAT_INC(srv, blocked_egress);
					conn_send_close(c, id, HW_CLOSE_BLOCKED);
					return;
				}
				c->w->last_egress_ok_v4 = a4.s_addr;
				c->w->has_egress_ok_v4 = 1;
			}
			hw_stream *s = stream_alloc(c->w);
			if (!s) {
				conn_send_close(c, id, HW_CLOSE_UNKNOWN);
				return;
			}
			s->conn = c;
			s->id = id;
			s->type = HW_STREAM_TCP;
			s->fd = -1;
			s->pid = -1;
			s->port = port;
			s->lane = c->rx_lane;
			s->remaining = srv->window;
			s->credit_limit = c->credit_window ? c->credit_window : UINT64_MAX;
			s->up_limit = c->up_window;
			if (hw_map_put(&c->streams, id, s) != 0) {
				stream_recycle(c->w, s);
				conn_send_close(c, id, HW_CLOSE_UNKNOWN);
				return;
			}
			c->scache_ptr[id & 63u] = s;
			HW_WSTAT_ADD(c->w->st.streams_opened, 1);
			s->t_us = hw_loop_now_us(c->w->loop);
			int use_edge = hw_loop_has_edge();
			int from_pool = 0;
			// A pooled fd was bound for whichever connection left it, so a pinned connection must not
			// take one: it needs a fresh socket it can bind itself.
			if (use_edge && !c->egress_src && c->w->tcp_pool_n > 0 && cfg->socket_buffer_size == 0 &&
			    !conn_stream_paused(c, s)) {
				s->fd = c->w->tcp_pool[--c->w->tcp_pool_n];
				from_pool = 1;
			} else {
				s->fd = hw_sys_socket(AF_INET, SOCK_STREAM, 0, 1);
				if (s->fd < 0) {
					stream_close(s, map_errno(errno), 1);
					return;
				}
				if (c->egress_src && hw_bind_src_v4(s->fd, c->egress_src) != 0) {
					stream_close(s, map_errno(errno), 1);
					return;
				}
			}
			int r = hw_sys_connect(s->fd, (struct sockaddr *)&v4, sizeof(v4));
			int err = r == 0 ? 0 : errno;
			if (r == 0 || err == EINPROGRESS) {
				s->edge = (uint8_t)use_edge;
				if (from_pool) {
					s->poolable = 1;
					hw_loop_rebind_fd(c->w->loop, s->fd, stream_io_cb, s);
					// The pooled fd keeps the interest of the stream that left it: one that was
					// paused (credit, throttle, high water) had no READ, and this one would never
					// read its remote. Free when the mask is already this.
					hw_loop_mod_fd(c->w->loop, s->fd, HW_EV_READ | HW_EV_WRITE | HW_EV_EDGE);
					if (r == 0) {
						(void)stream_connected(s);
						return;
					}
					s->state = STREAM_CONNECTING;
					uint64_t now_ms = s->t_us / 1000;
					ct_link(s, now_ms + (uint64_t)cfg->connect_timeout_ms, (uint64_t)cfg->connect_timeout_ms);
					return;
				}
				unsigned init_ev;
				if (use_edge) {
					init_ev = HW_EV_READ | HW_EV_WRITE | HW_EV_EDGE;
					if (cfg->socket_buffer_size == 0) s->poolable = 1;
				} else {
					init_ev = r == 0 ? (!conn_stream_paused(c, s) ? HW_EV_READ : 0) : HW_EV_WRITE;
				}
				if (hw_loop_add_fd(c->w->loop, s->fd, init_ev, stream_io_cb, s) == 0) {
					if (r == 0) {
						(void)stream_connected(s);
						return;
					}
					s->state = STREAM_CONNECTING;
					uint64_t now_ms = s->t_us / 1000;
					ct_link(s, now_ms + (uint64_t)cfg->connect_timeout_ms, (uint64_t)cfg->connect_timeout_ms);
					return;
				}
				err = errno;
			}
			if (from_pool) hw_loop_forget_fd(c->w->loop, s->fd);
			close(s->fd);
			s->fd = -1;
			stream_close(s, map_errno(err), 1);
			return;
		}
	}
	hw_stream *s = stream_new(c, id, type, host, host_len, port);
	if (!s) return;
	hw_stream_dial *d = s->dial;

	struct sockaddr_storage ss;
	socklen_t sl = 0;
	int literal = hw_addr_parse(d->host, port, &ss, &sl);
	if (literal == 0 && srv->runtime_ctrl) {
		char mapped_ip[64];
		if (hw_hosts_lookup(hw_runtime_ctrl_hosts(srv->runtime_ctrl), d->host, mapped_ip)) {
			literal = hw_addr_parse(mapped_ip, port, &ss, &sl);
		}
	}
	if (literal < 0) {
		stream_close(s, HW_CLOSE_INVALID_INFO, 1);
		return;
	}
	d->literal_host = (uint8_t)literal;
	if (literal) {
		enum hw_addr_class why;
		if (!cfg->allow_direct_ip) {
			HW_INFO_LIMITED("egress", "%s: blocked direct IP %s:%u", c->ip, d->host, port);
			HW_STAT_INC(c->w->server, blocked_egress);
			stream_close(s, HW_CLOSE_BLOCKED, 1);
			return;
		}
		if (egress_allowed(cfg, (struct sockaddr *)&ss, &why) != 0) {
			HW_INFO_LIMITED("egress", "%s: blocked %s:%u (%s)", c->ip, d->host, port, hw_addr_class_str(why));
			HW_STAT_INC(c->w->server, blocked_egress);
			conn_rep_source(c, HW_REP_PRIVATE_EGRESS);
			stream_close(s, HW_CLOSE_BLOCKED, 1);
			return;
		}
		memcpy(&d->addrs[0], &ss, sl);
		d->addr_lens[0] = sl;
		d->naddrs = 1;
		begin_dial(s);
		return;
	}
	s->state = STREAM_RESOLVING;
	// Counted under the client's address: the resolver's threads are everyone's, and one client's
	// names that never resolve must not hold them all or fill their queue.
	s->t_us = hw_loop_now_us(c->w->loop);
	if (s->t_us == 0) s->t_us = hw_now_us();
	s->resolve = hw_resolve(c->w->server->resolver, c->w->loop, d->host, port, c->ip, resolve_cb, s);
	if (!s->resolve) {
		if (errno != EAGAIN) {
			stream_close(s, HW_CLOSE_UNKNOWN, 1);
			return;
		}
		// The client's own share of the resolver is full, which is its doing alone (as its share
		// of the connects in progress is).
		HW_STAT_INC(c->w->server, throttled_lookups);
		if (conn_violation(c, "pending_lookups_per_ip")) return;
		stream_close(s, HW_CLOSE_THROTTLED, 1);
		return;
	}
	// The resolver has its own timeouts, but not for the time a request waits its turn.
	s->connect_timer = hw_loop_add_timer(c->w->loop, (uint64_t)cfg->connect_timeout_ms, 0, open_timeout_cb, s);
}

// ---------------------------------------------------------------------------------- client -> remote

// Upload credit: what the client has sent that reached the kernel is out of the queue, and the
// client may have sent that plus a budget (conn_upload_budget). A grant goes once it would raise
// the limit by half a budget, so a busy upload gets one per half budget that reaches the remote
// and is never out of credit while the remote keeps up. It is never lower than the last: the
// queue toward the remote never holds more than a budget plus the one packet a client may start
// with credit left, which the initial window leaves room for in stream-queue-max. Returns -1 when
// the connection closed.
static int stream_upload_grant(hw_stream *s) {
	hw_conn *c = s->conn;
	if (!s->up_limit) return 0;
	// Bytes in the ingress batch are counted but not yet written: its flush grants for them.
	if (s->batched) return 0;
	uint64_t written = s->up_recv - hw_buf_avail(&s->out);
	uint64_t budget = conn_upload_budget(c);
	uint64_t target = written + budget;
	if (target < s->up_limit + budget / 2) return 0;
	s->up_limit = target;
	return conn_send_upload_credit(c, s->id, target);
}

// Drain s->out into the socket. Returns 0 when the stream is still alive, -1 when it was closed.
static int stream_flush(hw_stream *s) {
	hw_conn *c = s->conn;
	while (hw_buf_avail(&s->out) > 0) {
		const uint8_t *head = hw_buf_head(&s->out);
		size_t avail = hw_buf_avail(&s->out);
		size_t chunk = avail;
		size_t prefix = 0;
		if (s->type == HW_STREAM_UDP) {
			// Datagram boundaries are kept with a length prefix.
			if (avail < 4) break;
			chunk = hw_le32(head);
			prefix = 4;
			if (avail < 4 + chunk) break;
		}
		ssize_t n = stream_send(s, head + prefix, chunk);
		if (n >= 0) {
			size_t took = s->type == HW_STREAM_UDP ? prefix + chunk : (size_t)n;
			hw_buf_consume(&s->out, took);
			conn_queue_sub(c, took);
			continue;
		}
		if (errno == EINTR) continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK) {
			stream_update_events(s);
			return 0;
		}
		if (s->type == HW_STREAM_UDP && errno == EMSGSIZE) {
			// As on an idle UDP socket, only this datagram is lost; later ones can still go.
			hw_buf_consume(&s->out, prefix + chunk);
			conn_queue_sub(c, prefix + chunk);
			continue;
		}
		// A datagram's ECONNREFUSED is a port unreachable for an earlier one, as on the read side.
		stream_close(s, s->type == HW_STREAM_UDP && errno == ECONNREFUSED ? HW_CLOSE_UNREACHABLE : open_errno(errno),
		             1);
		return -1;
	}
	if (!s->edge || s->detached) stream_update_events(s);
	hw_buf_shrink(&s->out, STREAM_OUT_KEEP); // drained: a burst's allocation is not kept for the stream's life
	if (s->continue_due) {
		s->continue_due = 0;
		conn_upload_hold(c, s, 0);
		conn_send_continue(c, s->id, s->remaining);
		if (c->closing) return -1;
	}
	if (stream_upload_grant(s) != 0) return -1;
	return 0;
}

// The ingress batch of a UDP stream: each entry is one datagram, and they go out in as few calls
// as the platform allows (hw_sys_send_batch_connected_nogso: sendmmsg on Linux). Keep each datagram
// on its own write within the batch: a UDP_SEGMENT failure here must not disable QUIC's GSO process-wide.
// What a send would have done to one datagram it does to each:
// EMSGSIZE loses that one and the stream goes on, ECONNREFUSED is a port unreachable that an
// earlier datagram drew (0x42), and what the socket did not take waits in s->out, length-prefixed.
// A batch that stops short with no error said may have lost one: sendmmsg reports an error only
// for its first datagram, and the port unreachable it collected later is gone. The next call
// starts at the datagram that did not go, so that datagram is sent again; it does not draw the
// lost error again, only the next ICMP it or a later datagram earns, for this send or the read
// side to report (test_udp_port_unreachable). Against a remote that rate-limits its ICMP the
// 0x42 can come that much later; finding it sooner would cost a send per datagram.
static void stream_batch_flush_udp(hw_stream *s, const struct iovec *iov, int cnt) {
	hw_conn *c = s->conn;
	int i = 0;
	if (cnt == 1) {
		ssize_t r;
		do {
			r = hw_sys_send(s->fd, iov[0].iov_base, iov[0].iov_len, HW_MSG_NOSIGNAL | MSG_DONTWAIT);
		} while (r < 0 && errno == EINTR);
		if (r >= 0 || errno == EMSGSIZE) return;
		if (errno != EAGAIN && errno != EWOULDBLOCK) {
			stream_close(s, errno == ECONNREFUSED ? HW_CLOSE_UNREACHABLE : open_errno(errno), 1);
			return;
		}
	} else {
		while (i < cnt) {
			int n = cnt - i < HW_SYS_BATCH_MAX ? cnt - i : HW_SYS_BATCH_MAX;
			int r = hw_sys_send_batch_connected_nogso(s->fd, iov + i, (size_t)n);
			if (r > 0) {
				i += r < n ? r : n;
				continue;
			}
			if (errno == EAGAIN || errno == EWOULDBLOCK) break;
			if (errno == EMSGSIZE) {
				i++; // the datagram is lost; the stream lives on
				continue;
			}
			stream_close(s, errno == ECONNREFUSED ? HW_CLOSE_UNREACHABLE : open_errno(errno), 1);
			return;
		}
		if (i == cnt) return;
	}
	const hw_server_config *cfg = &c->w->server->cfg;
	size_t rem_bytes = 0;
	for (int j = i; j < cnt; j++) rem_bytes += iov[j].iov_len + 4;
	if (hw_buf_avail(&s->out) + rem_bytes <= cfg->stream_queue_max) {
		if (hw_buf_reserve(&s->out, rem_bytes) != 0) {
			stream_close(s, HW_CLOSE_UNKNOWN, 1);
			return;
		}
		uint8_t *dst = hw_buf_tail(&s->out);
		for (; i < cnt; i++) {
			size_t len = iov[i].iov_len;
			hw_put_le32(dst, (uint32_t)len);
			memcpy(dst + 4, iov[i].iov_base, len);
			dst += 4 + len;
		}
		hw_buf_commit(&s->out, rem_bytes);
		conn_queue_add(c, rem_bytes);
		stream_update_events(s);
		return;
	}
	for (; i < cnt; i++) {
		size_t len = iov[i].iov_len;
		if (hw_buf_avail(&s->out) + len + 4 > cfg->stream_queue_max) {
			HW_DEBUG("stream", "%s: stream %u throttled (%zu bytes queued)", c->peer, s->id, hw_buf_avail(&s->out));
			stream_close(s, HW_CLOSE_THROTTLED, 1);
			return;
		}
		if (hw_buf_reserve(&s->out, 4 + len) != 0) {
			stream_close(s, HW_CLOSE_UNKNOWN, 1);
			return;
		}
		uint8_t *dst = hw_buf_tail(&s->out);
		hw_put_le32(dst, (uint32_t)len);
		if (len > 0) memcpy(dst + 4, iov[i].iov_base, len);
		hw_buf_commit(&s->out, 4 + len);
		conn_queue_add(c, len + 4);
	}
	stream_update_events(s);
}

static int stream_batch_flush_tcp(hw_stream *s, struct iovec *iov, int cnt, int pkts) {
	hw_conn *c = s->conn;
	size_t total = 0;
	for (int i = 0; i < cnt; i++) total += iov[i].iov_len;

	stream_ensure_nodelay(s);
	size_t sent = 0;
	int idx = 0;
	size_t off = 0;
	for (;;) {
		ssize_t n;
		int rem_cnt = cnt - idx;
		if (rem_cnt == 1) {
			n = hw_sys_send(s->fd, (const uint8_t *)iov[idx].iov_base + off, iov[idx].iov_len - off,
			                HW_MSG_NOSIGNAL | MSG_DONTWAIT);
		} else if (off == 0) {
			struct msghdr mh = {.msg_iov = iov + idx, .msg_iovlen = (size_t)rem_cnt};
			n = hw_sys_sendmsg(s->fd, &mh, HW_MSG_NOSIGNAL | MSG_DONTWAIT);
		} else {
			struct iovec saved = iov[idx];
			iov[idx].iov_base = (uint8_t *)saved.iov_base + off;
			iov[idx].iov_len = saved.iov_len - off;
			struct msghdr mh = {.msg_iov = iov + idx, .msg_iovlen = (size_t)rem_cnt};
			n = hw_sys_sendmsg(s->fd, &mh, HW_MSG_NOSIGNAL | MSG_DONTWAIT);
			iov[idx] = saved;
		}
		if (n < 0) {
			if (errno == EINTR) continue;
			if (errno != EAGAIN && errno != EWOULDBLOCK) {
				stream_close(s, open_errno(errno), 1);
				return 0;
			}
			break;
		}
		size_t took = (size_t)n;
		sent += took;
		while (idx < cnt && took > 0) {
			size_t avail = iov[idx].iov_len - off;
			if (took >= avail) {
				took -= avail;
				idx++;
				off = 0;
			} else {
				off += took;
				took = 0;
			}
		}
		// On edge-triggered sockets, keep writing until EAGAIN or drained so EPOLLOUT is armed.
		if (sent == total || !s->edge || n == 0) break;
	}
	if (sent < total) {
		// The socket is full: the rest waits in s->out, which was empty when the batch began.
		size_t rest = total - sent;
		if (rest > c->w->server->cfg.stream_queue_max + s->out_slack) {
			HW_DEBUG("stream", "%s: stream %u throttled (%zu bytes to queue)", c->peer, s->id, rest);
			stream_close(s, HW_CLOSE_THROTTLED, 1);
			return 0;
		}
		if (hw_buf_reserve(&s->out, rest) != 0) {
			stream_close(s, HW_CLOSE_UNKNOWN, 1);
			return 0;
		}
		uint8_t *dst = hw_buf_tail(&s->out);
		for (int i = idx; i < cnt; i++) {
			size_t skip = (i == idx) ? off : 0;
			size_t len = iov[i].iov_len - skip;
			if (len > 0) {
				memcpy(dst, (const uint8_t *)iov[i].iov_base + skip, len);
				dst += len;
			}
		}
		hw_buf_commit(&s->out, rest);
		conn_queue_add(c, rest);
		stream_update_events(s);
	}
	// Upload credit counts bytes, and grants as they reach the remote: no CONTINUE for the stream.
	if (s->up_limit) {
		stream_upload_grant(s);
		return 0;
	}
	// Flow control, one count per packet: a CONTINUE once the window is spent, held back while
	// the remote is slow.
	int spent = 0;
	for (int i = 0; i < pkts; i++) {
		if (--s->remaining == 0) {
			s->remaining = conn_window(c, s);
			spent = 1;
		}
	}
	if (!spent) return 0;
	if (hw_buf_avail(&s->out) == 0) {
		conn_send_continue_queued(c, s->id, s->remaining);
		return 1;
	}
	s->continue_due = 1;
	conn_upload_hold(c, s, 1);
	return 0;
}

void stream_batch_flush(hw_worker *w) {
	int n = w->batch_n;
	if (n == 0) return;
	struct iovec iov[HW_BATCH_MAX];
	hw_conn *flush_c = NULL;
	for (int i = 0; i < n; i++) {
		hw_stream *s = w->batch_of[i];
		if (!s) continue;
		// Every entry of this stream, in the order they came: its bytes keep their order, and the
		// streams' sockets are independent of each other.
		int want = s->batched;
		int cnt = 0, pkts = 0;
		if (want == 1) {
			iov[0] = w->batch_iov[i];
			pkts = w->batch_fin[i];
			w->batch_of[i] = NULL;
			cnt = 1;
		} else {
			for (int j = i; j < n; j++) {
				if (w->batch_of[j] != s) continue;
				iov[cnt++] = w->batch_iov[j];
				pkts += w->batch_fin[j];
				w->batch_of[j] = NULL;
				if (cnt == want) break;
			}
		}
		s->batched = 0;
		hw_conn *c = s->conn;
		if (s->type == HW_STREAM_UDP) {
			stream_batch_flush_udp(s, iov, cnt); // UDP has no window to count and no upload credit
		} else {
			if (stream_batch_flush_tcp(s, iov, cnt, pkts) && !c->closing) flush_c = c;
		}
		// A closed connection closed its streams, and stream_close dropped what they had batched.
		if (c->closing) {
			if (flush_c == c) flush_c = NULL;
			break;
		}
	}
	w->batch_n = 0;
	if (flush_c && !flush_c->closing) conn_flush_now(flush_c);
}

void stream_on_data(hw_stream *s, const uint8_t *data, size_t len) {
	stream_on_data_part(s, data, len, 1);
}

void stream_on_data_part(hw_stream *s, const uint8_t *data, size_t len, int final) {
	hw_conn *c = s->conn;
	hw_worker *w = c->w;
	const hw_server_config *cfg = &w->server->cfg;
	if (s->state == STREAM_CLOSED) return;
	if (s->vlan) {
		vlan_stream_data(s, data, len); // to the other leg of the bridge, not to a socket
		return;
	}
	s->heard = 0;
	if (!(s->timed & STREAM_TIMED_DATA)) stream_time_data(s);
	s->up_recv += len; // with upload credit, every byte counts where the packet window counts packets

	if (s->type == HW_STREAM_HTTP && s->state == STREAM_OPEN) {
		if (stream_thttp_on_data(s, data, len) != 0) return;
		if (s->up_limit) {
			stream_upload_grant(s);
			return;
		}
		if (final && --s->remaining == 0) {
			s->remaining = conn_window(c, s);
			conn_send_continue(c, s->id, s->remaining);
		}
		return;
	}

	if (s->type == HW_STREAM_PAGE_BUNDLE && s->state == STREAM_OPEN) {
		if (stream_pb_on_data(s, data, len) != 0) return;
		if (s->up_limit) {
			stream_upload_grant(s);
			return;
		}
		if (final && --s->remaining == 0) {
			s->remaining = conn_window(c, s);
			conn_send_continue(c, s->id, s->remaining);
		}
		return;
	}

	if ((s->type == HW_STREAM_TCP || s->type == HW_STREAM_UDP) && s->state == STREAM_OPEN &&
	    hw_buf_avail(&s->out) == 0) {
		// The common case: an idle socket. Its packets in this pass go out in one write, or for
		// UDP in one batch of datagrams, one per entry (stream_batch_flush_udp).
		w->batch_of[w->batch_n] = s;
		w->batch_iov[w->batch_n].iov_base = (void *)(uintptr_t)data;
		w->batch_iov[w->batch_n].iov_len = len;
		w->batch_fin[w->batch_n] = (unsigned char) final;
		s->batched++;
		if (++w->batch_n == HW_BATCH_MAX) stream_batch_flush(w);
		return;
	}

	int queued = hw_buf_avail(&s->out) > 0 || s->state != STREAM_OPEN;
	if (!queued) {
		// Fast path: the socket is idle, hand the bytes straight to the kernel.
		ssize_t n = stream_send(s, data, len);
		if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
			if (s->type == HW_STREAM_UDP && errno == EMSGSIZE) {
				n = (ssize_t)len; // the datagram is lost; the stream lives on
			} else if (s->type == HW_STREAM_UDP && errno == ECONNREFUSED) {
				// An earlier datagram drew a port unreachable, and this send collected the error.
				// It is the same answer the read side reports; dropped here, nothing would.
				stream_close(s, HW_CLOSE_UNREACHABLE, 1);
				return;
			} else {
				stream_close(s, open_errno(errno), 1);
				return;
			}
		}
		if (n < 0) n = 0;
		if (s->type == HW_STREAM_UDP) {
			n = (ssize_t)len; // a datagram is all or nothing
		}
		data += n;
		len -= (size_t)n;
		queued = len > 0;
	}
	if (queued && len > 0) {
		// U1: an open UDP stream has no CONTINUE flow control. Keep a small burst queue (256 KiB)
		// and tail-drop past it instead of queuing up to stream-queue-max (128 MiB) and closing 0x49.
		if (s->type == HW_STREAM_UDP && s->state == STREAM_OPEN) {
			if (hw_buf_avail(&s->out) + len + 4 > (size_t)256 * 1024) return;
		}
		// Only a datagram takes a length prefix in the queue: a window of max-size TCP packets may
		// fill stream-queue-max to the byte (server_ingress_window).
		size_t framing = s->type == HW_STREAM_UDP ? 4 : 0;
		if (hw_buf_avail(&s->out) + len + framing > cfg->stream_queue_max + s->out_slack) {
			HW_DEBUG("stream", "%s: stream %u throttled (%zu bytes queued)", c->peer, s->id, hw_buf_avail(&s->out));
			stream_close(s, HW_CLOSE_THROTTLED, 1);
			return;
		}
		if (s->type == HW_STREAM_UDP) {
			if (hw_buf_reserve(&s->out, 4 + len) != 0) {
				stream_close(s, HW_CLOSE_UNKNOWN, 1);
				return;
			}
			uint8_t *dst = hw_buf_tail(&s->out);
			hw_put_le32(dst, (uint32_t)len);
			memcpy(dst + 4, data, len);
			hw_buf_commit(&s->out, 4 + len);
		} else if (hw_buf_append(&s->out, data, len) != 0) {
			stream_close(s, HW_CLOSE_UNKNOWN, 1);
			return;
		}
		conn_queue_add(c, s->type == HW_STREAM_UDP ? len + 4 : len);
		if (s->state == STREAM_OPEN) stream_update_events(s);
	}

	if (s->up_limit) {
		stream_upload_grant(s);
		return;
	}
	// Flow control: one CONTINUE per window of packets, held back while the remote is slow.
	if (s->type != HW_STREAM_UDP && final && --s->remaining == 0) {
		s->remaining = conn_window(c, s);
		if (hw_buf_avail(&s->out) == 0) {
			conn_send_continue(c, s->id, s->remaining);
		} else {
			s->continue_due = 1;
			conn_upload_hold(c, s, 1);
		}
	}
}

// ---------------------------------------------------------------------------------- remote -> client

// Two ways to move remote bytes to the client. Copying (recv into scratch, frame into wbuf) costs
// two syscalls and one copy per read and suits small or sporadic reads. Splicing through the
// worker's pipe costs three syscalls and no copy, which only pays off when every read is large,
// so a stream switches to it after a full read and back after a small one.
#define STREAM_BULK_ON     HW_READ_CHUNK
#define STREAM_BULK_OFF    (16 * 1024)
#define STREAM_BULK_MISSES 16

// The stream has just queued its last byte of credit: it stops reading until a CREDIT. What the
// remote sends meanwhile, its end included, waits in the kernel (stream_io_cb for a reset).
static void stream_credit_spent(hw_stream *s) {
	HW_DEBUG("stream", "%s: stream %u holds at %llu bytes of credit", s->conn->peer, s->id,
	         (unsigned long long)s->credit_limit);
	stream_pause(s);
}

// Every read from the remote asks for no more than the stream's credit leaves (stream_credit_cap),
// so the client is never sent past its limit, and what is relayed is counted against it. Without
// credit the cap is never the smaller number and nothing here changes. Returns 1 when the stream
// stopped because its credit is spent (it is open and held), 0 otherwise, closed included.
// A UDP stream reads a batch of datagrams per call (hw_sys_recv_batch: one recvmmsg on Linux)
// into the worker's slots, which are allocated at its first UDP read: a slot holds any datagram,
// so none is ever cut. One read event takes up to STREAM_MAX_READS_PER_EVENT batches, and no more
// once that many copy reads' worth of bytes has come, as a TCP stream does; a batch that comes
// back short has drained the socket, so no call is spent to learn that it is empty. Every
// datagram read is relayed, even past a pause one of them caused: it is out of the kernel and
// cannot go back, and it is at most a batch. A port unreachable the socket reports ends the
// stream 0x42, as from a send.
static int stream_read_udp(hw_stream *s) {
	hw_conn *c = s->conn;
	hw_worker *w = c->w;
	// Fast path for single-datagram / RTT UDP streams: zero-copy recv directly into c->wbuf,
	// skipping recvmmsg's ~5 KiB stack setup and extra EAGAIN probe. Promotes to recvmmsg batch
	// automatically as soon as a second datagram is waiting back-to-back.
	// 65527 = 65536 - 4 (WS header) - 5 (Wisp header): holds any non-jumbogram IPv4/IPv6 UDP
	// datagram while fitting an exact 64 KiB buf.c slab instead of rounding up to 128 KiB.
	if (!s->udp_burst && !c->wt && s->read_armed) {
		ssize_t n = conn_recv_data(c, s, 65527);
		if (c->closing) return 0;
		if (n < 0) {
			if (n == -2 || errno == EINTR) goto batch;
			if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
			stream_close(s, errno == ECONNREFUSED ? HW_CLOSE_UNREACHABLE : open_errno(errno), 1);
			return 0;
		}
		s->heard = 1;
		if (!(s->timed & STREAM_TIMED_FIRST)) stream_time_first(s);
		if (!s->read_armed || n < 200) return 0;
		// For larger datagrams (e.g. QUIC / bulk UDP), check for a back-to-back second datagram
		// and promote to recvmmsg batching immediately.
		ssize_t n2 = conn_recv_data(c, s, 65527);
		if (c->closing) return 0;
		if (n2 < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
			if (n2 != -2 && errno != EINTR) {
				stream_close(s, errno == ECONNREFUSED ? HW_CLOSE_UNREACHABLE : open_errno(errno), 1);
				return 0;
			}
		} else {
			s->udp_burst = 1;
			if (!s->read_armed) return 0;
		}
	}
batch:;
	if (!w->udp_rx) w->udp_rx = hw_sys_udp_rx_new(STREAM_UDP_SLOTS, STREAM_UDP_HEADROOM, HW_SYS_GRO_SLOT);
	uint8_t *bufs[STREAM_UDP_SLOTS];
	size_t lens[STREAM_UDP_SLOTS];
	size_t slots = w->udp_rx ? STREAM_UDP_SLOTS : 1;
	int has_headroom = w->udp_rx != NULL;
	if (!w->udp_rx && !w->scratch) {
		w->scratch = malloc(HW_READ_CHUNK);
		if (!w->scratch) return 0;
	}
	size_t done = 0;
	for (int round = 0; round < STREAM_MAX_READS_PER_EVENT && s->read_armed; round++) {
		if (done >= (size_t)STREAM_MAX_READS_PER_EVENT * HW_READ_CHUNK) break;
		int n;
		if (w->udp_rx) {
			n = hw_sys_udp_rx_recv(w->udp_rx, s->fd, bufs, lens);
		} else {
			ssize_t r = hw_sys_recv(s->fd, w->scratch, HW_READ_CHUNK, MSG_DONTWAIT);
			if (r < 0) {
				n = -1;
			} else {
				bufs[0] = w->scratch;
				lens[0] = (size_t)r;
				n = 1;
			}
		}
		if (n < 0) {
			if (errno == EINTR) continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
			stream_close(s, errno == ECONNREFUSED ? HW_CLOSE_UNREACHABLE : open_errno(errno), 1);
			return 0;
		}
		s->heard = 1;
		if (!(s->timed & STREAM_TIMED_FIRST)) stream_time_first(s);
		if (conn_send_data_batch(c, s, bufs, lens, n, has_headroom) != 0) return 0;
		for (int i = 0; i < n; i++) done += lens[i];
		if (round == 0 && n == 1) {
			if (++s->udp_single_streak >= 4) {
				s->udp_burst = 0; // decay back to zero-copy single-dgram fast path
				s->udp_single_streak = 0;
			}
		} else {
			s->udp_single_streak = 0;
		}
		if ((size_t)n < slots) {
			if (done > 0 && hw_buf_avail(&c->wbuf) > 0) conn_flush_now(c);
			return 0; // drained
		}
	}
	if (done > 0 && hw_buf_avail(&c->wbuf) > 0) conn_flush_now(c);
	return 0;
}

// One event relays up to STREAM_MAX_READS_PER_EVENT pipes' worth, in however many packets that
// takes: a connection that is given small packets does the same work per event. But while the
// client has more bytes waiting than its last read event took (rd_backlog), a stream relays
// STREAM_YIELD_FRAMES frames per event, what a copying stream reads: the worker comes back to the
// client sooner, and what the remote sends meanwhile waits in the remote socket's receive queue,
// where it costs nothing until it is spliced. Relaying it first left the client's upload waiting
// in the client socket instead, and every byte an echoed or answered stream sent was copied cold
// twice, by the server and by whatever answers it, where now one copy (the client's read of the
// answer) is. Measured on the bench host (8 CPUs shared by the clients, the server and the echo),
// 8 connections of 4 echoed streams: the echo's CPU per byte fell 10%, to finalwisp's, and the
// row's throughput rose 2 to 3% (paired, 34 of 35 rounds), while the server's own CPU per byte
// rose under 1% for its extra events. A download alone, with nothing waiting from its client, keeps the larger budget,
// and so does a connection whose packets are CONN_PT_MIN or more: their read room is two packets,
// and yielding to it made every read fill 2 MiB of buffer cold (3% more server CPU per byte with
// 1 MiB packets). One frame instead of two cost one connection of ten streams 18%.
#define STREAM_YIELD_FRAMES 2

size_t stream_read_budget(const hw_stream *s) {
	const hw_conn *c = s->conn;
	if (c->rd_backlog) return STREAM_YIELD_FRAMES * c->w->frame_max;
	return STREAM_MAX_READS_PER_EVENT * (s->pipe ? s->pipe->size : (size_t)1024 * 1024);
}

// Edge-triggered, a splice that stopped short or at EAGAIN while the pipe still owed payloads may
// have run out of pipe slots, not of socket bytes: what is left gets no new edge and sat unread
// until the remote sent more. One deferred read finds out, without a syscall now; it parks the
// stream if the pipe is out of slots, and finds the socket empty otherwise.
static void stream_edge_recheck(hw_stream *s, unsigned extra_ev) {
	hw_conn *c = s->conn;
	if (s->edge && s->pipe && s->pipe->pending > 0 && s->state == STREAM_OPEN && s->read_armed && !s->parked &&
	    !c->closing) {
		hw_loop_defer_fd(c->w->loop, s->fd, HW_EV_READ | extra_ev);
	}
}

static int stream_read(hw_stream *s, unsigned events) {
	hw_conn *c = s->conn;
	if (s->type == HW_STREAM_UDP) return stream_read_udp(s);
	// A held stream is not armed, so this is an event that was already on its way. A read of no
	// bytes would come back as the end of the stream.
	if (stream_credit_held(s)) {
		stream_credit_spent(s);
		return 1;
	}
	if (s->type == HW_STREAM_TCP && s->bulk) {
		int copy = 0; // finish this event on the copying path
		size_t done = 0;
		size_t budget = stream_read_budget(s);
		size_t min_full = conn_frame_payload_max(c);
		if (min_full > HW_READ_CHUNK) min_full = HW_READ_CHUNK;
		while (done < budget && s->read_armed && !copy) {
			size_t asked = stream_credit_cap(s, SIZE_MAX);
			int had_pipe = s->pipe != NULL;
			ssize_t n = conn_splice_data(c, s, asked);
			if (!had_pipe && s->pipe) budget = stream_read_budget(s); // the pipe opened by the first splice sets it
			if (n == -3) {
				// The pipe is full of payloads still owed, so the client is not keeping up. The
				// bytes stay in the kernel until the queue has written one of them.
				stream_park(s);
				return 0;
			}
			if (n == -2) { // no pipe to be had: copy
				copy = 1;
				break;
			}
			if (c->closing) return 0;
			if (n == 0) {
				stream_close(s, HW_CLOSE_VOLUNTARY, 1);
				return 0;
			}
			if (n < 0) {
				if (errno == EINTR) continue;
				if (errno == EAGAIN || errno == EWOULDBLOCK) {
					if (done > 0) { // moved bytes this event: drained, or the next read sees done == 0
						stream_edge_recheck(s, events & HW_EV_RDHUP);
						return 0;
					}
					if (s->pipe && s->pipe->pending > 0) {
						// Readable socket, nothing moved, payloads owed: pipe is out of kernel slots.
						stream_park(s);
						return 0;
					}
					// Readable socket, nothing moved, pipe empty: TCP urgent data stops
					// tcp_splice_read with EAGAIN until recv() steps over it.
					copy = 1;
					break;
				}
				stream_close(s, open_errno(errno), 1);
				return 0;
			}
			s->heard = 1;
			if (!(s->timed & STREAM_TIMED_FIRST)) stream_time_first(s);
			done += (size_t)n;
			s->credit_sent += (uint64_t)n;
			// One small splice does not end bulk mode: right after a switch the remote's data is
			// still arriving in pieces, and leaving on the first of them would flap between the
			// two paths for the rest of the transfer. A run of them does. A splice that took all
			// the credit left, or ran while earlier payloads were still owed in the pipe (slot-limited),
			// says nothing about the remote and is not a miss.
			if ((size_t)n >= STREAM_BULK_OFF || (size_t)n == asked || (s->pipe && s->pipe->pending > (size_t)n)) {
				s->bulk_miss = 0;
			} else if (++s->bulk_miss >= STREAM_BULK_MISSES) {
				s->bulk = 0;
				s->bulk_miss = 0;
				conn_pipe_drop(s); // the payload just spliced stays queued; the queue frees the pipe
			}
			if (stream_credit_held(s)) {
				stream_credit_spent(s);
				return 1;
			}
			if ((size_t)n < min_full && (!s->edge || !(events & HW_EV_RDHUP))) {        // drained
				if (s->pipe && s->pipe->pending > (size_t)n) stream_edge_recheck(s, 0); // or out of slots
				return 0;
			}
		}
		if (!copy) {
			if (s->edge && s->state == STREAM_OPEN && s->read_armed && !s->parked && !c->closing) {
				hw_loop_defer_fd(c->w->loop, s->fd, HW_EV_READ | (events & HW_EV_RDHUP));
			}
			return 0;
		}
		if (!s->read_armed) return 0;
	}
	int direct = s->type == HW_STREAM_TCP && !c->wt;
	uint8_t *scratch = NULL;
	if (!direct) {
		if (!c->w->scratch) c->w->scratch = malloc(HW_READ_CHUNK);
		scratch = c->w->scratch;
		if (!scratch) return 0;
	}
	for (int i = 0; i < STREAM_MAX_READS_PER_EVENT && s->read_armed; i++) {
		size_t dcap = conn_frame_payload_max(c);
		// Non-bulk plain TCP reads cap at 65527 (4B WS + 5B Wisp + 65527 = 65536 exact slab):
		// avoids rounding c->wbuf to 256/512 KiB, eliminates memmove on 121..65527 B frames when
		// wbuf is non-empty, and still triggers bulk splice (>= 48 KiB) on the first full read.
		if (direct && !c->tls && !s->bulk && dcap > 65527u) dcap = 65527u;
		size_t asked = stream_credit_cap(s, direct ? dcap : HW_READ_CHUNK);
		ssize_t n = direct ? conn_recv_data(c, s, asked) : stream_recv(s, scratch, asked);
		if (direct && n == -2) {
			direct = 0;
			if (!c->w->scratch) c->w->scratch = malloc(HW_READ_CHUNK);
			scratch = c->w->scratch;
			if (!scratch) return 0;
			asked = stream_credit_cap(s, HW_READ_CHUNK);
			n = stream_recv(s, scratch, asked);
		}
		if (c->closing) return 0;
		if (n < 0) {
			if (errno == EINTR) continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
			// A PTY master returns EIO when the child has exited: a clean close, not an error.
			if (s->type == HW_STREAM_TERM && errno == EIO) {
				stream_close(s, HW_CLOSE_VOLUNTARY, 1);
				return 0;
			}
			stream_close(s, open_errno(errno), 1);
			return 0;
		}
		if (n == 0) {
			stream_close(s, HW_CLOSE_VOLUNTARY, 1);
			return 0;
		}
		s->heard = 1;
		if (!(s->timed & STREAM_TIMED_FIRST)) stream_time_first(s);
		s->credit_sent += (uint64_t)n;
		if (!direct) {
			conn_send_data(c, s, scratch, (size_t)n);
			if (c->closing) return 0;
		}
		// A WebTransport session copies into QUIC packets: there is no pipe to relay through.
		// Engage bulk splice at 48 KiB so 50 KiB wisp-js payloads splice from the very first packet.
		size_t bulk_on = 48 * 1024;
		if ((size_t)n >= bulk_on && s->type == HW_STREAM_TCP && !c->wt && !c->tls && !s->bulk && !s->is_ws_handoff) {
			s->bulk = 1;
			// Lazily enlarge remote TCP socket buffers once a stream proves it is bulk: zero
			// syscalls and zero kernel memory on short-lived churn streams, while keeping
			// multiplexed high-throughput transfers (like wisp-js 5x10) from stalling on default
			// tcp_rmem/tcp_wmem.
			if (c->w->server->cfg.socket_buffer_size == 0) {
				int sz = 2 * 1024 * 1024;
				(void)setsockopt(s->fd, SOL_SOCKET, SO_RCVBUF, &sz, sizeof(sz));
				(void)setsockopt(s->fd, SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz));
			}
		}
		if (stream_credit_held(s)) {
			stream_credit_spent(s);
			return 1;
		}
		if ((size_t)n < asked && (!s->edge || !(events & HW_EV_RDHUP))) return 0; // drained
	}
	if (s->edge && s->state == STREAM_OPEN && s->read_armed && !s->parked && !c->closing) {
		hw_loop_defer_fd(c->w->loop, s->fd, HW_EV_READ | (events & HW_EV_RDHUP));
	}
	return 0;
}

static void stream_io_cb(hw_loop *loop, int fd, unsigned events, void *ud) {
	hw_stream *s = ud;
	hw_conn *c = s->conn;
	if (c->closing) return;

	if (s->state == STREAM_CONNECTING) {
		int err = 0;
		// On Linux epoll, a failed non-blocking connect() always delivers EPOLLERR or EPOLLHUP;
		// skip the getsockopt(SO_ERROR) syscall on clean EPOLLOUT completions.
		if (!hw_loop_connect_error_event() || (events & (HW_EV_ERROR | HW_EV_HUP))) {
			socklen_t el = sizeof(err);
			if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0) err = errno;
		}
		// An error event is a failed connect even when SO_ERROR reads clean: a backend may have
		// collected the error to report it. So is a hang-up on a socket that never became writable.
		if (err == 0 && ((events & HW_EV_ERROR) || ((events & HW_EV_HUP) && !(events & HW_EV_WRITE)))) {
			err = ECONNREFUSED;
		}
		ct_unlink(s);
		if (s->connect_timer) {
			hw_loop_cancel_timer(loop, s->connect_timer);
			s->connect_timer = NULL;
		}
		if (err != 0) {
			stream_dial_failed(s);
			syn_release(s);
			hw_loop_del_fd(loop, fd);
			close(fd);
			s->fd = -1;
			if (signature_record(s, 0)) return;
			stream_connect_next(s, err);
			return;
		}
		if (signature_record(s, 1)) return;
		if (connect_succeeded(s) == 0 && s->edge && s->state == STREAM_OPEN && s->read_armed && !c->closing &&
		    (events & HW_EV_READ)) {
			stream_read(s, events);
		}
		return;
	}
	if (s->state == STREAM_PROXY) {
		if (events & (HW_EV_READ | HW_EV_HUP | HW_EV_ERROR)) {
			uint8_t buf[4096];
			ssize_t n = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
			if (n > 0) {
				proxy_on_data(s, buf, (size_t)n);
			} else if (n == 0) {
				stream_close(s, HW_CLOSE_NETWORK_ERROR, 1);
			} else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
				stream_close(s, map_errno(errno), 1);
			}
		}
		return;
	}
	if (s->state != STREAM_OPEN) return;
	if (!s->read_armed && (events & HW_EV_ERROR) && stream_credit_held(s)) {
		// The remote reset (or failed) while the client has not granted this stream more. That
		// may never come, and the reset is what the client would see natively: the stream ends
		// now, and what the kernel held for it is lost with the connection, as it is there. Only
		// a backend that reports errors unasked (epoll) gets here; on the others the stream finds
		// the reset when a grant lets it read (below).
		stream_close(s, HW_CLOSE_NETWORK_ERROR, 1);
		return;
	}
	if (!s->read_armed && (events & (HW_EV_HUP | HW_EV_ERROR))) {
		// The remote reset or hung up while this stream may not read (the client is not taking
		// what is already queued for it, or its credit is spent and the kernel reports a hang-up
		// alone). The condition is level-triggered and nothing here can clear it, so the loop
		// would report it without end: stop watching the socket until reads resume
		// (stream_update_events). What the remote sent before stays in the kernel.
		hw_loop_del_fd(loop, fd);
		s->detached = 1;
		return;
	}
	if (events & HW_EV_WRITE) {
		if (stream_flush(s) != 0) return;
	}
	if (s->read_armed && (events & (HW_EV_READ | HW_EV_HUP | HW_EV_ERROR))) {
		if (stream_read(s, events) && (events & HW_EV_ERROR)) {
			// The read came with the remote's reset, and the credit ran out before the reset did:
			// macOS's recv hands over what the kernel held before the reset first, so a grant
			// smaller than that is spent on it, and the stream is held again with nothing left
			// to report the reset (loop_kqueue.c). As for a held stream above, no grant may ever
			// come: it ends now. Under epoll the case above would end it on the next wait.
			stream_close(s, HW_CLOSE_NETWORK_ERROR, 1);
		}
	}
}
