# rcc-rooms

First-party holyWisp app module (`use rcc_rooms;`) that hosts Roblox RCC game rooms in-process on holyWisp's event loop instead of a sidecar process.

## Files

- `src/apps/rcc_rooms.h`: public wire constants, codec declarations, security helpers, and `hw_app_rcc_rooms_v1()`.
- `src/apps/rcc_rooms.c`: full port of `/home/dev/src/roblox/fresh dump/local-rcc` (`frames.c`, `rbxl.c`, `schema.c`, `bitstream.c`, `joindata.c`, `replay.c`, `session.c`) onto holyWisp's `HW_APP_ABI_VERSION 1` ABI (`include/holywisp/app.h`), `hw_buf` (`include/holywisp/buf.h`), `hw_sys_*` (`include/holywisp/sys.h`), and `HW_*` logs (`include/holywisp/log.h`).

No `knsvc`, `cJSON`, or `libm` dependency is introduced. `libzstd.so.1` (fallback `libzstd.so`) is loaded on demand via `hw_sys_dlopen`.

## Mount Paths

Default module mounts: `/rcc/rooms`, `/rcc/places`, and `/wt-relay`.

| Method / Proto | Path | Status & Response |
| --- | --- | --- |
| `GET` | `/rcc/rooms` | Query params: `?place=<name>`, `?sortOrder=Asc\|Desc`, `?excludeFullGames=true\|1`. `200 {"rooms":[{"id":"...","place":"Baseplate","title":"...","state":"live\|starting\|empty","players":0,"maxPlayers":1024,"isPrivate":false,"join":"/rcc/rooms/<id>/join","ws":"/rcc/rooms/<id>/ws"}]}`. Private rooms are omitted unless the caller is the owner or admin. |
| `POST` | `/rcc/rooms` | Body `{"place":"Baseplate"}` (optional `"title"`, `"maxPlayers"` in `1..4096` default `1024`, `"isPrivate":true\|false`). Private rooms require an authenticated session (`401` otherwise) and return `accessCode` + `inviteUrl`. `201` with room object, `400` on invalid/missing place, `403` on cross-origin, `503` when room limit is reached. |
| `GET` | `/rcc/rooms/<id>` | `200` with room object, or `404 {"error":"no such room"}`. Private rooms require owner/admin session or matching `?accessCode=`. |
| `POST` | `/rcc/rooms/<id>/join` | Requires authenticated `hw_roblox_sid` session via `hw_roblox_account_session_lookup()`. Private rooms also require owner/admin or matching `accessCode` (body or `?accessCode=`, `403` otherwise). `200 {"roomId","placeId","joinUrl","ws","ticket","players","maxPlayers","instanceCount","servicePropCount","replayEvents"}`, or `401`/`403`/`404`/`409`. |
| `DELETE` | `/rcc/rooms/<id>` | `200 {"deleted":true,"id":"..."}`, `403` on private room non-owner, `404` if absent, `409` if sessions are attached. |
| `GET` | `/rcc/places` | Lists regular `.rbxl`/`.rbxm` files inside `places_dir`: `200 {"places":[{"name":"Baseplate","file":"Baseplate.rbxl","size":10019,"mtime":...}]}`. |
| `POST` | `/rcc/places` (or `/rcc/places/<name>`) | Authenticated `.rbxl`/`.rbxm` binary upload (`?name=` or `X-Place-Name` or path segment, max 64 MiB). Validated via `hw_rcc_place_load()` before atomic publish. `201 {"name","file","size","classes","instances"}`, `400` on traversal/corrupt `.rbxl`, `401` unauthenticated, `403` cross-origin, `413` over 64 MiB. |
| `WS` | `/rcc/rooms/<id>/ws` | wt-relay WebSocket session bound to room `<id>`. Requires an active single-use `?ticket=` minted by `/join` (closes `4003` otherwise, `4009` when room is full). |
| `WS` | `/wt-relay` | Alias for `wt-shim.js`: attaches to `?room=<id>` or the first room with capacity (still requires valid `?ticket=`). |

