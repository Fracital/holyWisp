# holyWisp

<div align="center">
  <a href="https://www.npmjs.com/package/holywisp"><img src="https://img.shields.io/npm/v/holywisp/nightly.svg?maxAge=3600&label=npm%20nightly" alt="npm nightly version" /></a>
  <a href="https://github.com/Fracital/holyWisp/actions/workflows/release.yml"><img src="https://github.com/Fracital/holyWisp/actions/workflows/release.yml/badge.svg?branch=master" alt="Release" /></a>
  <a href="https://github.com/Fracital/holyWisp/issues"><img src="https://img.shields.io/github/issues/Fracital/holyWisp?style=flat&color=orange" alt="GitHub issues" /></a>
  <a href="https://github.com/Fracital/holyWisp/stargazers"><img src="https://img.shields.io/github/stars/Fracital/holyWisp?style=flat&color=orange" alt="GitHub stars" /></a>
</div>

A [Wisp](https://github.com/MercuryWorkshop/wisp-protocol) server in C11 with no dependencies
beyond libc and pthreads, plus a C client library and CLI. The same binary is an nginx-compatible
web server (HTTP/1.1, HTTPS, HTTP/3, static sites, reverse proxy, automatic certificates; see
[Web server](#web-server)) that needs OpenSSL only when TCP TLS is on. Wisp v1 and v2 over WebSocket, TCP and
UDP relay, and the full wispurr-style security suite: flood protection, per-IP rate and bandwidth
limits, IP reputation, a default-deny egress policy, host and port filters, an optional upstream
proxy, and optional PTY terminal streams.

Powering [STomp](https://github.com/Fracital/powerMouse): its demo server embeds holyWisp through
the [npm package](node/README.md), and the public relay at `wss://holywisp.fracit.al/` is this
server.

The [wiki](https://github.com/Fracital/holyWisp/wiki) has the longer guides:
[Quickstart](https://github.com/Fracital/holyWisp/wiki/Quickstart),
[Configuration](https://github.com/Fracital/holyWisp/wiki/Configuration) (every key with its
default and range), [Security and limits](https://github.com/Fracital/holyWisp/wiki/Security-and-limits),
[WebTransport](https://github.com/Fracital/holyWisp/wiki/WebTransport),
[Reverse proxy](https://github.com/Fracital/holyWisp/wiki/Reverse-proxy),
[Stats and monitoring](https://github.com/Fracital/holyWisp/wiki/Stats-and-monitoring) and
[Troubleshooting](https://github.com/Fracital/holyWisp/wiki/Troubleshooting).
What changed in each release is in [CHANGELOG.md](CHANGELOG.md), and running it in production
(monitoring, crash reports, restarts that keep tunnels, memory) in
[docs/operations.md](docs/operations.md).

## Quickstart

**Install the native CLI and MCP server** (Linux, macOS, Windows). Node.js is not required: the
installer downloads the native C11 binary from the latest GitHub release, checks it against
`SHA256SUMS`, and runs nothing but `sh`, `curl` (or `wget`), `tar` and a SHA-256 tool.

```sh
# Linux / macOS
curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh
```

```powershell
# Windows (PowerShell)
irm https://raw.githubusercontent.com/Fracital/holyWisp/master/install.ps1 | iex
```

It puts the binary at `~/.holywisp/bin/holywisp-bin` and writes two small `sh` shims,
`~/.local/bin/holywisp` and `~/.local/bin/holywisp-mcp`, that exec it. An existing
`~/.local/bin/holywisp` that is not one of those shims (for example an old Node shim) is moved to
`holywisp.bak-<timestamp>` and the installer prints where, and it deletes a stale `~/.holywisp/mcp`
tree. If the latest release has no native binary yet, the installer stops with an error and changes
nothing. `sh setup.sh` does the same and then runs `holywisp setup` and `holywisp doctor`.

**Manual install, no installer** (Linux x64 shown; `linux-arm64`, `darwin-arm64` and `darwin-x64`
work the same way):

```sh
cd "$(mktemp -d)"
base=https://github.com/Fracital/holyWisp/releases/latest/download
curl -fsSLO "$base/holywisp-linux-x64.tar.gz" -O "$base/SHA256SUMS"
grep ' holywisp-linux-x64.tar.gz$' SHA256SUMS | sha256sum -c -
tar xzf holywisp-linux-x64.tar.gz
install -Dm0755 holywisp-linux-x64/holywisp ~/.local/bin/holywisp
holywisp version
```

**Use `holywisp` end to end** (native package manager, registry client at `https://pm.eli.gift/`, and zero-wrangler Cloudflare deploys):

```sh
holywisp install              # zero-Node CAS + hardlink install from package-lock.json v3
holywisp run build            # run package scripts
holywisp publish              # pack eStargz + attestation and publish to pm.eli.gift
holywisp pkg browse           # browse the live registry catalog
holywisp audit                # inspect authenticated user:device audit log
holywisp cf deploy            # deploy Cloudflare Workers/R2/routes directly via CF API
holywisp cf sync-creds        # sync Cloudflare credentials to edge
```

**Node.js wrapper** (optional, only for embedding the server in a Node application; the CLI above does not need it): `npm install holywisp` provides the child-process wrapper under `node/`.

**Install the package** (Debian 12+ / Ubuntu 22.04+, or Fedora 41+). This creates the isolated
`wisp` user and installs a hardened systemd service listening on `127.0.0.1:6001`. The `.deb`
enables and starts it; the `.rpm` follows Fedora's presets, which leave a new service disabled, so
there it takes one `systemctl enable --now`:

```sh
# Debian / Ubuntu
curl -fsSLO https://github.com/Fracital/holyWisp/releases/download/latest/holywisp_0.5.5-4_amd64.deb
sudo apt install ./holywisp_0.5.5-4_amd64.deb

# Fedora
sudo dnf install https://github.com/Fracital/holyWisp/releases/download/latest/holywisp-0.5.5-4.fc41.x86_64.rpm
sudo systemctl enable --now holywisp

sudo systemctl status holywisp            # running as user "wisp", sandboxed
sudoedit /etc/holywisp/holywisp.conf      # then: sudo systemctl restart holywisp
```

**Only the client?** `holywisp-client` is its own package, with no service, user or config, for a
machine that only connects to Wisp servers (the server package no longer carries it; install both
for both):

```sh
# Debian / Ubuntu
curl -fsSLO https://github.com/Fracital/holyWisp/releases/download/latest/holywisp-client_0.5.5-4_amd64.deb
sudo apt install ./holywisp-client_0.5.5-4_amd64.deb

# Fedora
sudo dnf install https://github.com/Fracital/holyWisp/releases/download/latest/holywisp-client-0.5.5-4.fc41.x86_64.rpm

# Any Linux with glibc 2.35+ (x64 or arm64; see below)
curl -fsSL https://github.com/Fracital/holyWisp/releases/download/latest/holywisp-client-linux-x64.tar.gz | tar xz
```

**Or grab a prebuilt binary** (x86_64 or arm64 Linux, glibc 2.35+). The `latest` link always
points at the newest `master` build. The server is linked against `libcrypt.so.1` (the client is
not), which Debian and Ubuntu have; Fedora and other distributions whose libxcrypt ships only
`libcrypt.so.2` (Arch, RHEL) need its compatibility package first (`sudo dnf install
libxcrypt-compat`), or the server stops at "error while loading shared libraries: libcrypt.so.1".
The archive's `holywisp.conf`
binds `127.0.0.1`, as the package does; set `host` to expose it:

```sh
curl -fsSL https://github.com/Fracital/holyWisp/releases/download/latest/holywisp-linux-x64.tar.gz | tar xz
cd holywisp-linux-x64 && ./holywisp --config holywisp.conf
```

**Or build from source** (CMake 3.20+, GCC 12+ or Clang, Linux):

```sh
make release                              # -> build/release/holywisp, holywisp-client
build/release/holywisp --host 127.0.0.1 --port 6001
```

`host` is empty by default, which is every interface: without `--host 127.0.0.1` the relay is open
to the network. Keep it on loopback while you try it, and above all with `--allow-loopback` or
`--allow-private`, which let every client that reaches the port reach this machine's own services
or its network.

Then push data through it with the client, netcat-style:

```sh
printf 'GET / HTTP/1.0\r\nHost: example.org\r\n\r\n' \
  | build/release/holywisp-client -s ws://127.0.0.1:6001/ example.org 80
```

Downloads and checksums for every release: **https://github.com/Fracital/holyWisp/releases**.

## Build and test

Requires CMake 3.20+, GCC 12+ or Clang (the ChaCha20 kernels use `__builtin_shufflevector`) and
Linux (epoll). Ninja is used when present. `crypt(3)` and
`forkpty(3)` come from libc (`libcrypt-dev` / `libxcrypt-devel` on some distros).

It also builds and runs on macOS (kqueue), as a port for development machines: the same server and
the same tests, but payloads are copied where Linux splices them, the workers share one listening
socket, and `crypt(3)` there knows no `$5$`/`$6$` (or `$y$`, `$2b$`) hashes: a `password-user`
holding one is refused when the server starts, so give a Mac plain-text passwords. Production is
Linux.

Windows is a third such port, and always a cross build (`make npm` makes it, with zig; `make
test-windows` runs the test suite under Wine). It is the same source: `src/compat/win32` supplies
the POSIX socket calls over Winsock and the loop waits in `select`. What Windows cannot do is
refused when the server starts, not discovered later: Twisp (no pseudo-terminal a loop can watch)
and hashed passwords (no `crypt(3)`). `holywisp-client` is not built there.

```sh
make            # debug build with ASan/UBSan -> build/debug
make test       # unit + end-to-end tests
make release    # optimised build -> build/release
make deb        # the server and client .debs -> build/packages/
make rpm        # the server and client .rpms -> build/packages/
make npm        # the npm package     -> node/bin, node/dist (needs zig)
make test-windows  # the Windows build and its tests under Wine (needs zig and wine)
make help
```

## Security features

Every limit is configurable and most are on by default, matching wispurr's shipped posture.

- **Default-deny egress.** Streams may only reach public unicast addresses. Loopback, RFC 1918,
  CGNAT, link-local, multicast, unspecified and reserved ranges are refused unless the matching
  `allow-*` is set. The check runs on the resolved addresses, after DNS, so a hostname that
  resolves to a private address is blocked. An IPv4-mapped IPv6 address is judged as the IPv4 it
  wraps; the forms that translate or tunnel to IPv4 (NAT64, 6to4, IPv4-compatible, ISATAP) are
  reserved and refused, whatever they wrap.
- **Host and port filters.** `allow-host` / `block-host` (with `*.suffix` wildcards) and
  `allow-port` / `block-port` (single ports or ranges).
- **Flood protection.** Per-source-IP and per-destination connect-rate windows, in-flight-SYN and
  concurrent-connection caps both server-wide and per client address (so one client cannot take
  every slot), a per-connection stream cap, and a SYN-flood signature that watches the
  failed-connect ratio per destination and drops the client on a match.
- **Clients that stop reading.** A client that will not take what it asked for is no longer read
  from once its queue is at twice `ws-write-high-water`, and is closed after
  `client-write-timeout-s` without progress. `idle-timeout-s` closes a connection that has no
  open streams and has sent nothing for that long, if you want that.
- **Origin allowlist.** `allow-origin` restricts which web pages may open a connection through a
  visitor's browser. Unset, any page may, as a public relay needs.
- **Per-IP limits.** New-connection rate limiting per client IP and a per-IP bandwidth cap, one
  budget that uploads and downloads draw on together (a token-bucket pause, never a drop).
- **IP reputation.** A 0–100 score per source IP and per destination, raised by weighted events
  (auth failures, SYN signatures, burst rates, probing a terminal stream) and decayed over time.
  Only what a client does on its own account is scored: hitting a limit that all clients share,
  or asking for a private address (which any web page can make a browser do), is refused and
  counted but not held against the address. From `reputation-throttle` a client may hold 16
  streams per connection at most, and from `reputation-strict` it is refused outright (and a
  destination is no longer dialled); `reputation-warn` changes nothing but the log, where an
  address or a destination that rises into a tier gets one `warn` line. Asking for a
  destination that is already strict is the event `requestKnownBadDest`, weighed 0 by default
  for the private address's reason. Persisted as JSON and reloaded on restart.
- **Password auth (Wisp v2).** `password-user USER:PASS`, where `PASS` may be a `crypt(3)` hash
  (`$2b$`, `$6$`, `$y$`, …) checked in constant time, not only plaintext. Hashes are computed
  off the event loops, so a slow hash never stalls other clients. An empty password is refused.
- **Real client IP.** Honours `X-Forwarded-For` (and any other header you name with
  `trusted-header`, for a proxy that overwrites it), but only from trusted proxy CIDRs, taking the
  right-most untrusted address in the chain. `trusted-proxy-secret` additionally requires a
  shared secret on the request, for a proxy that shares its address with other local processes.
- **Upstream proxy and WARP routing.** `proxy` sends TCP through a SOCKS5 or HTTP CONNECT proxy,
  which is handed the hostname, after the egress check here. `proxy-only-to` sends only the
  streams that resolved to the given addresses there and dials the rest directly. The
  `udp-warp-*` and `tcp-warp*` keys mark each socket for the WARP tunnel an edge router would pick
  for its site, and `warp-bypass-host` keeps named sites off WARP. These are what the edges
  behind the public relay run.
- **WebSocket strictness.** Client frames must be masked; reserved bits, text frames and oversize
  messages are rejected per RFC 6455.
- **Hardened by default when installed.** The systemd unit runs as the unprivileged, shell-less
  `wisp` user with no capabilities, a read-only filesystem, a private `/tmp`, no raw devices, a
  locked-down syscall filter, `AF_INET`/`AF_INET6`-only sockets and `MemoryDenyWriteExecute`. A
  compromise of the process does not become a foothold on the host. `systemd-analyze security`
  rates it ~1.3 ("OK"). See `deploy/systemd/holywisp.service`.

The Wisp relay listener has no TLS of its own: terminate `wss://` at a reverse proxy (nginx, Caddy,
Cloudflare) or at the built-in edge (`https-port`, see [Web server](#web-server)). WebTransport
carries its own TLS 1.3.

## Configuration

Every option is a `--flag value` (or `--flag=value`) and a `flag = value` line in the config file;
flags override the file. Boolean flags may stand alone (`--allow-loopback`). `holywisp --help`
lists them all; `holywisp.conf.example` is the fully annotated reference.
`holywisp --config FILE --check-config` parses and checks a configuration the way a start would
(every cross-key rule, the proxy's host resolving, a WebTransport certificate and key loading as a
pair, `policy-file` loading and passing those rules with its lists added), binds nothing, prints no secret and exits 0 when the server would start with it, 1 when it
would not: a gate to run before a restart. The most important keys:

| Key | Default | What it does |
| --- | --- | --- |
| `host`, `port`, `workers` | `""`, `6001`, `0` | Bind address (empty: all interfaces; the package's and the release archive's config set `127.0.0.1`), port, worker threads (0 = one per CPU the process may use: on Linux its affinity mask, within a cgroup v2 CPU quota) |
| `allow-tcp`, `allow-udp` | on | Stream types clients may open |
| `allow-direct-ip`, `allow-private`, `allow-loopback`, `allow-link-local` | off | Relax the egress policy: literal IPs in CONNECT; RFC 1918 (`10/8`, `172.16/12`, `192.168/16`), CGNAT (`100.64/10`) and IPv6 unique local (`fc00::/7`); `127/8` and `::1`; `169.254/16` and `fe80::/10`. An IPv4-mapped IPv6 address counts as the IPv4 address |
| `allow-host` / `block-host`, `allow-port` / `block-port` | none | Destination allow/block lists |
| `enable-v2`, `motd` | on, `""` | Wisp v2 handshake, message of the day |
| `enable-twisp` | off | PTY terminal streams; needs v2 and an authenticated client |
| `stream-credit` | on | Offer stream credit in the v2 INFO (extension `0xE2`). A client that names it with a window grants each TCP or terminal stream its bytes as it reads them (CREDIT, packet `0xE2`), and the server reads that stream's remote no further than the grant, so a body nobody reads holds up only its own stream. Off leaves `0xE2` out of the INFO; a client that does not name it sees no difference |
| `upload-credit` | on | Offer upload credit in the v2 INFO (extension `0xE4`, [docs/extensions.md](docs/extensions.md)). A client that names it counts each TCP or terminal stream's uploads in bytes against a limit the server raises (UPLOAD_CREDIT, packet `0xE4`) once half a budget has reached the remote, instead of waiting for a CONTINUE at the end of each packet window. The budget is `upload-window` shared by the client's streams, within `stream-queue-max`. Off leaves `0xE4` out of the INFO; a client that does not name it sees no difference |
| `password-user USER:PASS`, `password-required` | none, off | v2 password auth (hash or plaintext); refuse unauthenticated clients |
| `trusted-proxy`, `trusted-header`, `trusted-proxy-secret` | none, `X-Forwarded-For`, none | Whose proxy headers name the client, which header, and a secret the proxy must also send |
| `parse-real-ip`, `trusted-headers-reset` | on, off | Read the client's address from a trusted proxy's header at all; empty the header list (`X-Forwarded-For`) before the `trusted-header` lines add theirs. `trusted-headers-reset = on` empties the list where it stands, so it goes before the `trusted-header` lines, and `off` does nothing; as a flag it also empties the file's `trusted-header` lines, because flags are applied after the file |
| `allow-origin` | none | Origins (`scheme://host[:port]`) a browser may connect from; none means any |
| `policy-file` | none | A file of more `allow-host`, `block-host`, `allow-port`, `block-port`, `warp-bypass-host` and `allow-origin` lines (and nothing else), in the config file's syntax, added to the config's own. Read again within a few seconds of a change, and once a minute in any case: new streams and upgrades see the new lists at once, open ones are not touched, and nobody is dropped. It must load when the server starts; later, a file that does not load (a bad line, another key, a list too full) or has gone is logged as an error and the lists in force stay. Replace it by rename, so it is never read half-written |
| `connections-limit-per-ip`, `connection-window-s` | 200, 10 | New WebSockets per IP per window |
| `max-streams-per-conn` | 2048 | Open streams one connection may hold (0 = unlimited); past it a CONNECT is throttled (`0x49`). A v2 client is told the cap in INFO (extension `0xE3`, [docs/extensions.md](docs/extensions.md)) |
| `max-concurrent-connections-per-ip`, `max-in-flight-syns-per-ip` | 5000, 512 | One client address's share of the server-wide connection and in-flight-connect caps |
| `max-handshakes-per-ip` | 128 | Connections from one address that have not yet sent their whole HTTP request head; one more is answered 429 and closed at accept. Counted by the socket's peer, so connections from a `trusted-proxy` are never counted (0 = unlimited; with `flood-protection`) |
| `client-write-timeout-s`, `idle-timeout-s` | 120, 0 | Close a client that takes nothing queued for it for this long; close a connection that has no open streams and has sent no frame for this long, with 1001 (0 = never) |
| `drain-timeout-s` | 0 | On SIGTERM or SIGINT, drain instead of stopping: close the listeners at once, close connections that have no stream open once their client is a second quiet (1001), let the others finish their streams, and stop when none is left or after this many seconds. A second signal stops at once. 0 = stop at once (Windows always does). [docs/operations.md](docs/operations.md) |
| `worker-watchdog-s` | 0 | End the process with the stuck thread's crash report when a worker's event loop has not come round for this long, so `Restart=on-failure` restarts a server that is alive but wedged (0 = never; at least 2; the packaged config sets 60) |
| `bandwidth-limit-kbps` | 0 | Per-IP bandwidth cap (0 = off): one budget per client address, which its uploads and downloads share |
| `flood-protection` and its `max-*` / `syn-signature-*` keys | on | See `holywisp.conf.example` |
| `ws-close-after-violations`, `log-blocked-dials` | 64, off | Close a client after this many flood-limit hits of its own (0 = never); log every failed dial at `info`, with the client address |
| `reputation` and its `reputation-*` keys | on | IP reputation scoring and persistence; `reputation-store` is written every `reputation-save-interval-s` (30; 0 never writes it, not even at stop) |
| `proxy` | `""` | Upstream `socks5://` (or `socks5h://`) / `http://` proxy for outbound TCP; it is given the destination hostname |
| `proxy-only-to` | none | With a proxy, only a TCP stream that resolved to one of these addresses or CIDRs goes through it (by name, as always); every other TCP stream is dialled here. Repeatable. None: every TCP stream takes the proxy. For a router whose DNS gate answers the names it must handle itself with one address, which may be a private one: a name that resolves to a listed address is not refused for its address class, since the proxy gets the name |
| `proxy-udp` | `refuse` | With a proxy: `refuse` UDP streams, or relay them `direct`, bypassing the proxy |
| `udp-warp-marks`, `udp-warp-state` | `""`, `""` | UDP through WARP tunnels (Linux, needs `CAP_NET_ADMIN`): each UDP socket gets the fwmark of the tunnel the edge router would send its site through, chosen by the same rendezvous hash over the tunnels the state file (the router's JSON) lists as healthy, so a site's UDP leaves from the same exit as its TCP. The marks are the ones the file may choose from. Both or neither. Without the capability the server still starts, and says that its UDP goes out unmarked |
| `udp-warp-state-max-age-s` | 60 | A state file not rewritten for longer is ignored, and UDP goes out unmarked (0: never too old). The same holds for a file that is missing or malformed |
| `proxy-client-key` | off | Choose the exit per client and site instead of per site: the proxy gets a key for each client as its user name (SOCKS5 offers both "none" and username/password, so a proxy that reads no credentials is unaffected; the password stays the URL's), and the UDP WARP pick hashes `key/site`. The key is 16 hex digits of BLAKE2b over the secret and the client's address (an IPv6 client's /64), never the address |
| `proxy-client-key-secret` | random | What the keys are made with, at least 16 characters, never logged. Unset, it is drawn at each start, and a restart then moves every client to another exit |
| `udp-warp-fallback` | `refuse` | The state file lists no healthy tunnel for the stream's address family: `refuse` the stream (`0x42`), or send it `direct`, unmarked |
| `tcp-warp` | off | Mark the TCP streams dialled here (no proxy, or not in `proxy-only-to`) from the same state and with the same pick as UDP. Needs `udp-warp-marks` and `udp-warp-state` |
| `warp-bypass-host` | none | A name whose streams never go through WARP: UDP and TCP dialled here go out unmarked, whatever the state or the fallbacks say. `example.com` matches exactly, `*.example.com` its subdomains. Repeatable. Give the router the same list for the TCP it dials, or the site sees two addresses |
| `tcp-warp-fallback` | `refuse` | A TCP stream with no usable state (missing, stale), no tunnel for its family, or a mark that cannot be set: `refuse` it (`0x42`; another address of the name is tried first), or send it `direct`, unmarked |
| `dns-server`, `dns-ttl-s`, `dns-order`, `dns-timeout-ms` | system, 120, ipv4first, 3000 | Built-in resolver and cache. `dns-server` (repeatable) is an IP address, IPv6 in brackets, with an optional `:port` (53): `1.1.1.1`, `127.0.0.1:1083`, `[2606:4700:4700::1111]:53`; anything else keeps the server from starting rather than leaving the lookups to the system resolver |
| `dns-negative-ttl-s`, `resolver-threads` | 10, 4 | How long a failed lookup is cached; threads that run lookups (`getaddrinfo`, or the built-in client with `dns-server`, which asks A and AAAA at once) |
| `max-pending-lookups-per-ip` | 128 | Lookups one client address may have in the resolver at once (waiting for a thread, running, or still running for a stream that closed); one more CONNECT is closed `0x49` and counts as a violation. Applies whether or not `flood-protection` is on. Whatever it says, the threads go to the client addresses in turn and one address never holds all of them, so a client asking for names that never resolve delays another client's lookup by at most one lookup (0 = no limit) |
| `family-fallback-ms` | 3000 | A TCP connect that still has an address of the other family to try gives up after this, not after `connect-timeout-ms`, so a name with broken IPv6 is no 15 s wait. Families are tried in turn, never raced, so TCP and UDP land on one (0 = off) |
| `buffer-remaining`, `max-message-size`, `ws-write-high-water` | 128, 1 MiB+5, 8 MiB | Flow control and the queue toward a slow client; the advertised window is capped so a full window of max-size packets fits in `stream-queue-max` |
| `upload-window` | 0 | Bytes one client may have in flight toward its remotes, shared by its streams: a refill CONTINUE grants that budget over the client's streams in packets of the size it sends (at least 4). 0 uses `ws-write-high-water`. Raise it for fast uploads over a long path when the mark is kept short for latency; `conn-queue-max` still bounds what queues |
| `socket-buffer-size`, `client-recv-buffer` | 0, 8 MiB | `socket-buffer-size` sets `SO_RCVBUF`/`SO_SNDBUF` on every socket (0 leaves them to the kernel). Otherwise client sockets get a receive buffer of `client-recv-buffer`, but only when `net.core.rmem_max` grants at least 4 MiB (the kernel doubles the value, so `rmem_max` of 2 MiB or more); 0 turns that off. The grant is asked of the kernel at start (set on a socket and read back, so it holds where `/proc/sys` is hidden, as under the unit's `ProcSubset=pid`), and the log says when it is less than asked |
| `udp-recv-buffer`, `udp-recv-buffer-per-conn` | 1 MiB, 8 MiB | The receive buffer asked for each UDP stream's socket (`SO_RCVBUFFORCE` where the process has `CAP_NET_ADMIN`, else `SO_RCVBUF` within `net.core.rmem_max`; 0 leaves the kernel's), so a burst its remote answers at once waits there instead of being dropped: the kernel's 208 KiB lost half of a window of 256 datagrams of 1200 bytes. The memory is the kernel's and is taken only while datagrams wait, up to twice the value on Linux, which counts overhead. One connection's UDP streams together ask for at most `udp-recv-buffer-per-conn`, which must be at least `udp-recv-buffer`; a stream past it keeps the kernel's default |
| `udp-recv-buffer-total`, `udp-recv-buffer-per-ip` | 64 MiB, 8 MiB | Additional process-wide and per-client-IP budgets for requested UDP receive buffers. A stream beyond either budget keeps its kernel default; closing it returns its share. Linux can charge up to twice these requested sizes while data waits, so the defaults limit the added receive-buffer capacity to about 128 MiB of the service's 1 GiB memory budget. 0 removes the corresponding budget |
| `stream-queue-max`, `conn-queue-max` | 128 MiB, 256 MiB | Bytes queued toward slow remotes: per stream (the stream closes `0x49` beyond it) and per client (its reads pause beyond it and resume at half) |
| `server-queue-max`, `server-queue-max-per-ip` | 4 GiB, 1 GiB | Bytes queued toward clients and toward remotes by all connections together, and by those of one client IP (0 = no limit). A connection that would queue past either stops reading its client and its remotes until its own queues drain or the budget frees; nothing is closed or dropped. Counted in whole MiB per connection, so a connection queueing less than 1 MiB never waits for it. `/stats` shows `queueBudget.held` and `.pauses` |
| `handshake-timeout-ms`, `listen-backlog` | 10000, 1024 | Time a new connection has to finish its upgrade (on Wisp v2, its INFO exchange too); the listen queue length |
| `tcp-nodelay`, `tcp-quickack` | on, on | `TCP_NODELAY` and `TCP_QUICKACK` on client and remote TCP sockets |
| `non-ws-response` | a one-line notice | Body for a plain HTTP request that is not an upgrade, `/health` or `/stats` (empty: 426) |
| `busy-poll-us` | 0 | After a loop iteration that had events, poll this many microseconds before sleeping: lower round-trip latency under load, more CPU spent waiting. 0 always sleeps |
| `serve-webclient` | on | Serve the built-in browser client on `GET /` |
| `webclient-wisp-url` | empty | `ws(s)://` URL the web client offers by default; empty means the page's own origin |
| `webtransport` | off | Also listen for [WebTransport](docs/webtransport.md) (HTTP/3 over QUIC, on UDP): Wisp over a session, the same packets, limits and policy, with UDP streams on QUIC datagrams. TLS 1.3 for this listener is in-tree |
| `webtransport-host`, `webtransport-port` | `host`, `port` | UDP address and port the WebTransport listener binds (by default the TCP listener's own address and port number) |
| `webtransport-url` | empty | `https://` URL that `GET /webtransport.json` names, for a page that should not derive it from its own origin |
| `webtransport-cert-dir` | empty | A directory of `<host>.pem` files, each a certificate chain and its ECDSA P-256 key in one file, named by the host in lower case. A client whose SNI is one of those names gets that certificate, any other name the one above. Read again when it changes (once a second for the directory, once a minute for every file, a file replaced by rename at once); a file that does not load is logged and that host gets the default. An unreadable directory keeps the server from starting |
| `webtransport-path` | every path | `[host] /path`, repeatable: a session request is admitted only when a rule names its `:path` (that path and anything under it; `/` names `/` alone) and, when the rule has one, its `:authority`'s host. Any other is answered 404 before anything is counted. For a relay that sits behind keyed paths on its WebSocket side. The value is never logged |
| `webtransport-cert`, `webtransport-key` | empty | PEM certificate chain and ECDSA P-256 key to use instead of the self-signed certificate, read again within a few seconds when either file changes: a renewal (certbot, lego) needs no restart, new sessions get the new certificate, open ones keep theirs, and a pair that does not load is logged and leaves the current one in use. Without them the server makes a P-256 certificate valid for 13 days and renews it every 6, and `GET /webtransport.json` lists the SHA-256 of the current and the previous one for `serverCertificateHashes` |
| `webtransport-reset-key-file` | empty | A file that keeps the QUIC stateless-reset key across restarts: 64 hex digits, made owner-only (0600) when it is missing, never overwritten when it holds anything else (that is logged, and the key is then new for this start). With it, the clients of a server that went away without closing their sessions (a crash, a kill) are told at once by the next one, whose stateless resets they then believe; empty, the key is new at each start and they wait for their idle timeout. A stop closes every session either way. One file per server: the key forges resets for that server's connection IDs |
| `webtransport-idle-timeout-s` | 30 | QUIC idle timeout; the server sends a keepalive PING after 20 s without sending |
| `webtransport-max-handshakes`, `webtransport-retry-threshold` | 1024, 64 | QUIC handshakes in progress per worker; past the threshold every new Initial gets a Retry, so the client must prove its address first |
| `webtransport-congestion-control` | `bbr` | `bbr`, `bbr2` or `newreno`: QUIC's congestion control toward the client. BBR paces at the bandwidth it measures and does not slow down for a random loss; `bbr2` is BBR with version 3's answer to loss: a round that loses more than 2% ends startup or a probe and bounds what it keeps in flight to where the loss began, and it probes above that only every 2 to 3 s, so behind a shallow buffer it loses a fraction of what BBR does (a random loss under 2% still changes nothing); NewReno (RFC 9002) halves its window at every one, and on a path that loses 0.3% runs at a tenth of the same path's TCP |
| `webtransport-lanes` | 8 | How many bidirectional QUIC streams (lanes) one v2 session may spread its Wisp streams over, so that a loss or a slow reader on one holds up only the streams on that lane; the server advertises it in INFO (extension `0xE1`). 0 or 1 turns lanes off; at most 16. A client that offers the protocol `wisp-v2-server-stream` also gets its Wisp stream opened by the server, with the stream-0 CONTINUE sent at once (docs/webtransport.md) |
| `vlan` | off | Offer the virtual LAN in the v2 INFO (extension `0xE6`, [docs/extensions.md](docs/extensions.md)): v2 clients that join the same room get a virtual IPv4 address (vIP) each, may listen on its TCP and UDP ports, open ordinary Wisp streams to each other's vIPs and see the room's members and announced services, pushed by the server. The relay carries every byte and dials nothing for these streams. UDP broadcast and multicast reach the room's listeners with `allow-udp`. The server refuses it on without `enable-v2`, `stream-credit` and `upload-credit` on, and a client that does not name all three in its INFO sees no difference |
| `vlan-prefix` | `10.66.0.0/16` | The vLAN's IPv4 network, length 8 to 24. A CONNECT to a dotted quad inside it from a session that took the extension goes to a member, before the egress policy and the per-destination limits |
| `vlan-room-members`, `vlan-lobby-members` | 64, 1024 | Members of one room; members of the lobby, the room every server has, open to all and with no owner |
| `vlan-max-rooms`, `vlan-room-idle-s` | 4096, 1800 | Rooms on the server, empty ones waiting out their idle time included; how long a room lives after its last member left, its vIP reservations and lists with it |
| `vlan-joins-per-ip-per-minute` | 30 | `JOIN`s per client address; one more is refused `0x49` |
| `vlan-listeners`, `vlan-services` | 16, 8 | Listeners and announced services per member |
| `vlan-announces-per-minute` | 60 | `ANNOUNCE`, `WITHDRAW`, `RENAME` and owner ops per member |
| `vlan-accepts-per-listener` | 256 | Open streams one member has been given by `ACCEPT`; a CONNECT past it is closed `0x49` |
| `vlan-broadcasts-per-second` | 20 | Broadcast and multicast datagrams per member, each of which can be a copy for every listener in the room |
| `vlan-room-list` | 256 | Entries on a room's whitelist, and on its ban list |
| `vlan-id-secret` | random | The key of `player_id` and of the vIP a `client_key` gets, at least 16 characters, never logged. Unset, it is drawn at each start, and a restart then gives every player a new id and a new vIP in each room |
| `log-level` | `info` | `debug`, `info`, `warn`, `error`, `none`. While the server runs, SIGUSR1 makes it one level more verbose and SIGUSR2 one level less (never quieter than `error`); each change is logged. Not on Windows, which has no such signals |
| `stop-on-stdin-eof` | off | Shut down when standard input reaches end of file. For a program that runs `holywisp` as a child with a pipe on its stdin (the Node wrapper does): the server then never outlives its parent. Leave it off under systemd, where stdin is `/dev/null` |

`GET /health` returns `{"status":"ok"}` and `GET /stats` returns the counters (connections,
streams, bytes, and every refusal/throttle/block tally), both on the same port. `/stats` also
names the running build (`version`) and, as `warpState`, what the WARP state file means at the
last look: `configured`, `canMark` (the process may mark sockets), `usable`, `state` (`ok`,
`missing`, `unreadable`, `malformed`, `stale`, `noCapability` or `off`), `ageSeconds` since the
router last rewrote it and the usable `tunnels` per family. `connections.total` counts every
socket, `/health` and `/stats` polls included; `connections.webSocket` and
`connections.webTransport` count the Wisp clients by transport and `connections.httpReplies` the
plain HTTP answers. `webTransport.quic` sums what QUIC counted over the sessions that have ended
(packets sent, received and lost, spurious losses, bytes, congestion events, PTOs, and the sum of
each session's last smoothed RTT). `streamEnds` says why streams ended, by the close reason the
server sent: `ended` once open (the remote's end, an error, a full queue), `failed` before they
opened (resolving, the egress policy, the destination limits, the dial, the proxy), `refused` for
a CONNECT turned away before it was a stream, and the client's own `clientClose` and
`connectionEnd`, each `beforeOpen` and `afterOpen`. `timing` holds histograms (`count`, `sumUs`,
and `buckets` up to each of `boundsMs`, the last for the rest) of resolving, of connecting (from
the first dial to open, the proxy's handshake included) and of the first remote byte (from the
later of open and the client's first DATA), for TCP dialled here, TCP through the proxy and UDP.
`warpTunnels` has the same per `udp-warp-marks` tunnel, by its position there and the router's
name for it (never the mark), with the TCP connects that failed. Fields are only ever added. With
`webtransport`, `GET /webtransport.json` on that port is `{"url": ..., "hashes": [...]}`: the URL
to open (`webtransport-url`, or `""`) and the certificate hashes a page passes to
`new WebTransport(url, {serverCertificateHashes})`.

`/stats` also has every worker by index, whichever worker answers the poll: `workers[]` with its
`state`, `connections`, `streams`, `bytesIn`, `bytesOut`, `queuedBytes` (both directions, what
`server-queue-max` bounds), `loopAgeMs` (since its loop last ran its half-second heartbeat: under a
second when it is well, growing when it is stuck) and `loopLag` (a histogram of how late each
heartbeat ran). `liveness.workerLoopAgeMaxMs` is the stalest of them, the one number to alarm on;
`drain` says whether a drain is under way and how long it has left; `memory` is what the
process's cgroup is charged and its `memory.max` (Linux). A fatal signal writes a crash report to
the log (the signal, the thread by name, `hw-worker-3`, and its frames for `addr2line`) before
the process ends as a crash. [docs/operations.md](docs/operations.md) is how these fit together.

## Running as a service

The packages install the unit for you (the `.deb` also enables and starts it, the `.rpm` leaves
that to `sudo systemctl enable --now holywisp`). To run it by hand from a source build, the same
files the packages install make the `wisp` user and group and the two directories:

```sh
sudo install -Dm0644 deploy/systemd/holywisp.sysusers /etc/sysusers.d/holywisp.conf
sudo install -Dm0644 deploy/systemd/holywisp.tmpfiles /etc/tmpfiles.d/holywisp.conf
sudo systemd-sysusers holywisp.conf && sudo systemd-tmpfiles --create holywisp.conf
sudo install -m0755 build/release/holywisp /usr/bin/holywisp
sudo install -Dm0644 deploy/systemd/holywisp.service /etc/systemd/system/holywisp.service
sudo install -m0640 -o root -g wisp deploy/holywisp.conf /etc/holywisp/holywisp.conf
sudo systemctl daemon-reload && sudo systemctl enable --now holywisp
```

The config may hold password hashes, so it is `root:wisp` mode `0640`, never world-readable. State
(the reputation store) lives in `/var/lib/holywisp`, owned by `wisp`; the unit cannot start
without that directory (`ReadWritePaths`).

The unit caps the service at `MemoryMax=1G`, and `deploy/holywisp.conf` sizes the server-wide
queue budget (`server-queue-max`, 512 MiB, and 128 MiB per client address) to stay under it with
room for the process itself, so a flood of slow peers pauses clients instead of getting the
service killed by the kernel. The server also reads the cap (the tightest cgroup v2 `memory.max`
over it) when it starts, and holds `server-queue-max` to half of it, saying so in the log. 1 GiB
is a small box's cap: a busy relay needs more, and the cap is the one place to set it,
`sudo systemctl edit holywisp` with `[Service]` and `MemoryMax=8G`, say. Then raise
`server-queue-max` in the config to match, or the budget stays at the config's value.
[docs/operations.md](docs/operations.md) has what the memory goes to, per connection and per
stream, and how to size the cap from `/stats`.

A restart drops every open tunnel unless `drain-timeout-s` is set, in which case the stop
waits up to that long for them to finish (keep the unit's `TimeoutStopSec`, 90 s by default,
above it). With `worker-watchdog-s` (60 in the packaged config), a server that is alive but has a
wedged worker ends itself with a crash report and `Restart=on-failure` restarts it.

`holywisp -s reload` (SIGHUP) re-reads the nginx-style config, site manifests and app modules and
swaps them in without dropping a client. Other `KEY = VALUE` changes take a restart. The log level
has its own signals: `sudo systemctl kill -s USR1 holywisp` makes the log one
level more verbose, `-s USR2` one level less, without dropping a client.

## Web server

`--nginx-config FILE` turns the process into an edge web server: `server`, `location`,
`upstream`, `proxy_pass`, `try_files`, `rewrite`, `return`, `map`, `limit_req` and `add_header`
parse as in nginx, plus holyWisp directives for one-line sites and in-process apps.

```
server {
    server_name example.com;
    site https://github.com/owner/repo auto_bake=on;   # clone, build, serve, redeploy on push
}
server {
    server_name app.example.com;
    site /srv/app { preset vite-spa; }
    location /api/ { proxy_pass http://127.0.0.1:6969; }
    use vault;
}
```

What is in it: static hosting with precompressed `.zst`/`.br`/`.gz` sidecars, ETag, Range and an
in-memory asset cache; a reverse proxy with keep-alive pools, failover and WebSocket/HMR
pass-through; TLS 1.2/1.3 with ACME HTTP-01 and Redis-shared certificates; HTTP/3; a CDN cache;
Cloudflare real-IP trust; a bring-your-own-domain router; a DoS shield; a frontend build pipeline
(Astro, Vite, Next.js, LightningCSS); and fused app modules (`use <app>;`) such as a
Bitwarden-compatible vault. Request smuggling, forwarded-header spoofing and path escapes are
closed by default. The reference is [docs/webserver.md](docs/webserver.md).

## Terminal streams (Twisp)

With `enable-twisp = on` and an authenticated v2 client, a `CONNECT` of stream type `0x03` runs the
command in its hostname field on a pseudo-terminal and relays it as a stream. This is a remote
shell by design, so it is off by default and gated behind the enable flag **and** a password
login; the systemd sandbox still contains whatever it spawns. Leave it off unless you need it.
The command line may be up to 4096 bytes (a host name in a TCP or UDP `CONNECT` stays at 255),
holds no NUL, and is split like a shell would into at most 64 arguments. Each terminal's
`CONNECT` counts against the per-source connect rate as a TCP or UDP one does.

## Client

`holywisp-client` is netcat through a Wisp server:

```sh
# UDP, wisp-v2 with a password (the first line of the file; or $HOLYWISP_PASSWORD)
build/release/holywisp-client -s ws://wisp.example:6001/ --udp --user me --pass-file ~/.wisp-pass 1.1.1.1 53

# throughput against a TCP echo service, and one way: to a discard service, from a chargen
build/release/holywisp-client --bench 268435456 echo.example 7
build/release/holywisp-client --bench 268435456 --upload discard.example 9
build/release/holywisp-client --bench 268435456 --download chargen.example 19

# the same over WebTransport, pinned to the certificate hash /webtransport.json lists
build/release/holywisp-client -s https://wisp.example:6001/ --pin <base64 sha-256> example.org 80
```

The password is the first line of `--pass-file`, or `$HOLYWISP_PASSWORD` with `--user`. `--pass`
still takes it on the command line, where every user of the host can read it in the process list.

`--credit BYTES` asks a v2 server for stream credit with an initial window of `BYTES` per stream
(a window under 16384 counts as 16384, on both ends): the server then sends each TCP stream only
what this client has read and one window more, and the
client grants more as it reads (a CREDIT once it has read half a window). `--read-rate BPS` makes
the client read what arrives no faster than `BPS` bytes a second, a slow reader; with `--credit`
that holds the server, and the remote behind it, to that rate. Over `--bench` with `--credit`, each
stream keeps at most half a window in flight, so the window bounds the rate as it does natively.
`--upload-credit` asks a v2 server for upload credit (extension `0xE4`): the client's sends on each
TCP stream are counted in bytes against the limit the server raises as its remote takes them,
instead of CONTINUE's window of packets.

An `https://` server URL is WebTransport (UDP, port 443 unless the URL says otherwise). There is no
certificate authority check: `--pin` (the certificate's SHA-256 in base64 or hex) or `--pin-key`
(its public key's, as curl's `--pinnedpubkey` takes it, up to four, any one matching) is what
authenticates the server, and `--insecure` takes any certificate, for loopback tests. A server's
own rotating certificates are pinned with `--pin` and `/webtransport.json`; an operator's (a
Let's Encrypt one, say) with `--pin-key`, which outlives a renewal that keeps the key (certbot's
`--reuse-key`):

```sh
openssl x509 -in cert.pem -noout -pubkey | openssl pkey -pubin -outform der \
  | openssl dgst -sha256 -binary | base64      # the value for --pin-key
```

`--origin` sends an origin header, for a server with `allow-origin`. `--connect-to ADDR` sends the
datagrams to `ADDR` while the URL's host stays the SNI and `:authority`, as curl's option of that
name does: one host of a server with `webtransport-cert-dir`, reached by its address. Every address
a name resolves to is tried in turn. `--udp-buffer N` sets the UDP socket's buffers
(4 MiB by default); `--udp-buffer 212992` receives as a browser does on a Linux with stock settings,
which is how a server's bursts are tested against a receive buffer that small.

The library behind it is `include/holywisp/client.h`: connect, open streams, send, poll events
(`hw_client_opts.webtransport` for WebTransport). `hw_client_send` waits for the server's CONTINUE
when a stream's window is spent; a caller with its own event loop uses `hw_client_try_send`, which
never waits (`HW_ERR_AGAIN`), with `hw_client_window` for the packets a stream has left and
`hw_client_unsent` / `hw_client_flush` for a frame the socket took only in part. `tests/test_e2e.c`, `tests/test_e2e_wt.c` and
`tests/test_security.c` are the reference for using it.

## Browser demo

`examples/wisp-webclient.html` is a dependency-free, single-file browser client styled with the
Holo theme. The server serves it on `GET /` by default (`serve-webclient`), so just open the
server's URL in a browser; the page defaults its Wisp field to that same origin. You can also open
the file directly. It confirms a server works interactively: it does the Wisp handshake, opens
one TCP stream to a destination, sends a plain HTTP request, and prints the response plus a
per-packet trace. The **Wisp server URL** field is front-and-center so you can point it at a local
`ws://127.0.0.1:6001/` or an external `wss://wisp.example.com/` domain.

Two toggles, both on by default:

- **UDP** carries Wisp over WebTransport (HTTP/3 on QUIC, so UDP) instead of a WebSocket. The page
  reads the relay's `/webtransport.json`: pinned hashes, or none for a Web PKI certificate, and the
  URL to dial, where `""` means the relay's own host and port. It races WebTransport against a
  WebSocket. WebTransport gets a 1 s head start, counted from the click, so fetching the JSON never
  delays the WebSocket, and the WebSocket starts at once if the JSON is missing or WebTransport
  fails. The first to finish the Wisp handshake wins, and the winner is remembered per relay: a
  WebSocket win keeps WebTransport off for that relay for an hour. A browser without WebTransport,
  or a relay without the JSON, uses the WebSocket. With UDP off, the WebSocket is used alone.
- **Wisp v2** shows the server's extensions and MOTD, and asks for stream confirmation. Over
  WebTransport, in a browser that reports the server's answer (`WebTransport.protocol`), it also
  offers `wisp-v2-server-stream`, so the server opens the Wisp stream and sends its INFO and
  CONTINUE at once; an older server answers `wisp-v2` and the page opens the stream itself.

The request to the target is a TCP stream from the relay either way; the toggle chooses only how
the page reaches the relay. The default target is `http://api.ipify.org/`.

## Node.js

`node/` is an npm package, `holywisp`, that embeds the server in a Node.js application the way
[wispurr](https://github.com/sylvieisnton/wispurr)'s wrapper does, with the same class shape and
option names: it carries a binary for Linux (x64 and arm64, statically linked), macOS and Windows
(x64 and arm64 each), starts it as a child process and routes the WebSocket upgrades of your own
HTTP server to it. A server that dies is started again, and it never outlives the process that
started it. A Vite plugin is included.

```sh
npm install holywisp            # the newest release
npm install holywisp@nightly    # the newest commit of master that passed its tests
```

A release is a `v<version>` tag. Master is published every night as `holywisp@nightly`: a version
reads `0.5.5-nightly.202611110643.g1a2b3c4` (the version in `node/package.json`, the UTC time, the
commit), and `holywisp --version` inside it says the same. A commit is published once, only after
`Build` passed on it and the tarball was installed and run on every platform it carries. Both come
from CI without a stored token (npm trusted publishing) and with provenance. Pin the exact nightly
an application was tested with.

```ts
import { createServer } from "node:http";
import { holyWisp } from "holywisp";

const wisp = new holyWisp();
await wisp.start(4); // four worker threads behind one port

const server = createServer();
server.on("upgrade", (req, socket, head) => wisp.route(req, socket, head));
server.listen(8080);
```

`route()` passes the client's address on, so the per-client limits and the reputation table keep
working behind it. [`node/README.md`](node/README.md) has the API, the option table and what
differs from wispurr. `make npm` builds the package and `make npm-test` runs its tests.

## Benchmarks

Canonical mirrored table: [BENCHMARKS.md](BENCHMARKS.md). Keep `BENCHMARKS.md` and this section in sync whenever benchmarks are updated (`holywisp pm-build` renders `BENCHMARKS.md` into `https://pm.eli.gift/pkg/holywisp/#benchmarks`).

`bench/` holds a wispmark-style harness that runs holyWisp, finalwisp (`2.0.0`), wispurr C++23,
wispurr Go and epoxy-server on the same host, through the same echo service, driven by the same
clients. Full tables and candidate versions are in [bench/RESULTS.md](bench/RESULTS.md); the method
and how to rerun it are in [bench/README.md](bench/README.md). These are the medians of three 5 s
runs on 2026-12-11 pinned to 8 CPUs (four cores of an AMD Ryzen 9 7950X with both hardware threads
each, Fedora 44, kernel `7.3.4`), in MiB/s through the echo port, with the best server in each row
in bold.

| scenario | holyWisp | finalwisp 2.0 | wispurr C++23 | wispurr Go | epoxy-server |
| --- | --- | --- | --- | --- | --- |
| wisp-js, 10 streams (MiB/s / MiB per CPU-s) | **1,162** (3,547) | 1,123 (**3,555**) | 1,013 (2,643) | 977 (916) | 791 (754) |
| wisp-js, 5 connections x 10 streams (MiB/CPU-s) | **2,252** (**2,488**) | 2,241 (2,359) | 1,815 (1,497) | 1,598 (750) | 1,478 (736) |
| native client, 1 stream | 3,322 | 3,276 | **3,650** | 2,340 | 868 |
| native client, 10 streams | **3,244** | 2,876 | 3,109 | 2,584 | 843 |
| native client, 10 streams, 1 MiB packets | 2,996 | 2,903 | **3,086** | 2,264 | 836 |
| native client, 8 connections x 4 streams (MiB/CPU-s) | **5,417** (**2,261**) | 5,188 (2,172) | 4,492 (1,957) | 2,715 (628) | 3,063 (836) |
| 64 B TCP round trip, p50 / p99 (mean) | **27 / 35 us (27.33)** | 27 / 35 us (27.68) | 27 / 36 us (27.96) | 33 / 45 us (34.36) | 28 / 37 us (28.96) |
| stream churn, lifecycles/s (server cores) | **90,634 (2.66)** | 86,801 (2.78) | 64,876 (3.20) | 44,575 (3.88) | 51,134 (3.34) |
| peak RSS under stream churn | **4.80 MiB** | 21.20 MiB | 12.55 MiB | 437 MiB | 915 MiB |
| UDP, 1200 B, 32 in flight (loss) | 208 (0.00%) | **211 (0.00%)** | 184 (0.00%) | 91.9 (0.00%) | 139 (0.00%) |
| UDP, 1200 B, 256 in flight (loss) | 212 (**0.00%**) | **215** (0.25%) | 115 (49.8%) | 91.3 (1.17%) | 139 (2.52%) |
| UDP, 1200 B, 8 conns x 32 in flight (MiB/CPU-s) | **536** (**414**) | 507 (332) | 431 (218) | 351 (134) | 404 (203) |
| 64 B UDP round trip, p50 / p99 | **26 / 34 us** | 27 / 37 us | 27 / 36 us | 31 / 42 us | n/a |

holyWisp leads multi-connection bulk TCP (`native-8x4`, 5,417 MiB/s and 2,261 MiB/CPU-s),
single-connection multiplexed TCP (`native-10`, 3,244 MiB/s, +12.8% over finalwisp 2.0), both
`wisp-js` scenarios (1,162 and 2,252 MiB/s), stream churn (90,634 lifecycles/s at 2.66 cores and
4.80 MiB peak RSS: 2.6x smaller than wispurr C++23, 4.4x smaller than finalwisp 2.0, 91x smaller
than wispurr Go, and 191x smaller than epoxy-server), multi-connection UDP (536 MiB/s and 414
MiB/CPU-s with 0.00% loss: +5.7% throughput and +24.7% CPU efficiency over finalwisp 2.0), zero-loss
256-in-flight UDP (0.00% loss while every other server drops datagrams), and both TCP and UDP
round-trip latency (27.33 us TCP mean, 26 us p50 / 34 us p99 UDP).

Over WebTransport (QUIC + TLS 1.3 + HTTP/3, holyWisp alone), one stream relays 1,049 MiB/s, ten
streams relay 925 MiB/s, 64 B round trips take 29 us p50 (1.07x WebSocket), and 1200 B UDP relays
180 MiB/s with 0.00% loss. In-tree stitched 512-bit ZMM VAES + Karatsuba VPCLMULQDQ AES-128-GCM
seals at 15.97 GB/s per core on the same Ryzen 9 7950X.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="bench/charts/throughput-dark.png">
  <img alt="Throughput through the echo port for each server and scenario" src="bench/charts/throughput.png">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="bench/charts/efficiency-dark.png">
  <img alt="MiB relayed per CPU-second for each server and scenario" src="bench/charts/efficiency.png">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="bench/charts/udp-dark.png">
  <img alt="UDP throughput and efficiency for each server" src="bench/charts/udp.png">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="bench/charts/latency-dark.png">
  <img alt="Round-trip latency percentiles for each server" src="bench/charts/latency.png">
</picture>

### Web server

`bench/http_bench.py` serves the same files and proxies to the same epoll upstream from holyWisp,
[nginx](https://nginx.org) 1.26.3 (`sendfile`, `open_file_cache`, `gzip_static`, `reuseport`) and
[Caddy](https://caddyserver.com) 2.6.2 (`file_server` with `precompressed`), and drives each with
`wrk` (8 threads, 128 connections, 64 for the 1 MiB file). Medians of three rotated 5 s rounds on
2026-12-17, loopback, 8 workers per server, on the shared devbox (Ryzen 9 7950X, 28 threads, load
average 12 at the start and 18 at the end, so absolute numbers are under background load and the
comparison is paired). Requests per second; the best server in each row in bold.

| Workload | holyWisp | nginx | Caddy |
| --- | --- | --- | --- |
| HTTP/1.1 static 4 KiB | **727,896** | 604,781 | 129,908 |
| HTTP/1.1 precompressed `.gz` 64 KiB | **768,902** | 623,998 | 144,004 |
| HTTP/1.1 reverse proxy, keep-alive | **493,411** | 427,376 | 95,680 |
| HTTPS (TLS 1.3) static 4 KiB | **554,153** | 490,624 | 130,874 |
| p99 latency, static 4 KiB (ms) | **1.56** | 1.75 | 7.16 |
| p99 latency, reverse proxy (ms) | **0.89** | 0.98 | 4.70 |
| Steady-state RSS (MiB) | **22.3** | 89.2 | 56.9 |
| Binary size (MiB) | 2.35 | **1.42** | 38.49 |

holyWisp leads nginx across all five HTTP and HTTPS workloads (+20% on 4 KiB static files with a
per-worker L0 cache and pre-built keep-alive wire buffers, +23% on precompressed `.gz`, +15% on the
HTTP/1.1 reverse proxy with zero-`epoll_ctl` keep-alive socket rebinding and single-pass header
normalization, and +13% on native TLS 1.3) and is 4 to 5.6 times ahead of Caddy, while holding 22.3
MiB RSS across 8 workers (4.0x smaller than nginx's 89.2 MiB and 2.5x smaller than Caddy's 56.9
MiB). On the 1 MiB `sendfile` loopback workload (`static_1m`), holyWisp reaches 21,981 req/s (22.0
GiB/s, 3.15 ms p99) ahead of nginx (21,525 req/s, 21.5 GiB/s, 3.20 ms p99), while Caddy's
multi-threaded Go runtime reaches 24,485 req/s. Full numbers are in
`bench/results/http/results.json`.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="bench/charts/http-rps-dark.png">
  <img alt="Requests per second for holyWisp, nginx and Caddy" src="bench/charts/http-rps.png">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="bench/charts/http-latency-dark.png">
  <img alt="p99 latency for holyWisp, nginx and Caddy" src="bench/charts/http-latency.png">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="bench/charts/http-footprint-dark.png">
  <img alt="Memory and binary size for holyWisp, nginx and Caddy" src="bench/charts/http-footprint.png">
</picture>

### Native C11 package manager and Cloudflare CLI

Measured on devbox (3 paired rotated rounds on 2026-12-19, load average `8.85` at start and `9.41` at end) comparing the pure C11 `holywisp` binary against Node.js (`mcp/cli.mjs`).

| Benchmark | C11 | Node.js | Speedup |
| --- | --- | --- | --- |
| `cf status` (median of 3) | **327.6 ms** | 8,360.8 ms | **25.52x** |
| `cf pages --dry-run` (725 files, BLAKE3 + base64) | **257.4 ms** | 2,357.7 ms | **9.16x** |
| `pm-build` (725 files) | **724.1 ms** | n/a | pure C11 |
| `pm-verify` (725 files) | **12.3 ms** | n/a | pure C11 |
| Full `pm-deploy` (build -> verify -> Pages upload -> cleanup) | **4.62 s** | n/a | pure C11 |
| `powermouse` install (272 pkgs) | **2.07 ms cold / 0.09 ms warm** | n/a | pure C11 |
| `Fracital` install (575 pkgs) | **4.34 ms cold / 0.20 ms warm** | n/a | pure C11 |
| `SystemYA` install (932 pkgs) | **7.48 ms cold / 0.32 ms warm** | n/a | pure C11 |
| 12 MiB HTTPS PUT (edge TLS) | **0.10 s** | n/a | pure C11 |

## Layout

```
include/holywisp/   public headers
src/common/         buffers, logging, event loop (epoll, kqueue, select), resolver, DNS client+cache, rate
                    limiters, reputation, string/int maps, filters, WebSocket + Wisp codecs
src/compat/win32/   Windows only: the POSIX socket calls over Winsock, under their POSIX names
src/server/         holywisp: config, workers, connections, streams, egress, upstream proxy, twisp,
                    the WebTransport listener, and the web server (nginx config, sites, TLS/ACME,
                    reverse proxy, CDN cache, bake and git sync)
src/apps/           fused app modules (vault, wispbaby, stomp, powermouse, holyunblocker, ...)
plugins/hw-v8/      out-of-tree Rust plugin: V8 isolates with warm heap snapshots
src/quic/           TLS 1.3, QUIC, HTTP/3 and WebTransport, sans-IO, for the WebTransport listener
src/client/         libholywisp-client and the holywisp-client CLI
tests/              one binary per module plus the end-to-end and security suites, run by ctest
deploy/             systemd unit, Debian + RPM packaging, the package builder
examples/           wisp-webclient.html: a single-file browser client for interactive testing
node/               the npm package: the Node.js wrapper, its tests and build script
bench/              the comparison harness, its results and charts (make bench)
.github/workflows/  build, format, release (binaries), packages (.deb + .rpm)
```

`CHANGELOG.md` has what changed in each release, `STYLE.md` the coding rules, `AGENTS.md` the rules
for anyone (human or agent) changing the repository, and `LICENSE` the MIT terms.

## Credits

| | GitHub | Name |
| --- | --- | --- |
| <img src="docs/assets/am%20i%20cool%20yet.png" width="64" alt="e9x's avatar"> | [@e9x](https://github.com/e9x) | David Reed |
