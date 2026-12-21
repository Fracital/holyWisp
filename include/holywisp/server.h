/*
 * holywisp/server.h - the Wisp server as a library.
 *
 * hw_server_new() binds the listeners (so the port is known before anything runs), hw_server_run()
 * or hw_server_start() spins up the workers, hw_server_stop() is callable from any thread or a
 * signal handler's deferred path, hw_server_free() joins and releases everything.
 */
#ifndef HOLYWISP_SERVER_H
#define HOLYWISP_SERVER_H

#include "holywisp/dns.h"
#include "holywisp/filter.h"
#include "holywisp/reputation.h"
#include "holywisp/warp.h"

#include <stddef.h>
#include <stdint.h>

#define HW_MAX_PASSWORD_USERS  64
#define HW_MAX_TRUSTED_HEADERS 8
#define HW_MAX_ORIGINS         32
#define HW_MAX_WT_PATHS        32
#define HW_MAX_DNS_SERVERS     8
#define HW_MAX_EGRESS_SOURCES  16
#define HW_MAX_INTERNAL_ROUTES 64
#define HW_MAX_SELF_IPS        16

typedef struct hw_password_user {
	char user[64];
	char pass[128]; // plain text, or a crypt(3) hash starting with '$' ($2b$, $6$, $y$ ...)
} hw_password_user;

// Zero-hop internal/local Wisp CONNECT shortcut: matches a host (exact, "*.suffix", or virtual IP)
// and optional port, bypassing WARP, upstream proxy, DNS, and private-IP egress checks to dial
// `target_host[:target_port]` directly over loopback or internal vmbr1.
typedef struct hw_internal_route {
	char pattern[256];     // exact host ("krunk.io"), wildcard ("*.krunk.io"), or virtual IP ("10.77.0.1")
	uint16_t match_port;   // 0 = any port, >0 = only when CONNECT port == match_port
	char target_host[128]; // literal internal IP ("172.16.5.47", "127.0.0.1")
	uint16_t target_port;  // 0 = keep client CONNECT port, >0 = rewrite destination port
} hw_internal_route;

typedef struct hw_flood_config {
	int enabled;
	int max_connects_per_source_per_second; // CONNECT packets per client IP
	int max_connects_per_dest_per_second;   // keyed by resolved ip:port
	int max_connects_per_dest_per_minute;
	int max_in_flight_syns;                // TCP connects in progress, server-wide
	int max_in_flight_syns_per_ip;         // ... and per client IP, so one client cannot hold them all
	int max_concurrent_connections;        // WebSocket clients, server-wide
	int max_concurrent_connections_per_ip; // ... and per client IP
	// Connections from one address that have not finished their HTTP request head, counted from
	// accept, before anything is read (a trusted proxy's are not counted). 0 = unlimited.
	int max_handshakes_per_ip;
	int syn_signature_enabled;
	int syn_signature_window_ms;
	int syn_signature_min_samples;
	double syn_signature_failed_ratio;
	int ws_close_after_violations; // 0 = never
	int log_blocked_dials;
} hw_flood_config;