Rooms for the same `.rbxl`/`.rbxm` file share one read-only refcounted `hw_rcc_place` template (keyed by canonical path, device/inode, size, and mtime so atomic place uploads cleanly serve fresh templates to new lobbies while existing rooms keep their refcount). Each room owns one `hw_rcc_replicator` and a chunked slab-backed player table (`64` sessions per chunk, O(1) bitset free-list, direct `player_slot` index for O(1) disconnect, `maxPlayers` default `1024`, cap `4096`). Each session embeds `8` inline `hw_rcc_stream_rx` / outbound channel slots (`HW_RCC_INLINE_STREAMS`) and grows lazily via a freelist up to `64` streams, keeping `sizeof(rcc_session) <= 2 KiB`. When the last session disconnects (`active_players == 0`), the room is freed from memory and its place template refcount is released.

## Wire Format

Byte-identical to `/home/dev/src/roblox/fresh dump/local-rcc/include/rcc.h`, `src/frames.c`, `src/session.c`, and `/home/dev/src/roblox/fresh dump/wt-shim.js`:

1. **Control handshake (WebSocket text frames)**:
   - Client sends `{"url":"...","certHashes":[...]}`.
   - Server replies `{"t":"ready","maxDatagramSize":1200}`.
   - Client `{"t":"close",...}` closes the WebSocket with code `1000`.
2. **Binary wt-relay frame header**: `[type u8][id u32 BE][payload]`.
   - `HW_RCC_T_DGRAM = 1`
   - `HW_RCC_T_OPEN = 2`
   - `HW_RCC_T_DATA = 3`
   - `HW_RCC_T_FIN = 4`
   - `HW_RCC_T_RESET = 5`
   - `HW_RCC_T_INCOMING = 6`
   - `HW_RCC_T_CANCEL = 7`
3. **Per-stream channel framing**: 7-byte channel header (`HW_RCC_STREAM_HDR_LEN = 7`), followed by length-prefixed messages `[u32 BE: bit31 flag | len][body]` (max 64 MiB).
   - Server mirrors each client channel via `HW_RCC_T_INCOMING` + `HW_RCC_T_DATA` (7-byte header).
   - Bulk channel (`06 01 04 00 00 00 01`): replays `template.replay` and injects the place's zstd-compressed `ba 16 04` join batch and `ba dd ... 00` service properties right after the template's last `ba 16` batch.
   - Keepalive channel (`06 01 06 00 00 00 01`): echoed verbatim.
4. **Datagrams**:
   - Time sync (`0x0c` -> `0x05`, 33-byte body with server `CLOCK_REALTIME` and `CLOCK_MONOTONIC` microseconds).
   - Ping (`0x02` `ba 10 16` -> `0x07` `ba b9 01`, 49-byte body with server monotonic milliseconds).
   - Spatial AOI position update (`0xA1`, 16-byte LE body `[x f32][y f32][z f32][yaw u16][flags u16]`): updates the room's 2D spatial AOI grid (`hw_rcc_aoi_player_move` in `src/apps/rcc_rooms_aoi.h`). On disconnect `hw_rcc_aoi_player_remove` unlinks the slot in O(1). `hw_rcc_rooms_tick()` flushes dirty cells via `hw_rcc_aoi_flush_tick()` into shared read-only `<= 1200 B` cell snapshots (multi-peer UDP fan-out uses `sendmmsg()` via `hw_knet_send_multi_peer_batch()`, reserving `UDP_SEGMENT` GSO strictly for same-destination bursts).

## Configuration

Pass comma-separated `key=value` pairs in `use rcc_rooms <arg>;` or set environment variables (inline `use` args take precedence):

| `use` arg key | Environment variable | Default | Purpose |
| --- | --- | --- | --- |
| `places_dir` | `HOLYWISP_RCC_PLACES_DIR` | unset (fail-closed) | Allowlisted directory for `.rbxl` / `.rbxm` place files. |
| `data_dir` | `HOLYWISP_RCC_DATA_DIR` | unset | Directory containing `schema.json` and `template.replay`. |
| `schema` | `HOLYWISP_RCC_SCHEMA` | `<data_dir>/schema.json` | Explicit path to replication schema JSON. |
| `template` | `HOLYWISP_RCC_TEMPLATE` | `<data_dir>/template.replay` | Explicit path to template join replay. |
| `max_rooms` | `HOLYWISP_RCC_MAX_ROOMS` | `64` (hard cap `128`) | Maximum concurrent rooms in memory. |
| `max_players` | `HOLYWISP_RCC_MAX_PLAYERS` | `1024` (hard cap `4096`) | Default per-lobby player capacity when `maxPlayers` is omitted. |
| `default_place` | `HOLYWISP_RCC_DEFAULT_PLACE` | unset | Optional place name pre-loaded at module init. |

