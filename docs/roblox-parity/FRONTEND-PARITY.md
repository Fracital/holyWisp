# Roblox Web 1:1 Frontend Interaction & Motion Parity

> Source of truth: `docs/roblox-parity/interactions.json` + `docs/roblox-parity/PARITY_MATRIX.md`
> Single runtime source of truth: `tools/roblox-astro/src/lib/interactions/motion.ts` + `tools/roblox-astro/src/styles/parity.css`

## Summary

All ad-hoc motion timings (`0.12s ease`, `0.15s ease`, `0.18s ease`, `0.25s ease`, `0.9s linear`, `1.4s ease-in-out`) in `tools/roblox-astro/src/styles/` have been replaced with the exact Roblox Foundation motion tokens and interaction behaviors captured from live `https://www.roblox.com/`.

## New & Updated Files

- **`tools/roblox-astro/src/lib/interactions/` (NEW)**:
  - `motion.ts`: Canonical Roblox Foundation motion tokens (`--time-50`..`--time-1000`, `--ease-linear`, `--ease-standard-out`, `--ease-standard-in`, `--ease-expressive-out`, `--ease-expressive-in`), z-index scale (`1020..1100`), semantic `MOTION` presets, `prefersReducedMotion()`, `effectiveDuration()`, and `syncMotionCssVars()`.
  - `focus-trap.ts`: Reusable `createFocusTrap()` (`Tab`/`Shift+Tab` cycling, `Escape` close, focus restoration to trigger), reference-counted `lockBodyScroll()` / `unlockBodyScroll()` (`body.modal-open` + `body.rbx-scroll-locked` with scrollbar compensation), and automatic `initModalFocusTraps()` `MutationObserver` for all `.rbx-modal-backdrop` / `[role="dialog"][aria-modal="true"]`.
  - `dropdown.ts`: `initDropdownInteractions()` — `ArrowDown`/`ArrowUp`/`Home`/`End` roving menu focus for `[role="menu"]` and `#rbx-search-dropdown`, `Escape` close with trigger focus return.
  - `tabs.ts`: `initTabInteractions()` (`ArrowLeft`/`ArrowRight`/`Home`/`End` WAI-ARIA tablist navigation) and `initAccordionInteractions()` (`aria-expanded` + `aria-controls` animated disclosure toggle).
  - `scroll.ts`: `initStickyHeaderScroll()` (`data-scrolled="true"` elevation on `.rbx-topnav`), `observeInfiniteScroll()` (`IntersectionObserver`), and `initEagerThumbnails()` (upgrades lazy card thumbnails to `loading="eager"` + `decoding="async"` so visible/grid thumbnails resolve cleanly).
  - `toast.ts`: `showParityToast()` — Roblox `.alert-system-feedback` parity banners (`role="alert"` / `role="status"`, `aria-live`, `400ms ease` slide + `200ms ease-in-out` fade enter, `200ms ease-standard-in` exit, dismiss button, bounded stack).
  - `shortcuts.ts`: `initKeyboardShortcuts()` — `/` focuses `#rbx-global-search` outside editable fields, `Escape` restores sidebar trigger focus.
  - `index.ts`: Barrel export + `initParityInteractions()`.
- **`tools/roblox-astro/src/styles/parity.css` (NEW)**: Declares all 17 canonical Foundation motion tokens, z-index scale, `16px` base typography, `#335fff` Play CTA token, `@keyframes` (`foundation-web-skeleton-shimmer`, `rotation`, `slideDown`, `fpFadeInDown`), toast/accordion/skeleton/spinner/focus-visible rules, and global `@media (prefers-reduced-motion: reduce)`.
- **`tools/roblox-astro/src/styles/{shell,lander,pages}.css`**: Imported `./parity.css` and replaced every ad-hoc transition/animation with Foundation tokens; aligned TopNav links (`16px/500`, `radius: 0`), modal/backdrop z-index separation (`1040` / `1050`), sidebar closed offset (`translate3d(-110%, 0, 0)`), and card hover (`opacity 0.3s linear`, removed vertical `translateY(-1px)` jump).
- **`tools/roblox-astro/src/lib/shell.ts`**: Wired `initParityInteractions()`, delegated `showToast()` to `showParityToast()`, and synced modal close timer to `effectiveDuration(MOTION.modalClose.durationMs)`.

## Before vs After Motion & Interaction Parity Table

