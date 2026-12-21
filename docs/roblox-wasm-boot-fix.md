# Roblox `WebClient.wasm` Boot Fix (`/games/1818`)

- **Target:** `https://roblox.in.net/games/1818`
- **Verifier:** [`tools/roblox-astro-verify/verify_wasm_play.mjs`](../tools/roblox-astro-verify/verify_wasm_play.mjs)
- **Result:** **14 / 14 PASS** (up from **5 / 14 PASS, 9 / 14 FAIL** in [`docs/roblox-wasm-e2e-proof.md`](./roblox-wasm-e2e-proof.md))
- **Final Report JSON:** `/tmp/roblox-wasm-e2e-final2/report.json` (`21,489 ms`, `90` total requests, `0` failed, `0` HTTP `>=400`)

---

## Before vs. After Pass Table

| Check | Before (`#587`) | After (`#592`) | Measured Detail (After) |
| --- | --- | --- | --- |
| `play_button_clicked` | PASS | **PASS** | `#game-play-btn` clicked (`"Play"`) |
| `ClientSettings.json_200` | FAIL (`403` / not requested) | **PASS** | `200 OK`, `1,350,106 B` (`application/json`), `22,893` preloaded flags |
| `WasmLoader.js_200` | PASS | **PASS** | `200 OK`, `4,358 B` (same-origin rewritten loader) |
| `WasmPlayer.js_200` | FAIL (`blocked:csp` -> `setup.rbxcdn.com`) | **PASS** | `200 OK`, `33,824 B` (same-origin matched build) |
| `WebClient.wasm_200` | PASS *(HEAD only, never compiled)* | **PASS** | Full **`GET` `200 OK`**, `100,515,451 B` (`encodedDataLength: 100,515,823`, `578 ms`), `compileStreaming` (`479 ms`) + `instantiate` (`60 ms`) |
| `rcc_room_join_200` | PASS | **PASS** | `200 OK`, `hasTicket=true` |
| `wt_relay_ready` | FAIL (`webTransports=0`) | **PASS** | `wss://roblox.in.net/wt-relay?room=...&ticket=...` -> `{"t":"ready","maxDatagramSize":1200}` (`+1 ms`) |
| `zero_console_errors` | FAIL (`console=1, log=4`) | **PASS** | `console=0, log=0` |
| `zero_page_errors` | PASS | **PASS** | `count=0` |
| `zero_csp_violations` | FAIL (`1` `script-src-elem`) | **PASS** | `count=0` |
| `zero_failed_requests` | FAIL (`4` failed) | **PASS** | `count=0` (`0` HTTP `>=400` across `90` requests) |
| `zero_outbound_roblox_rbxcdn` | FAIL (`1` `setup.rbxcdn.com`) | **PASS** | `count=0` |
| `canvas_nonzero_bbox` | PASS | **PASS** | `1425x851` (`webgl2` context bound to `#canvas`) |
| `frames_or_draws_advancing` | FAIL (`rafDelta=0, drawDelta=0`) | **PASS** | `rafDelta=55`, **`drawDelta=1216`** over `2.5s` (`webglDrawArrays: 1047`, `webglDrawElements: 3213`) |

**Score: 5 / 14 PASS -> 14 / 14 PASS.**

---

## Root Causes Fixed

1. **`WasmLoader.js` hardcoded `https://setup.rbxcdn.com` (CSP violation + outbound leak).**
   - Rewrote `tools/roblox-astro/public/stomp/up/cdn/WasmLoader.js` (and deployed to `edge:/var/www/roblox/cdn/WasmLoader.js`) so `apiBaseUrls` and `resolveLoaderContext()` resolve strictly from same-origin `/stomp/up/cdn` with zero hardcoded `*.rbxcdn.com` / `*.roblox.com` hosts.
