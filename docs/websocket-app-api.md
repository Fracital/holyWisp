# holyWisp WebSocket App ABI (v1)

This document specifies the WebSocket surface of the holyWisp App Integration ABI (v1) in `/home/dev/src/holyWisp`, consumed by first-party C11 modules such as `libhw_holt.so` (`/<platform>/_holt/api/rt`).

## Citation baseline and worktree rule

All `src/server/conn.c` line numbers below are verified against commit `300c668` (blob `fff45b1a48e92f3a4572c75979057c4af88a0580`, regression tests in `90c3d51`).

- Every build and commit in `/home/dev/src/holyWisp` must run in a clean temporary worktree branched off `origin/master`, never against a dirty shared checkout.
- Any future citation to `src/server/conn.c` must name the commit hash and blob SHA it was read from.

## Public header and types

All public types live in `include/holywisp/app.h:124-155,184,231-233`:

- `enum hw_app_ws_opcode` (`app.h:124-132`): `HW_APP_WS_OPEN = 0`, `HW_APP_WS_TEXT = 1`, `HW_APP_WS_BINARY = 2`, `HW_APP_WS_CLOSE = 8`, `HW_APP_WS_PING = 9`, `HW_APP_WS_PONG = 10`. `HW_APP_WS_PING` and `HW_APP_WS_PONG` are declared wire opcode constants; reserved and never delivered to `on_ws` (host transport handles PING/PONG).
- `struct hw_app_ws_frame` (`app.h:133-137`): `{ enum hw_app_ws_opcode opcode; const uint8_t *data; size_t len; }`.
- `struct hw_app_ws_conn` (`app.h:144-155`):
  - `conn_id`: opaque connection identifier (`(uint64_t)(uintptr_t)c`).
  - `path`, `query`: split request path and query string (without `?`).
  - `client_ip`: verified peer IP address.
  - `bearer_token`: extracted from `Authorization: Bearer <token>` on the upgrade request (or `NULL`).
  - `license_hdr`: extracted from `X-Holt-License` or `X-License` on the upgrade request (or `NULL`, capped at `APP_WS_LICENSE_MAX = 255` in `src/server/conn.c:112`).
  - `send`: `int (*)(hw_app_ws_conn *conn, enum hw_app_ws_opcode opcode, const uint8_t *data, size_t len)`. Thread-safe non-blocking post to the owning worker loop (`src/server/conn.c:2535`).
  - `close`: `void (*)(hw_app_ws_conn *conn, uint16_t code, const char *reason)` (`src/server/conn.c:2558-2573`). During `HW_APP_WS_OPEN`, captures `code` and `reason` synchronously for pre-101 HTTP refusal; after upgrade, posts a WebSocket Close frame and closes the socket.
  - `transport_ud`: owned by holyWisp (`hw_conn *`). Do not modify.
  - `app_ud`: owned by the app module; allocate on `HW_APP_WS_OPEN` and free on `HW_APP_WS_CLOSE` (or when rejecting during `HW_APP_WS_OPEN`).

## Module registration and mount routing

A module sets `.on_ws` on `hw_app_module` (`include/holywisp/app.h:184`) and lists its mount prefixes in `default_mounts[]` (`app.h:177-178`).

- `hw_app_registry_has_ws_mount(reg, path)` (`src/server/app_registry.c:287`): returns `1` if any registered module with a non-NULL `on_ws` matches `path`.
- `hw_app_registry_dispatch_ws(reg, conn, frame)` (`src/server/app_registry.c:273`): dispatches lifecycle and data frames to the mounted module.

## Upgrade lifecycle and pre-101 refusal (`conn.c` commit `300c668`, blob `fff45b1a48e92f3a4572c75979057c4af88a0580`)

1. Internal state (`src/server/conn.c:115-129`): `hw_app_ws_state` holds `in_open`, `rejected_on_open`, `open_close_code`, and `open_close_reason[128]`.
2. Mount check (`src/server/conn.c:4109`): `hw_app_registry_has_ws_mount(site->apps, app_path)`.
3. Header extraction (`src/server/conn.c:4115-4126`): extracts `Authorization: Bearer ...` and `X-Holt-License` / `X-License`.
4. Speculative 101 buffer (`src/server/conn.c:4133-4150`): saves `wbuf_before = c->wbuf.len` and appends `HTTP/1.1 101 Switching Protocols` to `c->wbuf` without flushing.
5. `HW_APP_WS_OPEN` dispatch (`src/server/conn.c:4198-4201`): sets `aws->in_open = 1`, invokes `hw_app_registry_dispatch_ws()` with `HW_APP_WS_OPEN`, then clears `aws->in_open = 0`.
6. Pre-101 refusal (`src/server/conn.c:2558-2573` and `src/server/conn.c:4203-4231`): if any app calls `conn->close(conn, code, reason)` during `HW_APP_WS_OPEN` (or returns `< 0`), `conn.c` rewinds `c->wbuf.len = wbuf_before` so zero `101` bytes ever reach the wire, detaches `aws`, and sends an HTTP error response with `Content-Length` and `Connection: close`:
   - `4001` -> `401 Unauthorized`
   - `1013` -> `503 Service Unavailable`
   - `1008` or `4000` -> `400 Bad Request`
   - `4003` or any unmapped close code -> `403 Forbidden` (default)
7. Deferred flush (`src/server/conn.c:4243`): when accepted, `conn_flush(c)` flushes `101 Switching Protocols` and any queued frames together.
8. Incoming data frames (`src/server/conn.c:4746`): dispatches `HW_APP_WS_TEXT` and `HW_APP_WS_BINARY` to `on_ws`. WebSocket `PING` frames are answered with `PONG` automatically at the transport layer and are not dispatched to `on_ws`.
9. Disconnect (`src/server/conn.c:507`): dispatches `HW_APP_WS_CLOSE` on peer close or teardown.

## Verification

`tests/test_app_framework.c` (`test_app_ws_pre101_refusal_and_accept`, commit `90c3d51`) exercises real loopback TCP sockets against `hw_server` for `4003 -> 403`, `4001 -> 401`, `1013 -> 503`, unmapped `4999 -> 403` (all with `Content-Length`, `Connection: close`, zero `101` bytes, and clean EOF), and accepted `101 Switching Protocols` plus initial text frame delivery.

## Threading and ownership

- `on_ws` runs on the connection's worker event-loop thread (`aws->owner_tid`).
- `conn->send` may be called from any thread (cross-room broadcasts, Redis pub/sub callbacks); holyWisp posts writes onto the owning worker loop.
- Cross-process fanout uses the shared `hw_app_redis` vtable (`include/holywisp/app.h:30-43`) supplied in `hw_app_host_ctx.redis`.
