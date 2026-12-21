/*
 * server/knet_bridge.h - KrunkNative KNET_CONNECT_RESPONSE client IP injection,
 * loopback port-range allowlist, and same-address-space local UDP dispatch hook.
 */
#ifndef HOLYWISP_SERVER_KNET_BRIDGE_H
#define HOLYWISP_SERVER_KNET_BRIDGE_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#include <sys/types.h>

#define HW_KNET_CONNECT_RESPONSE      0x03
#define HW_KNET_CONNECT_BASE_LEN      13 // [type 1B][salt 4B][cookie 8B]
#define HW_KNET_FORWARDED_MAX         47 // max forwarded client IP string bytes
#define HW_KNET_CONNECT_REWRITTEN_MAX (HW_KNET_CONNECT_BASE_LEN + 1 + HW_KNET_FORWARDED_MAX)

#define HW_KNET_MAX_PORT_RANGES      32
#define HW_KNET_MAX_HANDLERS         32
#define HW_KNET_TX_SHARDS            64u
#define HW_KNET_TX_DEFAULT_MAX_CONNS 131072u // 128k default active UDP game connections (configurable for 100k+)

// Unified 1-byte UDP game transport route discriminator.
// Legacy `/knet/` sessions carry 0 bytes of framing (all packets routed as HW_GAME_ROUTE_KNET).
// Tagged unified WebTransport sessions prefix each datagram with 1 route byte so KrunkNative
// (`knet`) and Roblox (`rcc`) unreliable datagrams share one batched UDP hot path, keeping
// WebSocket `wt-relay` strictly as the fallback when QUIC is blocked.
typedef enum hw_game_route {
	HW_GAME_ROUTE_KNET = 0xE0, // KrunkNative UDP datagram (0x03 connect-response IP-rewritten)
	HW_GAME_ROUTE_RCC = 0xE1,  // Roblox RCC unreliable datagram (requires session/ticket admission)
} hw_game_route;

// Kernel UDP batching capabilities probed once at runtime via an ephemeral SOCK_DGRAM socket.
// Note on GSO honesty: UDP_SEGMENT (GSO) ONLY coalesces identical-size trailing-short segments
// to the SAME destination sockaddr (e.g. bursts to a connected game server); multi-peer fan-out
// across distinct player IPs MUST use sendmmsg() without GSO.
typedef struct hw_knet_udp_caps {
	int probed;
	int has_gso; // 1 if UDP_SEGMENT (GSO) is supported for same-destination bursts
	int has_gro; // 1 if UDP_GRO is supported on SOCK_DGRAM
} hw_knet_udp_caps;

hw_knet_udp_caps hw_knet_probe_udp_caps(void);

typedef struct hw_knet_port_range {
	uint16_t lo;
	uint16_t hi;
} hw_knet_port_range;

// Same-address-space local UDP callback: invoked when a UDP datagram targets an allowed
// loopback port with a registered handler. Any KNET_CONNECT_RESPONSE packet on HW_GAME_ROUTE_KNET
// has already had its forwarded IP rewritten to the verified `client_ip`.
typedef void (*hw_knet_local_udp_fn)(uint64_t conn_id, uint32_t stream_id, uint16_t target_port, const char *client_ip,
                                     const uint8_t *data, size_t len, void *ud);

typedef struct hw_knet_handler_entry {
	uint16_t lo;
	uint16_t hi;
	uint8_t route; // 0 = legacy/knet, HW_GAME_ROUTE_KNET (0xE0), or HW_GAME_ROUTE_RCC (0xE1)
	hw_knet_local_udp_fn fn;
	void *ud;
} hw_knet_handler_entry;

typedef struct hw_knet_bridge {
	pthread_mutex_t mu;
	hw_knet_port_range ranges[HW_KNET_MAX_PORT_RANGES];
	size_t range_count;
	hw_knet_handler_entry handlers[HW_KNET_MAX_HANDLERS];
	size_t handler_count;
} hw_knet_bridge;

