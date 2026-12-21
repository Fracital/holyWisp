# Roblox Font Parity (`https://roblox.in.net`)

Canonical record of the official Roblox WOFF2 font set installed in
`tools/roblox-astro/public/fonts/` and declared in
`tools/roblox-astro/src/styles/tokens.css`, verified live against
`https://www.roblox.com/` via Chrome CDP (`127.0.0.1:9222`).

## Summary of Changes

1. **Installed all 34 official mirrored Roblox WOFF2 fonts** from
   `tools/roblox-astro/public/icons/roblox/official/font-*.woff2`
   (manifest: `docs/roblox-parity/assets-manifest.json`, authoritative
   `@font-face` rules: `docs/roblox-parity/roblox-css/`):
   - **Builder Sans** (14 faces: weights `100, 300, 400, 500, 600, 700, 800`, normal + italic)
   - **Builder Extended** (10 faces: weights `300, 400, 600, 700, 800`, normal + italic)
   - **Builder Mono** (1 face: weight `400`, normal)
   - **Comic Neue** (2 faces: weights `400, 700`, normal)
   - **Roboto Condensed** (6 unicode-range subsets: weight `400`, normal)
   - **text-security-disc** (1 face: weight `400`, normal)
2. **Retained Source Sans Pro legacy TTF** (2 faces: `SourceSansPro-Regular.ttf` `400`,
   `SourceSansPro-Semibold.ttf` `600`) because the official Roblox WOFF2 mirror does not
   ship Source Sans Pro (Roblox migrated to Builder Sans) and `--rbx-font-display` /
   `--rbx-font-body` keep `'Source Sans Pro'` in their stack.
3. **Removed 3 stale Builder Sans OTF binaries** (`BuilderSans-Regular.otf`,
   `BuilderSans-Medium.otf`, `BuilderSans-Bold.otf`) — fully superseded by the 14-face
   official `BuilderSans-*.woff2` set (each ~35 KB WOFF2 vs ~77 KB OTF).
4. **Updated `tools/roblox-astro/src/styles/tokens.css`**:
   - Replaced lines 6–44 with all 36 canonical `@font-face` rules (`font-display: swap`,
     exact `font-weight`, `font-style`, and `unicode-range`).
   - Added `'Builder Mono'` at the front of `--rbx-font-mono`; preserved `'Builder Sans'`
     and `'Source Sans Pro'` on `--rbx-font-display` and `--rbx-font-body`.
