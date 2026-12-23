# holyWisp WebSocket App ABI (v1)

This document is the app-facing contract for the WebSocket surface of the holyWisp App
Integration ABI (v1). It is written for the author of a first-party C11 module that wants to
own a WebSocket route inside holyWisp, the way `libhw_holt.so` owns `/<platform>/_holt/api/rt`.

Every line number below was read from a specific commit, not from a working tree. The
citations are:

| What | Commit | Blob |
| --- | --- | --- |
| `src/server/conn.c` | `300c668` | `fff45b1a48e92f3a4572c75979057c4af88a0580` |
| `include/holywisp/app.h` | `300c668` | same tree |

`src/server/conn.c` is byte-identical between `300c668` and `90c3d51` (the follow-up test
commit), so the `conn.c` numbers hold for both. To check a citation yourself:

```sh
git -C /home/dev/src/holyWisp show 300c668:src/server/conn.c | sed -n '4109p'
```

> [!CAUTION]
> The main checkout at `/home/dev/src/holyWisp` carries uncommitted work in `src/server/conn.c`
> (an RFC 9112 chunked request-body change, 147 added lines), and dirty files in
> `src/apps/roblox_api_compat.c`, `src/apps/rcc_motion.c`, `src/apps/rcc_motion.h`,
> `src/npm/self_update.c`, `cmake/zig-toolchain.cmake` and `tests/test_roblox_api_compat.c`.
> Those belong to another session. Do not commit, revert or delete them. Build and commit this
> work from a clean worktree branched off the deployed commit, and always name the commit a
> line number was read from.

## The types

All of these live in `include/holywisp/app.h`.

`enum hw_app_ws_opcode` (`app.h:124-131`):

| Opcode | Value | Meaning |
| --- | --- | --- |
| `HW_APP_WS_OPEN` | 0 | the upgrade was accepted, the connection is live |
| `HW_APP_WS_TEXT` | 1 | a complete text message from the peer |
| `HW_APP_WS_BINARY` | 2 | a complete binary message from the peer |
| `HW_APP_WS_CLOSE` | 8 | the connection is being torn down |
| `HW_APP_WS_PING` | 9 | Declared wire opcode constants; reserved and never delivered to `on_ws` (host transport handles PING/PONG), see the gaps |
| `HW_APP_WS_PONG` | 10 | Declared wire opcode constants; reserved and never delivered to `on_ws` (host transport handles PING/PONG), see the gaps |

`struct hw_app_ws_frame` (`app.h:133-137`):

```c
typedef struct hw_app_ws_frame {
	enum hw_app_ws_opcode opcode;
	const uint8_t *data;
	size_t len;
} hw_app_ws_frame;
```

`struct hw_app_ws_conn` (`app.h:144-155`):

```c
struct hw_app_ws_conn {
	uint64_t conn_id;
	const char *path;
	const char *query;
	const char *client_ip;
	const char *bearer_token;
	const char *license_hdr;
	hw_app_ws_send_fn send;
	hw_app_ws_close_fn close;
	void *transport_ud;
	void *app_ud;
};
```

| Field | Meaning |
| --- | --- |
| `conn_id` | unique per connection, stable for the connection's life |
| `path` | the request path, without the query string |
| `query` | the query string, without the `?`, or `NULL` when there was none |
| `client_ip` | the verified peer address, already resolved through any proxy headers |
| `bearer_token` | the token from `Authorization: Bearer <token>`, or `NULL` |
| `license_hdr` | the value of `X-Holt-License`, or of `X-License` when the first is absent, or `NULL` |
| `send` | write a frame to the peer |
| `close` | close the connection with a code and a reason |
| `transport_ud` | the host's, do not touch it |
| `app_ud` | yours, the host never reads it |

The callback (`app.h:184`):

```c
int (*on_ws)(void *state, hw_app_ws_conn *conn, const hw_app_ws_frame *frame);
```

Return 0 when the frame is not yours, so the host can pass it on. Return 1 when the app owns
the connection.

