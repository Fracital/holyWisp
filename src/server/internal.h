/*
 * server/internal.h - the server's private structures, shared by server.c, conn.c, stream.c,
 * proxy.c, twisp.c and egress.c. Not installed.
 *
 * Threads: hw_server is created and torn down by the controlling thread. Each hw_worker runs its
 * own loop thread and owns every hw_conn and hw_stream it accepted. The limiters, the reputation
 * table and the DNS cache are shared and lock internally; the _Atomic counters are the only other
 * thing touched from more than one thread.
 */
#ifndef HOLYWISP_SERVER_INTERNAL_H
#define HOLYWISP_SERVER_INTERNAL_H

#include "holywisp/buf.h"
#include "holywisp/cert.h"
#include "holywisp/filter.h"
#include "holywisp/limits.h"
#include "holywisp/loop.h"
#include "holywisp/map.h"
#include "holywisp/net.h"
#include "holywisp/reputation.h"
#include "holywisp/server.h"
#include "holywisp/smap.h"
#include "holywisp/sys.h"
#include "holywisp/wisp.h"

#include "upstream.h"

#include <pthread.h>
#include <stdatomic.h>

#include <sys/types.h>
#include <sys/uio.h>

#ifndef HW_READ_CHUNK
#define HW_READ_CHUNK (64 * 1024) // one recv(2) from a remote or a client
#endif
#define HW_STREAM_MAX_ADDRS 8                   // addresses tried per CONNECT, in resolver order
#define HW_BATCH_MAX        64                  // DATA payloads written to one remote with a single sendmsg
#define HW_FRAME_MAX        (128 * 1024)        // the most payload one DATA packet toward a client carries (conn.c)
#define HW_FRAME_BUSY_MAX   (384 * 1024)        // the same, from a worker whose thread is nearly saturated
#define HW_WT_SCRATCH_LEN   (HW_FRAME_MAX + 64) // wt_conn_scratch: one such packet with its Wisp header
#define DRAIN_TICK_MS       100                 // how often a draining worker looks at its connections (conn_drain)
#define DRAIN_IDLE_MS       1000 // a draining connection with no streams is closed once its client is this quiet

// A stream's relay pipe (conn.c). Remote bytes are spliced into it and from it into the client
// socket, never through user space. `pending` bytes of DATA payloads are still in it, each waiting
// for its frame's turn in the connection's queue; the stream refills it while there is room for a
// read (conn_splice_data). A pipe whose stream closed with bytes pending (`stream` NULL) lives
// until the queue has taken the last of them.
typedef struct hw_spipe {
	int fd[2];
	size_t size;
	size_t pending;
	struct hw_stream *stream;
} hw_spipe;

// "After `at` bytes of the write queue have gone out, splice `n` bytes from pipe `p`."
typedef struct hw_pipe_mark {
	uint64_t at;
	size_t n;
	hw_spipe *p;
} hw_pipe_mark;

// wt_listener.c: the WebTransport listener. One wt_worker per worker (every worker has one, for
// its copy of the certificate hashes that GET /webtransport.json serves; only the ones with a UDP
// socket accept sessions), one wt_session per QUIC connection.
typedef struct wt_worker wt_worker;
typedef struct wt_session wt_session;
// A certificate as the workers get it: the chain and key new handshakes use (chain_len 0: none
// yet), and the SHA-256 of the current and previous self-signed leaf for /webtransport.json
// (nhashes 0 with an operator's certificate, which browsers verify by the Web PKI).
typedef struct wt_cert {
	hw_der chain[HW_CERT_CHAIN_MAX];
	size_t chain_len;
	uint8_t key[HW_P256_PRIV_LEN];
	uint8_t hashes[2][32];
	int nhashes;
} wt_cert;

// webtransport-cert-dir: one host's certificate, shared by every table that lists it, and the
// table itself, sorted by name. Both immutable once made and freed by their last reference, so
// the workers share one table instead of a copy each (a directory can hold thousands).
typedef struct wt_hosts wt_hosts;
void wt_hosts_unref(wt_hosts *t);

// What stat(2) says of an operator's certificate or key file. Any field that differs is another
// file, or the same file rewritten.
typedef struct {
	int ok; // stat succeeded; the rest is zero when it did not
	uint64_t dev, ino, size;
	int64_t mtime;
} wt_file_id;

// The lists an operator edits while the server runs: the config's own, plus policy-file's when
// there is one (server.c, "Policy"). Immutable once made, shared by reference between the
// workers and freed by its last one, so a new policy costs one copy however many workers read it,
// and the data path reads it without a lock: a worker swaps its pointer in a posted task, between
// two callbacks, and nothing keeps it across one.
typedef struct hw_policy {
	_Atomic int refs;
	hw_hostlist allow_hosts; // when non-empty, only these
	hw_hostlist block_hosts;
	hw_portset allow_ports; // when non-empty, only these
	hw_portset block_ports;
	hw_hostlist warp_bypass_hosts;
	hw_hostlist transparent_domains;
	char allow_origins[HW_MAX_ORIGINS][128];
	int allow_origin_count;
} hw_policy;

void policy_unref(hw_policy *p);

// auth.c: hashed-password checks on threads of their own.
typedef struct hw_auth hw_auth;
typedef struct hw_auth_req hw_auth_req;
typedef void (*hw_auth_cb)(hw_loop *loop, int ok, void *ud);

// thttp.c: transparent HTTP/S upstream engine (HTTP/3, HTTP/2, HTTP/1.1) on a thread of its own.
typedef struct hw_thttp hw_thttp;
typedef struct hw_thttp_req hw_thttp_req;
struct hw_tls_tcp_conn;
struct hw_rproxy;
struct hw_http_request;
typedef void (*hw_thttp_data_cb)(hw_loop *loop, const uint8_t *data, size_t len, void *ud);
typedef void (*hw_thttp_done_cb)(hw_loop *loop, uint8_t close_reason, void *ud);

// A per-worker counter's add: only its worker's thread writes it (or the thread that frees the
// worker, after joining it), so a relaxed load and store do what a locked add would, without the
// lock. hw_server_stats_get reads and sums them from any thread.
#define HW_WSTAT_ADD(field, n)                                                                            \
	atomic_store_explicit(&(field), atomic_load_explicit(&(field), memory_order_relaxed) + (uint64_t)(n), \
	                      memory_order_relaxed)

// A timing histogram as a worker keeps it (hw_stats_hist without the count, which is the sum).
typedef struct hw_whist {
	_Atomic uint64_t n[HW_STATS_HIST_BUCKETS];
	_Atomic uint64_t sum_us;
} hw_whist;

// Canonical wisp.baby domain buckets (order matches wisp.baby/site/relay-graph.js, "other" last).
enum hw_wb_domain {
	HW_WBDOM_WISPBABY = 0, // "wispbaby" -> "wisp.baby"
	HW_WBDOM_ABSTRACT = 1, // "abstract" -> "Abstract"
	HW_WBDOM_FRACITAL = 2, // "fracital" -> "Fracital"
	HW_WBDOM_STOMP = 3,    // "stomp"    -> "STomp"
	HW_WBDOM_HOLYUNB = 4,  // "holyunb"  -> "Holy Unblocker"
	HW_WBDOM_OTHER = 5,    // "other"    -> "Other"
	HW_WBDOM_COUNT = 6
};

// The counters a worker keeps for /stats. Bumped once per session or stream, never per packet.
typedef struct hw_worker_stats {
	// How its streams ended (hw_server_stats.streams_*), and how long they took.
	_Atomic uint64_t stream_ended[HW_STATS_REASONS];
	_Atomic uint64_t stream_failed[HW_STATS_REASONS];
	_Atomic uint64_t stream_refused[HW_STATS_REASONS];
	_Atomic uint64_t stream_client_closed[2];
	_Atomic uint64_t stream_conn_closed[2];
	hw_whist resolve, tcp_connect, tcp_first, proxied_connect, proxied_first, udp_first;
	// Per udp-warp-marks tunnel, by its index there.
	struct {
		_Atomic uint64_t tcp_streams, tcp_connect_failed, udp_streams;
		hw_whist tcp_connect, tcp_first, udp_first;
	} tun[HW_WARP_MAX_TUNNELS];
	// Hot stream/session counters kept per worker (zero cross-core lock xadd contention on
	// high-throughput / multi-socket servers; summed on /stats read).
	_Atomic uint64_t streams_opened, streams_closed;
	_Atomic uint64_t tcp_proxied, tcp_direct;
	_Atomic uint64_t udp_warp_marked, udp_warp_direct, udp_warp_refused, udp_warp_bypassed;
	_Atomic uint64_t tcp_warp_marked, tcp_warp_direct, tcp_warp_refused, tcp_warp_bypassed;
	_Atomic uint64_t wt_sessions_opened, wt_sessions_closed;
	_Atomic uint64_t wt_handshakes_started, wt_handshakes_done;
	_Atomic uint64_t wt_dropped;
	// WebTransport sessions that have ended on this worker, and what QUIC counted over their lives
	// (folded in at the end, so a long session shows only once it is over). srtt_us is the sum of
	// each one's last smoothed RTT.
	_Atomic uint64_t quic_sessions;
	_Atomic uint64_t quic_packets_sent, quic_packets_received, quic_packets_lost, quic_spurious_lost;
	_Atomic uint64_t quic_bytes_sent, quic_bytes_received;
	_Atomic uint64_t quic_congestion_events, quic_ptos, quic_srtt_us;
	// Per-domain Wisp relay counters for wisp.baby /live and /live/history (relaxed per-worker).
	_Atomic uint64_t wb_dom_bytes_in[HW_WBDOM_COUNT];
	_Atomic uint64_t wb_dom_bytes_out[HW_WBDOM_COUNT];
	_Atomic uint64_t wb_dom_sessions_opened[HW_WBDOM_COUNT];
	_Atomic uint64_t wb_dom_sessions_closed[HW_WBDOM_COUNT];
	_Atomic uint64_t http_replies;
} hw_worker_stats;