2. **`ClientSettings.json` missing from local CDN (`403 Forbidden`).**
   - Installed the real `ClientSettings.json` (`1,349,721 B`, `22,893` flags) into `tools/roblox-astro/public/stomp/up/cdn/ClientSettings.json` and `edge:/var/www/roblox/cdn/ClientSettings.json` (`200 OK`, `application/json`).
3. **`/roblox-web/rewrite.js` returned `404` (`application/json`).**
   - `roblox_portal` mounts `private_url=/roblox-web` with `static_dir=/var/www/roblox/dist` and maps `/roblox-web/<rel>` to `<static_dir>/<rel>`. Placed `rewrite.js` at `tools/roblox-astro/public/roblox-web/rewrite.js` and `tools/roblox-astro/public/rewrite.js` so `GET /roblox-web/rewrite.js` returns `200 OK` (`application/javascript`).
4. **Canvas 2D context collision & missing `WasmPlayer.js` DOM nodes in `[placeId].astro`.**
   - `drawPlayCanvasBanner()` previously called `playCanvas.getContext('2d')` on `#canvas`, permanently locking `#canvas` to 2D so `WasmPlayer.js`'s `getContext('webgl2')` returned `null`. Removed the 2D context call on `#canvas` and added the hidden Emscripten/WasmPlayer DOM elements (`#server`, `#proxyenabled`, `#input-container`, `#loading-overlay`, etc.).
5. **Mismatched `WasmPlayer.js` build & missing engine companion assets on `edge:/var/www/roblox/cdn/`.**
   - Deployed the build-matched `WasmPlayer.js` (rewritten to 100% same-origin: `M` host map -> `location.host`, flags -> `/stomp/up/cdn/ClientSettings.json`, locales -> `/stomp/up/locale/...`, no `tr.rbxcdn.com` thumbnail fetches), `WebClient.js` (rewritten to `/stomp/up/<rule>/`, same-origin Blob pthread worker wrapper inheriting page COEP, `wtRelayUrl` propagation, and `*.in.net` -> `/stomp/up/<rule>/` mapping), `WebClient.metadata.json`, `WebFlags.json`, `audio-processor-fast.js`, `stub.js`, plus `content/`, `ExtraContent/` (including the exact `14,330,707 B` `InExperience.rbxm`), `PlatformContent/`, and `shaders/` with `0755`/`0644` permissions.
6. **`wt-relay` ticket missing from WebSocket URL (`CLOSE 4003`).**
   - Updated `[placeId].astro` to dial `wss://<host>/wt-relay?room=<roomId>&ticket=<ticket>` and send the `{url, certHashes}` control handshake, receiving `{"t":"ready","maxDatagramSize":1200}` immediately.
7. **Stale Service Worker / immutable cache eviction & `#605` diagnosis.**
   - Bumped `tools/roblox-astro/public/sw.js` `CACHE_VERSION` and versioned `WasmLoader.js?v=5` / `WasmPlayer.js?v=5` / `WebClient.js?v=5`.
   - Diagnosis for `#605` intermittent `_astro/_placeId_*.js` 504s: concurrent Astro builds + `rsync --delete` from multiple workers temporarily swapped `_astro/` chunk hashes while `abulxt-edge-wisp` was restarting during C-side deploys (not a `roblox.conf` route-order bug).

---

## Recommended C-Side Follow-ups (for `@roblox-backend-parity` — no `.c`/`.h` edited here)

1. **`src/apps/roblox_web.c` (`add_security_headers`)**: emit `Cross-Origin-Embedder-Policy: require-corp` on `/stomp/up/cdn/*.js` responses as well as HTML so Emscripten pthread workers can load `WebClient.js` directly without needing the same-origin Blob worker wrapper.
2. **`src/apps/roblox_accounts.c` (`handle_get_session`)**: for unauthenticated visitors without `hw_roblox_sid`, consider returning `200 {"authenticated":false,"isGuest":false}` (or auto-issuing a guest session) if zero-`401` cold loads are desired before the user clicks Play.
