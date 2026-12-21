# Roblox Web DOM & Interaction Parity Matrix

> Captured: `2026-12-20T21:25:11.585Z` | Viewport: `1440x900` | Read-only headless Chrome CDP (<= 2 req/s, zero auth, zero POSTs)

## Capture Coverage Summary

- **Routes captured**: 12 (`/`, `/home`, `/catalog`, `/games/1818`, `/login`, `/signup`, `/library`, `/avatar`, `/develop`, `/create`, `/marketplace`, `/search/users`)
- **Key chrome elements captured across routes**: 134
- **DOM elements with active CSS transitions/animations observed**: 308
- **Unique Roblox CSS bundles downloaded locally**: 41 (`docs/roblox-parity/roblox-css/`)
- **Unique Roblox JS bundle URLs cataloged**: 263
- **CSS rules extracted from live Roblox CSS**: 89 transitions, 40 animations, 26 `@keyframes`, 7 `backdrop-filter` rules
- **Parity Matrix Score**: **6 PASS / 20 GAP** (26 checks)

## Route Capture Overview

| Route | HTTP | Final URL | DOM Nodes | Chrome Elements | Motion Nodes | CSS Bundles | JS Bundles |
|---|---:|---|---:|---:|---:|---:|---:|
| `/` | 200 | `https://www.roblox.com/` | 693 | 4 | 18 | 22 | 109 |
| `/home` | 200 | `https://www.roblox.com/Login` | 417 | 13 | 9 | 27 | 122 |
| `/catalog` | 200 | `https://www.roblox.com/catalog` | 1556 | 15 | 120 | 25 | 120 |
| `/games/1818` | 200 | `https://www.roblox.com/games/1818/Crossroads` | 506 | 16 | 12 | 32 | 142 |
| `/login` | 200 | `https://www.roblox.com/login` | 417 | 13 | 9 | 27 | 122 |
| `/signup` | 200 | `https://www.roblox.com/` | 693 | 4 | 18 | 22 | 109 |
| `/library` | 404 | `https://www.roblox.com/library` | 379 | 12 | 9 | 24 | 112 |
| `/avatar` | 404 | `https://www.roblox.com/avatar` | 379 | 12 | 9 | 24 | 112 |
| `/develop` | 200 | `https://www.roblox.com/login?returnUrl=https%3a%2f%2fapi` | 417 | 13 | 9 | 29 | 209 |
| `/create` | 200 | `https://create.roblox.com/landing` | 605 | 8 | 77 | 2 | 64 |
| `/marketplace` | 404 | `https://www.roblox.com/marketplace` | 379 | 12 | 9 | 24 | 112 |
| `/search/users` | 200 | `https://www.roblox.com/search/users` | 391 | 12 | 9 | 24 | 118 |

## Element & Interaction Parity Matrix (Ours vs Real Roblox)