#define HW_OPEN_FILE_CACHE_SLOTS 16
#define HW_ASSET_L0_SLOTS        32

struct hw_asset_entry;

typedef struct hw_open_file_slot {
	char key[512];
	uint16_t key_len;
	int fd;
	int in_use;
	uint8_t stale;
	uint64_t size;
	int64_t mtime;
	uint64_t expires_ms;
	char etag[80];
	char lm_date[40];
	char content_type[96];
	char content_encoding[16];
	char cache_control[128];
	char head_prefix[3584];
	uint16_t head_prefix_len;
	uint8_t head_valid;
	uint8_t head_ka_only;
} hw_open_file_slot;

typedef struct hw_asset_l0_slot {
	uint64_t hash;
	struct hw_asset_entry *entry;
} hw_asset_l0_slot;

typedef struct hw_worker {
	hw_server *server;
	hw_loop *loop;
	int listen_fd;
	int tls_listen_fd;
	int index;
	pthread_t thread;
	int thread_started;
	uint8_t *scratch;      // HW_READ_CHUNK bytes for remote reads
	struct hw_http_request *http_req_scratch; // lazy per-worker scratch for http_process() (avoids 271 KiB stack)
	hw_sys_udp_rx *udp_rx; // persistent pre-initialized recvmmsg batch for UDP stream reads
	// The WARP tunnels this worker marks UDP streams for (udp-warp-marks): its own copy of what
	// the maintenance thread last read, swapped in by a posted task, so the data path reads it
	// without a lock. NULL: no usable state, UDP goes out unmarked.
	struct hw_warp_state *warp;
	uint64_t warp_warned_ms;      // last "no healthy tunnel" warning, at most one a minute per worker
	hw_policy *policy;            // this worker's reference to the policy in force (never NULL once running)
	struct hw_site_table *sites;  // this worker's reference to the live vhost/site table (NULL when none)
	hw_upstream_table *upstreams; // this worker's reference to the live upstream pool table (NULL when none)
	hw_up_keepalive_pool ka_pool; // per-worker idle upstream keepalive fds for hw_rproxy
	struct hw_rproxy *rproxy_pool;
	int rproxy_pool_n;
	hw_open_file_slot open_files[HW_OPEN_FILE_CACHE_SLOTS];
	hw_asset_l0_slot l0_assets[HW_ASSET_L0_SLOTS];
	struct hw_conn *conns; // every live connection on this worker, for shutdown cleanup
	// Ingress batch (stream_on_data / stream_batch_flush): DATA payloads for idle TCP or UDP
	// streams, still sitting in the connection's read buffer, waiting to go out in one vectored
	// write per stream (TCP) or one batch of datagrams per stream (UDP, hw_sys_send_batch). The
	// streams may interleave: a client uploading on ten streams sends their packets in turn, and a
	// batch of one stream at a time sent each packet alone. The batch only exists inside a single
	// pass over that buffer; conn.c flushes it before the buffer can move.
	struct hw_stream *batch_of[HW_BATCH_MAX]; // whose payload each entry is, NULL once dropped
	struct iovec batch_iov[HW_BATCH_MAX];
	unsigned char batch_fin[HW_BATCH_MAX]; // the entry completes a DATA packet (a large one spans entries)
	// Payload bytes relayed by this worker. Per worker, not per server: they are bumped for every
	// DATA packet, and one shared counter would bounce its cache line between all the workers.
	// They sit between this worker's own fields so no other thread writes near them; the stats
	// reader sums them.
	_Alignas(64) _Atomic uint64_t bytes_in;
	_Atomic uint64_t bytes_out;
	int batch_n;
	// Connections holding small frames that have not been written yet (conn_kick). The loop's
	// batch-end hook writes them, so frames queued by several callbacks leave in one send.
	struct hw_conn *flush_head;
	uint64_t pipe_retry_ms; // a relay pipe could not be had: do not ask the kernel again before this
	// TCP streams that opened in the last two sweeps and have no keepalive yet, in two lists:
	// keepalive_new[keepalive_cur] takes the streams that open now, and each sweep arms the other
	// one and makes it the list that takes them (stream_keepalive_sweep).
	struct hw_stream *keepalive_new[2];
	int keepalive_cur;
	// O(1) FIFO list of TCP streams waiting on the default connect-timeout (ka_list == 3).
	struct hw_stream *ct_head, *ct_tail;
	hw_timer *ct_timer;
	uint64_t accept_warn_ms; // when "out of file descriptors" was last logged
	// Placement of new connections (server.c, "Which worker gets a connection"). The low 32 bits
	// are the connections given to this worker and not yet freed; bits 32..62 are the ones whose
	// first stream was UDP. Both are raised by whichever worker accepts or re-homes, lowered here,
	// and read by every worker that has one to place. One word makes "one UDP connection and
	// nothing else" a single CAS, never two observations that a close and an accept can split. Bit
	// 63 is DRAINED: drain sets it with the same word's 0->DRAIN_BIT CAS, so a reservation and a
	// drain cannot both win. The inbox holds connections another worker accepted or re-homed for
	// this one until this loop takes them; nothing else of a worker is touched from outside it.
	// Placement and inbox live on their own 64-byte cache line because other workers CAS placement
	// and lock inbox_lock on accept/re-home, isolating them from this worker's hot loop fields.
	_Alignas(64) _Atomic uint64_t placement;
	pthread_mutex_t inbox_lock;
	struct hw_handoff *inbox;
	// Liveness (hw_server_stats_workers). The heartbeat (server.c, HEARTBEAT_MS) writes the first
	// three from this worker's loop and anyone reads them: when it last ran, and what conn_tally
	// counted then. A loop stuck in a callback stops writing beat_ms, and its age grows.
	_Alignas(64) _Atomic uint64_t beat_ms;
	_Atomic uint64_t beat_streams;
	_Atomic uint64_t beat_queued;
	_Atomic int state;     // enum hw_worker_state
	uint64_t beat_due;     // when the heartbeat should next run (loop thread only)
	hw_whist loop_lag;     // how late it did
	uint64_t busy_cpu_us;  // this thread's CPU time at the last heartbeat (loop thread only)
	uint64_t busy_wall_us; // and the time then
	uint64_t beat_iters;   // loop iterations at the last heartbeat (O1 spin detection)
	uint64_t beat_bytes;   // bytes_in + bytes_out at the last heartbeat (O1/R5)
	int spin_beats;        // consecutive heartbeats that looked like a spin (O1)
	uint64_t spin_warn_ms; // rate limit for spin warnings
	uint64_t pipe_warn_ms; // rate limit for refused relay pipe INFO (O2)
	size_t frame_max;      // payload cap of a DATA packet toward a WebSocket client (beat_cb)
	hw_timer *drain_tmr;   // a drain's pass (conn_drain), every DRAIN_TICK_MS while draining
	// Per-worker contiguous 64-stream slab arena (2-inst tzcnt/blsr alloc, 1-inst bts free) plus
	// overflow freelist pools for hw_stream and hw_stream_dial (owned exclusively by this worker's
	// loop thread, drained in worker_destroy). Keeps hot streams packed in 4 contiguous pages.
	struct hw_stream *stream_slab;
	uint64_t stream_slab_free;
	struct hw_stream *stream_pool;
	struct hw_stream_dial *dial_pool;
	uint64_t tcp_pool_iter;
	hw_sys_uring *uring;
	wt_worker *wt; // NULL without webtransport
	// Per-worker pool of epoll-bound IPv4 TCP sockets reset via connect(AF_UNSPEC).
	// Freed sockets pass through tcp_pool_wait -> tcp_pool_ready -> tcp_pool across one
	// epoll_wait cycle (promoted in conn_batch_end) so any EPOLLHUP/EPOLLOUT edge queued by
	// tcp_disconnect() is drained while the fd is parked before it is rebound to a new stream.
	int stream_pool_n;
	int dial_pool_n;
	int tcp_pool[64];
	int tcp_pool_ready[64];
	int tcp_pool_wait[64];
	int tcp_close_batch[64];
	int tcp_pool_n;
	int tcp_pool_ready_n;
	int tcp_pool_wait_n;
	int tcp_close_n;
	uint32_t last_egress_ok_v4;
	uint8_t uring_tried;
	uint8_t has_egress_ok_v4;
	_Alignas(64) hw_worker_stats st;
} hw_worker;