typedef struct hw_server_config {
	char host[256]; // bind address; "" = all interfaces
	uint16_t port;
	int workers; // 0 = one per CPU

	// What clients may reach.
	int allow_tcp;
	int allow_udp;
	int allow_direct_ip; // literal IPs in CONNECT
	int allow_private;   // RFC 1918 etc.
	int allow_loopback;
	int allow_link_local;
	hw_hostlist allow_hosts; // when non-empty, only these
	hw_hostlist block_hosts;
	hw_portset allow_ports; // when non-empty, only these
	hw_portset block_ports;

	// Protocol.
	int enable_v2;
	int enable_twisp;  // PTY streams; needs v2 + password auth
	int stream_credit; // offer stream credit (INFO 0xE2): per-stream byte windows the client grants
	int upload_credit; // offer upload credit (INFO 0xE4): per-stream byte windows the server grants
	// Transparent HTTP/S forwarding (Wisp v2 extension 0xE5, HW_STREAM_HTTP). Disabled unless
	// transparent_domains is non-empty. Only allowlisted hosts may use transparent streams.
	hw_hostlist transparent_domains;
	char transparent_backend[256];   // optional loopback policy hook URL (X-HolyWisp-Proxy-Secret)
	char transparent_ad_origin[128]; // Origin/Referer spoofed for ad-network domains (default "https://fracit.al",
	                                 // "off" disables)
	int transparent_insecure;        // skip upstream TLS cert verify (off; for local self-signed tests)
	int transparent_timeout_ms;      // upstream HTTP/3+H2+H1.1 transfer timeout (default 30000)
	char motd[512];
	hw_password_user password_users[HW_MAX_PASSWORD_USERS];
	int password_user_count;
	int password_required;

	// Who the client is.
	int parse_real_ip;
	hw_cidr trusted_proxies[HW_MAX_CIDRS];
	int trusted_proxy_count;
	char trusted_headers[HW_MAX_TRUSTED_HEADERS][64];
	int trusted_header_count;
	// When set, a trusted proxy is believed only on a request that carries this value in
	// X-HolyWisp-Proxy-Secret: an address in trusted_proxies is then not enough, which matters
	// when the proxy is on loopback and any local process shares its address.
	char trusted_proxy_secret[128];

	// Pages that may open a connection, as the browser names them in Origin ("https://host[:port]",
	// compared without regard to case). Empty: any page. A request with no Origin header is not
	// from a browser and is always let through.
	char allow_origins[HW_MAX_ORIGINS][128];
	int allow_origin_count;
	// A file of more allow-host, block-host, allow-port, block-port, warp-bypass-host and
	// allow-origin lines, added to the ones above and read again while the server runs when it
	// changes. It must load when the server is made; later, one that does not load is logged and
	// the lists in force stay. "" = none.
	char policy_file[256];

	// Per-client limits.
	int connections_limit_per_ip; // new WebSockets per IP per window; 0 = off
	int connection_window_s;
	int bandwidth_limit_kbps; // per IP, both directions; 0 = off
	hw_flood_config flood;
	int reputation_enabled;
	hw_reputation_config reputation;

	// Where streams go.
	char proxy[256];      // socks5://[user:pass@]host:port or http://[user:pass@]host:port; "" = direct
	int proxy_udp_direct; // with a proxy: relay UDP directly (1) instead of refusing it (0)
	// Exit per client and site: the proxy is given each client's key (hw_warp_client_key) as its
	// user name, and the UDP WARP pick hashes "key/site". The secret makes the keys; empty means a
	// random one per process, and then a restart gives every client a new key.
	int proxy_client_key;
	char proxy_client_key_secret[128];
	// With a proxy: only a TCP stream with a resolved address in this list goes through it (by
	// name, as always); every other one is dialled here. Empty: every TCP stream takes the proxy.
	// The edges list the address their router's name gate answers for names it must see itself.
	hw_cidr proxy_only_to[HW_MAX_CIDRS];
	int proxy_only_to_count;
	// TCP streams dialled here (no proxy, or not in proxy-only-to) are marked for the WARP tunnel
	// the udp-warp state gives, as UDP is. Unlike UDP, no usable state, no tunnel for the family
	// and a mark that cannot be set all follow tcp-warp-fallback: refuse (0) or unmarked (1).
	int tcp_warp;
	int tcp_warp_fallback_direct;
	// Names whose streams never go through WARP: unmarked, whatever the state says, UDP and TCP
	// dialled here alike ("youtube.com" exactly, "*.youtube.com" its subdomains). The router is
	// given the same list for the TCP it dials, so such a site leaves from one address.
	hw_hostlist warp_bypass_hosts;
	// UDP through WARP tunnels (Linux, CAP_NET_ADMIN): a UDP socket is given the firewall mark of
	// the tunnel the edge router would send its site through (holywisp/warp.h). The marks the
	// state file may choose from, and the file the router publishes its healthy tunnels in. Both,
	// or neither. A file that is missing, unreadable, malformed or older than the max age means
	// no marks: UDP goes out directly, as it does without these keys.
	uint32_t udp_warp_marks[HW_WARP_MAX_TUNNELS];
	int udp_warp_mark_count;
	char udp_warp_state[256];
	int udp_warp_state_max_age_s;             // 0 = never too old
	int udp_warp_fallback_direct;             // the file lists no tunnel for the family: direct (1) or refuse (0)
	char dns_servers[HW_MAX_DNS_SERVERS][64]; // "ip" or "ip:port"; empty = system resolver
	int dns_server_count;
	int dns_ttl_s;          // cache lifetime cap
	int dns_negative_ttl_s; // failed lookups
	int dns_order;          // enum hw_dns_order
	int dns_timeout_ms;
	// Lookups one client address may have waiting for or in the resolver at once; one more is
	// closed 0x49 and counts as a violation. 0 = no limit. Not part of flood protection: the
	// resolver is shared whether or not the limiters are on.
	int max_pending_lookups_per_ip;

	// Native C11 egress classification (retires edge-router.py):
	// - proxy_hosts (proxy-host / shady-host / proxy-hosts-file): TCP domains routed through the
	//   configured SOCKS5/HTTP upstream proxy (e.g. Mullvad relay) while normal domains go direct
	//   or through WARP; UDP to matching hosts is refused when a proxy is configured.
	// - block_adult_hosts (adult-host / adult-hosts-file): refused immediately with 0x48.
	hw_hostlist proxy_hosts;
	hw_hostlist block_adult_hosts;
	// Zero-hop internal/local Wisp CONNECT shortcut table (internal-route / direct-backend).
	hw_internal_route internal_routes[HW_MAX_INTERNAL_ROUTES];
	int internal_route_count;
	// Explicit edge self-IPs (e.g. public NAT/edge IP) for Tier 2 zero-hairpin short-circuiting.
	char self_ips[HW_MAX_SELF_IPS][64];
	int self_ip_count;

	// Limits and tuning.
	uint32_t buffer_remaining;  // CONTINUE window in packets (Wisp "buffer size")
	size_t max_message_size;    // largest WebSocket message accepted (1024 or more)
	size_t ws_write_high_water; // pause remote reads when a client's send queue grows past this
	size_t upload_window;       // bytes one client may have in flight toward its remotes; 0 = ws_write_high_water
	size_t stream_queue_max;    // bytes queued toward a remote before the stream is throttled
	size_t conn_queue_max;      // bytes queued toward remotes across one client before its reads pause
	// Bytes queued toward clients and toward remotes across every client, and the share of it one
	// client IP may hold: past either, a connection that would queue more stops reading its client
	// and its remotes until its own queues drain or the budget frees. 0 = no limit.
	uint64_t server_queue_max;
	uint64_t server_queue_max_per_ip;
	size_t socket_buffer_size; // SO_RCVBUF/SO_SNDBUF; 0 = kernel default
	size_t client_recv_buffer; // SO_RCVBUF on client sockets when socket_buffer_size is 0; 0 = kernel
	// SO_RCVBUF asked for each UDP stream's socket (0 = kernel default), and the most one
	// connection's UDP streams may have asked for together: a stream past it keeps the kernel's.
	size_t udp_recv_buffer;
	size_t udp_recv_buffer_per_conn;
	// Asked receive-buffer bytes across every connection, and from one client address.
	// Past either cap, new UDP streams keep the kernel default (0 = unlimited).
	size_t udp_recv_buffer_total;
	size_t udp_recv_buffer_per_ip;
	int max_streams_per_conn; // 0 = unlimited
	int connect_timeout_ms;   // remote TCP connect
	// An attempt with an address of the other family still to try gets at most this long, so a
	// name whose IPv6 (or IPv4) is broken is not a connect-timeout-ms wait. 0: the full timeout.
	int family_fallback_ms;
	int handshake_timeout_ms; // HTTP upgrade + v2 INFO exchange
	// A client whose send queue holds bytes and has taken none of them for this long is closed:
	// it is not reading, and everything the server keeps for it is memory it will never free.
	// 0 = never.
	int client_write_timeout_s;
	// A client with no streams that has sent nothing for this long is closed. 0 = never (default).
	int idle_timeout_s;
	// On a drain (hw_server_drain: SIGTERM or SIGINT to the binary), the longest the server goes on
	// for the streams that are open before it stops as hw_server_stop does. 0 = no drain, stop at
	// once (default).
	int drain_timeout_s;
	// Allow binding SO_REUSEPORT listeners beside an already-running holywisp instance (skip the
	// exclusive probe bind) for zero-downtime blue/green replacement.
	int reuseport_replace;
	// Optional path where the server atomically writes its PID once all listeners and apps are up.
	char ready_file[256];
	// A worker whose loop has not come round for this long has stopped (a callback that never
	// returns, a deadlock): the process is ended with that thread's crash report, and a service
	// manager's Restart= starts it again. 0 = never (default).
	int worker_watchdog_s;
	int resolver_threads;
	// Microseconds a worker keeps polling after an iteration that had events before it sleeps.
	// Lowers round-trip latency under load at the cost of CPU time spent waiting; 0 = always sleep.
	int busy_poll_us;
	int tcp_nodelay;
	int tcp_quickack;
	int listen_backlog;
	char non_ws_response[256]; // body for plain HTTP GETs that are not the web client
	int serve_webclient;       // serve the built-in browser client on GET /
	// ws:// or wss:// URL the web client offers as its default Wisp server. Empty: the client's own
	// origin. For when the relay is not the origin that served the page. Spliced into the page as
	// window.HOLYWISP_CONFIG.wisp; a value that cannot go into a script string is rejected.
	char webclient_wisp_url[256];
	int log_level;
	char log_dir[256];      // directory of persisted log/audit files pruned by log_retention_days
	int log_retention_days; // remove regular files older than this many days (default 7; 0 = off)
	// WebTransport (docs/webtransport.md): Wisp over HTTP/3 and QUIC, on a UDP port beside the TCP
	// listener, with TLS 1.3 in-tree for this listener alone.
	int webtransport;
	char webtransport_host[256]; // UDP bind address; "" = host
	uint16_t webtransport_port;  // 0 = the TCP listener's port number (the bound one when port is 0)
	// The https:// URL GET /webtransport.json names; "" lets the page derive it from its origin.
	char webtransport_url[256];
	// PEM files of an ECDSA P-256 certificate chain and its key. Both empty: a self-signed P-256
	// certificate valid for 13 days, renewed every 6, whose hashes /webtransport.json publishes.
	char webtransport_cert[512];
	char webtransport_key[512];
	// A directory of <host>.pem files (chain and P-256 key in one file) picked by the SNI a client
	// sends; any other name gets the certificate above. Read again when it changes. "" = none.
	char webtransport_cert_dir[512];
	// A file that keeps the stateless-reset key across restarts (64 hex digits, made 0600 when it
	// is missing), so that a client of a process that went away without closing its sessions is
	// told by the next one. "" = a key drawn at each start, which no client of an earlier process
	// takes from this one. One file per server, never shared: the key forges resets for its CIDs.
	char webtransport_reset_key_file[512];
	// webtransport-path rules: a session request is admitted only when one names its :authority
	// and :path (hw_wt_route_match); none at all admits every path. host "" is any host.
	struct {
		char host[256];
		char path[256];
	} webtransport_paths[HW_MAX_WT_PATHS];
	int webtransport_path_count;
	int webtransport_idle_timeout_s;  // QUIC idle timeout
	int webtransport_max_handshakes;  // handshakes in progress per worker
	int webtransport_retry_threshold; // handshakes in progress per worker past which an Initial gets a Retry
	int webtransport_congestion;      // HW_QUIC_CC_BBR (0, the default), HW_QUIC_CC_NEWRENO or HW_QUIC_CC_BBR2
	// Lanes a v2 session may have, lane 0 included (docs/webtransport.md, "Lanes"): the most
	// client streams one Wisp connection rides. 0 or 1 offers none; at most HW_WT_LANES_MAX (16).
	int webtransport_lanes;
	// For the `holywisp` binary when another program runs it: stop when standard input reaches end
	// of file, which is what a child holding a pipe from its parent sees when the parent dies, however
	// it dies. Not for a service manager, whose stdin is /dev/null and at end of file from the start.
	int stop_on_stdin_eof;
	// Virtual LAN (INFO 0xE6, docs/extensions.md): off by default. The prefix as written
	// ("10.66.0.0/16"), checked and taken apart by hw_server_config_validate, and the limits.
	int vlan;
	char vlan_prefix[32];
	int vlan_room_members;
	int vlan_lobby_members;
	int vlan_max_rooms;
	int vlan_joins_per_ip_per_minute;
	int vlan_listeners;
	int vlan_services;
	int vlan_announces_per_minute;
	int vlan_accepts_per_listener;
	int vlan_broadcasts_per_second;
	int vlan_room_list;
	int vlan_room_idle_s;
	char vlan_id_secret[128]; // the key of player ids and of vIP choice; random per start when empty
	// Outbound source pinning: when set, every stream of ONE client connection leaves from the same
	// local IPv4 address, chosen round-robin from this list. Parsed from `egress-source-pool` by
	// hw_server_config_validate() / hw_server_new(). Empty = kernel picks a source per socket.
	char egress_source_pool[256];
	int egress_source_count;
	uint32_t
	    egress_sources[HW_MAX_EGRESS_SOURCES]; // network order, as in_addr.s_addr
	                                           // Edge site/app mounts (vhost + route table + static/Astro/SPA host).
#define HW_MAX_SITES 64
	char site_configs[HW_MAX_SITES][256];
	int site_config_count;
	char site_dir[256];
	char nginx_config[256];         // OpenResty/Nginx-style config file (http/server/upstream/wisp/site/redis_ssl)
	uint16_t http_port;             // Optional TCP HTTP listener (typically 80: ACME HTTP-01 + 301 HTTPS redirect)
	uint16_t https_port;            // Optional TCP HTTPS TLS 1.2/1.3 listener (typically 443: SNI via redis_ssl)
	uint16_t stream_sni_port;       // Optional TCP SNI passthrough splitter (typically 8080: mcnode/blockshooter)
	char stream_sni_default[128];   // Default host:port for stream_sni_port (e.g. "172.16.5.48:8080")
	char stream_sni_routes[8][192]; // Repeatable "sni=host:port" entries for stream_sni_port
	int stream_sni_route_count;
	// Opt-in local desktop / vibeOS runtime discovery (writes runtime.json and enables loopback-only
	// Bearer-authenticated /_hw/* control API + unified OS/vibeOS/dynamic hosts table). Strictly off
	// by default on public edge relays.
	int local_runtime;
} hw_server_config;