// Rewrite a KNET_CONNECT_RESPONSE datagram (byte 0 == 0x03, at least 13 bytes:
// [type=0x03][salt 4B][cookie 8B][optional fwd_len 1B + fwd_bytes]) by stripping any
// client-supplied forwarded IP and injecting `client_ip`.
//
// Safe when `in == out` (in-place rewrite).
// Returns:
//   1  if rewritten (*out_len set to 14 + strlen(client_ip))
//   0  if `in` is not a KNET_CONNECT_RESPONSE packet (passthrough)
//  -1  on invalid arguments, empty or > 47-byte `client_ip`, or `out_cap` too small.
int hw_knet_rewrite_connect(const uint8_t *in, size_t in_len, const char *client_ip, uint8_t *out, size_t out_cap,
                            size_t *out_len);

// Parse a port or inclusive range string ("7000" or "7000-7999", 1..65535).
// Returns 0 on success, -1 on malformed input.
int hw_knet_parse_port_range(const char *spec, hw_knet_port_range *out);

// Return 1 if `port` is inside any inclusive range in ranges[0..count), else 0.
int hw_knet_port_allowed(uint16_t port, const hw_knet_port_range *ranges, size_t count);

// Initialize and destroy a thread-safe local UDP bridge registry.
void hw_knet_bridge_init(hw_knet_bridge *b);
void hw_knet_bridge_free(hw_knet_bridge *b);

// Add an allowed loopback port range [lo, hi]. Returns 0 on success, -1 if full or invalid.
int hw_knet_bridge_allow_range(hw_knet_bridge *b, uint16_t lo, uint16_t hi);

// Check whether `port` is in the bridge's allowlist. Returns 1 if allowed, 0 otherwise.
int hw_knet_bridge_port_allowed(hw_knet_bridge *b, uint16_t port);

// Process-wide global bridge for dlopen()-loaded modules (e.g. libkrunknative_hw.so).
// Any handler registered here receives 0-copy datagrams from all /knet/ WebTransport and WS
// sessions whose per-route port allowlist permits target_port.
hw_knet_bridge *hw_knet_bridge_global(void);

// Optional server->client TX hook registered by active game transports (WT/WS) per conn_id.
// Backed by 64 cache-line-aligned open-addressed hash shards (each with its own mutex + condvar
// for race-free teardown), supporting 100k+ concurrent players with O(1) lookup and zero global lock.
typedef int (*hw_knet_conn_tx_fn)(uint64_t conn_id, uint32_t stream_id, const uint8_t *data, size_t len, void *ud);
int hw_knet_bridge_bind_conn_tx(uint64_t conn_id, hw_knet_conn_tx_fn tx_fn, void *ud);
void hw_knet_bridge_unbind_conn_tx(uint64_t conn_id);

// Configure and inspect the active conn_id TX table capacity (0 = unlimited; default 131,072).
void hw_knet_bridge_set_max_conns(size_t max_conns);
size_t hw_knet_bridge_max_conns(void);
size_t hw_knet_bridge_active_conns(void);

// Push a server->client datagram back to an active conn_id (0 on success, -1 if gone).
int hw_knet_bridge_send_to_conn(uint64_t conn_id, uint32_t stream_id, const uint8_t *data, size_t len);

// Register a local UDP callback for ports in [lo, hi] (use lo=1, hi=65535 for catch-all).
// Returns 0 on success, -1 if full or invalid.
int hw_knet_bridge_register(hw_knet_bridge *b, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn, void *ud);

// Register a route-scoped local UDP callback (HW_GAME_ROUTE_KNET or HW_GAME_ROUTE_RCC) for [lo, hi].
int hw_knet_bridge_register_route(hw_knet_bridge *b, uint8_t route, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn,
                                  void *ud);

// Unregister a previously registered callback matching (lo, hi, fn). Returns 1 if removed, 0 if not found.
int hw_knet_bridge_unregister(hw_knet_bridge *b, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn);

