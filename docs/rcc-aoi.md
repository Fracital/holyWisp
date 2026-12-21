# RCC Spatial AOI Fan-out (`rcc_rooms_aoi`)

Standalone 2D spatial Area-of-Interest (AOI) grid and delta snapshot packer for 1,000+ player
Roblox RCC lobbies (`src/apps/rcc_rooms_aoi.h`, `src/apps/rcc_rooms_aoi.c`).

## Problem

Naive all-to-all state replication in a 1,000-player lobby at 30 Hz produces:

```
1,000 players x 30 Hz x 1,000 recipients = 30,000,000 pkt/s
```

This saturates syscalls, packet-buffer allocations, and NIC TX rings long before a single box
can host 100 lobbies (100k players).

## Design

1. **2D spatial AOI grid with intrusive per-cell lists**
   - World horizontal plane `(x, z)` is partitioned into `grid_w x grid_h` fixed-size cells
     (default `16 x 16 = 256` cells at `32.0` studs/cell).
   - Every player occupies one pre-allocated `hw_rcc_aoi_slot` (**48 bytes/slot**) linked into
     its cell via intrusive `prev_slot` / `next_slot` indices (`HW_RCC_AOI_NONE` sentinel).
   - Moving a player across a cell boundary unlinks and relinks in **O(1)** with zero `malloc`.
   - A compact `uint64_t` **dirty bitset** tracks cells modified during the current tick and is
     scanned with trailing-zero bit-ops (`hw_rcc_aoi_next_dirty_cell`).

2. **Delta snapshot packing (`<= 1200 B` MTU cap)**
   - `hw_rcc_aoi_pack_cell()` packs all dirty entities in a cell into ONE shared read-only
     `<= 1200 B` buffer (`HW_RCC_AOI_MTU_MAX = 1200`, matching RCC's `maxDatagramSize: 1200`).
   - Wire format (little-endian, alignment-safe):
     - **Header (12 bytes)**: `kind (0xA1)`, `version (1)`, `cell_index (u16)`, `tick (u32)`,
       `entry_count (u16)`, `flags (u16)`.
     - **Entries (20 bytes each)**: `entity_id (u32)`, `x, y, z (f32)`, `yaw (u16)`,
       `state_flags (u16)`.
     - Up to **59 entities** fit in `12 + 59 * 20 = 1192 <= 1200` bytes.
   - If more than 59 dirty entities crowd into one cell in a single tick, packing stops at
     `1192 B`, sets `HW_RCC_AOI_SNAP_TRUNCATED`, and leaves the cell's dirty bit set so the
     remaining dirty entities drain cleanly on the next tick without ever exceeding `1200 B`.

3. **Shared read-only broadcast buffer (zero copy, zero steady-state allocs)**
   - Every cell owns one pre-allocated `hw_rcc_aoi_cell_buf` (`1200 B`), reused across ticks.
   - `hw_rcc_aoi_flush_tick()` passes the **same** `const uint8_t *buf, size_t len` pointer to
     `send_cb` for every recipient in the cell's AOI neighborhood (`radius = 0` for same cell,
     `radius = 1` for the 3x3 Moore neighborhood).
   - Zero heap allocations and zero per-player snapshot copies occur in steady state.

## Transport Rule: `sendmmsg()` vs `UDP_SEGMENT` (GSO)

> **Important (`#225`, `#228`, `#236`)**: Do **NOT** use `UDP_SEGMENT` (GSO) to fan out a cell
> snapshot to 1,000 different player IPs. Linux `UDP_SEGMENT` only segments identical-size
> (trailing-short) packets addressed to a **single destination `sockaddr`**.
>
> - **Multi-destination fan-out (1,000 distinct player IPs)**: `send_cb` MUST enqueue
>   `(recipient_sockaddr, buf, len)` into a per-worker `struct mmsghdr` vector referencing the
>   shared read-only cell buffer and flush with **`sendmmsg()`**.
> - **Same-destination bursts**: reserve `UDP_SEGMENT` (GSO) strictly for multi-packet bursts
>   targeting a *single* upstream game server or a single-peer jumbo snapshot sender.

## Packet-Count Reduction (1,000 Simulated Players @ 30 Hz)

Verified by `tests/test_rcc_aoi.c` on a `16 x 16` grid (256 cells):

| Mode | Packets / tick | Packets / sec (30 Hz) | Reduction vs naive (30M pkt/s) | Max packet |
| --- | ---: | ---: | ---: | ---: |
| Naive all-to-all (`N x N`) | 1,000,000 | 30,000,000 | 1.0x | — |
| AOI `radius = 0` (per-cell) | 1,000 | 30,000 | **1,000.0x** | 92 B (`<= 1200 B`) |
| AOI `radius = 1` (3x3 Moore) | ~8,274 | 248,218 | **120.9x** | 92 B (`<= 1200 B`) |

## Wiring Hook for `src/apps/rcc_rooms.c`

`rcc_rooms.c` owns `hw_rcc_aoi aoi;` on `struct rcc_room` (initialized in `create_room_locked()`
via `hw_rcc_aoi_init(&room->aoi, &cfg)` and torn down in `room_clear()` via
`hw_rcc_aoi_free(&room->aoi)`).

1. **On player position update** (inside `session_on_dgram` / entity update handler):
   ```c
   hw_rcc_aoi_player_move(&s->room->aoi, s->player_slot, s->id, x, y, z, yaw, flags, s);
   ```
2. **On player disconnect** (inside `HW_APP_WS_CLOSE` / UDP disconnect):
   ```c
   hw_rcc_aoi_player_remove(&room->aoi, s->player_slot);
   ```
3. **On 30 Hz room tick** (single-call hook — packs all dirty cells into shared `<= 1200 B`
   buffers and fans out via `send_cb` backed by `sendmmsg()`):
   ```c
   hw_rcc_aoi_flush_tick(&room->aoi, room->tick++, 0u, rcc_room_aoi_send_cb, room, NULL);
   ```
   (Pass `radius = 1u` instead of `0u` when 3x3 cross-cell visibility is desired.)