// What udp-warp-state means at the maintenance thread's last look (hw_server_stats.warp_state).
enum hw_warp_status {
	HW_WARP_STATUS_OFF = 0,    // no udp-warp-marks
	HW_WARP_STATUS_NO_MARK,    // this process cannot mark sockets (CAP_NET_ADMIN): never looked at
	HW_WARP_STATUS_OK,         // usable: streams are marked by it
	HW_WARP_STATUS_MISSING,    // no such file
	HW_WARP_STATUS_UNREADABLE, // there, but it could not be read (permissions, I/O, too large)
	HW_WARP_STATUS_MALFORMED,  // read, but not a tunnel list
	HW_WARP_STATUS_STALE       // not rewritten for longer than udp-warp-state-max-age-s
};

// Why streams ended, by the CLOSE reason the server sent (hw_server_stats.streams_ended and the
// two beside it).
enum hw_stats_reason {
	HW_STATS_REASON_VOLUNTARY = 0, // 0x02: the remote ended it
	HW_STATS_REASON_NETWORK,       // 0x03
	HW_STATS_REASON_INVALID,       // 0x41
	HW_STATS_REASON_UNREACHABLE,   // 0x42
	HW_STATS_REASON_NO_RESPONSE,   // 0x43
	HW_STATS_REASON_REFUSED,       // 0x44
	HW_STATS_REASON_BLOCKED,       // 0x48
	HW_STATS_REASON_THROTTLED,     // 0x49
	HW_STATS_REASON_OTHER,         // 0x01, and anything else
	HW_STATS_REASONS
};

