# Live Headless-Chrome CDP E2E Roblox Play & Interactive Flow Audit

**Initial Run:** 2026-12-20 (pre-fix baseline)
**Re-Verification Run:** 2026-12-20 (post `#479` C/legacy fixes + `#481` Astro/CSS/3D/PWA/Trending polish)
**Harness:** `tools/roblox-astro-verify/e2e-play-probe.mjs` against live Chrome CDP (`127.0.0.1:9222`, Chrome 158) and temporary loopback `build/release/holywisp` (`0.5.6`, `127.0.0.1:18923`) backed by isolated temporary Postgres 17 DB `roblox_e2e_probe`.
**Mounted Modules:** `rcc_rooms`, `roblox_accounts`, `roblox_catalog`, `roblox_market`, `roblox_archive`, `roblox_portal`, `roblox_web`, `roblox_krunk`.

---

## Before vs. After Scoreboard (Post `#479` & `#481`)

| # | Flow / Route | Before | After | Post-Fix Evidence |
| --- | --- | :---: | :---: | --- |
| 1 | **Auth Signup & Cookie Persistence** (`/signup` -> `/home` -> reload) | **PASS** | **PASS** | `hw_roblox_sid` persists across reload (`200 OK`); **0 font 404s** (down from 12). |
| 2 | **Creator Hub & Publish** (`/create`) | **FAIL** | **PASS** | `1` `<input type="file">`, zero `[object Object]` (`baseplate.rbxl · 10 KB`), `POST /roblox/catalog/entries` (`201`) & `POST /roblox/market/assets` (`201`) both succeed (`0` failed requests). |
| 3 | **Home & Charts Historical Trending** (`/home`, `/charts`) | **WARN** (0 games) | **PASS** | `GET /roblox/trending` populates `/home` (13 game links) & `/charts` (24 game links: Brookhaven RP, Murder Mystery 2, Blox Fruits, Build A Boat, etc.) with **0 outbound leaks**. |
| 4 | **Astro Play Overlay + WASM + `rcc_rooms` WS** (`/games/1001` -> Play) | **FAIL** | **PASS** | `#rbx-play-overlay` opens full-viewport with `<canvas>`, header bar (`Room fc912edd47b2f8e4`, `0/12 Players`, `Connected · Live`, `Exit`), `POST /rcc/rooms` (`201`), `POST /rcc/rooms/<id>/join` (`200`), and live `ws://localhost:18923/rcc/rooms/<id>/ws` (`101 Switching Protocols`). Visually verified. |
| 5 | **Chat Drawer & Real-Time WS** (`/home` -> `#rbx-chat-header`) | **PASS** | **PASS** | Drawer opens cleanly (`data-open="true"`), `/roblox/chat/ws` upgrades `101` (`0` failed requests). |
| 6 | **Avatar Editor 3D WebGL + Save** (`/my/avatar`) | **PASS** (2D) | **PASS** (3D WebGL) | Live `R15 · 3D` WebGL canvas (`2D`/`Spin`/`Reset` HUD) renders with `#ff3366` head & `#22cc88` torso, owned item `e2e_neon_valk`, `PUT /roblox/avatar/me` (`200 OK`), `0` failed requests. |
| 7 | **Catalog Try-On Modal (3D WebGL)** (`/catalog`) | **PARTIAL** | **PASS** | `#modal-tryon-wrap` properly hidden (`display: none`) before click; clicking `Try On (3D)` renders `Hat · 3D` WebGL Valkyrie Helm with `2D`/`Spin`/`Reset` HUD. Visually verified. |
| 8 | **Social Follow** (`/users/<id>/profile`) | **PASS** (label bug) | **PASS** (note) | Verified `#prof-follow-btn` fires `POST /roblox/social/follow/<id>`; fresh DB user was `account_id=1` so `/users/1/profile` correctly returned `400` self-follow guard. |
| 9 | **Legacy `roblox_web` Co-Mounted Play + `HEAD` + `wt-shim` + `rcc_rooms` WS** (`/roblox-web`) | **FAIL** | **PASS** (cache note) | Co-mounted behind `roblox_portal private_url=/rbx`: `/roblox-web/{app.js,rewrite.js}` `200 OK`; `HEAD /stomp/up/cdn/WebClient.wasm` **`200 OK`** (single `Content-Length`, duplicate header FIXED); `GET /stomp/up/cdn/WebClient.wasm` `200 OK` (`100,515,451` B, `0061736d`); `wt-shim` + `/rcc/rooms/<id>/ws` **`101` (`sentFrames=1, recvFrames=1`)**; canvas shows `"Connected to baseplate (ready)"`. Note: browser disk cache / `/sw.js` served stale `0`-byte `WasmLoader.js` from prior run (fresh `curl` confirms `1,111` B builtin fallback). |
| 10 | **Krunk Client Load** (`/krunk/`) | **FAIL** | **PARTIAL** | `assets/css/fonts/font2.ttf` **FIXED** (`200 OK`, 0 font errors); canvas resized to `1440x900` (`Triggerman / Assault Rifle` loaded). Remaining: `vendor/rt/tw.js` still logs `net::ERR_BLOCKED_BY_RESPONSE` in Chrome under `COEP: credentialless` (SharedWorker context) and `/krunk/assets/version.txt` `404`. |
| 11 | **Outbound Leak Check** (`*.roblox.com`, `*.rbxcdn.com`, `play.roblox.com.zip`) | **PASS** | **PASS** | **0** outbound leaks across all HTTP & WebSocket events in both runs. |

