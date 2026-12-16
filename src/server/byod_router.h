/*
 * server/byod_router.h - native C11 BYOD domain router (`linkroute:v1`) and Workbox-inspired
 * Service Worker generator (`hw_sw_generate`).
 *
 * Replaces OpenResty's `link_routes.lua` using `hw_redis` with an in-memory LRU cache (30s fresh
 * TTL, 24h stale TTL, 2s Redis outage circuit breaker) and suffix matching against `HMGET
 * linkroute:v1 __ready <candidates...>`. Safe to call from any thread.
 */
#ifndef HOLYWISP_SERVER_BYOD_ROUTER_H
#define HOLYWISP_SERVER_BYOD_ROUTER_H

#include "holywisp/buf.h"

#include "redis_cert.h"

#include <stddef.h>
#include <stdint.h>

#define HW_BYOD_SITE_MAX     64
#define HW_BYOD_HOST_MAX     256
#define HW_BYOD_MAX_CANDS    10
#define HW_BYOD_FRESH_TTL_MS (30ULL * 1000ULL)
#define HW_BYOD_STALE_TTL_MS (24ULL * 60ULL * 60ULL * 1000ULL)
#define HW_BYOD_OUTAGE_MS    (2ULL * 1000ULL)
#define HW_BYOD_DEFAULT_CAP  4096

typedef struct hw_byod_config {
	char hash_key[128];                      // Redis hash key (default "linkroute:v1")
	char default_site[HW_BYOD_SITE_MAX];     // unregistered domain fallback (default "fracital")
	char unavailable_site[HW_BYOD_SITE_MAX]; // Redis outage / missing __ready fallback (default "abstract")
	uint64_t fresh_ttl_ms;                   // default 30000 (30s)
	uint64_t stale_ttl_ms;                   // default 86400000 (24h)
	uint64_t outage_backoff_ms;              // default 2000 (2s)
	size_t max_entries;                      // LRU capacity (default 4096)
	int cname_auto_resolve;                  // resolve DNS CNAME chain when not in Redis (default 1)
} hw_byod_config;

typedef struct hw_byod_router hw_byod_router;

void hw_byod_config_defaults(hw_byod_config *cfg);

// Create a BYOD router wrapping a caller-owned `redis` client (may be NULL for pure fallback).
// Caller must keep `redis` alive until hw_byod_router_free() returns.
hw_byod_router *hw_byod_router_new(hw_redis *redis, const hw_byod_config *cfg);
void hw_byod_router_free(hw_byod_router *r);

// Resolve `host_hdr` (e.g. "WWW.Sub.Example.com:443.") to a site name in `site_out[0..cap)`.
// Thread-safe. Returns 0 on success, -1 on invalid arguments or insufficient `cap`.
int hw_byod_resolve(hw_byod_router *r, const char *host_hdr, char *site_out, size_t cap);

// Invalidate one normalized host (or all entries when `host` is NULL or "*"). Thread-safe.
void hw_byod_router_invalidate(hw_byod_router *r, const char *host);

// Map a normalized CNAME target hostname (e.g. "byod.fracit.al", "byod.splash.best",
// "byod.holyunb.locker", "byod.abstracteducation.loan") to its BYOD site key.
// Returns 1 if matched (writing `site_out`), 0 if not a known BYOD target.
int hw_byod_match_cname_target(const char *cname, char *site_out, size_t cap);

// Query public DNS (CNAME chain, up to 4 hops) for `host` and map any matching BYOD CNAME
// target to its site key in `site_out`. Thread-safe. Returns 1 if matched, 0 otherwise.
int hw_byod_resolve_cname(const char *host, char *site_out, size_t cap);

// ---- Workbox-inspired Service Worker Toolkit -------------------------------------------------

typedef struct hw_sw_config {
	const char *build_id;         // required; used for "holywisp-precache-<build_id>"
	const char *const *precache;  // optional array of asset URLs to precache on install
	size_t precache_count;        // number of entries in `precache`
	const char *offline_fallback; // optional fallback URL for failed navigations (e.g. "/offline.html")
	const char *cache_prefix;     // optional; defaults to "holywisp-precache-"
} hw_sw_config;

// Generate a compact, zero-dependency `sw.js` implementing versioned precaching, skipWaiting,
// clients.claim, cache-first for immutable hashed assets (/_astro/, /assets/, /vendor/), and
// network-first with cache fallback for navigations.
// Returns 0 on success, -1 on invalid arguments or OOM.
int hw_sw_generate(const hw_sw_config *cfg, hw_buf *out);

#endif