#define HW_STREAM_SLAB_LEN 64
#define HW_STREAM_POOL_MAX 64
#define HW_DIAL_POOL_MAX   8
#define HW_TCP_POOL_MAX    64

#define HW_WORKER_LOAD_ONE  UINT64_C(1)
#define HW_WORKER_UDP_ONE   (UINT64_C(1) << 32)
#define HW_WORKER_UDP_PAIR  (HW_WORKER_LOAD_ONE | HW_WORKER_UDP_ONE)
#define HW_WORKER_UDP_MASK  UINT64_C(0x7fffffff00000000)
#define HW_WORKER_DRAIN_BIT (UINT64_C(1) << 63)

static inline uint64_t worker_place_word(uint32_t load, uint32_t udp) {
	return (uint64_t)load | (uint64_t)udp << 32;
}

static inline uint64_t worker_placement(const hw_worker *w) {
	return atomic_load_explicit(&w->placement, memory_order_relaxed);
}

static inline int worker_load(const hw_worker *w) {
	return (int)(uint32_t)worker_placement(w);
}

static inline uint32_t worker_udp_count(uint64_t place) {
	return (uint32_t)((place & HW_WORKER_UDP_MASK) >> 32);
}

// Reserve a second UDP connection from a snapshot of exactly one connection, that one UDP. A
// stale snapshot fails here even if load and UDP load have since changed in different operations.
static inline int worker_udp_reserve(hw_worker *w, uint64_t observed) {
	if (observed != worker_place_word(1, 1)) return 0;
	return atomic_compare_exchange_strong(&w->placement, &observed, worker_place_word(2, 2));
}

// Loop thread of w (or a test before the workers start): mark DRAINED only if no live or reserved
// connection remains. The exact CAS orders this against worker_udp_reserve: whichever changes the
// word first makes the other's expected value fail. A second call after DRAINED also fails.
static inline int worker_drain_mark(hw_worker *w, int inbox_pending) {
	if (w->conns != NULL || inbox_pending) return 0;
	uint64_t empty = 0;
	return atomic_compare_exchange_strong(&w->placement, &empty, HW_WORKER_DRAIN_BIT);
}

enum proxy_kind {
	PROXY_NONE = 0,
	PROXY_SOCKS5,
	PROXY_HTTP
};

typedef struct hw_proxy_config {
	enum proxy_kind kind;
	char host[256];
	uint16_t port;
	char user[128];
	char pass[128];
	struct sockaddr_storage addr; // resolved once at startup
	socklen_t addr_len;
} hw_proxy_config;

struct hw_server {
	hw_server_config cfg;
	hw_worker *workers;
	hw_resolver *resolver;
	hw_auth *auth;   // NULL unless a password-user holds a crypt(3) hash
	hw_thttp *thttp; // NULL unless transparent HTTP/S forwarding is configured
	hw_dns_cache *dns_cache;
	hw_proxy_config proxy;
	// The embedded web client with webclient-wisp-url spliced in; NULL serves the page as built.
	uint8_t *webclient_page;
	size_t webclient_page_len;
	uint64_t started_ms;
	_Atomic uint64_t drain_deadline_ms;
	// The maintenance thread's own heartbeat (0: not running), and the memory it last read for the
	// process's cgroup (hw_sys_memory; 0 unknown).
	_Atomic uint64_t maint_beat_ms;
	_Atomic uint64_t memory_current;
	_Atomic uint64_t memory_max;
	uint64_t watchdog_ms; // when worker-watchdog-s fired (maintenance thread only), 0 never

	// Shared limiters (NULL / max 0 when disabled).
	hw_window *conn_rate;    // new WebSockets per client IP
	hw_window *per_source;   // CONNECTs per client IP per second
	hw_window *per_dest_sec; // CONNECTs per destination per second
	hw_window *per_dest_min; // ... per minute
	hw_semaphore in_flight_syns;
	hw_semaphore connections;
	hw_gauge *syns_per_ip;        // TCP connects in progress per client IP
	hw_gauge *conns_per_ip;       // WebSocket clients per client IP
	hw_gauge *heads_per_ip;       // connections still in their HTTP head, per socket peer address
	hw_budget *queue_budget;      // server-queue-max and its per-IP share (conn_budget_sync)
	hw_budget *udp_buffer_budget; // UDP receive-buffer reservations at stream creation, not per packet
	hw_bandwidth *bandwidth;
	size_t bw_quantum; // bytes a connection buys from it at a time: 10 ms of the rate, 1 to 64 KiB
	hw_reputation *reputation;

	// Maintenance thread: evictions, reputation decay and saves, DNS cache expiry.
	pthread_t maint_thread;
	pthread_mutex_t maint_lock;
	pthread_cond_t maint_cond;
	uint64_t maint_last_slow;      // last eviction/decay pass (ms)
	uint64_t maint_last_save;      // last reputation save (ms)
	uint64_t maint_last_log_prune; // last persisted log pruning pass (ms)
	// UDP on WARP. The state file as last read (its identity, and what it held or NULL when it was
	// unusable), and what the workers were last given.
	int64_t warp_mtime;              // its identity at that look: rewritten atomically, it is a new
	uint64_t warp_ino, warp_size;    // inode each time, so a change within one second still shows
	struct hw_warp_state *warp_read; // its content, restricted to udp-warp-marks; NULL: unusable
	size_t client_key_secret_len;
	struct hw_warp_state *warp_given; // what the workers were last given (NULL: unmarked)
	// The same for /stats, written at every look and read from any thread (hw_server_stats_get).
	_Atomic int64_t warp_stat_mtime;
	// WebTransport certificate (maintenance thread only; workers have their copies).
	wt_cert *wt_cert_cur;  // maintenance thread only
	uint64_t wt_cert_made; // wall-clock seconds the self-signed one was made, 0 for the operator's
	// webtransport-cert and -key (maintenance thread only): as the last look found them, and as
	// they were when the pair was last read, whether it loaded or not.
	wt_file_id wt_files_seen[2];
	wt_file_id wt_files_tried[2];
	// webtransport-cert-dir (maintenance thread only).
	wt_hosts *wt_hosts_cur;
	wt_file_id wt_dir_seen;
	uint64_t wt_dir_rescan_ms;
	// The policy (maintenance thread only, after hw_server_new).
	hw_policy *policy_cur;
	struct hw_site_table *sites_cur;
	hw_upstream_table *upstreams_cur;
	struct hw_cert_cache *edge_cert_cache;
	struct hw_redis *edge_redis;
	struct hw_byod_router *edge_byod;
	struct hw_cdn_cache *edge_cdn;
	struct hw_tls_tcp_ctx *edge_tls_ctx;
	struct hw_edge_dispatcher *edge_disp;
	struct hw_tls_edge_bridge *edge_bridge;
	struct hw_dos_shield *edge_dos;
	struct hw_redis *edge_acme_redis;
	struct hw_runtime_ctrl *runtime_ctrl;
	struct hw_stream_sni *edge_stream_sni;
	struct hw_acme_client *edge_acme;
	struct hw_wt_sni_cache *wt_sni_cache;
	wt_file_id policy_seen;
	wt_file_id policy_tried;
	wt_file_id config_seen;
	char **config_watch_paths;
	int config_watch_count;
	uint64_t config_watch_stamp;
	uint64_t policy_rescan_ms;

	// Parsed edge self-IPs (from `self-ip = <ip>`) for Tier 2 zero-hairpin short-circuiting.
	struct sockaddr_storage self_addrs[HW_MAX_SELF_IPS];

	_Atomic uint64_t connections_total;
	_Atomic uint64_t connections_active;
	_Atomic uint64_t ws_connections_total; // upgraded to a WebSocket (a 101 sent)
	_Atomic uint64_t ws_connections_active;
	_Atomic uint64_t http_replies; // answered with plain HTTP: polls, pages, refused upgrades
	_Atomic uint64_t streams_total;
	_Atomic uint64_t streams_active;
	_Atomic uint64_t refused_connection_rate;
	_Atomic uint64_t refused_connection_limit;
	_Atomic uint64_t refused_reputation;
	_Atomic uint64_t blocked_filter;
	_Atomic uint64_t blocked_egress;
	_Atomic uint64_t throttled_source;
	_Atomic uint64_t throttled_dest;
	_Atomic uint64_t throttled_syns;
	_Atomic uint64_t throttled_lookups;
	_Atomic uint64_t queue_budget_pauses;
	_Atomic uint64_t udp_warp_marked;
	_Atomic uint64_t udp_warp_direct;
	_Atomic uint64_t udp_warp_refused;
	_Atomic uint64_t tcp_warp_marked;
	_Atomic uint64_t tcp_warp_direct;
	_Atomic uint64_t tcp_warp_refused;
	_Atomic uint64_t udp_warp_bypassed;
	_Atomic uint64_t tcp_warp_bypassed;
	_Atomic uint64_t tcp_proxied;
	_Atomic uint64_t tcp_direct;
	_Atomic uint64_t syn_signatures;
	_Atomic uint64_t ws_closed_violations;
	_Atomic uint64_t auth_failures;
	_Atomic uint64_t wt_sessions_total;
	_Atomic uint64_t wt_sessions_active;
	_Atomic uint64_t wt_handshakes;
	_Atomic uint64_t wt_retries;
	_Atomic uint64_t wt_refused_handshakes;
	_Atomic uint64_t wt_dropped;
	_Atomic uint64_t relay_pipes; // open, whether a stream holds them or the queue still empties them
	struct hw_vlan *vlan;         // NULL unless vlan is on (vlan.c)

