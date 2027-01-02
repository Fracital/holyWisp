/*
 * The WebTransport listener (docs/webtransport.md): the UDP sockets, one per worker where the
 * kernel can steer datagrams by connection ID (hw_sys_udp_steer, one socket on worker 0
 * elsewhere), and on each worker the QUIC connections it owns. A connection has its hw_wt
 * session on top and, once the CONNECT is admitted, its hw_conn, which from then on is a Wisp
 * connection like a WebSocket one: conn.c's packet dispatch and everything after it are the same.
 *
 * Threads: everything here runs on the loop of the worker that owns the socket, except
 * wt_listener_init (hw_server_new, before the loops run), wt_cert_tick (the maintenance thread,
 * which makes a new self-signed certificate or reads the operator's files again when they have
 * changed, and gives each worker its own copy by a posted task, as warp_publish does) and
 * wt_worker_free (shutdown, after the loops stopped). A worker's sessions, its tables
 * and its sockets are touched by that worker alone; steering is what makes every datagram of a
 * connection arrive there.
 *
 * Re-entrancy: QUIC and hw_wt call back into this file from inside hw_quic_input,
 * hw_quic_on_timeout and hw_wt_pause, and those callbacks reach conn.c, which may close the
 * connection or ask for its output to be written. Nothing here acts on such a request while a
 * call into the stack is under way (s->busy): it marks the session dirty, and session_settle does
 * it once the call has returned, at the end of the socket or timer callback, or from a timer of
 * its own when the request came from elsewhere (a remote's bytes). Only session_settle and
 * shutdown free a session.
 *
 * Address validation comes before cost: until an Initial carries a Retry token or its handshake
 * completes, a source address is a claim, and nothing is charged to its limits. Handshakes in
 * progress are capped per worker and per address and expire after WT_HS_EXPIRY_MS; past
 * webtransport-retry-threshold (or the address's share) a new Initial gets a Retry.
 */
#include "holywisp/base64.h"
#include "holywisp/cert.h"
#include "holywisp/ecc.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/net.h"
#include "holywisp/quic.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"
#include "holywisp/tls13.h"
#include "holywisp/webtransport.h"
#include "holywisp/wisp.h"

#include "acme_client.h"
#include "asset_cache.h"
#include "byod_router.h"
#include "dev_hmr.h"
#include "dos_shield.h"
#include "holt_guard.h"
#include "holywisp_webclient.h"
#include "internal.h"
#include "knet_bridge.h"
#include "nextjs.h"
#include "redis_cert.h"
#include "site.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>

#define WT_RX_SLOT            4096 // receive room per datagram; a longer one is dropped (QUIC's are 1200 to 1500)
#define WT_RX_GRO_SLOTS       16   // receive slots with GRO, HW_SYS_GRO_SLOT each: a slot is up to 45 datagrams
#define WT_RX_ROUNDS          16   // receive batches per readiness event, sized for 20 GbE burst drain
#define WT_H3_ASSET_CACHE_MAX (256u * 1024u) // max file size cached in RAM by hw_asset_cache
#define WT_H3_STATIC_READ_MAX \
	(32u * 1024u * 1024u)         // H3 static read cap; larger cold misses fall back to HTTP/1.1 sendfile
#define WT_SESSION_CIDS_MAX 4     // matches HW_QC_OUR_CIDS: inline CIDs per session without heap realloc
#define WT_HS_EXPIRY_MS     10000 // a handshake not complete by then is dropped
#define WT_HS_PER_ADDR      16    // handshakes in progress per source address, validated and not counted apart
#define WT_TOKEN_AGE_MS     30000 // how long a Retry token is good for
#define WT_REFUSE_MS        2000  // a refused CONNECT's answer gets this long to be delivered before the close
#define WT_CLOSE_MS         3000  // after the server's close capsule, this long for the client's answer, then QUIC goes
#define WT_KEEPALIVE_MS     20000 // a PING after this long without sending: the edge's conntrack keeps a flow 30 s
#define WT_STOP_FLUSH_MS    200   // at stop, how long the closes may wait for a full socket
#define WT_STOP_GAP_MS      50    // at stop, between the session close capsules and QUIC's CONNECTION_CLOSE
#define WT_SETTLE_RUNS      8     // settles of one session per settle_dirty; more wait for the settle timer
#define WT_RESET_KEY_HEX    (2 * HW_QUIC_KEY_LEN) // webtransport-reset-key-file: the key in hex
// A session's timer is due on a grid of WT_TIMER_GRID_US, so that the sessions of a worker whose
// pacers release within that much of each other are served in one wakeup: a worker's wakeups for
// pacing are bounded by the grid, not by its sessions. How late a timer then fires, which QUIC's
// pacer sizes its bursts to (timer_tick_us), is the grid and the kernel's timer slack (50 us).
// Where the loop waits only in milliseconds, it is that.
#define WT_TIMER_GRID_US  50
#define WT_PACING_TICK_US 100
// Sized for a gigabit at 138 ms (17 MB): BBR's window is twice that, the receive credit once.
#define WT_INFLIGHT_MAX  (32u * 1024 * 1024) // what QUIC may hold beyond the unsent high-water mark
#define WT_RX_WINDOW_MIN (16u * 1024 * 1024)
#define WT_RX_WINDOW_MAX (32u * 1024 * 1024)
#define WT_CERT_LIFE_S   (13 * 86400)
#define WT_CERT_RENEW_S  (6 * 86400)
#define WT_CERT_EARLY_S  3600 // valid from an hour ago, for clocks that are a little behind
#define WT_CERT_CN       "holywisp"
#define WT_PEM_MAX       (256 * 1024)
#define WT_WHY_LEN       1200 // why a pair did not load: both paths (512 each) and what is wrong
#define WT_KEY_HEX       41   // hex of a CID of up to 20 bytes, NUL included
// The UDP socket buffers unless socket-buffer-size says otherwise. A QUIC flight is many datagrams
// at once, and with GRO one queued read is up to 64 KiB: sized to 8 MiB for 20 GbE line-rate bursts
// (capped cleanly by the kernel's net.core.rmem_max / wmem_max).
#define WT_SOCKET_BUFFER (8 * 1024 * 1024)

typedef struct {
	uint64_t key;
	wt_session *val;
} wt_cid64_slot;

typedef struct {
	wt_cid64_slot *slots;
	size_t cap; // power of two or 0
	size_t count;
} wt_cid64_map;

struct wt_session {
	wt_worker *ww;
	hw_quic_conn *q;
	hw_wt *wt;
	hw_conn *c; // NULL until the CONNECT is admitted, and again once the connection has gone
	struct wt_session *prev, *next;
	struct wt_session *dprev, *dnext; // the worker's dirty list
	hw_timer *timer;
	uint64_t timer_at; // microseconds
	uint64_t created_ms;
	uint64_t refuse_at;
	const char *refuse_reason; // what QUIC's close says then: "refused", or "" after the client's close
	// close_pending waits for what is queued (the Wisp CLOSE that explains it, above all) to be
	// acknowledged, at most until this: Chrome drops what a stream holds unread once the capsule is
	// in, so a capsule in the same flight as the CLOSE took the reason away from the page.
	uint64_t capsule_at;
	// After hw_wt_close the client answers with its FIN, and hw_wt closes QUIC then. One that never
	// answers and keeps the connection busy (the idle timeout never comes) is closed at this time.
	uint64_t close_by;
	size_t last_queued; // hw_wt_queued at the last settle, to tell the sweep that the client reads
	uint64_t cids[WT_SESSION_CIDS_MAX];
	// Zero-overhead raw UDP session (`krunk_raw_udp /knet/`) over WebTransport QUIC DATAGRAMs.
	hw_knet_bridge *knet_br;
	hw_knet_raw_session *knet_raw;
	uint32_t settle_epoch; // settle_dirty's call this session was last settled in, and how often
	uint32_t settle_runs;
	uint32_t close_code;
	int lanes; // the lanes this session takes (webtransport-lanes, v2 only), 0 for none
	int busy;  // a call into QUIC or hw_wt is under way: callbacks only record what to do
	uint8_t dirty;
	uint8_t established;
	uint8_t hs_counted;   // counts toward the worker's and the address's handshakes in progress
	uint8_t hs_validated; // ... as a validated one
	uint8_t counted;      // counts toward the server's active sessions
	uint8_t opened;       // conn_wt_open has run
	uint8_t refused;      // the CONNECT was answered with an error: close once that is delivered
	uint8_t quic_closing; // hw_quic_close has been called, or the connection closed by itself
	uint8_t close_pending;
	// Whether a lane has ended (hw_wt's lane_ended: the client's FIN, reset or STOP_SENDING on
	// it): with nothing more to come on it, the session has no more use.
	uint8_t wisp_ended;
	uint8_t pause_want, paused;
	uint8_t release_want; // the handshake is done: hw_wt_release at the next settle
	uint8_t knet_raw_mode;
	uint8_t ncids;
	char ip[HW_IP_STR_LEN];
	char odcid_key[WT_KEY_HEX]; // the client's first DCID, which finds this until it uses ours; "" once gone
	char protocol[256];         // the wt-protocol answer: the first protocol the client offered
};

struct wt_worker {
	hw_worker *w;
	int fd;                   // -1: this worker has no UDP socket
	wt_cid64_map cid64;       // direct 64-bit issued DCID -> wt_session (0 hex encode, 0 strdup)
	hw_smap cids;             // hex(odcid) -> wt_session: in-progress handshakes' client-chosen DCIDs only
	wt_session *last_session; // 1-entry 64-bit DCID cache: skips hash lookup on single-session bursts
	uint64_t last_cid;
	// Source address -> handshakes in progress from it: the low 16 bits unvalidated ones, the rest
	// validated ones.
	hw_smap hs_addr;
	wt_session *sessions;
	wt_session *dirty;
	hw_timer *settle_timer;
	uint32_t settle_epoch;
	int in_io; // a socket or timer callback is running and settles the dirty list at its end
	int handshakes;
	wt_cert *cert;                 // NULL until one is published
	wt_hosts *hosts;               // webtransport-cert-dir's, NULL for none (a reference of this worker's)
	hw_cached_cert *held_sni_cert; // keeps dynamic Redis SNI chain/key alive across chain_set()
	uint8_t *rx;                   // rx_slots slots of rx_cap bytes
	size_t rx_slots;               // HW_SYS_BATCH_MAX of WT_RX_SLOT, or with GRO WT_RX_GRO_SLOTS of HW_SYS_GRO_SLOT
	size_t rx_cap;
	uint8_t *tx; // HW_SYS_BATCH_MAX slots of HW_QUIC_MAX_DGRAM
	hw_sys_dgram rxd[HW_SYS_BATCH_MAX];
	hw_sys_dgram txd[HW_SYS_BATCH_MAX];
	size_t tx_head; // index of oldest unsent datagram in txd (ring modulo HW_SYS_BATCH_MAX)
	size_t tx_tail; // index of next free slot in txd (ring modulo HW_SYS_BATCH_MAX)
	int blocked;  // the socket was full: txd waits for HW_EV_WRITE
	uint8_t *pkt; // HW_WT_SCRATCH_LEN bytes for conn.c to lay a packet out in
};

_Static_assert((HW_SYS_BATCH_MAX & (HW_SYS_BATCH_MAX - 1)) == 0, "HW_SYS_BATCH_MAX must be a power of 2");

static void session_settle(wt_session *s, uint64_t now_us);

// ---------------------------------------------------------------------------------- helpers

static void cid_key(const uint8_t *cid, size_t len, char out[WT_KEY_HEX]) {
	static const char hex[] = "0123456789abcdef";
	if (len > 20) len = 20;
	for (size_t i = 0; i < len; i++) {
		out[2 * i] = hex[cid[i] >> 4];
		out[2 * i + 1] = hex[cid[i] & 15];
	}
	out[2 * len] = '\0';
}

static uint64_t cid64_load(const uint8_t cid[HW_QUIC_CID_LEN]) {
	uint64_t v;
	memcpy(&v, cid, sizeof(v));
	return v;
}

static size_t cid64_hash(uint64_t k, size_t cap) {
	k ^= k >> 33;
	k *= 0xff51afd7ed558ccdULL;
	return (size_t)(k >> 32) & (cap - 1);
}

static wt_session *cid64_get(const wt_cid64_map *m, uint64_t key) {
	if (!m->cap) return NULL;
	size_t mask = m->cap - 1;
	for (size_t i = cid64_hash(key, m->cap);; i = (i + 1) & mask) {
		wt_session *v = m->slots[i].val;
		if (!v) return NULL;
		if (m->slots[i].key == key) return v;
	}
}

static int cid64_insert_raw(wt_cid64_slot *slots, size_t cap, uint64_t key, wt_session *val) {
	size_t mask = cap - 1;
	for (size_t i = cid64_hash(key, cap);; i = (i + 1) & mask) {
		if (!slots[i].val) {
			slots[i].key = key;
			slots[i].val = val;
			return 0;
		}
		if (slots[i].key == key) return 1;
	}
}

static int cid64_put(wt_cid64_map *m, uint64_t key, wt_session *val) {
	if ((m->count + 1) * 2 > m->cap) {
		size_t ncap = m->cap ? m->cap * 2 : 64;
		wt_cid64_slot *ns = calloc(ncap, sizeof(*ns));
		if (!ns) return -1;
		for (size_t i = 0; i < m->cap; i++) {
			if (m->slots[i].val) cid64_insert_raw(ns, ncap, m->slots[i].key, m->slots[i].val);
		}
		free(m->slots);
		m->slots = ns;
		m->cap = ncap;
	}
	int r = cid64_insert_raw(m->slots, m->cap, key, val);
	if (r == 0) m->count++;
	return r;
}

static void cid64_remove(wt_cid64_map *m, uint64_t key, const wt_session *expect) {
	if (!m->cap) return;
	size_t mask = m->cap - 1;
	size_t i = cid64_hash(key, m->cap);
	while (m->slots[i].val && m->slots[i].key != key) i = (i + 1) & mask;
	if (!m->slots[i].val || m->slots[i].val != expect) return;
	m->slots[i].val = NULL;
	m->count--;
	for (size_t j = (i + 1) & mask; m->slots[j].val; j = (j + 1) & mask) {
		size_t home = cid64_hash(m->slots[j].key, m->cap);
		int movable = (j > i) ? (home <= i || home > j) : (home <= i && home > j);
		if (movable) {
			m->slots[i] = m->slots[j];
			m->slots[j].val = NULL;
			i = j;
		}
	}
}

static void cid64_free(wt_cid64_map *m) {
	free(m->slots);
	m->slots = NULL;
	m->cap = m->count = 0;
}

// ---------------------------------------------------------------------------------- sending

// Send what is batched. On a full socket the rest waits for HW_EV_WRITE; a datagram the kernel
// refuses for any other reason (no route to that peer, say) is dropped, as the network would.
static void tx_flush(wt_worker *ww) {
	while (ww->tx_head != ww->tx_tail && !ww->blocked) {
		size_t head = ww->tx_head & (HW_SYS_BATCH_MAX - 1);
		size_t count = ww->tx_tail - ww->tx_head;
		size_t contig = HW_SYS_BATCH_MAX - head;
		if (count > contig) count = contig;
		int r = hw_sys_send_batch(ww->fd, &ww->txd[head], count);
		size_t k;
		if (r > 0) {
			k = (size_t)r;
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			ww->blocked = 1;
			hw_loop_mod_fd(ww->w->loop, ww->fd, HW_EV_READ | HW_EV_WRITE);
			return;
		} else {
			HW_DEBUG("wt", "worker %d: send: %s", ww->w->index, strerror(errno));
			k = 1;
		}
		ww->tx_head += k;
		if (ww->tx_head == ww->tx_tail) {
			ww->tx_head = ww->tx_tail = 0;
			break;
		}
	}
}

// The next free send slot, flushing a full batch first. NULL while the socket is full.
static hw_sys_dgram *tx_slot(wt_worker *ww) {
	if (ww->tx_tail - ww->tx_head == HW_SYS_BATCH_MAX) tx_flush(ww);
	if (ww->blocked || ww->tx_tail - ww->tx_head == HW_SYS_BATCH_MAX) return NULL;
	return &ww->txd[ww->tx_tail & (HW_SYS_BATCH_MAX - 1)];
}

static void tx_commit(wt_worker *ww, size_t len, const struct sockaddr *to, socklen_t to_len) {
	hw_sys_dgram *d = &ww->txd[ww->tx_tail & (HW_SYS_BATCH_MAX - 1)];
	d->len = len;
	d->alone = 0;
	d->run_start = 0;
	if (to) {
		memcpy(&d->addr, to, to_len);
		d->addr_len = to_len;
	}
	ww->tx_tail++;
}

// Everything QUIC will send now for this connection, into the batch. What one pass takes is one
// release of the pacer, a few datagrams, and it starts a run of its own (run_start): a run is one
// write the NIC sends back to back, and two releases in one would be the burst the pacer spaced.
static void session_output(wt_session *s, uint64_t now_us) {
	wt_worker *ww = s->ww;
	// Microseconds: BBR's rate samples are only as good as the clock they are timed with (quic.h).
	int first = 1;
	for (;;) {
		if (ww->tx_tail - ww->tx_head == HW_SYS_BATCH_MAX) tx_flush(ww);
		if (ww->blocked || ww->tx_tail - ww->tx_head == HW_SYS_BATCH_MAX) return;
		hw_sys_dgram *d = &ww->txd[ww->tx_tail & (HW_SYS_BATCH_MAX - 1)];
		size_t n = hw_quic_output_us(s->q, d->buf, HW_QUIC_MAX_DGRAM, &d->addr, &d->addr_len, now_us);
		if (n == 0) return;
		d->len = n;
		d->alone = hw_quic_output_alone(s->q);
		d->run_start = first;
		ww->tx_tail++;
		first = 0;
	}
}