5. **Stripped duplicate legacy OTF/TTF `@font-face` blocks** (approved in #615) from
   `tools/roblox-astro/src/styles/upstream/builder-fonts.css` (lines 5–195) and
   `tools/roblox-astro/src/styles/upstream/loading-overlay.css` (lines 55–88). Those
   duplicate blocks previously left unloaded `.otf` `FontFace` entries in
   `document.fonts`, causing `document.fonts.check('16px "Builder Sans"')` to return
   `false` on clean SW-bypass loads.
6. **Zero runtime hotlinks**: every `src: url('/fonts/...')` resolves locally from
   `https://roblox.in.net/fonts/` (`Cache-Control: public, max-age=31536000, immutable`,
   `Content-Type: font/woff2`).

## Complete `@font-face` & File Mapping (36 Faces)

| # | Family | Weight | Style | Local Path (`/fonts/...`) | Source Mirror File | Upstream Roblox CDN URL | Bytes | SHA-256 (prefix) | Unicode Range / Notes |
|---:|---|---:|---|---|---|---:|---:|---|---|
| 1 | `Builder Sans` | 100 | normal | `/fonts/BuilderSans-100.woff2` | `font-builder-sans-100.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Thin.woff2` | 34,192 | `e9fc01d109d7` | full (`Builder.css`) |
| 2 | `Builder Sans` | 100 | italic | `/fonts/BuilderSans-100-italic.woff2` | `font-builder-sans-100-italic.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-ThinItalic.woff2` | 35,672 | `535b9831a5f4` | full (`Builder.css`) |
| 3 | `Builder Sans` | 300 | normal | `/fonts/BuilderSans-300.woff2` | `font-builder-sans-300.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Light.woff2` | 35,252 | `a00b35c0a8e4` | full (`Builder.css`) |
| 4 | `Builder Sans` | 300 | italic | `/fonts/BuilderSans-300-italic.woff2` | `font-builder-sans-300-italic.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-LightItalic.woff2` | 36,980 | `60b95688d4f9` | full (`Builder.css`) |
| 5 | `Builder Sans` | 400 | normal | `/fonts/BuilderSans-400.woff2` | `font-builder-sans-400.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Regular.woff2` | 34,952 | `1a5f55a95ecd` | full (`Builder.css`) |
| 6 | `Builder Sans` | 400 | italic | `/fonts/BuilderSans-400-italic.woff2` | `font-builder-sans-400-italic.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Italic.woff2` | 36,804 | `e38713294246` | full (`Builder.css`) |
| 7 | `Builder Sans` | 500 | normal | `/fonts/BuilderSans-500.woff2` | `font-builder-sans-500.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Medium.woff2` | 35,340 | `76ca78302e0f` | full (`Builder.css`) |
| 8 | `Builder Sans` | 500 | italic | `/fonts/BuilderSans-500-italic.woff2` | `font-builder-sans-500-italic.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-MediumItalic.woff2` | 37,664 | `9ebf87754d62` | full (`Builder.css`) |
| 9 | `Builder Sans` | 600 | normal | `/fonts/BuilderSans-600.woff2` | `font-builder-sans-600.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-SemiBold.woff2` | 35,780 | `e1938cb55e6f` | full (`Builder.css`) |
| 10 | `Builder Sans` | 600 | italic | `/fonts/BuilderSans-600-italic.woff2` | `font-builder-sans-600-italic.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-SemiBoldItalic.woff2` | 37,732 | `f96da3adc1f0` | full (`Builder.css`) |
| 11 | `Builder Sans` | 700 | normal | `/fonts/BuilderSans-700.woff2` | `font-builder-sans-700.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Bold.woff2` | 35,360 | `95795831365e` | full (`Builder.css`) |
| 12 | `Builder Sans` | 700 | italic | `/fonts/BuilderSans-700-italic.woff2` | `font-builder-sans-700-italic.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-BoldItalic.woff2` | 37,120 | `647384989c17` | full (`Builder.css`) |
| 13 | `Builder Sans` | 800 | normal | `/fonts/BuilderSans-800.woff2` | `font-builder-sans-800.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-ExtraBold.woff2` | 35,200 | `6c1a8146a48d` | full (`Builder.css`) |
| 14 | `Builder Sans` | 800 | italic | `/fonts/BuilderSans-800-italic.woff2` | `font-builder-sans-800-italic.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-ExtraBoldItalic.woff2` | 36,632 | `04eee1afb784` | full (`Builder.css`) |
| 15 | `Builder Extended` | 300 | normal | `/fonts/BuilderExtended-300.woff2` | `font-builder-extended-300.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-Light.woff2` | 36,100 | `3e5f92279a40` | full (`Builder.css`) |
| 16 | `Builder Extended` | 300 | italic | `/fonts/BuilderExtended-300-italic.woff2` | `font-builder-extended-300-italic.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-LightItalic.woff2` | 37,672 | `9af5620248cb` | full (`Builder.css`) |
| 17 | `Builder Extended` | 400 | normal | `/fonts/BuilderExtended-400.woff2` | `font-builder-extended-400.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-Regular.woff2` | 36,680 | `bccca9c6ea2f` | full (`Builder.css`) |
| 18 | `Builder Extended` | 400 | italic | `/fonts/BuilderExtended-400-italic.woff2` | `font-builder-extended-400-italic.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-Italic.woff2` | 38,248 | `4a8473ecdb08` | full (`Builder.css`) |
| 19 | `Builder Extended` | 600 | normal | `/fonts/BuilderExtended-600.woff2` | `font-builder-extended-600.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-SemiBold.woff2` | 36,732 | `4ae70a2ee95a` | full (`Builder.css`) |
| 20 | `Builder Extended` | 600 | italic | `/fonts/BuilderExtended-600-italic.woff2` | `font-builder-extended-600-italic.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-SemiBoldItalic.woff2` | 38,316 | `60b0934cefaf` | full (`Builder.css`) |
| 21 | `Builder Extended` | 700 | normal | `/fonts/BuilderExtended-700.woff2` | `font-builder-extended-700.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-Bold.woff2` | 36,944 | `725985871fa7` | full (`Builder.css`) |
| 22 | `Builder Extended` | 700 | italic | `/fonts/BuilderExtended-700-italic.woff2` | `font-builder-extended-700-italic.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-BoldItalic.woff2` | 38,172 | `4b890eab3297` | full (`Builder.css`) |
| 23 | `Builder Extended` | 800 | normal | `/fonts/BuilderExtended-800.woff2` | `font-builder-extended-800.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-ExtraBold.woff2` | 36,216 | `4ab8c4c6b280` | full (`Builder.css`) |
| 24 | `Builder Extended` | 800 | italic | `/fonts/BuilderExtended-800-italic.woff2` | `font-builder-extended-800-italic.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-ExtraBoldItalic.woff2` | 37,864 | `050ed5886cfa` | full (`Builder.css`) |
| 25 | `Builder Mono` | 400 | normal | `/fonts/BuilderMono-400.woff2` | `font-builder-mono-400.woff2` | `https://cdn.foundation.roblox.com/current/fonts/builder-mono/BuilderMono-Regular.woff2` | — | `c224ca96d2eb` | full (manifest #609) |
| 26 | `Comic Neue` | 400 | normal | `/fonts/ComicNeue-400.woff2` | `font-comic-neue-400.woff2` | `https://css.rbxcdn.com/7a41d8172d76c558.woff2` | 23,476 | `d80aa5fa8982` | full (`FoundationCss.css`) |
| 27 | `Comic Neue` | 700 | normal | `/fonts/ComicNeue-700.woff2` | `font-comic-neue-700.woff2` | `https://css.rbxcdn.com/7a22b12771b98d4d.woff2` | 23,000 | `c09507a27e16` | full (`FoundationCss.css`) |
| 28 | `Roboto Condensed` | 400 | normal | `/fonts/RobotoCondensed-400-cyrillic-ext.woff2` | `font-roboto-condensed-400.woff2` | `https://css.rbxcdn.com/3e9e21a7c4e96393.woff2` | 17,032 | `c3cfc330166c` | `U+0460-052F, U+1C80-1C8A, U+20B4, U+2DE0-2DFF, U+A640-A69F, U+FE2E-FE2F` |
| 29 | `Roboto Condensed` | 400 | normal | `/fonts/RobotoCondensed-400-cyrillic.woff2` | `font-roboto-condensed-400-2.woff2` | `https://css.rbxcdn.com/ad8fc9409e6a1a6d.woff2` | 11,804 | `c4afc8bd4b18` | `U+0301, U+0400-045F, U+0490-0491, U+04B0-04B1, U+2116` |
| 30 | `Roboto Condensed` | 400 | normal | `/fonts/RobotoCondensed-400-greek.woff2` | `font-roboto-condensed-400-3.woff2` | `https://css.rbxcdn.com/3f09e25ddb175183.woff2` | 9,560 | `3572237d9e32` | `U+0370-0377, U+037A-037F, U+0384-038A, U+038C, U+038E-03A1, U+03A3-03FF` |
| 31 | `Roboto Condensed` | 400 | normal | `/fonts/RobotoCondensed-400-vietnamese.woff2` | `font-roboto-condensed-400-4.woff2` | `https://css.rbxcdn.com/565d5774337f3413.woff2` | 8,012 | `168207c83e54` | `U+0102-0103, U+0110-0111, U+0128-0129, U+0168-0169, U+01A0-01A1, U+01AF-01B0, U+0300-0301, U+0303-0304, U+0308-0309, U+0323, U+0329, U+1EA0-1EF9, U+20AB` |
| 32 | `Roboto Condensed` | 400 | normal | `/fonts/RobotoCondensed-400-latin-ext.woff2` | `font-roboto-condensed-400-5.woff2` | `https://css.rbxcdn.com/244381ffa53596d1.woff2` | 13,968 | `ca2b9eabacfa` | `U+0100-02BA, U+02BD-02C5, U+02C7-02CC, U+02CE-02D7, U+02DD-02FF, U+0304, U+0308, U+0329, U+1D00-1DBF, U+1E00-1E9F, U+1EF2-1EFF, U+2020, U+20A0-20AB, U+20AD-20C0, U+2113, U+2C60-2C7F, U+A720-A7FF` |
| 33 | `Roboto Condensed` | 400 | normal | `/fonts/RobotoCondensed-400-latin.woff2` | `font-roboto-condensed-400-6.woff2` | `https://css.rbxcdn.com/72760fb21c4adfd6.woff2` | 20,820 | `543c03fff71d` | `U+0000-00FF, U+0131, U+0152-0153, U+02BB-02BC, U+02C6, U+02DA, U+02DC, U+0304, U+0308, U+0329, U+2000-206F, U+20AC, U+2122, U+2191, U+2193, U+2212, U+2215, U+FEFF, U+FFFD` |
| 34 | `text-security-disc` | 400 | normal | `/fonts/TextSecurityDisc-400.woff2` | `font-text-security-disc-400.woff2` | `https://css.rbxcdn.com/5dd0242f1370b7ed.woff2` | 5,348 | `4663ad129604` | full (`ItemPurchase.css`) |
| 35 | `Source Sans Pro` | 400 | normal | `/fonts/SourceSansPro-Regular.ttf` | *(retained legacy TTF)* | — | 269,108 | `c9868de61ff2` | legacy fallback |
| 36 | `Source Sans Pro` | 600 | normal | `/fonts/SourceSansPro-Semibold.ttf` | *(retained legacy TTF)* | — | 268,280 | `3ba5c382a7ee` | legacy fallback |

## Live CDP Verification (`127.0.0.1:9222`, cache disabled + SW bypass)

### Before vs After (`https://roblox.in.net/`)

| Metric | Before | After |
|---|---|---|
| Font files loaded | 3 legacy OTF (`BuilderSans-{Regular,Medium,Bold}.otf`, 77 KB each; weights 100/300/600/800 + italics + Builder Extended all faked via 3 OTFs) | Official WOFF2 (`BuilderSans-{400,500,600,700,800}.woff2`, `BuilderExtended-800.woff2`, ~35 KB each, HTTP `200`, `Content-Type: font/woff2`) |
| `document.fonts.status` | `loaded` | `loaded` |
| `document.fonts.size` | `43` (with 29 duplicate `.otf` entries) | `45` (all 36 canonical local faces, zero duplicate `.otf` entries) |
| `document.fonts.check('16px "Builder Sans"')` | `false` on clean SW-bypass load when duplicates present | **`true`** (on `/`, `/home`, `/charts`, `/login`) |
| Failed font requests | `0` (prior audit saw `000` on missing OTFs) | **`0`** (zero `404`, zero `000`, zero `.otf` requests, zero outbound requests) |

### Rendered Width Parity (`"Roblox Community"`, same Chrome instance)

| Family & Weight / Size | `https://roblox.in.net` | `https://www.roblox.com` | `|diff|` | Pass (`<= 1px`) |
|---|---:|---:|---:|:---:|
| `Builder Sans` 400 @ 16px | `136.328125px` | `136.328125px` | **`0px`** | PASS |
| `Builder Sans` 500 @ 16px | `138.34375px` | `138.34375px` | **`0px`** | PASS |
| `Builder Sans` 600 @ 16px | `140.375px` | `140.375px` | **`0px`** | PASS |
| `Builder Sans` 700 @ 24px | `213.578125px` | `213.578125px` | **`0px`** | PASS |
| `Builder Sans` 800 @ 32px | `293.03125px` | `293.03125px` | **`0px`** | PASS |
| `Builder Extended` 800 @ 24px | `243.78125px` | `243.78125px` | **`0px`** | PASS |