## How a route is bound to the upgrade

An app owns a WebSocket route through its mount list, in the module descriptor
(`app.h:157-192`):

```c
static const hw_app_module K_MY_APP = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "myapp",
    .default_mounts = {"/ws"},
    .default_mount_count = 1,
    .init = my_app_init,
    .on_http = my_app_on_http,
    .on_ws = my_app_on_ws,
};
```

The host asks the registry whether any mounted module claims the request path
(`hw_app_registry_has_ws_mount`, `app.h:231-233`, implemented at
`src/server/app_registry.c:287-295`). A mount matches when the normalized request path starts
with the mount and the next character is `/` or the end of the path
(`src/server/app_registry.c:236-249`). With no mounts at all, the module claims every path.

A module named in a `use <name>;` directive is mounted on the site whose `server` block
carries the directive. A module compiled into the binary is registered by name
(`src/server/nginx_conf.c:3017-3095`); a module shipped as a shared object is loaded from
`$HOLYWISP_APP_DIR/libhw_<name>.so`, defaulting to `/usr/lib/holywisp/apps`
(`src/server/nginx_conf.c:3089-3093`, loader at `src/server/app_registry.c:196-247`).

## The lifecycle, step by step

This is the order of events, with the file and line for each step in `src/server/conn.c` at
blob `fff45b1a48e92f3a4572c75979057c4af88a0580`.

1. **Mount check.** The host splits the request path from its query string and asks the
   registry whether a mounted module claims the path. `conn.c:4109`. If nothing claims it,
   the request is not an app WebSocket and the host continues with its normal routing.

2. **Header extraction.** The host reads the upgrade request's headers itself, on the app's
   behalf. `conn.c:4115-4126`:
   - `Authorization: Bearer <token>` becomes `bearer_token` (`conn.c:4116`);
   - `X-Holt-License` becomes `license_hdr` (`conn.c:4117`);
   - `X-License` is the fallback when `X-Holt-License` is absent (`conn.c:4118`);
   - the license value is capped at `APP_WS_LICENSE_MAX`, 255 bytes (`conn.c:4126`).

   The app needs no header plumbing of its own. `X-Holt: 1` is a marker header used by holt's
   HTTP routes; the host does not copy it into `hw_app_ws_conn`, so an app that needs it must
   read it through its own HTTP path or ask for it to be added to the ABI.

3. **Connection state allocated.** The host allocates the per-connection state
   (`conn.c:4127-4131`) and copies the path, query, bearer token and license into it as
   NUL-terminated strings in one packed buffer (`conn.c:4151-4180`).

4. **The 101 is written speculatively.** The host computes the `Sec-WebSocket-Accept` value
   and appends the whole `101 Switching Protocols` head to the connection's write buffer,
   saving the buffer's previous length in `wbuf_before` first (`conn.c:4133-4150`). The bytes
   are queued, not yet on the wire.

5. **The app's callbacks are wired up.** `conn->send` becomes `conn_app_ws_send` and
   `conn->close` becomes `conn_app_ws_close` (`conn.c:4191-4194`).

6. **`HW_APP_WS_OPEN` is dispatched.** The host sets `aws->in_open = 1`
   (`conn.c:4198`), calls `hw_app_registry_dispatch_ws` with an `HW_APP_WS_OPEN` frame
   (`conn.c:4199-4200`), then clears the flag (`conn.c:4201`). This is the app's chance to
   accept or refuse.

7. **A refusal is turned into an HTTP status.** If the app called `conn->close()` during the
   open, or returned a negative value, the host rewinds the write buffer to `wbuf_before`,
   so **zero bytes of the 101 ever reach the wire** (`conn.c:4203-4205`). The connection goes
   back to `CONN_HTTP` (`conn.c:4206-4208`) and the host replies with an HTTP error instead
   (`conn.c:4218-4231`). The status mapping is in the next section.

