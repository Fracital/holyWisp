# Lobby Orchestrator (`src/engine/lobby_orch.{h,c}`)

Per-worker, budget-driven game lobby orchestrator for holyWisp's Roblox engine. Runs many concurrent
game lobbies per worker thread at a fixed simulation tick rate (**30 Hz** default, `33.333 ms`
period), executing **Luau scripts** (`src/engine/luau_vm.h`), **deterministic physics**
(`src/engine/physics.h`), **AOI delta snapshot fan-out** (`src/apps/rcc_rooms_aoi.h`), and
**multi-peer UDP transport** (`src/server/knet_bridge.h`).

## Architecture

### 1. Flat-Slab Lobby Registry (`<= 2 KiB` Mutable State)
- Each worker owns an `hw_lobby_orch` with pre-allocated flat arrays:
  - `slots[max_lobbies]` (`hw_lobby`, **`128 B`** per lobby — 2 cache lines)
  - `active_slots[max_lobbies]` (`uint32_t`, `4 B` — dense active list for O(1) swap-remove)
  - `free_slots[max_lobbies]` (`uint32_t`, `4 B` — O(1) free stack)
  - `id_map[next_pow2(2 * max_lobbies)]` (`16 B` entry, `<= 50%` load factor, backward-shift
    deletion with zero tombstones)
- Compile-time invariant: `_Static_assert(sizeof(hw_lobby) <= 2048)`.
- Heavy subsystems (`hw_rcc_aoi`, script VM state, physics world state) are **lazy-attached** on
  demand (`aoi == NULL` until the first player joins). Idle/warm lobbies pay zero AOI or VM heap.
- Steady-state tick execution and `sendmmsg()` multi-peer UDP batching reuse per-worker scratch
  (`tx_batch[256]`) with **zero heap allocations**.

### 2. Shared Read-Only Place Template Cache (`hw_lobby_template_cache`)
- Thread-safe (`pthread_mutex_t`), shared across all worker threads in a process.
- Keyed by `game_id` (or canonical path when `game_id == 0`) and refcounted.
- Holds the parsed `.rbxl` (`hw_rcc_place`, `src/apps/rcc_rooms.h:132-140`) and the compiled script
  bytecode table (`hw_lobby_script_blob[]`), extracted and compiled **once** on cache miss.
- **Invariant:** `N` concurrent lobbies of `G` distinct games perform **`G` parses**, never `N`.
  Each lobby holds only a `const hw_lobby_template *` pointer (`8 B`).

### 3. Budget-Driven Round-Robin Scheduling & Skip-on-Overrun
- Each worker tick runs under a hard **per-worker CPU budget** (default `16 ms` out of the
  `33.333 ms` tick period at 30 Hz, leaving `52%` headroom for epoll I/O and UDP/QUIC transport).
- **Round-robin cursor (`rr_cursor`):** when the worker budget is exhausted mid-tick, remaining
  lobbies are deferred (`lobbies_deferred_budget`) and `rr_cursor` stays at the next unvisited lobby
  so it runs **first** on the next tick. Under sustained overload, every lobby receives equal share.
- **Per-lobby skip-on-overrun (`per_lobby_budget_us`, default `2,000 us`):**
  - If a lobby's script phase returns `> 0` (step budget hit) or exceeds `per_lobby_budget_us`, its
    remaining phases (physics and AOI) are skipped immediately for that tick.
  - The lobby's `overrun_count` is incremented and `skip_ticks` is set to
    `clamp(step_us / per_lobby_budget_us, 1, max_skip_ticks)` (default cap `8`).
  - On subsequent ticks, the scheduler decrements `skip_ticks` and skips the heavy lobby in O(1),
    preventing a single runaway place from starving neighboring lobbies on the same worker.

## Configuration (Environment Variables)

Loaded via `hw_lobby_orch_config_default()` followed by `hw_lobby_orch_config_from_env()`:

| Env Var | Default | Valid Range | Description |
| --- | --- | --- | --- |
| `HW_LOBBY_TICK_HZ` | `30` | `1..240` | Fixed simulation tick rate (Hz) |
| `HW_LOBBY_BUDGET_MS` | `16` | `(0, 1000]` | Per-worker tick CPU budget (ms, decimal allowed) |
| `HW_LOBBY_PER_LOBBY_BUDGET_US` | `2000` | `>= 10` | Per-lobby overrun threshold (us, clamped to worker budget) |
| `HW_LOBBY_MAX_PER_WORKER` | `65536` | `1..1048576` | Max concurrent lobbies per worker slab |
| `HW_LOBBY_TEMPLATE_CACHE_DIR` | `""` | path | Base directory for `.rbxl` templates (alias: `HW_LOBBY_TEMPLATE_CACHE_PATH`) |
| `HW_LOBBY_AOI_RADIUS` | `1` | `0..4` | AOI cell neighborhood radius (`0` = cell only, `1` = 3x3) |

## Memory Overhead Breakdown

Measured on Linux x86_64 (`cmake --build build/release`, `test_lobby_orch`, 10,000 lobbies across
20 distinct games):

