/*
 * apps/roblox_health.h - Deep readiness probe and Prometheus metrics module for the Roblox stack
 * (`use roblox_health [key=value ...];`), implementing HW_APP_ABI_VERSION 1 (include/holywisp/app.h).
 *
 * Mounts under `/roblox/healthz` and `/roblox/metrics`:
 *   - GET /roblox/healthz  Deep JSON readiness probe checking Postgres connectivity, `rcc_rooms`
 *                          capacity/active count, `roblox_archive` catalog loaded state,
 *                          `WebClient.wasm` presence and magic header on disk, and `hwpk` remote
 *                          configuration. Returns HTTP 200 when all subsystems are ready and HTTP
 *                          503 with the exact `failing` subsystem list when degraded. Never leaks
 *                          credentials, DSNs, raw URLs, or internal paths.
 *   - GET /roblox/metrics  Prometheus exposition format (`text/plain; version=0.0.4`) exporting
 *                          `roblox_active_rooms`, `roblox_active_players`,
 *                          `roblox_place_cache_hits_total`, `roblox_place_cache_misses_total`,
 *                          `roblox_auth_rejects_total`, `roblox_captcha_rejects_total`,
 *                          `roblox_http_5xx_total`, and `roblox_uptime_seconds`.
 *
 * Threading: all HTTP handlers, metric updates, and probe registration hooks are thread-safe
 * across all holyWisp worker threads (lock-free `_Atomic` counters + `pthread_rwlock_t` for
 * configuration/probe pointers).
 */
#ifndef HOLYWISP_ROBLOX_HEALTH_H
#define HOLYWISP_ROBLOX_HEALTH_H

#include "holywisp/app.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_ROBLOX_HEALTH_DEFAULT_MAX_ROOMS 128u

#define HW_ROBLOX_HEALTH_ENV_MAX_ROOMS        "HW_ROBLOX_HEALTH_MAX_ROOMS"
#define HW_ROBLOX_HEALTH_ENV_WASM_PATH        "HW_ROBLOX_WASM_PATH"
#define HW_ROBLOX_HEALTH_ENV_CDN_DIR          "HW_ROBLOX_PORTAL_CDN_DIR"
#define HW_ROBLOX_HEALTH_ENV_ARCHIVE_GAMES    "HW_ARCHIVE_GAMES"
#define HW_ROBLOX_HEALTH_ENV_ARCHIVE_MANIFEST "HW_ARCHIVE_MANIFEST"
#define HW_ROBLOX_HEALTH_ENV_HWPK_REMOTE      "HW_HWPK_REMOTE_URL"

typedef struct hw_roblox_metrics_snapshot {
	uint64_t active_rooms;
	uint64_t active_players;
	uint64_t place_cache_hits_total;
	uint64_t place_cache_misses_total;
	uint64_t auth_rejects_total;
	uint64_t captcha_rejects_total;
	uint64_t http_5xx_total;
	uint64_t uptime_seconds;
} hw_roblox_metrics_snapshot;

typedef struct hw_roblox_rcc_status {
	uint64_t active_rooms;
	uint64_t max_rooms;
	uint64_t active_players;
} hw_roblox_rcc_status;

// Optional live probe for `rcc_rooms`. Return 0 on success with `*out` filled, -1 on failure.
typedef int (*hw_roblox_rcc_probe_fn)(void *ud, hw_roblox_rcc_status *out);

// Optional live probe for `roblox_archive`. Return 1 if loaded, 0 if not loaded, -1 on error.
typedef int (*hw_roblox_archive_probe_fn)(void *ud, uint64_t *games_out);

// Module entry point for `use roblox_health [args];`.
const hw_app_module *hw_app_roblox_health_v1(void);

// Lock-free metric update helpers callable from any worker thread.
void hw_roblox_metrics_set_rooms(uint64_t active_rooms, uint64_t active_players);
void hw_roblox_metrics_inc_place_cache_hit(uint64_t delta);
void hw_roblox_metrics_inc_place_cache_miss(uint64_t delta);
void hw_roblox_metrics_inc_auth_reject(uint64_t delta);
void hw_roblox_metrics_inc_captcha_reject(uint64_t delta);
void hw_roblox_metrics_inc_http_5xx(uint64_t delta);
void hw_roblox_metrics_reset(void);
void hw_roblox_metrics_snapshot_get(hw_roblox_metrics_snapshot *out, uint64_t uptime_seconds);

// Register or clear (pass NULL) optional live subsystem probes.
void hw_roblox_health_set_rcc_probe(hw_roblox_rcc_probe_fn fn, void *ud);
void hw_roblox_health_set_archive_probe(hw_roblox_archive_probe_fn fn, void *ud);

#ifdef __cplusplus
}
#endif

#endif