// A timing histogram: how many, their sum, and how many fell in each bucket. Every bucket but the
// last holds the times up to its bound in HW_STATS_HIST_BOUNDS_MS (inclusive, and above the bound
// before it); the last holds the rest.
#define HW_STATS_HIST_BUCKETS 14
extern const uint32_t HW_STATS_HIST_BOUNDS_MS[HW_STATS_HIST_BUCKETS - 1]; // 1, 2, 5, 10, ... 10000
typedef struct hw_stats_hist {
	uint64_t count;
	uint64_t sum_us;
	uint64_t buckets[HW_STATS_HIST_BUCKETS];
} hw_stats_hist;

// One udp-warp-marks tunnel, as the streams marked for it found it. TCP is what is dialled here
// (tcp-warp); TCP through the proxy is marked by the router and not in these.
typedef struct hw_stats_tunnel {
	uint64_t tcp_streams;        // TCP connects started marked for it
	uint64_t tcp_connect_failed; // ... of which failed (refused, unreachable, timed out)
	uint64_t udp_streams;        // UDP streams marked for it
	hw_stats_hist tcp_connect, tcp_first_byte, udp_first_byte;
} hw_stats_tunnel;

typedef struct hw_server_stats {
	uint64_t uptime_s;
	uint64_t connections_total; // every accepted socket and WebTransport CONNECT, polls included
	uint64_t connections_active;
	uint64_t ws_connections_total; // of those, the ones upgraded to a WebSocket
	uint64_t ws_connections_active;
	uint64_t http_replies; // ... and the ones answered with plain HTTP (/health, /stats, pages, refusals)
	uint64_t streams_total;
	uint64_t streams_active;
	uint64_t bytes_in;  // client -> remote
	uint64_t bytes_out; // remote -> client
	// Refusals, by cause.
	uint64_t refused_connection_rate;
	uint64_t refused_connection_limit;
	uint64_t refused_reputation;
	uint64_t blocked_filter;      // host/port lists
	uint64_t blocked_egress;      // address policy
	uint64_t throttled_source;    // per-source connect rate
	uint64_t throttled_dest;      // per-destination connect rate
	uint64_t throttled_syns;      // in-flight SYN cap
	uint64_t throttled_lookups;   // a client IP's share of the resolver (max-pending-lookups-per-ip)
	uint64_t queue_budget_held;   // bytes held of server-queue-max now (whole MiB per connection)
	uint64_t queue_budget_pauses; // connections paused for server-queue-max or its per-IP share
	uint64_t udp_warp_marked;     // UDP streams dialled through a WARP tunnel
	uint64_t udp_warp_direct;     // UDP streams with udp-warp-marks dialled unmarked: no usable state, or fallback
	uint64_t udp_warp_refused;    // UDP streams refused: no tunnel for the family and udp-warp-fallback refuse
	uint64_t tcp_warp_marked;     // TCP streams dialled here through a WARP tunnel (tcp-warp)
	uint64_t tcp_warp_direct;     // ... dialled unmarked under tcp-warp-fallback direct
	uint64_t tcp_warp_refused;    // ... refused under tcp-warp-fallback refuse
	uint64_t udp_warp_bypassed;   // UDP streams to a warp-bypass-host name, sent unmarked
	uint64_t tcp_warp_bypassed;   // TCP streams dialled here to a warp-bypass-host name, unmarked
	uint64_t tcp_proxied;         // TCP streams that went through the proxy
	uint64_t tcp_direct;          // TCP streams dialled here although a proxy is set (proxy-only-to)
	uint64_t syn_signatures;      // SYN-flood matches
	uint64_t ws_closed_violations;
	uint64_t auth_failures;
	uint64_t dns_cache_entries;
	uint64_t reputation_sources;
	uint64_t reputation_dests;
	// Connections on the worker that has the fewest and on the one that has the most. A new
	// connection goes to the worker with the fewest, so these stay within one of each other
	// while connections only arrive.
	uint64_t worker_connections_min;
	uint64_t worker_connections_max;
	// WebTransport: sessions opened (and still open), handshakes in progress, Retries sent, and
	// what was refused before a session existed (the per-worker or per-address handshake cap) or
	// dropped (datagrams for no connection, Wisp packets in datagrams that are not UDP DATA).
	uint64_t wt_sessions_total;
	uint64_t wt_sessions_active;
	uint64_t wt_handshakes;
	uint64_t wt_retries;
	uint64_t wt_refused_handshakes;
	uint64_t wt_dropped;
	// QUIC over the WebTransport sessions that have ended, summed: what a slow session report is
	// read against. wt_quic_srtt_us is the sum of each session's last smoothed RTT (divide by
	// wt_quic_sessions for the mean).
	uint64_t wt_quic_sessions;
	uint64_t wt_quic_packets_sent, wt_quic_packets_received, wt_quic_packets_lost, wt_quic_spurious_lost;
	uint64_t wt_quic_bytes_sent, wt_quic_bytes_received;
	uint64_t wt_quic_congestion_events, wt_quic_ptos, wt_quic_srtt_us;
	// UDP and TCP on WARP: the state file as the workers were last given it. The age is of the
	// file's last rewrite, -1 when there is none to be had; the tunnels are those usable now,
	// per family (0 unless warp_state is HW_WARP_STATUS_OK).
	int warp_state; // enum hw_warp_status
	int64_t warp_state_age_s;
	uint64_t warp_tunnels_v4;
	uint64_t warp_tunnels_v6;
	// How streams ended, by enum hw_stats_reason: closed by the server once open (the remote ended
	// it, an error, a full queue), closed by the server before it opened (resolving, the egress
	// policy, the destination limits, the dial, the proxy), or a CONNECT refused before there was a
	// stream (invalid, filters, the per-client limits). [0] is before the stream opened, [1] after,
	// for the ends the client made: its CLOSE, or its connection's end.
	uint64_t streams_ended[HW_STATS_REASONS];
	uint64_t streams_failed[HW_STATS_REASONS];
	uint64_t streams_refused[HW_STATS_REASONS];
	uint64_t streams_client_closed[2];
	uint64_t streams_conn_closed[2];
	// How long streams took. Resolving a name (a cached one too); connecting, from the first dial to
	// open, a failed address and the proxy's handshake included; the first remote byte, from the
	// later of open and the client's first DATA. TCP dialled here and through the proxy apart.
	hw_stats_hist resolve;
	hw_stats_hist tcp_connect, tcp_first_byte;
	hw_stats_hist proxied_connect, proxied_first_byte;
	hw_stats_hist udp_first_byte;
	// The same per WARP tunnel, in udp-warp-marks order (warp_tunnel_count of them).
	int warp_tunnel_count;
	hw_stats_tunnel warp_tunnels[HW_WARP_MAX_TUNNELS];
	// Relay pipes open now (Linux): each is two descriptors and pipe memory the kernel charges to
	// the user, so a stream gives its pipe back when it stops being bulk or has been idle a sweep.
	uint64_t relay_pipes;
	// Kernel TLS (kTLS) TX offload: whether the runtime probe found kernel TLS ("tls" ULP +
	// OpenSSL kTLS) available, and how many TLS connections currently have kTLS TX active.
	int ktls_available;
	uint64_t ktls_tx_active;
	// Virtual LAN: rooms (empty ones still waiting out vlan-room-idle-s included), members, open
	// vLAN streams, and datagrams dropped (a full queue, a broadcast past its rate).
	uint64_t vlan_rooms;
	uint64_t vlan_members;
	uint64_t vlan_streams;
	uint64_t vlan_dropped;
	// Liveness. The workers, and the stalest of their loops (what hw_server_stats_workers says per
	// worker); how long since the maintenance thread last came round (-1: it is not running).
	int worker_count;
	int64_t worker_loop_age_max_ms;
	int64_t maintenance_age_ms;
	// Whether a drain is under way (hw_server_drain), and the most it has left before the server
	// stops (-1 when there is none).
	int draining;
	int64_t drain_left_ms;
	// The memory the process's cgroup is charged, kernel buffers included, and the tightest
	// memory.max over it, as the maintenance thread last read them (Linux, cgroup v2); 0 unknown or
	// no limit.
	uint64_t memory_current;
	uint64_t memory_max;
} hw_server_stats;