// Dispatch a loopback UDP datagram to the first matching local handler.
// If the allowlist is non-empty and `target_port` is not allowed, returns 0.
// If a KNET_CONNECT_RESPONSE packet is dispatched on HW_GAME_ROUTE_KNET, its forwarded IP is
// rewritten to `client_ip` before invoking the callback.
// Returns:
//   1  if dispatched to a registered local handler
//   0  if no handler matched (or port not in allowlist)
//  -1  if rewriting KNET_CONNECT_RESPONSE failed (e.g. invalid client_ip).
int hw_knet_bridge_dispatch(hw_knet_bridge *b, uint64_t conn_id, uint32_t stream_id, uint16_t target_port,
                            const char *client_ip, const uint8_t *data, size_t len);

// Route-aware variant of hw_knet_bridge_dispatch for unified knet/rcc dispatch.
int hw_knet_bridge_dispatch_route(hw_knet_bridge *b, uint8_t route, uint64_t conn_id, uint32_t stream_id,
                                  uint16_t target_port, const char *client_ip, const uint8_t *data, size_t len);

// ---- Unified raw UDP game transport (`krunk_raw_udp` / `/knet/` and `/rcc/`) ----------------
// Primary: WebTransport QUIC DATAGRAM (0-byte framing on legacy `/knet/`, or 1-byte route tag
// `HW_GAME_ROUTE_KNET`/`HW_GAME_ROUTE_RCC` on unified multiplexed sessions).
// Fallback: Safari/firewalled WebSocket binary messages when QUIC is blocked.
// Optional 0-RTT lobby switch: 2-byte [port u16 LE] on the control stream rebinds target_port.

typedef struct hw_knet_raw_session {
	hw_knet_bridge *bridge;    // non-owning; enforces fail-closed port allowlist + in-process hooks
	int udp_fd;                // non-blocking loopback UDP socket (-1 when uninitialized)
	uint16_t target_port;      // current game server port (validated against bridge allowlist)
	uint16_t bound_port;       // admitted lobby port (must match target_port when require_admission is set)
	uint8_t route;             // HW_GAME_ROUTE_KNET (0xE0) or HW_GAME_ROUTE_RCC (0xE1)
	uint8_t tagged_wire;       // 0 = raw 0-byte framing (legacy /knet/), 1 = 1-byte route prefix tag
	uint8_t require_admission; // 1 = reject deltas until admitted == 1 (default 1 for RCC)
	uint8_t admitted;          // 1 = session/ticket admission verified for bound_port
	uint8_t gro_enabled;       // 1 = UDP_GRO enabled on udp_fd (drain with HW_SYS_GRO_SLOT buffers)
	uint64_t conn_id;          // caller connection id for in-process dispatch
	uint64_t session_token;    // bound session/ticket token (non-zero once admitted)
	char target_host[64];      // loopback target host (default "127.0.0.1")
	char client_ip[64];        // verified client IP injected into KNET_CONNECT_RESPONSE
	uint64_t pkts_in;
	uint64_t pkts_out;
	uint64_t switches;
} hw_knet_raw_session;

// Parse `port=<1..65535>` from a request target or query string (e.g. "/knet/?port=21015").
// Returns 0 on success, -1 if missing or invalid.
int hw_knet_parse_port_query(const char *path_or_query, uint16_t *port_out);

// Initialize a 0-byte-overhead raw UDP session targeting `target_host:initial_port` (HW_GAME_ROUTE_KNET).
// Fails closed (-1, errno=EACCES) if `initial_port` is not in `bridge`'s allowlist.
int hw_knet_raw_session_init(hw_knet_raw_session *s, hw_knet_bridge *bridge, const char *target_host,
                             uint16_t initial_port, const char *client_ip, uint64_t conn_id);

// Initialize a unified raw UDP session for either HW_GAME_ROUTE_KNET or HW_GAME_ROUTE_RCC.
// When `tagged_wire` is 1, client and server datagrams carry the 1-byte route discriminator tag.
// For HW_GAME_ROUTE_RCC, `require_admission` defaults to 1 so no delta packet is admitted until
// `hw_knet_raw_admit()` binds a verified session/ticket token to `target_port`.
int hw_knet_raw_session_init_route(hw_knet_raw_session *s, hw_knet_bridge *bridge, const char *target_host,
                                   uint16_t initial_port, const char *client_ip, uint64_t conn_id, uint8_t route,
                                   int tagged_wire);

