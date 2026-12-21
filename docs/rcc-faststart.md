# RCC Lobby Fast-Start & Low-Latency Join Architecture

This document describes the fast-start optimizations implemented in `src/apps/rcc_rooms.c` for Roblox RCC lobby creation (`POST /rcc/rooms`), player join (`POST /rcc/rooms/:id/join`), and WebSocket session attach (`WS /rcc/rooms/:id/ws`).

## Overview

Before these optimizations, every `POST /rcc/rooms` request held the global `rcc_rooms_state.mu` mutex across `realpath()`/`stat()`, disk read + XML/binary `.rbxl`/`.rbxlx` parsing (whenever no other room currently pinned that place), per-room topological replicator construction, a full Zstd-compressed join-batch probe, per-room player slab + AOI grid allocations, and a synchronous Postgres `hw_roblox_catalog_sync_presence()` call.

The fast-start architecture eliminates every blocking I/O and per-create heap allocation from the warm path:

1. **Refcounted Parsed-Place LRU Cache (`rcc_place_template`)**
   - Keyed by `(resolved_path, mtime, size, dev, ino)`.
   - Stores the immutable parsed `hw_rcc_place`, extracted `Script` / `LocalScript` / `ModuleScript` descriptors (`rcc_cached_script`, zero-copy views into `hw_rcc_place`), the shared read-only `hw_rcc_replicator`, and the pre-baked Zstd-compressed join batch (`join_batch_buf`) + service properties (`service_props_buf`) against the loaded `template.replay` service table.
   - Zero-refcount entries stay warm in the doubly-linked LRU list up to `place_cache_max` (default `32`, max `256`; configurable via `place_cache_max=` or `HOLYWISP_RCC_PLACE_CACHE_MAX`).
   - Cold parses and Zstd baking execute **completely outside `st->mu`**; concurrent cold requests for the same place deduplicate cleanly on insert.
   - File modifications (`mtime`/`size`/`ino` mismatch) or `POST /rcc/places` uploads invalidate stale entries immediately; unreferenced evicted templates are freed outside `st->mu`.
   - `session_send_world()` reuses the pre-baked compressed join batch directly when service IDs match the template, eliminating per-player serialization and Zstd compression.

2. **O(1) Room Slot Bitset & Pre-Warmed Room Slab/AOI Pool (`rcc_warm_res`)**
   - Room slot allocation uses a 2-word `uint64_t room_avail_bits[2]` bitset (`__builtin_ctzll`), replacing linear scans over `rooms[]`.
   - `rcc_rooms_init()` pre-warms `prewarm_rooms` (default `4`, max `16`; configurable via `prewarm_rooms=` or `HOLYWISP_RCC_PREWARM_ROOMS`) room resource bundles, each holding a pre-warmed `rcc_player_slab` (chunk 0 pre-allocated for the first 64 players) and an initialized `hw_rcc_aoi` grid.
   - On room teardown (`DELETE /rcc/rooms/:id` or last player `HW_APP_WS_CLOSE`), clean slab + AOI buffers are reset in O(1) and recycled back into `warm_pool` instead of freed and re-allocated.
   - Warm `POST /rcc/rooms` acquires `st->mu` **once** for a sub-microsecond critical section (LRU hit + `warm_pool` pop + O(1) slot commit).

3. **Non-Blocking Coalesced Async Postgres Presence Sync**
   - When `host->pg != NULL`, `rcc_rooms_init()` spawns a lightweight background worker thread (`presence_worker_main`) guarded by an independent `presence_mu` / `presence_cv` (never nested with `st->mu`).
   - `POST /rcc/rooms`, `DELETE /rcc/rooms/:id`, `HW_APP_WS_OPEN`, and `HW_APP_WS_CLOSE` call `presence_enqueue()`, which coalesces updates per `place_id` in a bounded 64-slot ring buffer and returns immediately without touching Postgres.
   - Slow or degraded DB I/O never stalls HTTP `201` responses or WebSocket joins.

## Diagnostic Headers

`POST /rcc/rooms` includes two lightweight diagnostic headers on `201 Created`:

- `X-RCC-Place-Cache: hit | miss`
- `X-RCC-Slab-Pool: warm | cold`

## Benchmark Results (`tests/test_rcc_faststart.c`)

Measured on a 1,500-part + 20-script `.rbxlx` place (~620 KiB XML) with a mock Postgres pool injecting **50 ms** latency on `hw_roblox_catalog_sync_presence()`:

| Phase | Cold (ms) | Warm avg (ms) | Warm p95 (ms) |
| --- | ---: | ---: | ---: |
| `POST /rcc/rooms` (create) | 4.640 | 0.016 | 0.017 |
| `POST /rcc/rooms/:id/join` | 0.008 | 0.004 | 0.004 |
| `WS_OPEN` (player attach) | 0.004 | 0.002 | 0.002 |
| World replay (cached zstd) | 0.004 | 0.004 | 0.015 |
| **Total create + join + WS** | **4.652** | **0.021** | **0.024** |

- **75** rapid presence events coalesced into **1** asynchronous Postgres update.
- **8** concurrent threads × 16 warm creates (after a synchronized 8-thread cold thundering herd): worst-case warm create latency **0.110 ms**.
