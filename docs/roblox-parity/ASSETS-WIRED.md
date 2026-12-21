# Official Roblox Asset Wiring Report (`roblox.in.net`)

**Date:** 2026-12-20
**Owner:** `@roblox-assets-wire`
**Source manifest:** `docs/roblox-parity/assets-manifest.json` (126 SHA-256 verified mirrored assets in `tools/roblox-astro/public/icons/roblox/official/`)

---

## 1. Typed Registry & Reusable Components (New Files)

| File | Purpose |
| --- | --- |
| `tools/roblox-astro/src/components/officialAssets.ts` | Generated typed registry (`OFFICIAL_ASSETS`, `OfficialAssetId`, `OfficialAssetCategory`, `OFFICIAL_SPRITE_ICONS`) synced directly from `docs/roblox-parity/assets-manifest.json` (all 126 entries), plus `renderOfficialAssetImg()`, `renderOfficialSpriteImg()`, and `renderOfficialEmptyState()` helpers for client-side scripts. |
| `tools/roblox-astro/src/components/OfficialAsset.astro` | Renders `<img src="/icons/roblox/official/..." alt="..." width="..." height="..." loading="..." decoding="async" />` with automatic default dimensions from manifest SVG metadata. |
| `tools/roblox-astro/src/components/OfficialWordmark.astro` | Renders the official Roblox wordmark (`roblox-wordmark-white.svg`, `roblox-wordmark-dark.svg`, `roblox-wordmark.svg`, or theme-aware `variant="auto"`). |
| `tools/roblox-astro/src/components/OfficialIcon.astro` | Renders standalone official icons (`roblox-logo-white`, `robux-130`, `filter-menu`, `lock`, `trade-icon`, `premium-120`, `ten-percent-more`, etc.) and single-cell cropped sprite `<img>` icons (`robux-gold`, `robux-dark`, `robux-white`, `votes-up`, `votes-playing`, `votes-refresh`) from `robux.svg` and `votes-sprite.svg`. |

---

## 2. Pages Wired & Assets Swapped

| Page | Swapped / Wired Official Assets |
| --- | --- |
| `src/pages/index.astro` (`/`) | Replaced `/icons/roblox/roblox-wordmark-white.svg` with `<OfficialWordmark variant="white" />` (`/icons/roblox/official/roblox-wordmark-white.svg`); replaced `<RobloxIcon name="roblox-tilt" />` with `<OfficialAsset id="roblox-logo-white" />`; updated `<link rel="icon">` / `apple-touch-icon` to `/icons/roblox/official/favicon.ico`, `roblox-logo-white.svg`, `favicon-apple-touch-icon.png`; wired official `hero-bg-1.webp`..`hero-bg-8.jpg`, `hero-landing-1.png`, `hero-landing-2.png` into the 80-tile cosmic mosaic wall. |
| `src/pages/home.astro` (`/home`) | Wired `<OfficialAsset id="empty-state-oof-light" />` into the guest friends strip; replaced `renderRobloxIcon('thumb-up-filled')` and `renderRobloxIcon('playing')` on experience cards with `renderOfficialSpriteImg('votes-up')` and `renderOfficialSpriteImg('votes-playing')` backed by `/icons/roblox/official/votes-sprite.svg`. |
| `src/pages/catalog.astro` (`/catalog`) | Wired `<OfficialAsset id="filter-menu" />` on Categories heading, `<OfficialIcon name="robux-gold" />` on Price (Robux) heading, `renderOfficialSpriteImg('robux-gold', 14)` on all Marketplace listing prices, and `renderOfficialEmptyState()` (`empty-state-oof-light.svg`) for empty filter results. |
| `src/pages/games/[placeId].astro` (`/games/1818`) | Wired `<OfficialAsset id="empty-state-oof-light" />` on empty events panel, `<OfficialAsset id="lock" loading="eager" />` on Private Servers heading, and `renderOfficialSpriteImg('votes-up')` / `renderOfficialSpriteImg('votes-playing')` on recommended experience cards. |
| `src/pages/login.astro` (`/login`) | Wired `<OfficialWordmark variant="auto" width={148} height={28} />` (`roblox-wordmark-dark.svg` / `roblox-wordmark-white.svg`) into the login card header. |
| `src/pages/signup.astro` (`/signup`) | Wired `<OfficialWordmark variant="auto" width={148} height={28} />` into the signup card header. |
| `src/pages/robux.astro` (`/robux`) | Replaced CSS text badge `<span class="rbx-robux-hex">R$</span>` with `<OfficialAsset id="robux-130" />`; added `<OfficialAsset id="ten-percent-more" />` on Premium bonus lines, `<OfficialAsset id="premium-120" />` on Premium heading, and `<OfficialIcon name="robux-gold" />` on monthly stipends. |
| `src/pages/trades.astro` (`/trades`) | Wired `<OfficialAsset id="trade-icon" />` in page header and `renderOfficialEmptyState()` (`empty-state-oof-light.svg`) for empty offer tabs. |
| `src/pages/charts.astro` (`/charts`) | Replaced `renderRobloxIcon('thumb-up-filled')` and `renderRobloxIcon('playing')` with `renderOfficialSpriteImg('votes-up')` and `renderOfficialSpriteImg('votes-playing')` (`/icons/roblox/official/votes-sprite.svg`). |
| `src/pages/create.astro` (`/create`) | Replaced `<RobloxIcon name="robux" />` and `renderRobloxIcon('robux', 13)` with `<OfficialIcon name="robux-gold" />` and `renderOfficialSpriteImg('robux-gold', 13)` (`/icons/roblox/official/robux.svg`). |

