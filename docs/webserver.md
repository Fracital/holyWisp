# Web server and edge platform

holyWisp is a Wisp relay first. The same binary is also an nginx-compatible HTTP/1.1, HTTPS and
HTTP/3 web server: static sites, a reverse proxy, TLS with automatic certificates, a CDN cache,
and in-process app modules. This page is the reference for that half. The relay itself is in
[README.md](../README.md), [extensions.md](extensions.md) and [webtransport.md](webtransport.md).

The relay path stays dependency free (libc and pthreads, plus the in-tree TLS 1.3 and QUIC for
WebTransport). The web server adds three optional things: OpenSSL for TCP TLS 1.2/1.3 and ACME
(`HW_HAVE_OPENSSL`), `dlopen` of libcurl (transparent HTTP/S) and libsqlite3 (vault) at run time,
and out-of-tree plugins (`plugins/hw-v8`, `libstomp_edge.so`). A build without them still serves
plain HTTP, static sites and the relay.

## Running it

```
holywisp --nginx-config /etc/holywisp/holywisp.conf --port 8080 --https-port 443 --http-port 80
holywisp --config holywisp.conf -t  # validate syntax, routes and site roots, then exit
holywisp -T holywisp.conf           # parse an nginx-style file and dump it
holywisp -s reload                  # SIGHUP the pid in /run/holywisp/holywisp.pid
holywisp -s stop                    # SIGTERM
```

Other subcommands: `build`, `dev`, `preview` and `bake` (frontend pipeline), `enable` and
`disable` (toggle a file in `sites-enabled`), `vendor-update` (refresh vendored proxy assets) and
`vault-invite` (print a one-time registration URL for the vault app).

A reload swaps the site table, upstream pools and app modules without dropping an open
connection: workers pick the new tables up in a posted task between two callbacks.

| Option | Meaning |
| --- | --- |
| `nginx-config FILE` | load an OpenResty/nginx-style config (`server`, `location`, `upstream`, `map`, `limit_req`, `proxy_pass`, `try_files`, `rewrite`, `return`, `add_header`) |
| `site-config FILE`, `site-dir DIR` | declarative site manifests (one file or every `*.conf` in a directory) |
| `http-port`, `https-port` | the TCP edge: `:80` (ACME challenges and redirect via `tls_edge_bridge`) and `:443` (native per-worker `SO_REUSEPORT` OpenSSL TLS inside `server.c`, or `tls_edge_bridge` when TLS edge proxying / stream SNI splitting is active) |
| `stream-sni-port` | TCP SNI passthrough split |
| `local-runtime` | loopback-only control API under `/_hw/`, Bearer token in `runtime.json` |

## One-line sites

```
server {
    server_name example.com;
    site https://github.com/owner/repo auto_bake=on;      # clone, build, serve, poll for updates
}
server {
    server_name app.example.com;
    site /srv/app { preset vite-spa; safari_compat on; }
    location /api/ { proxy_pass http://127.0.0.1:6969; }
    use vault;                                            # in-process app module
}
```

`preset` is one of `auto`, `astro`, `vite-spa`, `static`, `singlefile`, `nextjs`. `site.c` serves
files from an `openat`-contained root (no symlink or `..` escape, dotfiles hidden except
`/.well-known/`), picks `.zst`, `.br` or `.gz` sidecars by `Accept-Encoding`, answers `ETag`,
`If-None-Match`, `Range` and `If-Range`, and applies `deny-glob` rules to the final resolved
path, so `/admin` cannot reach a denied `/admin/index.html`.

`bake.c` is the build pipeline for a git site: `npm install` into a shared module cache,
the site's build command, LightningCSS, Estrogen, precompressed sidecars, and an atomic swap of
`<out>/current`. `git_sync.c` polls `git ls-remote` (or takes an HMAC-SHA256 webhook) and rebakes
on change, so a push to the repository is a deploy.

## TLS and certificates

`tls_tcp.c` is the OpenSSL TLS 1.2/1.3 context. TLS 1.2 is limited to ECDHE with AEAD suites.
Certificates come from Redis (`auto-ssl:<domain>:latest`, the OpenResty auto-ssl schema, with
pub/sub invalidation) through `redis_cert.c`, or from a fixed pair given by
`webtransport-cert` and `webtransport-key`. `acme_client.c` is an RFC 8555 HTTP-01 client with a
distributed Redis lock; SNIs that fail the eligibility check go to a bounded negative cache so a
flood of random names cannot evict real domains or stall renewals.

Outbound HTTPS (reverse proxy to an `https://` upstream, transparent HTTP/S) verifies the peer
certificate and name by default. An upstream with a private CA needs an explicit opt-out.

`tls_edge_bridge.c` runs one worker thread per core (2 to 16), each with its own epoll set and
`SO_REUSEPORT` listeners. Behind it, `X-Real-IP` and `X-Forwarded-For` are always rewritten from
the TCP peer; client-supplied copies, `Forwarded`, `True-Client-IP` and (for non-Cloudflare
peers) `CF-Connecting-IP` are stripped.

## Reverse proxy

`rproxy.c` and `upstream.c` proxy HTTP/1.1 with keep-alive pools per upstream, passive failover,
WebSocket and HMR pass-through, and `proxy_buffering off` for streaming (Range requests for audio
seeking work). Framing is not negotiable by the client: `Content-Length`, `Transfer-Encoding` and
`Host` are never dropped because a `Connection:` header names them; an upgrade request that
carries a body is refused; a connection that carried an upgrade is never returned to the pool;
and bytes an upstream sends past its declared body are not forwarded.

## Edge features

- `cf_ips.c`: embedded Cloudflare CIDRs with live refresh. `CF-Connecting-IP` is believed only from them.
- `byod_router.c`: `linkroute:v1` host to site lookup in Redis, CNAME chain resolution, per-host service worker.
- `cdn_cache.c`: shared cache with `Vary`, surrogate keys, `ETag`/304, stale-while-revalidate and 206 slicing.
- `asset_cache.c`: sharded in-memory cache for small static files, purged by `git_sync` on deploy.
- `dos_shield.c`: per-subnet buckets, HTTP/2 rapid reset and CONTINUATION limits, Slowloris, QUIC anti-amplification.
- `reviq.c`: injects the Rev.IQ tag per host; `vendor_assets.c` serves vendored proxy bundles.
- `hdr_norm.c`: one duplicate-free response header set on every path.

## App modules and JS

`use <name>;` mounts an in-process module (`include/holywisp/app.h`, ABI 1) that shares the
server's Redis and Postgres pools. Built in: `vault` (Bitwarden-compatible server with WebAuthn,
organizations and SignalR), `wispbaby` (live relay stats), `stomp`, `powermouse`, `holyunblocker`
and `estrogen_gate`. A `libhw_<name>.so` in the module path is loaded the same way (`holt`).

`plugins/hw-v8` is an out-of-tree Rust plugin that runs JavaScript in V8 isolates with a
pre-baked startup heap snapshot; `nextjs.c` and `js_host.c` use it for server rendering, and a
reload recreates isolates in under 100 ms. `stomp_edge.c` hands WebSocket, media, WebRTC, WASM,
snapshot and worker channels to the stomp runtime over a C ABI.

## Benchmarks

Method and results: [bench/README.md](../bench/README.md) and
[bench/RESULTS.md](../bench/RESULTS.md). The web server harness is `bench/http_bench.py`
(wrk against holyWisp, nginx and Caddy, rotated rounds) and `bench/http_charts.py`.
