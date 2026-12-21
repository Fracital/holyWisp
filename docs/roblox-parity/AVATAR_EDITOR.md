# Roblox Avatar Editor (`/my/avatar`) Parity Spec

Exact dimensions, CSS tokens, palette values, scale rules, renderer design, and security invariants for `/my/avatar`.

## Files

- `tools/roblox-astro/src/pages/my/avatar.astro` — Page markup & safe DOM controller
- `tools/roblox-astro/src/lib/avatar_renderer.ts` — High-DPI articulated R6/R15 renderer, LRU thumbnail cache, strict sanitization
- `tools/roblox-astro/src/styles/avatar-editor.css` — Layout, controls, BrickColor palette, responsive rules

## Layout & Geometry

| Component | Desktop Dimension / Rule | Token / Notes |
|---|---|---|
| Page max width | `1120px` | Centered inside `#container-main` |
| Two-column grid | `340px minmax(0, 1fr)`, gap `24px` | Collapses to `1fr` below `900px` |
| Left sticky column | `width: 340px`, `position: sticky`, `top: calc(var(--rbx-topnav-h, 40px) + 16px)` | Stays visible while browsing catalog |
| Avatar preview stage | `340px × 380px`, `border-radius: 8px` | Subtle studio radial gradient backdrop, light & dark themes |
| `R6` / `R15` pill toggle | Bottom-left (`left: 12px; bottom: 12px`), `height: 28px`, pill radius `9999px` | Active state uses `--color-content-emphasis` |
| `2D` / `3D` + reset controls | Bottom-right (`right: 12px; bottom: 12px`), `height: 28px`, `border-radius: 8px` | Supports instant mode swap & camera reset |
| Save button | `height: 36px`, `border-radius: 8px`, `#335fff` | `--color-system-emphasis` |
| Category tab bar | `height: 40px`, `16px / 500`, active `700` + `2px` underline | `Recent`, `Clothing`, `Accessories`, `Body`, `Animations`, `Outfits` |
| Sub-tab pills | `height: 30px`, `border-radius: 9999px`, `13px / 600` | Nested subcategories per Roblox taxonomy |
| Skin Tone swatch grid | `repeat(8, minmax(0, 1fr))`, gap `8px`, `aspect-ratio: 1 / 1` | Collapses to 4 columns below `900px` |
| Catalog / Outfit cards | `repeat(auto-fill, minmax(144px, 1fr))`, gap `12px`, `1:1` thumb | Matches Roblox 150px grid density |

## CSS Tokens Used (from `tokens.css` & `docs/roblox-parity/roblox-css/`)

- Surfaces: `--color-surface-0`, `--color-surface-100`
- Text: `--color-content-emphasis`, `--color-content-default`, `--color-content-muted`
- Borders / states: `--color-stroke-default`, `--color-stroke-emphasis`, `--color-state-hover`
- Brand / semantic: `--color-system-emphasis` (`#335fff`), `--rbx-accent-hover` (`#254de0`), `--rbx-danger` (`#e2231a`)
- Radii: `--radius-medium` (`8px`), `--radius-circle` (`9999px`)
- Typography: `--rbx-font-display`, `--rbx-font-mono`
- Dark mode: Full `:root[data-theme='dark']` overrides for stage backdrop, floating pills, and surfaces.

## Scale Bounds (Matches `/roblox/avatar/rules`)

| Scale | Min | Max | Step | Default |
|---|---:|---:|---:|---:|
| `height` | `0.90` | `1.05` | `0.01` | `1.00` |
| `width` | `0.70` | `1.00` | `0.01` | `1.00` |
| `head` | `0.95` | `1.00` | `0.01` | `1.00` |
| `proportion` | `0.00` | `1.00` | `0.01` | `0.00` |
| `bodyType` | `0.00` | `1.00` | `0.01` | `0.00` |
| `depth` | `0.70` | `1.00` | `0.01` | `1.00` |

## Renderer & Performance (`avatar_renderer.ts`)

- High-DPI (`devicePixelRatio` capped at `2`) Canvas 2D software-3D articulated renderer for both **R6** (6-part) and **R15** (15-part) rigs.
- Painter-sorted projected faces with directional key + hemisphere ambient + cool rim lighting and radial studio ground shadow.
- Smooth damped turntable drag-to-rotate and scroll zoom; **cancels `requestAnimationFrame` immediately when idle for 0% background CPU**.
- `renderAvatarThumbnail(config, size)` uses an in-memory **LRU cache** (`96` entries max) returning PNG data URLs for instant outfit card rendering.
- Automatic theme tracking via `MutationObserver` on `data-theme`.

## Security / Exploit-Proof Guarantees

- **Zero `innerHTML`** with user or API data: all dynamic UI built via `document.createElement` + `textContent`.
- **Hex color validation**: `sanitizeHexColor()` enforces strict `#RRGGBB` format (with BrickColor ID lookup fallback) and rejects arbitrary CSS strings.
- **Scale clamping**: `sanitizeScale()` rejects `NaN`/`Infinity`, clamps to `avatar-rules` `[min, max]`, and snaps to `increment`.
- **Asset IDs**: `sanitizeAssetId()` accepts positive safe integers only.
- **Outfit names**: `sanitizeOutfitName()` strips control chars, trims, and caps at `40` characters.
- **Image URLs**: `safeImageUrl()` allows relative `/` paths or `http(s):` URLs only.
- **Guest safety**: When unauthenticated/guest, Save Avatar and Create Outfit prompt sign-in/claim instead of sending failing mutations; unowned try-on items are automatically filtered on save to respect backend ownership enforcement.

## API Compatibility

- Rules: `GET /roblox/avatar/rules` (fallback: `GET /v1/avatar/avatar-rules`, then `AVATAR_RULES_DEFAULT`)
- Avatar state: `GET /roblox/avatar/me` (fallbacks: `/roblox/account/avatar`, `/v1/avatar`)
- Save avatar: `PUT /roblox/avatar/me` (sends both BrickColor IDs and `#RRGGBB` hex values)
- Outfits: `GET /roblox/avatar/outfits`, `POST /roblox/avatar/outfits`, `POST /roblox/avatar/outfits/:id/wear`, `DELETE /roblox/avatar/outfits/:id`
- Inventory / Catalog: `GET /roblox/market/ownership/me`, `GET /roblox/market/listings` (with local try-on preview items when empty)