// ---------------------------------------------------------------------------------- sessions

static void hs_addr_add(wt_worker *ww, const char *ip, int validated, int delta) {
	uintptr_t v = (uintptr_t)hw_smap_get(&ww->hs_addr, ip);
	uintptr_t unit = validated ? (uintptr_t)1 << 16 : 1;
	if (delta > 0) {
		v += unit;
	} else {
		v -= unit;
	}
	if (v == 0) {
		hw_smap_remove(&ww->hs_addr, ip);
	} else if (hw_smap_put(&ww->hs_addr, ip, (void *)v) == 1) {
		hw_smap_remove(&ww->hs_addr, ip);
		if (hw_smap_put(&ww->hs_addr, ip, (void *)v) < 0) return; // out of memory: the count is lost, not wrong
	}
}

// The handshake is over, one way or the other: it no longer counts as in progress.
static void session_hs_done(wt_session *s) {
	if (!s->hs_counted) return;
	s->hs_counted = 0;
	s->ww->handshakes--;
	hs_addr_add(s->ww, s->ip, s->hs_validated, -1);
	HW_WSTAT_ADD(s->ww->w->st.wt_handshakes_done, 1);
	if (s->odcid_key[0]) {
		if (hw_smap_get(&s->ww->cids, s->odcid_key) == s) hw_smap_remove(&s->ww->cids, s->odcid_key);
		s->odcid_key[0] = '\0';
	}
}

static void session_touch(wt_session *s) {
	wt_worker *ww = s->ww;
	if (!s->dirty) {
		s->dirty = 1;
		s->dprev = NULL;
		s->dnext = ww->dirty;
		if (ww->dirty) ww->dirty->dprev = s;
		ww->dirty = s;
	}
}

static void dirty_unlink(wt_session *s) {
	wt_worker *ww = s->ww;
	if (!s->dirty) return;
	if (s->dprev) {
		s->dprev->dnext = s->dnext;
	} else {
		ww->dirty = s->dnext;
	}
	if (s->dnext) s->dnext->dprev = s->dprev;
	s->dirty = 0;
	s->dprev = s->dnext = NULL;
}

static void settle_timer_cb(hw_loop *loop, void *ud);

// A session that settling dirties again (conn_close or conn_wt_progress touch it while it is busy)
// is settled again at once, but only WT_SETTLE_RUNS times in one call: one that dirtied itself on
// every settle held its worker here for good, deaf to its loop and to the stop. What is left waits
// for the settle timer, the next millisecond.
static void settle_dirty(wt_worker *ww, uint64_t now_us) {
	uint32_t epoch = ++ww->settle_epoch;
	while (ww->dirty) {
		wt_session *s = ww->dirty;
		if (s->settle_epoch != epoch) {
			s->settle_epoch = epoch;
			s->settle_runs = 0;
		}
		if (++s->settle_runs > WT_SETTLE_RUNS) {
			if (!ww->settle_timer) ww->settle_timer = hw_loop_add_timer(ww->w->loop, 0, 0, settle_timer_cb, ww);
			return;
		}
		dirty_unlink(s);
		session_settle(s, now_us);
	}
}

static void settle_timer_cb(hw_loop *loop, void *ud) {
	wt_worker *ww = ud;
	ww->settle_timer = NULL;
	ww->in_io = 1;
	settle_dirty(ww, ww->dirty ? hw_now_us() : 0);
	ww->in_io = 0;
	tx_flush(ww);
}

// Mark the session for session_settle, and make sure one runs soon when no callback of this file
// is under way to do it at its end.
static void session_defer(wt_session *s) {
	session_touch(s);
	wt_worker *ww = s->ww;
	if (!ww->in_io && !ww->settle_timer) ww->settle_timer = hw_loop_add_timer(ww->w->loop, 0, 0, settle_timer_cb, ww);
}

static void wt_knet_raw_cleanup(wt_session *s) {
	if (s->knet_raw) {
		if (s->knet_raw->udp_fd >= 0) hw_loop_forget_fd(s->ww->w->loop, s->knet_raw->udp_fd);
		hw_knet_raw_session_free(s->knet_raw);
		free(s->knet_raw);
		s->knet_raw = NULL;
	}
	if (s->knet_br) {
		hw_knet_bridge_free(s->knet_br);
		free(s->knet_br);
		s->knet_br = NULL;
	}
	s->knet_raw_mode = 0;
}

typedef struct wt_game_rx_ctx {
	wt_session *s;
	int sent_any;
} wt_game_rx_ctx;

static int wt_knet_raw_dgram_cb(uint8_t route, const uint8_t *wire, size_t len, void *ud) {
	wt_game_rx_ctx *ctx = ud;
	if (route != HW_GAME_ROUTE_KNET && route != HW_GAME_ROUTE_RCC) return 0;
	if (len > HW_QUIC_MAX_DGRAM) return 0;
	if (hw_wt_send_datagram(ctx->s->wt, wire, len) == 0) ctx->sent_any = 1;
	return 0;
}

static void wt_knet_raw_udp_cb(hw_loop *loop, int fd, unsigned events, void *ud) {
	(void)loop;
	(void)fd;
	(void)events;
	wt_session *s = ud;
	if (!s || !s->knet_raw || !s->wt || s->quic_closing || s->refused) return;
	wt_game_rx_ctx ctx = {.s = s, .sent_any = 0};
	// Batched recvmmsg() drain (and UDP_GRO segment splitting when enabled) for unified knet/rcc routes.
	(void)hw_knet_raw_drain_server(s->knet_raw, wt_knet_raw_dgram_cb, &ctx, 64);
	if (ctx.sent_any) wt_conn_flush(s);
}

static void session_free(wt_session *s) {
	wt_worker *ww = s->ww;
	dirty_unlink(s);
	if (s->timer) hw_loop_cancel_timer(ww->w->loop, s->timer);
	if (s->q && s->counted) {
		hw_quic_stats st;
		hw_quic_get_stats(s->q, &st);
		HW_DEBUG("wt",
		         "%s: session over: %llu packets sent, %llu lost (%llu spurious), %llu received; srtt %llu us, "
		         "cwnd %llu, ssthresh %lld, %llu congestion events, %llu PTOs, %llu bytes acknowledged app-limited, "
		         "bandwidth %llu B/s, datagrams of %llu (%llu black holes), %s",
		         s->ip, (unsigned long long)st.packets_sent, (unsigned long long)st.packets_lost,
		         (unsigned long long)st.spurious_lost, (unsigned long long)st.packets_received,
		         (unsigned long long)st.srtt_us, (unsigned long long)st.cwnd,
		         st.ssthresh == UINT64_MAX ? -1LL : (long long)st.ssthresh, (unsigned long long)st.congestion_events,
		         (unsigned long long)st.ptos, (unsigned long long)st.acked_limited, (unsigned long long)st.bandwidth,
		         (unsigned long long)st.mds, (unsigned long long)st.pmtu_black_holes,
		         st.cipher == HW_TLS_CIPHER_AES128GCM ? "AES-128-GCM" : "ChaCha20-Poly1305");
		// The session's whole life, into this worker's sums for /stats.
		hw_worker_stats *ws = &ww->w->st;
		HW_WSTAT_ADD(ws->quic_sessions, 1);
		HW_WSTAT_ADD(ws->quic_packets_sent, st.packets_sent);
		HW_WSTAT_ADD(ws->quic_packets_received, st.packets_received);
		HW_WSTAT_ADD(ws->quic_packets_lost, st.packets_lost);
		HW_WSTAT_ADD(ws->quic_spurious_lost, st.spurious_lost);
		HW_WSTAT_ADD(ws->quic_bytes_sent, st.bytes_sent);
		HW_WSTAT_ADD(ws->quic_bytes_received, st.bytes_received);
		HW_WSTAT_ADD(ws->quic_congestion_events, st.congestion_events);
		HW_WSTAT_ADD(ws->quic_ptos, st.ptos);
		HW_WSTAT_ADD(ws->quic_srtt_us, st.srtt_us);
	}
	session_hs_done(s);
	if (ww->last_session == s) ww->last_session = NULL;
	for (size_t i = 0; i < s->ncids; i++) cid64_remove(&ww->cid64, s->cids[i], s);
	wt_knet_raw_cleanup(s);
	if (s->c) {
		hw_conn *c = s->c;
		s->c = NULL;
		c->wt = NULL;
		conn_close(c);
	}
	if (s->counted) HW_WSTAT_ADD(s->ww->w->st.wt_sessions_closed, 1);
	if (s->wt) hw_wt_free(s->wt);
	if (s->q) hw_quic_free(s->q);
	if (s->prev) {
		s->prev->next = s->next;
	} else {
		ww->sessions = s->next; // every session is on the list from the moment it exists
	}
	if (s->next) s->next->prev = s->prev;
	free(s);
}

static void session_timer_cb(hw_loop *loop, void *ud) {
	wt_session *s = ud;
	wt_worker *ww = s->ww;
	s->timer = NULL;
	uint64_t now = hw_now_us();
	ww->in_io = 1;
	if (now >= hw_quic_timeout_us(s->q)) {
		s->busy++;
		hw_quic_on_timeout_us(s->q, now);
		s->busy--;
	}
	session_settle(s, now);
	settle_dirty(ww, now);
	ww->in_io = 0;
	tx_flush(ww);
}

// One timer per session, at the earliest of QUIC's deadline, the handshake's expiry and a refusal's
// close. A timer that is already due no later than that is left alone: when it fires early it
// finds nothing due and is armed again, which is cheaper than moving it on every packet. It is a
// microsecond timer: QUIC's deadline is often the pacer's next release, a few hundred
// microseconds away (the session's own deadlines are milliseconds, made microseconds here).
static void session_arm(wt_session *s, uint64_t now_us) {
	uint64_t at = hw_quic_timeout_us(s->q);
	if (at != UINT64_MAX) at = (at + WT_TIMER_GRID_US - 1) / WT_TIMER_GRID_US * WT_TIMER_GRID_US;
	uint64_t hs_end = (s->created_ms + WT_HS_EXPIRY_MS) * 1000;
	if (!s->established && hs_end < at) at = hs_end;
	if (s->refused && !s->quic_closing && s->refuse_at * 1000 < at) at = s->refuse_at * 1000;
	if (s->close_by && !s->quic_closing && s->close_by * 1000 < at) at = s->close_by * 1000;
	if (s->close_pending && !s->quic_closing && s->capsule_at * 1000 < at) at = s->capsule_at * 1000;
	if (at == UINT64_MAX) return;
	if (s->timer && s->timer_at <= at) return;
	hw_loop *loop = s->ww->w->loop;
	if (s->timer) hw_loop_cancel_timer(loop, s->timer);
	s->timer = hw_loop_add_timer_us(loop, at > now_us ? at - now_us : 0, 0, session_timer_cb, s);
	s->timer_at = at;
}

static void session_quic_close(wt_session *s, uint64_t code, const char *reason) {
	if (s->quic_closing) return;
	s->quic_closing = 1;
	s->busy++;
	hw_quic_close(s->q, code, reason);
	s->busy--;
}

// Everything a callback asked for, now that no call into the stack is under way; then the output,
// the timer, and the session's end once QUIC has drained it.
static void session_settle(wt_session *s, uint64_t now_us) {
	if (s->busy) {
		session_touch(s);
		return;
	}
	s->busy++;
	uint64_t now = now_us / 1000;
	if (s->paused && !s->pause_want) {
		s->paused = 0;
		hw_wt_pause(s->wt, 0); // may hand over packets it held, and the connection may close on them
	}
	if (s->release_want) {
		s->release_want = 0;
		hw_wt_release(s->wt); // the lanes held until the INFO was done, likewise
	}
	if (s->c && !s->opened && hw_wt_ready(s->wt)) {
		s->opened = 1;
		conn_wt_open(s->c);
	}
	if (s->c) {
		size_t q = hw_wt_queued(s->wt);
		if (q < s->last_queued) s->c->wrote = 1; // what conn_sweep takes for a client that reads
		s->last_queued = q;
		conn_wt_progress(s->c);
	}
	if (s->c && s->wisp_ended && !s->pause_want && !s->paused) {
		// Every packet before the lane's end has been handed over (none is held while the session
		// reads), as a WebSocket's EOF comes after its last frame: the connection closes as it
		// would at that EOF, and the session with it. Any lane: a Wisp stream on it is cut off.
		HW_DEBUG("wt", "%s: the client ended a lane", s->ip);
		conn_close(s->c); // wt_conn_detach: close_pending, just below
	}
	if (s->close_pending && (s->quic_closing || hw_quic_queued(s->q) == 0 || now >= s->capsule_at)) {
		s->close_pending = 0;
		if (!s->quic_closing) {
			// A Wisp close reason (conn.c records the stream-0 CLOSE's) is named in the capsule too.
			const char *why = s->close_code && s->close_code < 0x100 ? hw_close_reason_str((uint8_t)s->close_code) : "";
			hw_wt_close(s->wt, s->close_code, why);
			s->close_by = now + WT_CLOSE_MS;
		}
	}
	if (s->close_by && !s->quic_closing && now >= s->close_by) {
		HW_DEBUG("wt", "%s: no answer to the session's close in %d ms", s->ip, WT_CLOSE_MS);
		session_quic_close(s, HW_H3_NO_ERROR, "");
	}
	if (s->refused && !s->quic_closing && (hw_quic_queued(s->q) == 0 || now >= s->refuse_at)) {
		session_quic_close(s, HW_H3_NO_ERROR, s->refuse_reason ? s->refuse_reason : "refused");
	}
	s->busy--;
	if (s->busy) return; // settled from inside a callback after all: the outer call finishes
	if (!s->established && now >= s->created_ms + WT_HS_EXPIRY_MS) {
		HW_DEBUG("wt", "%s: handshake not complete after %d ms, dropped", s->ip, WT_HS_EXPIRY_MS);
		session_free(s);
		return;
	}
	session_output(s, now_us);
	if (hw_quic_is_drained(s->q)) {
		session_free(s);
		return;
	}
	session_arm(s, now_us);
}

// ---- QUIC callbacks (inside hw_quic_input / hw_quic_on_timeout: record, do not free)

static void q_established(void *ud) {
	wt_session *s = ud;
	s->established = 1;
	session_hs_done(s);
	if (s->wt) hw_wt_on_established(s->wt);
}

static void q_stream_data(void *ud, uint64_t id, const uint8_t *data, size_t len, int fin) {
	wt_session *s = ud;
	if (s->wt) hw_wt_on_stream_data(s->wt, id, data, len, fin);
}

static void q_stream_reset(void *ud, uint64_t id, uint64_t app_error) {
	wt_session *s = ud;
	if (s->wt) hw_wt_on_stream_reset(s->wt, id, app_error);
}

static void q_stream_stop(void *ud, uint64_t id, uint64_t app_error) {
	wt_session *s = ud;
	if (s->wt) hw_wt_on_stream_stop(s->wt, id, app_error);
}

static void q_stream_writable(void *ud, uint64_t id) {
	wt_session *s = ud;
	if (s->wt) hw_wt_on_stream_writable(s->wt, id);
}

static void q_datagram(void *ud, const uint8_t *data, size_t len) {
	wt_session *s = ud;
	if (s->wt) hw_wt_on_datagram(s->wt, data, len);
}

static void q_cid(void *ud, const uint8_t cid[HW_QUIC_CID_LEN], int retire) {
	wt_session *s = ud;
	wt_worker *ww = s->ww;
	uint64_t k = cid64_load(cid);
	if (retire) {
		if (ww->last_session == s && ww->last_cid == k) ww->last_session = NULL;
		cid64_remove(&ww->cid64, k, s);
		for (size_t i = 0; i < s->ncids; i++) {
			if (s->cids[i] == k) {
				s->cids[i] = s->cids[--s->ncids];
				break;
			}
		}
		return;
	}
	if (s->ncids >= WT_SESSION_CIDS_MAX) return;
	// A CID is 7 random bytes behind the worker's index: one that is already taken is a coincidence
	// the connection survives without (it has others), never a reason to take it over.
	if (cid64_put(&ww->cid64, k, s) != 0) return;
	s->cids[s->ncids++] = k;
}

static void q_closed(void *ud, uint64_t error, int app, const char *reason) {
	wt_session *s = ud;
	s->quic_closing = 1;
	HW_DEBUG("wt", "%s: QUIC closed (%s 0x%llx)", s->ip, app ? "application" : "transport", (unsigned long long)error);
	(void)reason;                      // the peer's words: not for the log
	if (s->wt) hw_wt_on_closed(s->wt); // which ends the session, and w_session_closed the connection
	if (s->c) {
		hw_conn *c = s->c;
		s->c = NULL;
		c->wt = NULL;
		conn_close(c);
	}
	session_touch(s);
}

// ---- hw_wt callbacks

static int wt_route_ok(const hw_server_config *cfg, const char *authority, const char *path) {
	if (cfg->webtransport_path_count == 0) return 1;
	for (int i = 0; i < cfg->webtransport_path_count; i++) {
		if (hw_wt_route_match(cfg->webtransport_paths[i].host, cfg->webtransport_paths[i].path, authority, path)) {
			return 1;
		}
	}
	return 0;
}