enum hw_worker_state {
	HW_WORKER_STARTING = 0, // its thread has not run its loop yet
	HW_WORKER_RUNNING,
	HW_WORKER_DRAINING, // not accepting; waiting for its connections to end
	HW_WORKER_DRAINED,  // no connections left; the loop runs until every worker is
	HW_WORKER_STOPPED   // its loop has ended
};

// One worker, as hw_server_stats_workers reads it. Every number is that worker's own: the
// connections it holds, and the bytes they relay and queue.
typedef struct hw_stats_worker {
	int index;
	int state;            // enum hw_worker_state
	uint64_t connections; // every socket it holds, the polls with the rest (what placement counts)
	uint64_t streams;     // open on those, as of its last heartbeat
	uint64_t bytes_in;    // client -> remote
	uint64_t bytes_out;   // remote -> client
	// Bytes its connections hold queued in both directions, toward their clients (frames and the
	// pipes' payloads) and toward their remotes, as of its last heartbeat. What server-queue-max
	// bounds across the workers.
	uint64_t queued_bytes;
	// Milliseconds since its loop last ran its heartbeat, which comes round every half second on a
	// loop that is well: a loop stuck in a callback stops it, and this grows from then on. -1 before
	// the first.
	int64_t loop_age_ms;
	// How late each heartbeat ran: how long the loop was busy with other work first.
	hw_stats_hist loop_lag;
} hw_stats_worker;

