/*
 * apps/roblox_archive.h - First-party Roblox archive catalog app module (`use roblox_archive;`).
 *
 * Serves a read-only JSON catalog of archived Roblox places, canonical games, era-accurate
 * Wayback metadata, and optional modern comparisons under `/roblox/archive`.
 *
 * Storage:
 *   - Default (file-backed): builds an in-memory index once at startup from the JSON/JSONL files
 *     configured via `HW_ARCHIVE_MANIFEST`, `HW_ARCHIVE_GAMES`, `HW_ARCHIVE_METADATA`, and
 *     `HW_ARCHIVE_MODERN` (missing files are tolerated). Automatically hot-reloads when any
 *     watched file's mtime, size, or inode changes. Request handlers perform zero per-request
 *     heap allocations beyond the HTTP response buffer.
 *   - Postgres-backed: when `host->pg` is provided, queries the matching `roblox_archive_*`
 *     tables through `hw_app_pg_pool`.
 *
 * Threading: all HTTP handlers are thread-safe. Concurrent readers share a `pthread_rwlock_t`
 * around the immutable in-memory index snapshot.
 */
#ifndef HOLYWISP_ROBLOX_ARCHIVE_H
#define HOLYWISP_ROBLOX_ARCHIVE_H

#include "holywisp/app.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HW_ROBLOX_ARCHIVE_DEFAULT_LIMIT 50
#define HW_ROBLOX_ARCHIVE_MAX_LIMIT     500

#define HW_ARCHIVE_ENV_MANIFEST "HW_ARCHIVE_MANIFEST"
#define HW_ARCHIVE_ENV_GAMES    "HW_ARCHIVE_GAMES"
#define HW_ARCHIVE_ENV_METADATA "HW_ARCHIVE_METADATA"
#define HW_ARCHIVE_ENV_MODERN   "HW_ARCHIVE_MODERN"

#define HW_ARCHIVE_DEFAULT_MANIFEST "tools/rbx-archive/manifest.jsonl"
#define HW_ARCHIVE_DEFAULT_GAMES    "tools/rbx-archive/games.json"
#define HW_ARCHIVE_DEFAULT_METADATA "tools/rbx-archive/metadata.jsonl"
#define HW_ARCHIVE_DEFAULT_MODERN   "tools/rbx-archive/modern.json"

// Module entry point for `use roblox_archive;`.
const hw_app_module *hw_app_roblox_archive_v1(void);

#ifdef __cplusplus
}
#endif

#endif