	int nworkers;
	// The CONTINUE window actually advertised: buffer-remaining, capped so a full window of
	// maximum-size DATA packets fits in half of stream-queue-max (server_ingress_window).
	uint32_t window;
	// Upload credit's initial window (INFO 0xE4), 0 when it is not offered (server_upload_credit_window).
	uint32_t upload_credit_window;
	// SO_RCVBUF applied to accepted client sockets, 0 for none (server_client_rcvbuf decides).
	int client_rcvbuf;
	int started;
	_Atomic int stopped;
	// A drain (hw_server_drain): under way, until when at the most, and how many workers have no
	// connection left. The last of them to get there stops the server.
	_Atomic int failed; // a worker's loop failed: hw_server_run returns -1
	_Atomic int draining;
	_Atomic int drained;
	int maint_started;
	int maint_stop;
	int warp_on;        // udp-warp-marks is set and this process may mark sockets
	int warp_seen;      // the file existed at the last look
	int warp_published; // whether every worker has warp_given
	int warp_why_code;  // why warp_read is NULL, as an enum hw_warp_status
	_Atomic int warp_stat_status;
	_Atomic int warp_stat_n4, warp_stat_n6;
	_Atomic int wt_renew; // hw_server_wt_renew asked for a new certificate before its time
	int wt_dir_failed;
	int wt_hosts_unpublished;
	_Atomic int reload_req;
	int policy_failed;
	int policy_unpublished;
	int self_addr_count;

	uint16_t port;
	uint16_t https_port_bound; // bound native TLS port when https_port > 0
	uint16_t wt_port;          // bound UDP port, 0 when off

	// WebTransport keys: Retry tokens are sealed with the first and stateless reset tokens derived
	// from the second, so any worker can answer for any other's connection IDs.
	uint8_t wt_token_key[32];
	uint8_t wt_reset_key[32];
	char warp_why[96];              // why it is unusable, for the log
	uint8_t client_key_secret[128]; // proxy-client-key's secret (the configured one, or random)
};

#define HW_STAT_INC(server, field) atomic_fetch_add_explicit(&(server)->field, 1, memory_order_relaxed)

enum conn_state {
	CONN_HTTP = 0,   // reading the request head
	CONN_HTTP_REPLY, // plain HTTP response queued; close once flushed
	CONN_RPROXY,     // handed off to hw_rproxy (HTTP/1.1 or WebSocket/HMR pass-through)
	CONN_WS,         // WebSocket established
	CONN_CLOSED
};

// One Wisp client: a WebSocket, or a WebTransport session (wt set, fd -1: its packets come from
// wt_listener.c and its frames go back there, and rbuf, wbuf and the pipes stay unused). Owned by
// its worker's loop thread.
// Hot I/O, queue, and flag fields are packed into the first three 64-byte cache lines; cold HTTP,
// proxy, TLS, VLAN, and peer address fields live at the tail.
typedef struct hw_conn {
	// Cache line 0 (64 B): loop/transport handles and wire-queue cursors.
	hw_worker *w;
	wt_session *wt;
	int fd;
	enum conn_state state;
	struct hw_conn *flush_next;
	uint64_t wsent;
	uint64_t fr_end;
	size_t pipe_bytes; // sum of the marks' n: what backpressure counts besides wbuf
	size_t queued_out; // bytes waiting in every stream's `out` toward its remote

	// Cache line 1 (64 B): read and write buffers.
	hw_buf rbuf; // bytes from the client not yet parsed
	hw_buf wbuf; // frames to the client not yet written

	// Cache line 2 (64 B): priority queue and hottest per-packet state flags.
	// Frames the client is waiting on (a refill CONTINUE, a pong), sent at the next frame boundary
	// of wbuf instead of behind it (conn_send_ahead).
	hw_buf pri;
	int pri_mid;      // a frame of pri is half sent
	int closing;
	int write_armed;  // HW_EV_WRITE requested
	int flush_queued; // on the worker's flush list
	int paused;       // remote reads suspended: bp_paused or throttled (conn_sync_streams)
	int bp_paused;    // the send queue passed the high-water mark and has not drained yet
	int read_paused;  // client reads suspended: queued_out past conn-queue-max
	int wr_stalled;   // client reads suspended: its own send queue is far past the high-water mark

	// Warm data-path fields (relay pipes, upload/stream credit, bandwidth, framing).
	// Payloads waiting in stream pipes, in queue order. The wire order is wbuf up to marks[0].at
	// (counted in bytes ever taken from wbuf, `wsent`), then that pipe's payload, then on.
	hw_pipe_mark *marks;
	size_t mark_head, mark_count, mark_cap;
	size_t bw_credit; // bytes bought from the bandwidth limiter and not yet spent
	size_t pkt_avg;   // running average DATA payload from this client, 0 until the first
	uint64_t up_epoch;
	size_t read_chunk; // room offered to each recv: grows while reads fill it, decays when idle
	// A large DATA frame being forwarded as it arrives (ws_frames): payload bytes still to come and
	// position in the mask cycle.
	size_t pt_left;
	size_t pt_off;
	// server-queue-max: what this connection holds of the budget (whole BUDGET_CHUNKs) and what was
	// queued toward the client at the last look (conn_backpressure).
	uint64_t budget_held;
	size_t q_client;
	uint64_t stall_ms;  // when a sweep first found the send queue not moving, 0 while it moves
	uint64_t active_ms; // last frame from the client, for idle-timeout-s
	uint64_t wb_unflushed_bytes;
	int budget_paused;
	int throttled;  // reads suspended until throttle_timer fires
	int pipes_held; // streams of this connection that hold a relay pipe (conn_sweep looks at those)
	int wrote;      // bytes left for the client since the worker's last sweep
	int heard;      // a read from the client since the worker's last sweep
	// The last read event stopped at its budget with more of the client's bytes, in packets under
	// CONN_PT_MIN, waiting in the kernel (conn_read): its streams' remotes then relay less per
	// event (stream_read_budget).
	int rd_backlog;
	uint32_t pt_stream;
	// The streams that share the upload budget (conn_window): those that spent a window in the
	// current period of UPLOAD_ACTIVE_MS (up_cur) or the one before (up_prev), and those whose
	// refill is held behind a slow remote (up_held). Idle streams and UDP are in none of them.
	uint32_t up_cur, up_prev, up_held;
	// WebTransport lanes: the lane of the packet being handled, which a stream it opens rides, and
	// the lanes whose streams' remotes are paused for their own queue (conn_backpressure).
	int rx_lane;
	uint32_t lane_paused;
	// Stream credit: whether the server's INFO offered it, and the initial window the client named
	// (at least HW_WISP_CREDIT_MIN), 0 while it is off. Every TCP and Twisp stream opened while it
	// is set starts with that window (stream_new).
	int credit_offered;
	uint32_t credit_window;
	// Upload credit: the initial window per stream once both INFOs named it, 0 while it is off. Every
	// TCP and Twisp stream opened while it is set counts its uploads in bytes (stream_new).
	int up_offered;
	uint32_t up_window;
	int stream_confirm; // v2 extension: CONTINUE a stream once it connects
	int is_v2;
	int handshake_done; // v2: client INFO received; v1: always
	int authenticated;
	uint8_t pt_mask[4];
	uint8_t wb_dom;     // enum hw_wb_domain
	uint8_t wb_counted; // 1 if counted in wb_dom_sessions_opened (Wisp WS or WT session, NOT app_ws)
	uint8_t read_edge_missed;

	// Cold fields: stream table/cache, fragmentation, timers, HTTP, proxy, TLS, VLAN, addresses.
	hw_buf frag;     // reassembly of a fragmented binary message
	hw_smap sigdets; // "ip:port" -> hw_sigdet (SYN-flood signature per destination)
	hw_map streams;  // stream_id -> hw_stream
	struct hw_stream *scache_ptr[64];
	struct hw_conn *lprev, *lnext; // worker->conns list
	hw_auth_req *auth_req;         // a hashed password is being checked: the INFO exchange waits for it
	hw_timer *handshake_timer;
	hw_timer *throttle_timer; // bandwidth pause
	uint64_t throttle_until;  // hw_now_ms when the pause may end (the timer re-arms short of it)
	size_t head_scanned;      // bytes of rbuf already searched for the end of the HTTP head
	size_t udp_rcvbuf;        // receive buffers its UDP streams asked for (udp-recv-buffer-per-conn)
	// Re-homing (conn.c): while a move is under way, the worker it goes to and the CONNECT that
	// worker handles first.
	struct hw_worker *move_to;
	uint8_t *move_pkt;
	size_t move_len;
	// Virtual LAN (vlan.c): state once negotiated; NULL otherwise.
	struct vlan_conn *vlan;
	// Static file streaming (sendfile) for CONN_HTTP_REPLY.
	uint64_t file_off;
	uint64_t file_rem;
	int file_fd;         // >= 0 while sendfile bytes remain for CONN_HTTP_REPLY
	int file_cache_slot; // >= 0 when file_fd is borrowed from w->open_files[slot]
	uint64_t http_ka_deadline_ms;
	size_t tls_wpend_len;
	// Active reverse proxy session when state == CONN_RPROXY.
	struct hw_rproxy *rproxy;
	// Native server-side TLS state when accepted on worker->tls_listen_fd.
	struct hw_tls_tcp_conn *tls;
	// Zero-overhead raw UDP session (`krunk_raw_udp /knet/`) when upgraded over WS.
	struct hw_knet_bridge *knet_br;
	struct hw_knet_raw_session *knet_raw;
	// Active in-process hw_app_module_v1 WebSocket session (`use <app>;` on_ws) or JS runtime WS.
	struct hw_app_ws_state *app_ws;
	// Active streaming HTTP response for Next.js / V8 runtime (SSE / chunked / ReadableStream).
	struct hw_js_stream_state *js_stream;
	// Pinned outbound IPv4 source for every stream of this connection (egress-source-pool), network order.
	// 0 = not pinned: the kernel picks a source per socket.
	uint32_t egress_src;
	int frag_active;
	uint16_t frag_count;
	int violations;
	int ws_counted;   // counted in server->ws_connections_active
	int conn_slot;    // holds one of server->connections
	int ip_slot;      // holds one of server->conns_per_ip for c->ip
	int head_slot;    // holds one of server->heads_per_ip for c->ip, the peer's until the head is read
	uint32_t wt_code; // WebTransport: the session close code conn_close sends (ws_fail's code)
	int wt_info_first; // the server opened lane 0: the client's next packet must be its INFO
	int continue_sent; // ... and the stream-0 CONTINUE went out with the server's INFO
	// Transparent HTTP/S (INFO 0xE5): offered when transparent_domains is non-empty, negotiated
	// once the client's INFO names 0xE5 back.
	int thttp_offered;
	int thttp_negotiated;
	int pb_offered;
	int pb_negotiated;
	int stream_cap; // effective max streams (reputation THROTTLE tier lowers it)
	enum hw_rep_tier tier;
	int placed;       // placed for its first stream
	int udp_counted;  // counted in the UDP half of its worker's placement word
	int vlan_offered; // Virtual LAN offered in the server's INFO
	int knet_raw_mode;
	uint32_t http_reqs; // HTTP requests completed on this TCP connection
	uint8_t http_keepalive;  // 1 if current CONN_HTTP_REPLY / CONN_RPROXY keeps socket open
	uint8_t ip_pinned;       // 1 once request #1 from loopback tls_edge_bridge pinned c->ip
	uint8_t in_http_process; // re-entrancy guard while inside http_process()
	uint8_t is_cf;
	uint8_t rproxy_rd_truncated;
	const struct hw_site *wisp_site;             // site matched at Wisp WS upgrade (for holt_filter enforcement)
	struct hw_site_table *wisp_sites_ref;        // refcount keeping wisp_site alive across SIGHUP reloads
	struct sockaddr_storage peer_addr;
	char client_key[HW_WARP_CLIENT_KEY_LEN + 1]; // proxy-client-key: this client's, else ""
	char ip[HW_IP_STR_LEN];                      // client IP after trusted-proxy headers, for policy
	char peer[HW_ADDR_STR_LEN];                  // socket peer, with port, for logs
} hw_conn;

