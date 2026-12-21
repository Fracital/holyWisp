# Captcha Passive Tile Conveyor Belt

`src/apps/captcha_conveyor.{h,c}` implements a passive, rate-controlled background service that continuously pre-generates captcha tiles into a process-private ring buffer and hands them out on demand via single-use opaque handles.

## Design Goals

1. **No on-demand generation (anti-scraping)**: Client requests never trigger tile generation. Callers pop from the pre-generated ring (`hw_captcha_conveyor_pop` / `hw_captcha_conveyor_reserve`), and an empty pool returns `-1` with `errno = EAGAIN` immediately. Scrapers cannot force the server to burn CPU or probe the generator on demand.
2. **Bounded ring with watermark hysteresis**:
   - Default capacity: `512` tiles (`HW_CAPTCHA_DEFAULT_CAPACITY`).
   - Default high watermark: `384` tiles (`HW_CAPTCHA_DEFAULT_HIGH_WATERMARK`, 75%). Once `pool_depth >= high_watermark`, the worker clears `refilling`, marks `sleeping = 1`, and parks on its condition variable.
   - Default low watermark: `128` tiles (`HW_CAPTCHA_DEFAULT_LOW_WATERMARK`, 25%). When pops or TTL expiry drop `pool_depth < low_watermark`, the worker wakes and refills back to `high_watermark`.
3. **Process-private pool & single-use opaque handles**:
   - Pool contents are never addressable by ring index, sequence number, or sequential ID.
   - Each tile receives a 128-bit opaque handle (`hw_captcha_handle`) minted from `hw_sys_random()` in production.
   - `hw_captcha_conveyor_reserve()` pops a tile from the ring into a private staging table and returns only the opaque handle; `hw_captcha_conveyor_claim()` verifies the handle with constant-time comparison, hands over the tile payload, and immediately zeroes and invalidates the handle slot so a second claim fails with `ENOENT`.
   - Tile seeds never leave `captcha_conveyor.c` and are zeroed with `hw_memzero()` immediately after rendering. All tile buffers live in process-private heap memory (never written to any web-servable directory) and are zeroed on clear, expiry, or shutdown.
4. **Resource floor & single-thread isolation (in-process on `edge`/`amph`)**:
   - Runs as **strictly 1 low-activity background thread** (`HW_CAPTCHA_MAX_THREADS = 1`, `cores` hard-clamped to `1`) inside `holywisp` — no separate systemd unit, no cron, no disk writes to web-servable directories.
   - **Hard RAM cap `<= 128 MiB`** (`HW_CAPTCHA_MAX_RAM_BYTES = 128 MiB`, default `HW_CAPTCHA_DEFAULT_MAX_RAM_BYTES = 96 MiB`). Live memory (`ram_bytes`) tracks the ring, staging table, and every buffered tile payload; if `ram_bytes` reaches `max_ram_bytes`, the worker parks until pops or TTL expiry free room.
5. **Idle-friendly smooth rate control**:
   - Default active ceiling: `200.0` tiles/sec on 1 core (`HW_CAPTCHA_DEFAULT_RATE_PER_CORE`).
   - Default idle trickle: `4.0` tiles/sec (`HW_CAPTCHA_DEFAULT_IDLE_RATE`).
   - Default EWMA decay window: `2000` ms (`HW_CAPTCHA_DEFAULT_IDLE_DECAY_MS`).
   - Default tile TTL: `120000` ms (`HW_CAPTCHA_DEFAULT_TTL_MS`, matching the estrogen firewall challenge TTL).
   - Recent service rate (`serve_rate`) is tracked with a dependency-free leaky integrator (`factor = tau / (tau + dt)`). The target generation rate is `clamp(idle_rate + 1.5 * serve_rate, idle_rate, max_rate)`, and `current_rate` approaches it smoothly rather than switching binarily. Mode transitions cleanly between `idle`, `ramping`, and `active`.
6. **Deterministic replayability**:
   - In production, the tile secret and opaque handles come from `hw_sys_random()`.
   - For debugging and tests, setting `HW_CAPTCHA_SEED` (numeric or arbitrary string) or `cfg.use_seed = 1` switches both the counter-based `splitmix64` tile stream and a domain-separated handle stream to deterministic replay: same seed + same pop sequence = identical tiles.
7. **Pluggable tile producer**:
   - Ships with a fast, dependency-free procedural 16x16 RGBA tile producer by default (`produce_fn == NULL`).
   - Callers can supply a custom `hw_captcha_produce_fn` (e.g. wiring in `captcha_gen` 3x3 challenge rendering) without creating header or link cycles.

## API Summary

| Function | Purpose |
| --- | --- |
| `hw_captcha_conveyor_cfg_default(cfg)` | Fill config with default watermarks, rates, and TTL |
| `hw_captcha_conveyor_new(cfg)` | Start background conveyor thread (honors `HW_CAPTCHA_SEED`) |
| `hw_captcha_conveyor_free(c)` | Stop worker, zeroize all secrets and tile buffers, free |
| `hw_captcha_conveyor_pop(c, out)` | Pop next ready tile directly (`EAGAIN` if empty) |
| `hw_captcha_conveyor_reserve(c, out_handle)` | Pop next ready tile into private table, return opaque handle |
| `hw_captcha_conveyor_claim(c, handle, out)` | Consume single-use handle once (`ENOENT` on replay/expiry) |
| `hw_captcha_conveyor_set_idle(c, idle)` | Hint idle mode (`1`) or normal demand-driven pacing (`0`) |
| `hw_captcha_conveyor_stats(c, out)` | Snapshot pool depth, totals, rates, mode, and sleep state |
| `hw_captcha_tile_clear(tile)` | Zeroize and free a popped/claimed tile |
| `hw_captcha_handle_hex(h, out)` | Format 16-byte handle as 32-char lowercase hex |
| `hw_captcha_mode_name(mode)` | Return `"idle"`, `"ramping"`, or `"active"` |
