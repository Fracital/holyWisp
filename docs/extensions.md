# Wisp extensions in holyWisp

The Wisp v2 INFO packet lists extensions as `id(u8) length(u32 LE) meta`, and a peer skips every
id it does not know (the spec: "If an extension is missing from this packet, it is assumed to not
be supported"). holyWisp offers the spec's extensions and a few of its own in the `0xE_` range.
Each private one is opt-in twice over: the server's INFO offers it, and it changes what either side
does only once the client's INFO names it back. A client that does not know an id sees the
protocol of the spec, byte for byte, beside one more entry it skips.

The server's INFO comes first on both transports, so a client always knows what is offered before
it names anything. A client names only what the server offered.

| Id | Name | Server's meta | Client's meta | Packets | Where |
| --- | --- | --- | --- | --- | --- |
| `0x01` | UDP | empty | empty | | spec |
| `0x02` | password | `required(u8)` | `user_len(u8) user pass` | | spec |
| `0x04` | MOTD | the text | | | spec |
| `0x05` | stream-open confirmation | empty | empty | `CONTINUE` | spec, below |
| `0xE1` | lanes (WebTransport only) | `lanes(u8)` | | `LANE 0xE1` | docs/webtransport.md |
| `0xE2` | stream credit | empty | `initial_window(u32 LE)` | `CREDIT 0xE2`, client to server | below |
| `0xE3` | stream limit | `max_streams(u32 LE)` | empty | none | below |
| `0xE4` | upload credit | `initial_window(u32 LE)` | empty | `UPLOAD_CREDIT 0xE4`, server to client | below |
| `0xE5` | transparent HTTP/S | `version(u8) flags(u8)` | `version(u8) flags(u8)` | `CONNECT` stream type `0x04` + TLV frames in `DATA` | below |
| `0xE6` | virtual LAN | `version(u8) flags(u8) prefix(4) prefix_len(u8)` | `version(u8) flags(u8)` | `VLAN 0xE6`, both ways | below |
| `0xE7` | multi-host dev env pool | `version(u8) flags(u8) caps(u32 LE)` | `version(u8) flags(u8) node_id_len(u8) node_id` | `CONNECT` stream type `0x05` + TLV frames in `DATA` | below |

Every meta may grow: bytes past the fields named here are reserved, and a receiver ignores them.
A meta shorter than its fields is as if the extension were absent.

## `0x05` stream-open confirmation

Always offered, since it is always honoured. When the client names it, a TCP stream gets
`CONTINUE(id, buffer_remaining)` once its socket is connected (through the upstream proxy, once
the proxy has answered), and before any DATA for it. A stream that fails to open gets its CLOSE
instead. A UDP stream is never confirmed: the spec confirms a connected TCP socket, wispurr
confirms TCP alone, and a UDP stream has no CONTINUE window. Clients that know this (moonbeam,
the bundled web client) open a UDP stream at once.

## `0xE2` stream credit

Flow control toward the client, per TCP and Twisp stream, in bytes: the receive window a native
socket has. The server offers it with `stream-credit` (on by default); the client names it with
its initial window (under 16384 is 16384). Each stream then sends the client no more DATA payload
than its limit, which starts at the window. `CREDIT` (`type 0xE2, stream, limit(u64 LE)`) is the
total the stream may have sent from its start, and only ever raises the limit, so a repeated or
reordered grant changes nothing. One that is lower, for stream 0, for a stream not open or UDP,
on a session without credit or under 8 bytes is ignored; one in a WebTransport datagram is
dropped. UDP is never counted. AGENTS.md ("Stream credit") has the server's rules in full.

## `0xE3` stream limit

How many streams the connection may have open at once, so a client keeps under it instead of
finding it by being refused `0x49` and backing off. The meta is `max_streams(u32 LE)`: the
connection's cap as admission left it, which is `max-streams-per-conn` (2048 by default), or 16 at
most for a client whose reputation is THROTTLE; 0 means no limit. It is always offered on v2, and
it does not change during the connection.

- **What counts.** Every stream the server has open for the connection, of any type (TCP, UDP,
  Twisp). A stream stops counting when the server reads the client's CLOSE for it, or when the
  server sends its own CLOSE. A CONNECT that finds the limit reached is closed `0x49` and opens
  nothing, as without the extension; it is not a violation and not a reputation event.
- **The client's count is never under the server's** if it counts every stream it opened until
  it sent a CLOSE for it or received one: a CLOSE the server sent may still be on its way, and a
  CLOSE the client sent reaches the server before anything the client sends after it. So a
  client that keeps that count under the limit is never refused for it on a WebSocket, or on one
  WebTransport lane. Packets on different lanes have no order between them: a CONNECT on one
  lane can overtake the CLOSE on another that made room for it, and be refused.
- **Naming it.** The client's meta is empty. Naming it says the client keeps count; it changes
  nothing on the server in this version, and is what a later one that can change the limit during
  the connection would require before sending a new limit. A CONNECT inside the limit can still
  be refused for other reasons (the per-source connect rate, `0x49`; the egress policy, `0x48`).
- **The client library** names it whenever the server offers it, reports the limit
  (`hw_client_max_streams`), and refuses a stream past it in `hw_client_open` with `HW_ERR_TOOBIG`,
  sending nothing.

`tests/ext_cases.h` holds it over both transports, run by `test_e2e` and `test_e2e_wt`.

## `0xE4` upload credit

Flow control toward the server, per TCP and Twisp stream, in bytes: `0xE2` the other way round.
Wisp's own CONTINUE counts a window of DATA packets and is absolute, so it can only be sent once
the window is spent (a CONTINUE sent early lets the client spend the old window and the new one,
and the server cannot tell how much of the old was left). Every window then costs the upload a
round trip with nothing in flight. A limit that counts bytes from the stream's start and only
rises can be sent at any time, as often as wanted, in any order: a repeated or overtaken grant
changes nothing. So the server grants early, and a stream whose remote keeps up is never out of
credit.

- **Negotiation.** The server offers it with `upload-credit` (on by default), its meta
  `initial_window(u32 LE)`: `upload-window` (by default `ws-write-high-water`), at least 64 KiB,
  and at most `stream-queue-max` less one packet of `max-message-size` and 4 bytes. With no such
  room it is not offered (an INFO line in the log says so). The client names it with an empty
  meta. From then on every TCP and Twisp stream opened in the session is paced by it; UDP never
  is. Without both INFOs naming it nothing changes, and v1 never has it.
- **The client** counts the DATA payload bytes it sends on the stream (`sent`) against a limit
  that starts at the initial window. It may begin a DATA packet while `sent` is under the limit,
  and that packet may run past the limit by its own length (at most `max-message-size`), so a
  client never has to split a packet to fit and never waits with credit left. It waits only once
  `sent` has reached the limit. The CONTINUE of a spent packet window is not sent for such a
  stream and a client does not wait for one; the stream-0 CONTINUE and stream-open confirmation
  are sent as always (the confirmation's value is then meaningless).
- **UPLOAD_CREDIT** is `type 0xE4, stream, limit(u64 LE)`: the total the client may have sent on
  the stream from its start. It only ever raises the limit; one that is lower or repeated, for a
  stream the client does not have open, or under 8 bytes is ignored. Over WebTransport it goes on
  the stream's lane, as everything for the stream does.
- **When the server grants.** The server counts what the client sent (`up_recv`, counted where
  the packet window counts packets, every piece of a large frame included) and what is still
  queued toward the remote (`s->out`). Once a stream's bytes have reached the remote's socket
  (after the ingress batch's write, a direct send, or the queue draining), it may grant what has
  reached the socket plus a budget, and does when that raises the limit by half a budget or more:
  one grant per half budget uploaded, and none while the remote does not take anything. The
  budget is `upload-window` shared by the connection's open streams, at least 256 KiB and at
  most the initial window, as the refill CONTINUE shares it (`conn_upload_budget`); a budget that
  shrinks as streams open only delays the next grant, it never lowers a limit.
- **The bound.** At any time the queue toward the remote holds at most a budget plus the one
  packet the client may start inside its credit, which fits `stream-queue-max` with 4 bytes to
  spare: a client inside its credit is slowed by a remote that does not drain, and never closed
  `0x49`. A client past its credit is not closed for that either; it meets the `stream-queue-max`
  backstop (`0x49`) and the `conn-queue-max` pause as any client does. A grant is an answer to
  bytes the client sent that reached their remote, so a client that does not read cannot make
  the server queue more of them than it uploads (and past twice `ws-write-high-water` it is not
  read from at all).
- **The client library** names it with `opts.upload_credit` (`holywisp-client --upload-credit`),
  reports the window (`hw_client_upload_window`), and waits in `hw_client_send` for a grant
  where it would wait for a CONTINUE, within the same timeout.

`tests/ext_cases.h` holds it over both transports: an echo of four windows without a CONTINUE, a
remote that reads nothing behind a 2 MiB `stream-queue-max` (the client is held, never closed,
and everything arrives once the remote reads), and the three ways it is not negotiated.

## `0xE5` transparent HTTP/S

Opt-in structured HTTP/S forwarding on a dedicated Wisp stream type (`0x04`, `HW_STREAM_HTTP`),
for hosts listed in `transparent-domain` (or `transparentDomains` in the Node wrapper). Normal
TCP/UDP browsing streams (`0x01`, `0x02`) are untouched and stay end-to-end encrypted; only
allowlisted hosts may open stream type `0x04`, and any other host is closed `0x48` before any
network I/O.

- **Negotiation.** Disabled by default. The server advertises `0xE5` in its v2 INFO only when at
  least one `transparent-domain` is configured and the binary was built with `libcurl`
  (`HW_HAVE_CURL`). The meta is `version(u8) flags(u8)`: `version = 1`, flags bit `0x01`
  (`HW_THTTP_FLAG_H3`, upstream HTTP/3 QUIC + HTTP/2 + HTTP/1.1 pooled negotiation) and bit `0x02`
  (`HW_THTTP_FLAG_STREAMING`, streamed request and response bodies). The client opts in by echoing
  `0xE5` with `version = 1` and its flags in its v2 INFO. Without both INFOs naming `0xE5` (or on
  v1), any `CONNECT` with stream type `0x04` is closed `0x48`.
- **Opening a stream.** The client sends `CONNECT` with `stream_type = 0x04`, the target `port`
  (u16 LE, e.g. 443 for HTTPS or 80 for HTTP), and `hostname`. The server checks:
  1. `transparent-domain` allowlist (`*.example.com` matches subdomains, exact hostnames match
     literally); non-matching hosts close `0x48`.
  2. Standard `allow-host`/`block-host`/`allow-port`/`block-port` filters, connect rate limits,
     DNS resolution through holyWisp's resolver, and full `hw_egress_allowed` SSRF checks
     (blocking loopback, RFC 1918, CGNAT, link-local, multicast, unspecified, and reserved ranges
     unless explicitly enabled).
  3. Resolved IP pinning: the upstream HTTP client dials the SSRF-checked IP directly
     (`CURLOPT_RESOLVE`) so DNS rebinding cannot bypass egress policy.
  4. Cloudflare WARP bypass: transparent HTTP/S streams leave directly from the server's egress
     interface without WARP fwmarks.
  If `0x05` stream-open confirmation was negotiated, the server sends `CONTINUE(id, remaining)`
  once DNS and egress checks pass.
- **Wire framing inside `DATA` packets.** Both directions carry a byte stream of TLV frames over
  standard Wisp `DATA` packets on the opened stream id. A single `DATA` packet may hold multiple
  TLV frames, and a TLV frame may span multiple `DATA` packets. Each frame is:

  ```
  frame_type(u8) payload_len(u32 LE) payload[payload_len]
  ```

  Client-to-server frames:
  - `0x01` `REQ_HEAD`:
    - `flags(u8)`: bit `0x01` (`HW_THTTP_REQ_HTTPS`, use HTTPS/TLS upstream; clear = plain HTTP),
      bit `0x02` (`HW_THTTP_REQ_END_STREAM`, request has no body, equivalent to following with
      `REQ_END`).
    - `method_len(u8) method[method_len]` (RFC 9110 token, max 32 bytes).
    - `path_len(u16 LE) path[path_len]` (request-target starting with `/`, max 16384 bytes; controls,
      spaces, and `#` are rejected).
    - `header_count(u16 LE)` followed by `header_count` entries of
      `name_len(u16 LE) name[name_len] val_len(u16 LE) val[val_len]` (max 128 headers; CR, LF,
      and NUL are rejected).
  - `0x02` `REQ_BODY`: raw request body bytes (streamed to upstream as they arrive).
  - `0x03` `REQ_END`: empty payload marking the end of the request body.

  Server-to-client frames:
  - `0x11` `RESP_HEAD`:
    - `flags(u8)`: bit `0x01` (`HW_THTTP_RESP_END_STREAM`, response has no body).
    - `status(u16 LE)`: HTTP status code (100 to 599).
    - `proto_len(u8) proto[proto_len]`: negotiated upstream protocol string (`"h3"`, `"h2"`,
      `"http/1.1"`, `"http/1.0"`, or `"local"` for short-circuited hook responses).
    - `header_count(u16 LE)` followed by `header_count` entries of
      `name_len(u16 LE) name[name_len] val_len(u16 LE) val[val_len]`.
  - `0x12` `RESP_BODY`: raw response body bytes (streamed from upstream as they arrive).
  - `0x13` `RESP_END`: empty payload marking the end of the response, followed by Wisp `CLOSE`
    with reason `0x02`.
  - `0x14` `ERROR`: `code(u16 LE) msg[payload_len - 2]`, sent before Wisp `CLOSE` when the request
    is rejected by the policy hook (`0x48`), malformed (`0x41`), throttled (`0x49`), or fails
    upstream (`0x03` / `0x43`).
- **Upstream HTTP stack and header rewriting.** For HTTPS (`HW_THTTP_REQ_HTTPS`), holyWisp uses a
  pooled `libcurl` multi-handle with `CURL_HTTP_VERSION_3` (HTTP/3 QUIC with automatic fallback to
  HTTP/2 over ALPN `h2` and HTTP/1.1), system-CA TLS verification (unless `transparent-insecure` is
  on for local testing), and `CURLOPT_FOLLOWLOCATION = 0` (redirects are returned to the client
  unmodified). Before sending upstream, holyWisp strips client-supplied `X-Real-IP`,
  `X-Forwarded-For`, `Forwarded`, `True-Client-IP`, `CF-Connecting-IP`, `X-Client-IP`,
  `X-HolyWisp-Proxy-Secret`, and hop-by-hop framing headers (`Host`, `Connection`, `Keep-Alive`,
  `Proxy-Connection`, `Transfer-Encoding`, `Upgrade`, `Content-Length`), then stamps
  `X-Real-IP: <clientIp>` using the verified client address resolved from `trusted-proxy` /
  `trusted-header`.
- **Node wrapper (`holyWispOptions`).** Configure `transparentDomains`, optional
  `transparentTimeoutMs`, and an optional `onTransparentRequest(req, clientIp)` callback. When
  `onTransparentRequest` is provided, the wrapper starts a loopback hook server authenticated with
  the per-process `X-HolyWisp-Proxy-Secret` header so the callback can inspect each request, allow
  or deny it (`CLOSE 0x48`), rewrite outbound headers (preserving `X-Real-IP`), or short-circuit
  with a local status/headers/body without dialing upstream:

  ```ts
  const wisp = new holyWisp({
    parseRealIP: true,
    trustedProxies: ["127.0.0.1/32"],
    transparentDomains: ["*.rev.iq", "*.doubleclick.net", "*.googlesyndication.com", "httpbin.org"],
    onTransparentRequest(req, clientIp) {
      return { allow: true };
    },
  });
  ```

`tests/test_thttp.c` and `node/tests/thttp.test.mjs` hold the codec, header sanitization, SSRF
blocking, `X-Real-IP` stamping, and `onTransparentRequest` hook.

## `0xE6` virtual LAN

Status: version 1, implemented 2026-12-11 (`vlan`, off by default). Specified with the vibeOS
client, which implements the other end.

Clients on one relay that join the same room see a private IPv4 network: each gets a virtual
address (vIP), may listen on TCP and UDP ports of it, and may open ordinary Wisp streams to the
others' vIPs. The relay carries every byte; nothing is dialled and nothing leaves the server for
these streams. A room also keeps a list of its members and the services they announce, which the
server pushes to every member, so a client can show a server browser without polling. UDP
broadcast and multicast reach every member listening on the port, so a game's own LAN discovery
(Minecraft Java's announcements to `224.0.2.60:4445`, Bedrock's RakNet pings to
`255.255.255.255:19132`) works unchanged.

Browsers cannot open sockets to each other, which is why the data goes through the relay. A later
version may add a WebRTC upgrade signalled over the same packets; this one has none.

### Negotiation

- **The server** offers `0xE6` in its v2 INFO only with `vlan` on (off by default), and only
  together with `0xE2` stream credit and `0xE4` upload credit. Its meta is
  `version(u8) flags(u8) prefix(4) prefix_len(u8)`: `version = 1`; flags bit `0x01`
  (`HW_VLAN_FLAG_UDP`: UDP streams, broadcast and multicast, set when `allow-udp` is on); `prefix`
  is the network in network byte order and `prefix_len` its length, 8 to 24 (`vlan-prefix`, by
  default `10.66.0.0/16`).
- **The client** names `0xE6` in its INFO with `version(u8) flags(u8)`: `version = 1` and the
  flags it will use, a subset of the server's. It takes effect only when the same INFO also names
  `0xE2` and `0xE4`: the bridge below is paced by both, in bytes, and has no packet-window
  fallback. Without all three, and on v1, nothing changes: a CONNECT to an address inside the
  prefix is an ordinary CONNECT to a private address, refused `0x48` by the egress policy.
- Every rule below holds only on a session where the extension took effect.

### The `VLAN` packet

`type 0xE6, stream_id, op(u8), body`. Every op goes on stream 0 except `ACCEPT`, which goes on the
stream it opens. Over WebTransport, stream 0's ops go on lane 0, an `ACCEPT` goes on lane 0 too, and
the stream it opens stays on lane 0. A `VLAN` packet is never taken from a WebTransport datagram.

Integers are little-endian, addresses (`vip`, `src_vip`, `dst_vip`) 4 bytes in network byte order.
Strings are UTF-8 with a length in front, no NUL and no byte under `0x20`. A body shorter than its
fields, a string that breaks these rules, a value out of range or an op the client may not send is
answered `REFUSED` (reason `0x41`) and changes nothing. Bytes past an op's fields are reserved and
ignored. `proto` is the Wisp stream type: `0x01` TCP, `0x02` UDP (UDP only with
`HW_VLAN_FLAG_UDP`). A `player_id` is 8 bytes (below).

Client to server:

| op | name | body |
| --- | --- | --- |
| `0x01` | `JOIN` | `room_len(u8) room name_len(u8) name client_key(16)` |
| `0x02` | `LEAVE` | empty |
| `0x03` | `LISTEN` | `proto(u8) port(u16)` |
| `0x04` | `UNLISTEN` | `proto(u8) port(u16)` |
| `0x05` | `ANNOUNCE` | `service_id(u16) proto(u8) port(u16) name_len(u8) name txt_len(u16) txt` |
| `0x06` | `WITHDRAW` | `service_id(u16)` |
| `0x07` | `RENAME` | `name_len(u8) name` |
| `0x08` | `ROOM_SET` | `flags(u8)` (owner only) |
| `0x09` | `ALLOW` | `player_id(8)` (owner only) |
| `0x0A` | `DISALLOW` | `player_id(8)` (owner only) |
| `0x0B` | `BAN` | `player_id(8)` (owner only) |
| `0x0C` | `UNBAN` | `player_id(8)` (owner only) |
| `0x0D` | `KICK` | `member_id(u32)` (owner only) |
| `0x0E` | `CLOSE_ROOM` | empty (owner only) |

Server to client:

| op | name | stream | body |
| --- | --- | --- | --- |
| `0x81` | `ASSIGN` | 0 | `vip(4) member_id(u32) player_id(8) members_max(u16)` |
| `0x82` | `REFUSED` | 0 | `op(u8) reason(u8)` |
| `0x83` | `PEER` | 0 | `event(u8) member_id(u32) vip(4) player_id(8) name_len(u8) name` |
| `0x84` | `SERVICE` | 0 | `event(u8) member_id(u32) service_id(u16) proto(u8) port(u16) name_len(u8) name txt_len(u16) txt` |
| `0x85` | `ACCEPT` | the new stream | `proto(u8) src_vip(4) src_port(u16) dst_vip(4) dst_port(u16)` |
| `0x86` | `SYNCED` | 0 | empty |
| `0x87` | `ROOM` | 0 | `flags(u8) owner_member_id(u32)` |
| `0x88` | `LEFT` | 0 | `reason(u8)` |

### Identity

- **`client_key`** is 16 random bytes a client makes once and keeps (a browser: in local storage),
  and sends in every `JOIN`. It is a secret: whoever presents it is that player. 16 zero bytes
  means anonymous.
- **`player_id`** is what others see of it: the first 8 bytes of BLAKE2b, keyed with
  `vlan-id-secret`, over `client_key`. With the secret set it is the same on every server start,
  so a host's whitelist can be kept by the client and set again. Unset, the secret is random per
  start. An anonymous member's `player_id` is 8 zero bytes; it cannot own a room or be named on a
  list.
- A member never sees another's real address or `client_key`, only vIPs, names and `player_id`s.

### Rooms

- **`JOIN`** puts the connection in a room. `room_len = 0` is the lobby, which every server has:
  open to all, with no owner, no lists and its own member cap. Any other `room` (1 to 64 bytes)
  names a room, made by the first `JOIN` that names it. Rooms are open: whoever knows a room's
  name can join it, unless its owner turned on its whitelist or banned them. `name` is the
  member's display name, 1 to 32 bytes. The server keys its room table by a keyed hash of `room`
  and never logs it.
- **`ASSIGN`** answers a `JOIN` that was let in: the member's vIP, a `member_id` unique in the room
  for as long as the room lives, its `player_id` and the room's member cap. The server then sends
  `ROOM`, one `PEER` (event 1) for every other member, one `SERVICE` (event 1) for every service
  announced in the room, and `SYNCED`. From then on it pushes changes as they happen.
- **The vIP.** A member with a `client_key` gets the same vIP in a room every time it joins: the
  address a keyed hash of the room and its `client_key` picks (the next free one when another
  member holds it), reserved for that key for as long as the room lives. So a host that reconnects
  keeps the address its players saved, and with `vlan-id-secret` set it keeps it across server
  restarts too. An anonymous member gets any free address, given back when it leaves. A vIP is
  never the prefix's network or broadcast address.
- **The same key twice.** A `JOIN` with the `client_key` of a member already in the room takes its
  place: the older connection gets `LEFT` (reason `0x01`) and leaves as below, and the newer gets
  the same vIP. A dropped connection is often still a member when its client is back.
- **One room per connection.** A `JOIN` while in a room is refused `0x41`; `LEAVE` first. Leaving
  (`LEAVE`, `LEFT`, or the connection's end) closes every vLAN stream of the member, withdraws its
  services and listeners, and tells the others `PEER` event 0.
- **Lifetime.** A room lives while it has members, and for `vlan-room-idle-s` (1800 by default)
  after its last member left; then it is gone, reservations, lists and all. Rooms are in memory: a
  server restart ends them, and clients join again. The lobby never ends.
- **`RENAME`** changes the member's display name; every member gets `PEER` event 1 with it.
- **`REFUSED`** names the op it answers and why: `0x41` malformed or not allowed now (an owner op
  from a member that is not the owner, a `JOIN` while in a room, anything but `JOIN` outside one),
  `0x48` not let in (the whitelist, a ban, a draining server), `0x49` a limit (below). A refused
  `JOIN` leaves the connection outside any room.

### Owners, whitelists and bans

- The **owner** of a room is the `client_key` of the `JOIN` that made it; a room made by an
  anonymous member has none. Ownership stays with the key: an owner who leaves and joins again is
  the owner again. `ROOM` says the room's `flags` and the owner's `member_id` while the owner is a
  member (0 otherwise); a member owns the room when that is its own `member_id`. Every member gets
  `ROOM` again when either changes.
- **`ROOM_SET`** sets the flags: bit `0x01` is the whitelist. With it on, a `JOIN` whose
  `player_id` is not on the whitelist is refused `0x48` (the owner is always let in). Turning it
  on does not remove anyone already in the room; `KICK` does.
- **`ALLOW`** and **`DISALLOW`** add a `player_id` to the whitelist and take it off. **`BAN`** adds
  one to the ban list, which holds whatever the flags say, and removes any member with that
  `player_id` as `KICK` does; **`UNBAN`** takes it off. Lists hold at most `vlan-room-list`
  entries each.
- **`KICK`** removes a member: it gets `LEFT` (reason `0x48`) and leaves. In an open room it may join
  again; a ban keeps it out.
- **`CLOSE_ROOM`** ends the room at once: every member gets `LEFT` (reason `0x02`) and leaves, and
  the name is free for a new room.
- The lobby has no owner, so every owner op there is refused `0x41`.

### Listening and connecting

- **`LISTEN`** opens `proto`/`port` (1 to 65535) on the member's vIP; a second `LISTEN` for the same
  pair is refused `0x41`. `UNLISTEN` closes it; streams already accepted stay open.
- **Connecting.** A member opens a stream to another with a plain `CONNECT`: stream type `0x01` or
  `0x02`, the port, and as hostname a dotted quad inside the prefix. The server routes it before
  the host and port filters, the egress policy, `allow-direct-ip` and every per-destination
  limit, none of which apply: nothing is dialled. The per-source connect rate, the connection's
  stream cap and the vLAN limits apply.
  - To a vIP no member holds: CLOSE `0x42`.
  - TCP to a member with no TCP listener on the port: CLOSE `0x44`. UDP to a member with no UDP
    listener on the port: CLOSE `0x42`, as a real port that answers ICMP unreachable is.
  - Otherwise the server picks a source port (49152 to 65535, unique for that source vIP), opens
    a stream to the listener with `ACCEPT`, and, if the connector named `0x05`, confirms a TCP
    stream with `CONTINUE` once the `ACCEPT` is queued.
  - To the prefix's broadcast address, `255.255.255.255` or an address in `224.0.0.0/4`: UDP only
    (TCP is closed `0x41`), see "Broadcast and multicast".
  A CONNECT inside the prefix from a connection that has not joined a room is closed `0x48`, as any
  private address is. A member may connect to its own vIP.
- **Server-opened streams.** `ACCEPT` carries the new stream's id in the packet's stream field. The
  server takes these ids from `0x80000001` up; a client on a session with `0xE6` must not open a
  stream with the top bit set (CONNECT closed `0x41`). From the `ACCEPT` on, the stream is an
  ordinary one on both sides: DATA, CREDIT (`0xE2`), UPLOAD_CREDIT (`0xE4`) and CLOSE, exactly as
  for a stream the client opened, with the initial windows of the session. It counts against the
  listener's stream limit (`0xE3`) as one it opened would: a CONNECT that would take the listener
  past it, or past `vlan-accepts-per-listener`, is closed `0x49` and opens nothing. The listener
  refuses a connection by sending CLOSE for it.

### The bridge

The relay joins the two legs, the connector's stream and the listener's, byte for byte (TCP) or
datagram for datagram (UDP).

- **TCP.** DATA from one leg goes out as DATA on the other, re-framed as the receiving connection's
  frame size needs. The relay sends a leg no more than that leg's client allowed with `CREDIT`
  (`0xE2`), and grants the sending leg `UPLOAD_CREDIT` (`0xE4`) for what it has passed on plus a
  budget, by the rules of `0xE4` with the other leg's send queue in place of the remote's socket.
  So the relay holds at most a budget and one packet per direction per bridge, and a member that
  stops reading slows the one sending to it; it never fills the relay.
- **UDP.** Each DATA is one datagram and goes out as one DATA, never split or joined. UDP has no
  credit: a datagram that would put the receiving connection over `ws-write-high-water` is dropped
  and counted, as a full socket buffer drops one.
- **Closing.** A CLOSE from one leg is a CLOSE on the other: reason `0x02` stays `0x02`, any other
  becomes `0x03`. A leg whose member leaves the room, or whose connection ends, closes the other
  leg `0x03`. The server's own reasons (`0x49` past a limit) close both legs.

### Broadcast and multicast

A UDP stream to a broadcast or multicast address (above) is a sender to every other member with a
UDP listener on that port, in the room:

- **Fan-out.** Each datagram on it goes to each such member, on one stream per receiving member
  that the server opens with `ACCEPT` (`src_vip` and `src_port` the sender's, `dst_vip` the
  broadcast or multicast address, `dst_port` the port) when the first datagram for it goes out, and
  reuses after. A receiver that is at its stream limit is skipped. There is no group membership: a
  UDP listener receives broadcast and multicast to its port whatever the group.
- **Answers.** A receiver answers on the stream it was given, as on any accepted stream. The relay
  hands each answer to the sender's broadcast stream as one DATA whose payload is
  `src_vip(4) src_port(u16) datagram`, since that stream has many peers. This is the one place a
  DATA payload carries an address: everything the server sends on a stream opened to a broadcast
  or multicast address has it, and nothing else does. (RakNet discovery needs it: a Bedrock client
  learns a server's address from where the pong came from.)
- **Limits.** One broadcast datagram can be many copies, so a member may send at most
  `vlan-broadcasts-per-second` (20) broadcast or multicast datagrams a second, of at most 1472
  bytes; more are dropped and counted. Closing the broadcast stream closes the streams it opened
  `0x02`.

### Members and services

- **`ANNOUNCE`** adds or replaces the member's service `service_id`: `proto` and `port` (the member
  need not listen there yet), a `name` of 1 to 64 bytes and `txt` of up to 1024 bytes in the form
  of DNS-SD TXT data: entries of `len(u8) key=value`. The relay does not read `txt`; a game puts
  its own fields there (version, player count, a hash of the host's skin). Large things such as a
  skin image do not go in `txt`: a peer fetches them over a vLAN stream from the member. Every
  member, the announcer included, gets `SERVICE` event 1. `WITHDRAW` removes one, and every member
  gets `SERVICE` event 0 (the other fields then those it had).
- **`PEER`** event 1 says a member joined or was renamed, event 0 that it left (the other fields are
  then those it had).
- **`LEFT`** says the server took this connection out of its room: `0x01` the same `client_key`
  joined from another connection, `0x02` the room was closed, `0x48` kicked or banned. The
  connection is then outside any room and may `JOIN` again.

### Limits

Each is per member, per room or per client address, as AGENTS.md requires for anything one client
could fill. Going past one refuses the op or the stream `0x49`, which is not a violation and not a
reputation event. Malformed packets are refused `0x41` and count against
`ws-close-after-violations`.

| Key | Default | What |
| --- | --- | --- |
| `vlan-room-members` | 64 | members of one room |
| `vlan-lobby-members` | 1024 | members of the lobby |
| `vlan-max-rooms` | 4096 | rooms on the server, empty ones waiting out their idle time included |
| `vlan-joins-per-ip-per-minute` | 30 | `JOIN`s per client address |
| `vlan-listeners` | 16 | listeners per member |
| `vlan-services` | 8 | services per member |
| `vlan-announces-per-minute` | 60 | `ANNOUNCE`, `WITHDRAW`, `RENAME` and owner ops per member |
| `vlan-accepts-per-listener` | 256 | open streams one member has been given by `ACCEPT` |
| `vlan-broadcasts-per-second` | 20 | broadcast and multicast datagrams per member |
| `vlan-room-list` | 256 | entries on a room's whitelist, and on its ban list |
| `vlan-room-idle-s` | 1800 | how long an empty room lives |
| `vlan-id-secret` | random per start | the key of `player_id` and of vIP choice, 16 or more characters |

The server-wide queue budget, `conn-queue-max` and every other connection limit apply to vLAN
streams as to any other. Logs never hold a room name or a `client_key`, and a display name only
with its control bytes escaped (`hw_log`), at debug level.

## `0xE7` multi-host dev env pool

Double-opt-in v2 extension pooling compute across `host-bench` (28T), `laptop` (12T), and `frvr` (4T) while keeping canonical env state and operations on holyWisp.

- **Negotiation.** Server offers `version(u8)=1 flags(u8) caps(u32 LE)` (`CAP_NATIVE_OVERLAY=1`, `CAP_CAS_SHA256=2`, `CAP_ACTION_CACHE=4`, `CAP_GIT_DELTA=8`). Client replies `version(u8)=1 flags(u8) node_id_len(u8) node_id`.
- **Stream type `0x05` (`HW_STREAM_ENV`).** TLV frames carried inside `DATA` with 1-byte opcodes: `0x00 AUTH` (HMAC-SHA256 nonce challenge required before any `HEARTBEAT` or `LEASE`), `0x01 HEARTBEAT` (250 ms telemetry: `nproc`, `load1`, `psi_cpu_avg10`, `psi_mem_avg10`, `mem_avail_mib`, `disk_free_gib`, `temp_mc`, `on_ac`, cached `toolchain_hash[32]`), `0x02 LEASE` (`(node_id, slot, epoch)` where `epoch = (boot_gen << 32) | seq`), `0x03 EXEC`, `0x04 HAVE_COMMIT`, `0x10 CAS_HAVE`, `0x11 CAS_PUT`, and `0x12 OUTPUT` (split stdout/stderr streaming).
- **Isolation.** Control (`0x00..0x04`) rides a dedicated WebTransport lane or separate WebSocket socket so bulk `CAS_PUT` / `OUTPUT` floods cannot trigger `conn-queue-max` backpressure on heartbeats. Workers may optionally pull bulk CAS blobs peer-to-peer over `0xE6` virtual LAN.
- **Safety.** Unauthenticated `0xE7` frames and stale epochs (`epoch < active_epoch` or `epoch >> 32 < boot_gen`) are rejected. Missed heartbeats mark a node `SUSPECT` after 750 ms and `DEAD` after 2000 ms. Compile/test jobs shed when `temp_mc >= 85000`, `mem_avail_mib < 2048`, or `on_ac == 0` (unknown `temp_mc = -1` does not shed).

### Server notes

Rooms live in a process-wide table that `JOIN`, `LEAVE`, the owner ops and the pushes lock; DATA
never takes that lock. Each leg of a bridge belongs to its connection's worker, and the two talk
only by messages posted to each other's loop (`hw_loop_post`, which keeps their order): DATA, the
bytes delivered (from which the sender's upload credit is granted), CLOSE. That holds whether the
two legs are on one worker or two, so a member never moves: a WebTransport session cannot (its
connection IDs steer its datagrams), and a member's WebSocket is not re-homed either. Bytes a
member sent that the other side has not delivered count against its `conn-queue-max`, so a member
whose peer does not read is paused, not buffered without end. `src/server/vlan.c` is the server's
side and `tests/test_vlan.c` holds it on two workers.