enum stream_state {
	STREAM_RESOLVING = 0,
	STREAM_CONNECTING,
	STREAM_PROXY, // TCP to the proxy is up; SOCKS5/CONNECT handshake in progress
	STREAM_OPEN,
	STREAM_CLOSED
};

enum proxy_phase {
	PROXY_PHASE_GREETING = 0, // SOCKS5: waiting for the method choice
	PROXY_PHASE_AUTH,         // SOCKS5: waiting for the username/password result
	PROXY_PHASE_CONNECT       // SOCKS5: waiting for the reply; HTTP: waiting for the status
};

// Cold dial, proxy-handshake and transparent-HTTP state for a stream. Allocated when a stream is
// created and recycled back to its worker's dial_pool as soon as a TCP/UDP/TERM stream finishes
// connecting (stream_connected), keeping live open hw_stream objects compact (~240 bytes instead
// of ~1.75 KiB). HW_STREAM_HTTP keeps it until stream_close.
typedef struct hw_stream_dial {
	struct hw_stream_dial *pool_next; // freelist link while in worker->dial_pool
	uint64_t ct_deadline_ms;          // connect-timeout deadline while on worker->ct_head
	int naddrs;
	int addr_idx;
	enum proxy_phase proxy_phase;
	uint8_t literal_host; // host is an IP literal: a proxy gets the address, not a name
	hw_buf pin;           // upstream proxy handshake / transparent HTTP TLV ingress buffer
	socklen_t addr_lens[HW_STREAM_MAX_ADDRS];
	struct sockaddr_storage addrs[HW_STREAM_MAX_ADDRS];
	char dest[HW_IP_STR_LEN + 8]; // "ip:port" of the address being tried
	char host[256];
	char thttp_ip[HW_IP_STR_LEN];
} hw_stream_dial;

// One relayed TCP, UDP or PTY stream. Owned by its connection's loop thread.
// Hot data-path fields sit in the first two cache lines; cold dial/proxy fields live in `dial`.
typedef struct hw_stream {
	hw_conn *conn;
	hw_spipe *pipe; // opened when the stream goes bulk, given back when it leaves or idles
	uint32_t id;
	int fd;
	int lane;           // WebTransport: the lane its CONNECT came on, which every packet of it goes on
	uint32_t remaining; // DATA packets left before we owe the client a CONTINUE
	int batched;        // entries this stream holds in its worker's ingress batch
	uint16_t port;
	uint8_t type;              // HW_STREAM_TCP / HW_STREAM_UDP / HW_STREAM_TERM / HW_STREAM_HTTP
	uint8_t state;             // enum stream_state
	uint8_t read_armed;        // remote read events currently armed on the loop
	uint8_t bulk;              // the remote delivers full reads: relay through the pipe (conn_splice_data)
	uint8_t bulk_miss;         // consecutive small splices; enough of them end bulk mode
	uint8_t parked;            // reads stopped until the queue has taken enough of the stream's pipe to read again
	uint8_t pipe_used;         // the pipe was filled since the last sweep (conn_sweep_pipes)
	uint8_t detached;          // hung up while reads were paused: off the loop until they resume
	uint8_t heard;             // the remote has sent something since the client last did
	uint8_t continue_due;      // the window closed while `out` still had bytes queued
	uint8_t up_held;           // counted in conn->up_held instead: its refill waits for `out` to drain
	uint8_t via_proxy;         // TCP through the proxy (decided once the addresses are known, begin_dial)
	uint8_t syn_held;          // holds one of server->in_flight_syns
	uint8_t syn_ip_held;       // ... and one of server->syns_per_ip for the client's IP
	uint8_t denied;            // close reason of the last address policy refused (dest_policy), 0 for none
	uint8_t timed;             // STREAM_TIMED_*
	uint8_t warp_slot;         // udp-warp-marks tunnel index + 1 (0: none)
	uint8_t ka_list;           // see ka_prev
	uint8_t thttp_head_seen;   // HW_STREAM_HTTP: REQ_HEAD already processed
	uint8_t thttp_req_done;    // HW_STREAM_HTTP: request body complete
	uint8_t pb_submitted;      // HW_STREAM_PAGE_BUNDLE: request submitted to stomp_edge worker pool
	uint8_t udp_burst;         // UDP: 1 when receiving bursts (use recvmmsg batch), 0 for single-dgram zero-copy recv
	uint8_t udp_single_streak; // consecutive single-dgram recvmmsg wakes before decaying udp_burst
	uint8_t edge;              // socket registered with HW_EV_EDGE (EPOLLET)
	uint8_t poolable;          // plain IPv4 EPOLLET TCP socket eligible for AF_UNSPEC reuse pool
	uint8_t wrote_once;        // TCP: at least one send() already ran on this socket
	uint8_t nodelay_set;       // TCP: TCP_NODELAY already applied lazily
	uint8_t internal_direct;   // matched internal-route: bypass WARP, proxy, and private-IP egress block
	uint8_t is_ws_handoff;     // AF_UNIX socketpair handed off from libstomp_edge.so (not a TCP socket)
	// Stream credit: DATA payload bytes queued toward the client so far, and the most the client
	// lets it have (raised by CREDIT, never lowered). UINT64_MAX for a stream that is not counted
	// (UDP, or credit off), which therefore never reaches it.
	uint64_t credit_sent;
	uint64_t credit_limit;
	// Upload credit: DATA payload bytes the client has sent on the stream, and the most it may
	// have sent (raised by the server's UPLOAD_CREDIT, never lowered). up_limit 0: the stream is
	// paced by CONTINUE's packet window instead (UDP, or upload credit off).
	uint64_t up_recv;
	uint64_t up_limit;
	// Where its last frame toward the client ends in the connection's wbuf, in wsent's count (the
	// mark's position for a spliced one): its refill CONTINUE goes ahead of the queue only once
	// that has been sent (conn_send_continue).
	uint64_t q_end;
	uint64_t up_epoch; // the period it last spent a window in (conn_window), 0 for never
	size_t out_slack;  // bytes `out` may hold past stream-queue-max: a confirm's window (stream_connected)
	size_t pkt_avg;    // running average DATA payload on this stream, 0 until the first
	hw_buf out;        // toward the remote; UDP entries are [u32 len][datagram]
	uint64_t t_us;     // when the phase being timed began (resolve, dial, open or client's first DATA)
	size_t rcvbuf;     // UDP: the receive buffer it asked for, counted in conn->udp_rcvbuf (udp-recv-buffer)
	// On one of the worker's keepalive_new lists (ka_list - 1 says which, 0: none) until
	// the sweep gives its socket keepalive. Also reused as the freelist link in worker->stream_pool.
	struct hw_stream *ka_prev, *ka_next;
	uint64_t ct_deadline_ms; // connect-timeout deadline while on worker->ct_head (ka_list == 3)
	hw_stream_dial *dial;    // NULL once connected (TCP/UDP/TERM) or on direct IPv4 fast path
	hw_resolve_req *resolve;
	hw_timer *connect_timer;
	hw_thttp_req *thttp_req;
	void *pb_job;          // HW_STREAM_PAGE_BUNDLE: refcounted async job handle
	void *stomp_gen;       // pinned stomp_edge_gen handle for is_ws_handoff streams
	pid_t pid;             // Twisp
	struct vlan_end *vlan; // a stream between two vLAN members: no socket, its other leg is a stream (vlan.c)
} hw_stream;

