# Roblox Astro Live Chrome CDP Visual Glitch & Layout Bug Report

**Date:** 2026-12-20  
**Target:** All 20 pre-rendered routes in `tools/roblox-astro/dist` served by temporary loopback `build/release/holywisp` (`rcc_rooms`, `roblox_accounts`, `roblox_catalog`, `roblox_market`, `roblox_admin`, `roblox_portal` + `tools/rbx-archive/trending.json`) backed by an isolated temporary Postgres 17 instance.  
**Harness:** [`tools/roblox-astro-verify/visual-glitch-hunt.mjs`](../tools/roblox-astro-verify/visual-glitch-hunt.mjs)  
**Browser:** Live Chrome CDP (`Chrome/158.0.8127.42` on `127.0.0.1:9222`, fresh isolated tab opened and closed on exit).  
**Matrix:**
- **Baseline sweep (before `#481`):** `19 routes × 2 viewports × 2 themes × 2 auth states = 152 checks` + 46 PNGs visually inspected.
- **Post-fix sweep (after `#479` + `#481`):** `20 routes × 2 viewports (1440×900, 390×844) × 2 themes (dark, light) × 2 auth states (guest, authed) = 160 checks` + 49 PNGs visually inspected.

---

## Executive Summary — Before vs. After (`#481`)

| Metric / Invariant | Baseline (152 checks) | Post-Fix (160 checks) | Status |
| --- | --- | --- | --- |
| Uncaught JS exceptions | `0` | **`0`** | PASS |
| Broken `<img>` elements (`complete && naturalWidth === 0`) | `0` | **`0`** | PASS |
| Zero-size `<canvas>` elements | `0` | **`0`** | PASS |
| Document-level horizontal overflow (`scrollWidth > clientWidth`) | `0` | **`0`** | PASS |
| Overlapping fixed nav / sidebar / main elements | `0` | **`0`** | PASS |
| TopNav items clipped off-screen on Mobile (`390×844`) | `76 / 76` | **`0 / 80`** | **FIXED** |
| Clipped headings / broken mobile grid (`/my/avatar`) | `4 / 4` | **`0 / 4`** | **FIXED** |
| Stuck `"Loading..."` loaders after network idle | `8 / 8` | **`0 / 8`** | **FIXED** |
| Missing font 404s (`/fonts/BuilderSans-SemiBold.woff2/.woff`) | `304` (152/152) | **`0`** | **FIXED** |
| Dark-mode sidebar background (`#rbx-sidebar`) | `rgb(255, 255, 255)` | **`rgb(30, 32, 34)`** | **FIXED** |
| Dark-mode `.rbx-alert-info` contrast (`/login`, `/signup`) | Unreadable white-on-pale-blue | **High-contrast white on dark translucent blue** | **FIXED** |
| Authenticated TopNav duplicate `Log In` / `Sign Up` buttons | Visible on all 19 routes | **Hidden cleanly** | **FIXED** |
| `/my/avatar` 3D WebGL canvas + mobile responsive collapse | 2D only; mobile crushed to 65px | **3D WebGL (`R15 · 3D`) + clean 1-col mobile** | **FIXED** |
| `/charts` & `/home` historical trending | 1 card (`krunk.io` only) | **Full real trending grid + 6 era pills + 5 sort tabs** | **FIXED** |
| **Remaining issues** | **10 bugs** | **1 routing omission (`/admin` 404 in standalone `roblox_portal`) + 1 minor whitespace typo** | See below |

---

## Remaining Findings (Post-Fix)

### 1. [MEDIUM] `/admin` Returns `404 not found` When Served by `roblox_portal` Alone (Without `site { preset auto; }` Fallback)
- **Routes affected:** `/admin` (`8 / 8` checks in standalone `roblox_portal` loopback test).
- **Observed:** Direct navigation to `/admin` returns HTTP `404` (`not found`) when `roblox_portal` is mounted without a downstream `site ... { preset auto; }` static fallback. (Live `edge` works because `roblox.conf` includes a `site /var/www/roblox/dist { preset auto; }` fallback.)
- **Root cause:** `src/apps/roblox_portal.c:611-614` (`is_shell_route()`) lists `spa_routes[] = {"/home", "/charts", "/discover", "/games", "/catalog", "/inventory", "/trades", "/transactions", "/users", "/my", "/communities", "/groups", "/create", "/login", "/signup"}` — **`"/admin"` is missing from `spa_routes[]`**.
- **Fix:** Add `"/admin"` to `spa_routes[]` in `src/apps/roblox_portal.c:611-614`.

### 2. [TRIVIAL] Missing Space Before `"with"` in `/login` Info Callout
- **Routes affected:** `/login`.
- **Observed:** Visual inspection of `/login` shows `POST /roblox/account/loginwith HttpOnly session cookies.` (no space between `login` and `with`).
- **Root cause:** `tools/roblox-astro/src/pages/login.astro:10-11` (`<code>POST /roblox/account/login</code>` immediately followed by newline/text without trailing space or inline spacing after code block collapse).

*(Note: Expected `401 Unauthorized` responses on guest-only probes to `/roblox/account/session` and auth-gated endpoints, and `404` on unseeded `/roblox/catalog/entries/{1,1818}` / `/roblox/groups/1` in a fresh empty Postgres instance, are normal backend responses and render clean UI states with zero stuck loaders or uncaught exceptions.)*

---