## Security

- **Session & ticket gating**: `POST /rcc/rooms/<id>/join` verifies the caller's Roblox session via `hw_roblox_account_session_lookup()` (`include/holywisp/roblox_session.h`) and rejects unauthenticated callers with `401`. Join tickets are stateless HMAC-SHA256 expiring tokens (`jti | exp | account_id | HMAC-SHA256(key, "rcc-join-v1|" || room_id || "|" || payload)`, 112 lowercase hex chars, `120s` TTL) verified in constant time with `hw_ct_equal` (`include/holywisp/aead.h`) and paired with a per-room `8192`-bit sliding-window `jti` replay bitset so 1,000+ burst joins never hit a fixed ticket table and every ticket stays strictly single-use (`4003` on missing, expired, forged, wrong-room, or replayed tickets).
- **Same-origin enforcement**: `hw_rcc_same_origin(origin, host)` (`src/apps/rcc_rooms.c`) requires `Origin` to contain `://` and its `host[:port]` authority to match `Host` case-insensitively with no whitespace or control bytes. Enforced on HTTP mutations (`POST /rcc/rooms`, `POST /rcc/rooms/<id>/join`, `DELETE /rcc/rooms/<id>`), non-upgrade hits to `/rcc/rooms/<id>/ws` and `/wt-relay`, and at WebSocket upgrade time in `src/server/conn.c` via the integrator snippet below.
- **No path traversal or arbitrary file read**: `hw_rcc_resolve_place_path()` restricts place names to `[A-Za-z0-9._-]` (no leading `.`, no `..`, no `/` or `\`), canonicalizes both `places_dir` and the target with `hw_sys_realpath()`, verifies the resolved path starts with `<real_places_dir>/` (blocking symlink escapes), requires `S_ISREG`, and enforces a 64 MiB file cap. File paths are never returned in API responses.
- **Bounds**: HTTP request bodies are capped at 8 KiB (`HW_RCC_MAX_HTTP_BODY`), room count is capped at `max_rooms <= 128`, and stream count per session is capped at `64`.

## Integrator Wire-Up

1. **`CMakeLists.txt`** (`holywisp-server` sources, around line 204):
   ```cmake
   src/apps/rcc_rooms.c
   ```
2. **`include/holywisp/app.h`** (built-in module declarations, around line 240):
   ```c
   const hw_app_module *hw_app_rcc_rooms_v1(void);
   ```
3. **`src/server/nginx_conf.c`** (`use` dispatch, around line 2990):
   ```c
   } else if (strcmp(u->name, "rcc_rooms") == 0) {
       mod = hw_app_rcc_rooms_v1();
   ```
4. **`src/server/conn.c`** (same-origin guard on app WebSocket upgrade for `/rcc/rooms/` and `/wt-relay`, before line 3544, include `"../apps/rcc_rooms.h"`):
   ```c
   if ((strncmp(app_path, "/rcc/rooms/", 11) == 0 || strcmp(app_path, "/wt-relay") == 0) &&
       !hw_rcc_same_origin(hw_http_header_get(&req, "Origin"), req.host)) {
       http_reply(c, 403, "Forbidden", "text/plain; charset=utf-8", "origin not allowed\n");
       return 0;
   }
   ```

## Known Limits

- Per-session replication: each player slot receives its own template replay and place join batch; cross-player physics authority and avatar state broadcast between slots are not yet implemented.
- Runtime `libzstd` required for zstd-compressed `.rbxl` chunks and `ba 16 04` join batches; if `libzstd.so.1` is absent at runtime, zstd operations fail cleanly with an error instead of crashing.
- Rooms live strictly in process memory and are not persisted across restarts.
- `hw_app_ws_conn` (`include/holywisp/app.h:140-151`) does not carry `Origin`/`Host` headers in ABI v1; full WebSocket upgrade same-origin enforcement relies on the 4-line `src/server/conn.c` guard above in addition to single-use `/join` tickets.