#define STREAM_TIMED_DATA  1 // the client has sent DATA
#define STREAM_TIMED_FIRST 2 // the remote's first byte is counted (or never will be: a terminal)

// Fast stream lookup: 64-entry direct-mapped cache avoids hw_map_get probing on multiplexed traffic.
static inline hw_stream *conn_find_stream(hw_conn *c, uint32_t id) {
	hw_stream *s = c->scache_ptr[id & 63u];
	if (s && s->id == id) return s;
	s = hw_map_get(&c->streams, id);
	if (s) c->scache_ptr[id & 63u] = s;
	return s;
}

// Stream credit spent: the stream may not read its remote until a CREDIT raises the limit.
static inline int stream_credit_held(const hw_stream *s) {
	return s->credit_sent >= s->credit_limit;
}

// The most one read from the remote may take for the client: cap, or what is left of the credit.
static inline size_t stream_credit_cap(const hw_stream *s, size_t cap) {
	uint64_t left = s->credit_limit - s->credit_sent;
	return left < cap ? (size_t)left : cap;
}

// Whether a stream reads from its remote: not while the connection's send queue or bandwidth
// holds every stream (c->paused), nor while its own lane's queue holds its lane (WebTransport),
// nor while its own credit is spent.
static inline int conn_stream_paused(const hw_conn *c, const hw_stream *s) {
	return c->paused || (c->lane_paused >> s->lane & 1u) || stream_credit_held(s);
}

// conn.c
void conn_accept(hw_worker *w, int fd, const struct sockaddr *peer);
void conn_accept_tls(hw_worker *w, int fd, const struct sockaddr *peer);
// Loop thread of w: a connection another worker re-homed here (server_hand_conn) arrives.
void conn_arrive(hw_worker *w, hw_conn *c);

// server.c: where a connection whose first stream is UDP, on `self`, should live. The worker it
// should move to, with both halves of its placement word already raised for it; NULL to stay,
// with self's UDP half raised instead. server_udp_home_undo takes back a move that could not be
// made.
hw_worker *server_udp_home(hw_worker *self);
void server_udp_home_undo(hw_worker *self, hw_worker *to);
// Gives a connection that is already off its loop to `to`'s inbox (conn_arrive runs there). 1 when
// `to` has it, 0 when it could not be given and the caller still owns it.
int server_hand_conn(hw_worker *to, hw_conn *c);

// conn.c, for wt_listener.c: the WebTransport side of a connection.
// A connection for a WebTransport CONNECT from peer (the UDP address: no proxy header is ever
// read there). NULL on allocation failure.
hw_conn *conn_wt_new(hw_worker *w, wt_session *s, const struct sockaddr *peer);
// The connection-level checks of the WebSocket upgrade, in its order, for the CONNECT's origin
// and offered protocols. The HTTP status to answer: 200 admits the connection (it holds its slots,
// and is v2 when protocols was offered and enable-v2 is on); anything else refuses it, and the
// caller detaches and closes it.
int conn_wt_admit(hw_conn *c, const char *origin, const char *protocols);
// The session is open (the client's Wisp stream exists): the v1 or v2 opening, as after a 101.
void conn_wt_open(hw_conn *c);
// One whole Wisp packet from a lane (0 is the Wisp stream), or from a datagram (lane -1: only DATA
// for a UDP stream is acted on there). The bytes are only valid during the call. May close the
// connection.
void conn_wt_packet(hw_conn *c, const uint8_t *data, size_t len, int lane);
// Something may have left the send queue (an ACK, a flush): re-evaluate backpressure.
void conn_wt_progress(hw_conn *c);

// wt_listener.c
// The UDP sockets, one per worker where datagrams can be steered (else one, on worker 0), and the
// certificate. Called by hw_server_new after the workers exist. 0, or -1 (logged).
int wt_listener_init(hw_server *s);
// The server is stopping: every session of the worker is closed toward its client (the session's
// close capsule, then QUIC's CONNECTION_CLOSE), sent before this returns, waiting at most
// WT_STOP_FLUSH_MS for a full socket. On the worker's thread, after its loop has stopped; nothing
// is freed (wt_worker_free does that).
void wt_worker_stop(hw_worker *w);
// Every session of the worker, freed in place (shutdown, loops stopped), and the worker's state.
void wt_worker_free(hw_worker *w);
// What wt_listener_init would refuse before it binds: the operator's certificate and key not
// loading as a pair, webtransport-cert-dir not opening. 0, or -1 with the reason in why.
int wt_config_check(const hw_server_config *cfg, char *why, size_t why_cap);
// The maintenance thread's look at the certificate, once a second. Self-signed: a new one every 6
// days, or at once after hw_server_wt_renew. The operator's: read again once either file has
// changed and then stayed as it is for one look, and published only when it loads as at start.
void wt_cert_tick(hw_server *s, int running);
void wt_cert_free(wt_cert *c);

// Thread-safe bounded LRU SNI cache for QUIC (:443/udp) backed by hw_cert_cache.
struct hw_cert_cache;
struct hw_acme_client;
struct hw_cached_cert;
typedef struct hw_wt_sni_cache hw_wt_sni_cache;
hw_wt_sni_cache *hw_wt_sni_cache_new(size_t max_entries, uint32_t ttl_s, uint32_t neg_ttl_s);
void hw_wt_sni_cache_free(hw_wt_sni_cache *c);
void hw_wt_sni_cache_invalidate(hw_wt_sni_cache *c, const char *sni);
void hw_wt_sni_cache_seed(hw_wt_sni_cache *c, const char *sni, struct hw_cached_cert *cert);
size_t hw_wt_sni_cache_size(hw_wt_sni_cache *c);

// Select a QUIC SNI certificate: checks `hosts` (webtransport-cert-dir) first, falls back to
// `sni_cache` + `cert_cache` (hw_cert_cache_get), and enqueues ACME issuance if eligible and
// missing (or expiring within 30 days). Returns 1 if `*chain`, `*chain_len`, `*key` are populated
// (held alive in `*held_out` until the next call or worker teardown), 0 to keep default cert.
int wt_select_cert(hw_wt_sni_cache *sni_cache, struct hw_cert_cache *cert_cache, struct hw_acme_client *acme,
                   const wt_hosts *hosts, const char *sni, const hw_der **chain, size_t *chain_len, const uint8_t **key,
                   struct hw_cached_cert **held_out);