## Verification of All 10 Baseline Bugs (`#463` -> `#481`)

| # | Baseline Bug | Original `file:line` | Post-Fix Verification |
| --- | --- | --- | --- |
| 1 | **[CRITICAL]** Dark mode sidebar `#ffffff` + dark-on-dark active link | `shell.css:329,346,373`, `tokens.css:172-183` | **VERIFIED FIXED** — Computed `#rbx-sidebar` is `rgb(30, 32, 34)` with crisp white active link text across all 16 sidebar routes. |
| 2 | **[CRITICAL]** Unreadable white-on-pale-blue `.rbx-alert-info` in dark mode | `shell.css:1027-1031`, `tokens.css:83,86,172-183` | **VERIFIED FIXED** — Visual check of `/login` & `/signup` confirms high-contrast white text on dark translucent blue surface. |
| 3 | **[CRITICAL]** `/my/avatar` mobile (`390×844`) 2-col grid crushed to 65px | `pages/my/avatar.astro:10-11` | **VERIFIED FIXED** — Clean 1-column stack on `390×844` with crisp 3D WebGL R15 avatar + `2D`/`Spin`/`Reset` HUD; `0` clipped elements. |
| 4 | **[HIGH]** Authenticated TopNav showed `Log In` & `Sign Up` beside user pill | `shell.css:269-273`, `shell.ts:63` | **VERIFIED FIXED** — Visual check confirms only Robux, Bell, Settings, and User pill render when authenticated. |
| 5 | **[HIGH]** Mobile (`390×844`) TopNav clipped Settings/Auth/User pill off-screen | `shell.css:89-94,172-178,1058-1066` | **VERIFIED FIXED** — `0 / 80` mobile nav issues; hamburger, logo, Search, Bell, Settings, and avatar pill all fit cleanly inside `390px`. |
| 6 | **[MEDIUM]** 304 font `404`s (`/fonts/BuilderSans-SemiBold.woff*`) | `styles/upstream/builder-fonts.css:71,79` | **VERIFIED FIXED** — **0** font 404s across all 160 checks. |
| 7 | **[MEDIUM]** Stuck `"Loading..."` on `/groups/1` & `"Loading Experience..."` on `/games/<id>` | `pages/groups/[id].astro:24,103`, `pages/games/[placeId].astro:21` | **VERIFIED FIXED** — `0` stuck loaders; `/games/1` displays `"Experience Not Found / Place #1"` and helpful fallback description. |
| 8 | **[MEDIUM]** Dark-mode FOUC / mid-transition button contrast glitch | `layouts/Shell.astro:21`, `shell.ts:224-227` | **VERIFIED FIXED** — All dark-mode buttons (`Explore Charts`, `Get More Items`) render crisp dark backgrounds immediately with zero flash. |
| 9 | **[LOW]** Sidebar `"Messages"` linked to `/transactions` | `components/Sidebar.astro:27-30` | **VERIFIED FIXED** — Renamed to `"Transactions"` and highlights accurately on `/transactions`. |
| 10 | **[LOW]** Polish (mobile `/charts` tabs, raw API paths, guest utilities, `Load More`) | `charts.astro`, `TopNav.astro`, page empty states | **VERIFIED FIXED** — Guest TopNav hides signed-in utilities; `/home` & `/charts` render full historical trending with era pills and scrollable tabs; empty states use clean human-readable copy. |

---

## Route-by-Route Post-Fix Matrix (All 20 Routes)

| Route | Desktop (`1440×900` Dark/Light) | Mobile (`390×844` Dark/Light) | Notes |
| --- | --- | --- | --- |
| `/` | PASS | PASS | 0 glitches |
| `/home` | PASS | PASS | Dark sidebar, `krunk.io`, trending era pills verified visually |
| `/charts` | PASS | PASS | Real historical trending grid + 6 era pills + 5 sort tabs verified visually |
| `/catalog` | PASS | PASS | 0 glitches |
| `/communities` | PASS | PASS | 0 glitches |
| `/create` | PASS | PASS | `Place ID`, `Item Type`, `.rbxl/.rbxlx` file upload verified visually |
| `/games/1` | PASS | PASS | Clean `"Experience Not Found / Place #1"` banner on 404 |
| `/games/1818` | PASS | PASS | Clean fallback banner on 404 |
| `/groups/1` | PASS | PASS | 0 stuck loaders |
| `/inventory` | PASS | PASS | 0 glitches |
| `/login` | PASS | PASS | Dark `.rbx-alert-info` crisp & readable; trivial spacing typo (`loginwith`) |
| `/my/account` | PASS | PASS | 0 glitches |
| `/my/avatar` | PASS | PASS | 3D WebGL `R15 · 3D` + clean 1-col mobile collapse verified visually |
| `/signup` | PASS | PASS | Dark `.rbx-alert-info` crisp & readable |
| `/trades` | PASS | PASS | 0 glitches |
| `/transactions` | PASS | PASS | Sidebar highlights `"Transactions"` accurately |
| `/users/1/profile` | PASS | PASS | 0 glitches |
| `/users/friends` | PASS | PASS | 0 glitches |
| `/users/inventory` | PASS | PASS | 0 glitches |
| `/admin` | **404 (standalone `roblox_portal`)** | **404 (standalone `roblox_portal`)** | Missing `"/admin"` in `src/apps/roblox_portal.c:611-614` (`spa_routes[]`) |
