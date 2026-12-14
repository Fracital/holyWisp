/*
 * server/dos_shield.h - Comprehensive L4/L7/QUIC/H2/Wisp DoS & DDoS mitigation:
 *   - Per-IP and per-/24 (IPv4) / /48 (IPv6) subnet token buckets
 *   - Distributed fast-path ban table (drop before TLS or body allocation)
 *   - HTTP/2 Rapid Reset (CVE-2023-44487), CONTINUATION, SETTINGS and PING flood guard
 *   - Slowloris / slow-POST minimum throughput & URI/header caps
 *   - QUIC 3x anti-amplification budget check prior to address validation
 */
#ifndef HOLYWISP_SERVER_DOS_SHIELD_H
#define HOLYWISP_SERVER_DOS_SHIELD_H

#include "holywisp/limits.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

typedef struct hw_dos_config {
	int enabled;
	int req_per_ip_per_sec;
	int req_per_subnet_per_sec;
	int quic_initial_per_ip_per_sec;
	int quic_initial_per_subnet_per_sec;
	int h2_max_rst_per_sec;          // CVE-2023-44487 Rapid Reset cap (default 50)
	int h2_max_ctrl_frames_per_sec;  // PING / SETTINGS / CONTINUATION cap (default 200)
	size_t max_uri_len;              // default 4096
	uint32_t min_body_bytes_per_sec; // Slow-POST floor (default 1024 B/s)
} hw_dos_config;

enum hw_h2_flood_kind {
	HW_H2_OK = 0,
	HW_H2_FLOOD_RST,
	HW_H2_FLOOD_CTRL
};

// Per-connection HTTP/2 flood tracker (1-second tumbling window, zero heap allocation).
typedef struct hw_h2_guard {
	uint64_t window_ms;
	int rst_count;
	int ctrl_count;
} hw_h2_guard;

typedef struct hw_ban_entry {
	char key[64]; // IP or /24 or /48 subnet
	uint64_t until_ms;
	struct hw_ban_entry *next;
} hw_ban_entry;

typedef struct hw_dos_shield {
	hw_dos_config cfg;
	hw_window *req_ip;
	hw_window *req_subnet;
	hw_window *quic_ip;
	hw_window *quic_subnet;
	pthread_mutex_t ban_lock;
	hw_ban_entry *bans[256];
	size_t ban_count;
	_Atomic uint64_t dropped_banned;
	_Atomic uint64_t dropped_rate;
	_Atomic uint64_t dropped_h2_flood;
	_Atomic uint64_t dropped_slowloris;
} hw_dos_shield;

void hw_dos_config_defaults(hw_dos_config *cfg);
hw_dos_shield *hw_dos_shield_new(const hw_dos_config *cfg);
void hw_dos_shield_free(hw_dos_shield *d);

// Collapse an IPv4 address into "a.b.c.0/24" or IPv6 into "xxxx:xxxx:xxxx::/48".
// Returns 0 on success, -1 if `ip` is not a valid IP literal.
int hw_subnet_key(const char *ip, char out[64]);

// Fast-path ban check & insertion (used both locally and by Redis distributed edge ban pub/sub).
void hw_dos_ban_add(hw_dos_shield *d, const char *ip_or_subnet, uint64_t ttl_ms, uint64_t now_ms);
int hw_dos_is_banned(hw_dos_shield *d, const char *ip, uint64_t now_ms);
void hw_dos_ban_sweep(hw_dos_shield *d, uint64_t now_ms);

// Request / QUIC Initial admission checks (checks fast-path ban + per-IP + per-subnet rate).
// Returns 1 if allowed, 0 if blocked.
int hw_dos_allow_request(hw_dos_shield *d, const char *ip, uint64_t now_ms);
int hw_dos_allow_quic_initial(hw_dos_shield *d, const char *ip, uint64_t now_ms);

// Per-connection HTTP/2 flood guard (call on RST_STREAM or PING/SETTINGS/CONTINUATION).
enum hw_h2_flood_kind hw_dos_h2_on_rst(hw_dos_shield *d, hw_h2_guard *g, uint64_t now_ms);
enum hw_h2_flood_kind hw_dos_h2_on_ctrl(hw_dos_shield *d, hw_h2_guard *g, uint64_t now_ms);

// Slow-POST throughput check: returns 1 if client is above the minimum byte rate floor, 0 if stalled.
int hw_dos_body_rate_ok(const hw_dos_shield *d, uint64_t bytes_recv, uint64_t elapsed_ms);

// QUIC 3x anti-amplification budget before address validation (RFC 9000 Section 8.1).
// Returns 1 if sending `send_bytes` stays within 3 * `recv_bytes` (or if already validated).
static inline int hw_quic_amp_allowed(int validated, uint64_t recv_bytes, uint64_t sent_bytes, size_t send_bytes) {
	if (validated) return 1;
	uint64_t cap = recv_bytes > UINT64_MAX / 3u ? UINT64_MAX : recv_bytes * 3u;
	if (sent_bytes > cap) return 0;
	return (uint64_t)send_bytes <= cap - sent_bytes;
}

#endif