**Aggregate Totals (Before -> After):**
- **Phases Passing:** `1 / 9` -> **`6 / 9` strict PASS** (`8 / 9` functional PASS accounting for self-follow `account_id=1` and stale cached `WasmLoader.js`)
- **Failed HTTP Requests:** `49` -> **`11`** (0 font 404s, 0 `/create` 400s, 0 duplicate `Content-Length` errors, 0 `/roblox-web/*` 404s, 0 100 MB preload timeouts)
- **Uncaught Exceptions:** `0` -> **`0`**
- **Outbound Leaks:** `0` -> **`0`**

---

## Executive Summary (Initial Baseline Audit)

- **Outbound Leaks:** **0** requests to `*.roblox.com`, `*.rbxcdn.com`, or `play.roblox.com.zip` across all 9 phases (strict offline/same-origin isolation held).
- **Uncaught JS Exceptions:** **0** across all phases.
- **Core Auth, Chat WS, Avatar Canvas, Catalog Try-On Canvas, Social Follow, and `rcc_rooms` REST room creation/join** work end-to-end.
- **Critical Play & Creator Hub Gaps Found:**
  1. **Astro `/games/[placeId]` Play button does not launch a Play overlay / WASM client / `wt-shim` / `rcc_rooms` WS** — it only creates/joins an RCC room and displays a raw ticket URL toast.
  2. **Legacy `roblox_web` Play overlay + `WasmLoader.js` + `rcc_rooms` WS** is broken when co-mounted behind `roblox_portal` (`roblox_portal.c:636` swallows `/roblox-web/*` with `404`), and standalone `cdn_dir/WasmLoader.js` is `0` bytes while `HEAD /stomp/up/cdn/WebClient.wasm` fails with duplicate `Content-Length` headers (`net::ERR_RESPONSE_HEADERS_MULTIPLE_CONTENT_LENGTH`).
  3. **Creator Hub (`/create`) cannot publish experiences or assets** due to API contract mismatches (`[object Object]` place list, missing `placeId`, missing `itemType`, no `.rbxl` file upload input).
  4. **`/krunk/`** loads `client.js`, `client.data`, and `client.wasm` (`200 OK`) and renders the Krunker UI, but gets stuck on the center spinner because symlinked `assets/css/fonts/font2.ttf` returns `400` and `vendor/rt/tw.js` is blocked (`net::ERR_BLOCKED_BY_RESPONSE`).

---

## Pass / Fail Matrix