8. **The connection becomes a WebSocket.** The state is set to `CONN_WS`
   (`conn.c:4233-4234`), the low-water mark is set (`conn.c:4234`), the write-queue end is
   fixed (`conn.c:4235`), and the handshake is marked done (`conn.c:4236`).

9. **The queue is flushed.** `conn_flush(c)` writes the 101, and anything the app sent during
   the open callback, in one go (`conn.c:4243`). Because the flush is deferred until after
   the open callback, an app that sends a frame in `HW_APP_WS_OPEN` gets that frame onto the
   wire in the same flush as the 101.

10. **Frames are dispatched.** Every complete text or binary message from the peer arrives at
    `on_ws` as `HW_APP_WS_TEXT` or `HW_APP_WS_BINARY`
    (`conn.c:4746`, opcode chosen at `conn.c:4735-4736`). A fragmented message is reassembled
    by the host first and delivered as one frame, so the app never sees a continuation.

11. **The connection closes.** When the peer disconnects or the host tears the connection
    down, the host dispatches one `HW_APP_WS_CLOSE` frame to the app
    (`conn.c:503-507`).

## Refusing the upgrade, and the status mapping

An app refuses the upgrade by calling `conn->close(conn, code, reason)` inside the
`HW_APP_WS_OPEN` callback. The host captures the code and the reason synchronously, in the
`in_open` branch of `conn_app_ws_close` (`conn.c:2558-2573`), then rewinds the queued 101 and
replies with an HTTP status.

The mapping is a shipped contract:

| `conn->close` code | HTTP status | Reason text |
| --- | --- | --- |
| 4001 | 401 Unauthorized | `invalid session` |
| 1013 | 503 Service Unavailable | `at capacity` |
| 1008 | 400 Bad Request | `bad request` |
| 4000 | 400 Bad Request | `bad request` |
| 4003 | 403 Forbidden | `unlicensed` |
| anything else | 403 Forbidden | the reason string, or `forbidden` |

The reason string becomes the body of the HTTP response, with a trailing newline. The mapping
is implemented at `conn.c:4218-4231`.

> [!NOTE]
> The host sees only the numeric code and the reason string. It cannot tell an
> "unlicensed" refusal from any other 403, so an app that wants a different status has to use
> one of the four mapped codes above. An unmapped custom code, for example 4999, falls back
> to 403 Forbidden.

Which code to use:

| Situation | Code |
| --- | --- |
| the session or token is missing, wrong or expired | 4001 |
| the platform is at capacity, or a dependency is briefly down | 1013 |
| the request itself is malformed, or the platform id is unknown | 4000 or 1008 |
| the license is missing or does not cover this platform | 4003 |

## Ownership rules

- **The frame payload belongs to the host.** `frame->data` points into the host's read
  buffer. It is valid only for the duration of the `on_ws` call. An app that needs the bytes
  later must copy them. The app never frees `frame->data`.
- **The app owns `conn->app_ud`.** The host never reads or frees it. Free it in the
  `HW_APP_WS_CLOSE` callback, which is the app's last callback for that connection.
- **The host owns `conn->transport_ud`.** Do not read or write it.
- **`conn->path`, `conn->query`, `conn->bearer_token` and `conn->license_hdr` belong to the
  host.** They stay valid for the life of the connection. The host copies them out of the
  request before the app's first callback, so an app that needs them after a callback returns
  may keep the pointer, but it must not modify them.
- **The host owns the send buffer.** `conn->send` copies the payload into the host's queue
  before it returns, so the app may free or reuse its buffer as soon as `send` returns 0.
  The host writes the bytes to the socket later, on the connection's own event loop.
- **`conn->close` takes a reason string** that is copied into the host's state, so the
  reason may be a temporary buffer. The reason is capped at 123 bytes on the wire
  (`conn.c:2500-2501`), because RFC 6455 section 5.5 limits a control frame's payload to 125
  bytes and two of them are the close code.

## The threading model

