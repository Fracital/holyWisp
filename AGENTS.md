# AGENTS.md: holyWisp

Guidance for AI coding agents working in this repository. Read this fully before making changes.
When a section conflicts with a habit, follow the section. `STYLE.md` is the companion document
for how the C is written; this one is about how the repository is worked on.

## What this project is

holyWisp is a [Wisp](https://github.com/MercuryWorkshop/wisp-protocol) server written in C11 with
no dependencies beyond libc and pthreads. It accepts WebSocket connections, speaks Wisp v1 and v2,
and relays TCP and UDP streams to the hosts its clients ask for. It is built for throughput: one
epoll loop per worker thread, `SO_REUSEPORT` listeners so every worker accepts (and each new
connection then goes to the worker with the fewest), at most
one copy per direction on the data path (none toward the client for a bulk TCP stream, which goes
remote socket to its own pipe to client socket with `splice`), and flow control that is tied to whether the
remote is actually draining.

It ships three things from one tree:

- `holywisp`, the server binary (`src/server/`, public API in `include/holywisp/server.h`).
- `libholywisp-client` and `holywisp-client`, a blocking C client library and a netcat-style CLI
  with an echo benchmark (`src/client/`, API in `include/holywisp/client.h`).
- The test suite (`tests/`): unit tests for every codec and container, and an end-to-end suite
  that starts the real server on an ephemeral port and drives it with the real client.
- `holywisp` on npm (`node/`): a TypeScript wrapper that runs the server binary as a child process
  and routes a Node HTTP server's WebSocket upgrades to it, shaped like wispurr's wrapper so a
  user of that one changes an import. No runtime dependencies; TypeScript is its only build tool.
  It carries a binary for Linux, macOS and Windows, starts a server that died again, and the server
  stops when the process that started it is gone (`stop-on-stdin-eof`).

Reference material that shaped the design. These are sibling checkouts, read-only, never vendored:

- `~/src/wispurr` (Go): the behavioural reference. Packet layout, close reasons, the v2 INFO
  exchange, "CONTINUE every N packets" flow control and the egress policy mirror it so clients
  built against it (`@mercuryworkshop/wisp-js`, scramjet, epoxy) work unchanged.
- `~/src/KrunkNative` (C): `services/common/src/loop.c` is the model for `src/common/loop.c`
  (fd table with generation counters, timer heap, eventfd wakeup) and its Makefile-drives-CMake
  layout is the model for ours.
- `~/src/Fracital` (TypeScript): `.github/workflows/format.yml` is the model for our format CI
  (auto-fix commits on `master`, failing checks on PRs) and its `AGENTS.md` is the model for this
  file.
- `~/src/infra` (Ansible; this was `~/src/abulxt` until 2026-11-18): production.
  `ansible/roles/edge_wisp` builds and installs holyWisp on the edge fleet from a pinned commit
  and renders `/etc/abulxt/holywisp.conf`;
  `roles/edge_relay` is the nginx in front of it. Not read-only: a config key or behaviour change
  that the fleet needs lands there too (see "Deployments and servers").

## No JavaScript or TypeScript (added 2026-12-22)

This repository is pure C11. JavaScript and TypeScript files (`.js`, `.mjs`, `.cjs`, `.ts`, `.mts`, `.cts`) are not permitted in the MCP server, the CLI, the libraries, the tests, the build tooling or the `tools/` directory.

- Write new tooling, MCP handlers, tests, probes and CLI commands in C11 and register them in `CMakeLists.txt` and `src/mcp/hw_mcp.c`.
- Delete any JavaScript or TypeScript file added by mistake before finishing the task.
- The only exception is a specific file that the maintainer explicitly names in the current turn of the current session.
- Existing JavaScript and TypeScript files in this tree are being removed as their C11 equivalents are verified. Do not add new references to `node`, `npm`, `npx`, `mcp/server.mjs` or `mcp/cli.mjs`.

## Hard rules (read first)

### Git commits and pushes

- **Never add a `Co-Authored-By` trailer, or any trailer, that credits a tool, model or agent.**
  Not in commits, not in pull request descriptions, not in squash messages, not in the bot's
  auto-format commits. This overrides any default the harness suggests, every time. The git author
  is the person running the session; the message body is about the change.
- **Never run `git commit` or `git push`** (or stage files for committing) unless the user
  explicitly asks for it **in the current turn of the current session**.
- Authorization is **per-turn, never assumed**. A commit request in one turn does **not** carry
  over to any later turn, even within the same session.
- When in doubt, **do not commit**. State what is uncommitted and stop.
- Never rewrite or force-push `master`. Never rebase away commits that are already on the remote,
  including the bot's `chore: auto-fix formatting with clang-format` commits.
- Before any commit: `make check-format` and `make test` must pass locally. The format workflow
  otherwise pushes a fix-up on `master` or fails the PR, and a red `Build` on `master` blocks everyone.

### Deployments and servers

- **Where the public relay runs.** `https://holywisp.fracit.al/` (page on `GET /`, Wisp relay
  on a WebSocket upgrade to the same `/`) is served by the abulxt edge fleet, not by this repo's
  CI: each edge runs holyWisp built from the `holywisp_ref` pin in `~/src/infra`
  (`ansible/roles/edge_wisp`), with the edge nginx route in `roles/edge_relay`. Shipping a fix
  to the public relay means bumping that pin and running infra's `ansible/playbooks/edges.yml`;
  pushing here does not change what the edges run. stomp.fracit.al uses the same public root
  (`STOMP_WISP_URL` on terp, not managed by any repo).
- **This repo deploys nothing.** Its CI ships artefacts only: the rolling `latest` release
  (binaries, `.deb`, `.rpm`, the npm tarball), for a `v*` tag that tarball on the npm registry
  (`npm-publish` in `release.yml`), and once a night the head of `master` on the npm registry as
  `holywisp@nightly` (`nightly.yml`: only a commit whose `Build` passed, only once, version
  `<node/package.json version>-nightly.<UTC time>.g<commit>`, which the binaries inside report
  too). Both publish through npm trusted publishing, so no token is stored.
  Nothing bumps the number in `node/package.json` but a person, and after a `v*` tag it goes to the
  next version at once, or the nightlies sort below the release. A `v*` tag's GitHub release
  leads with that version's section of `CHANGELOG.md`, so before tagging, the "Unreleased"
  heading becomes `## <version> (<date>)` in the commit the tag names. There is no server this repo
  pushes to; a host that should run a new build is updated by whoever operates it (the edges:
  infra's ansible pin).
- Do not start, stop or reconfigure a `holywisp` process on a machine that is not the one you are
  developing on. Running `make run` locally against loopback is development; touching a host that
  serves users is deployment.
- Never point a test or a benchmark at a server you do not own. The e2e tests bind their own
  echo services on loopback for exactly this reason.

### Dependencies and the build

- **Dependencies.** The core Wisp relay, C client and sans-IO WebTransport stack (`src/common/`,
  `src/quic/`, `src/client/`) have no third-party dependencies beyond libc and pthreads (no
  vendored libraries, no `FetchContent`, no `pkg-config` lookups). SHA-1 and Base64 exist in-tree
  for the WebSocket handshake; TLS 1.3, QUIC and HTTP/3 exist in-tree for the WebTransport
  listener (docs/webtransport.md). The edge web server adds three optional integrations: OpenSSL
  (`HW_HAVE_OPENSSL`) for TCP TLS 1.2/1.3 and ACME HTTP-01, runtime `dlopen` of libcurl (0xE5
  transparent HTTP/S) and libsqlite3 (the `vault` app), and out-of-tree plugins (`plugins/hw-v8`,
  `libstomp_edge.so`). A build without them still compiles and runs the relay, plain HTTP and
  static sites. If a new feature seems to need a hard library dependency, discuss it first.
- Linux is the platform, by design: epoll, `accept4`, `eventfd`, `SO_REUSEPORT`, `splice`. macOS
  and Windows are ports for development machines (they are what lets the npm package run on a Mac
  or a PC), not production targets and not tuned: both copy where Linux splices and have their
  workers share one listener, and Windows has neither Twisp nor hashed passwords (the server
  refuses a config that asks for either). A platform is two files: a loop backend behind
  `src/common/loop_backend.h` (`loop_epoll.c`, `loop_kqueue.c`, `loop_select.c`) and a half of
  `include/holywisp/sys.h` (`sys_linux.c`, `sys_darwin.c`, `sys_win32.c`), chosen in
  `CMakeLists.txt`. Linux's crypt(3) is in `sys_linux_crypt.c`, linked into the server's library
  alone with libcrypt, so that `holywisp-client` does not need libcrypt to start; a platform call
  that needs a library only the server uses goes there too (`HW_PLATFORM_SERVER_*`). Windows
  alone has a third part, because it lacks the POSIX socket calls
  themselves: `src/compat/win32/` supplies them over Winsock under their POSIX names (headers in
  `include/`, all of the code in `posix.c`), so no other file knows it is not on POSIX. The one
  platform `#if` in the tree is the pair of `send` flags in `sys.h` (the architecture `#if`s are
  `__x86_64__` around the AVX2 unmask in `ws.c` and around the AVX2 ChaCha20 and Poly1305 and
  the AES-NI and VAES AES-128-GCM kernels in `aead.c`, which are about the CPU, not the OS; see "The
  unmask"). Do not add another, do not
  write `_WIN32` or a Winsock call outside the three Windows files, and do not call a
  kernel-specific function (`accept4`, `splice`, `pipe2`, `crypt_r`, `forkpty`, `MSG_NOSIGNAL`,
  ...) outside the platform files: add it to `sys.h`, implement it three times, and test the
  promise, not the mechanism, in `tests/test_sys.c`. What is plain POSIX but missing on Windows (a
  libc call, a socket option) goes into the compat directory as what POSIX says it is, never into
  an `#if`. `long` is 32 bits there: anything that can pass 2^31 is a `size_t`, a `uint64_t` or a
  `long long`. Never make the Linux path slower to make another one simpler.
- `-Werror` stays on. Do not weaken a warning flag in `CMakeLists.txt`, disable a sanitizer in the
  Debug preset, or add `// NOLINT` without a comment that says why the checker is wrong there.
- Clang and GCC both build the tree in CI. Code that only one of them accepts is not done.

## Protocol surface (do not regress)

Clients in the wild are not ours. Anything below that changes is a compatibility break even if
every test still passes, so each item has a test and a change to it needs a reason in the commit.

- **Wire format.** 1 byte type, 4 bytes little-endian stream id, payload. CONNECT is
  `type(u8) port(u16 LE) hostname`; CONTINUE is `buffer_remaining(u32 LE)`; CLOSE is `reason(u8)`;
  INFO is `major(u8) minor(u8)` then `id(u8) len(u32 LE) meta` extensions. Codec in
  `src/common/wisp.c`, pinned by `tests/test_wisp.c`.
- **v1 opening.** Right after the 101 the server sends `CONTINUE(stream 0, buffer_remaining)`.
  Nothing else precedes it.
- **v2 negotiation.** Only when the client offered *any* `Sec-WebSocket-Protocol` token *and*
  `enable-v2` is on. The spec names no subprotocol; wispurr treats a non-empty header as the v2
  opt-in and epoxy (scramjet, STomp) sends a random UUID, so the rule is presence, not the string
  `wisp-v2`. The server echoes the offered token *verbatim* (a browser fails the handshake if the
  token it asked for does not come back), sends INFO first and, with no `password-user`
  configured, the stream-0 CONTINUE right behind it, so v2 opens in no more round trips than v1
  (stream credit needs v2; `test_v2_any_subprotocol`). With a password user the CONTINUE waits
  for the client's INFO, because a hashed password is checked on an auth thread and what the
  client sent meanwhile would be dropped (`test_v2_continue_waits_for_password`). Either way,
  until the client's INFO is handled the only packets honoured are INFO and CLOSE on stream 0.
  A client in the wild reads INFO, sends its own and then reads the CONTINUE, which is there by
  then. Major version mismatch closes with `0x04`. Over WebTransport the
  token rule is the same (`wt-available-protocols`, the first member echoed), with one opt-in
  exception: a list holding `wisp-v2-server-stream` is answered with it, and the server opens
  the Wisp stream and sends INFO and, without a required password, the CONTINUE at once (see
  "WebTransport").
- **Extensions advertised.** `0x01` UDP when `allow-udp`, `0x02` password (meta = required byte)
  when any `password-user` exists, `0x04` MOTD when set, `0xE1` lanes (meta = the count) on a
  WebTransport session with `webtransport-lanes` of 2 or more, `0xE2` stream credit (meta empty)
  with `stream-credit` (on by default), `0xE3` stream limit (meta = the connection's stream cap
  as admission left it, u32 LE, 0 for none) always, `0xE4` upload credit (meta = the initial
  window, u32 LE) with `upload-credit` (on by default), and `0x05` stream-confirm (meta empty) always.
  The private ones (`0xE_`) are specified in docs/extensions.md and held by `tests/ext_cases.h`. Stream-confirm
  is honoured when the client asks for it: a connected TCP stream gets `CONTINUE(id,
  s->remaining)`, what is left of its window, and a UDP stream gets nothing, as in wispurr (the
  spec confirms a connected TCP socket and names no value; `test_stream_confirm_offered`,
  `test_v2_handshake_and_confirm`). Unknown extension ids are skipped, never rejected.
- **Flow control.** The window is counted in DATA packets, not bytes, per TCP stream, reset to
  the advertised window each time it hits zero. That window is `buffer-remaining` capped so a full
  window of `max-message-size` packets fits in `stream-queue-max` (`server_ingress_window` in
  `src/server/server.c`): a client at full window speed into a stalled remote is slowed, never
  closed `0x49`. The CONTINUE for a spent window is *held* while bytes toward the remote are still
  queued (`continue_due` in `src/server/stream.c`), which is why the whole queue, not half of it,
  is the budget: it never holds more than one window. Across a connection, `conn-queue-max` bounds
  the sum of those queues; past it the client's reads pause (`conn_queue_add`) and resume at half
  the mark. Nothing is closed for staying inside its window. The value a *refill* CONTINUE carries
  is dynamic (`conn_window`): the connection's in-flight budget (`upload-window`, by default
  `ws-write-high-water`) shared by
  the streams that are uploading (spent a window in the last 2 to 4 s, or have their refill held
  behind a slow remote; `conn_upload_*`, O(1)) in packets of the size that stream sends, clamped
  to [4, the advertised maximum], so one stream gets the whole window, ten uploading streams do
  not make the server buffer ten windows, and idle keep-alive streams beside an upload take none
  of it. The stream-0 CONTINUE always carries the maximum. Stream-confirm carries what is left of
  the stream's window (`s->remaining`): the maximum, less the DATA packets that arrived while the
  dial was under way, which this server counts as it queues them. wispurr sends its own
  `bufferRemaining`, which is the maximum only because it does not count those packets; sending
  the maximum here would let a client that sent during the dial run that many packets past the
  window the queue is sized for. Even that value can be overtaken: a client *sets* its credit to
  a CONTINUE (wisp-js, epoxy and `client.c` all do), so the packets it sent after the dial's and
  before it read the confirm are spent twice on its side and once here, and it may send up to the
  confirm's value past the window. A refill that goes out while those are in flight passes them
  on to the next window, but no CONTINUE can find more in flight than the one before it did. So a
  confirmed stream's queue has room for that many more packets of `max-message-size` before
  `0x49`, for the stream's life (`s->out_slack`, set in `stream_connected`): at most one window,
  so at most twice `stream-queue-max`, and `conn-queue-max` still pauses the client across the
  connection (`test_confirm_window_in_flight` in `test_flow`). Pausing the client's reads at the
  limit instead would have held every stream on the connection behind one, and room that lasted
  only until the first refill would still close a stream whose first refill went out at once.
  UDP streams are never counted. A session where both INFOs named upload credit (`0xE4`, docs/extensions.md)
  counts its TCP and Twisp streams' uploads in bytes instead (`up_recv`, `up_limit`), with no
  refill CONTINUE: the server grants what has reached the remote's socket plus a budget
  (`stream_upload_grant`, `conn_upload_budget`), so the queue never holds more than a budget and
  one packet, which the initial window leaves room for in `stream-queue-max`
  (`server_upload_credit_window`; `upload_credit_stalled_remote` in `tests/ext_cases.h`). Toward the
  client, one remote read is split into as many DATA packets as it takes (`conn_send_data`), each
  within the negotiated size and within the worker's frame cap (`frame_payload_max` in `conn.c`:
  128 KiB of payload, `HW_FRAME_MAX`, or 384 KiB, `HW_FRAME_BUSY_MAX`, while the worker's thread is
  nearly saturated; see "Measured and rejected") whatever that size allows: a client holds a whole
  message before it can use any of it, and megabyte frames cost the client and the echo behind it
  20 to 40% more per byte while saving the server nothing (`test_egress_frames_capped`).
  WebTransport always gets 128 KiB.
- **Stream credit** (`0xE2`, `stream-credit`): flow control toward the client, per stream, in
  bytes, the receive window a native socket has. On when the server's v2 INFO offered `0xE2` and
  the client's INFO names it with `initial_window(u32 LE)` (a meta under 4 bytes is no window, a
  window under 16384 is 16384), over WebSocket and WebTransport alike; v1 never has it. Each TCP
  and Twisp stream opened in the session counts the DATA payload bytes it puts in the queue toward
  the client (`credit_sent`) against a limit that starts at the window (`credit_limit`; UDP is
  never counted, `UINT64_MAX`). CREDIT is `type 0xE2, stream, limit(u64 LE)`, the total the stream
  may have sent from its start, and only ever raises the limit (`handle_credit`): one that is
  lower or repeated, before the handshake, on stream 0, for a stream not open or UDP, on a session
  without credit or under 8 bytes is ignored, and one in a WebTransport datagram is dropped
  (`conn_wt_packet`, `wt_dropped`). A stream reads its remote only while nothing holds it, its own
  spent credit included (`conn_stream_paused`, and `stream_resume` refuses a held stream, so every
  resume path keeps the hold), and every read asks for no more than the credit left
  (`stream_credit_cap`: the copy path, the splice fill, a PTY, a proxy's leftover), so the server
  never sends past a limit and a held stream costs its neighbours on the connection or the lane
  nothing. A splice that took all the credit left is not a bulk miss. The server learns of a
  remote's end only by reading, so a held stream's CLOSE `0x02` waits for the grant that lets it
  read, even with the remote done and `sent == limit` exactly. A held stream whose socket reports
  an error is closed `0x03` at once, since no grant may ever come (what the kernel held is lost,
  as a reset loses it natively); a hang-up alone is detached as for a paused stream. Only epoll
  reports an error to a socket that is not read (`loop_backend.h`): on kqueue and select the held
  stream finds the reset with the grant that lets it read, and closes `0x03` then. On macOS the
  kernel hands over what it held before the reset first, so a grant smaller than that is spent
  on it; the read event carries the reset (`EV_EOF` with the error), so a stream that read holds
  again closes `0x03` right after it (`stream_io_cb`, `test_remote_resets_while_held`). A CLOSE is
  never held and a held stream is never timed out. A CREDIT does not flush the ingress batch: it
  opens and closes nothing and only arms a read. Without both INFOs naming it nothing changes.
  `tests/credit_cases.h` (run by `test_e2e` and `test_e2e_wt`), `test_credit_not_by_datagram` and
  `test_remote_resets_while_held` hold it.
- **Close reasons** are the spec's: `0x02` remote EOF, `0x03` network error, `0x41` invalid
  CONNECT, `0x42` unresolvable/unreachable, `0x43` connect timeout, `0x44` refused, `0x47` an open
  stream's remote timed out (`open_errno`: ETIMEDOUT after the stream opened, from unanswered
  retransmissions or keepalive probes; `test_remote_timeout_after_open`), `0x48` blocked by egress
  policy, `0x49` throttled. A UDP stream whose remote port is closed gets `0x42` as soon
  as the socket reports the port unreachable, whichever of a send or a read collects it: a client
  sends a QUIC Initial two datagrams at a time, and the second send takes the error the first one
  drew (`test_udp_port_unreachable`). A client's CLOSE for a stream gets no CLOSE back. A CONNECT
  on stream 0 gets no reply at all (a CLOSE on stream 0 would end the whole connection). A CONNECT
  for an id that is already open closes that stream with `0x41` and opens nothing: the id is the
  only name the two ends share for it, and two streams under one name is two ends that disagree.
