/*
 * server/tls_edge_bridge.h - non-blocking TCP :443 TLS 1.2/1.3 terminator and TCP :80
 * ACME/redirect listener integrated into holyWisp's C11 edge process.
 *
 * Accepts HTTPS connections on https_port, terminates TLS 1.2/1.3 using hw_tls_tcp_ctx
 * (dynamic SNI backed by hw_cert_cache / Redis auto-ssl:*), and bridges decrypted streams
 * to holyWisp's local HTTP/Wisp worker port (backend_port). Also accepts plain HTTP on
 * http_port and answers ACME HTTP-01 challenges or 301 HTTPS redirects via hw_edge_dispatcher.
 */
#ifndef HOLYWISP_SERVER_TLS_EDGE_BRIDGE_H
#define HOLYWISP_SERVER_TLS_EDGE_BRIDGE_H

#include "dos_shield.h"
#include "edge_dispatch.h"
#include "tls_tcp.h"

#include <stdint.h>

typedef struct hw_tls_edge_bridge hw_tls_edge_bridge;

typedef struct hw_tls_edge_bridge_config {
	char bind_host[64];
	uint16_t http_port;        // 0 = disabled (typically 80)
	uint16_t https_port;       // 0 = disabled (typically 443)
	uint16_t backend_port;     // local holyWisp plain-HTTP/Wisp port (e.g. 6001)
	hw_tls_tcp_ctx *tls_ctx;   // non-owning; required if https_port > 0
	hw_edge_dispatcher *disp;  // non-owning; optional for http_port > 0
	hw_dos_shield *dos;        // non-owning; optional shared DoS shield for fast-path bans
	int max_conns_per_ip;      // 0 = default (64) for non-Cloudflare/non-loopback peers
	int max_conns_total;       // 0 = default (8192)
	int handshake_timeout_ms;  // 0 = default (10000 ms) for TLS handshake / HTTP-80 head
	int half_close_timeout_ms; // 0 = default (10000 ms) max CLOSE-WAIT / half-closed drain
	int idle_timeout_ms;       // 0 = default (180000 ms) for non-upgraded connections
	char self_ips[16][64];     // local host IPs permitted to reach :80 /speedtest/ directly
	int self_ip_count;
} hw_tls_edge_bridge_config;

hw_tls_edge_bridge *hw_tls_edge_bridge_start(const hw_tls_edge_bridge_config *cfg);
uint16_t hw_tls_edge_bridge_http_port(const hw_tls_edge_bridge *b);
uint16_t hw_tls_edge_bridge_https_port(const hw_tls_edge_bridge *b);
void hw_tls_edge_bridge_stop(hw_tls_edge_bridge *b);

#endif