// The body of GET /webtransport.json from this worker's copy, into out. Its length, 0 when it
// does not fit.
size_t wt_json(const hw_worker *w, char *out, size_t cap);
// For conn.c on a WebTransport connection.
int wt_conn_send(wt_session *s, int lane, const uint8_t *pkt, size_t len, int unreliable);
size_t wt_conn_queued(const wt_session *s);
// One lane's share of that queue, and the lanes open now (a bit mask, lane 0 in bit 0).
size_t wt_conn_lane_queued(const wt_session *s, int lane);
uint32_t wt_conn_lanes(const wt_session *s);
// The lanes the server's INFO offers (0 for none), and whether the server opened lane 0.
int wt_conn_lanes_offered(const wt_session *s);
int wt_conn_server_stream(const wt_session *s);
// The client's INFO is done: let every lane's packets through (deferred to the session's settle).
void wt_conn_release(wt_session *s);
size_t wt_conn_datagram_max(const wt_session *s);
void wt_conn_pause(wt_session *s, int paused);
void wt_conn_flush(wt_session *s);
// The connection is closing (conn_close): end the session with code and forget the connection.
void wt_conn_detach(wt_session *s, uint32_t code);
// A per-worker buffer of one frame's payload plus a Wisp header, to lay out a packet in.
uint8_t *wt_conn_scratch(wt_session *s);

// stats.c: a time into a worker's histogram.
void stats_hist_add(hw_whist *h, uint64_t us);
static inline void stats_hist_add_fast(hw_whist *h, uint64_t us) {
	if (us <= (uint64_t)HW_STATS_HIST_BOUNDS_MS[0] * 1000) {
		HW_WSTAT_ADD(h->n[0], 1);
		HW_WSTAT_ADD(h->sum_us, us);
		return;
	}
	stats_hist_add(h, us);
}
// The enum hw_stats_reason of a CLOSE reason.
int stats_reason(uint8_t reason);
// The remote's first byte has reached the client: its time goes into the histograms (stream.c;
// proxy.c for what arrived with the proxy's answer). A no-op after the first.
void stream_time_first(hw_stream *s);
// stats.c: the body of GET /stats, appended to out, for a connection on worker w (whose own copy
// of the WARP state names the tunnels). 0, or -1 when out could not grow.
int stats_json(const hw_worker *w, hw_buf *out);
// Look at policy-file again, and when it holds another policy that loads, give it to the workers
// (server.c). The maintenance thread's, once a second.
void server_policy_tick(hw_server *s);

// Look at udp-warp-state again and give the workers what it now means (server.c). The maintenance
// thread does this every second; running 0 means the workers have not started, so their copies
// are set in place. Exposed for tests, which drive it by hand.
void server_warp_refresh(hw_server *s, int running);
// Queue one Wisp packet (already laid out) as a binary WebSocket frame.
int conn_send_packet(hw_conn *c, const uint8_t *packet, size_t len);
// Queue a DATA packet for stream s with `len` payload bytes copied from `data`.
int conn_send_data(hw_conn *c, hw_stream *s, const uint8_t *data, size_t len);
int conn_send_data_batch(hw_conn *c, hw_stream *s, uint8_t *const *bufs, const size_t *lens, int count,
                         int has_headroom);
// Zero-copy recv directly from s->fd into c->wbuf behind a WS+Wisp DATA header (non-WT, up to fmax).
// Returns bytes read (> 0), 0 on EOF, -1 with errno on recv error, or -2 when caller should fall back.
ssize_t conn_recv_data(hw_conn *c, hw_stream *s, size_t max);
// Relay what the stream's remote has to read, at most max bytes (its credit; > 0), as one DATA
// packet without copying it through user space. Returns the bytes relayed (> 0), 0 on remote EOF,
// -1 with errno from the remote read (EAGAIN: nothing to read), -2 when the copying path (recv
// into scratch + conn_send_data) must be used instead, or -3 when the payloads still owed from its
// pipe leave no room for a read: the caller waits for the queue (stream_park). A failure toward the client closes the
// connection: check c->closing.
ssize_t conn_splice_data(hw_conn *c, hw_stream *s, size_t max);
size_t conn_frame_payload_max(const hw_conn *c);
// The stream is closing, or done with its pipe for now: free the pipe, or leave it to the queue
// when a payload is still in it.
void conn_pipe_drop(hw_stream *s);
int conn_send_continue(hw_conn *c, uint32_t stream_id, uint32_t remaining);
int conn_send_continue_queued(hw_conn *c, uint32_t stream_id, uint32_t remaining);
void conn_flush_now(hw_conn *c);
// A CLOSE for a CONNECT refused before it was a stream (counted so in the stats), or for stream 0.
// UPLOAD_CREDIT for a stream: written at once like a CONTINUE, for the same reason.
int conn_send_upload_credit(hw_conn *c, uint32_t stream_id, uint64_t limit);
// Upload credit's per-stream budget now: upload-window shared by the client's streams, at least
// UPLOAD_BUDGET_MIN, at most the initial window.
uint64_t conn_upload_budget(const hw_conn *c);
int conn_send_close(hw_conn *c, uint32_t stream_id, uint8_t reason);
// The same for a stream that is gone already, on the lane it rode (WebTransport; a WebSocket has
// one): stream_close's CLOSE.
int conn_send_close_lane(hw_conn *c, uint32_t stream_id, uint8_t reason, int lane);
// Flush what can be written now; arms HW_EV_WRITE for the rest. Closes the conn on error.
void conn_flush(hw_conn *c);
// The loop's batch-end hook (ud is the hw_worker): write every connection's deferred frames.
void conn_batch_end(hw_loop *loop, void *ud);
// Tear down the client and all its streams; the memory is released on the next loop iteration.
void conn_close(hw_conn *c);
// Shutdown only: tear down and free a connection synchronously (the loop is no longer running).
void conn_shutdown_free(hw_conn *c);
// Build s->webclient_page from the embedded client and cfg.webclient_wisp_url (no-op when the URL
// is empty). Returns 0, or -1 with errno on allocation failure.
int webclient_page_build(hw_server *s);
// Flood-protection violation: counts toward ws-close-after-violations. Returns 1 if that closed
// the connection.
int conn_violation(hw_conn *c, const char *reason);
// Bandwidth accounting for `bytes` in either direction; pauses the connection when over budget.
void conn_charge_bandwidth(hw_conn *c, size_t bytes);
// The window to hand TCP stream s on its next CONTINUE, called when s has just spent one: the
// connection's in-flight byte budget (upload-window) shared between the streams that are
// uploading now, in packets of the size s sends, never above the advertised maximum
// (server->window) and never below a few packets. Counts s as uploading from now on.
uint32_t conn_window(hw_conn *c, hw_stream *s);
// held 1: s has spent its window and its CONTINUE is held until its queue drains, and it keeps
// its share of the upload budget for as long as that takes. held 0: the CONTINUE has gone, and s
// counts as uploading from now on, as after conn_window.
void conn_upload_hold(hw_conn *c, hw_stream *s, int held);
// s is closing: it no longer shares the upload budget.
void conn_upload_forget(hw_conn *c, hw_stream *s);
// What one client may have in flight toward its remotes across its streams: upload-window, or
// ws-write-high-water when that is 0 (the budget the refill CONTINUE and QUIC's credit share out).
// Upload credit's smallest initial window and per-stream budget (docs/extensions.md).
#define UPLOAD_CREDIT_MIN (64 * 1024)
#define UPLOAD_BUDGET_MIN (256 * 1024)
static inline size_t cfg_upload_window(const hw_server_config *cfg) {
	return cfg->upload_window ? cfg->upload_window : cfg->ws_write_high_water;
}
// Bytes entered or left a stream's queue toward its remote. Past conn-queue-max the connection
// stops reading the client (never closes anything) and resumes at half the mark.
void conn_queue_add(hw_conn *c, size_t n);
void conn_queue_sub(hw_conn *c, size_t n);
// The worker's periodic pass over its connections: closes one whose send queue has not moved for
// client-write-timeout-s, or (idle-timeout-s) one with no streams that has sent nothing for that long.
void conn_sweep(hw_worker *w);
// A drain's pass (hw_server_drain): closes the connections a drain no longer waits for, or with
// `final` all of them.
void conn_drain(hw_worker *w, int final);
// Send immediate WS 1012 (Service Restart) close frames when a worker loop stops.
void conn_worker_stop(hw_worker *w);
// worker-watchdog-s (server.c): the index of the first worker whose loop has not come round for
// limit_ms at `now`, or -1.
int server_watchdog_stale(const hw_server *s, uint64_t now, uint64_t limit_ms);
// For the heartbeat: the streams open on the worker's connections, and the bytes those hold queued
// toward their clients and their remotes.
void conn_tally(hw_worker *w, uint64_t *streams, uint64_t *queued);
// Reputation shortcuts (no-ops when disabled).
void conn_rep_source(hw_conn *c, enum hw_rep_event e);
void conn_rep_dest(hw_conn *c, const char *dest, enum hw_rep_event e);