- **`on_ws` runs on the connection's own worker event loop thread.** Every connection belongs
  to exactly one worker, and that worker owns the loop the callback runs on. The host records
  the owning thread id in the connection state.
- **Do not block inside `on_ws`.** It runs on the loop that also has to read the socket, so a
  blocking call stalls every other connection on that worker. Copy the data, hand the work to
  your own thread or queue, and return.
- **`conn->send` and `conn->close` are safe from any thread.** The host posts the write to the
  owning loop (`conn_app_ws_send`, `conn.c:2535-2556`; `conn_app_ws_close`,
  `conn.c:2558-2576`), so a background thread may call them directly. The host defers the
  write on purpose, so a caller holding a peer-table mutex never re-enters the flush and the
  close path on the same stack.
- **`conn->send` on a closed connection returns -1** and does nothing. The host checks the
  closed flag before posting (`conn.c:2537-2538`).
- **The fanout pattern.** An app that broadcasts to many peers keeps its own peer table,
  guarded by its own mutex. A background thread, or a Redis pub/sub callback, locks the table,
  calls `conn->send` on each peer, and unlocks. Because `send` only queues the bytes and
  returns, holding the mutex across the call is safe and short.

## A worked example

An app that upgrades on `/ws`, checks a license header, and echoes frames. This is the shape
holt uses, and it compiles against the public header only.

```c
/*
 * apps/myws.c - a first-party WebSocket app module (`use myws;`).
 */
#include "holywisp/app.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

typedef struct myws_state {
	pthread_mutex_t peers_mu;
} myws_state;

static void *myws_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	(void)host;
	(void)err;
	(void)err_cap;
	myws_state *st = calloc(1, sizeof(*st));
	if (!st) return NULL;
	pthread_mutex_init(&st->peers_mu, NULL);
	return st;
}

static int myws_on_ws(void *state, hw_app_ws_conn *conn, const hw_app_ws_frame *frame) {
	myws_state *st = state;
	if (!st || !conn || !frame) return 0;

	switch (frame->opcode) {
	case HW_APP_WS_OPEN:
		// The host already extracted the license from the upgrade request.
		if (!conn->license_hdr) {
			conn->close(conn, 4003, "unlicensed");
			return 1;
		}
		// The connection is live from here on.
		(void)conn->send(conn, HW_APP_WS_TEXT, (const uint8_t *)"{\"type\":\"ready\"}\n", 16);
		return 1;

	case HW_APP_WS_TEXT:
	case HW_APP_WS_BINARY:
		// frame->data is only valid during this call, and it is not masked.
		(void)conn->send(conn, (enum hw_app_ws_opcode)frame->opcode, frame->data, frame->len);
		return 1;

	case HW_APP_WS_CLOSE:
		// The last callback for this connection. Release what you own here.
		return 1;

	default:
		return 0;
	}
}

static const hw_app_module K_MYWS = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "myws",
    .default_mounts = {"/ws"},
    .default_mount_count = 1,
    .init = myws_init,
    .on_http = NULL,
    .on_ws = myws_on_ws,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = NULL,
};

const hw_app_module *hw_app_myws_v1(void) { return &K_MYWS; }
```

Mount it in the site's `server` block:

```nginx
server {
    listen 443;
    server_name ws.example.test;

    use myws;
}
```

A module compiled into the binary has to be registered by name in
`src/server/nginx_conf.c`, next to the other built-in names. A module shipped as a shared
object only needs the file at `$HOLYWISP_APP_DIR/libhw_myws.so` with the symbol
`hw_app_module_v1` exported.

## The gaps

These are real limitations of the ABI as it stands. An app author will hit every one of them.

### The host only dispatches TEXT and BINARY

The host's frame dispatch chooses between `HW_APP_WS_TEXT` and `HW_APP_WS_BINARY` and never
anything else (`conn.c:4735-4736`). `HW_APP_WS_PING` and `HW_APP_WS_PONG` are therefore never
delivered to `on_ws`, even though the enum has them (`app.h:129-130`).