| Component | Measured / Exact Size | Scaling |
| --- | ---: | --- |
| `sizeof(hw_lobby)` | **`128 B`** | Per lobby (mutable slab slot; 16x below 2 KiB target) |
| Registry index + hash map (`slot_overhead`) | **`60 B`** | Per lobby (`active_slots` 4 B + `free_slots` 4 B + `id_map` ~52 B) |
| Total accounted mutable state (`10,000` lobbies) | **`189 B/lobby`** | `1.80 MiB` for 10,000 lobbies |
| Measured `/proc/self/status` `VmRSS` delta | **`195.4 B/lobby`** | `~1.86 MiB` for 10,000 lobbies (**10.5x below 2,048 B budget**) |
| Shared place template (`hw_lobby_template`) | `~64 KiB – 8 MiB` | **Per distinct game**, NOT per lobby (`O(G)`) |
| Compact AOI grid (`4x4` cells, `<= 64` players) | `~20.3 KiB` | Lazy; `0 B` when idle (`0` players) |
| Medium AOI grid (`8x8` cells, `<= 256` players) | `~89.6 KiB` | Lazy; `0 B` when idle |
| Megaserver AOI grid (`16x16` cells, `1,024` players) | `~358 KiB` | Lazy; `256 x 1,208 B` cell bufs + `1,024 x 48 B` slots |
| Per-player session + AOI slot (`docs/lobby-scale-ceiling.md`) | **`577.6 B/player`** | `hw_rcc_aoi_slot` (48 B) + `hw_rcc_session` (264 B) + slab/TX |

## Extrapolated Max Lobbies on `edge` (10 vCPU, 14 GiB RAM)

Reserve **2 GiB** for the Linux kernel, holyWisp base process, and socket buffers, plus **1 GiB**
for the shared read-only place template cache (enough for ~1,000 distinct 1 MiB places), leaving:

- **Available RAM for mutable lobby + player state:** `11 GiB = 11,811,160,064 B`
- **Available CPU tick budget at 30 Hz (`16 ms` / `33.333 ms` per vCPU x 10 vCPU):**
  `10 x 16,000 us = 160,000 us` per tick (`48%` total CPU utilization, preserving `52%` for I/O).

### RAM Ceiling Arithmetic

| Workload Profile | Bytes / Lobby | Arithmetic (`11 GiB / B`) | Max Lobbies (RAM) |
| --- | ---: | --- | ---: |
| **Idle / warm lobbies** (measured `VmRSS`) | `195.4 B` | `11,811,160,064 / 195.4` | **`~60,446,000`** |
| **Idle / warm lobbies** (at `2,048 B` budget cap) | `2,048 B` | `11,811,160,064 / 2,048` | **`5,767,168`** |
| **Active 16-player lobby** (`195 B` + `20.3 KiB` 4x4 AOI + `9.2 KiB` players + `32 KiB` VM/physics) | `~63,200 B` (`61.7 KiB`) | `11,811,160,064 / 63,200` | **`~186,885`** |
| **Active 1,000-player megaserver** (`358 KiB` 16x16 AOI + `578 KiB` players + `64 KiB` VM/physics) | `~1,024,000 B` (`1,000 KiB`) | `11,811,160,064 / 1,024,000` | **`~11,534`** |

### CPU Ceiling Arithmetic (30 Hz, 16 ms/tick/vCPU = `160,000 us`/tick across 10 vCPU)

| Workload Profile | Measured / Modeled Cost | Arithmetic (`160,000 us / cost`) | Max Lobbies (CPU @ 30 Hz) |
| --- | ---: | --- | ---: |
| **Lightweight moving lobbies** (measured `test_lobby_orch`: `0.38 ms` / 10k) | `0.038 us/lobby` (`38 ns`) | `160,000 / 0.038` | **`~4,210,000`** (capped by `max_lobbies` / I/O) |
| **Light scripted + physics lobbies** (`~1 us/lobby-tick`) | `1.0 us/lobby` | `160,000 / 1.0` | **`160,000`** |
| **Medium active 16-player lobbies** (`~10 us/lobby-tick` scripts + physics + AOI) | `10.0 us/lobby` | `160,000 / 10.0` | **`16,000`** active (or **`100,000+`** total at `<= 16%` active) |
| **1,000-player megaservers** (`168 us/lobby` AOI p99, `docs/lobby-scale-ceiling.md`) | `168 us/lobby` | `160,000 / 168` | **`~952`** (`~952,000` concurrent players) |

### Effective `edge` Capacity Summary
- **Mostly-idle fleet (`<= 15%` active, 85% warm/idle):** **`100,000 – 160,000+` concurrent lobbies**
  comfortably fit inside both `14 GiB` RAM and `10 vCPU` at 30 Hz (`16 ms` tick budget).
- **100% actively ticking 16-player lobbies with scripts + physics + AOI:** **`~16,000` lobbies**
  (CPU-bound at `10 us/lobby-tick`; RAM holds `~186,000`).
- **1,000-player megaservers:** **`~950` lobbies** (`~950k` players, CPU-bound; RAM holds `~11,500`).

## Verification

```bash
clang-format --dry-run --Werror src/engine/lobby_orch.{h,c} tests/test_lobby_orch.c
cmake --build build/release -j --target holywisp test_lobby_orch
ctest --test-dir build/release --output-on-failure -V -R "lobby_orch"
```

Observed output from `test_lobby_orch`:
- `test_10k_lobbies_memory_and_tick_rate`: `sizeof(hw_lobby)=128 B`, `slot_overhead=188 B`,
  `mutable=189 B/lobby`, `VmRSS_delta=195.4 B/lobby`, `avg_tick=0.38 ms`, `max_tick=0.40 ms`
  (vs `16.0 ms` budget), `parses=20/20`.
- `test_heavy_lobby_cannot_starve_neighbors`: heavy lobby (`2.5 ms/tick`) throttled to `14/40`
  ticks (`14` overruns, `26` skip-on-overrun deferrals, `0` physics runs on overrun); all `199`
  normal neighbors ran `40/40` ticks with `p50=1 us`, `p99=19 us`, `max=54 us`.