- **Closing toward the remote.** A stream's socket is closed in the ordinary way (FIN) except in
  one case, where it is reset: the stream ended from the *client's* side (its CLOSE, or the end
  of its connection), the stream is TCP and not through an upstream proxy, the remote has sent something since
  the client last did (`s->heard`), nothing is queued toward the remote, and the kernel reports
  every written byte acknowledged (`stream_may_reset` in `src/server/stream.c`,
  `hw_sys_close_reset`). A reset leaves no connection in TIME_WAIT and frees the local port at
  once, which on the churn row is 15% more streams per second; an ordinary close of a stream the
  client aborted mid-download was already a reset, because Linux resets on close with unread
  data. Every condition is there so that a reset can never cost the remote bytes the client sent:
  do not widen it (a stream the remote ended, or one the server closes for its own reasons, is
  never reset), and where the kernel cannot tell what is acknowledged (macOS, Windows) it is a
  plain close. `test_close_toward_remote` and `test_close_reset` hold both halves.
- **WebSocket strictness.** Client frames must be masked; unmasked, reserved bits, text frames and
  oversize messages close the socket with the RFC 6455 codes `1002` / `1003` / `1009`. Pings get
  pongs; a CLOSE is echoed. Server frames are never masked.
- **Plain HTTP on the same port.** `GET /health` is `{"status":"ok"}`, `GET /stats` is the
  counters, any other non-upgrade request gets `non-ws-response` (or 426 when it is empty), and a
  malformed head gets 400. Malformed is everything that would make the header table differ from
  what was sent (`hw_http_parse_request` in `ws.c`): too many headers, a name that is not a token,
  a continuation line, a NUL or bare CR in a value. An upgrade refused by
  `connections-limit-per-ip` or by `max-concurrent-connections-per-ip` is 429 with
  `Retry-After: <connection-window-s>`; one whose `Origin` is not on a non-empty `allow-origin`
  list is 403 (a request with no `Origin` is never refused for it: that header is a browser's);
  one from a trusted proxy whose forwarding header was too long to keep whole is 400. All with
  `Connection: close`, and once a reply is queued the connection is not read from again
  (`CONN_HTTP_REPLY` in `conn_reads_stopped`). With `serve-webclient`, `GET /` is the
  embedded client; `webclient-wisp-url` is spliced into it as `window.HOLYWISP_CONFIG.wisp`
  (validated: `ws(s)://`, nothing that can escape a script string) for when the relay is not
  the origin that served the page.

## Egress policy (do not regress)

A Wisp server is an open relay by nature. The policy in `src/server/egress.c` plus
`hw_addr_classify()` in `src/common/net.c` is what keeps it from being a door into the network it
runs on. The defaults deny everything that is not public unicast and every change here needs a
`tests/test_net.c` case.

- Loopback, RFC 1918, CGNAT (`100.64/10`), link-local, unspecified, multicast, broadcast and
  reserved ranges are denied unless the matching `allow-*` is on. There is no `allow-*` for
  multicast, unspecified or reserved: those are never valid stream targets.
- IPv4 wrapped in IPv6 (`::ffff:a.b.c.d`, NAT64 `64:ff9b::/96`, 6to4 `2002::/16`, the deprecated
  `::a.b.c.d`) is classified as the IPv4 it wraps. Never add a path that looks at the IPv6 bytes
  alone.
- The check runs on the *resolved* addresses, after DNS, address by address. A hostname that
  resolves to one public and one private address connects to the public one only. A literal IP in
  CONNECT additionally needs `allow-direct-ip`. With an upstream `proxy`, the check still runs
  here first, but the proxy is then handed the *hostname* (SOCKS5 ATYP 3, CONNECT `host:port`) so
  a classifying router can resolve it itself; only a literal IP is sent as an address. With
  `proxy-only-to`, only a TCP stream that resolved into that list takes the proxy at all
  (`stream_route_proxy`, decided per stream in `begin_dial`); the egress check before it is the
  same either way, with one exception: a *resolved* address on that list is the router gate's
  answer, not a destination, so it is not held to the address classes (`resolve_cb`). The stream
  goes to the proxy by name and the proxy checks what it resolves. On divide that address is the
  relay's private one, and checking it refused every name the gate routes (`0x48`). The same
  address as a literal, UDP to it and every unlisted address are checked as before
  (`test_proxy_only_to`). Never widen it to a stream that could be dialled here.
- Hostnames are passed to the resolver as given, but a NUL inside the host, an empty host, a port
  of 0 or a host over 255 bytes is `0x41` before anything is looked up. So is a host with a byte
  outside `[A-Za-z0-9._:\[\]-]` and `_` (`host_chars_ok` in `conn.c`), and a name whose last
  label is a number (`0x7f.1`, `2130706433`, `1.2.3`): a resolver's `inet_aton` turns those into
  an address without asking the DNS, so only the canonical dotted quad is an IPv4 literal
  (`hw_addr_parse` in `net.c`) and nothing else numeric reaches a resolver. That function does not
  take `inet_pton`'s word for it: macOS's accepts `0177.0.0.1` and `fe80::1%eth0`, glibc's
  neither, so an IPv4 literal must be what `inet_ntop` writes back and an IPv6 one holds only hex
  digits, colons and dots. Never trust a libc parser to be as strict as Linux's.
- IPv6 is public only inside `2000::/3`. The translation and tunnel forms that wrap a *public*
  IPv4 address (NAT64, 6to4, IPv4-compatible, IPv4-translated, an ISATAP interface id) are
  reserved, not public: this host has no business being someone's translator. Only IPv4-mapped
  is classified as exactly the IPv4 it wraps.
- The host filters compare a host whole or not at all (`hw_hostlist_allows`,
  `hw_hostlist_blocks`): a host too long to compare is not on an allow list and is on a non-empty
  block list. Never match the part that fits.
- The upstream proxy resolves the hostname again, so this check and that dial can see different
  addresses (DNS rebinding). The server cannot close that gap alone; a proxy that reaches private
  networks has to check what *it* resolved. abulxt's `edge-router.py` does (it resolves once,
  refuses anything not public, and dials or forwards the address it checked).

## UDP socket buffering and batching (do not regress)

UDP streams request `udp-recv-buffer` (1 MiB) of socket receive space to absorb bursts that would
otherwise drop datagrams before the server reads them. The request is limited by
`udp-recv-buffer-per-conn` (8 MiB), `udp-recv-buffer-total` (64 MiB) and
`udp-recv-buffer-per-ip` (8 MiB); a stream past any limit keeps the kernel's default buffer.
The global and per-IP budgets reserve at stream creation and release on close, not on the
packet path. Linux can charge about twice the requested size. Incoming UDP datagrams are read
in batches and outgoing ones use `hw_sys_send_batch` with `alone=1`: they remain separate
datagrams so a socket where UDP segmentation fails cannot disable GSO for WebTransport.
An oversized UDP datagram is dropped alone, with its queue accounting released; a refused UDP
port still closes its stream `0x42`. The UDP burst and budget cases in `test_e2e` hold these
rules. The Node wrapper exposes the same four receive-buffer configuration keys.

## UDP and TCP on WARP (do not regress)

On the abulxt edges, TCP streams leave through the edge router (a SOCKS5 `proxy`), which sends
each one out through one of several kernel WARP tunnels, chosen by rendezvous hashing of the
stream's site. UDP never goes through the router (`proxy-udp = direct`), so with
`udp-warp-marks` and `udp-warp-state` holyWisp marks each UDP socket (`SO_MARK`,
`hw_sys_set_mark`) for the tunnel the router would have chosen. Then a site's QUIC and WebRTC
leave from the same exit address as its TCP.

The router is one Python process, and every byte it relays costs it a core (about 0.5 GiB/s for
a whole box, measured 2026-11-13). So with `tcp-warp` and `proxy-only-to`, clean TCP does not go
through it either: the router's name gate answers the names it must handle itself (shady, adult)
with one address, `proxy-only-to` sends only streams that resolved there to the router (by name,
as before), and holyWisp dials the rest itself, marked by the same pick, spliced like any stream.