static void wt_u64_to_dec(char out[24], uint64_t v) {
	char tmp[24];
	size_t n = 0;
	do {
		tmp[n++] = (char)('0' + (v % 10));
		v /= 10;
	} while (v != 0);
	for (size_t i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
	out[n] = '\0';
}

static int wt_path_is(const char *target, const char *path) {
	if (!target) return 0;
	size_t n = strlen(path);
	return strncmp(target, path, n) == 0 && (target[n] == '\0' || target[n] == '?');
}

static int w_http_request(void *ud, uint64_t stream_id, const hw_h3_http_req *req) {
	wt_session *s = ud;
	hw_worker *w = s->ww->w;
	const hw_site *site = NULL;
	const hw_site_route *route = NULL;
	if (w->sites && w->sites->count > 0) {
		site = hw_site_match_host(w->sites, req->authority);
		if (w->server->edge_byod && req->authority && req->authority[0] && (!site || site->catch_all)) {
			char target[HW_BYOD_SITE_MAX];
			if (hw_byod_resolve(w->server->edge_byod, req->authority, target, sizeof(target)) == 0) {
				const char *mapped_host = NULL;
				if (strcmp(target, "fracital") == 0) {
					mapped_host = "fracit.al";
				} else if (strcmp(target, "stomp") == 0) {
					mapped_host = "stomp.fracit.al";
				} else if (strcmp(target, "holy") == 0) {
					mapped_host = "holyunb.locker";
				} else if (strcmp(target, "abstract") == 0) {
					mapped_host = "abstracteducation.loan";
				} else if (strcmp(target, "splash") == 0) {
					mapped_host = "splash.internal";
				} else if (strcmp(target, "achroma") == 0) {
					mapped_host = "achromaon.top";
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
					const hw_site *byod_site = hw_site_match_host(w->sites, mapped_host);
					if (byod_site && !byod_site->catch_all) site = byod_site;
				}
			}
		}
		if (site) route = hw_site_match_route(site, req->path);
	}
	if (site && req->path && strncmp(req->path, "/.well-known/acme-challenge/", 28) != 0) {
		socklen_t acl_pl = 0;
		const struct sockaddr *acl_peer = hw_quic_peer(s->q, &acl_pl);
		if (!hw_site_ip_allowed(site, acl_peer)) {
			static const char body[] = "forbidden: private service (wireguard/lan only)\n";
			const char *hn[] = {"content-type", "cache-control"};
			const char *hv[] = {"text/plain; charset=utf-8", "no-store"};
			hw_wt_h3_respond(s->wt, stream_id, 403, hn, hv, 2, (const uint8_t *)body, sizeof(body) - 1);
			session_touch(s);
			return 1;
		}
	}
	const int is_get = req->method && strcmp(req->method, "GET") == 0;
	const int is_head = req->method && strcmp(req->method, "HEAD") == 0;
	const int is_options = req->method && strcmp(req->method, "OPTIONS") == 0;
	int exact_override = (route && route->match == HW_ROUTE_EXACT);
	if (!exact_override && (is_get || is_head)) {
		if (wt_path_is(req->path, "/webtransport.json")) {
			char body[512];
			size_t n = wt_json(w, body, sizeof(body));
			const char *hn[] = {"content-type", "cache-control", "access-control-allow-origin"};
			const char *hv[] = {"application/json", "no-store", "*"};
			hw_wt_h3_respond(s->wt, stream_id, 200, hn, hv, 3, is_head ? NULL : (const uint8_t *)body, is_head ? 0 : n);
			session_touch(s);
			return 1;
		}
		if (wt_path_is(req->path, "/health")) {
			static const char ok[] = "{\"status\":\"ok\"}\n";
			const char *hn[] = {"content-type"};
			const char *hv[] = {"application/json"};
			hw_wt_h3_respond(s->wt, stream_id, 200, hn, hv, 1, is_head ? NULL : (const uint8_t *)ok,
			                 is_head ? 0 : sizeof(ok) - 1);
			session_touch(s);
			return 1;
		}
	}
	if (!site) return 0;

	const char *hnames[80];
	const char *hvals[80];
	size_t nh = 0;
	char custom_lower[HW_SITE_MAX_HEADERS][64];
	char route_custom_lower[HW_SITE_MAX_HEADERS][64];
	char clen_buf[32], crange_buf[96];

	// Helper macro to push a non-empty HTTP/3 lowercase response header.
#define H3_PUSH(k, v)               \
	do {                            \
		const char *_v = (v);       \
		if (_v && *_v && nh < 80) { \
			hnames[nh] = (k);       \
			hvals[nh] = _v;         \
			nh++;                   \
		}                           \
	} while (0)

	const int rcount = (route && route->headers) ? route->header_count : 0;
#define H3_ROUTE_HAS(nm) (rcount > 0 && hw_site_route_has_header(route, (nm)))
	if (!H3_ROUTE_HAS("Cross-Origin-Opener-Policy")) {
		H3_PUSH("cross-origin-opener-policy", site->coop);
	}
	if (!H3_ROUTE_HAS("Cross-Origin-Embedder-Policy")) {
		H3_PUSH("cross-origin-embedder-policy", site->coep);
	}
	if (!H3_ROUTE_HAS("Cross-Origin-Resource-Policy")) {
		H3_PUSH("cross-origin-resource-policy", site->corp);
	}
	if (!H3_ROUTE_HAS("Strict-Transport-Security")) {
		H3_PUSH("strict-transport-security", site->hsts);
	}
	if (!H3_ROUTE_HAS("Content-Security-Policy")) {
		H3_PUSH("content-security-policy", site->csp);
	}
	if (!H3_ROUTE_HAS("Referrer-Policy")) {
		H3_PUSH("referrer-policy", site->referrer_policy);
	}
	if (!H3_ROUTE_HAS("X-Frame-Options")) {
		H3_PUSH("x-frame-options", site->x_frame_options);
	}
	if (!H3_ROUTE_HAS("X-Content-Type-Options")) {
		H3_PUSH("x-content-type-options", site->x_content_type_options);
	}
	int route_has_acao = H3_ROUTE_HAS("Access-Control-Allow-Origin");
	if (site->cors_origin[0]) {
		if (!route_has_acao) {
			int need_vary = 0;
			const char *acao = hw_site_resolve_cors_origin(site, req->origin, &need_vary);
			if (acao) H3_PUSH("access-control-allow-origin", acao);
			if (need_vary) H3_PUSH("vary", "Origin");
		}
		if (is_options) {
			if (!H3_ROUTE_HAS("Access-Control-Allow-Methods")) {
				H3_PUSH("access-control-allow-methods", site->cors_methods);
			}
			if (!H3_ROUTE_HAS("Access-Control-Allow-Headers")) {
				H3_PUSH("access-control-allow-headers", site->cors_headers);
			}
			if (!H3_ROUTE_HAS("Access-Control-Max-Age")) {
				H3_PUSH("access-control-max-age", "86400");
			}
		}
	}
#undef H3_ROUTE_HAS
	for (int i = 0; i < site->header_count && nh < 70; i++) {
		if (rcount > 0 && hw_site_route_has_header(route, site->headers[i].name)) continue;
		size_t nl = strlen(site->headers[i].name);
		if (nl >= sizeof(custom_lower[i])) nl = sizeof(custom_lower[i]) - 1;
		for (size_t j = 0; j < nl; j++) custom_lower[i][j] = (char)tolower((unsigned char)site->headers[i].name[j]);
		custom_lower[i][nl] = '\0';
		H3_PUSH(custom_lower[i], site->headers[i].value);
	}
	for (int i = 0; i < rcount && nh < 70; i++) {
		size_t nl = strlen(route->headers[i].name);
		if (nl >= sizeof(route_custom_lower[i])) nl = sizeof(route_custom_lower[i]) - 1;
		for (size_t j = 0; j < nl; j++) {
			route_custom_lower[i][j] = (char)tolower((unsigned char)route->headers[i].name[j]);
		}
		route_custom_lower[i][nl] = '\0';
		H3_PUSH(route_custom_lower[i], route->headers[i].value);
	}

	int route_static_cors = route && route->action == HW_ACTION_STATIC && route_has_acao;
	if (is_options && (site->cors_origin[0] || route_static_cors)) {
		hw_wt_h3_respond(s->wt, stream_id, 204, hnames, hvals, nh, NULL, 0);
		session_touch(s);
		return 1;
	}
	if (route && route->action == HW_ACTION_PROXY) {
		// HTTP/3 does not reverse-proxy upstream HTTP; answer 421 Misdirected Request with
		// alt-svc: clear and the site's CORS/security headers so browsers clear H3 and retry
		// over TCP without tripping a CORS failure on a bare 421.
		H3_PUSH("alt-svc", "clear");
		hw_wt_h3_respond(s->wt, stream_id, 421, hnames, hvals, nh, NULL, 0);
		session_touch(s);
		return 1;
	}
	if (route && route->action == HW_ACTION_REDIRECT) {
		char loc_buf[2048];
		if (hw_site_expand_redirect(route->target, req->authority, req->path, "https", loc_buf, sizeof(loc_buf)) != 0) {
			H3_PUSH("content-type", "text/plain; charset=utf-8");
			hw_wt_h3_respond(s->wt, stream_id, 400, hnames, hvals, nh, (const uint8_t *)"invalid redirect target\n",
			                 24);
			session_touch(s);
			return 1;
		}
		H3_PUSH("location", loc_buf);
		hw_wt_h3_respond(s->wt, stream_id, route->status_code, hnames, hvals, nh, NULL, 0);
		session_touch(s);
		return 1;
	}
	if (route && route->action == HW_ACTION_STATUS) {
		H3_PUSH("content-type", "text/plain; charset=utf-8");
		hw_wt_h3_respond(s->wt, stream_id, route->status_code, hnames, hvals, nh, (const uint8_t *)route->target,
		                 strlen(route->target));
		session_touch(s);
		return 1;
	}
	if (route && (route->action == HW_ACTION_WISP || route->action == HW_ACTION_KRUNK_RAW_UDP)) {
		const hw_server *srv = s->ww->w->server;
		if (route->action == HW_ACTION_WISP && srv->cfg.serve_webclient && (is_get || is_head) &&
		    (strcmp(req->path, "/") == 0 || strncmp(req->path, "/?", 2) == 0)) {
			const uint8_t *page = srv->webclient_page ? srv->webclient_page : hw_webclient_html;
			size_t page_len = srv->webclient_page ? srv->webclient_page_len : hw_webclient_html_len;
			H3_PUSH("content-type", "text/html; charset=utf-8");
			hw_wt_h3_respond(s->wt, stream_id, 200, hnames, hvals, nh, is_head ? NULL : page, is_head ? 0 : page_len);
			session_touch(s);
			return 1;
		}
		H3_PUSH("alt-svc", "clear");
		H3_PUSH("content-type", "text/plain; charset=utf-8");
		hw_wt_h3_respond(s->wt, stream_id, 426, hnames, hvals, nh,
		                 is_head ? NULL : (const uint8_t *)"websocket upgrade required\n", is_head ? 0 : 27);
		session_touch(s);
		return 1;
	}
	// Dispatch in-process C11 app modules (`use wispbaby;`, `use stomp;`, `use holyunblocker;`,
	// etc.) over HTTP/3 before static file lookup, with verified QUIC peer IP in `client_ip`.
	// Non-GET/HEAD requests (POST/PUT/DELETE carrying headers/bodies) return 0 so HTTP/3 emits
	// 421 Misdirected Request + alt-svc: clear and clients retry over TCP with full headers/bodies.
	if (site->apps && hw_app_registry_count(site->apps) > 0 && req->path) {
		if ((req->method && !is_get && !is_head) || strncmp(req->path, "/api/", 5) == 0 || strncmp(req->path, "/identity", 9) == 0 ||
		    strncmp(req->path, "/notifications", 14) == 0 || strncmp(req->path, "/alive", 6) == 0 ||
		    strncmp(req->path, "/sends", 6) == 0 || strncmp(req->path, "/icons/", 7) == 0 ||
		    strncmp(req->path, "/attachments/", 13) == 0 || strncmp(req->path, "/invite", 7) == 0 ||
		    strncmp(req->path, "/css/vaultwarden.css", 20) == 0) {
			H3_PUSH("alt-svc", "clear");
			hw_wt_h3_respond(s->wt, stream_id, 421, hnames, hvals, nh, NULL, 0);
			session_touch(s);
			return 1;
		}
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
		hw_app_http_req areq;
		memset(&areq, 0, sizeof(areq));
		areq.method = req->method ? req->method : "GET";
		areq.path = app_path;
		areq.query = app_query;
		areq.host = req->authority;
		areq.client_ip = s->ip;

		hw_app_http_resp aresp;
		hw_app_http_resp_init(&aresp);
		int handled = hw_app_registry_dispatch_http(site->apps, &areq, &aresp);
		if (handled < 0) {
			H3_PUSH("content-type", "application/json; charset=utf-8");
			hw_wt_h3_respond(s->wt, stream_id, 500, hnames, hvals, nh,
			                 is_head ? NULL : (const uint8_t *)"{\"error\":\"internal error\"}\n", is_head ? 0 : 27);
			hw_app_http_resp_free(&aresp);
			session_touch(s);
			return 1;
		}
		if (handled == 1) {
			char extra_names[HW_APP_MAX_HEADERS][64];
			if (aresp.content_type[0] && !strchr(aresp.content_type, '\r') && !strchr(aresp.content_type, '\n')) {
				H3_PUSH("content-type", aresp.content_type);
			}
			for (size_t i = 0; i < aresp.extra_header_count; i++) {
				const char *hline = aresp.extra_headers[i];
				if (strchr(hline, '\r') || strchr(hline, '\n')) continue;
				const char *colon = strchr(hline, ':');
				if (!colon) continue;
				size_t nl = (size_t)(colon - hline);
				if (nl == 0 || nl >= sizeof(extra_names[0])) continue;
				for (size_t k = 0; k < nl; k++) {
					extra_names[i][k] = (char)tolower((unsigned char)hline[k]);
				}
				extra_names[i][nl] = '\0';
				const char *v = colon + 1;
				while (*v == ' ' || *v == '\t') v++;
				H3_PUSH(extra_names[i], v);
			}
			// A file-backed response (roblox_portal, roblox_web, roblox_krunk serve their
			// static assets through resp->file_fd) has no in-memory body: the body lives in
			// the open file. Sending aresp.body here shipped a 200 with an empty body over
			// HTTP/3, which is what blanked every page in Chrome (Chrome negotiates h3 via
			// Alt-Svc). Read the file so the DATA frame carries the real bytes.
			const uint8_t *h3_body = aresp.body;
			size_t h3_body_len = aresp.body_len;
			uint8_t *h3_file_buf = NULL;
			int h3_file_heap = 0;
			if (!is_head && aresp.file_fd >= 0 && aresp.file_size > 0) {
				if (aresp.file_size > WT_H3_STATIC_READ_MAX) {
					// Fall back to HTTP/1.1 zero-copy sendfile for very large files so the
					// QUIC worker never stalls on a huge synchronous read or heap alloc.
					hw_app_http_resp_free(&aresp);
					return 0;
				}
				size_t flen = (size_t)aresp.file_size;
				if (flen <= HW_WT_SCRATCH_LEN && s->ww->pkt) {
					h3_file_buf = s->ww->pkt;
				} else {
					h3_file_buf = malloc(flen);
					h3_file_heap = 1;
				}
				if (!h3_file_buf) {
					hw_app_http_resp_free(&aresp);
					hw_wt_h3_respond(s->wt, stream_id, 503, NULL, NULL, 0, (const uint8_t *)"service unavailable\n",
					                 20);
					session_touch(s);
					return 1;
				}
				size_t got = 0;
				while (got < flen) {
					ssize_t nr = read(aresp.file_fd, h3_file_buf + got, flen - got);
					if (nr < 0 && errno == EINTR) continue;
					if (nr <= 0) break;
					got += (size_t)nr;
				}
				h3_body = h3_file_buf;
				h3_body_len = got;
			}
			char h3_cl_buf[32];
			if (is_head && aresp.has_head_len && aresp.body_len == 0) {
				wt_u64_to_dec(h3_cl_buf, (uint64_t)aresp.head_content_length);
				H3_PUSH("content-length", h3_cl_buf);
			}
			hw_wt_h3_respond(s->wt, stream_id, aresp.status, hnames, hvals, nh, is_head ? NULL : h3_body,
			                 is_head ? 0 : h3_body_len);
			if (h3_file_heap) free(h3_file_buf);
			hw_app_http_resp_free(&aresp);
			session_touch(s);
			return 1;
		}
		hw_app_http_resp_free(&aresp);
	}
	hw_static_target target;
	hw_asset_cache *ac = NULL;
	hw_asset_entry *cached = NULL;
	char cache_key[512] = "";
	size_t cache_key_len = 0;
	uint64_t cache_now_ms = 0;
	const char *accept_enc = req->range ? NULL : req->accept_encoding;
	if (site->mode == HW_SITE_NEXTJS && site->nextjs) {
		const char *qmark = strchr(req->path, '?');
		hw_js_request jreq;
		memset(&jreq, 0, sizeof(jreq));
		jreq.method = req->method;
		jreq.path = req->path;
		jreq.query = qmark ? qmark + 1 : NULL;
		jreq.host = req->authority;
		jreq.client_ip = s->ip;

		hw_js_response jresp;
		hw_js_response_init(&jresp);
		char nj_err[256] = "";
		int nj_rc = hw_nextjs_handle_http(site->nextjs, &jreq, accept_enc, &target, &jresp, nj_err, sizeof(nj_err));
		if (nj_rc == HW_NEXTJS_BAD_PATH) {
			hw_js_response_free(&jresp);
			hw_wt_h3_respond(s->wt, stream_id, 400, hnames, hvals, nh, (const uint8_t *)"bad path\n", 9);
			session_touch(s);
			return 1;
		}
		if (nj_rc == HW_NEXTJS_ERROR) {
			hw_js_response_free(&jresp);
			hw_wt_h3_respond(s->wt, stream_id, 500, hnames, hvals, nh,
			                 (const uint8_t *)"{\"error\":\"nextjs runtime error\"}\n", 33);
			session_touch(s);
			return 1;
		}
		if (nj_rc == HW_NEXTJS_DYNAMIC) {
			char extra_names[HW_JS_MAX_HEADERS][64];
			if (jresp.content_type[0]) H3_PUSH("content-type", jresp.content_type);
			if (jresp.cache_control[0]) H3_PUSH("cache-control", jresp.cache_control);
			for (size_t i = 0; i < jresp.extra_header_count; i++) {
				size_t nl = strlen(jresp.extra_headers[i].name);
				if (nl == 0 || nl >= sizeof(extra_names[0])) continue;
				for (size_t k = 0; k < nl; k++) {
					extra_names[i][k] = (char)tolower((unsigned char)jresp.extra_headers[i].name[k]);
				}
				extra_names[i][nl] = '\0';
				H3_PUSH(extra_names[i], jresp.extra_headers[i].value);
			}
			hw_wt_h3_respond(s->wt, stream_id, jresp.status, hnames, hvals, nh, is_head ? NULL : jresp.body,
			                 is_head ? 0 : jresp.body_len);
			hw_js_response_free(&jresp);
			session_touch(s);
			return 1;
		}
		hw_js_response_free(&jresp);
		if (nj_rc == HW_NEXTJS_NOT_FOUND || target.fd < 0) {
			H3_PUSH("content-type", "text/plain; charset=utf-8");
			hw_wt_h3_respond(s->wt, stream_id, 404, hnames, hvals, nh, (const uint8_t *)"not found\n", 10);
			session_touch(s);
			return 1;
		}
		goto serve_h3_static;
	}
	if (!is_head && !is_get) {
		H3_PUSH("allow", "GET, HEAD, OPTIONS");
		hw_wt_h3_respond(s->wt, stream_id, 405, hnames, hvals, nh, (const uint8_t *)"method not allowed\n", 19);
		session_touch(s);
		return 1;
	}

	ac = w->sites ? hw_site_table_asset_cache(w->sites) : NULL;
	if (ac && req->path) {
		const char *enc_pref = hw_site_enc_pref(accept_enc);
		cache_key_len = hw_asset_normalize_key(site->name, req->path, enc_pref, cache_key, sizeof(cache_key));
		if (cache_key_len > 0) {
			cache_now_ms = hw_loop_now_us(w->loop) / 1000;
			cached = hw_asset_cache_get(ac, cache_key, cache_now_ms);
		}
	}
	if (cached && route && route->etag_sha256 && cached->etag[0] != '"') {
		hw_asset_entry_unref(cached);
		cached = NULL;
	}
	const char *etag = NULL;
	if (cached) {
		target.status = 200;
		target.fd = -1;
		target.size = cached->len;
		target.mtime = cached->mtime;
		etag = cached->etag;
		target.content_type = cached->content_type;
		target.content_encoding = cached->content_encoding[0] ? cached->content_encoding : NULL;
		target.cache_control = cached->cache_control[0] ? cached->cache_control : NULL;
		target.vary_encoding = 1;
	} else {
		const char *subroot = (route && route->action == HW_ACTION_STATIC && route->target[0]) ? route->target : NULL;
		const char *req_path = req->path;
		char stripped_path[4096];
		if (subroot && route->pattern[0] && strcmp(route->pattern, "/") != 0) {
			size_t plen = route->pattern_len ? route->pattern_len : strlen(route->pattern);
			if (strncmp(req->path, route->pattern, plen) == 0) {
				const char *rest = req->path + plen;
				size_t rlen = strlen(rest);
				size_t lead = (rest[0] == '/') ? 0u : 1u;
				if (lead + rlen < sizeof(stripped_path)) {
					if (lead) stripped_path[0] = '/';
					memcpy(stripped_path + lead, rest, rlen + 1u);
					req_path = stripped_path;
				}
			}
		}
		if (hw_site_resolve_file(site, subroot, req_path, accept_enc, route ? route->cache_control : NULL, &target) !=
		    0) {
			hw_wt_h3_respond(s->wt, stream_id, 400, hnames, hvals, nh, (const uint8_t *)"bad path\n", 9);
			session_touch(s);
			return 1;
		}
		if (route && route->etag_sha256 && target.status == 200 && target.fd >= 0) {
			hw_static_apply_sha256_etag(&target);
		}
		etag = target.etag;
	}
serve_h3_static:
	if (!cached && !etag) etag = target.etag;
	if (!cached && target.fd < 0) {
		H3_PUSH("content-type", "text/plain; charset=utf-8");
		hw_wt_h3_respond(s->wt, stream_id, 404, hnames, hvals, nh, (const uint8_t *)"not found\n", 10);
		session_touch(s);
		return 1;
	}
	if (target.status == 200 && hw_etag_matches(req->if_none_match, etag)) {
		if (target.fd >= 0) close(target.fd);
		hw_asset_entry_unref(cached);
		H3_PUSH("etag", etag);
		H3_PUSH("cache-control", target.cache_control ? target.cache_control : "public, max-age=0");
		H3_PUSH("vary", "Accept-Encoding");
		hw_wt_h3_respond(s->wt, stream_id, 304, hnames, hvals, nh, NULL, 0);
		session_touch(s);
		return 1;
	}

	uint64_t off = 0, len = target.size;
	int status = target.status;
	if (status == 200 && req->range) {
		uint64_t rstart = 0, rend = 0;
		int rr = hw_parse_byte_range(req->range, target.size, &rstart, &rend);
		if (rr < 0) {
			if (target.fd >= 0) close(target.fd);
			hw_asset_entry_unref(cached);
			memcpy(crange_buf, "bytes */", 8);
			wt_u64_to_dec(crange_buf + 8, target.size);
			H3_PUSH("content-range", crange_buf);
			hw_wt_h3_respond(s->wt, stream_id, 416, hnames, hvals, nh, NULL, 0);
			session_touch(s);
			return 1;
		}
		if (rr == 1) {
			status = 206;
			off = rstart;
			len = rend - rstart + 1;
			memcpy(crange_buf, "bytes ", 6);
			char *cp = crange_buf + 6;
			wt_u64_to_dec(cp, rstart);
			cp += strlen(cp);
			*cp++ = '-';
			wt_u64_to_dec(cp, rend);
			cp += strlen(cp);
			*cp++ = '/';
			wt_u64_to_dec(cp, target.size);
			H3_PUSH("content-range", crange_buf);
		}
	}

	wt_u64_to_dec(clen_buf, len);
	H3_PUSH("content-type", target.content_type);
	H3_PUSH("content-length", clen_buf);
	H3_PUSH("accept-ranges", "bytes");
	H3_PUSH("etag", etag);
	H3_PUSH("cache-control", target.cache_control ? target.cache_control : "public, max-age=0");
	H3_PUSH("content-encoding", target.content_encoding);
	H3_PUSH("vary", "Accept-Encoding");
#undef H3_PUSH

	if (cached) {
		const uint8_t *cbody = (!is_head && len > 0) ? (cached->data + off) : NULL;
		size_t cblen = (!is_head && len > 0) ? (size_t)len : 0;
		hw_wt_h3_respond(s->wt, stream_id, status, hnames, hvals, nh, cbody, cblen);
		hw_asset_entry_unref(cached);
		HW_WSTAT_ADD(w->st.http_replies, 1);
		session_touch(s);
		return 1;
	}

	uint8_t *body = NULL;
	int body_heap = 0;
	size_t blen = 0;
	if (!is_head && len > 0) {
		if (len > WT_H3_STATIC_READ_MAX) {
			close(target.fd);
			// Fall back to HTTP/1.1 zero-copy sendfile for very large cold misses (>32 MiB) so
			// the QUIC worker thread never stalls on huge synchronous file reads or heap allocs.
			return 0;
		}
		if (len <= HW_WT_SCRATCH_LEN && s->ww->pkt) {
			body = s->ww->pkt;
		} else {
			body = malloc((size_t)len);
			body_heap = 1;
		}
		if (!body) {
			close(target.fd);
			hw_wt_h3_respond(s->wt, stream_id, 503, NULL, NULL, 0, (const uint8_t *)"service unavailable\n", 20);
			session_touch(s);
			return 1;
		}
		if (off > 0) (void)lseek(target.fd, (off_t)off, SEEK_SET);
		size_t got = 0;
		while (got < (size_t)len) {
			ssize_t nr = read(target.fd, body + got, (size_t)len - got);
			if (nr < 0 && errno == EINTR) continue;
			if (nr <= 0) break;
			got += (size_t)nr;
		}
		blen = got;
		wt_u64_to_dec(clen_buf, blen);
		if (ac && cache_key_len > 0 && target.status == 200 && off == 0 && blen == target.size &&
		    target.size <= WT_H3_ASSET_CACHE_MAX) {
			(void)hw_asset_cache_put(ac, cache_key, body, blen, target.etag, target.content_type,
			                         target.content_encoding ? target.content_encoding : "",
			                         target.cache_control ? target.cache_control : "public, max-age=0", target.mtime,
			                         cache_now_ms);
		}
	} else if (!is_head && ac && cache_key_len > 0 && target.status == 200 && target.size == 0) {
		(void)hw_asset_cache_put(ac, cache_key, NULL, 0, target.etag, target.content_type,
		                         target.content_encoding ? target.content_encoding : "",
		                         target.cache_control ? target.cache_control : "public, max-age=0", target.mtime,
		                         cache_now_ms);
	}
	close(target.fd);
	hw_wt_h3_respond(s->wt, stream_id, status, hnames, hvals, nh, body, blen);
	if (body_heap) free(body);
	HW_WSTAT_ADD(w->st.http_replies, 1);
	session_touch(s);
	return 1;
}

static int w_session_request(void *ud, const hw_wt_request *req, const char **protocol_out) {
	wt_session *s = ud;
	hw_server *srv = s->ww->w->server;
	if (s->c || s->knet_raw_mode || s->refused) return 400; // one session per connection
	// Check if this WebTransport CONNECT targets a site's 0-byte `krunk_raw_udp` route (e.g.
	// https://play.krunk.io/knet/?port=21017). Admits directly with 200 OK and routes QUIC
	// DATAGRAMs 1:1 through hw_knet_raw_session (plus optional 2-byte bidi lobby switch).
	int site_wisp_ok = 0;
	if (s->ww->w->sites && req->authority && req->path) {
		const hw_site *site = hw_site_match_host(s->ww->w->sites, req->authority);
		const hw_site_route *route = site ? hw_site_match_route(site, req->path) : NULL;
		if (route && route->action == HW_ACTION_KRUNK_RAW_UDP) {
			uint16_t target_port = 0;
			if (hw_knet_parse_port_query(req->path, &target_port) != 0 || target_port < route->raw_port_lo ||
			    target_port > route->raw_port_hi) {
				s->refused = 1;
				s->refuse_at = hw_now_ms() + WT_REFUSE_MS;
				session_touch(s);
				return 403;
			}
			hw_knet_bridge *br = calloc(1, sizeof(*br));
			hw_knet_raw_session *rs = calloc(1, sizeof(*rs));
			if (!br || !rs) {
				free(br);
				free(rs);
				s->refused = 1;
				s->refuse_at = hw_now_ms() + WT_REFUSE_MS;
				return 503;
			}
			hw_knet_bridge_init(br);
			hw_knet_bridge_allow_range(br, route->raw_port_lo, route->raw_port_hi);
			if (hw_knet_raw_session_init(rs, br, route->target, target_port, s->ip, (uint64_t)(uintptr_t)s) != 0 ||
			    hw_loop_add_fd(s->ww->w->loop, rs->udp_fd, HW_EV_READ, wt_knet_raw_udp_cb, s) != 0) {
				hw_knet_raw_session_free(rs);
				hw_knet_bridge_free(br);
				free(br);
				free(rs);
				s->refused = 1;
				s->refuse_at = hw_now_ms() + WT_REFUSE_MS;
				return 502;
			}
			s->knet_br = br;
			s->knet_raw = rs;
			s->knet_raw_mode = 1;
			hw_wt_set_raw_datagram(s->wt, 1);
			s->counted = 1;
			HW_WSTAT_ADD(s->ww->w->st.wt_sessions_opened, 1);
			HW_DEBUG("wt", "%s: webtransport krunk_raw_udp -> %s:%u", s->ip, route->target, (unsigned)target_port);
			session_touch(s);
			return 200;
		}
		if (site && !site->catch_all && route && route->action == HW_ACTION_WISP) {
			socklen_t acl_pl = 0;
			const struct sockaddr *acl_peer = hw_quic_peer(s->q, &acl_pl);
			if (hw_site_ip_allowed(site, acl_peer)) site_wisp_ok = 1;
		}
	}
	// The paths a WebSocket reaches the relay on behind the operator's proxy, or a site's
	// declared `wisp` route (non-catch-all, passing the site IP ACL), and nothing else:
	// a session for any other is a 404, before anything is charged or counted for it. The path
	// is not logged (it may hold a gate key).
	if (!site_wisp_ok && !wt_route_ok(&srv->cfg, req->authority, req->path)) {
		HW_DEBUG("wt", "%s: session for a path no webtransport-path names", s->ip);
		s->refused = 1;
		s->refuse_at = hw_now_ms() + WT_REFUSE_MS;
		session_touch(s);
		return 404;
	}
	if (s->ww->w->sites && req->authority && req->path) {
		const hw_site *wsite = hw_site_match_host(s->ww->w->sites, req->authority);
		if (wsite && wsite->holt_wisp_ticket) {
			const char *hg_secret = hw_holt_resolve_secret(wsite->holt_guard_secret);
			if (hg_secret) {
				char ticket[300];
				hw_holt_ticket_result tres;
				if (!hw_holt_extract_wisp_ticket(req->path, ticket, sizeof(ticket))) {
					s->refused = 1;
					s->refuse_at = hw_now_ms() + WT_REFUSE_MS;
					session_touch(s);
					return 403;
				}
				/* hw_wt_request does not carry User-Agent; pass NULL to skip UA binding on WT CONNECT. */
				hw_holt_verify_wisp_ticket(ticket, hg_secret, NULL, s->ip, wsite->holt_wisp_check_ip, 0, &tres);
				if (!tres.ok) {
					HW_DEBUG("wt", "%s: holt wisp ticket rejected: %s", s->ip, tres.reason);
					s->refused = 1;
					s->refuse_at = hw_now_ms() + WT_REFUSE_MS;
					session_touch(s);
					return 403;
				}
			}
		}
	}
	socklen_t pl = 0;
	const struct sockaddr *peer = hw_quic_peer(s->q, &pl);
	hw_conn *c = peer ? conn_wt_new(s->ww->w, s, peer) : NULL;
	if (!c) {
		s->refused = 1;
		s->refuse_at = hw_now_ms() + WT_REFUSE_MS;
		return 503;
	}
	s->c = c;
	int status = conn_wt_admit(c, req->origin, req->protocols);
	if (status != 200) {
		s->c = NULL;
		c->wt = NULL;
		conn_close(c);
		s->refused = 1;
		s->refuse_at = hw_now_ms() + WT_REFUSE_MS;
		session_touch(s);
		return status;
	}
	// The first protocol offered is echoed, as the WebSocket path echoes the subprotocol: a
	// browser fails the session when the one it asked for does not come back. A client that
	// offers HW_WT_SERVER_STREAM (after "wisp-v2", for servers that know nothing of it) gets that
	// one, and the server opens lane 0 behind the 200 (hw_wt).
	if (c->is_v2 && req->protocols) {
		if (hw_wt_protocol_offered(req->protocols, HW_WT_SERVER_STREAM)) {
			snprintf(s->protocol, sizeof(s->protocol), "%s", HW_WT_SERVER_STREAM);
			*protocol_out = s->protocol;
		} else if (hw_wt_protocol_first(req->protocols, s->protocol, sizeof(s->protocol)) == 0 && s->protocol[0]) {
			*protocol_out = s->protocol;
		}
	}
	// Lanes are offered in the INFO, so a v1 session has none.
	if (c->is_v2 && srv->cfg.webtransport_lanes >= 2) {
		s->lanes = srv->cfg.webtransport_lanes;
		hw_wt_accept_lanes(s->wt, s->lanes);
	}
	s->counted = 1;
	HW_WSTAT_ADD(s->ww->w->st.wt_sessions_opened, 1);
	c->wb_dom = (uint8_t)hw_wb_classify_host(s->ww->w, req->authority);
	c->wb_counted = 1;
	HW_WSTAT_ADD(s->ww->w->st.wb_dom_sessions_opened[c->wb_dom], 1);
	hw_wispbaby_record_client(c->ip, 0, 1);
	session_touch(s);
	return 200;
}

static void w_packet(void *ud, const uint8_t *data, size_t len, int datagram) {
	wt_session *s = ud;
	if (s->knet_raw_mode && s->knet_raw) {
		if (datagram) {
			(void)hw_knet_raw_on_client_datagram(s->knet_raw, data, len);
		} else if (len == 2) {
			(void)hw_knet_raw_on_control(s->knet_raw, data, len);
		}
		session_touch(s);
		return;
	}
	if (!s->c) return;
	if (!s->opened) {
		// The Wisp stream exists, or this would not be here: the opening goes first, as on a
		// WebSocket nothing precedes the server's first packet.
		if (datagram || !hw_wt_ready(s->wt)) {
			HW_WSTAT_ADD(s->ww->w->st.wt_dropped, 1);
			return;
		}
		s->opened = 1;
		conn_wt_open(s->c);
		if (!s->c) return;
	}
	conn_wt_packet(s->c, data, len, datagram ? -1 : hw_wt_packet_lane(s->wt));
	session_touch(s);
}

static void w_lane_ended(void *ud, int lane) {
	wt_session *s = ud;
	(void)lane;
	s->wisp_ended = 1;
	session_touch(s);
}

// Also the session's becoming ready: session_settle then sends the opening.
static void w_writable(void *ud) {
	wt_session *s = ud;
	session_touch(s);
}

static void w_session_closed(void *ud, uint32_t code, const char *reason) {
	wt_session *s = ud;
	(void)reason;
	HW_DEBUG("wt", "%s: session closed by the client (%u)", s->ip, code);
	wt_knet_raw_cleanup(s);
	if (s->c) {
		hw_conn *c = s->c;
		s->c = NULL;
		c->wt = NULL;
		conn_close(c);
	}
	// The session was all this connection was for. QUIC closes once our FIN on the CONNECT stream
	// (peer_closed) is acknowledged: closed before it, Chrome logs the session as failed.
	s->refused = 1;
	s->refuse_at = hw_now_ms() + WT_REFUSE_MS;
	s->refuse_reason = "";
	session_touch(s);
}

// ---------------------------------------------------------------------------------- conn.c's side

int wt_conn_send(wt_session *s, int lane, const uint8_t *pkt, size_t len, int unreliable) {
	// send_max is 0, so hw_wt_send never refuses for a full queue (1): the bound is conn.c's
	// backpressure on hw_wt_queued, as it is on a WebSocket's wbuf. Anything but 0 is a session
	// that cannot take packets any more.
	return hw_wt_send_lane(s->wt, lane, pkt, len, unreliable) == 0 ? 0 : -1;
}

size_t wt_conn_queued(const wt_session *s) {
	return hw_wt_queued(s->wt);
}

size_t wt_conn_lane_queued(const wt_session *s, int lane) {
	return hw_wt_lane_queued(s->wt, lane);
}

uint32_t wt_conn_lanes(const wt_session *s) {
	return hw_wt_lanes(s->wt);
}

int wt_conn_lanes_offered(const wt_session *s) {
	return s->lanes;
}

int wt_conn_server_stream(const wt_session *s) {
	return hw_wt_server_stream(s->wt);
}

void wt_conn_release(wt_session *s) {
	s->release_want = 1;
	session_defer(s);
}

size_t wt_conn_datagram_max(const wt_session *s) {
	return hw_wt_datagram_max(s->wt);
}

uint8_t *wt_conn_scratch(wt_session *s) {
	return s->ww->pkt;
}

// Stopping is done at once (it only stops what is delivered next); starting again may hand over
// what hw_wt held, so it waits for session_settle, where no call into the stack is under way.
void wt_conn_pause(wt_session *s, int paused) {
	s->pause_want = paused;
	if (paused && !s->paused) {
		s->paused = 1;
		hw_wt_pause(s->wt, 1);
	} else if (!paused && s->paused) {
		session_defer(s);
	}
}

void wt_conn_flush(wt_session *s) {
	if (s->busy || s->ww->in_io) {
		session_touch(s); // the callback that is running settles it, output included
		return;
	}
	uint64_t now_us = hw_now_us();
	session_output(s, now_us);
	session_arm(s, now_us);
	tx_flush(s->ww);
}

void wt_conn_detach(wt_session *s, uint32_t code) {
	s->c = NULL;
	s->close_pending = 1;
	s->close_code = code;
	s->capsule_at = hw_now_ms() + WT_REFUSE_MS;
	session_defer(s);
}

// ---------------------------------------------------------------------------------- receiving

static int ww_cert_for(void *ud, const char *sni, const hw_der **chain, size_t *chain_len, const uint8_t **key);

static void session_quic_config(const wt_worker *ww, hw_quic_config *qc) {
	static const char *const alpn[] = {HW_WT_ALPN};
	const hw_server *srv = ww->w->server;
	const hw_server_config *cfg = &srv->cfg;
	memset(qc, 0, sizeof(*qc));
	qc->is_server = 1;
	qc->tls.is_server = 1;
	qc->tls.chain = ww->cert->chain;
	qc->tls.chain_len = ww->cert->chain_len;
	qc->tls.key = ww->cert->key;
	if (ww->hosts || srv->edge_cert_cache || srv->wt_sni_cache) {
		qc->tls.cert_for = ww_cert_for;
		qc->tls.cert_ud = (void *)ww; // read on this worker, when the ClientHello is
	}
	qc->tls.alpn = alpn;
	qc->tls.alpn_count = 1;
	qc->max_idle_ms = (uint64_t)cfg->webtransport_idle_timeout_s * 1000;
	qc->congestion = cfg->webtransport_congestion;
	// The client's credit: what it may have in flight toward the server before the server reads
	// it. The Wisp stream carries every stream's uploads, so it gets the whole connection's. At
	// least WT_RX_WINDOW_MIN, a gigabit at 138 ms: a TCP socket's receive buffer grows to the path,
	// and this is what stands in for it. The Wisp budget for the same bytes is upload-window.
	size_t window = cfg_upload_window(cfg);
	if (window < WT_RX_WINDOW_MIN) window = WT_RX_WINDOW_MIN;
	if (window > WT_RX_WINDOW_MAX) window = WT_RX_WINDOW_MAX;
	qc->initial_max_data = window;
	qc->initial_max_stream_data = window;
	// The CONNECT, the Wisp stream and its lanes; the rest are refused, and room is left for them
	// (QUIC grants more as they end).
	qc->initial_max_streams_bidi = 16 + (uint64_t)cfg->webtransport_lanes;
	qc->initial_max_streams_uni = 16; // control, the QPACK pair, and whatever is refused
	qc->max_datagram_frame_size = 65535;
	// What QUIC holds counts bytes in flight as well as unsent ones, and only the unsent are the
	// high-water mark's (hw_wt_queued): in flight is the kernel's send buffer on a WebSocket, and
	// here is BBR's window, up to WT_INFLIGHT_MAX. With the mark alone, 2 MiB on the edge, a
	// session never had more than that in flight: 120 Mbit/s at 138 ms, less behind any loss.
	// With lanes, each lane's unsent bytes have the mark and the session the lanes' marks together
	// (conn_backpressure), so QUIC holds that much unsent; in flight is still the session's.
	size_t marks = cfg->webtransport_lanes >= 2 ? (size_t)cfg->webtransport_lanes : 1;
	qc->stream_send_max = cfg->ws_write_high_water + WT_INFLIGHT_MAX;
	qc->conn_send_max = marks * cfg->ws_write_high_water + WT_INFLIGHT_MAX;
	qc->datagram_queue_max = 256;
	qc->keepalive_ms = WT_KEEPALIVE_MS;
	// The pacer lets go what comes in over a tick of the timers at a time: a few datagrams, where on
	// a millisecond's tick it was two milliseconds of the rate back to back (quic_recovery.c).
	unsigned res = hw_loop_timer_resolution_us(ww->w->loop);
	qc->timer_tick_us = res > WT_PACING_TICK_US ? res : WT_PACING_TICK_US;
	qc->cid_prefix = (uint8_t)ww->w->index;
	qc->reset_key = srv->wt_reset_key;
}

static void session_input(wt_session *s, hw_sys_dgram *d, uint64_t now_us) {
	s->busy++;
	hw_quic_input_us(s->q, d->buf, d->len, (struct sockaddr *)&d->addr, d->addr_len, now_us);
	s->busy--;
	session_touch(s);
}

static void new_cid(const wt_worker *ww, uint8_t cid[HW_QUIC_CID_LEN]) {
	if (hw_sys_random(cid, HW_QUIC_CID_LEN) != 0) memset(cid, 0x5a, HW_QUIC_CID_LEN);
	cid[0] = (uint8_t)ww->w->index;
}

// An Initial for no connection we have: a Retry, a new connection, or nothing.
static void initial_new(wt_worker *ww, hw_sys_dgram *d, const hw_quic_header *h, uint64_t now) {
	hw_server *srv = ww->w->server;
	const hw_server_config *cfg = &srv->cfg;
	const struct sockaddr *from = (const struct sockaddr *)&d->addr;
	if (!ww->cert || ww->cert->chain_len == 0) return;
	if (atomic_load_explicit(&srv->draining, memory_order_relaxed)) { // a drain takes no new session; the client's own timeout ends it
		atomic_fetch_add_explicit(&srv->wt_refused_handshakes, 1, memory_order_relaxed);
		return;
	}
	uint8_t odcid[20];
	uint8_t odcid_len = 0;
	int validated = h->token_len > 0 && hw_quic_token_valid(h->token, h->token_len, from, srv->wt_token_key, now,
	                                                        WT_TOKEN_AGE_MS, odcid, &odcid_len);
	if (ww->handshakes >= cfg->webtransport_max_handshakes) {
		atomic_fetch_add_explicit(&srv->wt_refused_handshakes, 1, memory_order_relaxed);
		return;
	}
	char ip[HW_IP_STR_LEN];
	hw_addr_ip_str(from, ip, sizeof(ip));
	if (srv->edge_dos && hw_addr_classify(from) != HW_ADDR_LOOPBACK &&
	    !hw_dos_allow_quic_initial(srv->edge_dos, ip, now)) {
		atomic_fetch_add_explicit(&srv->wt_refused_handshakes, 1, memory_order_relaxed);
		return;
	}
	uintptr_t counts = (uintptr_t)hw_smap_get(&ww->hs_addr, ip);
	uintptr_t mine = validated ? counts >> 16 : counts & 0xffff;
	// An address is a claim until it returns a token: a client past the worker's threshold or its
	// address's share proves it with a Retry first. One that has proven it is held to its share.
	if (!validated && (ww->handshakes >= cfg->webtransport_retry_threshold || mine >= WT_HS_PER_ADDR)) {
		hw_sys_dgram *t = tx_slot(ww);
		if (!t) return;
		uint8_t scid[HW_QUIC_CID_LEN];
		new_cid(ww, scid);
		size_t n = hw_quic_retry(h, from, srv->wt_token_key, now, scid, t->buf, HW_QUIC_MAX_DGRAM);
		if (n == 0) return;
		tx_commit(ww, n, from, d->addr_len);
		atomic_fetch_add_explicit(&srv->wt_retries, 1, memory_order_relaxed);
		return;
	}
	if (mine >= WT_HS_PER_ADDR) {
		atomic_fetch_add_explicit(&srv->wt_refused_handshakes, 1, memory_order_relaxed);
		return;
	}

	wt_session *s = calloc(1, sizeof(*s));
	if (!s) return;
	s->ww = ww;
	s->created_ms = now;
	size_t iplen = strlen(ip);
	if (iplen >= sizeof(s->ip)) iplen = sizeof(s->ip) - 1;
	memcpy(s->ip, ip, iplen);
	s->ip[iplen] = '\0';
	hw_quic_config qc;
	session_quic_config(ww, &qc);
	hw_quic_callbacks cb = {
	    .ud = s,
	    .established = q_established,
	    .stream_data = q_stream_data,
	    .stream_reset = q_stream_reset,
	    .stream_stop = q_stream_stop,
	    .stream_writable = q_stream_writable,
	    .datagram = q_datagram,
	    .cid = q_cid,
	    .closed = q_closed,
	};
	// Linked first: the callbacks may run inside hw_quic_accept, and session_free undoes all of it.
	s->next = ww->sessions;
	if (ww->sessions) ww->sessions->prev = s;
	ww->sessions = s;
	s->hs_counted = 1;
	s->hs_validated = validated;
	ww->handshakes++;
	hs_addr_add(ww, ip, validated, 1);
	HW_WSTAT_ADD(ww->w->st.wt_handshakes_started, 1);
	s->busy++;
	s->q = hw_quic_accept(&qc, &cb, h, from, d->addr_len, validated, validated ? odcid : h->dcid,
	                      validated ? odcid_len : h->dcid_len, now);
	s->busy--;
	hw_wt_config wc = {.max_packet = cfg->max_message_size, .send_max = 0};
	hw_wt_callbacks wcb = {
	    .ud = s,
	    .session_request = w_session_request,
	    .http_request = w_http_request,
	    .packet = w_packet,
	    .writable = w_writable,
	    .session_closed = w_session_closed,
	    .lane_ended = w_lane_ended,
	};
	if (s->q) s->wt = hw_wt_new(s->q, &wc, &wcb);
	if (!s->q || !s->wt) {
		session_free(s);
		return;
	}
	// Retransmissions of this Initial still carry the client's own DCID.
	cid_key(h->dcid, h->dcid_len, s->odcid_key);
	if (hw_smap_put(&ww->cids, s->odcid_key, s) != 0) s->odcid_key[0] = '\0';
	session_input(s, d, now * 1000);
	// Nothing is kept for an Initial that does not decrypt: the bytes were anybody's.
	hw_quic_stats st;
	hw_quic_get_stats(s->q, &st);
	if (st.packets_received == 0) {
		HW_WSTAT_ADD(ww->w->st.wt_dropped, 1);
		session_free(s);
	}
}

static void datagram_in(wt_worker *ww, hw_sys_dgram *d, uint64_t now_us) {
	// Fast path for 1-RTT short-header packets: match the 64-bit DCID directly without
	// zeroing hw_quic_header and parsing the header twice. Unknown DCIDs fall through below.
	if (HW_LIKELY(d->len >= 1 + HW_QUIC_CID_LEN && (d->buf[0] & 0xc0) == 0x40)) {
		uint64_t k = cid64_load(d->buf + 1);
		wt_session *last = ww->last_session;
		wt_session *s = (last && k == ww->last_cid) ? last : cid64_get(&ww->cid64, k);
		if (HW_LIKELY(s != NULL)) {
			if (s != last) {
				ww->last_cid = k;
				ww->last_session = s;
			}
			session_input(s, d, now_us);
			return;
		}
	}
	hw_server *srv = ww->w->server;
	hw_quic_header h;
	if (hw_quic_parse_header(d->buf, d->len, &h) != 0) {
		HW_WSTAT_ADD(ww->w->st.wt_dropped, 1);
		return;
	}
	wt_session *s = NULL;
	if (h.dcid_len == HW_QUIC_CID_LEN) {
		uint64_t k = cid64_load(h.dcid);
		if (ww->last_session && k == ww->last_cid) {
			s = ww->last_session;
		} else {
			s = cid64_get(&ww->cid64, k);
			if (s) {
				ww->last_cid = k;
				ww->last_session = s;
			}
		}
	}
	if (!s && ww->handshakes > 0) {
		char key[WT_KEY_HEX];
		cid_key(h.dcid, h.dcid_len, key);
		s = hw_smap_get(&ww->cids, key);
	}
	if (s) {
		session_input(s, d, now_us);
		return;
	}
	uint64_t now = now_us / 1000;
	const struct sockaddr *from = (const struct sockaddr *)&d->addr;
	if (!h.long_header) {
		// A connection this worker does not have: gone, or another worker's after the group
		// changed. A stateless reset ends it at the client (only ever shorter than what came in).
		hw_sys_dgram *t = tx_slot(ww);
		size_t n = t && h.dcid_len == HW_QUIC_CID_LEN
		               ? hw_quic_stateless_reset(h.dcid, srv->wt_reset_key, d->len, t->buf, HW_QUIC_MAX_DGRAM)
		               : 0;
		if (n > 0) tx_commit(ww, n, from, d->addr_len);
		HW_WSTAT_ADD(ww->w->st.wt_dropped, 1);
		return;
	}
	// Drop undersized long-header datagrams before Version Negotiation to prevent UDP amplification
	// (RFC 9000 Section 6 & 14.1).
	if (d->len < HW_QUIC_MIN_DGRAM) {
		HW_WSTAT_ADD(ww->w->st.wt_dropped, 1);
		return;
	}
	if (h.version != HW_QUIC_VERSION_1) {
		hw_sys_dgram *t = tx_slot(ww);
		size_t n = t ? hw_quic_version_negotiation(&h, t->buf, HW_QUIC_MAX_DGRAM) : 0;
		if (n > 0) tx_commit(ww, n, from, d->addr_len);
		return;
	}
	if (h.type != 0) {
		HW_WSTAT_ADD(ww->w->st.wt_dropped, 1);
		return;
	}
	initial_new(ww, d, &h, now);
}

// Every session whose output the socket could not take before: now it can.
static void wt_writable(wt_worker *ww) {
	ww->blocked = 0;
	tx_flush(ww);
	if (ww->blocked) return;
	hw_loop_mod_fd(ww->w->loop, ww->fd, HW_EV_READ);
	for (wt_session *s = ww->sessions; s && !ww->blocked; s = s->next) session_touch(s);
}

static void wt_io_cb(hw_loop *loop, int fd, unsigned events, void *ud) {
	wt_worker *ww = ud;
	uint64_t now_us = 0;
	ww->in_io = 1;
	if (events & HW_EV_WRITE) wt_writable(ww);
	if (events & (HW_EV_READ | HW_EV_ERROR | HW_EV_HUP)) {
		for (int round = 0; round < WT_RX_ROUNDS; round++) {
			int n = hw_sys_recv_batch(fd, ww->rxd, ww->rx_slots);
			if (n < 0) {
				if (errno == EAGAIN || errno == EWOULDBLOCK) break;
				// An ICMP error for an earlier send, taken off the socket by this receive.
				HW_DEBUG("wt", "worker %d: receive: %s", ww->w->index, strerror(errno));
				continue;
			}
			now_us = hw_now_us();
			for (int i = 0; i < n; i++) {
				// A coalesced read is datagrams of one sender back to back, each taken on its own.
				hw_sys_dgram *d = &ww->rxd[i];
				size_t total = d->len;
				if (!total) continue;
				size_t seg = d->segment;
				if (!seg || seg >= total) {
					datagram_in(ww, d, now_us);
					continue;
				}
				uint8_t *base = d->buf;
				for (size_t off = 0; off < total; off += seg) {
					size_t rem = total - off;
					d->buf = base + off;
					d->len = seg < rem ? seg : rem;
					datagram_in(ww, d, now_us);
				}
				d->buf = base;
			}
			settle_dirty(ww, now_us);
			if ((size_t)n < ww->rx_slots) break;
		}
	}
	if (ww->dirty) {
		if (!now_us) now_us = hw_now_us();
		settle_dirty(ww, now_us);
	}
	ww->in_io = 0;
	tx_flush(ww);
}

// ---------------------------------------------------------------------------------- certificates

static void wt_cert_clear(wt_cert *c) {
	for (size_t i = 0; i < c->chain_len; i++) hw_der_free(&c->chain[i]);
	c->chain_len = 0;
	memset(c->key, 0, sizeof(c->key));
}

void wt_cert_free(wt_cert *c) {
	if (!c) return;
	wt_cert_clear(c);
	free(c);
}

static wt_cert *wt_cert_copy(const wt_cert *src) {
	wt_cert *c = calloc(1, sizeof(*c));
	if (!c) return NULL;
	memcpy(c->key, src->key, sizeof(c->key));
	memcpy(c->hashes, src->hashes, sizeof(c->hashes));
	c->nhashes = src->nhashes;
	for (size_t i = 0; i < src->chain_len; i++) {
		c->chain[i].der = malloc(src->chain[i].len);
		if (!c->chain[i].der) {
			wt_cert_free(c);
			return NULL;
		}
		memcpy(c->chain[i].der, src->chain[i].der, src->chain[i].len);
		c->chain[i].len = src->chain[i].len;
		c->chain_len = i + 1;
	}
	return c;
}

typedef struct {
	wt_worker *ww;
	wt_cert *cert;
} cert_msg;

static void cert_swap_task(hw_loop *loop, void *ud) {
	(void)loop;
	cert_msg *m = ud;
	wt_cert_free(m->ww->cert);
	m->ww->cert = m->cert;
	free(m);
}

// Every worker its own copy: in place before the loops run, by a posted task after. New
// handshakes take the copy they find; one under way has its own (hw_tls copies the config), so the
// copy a swap frees is never in use. 0, or -1 when a worker kept the previous one (no memory).
static int wt_cert_publish(hw_server *s, int running) {
	int rc = 0;
	for (int i = 0; i < s->nworkers; i++) {
		wt_worker *ww = s->workers[i].wt;
		wt_cert *copy = wt_cert_copy(s->wt_cert_cur);
		if (!copy) {
			rc = -1; // this worker keeps the previous one until the next rotation or reload
			continue;
		}
		if (!running) {
			wt_cert_free(ww->cert);
			ww->cert = copy;
			continue;
		}
		cert_msg *m = malloc(sizeof(*m));
		if (m) {
			m->ww = ww;
			m->cert = copy;
		}
		if (!m || hw_loop_post(s->workers[i].loop, cert_swap_task, m) != 0) {
			free(m);
			wt_cert_free(copy);
			rc = -1;
		}
	}
	return rc;
}

// A new self-signed P-256 certificate, valid from an hour ago for 13 days, with the previous one's
// hash kept beside its own: a page that fetched /webtransport.json before the rotation still pins
// a hash the server lists.
static int wt_cert_make(hw_server *s) {
	wt_cert *c = calloc(1, sizeof(*c));
	uint8_t pub[HW_P256_PUB_LEN];
	if (!c || hw_p256_keygen(c->key, pub) != 0) goto fail;
	int64_t now = (int64_t)time(NULL);
	int64_t from = now - WT_CERT_EARLY_S;
	if (hw_cert_selfsigned(c->key, pub, WT_CERT_CN, from, from + WT_CERT_LIFE_S, &c->chain[0]) != 0) goto fail;
	c->chain_len = 1;
	hw_sha256(c->chain[0].der, c->chain[0].len, c->hashes[0]);
	c->nhashes = 1;
	if (s->wt_cert_cur && s->wt_cert_cur->nhashes > 0) {
		memcpy(c->hashes[1], s->wt_cert_cur->hashes[0], sizeof(c->hashes[1]));
		c->nhashes = 2;
	}
	wt_cert_free(s->wt_cert_cur);
	s->wt_cert_cur = c;
	s->wt_cert_made = (uint64_t)now;
	return 0;
fail:
	wt_cert_free(c);
	return -1;
}

static char *read_file(const char *path, size_t *len) {
	int fd = open(path, O_RDONLY);
	if (fd < 0) return NULL;
	char *buf = malloc(WT_PEM_MAX + 1);
	size_t n = 0;
	while (buf) {
		ssize_t r = read(fd, buf + n, WT_PEM_MAX + 1 - n);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		n += (size_t)r;
		if (n > WT_PEM_MAX) {
			free(buf);
			buf = NULL;
			errno = EFBIG;
		}
	}
	int saved = errno;
	close(fd);
	errno = saved;
	if (buf) {
		buf[n] = '\0';
		*len = n;
	}
	return buf;
}

// A chain and its key from PEM texts (the same text for a file that holds both), into c. The key
// must be the leaf's and on P-256: that is the only signature the TLS layer makes. cname and kname
// say where they came from in a message. 0, or -1 and the reason in why (names and what is wrong,
// never the key's bytes).
static int wt_cert_parse(wt_cert *c, const char *cpem, size_t clen, const char *kpem, size_t klen, const char *cname,
                         const char *kname, char *why, size_t why_cap) {
	uint8_t pub[HW_P256_PUB_LEN], want[HW_P256_PUB_LEN];
	if (hw_cert_load_chain(cpem, clen, c->chain, HW_CERT_CHAIN_MAX, &c->chain_len) != 0) {
		snprintf(why, why_cap, "%s: no certificate chain of at most %d PEM blocks", cname, HW_CERT_CHAIN_MAX);
		return -1;
	}
	// Never the key's bytes in a message: only that it is not what is needed.
	if (hw_cert_load_p256_key(kpem, klen, c->key) != 0) {
		snprintf(why, why_cap, "%s: not an ECDSA P-256 private key", kname);
		wt_cert_clear(c);
		return -1;
	}
	if (hw_cert_p256_pubkey(c->chain[0].der, c->chain[0].len, want) != 0) {
		snprintf(why, why_cap, "%s: the first certificate has no ECDSA P-256 key", cname);
		wt_cert_clear(c);
		return -1;
	}
	if (hw_p256_public(c->key, pub) != 0 || memcmp(pub, want, sizeof(pub)) != 0) {
		snprintf(why, why_cap, "%s: the key is not the key of the first certificate in %s", kname, cname);
		wt_cert_clear(c);
		return -1;
	}
	c->nhashes = 0; // a certificate of the Web PKI is verified, not pinned
	return 0;
}

// webtransport-cert and webtransport-key, into *out. The same checks at start and on every reload.
static int wt_cert_load(const hw_server_config *cfg, wt_cert **out, char *why, size_t why_cap) {
	*out = NULL;
	size_t clen = 0, klen = 0;
	char *cpem = read_file(cfg->webtransport_cert, &clen);
	if (!cpem) {
		snprintf(why, why_cap, "webtransport-cert %s: %s", cfg->webtransport_cert, strerror(errno));
		return -1;
	}
	char *kpem = read_file(cfg->webtransport_key, &klen);
	if (!kpem) {
		snprintf(why, why_cap, "webtransport-key %s: %s", cfg->webtransport_key, strerror(errno));
		free(cpem);
		return -1;
	}
	wt_cert *c = calloc(1, sizeof(*c));
	int rc = -1;
	if (!c) {
		snprintf(why, why_cap, "webtransport-cert %s: %s", cfg->webtransport_cert, strerror(ENOMEM));
	} else {
		char cname[600], kname[600];
		snprintf(cname, sizeof(cname), "webtransport-cert %s", cfg->webtransport_cert);
		snprintf(kname, sizeof(kname), "webtransport-key %s", cfg->webtransport_key);
		if (wt_cert_parse(c, cpem, clen, kpem, klen, cname, kname, why, why_cap) == 0) {
			*out = c;
			c = NULL;
			rc = 0;
		}
	}
	free(c);
	memset(kpem, 0, klen);
	free(kpem);
	free(cpem);
	return rc;
}

// Whole seconds of mtime are enough: a renewal comes weeks after the last, and a file replaced by
// rename is another inode (except on Windows, which has none).
static wt_file_id file_id(const char *path) {
	wt_file_id id;
	memset(&id, 0, sizeof(id));
	struct stat sb;
	if (stat(path, &sb) != 0) return id;
	id.ok = 1;
	id.dev = (uint64_t)sb.st_dev;
	id.ino = (uint64_t)sb.st_ino;
	id.size = (uint64_t)sb.st_size;
	id.mtime = (int64_t)sb.st_mtime;
	return id;
}

static int file_id_same(const wt_file_id *a, const wt_file_id *b) {
	return a->ok == b->ok && a->dev == b->dev && a->ino == b->ino && a->size == b->size && a->mtime == b->mtime;
}

static int file_ids_same(const wt_file_id a[2], const wt_file_id b[2]) {
	return file_id_same(&a[0], &b[0]) && file_id_same(&a[1], &b[1]);
}

// The operator's pair as it is on disk now. Taken before the files are read, so a change after
// the stat is seen by the next look, never missed. stat follows a symlink: certbot's live/ names
// point at a new file on every renewal.
static void wt_files_stat(const hw_server *s, wt_file_id ids[2]) {
	ids[0] = file_id(s->cfg.webtransport_cert);
	ids[1] = file_id(s->cfg.webtransport_key);
}

// A renewer (certbot, lego) replaces the certificate and then the key, so a pair is read only
// once neither file has changed for one look: a new certificate is not tried with the old key
// while the new one is on its way. A pair that does not load is logged once and changes nothing:
// new sessions keep the certificate they had until the files change again. Sessions under way
// keep theirs in any case (hw_tls copied it at the first Initial).
static void wt_cert_watch(hw_server *s, int running) {
	wt_file_id now[2];
	wt_files_stat(s, now);
	if (!file_ids_same(now, s->wt_files_seen)) {
		memcpy(s->wt_files_seen, now, sizeof(now));
		return;
	}
	if (file_ids_same(now, s->wt_files_tried)) return;
	memcpy(s->wt_files_tried, now, sizeof(now));
	wt_cert *c = NULL;
	char why[WT_WHY_LEN];
	if (wt_cert_load(&s->cfg, &c, why, sizeof(why)) != 0) {
		HW_ERROR("wt", "%s; new sessions keep the certificate loaded before", why);
		return;
	}
	wt_cert_free(s->wt_cert_cur);
	s->wt_cert_cur = c;
	// A worker that missed its copy (no memory) gets the pair read again at the next look.
	if (wt_cert_publish(s, running) != 0) memset(s->wt_files_tried, 0, sizeof(s->wt_files_tried));
	uint8_t hash[HW_SHA256_LEN];
	hw_sha256(c->chain[0].der, c->chain[0].len, hash);
	char b64[HW_BASE64_LEN(HW_SHA256_LEN)];
	hw_base64_encode(hash, sizeof(hash), b64, sizeof(b64));
	char until[32] = "an unreadable date";
	int64_t not_after = 0;
	if (hw_cert_not_after(c->chain[0].der, c->chain[0].len, &not_after) == 0) {
		time_t t = (time_t)not_after;
		struct tm tm;
		if (gmtime_r(&t, &tm)) strftime(until, sizeof(until), "%Y-%m-%d %H:%M:%S UTC", &tm);
	}
	HW_INFO("wt", "webtransport-cert %s reloaded: new sessions get the certificate valid until %s, sha-256 %s",
	        s->cfg.webtransport_cert, until, b64);
}

// ---------------------------------------------------------------------------------- per-host certificates

// webtransport-cert-dir holds one <host>.pem per name, the chain and its key in the one file, so a
// renewal is one rename and never a new certificate beside the old key. The maintenance thread
// looks at the directory once a second and at every file once a minute; a file is read again only
// when it is another file (wt_file_id). The table is immutable: a change makes a new one, which
// every worker is posted a reference to.
#define WT_HOSTS_MAX     65536
#define WT_DIR_RESCAN_MS 60000

typedef struct {
	_Atomic int refs;
	int ok; // 0: the file did not load; kept so that it is not tried again until it changes
	wt_file_id id;
	char name[256]; // lower case, the file's name less ".pem"
	wt_cert cert;
} wt_hcert;

struct wt_hosts {
	_Atomic int refs;
	size_t n;
	wt_hcert **v; // sorted by name
};

static void hcert_unref(wt_hcert *h) {
	if (!h || atomic_fetch_sub(&h->refs, 1) != 1) return;
	wt_cert_clear(&h->cert);
	free(h);
}

void wt_hosts_unref(wt_hosts *t) {
	if (!t || atomic_fetch_sub(&t->refs, 1) != 1) return;
	for (size_t i = 0; i < t->n; i++) hcert_unref(t->v[i]);
	free(t->v);
	free(t);
}

static int hcert_cmp(const void *a, const void *b) {
	return strcmp((*(wt_hcert *const *)a)->name, (*(wt_hcert *const *)b)->name);
}

static const wt_hcert *hosts_find(const wt_hosts *t, const char *name) {
	size_t lo = 0, hi = t ? t->n : 0;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		int c = strcmp(name, t->v[mid]->name);
		if (c == 0) return t->v[mid];
		if (c < 0) {
			hi = mid;
		} else {
			lo = mid + 1;
		}
	}
	return NULL;
}

