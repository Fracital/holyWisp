# Roblox `WebClient.wasm` Live E2E Proof (`/games/1818`)

- **Target:** `https://roblox.in.net/games/1818`
- **Timestamp:** `2026-12-20T21:18:40.936Z` (elapsed `17,267 ms`)
- **Browser:** Chrome `158.0.8127.42` (V8 `15.8.62.31`) via CDP `http://127.0.0.1:9222` (fresh tab, closed cleanly on exit)
- **Script:** [`tools/roblox-astro-verify/verify_wasm_play.mjs`](../tools/roblox-astro-verify/verify_wasm_play.mjs)
- **Raw JSON:** `/tmp/roblox-wasm-e2e-proof/report.json`

## Verdict

**FAIL — `WebClient.wasm` does NOT boot end-to-end yet.**

Guest room join (`POST /rcc/rooms/:id/join` → `200 OK`), RCC room WebSocket (`wss://.../rcc/rooms/:id/ws` → `101`), `WasmLoader.js` (`200 OK`), and `HEAD /stomp/up/cdn/WebClient.wasm` (`200 OK`, `100,515,451 B`) all succeed, **but boot aborts immediately at `WasmLoader.js:215`** because `WasmLoader.js` tries to load `WasmPlayer.js` from **`https://setup.rbxcdn.com/webclient/version-d9ee426f8fd444d9-RobloxWebClient/WasmPlayer.js`**, which leaks an outbound `*.rbxcdn.com` request and is **blocked by the page's enforced CSP (`script-src-elem`)**.

`https://roblox.in.net/stomp/up/cdn/WasmPlayer.js` **already exists locally** (`200 OK`, `76,099 B`, `X-Roblox-Cache: local-cdn`).

---

## Pass / Fail Checklist

| Check | Result | Measured Detail |
| --- | --- | --- |
| `play_button_clicked` | **PASS** | `#game-play-btn` clicked (`"Play"`), guest modal handled (`"Joining as Guest..."`) |
| `ClientSettings.json_200` | **FAIL** | Not requested during boot; direct `HEAD https://roblox.in.net/stomp/up/cdn/ClientSettings.json` returns **`403 Forbidden`** (`76 B`) |
| `WasmLoader.js_200` | **PASS** | `200 OK`, `Content-Length: 9823`, `Cache-Control: public, max-age=31536000, immutable` (`11 ms`, `encodedDataLength: 0` cached) |
| `WasmPlayer.js_200` | **FAIL** | Requested `https://setup.rbxcdn.com/.../WasmPlayer.js` → **`blocked:csp`** (`status=null`, `0 B`) |
| `WebClient.wasm_200` | **PASS** *(HEAD only)* | `HEAD` `200 OK`, `Content-Type: application/wasm`, `Content-Length: 100515451`, `encodedDataLength: 372`, `Content-Encoding: null`, `7 ms`; **never `GET`-fetched or compiled** (`wasmCompileCalls: []`) |
| `rcc_room_join_200` | **PASS** | `POST /rcc/rooms/81df8d765b888e0e/join` → `200 OK`, `624 B`, `7 ms`, `ticket` present (redacted), `"isGuest":true,"username":"Guest 4806"`, `instanceCount: 864`, `replayEvents: 68` |
| `wt_relay_ready` | **FAIL** | `webTransports: 0`, no `wt-relay` WS handshake. Opened `wss://roblox.in.net/rcc/rooms/81df8d765b888e0e/ws?ticket=...` (`101 Switching Protocols`, `0` text frames) |
| `zero_console_errors` | **FAIL** | `1` console error + `4` browser `Log.entryAdded` errors (details below) |
| `zero_page_errors` | **PASS** | `0` uncaught exceptions |
| `zero_csp_violations` | **FAIL** | `1` enforced violation (`script-src-elem` blocking `https://setup.rbxcdn.com/.../WasmPlayer.js`) |
| `zero_failed_requests` | **FAIL** | `4` failed entries (`401 /roblox/account/me`, `404 /roblox-web/rewrite.js` + `ERR_ABORTED`, `blocked:csp` on `WasmPlayer.js`) |
| `zero_outbound_roblox_rbxcdn` | **FAIL** | `1` outbound request to `setup.rbxcdn.com` |
| `canvas_nonzero_bbox` | **PASS** | `<canvas id="canvas" class="rbx-play-canvas emscripten">` bbox `1425x851` (backing `1280x720`), visible |
| `frames_or_draws_advancing` | **FAIL** | `rafDelta=0`, `drawDelta=0` over `2.5s` (`2d` context only, `2` static `fillRect` calls, `0` WebGL draws) |