typedef struct hw_server hw_server;

void hw_server_config_defaults(hw_server_config *cfg);
// Add a password user. -1 (ENOSPC / EINVAL) when the table is full or a field is too long.
int hw_server_config_add_user(hw_server_config *cfg, const char *user, const char *pass);
// Add a zero-hop internal Wisp shortcut ("<pattern>[:port] -> <ip>[:port]" or space-separated).
// Returns 0 on success, -1 on syntax error or table full.
int hw_server_config_add_internal_route(hw_server_config *cfg, const char *spec);
// Cross-field checks. 0 ok, -1 with a message in err.
int hw_server_config_validate(const hw_server_config *cfg, char *err, size_t err_cap);
// Everything hw_server_new would refuse the configuration for that needs no socket of its own:
// hw_server_config_validate, the proxy's host resolving, with webtransport the operator's
// certificate and key loading as a matching P-256 pair and webtransport-cert-dir opening, and
// policy-file loading and its lists on top of cfg's passing hw_server_config_validate. Binds,
// marks and starts nothing, so a configuration can be checked beside a running server and without
// its privileges (holywisp --check-config). 0 ok, -1 with a message in err that, like every config
// error, never holds a secret value.
int hw_server_config_check(const hw_server_config *cfg, char *err, size_t err_cap);

