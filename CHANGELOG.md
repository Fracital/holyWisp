# Changelog

What changed for people who run holyWisp, use its client, or embed the npm package. Every
version's section is also the notes of its GitHub release (`release.yml` reads the section headed
by the tag's version). The commit messages have the reasons and the measurements behind each item;
for versions before 0.5.4 they are the only history.

Add to "Unreleased" as you change something a user would notice. Cutting a release renames that
heading to the version and the date.

## v0.5.15 (2026-12-25)

- Bumped `CMakeLists.txt` `PROJECT_VERSION` to `0.5.15` so release binaries match the release tag
  and pass `install.sh`'s version-vs-release guard.

## v0.5.14 (2026-12-25)

- Fixed `http_serve_site` (`src/server/conn.c`) so mounted in-process C11 app modules (`site->apps`)
  run before `HW_ACTION_PROXY` reverse-proxy dispatch, letting pre-auth gates claim and reject
  requests while declining apps (`handled == 0`) fall through cleanly to `conn_start_rproxy`.
- Fixed `hw_cli_cmd_completion_install` (`src/mcp/hw_cli_tui.c`) Win32 unused-variable build error
  and `release.yml` archive member assertion `SIGPIPE` under `pipefail`.
- Fixed `install.sh` and `install.ps1` archive extraction: both now inspect the archive listing
  first (rejecting directories, absolute paths, and `..` traversal) and resolve canonical
  `holywisp-<platform>/holywisp` before falling back to flat archives, fixing installs against
  flat tarballs. Hardened `SHA256SUMS` parsing and added `PREFIX`/`--prefix` and `file://`
  support in `install.sh`.
- Added archive member assertions to `.github/workflows/release.yml` right after every `tar` and
  `zip` step so archive layout regressions fail the release build.
- Fixed `holywisp update` / `self-install` (`src/npm/self_update.c`) to resolve native assets for
  macOS (`darwin-x64`, `darwin-arm64`) and Windows (`win32-x64`, `win32-arm64`) in addition to
  Linux, and to locate the binary member from the archive listing while keeping SHA-256, native
  magic, ELF `DT_NEEDED`, version, non-downgrade, and atomic rollback checks intact.
- Wired authenticated Roblox assetdelivery session support (`src/apps/roblox_asset_auth.c`,
  `src/apps/roblox_web.c`) and Studio 0.578 parity updates (DraggerFramework-matched drag select,
  blue `#00a2ff` selection outlines, VIEW Selection Style mode switching, multi-id WASM selection
  in `src/studio_decomp/wasm_ui_driver.c`, Explorer/Properties/Toolbox/Command Bar parity).