- **TCP is not UDP when the state is unusable.** A missing, stale or unreadable state, no tunnel
  for the family and a mark that will not take all follow `tcp-warp-fallback` (`refuse` by
  default, `0x42`, the router's REP_UNREACH), never "unmarked" by default: the router is what
  keeps the state fresh, and a dead router is also a dead name gate. A refused address goes on
  to the next one (another family may have its tunnels up, as the router's `dial()` does), and a
  stream that ends that way sent no SYN, so it is not a failed dial for the SYN signature.
- `tcp-warp` needs the `udp-warp` pair (its tunnels), and with a proxy it needs `proxy-only-to`.
- **`warp-bypass-host` comes first.** A listed name (the `hw_hostlist` patterns: `name` exactly,
  `*.name` its subdomains, never an IP literal) is unmarked before any state, capability or
  fallback is consulted, for UDP and for TCP dialled here. The router has its own copy of the
  list (`warp_bypass` in edge-router.json, from the same Ansible variable) for the TCP it dials;
  the two must be equal, or one site's TCP and UDP leave from two addresses. In a `policy-file`
  the list changes without a restart; the router's copy has to change with it.

- **The choice is the router's, to the bit.** `holywisp/warp.h` repeats `edge-router.py`'s
  `site_key` (the last two labels, or three under a two-letter TLD whose second level is on its
  suffix list), `rendezvous_score` (BLAKE2b-64 of `key "\0" name`, big-endian; `blake2b.c` is
  in-tree for this alone) and `WarpTunnels.pick` (the highest score, ties to the greater name,
  over the tunnels healthy for the address family). An IP literal's key is the address as
  `inet_ntop` writes it, which is what the router is handed. `tests/warp_vectors.h` is
  generated from the router itself (`tests/gen_warp_vectors.py`). A change to either side
  without the other moves sites' UDP to another exit than their TCP: regenerate the vectors and
  change both.
- **The state file only chooses among configured marks.** The router publishes its healthy
  tunnels as `{"v4": [{"name", "mark"}], "v6": [...]}`, replaced atomically. Entries whose mark
  is not in `udp-warp-marks` are dropped (`hw_warp_state_restrict`), so whoever can write that
  file still cannot give a socket an arbitrary mark. The reader is strict and all-or-nothing.
- **Unusable state is today's behaviour, never an outage.** A file that is missing, unreadable,
  malformed or older than `udp-warp-state-max-age-s` means unmarked UDP. The router rewrites
  the file every probe round (15 s), so an old file means a dead router. A process without
  `CAP_NET_ADMIN` starts anyway, with marking off and an ERROR in the log (`warp_init`):
  refusing to start would take the whole relay down over its UDP's exit address. Only a state
  that lists no tunnel for the family, with `udp-warp-fallback refuse`, refuses a stream (`0x42`,
  what the router answers a TCP stream then).
- **No lock on the data path.** The maintenance thread stats the file once a second, reads it
  only when it is another file (inode, size or mtime), and posts each worker its own copy
  (`warp_publish`, `warp_swap_task`). A stream reads only its worker's copy (`w->warp`).
- **Per client and site, with `proxy-client-key`.** Each connection gets a key at upgrade
  (`hw_warp_client_key`: 16 hex digits of BLAKE2b-64 over `proxy-client-key-secret`, a NUL and
  the client's address, an IPv6 client's /64, from `c->ip` after the trusted headers). The proxy
  gets it as the user name (the URL's password, if any, stays), and the UDP pick hashes
  `key "/" site` (`hw_warp_stream_key`), which is what the router hashes for a TCP stream that
  arrived with a user name. SOCKS5 offers "none" beside username/password, so a router that does
  not read the key picks "none" and is unaffected: either side can go first. Never send the
  address itself, and never let the key be made without a secret: unconfigured, it is random per
  process.
- **What stays unmarked:** TCP through the router (the router marks it), DNS (`dns.c`, the resolver threads) and
  everything holyWisp opens for itself. The egress policy runs before the mark, as it always does.
  `test_warp` holds the vectors and the reader. `test_udp_warp` holds the state tracking and the
  streams: run it also as `unshare -Urn sh -c 'ip link set lo up && build/debug/test_udp_warp'`,
  where the process has the capability and the marks take.

## Virtual LAN (do not regress)

`vlan` (off by default) is Wisp v2 extension `0xE6` (docs/extensions.md, "0xE6 virtual LAN";
`src/server/vlan.c`, `tests/test_vlan.c`). Members of a room open streams to each other's vIPs and
the relay joins the two streams.

- **Nothing is dialled.** A CONNECT inside `vlan-prefix`, to its broadcast address, to
  `255.255.255.255` or to `224.0.0.0/4` from a member is routed in `vlan_connect`, before the host
  and port filters and the egress policy, and never reaches `stream_open`. From a connection that
  has not joined, an address inside the prefix is refused `0x48` and anything else goes on to the
  egress policy as before, which refuses multicast and broadcast. Never let a vLAN address reach a
  socket.
- **Three extensions or none.** It takes effect only when the client's INFO names `0xE2` and `0xE4`
  with it: the bridge is paced in bytes by both, CREDIT toward each leg's client and UPLOAD_CREDIT
  from what the other leg delivered. Bytes a member sent that its peer has not delivered are in
  its `queued_out` (`conn_queue_add`), so `conn-queue-max` pauses a member whose peer does not
  read. UDP has no credit and drops past `ws-write-high-water`, and past `VLAN_UDP_INFLIGHT`
  messages posted toward one side.
- **Threads.** The room table is one mutex, taken by JOIN, LEAVE, LISTEN, ANNOUNCE, the owner ops,
  CONNECT routing and broadcast fan-out; DATA never takes it. Each leg of a bridge is its worker's
  alone (`b->end[side]` is read and written by that worker only), and the legs talk only through
  posted messages (`vlan_task`), which keep their order, so a message for a stream posted after its
  OPEN finds the stream. A member's worker is fixed: `vlan_conn_start` sets `c->placed`, so it is
  never re-homed. Members and bridges are freed by their last reference (`member_unref`,
  `bridge_unref`): a room, a connection, a bridge side and every message in flight hold one.
- **Server-opened streams** (ACCEPT) take ids with the top bit set, and a client's CONNECT with that
  bit on a vLAN session is `0x41`. They count against the listener's stream cap and
  `vlan-accepts-per-listener`.
- **What leaks a member's identity:** nothing. Members see vIPs, names and `player_id`s (keyed
  BLAKE2b of the `client_key` under `vlan-id-secret`), never an address or a key, and room names
  and keys are never logged.

## Security suite (do not regress)

The limiters, reputation and filters are the point of this server. They are process-wide, created
in `hw_server_new` (`build_limiters`), lock internally, and are evicted and persisted by the one
maintenance thread in `server.c`. Each has a unit test (`test_limits`, `test_reputation`,
`test_filter`) and the whole path has `test_security`. Keep these invariants:

- **Where each check runs.** Before anything is read, `conn_accept` counts the connection against
  `max-handshakes-per-ip` by its socket peer (a trusted proxy's are not counted) until its HTTP
  head is in (`conn_head_admit`, `conn_head_done`); over it, 429 and closed.
  Connection-level checks (the origin allowlist, real-IP resolution,
  per-IP connect rate, reputation tier, the per-IP connection gauge, the concurrent-connection
  semaphore) are in `http_process` at upgrade time, in that order.
  Per-CONNECT checks (per-source connect rate, the Twisp gate) are in `handle_connect`.
  Per-destination checks (host/port filters, per-dest rate, destination reputation, the in-flight
  SYN caps, the SYN-flood signature) are in `stream.c` around the dial. Do not move a check to a
  cheaper-but-wrong place; the per-destination ones must see the resolved address, and they see
  *each* one: `stream_connect_next` applies `dest_policy` to every address it is about to dial,
  not to the first of the list (a name whose first address is a decoy used to carry the rest
  past the per-destination limits).
- **A shared limit is shared by its users, not by one of them.** Every server-wide cap that one
  client could fill has a per-client share next to it (`hw_gauge`, keyed by client address):
  `max-in-flight-syns-per-ip` beside `max-in-flight-syns`, `max-concurrent-connections-per-ip`
  beside `max-concurrent-connections`, `max-pending-lookups-per-ip` beside the resolver's queue
  (`HW_RESOLVER_QUEUE_MAX`; counted in `resolver.c` itself, keyed by `c->ip`, and on whether or
  not `flood-protection` is). The resolver's threads are shared the same way: the client
  addresses take turns for them, one the pool was doing nothing for first, and one address never holds
  all of them (`pool_take`), so names that never resolve delay another client's lookup by one
  lookup at most (`test_lookups_per_ip`); `server-queue-max-per-ip` beside `server-queue-max`
  (`hw_budget`). A new server-wide cap needs one too. The SYN-signature
  records a connection keeps are bounded (`SIGDET_MAX_PER_CONN`, oldest reused), and the
  resolver and the password pool have bounded queues that fail the newcomer (`EAI_AGAIN`,
  CLOSE `0x49`) instead of growing.
- **What is held against a client.** Only what it did on its own account. Running into a limit
  all clients share (the per-destination windows, the server-wide SYN cap) closes the stream
  `0x49` and is not a violation and not a reputation event, for the client or the destination:
  it used to be, and one client could get a destination refused for everyone, or the others
  closed for its flood. Its own caps (`max-in-flight-syns-per-ip`, `max-pending-lookups-per-ip`)
  are a violation.
  `privateEgress` weighs 0 by default and Twisp-when-off is not scored at all, because any web
  page can make its visitor's browser send either; both are refused (`0x48`) and counted. The
  same reasoning is why `allow-origin` exists: without it, a page's rate-limit events land on
  its visitor's address.
- **A client that will not read.** Backpressure stops the *remotes*; frames the server makes
  itself (pongs, CLOSE for a refused CONNECT, CONTINUE) are answers to what the client sends, so
  past twice `ws-write-high-water` the client is not read from either (`wr_stalled` in
  `conn_backpressure`, cleared at the mark). `conn_sweep` (a per-worker timer) closes a
  connection whose queue has not moved for `client-write-timeout-s`, and with `idle-timeout-s`
  one with no open streams whose client has sent nothing for that long (1001). Nothing a client can send may grow `wbuf` without
  bound; a new server-made frame type has to be covered by this, not exempt from it.
- **The client's address.** `hw_real_ip` reads every instance of the first trusted header the
  request carries, as one list, from the right, and stops at the first entry that is not a
  trusted proxy; an entry that is not an address ends the walk with the peer as the answer. The
  default trusted header is `X-Forwarded-For` alone: a header the proxy in front does not
  overwrite is the client's to choose. `trusted-proxy-secret` makes the headers count only with
  `X-HolyWisp-Proxy-Secret`, for a proxy that shares 127.0.0.1 with other processes (the npm
  wrapper sets one per start). Per-client keys are the full address, IPv6 included.
- **The tables are keyed by what clients choose** (addresses, destinations), so `hw_smap` hashes
  with SipHash under a key drawn once per process from `hw_sys_random`. Do not hash client data
  with anything unkeyed, and do not persist or send a hash. The one hash that leaves the process
  is the client key of `proxy-client-key` (see "UDP and TCP on WARP"), which is BLAKE2b under a secret of
  its own, not the table key, and is sent to the proxy on purpose.
- **Logs.** `hw_log` writes every control byte of the tag and message as `\xNN`; callers pass
  client strings as they are. A failed login is logged without the user name it tried, and a
  config error never echoes the value of `proxy`, `trusted-proxy-secret`,
  `proxy-client-key-secret`, a `webtransport-path` or a `password-user`. An `info` or `warn` line
  that a client can cause as often as it sends (a refused CONNECT, a refused upgrade, a violation
  close) is `HW_INFO_LIMITED` / `HW_WARN_LIMITED`: `HW_LOG_BURST` (20) lines a second per
  statement, then a count of the ones not written (`test_refusals_do_not_flood_the_log`). A new
  such line takes the limited form. Two stay unlimited on purpose: a failed login (one per
  connection, and a record someone may count) and `log-blocked-dials`, whose point is every dial.
- **The policy file** (`policy-file`). The host and port filters, `warp-bypass-host` and
  `allow-origin` are read through the worker's `hw_policy` (`w->policy`: `filter_ok`,
  `stream_warp_mark`, `origin_allowed`), never `srv->cfg`: the config's lists plus the file's,
  immutable, shared by reference and swapped by a posted task (`policy_publish`), as the
  certificate table is, so the data path takes no lock and nothing holds a policy across a
  callback. The maintenance thread reads the file once it has stayed the same for a look, and
  once a minute in any case (`server_policy_tick`). The reader is the config file's held to those
  six keys (`hw_config_load_policy`) and all or nothing, and the result passes
  `hw_server_config_validate`: a file that does not load, or has gone, is an ERROR and the policy
  in force stays; at start it keeps the server from starting, because a server that came up
  without the block list it was given would be open where it was told to be shut. A key that
  sizes or starts something never belongs in it. `test_policy_file` (test_security) and
  `test_policy_file_keys` hold it.
- **Reputation tiers.** STRICT refuses a client at upgrade (or a destination at dial); THROTTLE
  lowers the per-connection stream cap; WARN is a log line and nothing else. Every rise into a
  higher tier is said once, as it happens (`hw_reputation_add_source` and `_add_dest` return the
  tier risen into; `conn_rep_source`, `conn_rep_dest` log it, `HW_WARN_LIMITED`). A refused
  STRICT destination scores the client that asked `requestKnownBadDest`, which weighs 0 by
  default for `privateEgress`'s reason (`test_known_bad_dest_and_warn`). Events and weights live in `reputation.h`/`.c`; the JSON
  store format is parsed by a hand-rolled reader that must round-trip what the writer emits
  (`test_reputation` covers it). The store is written atomically (temp + rename), mode 0600.
- **Flow control vs. flood control are different things.** `buffer-remaining` is the Wisp CONTINUE
  window (correctness); the `flood-*` limits are abuse control. Don't conflate them.
- **Fail open on allocation failure, fail closed on policy.** A limiter that cannot allocate lets
  the request through (`hw_window_allow` returns 1); a policy that denies always denies. Keep that
  asymmetry: a transient OOM must not lock out every client, but a blocked address stays blocked.
- **Passwords** are compared in constant time, and a `$`-prefixed stored value goes through
  `hw_sys_crypt` (`crypt_r` on Linux), never a plain `strcmp`. That call takes tens of
  milliseconds on purpose, so it never runs on a loop: `auth.c` has two threads of its own and
  posts the answer back (`auth_check`, `auth_done` in `conn.c`), with the resolver's ownership
  rules, a queue of 64 past which a login is turned away with `0x49`, and the same hash computed
  for a user that does not exist. An empty password is refused in the config
  (`hw_server_config_add_user`): the password extension cannot tell it from none. Where the
  platform's crypt(3) does not know a stored hash's method (`hw_sys_has_crypt`, asked per hash:
  every method on Windows, which has no crypt(3), and every `$id$` one on macOS, whose crypt(3)
  would hash it as DES) a config holding it is refused when the server is made, not left to
  never match (`test_crypt_methods` in `test_sys`). The config that holds them is never logged
  and is installed `0640 root:wisp`.
- **Bandwidth throttling pauses, never drops.** `conn_charge_bandwidth` suspends reads and arms a
  timer; it must never discard stream data. It charges both directions: a throttled connection's
  streams stop reading from their remotes too (`conn_sync_streams`), or the limit would only
  ever have applied to uploads. The upstream proxy and DNS client are in `proxy.c` and
  `dns.c`; the destination is resolved and policy-checked before the proxy is dialled, so egress
  still applies through a proxy, and the proxy then receives the hostname (see "Egress policy").
  UDP through a proxy is refused unless the operator sets `proxy-udp = direct`, which relays UDP
  around the proxy on purpose; it is never leaked by accident.

## Twisp / terminal streams (do not regress)

`enable-twisp` runs a command on a PTY and relays it (`twisp.c`). The command line is the
*client's*: the CONNECT payload is split like a shell would and executed as the server's user,
with nothing in the config narrowing what it may be. It is a remote shell by design, so the gate in `handle_connect` is the whole access-control story and must stay
intact: **`enable-twisp` on, the client on Wisp v2, and the client authenticated** with a
configured password. Probing it unauthenticated while it is on is a reputation event; while it is off the CONNECT is
closed `0x48` and nothing is scored (see "What is held against a client"). Past the gate a terminal's
CONNECT counts against the per-source connect rate like any other (`connect_rate_ok`), and its
command line is held to `HW_TWISP_CMD_MAX` (4096 bytes, no NUL), not to the host rules (255
bytes, `host_chars_ok`): it is not a host (`test_twisp_rate_and_command`). The config validator refuses
`enable-twisp` without `enable-v2` and at least one `password-user`, and on a platform with no
pseudo-terminal (`hw_sys_has_pty`: Windows) refuses it outright. The terminal and its process are
the platform's (`hw_sys_pty_spawn`, `_resize`, `_end`); `twisp.c` holds the gate and the command
line. The systemd sandbox
(`NoNewPrivileges`, capability drop, read-only FS, syscall filter) is the backstop that keeps a
spawned shell from escalating; do not weaken it to make Twisp "more useful". The child gets the
PTY and nothing else: on Linux every descriptor is made close-on-exec in the call that creates
it, and on macOS, where that takes a second call, the child closes everything above 2 itself.

## Concurrency model (do not regress)

- One `hw_loop` per worker thread. Every `hw_conn` and `hw_stream` belongs to one loop at a time
  and is only ever touched from that thread. The only cross-thread paths are
  `hw_loop_post()` (resolver completions, eventfd-woken), a worker's inbox of accepted
  descriptors and quiescent re-homed connections (below) and the `_Atomic` counters in
  `hw_server` and `hw_worker` (the per-packet byte counters live in the worker so no cache line
  is written by two threads; `hw_server_stats_get` sums them). Do not add a mutex to the data path; if a design needs one, it is the wrong design.
- **Placement.** The kernel deals connections to the workers' listeners by a hash, which is even
  over thousands and lumpy over a handful: 8 connections on 16 workers usually put two on one
  worker, and those two share a core for as long as they live (on the bench VM the churn row
  ran on 6 saturated workers instead of 8). So `accept_cb` keeps a connection only if no worker
  has fewer (`least_loaded`, by the low half of `hw_worker.placement`); otherwise `hand_off` puts
  the untouched descriptor and peer address in the target's inbox and posts `inbox_task`, and the
  `hw_conn` is created on the loop that receives it. The count is raised by the accepting thread
  before the hand-off, so a burst accepted in one pass is spread, and lowered in `conn_release`.
  An accepted connection crosses only as a descriptor; never read another worker's fields besides
  `placement` (and the heartbeat's atomics, which only the stats and the watchdog read).
  `test_connections_spread` holds it.
- **First-UDP re-homing** is the one exception to descriptor-only hand-off, and only at the safe
  point in `conn_read`: a WebSocket with no stream, timer, auth request, partial large frame or
  fragmented message, pipe, queued write or armed write may move on its first UDP CONNECT. Its fd
  and conns-list entry are removed, the old worker's flush list is unlinked, the CONNECT is copied
  and the rest of `rbuf` goes with it; the new worker registers the fd and handles that CONNECT
  before the buffered remainder. A connection whose first CONNECT was TCP never moves, one worker
  has nowhere to move to, and a WebTransport session never moves (its connection ID steers its
  datagrams). `placement` packs total load in its low 32 bits, UDP-classified load in bits 32..62
  and DRAINED in bit 63: `worker_udp_reserve` compares exactly (1,1) and reserves (2,2) in one CAS,
  so accept, close and another migration cannot split the decision from the reservation. A
  successful hand-off drops only the source's total count; the destination keeps both reserved
  counts until release. A failed hand-off rolls both back and classifies the source instead.
  `worker_drain_mark` checks conns and the inbox, then changes the same word from exactly 0 to the
  DRAINED bit: reservation winning first makes that CAS fail, and DRAINED winning first makes the
  exact (1,1) reservation fail. The state store and the drained count happen only after that CAS;
  readers mask the bit out of the UDP count. Ten paired rounds on 2026-11-24
  (`/root/perf-2026-11-24/rehome-ab10`) put two UDP connections on a worker: 8 connections of 32
  datagrams gained about 2% throughput and 11% server efficiency against the control (10 of 10 on
  efficiency) and about 5% throughput against finalwisp (10 of 10). The 32-in-flight row, 256 in
  flight, UDP round trip, `native-8x4`, `native-10` and churn stayed within 1%.
  `test_udp_rehome_coalesced`, `test_udp_rehome_reservation_races`, `test_udp_rehome_drain_ordering`,
  `test_udp_rehome_drain_reservation` and the two shutdown cases hold this.
  The group is this
  server's alone: any socket of the same user could join it, so the first listener is preceded
  by a plain one bound once and closed (`listen_first`; for WebTransport's UDP group
  `udp_bind_first`), which a port any socket holds refuses, and a second server on it fails to
  start instead of taking a share (`test_port_not_shared`, `test_udp_port_not_shared`).
- **Deferred free.** `conn_close()` tears the socket and streams down immediately but frees the
  `hw_conn` on the next loop iteration via `hw_loop_post`. Streams are freed immediately by
  `stream_close()`. The re-entrancy rules at the top of `src/server/conn.c` and
  `src/server/stream.c` follow from this: after any call that can write to the client, check
  `c->closing` and return; never touch the stream after `stream_close()` or after a call that may
  have closed the connection. `c->closing` does not show a stream that was closed alone: a function
  that can do that (`stream_flush`, `stream_connected`, `signature_record`) reports it in its result,
  and the caller tests that result, never `s->state` (both use-after-frees found so far read it).
- **fd generations.** The loop delivers an event only when the fd's generation matches the one it
  was registered with, so a close-and-reuse inside a dispatch batch is safe. Do not cache fds
  across callbacks.
- **An fd that is not being read must not be able to spin the loop.** Readiness is
  level-triggered, and a kernel reports error and hang-up whatever the interest. So: a backend
  asks for the half-close (`EPOLLRDHUP`) only together with `HW_EV_READ`
  (`test_half_close_needs_read_interest`); a paused stream that gets an error or hang-up it will
  not act on takes its fd off the loop (`s->detached`, re-added by `stream_update_events`); a
  connection whose reads are stopped (`conn_reads_stopped`) closes on HUP or ERROR; and a
  listener that fails with EMFILE or ENFILE is disarmed for `ACCEPT_RETRY_MS` instead of being
  retried in a loop (`accept_resume_cb`). Each of these was a worker at 100% CPU that any client
  could cause. A new "ignore this event for now" has to say which of the four it is.
- **Every wait has an end.** A stream has a timer from CONNECT to connected, not only around
  `connect()`: resolving (`0x42`) and the upstream proxy's handshake (`0x43`) are covered by
  `open_timeout_cb` on the same `connect_timer`. An open TCP stream's remote socket has
  keepalive at 60 s idle, 15 s apart, 4 probes (`STREAM_KEEPALIVE_*`), so a remote that vanished
  without a FIN or a reset frees its stream (`0x47`) about two minutes after it went quiet, not
  after the kernel's two hours. The worker's sweep arms it, one to two sweeps after the stream
  opened (5 to 10 s at `SWEEP_MS`): a stream that opens goes on one of two per-worker lists, each
  sweep arms the older list and starts it again, and `stream_close` takes a stream off
  (`stream_keepalive_sweep`). The four `setsockopt` calls at open cost the churn row 6% of its
  streams per second and 8% per CPU second, for streams that close long before a probe is due;
  never walk every stream to arm it instead.
- **Relay pipes.** A TCP stream whose remote delivers full reads (`s->bulk`) gets its own pipe
  (`hw_spipe`, opened when it goes bulk) and relays remote to client through it without a copy
  (`conn_splice_data`): the frame header is appended to `wbuf`, the payload is spliced into the
  pipe, and a mark (`hw_pipe_mark`) records "after this many queue bytes, splice n from this
  pipe". `conn_flush` sends `wbuf` up to the head mark (with `MSG_MORE`), splices that payload
  from its pipe into the socket (with `SPLICE_F_MORE`, `hw_sys_splice`'s `more`, when a frame is
  queued behind it, so the payload's short last segment waits for that frame), and goes on, so frames never interleave and any number of streams can have a
  payload queued at once. One splice takes at most a frame's payload (`frame_payload_max`), however
  large the pipe, and one read event on the stream relays up to `STREAM_MAX_READS_PER_EVENT`
  pipes' worth of bytes in as many frames as that is (the byte budget in `stream_read`), so a
  smaller frame does not mean less work per wakeup. Except while its client has more bytes waiting
  than its last read event took (`rd_backlog`, set by `conn_read` when it stops at
  `CONN_MAX_READ_PER_EVENT` with its last recv full and its packets under `CONN_PT_MIN`): then an
  event relays `STREAM_YIELD_FRAMES` frames (`stream_read_budget`), so the worker comes back to the
  client's upload sooner and the remote's backlog waits in its socket's receive queue, which a later
  splice takes without a copy. Pulled through first, it left the upload waiting in the client socket
  instead, and an echoed or answered stream's bytes were then copied cold twice on their way out (by
  the server's recv and by the remote's read) where now only the client's read of the answer is
  cold: 8 connections of 4 echoed streams went 2 to 3% faster (34 of 35 paired rounds, bench VM
  2026-11-21) with the echo 10% cheaper per byte and the server under 1% dearer. A download whose
  client is not sending keeps the large budget, and so do packets of `CONN_PT_MIN` or more, whose
  read room of two packets the yield filled cold (1 MiB packets 4.7% slower). One frame instead of
  two cost one connection of ten streams 18%. A stream refills its pipe while payloads it queued
  earlier are still in it (`p->pending` counts them all): the pipe is first in, first out and
  their marks are in queue order, so each splice toward the client takes its own frame's bytes.
  Only when the pipe has no room for a read does it park (`stream_park`), and `mark_pop` unparks
  it; it never copies behind its own pipe. No room is counted two ways: in bytes
  (`p->pending + HW_READ_CHUNK > p->size`), and by the kernel in slots, one per page fragment a
  splice moves (16 per 64 KiB of the pipe's size), which the fill splice reports as EAGAIN with
  payloads still owed (`conn_splice_data` returns -3 then). From a remote that sends MTU-sized
  segments a 1 MiB pipe is out of slots at 360 to 670 KiB. Taken for an empty socket, that
  EAGAIN left the stream armed on a readable socket and spun the worker: 14 million splice calls
  a second on a production box in 2026-12, 99.98% of them EAGAIN
  (`test_relay_pipe_out_of_slots` in `test_abuse`). Waiting for the pipe to empty left
  the remote unread during every splice toward the client. Without the wait, 8 connections of 4
  echoed streams went 1 to 3% faster (2026-11-24, `pipemulti-ab10`: 7 of 8 paired rounds on
  wispdev, 12 of 17 on terp.db) and ten streams on one connection 1.6% on terp.db (14 of 18),
  with no row slower. It did not close `native-1` on C++23 (paired 1.00 on both hosts), which a
  5-round screen had promised: C++23 still led it by 4 to 7%. A
  stream that closes with payloads queued leaves its pipe to the queue (`conn_pipe_drop`), which
  frees it when the last of them is out or the connection closes (`marks_free`). The kernel charges
  pipe memory per user and, past `fs.pipe-user-pages-soft`, hands out 8 KiB pipes that make
  every splice tiny: a pipe under 256 KiB is refused and that stream copies, and the worker waits
  before asking again. A pipe costs two descriptors per bulk stream. A bulk stream stays bulk
  through isolated small splices (`bulk_miss`); it takes a run of them to leave, and it gives
  its pipe back when it does (`conn_pipe_drop`; a payload still in it goes on through the queue,
  which frees the pipe). So does a stream that has not filled its pipe for a whole sweep
  (`conn_sweep_pipes`, from `conn_sweep`, which runs every `SWEEP_MS` even with no timeouts set):
  kept for the stream's life, one pipe per connection that ever downloaded something spent the
  per-user budget (64 pipes of 1 MiB on a stock limit) and every later download copied. A
  stream that goes bulk again opens another. `relay_pipes` (`relayPipes` in `/stats`) counts the
  pipes open; `test_relay_pipes_given_back` holds both releases. Small reads, UDP
  and PTY streams never use a pipe: three syscalls for a tiny frame cost more than one copy.
- **The ingress batch.** DATA for an idle TCP stream is not written packet by packet.
  `stream_on_data` records a pointer into the connection's read buffer in the worker's batch
  (`batch_iov`, with its stream in `batch_of`; the streams may interleave) and
  `stream_batch_flush` sends each stream's payloads, in the order they came, with one `sendmsg`
  per stream, queues what the socket did not take and then counts the packets against the
  window. A batch of one stream at a time sent each packet alone when a client uploads on
  several streams in turn, and on loopback each 64 KiB packet left as a full segment and a short
  one. Spanning streams, with the two changes in "The flush batch" and `SPLICE_F_MORE` on the
  relay pipes (10 paired rounds each, 2026-11-25): on terp.db (`/root/bench-hw/msbsmkd-ab10`)
  native-10 went 9.8% faster (10 of 10) and native-1, native-10-1m and native-8x4 2.7 to 2.9%
  (8 or 9 of 10), with 1 to 10% less server CPU per byte; on devbox (`~/bench-hw/msbsmkd-ab10`,
  load 40 to 72) native-10 9.3% (8 of 10) and native-8x4 4.7% (7 of 10), with the wisp-js rows
  unchanged (paired 1.00 and 0.98). The batch alone was most of it (native-10 8.5%, 5 rounds),
  the other three 4% (10 rounds). It did not overtake C++23 on native-10 or native-1 (0.98 of it
  on terp.db, native-10 0.94 on devbox). With a 1 MiB read room on top it lost native-1 (0.97,
  0 of 5). The pointers are only valid while the read buffer does not move, so `conn.c` flushes
  before `hw_buf_reserve`, before any non-DATA packet (a CLOSE must not overtake its stream's
  data), before reusing the fragment buffer and before `ws_process` returns; `hw_buf_consume`
  never moves or reallocates. `stream_close` drops what the stream it frees has batched (`s->batched`).
  A batch is at most one recv, and a busy client's recv room grows to two of its packets and at
  least `CONN_READ_CHUNK_BASE` (256 KiB). That size is measured (divide bench CT, 2026-11-17):
  against 128 KiB it made one busy stream 5% and ten streams 3.5 to 4% cheaper per CPU second,
  through fewer and fuller TCP segments toward the remote; 512 KiB and 1 MiB lost 5 to 6% with
  ten streams. A DATA frame of 128 KiB or more that is still arriving is not reassembled:
  `ws_frames` reads its Wisp header, then unmasks and forwards each piece as it comes (`pt_left`,
  `stream_on_data_part`), and only the last piece counts as a packet against the window. If the
  stream closes mid-frame the rest of the frame is read and dropped.
- **Busy polling.** `busy-poll-us` (0 by default) makes a worker poll that long before it sleeps,
  but only after an iteration that delivered events, so an idle server never spins
  (`hw_loop_set_busy_poll`). It trades CPU for round-trip latency and changes nothing else: a
  timer due sooner than the poll would end ends it, and the sleep after it is what is left of the
  wait (`test_busy_poll_keeps_timers`), or a pacer's deadline would be late by the whole poll.
- **Microsecond timers.** The timer heap is in microseconds. `hw_loop_add_timer` is due on a tick
  of `hw_now_ms`, as it always was, so millisecond timers due in one millisecond still fire in
  one wakeup; `hw_loop_add_timer_us` is due when it says, for the WebTransport pacer. On Linux a
  wait is `epoll_pwait2` (a timespec), and where the kernel (before 5.11) or a seccomp filter
  (ENOSYS or EPERM: systemd's `@system-service` before v249, with our unit's
  `SystemCallErrorNumber=EPERM`) refuses it, `epoll_wait` rounded up to a millisecond, which
  `hw_loop_timer_resolution_us` then reports as 1000 so the pacer sizes its bursts to it. On
  kqueue a wait is a one-shot `EVFILT_TIMER` (`NOTE_USECONDS | NOTE_CRITICAL`) armed in the call
  that waits, never kevent's own timeout: Darwin gives that one leeway by the thread's QoS, and a
  300 us wait ended 1.1 ms late on the CI runner (`loop_kqueue.c`); where the timer cannot be
  added it is the timeout and the resolution 1000. Windows' `select` rounds up to a millisecond.
  `test_loop` holds both kinds and the lateness of a microsecond timer.
- **The flush batch.** Small frames toward a client are not written one by one. `conn_kick` writes
  at once only when the queue has reached `CONN_DEFER_MAX` (16 KiB); otherwise, a pipe payload
  included, the connection goes on its worker's flush list and `conn_batch_end`, the loop's batch-end hook
  (`hw_loop_set_batch_end`), writes it after the posted tasks of an iteration and again after its
  events and timers, always before the loop can sleep. So the CLOSE and small DATA frames that
  several streams produce in one pass leave in one send, and the payloads several streams queued
  leave in one run of splices instead of one each. A socket that is already full (`write_armed`)
  is not written to from `conn_kick` at all, only checked for the pause `conn_flush` would apply
  (`conn_backpressure`): epoll says when it has room, and the tries before that were syscalls
  that mostly found none. Two things do not wait: a CONTINUE
  (`conn_send_continue` flushes; the client is stalled until it arrives, and deferring it
  measurably slowed a connection with ten busy streams) and anything sent right before `conn_close` (flush first, as
  `handle_info` does, or the frame is lost with the socket). The list is emptied before any
  `conn_free_task` can run, which is what makes it safe to hold `hw_conn` pointers in it. Nor do
  a refill CONTINUE or a pong wait behind another stream's queued download: after the opening, on
  a WebSocket, they go on `c->pri` (`conn_send_ahead`), which `conn_flush` sends at the next frame
  boundary of `wbuf` (`fr_end`, walked one header per frame as bytes leave; a mark at `wsent` is
  mid-frame), gathered with what follows in one `sendmsg`. A refill CONTINUE whose own stream
  still has a frame queued (`s->q_end`, `conn_stream_queued`) joins `wbuf` behind it instead, as
  every frame did before, and the stream's next CONTINUE waits for that one: ahead of its own
  data, the credit of a stream whose upload comes back to it (an echo, a request and its answer)
  only piled more upload into a loop the client could not drain, which cost wisp-js 5 connections
  of 10 echoed streams 5% of its throughput and 9% more server CPU per byte. Frames never
  interleave, CONTINUEs and pongs keep their order among themselves, CLOSE and DATA stay in order
  in `wbuf`, and the stream-0 CONTINUE of the opening never goes ahead
  (`test_continue_ahead_of_download`, `test_continue_behind_own_download`). The
  retries after a short write in `conn_flush` and `conn_splice_data` are deliberate: removing them
  saved 11% of the syscalls and lost 3 to 4% of throughput.
- **The unmask.** `hw_ws_mask` is the server's only per-byte work in user space (every uploaded
  byte, a tenth of its CPU under load). It goes 32 bytes a step with the compiler's generic
  vectors, compiled twice on x86-64 and picked at the first call by asking the CPU (`cpuid` and
  `xgetbv`, never `__builtin_cpu_supports` or an ifunc, which musl and Mach-O lack): AVX2 was 4.8%
  more bytes per CPU second at 16x4 on the bench VM, SSE2 half that. Elsewhere it is two NEON or
  SSE2 registers.
- **Measured and not kept** (bench VM, 2026-11-12, alternating A/B, 6 to 8 rounds). None of these
  moved throughput or bytes per CPU second outside the noise, so do not redo them without a new
  reason: reading a copied remote read straight into `wbuf` behind a header gap (it saves one
  `memcpy`, which is not where the time goes); entering splice mode at 16 KiB or 4 KiB, or always
  splicing (under load streams are already bulk); deferring frames past 16 KiB to the batch end;
  and splicing up to 1 MiB into a pipe per fill, framed as several 128 KiB packets. That one
  cut the syscalls per frame by 16% and still changed nothing: past about 2 GiB/s a stream costs
  per byte (the kernel's copies and TCP), not per syscall, and a bigger fill only coarsens how
  streams share a connection. Against 8 connections of 4 echoed streams (2026-11-21, 2 to 15
  rounds each): reading 4 or 32 MiB of the client per event instead of 1, a 1 MiB read room, an
  ingress batch that spans streams in a 1 to 2 MiB room (30% slower), a download budget of 512
  KiB or 1 MiB, and the download yield gated on 2 MiB unread in the client socket (`FIONREAD`;
  it kept less of the gain, 2.1% against 2.8%, and changed no other row).
- **Measured and rejected.** Adaptive client DATA caps of 256 KiB, 512 KiB or 1 MiB, enabled only on
  a saturated worker (2026-11-21, four paired rounds): the best candidate still trailed C++23 on
  `native-1` (4,036 against 4,227 MiB/s) and finalwisp on `native-10-1m` (3,570 against 3,878), and
  the other run regressed `native-10-1m` and `native-8x4` against control. Keep the 128 KiB cap; do
  not reopen it without a different hypothesis (the 384 KiB cap on the thread's CPU time, below, is
  the one that was kept). Edge-triggered remote parking and its low-watermark
  variants lost `native-8x4` by about 6%, and cost `native-10-1m`, `native-8x4` or `wispjs-5x10`
  5 to 9% across three screens; permanent lowat cost wisp-js 12 to 40% efficiency. Do not ship it.
  UDP GSO toward the remote, only once a batch holds at least 16 datagrams, was measured for 10
  paired rounds on 2026-11-24 (`/root/perf-2026-11-24/gso-x4-ab10`). The 8-connection row gained
  about 3% throughput and 9% efficiency against the control and against finalwisp, and 256 in
  flight was about 2% ahead of finalwisp. 32 in flight lost about 2% against the control (4 of 10
  pairs ahead). `native-1` and `wispjs-10` were down on absolute medians too. Not kept. An earlier
  four-pair "+5.2%" was the median of pair ratios, not the ratio of the medians (that ratio was
  0.98), and one 32-in-flight pair had fallen by about half. Skipping the two-frame download
  yield when a connection has only one stream did not move `native-1` (10 paired rounds,
  2026-11-24, `/root/perf-2026-11-24/yield1-ab10`: absolute median 0.995 of the control, 5 of 10)
  and cost `native-10` about 6% (2 of 10). The yield stays as it is. In that same run the control
  was still behind C++23 on `native-1` (10 of 10, about 6% on the paired ratio) and behind
  finalwisp on `native-10-1m` (9 of 10, about 8%) and `wispjs-10` (8 of 10, about 7%). `native-10`
  and `wispjs-5x10` beat finalwisp. `native-8x4` was a tie. Raising `upload-window` from 8 MiB to
  80 MiB (10 paired rounds, 2026-11-24, `/root/perf-2026-11-24/upwin80-ab10`) did not move
  `native-10-1m` against the control (paired 1.012, 6 of 10) and left it behind finalwisp on every
  pair. It cost `wispjs-10` about 8%, `native-10` about 17% and `wispjs-5x10` about 23%. The 8 MiB
  window stays. Where `native-1` loses to C++23 was found by counting syscalls with tracepoints
  (`perf stat -e syscalls:sys_enter_*`, on terp.db, 2026-11-24): per GiB holyWisp made 19,200
  download splices and 9,500 header sends against C++23's 7,200 and 3,300, because C++23 frames
  about 320 KiB per fill, while holyWisp's upload took fewer syscalls than C++23's. Larger frames
  only while a connection has one stream (256 KiB, 512 KiB, 1 MiB) did not turn that into
  throughput (3 rounds on each host; 512 KiB and 1 MiB lost on wispdev). Neither did
  `TCP_NOTSENT_LOWAT` of 128 or 512 KiB on client sockets (inside control-to-control noise on
  `native-1` and `native-10`), nor a CONTINUE floor in bytes instead of 4 packets, which gives 1 MiB
  packets a window of 2 or 1 (2 lost `native-10-1m` 3 of 3, 1 was noise). A 256 KiB
  `ws-write-high-water` with `upload-window` pinned at 8 MiB (10 paired rounds,
  `/root/perf-2026-11-24/hwm256-ab10`, host load 9 to 16) did not close `wispjs-10` (0.945 of
  finalwisp, against 0.926 for the control) and cost `native-8x4` 3 to 5%. The 8 MiB mark stays.
  Two more 5-round screens on wispdev the same day: a 64 KiB frame cap (`native-1` 0.80 of the
  control, `wispjs-10` 0.95 paired) and reassembling every DATA frame instead of forwarding the
  large ones piece by piece (`native-10-1m` 0.93). Both lost. Where `wispjs-10` goes is the
  client: the wisp-js process runs at 1.03 to 1.05 cores under every server, holyWisp spends the
  least server CPU on that row (0.49 cores against finalwisp's 0.62 to 0.65), and finalwisp's lead
  is Node doing less work per byte behind it, not the server going faster.
  A larger frame cap, retried on 2026-11-25 because terp.db's CPU (no PCID, `pti` on) makes the
  syscalls per frame dear and b0039d2 still made twice C++23's per MiB, almost all splices and
  frame headers (`/root/bench-hw/b0prof`), 10 paired rounds per host: 384 KiB won terp.db's
  `native-1` (1.054, 9 of 10) and `native-10` (1.047, 9 of 10; 1.02 of C++23) but lost
  devbox's `native-8x4` (0.927, 1 of 10); 256 KiB won only terp.db's `native-10` (1.029) and
  lost devbox's `native-8x4` (0.941). The wisp-js rows did not move. One cap that wins one host
  and loses the other is not kept. What is kept is 384 KiB only from a worker whose thread used 75%
  or more of a heartbeat's wall time, back to 128 KiB under 60% (`worker_frame_cap`,
  `hw_sys_thread_cpu_us`, read once per `beat_cb`). The rows separate cleanly on it, measured per
  heartbeat on both hosts: `native-1` and `native-10` have medians of 84 to 86%, while
  `native-8x4` has 31 to 38% (at most 66%) and `wispjs-5x10` 19%. So the rows that 384 KiB lost
  never switch, and a host short of CPU gives the thread less of it and keeps the frames small. On
  terp.db, 10 paired rounds against aac7d8e (`/root/bench-hw/busy-ab10`): `native-1` 1.030 (9 of
  10, 1.005 of C++23) and `native-10` 1.050 (9 of 10, 1.026 of C++23), `native-10-1m` 1.017, and
  `native-8x4` alone over 10 more rounds 1.001 (5 of 10). On devbox two runs stopped early on
  memory pressure (`~/bench-hw/busy-ab10`, `busy-ab10b`): pooled, `native-1` 1.053 (7 of 13,
  1.049 of C++23), `native-10` 0.995 (6 of 12, still 0.90 of C++23), and the wisp-js rows within
  noise.
  Retrying a 1 MiB ingress read room only on a saturated worker (the 384 KiB frame cap in force),
  with at least four recently uploading streams and mean DATA payload of at least 32 KiB, won a
  three-round screen but lost confirmation on terp.db (2026-11-25, `/root/bench-hw/native10-room-ab10`,
  10 rotated rounds, load1 1.28 to 5.57, no memory pressure): `native-10` 0.982 of 1f061b0
  (1 of 10), efficiency 1.006; `native-1` 0.991 (2 of 10), efficiency 0.997. Against C++23
  the experiment was 1.002 (5 of 10) and 0.986 (4 of 10), respectively. The unmodified control
  was 1.018 of C++23 on `native-10` (9 of 10). Devbox attempts stopped on memory pressure
  (`~/bench-hw/native10-room-ab10`, `native10-room-ab10-retry`, `native10-room-ab10-retry2`);
  its only complete `native-10` triple gave 0.952 of control at load1 43 to 61.
  Not kept; the 256 KiB floor stays.
  Setting `TCP_NOTSENT_LOWAT` of 128 KiB on client sockets to match finalwisp's smaller unsent
  queue toward `wisp-js` lost on devbox (2026-12-02, `~/bench-hw/wispjs-lowat-ab10`, 10 rotated
  rounds against `30369ac`, load1 7.7 to 79.7): `wispjs-10` 0.916 of control (3 of 10, efficiency
  0.854), `wispjs-5x10` 0.831 (0 of 10, efficiency 0.655), `native-1` 0.982 (5 of 10, efficiency
  0.951), `native-10` 1.064 (8 of 10, efficiency 1.078) and `native-8x4` 0.999 (5 of 10,
  efficiency 0.927). Adding 256 KiB `TCP_NOTSENT_LOWAT` on uploading remote sockets
  (`~/bench-hw/wispjs-lowat-remote-ab10`, 5 paired rounds before memory pressure stopped round 6,
  load1 16.8 to 37.8) lost every row: `wispjs-10` 0.941 (0 of 5, efficiency 0.813), `wispjs-5x10`
  0.904 (0 of 5, efficiency 0.619), `native-1` 0.901 (2 of 5), `native-10` 0.852 (0 of 5) and
  `native-8x4` 0.958 (1 of 5). Not kept; leave `TCP_NOTSENT_LOWAT` unset on both client and remote
  sockets.
  Deferring `stream_update_events` in `stream_park` ("lazy park", leaving `EPOLLIN` armed until a
  readable event arrives while parked) together with stopping `stream_read` on a drained splice
  lost on devbox (2026-12-03, `~/bench-hw/native-drained-lazypark-ab10`, 10 rotated rounds against
  `30369ac`, load1 5.2 to 38.1): `native-1` 0.989 of control (5 of 10, efficiency 1.003),
  `native-10` 0.957 (3 of 10, efficiency 0.991), `native-10-1m` 1.009 (5 of 10, efficiency 1.023)
  and `native-8x4` 0.983 (3 of 10, efficiency 0.951). Stopping `stream_read` on a drained splice
  alone (`~/bench-hw/native-drained-ab10`, 10 rotated rounds against `30369ac`, load1 4.2 to 38.7)
  gained `native-8x4` (1.080, 6 of 10, efficiency 1.065) but lost `native-1` (0.981, 4 of 10,
  efficiency 0.942) and was flat on `native-10` (0.992, 5 of 10) and `native-10-1m` (0.990, 5 of
  10). Neither kept.
- **Backpressure.** When a client's send queue (`wbuf` plus the payloads queued in pipes) passes
  `ws-write-high-water`, every stream on that connection stops reading from its remote
  (`stream_pause`), and resumes at a quarter of the mark.
  Toward a slow remote, bytes queue in `s->out` up to `stream-queue-max` (and `conn-queue-max`
  across the connection, which pauses the client's reads instead), then the stream closes
  `0x49`. Both limits are configuration; neither may become unbounded.
  Across connections, `server-queue-max` and its per-IP share bound the sum of both directions'
  queues (`conn_budget_sync`, in whole MiB per connection so the shared lock is touched once per
  megabyte that moves, never per packet): a connection that cannot take more stops reading its
  client and its remotes (`budget_paused`) and goes on when its own queues drain or the budget
  frees. It is a pause and never a close, and a connection queueing under 1 MiB never waits for
  it. `test_queue_budget_per_ip` in `test_abuse` holds it.
- The resolver owns `hw_resolve_req` from `hw_resolve()` until its delivery task runs or
  `hw_resolver_free` drops it. Cancellation is a flag read on the loop thread. Do not free a
  request from stream code. `auth.c` is the same pattern for `hw_auth_req` (`auth_check`,
  `auth_cancel` from `conn_close`, `auth_free`), and a third thing that leaves the loop for a
  thread should be a third copy of it, not a new idea.

## Liveness, crash reports and drain (do not regress)

The workers are threads of one process, on purpose: the reputation table, the rate-limit windows
and the queue budget are shared, and as processes every limit would be N times looser than the
config says. The price is that one worker's crash or hang is the whole relay's, so the process is
made to say which worker, where, and to end cleanly enough to be restarted (docs/operations.md).

- **The heartbeat.** Every worker has a repeating timer (`beat_cb`, `HEARTBEAT_MS`, 500 ms) that
  stores `beat_ms` and what `conn_tally` counts (streams, queued bytes in both directions) in the
  worker's atomics, and how late it ran in `loop_lag`. It is a timer, not a stamp per loop
  iteration, so the data path pays nothing for it; never move it onto the per-event path.
  `hw_server_stats_workers` reads every worker from any thread, so `/stats` from any worker
  describes all of them (`workers`, `liveness`); `test_worker_liveness` blocks one worker and
  holds the rest of this.
- **The watchdog** (`worker-watchdog-s`, off by default, 60 in the packaged config) is the
  maintenance thread's: a worker whose heartbeat is that old is sent SIGABRT
  (`hw_sys_crash_thread`), so the crash report is the stuck thread's own, and the process aborts
  itself `WATCHDOG_GRACE_MS` later if the thread cannot take it. A worker whose loop *fails* stops
  the server and makes `hw_server_run` return -1: a worker that is gone must never leave its
  listener in the group.
- **Crash reports** are the binary's (`hw_sys_crash_init` in `main.c`, never the library's):
  SIGSEGV, SIGBUS, SIGFPE, SIGILL and SIGABRT write the signal, what the address looks like, the
  thread's name and its frames as module+offset, then the default action ends the process. The
  handler formats by hand and calls only async-signal-safe functions; everything it reads (the
  module table, the unwinder) is made ready in `hw_sys_crash_init`. A signal that already has a
  handler (ASan's) is left alone, so `test_crash_report` checks the fault cases only in the
  release build (`make test-release`). Every thread the tree makes names itself with
  `hw_sys_thread_begin` (which also gives it the alternate stack that lets a stack overflow be
  reported) and gives it back with `hw_sys_thread_end`, because a sanitizer unmaps whatever
  alternate stack a thread has when it ends. A new thread does both.
- **Stop signals are taken on a thread** (`hw_sys_stop_signals`, beside `hw_sys_user_signals`),
  so that a drain can lock and post; the plain handler (`on_signal`) remains only where that is
  not possible (Windows). Each signal thread blocks every asynchronous signal it does not wait
  for, since the first one is made before the second has blocked its pair.
- **The drain** (`hw_server_drain`, `drain-timeout-s`) closes every listener at once (accepting
  first what the kernel had queued), refuses new WebTransport handshakes, closes a connection
  with no streams once its client is `DRAIN_IDLE_MS` quiet, and leaves one with streams alone:
  a drain never closes a stream that is relaying before the deadline, and never refuses a
  CONNECT on a connection it kept. At the deadline everything left is closed (1001 only where
  nothing is queued, since `ws_fail` writes past `wbuf`), and the maintenance thread stops the
  server `DRAIN_GRACE_MS` after it whatever a worker did. `test_drain` and `test_drain_deadline`
  hold it.
- **The cgroup's memory** (`hw_sys_memory`): at start, under a `memory.max`, `server-queue-max`
  is held to half of it (`server_memory_fit`, logged), because the kernel's OOM killer arriving
  before the budget pauses anyone closes every client at once. `/stats` `memory` shows the charge,
  the cap and the budget in force.

## WebTransport (do not regress)

`webtransport` (off by default) opens a UDP listener beside the TCP one, on the same port number
unless `webtransport-port` says otherwise, where a browser's `new WebTransport(url)` gets Wisp
over HTTP/3 (docs/webtransport.md is the design). The stack is sans-IO and in layers, each with
its own unit test: `src/common/sha256.c`, `aead.c`, `x25519.c`, `p256.c`, `cert.c`, then
`src/quic/tls13.c`, `quic_wire.c`, `quic*.c`, `webtransport.c` with `h3.c` and `qpack.c`. The
server's part is `src/server/wt_listener.c` (sockets, sessions, certificates) and a WebTransport
branch in `conn.c`; the client library's is `src/client/wt_client.c`.

- **One hw_conn, the same Wisp.** An admitted session gets an `hw_conn` with no socket
  (`c->fd == -1`, `c->wt` set), and every packet goes through `handle_message` and
  `handle_packet` as a WebSocket message would. So the egress policy, the limiters, reputation,
  the Twisp gate and flow control are the WebSocket path's, at the same places in the code. A
  branch for WebTransport sits where a frame meets the transport (`conn_send_packet`,
  `conn_send_data`, `conn_flush`, `conn_queued`, `conn_apply_events`, `ws_fail`, `conn_close`)
  and nowhere else; the WebSocket path through them is unchanged and must stay so (the loopback
  bench before and after).
- **What replaces the socket.** `hw_wt_queued` stands in for `wbuf` in `conn_queued`, so
  `ws-write-high-water` pauses the remotes exactly as for a WebSocket. It counts what is not sent
  yet (`hw_quic_unsent`), never what is in flight, as `wbuf` never counts the kernel's: BBR's
  window is two BDPs, and counting it paused the remotes whenever the window was full. What QUIC
  may hold is that mark plus `WT_INFLIGHT_MAX` (32 MiB, two BDPs of a gigabit at 138 ms) for the
  bytes in flight, the kernel's send buffer on a WebSocket: the mark alone capped a session at
  2 MiB in flight, 120 Mbit/s on the edge's path; `conn_reads_stopped`
  becomes `hw_wt_pause` (no QUIC credit for the client) in `conn_apply_events`. A WebTransport
  connection never splices (`conn_splice_data` refuses, `stream_read` never sets `s->bulk` for
  it): its bytes are copied into QUIC's send buffer anyway, and sealed from there straight into
  each packet (`hw_aes128gcm_seal_pieces`). `test_stalled_reader` in
  `test_e2e_wt` holds the bound; it fails if `conn_queued` ignores the session.
- **Datagrams carry UDP DATA only.** Toward the client, DATA for a UDP stream goes as a datagram
  when it fits (`unreliable = 1`), everything else on the Wisp stream. From the client, a datagram
  is acted on only when it is DATA for an open UDP stream after the handshake
  (`conn_wt_packet`); anything else is dropped and counted (`wt_dropped`). A CONNECT, CLOSE or
  TCP DATA must never be taken from a datagram: it can be lost or reordered.
- **Admission at the CONNECT, in `http_process` order.** `conn_wt_admit` runs the origin list
  (403), then `conn_admit` (per-IP connect rate 429, reputation 403, per-IP gauge 429, the
  semaphore 503), shared with `http_process`; v2 iff `wt-available-protocols` is present and
  `enable-v2` is on, and `wt-protocol` echoes its first member. The client's address is the UDP
  peer's. **No proxy header is read on this listener**, whatever `trusted-proxies` says: nothing
  proxies UDP to it. A refused CONNECT's answer is delivered before the connection closes
  (`WT_REFUSE_MS`), or a browser sees a QUIC error instead of the status.
- **Nothing is charged to an address before it is validated.** A UDP source address is a claim
  until the handshake completes or an Initial returns a Retry token. Until then the only costs are
  the per-worker and per-address handshake caps (`webtransport-max-handshakes`,
  `WT_HS_PER_ADDR`), a 10 s expiry, and a Retry past `webtransport-retry-threshold`; the per-IP
  limiters run at the CONNECT, after validation. Version negotiation and Retry answer only
  datagrams of 1200 bytes or more and a stateless reset is shorter than what it answers
  (quic_wire.c), so the listener never amplifies. Do not move a limiter before the handshake.
- **Steering, and one thread per session.** Every connection ID the server issues starts with
  its worker's index, and `hw_sys_udp_steer` attaches a reuseport CBPF program that picks the
  socket by that byte (short header byte 1, long header byte 6), falling back to the kernel's
  hash for anything else (a client's first Initial, a runt). So every datagram of a connection
  reaches the worker that owns it, and a session, its `hw_quic_conn`, `hw_wt` and `hw_conn` are
  touched by that worker alone. Where steering is missing (macOS, Windows, one worker, a failed
  attach) there is one socket, on worker 0, never several unsteered ones: a client whose port
  changed would land on a worker that does not know it. `test_udp_steer` in `test_sys` holds the
  program and the fallback.
- **Never free inside the stack.** QUIC and `hw_wt` call back synchronously, and those callbacks
  reach `conn.c`, which may close. A session counts calls under way (`s->busy`); a close, a
  resume, a flush or a free asked for meanwhile marks it dirty, and `session_settle` does it after
  the call returns. `wt_conn_detach` is how `conn_close` lets go of the session; the session then
  closes the WebTransport session with the code `ws_fail` left (`c->wt_code`). Only
  `session_settle` and shutdown free a session.
- **Certificates.** Without `webtransport-cert`/`-key`, the maintenance thread makes a P-256 key
  and a self-signed certificate valid from an hour ago for 13 days at start and every 6 days
  (Chrome's `serverCertificateHashes` takes at most 14), and posts each worker its own copy, as
  `warp_publish` does. `GET /webtransport.json` on the TCP port lists the current and previous
  hashes (`Access-Control-Allow-Origin: *`, `no-store`), so a page that fetched it just before a
  rotation still connects. With operator files nothing rotates and no hash is listed; the key
  must be P-256 and match the leaf, or the server does not start. Operator files are re-read when
  they change (`wt_cert_watch`: once neither has changed for one look, with the checks made at
  start, kept only if they pass), for new sessions only. With `webtransport-cert-dir`, the
  client's SNI picks a `<host>.pem` (chain and key in one file) from a table the maintenance
  thread rebuilds when the directory changes and shares between the workers by reference
  (`wt_hosts`, `hosts_swap_task`; immutable, freed by its last reference); any other name gets
  the certificate above. `webtransport-path` rules (`hw_wt_route_match`) admit a session only on
  the paths and hosts they name, 404 otherwise, before `conn_wt_new`; the value may hold a gate
  key and is never logged. A request that is not a CONNECT is 421 with `alt-svc: clear`, so a
  page load sent here by a CDN's cached alternative service goes back to TCP.
- **Congestion control is BBR** (`webtransport-congestion-control`, `bbr` by default, `newreno`
  the fallback; `quic_recovery.c`), because the edge path loses about 0.3% at random and NewReno
  halved its window at each loss: 4 Mbit/s where the same path's TCP, BBR in the kernel, did 30.
  A loss never moves BBR's window; delivery rate samples do, and those taken while the sender had
  nothing to send (`hw_qc_cc_app_limited` in `output`) only ever raise the estimate. A stream
  waiting for room (`blk_head`: the send buffer or the peer's credit) is not "nothing to send":
  marked so, a bulk download behind a full buffer never left startup and paced at 2.89 times the
  path (`test_bbr_buffer_limited`). PROBE_RTT counts as app-limited until what was in flight is
  delivered, as in Linux, or its four-packet sample replaced a stale estimate whole and the rate
  fell to nothing for seconds (`test_bbr_probe_rtt_stale`). The min RTT of BBR's
  model is never under 1 ms, the timers' tick: at 0 a loopback window was 4 packets and a 400 MiB/s
  bench ran at 5. But the stack's clock is in microseconds (`hw_quic_*_us`, which the listener and
  the client call): on a clock of milliseconds a rate sample over 30 ms is known to 3%, the max
  filter kept the high ones, and the sender paced 3% over the path, a standing queue that lost 5 to
  8% of the packets behind a 5 ms buffer (`test_bbr_clock_tick`). A rate sample is judged against
  the RTT as measured (`min_rtt_raw`), never the floored one, or a path shorter than a tick keeps
  only the samples that spanned a stall (`test_bbr_sub_tick_rtt`). `test_bbr_*` in `test_quic` run
  it on a simulated lossy path, beside NewReno.
  `bbr2` (selectable, not the default) is that model with version 3's answer to loss, for a
  shallow buffer, where version 1 lost 3.5% of its packets and `bbr2` 0.5% at the same rate: a
  round whose loss passes 2% of its flight (and 3 packets) ends startup and a probe and caps the
  window at `inflight_hi`; PROBE_BW is DOWN, CRUISE, REFILL, UP. Loss under 2% must change
  nothing (the edge's 0.3%), which is why loss is judged once per round by its sum, never at each
  loss as the draft does, and why the short-term bounds (`bw_lo`, `inflight_lo`) answer only two
  rounds of too much loss in a row: either way the draft's form kept 79 to 81% of a path at 1%
  random loss, this keeps 95%. A newcomer on a path that another session already fills gets
  room through three changes from the draft (docs/webtransport.md):
  - a probe that found room is followed by another a few rounds later;
  - PROBE_RTT does not restart the wait for the next probe;
  - another flow's overflow cuts this one's flight. That overflow is two rounds of too much loss
    among packets sent since its own probe, with a queue standing.
  Without them the newcomer held 0.13 to 0.26 of the path for 10 s or more. The queue test
  keeps random loss from triggering the cut. Every mechanism has a `test_bbr2_*` that fails
  without it (`shallow_buffer`, `random_loss`, `startup_loss`, `capacity_drop`, `app_limited`,
  `fairness`, `stack`). The v1 rules above (app-limited samples, `blk_head`, the clock, the
  floor) hold for it too.
  Every datagram also carries DF (`hw_sys_udp_no_fragment`): a probe the path cannot carry must be
  lost, never sent in fragments that every later packet is then sent in too.
- **The pacer releases a few datagrams at a time.** A burst used to be two milliseconds of the
  rate (the timers' tick), 250 KB back to back at a gigabit, more than a browser's UDP receive
  buffer (`rmem_max`, 208 KiB on a stock Linux): Chrome's receive buffer errors were the server's
  losses. Now QUIC's deadline is in microseconds (`hw_quic_timeout_us`), the listener arms it as
  a microsecond timer (`session_arm`, rounded up to a 50 us grid so a worker's sessions share
  wakeups) and the client waits for it with `hw_sys_poll_us`, and both tell the pacer how late
  their timers fire (`timer_tick_us`, 100 us, or the loop's resolution when it is coarser). A
  burst is two ticks of the rate, 2 to `HW_QC_PACER_BURST_MAX` (32) datagrams, with the tick
  enlarged by measured timer lateness (`hw_qc_pacer_on_late`) when the host is busy. A held-back
  sender wakes when the bucket is a tick short of full (`hw_qc_pacer_next`), so late scheduling
  does not collapse BBR's rate estimate: `test_pacer_fine_tick` and `test_bbr_late_timers` hold
  the idle burst bound and recovery under CPU contention. A
  GSO write never holds two releases (`run_start`, `test_udp_run_start`), or the kernel would
  send the spaced releases back to back. The initial window still goes at once (no RTT yet). The
  cost is wakeups: 4 to 8% more server CPU at 440 Mbit/s, 4 to 6% fewer bytes per CPU second on
  the loopback echo (docs/webtransport.md has the numbers). `SO_TXTIME`/fq is not used: it needs
  `fq` on the egress device, the edges' UDP leaves through WARP devices that do not carry a
  departure time, and a GSO write has only one; nothing may depend on it.
- **Lanes and the server-opened stream** (docs/webtransport.md has the rules). A session may
  ride up to `webtransport-lanes` bidirectional streams, each after the first opened with a LANE
  packet (`0xE1`); a Wisp stream stays on the lane its CONNECT came on and the server answers it
  there. Any lane ending ends the connection. `hw_wt` delivers nothing but lane 0's INFO (a
  server-opened session) or lane 0 (a client-opened v2 one) until `handshake_done` calls
  `wt_conn_release`; what arrives meanwhile is held uncredited, never dropped. On a server-opened
  lane 0 the client's first packet must be INFO, or CLOSE `0x04`. Backpressure is per lane
  (`conn_wt_lane_marks`): a lane past `ws-write-high-water` unsent pauses its own streams'
  remotes (`conn_stream_paused`), and lanes x the mark pauses them all; reads from the client and
  in-flight bytes stay session-wide. `test_lane_backpressure` holds it, `test_old_clients` holds
  the clients that ask for neither.
- **The idle timeout is mandatory** (`webtransport-idle-timeout-s`, 1 to 3600), and the server
  sends a keepalive after 20 s without sending (divide's conntrack forgets a UDP flow at 30 s).
- **A session ends promptly, whoever ends it.** Chrome never sends CONNECTION_CLOSE and goes
  silent once a session is over (measured on Chrome 157), so the server closes the QUIC
  connection itself: when the client's capsule or FIN ends the session, and when the client ends
  its Wisp stream (the WebSocket EOF case: the session closes with code 0 once every held packet
  is handed over). After the server's own capsule, `WT_CLOSE_MS` (3 s) bounds a client that never
  answers, even one that keeps sending. The close goes capsule, then FIN, then nothing that could
  overtake it: Chrome reads a reset or STOP_SENDING before the capsule as "Connection lost.".
  The server's capsule waits for what is queued to be acknowledged (at most `WT_REFUSE_MS`):
  Chrome drops what a stream holds unread once it has the capsule, so a stream-0 CLOSE sent in
  the same flight never reached the page. That CLOSE's reason is also the capsule's code, with
  `hw_close_reason_str` as its reason. After the client's close, QUIC's CONNECTION_CLOSE (reason
  empty) waits likewise for the FIN on the CONNECT stream, or Chrome logs the session as failed.
  `test_wisp_stream_end`, `test_close_unanswered`, `test_client_close_then_silent`,
  `test_client_close_answered` and `test_server_stream_info_first` hold it. A stop ends every
  session too (`wt_worker_stop`, on the worker after its loop stopped, never from
  `hw_server_stop`, which must stay safe in a signal handler): capsule and FIN, then
  CONNECTION_CLOSE `WT_STOP_GAP_MS` later (Chrome reads the two arriving together as "Connection
  lost."), sent before the thread exits (`test_stop_closes_sessions`). A process that
  died is answered for by the next one's stateless resets, which a client believes only with the
  key the old one had: `webtransport-reset-key-file` (0600, one per server, never logged or
  shared) keeps it (`test_reset_key_file`).

## Web server and edge platform (do not regress)

The edge web server is documented in `docs/webserver.md`. Keep these invariants intact:

- **HTTP/1.1 parser and headers (`src/common/ws.c`, `src/server/hdr_norm.c`).** `hw_http_parse_request`
  initializes only scalar/head fields (never `memset` over the 271 KiB header table), rejects
  control bytes (`< 0x20` or `0x7f`) and truncation on the request line, validates method tokens
  via LUT, and requires `Host` on HTTP/1.1 (RFC 9112 Section 3.2). `hw_hdr_normalize_http1_head`
  slices pointers into `raw_head` without a large stack table and strips `Server` and duplicate
  singletons.
- **Static sites, L1 asset cache, prebake and git-sync (`site.c`, `asset_cache.c`, `bake.c`,
  `git_sync.c`).** `site.c` keeps `root_fd` open, enforces `openat` + `O_NOFOLLOW` containment,
  blocks dotfiles except top-level `/.well-known/`, and checks `deny_globs` case-insensitively on
  the final resolved `rel_path` inside `open_with_precompress` (after `/index.html` and `.html`
  clean-URL expansion). `hw_asset_cache` is 16-way sharded and wired into both HTTP/1.1 (`conn.c`)
  and HTTP/3 (`wt_listener.c`) for files up to 256 KiB, purged by `git_sync` on deploy. `conn.c`
  calls `conn_flush` before `conn_apply_events` on synchronous HTTP replies and sets `HW_MSG_MORE`
  before `sendfile()`.
- **Reverse proxy framing and pooling (`rproxy.c`, `upstream.c`).** `hw_upstream_format_request`
  never strips `Content-Length`, `Transfer-Encoding` or `Host` even when nominated in `Connection:`.
  Upgrade requests carrying `Content-Length` or `Transfer-Encoding` are rejected with 400, client
  bytes are held until upstream confirms `101 Switching Protocols`, and upgrade fds are never
  returned to `ka_pool`. `rproxy_track_resp_body` returns the exact framed byte count so trailing
  unframed bytes past `Content-Length` or `0\r\n\r\n` are never forwarded onto keep-alive clients.
- **TLS bridge, ACME and BYOD (`tls_edge_bridge.c`, `tls_tcp.c`, `acme_client.c`,
  `byod_router.c`).** `tls_edge_bridge` runs multi-worker `SO_REUSEPORT` epoll threads, caches
  event masks, strips client `X-Real-IP`, `X-Forwarded-For`, `Forwarded`, `True-Client-IP` and
  (for non-Cloudflare peers) `CF-Connecting-IP`, and stamps verified `X-Real-IP` + `X-Forwarded-For`.
  Port 80 `/speedtest/` rejects `..`/`%2e`/`%2f`/`\\` and forces `Connection: close`. `tls_tcp.c`
  enforces `client_verify = 1` by default on outbound HTTPS upstreams and restricts TLS 1.2 to
  ECDHE+AEAD suites. `byod_router.c` uses `hw_sys_random()` DNS TXIDs on a connected UDP socket,
  and `acme_client.c` caches ineligible SNIs in a bounded negative cache so floods cannot evict
  valid domains.
- **Fused app modules, V8 host and `/_hw/` control API (`app_registry.c`, `src/apps/*`,
  `stomp_edge.c`, `js_host.c`, `plugins/hw-v8`, `runtime_ctrl.c`).** `app_registry.c` percent-decodes
  and canonicalizes paths before mount matching and `mod->on_http`. Built-in modules (`vault`,
  `wispbaby`, `stomp`, `powermouse`, `holyunblocker`, `estrogen_gate`) and `libhw_<name>.so`
  plugins share the server's Redis/Postgres pools. `/_hw/` requires both loopback `peer_addr` and
  loopback `c->ip` with no forwarding headers present, plus the Bearer token.

## Verification before you hand work off

- `make test` (Debug, ASan + UBSan) and `make test-release` both pass. If your machine's GCC has
  no sanitizer runtime, `make build CC=clang` after `rm -rf build/debug`; CI runs both compilers.
- `make check-format` is clean. Run `make format` first; do not hand-indent.
- `make tidy` adds no warnings. It needs the Debug compile database (`make build` creates it).
- If you touched the protocol path (`conn.c`, `stream.c`, `wisp.c`, `ws.c`, `client.c`), run the
  e2e binary several times in a row (`for i in 1 2 3 4 5; do build/debug/test_e2e; done`): the
  suite is deterministic but timing-sensitive bugs show up as flakes, not failures.
- If you touched the data path, run the real binaries against each other once:
  `build/release/holywisp --port 6001 --allow-loopback --allow-direct-ip` and
  `build/release/holywisp-client --bench 268435456 127.0.0.1 <echo port>` against any TCP echo
  service. Throughput on loopback should be hundreds of MiB/s; a drop to tens is a regression.
- If you touched a limiter, a timeout, backpressure or anything else a hostile client leans on,
  run `test_abuse` several times (`for i in 1 2 3 4 5; do build/debug/test_abuse || break; done`).
  It holds the cases that were found by attacking the server: a client that never reads, a remote
  that resets while paused (it measures the server's CPU time), the per-IP caps, the origin
  list, bandwidth on downloads, hostile host bytes, raw CONNECTs, passwords on and off the loop.
  A fix for an abuse case is not done until this file fails without it.
- If you touched `wt_listener.c`, the WebTransport branches of `conn.c`, `wt_client.c` or any
  layer of the stack, run `test_e2e_wt` several times
  (`for i in 1 2 3 4 5; do build/debug/test_e2e_wt || break; done`), and once by hand
  `node tests/wt_interop.mjs build/release/holywisp`: `curl --http3-only` gets its 421, and
  headless Chrome goes through `/webtransport.json` to a pinned session, a TCP echo, a UDP echo
  by datagram and a v2 session (each skipped when the tool is missing; nothing in CI runs it).
  A WebTransport throughput figure is
  `holywisp-client -s https://127.0.0.1:<port>/ --insecure --bench 268435456 127.0.0.1 <echo port>`.
- If you touched the proxy path, run `test_security` several times (it starts real SOCKS5 and HTTP
  CONNECT proxies in-process): `for i in $(seq 1 20); do build/debug/test_security || break; done`.
  A service a test runs on a thread of its own closes its listener on that thread (`accept_loop`):
  closed from the case, the descriptor's number went to the next case's server while the thread
  was still between two accepts, and it took that case's connections, about one run in 260.
- If you added or renamed a config key or CLI flag: `src/server/config.c` (parser and `--help`
  text), `README.md` (the table), `holywisp.conf.example`, `deploy/holywisp.conf` and this file's
  relevant section if it changes behaviour.
- If a user would notice the change (a key, a flag, a default, a `/stats` field, a config the
  server now refuses, a client or wrapper API), add a line under "Unreleased" in `CHANGELOG.md`.
  Anything that can make a working setup fail after an upgrade goes under "Check before
  upgrading".
- If you added a public function: it is declared in exactly one `include/holywisp/*.h`, has a
  contract comment, and a unit test exercises it.
- If you touched `node/`, or added, renamed or changed the meaning of a config key: `make npm-test`.
  The wrapper turns its options into `holywisp` flags (`node/src/config.ts`) and passes its own
  values for the real-IP keys, so a key that changes here changes there, in `node/README.md`'s
  table and in `tests/config.test.mjs`. The wrapper's rule for client addresses is a security
  invariant: `route()` drops every trusted header that arrives from a peer outside
  `trustedProxies` and writes the socket's peer address itself. Do not forward them unfiltered.
  Its own headers go first in the head it writes, with the secret of this start
  (`trusted-proxy-secret`, generated per start, passed in the 0600 file, never in argv), and a
  copy of the secret header from the client is dropped: the server believes proxy headers from
  127.0.0.1 only with that secret, so another local process cannot name a client. A socket with
  no peer address at all (a front on a Unix socket) counts as 127.0.0.1 and says so once in the
  log; one whose address does not parse is refused. The binary and the wrapper change together
  here: after touching either side of that exchange, `make npm` before `make npm-test`.
- If you touched `loop.c`, a loop backend, `sys.h` or any of its halves, or `src/compat/win32`:
  nothing here runs macOS, so `make npm` is the local check that both macOS targets still compile
  with `-Werror` (zig cross-builds them); the `macOS` job in `build.yml` is where that code
  executes, under the sanitizers. Windows can be run here: `make test-windows` cross-builds the tree
  with zig and runs every test under Wine (a real Winsock, but not Windows; the `Windows / tests`
  job runs the same binaries on the real thing). The compat layer makes Winsock keep POSIX's
  promises where the server's correctness rests on them, and those must stay: a non-blocking send
  takes at most one send buffer and reports the rest unsent (Winsock would take all of it, and
  the CONTINUE that is held while bytes are queued would never be held), a blocking send returns
  when the peer has taken all but a send buffer (Winsock returns at once with the whole write
  buffered, and nothing that waits for its peer would wait), a non-blocking accept never waits
  (workers woken for one connection race inside Winsock's, and the loser sat there deaf; they go
  one at a time), a failed connect is an
  error event (`select`'s third set; `WSAPoll` loses it on older Windows), and a descriptor is a
  small int that `close` accepts. A backend must keep what `loop_backend.h` promises (level-triggered readiness,
  the generation carried with every event, a wait that never ends before its timeout, rounded up
  where the kernel waits in milliseconds and `hw_poller_resolution_us` saying so) and report a
  failed connect as an error event:
  `stream_io_cb` treats `HW_EV_ERROR` as failure even when `SO_ERROR` reads clean, because kqueue
  carries the error in the event.
- If you touched the release build flags or added a platform: `make npm` (needs zig) and run the
  wrapper's tests with the packaged binary (`cd node && node --test tests/*.test.mjs`).
- The wrapper's hold on its server is two things, and both are tested in `node/tests`: it starts a
  server that exited unasked again (`autoRestart`, backing off from 100 ms to 5 s, cancelled by
  `stop()` and `kill()`), and it gives the server a pipe as stdin with `stop-on-stdin-eof`, which
  is what ends the server when Node is killed outright and what `stop()` uses on Windows, where
  there is no SIGTERM. Never spawn it with an inherited or ignored stdin: `/dev/null` is at end of
  file from the start, and the server would stop as soon as it was up.
- Release builds carry `HW_HARDEN` (stack protector everywhere but Windows; FORTIFY, PIE and
  full RELRO on Linux). It is off under the sanitizers and must not cost the data path: if a
  bench row moves, find the flag, do not drop the option. `holywisp -s reload` sends SIGHUP, which
  re-reads the nginx-style config, site manifests, app modules and V8 isolates and swaps them in
  without dropping active connections; other `KEY = VALUE` changes take a restart. SIGUSR1 and
  SIGUSR2 move
  the log level one step (`on_user_signal` in `main.c`); they are taken by `sigwait` on a thread
  of their own (`hw_sys_user_signals`), blocked before `hw_server_new` makes any other thread, so
  no thread is ever interrupted for them and a Twisp command gets them unblocked again. SIGTERM
  and SIGINT are taken the same way (`hw_sys_stop_signals`, `on_stop_signal`): the first drains
  with `drain-timeout-s`, a second stops at once.
- If you touched packaging or the unit: `bash deploy/package.sh all` builds all four packages, and
  `systemd-analyze security --offline=true deploy/systemd/holywisp.service` must still rate "OK"
  (~1.3). Never lower the sandbox to work around a bug; fix the bug. `holywisp-client` is the
  client and nothing else: no maintainer scripts, no user, no unit, no config (the release
  workflow installs it alone on a clean system and fails if any of those appear). Until 0.5.3-2
  the client's binary was in `holywisp`, and the client package takes it over with `Replaces`
  (rpm: `Conflicts`). The .deb has no `Breaks`, because apt satisfies one by removing the older
  server, and installing a client must never remove a server. A packaging-only change raises
  `pkg_release` in `package.sh`.

## Repository layout

| Path | What it is |
| --- | --- |
| `include/holywisp/hw.h` | Project macros, `HW_ERR_*`, `hw_now_ms`. Included by everything. |
| `include/holywisp/buf.h`, `src/common/buf.c` | Growable byte buffer with a read cursor; every queue in the server is one. |
| `include/holywisp/loop.h`, `src/common/loop.c` | The event loop: fds with generations, timer heap, thread-safe post. |
| `src/common/loop_backend.h`, `loop_epoll.c`, `loop_kqueue.c`, `loop_select.c` | The kernel half of the loop: readiness for a set of fds, on epoll (Linux), kqueue (macOS) and Winsock's select (Windows). |
| `include/holywisp/sys.h`, `src/common/sys_linux.c`, `sys_linux_crypt.c`, `sys_darwin.c`, `sys_win32.c` | Every call the kernels disagree on: sockets that never raise SIGPIPE, the extra listeners, relay pipes and splice, keepalive, the reset close, socket marks, crypt, the pseudo-terminal, random bytes fit for keys, a poll in microseconds, the operator's two signals and the two that stop it, thread names and crash reports, the cgroup's memory. |
| `src/compat/win32/` | Windows only. `include/`: the POSIX headers Windows lacks or falls short of (`sys/socket.h`, `poll.h`, `unistd.h`, `fcntl.h`, `signal.h`, ...). `posix.c`: what they declare, over Winsock, with a descriptor table and errno. `hw_w32.h`: what the three Windows files share. |
| `include/holywisp/net.h`, `src/common/net.c`, `src/common/resolver.c` | Sockets, address parsing and classification, the getaddrinfo thread pool. |
| `include/holywisp/ws.h`, `src/common/ws.c` | WebSocket framing, masking, HTTP upgrade request/response parsing. |
| `include/holywisp/wisp.h`, `src/common/wisp.c` | Wisp packet codec and constants. The wire format lives here and nowhere else. |
| `include/holywisp/map.h`, `src/common/map.c` | `uint32_t -> void *` open-addressing map (stream id to stream). |
| `include/holywisp/sha1.h`, `base64.h` | Only for `Sec-WebSocket-Accept`. |
| `include/holywisp/sha256.h`, `aead.h`, `ecc.h`, `cert.h`, `src/common/sha256.c`, `aead.c`, `x25519.c`, `p256.c`, `cert.c` | The cryptography under TLS 1.3 for WebTransport: SHA-256 and HKDF, AES-128-GCM and ChaCha20-Poly1305, X25519 and P-256, X.509 and PEM for the certificate. |
| `include/holywisp/tls13.h`, `quic.h`, `webtransport.h`, `src/quic/` | The WebTransport stack, sans-IO: TLS 1.3 (`tls13.c`), QUIC v1 (`quic_wire.c` packets and protection, `quic.c` connections, `quic_frame.c`, `quic_recovery.c`, `quic_stream.c`), HTTP/3, QPACK and WebTransport with Wisp on the session (`webtransport.c`, `h3.c`, `qpack.c`). |
| `include/holywisp/warp.h`, `src/common/warp.c`, `blake2b.h`, `blake2b.c` | UDP and TCP on WARP: the edge router's site key, score and tunnel choice, the state file's reader, the mark list. |
| `include/holywisp/log.h`, `src/common/log.c` | Levelled logging, one `write(2)` per line. |
| `include/holywisp/server.h` | Public server API: config struct, new/start/stop/free, stats. |
| `src/server/internal.h` | `hw_server`, `hw_worker`, `hw_conn`, `hw_stream` and the functions conn.c/stream.c share. |
| `src/server/server.c` | Config defaults, listeners, worker threads, lifecycle, stats. |
| `src/server/conn.c` | One client: HTTP upgrade, WebSocket frames, Wisp dispatch, write queue, backpressure. |
| `src/server/stream.c` | One relayed TCP/UDP stream: resolve, connect with fallback, both data directions. |
| `src/server/stats.c` | `GET /stats`: `hw_server_stats` and every worker's `hw_stats_worker` as JSON, fields only ever added. |
| `src/server/egress.c` | The allow/deny decision for a remote address (address class only). |
| `src/server/proxy.c` | Upstream SOCKS5 / HTTP CONNECT handshake, driven on the stream socket. |
| `src/server/auth.c` | Hashed-password checks on two threads of their own, answered on the loop that asked. |
| `src/server/twisp.c` | PTY terminal streams: shell-split the command, `hw_sys_pty_spawn`, relay the master. |
| `src/server/wt_listener.c` | The WebTransport listener: steered UDP sockets, Retry and the handshake caps, sessions on the worker loops and their `hw_conn`, HTTP/3 static/app serving, the rotating certificate and `/webtransport.json`. |
| `src/server/nginx_conf.c`, `site.c`, `asset_cache.c`, `cdn_cache.c`, `hdr_norm.c` | Nginx/OpenResty config parser, static site serving (`openat` containment, precompressed sidecars, `deny_globs`), 16-shard L1 asset cache, CDN cache and pointer-slice header normalization. |
| `src/server/rproxy.c`, `upstream.c`, `tls_tcp.c`, `tls_edge_bridge.c`, `redis_cert.c`, `acme_client.c`, `stream_sni.c` | Reverse proxy with keep-alive pooling and HMR pass-through, OpenSSL TLS 1.2/1.3 SNI context, multi-worker `SO_REUSEPORT` TCP edge bridge, Redis cert cache, ACME HTTP-01 client and SNI passthrough. |
| `src/server/bake.c`, `bundler.c`, `tsx.c`, `git_sync.c`, `worktree_watch.c`, `nextjs.c`, `js_host.c` | Frontend prebake pipeline, native TS/JSX/CSS bundler, 1-line GitHub/Git auto-bake sync, worktree watcher, Next.js runtime and V8 plugin host. |
| `src/server/cf_ips.c`, `byod_router.c`, `dos_shield.c`, `reviq.c`, `vendor_assets.c`, `stomp_edge.c`, `runtime_ctrl.c`, `app_registry.c`, `app_pools.c` | Cloudflare real-IP trust, BYOD `linkroute:v1` router, DoS shield, Rev.IQ injection, vendored proxy assets, `stomp-edge` C-ABI v1 handoffs, `/_hw/` control plane and fused app registry. |
| `src/apps/` | Built-in fused C11 app modules (`use <app>;`): `vault` (Bitwarden/WebAuthn/Orgs/SignalR), `wispbaby`, `stomp`, `powermouse`, `holyunblocker`, `estrogen_gate`. |
| `plugins/hw-v8/` | Out-of-tree Rust V8 isolate plugin (`libhw_v8.so`) with pre-baked warm startup heap snapshots. |
| `src/server/config.c`, `config.h` | `key = value` file and `--flag` parsing, `--help`, validation. |
| `src/server/main.c` | The `holywisp` binary: parse, run, drain or stop on SIGINT/SIGTERM, or (`stop-on-stdin-eof`) stop when stdin closes; SIGUSR1/SIGUSR2 move the log level; crash reports on. |
| `include/holywisp/limits.h`, `src/common/limits.c` | Fixed-window rate counter, semaphore, per-key gauge, token-bucket bandwidth, SYN-signature ring. |
| `include/holywisp/reputation.h`, `src/common/reputation.c` | Per-IP / per-dest scoring, tiers, decay, JSON persistence. |
| `include/holywisp/filter.h`, `src/common/filter.c` | Host/port allow-block lists, CIDR match, real-client-IP from proxy headers. |
| `include/holywisp/dns.h`, `src/common/dns.c` | Built-in A/AAAA DNS client and the shared result cache. |
| `include/holywisp/smap.h`, `src/common/smap.c` | String-keyed open-addressing map used by the limiters, reputation and DNS cache; SipHash under a per-process random key. |
| `include/holywisp/client.h`, `src/client/client.c` | Blocking client library: connect, open, send, poll, read_exact. |
| `src/client/wt_client.c`, `wt_client.h` | The client library's WebTransport transport (`hw_client_opts.webtransport`): QUIC on a connected UDP socket, the CONNECT, Wisp packets in order with a bounded queue. |
| `src/client/main.c` | `holywisp-client`: stdin/stdout relay and `--bench`, over `ws://` or (`https://`, `--pin`) WebTransport. |
| `tests/test.h` | `CHECK`, `CHECK_EQ`, `CHECK_STR`, `RUN`. The entire test framework. |
| `tests/test_e2e.c`, `tests/test_security.c` | End-to-end: real server + real services + real client. The reference for the APIs. |
| `tests/test_e2e_wt.c`, `tests/wt_interop.mjs` | End-to-end over WebTransport with the real client; the manual check against curl's HTTP/3 and headless Chrome. |
| `tests/test_warp.c`, `tests/warp_vectors.h`, `tests/gen_warp_vectors.py` | The WARP tunnel choice against vectors generated from `edge-router.py`. |
| `tests/test_udp_warp.c` | The state file as the server tracks it, and UDP and TCP streams marked, unmarked and refused. |
| `tests/test_abuse.c` | End-to-end from the attacker's side: each case is something a hostile client or remote did to the server before it was fixed. |
| `tests/test_client.c`, `tests/test_log.c` | The client library against servers that misbehave; log lines that hold client bytes. |
| `node/src/index.ts` | The npm package's `holyWisp` class: spawn, readiness, `route()`, stop, orphan cleanup. |
| `node/src/config.ts` | wispurr-shaped options to `holywisp` flags; secrets go to a 0600 file, not argv. |
| `node/src/vite.ts`, `logger.ts`, `path.ts` | Vite plugin, log relay, where the platform's binary lives. |
| `node/scripts/build.mjs` | `make npm`: static binaries per platform via zig, `tsc`, licence copy. A prerelease in `package.json`'s version becomes the suffix `holywisp --version` prints. |
| `node/scripts/nightly-version.mjs` | The version a nightly of HEAD publishes as. |
| `bench/` | The Wisp relay harness (`run.py`, `charts.py`, `echo.c`, `pump.c`, `configs/`), the HTTP/HTTPS web server harness (`http_bench.py`, `http_charts.py`), published results (`RESULTS.md`, `results/http/results.json`) and light/dark `charts/`; `make bench`. |
| `examples/wisp-webclient.html` | The browser client, embedded into the server at build time (`CMakeLists.txt`) and served on `GET /` with `serve-webclient`. |
| `node/tests/` | `node --test` suites: option mapping, and the wrapper against the real server. |
| `cmake/zig-toolchain.cmake` | CMake toolchain for `zig cc` cross builds (Linux musl static, macOS, Windows). |
| `deploy/systemd/holywisp.service` | The hardened unit (the sandbox is load-bearing; see "Security suite"). |
| `deploy/holywisp.conf` | The installed default config (loopback bind, reputation store under /var/lib). |
| `deploy/debian/`, `deploy/rpm/holywisp.spec` | Debian maintainer scripts and the RPM spec. |
| `deploy/package.sh` | Builds two `.deb`s (dpkg-deb) and two `.rpm`s (rpmbuild) into `build/packages/`: `holywisp`, the server as a service, and `holywisp-client`, the client alone. |
| `CMakeLists.txt`, `CMakePresets.json`, `Makefile` | CMake compiles; the Makefile is the one entry point (`make help`). |
| `.clang-format`, `.clang-tidy`, `.editorconfig` | Enforcement of `STYLE.md`. |
| `.github/workflows/build.yml` | GCC + Clang, Debug + Release, ctest, clang-tidy, binary smoke; macOS; the Windows cross build and its tests on Windows; the npm package installed and tested on every platform it carries. |
| `.github/workflows/format.yml` | clang-format drift: auto-fix commit on `master`, failing check on PRs. |
| `.github/workflows/release.yml` | Rolling `latest` release: prebuilt binaries plus the `.deb`, the `.rpm` and the npm tarball, one build per push; `npm publish` for a `v*` tag, whose release notes are its `CHANGELOG.md` section. |
| `.github/workflows/nightly.yml` | `holywisp@nightly` on npm, nightly and on dispatch: waits for `Build` on the commit, builds the tarball once, runs it on every platform it carries, publishes that file. Only its `publish` job holds the OIDC identity, and it runs nothing from the tree. |

## Benchmarks mirror rule

- Keep `BENCHMARKS.md` at the repo root mirrored with the `## Benchmarks` section in `README.md`.
- `holywisp pm-build` automatically reads `<repo>/BENCHMARKS.md` (falling back to `bench/RESULTS.md`, `bench/README.md`, or `README.md`'s `## Benchmarks` section) and collects `bench/charts/*.png` into each package's `#benchmarks` tab and gallery on `https://pm.eli.gift/`.
- Whenever you add or update benchmark numbers in either file, mirror the change to the other in the same commit.

## Hand-off

End every piece of work with: what changed (files and behaviour), what you ran and its result
(the tail of `make test`, the bench number if you touched the data path), and anything left undone
or deliberately out of scope. If anything is uncommitted, say so; do not commit to tidy up.
