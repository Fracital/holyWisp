# KrunkNative / Roblox Parity Audit & Cleanup Inventory

**Date:** 2026-12-20  
**Scope:** Round 13 Wave-2 audit of KrunkNative leakage inside Roblox pages (`tools/roblox-astro/`, `src/apps/roblox_catalog.c`, `src/apps/roblox_omni_bundle.c`) and the `roblox_krunk` / `knet_bridge` parity boundary.  
**Constraint:** Read-only audit of sibling-owned UI files (`index.astro`, `home.astro`, `charts.astro`, `render.ts`). No commits or pushes.

---

## 1. Executive Summary

- **Source UI leaks remaining (`tools/roblox-astro/src/`, `public/`):** **3** items (1 dead exported function + 2 orphaned SVG thumbnails).
- **Previously flagged page leaks already cleared by sibling Round 13 workers:** `index.astro`, `home.astro`, and `charts.astro` no longer contain any `krunk` / `krunk.io` / `knet` references on disk.
- **Stale compiled output (`tools/roblox-astro/dist/`):** **STALE** — `dist/` still contains pre-cleanup `krunk.io` strings in `dist/index.html`, `dist/_astro/home.*.js`, `dist/_astro/charts.*.js`, and `dist/thumbs/krunk-{icon,thumb}.svg`. A fresh `npm run build` in `tools/roblox-astro/` is required after removing the 3 source items below.
- **Backend C Roblox apps (`src/apps/roblox_catalog.c`, `src/apps/roblox_omni_bundle.c`):** **0** `krunk` / `knet` references.
- **C11 engine build & scoped test status:** `knet_bridge.c.o`, `roblox_krunk.c.o`, and `test_knet_bridge` are compiled in all build trees (`build`, `build/debug`, `build/release`, `build-release`). `ctest -R "knet|krunk"` passes **1/1 (100%)** in both `build` (`0.03s`) and `build-release` (`0.02s`).

---

## 2. Exact `file:line` Leak Inventory & Drop-In Removal Snippets

### 2.1 Active Source Leaks (3 items — safe to delete)

| # | File | Lines | Symbol / Content | Callers | Action |
|---|---|---|---|---|---|
| 1 | `tools/roblox-astro/src/lib/render.ts` | 109–130 | `export function renderKrunkCardHtml(wide = false): string` (links to `/krunk/`, loads `/thumbs/krunk-icon.svg`, displays `krunk.io` / `By Krunker`) | **0** callers across `tools/roblox-astro/` | Delete lines 109–130 |
| 2 | `tools/roblox-astro/public/thumbs/krunk-icon.svg` | 1–20 (line 20: `KRUNK`) | Orphaned 1,233-byte Krunk icon SVG | Only dead `renderKrunkCardHtml` | Delete file |
| 3 | `tools/roblox-astro/public/thumbs/krunk-thumb.svg` | 1–16 (line 16: `krunk.io`) | Orphaned 1,133-byte Krunk thumbnail SVG | **0** callers | Delete file |

**Drop-in patch for `tools/roblox-astro/src/lib/render.ts:109-130`** (owned by `@roblox-thumbs-audit-fix`):

```diff
-export function renderKrunkCardHtml(wide = false): string {
-  return `
-    <a href="/krunk/" class="rbx-game-card">
-      <div class="rbx-game-thumb-wrap${wide ? ' rbx-game-thumb-wrap--wide' : ''}">
-        <img src="/thumbs/krunk-icon.svg" alt="krunk.io" class="rbx-game-thumb" loading="lazy" />
-        <span class="rbx-pill" style="position:absolute;top:8px;left:8px;background:rgba(25,27,29,0.85);color:#fff">
-          Featured
-        </span>
-      </div>
-      <h3 class="rbx-game-title">krunk.io</h3>
-      <div class="rbx-game-creator">By Krunker</div>
-      <div class="rbx-game-meta">
-        <span>98% Rating</span>
-        <span>Playable Now</span>
-      </div>
-      <div class="rbx-votebar" aria-label="Rating 98%">
-        <div class="rbx-votebar-track">
-          <div class="rbx-votebar-fill" style="width:98%"></div>
-        </div>
-      </div>
-    </a>
-  `;
-}
```