---

## 3. Build, Deploy & Live CDP 9222 Verification (`https://roblox.in.net`)

- **Build:** `npm --prefix tools/roblox-astro run build` -> **42 page(s) built, 0 errors**.
- **Deploy:** `rsync -az tools/roblox-astro/dist/ edge:/var/www/roblox/dist/` -> succeeded.
- **Live Chrome CDP 9222 Audit (cookies cleared, cache disabled, service worker bypassed):**

| Route | Official Elements (`/icons/roblox/official/`) | Unique Official Assets Loaded | `brokenImages` | Outbound `*.roblox.com` / `*.rbxcdn.com` |
| --- | ---: | ---: | ---: | ---: |
| `/` | **85** (82 `<img>` + 3 `<link>`) | 14 (`roblox-wordmark-white.svg`, `roblox-logo-white.svg`, `favicon.ico`, `favicon-apple-touch-icon.png`, `hero-bg-1..8`, `hero-landing-1..2`) | **0** | **0** |
| `/home` | **165** | 2 (`empty-state-oof-light.svg`, `votes-sprite.svg`) | **0** | **0** |
| `/catalog` | **26** | 2 (`filter-menu.svg`, `robux.svg`) | **0** | **0** |
| `/games/1818` | **26** | 3 (`empty-state-oof-light.svg`, `votes-sprite.svg`, `lock.svg`) | **0** | **0** |
| `/login` | **2** | 2 (`roblox-wordmark-dark.svg`, `roblox-wordmark-white.svg`) | **0** | **0** |
| `/robux` | **16** | 4 (`robux-130.svg`, `ten-percent-more.svg`, `premium-120.svg`, `robux.svg`) | **0** | **0** |

### Visual Screenshot Comparison vs `https://www.roblox.com`
- **Wordmark:** Rendered `/icons/roblox/official/roblox-wordmark-white.svg` (on `/`) and `/icons/roblox/official/roblox-wordmark-dark.svg` (on `/login`) match the official `320x60` tilted-O Roblox wordmark geometry from `css.rbxcdn.com` StyleGuide.css 1:1.
- **Robux Icon:** Rendered `/icons/roblox/official/robux-130.svg` (on `/robux`) and cell `(0,0)` of `/icons/roblox/official/robux.svg` (on `/catalog`) match the official hexagon-with-square-hole Robux coin captured from `https://www.roblox.com/catalog` 1:1.
