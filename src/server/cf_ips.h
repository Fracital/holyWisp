/*
 * server/cf_ips.h - Cloudflare edge IP ranges and generalized reverse proxy real-IP resolution.
 *
 * Embeds the Cloudflare IPv4 (15 CIDRs) and IPv6 (7 CIDRs) ranges as static hw_cidr tables,
 * supports live atomic CIDR refreshes via refcounted snapshots, and resolves real client IPs
 * from Cloudflare or trusted reverse proxy headers with strict inet_pton validation.
 */
#ifndef HOLYWISP_SERVER_CF_IPS_H
#define HOLYWISP_SERVER_CF_IPS_H

#include "holywisp/filter.h"
#include "holywisp/ws.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>

#include <sys/socket.h>

#define HW_CF_DEFAULT_V4_COUNT 15
#define HW_CF_DEFAULT_V6_COUNT 7
#define HW_CF_DEFAULT_COUNT    (HW_CF_DEFAULT_V4_COUNT + HW_CF_DEFAULT_V6_COUNT)

// Refcounted immutable CIDR list swapped atomically during live refreshes.
typedef struct hw_cf_cidr_snapshot {
	_Atomic int refcount;
	hw_cidr *cidrs;
	int count;
} hw_cf_cidr_snapshot;

// Thread-safe container for live-refreshable Cloudflare CIDR ranges.
typedef struct hw_cf_cidr_set {
	pthread_mutex_t lock;
	hw_cf_cidr_snapshot *active;
} hw_cf_cidr_set;

// Configuration for generalized real-IP resolution.
typedef struct hw_real_ip_cfg {
	int trust_cloudflare;           // trust CF-Connecting-IP / True-Client-IP / XFF from Cloudflare peers
	hw_cf_cidr_set *cf_cidrs;       // optional live-refreshable CF CIDR set; NULL uses embedded defaults
	const hw_cidr *trusted_proxies; // optional additional trusted reverse proxy CIDRs
	int trusted_proxy_count;
	int trust_local;            // trust 127.0.0.1 and ::1 (and ::ffff:127.0.0.1) as reverse proxies
	const char *real_ip_header; // header for trusted proxies; default "X-Real-IP" when NULL or empty
} hw_real_ip_cfg;

// Check whether peer belongs to the embedded Cloudflare IPv4/IPv6 CIDR set.
// Handles IPv4-mapped IPv6 (::ffff:a.b.c.d) through hw_cidr_contains. Returns 1 or 0.
int hw_cf_is_cloudflare_ip(const struct sockaddr *peer);

// Initialize a live-refreshable CIDR set seeded with the embedded Cloudflare ranges.
// Returns 0 on success, -1 on allocation or mutex error.
int hw_cf_cidr_set_init(hw_cf_cidr_set *set);

// Release the active snapshot and destroy the CIDR set.
void hw_cf_cidr_set_free(hw_cf_cidr_set *set);

// Acquire a refcounted pointer to the current snapshot. Pair with hw_cf_cidr_snapshot_release.
hw_cf_cidr_snapshot *hw_cf_cidr_set_acquire(hw_cf_cidr_set *set);
void hw_cf_cidr_snapshot_release(hw_cf_cidr_snapshot *snap);

// Check whether peer matches the active snapshot in set (falls back to embedded defaults if set is NULL).
int hw_cf_cidr_set_contains(hw_cf_cidr_set *set, const struct sockaddr *peer);

// Parse newline-separated CIDRs from v4_text and/or v6_text (from Cloudflare /ips-v4 and /ips-v6)
// and atomically swap them into set. Blank lines and '#' comments are skipped.
// Returns 0 on success, -1 on invalid input or allocation failure (previous snapshot stays active).
int hw_cf_load_cidrs_text(hw_cf_cidr_set *set, const char *v4_text, const char *v6_text);

// Load CIDR lists from local files and atomically swap them into set. Either path may be NULL.
// Returns 0 on success, -1 on I/O, parse or allocation failure.
int hw_cf_load_cidrs_file(hw_cf_cidr_set *set, const char *v4_path, const char *v6_path);

// Resolve the real client IP for a peer and HTTP request into out_ip (NUL-terminated).
// Returns 1 if extracted from a trusted forwarding header, 0 if socket peer IP was used,
// or -1 on invalid arguments (NULL peer/out_ip or insufficient out_cap).
int hw_real_ip_resolve(const hw_real_ip_cfg *cfg, const struct sockaddr *peer, const hw_http_request *req, char *out_ip,
                       size_t out_cap);

#endif