**Shell cleanup commands for orphaned SVGs + rebuild:**

```bash
rm -f tools/roblox-astro/public/thumbs/krunk-icon.svg \
      tools/roblox-astro/public/thumbs/krunk-thumb.svg
npm --prefix tools/roblox-astro run build
```

### 2.2 Previously Reported Leaks (Already Cleared on Disk)

During this audit, the following earlier references were verified **removed** from source on disk by sibling Round 13 workers (`@roblox-menu-parity`):

- `tools/roblox-astro/src/pages/index.astro:19` — now `{ title: 'Piggy', tag: 'Horror', ... }` (was `krunk.io`).
- `tools/roblox-astro/src/pages/home.astro:127-133,316-317,397,406` — `KRUNK_CARD` removed.
- `tools/roblox-astro/src/pages/charts.astro:86-94,279,289,305,312` — `renderKrunkChartCard()` and `krunkPrefix` removed.

### 2.3 Stale Build Output (`tools/roblox-astro/dist/`)

The following built files still carry pre-cleanup `krunk.io` artifacts and **must be regenerated** via `npm --prefix tools/roblox-astro run build`:

- `tools/roblox-astro/dist/index.html` (`krunk.io` mosaic tile)
- `tools/roblox-astro/dist/_astro/home.astro_astro_type_script_index_0_lang.BlUsDJoT.js` (`idKey: 'krunk'`)
- `tools/roblox-astro/dist/_astro/charts.astro_astro_type_script_index_0_lang.XkAgk71J.js` (`/krunk/`, `/thumbs/krunk-icon.svg`)
- `tools/roblox-astro/dist/thumbs/krunk-icon.svg`
- `tools/roblox-astro/dist/thumbs/krunk-thumb.svg`

---

## 3. `knet_bridge` / `roblox_krunk` Parity Scorecard