// Binds the listeners. NULL with errno on failure.
hw_server *hw_server_new(const hw_server_config *cfg);
uint16_t hw_server_port(const hw_server *s);
// The UDP port the WebTransport listener is bound to, 0 when it is off.
uint16_t hw_server_wt_port(const hw_server *s);
// Renew the self-signed WebTransport certificate now, as six days would: the maintenance thread
// makes the new one within a second (it is woken for it), new handshakes take it once each worker
// has its copy, and /webtransport.json lists it and the one before it. Returns at once; from any
// thread. A no-op without webtransport or with webtransport-cert. For tests, which cannot wait the
// six days.
void hw_server_wt_renew(hw_server *s);
// Spawn the workers and return. 0 on success.
int hw_server_start(hw_server *s);
// Start, then block until stopped. Returns what hw_server_start returned.
int hw_server_run(hw_server *s);
// Stop the workers. Thread-safe and idempotent.
void hw_server_stop(hw_server *s);
// Stop taking clients and stop once every one has gone, or after timeout_ms at the most, when what
// is left is closed (WebSocket 1001, the WebTransport session's close) and the server stops as
// hw_server_stop stops it. Each worker closes its listener at once (so a new server can bind the
// port meanwhile), WebTransport takes no new session, and a connection with no stream open whose
// client has been quiet for a second is closed (1001): it holds nothing to lose, and its client
// reconnects. Open connections may still open streams. timeout_ms 0, or a server not started, is
// hw_server_stop. Thread-safe, not async-signal-safe; once a drain is under way a second call
// changes nothing (hw_server_stop ends it at once).
void hw_server_drain(hw_server *s, uint64_t timeout_ms);
// Request a live zero-downtime reload of site configs, Nginx vhosts, and upstream pools.
// Async-signal-safe: the maintenance thread performs the reload and swaps tables onto workers.
void hw_server_reload(hw_server *s);
// Joins the workers if they are running, closes everything.
void hw_server_free(hw_server *s);
void hw_server_stats_get(const hw_server *s, hw_server_stats *out);
// The workers one by one, into out[0 .. cap-1]. Returns how many workers there are, which may be
// more than cap. From any thread.
int hw_server_stats_workers(const hw_server *s, hw_stats_worker *out, int cap);
// The live reputation table (NULL when disabled), for tests and tooling.
hw_reputation *hw_server_reputation(const hw_server *s);

#endif
