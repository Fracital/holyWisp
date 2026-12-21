# Unified UDP Game Transport (`knet` + `rcc`)

`src/server/knet_bridge.{h,c}` and `wt_knet_raw_udp_cb()` in `src/server/wt_listener.c` provide a single batched, sharded UDP datagram transport shared by **KrunkNative (`knet`)** and **Roblox (`rcc`)** unreliable game traffic over WebTransport QUIC DATAGRAMs. WebSocket (`wt-relay` / `/knet/` WS) remains strictly the fallback when QUIC/UDP is blocked.

## 1. 64-Shard `conn_id -> tx_slot` Hash Table

Previously, `g_knet_tx[4096]` serialized all workers on one global mutex (`g_knet_tx_mu`), scanned linearly, and hard-capped the process at 4,096 active UDP game connections.

It is now a **64-shard cache-line-aligned (`_Alignas(64)`) open-addressed hash table**:

- **Shard selection**: SplitMix64 hash of `conn_id`; low 6 bits select the shard (`h & 63`), upper bits (`h >> 6`) index the per-shard power-of-2 open-addressed table.
- **Race-free teardown**: every shard owns its own `pthread_mutex_t` and `pthread_cond_t` guarding `in_flight` and `closing`. `hw_knet_bridge_unbind_conn_tx()` waits only on its own shard's condvar until active `hw_knet_bridge_send_to_conn()` callbacks drain, preventing use-after-free of `ud` without any global lock.
- **Dynamic growth**: each shard allocates lazily (`HW_KNET_TX_SHARD_INIT_CAP = 64` slots on first bind) and rehashes at 70% load factor (compacting tombstones or doubling capacity).
- **Capacity**: default `HW_KNET_TX_DEFAULT_MAX_CONNS = 131,072` (128k concurrent connections), configurable at runtime via `hw_knet_bridge_set_max_conns(max_conns)` (`0` = unlimited) for 100k+ player deployments.

## 2. Unified 1-Byte Route Discriminator & Admission Gate

| Route tag | Constant | Target | Wire framing |
| --- | --- | --- | --- |
| `0xE0` | `HW_GAME_ROUTE_KNET` | KrunkNative UDP (`knet`) | 0-byte on legacy `/knet/` (`tagged_wire = 0`); 1-byte prefix when `tagged_wire = 1` |
| `0xE1` | `HW_GAME_ROUTE_RCC` | Roblox RCC unreliable deltas | 1-byte prefix on unified WT datagram sessions |

- **Zero protocol change to KrunkNative clients**: legacy `/knet/` sessions initialize with `tagged_wire = 0`, keeping 0 bytes of framing overhead and passing all KrunkNative packet types (`0x01..0x07`) through unchanged.
- **Verified IP injection**: `hw_knet_rewrite_connect()` strips any client-supplied forwarded IP on `KNET_CONNECT_RESPONSE` (`0x03`) and injects the server-verified `client_ip` before in-process dispatch or loopback UDP send.
- **Admission before deltas**:
  - Both routes fail closed (`EACCES`) on any port outside the bridge's allowlist.
  - `HW_GAME_ROUTE_RCC` sessions set `require_admission = 1` by default and reject every delta packet until `hw_knet_raw_admit(s, session_token, port)` binds a non-zero verified session/ticket token to `s->target_port`.
  - On a 2-byte 0-RTT lobby switch (`hw_knet_raw_on_control`), admission-gated sessions clear `admitted` and `bound_port` so a client cannot inject spoofed deltas across lobbies without re-verifying admission for the new port.
- **Route-scoped local handlers**: `hw_knet_bridge_register_route()` isolates `HW_GAME_ROUTE_RCC` handlers from legacy `HW_GAME_ROUTE_KNET` handlers on the same bridge.

## 3. Batched Syscalls, Runtime Probe, and GSO Honesty

All UDP batching runs through `include/holywisp/sys.h` (`recvmmsg`/`sendmmsg`, `UDP_SEGMENT`, `UDP_GRO` on Linux; safe per-datagram fallback on macOS/Windows):

- **Runtime capability probe**: `hw_knet_probe_udp_caps()` probes `UDP_GRO` once via an ephemeral `SOCK_DGRAM` socket (`hw_sys_udp_gro`) and queries live `UDP_SEGMENT` status via `hw_sys_has_udp_gso()`. If the kernel or NIC refuses `UDP_SEGMENT` at runtime, `hw_sys_send_batch_connected()` automatically falls back to `sendmmsg()`.
- **Batched RX (`hw_knet_raw_drain_server`)**: `wt_knet_raw_udp_cb()` drains up to 64 server->client datagrams per epoll wake via `hw_sys_recv_batch_connected()` (at most 2 `recvmmsg()` syscalls instead of 64 `recv()` calls), reserving 1 byte of headroom per slot for zero-copy route tagging. Opt-in `hw_knet_raw_enable_gro()` enables `UDP_GRO` and splits coalesced `HW_SYS_GRO_SLOT` (64 KiB) reads by segment size.
- **GSO honesty (same-destination vs multi-peer)**:
  - `UDP_SEGMENT` (GSO) **only** coalesces equal-sized trailing-short datagrams to a **single destination `sockaddr`**. It is used exclusively on connected game-server bursts via `hw_knet_raw_send_batch()` (`hw_sys_send_batch_connected()`).
  - Multi-peer lobby fan-out to distinct player IPs **never** uses GSO: `hw_knet_send_multi_peer_batch()` marks every datagram `alone = 1` and dispatches directly via `sendmmsg()`.