**Score: 5 / 14 PASS, 9 / 14 FAIL** (with `WebClient.wasm_200` being `HEAD`-only, not a full WASM fetch/compile).

---

## Key Network Requests & Headers

| Asset | Method & URL | Status | `Content-Length` | `encodedDataLength` | `Content-Encoding` | `Cache-Control` | Timing |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Document | `GET https://roblox.in.net/games/1818` | `200` | `48059` | — | `null` | `no-cache` | — |
| Room join | `POST https://roblox.in.net/rcc/rooms/81df8d765b888e0e/join` | `200` | `624` | `793` | `null` | `no-store` | `7 ms` (start `+5729 ms`) |
| WasmLoader | `GET https://roblox.in.net/stomp/up/cdn/WasmLoader.js` | `200` | `9823` | `0` (cache) | `null` | `public, max-age=31536000, immutable` | `11 ms` (start `+5759 ms`) |
| WebClient.wasm | `HEAD https://roblox.in.net/stomp/up/cdn/WebClient.wasm` | `200` | `100515451` | `372` | `null` | `public, max-age=31536000, immutable` | `7 ms` (start `+5771 ms`) |
| WasmPlayer | `GET https://setup.rbxcdn.com/webclient/version-d9ee426f8fd444d9-RobloxWebClient/WasmPlayer.js` | `blocked:csp` | `null` | `0` | `null` | `null` | `0 ms` (start `+6288 ms`) |
| RCC WS | `GET wss://roblox.in.net/rcc/rooms/81df8d765b888e0e/ws?ticket=<redacted>` | `101` | — | — | — | — | open `+9 ms`, `0` text frames |

### Direct `curl -I` probe of `/stomp/up/cdn/*`

| URL | Status | `Content-Type` | `Content-Length` | `Cache-Control` | Extra Headers |
| --- | --- | --- | --- | --- | --- |
| `https://roblox.in.net/stomp/up/cdn/WasmPlayer.js` | `200 OK` | `application/javascript; charset=utf-8` | `76099` | `public, max-age=31536000, immutable` | `X-Roblox-Upstream-Rule: cdn`, `X-Roblox-Cache: local-cdn` |
| `https://roblox.in.net/stomp/up/cdn/WebClient.wasm` | `200 OK` | `application/wasm` | `100515451` | `public, max-age=31536000, immutable` | — |
| `https://roblox.in.net/stomp/up/cdn/ClientSettings.json` | **`403 Forbidden`** | `application/json; charset=utf-8` | `76` | `no-store` | `X-Roblox-Upstream-Rule: cdn`, `X-Roblox-Upstream-Status: 403` |

### Cross-Origin Isolation & CSP on `/games/1818`

- `window.crossOriginIsolated`: **`true`**
- `typeof SharedArrayBuffer === "function"`: **`true`**
- `typeof WebTransport === "function"`: **`true`**
- `Cross-Origin-Opener-Policy`: `same-origin`
- `Cross-Origin-Embedder-Policy`: `require-corp`
- `Cross-Origin-Resource-Policy`: `same-origin`
- `Content-Security-Policy`:
  `default-src 'self'; script-src 'self' 'unsafe-inline' 'wasm-unsafe-eval' https://js.rev.iq; style-src 'self' 'unsafe-inline'; img-src 'self' data: blob: https://*.rbxcdn.com https://*.roblox.com https://fracit.al; font-src 'self' data: https://*.rbxcdn.com; connect-src 'self' ws: wss: https://*.roblox.com https://*.rbxcdn.com https://js.rev.iq https://fracit.al; media-src 'self' blob: https://*.rbxcdn.com; worker-src 'self' blob:; frame-src 'self' https://fracit.al; frame-ancestors 'self'`
- Minor hygiene note: `X-Content-Type-Options: nosniff` is emitted **twice** on `/games/1818`, `WasmPlayer.js`, and `ClientSettings.json`.

---

## Errors Recorded

### Console Errors (`1`)
1. `[WasmLoader] Failed to load https://setup.rbxcdn.com/webclient/version-d9ee426f8fd444d9-RobloxWebClient/WasmPlayer.js` (`+6288 ms`)