- Virtual LAN (Wisp v2 extension `0xE6`, `vlan`, off by default): clients in one room of a relay
  get a vIP each in `vlan-prefix` (`10.66.0.0/16`), listen on TCP and UDP ports of it and open
  ordinary streams to each other through the relay, with no dial and no egress. A lobby open to
  all, named rooms open by default with an owner's whitelist, bans, kick and close, a pushed member
  and service list for server browsers, the same vIP for the same `client_key` across reconnects,
  and UDP broadcast and multicast fan-out, so game LAN discovery (Minecraft Java's `224.0.2.60:4445`,
  Bedrock's RakNet pings) works unchanged. Limits per member, room and client address are
  `vlan-*` keys; `/stats` has `vlan`. Wire format in docs/extensions.md.
- Fixed: a WebSocket client with UDP streams could crash a worker (SIGSEGV in the frame walk of
  the send queue) after a burst of datagrams went out whole on the zero-copy path, and could
  keep a worker walking garbage frame lengths instead. Broken by `a931df9`, after 0.5.5. The walk now
  also checks every header it reads and logs a warning instead of reading outside the queue.
- Fixed: after a burst of datagrams went out in part, a CONTINUE or pong waited behind every
  datagram of the burst instead of the one being sent.
- Fixed: connect-timeout sweeps that moved a stream on to its next address left an extra sweep
  timer running for as long as any stream was connecting, one more each time.
- Fixed: with edge-triggered epoll, a stream or connection deferred past the loop's limit of 256
  per pass, or a connection whose reads resumed with its event mask unchanged, was not read again
  until its peer sent more; a pooled socket could get its previous stream's hang-up event.
- Fixed: the io_uring close batch waited for completions of entries the kernel never took (a
  kernel before 5.19 hung the worker on the first batch), and after a failed wait could close a
  descriptor number another thread had been given.
- A WebTransport session that its own settling marked for settling again is settled at most 8
  times per pass, and the rest waits a millisecond, instead of holding its worker without end.
- The stream-id table hashes under a per-process random key, so ids a client picks cannot all
  share one probe group.
- Fixed: a connection whose reads paused in the middle of a batch of frames (bandwidth limit,
  `conn-queue-max`, the queue budget, a client that does not read) left the rest of the batch
  unhandled until the client sent more, and a client waiting for the CONTINUE or pong those
  frames earn hung. Broken by `a931df9`.
- Fixed: an edge-triggered download whose relay pipe ran out of kernel slots while the client
  read slowly could stop reading the remote until it sent more.
- Fixed: a literal-IPv4 CONNECT that reused a pooled socket from a paused stream never read its
  remote; with `tcp-warp` on and marking unavailable, it was dialled unmarked instead of following
  `tcp-warp-fallback`. Both only with `reputation` and `flood-protection` off.
- A CONNECT whose host holds a NUL byte is refused `0x41` before the duplicate-id and stream-cap
  checks again, as in 0.5.5.

## 0.5.5 (2026-12-03)

- Opt-in transparent HTTP/S forwarding (Wisp v2 extension `0xE5`, stream type `0x04`): disabled by
  default unless `transparent-domain` (`transparentDomains` in the Node wrapper) is configured.
  Allowlisted hosts speak structured binary TLV HTTP framing over the multiplexed Wisp stream while
  holyWisp handles pooled upstream HTTP/3, HTTP/2, and HTTP/1.1 over system-CA TLS, bypasses WARP
  egress, enforces all existing SSRF/egress checks with resolved IP pinning, strips spoofable
  forwarding headers, stamps the verified client IP into `X-Real-IP`, and supports a programmatic
  `onTransparentRequest(req, clientIp)` hook in `holyWispOptions` (docs/extensions.md).
- Fixed: a bulk download whose remote sends MTU-sized packets, to a client that reads slowly,
  could spin a worker at 100% CPU on failed splice(2) calls (14 million a second on one
  production box). A relay pipe fills by the kernel's slots, one per packet fragment, before it
  fills by the bytes holyWisp counted; such a stream now waits for the client instead. Broken
  since the pipe refill change after 0.5.4.
- A bulk download refills its relay pipe while earlier frames are still queued from it, instead of
  waiting for the pipe to empty, so the remote keeps being read during each splice to the client.
- A client uploading on several streams at once has each stream's packets from one read written to
  its remote in one call, instead of one call per packet whenever the streams take turns. With
  the downloads' payloads now written together at the end of a loop pass, ten streams on one
  connection relay about 9% faster on the bench hosts.
- A worker whose thread is nearly saturated (75% of the time or more) sends DATA frames of up to
  384 KiB to its WebSocket clients instead of 128 KiB, which halves its syscalls per byte. One
  stream on one connection relays 3 to 5% faster on the bench hosts. Workers with spare CPU keep
  128 KiB frames, and WebTransport always does.
- A connection whose first stream is UDP moves onto a worker that already holds one such
  connection, so UDP connections pack two to a worker. TCP connections stay least-loaded. A
  WebTransport session does not move.
- WebTransport relaying uses VAES/VPCLMULQDQ AES-128-GCM on x86-64 CPUs that have it, with the
  portable and AES-NI paths retained, and seals stream data straight from QUIC's send buffer.
- UDP receive buffers have per-connection, per-IP and server-wide budgets, and UDP batching and
  queue accounting are corrected. Small-packet downloads yield sooner to a busy client's upload.
- Windows asks for a 1 ms system timer at start (`timeBeginPeriod`). On the default 15.6 ms
  tick, WebTransport on Windows paced one burst per tick and bulk transfers stalled.
- Windows keeps a socket error behind a partial UDP receive batch for the next read instead of
  losing it. The crash-report test also builds and skips correctly on Windows.
- RPM packaging works on hosts without Fedora's CMake/systemd macros, and an RPM build failure
  stops `deploy/package.sh all` instead of being printed as a skip. Package revision is 5.

## 0.5.4 (2026-11-23)

The biggest release since 0.1: Wisp over WebTransport, three new Wisp extensions, and the tools
to run the relay in production (a per-worker `/stats`, crash reports, a watchdog, a drain on
SIGTERM, a policy file read while it runs).

### Check before upgrading

- **The config file is stricter.** Each of these used to start, and now fails with the line it
  is on:
  - a `dns-server` that is not an address (it used to be skipped with a warning, and lookups
    went to the system resolver);
  - a line longer than the reader's buffer (the tail used to be applied as a line of its own);
  - a `trusted-headers-reset` value that is not a boolean (any value used to empty the list,
    `off` included).

  Run `holywisp --config <file> --check-config` against your config before you restart.
- **A second server cannot share a port.** A `holywisp` started on a port another process of
  the same user holds now fails to start, instead of silently taking half of its connections.
- **v2 opens faster.** With no `password-user`, a v2 server sends the stream-0 CONTINUE right
  behind its INFO, as v1 does after the 101. Clients in the wild already read it there.
- **Stream credit and upload credit are on by default** (`stream-credit`, `upload-credit`). They
  take effect only for a client whose INFO asks for them, so other clients see no difference.
- **The budget follows the cgroup.** Under a `memory.max`, a `server-queue-max` above half of it
  is lowered to half at start, and the log says so.
- **The packaged config changed** (`worker-watchdog-s = 60`, `drain-timeout-s = 0`). If you
  edited `/etc/holywisp/holywisp.conf`, dpkg asks which to keep and rpm writes the new one beside
  it as `.rpmnew`.
- **The Node wrapper accepts a Unix-socket front.** A socket with no peer address now counts as
  `127.0.0.1` (logged once) instead of being refused with 403.

### WebTransport

- `webtransport = on` opens a UDP listener beside the TCP one, where a browser's
  `new WebTransport(url)` gets the same Wisp over HTTP/3. Egress policy, limits, reputation and
  flow control are the WebSocket path's. TLS 1.3, QUIC and HTTP/3 are in-tree; nothing is linked.
  [docs/webtransport.md](docs/webtransport.md) is the design.
- UDP streams ride QUIC datagrams, so a lost UDP packet does not hold up the session.
- Certificates:
  - with none configured, a self-signed one rotated for Chrome's `serverCertificateHashes`, its
    hashes published at `GET /webtransport.json`;
  - operator files (`webtransport-cert`, `-key`), re-read when they change;
  - one per host by SNI (`webtransport-cert-dir`).
- `webtransport-path` rules admit sessions only on the paths and hosts they name. A page request
  sent to the UDP port by a cached `alt-svc` gets 421 and goes back to TCP.
- Congestion control is BBR (`webtransport-congestion-control`, `bbr` by default). `bbr2`, BBR
  with version 3's answer to loss, is for shallow buffers, and `newreno` remains as a fallback.
- The pacer releases a few datagrams at a time on microsecond timers. A browser's UDP receive
  buffer no longer overflows.
- The path MTU is probed (DPLPMTUD) from 1200 bytes, and datagrams are never fragmented.
- Lanes (`webtransport-lanes`, extension `0xE1`): a v2 session spreads its Wisp streams over
  several QUIC streams (8 by default), so one loss stalls only that lane. A client offering
  `wisp-v2-server-stream` gets the Wisp stream opened by the server, with its CONTINUE, at once.
- A stop closes every session cleanly, and `webtransport-reset-key-file` keeps the
  stateless-reset key across restarts.
- The bundled web client (`serve-webclient`) tries WebTransport and falls back to WebSocket,
  relays UDP, and speaks v2 by default.

### Wisp extensions

Private extensions, specified in [docs/extensions.md](docs/extensions.md). A client that does not
name them sees no change.

- **Stream credit** (`0xE2`, `stream-credit`): a byte window per stream toward the client, which
  the client grants, as a native socket's receive window works.
- **Stream limit** (`0xE3`): the v2 INFO tells the client its connection's stream cap.
- **Upload credit** (`0xE4`, `upload-credit`): uploads are counted in bytes against a limit the
  server raises as data reaches the remote, instead of waiting for a CONTINUE per packet window.
- **Stream confirmation** (`0x05`) is offered, and only TCP streams are confirmed, as in wispurr.

### Running it in production

[docs/operations.md](docs/operations.md) is the new guide to the items below.

- **Per-worker `/stats`:**
  - `workers` lists each worker's state, connections, streams, bytes, queued bytes,
    `loopAgeMs` (time since its heartbeat) and `loopLag` (a histogram of how late that heartbeat
    ran). Any worker answering `/stats` reports all of them.
  - `liveness`, `drain` and `memory` summarise the stalest worker, a drain under way and the
    cgroup's memory.
- **Earlier `/stats` additions this release:**
  - the running version and the WARP state;
  - WebSocket and WebTransport counted apart, and QUIC's health;
  - why streams ended;
  - histograms of resolve, connect and first-byte times;
  - relay pipes in use.
- **Crash reports:** SIGSEGV, SIGBUS, SIGFPE, SIGILL and SIGABRT log:
  - the signal, and whether the address was a null pointer, the stack guard (an overflow) or
    anything else;
  - the thread's name (`hw-worker-3`, also in `top -H` and gdb);
  - the frames, with an `addr2line` line to name them.

  The process then ends as a crash (Linux with glibc).
- **`worker-watchdog-s`** (60 in the packaged config): a worker whose loop is stuck that long
  gets SIGABRT, so its report shows where it was stuck, and `Restart=on-failure` covers a
  process that is alive but wedged.
- **`drain-timeout-s`:** the first SIGTERM or SIGINT stops accepting at once and lets open
  streams finish, for up to that many seconds. Idle connections close after a second of quiet.
  A second signal stops at once. The default, 0, stops at once as before.
- **The cgroup's memory:** under a `memory.max`, `server-queue-max` is held to half of it, so the
  queue budget pauses clients before the OOM killer would end the process.
- **`policy-file`:** host, port, WARP-bypass and origin lists are read again whenever the file
  changes, with no restart. A file that does not load leaves the policy in force.
- **`--check-config`** runs every check a start makes, cross-key validation included, without
  starting.
- **The log level at runtime:** SIGUSR1 makes a running server more verbose, SIGUSR2 less.
- **Log flooding:** a log line a client can trigger is written at most 20 times a second, then
  counted.

### Limits and abuse resistance

- `server-queue-max` and `server-queue-max-per-ip`: queued bytes across the whole server, and
  per client address, are bounded. Past them, reads pause; nothing is closed.
- `max-handshakes-per-ip` bounds connections that have not finished their HTTP head.
- `max-pending-lookups-per-ip`: clients take turns for the resolver's threads, so names that
  never resolve cannot starve other clients.
- `upload-window`: the in-flight budget for uploads is shared by the streams that are uploading.
- `bandwidth-limit-kbps` is one budget per address for both directions, bought in quanta.
- Twisp CONNECTs count against the per-source connect rate.
- Entering a reputation tier is logged, and asking for a known-bad destination is scored
  (weight 0 by default).
- An open stream whose remote stops answering closes `0x47`: remote sockets have keepalive.
- A host list holds 1024 names.

### Performance

- Faster session setup and windows sized for a gigabit at 138 ms over WebTransport.
- AES-128-GCM on AES-NI and PCLMULQDQ where the CPU has them.
- A busy client's receive room starts at 256 KiB.
- A refill CONTINUE goes ahead of other streams' queued downloads, but not ahead of its own
  stream's data.
- Relay pipes are given back when a stream stops downloading, so the per-user pipe budget is not
  spent on idle connections.
- Keepalive on remote sockets is armed by the worker's sweep, not when each stream opens.
- DNS asks A and AAAA at once.

### Client library and `holywisp-client`

- WebTransport (`-s https://...`), with key pins that survive a certificate renewal.
- A connect tries every address a name has, within one deadline.
- `hw_client_try_send`, which never waits, and `hw_client_window`.
- The password can come from a file or `$HOLYWISP_PASSWORD`, not only argv.
- Faster masking and 256 KiB reads.

### Node package

- `webTransport` options, and `routeRequest()`, which serves `/webtransport.json` on your app's
  origin. The Vite plugin uses it.
- New options: `streamCredit`, `uploadCredit`, `policyFile`, `uploadWindow`, `serverQueueMax`,
  `serverQueueMaxPerIP`, `maxPendingLookupsPerIP` and `idleTimeoutSeconds`.
- `stats()` is typed for the whole `/stats` document, the per-worker fields included.
- A port the wrapper picks is checked free for UDP too when WebTransport shares the number.

### Packaging

- The unit sets `TimeoutStopSec=90s`, so a drain has room. The packaged config turns on the
  watchdog.
- The `.deb`'s `Depends` name the library versions the binary needs.
- Windows: `poll` waits for its whole timeout, files open in binary mode, and a send never waits.