| Element / Behavior | Before (Ad-hoc) | Captured Roblox Value | Implemented & Live CDP Verified |
|---|---|---|---|
| **Foundation Motion Tokens** | Hardcoded `0.12s/0.15s/0.18s/0.25s ease` | `--time-50`..`--time-1000`, `--ease-standard-out: cubic-bezier(0.2, 0, 0, 1)`, `--ease-standard-in: cubic-bezier(0.8, 0, 0.4, 1)`, `--ease-linear: cubic-bezier(0, 0, 1, 1)`, `--ease-expressive-out: cubic-bezier(0.25, 1.5, 0.5, 1)` | Exact tokens in `motion.ts` + `parity.css`, verified on `:root` via CDP |
| **Z-Index Layering Scale** | `dropdown: 1040`, `modal: 1080` (shared) | `sidebar: 1020`, `topnav: 1030`, `modal-backdrop: 1040`, `modal: 1050`, `popover/dropdown: 1060`, `tooltip: 1070`, `toast: 1100` | `1020 / 1030 / 1040 / 1050 / 1060 / 1070 / 1100` verified live |
| **Base Body & TopNav Link** | Body `14px`; NavLink `14px`, `radius 8px` | Body `16px`; NavLink `16px/500`, `radius 0px` | `bodyFontSize: 16px`, `navLinkFontSize: 16px`, `navLinkRadius: 0px` |
| **Buttons (`.rbx-btn`)** | `background-color 0.12s ease, border-color 0.12s ease` | `50ms cubic-bezier(0.2, 0, 0, 1)` hover / `200ms cubic-bezier(0.2, 0, 0, 1)` active, border `#d5d7dd` | `background-color/border-color/color 0.05s cubic-bezier(0.2, 0, 0, 1), transform 0.2s cubic-bezier(0.2, 0, 0, 1)` |
| **Play Button (`/games/1818`)** | `--rbx-play: #0066ff`, `120ms ease` | `#335fff`, `height 60px`, `radius 8px` | `--rbx-play: #335fff`, Foundation button motion |
| **Form Inputs (`.rbx-input`)** | `min-height 36px`, `14px`, no transition | `height 38px`, `16px`, smooth focus transition | `min-height: 38px`, `16px`, `border-color/box-shadow 0.2s cubic-bezier(0.2, 0, 0, 1)` |
| **Game / Experience Cards** | `transform 0.12s ease` + `translateY(-1px)` | `opacity 0.3s linear` (no vertical jump) | `opacity 0.3s cubic-bezier(0, 0, 1, 1)` on `.rbx-exp-thumb` / `.rbx-game-thumb`, 0 vertical jump |
| **Tabs (`.rbx-tab`)** | Instant, no transition, no arrow nav | `200ms ease-in-out`, roving `ArrowLeft`/`ArrowRight` | `color/background-color 0.2s ease-in-out` + `initTabInteractions()` |
| **Sidebar Drawer (`<= 991px`)** | `translateX(-100%)`, `180ms ease` | `translate(-110%) -> 0`, `300ms ease-standard-out` open / `100ms ease-standard-in` close | `translate3d(-110%, 0, 0)`, open `0.3s cubic-bezier(0.2, 0, 0, 1)`, close `0.1s cubic-bezier(0.8, 0, 0.4, 1)` |
| **Modals & Focus Trap** | Instant `[hidden]`, no trap/scroll lock | `100ms linear` backdrop, `scale(0.975)->1` `300ms ease-standard-out` / `100ms ease-standard-in`, focus trap + scroll lock + `Escape` | `rbx-dialog-scale-in 0.3s cubic-bezier(0.2, 0, 0, 1)`, `bodyLocked: true`, `focusInsideModal: true`, `Escape` restores focus |
| **Dropdowns & Popovers** | Instant `[hidden]`, no arrow nav | `100ms linear` opacity, `200ms ease-standard-out` transform, `ArrowUp`/`ArrowDown`/`Escape` | Animated `data-open` + `initDropdownInteractions()` roving focus & trigger focus return |
| **Toasts (`.rbx-toast`)** | Static dark box, instant append/remove | `top 0.4s ease` (`slideDown`), `opacity 0.2s ease-in-out`, `role="alert"` | `opacity 0.2s ease-in-out, transform 0.4s ease`, `data-state="entering->open->closing"`, dismiss button |
| **Skeleton / Shimmer** | `rbx-shimmer 1.4s ease-in-out infinite` | `foundation-web-skeleton-shimmer 1.5s linear infinite` (`translate(-150%) skew(-15deg)`) | `foundation-web-skeleton-shimmer 1.5s linear infinite` on `.rbx-skeleton::after` |
| **Loading Spinner** | `loading-spinner-rotation 0.9s linear` | `rotation 1s linear infinite` (`0deg -> 359deg`) | `rotation 1s linear infinite` |
| **Accordions** | None | `300ms-350ms` height/chevron + `aria-expanded` | `grid-template-rows 0.3s ease-standard-out` / `0.2s ease-standard-in` + `180deg` chevron |
| **Keyboard Shortcuts** | Partial `Escape` only | `/` search focus, `Escape` overlay close, `Tab` trap, `Arrow` roving focus | `slashFocusedSearch: true`, full `Escape` + `Tab` + `Arrow` handlers |
| **Reduced Motion** | `#loading-overlay` only | Global reduced-motion handling | Global `@media (prefers-reduced-motion: reduce)` in `parity.css` + `prefersReducedMotion()` in JS |

## Build, Deploy & Live CDP Verification (`https://roblox.in.net`)

- `npm --prefix tools/roblox-astro run build`: **42 pages built in 1.39s, 0 errors**.
- Outbound `*.roblox.com`/`*.rbxcdn.com` leaks in HTML/CSS/JS bundles & live CDP network log: **0**.
- Deployed `tools/roblox-astro/dist/` -> `edge:/var/www/roblox/dist/` via `rsync -az --delete`.
- Live headless Chrome CDP (`1440x900` & `390x844`, fresh tab closed on exit, SW bypassed):
  - All Foundation tokens, z-index layers (`1020/1030/1040/1050/1060/1100`), `16px` typography, `#335fff` Play CTA, button/input/tab/card/sidebar/modal/toast/skeleton/spinner transitions verified exact.
  - Modal focus trap (`focusInsideModal: true`), body scroll lock (`bodyLocked: true` -> `false` on `Escape`), `/` shortcut (`slashFocusedSearch: true`), and `brokenImages: 0`, `.rbx-game-thumb-fallback: 0` verified live.