| Dimension | Implementation (`src/server/knet_bridge.{h,c}`, `src/apps/roblox_krunk.{h,c}`) | Status | Notes / Boundary |
|---|---|---|---|
| **UDP Batching (GSO / GRO / mmsg)** | `hw_knet_probe_udp_caps()` probes `UDP_SEGMENT` (GSO) and `UDP_GRO` once at runtime. `hw_knet_raw_send_batch()` uses GSO only for same-destination equal-sized runs with `sendmmsg()` fallback. `hw_knet_send_multi_peer_batch()` uses `sendmmsg()` directly and **never** uses GSO across distinct peer IPs. `hw_knet_raw_drain_server()` uses batched `recvmmsg()` with opt-in `UDP_GRO` segment splitting (`hw_knet_raw_enable_gro()`). | **PASS** | Honest GSO scoping prevents cross-peer packet corruption. |
| **Sharding & Scale** | 64 cache-line-aligned open-addressed hash shards (`HW_KNET_TX_SHARDS = 64u`, `_Static_assert(sizeof(hw_knet_tx_shard) % 64 == 0)`), each with its own `pthread_mutex_t` + `pthread_cond_t`. Default capacity `HW_KNET_TX_DEFAULT_MAX_CONNS = 131072u` (128k active UDP game conns), zero global lock on lookup/send. | **PASS** | Supports 100k+ concurrent players with race-free teardown. |
| **Route Isolation (`0xE0` vs `0xE1`)** | `hw_game_route` separates `HW_GAME_ROUTE_KNET = 0xE0` (KrunkNative UDP, `0x03` connect-response IP rewritten) from `HW_GAME_ROUTE_RCC = 0xE1` (Roblox RCC unreliable datagram). Legacy `/knet/` uses 0-byte framing; multiplexed sessions use 1-byte route prefix tag. | **PASS** | Strict discriminator; `roblox_krunk` only matches `/krunk`, `/krunk/config`, `/krunk/health`, `/reviq/*`, and explicit root Krunk client assets (`/client.{js,wasm,data}`, `/sw.js`, `/js/`, `/css/`, `/img/`, `/i18n/`, `/libs/`, `/textures/`, `/windows/`, `/scares/`, `/strike/`, `/vendor/`). |
| **Outbound Leak / `reviq_host` Proxy** | `roblox_krunk.c` rewrites `wss://play.krunk.io/wisp/`, `wss://play.krunk.io/native`, `https://play.krunk.io/knet/`, `https://play.krunk.io/rtc`, `https://wt.krunk.io:8443/native`, `https://assets.krunk.io/`, and `https://js.rev.iq/...` to local/same-origin paths. `/reviq/*` is proxied via runtime `dlopen(libcurl)` with `CURLOPT_FOLLOWLOCATION = 0`, TLS peer/host verification on, 10s timeout, and a 4 MiB body cap (`HW_ROBLOX_KRUNK_MAX_REWRITE_BODY`). | **PASS (isolated)** | Default `reviq_host` is `fracit.al` (`HW_ROBLOX_KRUNK_DEFAULT_REVIQ`). Does **not** run on Roblox Home/Charts/Catalog pages (`roblox_catalog.c`, `roblox_omni_bundle.c` have 0 references). |
| **Auth / Session / Origin Boundary** | On `HW_GAME_ROUTE_RCC`, `require_admission` defaults to `1`: deltas are rejected until `hw_knet_raw_admit()` binds a non-zero `session_token` to `target_port`. Switching ports via 2-byte control message (`hw_knet_raw_on_control()`) clears `admitted` until re-verified. Port allowlist fails closed (`EACCES`). In `roblox_krunk_on_http()`, optional `enforce_host` checks `frontend_host`, and non-GET/HEAD (or `enforce_host=1`) requests with an `Origin` header must pass `hw_rcc_same_origin()`. | **PASS** | No unauthenticated RCC delta injection; cross-origin mutations rejected with `403`. |
| **Root Asset Namespace Note** | `is_root_krunk_asset()` in `roblox_krunk.c:1016-1029` claims `/sw.js` if `roblox_krunk` is mounted ahead of a sibling app on the same vhost, and `roblox_portal.c:982` intentionally passes through non-exclusive root static files (e.g. `/client.js`). | **WATCH** | Keep `roblox_krunk` scoped to its own vhost or ensure `roblox_portal` serves `/sw.js` for `roblox.in.net`. |

---

## 4. Scoped Build & Test Results

### Compiled Artifacts Present

- `build/CMakeFiles/holywisp-server.dir/src/server/knet_bridge.c.o`
- `build/CMakeFiles/holywisp-server.dir/src/apps/roblox_krunk.c.o`
- `build/debug/CMakeFiles/holywisp-server.dir/src/server/knet_bridge.c.o`
- `build/debug/CMakeFiles/holywisp-server.dir/src/apps/roblox_krunk.c.o`
- `build/release/CMakeFiles/holywisp-server.dir/src/server/knet_bridge.c.o`
- `build/release/CMakeFiles/holywisp-server.dir/src/apps/roblox_krunk.c.o`
- `build-release/CMakeFiles/holywisp-server.dir/src/server/knet_bridge.c.o`
- `build-release/CMakeFiles/holywisp-server.dir/src/apps/roblox_krunk.c.o`

### `ctest` Results

| Build Dir | Command | Result | Elapsed |
|---|---|---|---|
| `build` | `ctest --test-dir build -R "knet|krunk" --output-on-failure` | `1/1 Test #55: test_knet_bridge ... Passed` (**100%**) | `0.03 sec` |
| `build-release` | `ctest --test-dir build-release -R "knet|krunk" --output-on-failure` | `1/1 Test #55: test_knet_bridge ... Passed` (**100%**) | `0.02 sec` |

> **Note:** There is no standalone `test_roblox_krunk` ctest target in `CMakeLists.txt` (only `test_knet_bridge` at `CMakeLists.txt:517`). `roblox_krunk.c` is compile-verified across all four build trees.