What this means in practice:

- The app cannot see a peer's ping. The host answers a peer ping with a pong by itself
  (`conn.c:4841-4843`), so the wire is correct and the peer is happy, but the app is blind to
  it and cannot use pings as a liveness signal.
- The app cannot send a ping as a control frame it manages. `conn->send` with
  `HW_APP_WS_PING` does put a ping opcode on the wire (`conn.c:2481-2483`), but the host does
  not track it, so the app gets no confirmation that the peer answered.

Whether the host should forward control frames to the app, or whether the app is meant to
leave them to the host, is not decided in the tree. The current behaviour is deliberate in
the sense that it is tested, but the ABI carries ping and pong opcodes that nothing delivers,
which is a sign the surface was meant to be wider.

### There is no pub/sub or broadcast primitive

The ABI has no per-connection subscription and no channel-wide broadcast. `hw_app_redis_ops`
in the same header (`app.h:30-43`) gives an app a Redis client, and the host's shared Redis
is handed to every mounted module (`src/server/nginx_conf.c:3024-3028`), so a fanout is
available, but it has to be built:

- the app publishes to a Redis channel and every instance subscribes;
- or the app keeps its own in-process peer table and fans out to it.

For a single-process deployment the peer table is enough. For more than one instance, Redis
is the way, and the app owns the fanout, the ordering and the delivery guarantees. That is
the intended design rather than a missing host primitive, but it is worth saying plainly
because a reader will look for a broadcast call that does not exist.

### `X-Holt: 1` is not visible to the app

The host extracts the bearer token and the license header. It does not expose the other
upgrade request headers, and `X-Holt: 1` is not among them. An app that needs it has to ask
for it to be added to `hw_app_ws_conn`, which is an ABI change.

## What is proven, and where

`tests/test_ws_app_abi.c` drives a real holyWisp server on an ephemeral loopback port, a
real RFC 6455 client on a raw socket, and a real in-process app module mounted on the site.
Every case goes through the host's own upgrade path.

| Test | What it proves |
| --- | --- |
| `test_upgrade_carries_request_headers` | the app sees the path, query, bearer token, license and client ip of the upgrade |
| `test_upgrade_license_fallback_header` | `X-License` is the fallback when `X-Holt-License` is absent |
| `test_open_refusal_has_no_101_bytes` | a refusal during the open produces 403 and zero 101 bytes |
| `test_refusal_status_401_unauthorized` | code 4001 gives 401 Unauthorized |
| `test_refusal_status_503_service_unavailable` | code 1013 gives 503 Service Unavailable |
| `test_refusal_status_400_bad_request_1008` | code 1008 gives 400 Bad Request |
| `test_refusal_status_400_bad_request_4000` | code 4000 gives 400 Bad Request |
| `test_refusal_status_403_default_for_unmapped_code` | an unmapped code gives 403 Forbidden |
| `test_app_sends_text_and_binary_frames` | a text frame the app sends arrives byte for byte |
| `test_app_reads_text_frame` | a text frame the peer sends arrives byte for byte |
| `test_app_reads_large_frame` | a frame of 64 KiB plus arrives whole |
| `test_app_reads_fragmented_frame` | a fragmented message is reassembled into one frame |
| `test_ping_is_answered_by_the_host` | the host answers a peer ping itself, the app never sees it |
| `test_app_is_told_when_the_peer_closes` | the app gets the close callback when the peer goes away |
| `test_app_can_send_after_close` | sending after the close does not crash the host |
| `test_open_and_close_callbacks` | the open and close callbacks each run once |

The pre-101 refusal mapping is also covered by
`test_app_ws_pre101_refusal_and_accept` in `tests/test_app_framework.c`, over real loopback
TCP sockets, with the paths `/ws-deny` (4003 to 403), `/ws-unauth` (4001 to 401),
`/ws-full` (1013 to 503), `/ws-custom` (4999 to 403) and `/ws-allow` (101 plus the
`{"type":"hello"}` frame).