// Bind a verified session/ticket token to `port` (must match `s->target_port` and allowlist),
// unlocking delta admission on the session. Returns 0 on success, -1 (EACCES/EINVAL) on failure.
int hw_knet_raw_admit(hw_knet_raw_session *s, uint64_t session_token, uint16_t port);

// Opt-in to UDP_GRO on `s->udp_fd` (returns 1 if kernel enabled UDP_GRO, 0 on fallback).
// Only enable when draining with `hw_knet_raw_drain_server()`, which provides HW_SYS_GRO_SLOT buffers.
int hw_knet_raw_enable_gro(hw_knet_raw_session *s);

// Handle one client datagram (from QUIC DATAGRAM or WS fallback binary frame).
// When `s->tagged_wire` is 1, byte 0 is the 1-byte route discriminator (`HW_GAME_ROUTE_KNET` or
// `HW_GAME_ROUTE_RCC`). Rewrites KNET_CONNECT_RESPONSE with verified `client_ip`, enforces
// admission before deltas, dispatches in-process if registered, otherwise sends over loopback UDP.
// Returns 0 on success, -1 on error.
int hw_knet_raw_on_client_datagram(hw_knet_raw_session *s, const uint8_t *pkt, size_t len);

// Batched client->game-server send over `s->udp_fd` (connected UDP socket).
// Uses `UDP_SEGMENT` (GSO) for same-destination equal-sized runs with automatic fallback to
// `sendmmsg()`. Returns number of packets sent/dispatched (>= 0) or -1 on error.
int hw_knet_raw_send_batch(hw_knet_raw_session *s, const uint8_t *const *pkts, const size_t *lens, size_t count);

// Handle a 2-byte [port u16 LE] 0-RTT lobby switch control message.
// Fails closed (-1, errno=EACCES) if the requested port is outside `bridge`'s allowlist.
// On admission-gated sessions, switching to a new port clears `admitted` until re-verified.
int hw_knet_raw_on_control(hw_knet_raw_session *s, const uint8_t *ctrl, size_t len);

// Receive one raw server UDP packet to forward back with 0 bytes of framing.
// Returns bytes read (>0), 0 on EAGAIN/EWOULDBLOCK, or -1 on error.
ssize_t hw_knet_raw_recv_server_datagram(hw_knet_raw_session *s, uint8_t *out, size_t cap);

// Callback invoked per drained server->client datagram by `hw_knet_raw_drain_server()`.
// When `s->tagged_wire` is 1, `wire` already carries the 1-byte route tag in headroom (0 copy).
// Return 0 on success, non-zero to stop draining.
typedef int (*hw_knet_raw_rx_cb)(uint8_t route, const uint8_t *wire, size_t len, void *ud);

// Drain up to `max_pkts` server->client datagrams from `s->udp_fd` using batched `recvmmsg()`
// (and `UDP_GRO` segment splitting when `s->gro_enabled` is 1).
// Returns count of datagrams delivered to `cb` (>= 0), or -1 on fatal error.
int hw_knet_raw_drain_server(hw_knet_raw_session *s, hw_knet_raw_rx_cb cb, void *ud, size_t max_pkts);

// Multi-peer fan-out datagram descriptor for `hw_knet_send_multi_peer_batch()`.
struct sockaddr;
typedef struct hw_knet_peer_dgram {
	const uint8_t *data;
	size_t len;
	const struct sockaddr *addr;
	size_t addr_len;
} hw_knet_peer_dgram;

// Multi-peer UDP fan-out (e.g. 1,000 distinct player IPs in a lobby): uses `sendmmsg()` directly
// and NEVER attempts `UDP_SEGMENT` (GSO) across different destination addresses.
// Returns number of datagrams sent (>= 0), or -1 with errno on immediate failure.
int hw_knet_send_multi_peer_batch(int fd, const hw_knet_peer_dgram *dgrams, size_t count);

// Close the loopback UDP socket and clear session state.
void hw_knet_raw_session_free(hw_knet_raw_session *s);

#endif