### Browser `Log.entryAdded` Errors (`4`)
1. `network`: `Failed to load resource: the server responded with a status of 401 (Unauthorized)` — `https://roblox.in.net/roblox/account/me` (`+335 ms`)
2. `network`: `Failed to load resource: the server responded with a status of 404 (Not Found)` — `https://roblox.in.net/roblox-web/rewrite.js` (`+5756 ms`)
3. `security`: `Refused to execute script from 'https://roblox.in.net/roblox-web/rewrite.js' because its MIME type ('application/json') is not executable, and strict MIME type checking is enabled.` (`+5756 ms`)
4. `security`: `Loading the script 'https://setup.rbxcdn.com/webclient/version-d9ee426f8fd444d9-RobloxWebClient/WasmPlayer.js' violates the following Content Security Policy directive: "script-src 'self' 'unsafe-inline' 'wasm-unsafe-eval' https://js.rev.iq". Note that 'script-src-elem' was not explicitly set, so 'script-src' is used as a fallback. The action has been blocked.` (`+6288 ms`)

### CSP Violations (`1`)
- `effectiveDirective`: `script-src-elem` (`disposition: enforce`)
- `blockedURI`: `https://setup.rbxcdn.com/webclient/version-d9ee426f8fd444d9-RobloxWebClient/WasmPlayer.js`
- `sourceFile`: `https://roblox.in.net/stomp/up/cdn/WasmLoader.js:215:19`

### Failed Requests (`4` events across `3` URLs)
1. `GET https://roblox.in.net/roblox/account/me` → `401`
2. `GET https://roblox.in.net/roblox-web/rewrite.js` → `404` (`application/json`)
3. `GET https://roblox.in.net/roblox-web/rewrite.js` → `net::ERR_ABORTED` (`canceled: true`)
4. `GET https://setup.rbxcdn.com/webclient/version-d9ee426f8fd444d9-RobloxWebClient/WasmPlayer.js` → `blocked:csp`

### Outbound `*.roblox.com` / `*.rbxcdn.com` Leaks (`1`)
1. `GET https://setup.rbxcdn.com/webclient/version-d9ee426f8fd444d9-RobloxWebClient/WasmPlayer.js` (`Script`, `+6288 ms`)

---

## Root Causes & Required Fixes

1. **[BLOCKER] `WasmLoader.js` points at `https://setup.rbxcdn.com` instead of `/stomp/up/cdn`.**
   - `WasmLoader.js:9` defines `apiBaseUrls.prod.setupCdnBase = "https://setup.rbxcdn.com"`.
   - `WasmLoader.js:205-215` resolves `context.engineBase` to `https://setup.rbxcdn.com/webclient/version-d9ee426f8fd444d9-RobloxWebClient` and appends `<script src="${engineBase}/WasmPlayer.js">`, bypassing the local copy at `/stomp/up/cdn/WasmPlayer.js` (`200 OK`, `76,099 B`).
   - **Fix:** Rewrite `setupCdnBase` / `resolveLoaderContext()` in the served `WasmLoader.js` (or proxy rewrite rules) so `engineBase` resolves to `/stomp/up/cdn` on `roblox.in.net`, keeping `script-src 'self'` intact and eliminating the outbound `setup.rbxcdn.com` leak.
2. **[BLOCKER] `/stomp/up/cdn/ClientSettings.json` returns `403 Forbidden`.**
   - **Fix:** Mirror/serve a local `ClientSettings.json` (with `200 OK`, `application/json`) from `/stomp/up/cdn/ClientSettings.json` instead of rejecting it at the upstream proxy.
3. **[BUG] `/roblox-web/rewrite.js` returns `404 Not Found` (`application/json`).**
   - **Fix:** Either serve the script at `/roblox-web/rewrite.js` with `application/javascript` or remove the `<script src="/roblox-web/rewrite.js">` reference from the Play flow.
4. **[VERIFY AFTER #1–#3] `wt-relay` & WebGL render loop.**
   - Current run opened `wss://roblox.in.net/rcc/rooms/81df8d765b888e0e/ws?ticket=...` (`101`) and showed `"Connected · Live"` even though `WasmPlayer.js` was CSP-blocked and `WebClient.wasm` was never fetched or compiled. Once `WasmPlayer.js` loads from `/stomp/up/cdn`, re-run this script to verify `GET WebClient.wasm` (`100,515,451 B`), `WebAssembly.compile/instantiate`, `wt-relay` (`{url, certHashes}` → `{"t":"ready"}`), and non-zero WebGL draw / `rAF` advancement.
5. **[MINOR] Initial guest `GET /roblox/account/me` logs a `401` console/network error.**
   - Expected for unauthenticated visitors, or optionally return `{authenticated:false}` with `200` if zero browser network error logs is desired.

---

## Reproducing

```bash
node tools/roblox-astro-verify/verify_wasm_play.mjs \
  --base-url https://roblox.in.net \
  --path /games/1818 \
  --cdp http://127.0.0.1:9222 \
  --out-dir /tmp/roblox-wasm-e2e-proof \
  --wait-ms 90000
```
