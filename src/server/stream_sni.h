/*
 * server/stream_sni.h - lightweight threaded epoll TCP SNI passthrough splitter (e.g. TCP :8080
 * splitting mcnode.abstracteducation.loan vs default 172.16.5.48:8080).
 */
#ifndef HOLYWISP_SERVER_STREAM_SNI_H
#define HOLYWISP_SERVER_STREAM_SNI_H

#include <stddef.h>
#include <stdint.h>

#define HW_STREAM_SNI_MAX_ROUTES 32

typedef struct hw_stream_sni_route {
	char sni[256];         // exact lowercase SNI or leading "*." wildcard
	char target_host[128]; // IP literal or hostname
	uint16_t target_port;
} hw_stream_sni_route;

typedef struct hw_stream_sni_config {
	char bind_host[128];    // default "0.0.0.0"
	uint16_t bind_port;     // listen port (0 = ephemeral OS-assigned port)
	char default_host[128]; // fallback target host when SNI is absent or unmatched
	uint16_t default_port;  // fallback target port
	hw_stream_sni_route routes[HW_STREAM_SNI_MAX_ROUTES];
	size_t route_count;
	int peek_timeout_ms;    // max wait for ClientHello bytes (default 3000)
	int connect_timeout_ms; // max wait for upstream connect (default 5000)
	int idle_timeout_ms;    // idle relay timeout (default 300000)
	size_t max_conns;       // max concurrent proxied connections (default 4096)
} hw_stream_sni_config;

typedef struct hw_stream_sni hw_stream_sni;

// Parse a TLS ClientHello record from buf[0..len) and extract the SNI host_name extension (0x0000).
// Returns:
//   1  valid TLS ClientHello with SNI extracted into sni_out (lowercased, NUL-terminated)
//   0  incomplete TLS ClientHello (need more bytes)
//  -1  not a TLS ClientHello, malformed, or no SNI extension present.
int hw_stream_sni_parse_client_hello(const uint8_t *buf, size_t len, char *sni_out, size_t sni_cap);

// Fill `cfg` with defaults.
void hw_stream_sni_config_defaults(hw_stream_sni_config *cfg);

// Append an SNI -> target_host:target_port route to `cfg`. Returns 0 on success, -1 if full or invalid.
int hw_stream_sni_config_add_route(hw_stream_sni_config *cfg, const char *sni, const char *target_host,
                                   uint16_t target_port);

// Bind the listen socket and start the background epoll passthrough thread.
// Returns NULL on bind/setup error.
hw_stream_sni *hw_stream_sni_start(const hw_stream_sni_config *cfg);

// Return the actual bound TCP port (useful when bind_port == 0).
uint16_t hw_stream_sni_port(const hw_stream_sni *s);

// Stop the background thread, close all sockets, and free resources.
void hw_stream_sni_stop(hw_stream_sni *s);

#endif