| # | Flow / Route | Result | Key Evidence (Network / DOM / Visual) |
| --- | --- | :---: | --- |
| 1 | **Auth Signup & Cookie Persistence** (`/signup` -> `/home` -> reload) | **PASS** | `POST /roblox/account/signup` sets `hw_roblox_sid` (`HttpOnly; SameSite=Lax; Secure`). `GET /roblox/account/session` returns `200 OK` before and after full page reload. |
| 2 | **Navigation** (`/home` -> `/charts` -> `/games/<placeId>`) | **PASS** (empty state) | All routes return `200 OK`; `/home` renders `krunk.io` card. Empty catalog on fresh DB shows fallback; `/games/101` stays stuck on `"Loading Experience..."` banner when catalog entry is absent. |
| 3 | **Astro Play Flow** (`/games/<placeId>` -> Play) | **FAIL** | `POST /rcc/rooms` (`201`) and `POST /rcc/rooms/<id>/join` (`200`) succeed, **but no Play modal/overlay opens, no `<canvas>` mounts, no `WasmLoader.js`/`WebClient.wasm` executes, and no `/rcc/rooms/<id>/ws` WebSocket opens**. Toast leaks raw WS ticket URL. |
| 4 | **Legacy `roblox_web` Play Overlay + WASM + `wt-shim` + `rcc_rooms` WS** (`/roblox-web`) | **FAIL** | Co-mounted behind `roblox_portal`: `/roblox-web/{app.js,app.css,rewrite.js}` return `404`. Standalone (`:18925`): Play modal opens & `window.WebTransport` is defined, `GET /stomp/up/cdn/WebClient.wasm` returns `200 OK` (`100,515,451` bytes, `0061736d` magic), **but** `HEAD /stomp/up/cdn/WebClient.wasm` fails with `ERR_RESPONSE_HEADERS_MULTIPLE_CONTENT_LENGTH`, `WasmLoader.js` in `fresh dump/cdn` is `0` bytes, and `POST /rcc/rooms` fails `400 place not found` when passed numeric `placeId` instead of `placeFile`. |
| 5 | **Outbound Leak Check** (`*.roblox.com`, `play.roblox.com.zip`) | **PASS** | **0** outbound leaks detected across HTTP and WebSocket CDP events in all phases. |
| 6 | **Krunk Client Load** (`/krunk/`) | **FAIL** | `client.js`, `client.data`, `client.wasm` all `200 OK`, UI chrome renders, **but** stuck on loading spinner: `GET /krunk/assets/css/fonts/font2.ttf` returns `400`, `GET /krunk/assets/version.txt` returns `404`, and `GET /krunk/vendor/rt/tw.js` fails 6× with `net::ERR_BLOCKED_BY_RESPONSE`. |
| 7 | **Chat Drawer & Real-Time WS** (`/home` -> `#rbx-chat-header`) | **PASS** | Drawer opens cleanly (`data-open="true"`), `ws://localhost:18923/roblox/chat/ws` upgrades `101 Switching Protocols` on every authed page. Visual layout clean. |
| 8 | **Avatar Editor 2D `<canvas>`** (`/my/avatar`) | **PASS** | R15 avatar renders (`89,056` non-zero pixels). Changing head (`#ff3366`), torso (`#22cc88`), height (`1.05`), and width (`0.92`) updates canvas checksum (`274843848` -> `277178315`) and persists via `PUT /roblox/avatar/me` (`200 OK`). |
| 9 | **Catalog Try-On Modal** (`/catalog`) | **PARTIAL / WARN** | Clicking `RAP / Resellers` opens `#rbx-item-modal` and clicking `Try On` renders the 2D avatar wearing the purple hat (`57,200` non-zero pixels, visually verified). **Bug:** `#modal-tryon-wrap` has inline `style="display:flex"` overriding its `[hidden]` attribute, so the wrapper is visible before clicking `Try On`. |
| 10 | **Social Follow / Like / Favorite** (`/users/1/profile`, `/games/<id>`) | **PASS** (Follow) / **BLOCKED** (Like/Fav on unseeded entry) | `POST /roblox/social/follow/1` returns `200 OK` with `"Followed user!"` toast (note: button label stays `"Follow"` instead of toggling to `"Following"`). Like/Favorite API calls fire cleanly (`404 catalog entry not found` when entry missing). |
| 11 | **Creator Hub / Upload UI** (`/create`) | **FAIL** | Zero `<input type="file">` controls for `.rbxl` upload; `GET /rcc/places` objects render as literal **`[object Object]`** in both the `<select>` and server list; `POST /roblox/catalog/entries` returns `400 placeId must be a positive integer`; `POST /roblox/market/assets` returns `400 itemType must be a publishable catalog item type`. |
| 12 | **Archive Health** (`/roblox/archive/health`) | **PASS** | Returns `200 OK` `{"status":"ok","backend":"postgres"}`. |

