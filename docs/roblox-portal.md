# `roblox_portal` — Astro Static Site Server for Roblox Web

`roblox_portal` (`src/apps/roblox_portal.h`, `src/apps/roblox_portal.c`) is a compiled-in holyWisp
App ABI v1 module (`use roblox_portal [key=value ...];`) that serves the Astro 1:1 Roblox Web
rebuild (`tools/roblox-astro/dist` by default) directly from holyWisp's worker event loop.

## Mount Configuration (Production `roblox` Vhost Cutover)

Replace `use roblox_web ...;` (or place `use roblox_portal ...;` ahead of any legacy fallback)
on the `roblox.int.eli.gift` vhost so all Roblox Web shell routes and Astro assets are served
directly from `tools/roblox-astro/dist`:

```nginx
server {
    listen 8443 ssl;
    server_name roblox.int.eli.gift;

    # Dedicated C11 API modules dispatch first:
    use estrogen_gate;
    use rcc_rooms;
    use roblox_accounts;
    use roblox_catalog;
    use roblox_market;

    # Astro 1:1 Roblox Web frontend + KrunkNative game client:
    use roblox_portal static_dir=tools/roblox-astro/dist private_url=/rbx frontend_host=roblox.int.eli.gift enforce_host=1 rooms_api=/rcc/rooms accounts_api=/roblox/account stomp_url=/stomp/pb;
    use roblox_krunk client_dir=/home/dev/src/KrunkNative/dist/web private_url=/krunk relay_url=/krunk/relay reviq_host=fracit.al;
}
```

### Route Resolution Order for Astro `dist/`

1. **Exact pre-rendered Astro route**: `/<route>` -> `<static_dir>/<route>/index.html` (e.g., `/home` -> `home/index.html`, `/charts` -> `charts/index.html`, `/my/avatar` -> `my/avatar/index.html`, `/users/friends` -> `users/friends/index.html`).
2. **Parameterized deep-link template fallback**: dynamic IDs not pre-rendered at build time resolve to their Astro page template (`200`, never `404`):
   - `/games/<id>` -> `games/1/index.html`
   - `/groups/<id>` -> `groups/1/index.html`
   - `/users/<id>/profile` -> `users/1/profile/index.html`
   - `/catalog/<id>` -> `catalog/index.html`
   - `/discover` -> `charts/index.html`
3. **Root shell**: `/` and `<private_url>` -> `index.html` (falling back to `home/index.html` or embedded HTML if absent).

### Configuration Keys

| Key | Default | Environment Override | Description |
| --- | --- | --- | --- |
| `static_dir` | `tools/roblox-astro/dist` | `HW_ROBLOX_PORTAL_STATIC_DIR` | Root directory of the built Astro site. |
| `private_url` | `/roblox-web` | `HW_ROBLOX_PORTAL_PRIVATE_URL` | Private prefix for `/config`, `/health`, and shell/asset access. |
| `frontend_host` | `roblox.int.eli.gift` | `HW_ROBLOX_PORTAL_FRONTEND_HOST` | Allowed `Host` when `enforce_host=1`. |
| `enforce_host` | `0` | `HW_ROBLOX_PORTAL_ENFORCE_HOST` | Reject mismatched `Host` / cross-origin `Origin` headers with `403`. |
| `cdn_dir` | `""` | `HW_ROBLOX_PORTAL_CDN_DIR` | Optional local CDN directory; emits `Link:` preload hints for `WasmLoader.js`, `WasmPlayer.js`, `WebClient.wasm`, and `ClientSettings.json`. |
| `rooms_api` | `/rcc/rooms` | `HW_ROBLOX_PORTAL_ROOMS_API` | RCC rooms API base advertised in `/roblox-web/config`. |
| `accounts_api` | `/roblox/account` | `HW_ROBLOX_PORTAL_ACCOUNTS_API` | Accounts API base advertised in `/roblox-web/config`. |
| `stomp_url` | `/stomp/pb` | `HW_ROBLOX_PORTAL_STOMP_URL` | STomp relay endpoint advertised in `/roblox-web/config`. |

## Routing & SPA Fallback

- **API endpoints:**
  - `GET /roblox-web/config` (and `<private_url>/config`) — JSON runtime configuration (`staticDir`, API bases, `krunkConfigUrl`, feature flags).
  - `GET /roblox-web/health` (and `<private_url>/health`) — JSON uptime, request/shell/static/304/error counters, and `static_ready`.
- **SPA shell routes (`200 index.html`, never `404`):**
  `/`, `/index.html`, `<private_url>`, `<private_url>/`, `/home`, `/charts`, `/discover`,
  `/games/*`, `/catalog/*`, `/inventory/*`, `/trades/*`, `/transactions/*`, `/users/*`,
  `/my/*`, `/communities/*`, `/groups/*`, `/create/*`, `/login`, `/signup`.
  If `index.html` is absent on disk, an embedded minimal HTML shell is returned with `200`.
- **Static assets:**
  - `/_astro/*` and `/fonts/*`: served with `Cache-Control: public, max-age=31536000, immutable`.
  - `/favicon.svg`, `/*.css`, `/*.js`, `/*.wasm`, and other static extensions: served from `static_dir`. Non-exclusive root assets that do not exist in `static_dir` pass through (`return 0`) so downstream modules (such as `roblox_krunk` for `/client.js`) can handle them.
- **Sibling routes never swallowed:** `/rcc/*`, `/roblox/*`, `/krunk/*`, `/__estrogen_fw*`, `/stomp/*`, `/_pb`, `/_ho/*`, `/api/status`.

## Performance & Security

- **Zero-copy `sendfile`:** Static files are transferred via `resp->file_fd` (`hw_sys_sendfile()` on plain TCP and kTLS `SSL_sendfile()` on TLS).
- **Precompressed sidecars:** Prefers `.br` then `.gz` when `Accept-Encoding` advertises support and the sidecar is strictly contained under `static_dir`.
- **Conditional caching:** Weak `ETag` (`W/"<mtime>-<size>[-<enc>]"`) with `If-None-Match` returning `304 Not Modified`. Shell HTML uses `Cache-Control: no-cache`.
- **Path containment:** Rejects leading `/`, `..`, `\`, percent-encoded traversal (`%2e`, `%2f`, `%5c`), control bytes, and symlink escapes outside `hw_sys_realpath(static_dir)`.
- **Security headers:** `X-Content-Type-Options: nosniff`, `Referrer-Policy: no-referrer`, `Cross-Origin-Resource-Policy: same-origin`, plus COOP/COEP and a strict `Content-Security-Policy` allowing `'self'`, `ws:`/`wss:`, `https://*.rbxcdn.com`, and `https://*.roblox.com` on HTML shell responses. Same-origin `Origin` guard via `hw_rcc_same_origin()`.