// auth.c
hw_auth *auth_new(void);
void auth_free(hw_auth *a);
// Hash `pass` the way `stored` (a crypt(3) hash) was made, on the pool, and run cb on `loop` with
// whether they match. With `known` zero the work is done and the answer is always no: a name that
// does not exist must cost what one that does costs. NULL when too many checks are waiting, or
// out of memory: nothing will be called. The result belongs to the pool; keep it only to cancel.
hw_auth_req *auth_check(hw_auth *a, hw_loop *loop, const char *pass, const char *stored, int known, hw_auth_cb cb,
                        void *ud);
// The caller is going away: cb will not run. Loop thread only.
void auth_cancel(hw_auth_req *req);

// stream.c
void stream_open(hw_conn *c, uint32_t id, uint8_t type, const char *host, size_t host_len, uint16_t port);
// DATA from the client. Takes care of flow control and queuing. For an idle TCP stream the bytes
// are not written yet: `data` joins the worker's batch and must stay valid until
// stream_batch_flush(), which the caller runs before the memory behind it can change.
void stream_on_data(hw_stream *s, const uint8_t *data, size_t len);
// The same for one piece of a DATA packet that is forwarded while it is still arriving; only the
// piece with `final` set counts against the flow-control window.
void stream_on_data_part(hw_stream *s, const uint8_t *data, size_t len, int final);
// Write the worker's pending batch to its stream (one sendmsg), queue what the socket did not
// take and settle flow control for the packets in it. May close the stream or the connection.
void stream_batch_flush(hw_worker *w);
// Close the remote side, tell the client when send_close, remove from the connection, free.
void stream_close(hw_stream *s, uint8_t reason, int send_close);
// Stop/resume reading from the remote (connection-level backpressure). A resume does nothing for a
// stream that is parked or whose credit is spent: those resume when their own hold ends.
// A stream with no socket for a vLAN bridge (vlan.c): open at once, credit and upload credit as
// stream_new would give it, on `lane`. NULL when it cannot be made (nothing is sent).
hw_stream *stream_new_vlan(hw_conn *c, uint32_t id, uint8_t type, int lane);

// ---- virtual LAN (vlan.c; docs/extensions.md, "0xE6 virtual LAN")

// "a.b.c.d/len" with len 8 to 24 into the network (host byte order) and its length. 0, or -1.
int vlan_prefix_parse(const char *text, uint32_t *net, int *len);
// The process-wide room table, made in hw_server_new when vlan is on, freed in hw_server_free.
struct hw_vlan *vlan_new(hw_server *srv);
void vlan_free(struct hw_vlan *v);
// hw_server_free, after the workers joined: posting to their loops would leak, so it stops.
void vlan_shutdown(hw_server *srv);
// The server INFO's meta (7 bytes) for this server.
void vlan_info_meta(const hw_server *srv, uint8_t meta[7]);
// The client's INFO named 0xE6 with these flags (credit and upload credit named too): set it up.
void vlan_conn_start(hw_conn *c, uint8_t flags);
// The connection is closing (conn_close, before its streams): leave the room. Then, after the
// streams are gone, vlan_conn_free.
void vlan_conn_close(hw_conn *c);
void vlan_conn_free(hw_conn *c);
// A VLAN packet from the client.
void vlan_on_packet(hw_conn *c, const hw_wisp_packet *p);
// A CONNECT on a vLAN session: 1 when it was the vLAN's (answered or opened), 0 when it is an
// ordinary one for stream_open. id has been checked to be free and under the stream cap.
int vlan_connect(hw_conn *c, uint32_t id, uint8_t type, const char *host, size_t host_len, uint16_t port);
// Hooks from stream.c and conn.c for a stream with s->vlan.
void vlan_stream_data(hw_stream *s, const uint8_t *data, size_t len);
void vlan_stream_resume(hw_stream *s);
void vlan_stream_client_close(hw_stream *s, uint8_t reason);
void vlan_stream_gone(hw_stream *s, uint8_t reason, int send_close);
// Maintenance thread: rooms empty for vlan-room-idle-s are gone.
void vlan_maint_tick(hw_server *srv);
void vlan_stats(const hw_server *srv, uint64_t *rooms, uint64_t *members, uint64_t *streams, uint64_t *dropped);
// Everything queued toward the client: wbuf, pipe payloads, pri (or the WebTransport session's).
size_t conn_queued_bytes(const hw_conn *c);

void stream_pause(hw_stream *s);
void stream_resume(hw_stream *s);
// A bulk stream's pipe is too full of payloads still owed to take a read: stop reading the remote
// until the queue has written one of them (stream_unpark, from conn_flush).
void stream_park(hw_stream *s);
void stream_unpark(hw_stream *s);
// The remote (or proxy handshake) is up: finish opening the stream toward the client and send what
// it queued meanwhile. 0 when the stream is open, -1 when that closed it (or the connection): the
// stream is freed then, and a caller with more to do tests the result, never s->state.
int stream_connected(hw_stream *s);
// Give keepalive to the TCP streams that opened before the previous sweep and are still open, and
// start the next generation. From the worker's sweep timer; O(streams opened since).
void stream_keepalive_sweep(hw_worker *w);
void stream_pools_free(hw_worker *w);
// Adopt an already-connected fd (a PTY master for Twisp): register it on the loop and open the
// stream. Closes the stream on failure.
void stream_adopt(hw_stream *s, int fd);
// Allocate and register a stream in state RESOLVING with no fd. NULL when the connection refused
// it (a CLOSE has been sent).
hw_stream *stream_new(hw_conn *c, uint32_t id, uint8_t type, const char *host, size_t host_len, uint16_t port);

// The bytes one read event may relay from a bulk stream's remote: STREAM_MAX_READS_PER_EVENT
// pipes' worth, or STREAM_YIELD_FRAMES frames while its client has bytes waiting (rd_backlog).
size_t stream_read_budget(const hw_stream *s);

// The DATA payload cap a worker's WebSocket clients get next (hw_worker.frame_max), from the one
// in force (cur) and how much CPU its thread used (cpu_us) over the last wall_us: HW_FRAME_BUSY_MAX
// from 75% busy, HW_FRAME_MAX under 60%, and cur between the two or when wall_us is 0 (server.c).
size_t worker_frame_cap(size_t cur, uint64_t cpu_us, uint64_t wall_us);

// How long a connect to sa may take: connect-timeout-ms, or family-fallback-ms while an address
// of the other family is still to be tried.
int stream_attempt_timeout_ms(const hw_stream *s, const struct sockaddr *sa);

// proxy.c
// Parse "socks5://[user:pass@]host[:port]" (socks5h:// is the same thing) / "http://..." into out.
// -1 with err on a bad URL.
int proxy_config_parse(const char *url, hw_proxy_config *out, char *err, size_t err_cap);
// Resolve the proxy host once. -1 with errno when it cannot be resolved.
int proxy_config_resolve(hw_proxy_config *p);
// The TCP connection to the proxy is up: send the first handshake bytes. -1 = stream closed.
int proxy_start(hw_stream *s);
// Bytes arrived from the proxy during the handshake. 1 = done (stream_connected was called),
// 0 = need more, -1 = failed (stream closed).
int proxy_on_data(hw_stream *s, const uint8_t *data, size_t len);

// twisp.c
// CONNECT with stream type TERM: fork a PTY running `command`. Sends CLOSE on failure.
void twisp_open(hw_conn *c, uint32_t id, const char *command, size_t len);
void twisp_resize(hw_stream *s, uint16_t rows, uint16_t cols);
// Called from stream_close for TERM streams: kill and forget the child.
void twisp_kill(hw_stream *s);

// egress.c: 0 when the policy lets a remote address through, -1 (with the class in *why) when not.
int egress_allowed(const hw_server_config *cfg, const struct sockaddr *sa, enum hw_addr_class *why);

// thttp.c
struct hw_thttp_req_head;
int thttp_has_h3(void);
hw_thttp *thttp_new(const hw_server_config *cfg);
void thttp_free(hw_thttp *t);
hw_thttp_req *thttp_submit(hw_thttp *t, hw_loop *loop, const char *host, uint16_t port, const char *resolved_ip,
                           const char *client_ip, const struct hw_thttp_req_head *head, hw_thttp_data_cb on_data,
                           hw_thttp_done_cb on_done, void *ud);
int thttp_push_body(hw_thttp_req *req, const uint8_t *data, size_t len);
void thttp_end_body(hw_thttp_req *req);
void thttp_set_paused(hw_thttp_req *req, int paused);
void thttp_cancel(hw_thttp_req *req);

// server.c
void server_tune_socket(const hw_server *s, int fd, int is_tcp);
enum hw_wb_domain hw_wb_classify_host(const hw_worker *w, const char *host);

// apps/wispbaby.c
void hw_wispbaby_bind_server(const hw_server *s);
void hw_wispbaby_unbind_server(const hw_server *s);
void hw_wispbaby_record_client(const char *ip, uint64_t bytes, uint64_t sessions);
void hw_wispbaby_record_client_close(const char *ip);
void hw_wispbaby_record_byod_host(const char *host, size_t len);
void hw_wispbaby_sample_now(int64_t dt_ms);

#endif