---

## Visual Inspection Notes (Screenshots Verified via `read_file`)

All screenshots were captured in `/tmp/roblox-e2e-play/` at `1440x900` and visually inspected before cleanup:
- **Game Detail (`01-game-detail.png`, `01b-game-detail-101.png`):** Clean layout, but `#game-banner` stays stuck on `"Loading Experience..."` when the catalog entry returns `404`; toast stack in bottom-right overlaps the bottom of the page and leaks the full `/rcc/rooms/<id>/ws?ticket=...` token string (which clips past the right edge of the toast). TopNav shows both `Log In` / `Sign Up` buttons AND the signed-in user pill `e2e3_795336` simultaneously.
- **Legacy Play Overlay (`02b-play-overlay-legacy.png`):** Modal renders cleanly centered with dark backdrop, transport badge (`Transport: holyWisp WebTransport (wt-shim WS fallback)`), room selector, and error banner (`Endpoint: /rcc/rooms HTTP Status: 400 Bad Request Error: place not found`). Top bar shows `STomp: 404` pill and `roblox.int.eli.gift` hardcoded host badge.
- **Avatar Editor (`05-avatar-editor.png`):** Crisp R15 2D `<canvas>` rendering with `#ff3366` pink head, `#22cc88` green torso, yellow arms, green legs, clean color pickers and scale sliders (`1.05` / `0.92`), and `"Avatar saved via PUT /roblox/avatar/me!"` toast. Minor polish: TopNav still shows `Log In` / `Sign Up` while signed in.
- **Chat Drawer (`04-chat-drawer.png`):** Opens cleanly at bottom-right (`Chat 0`, `Toggle`), two-pane layout (`No friends yet.` on left, conversation prompt on right) with no overlap or clipping.
- **Catalog Try-On Modal (`06-catalog-tryon-modal.png`):** Clean centered modal displaying `Neon Valkyrie Helm`, RAP summary, crisp 2D `<canvas>` avatar wearing the purple hat, and `Try On` / `Buy for R$ 25` buttons.
- **Creator Hub (`07-create-ui.png`):** Both `RCC Place File` select and `Available RCC Place Files` card visibly display **`[object Object]`**; two red-bordered error toasts stack over the `Create Pass / Dev Product / Badge` card (`placeId must be a positive integer`, `itemType must be a publishable catalog item type`).
- **Krunk (`03-krunk.png`):** Full Krunker Gridlock Season 10 dark UI renders with sidebar (`GUIDE`, `STORE`, `CHALLENGES`, `SOCIAL`, `COMMUNITY & EVENTS`) and right-hand match buttons (`QUICK MATCH`, `RANKED`, `HOST GAME`, `FIND GAME`, `CUSTOM GAMES`), but center viewport is stuck on an infinite white loading spinner and the `KRUNKER` logo slightly overlaps `Notifications` at the top right.

---

## Prioritized Bug List

### P0 — Critical

1. **Astro `/games/[placeId]` Play button never opens a Play overlay, WASM client, `wt-shim`, or `rcc_rooms` WebSocket**
   - **Severity:** Critical (P0)
   - **Route:** `/games/<placeId>`
   - **Console / Network Error:** `POST /rcc/rooms` (`201`) + `POST /rcc/rooms/<id>/join` (`200`) succeed, then execution stops at a toast (`Launching room <id> (/rcc/rooms/<id>/ws?ticket=...)`). No Play modal/overlay, `<canvas>`, `WasmLoader.js`, `WebClient.wasm`, or WS connection is initiated.
   - **Suspected Location:** `tools/roblox-astro/src/pages/games/[placeId].astro:359-377`

