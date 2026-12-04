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