// A file name the directory may hold: a host name in lower case, then ".pem". Anything else (a
// renewer's temporary file, a dotfile, a backup) is not looked at. The name goes to out.
static int host_file_name(const char *file, char out[256]) {
	size_t n = strlen(file);
	if (n < 5 || n - 4 > 253 || strcmp(file + n - 4, ".pem") != 0 || file[0] == '.' || file[0] == '-') return 0;
	for (size_t i = 0; i < n - 4; i++) {
		char c = file[i];
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')) return 0;
	}
	memcpy(out, file, n - 4);
	out[n - 4] = '\0';
	return 1;
}

// ---- Thread-safe bounded LRU QUIC SNI cache ---------------------------------------------------

typedef struct wt_sni_entry {
	char sni[256];
	hw_cached_cert *cert; // NULL for negative-cache entry
	uint64_t expires_at_ms;
	struct wt_sni_entry *lru_prev;
	struct wt_sni_entry *lru_next;
	struct wt_sni_entry *hash_next;
} wt_sni_entry;

struct hw_wt_sni_cache {
	pthread_mutex_t mu;
	size_t max_entries;
	uint32_t ttl_s;
	uint32_t neg_ttl_s;
	wt_sni_entry **buckets;
	size_t bucket_count;
	wt_sni_entry *lru_head;
	wt_sni_entry *lru_tail;
	size_t count;
};