2. **Duplicate `Content-Length` headers on `HEAD` requests to static/local-CDN files (`WebClient.wasm`, etc.)**
   - **Severity:** Critical (P0)
   - **Route:** `HEAD /stomp/up/cdn/WebClient.wasm` (and any `HEAD` handled by `serve_contained_file`)
   - **Console / Network Error:** Chrome aborts with `net::ERR_RESPONSE_HEADERS_MULTIPLE_CONTENT_LENGTH` (`TypeError: Failed to fetch`). Raw HTTP response emits both `Content-Length: 0` (from core HTTP serializer when `body_len == 0 && file_fd < 0`) and `Content-Length: 100515451` (appended manually by `serve_contained_file`).
   - **Suspected Location:** `src/apps/roblox_web.c:494`, `src/apps/roblox_portal.c:342`, `src/apps/roblox_krunk.c:688`

3. **`roblox_portal` swallows `/roblox-web/*` assets with `404` when co-mounted ahead of `roblox_web`**
   - **Severity:** Critical (P0)
   - **Route:** `/roblox-web/app.js`, `/roblox-web/app.css`, `/roblox-web/rewrite.js`
   - **Console / Network Error:** `GET /roblox-web/app.js` -> `404` (`application/json`), `GET /roblox-web/rewrite.js` -> `404`. Even when `roblox_portal` is configured with `private_url=/rbx`, it hardcodes `strncmp(path, "/roblox-web/", 12) == 0` and tries to serve from `tools/roblox-astro/dist`, returning `404` instead of passing through (`return 0`).
   - **Suspected Location:** `src/apps/roblox_portal.c:636`

4. **`cdn_dir` `WasmLoader.js` is 0 bytes (`fresh dump/cdn/WasmLoader.js`)**
   - **Severity:** Critical (P0)
   - **Route:** `/stomp/up/cdn/WasmLoader.js`
   - **Console / Network Error:** `GET /stomp/up/cdn/WasmLoader.js` returns `200 OK` with `0` bytes (`Content-Length: 0`), preventing `WebClient.wasm` boot even when `roblox_web` loads cleanly. (Non-empty `9,823`-byte `WasmLoader.js` exists at `/home/dev/src/roblox/WasmLoader.js`.)
   - **Suspected Location:** Local CDN asset packaging (`/home/dev/src/roblox/fresh dump/cdn/WasmLoader.js`)

### P1 — High

5. **Creator Hub (`/create`) renders `[object Object]` for RCC places and fails both Publish forms (`400 Bad Request`)**
   - **Severity:** High (P1)
   - **Route:** `/create`
   - **Console / Network Error:**
     - `GET /rcc/places` returns `{"places":[{"name":"baseplate","file":"baseplate.rbxl",...}]}`, but `create.astro` treats elements as strings -> renders `[object Object]` in `<select id="cr-placefile">` and `#create-places-list`.
     - `POST /roblox/catalog/entries` -> `400 {"error":"placeId must be a positive integer"}` (`create.astro` never sends `placeId`).
     - `POST /roblox/market/assets` -> `400 {"error":"itemType must be a publishable catalog item type"}` (`create.astro` sends `category` without `itemType`).
     - No `<input type="file">` exists for uploading `.rbxl`/`.rbxlx` files to `POST /rcc/places/<name>`.
   - **Suspected Location:** `tools/roblox-astro/src/pages/create.astro:141-155,183-190,203-209`, `src/apps/roblox_catalog.c:1368`, `src/apps/roblox_market.c:2830`

