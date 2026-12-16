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

#define HW_KNET_MAX_PORT_RANGES 32
#define HW_KNET_MAX_HANDLERS    32

typedef struct hw_knet_port_range {
	uint16_t lo;
	uint16_t hi;
} hw_knet_port_range;

// Same-address-space local UDP callback: invoked when a UDP datagram targets an allowed
// loopback port with a registered handler. Any KNET_CONNECT_RESPONSE packet has already had
// its forwarded IP rewritten to the verified `client_ip`.
typedef void (*hw_knet_local_udp_fn)(uint64_t conn_id, uint32_t stream_id, uint16_t target_port, const char *client_ip,
                                     const uint8_t *data, size_t len, void *ud);

typedef struct hw_knet_handler_entry {
	uint16_t lo;
	uint16_t hi;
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

// Optional server->client TX hook registered by active /knet/ transports (WT/WS) per conn_id.
typedef int (*hw_knet_conn_tx_fn)(uint64_t conn_id, uint32_t stream_id, const uint8_t *data, size_t len, void *ud);
int hw_knet_bridge_bind_conn_tx(uint64_t conn_id, hw_knet_conn_tx_fn tx_fn, void *ud);
void hw_knet_bridge_unbind_conn_tx(uint64_t conn_id);

// Push a server->client datagram back to an active /knet/ conn_id (0 on success, -1 if gone).
int hw_knet_bridge_send_to_conn(uint64_t conn_id, uint32_t stream_id, const uint8_t *data, size_t len);

// Register a local UDP callback for ports in [lo, hi] (use lo=1, hi=65535 for catch-all).
// Returns 0 on success, -1 if full or invalid.
int hw_knet_bridge_register(hw_knet_bridge *b, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn, void *ud);

// Unregister a previously registered callback matching (lo, hi, fn). Returns 1 if removed, 0 if not found.
int hw_knet_bridge_unregister(hw_knet_bridge *b, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn);

// Dispatch a loopback UDP datagram to the first matching local handler.
// If the allowlist is non-empty and `target_port` is not allowed, returns 0.
// If a KNET_CONNECT_RESPONSE packet is dispatched, its forwarded IP is rewritten to `client_ip`
// before invoking the callback.
// Returns:
//   1  if dispatched to a registered local handler
//   0  if no handler matched (or port not in allowlist)
//  -1  if rewriting KNET_CONNECT_RESPONSE failed (e.g. invalid client_ip).
int hw_knet_bridge_dispatch(hw_knet_bridge *b, uint64_t conn_id, uint32_t stream_id, uint16_t target_port,
                            const char *client_ip, const uint8_t *data, size_t len);

// ---- Zero-overhead raw UDP datagram mode (`krunk_raw_udp` / `/knet/`) -------------------------
// Primary: WebTransport QUIC DATAGRAM with 0 bytes of Wisp framing.
// Fallback: Safari/firewalled WebSocket binary messages with 0 bytes of framing.
// Optional 0-RTT lobby switch: 2-byte [port u16 LE] on the control stream rebinds target_port.

typedef struct hw_knet_raw_session {
	hw_knet_bridge *bridge; // non-owning; enforces fail-closed port allowlist + in-process hooks
	int udp_fd;             // non-blocking loopback UDP socket (-1 when uninitialized)
	uint16_t target_port;   // current game server port (validated against bridge allowlist)
	uint64_t conn_id;       // caller connection id for in-process dispatch
	char target_host[64];   // loopback target host (default "127.0.0.1")
	char client_ip[64];     // verified client IP injected into KNET_CONNECT_RESPONSE
	uint64_t pkts_in;
	uint64_t pkts_out;
	uint64_t switches;
} hw_knet_raw_session;

// Parse `port=<1..65535>` from a request target or query string (e.g. "/knet/?port=21015").
// Returns 0 on success, -1 if missing or invalid.
int hw_knet_parse_port_query(const char *path_or_query, uint16_t *port_out);

// Initialize a 0-byte-overhead raw UDP session targeting `target_host:initial_port`.
// Fails closed (-1, errno=EACCES) if `initial_port` is not in `bridge`'s allowlist.
int hw_knet_raw_session_init(hw_knet_raw_session *s, hw_knet_bridge *bridge, const char *target_host,
                             uint16_t initial_port, const char *client_ip, uint64_t conn_id);

// Handle one raw 0-byte-framed client datagram (from QUIC DATAGRAM or Safari WS binary frame).
// Rewrites KNET_CONNECT_RESPONSE with verified `client_ip`, dispatches in-process if registered,
// otherwise sends directly over loopback UDP. Returns 0 on success, -1 on error.
int hw_knet_raw_on_client_datagram(hw_knet_raw_session *s, const uint8_t *pkt, size_t len);

// Handle a 2-byte [port u16 LE] 0-RTT lobby switch control message.
// Fails closed (-1, errno=EACCES) if the requested port is outside `bridge`'s allowlist.
int hw_knet_raw_on_control(hw_knet_raw_session *s, const uint8_t *ctrl, size_t len);

// Receive one raw server UDP packet to forward back with 0 bytes of framing.
// Returns bytes read (>0), 0 on EAGAIN/EWOULDBLOCK, or -1 on error.
ssize_t hw_knet_raw_recv_server_datagram(hw_knet_raw_session *s, uint8_t *out, size_t cap);

// Close the loopback UDP socket and clear session state.
void hw_knet_raw_session_free(hw_knet_raw_session *s);

#endif