| # | Element / Behavior | Category | Our Current Value | Real Roblox Value | Status | Notes |
|---:|---|---|---|---|---|---|
| 1 | **Top Navigation Bar (height)** | Geometry | 40px | 40px (/home div#header.navbar-fixed-top.rbx-header) | **PASS** | bg=rgb(25, 26, 31), borderBottom=1px solid rgb(32, 34, 39) |
| 2 | **Top Nav z-index** | Layering | 1030 | 1030 | **PASS** | Sticky header layer order vs dropdowns/modals |
| 3 | **Top Nav Link Typography & Geometry** | Geometry | height 32px, font 14px/500, radius 8px | height 32px, font 16px/500, radius 0px | **GAP** | hover={} |
| 4 | **Top Nav Search Box** | Geometry | height 28px, radius 8px, focus ring 0 0 0 2px rgba(51,95,255,0.16) | height 28px, width 356.3px, radius 8px, font 16px | **PASS** | bg=rgba(208, 217, 251, 0.08), border=1px solid rgba(208, 217, 251, 0.12) |
| 5 | **Left Sidebar Width & Slide** | Geometry & Motion | 289px, slide transform 180ms ease (breakpoint <= 991px) | 175px / 289px | **GAP** | Roblox Foundation sidebar uses 200ms-300ms transition with responsive collapse at 1699px/1360px/991px |
| 6 | **Sidebar z-index** | Layering | 1020 | 1020 | **PASS** | Sits directly below top nav |
| 7 | **Footer Geometry & Typography** | Geometry | max-width 1070px, min-height 187px (authed) | 1425x171px, font 16px, bg rgba(0, 0, 0, 0) | **PASS** | route=/, padding=12px |
| 8 | **Body Typography & Surface** | Typography | Builder Sans / Source Sans Pro, 14px, bg #ffffff | "Builder Sans", "Builder Sans", "Helvetica Neue", Helvetica,, 16px, bg rgb(255, 255, 255) | **GAP** | Roblox base body font-size is 16px (not 14px) on modern Foundation pages |
| 9 | **Primary Button (CTA) Geometry & Motion** | Controls & Motion | height 36px (md) / 60px (lg), radius 8px, background-color 120ms ease, border-color 120ms ease | 33x28px, radius 3px 0px 0px 3px, bg rgba(0, 0, 0, 0), dur 0ms ease | **GAP** | CSS rule: opacity .5s ease-in-out (.carousel-controls-container .carousel-controls.btn-primary-md) |
| 10 | **Play Button (/games/1818)** | Controls | height 60px, bg #0066ff, radius 8px, transition 120ms ease | height 60px, bg #335fff / #00b06f, radius 8px | **GAP** | Check /games/1818 play button color & hover transition |
| 11 | **Secondary Button Geometry & Motion** | Controls & Motion | height 36px, border 1px solid rgba(27,37,75,0.16), transition 120ms ease | 240.9x36px, radius 8px, dur 0ms ease | **GAP** | bg=rgba(0, 0, 0, 0), border=1px solid rgb(213, 215, 221) |
| 12 | **Game Card Geometry & Hover** | Cards & Motion | 150x240px (thumb 150x150px, radius 8px), transform 120ms ease (hover: translateY(-1px), thumb brightness(0.95)) | CSS: opacity .3s linear | **GAP** | Our .rbx-exp-card:hover translates -1px; Roblox cards do not jump vertically on hover (subtle image/opacity transition only) |
| 13 | **Catalog Item Card** | Cards | grid minmax(185px, 1fr), gap 16px | 217.2x299.2px, radius 0px, dur 0ms ease | **GAP** | route=/catalog |
| 14 | **Form Inputs & Focus Ring** | Forms & Motion | min-height 36px, radius 8px, no transition on shell .rbx-input (150ms on lander) | height 38px, radius 8px, font 16px, dur 0ms ease | **GAP** | Our shell .rbx-input lacks border-color/box-shadow transition; Roblox animates focus border smoothly |
| 15 | **Modal Open/Close Transition** | Overlays & Motion | none (instant [hidden] toggle, no backdrop/dialog fade or scale) | -o-transform .3s ease-out (backdrop/fade); dialog: -o-transform .3s ease-out | **GAP** | Our modals snap via [hidden] with zero fade/slide transition, no focus trap, and no body scroll lock |
| 16 | **Modal & Backdrop z-index** | Layering | modal/backdrop 1080 | backdrop 1040, modal 1050, popover 1060 | **GAP** | Roblox separates modal-backdrop (1040) and modal (1050) and popover (1060) |
| 17 | **Dropdown / Popover Open/Close** | Overlays & Motion | none (instant [hidden] toggle) | opacity/transform 150ms-200ms ease, z-index 1000-1060 | **GAP** | Our dropdowns snap with [hidden] and lack keyboard ArrowUp/ArrowDown + Escape focus return |
| 18 | **Toast / System Feedback Banner** | Feedback & Motion | none (instant DOM append, border-left 4px, dark #191b1d) | top .4s ease (.alert-system-feedback .alert) | **GAP** | Our .rbx-toast has no enter/exit transition and uses custom dark left-border card instead of Roblox alert-system-feedback banner |
| 19 | **Skeleton / Shimmer Loader** | Loading & Motion | rbx-shimmer 1400ms ease-in-out infinite | 1.5s linear infinite foundation-web-skeleton-shimmer (.\[\&\:\:after\]\:\[animation\:foundation-web-skeleton-shimmer_1\.5s_linear_infinite\]:after) | **GAP** | Captured 26 @keyframes in Roblox CSS bundles |
| 20 | **Loading Spinner Animation** | Loading & Motion | loading-spinner-rotation 900ms linear infinite | 1s linear infinite rotation (.foundation-web-loading-spinner) | **GAP** | Compare spinner keyframe timing and stroke style |
| 21 | **Tab Bar & Active Indicator** | Navigation & Motion | padding 10px 16px, instant 2px bottom bar, no transition | 323.3x40px, font 16px/400, dur 0ms ease | **PASS** | tabBar height=93px |
| 22 | **Accordion / Collapsible Filter** | Disclosure & Motion | no accordion transition / no height collapse animation in shell.css | height/max-height 300ms-350ms ease, aria-expanded toggle | **GAP** | Marketplace/Catalog filter groups animate collapse with aria-expanded + chevron rotation |
| 23 | **Login / Signup Card Backdrop & Geometry** | Auth Chrome | max-width 440px, blur(16px), rgba(25, 27, 29, 0.93), radius 12px | 1425x600px, bg rgba(0, 0, 0, 0), radius 0px, backdrop none | **GAP** | route=/home, signature=div#react-login-web-app.login-container |
| 24 | **Reduced Motion Support** | Accessibility | Only #loading-overlay has @media (prefers-reduced-motion: reduce) | Global/component reduced-motion handling across animations & transitions | **GAP** | Shell shimmer, mosaic drift, sidebar slide, and button transitions ignore prefers-reduced-motion |
| 25 | **Foundation Motion Token System** | Motion Tokens | Ad-hoc 0.12s/0.15s/0.18s/0.25s `ease` hardcoded across shell.css/lander.css | `--time-50` (50ms) .. `--time-1000` (1s) + `--ease-standard-out` (`cubic-bezier(.2,0,0,1)`), `--ease-standard-in` (`cubic-bezier(.8,0,.4,1)`), `--ease-linear` (`cubic-bezier(0,0,1,1)`), `--ease-expressive-out` (`cubic-bezier(.25,1.5,.5,1)`) | **GAP** | Single source of truth for all CSS + JS animations in `tools/roblox-astro/src/lib/interactions/motion.ts` |
| 26 | **Focus Trap & Body Scroll Lock** | Interaction Graph | Not implemented in shell modals/drawers | Active focus trap inside [role="dialog"][aria-modal="true"] + body.modal-open scroll lock + Escape restore focus | **GAP** | Critical parity requirement for modal UX and keyboard accessibility |

## Top 20 Concrete Gaps (Actionable for `@roblox-frontend-parity`)

1. **Top Nav Link Typography & Geometry** (Geometry) — Ours: height 32px, font 14px/500, radius 8px | Roblox: height 32px, font 16px/500, radius 0px — _hover={}_
2. **Left Sidebar Width & Slide** (Geometry & Motion) — Ours: 289px, slide transform 180ms ease (breakpoint <= 991px) | Roblox: 175px / 289px — _Roblox Foundation sidebar uses 200ms-300ms transition with responsive collapse at 1699px/1360px/991px_
3. **Body Typography & Surface** (Typography) — Ours: Builder Sans / Source Sans Pro, 14px, bg #ffffff | Roblox: "Builder Sans", "Builder Sans", "Helvetica Neue", Helvetica,, 16px, bg rgb(255, 255, 255) — _Roblox base body font-size is 16px (not 14px) on modern Foundation pages_
4. **Primary Button (CTA) Geometry & Motion** (Controls & Motion) — Ours: height 36px (md) / 60px (lg), radius 8px, background-color 120ms ease, border-color 120ms ease | Roblox: 33x28px, radius 3px 0px 0px 3px, bg rgba(0, 0, 0, 0), dur 0ms ease — _CSS rule: opacity .5s ease-in-out (.carousel-controls-container .carousel-controls.btn-primary-md)_
5. **Play Button (/games/1818)** (Controls) — Ours: height 60px, bg #0066ff, radius 8px, transition 120ms ease | Roblox: height 60px, bg #335fff / #00b06f, radius 8px — _Check /games/1818 play button color & hover transition_
6. **Secondary Button Geometry & Motion** (Controls & Motion) — Ours: height 36px, border 1px solid rgba(27,37,75,0.16), transition 120ms ease | Roblox: 240.9x36px, radius 8px, dur 0ms ease — _bg=rgba(0, 0, 0, 0), border=1px solid rgb(213, 215, 221)_
7. **Game Card Geometry & Hover** (Cards & Motion) — Ours: 150x240px (thumb 150x150px, radius 8px), transform 120ms ease (hover: translateY(-1px), thumb brightness(0.95)) | Roblox: CSS: opacity .3s linear — _Our .rbx-exp-card:hover translates -1px; Roblox cards do not jump vertically on hover (subtle image/opacity transition only)_
8. **Catalog Item Card** (Cards) — Ours: grid minmax(185px, 1fr), gap 16px | Roblox: 217.2x299.2px, radius 0px, dur 0ms ease — _route=/catalog_
9. **Form Inputs & Focus Ring** (Forms & Motion) — Ours: min-height 36px, radius 8px, no transition on shell .rbx-input (150ms on lander) | Roblox: height 38px, radius 8px, font 16px, dur 0ms ease — _Our shell .rbx-input lacks border-color/box-shadow transition; Roblox animates focus border smoothly_
10. **Modal Open/Close Transition** (Overlays & Motion) — Ours: none (instant [hidden] toggle, no backdrop/dialog fade or scale) | Roblox: -o-transform .3s ease-out (backdrop/fade); dialog: -o-transform .3s ease-out — _Our modals snap via [hidden] with zero fade/slide transition, no focus trap, and no body scroll lock_
11. **Modal & Backdrop z-index** (Layering) — Ours: modal/backdrop 1080 | Roblox: backdrop 1040, modal 1050, popover 1060 — _Roblox separates modal-backdrop (1040) and modal (1050) and popover (1060)_
12. **Dropdown / Popover Open/Close** (Overlays & Motion) — Ours: none (instant [hidden] toggle) | Roblox: opacity/transform 150ms-200ms ease, z-index 1000-1060 — _Our dropdowns snap with [hidden] and lack keyboard ArrowUp/ArrowDown + Escape focus return_
13. **Toast / System Feedback Banner** (Feedback & Motion) — Ours: none (instant DOM append, border-left 4px, dark #191b1d) | Roblox: top .4s ease (.alert-system-feedback .alert) — _Our .rbx-toast has no enter/exit transition and uses custom dark left-border card instead of Roblox alert-system-feedback banner_
14. **Skeleton / Shimmer Loader** (Loading & Motion) — Ours: rbx-shimmer 1400ms ease-in-out infinite | Roblox: 1.5s linear infinite foundation-web-skeleton-shimmer (.\[\&\:\:after\]\:\[animation\:foundation-web-skeleton-shimmer_1\.5s_linear_infinite\]:after) — _Captured 26 @keyframes in Roblox CSS bundles_
15. **Loading Spinner Animation** (Loading & Motion) — Ours: loading-spinner-rotation 900ms linear infinite | Roblox: 1s linear infinite rotation (.foundation-web-loading-spinner) — _Compare spinner keyframe timing and stroke style_
16. **Accordion / Collapsible Filter** (Disclosure & Motion) — Ours: no accordion transition / no height collapse animation in shell.css | Roblox: height/max-height 300ms-350ms ease, aria-expanded toggle — _Marketplace/Catalog filter groups animate collapse with aria-expanded + chevron rotation_
17. **Login / Signup Card Backdrop & Geometry** (Auth Chrome) — Ours: max-width 440px, blur(16px), rgba(25, 27, 29, 0.93), radius 12px | Roblox: 1425x600px, bg rgba(0, 0, 0, 0), radius 0px, backdrop none — _route=/home, signature=div#react-login-web-app.login-container_
18. **Reduced Motion Support** (Accessibility) — Ours: Only #loading-overlay has @media (prefers-reduced-motion: reduce) | Roblox: Global/component reduced-motion handling across animations & transitions — _Shell shimmer, mosaic drift, sidebar slide, and button transitions ignore prefers-reduced-motion_
19. **Foundation Motion Token System** (Motion Tokens) — Ours: Ad-hoc 0.12s/0.15s/0.18s/0.25s `ease` hardcoded across shell.css/lander.css | Roblox: `--time-50` (50ms) .. `--time-1000` (1s) + `--ease-standard-out` (`cubic-bezier(.2,0,0,1)`), `--ease-standard-in` (`cubic-bezier(.8,0,.4,1)`), `--ease-linear` (`cubic-bezier(0,0,1,1)`), `--ease-expressive-out` (`cubic-bezier(.25,1.5,.5,1)`) — _Single source of truth for all CSS + JS animations in `tools/roblox-astro/src/lib/interactions/motion.ts`_
20. **Focus Trap & Body Scroll Lock** (Interaction Graph) — Ours: Not implemented in shell modals/drawers | Roblox: Active focus trap inside [role="dialog"][aria-modal="true"] + body.modal-open scroll lock + Escape restore focus — _Critical parity requirement for modal UX and keyboard accessibility_

## Canonical Roblox Foundation Motion Tokens (Extracted from Live CSS)

| Token | Value | Source Bundle |
|---|---|---|
| `--color-common-backdrop` | `var(--lightningcss-light,var(--light-mode-common-backdrop))var(--lightningcss-dark,var(--dark-mode-common-backdrop))` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--dark-mode-common-backdrop` | `#0a0a0ebf` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--ease-expressive-in` | `cubic-bezier(.25, 0, .5, -1)` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--ease-expressive-out` | `cubic-bezier(.25, 1.5, .5, 1)` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--ease-linear` | `cubic-bezier(0, 0, 1, 1)` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--ease-standard-in` | `cubic-bezier(.8, 0, .4, 1)` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--ease-standard-out` | `cubic-bezier(.2, 0, 0, 1)` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--light-mode-common-backdrop` | `#0a0a0e80` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--time-100` | `.1s` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--time-1000` | `1s` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--time-200` | `.2s` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--time-300` | `.3s` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--time-400` | `.4s` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--time-50` | `50ms` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--time-500` | `.5s` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--time-600` | `.6s` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--time-700` | `.7s` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--time-800` | `.8s` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |
| `--time-900` | `.9s` | `01_assets.create.roblox.com_0e0hsnuij7olb.css` |

## Extracted Roblox `@keyframes` Catalog

| Keyframe Name | Source CSS Bundle | Definition Preview |
|---|---|---|
| `foundation-web-dialog-backdrop-fade-in` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{opacity:0}to{opacity:1}` |
| `foundation-web-dialog-backdrop-fade-out` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{opacity:1}to{opacity:0}` |
| `foundation-web-dialog-content-scale-in` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{transform:scale(.975)}to{transform:scale(1)}` |
| `foundation-web-dialog-content-scale-out` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{transform:scale(1)}to{transform:scale(.975)}` |
| `fui-base-sheet-overlay-fade-in` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{background-color:#0000}to{background-color:var(--color-common-backdrop)}` |
| `fui-base-sheet-overlay-fade-out` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{background-color:var(--color-common-backdrop)}to{background-color:#0000}` |
| `fui-base-sheet-slide-in-from-right` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{transform:translate(110%)}to{transform:translate(0)}` |
| `fui-base-sheet-slide-out-to-right` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{transform:translate(0)}to{transform:translate(110%)}` |
| `fui-base-sheet-slide-in-from-left` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{transform:translate(-110%)}to{transform:translate(0)}` |
| `fui-base-sheet-slide-out-to-left` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{transform:translate(0)}to{transform:translate(-110%)}` |
| `fui-base-sheet-fade-in` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{opacity:0}to{opacity:1}` |
| `fui-base-sheet-fade-out` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{opacity:1}to{opacity:0}` |
| `fui-base-sheet-slide-in-from-bottom` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{transform:translateY(110%)}to{transform:translateY(0)}` |
| `fui-base-sheet-slide-out-to-bottom` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{transform:translateY(0)}to{transform:translateY(110%)}` |
| `progress-bar-slide` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{width:0%;left:0%}28.57%{width:40%;left:0%}71.43%{width:40%;left:60%}to{width:0%;left:100%}` |
| `foundation-web-skeleton-shimmer` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{transform:translate(-150%)skew(-15deg)}to{transform:translate(150%)skew(-15deg)}` |
| `progress-circle-rotate` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{transform:rotate(0)}to{transform:rotate(360deg)}` |
| `foundation-web-autocomplete-chip-in` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{opacity:0;transform:scale(.96)}to{opacity:1;transform:scale(1)}` |
| `rotation` | `02_assets.create.roblox.com_2t__dp8_qoz44.css` | `0%{transform:rotate(0)}to{transform:rotate(359deg)}` |
| `fpFadeInDown` | `05_css.rbxcdn.com_221ade875d1e8b815363ae697e20ceef32c90fffec39186f59d1cdc43f9b25c0-StyleGuide.css` | `0%{opacity:0;transform:translateY(-20px)}to{opacity:1;transform:translate(0,0)}` |
| `placeholderShimmer` | `05_css.rbxcdn.com_221ade875d1e8b815363ae697e20ceef32c90fffec39186f59d1cdc43f9b25c0-StyleGuide.css` | `0%{background-position:-468px 0}to{background-position:468px 0}` |
| `loaderAnimation` | `05_css.rbxcdn.com_221ade875d1e8b815363ae697e20ceef32c90fffec39186f59d1cdc43f9b25c0-StyleGuide.css` | `0%,33%{background:var(--color-extended-gray-500);height:50%}16.5%{background:var(--color-extended-bl` |
| `slideDown` | `05_css.rbxcdn.com_221ade875d1e8b815363ae697e20ceef32c90fffec39186f59d1cdc43f9b25c0-StyleGuide.css` | `0%,to{-webkit-transform:translateY(-48px)}10%,90%{-webkit-transform:translateY(0)}` |
| `trustedFriendsPlaceholderShimmer` | `17_css.rbxcdn.com_9b90eb803bcc00dc4e683e952e39a2b63c9a54fd7c9e5a87e87b07a084588bf8-Navigation.css` | `0%{background-position:-48px 0}to{background-position:48px 0}` |
| `fadein-delay` | `25_css.rbxcdn.com_b8816a1f1f078c6e75795a58566431c5478286fbc19752eee36b9980beeeaa64-GameDetails.css` | `0%{opacity:0}50%{opacity:0}to{opacity:1}` |
| `shimmer` | `34_css.rbxcdn.com_f00d5e819339620efe9ceebe0e20d0c05fc68ff753e0c712480a6fa8e318ab87-SearchLandingPage.css` | `to{-webkit-mask-position:0;mask-position:0}` |

## Upstream CSS Diff (`docs/roblox-parity/roblox-css/` vs `tools/roblox-astro/src/styles/upstream/`)

- Local `tools/roblox-astro/src/styles/upstream/`: **31 files** (4963.4 KiB)
- Live captured `docs/roblox-parity/roblox-css/`: **41 files** (4206.2 KiB)

| Live Captured CSS Bundle | Live Bytes | Exact Upstream Match | Closest Upstream File |
|---|---:|---|---|
| `01_assets.create.roblox.com_0e0hsnuij7olb.css` | 528299 | NONE (new/drifted) | `games.css (delta 14726 B)` |
| `02_assets.create.roblox.com_2t__dp8_qoz44.css` | 35840 | NONE (new/drifted) | `transactions.css (delta 1479 B)` |
| `03_css.rbxcdn.com_0107f7a0a997e2d97fadd40ed6dbb5d9d2fb3362663ee1872bd66423a94e9fb9-GameGuidelines.css` | 1372 | NONE (new/drifted) | `thumbnails.css (delta 220 B)` |
| `04_css.rbxcdn.com_10a7eb664692c3959041396b2fddcf98bc71f468387fe665110cd3eda1a573b0-Challenge.css` | 51637 | NONE (new/drifted) | `group-events.css (delta 5939 B)` |
| `05_css.rbxcdn.com_221ade875d1e8b815363ae697e20ceef32c90fffec39186f59d1cdc43f9b25c0-StyleGuide.css` | 1038433 | NONE (new/drifted) | `styleguide.css (delta 66762 B)` |
| `06_css.rbxcdn.com_30513cf72cd0250d8aa76fb9de723a952c18fa620a8e2ab676ffcd238c4672ac-ReactStyleGuide.css` | 6175 | NONE (new/drifted) | `react-styleguide.css (delta 379 B)` |
| `07_css.rbxcdn.com_46d8b311af5c012a6bc0fa5e72ab6c611a1d5752190f4b23b15490ccb8d666ac-SocialLinksJumbotron.css` | 3813 | NONE (new/drifted) | `home-upsell.css (delta 665 B)` |
| `08_css.rbxcdn.com_4b5dce375cef78073d2192583d1ecd458f10c308fa99847d649d5ec801bebd61.css` | 624 | NONE (new/drifted) | `index.css (delta 377 B)` |
| `09_css.rbxcdn.com_53a34b1d230a0ae478fd021359f98d77bb0e35c63ba3616f13f014411145f3f4-Builder.css` | 27306 | NONE (new/drifted) | `friends.css (delta 945 B)` |
| `10_css.rbxcdn.com_5b1d3527ec7241f7a7cf45ef3c4ce8f4d5b78d4e70a5ac90663a0b67594cd518-GameBadges.css` | 4552 | NONE (new/drifted) | `home-upsell.css (delta 74 B)` |
| `11_css.rbxcdn.com_5ecfbd9e9320d9cc9e7f87ae35c6aa2f79f9fa66f7c839eb4f0b4269a8227677-CookieBannerV3.css` | 2611 | NONE (new/drifted) | `game-community.css (delta 102 B)` |
| `12_css.rbxcdn.com_65a98f51e494ef823bbcdccfd97ba50d15193236fe88f1edccb9ab3383c51b37-AccountSelector.css` | 2472 | NONE (new/drifted) | `game-community.css (delta 241 B)` |
| `13_css.rbxcdn.com_6ad997620d0aa35afec3950c69f8f4c9e8e23dfd4e8c4e9f18b678e690fb5741-AccessManagementUpsellV2.css` | 31551 | NONE (new/drifted) | `notifications.css (delta 18 B)` |
| `14_css.rbxcdn.com_78dfda6ef39d00875e9b381f13a00129317d05c920271ee3fe74c014259be5a5-ReactLogin.css` | 77064 | NONE (new/drifted) | `login.css (delta 3790 B)` |
| `15_css.rbxcdn.com_7dfc7837b5da6850e13413c630b37da7e88aeb610ca2c7d4e8b71b02cbdc6ba6.css` | 31938 | NONE (new/drifted) | `notifications.css (delta 405 B)` |
| `16_css.rbxcdn.com_84be241867deb5a4d2ff7610c87e2cf4de6a3294d9fcce9eec216a3f6c5aee10-GameCommunity.css` | 2311 | NONE (new/drifted) | `game-community.css (delta 402 B)` |
| `17_css.rbxcdn.com_9b90eb803bcc00dc4e683e952e39a2b63c9a54fd7c9e5a87e87b07a084588bf8-Navigation.css` | 224990 | NONE (new/drifted) | `navigation.css (delta 10731 B)` |
| `18_css.rbxcdn.com_a1e67690ea675055cc824a3b7d98902332cece3d52c18b7420c72e53873f641c-EmailVerifyCodeModal.css` | 8791 | NONE (new/drifted) | `footer.css (delta 850 B)` |
| `19_css.rbxcdn.com_a37c48abc410f2ee5ab8d7ff1770ce6071c2c881949db15a0242fac9436640be-IdVerification.css` | 18067 | NONE (new/drifted) | `inventory.css (delta 2298 B)` |
| `20_css.rbxcdn.com_aa309d4c44807c6530546ec4cdb0c7756ace45184161c6323c22ac4fd9b93f8b-ItemPurchaseUpsell.css` | 21586 | NONE (new/drifted) | `recommendations.css (delta 496 B)` |
| `21_css.rbxcdn.com_b15d020dfa331770bde5c2ffeafb7887e622f16d2caf4b1996f6b9a8d8bf97a9-GameLaunch.css` | 26499 | NONE (new/drifted) | `friends.css (delta 1752 B)` |
| `22_css.rbxcdn.com_b2cff71de0c286e8f85b1a26a8b87a8cd7f77422c592849ad5114ac5d929c575.css` | 475 | NONE (new/drifted) | `index.css (delta 526 B)` |
| `23_css.rbxcdn.com_b56d95a5bf07d399d6e9d6320a1a52565e1ea6d163ccaac7022618d03117a3f6-CrossDeviceLoginDisplayCode.css` | 2067 | NONE (new/drifted) | `thumbnails.css (delta 475 B)` |
| `24_css.rbxcdn.com_b6efb3879a1f3cf3dcaf2059b6ec5420fa702572181e9db620581e703a2a574f-SponsoredCatalogItems.css` | 6575 | NONE (new/drifted) | `react-styleguide.css (delta 21 B)` |
| `25_css.rbxcdn.com_b8816a1f1f078c6e75795a58566431c5478286fbc19752eee36b9980beeeaa64-GameDetails.css` | 530878 | NONE (new/drifted) | `games.css (delta 12147 B)` |
| `26_css.rbxcdn.com_c0433565ae749937b265c2e83fbf4942f1f98511ff29e79dd9980bbb169c2c43-Catalog.css` | 243590 | NONE (new/drifted) | `navigation.css (delta 7869 B)` |
| `27_css.rbxcdn.com_c58cfd37b24f79174b068bc5ff6396ae221b522b71bdb348c54a4a4bfc619764-GameSubscriptions.css` | 18458 | NONE (new/drifted) | `inventory.css (delta 1907 B)` |
| `28_css.rbxcdn.com_d1274d102d33d2020cc2f6c0c17dfffd8c210b8e4f32dc6129e71f8aa179830d-Footer.css` | 7277 | NONE (new/drifted) | `sponsored-catalog.css (delta 102 B)` |
| `29_css.rbxcdn.com_d45e200658a1343116bbf4a88c367d093758085e7d001918d641c85b2143468f-AccessManagementUpsell.css` | 784 | NONE (new/drifted) | `index.css (delta 217 B)` |
| `30_css.rbxcdn.com_d761f4d5af2b85d5ca2e8434ae5ad5c938d1798b12318383b526ea970b838bc2-AccountSwitcher.css` | 5833 | NONE (new/drifted) | `react-styleguide.css (delta 721 B)` |
| `31_css.rbxcdn.com_e1fd6307af4f760271d32305a4ceb11e1c38ebe1aee501edcacb46437f9f7099-FoundationCss.css` | 816135 | NONE (new/drifted) | `foundation.css (delta 30866 B)` |
| `32_css.rbxcdn.com_e5749e9518980cf675ebc73fd291f2e7f7fda1725a5fff9375a3c5c0c9c5564a-Thumbnails.css` | 1369 | NONE (new/drifted) | `thumbnails.css (delta 223 B)` |
| `33_css.rbxcdn.com_ed124ce13d150c68e0aba74057f739b81e33976f5c6df0a787d56efe0c239b3a-ItemPurchase.css` | 71074 | NONE (new/drifted) | `trades.css (delta 254 B)` |
| `34_css.rbxcdn.com_f00d5e819339620efe9ceebe0e20d0c05fc68ff753e0c712480a6fa8e318ab87-SearchLandingPage.css` | 254463 | NONE (new/drifted) | `catalog.css (delta 3431 B)` |
| `35_css.rbxcdn.com_f401268ebc090113a61a0cd2b4ceb4d248a780da241aec24bdce0e0a3f5c7e0a-UserAgreementsChecker.css` | 85 | NONE (new/drifted) | `index.css (delta 916 B)` |
| `36_css.rbxcdn.com_f65d543e87a4b33170689d61d10a9f44bc2f7d9f3059e0a150eb882d9ef340d1-VerificationUpsell.css` | 25403 | NONE (new/drifted) | `builder-fonts.css (delta 976 B)` |
| `37_css.rbxcdn.com_f7ca6ff4e86eae85e20b8de6b1b044d5a7b4c6517cc48acaa34d07c661f03a48-ServerList.css` | 95916 | NONE (new/drifted) | `group-shouts.css (delta 46 B)` |
| `38_css.rbxcdn.com_fe02ab7b944022f96296adc71b0be268a435348feed7cdeba354710d844e7f56-GameStore.css` | 8520 | NONE (new/drifted) | `footer.css (delta 579 B)` |
| `39_static.rbxcdn.com_fetch.css` | 12556 | NONE (new/drifted) | `loading-overlay.css (delta 1365 B)` |
| `40_static.rbxcdn.com_fetch.css` | 54871 | NONE (new/drifted) | `group-events.css (delta 2705 B)` |
| `41_static.rbxcdn.com_fetch.css` | 4846 | NONE (new/drifted) | `game-badges.css (delta 230 B)` |

