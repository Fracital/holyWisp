/*
 * apps/roblox_hwpk_serve.h - First-party HWPK pack & place serving app (`roblox_hwpk`).
 *
 * Mounts under `/roblox/hwpk` (ready for `wisp.baby` exposure) and serves:
 *   GET /roblox/hwpk/health              - JSON health, mounted packs, and NVMe LRU cache metrics
 *   GET /roblox/hwpk/index               - JSON catalog of mounted packs and places
 *   GET /roblox/hwpk/assets              - Paginated JSON catalog of packed assets
 *   GET /roblox/hwpk/place/<id>          - Extracts & streams a single place (mmap OR HTTP Range)
 *   GET /roblox/hwpk/place/<id>/manifest - JSON manifest of referenced asset IDs & pack coverage
 *   GET /roblox/hwpk/asset/<sha256>      - Extracts & streams a single asset or CAS blob by SHA-256
 *   GET /roblox/hwpk/asset-id/<id>       - Extracts & streams a packed asset by numeric Roblox ID
 *   GET /roblox/hwpk/pack/<name>         - Serves raw `.hwpk` pack with HTTP Range support
 *
 * Configuration (via `roblox_hwpk on <kv-args>;` / `use roblox_hwpk <kv-args>;` or env vars):
 *   dir=<path>           (or HW_HWPK_DIR)           Local directory of `.hwpk` packs (mmap)
 *   remote=<url>         (or HW_HWPK_REMOTE_URL)    Loopback `rclone serve http` base URL
 *   remote_user=<user>   (or HW_HWPK_REMOTE_USER)   Optional Basic Auth user for loopback rclone
 *   remote_pass=<pass>   (or HW_HWPK_REMOTE_PASS)   Optional Basic Auth pass (never logged/leaked)
 *   cache_dir=<path>     (or HW_HWPK_CACHE_DIR)     Bounded local NVMe LRU cache directory
 *   cache_max_mb=<mb>    (or HW_HWPK_CACHE_MAX_MB)  Max NVMe LRU cache size in MiB (default: 512)
 *   hmac_secret=<secret> (or HW_HWPK_HMAC_SECRET)   Optional HMAC-SHA256 guard for `/pack/<name>`
 *   allow_cidr=<cidrs>   (or HW_HWPK_ALLOW_CIDR)    Optional comma-separated IPv4/IPv6 CIDR allowlist
 *
 * Threading: thread-safe across all worker threads via an internal rwlock (pack index) and
 * mutex (NVMe LRU cache).
 */
#ifndef HOLYWISP_ROBLOX_HWPK_SERVE_H
#define HOLYWISP_ROBLOX_HWPK_SERVE_H

#include "holywisp/app.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HW_HWPK_SERVE_DEFAULT_CACHE_MB 512ULL

#define HW_HWPK_ENV_DIR         "HW_HWPK_DIR"
#define HW_HWPK_ENV_REMOTE_URL  "HW_HWPK_REMOTE_URL"
#define HW_HWPK_ENV_REMOTE_USER "HW_HWPK_REMOTE_USER"
#define HW_HWPK_ENV_REMOTE_PASS "HW_HWPK_REMOTE_PASS"
#define HW_HWPK_ENV_CACHE_DIR   "HW_HWPK_CACHE_DIR"
#define HW_HWPK_ENV_CACHE_MB    "HW_HWPK_CACHE_MAX_MB"
#define HW_HWPK_ENV_HMAC_SECRET "HW_HWPK_HMAC_SECRET"
#define HW_HWPK_ENV_ALLOW_CIDR  "HW_HWPK_ALLOW_CIDR"

// Module entry point for `roblox_hwpk on [args];` / `use roblox_hwpk [args];`.
const hw_app_module *hw_app_roblox_hwpk_serve_v1(void);

#ifdef __cplusplus
}
#endif

#endif