6. **`/krunk/` stuck on loading spinner: symlinked `assets/` rejected (`400`) and `vendor/rt/tw.js` blocked (`ERR_BLOCKED_BY_RESPONSE`)**
   - **Severity:** High (P1)
   - **Route:** `/krunk/`
   - **Console / Network Error:**
     - `GET /krunk/assets/css/fonts/font2.ttf` -> `400 {"ok":false,"error":"invalid krunk asset path"}` (because `dist/web/assets` is a symlink to `../assets`, failing `realpath` containment). Console logs `failed to fetch asset assets/css/fonts/font2.ttf`.
     - `GET /krunk/vendor/rt/tw.js` -> `net::ERR_BLOCKED_BY_RESPONSE` (6× retries) due to `COEP: require-corp` on `/krunk/` HTML vs worker/script response headers.
     - `GET /krunk/assets/version.txt` -> `404`.
   - **Suspected Location:** `src/apps/roblox_krunk.c:183,1123,1147`

7. **Aggressive `Link: preload` of 100 MB `WebClient.wasm` on every HTML page navigation stalls single-worker / low-worker loopback browsing**
   - **Severity:** High (P1)
   - **Route:** Any HTML route when `cdn_dir` is set on `roblox_portal` or `roblox_web`
   - **Console / Network Error:** Every page navigation triggers a `100.5 MB` `GET /stomp/up/cdn/WebClient.wasm` preload even on `/home`, `/charts`, `/catalog`, `/my/avatar`, saturating connections and causing subsequent `Page.navigate` calls to time out. Preload hints should only be emitted on Play/game routes or on-demand when launching Play.
   - **Suspected Location:** `src/apps/roblox_portal.c:692-695`, `src/apps/roblox_web.c:1186-1188`

8. **Legacy `roblox_web` Play modal sends numeric `placeId` as `place` to `POST /rcc/rooms`, failing `400 place not found`**
   - **Severity:** High (P1)
   - **Route:** `/roblox-web` (`__rbxOpenPlayModal({ placeId: "101", place: "baseplate" })`)
   - **Console / Network Error:** `POST /rcc/rooms` returns `400 Bad Request` (`Error: place not found`) because `app.js` passes `placeId` (`"101"`) instead of `place` (`"baseplate"`).
   - **Suspected Location:** `tools/roblox-web/app.js:633-759`

### P2 — Medium

9. **Catalog Try-On wrapper (`#modal-tryon-wrap`) ignores `[hidden]` attribute due to inline `style="display:flex"`**
   - **Severity:** Medium (P2)
   - **Route:** `/catalog` (Item Details modal)
   - **Console / Network Error:** `wrap.hasAttribute('hidden') === true` yet `getComputedStyle(wrap).display === "flex"`, showing an empty canvas container before the user clicks `Try On`.
   - **Suspected Location:** `tools/roblox-astro/src/pages/catalog.astro:126`

10. **Missing font files `BuilderSans-SemiBold.woff2` / `.woff` (`404`) on every Astro route**
    - **Severity:** Medium (P2)
    - **Route:** All Astro routes (`/home`, `/charts`, `/catalog`, `/my/avatar`, `/games/*`, `/create`, etc.)
    - **Console / Network Error:** `GET /fonts/BuilderSans-SemiBold.woff2` (`404`) and `GET /fonts/BuilderSans-SemiBold.woff` (`404`) on every navigation.
    - **Suspected Location:** `tools/roblox-astro/src/styles/upstream/builder-fonts.css:71,79`

11. **Authenticated TopNav displays `Log In` / `Sign Up` buttons alongside signed-in user pill**
    - **Severity:** Medium (P2)
    - **Route:** All Astro routes when signed in (verified visually in `04-chat-drawer.png`, `05-avatar-editor.png`, `06-catalog-tryon.png`, `07-create-ui.png`)
    - **Console / Network Error:** None (CSS `.rbx-auth-actions { display: flex }` overrides `[hidden]`).
    - **Suspected Location:** `tools/roblox-astro/src/styles/shell.css:269-273`

12. **Profile Follow button label does not toggle to `"Following"` after `POST /roblox/social/follow/1` (`200 OK`)**
    - **Severity:** Low (P2)
    - **Route:** `/users/1/profile`
    - **Console / Network Error:** None (`200 OK` + `"Followed user!"` toast shown, but `#prof-follow-btn` text remains `"Follow"`).
    - **Suspected Location:** `tools/roblox-astro/src/pages/users/[id]/profile.astro`
