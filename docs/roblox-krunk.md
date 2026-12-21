# `roblox_krunk` — KrunkNative Web Client Hosting & Relay Rewriter

`roblox_krunk` (`src/apps/roblox_krunk.h`, `src/apps/roblox_krunk.c`) is a compiled-in holyWisp
App ABI v1 module (`use roblox_krunk [key=value ...];`) that serves the KrunkNative web client
in place (never copying the ~85 MiB `dist/web` tree) and rewrites upstream `krunk.io` / `rev.iq`
endpoints to our own relay in HTML and JavaScript text responses.

## Mount Configuration

```nginx
use roblox_krunk client_dir=/home/dev/src/KrunkNative/dist/web private_url=/krunk relay_url=/krunk/relay;
```

### Configuration Keys

| Key | Default | Environment Override | Description |
| --- | --- | --- | --- |
| `client_dir` | `/home/dev/src/KrunkNative/dist/web` | `HW_ROBLOX_KRUNK_CLIENT_DIR` | Directory containing the built KrunkNative web client (served in place). |
| `private_url` | `/krunk` | `HW_ROBLOX_KRUNK_PRIVATE_URL` | Mount prefix for the Krunk client, SPA fallback, `/config`, and `/health`. |
| `play_url` | `https://play.krunk.io/` | `HW_ROBLOX_KRUNK_PLAY_URL` | Upstream play URL advertised in `/krunk/config`. |
| `relay_url` | `/krunk/relay` | `HW_ROBLOX_KRUNK_RELAY_URL` | Base URL/path for rewritten outbound relay endpoints. |
| `wisp_url` | `wss://play.krunk.io/wisp/` | `HW_ROBLOX_KRUNK_WISP_URL` | Wisp URL advertised in `/krunk/config`; overriding away from default also overrides the `wisp` rewrite target. |
| `reviq_host` | `fracit.al` | `HW_ROBLOX_KRUNK_REVIQ_HOST` | Publisher host for Rev.IQ ads; locks `js.rev.iq` rewrites to `https://js.rev.iq/<reviq_host>` and sets `Origin`/`Referer` on `/reviq/*` proxy requests. |
| `frontend_host` | `""` | `HW_ROBLOX_KRUNK_FRONTEND_HOST` | Optional `Host` enforced when `enforce_host=1`. |
| `enforce_host` | `0` | `HW_ROBLOX_KRUNK_ENFORCE_HOST` | Reject mismatched `Host` / cross-origin `Origin` headers with `403`. |

## Endpoints & Asset Serving

- `GET /krunk/config` (and `<private_url>/config`) — JSON configuration for the Astro frontend launch card (`clientDir`, `privateUrl`, `playUrl`, `relayUrl`, `wispUrl`, `features`, `rewriteRules`).
- `GET /krunk/health` (and `<private_url>/health`) — JSON uptime and request/static/rewritten/304/error counters.
- `<private_url>/*` — Serves `index.html`, `client.js`, `client.wasm`, `client.data`, `css/*`, `img/*`, `i18n/*`, `js/kn-*.js`, `libs/*`, and falls back to `index.html` (`200`) for extensionless SPA deep links.
- Root-level client files (`/client.js`, `/client.wasm`, `/client.data`, `/sw.js`, `/js/*`, `/css/*`, `/img/*`, `/i18n/*`, `/libs/*`) — Served directly when present in `client_dir`, passing through (`return 0`) if absent.

## Bounded Endpoint Rewrite Table

Rewriting is performed **only** on HTML/JS text responses (`.html`, `.htm`, `.js`, `.mjs`), never on binary files (`.wasm`, `.data`, images, fonts). Both input and rewritten output are hard-capped at `HW_ROBLOX_KRUNK_MAX_REWRITE_BODY` (4 MiB). When replacements occur, `X-Krunk-Rewritten: <count>` is included.

| Rule | Upstream Prefix | Rewritten Target (default `relay_url=/krunk/relay`) |
| --- | --- | --- |
| `wisp` | `wss://play.krunk.io/wisp/` | `/krunk/relay/wisp/` (or custom `wisp_url`) |
| `native` | `wss://play.krunk.io/native` | `/krunk/relay/native` |
| `knet` | `https://play.krunk.io/knet/` | `/krunk/relay/knet/` |
| `rtc` | `https://play.krunk.io/rtc` | `/krunk/relay/rtc` |
| `wt` | `https://wt.krunk.io:8443/native` | `/krunk/relay/wt/native` |
| `assets` | `https://assets.krunk.io/` | `/krunk/relay/assets/` |
| `reviq_canonical` | `'https://js.rev.iq/' + CANONICAL_HOST` | `'https://js.rev.iq/fracit.al'` |
| `reviq_host_expr` | `https://js.rev.iq/' + host + '` | `https://js.rev.iq/fracit.al` |
| `reviq_krunk` | `https://js.rev.iq/krunk.io` | `https://js.rev.iq/fracit.al` |
| `reviq_slash` | `https://js.rev.iq/` | `https://js.rev.iq/fracit.al` |

Requests to `/reviq/*` (or `<relay_url>/reviq/*`) are proxied server-side via `dlopen(libcurl.so.4)` strictly to `https://js.rev.iq/<reviq_host>` with `Origin: https://<reviq_host>` and `Referer: https://<reviq_host>/` (default `fracit.al`).

Binary assets use zero-copy `resp->file_fd` (`hw_sys_sendfile`), precompressed `.br`/`.gz` sidecars, weak `ETag` + `If-None-Match` (`304`), and `Cache-Control: public, max-age=31536000, immutable`.