static uint64_t wt_sni_fnv1a(const char *s) {
	return hw_hash_bytes(s, strlen(s));
}

static size_t wt_sni_next_pow2(size_t n) {
	size_t p = 16;
	while (p < n && p < (1u << 20)) p <<= 1;
	return p;
}

static int wt_sni_normalize(const char *sni, char out[256]) {
	if (!sni || !*sni) return -1;
	size_t n = strlen(sni);
	if (n > 0 && sni[n - 1] == '.') n--;
	if (n == 0 || n >= 254) return -1;
	for (size_t i = 0; i < n; i++) out[i] = (char)tolower((unsigned char)sni[i]);
	out[n] = '\0';
	return 0;
}

static void wt_sni_lru_unlink(hw_wt_sni_cache *c, wt_sni_entry *e) {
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

static void wt_sni_lru_push_front(hw_wt_sni_cache *c, wt_sni_entry *e) {
	e->lru_prev = NULL;
	e->lru_next = c->lru_head;
	if (c->lru_head) {
		c->lru_head->lru_prev = e;
	} else {
		c->lru_tail = e;
	}
	c->lru_head = e;
}

static void wt_sni_remove_locked(hw_wt_sni_cache *c, wt_sni_entry *e) {
	wt_sni_lru_unlink(c, e);
	size_t idx = (size_t)(wt_sni_fnv1a(e->sni) & (c->bucket_count - 1));
	wt_sni_entry **pp = &c->buckets[idx];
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

static wt_sni_entry *wt_sni_find_locked(hw_wt_sni_cache *c, const char *norm) {
	size_t idx = (size_t)(wt_sni_fnv1a(norm) & (c->bucket_count - 1));
	for (wt_sni_entry *e = c->buckets[idx]; e; e = e->hash_next) {
		if (strcmp(e->sni, norm) == 0) return e;
	}
	return NULL;
}

static void wt_sni_put_locked(hw_wt_sni_cache *c, const char *norm, hw_cached_cert *cert, uint64_t expires_at_ms) {
	wt_sni_entry *existing = wt_sni_find_locked(c, norm);
	if (existing) wt_sni_remove_locked(c, existing);
	while (c->count >= c->max_entries && c->lru_tail) wt_sni_remove_locked(c, c->lru_tail);

	wt_sni_entry *ne = calloc(1, sizeof(*ne));
	if (!ne) return;
	snprintf(ne->sni, sizeof(ne->sni), "%s", norm);
	if (cert) {
		hw_cached_cert_ref(cert);
		ne->cert = cert;
	}
	ne->expires_at_ms = expires_at_ms;
	size_t idx = (size_t)(wt_sni_fnv1a(ne->sni) & (c->bucket_count - 1));
	ne->hash_next = c->buckets[idx];
	c->buckets[idx] = ne;
	wt_sni_lru_push_front(c, ne);
	c->count++;
}

hw_wt_sni_cache *hw_wt_sni_cache_new(size_t max_entries, uint32_t ttl_s, uint32_t neg_ttl_s) {
	hw_wt_sni_cache *c = calloc(1, sizeof(*c));
	if (!c) return NULL;
	c->max_entries = max_entries ? max_entries : 1024;
	c->ttl_s = ttl_s ? ttl_s : 300;
	c->neg_ttl_s = neg_ttl_s ? neg_ttl_s : 30;
	c->bucket_count = wt_sni_next_pow2(c->max_entries * 2);
	c->buckets = calloc(c->bucket_count, sizeof(*c->buckets));
	if (!c->buckets) {
		free(c);
		return NULL;
	}
	pthread_mutex_init(&c->mu, NULL);
	return c;
}

void hw_wt_sni_cache_free(hw_wt_sni_cache *c) {
	if (!c) return;
	pthread_mutex_lock(&c->mu);
	while (c->lru_head) wt_sni_remove_locked(c, c->lru_head);
	pthread_mutex_unlock(&c->mu);
	pthread_mutex_destroy(&c->mu);
	free(c->buckets);
	free(c);
}

void hw_wt_sni_cache_invalidate(hw_wt_sni_cache *c, const char *sni) {
	if (!c) return;
	pthread_mutex_lock(&c->mu);
	if (!sni || strcmp(sni, "*") == 0) {
		while (c->lru_head) wt_sni_remove_locked(c, c->lru_head);
	} else {
		char norm[256];
		if (wt_sni_normalize(sni, norm) == 0) {
			wt_sni_entry *e = wt_sni_find_locked(c, norm);
			if (e) wt_sni_remove_locked(c, e);
		}
	}
	pthread_mutex_unlock(&c->mu);
}

void hw_wt_sni_cache_seed(hw_wt_sni_cache *c, const char *sni, hw_cached_cert *cert) {
	if (!c || !sni || !cert || cert->chain_len == 0) return;
	char norm[256];
	if (wt_sni_normalize(sni, norm) != 0) return;
	uint64_t now = hw_now_ms();
	pthread_mutex_lock(&c->mu);
	wt_sni_entry *e = wt_sni_find_locked(c, norm);
	if (e && e->cert && now < e->expires_at_ms) {
		pthread_mutex_unlock(&c->mu);
		return;
	}
	wt_sni_put_locked(c, norm, cert, now + (uint64_t)c->ttl_s * 1000ULL);
	pthread_mutex_unlock(&c->mu);
}

size_t hw_wt_sni_cache_size(hw_wt_sni_cache *c) {
	if (!c) return 0;
	pthread_mutex_lock(&c->mu);
	size_t n = c->count;
	pthread_mutex_unlock(&c->mu);
	return n;
}

static void maybe_enqueue_acme_renewal(hw_acme_client *acme, const char *norm, const hw_cached_cert *cc) {
	if (!acme || !cc || cc->not_after <= 0) return;
	int64_t now_s = (int64_t)time(NULL);
	if (cc->not_after - now_s <= HW_ACME_RENEW_WINDOW_S) (void)hw_acme_client_enqueue(acme, norm);
}

int wt_select_cert(hw_wt_sni_cache *sni_cache, hw_cert_cache *cert_cache, hw_acme_client *acme, const wt_hosts *hosts,
                   const char *sni, const hw_der **chain, size_t *chain_len, const uint8_t **key,
                   hw_cached_cert **held_out) {
	if (held_out && *held_out) {
		hw_cached_cert_unref(*held_out);
		*held_out = NULL;
	}
	if (!sni || !chain || !chain_len || !key) return 0;

	char name[256];
	if (wt_sni_normalize(sni, name) != 0) return 0;

	// 1. Local webtransport-cert-dir takes precedence over Redis/ACME.
	if (hosts) {
		const wt_hcert *h = hosts_find(hosts, name);
		if (h && h->ok) {
			*chain = h->cert.chain;
			*chain_len = h->cert.chain_len;
			*key = h->cert.key;
			return 1;
		}
	}

	// 2. Thread-safe bounded LRU QUIC SNI cache.
	uint64_t now = hw_now_ms();
	if (sni_cache) {
		pthread_mutex_lock(&sni_cache->mu);
		wt_sni_entry *e = wt_sni_find_locked(sni_cache, name);
		if (e) {
			if (now < e->expires_at_ms) {
				wt_sni_lru_unlink(sni_cache, e);
				wt_sni_lru_push_front(sni_cache, e);
				hw_cached_cert *hit = e->cert;
				if (hit) hw_cached_cert_ref(hit);
				pthread_mutex_unlock(&sni_cache->mu);

				if (hit) {
					maybe_enqueue_acme_renewal(acme, name, hit);
					if (held_out) *held_out = hit;
					*chain = hit->chain;
					*chain_len = hit->chain_len;
					*key = hit->priv_key;
					if (!held_out) hw_cached_cert_unref(hit);
					return 1;
				}
				return 0;
			}
			wt_sni_remove_locked(sni_cache, e);
		}
		pthread_mutex_unlock(&sni_cache->mu);
	}

	// 3. Fallback to Redis via hw_cert_cache_get (outside sni_cache lock).
	if (!cert_cache) {
		if (acme) (void)hw_acme_client_enqueue(acme, name);
		return 0;
	}

	hw_cached_cert *cc = NULL;
	int rc = hw_cert_cache_get(cert_cache, name, &cc);
	if (rc < 0) return 0; // transient Redis error or invalid SNI

	now = hw_now_ms();
	if (rc == 1 && cc) {
		if (sni_cache) {
			pthread_mutex_lock(&sni_cache->mu);
			wt_sni_put_locked(sni_cache, name, cc, now + (uint64_t)sni_cache->ttl_s * 1000ULL);
			pthread_mutex_unlock(&sni_cache->mu);
		}
		maybe_enqueue_acme_renewal(acme, name, cc);
		if (held_out) *held_out = cc;
		*chain = cc->chain;
		*chain_len = cc->chain_len;
		*key = cc->priv_key;
		if (!held_out) hw_cached_cert_unref(cc);
		return 1;
	}

	// Missing in Redis: negative-cache and enqueue non-blocking ACME issuance if enabled.
	if (sni_cache) {
		pthread_mutex_lock(&sni_cache->mu);
		wt_sni_put_locked(sni_cache, name, NULL, now + (uint64_t)sni_cache->neg_ttl_s * 1000ULL);
		pthread_mutex_unlock(&sni_cache->mu);
	}
	if (acme) (void)hw_acme_client_enqueue(acme, name);
	return 0;
}

// The TLS layer asks once the ClientHello is read: the SNI as the client sent it, in any case and
// with or without the root's dot.
static int ww_cert_for(void *ud, const char *sni, const hw_der **chain, size_t *chain_len, const uint8_t **key) {
	wt_worker *ww = (wt_worker *)ud;
	if (!ww || !ww->w || !ww->w->server) return 0;
	hw_server *srv = ww->w->server;
	return wt_select_cert(srv->wt_sni_cache, srv->edge_cert_cache, srv->edge_acme, ww->hosts, sni, chain, chain_len,
	                      key, &ww->held_sni_cert);
}

static wt_hcert *hcert_load(const char *dir, const char *file, const char *name, wt_file_id id) {
	wt_hcert *h = calloc(1, sizeof(*h));
	if (!h) return NULL;
	atomic_init(&h->refs, 1);
	h->id = id;
	snprintf(h->name, sizeof(h->name), "%s", name);
	char path[1024];
	snprintf(path, sizeof(path), "%s/%s", dir, file);
	size_t len = 0;
	char *pem = read_file(path, &len);
	char why[WT_WHY_LEN];
	if (!pem) {
		HW_WARN("wt", "webtransport-cert-dir: %s: %s; %s keeps no certificate of its own until it changes", file,
		        strerror(errno), name);
		return h;
	}
	if (wt_cert_parse(&h->cert, pem, len, pem, len, file, file, why, sizeof(why)) == 0) {
		h->ok = 1;
	} else {
		HW_WARN("wt", "webtransport-cert-dir: %s; %s keeps no certificate of its own until it changes", why, name);
	}
	memset(pem, 0, len);
	free(pem);
	return h;
}

typedef struct {
	wt_worker *ww;
	wt_hosts *hosts;
} hosts_msg;

static void hosts_swap_task(hw_loop *loop, void *ud) {
	(void)loop;
	hosts_msg *m = ud;
	wt_hosts_unref(m->ww->hosts);
	m->ww->hosts = m->hosts;
	free(m);
}

// s->wt_hosts_cur to every worker, a reference each: in place before the loops run, by a posted
// task after. A handshake under way copied its certificate when it asked (hw_tls), so the table a
// swap lets go of is never in use. 0, or -1 when a worker kept the previous one (no memory).
static int wt_hosts_publish(hw_server *s, int running) {
	int rc = 0;
	for (int i = 0; i < s->nworkers; i++) {
		wt_worker *ww = s->workers[i].wt;
		wt_hosts *t = s->wt_hosts_cur;
		atomic_fetch_add_explicit(&t->refs, 1, memory_order_relaxed);
		if (!running) {
			wt_hosts_unref(ww->hosts);
			ww->hosts = t;
			continue;
		}
		hosts_msg *m = malloc(sizeof(*m));
		if (m) {
			m->ww = ww;
			m->hosts = t;
		}
		if (!m || hw_loop_post(s->workers[i].loop, hosts_swap_task, m) != 0) {
			free(m);
			wt_hosts_unref(t);
			rc = -1;
		}
	}
	return rc;
}

// One look at every file. Returns 0, or -1 when the directory cannot be read (the table stays).
// *recent is set when a file was too new to read: one being written in place is read once it has
// sat for a second. recent NULL (at start, with nothing to keep meanwhile) reads every file.
static int wt_hosts_scan(hw_server *s, int running, int *recent) {
	const char *dir = s->cfg.webtransport_cert_dir;
	DIR *d = opendir(dir);
	if (!d) return -1;
	const wt_hosts *old = s->wt_hosts_cur;
	wt_hosts *t = calloc(1, sizeof(*t));
	size_t cap = 0, added = 0, replaced = 0, removed = 0;
	int full = 0;
	int64_t now = (int64_t)time(NULL);
	struct dirent *e;
	while (t && (e = readdir(d)) != NULL) {
		char name[256], path[1024];
		if (!host_file_name(e->d_name, name)) continue;
		if (snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= (int)sizeof(path)) continue;
		wt_file_id id = file_id(path);
		struct stat sb;
		if (!id.ok || stat(path, &sb) != 0 || !S_ISREG(sb.st_mode)) continue;
		wt_hcert *prev = (wt_hcert *)hosts_find(old, name);
		wt_hcert *h = NULL;
		if (prev && file_id_same(&prev->id, &id)) {
			h = prev;
		} else if (recent && id.mtime >= now - 1) {
			*recent = 1;
			h = prev; // the old one until this one has settled, or nothing yet
		}
		if (h) {
			atomic_fetch_add_explicit(&h->refs, 1, memory_order_relaxed);
		} else {
			if (t->n >= WT_HOSTS_MAX) {
				full = 1;
				continue;
			}
			h = hcert_load(dir, e->d_name, name, id);
			if (!h) continue; // no memory: the next look tries again
			if (prev) {
				replaced++;
			} else {
				added++;
			}
		}
		if (t->n == cap) {
			size_t nc = cap ? cap * 2 : 64;
			wt_hcert **nv = realloc(t->v, nc * sizeof(*nv));
			if (!nv) {
				hcert_unref(h);
				break;
			}
			t->v = nv;
			cap = nc;
		}
		t->v[t->n++] = h;
	}
	closedir(d);
	if (!t) return 0;
	atomic_init(&t->refs, 1);
	if (full) {
		HW_ERROR("wt", "webtransport-cert-dir %s holds more than %d certificates: the rest are not read", dir,
		         WT_HOSTS_MAX);
	}
	if (t->n) qsort(t->v, t->n, sizeof(*t->v), hcert_cmp);
	for (size_t i = 0; old && i < old->n; i++) removed += hosts_find(t, old->v[i]->name) == NULL;
	if (added == 0 && replaced == 0 && removed == 0 && old && !s->wt_hosts_unpublished) {
		wt_hosts_unref(t);
		return 0;
	}
	size_t usable = 0;
	for (size_t i = 0; i < t->n; i++) usable += t->v[i]->ok;
	wt_hosts_unref(s->wt_hosts_cur);
	s->wt_hosts_cur = t;
	s->wt_hosts_unpublished = wt_hosts_publish(s, running) != 0;
	if (added || replaced || removed || !old) {
		HW_INFO("wt", "webtransport-cert-dir: %zu certificates (%zu new, %zu replaced, %zu gone, %zu unusable)", usable,
		        added, replaced, removed, t->n - usable);
	}
	return 0;
}

static void wt_hosts_watch(hw_server *s, int running) {
	const char *dir = s->cfg.webtransport_cert_dir;
	if (!dir[0]) return;
	wt_file_id d = file_id(dir);
	uint64_t now = hw_now_ms();
	if (file_id_same(&d, &s->wt_dir_seen) && now < s->wt_dir_rescan_ms && !s->wt_hosts_unpublished) return;
	int recent = 0;
	if (wt_hosts_scan(s, running, &recent) != 0) {
		if (!s->wt_dir_failed) {
			HW_ERROR("wt", "webtransport-cert-dir %s: %s; new sessions keep the certificates loaded before", dir,
			         strerror(errno));
		}
		s->wt_dir_failed = 1;
		memset(&s->wt_dir_seen, 0, sizeof(s->wt_dir_seen));
		s->wt_dir_rescan_ms = now + WT_DIR_RESCAN_MS;
		return;
	}
	s->wt_dir_failed = 0;
	// A directory changed within its mtime's second may change again in that second: look again.
	s->wt_dir_seen = d;
	if (recent || d.mtime >= (int64_t)time(NULL) - 1) memset(&s->wt_dir_seen, 0, sizeof(s->wt_dir_seen));
	s->wt_dir_rescan_ms = now + WT_DIR_RESCAN_MS;
}

void wt_cert_tick(hw_server *s, int running) {
	if (!s->cfg.webtransport) return;
	wt_hosts_watch(s, running);
	if (s->cfg.webtransport_cert[0]) {
		wt_cert_watch(s, running);
		return;
	}
	uint64_t now = (uint64_t)time(NULL);
	int asked = atomic_exchange(&s->wt_renew, 0);
	if (!asked && s->wt_cert_cur && now - s->wt_cert_made < WT_CERT_RENEW_S && now >= s->wt_cert_made) return;
	if (wt_cert_make(s) != 0) {
		HW_ERROR("wt", "cannot make a WebTransport certificate; new handshakes use the previous one");
		return;
	}
	char b64[HW_BASE64_LEN(32)];
	hw_base64_encode(s->wt_cert_cur->hashes[0], 32, b64, sizeof(b64));
	HW_INFO("wt", "new self-signed certificate, sha-256 %s, valid %d days", b64, WT_CERT_LIFE_S / 86400);
	wt_cert_publish(s, running);
}

size_t wt_json(const hw_worker *w, char *out, size_t cap) {
	const wt_cert *c = w->wt ? w->wt->cert : NULL;
	static const char p1[] = "{\"url\":\"";
	static const char p2[] = "\",\"hashes\":[";
	static const char h1[] = "{\"algorithm\":\"sha-256\",\"value\":\"";
	static const char h2[] = "\"}";
	static const char tail[] = "]}\n";
	const char *url = w->server->cfg.webtransport_url;
	size_t ulen = strlen(url);
	size_t pos = 0;
	if ((sizeof(p1) - 1) + ulen + (sizeof(p2) - 1) >= cap) return 0;
	memcpy(out + pos, p1, sizeof(p1) - 1);
	pos += sizeof(p1) - 1;
	memcpy(out + pos, url, ulen);
	pos += ulen;
	memcpy(out + pos, p2, sizeof(p2) - 1);
	pos += sizeof(p2) - 1;
	for (int i = 0; c && i < c->nhashes; i++) {
		char b64[HW_BASE64_LEN(32)];
		size_t blen = hw_base64_encode(c->hashes[i], 32, b64, sizeof(b64));
		size_t need = (i ? 1u : 0u) + (sizeof(h1) - 1) + blen + (sizeof(h2) - 1);
		if (pos + need >= cap) return 0;
		if (i) out[pos++] = ',';
		memcpy(out + pos, h1, sizeof(h1) - 1);
		pos += sizeof(h1) - 1;
		memcpy(out + pos, b64, blen);
		pos += blen;
		memcpy(out + pos, h2, sizeof(h2) - 1);
		pos += sizeof(h2) - 1;
	}
	if (pos + (sizeof(tail) - 1) >= cap) return 0;
	memcpy(out + pos, tail, sizeof(tail) - 1);
	pos += sizeof(tail) - 1;
	out[pos] = '\0';
	return pos;
}

// ---------------------------------------------------------------------------------- setup

// A UDP socket on host:port, non-blocking, in a reuseport group when asked. An empty host is
// every interface, IPv6 and IPv4 on one socket where the system allows it, as the TCP listener.
static int udp_bind(const char *host, uint16_t port, int reuseport, uint16_t *bound) {
	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_DGRAM;
	hints.ai_flags = AI_PASSIVE | AI_NUMERICSERV;
	if (!host || !*host) {
		hints.ai_flags |= AI_ADDRCONFIG;
		host = NULL;
	}
	char service[8];
	snprintf(service, sizeof(service), "%u", port);
	struct addrinfo *res = NULL;
	int gai = getaddrinfo(host, service, &hints, &res);
	if (gai != 0) {
		errno = gai == EAI_SYSTEM ? errno : EINVAL;
		return -1;
	}
	struct addrinfo *pick = res;
	if (!host) {
		for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
			if (ai->ai_family == AF_INET6) {
				pick = ai;
				break;
			}
		}
	}
	int fd = -1, saved = 0;
	for (struct addrinfo *ai = pick; ai; ai = ai->ai_next) {
		fd = hw_sys_socket(ai->ai_family, SOCK_DGRAM, 0, 1);
		if (fd < 0) {
			saved = errno;
			continue;
		}
		int one = 1, zero = 0;
		if (reuseport) setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
		if (ai->ai_family == AF_INET6) setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof(zero));
		if (bind(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
		saved = errno;
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	if (fd < 0) {
		errno = saved ? saved : EADDRNOTAVAIL;
		return -1;
	}
	struct sockaddr_storage ss;
	socklen_t sl = sizeof(ss);
	if (bound && getsockname(fd, (struct sockaddr *)&ss, &sl) == 0) *bound = hw_addr_port((struct sockaddr *)&ss);
	return fd;
}

// The first socket of the listener. In a reuseport group it is preceded by a look, as the TCP
// listener's is (listen_first in server.c): a socket of the same user may join such a group, and a
// second server's sockets would take some of this one's datagrams and replace its steering
// program. A socket without SO_REUSEPORT cannot bind where any socket holds the port.
static int udp_bind_first(const char *host, uint16_t port, int reuseport, int skip_probe, uint16_t *bound) {
	if (reuseport && !skip_probe && port != 0) {
		int probe = udp_bind(host, port, 0, NULL);
		if (probe < 0) return -1;
		close(probe);
	}
	return udp_bind(host, port, reuseport, bound);
}

static wt_worker *wt_worker_new(hw_worker *w) {
	wt_worker *ww = calloc(1, sizeof(*ww));
	if (!ww) return NULL;
	ww->w = w;
	ww->fd = -1;
	hw_smap_init(&ww->cids);
	hw_smap_init(&ww->hs_addr);
	return ww;
}

static int wt_worker_open(wt_worker *ww, int fd) {
	// With GRO a read can be 64 KiB of one client's datagrams, which takes fewer but larger slots.
	int gro = hw_sys_udp_gro(fd);
	ww->rx_slots = gro ? WT_RX_GRO_SLOTS : HW_SYS_BATCH_MAX;
	ww->rx_cap = gro ? HW_SYS_GRO_SLOT : WT_RX_SLOT;
	ww->rx = malloc(ww->rx_slots * ww->rx_cap);
	ww->tx = malloc((size_t)HW_SYS_BATCH_MAX * HW_QUIC_MAX_DGRAM);
	ww->pkt = malloc(HW_WT_SCRATCH_LEN);
	if (!ww->rx || !ww->tx || !ww->pkt) return -1;
	for (size_t i = 0; i < ww->rx_slots; i++) {
		ww->rxd[i].buf = ww->rx + i * ww->rx_cap;
		ww->rxd[i].cap = ww->rx_cap;
	}
	for (size_t i = 0; i < HW_SYS_BATCH_MAX; i++) ww->txd[i].buf = ww->tx + i * HW_QUIC_MAX_DGRAM;
	if (hw_loop_add_fd(ww->w->loop, fd, HW_EV_READ, wt_io_cb, ww) != 0) return -1;
	ww->fd = fd;
	return 0;
}

static int hex_digit(char ch) {
	if (ch >= '0' && ch <= '9') return ch - '0';
	if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
	if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
	return -1;
}

// The key as the file holds it: WT_RESET_KEY_HEX hex digits, then nothing but white space.
static int reset_key_parse(const char *text, size_t len, uint8_t key[HW_QUIC_KEY_LEN]) {
	if (len < WT_RESET_KEY_HEX) return -1;
	for (size_t i = 0; i < HW_QUIC_KEY_LEN; i++) {
		int hi = hex_digit(text[2 * i]), lo = hex_digit(text[2 * i + 1]);
		if (hi < 0 || lo < 0) return -1;
		key[i] = (uint8_t)(hi << 4 | lo);
	}
	for (size_t i = WT_RESET_KEY_HEX; i < len; i++) {
		if (!isspace((unsigned char)text[i])) return -1;
	}
	return 0;
}

// A new key into path, owner-only from the first byte: a temporary file made here and by nobody
// else (O_EXCL, after removing whatever stood at its name), then renamed, as the reputation store
// is written. 0, or -1 with errno.
static int reset_key_create(const char *path, uint8_t key[HW_QUIC_KEY_LEN]) {
	static const char hex[] = "0123456789abcdef";
	if (hw_sys_random(key, HW_QUIC_KEY_LEN) != 0) return -1;
	char text[WT_RESET_KEY_HEX + 1];
	for (size_t i = 0; i < HW_QUIC_KEY_LEN; i++) {
		text[2 * i] = hex[key[i] >> 4];
		text[2 * i + 1] = hex[key[i] & 15];
	}
	text[WT_RESET_KEY_HEX] = '\n';
	char tmp[600];
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	unlink(tmp);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0) return -1;
	ssize_t w = write(fd, text, sizeof(text));
	int saved = errno;
	if (close(fd) != 0 && w == (ssize_t)sizeof(text)) w = -1;
	if (w != (ssize_t)sizeof(text)) {
		unlink(tmp);
		errno = w < 0 ? saved : EIO;
		return -1;
	}
	if (rename(tmp, path) != 0) {
		saved = errno;
		unlink(tmp);
		errno = saved;
		return -1;
	}
	return 0;
}

// webtransport-reset-key-file. A stateless reset ends a connection at its client only when it
// carries the token the server gave for that CID, which the key makes; a key drawn at each start
// let the next process answer an earlier one's clients with resets they ignore, and a crashed
// server's sessions hung until their idle timeout. A missing (or empty, a creation cut short) file
// is made; one that holds anything but a key is the operator's and is left alone. Either failure
// is logged and leaves the random key in place: the listener still starts. The key is never logged.
static void reset_key_load(hw_server *s, const char *path) {
	char text[WT_RESET_KEY_HEX + 64];
	size_t len = 0;
	int fd = open(path, O_RDONLY);
	if (fd >= 0) {
		ssize_t n = 0;
		while (len < sizeof(text) && (n = read(fd, text + len, sizeof(text) - len)) > 0) len += (size_t)n;
		int saved = errno;
		close(fd);
		if (n < 0) {
			HW_ERROR("wt", "webtransport-reset-key-file %s: %s; the key is new this start", path, strerror(saved));
			return;
		}
		if (len > 0) {
			uint8_t key[HW_QUIC_KEY_LEN];
			if (len == sizeof(text) || reset_key_parse(text, len, key) != 0) {
				HW_ERROR("wt", "webtransport-reset-key-file %s is not %d hex digits; the key is new this start", path,
				         WT_RESET_KEY_HEX);
				return;
			}
			memcpy(s->wt_reset_key, key, sizeof(key));
			return;
		}
	} else if (errno != ENOENT) {
		HW_ERROR("wt", "webtransport-reset-key-file %s: %s; the key is new this start", path, strerror(errno));
		return;
	}
	uint8_t key[HW_QUIC_KEY_LEN];
	if (reset_key_create(path, key) != 0) {
		HW_ERROR("wt", "cannot make webtransport-reset-key-file %s: %s; the key is new this start", path,
		         strerror(errno));
		return;
	}
	memcpy(s->wt_reset_key, key, sizeof(key));
	HW_INFO("wt", "made a stateless-reset key in %s", path);
}

int wt_listener_init(hw_server *s) {
	const hw_server_config *cfg = &s->cfg;
	if (!cfg->webtransport) return 0;
	if (hw_sys_random(s->wt_token_key, sizeof(s->wt_token_key)) != 0 ||
	    hw_sys_random(s->wt_reset_key, sizeof(s->wt_reset_key)) != 0) {
		HW_ERROR("wt", "no random bytes for the WebTransport keys");
		return -1;
	}
	if (cfg->webtransport_reset_key_file[0]) reset_key_load(s, cfg->webtransport_reset_key_file);
	for (int i = 0; i < s->nworkers; i++) {
		s->workers[i].wt = wt_worker_new(&s->workers[i]);
		if (!s->workers[i].wt) return -1;
	}
	if (cfg->webtransport_cert_dir[0]) {
		// What is in it is read at start like the rest of the configuration; a file that does not
		// load is only that host without a certificate of its own.
		s->wt_dir_seen = file_id(cfg->webtransport_cert_dir);
		s->wt_dir_rescan_ms = hw_now_ms() + WT_DIR_RESCAN_MS;
		if (wt_hosts_scan(s, 0, NULL) != 0) {
			HW_ERROR("wt", "webtransport-cert-dir %s: %s", cfg->webtransport_cert_dir, strerror(errno));
			return -1;
		}
	}
	if (s->edge_cert_cache && !s->wt_sni_cache) {
		s->wt_sni_cache = hw_wt_sni_cache_new(1024, 300, 30);
		if (!s->wt_sni_cache) return -1;
	}
	if (cfg->webtransport_cert[0]) {
		char why[WT_WHY_LEN];
		wt_files_stat(s, s->wt_files_seen);
		memcpy(s->wt_files_tried, s->wt_files_seen, sizeof(s->wt_files_tried));
		if (wt_cert_load(cfg, &s->wt_cert_cur, why, sizeof(why)) != 0) {
			HW_ERROR("wt", "%s", why);
			return -1;
		}
		if (wt_cert_publish(s, 0) != 0) return -1;
	} else {
		wt_cert_tick(s, 0);
		if (!s->wt_cert_cur) return -1;
	}
	// Every worker its socket where the kernel can steer by connection ID; one socket otherwise,
	// whose worker then owns every WebTransport connection.
	const char *host = cfg->webtransport_host[0] ? cfg->webtransport_host : cfg->host;
	uint16_t port = cfg->webtransport_port ? cfg->webtransport_port : s->port;
	int steer = hw_sys_has_udp_steer() && s->nworkers > 1;
	int n = steer ? s->nworkers : 1;
	int fds[256];
	if (n > (int)HW_ARRAY_LEN(fds)) n = (int)HW_ARRAY_LEN(fds); // a CID's first byte names at most 256
	uint16_t bound = 0;
	for (int i = 0; i < n; i++) {
		fds[i] = i == 0 ? udp_bind_first(host, port, steer, cfg->reuseport_replace, &bound)
		                : udp_bind(host, bound, steer, NULL);
		// An ephemeral TCP port (port 0, as tests ask) promises nothing about the UDP port of the
		// same number, which another socket may hold: then any UDP port will do.
		if (fds[i] < 0 && i == 0 && errno == EADDRINUSE && !cfg->port && !cfg->webtransport_port) {
			fds[i] = udp_bind(host, 0, steer, &bound);
		}
		if (fds[i] < 0) {
			HW_ERROR("wt", "cannot bind UDP %s:%u for WebTransport: %s", host[0] ? host : "*", port, strerror(errno));
			for (int j = 0; j < i; j++) close(fds[j]);
			return -1;
		}
		// QUIC probes for its datagram size: a probe the path cannot carry must be lost, never
		// sent in fragments that every later packet would then be sent in too.
		if (hw_sys_udp_no_fragment(fds[i]) != 0 && i == 0) {
			HW_WARN("wt", "cannot set don't-fragment on the UDP socket: %s", strerror(errno));
		}
		int want = cfg->socket_buffer_size > 0 ? (int)cfg->socket_buffer_size : WT_SOCKET_BUFFER;
		size_t got = hw_sys_udp_buffers(fds[i], want);
		if (i == 0 && got > 0 && got < (size_t)want) {
			HW_WARN("wt",
			        "UDP receive buffer is %zu bytes, not the %d asked for (net.core.rmem_max): a full one drops "
			        "datagrams, and QUIC then slows the session down",
			        got, want);
		}
	}
	if (steer && hw_sys_udp_steer(fds, (size_t)n) != 0) {
		// Without steering the kernel's hash still keeps a client address on one socket, but a
		// client whose port changes would land elsewhere: one socket is the correct fallback.
		HW_WARN("wt", "cannot steer UDP by connection ID (%s); one worker takes every WebTransport connection",
		        strerror(errno));
		for (int j = 1; j < n; j++) close(fds[j]);
		n = 1;
	}
	for (int i = 0; i < n; i++) {
		if (wt_worker_open(s->workers[i].wt, fds[i]) != 0) {
			HW_ERROR("wt", "worker %d: cannot set up the WebTransport socket: %s", i, strerror(errno));
			for (int j = i; j < n; j++) close(fds[j]);
			return -1;
		}
	}
	s->wt_port = bound;
	HW_INFO("wt", "WebTransport on UDP %s:%u, %d socket%s", host[0] ? host : "*", bound, n, n == 1 ? "" : "s");
	return 0;
}

// A full socket at stop: wait for room, at most until `until` (ms). 1 when there is room.
static int stop_wait_room(wt_worker *ww, uint64_t until) {
	while (ww->blocked) {
		uint64_t now = hw_now_ms();
		if (now >= until) return 0;
		struct pollfd p = {.fd = ww->fd, .events = POLLOUT, .revents = 0};
		if (hw_sys_poll_us(&p, 1, (int64_t)(until - now) * 1000) > 0) {
			ww->blocked = 0;
			tx_flush(ww);
		}
	}
	return 1;
}

// A restart used to leave every session open at its client until the idle timeout (30 s on the
// edges, for every user at once, at every deploy): nothing was sent, and the next process's
// stateless resets carried a key the client had never been given. Each open session is closed
// here as conn.c would close it, capsule and FIN first, so that a page sees the session end with
// its code ("server stopping") and reconnects; then, WT_STOP_GAP_MS later, QUIC's CONNECTION_CLOSE,
// without waiting for the client's answer (the process is going away). Chrome takes a capsule and
// a CONNECTION_CLOSE that arrive together as "Connection lost." (measured: one in three with
// 1 ms between them, never with 20). Handshakes and sessions not open yet get the CONNECTION_CLOSE
// alone. Nothing is read: input would reach conn.c, whose loop has stopped.
void wt_worker_stop(hw_worker *w) {
	wt_worker *ww = w->wt;
	if (!ww || ww->fd < 0) return;
	uint64_t until = hw_now_ms() + WT_STOP_FLUSH_MS;
	int sent = 0, capsules = 0;
	ww->in_io = 1; // no settle timer: the loop will not run again
	uint64_t stop_us = hw_now_us();
	for (wt_session *s = ww->sessions; s; s = s->next) {
		if (s->quic_closing || hw_quic_is_drained(s->q) || s->busy) continue;
		if (!stop_wait_room(ww, until)) break;
		s->busy++;
		hw_wt_close(s->wt, 0, "server stopping"); // or, not open yet, QUIC's close at once
		s->busy--;
		session_output(s, stop_us);
		capsules++;
	}
	tx_flush(ww);
	if (capsules && stop_wait_room(ww, until)) {
		uint64_t gap_end = hw_now_us() + WT_STOP_GAP_MS * 1000;
		for (uint64_t now; (now = hw_now_us()) < gap_end;) {
			struct pollfd none = {.fd = -1, .events = 0, .revents = 0}; // a sleep that every platform has
			hw_sys_poll_us(&none, 1, (int64_t)(gap_end - now));
		}
	}
	stop_us = hw_now_us();
	for (wt_session *s = ww->sessions; s; s = s->next) {
		if (hw_quic_is_drained(s->q) || s->busy) continue;
		if (!stop_wait_room(ww, until)) break;
		session_quic_close(s, HW_H3_NO_ERROR, "server stopping");
		session_output(s, stop_us);
		sent++;
	}
	tx_flush(ww);
	stop_wait_room(ww, until);
	ww->in_io = 0;
	if (sent) {
		HW_INFO("wt", "worker %d: %d WebTransport session%s closed for the stop", w->index, sent, sent == 1 ? "" : "s");
	}
}

int wt_config_check(const hw_server_config *cfg, char *why, size_t why_cap) {
	if (!cfg->webtransport) return 0;
	if (cfg->webtransport_cert_dir[0]) {
		DIR *d = opendir(cfg->webtransport_cert_dir);
		if (!d) {
			snprintf(why, why_cap, "webtransport-cert-dir %s: %s", cfg->webtransport_cert_dir, strerror(errno));
			return -1;
		}
		closedir(d);
	}
	if (!cfg->webtransport_cert[0]) return 0;
	wt_cert *c = NULL;
	if (wt_cert_load(cfg, &c, why, why_cap) != 0) return -1;
	wt_cert_free(c);
	return 0;
}

void wt_worker_free(hw_worker *w) {
	wt_worker *ww = w->wt;
	if (!ww) return;
	if (ww->settle_timer) hw_loop_cancel_timer(w->loop, ww->settle_timer);
	ww->settle_timer = NULL;
	// The connections are freed by the server after this: they only lose their session.
	wt_session *next = ww->sessions;
	ww->sessions = NULL;
	while (next) {
		wt_session *s = next;
		next = s->next;
		s->prev = s->next = NULL; // taken off the list whole; session_free unlinks nothing
		if (s->c) {
			s->c->wt = NULL;
			s->c = NULL;
		}
		session_free(s);
	}
	if (ww->fd >= 0) {
		hw_loop_del_fd(w->loop, ww->fd);
		close(ww->fd);
		ww->fd = -1;
	}
	cid64_free(&ww->cid64);
	hw_smap_free(&ww->cids);
	hw_smap_free(&ww->hs_addr);
	free(ww->rx);
	free(ww->tx);
	free(ww->pkt);
	wt_cert_free(ww->cert);
	wt_hosts_unref(ww->hosts);
	hw_cached_cert_unref(ww->held_sni_cert);
	free(ww);
	w->wt = NULL;
}
