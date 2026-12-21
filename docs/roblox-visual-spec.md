# Live Roblox Web Visual & Design System Specification

Build-ready design system extracted from live `https://www.roblox.com` (`1920x1080`, `dpr: 1`):
- **CDP capture** (`tools/roblox-cdp-capture/out/*/probe.json`, `page.html`, `network.json`): 10 routes, 684–687 `:root` CSS custom properties, 28–44 stylesheets, 28–35 `document.fonts` entries.
- **Authenticated live browser spec** (`browser_sandbox/outputs/step_{4..47}.json`): 11 authenticated routes including `/home`, `/charts`, `/catalog`, `/my/avatar`, `/users/friends`, `/communities`, `/transactions`, `/users/inventory`, `/trades`, `/games/2753915549/Blox-Fruits`.
- **Upstream Roblox CSS**: `FoundationCss.css`, `Builder.css`, `StyleGuide.css`, `Navigation.css`, `Footer.css`, `GameCarousel.css`, `GameDetails.css`, `Catalog.css`, `ReactChat.css`, `Transactions.css`.
- **Play/Loading SPA CSS & local assets**: `/home/dev/src/roblox/fresh dump/spa/038e4bd621bee962e64ed84fac16608407267adc/_next/static/css/013764c92c3496c2.css`, `assets/favicon.svg`, `assets/loading/*`.

---

## 1. Color Tokens

### 1.1 Background & Surface

| Token / Role | Light Mode | Dark Mode | Notes |
|---|---|---|---|
| `--color-surface-0` (Page / primary surface) | `#FFFFFF` (`#fff`) | `#121215` | Top-level canvas, left sidebar (`bg-surface-0`) |
| `--color-surface-100` (Secondary surface / page bg) | `#F7F7F8` (`#f7f7f8`) | `#191A1F` | Main content backdrop, chat drawer (`bg-surface-100`) |
| `--color-surface-200` (Elevated card / modal) | `#FFFFFF` (`#fff`) | `#202227` | Cards, popovers, dropdowns |
| `--color-surface-300` (Inset / subtle card) | `#F7F7F8` (`#f7f7f8`) | `#272930` | Input wells, nested panels |
| `--color-common-navigation-bar` | `#FFFFFF` (`#fff`) | `#121215` | Fixed `40px` top nav bar |
| `--color-navigation-background` | `#CDECFF` | — | Promo/banner nav tint |
| Pill / hover / input fill (verified live) | `#F2F4F5` | `#272930` | Search input, pill buttons, hover chip |
| `--color-shift-100` | `rgba(27,37,75,.04)` | `rgba(208,217,251,.04)` | Subtle zebra / heavy divider |
| `--color-shift-200` / `--color-state-hover` | `rgba(27,37,75,.08)` | `rgba(208,217,251,.08)` | Hover state overlay |
| `--color-shift-300` / `--color-state-press` | `rgba(27,37,75,.12)` | `rgba(208,217,251,.12)` | Active/press state overlay, standard action bg |
| `--color-shift-400` | `rgba(27,37,75,.16)` | `rgba(208,217,251,.16)` | Strong interactive shift |
| `--color-state-idle` / `--color-none` | `transparent` | `rgba(255,255,255,0)` | Idle button background |
| Loading overlay backdrop (`#loading-overlay`) | `#272930` | `#272930` | Play shell full-screen dark canvas |
| Loading error panel (`.loading-error-panel`) | `#393B3D` | `#393B3D` | Play shell error modal surface |
| Loading error leave button (`#loading-error-leave`) | `#FFFFFF` (hover `#F2F2F2`) | `#FFFFFF` | High-contrast white CTA on `#393B3D` |
| Play canvas (`canvas.emscripten`) | `#000000` (`black`) | `#000000` | WebGL viewport background |

### 1.2 Border & Stroke

| Token / Role | Light Mode | Dark Mode | Notes |
|---|---|---|---|
| Legacy shell border (verified live) | `#E3E5E8` | `#393B3D` | Nav bottom border, card borders |
| `--color-stroke-muted` | `rgba(27,37,75,.08)` | `rgba(208,217,251,.08)` | Chat drawer border, subtle dividers |
| `--color-stroke-default` | `rgba(27,37,75,.12)` | `rgba(208,217,251,.12)` | Left sidebar `1px` vertical separator, standard borders |
| `--color-stroke-emphasis` | `rgba(27,37,75,.16)` | `rgba(208,217,251,.16)` | Emphasized borders |
| `--color-stroke-contrast-alpha` | `rgba(27,37,75,.5)` | `rgba(208,217,251,.4)` | Combobox / input outlines |
| `--color-action-subtle-border` | `#494D5A` | `#D5D7DD` | Secondary outlined button border |
| `--color-common-heavy-divider` | `rgba(27,37,75,.04)` | `rgba(208,217,251,.04)` | Section dividers |
| Security hover / selected border | `#E6E7EA` / `#121215` | `#494D5A` / `#F7F7F8` | Challenge/security tiles |
| Legacy Bootstrap tabs / modal borders | `#DDDDDD` / `#E5E5E5` / `rgba(0,0,0,.2)` | — | `.nav-tabs`, `.modal-header`, `.modal-content` |
| Loading error divider (`.loading-error-divider`) | `#BDBEBE` | `#BDBEBE` | `1px` horizontal rule |

### 1.3 Text & Content

| Token / Role | Light Mode | Dark Mode | Notes |
|---|---|---|---|
| `--color-content-emphasis` | `#202227` | `#F7F7F8` | Primary headings, titles, active nav labels |
| Verified live primary text (StyleGuide) | `#191B1D` | `#FFFFFF` | Legacy `.text-emphasis` / body text |
| `--color-content-default` | `#494D5A` | `#BCBEC8` | Body copy, `@handle`, inactive tabs |
| `--color-content-muted` | `#6A6F81` | `#9195A6` | Captions, metadata, timestamps |
| Verified live muted text (StyleGuide) | `#606162` | `#BDBEBE` | Legacy `.text-secondary` / vote counts |
| `--color-content-link` | `#1446FF` | `#6B8CFF` | Inline hyperlinks |
| `--color-action-emphasis-foreground` | `#F7F7F8` | `#F7F7F8` | Text on `#335FFF` CTA |
| `--color-action-soft-emphasis-foreground` | `#00145C` | `#F7F7F8` | Text on soft-emphasis pill |
| `--color-account-security-button-link` | `#121215` | `#F7F7F8` | Security prompt links |
| Loading title (`#loading-experience-title`) | `#F7F7F8` | `#F7F7F8` | Play overlay experience title |
| Loading creator (`.loading-creator-line`) | `#D5D7DD` | `#D5D7DD` | Play overlay creator attribution |
| Loading status / error copy | `#BDBEBE` | `#BDBEBE` | `#status`, `.loading-error-copy` |
| Loading error leave text | `#232527` | `#232527` | `#loading-error-leave` |

### 1.4 Accent, Primary & Brand

| Token / Role | Light Mode | Dark Mode | Notes |
|---|---|---|---|
| `--color-system-emphasis` / `--color-action-emphasis-background` | `#335FFF` | `#335FFF` | Primary brand accent, focus ring, selection, Roblox app icon (`favicon.svg`) |
| Verified live Play CTA (blue variant) | `#0066FF` | `#0066FF` | Primary Play button CTA |
| `--color-action-soft-emphasis-background` | `color-mix(in srgb, #335FFF 30%, transparent)` | `color-mix(in srgb, #335FFF 40%, transparent)` | Tinted accent pill |
| `--color-action-sub-emphasis-background` | `#202227` | `#F7F7F8` | High-contrast secondary CTA |
| Legacy Roblox blue (loading tab-lock / focus) | `#00A2FF` | `#00A2FF` | `#loading-overlay.tab-lock-contended #status`, focus outline |

### 1.5 Success, Danger & Warning

| Token / Role | Light Mode | Dark Mode | Notes |
|---|---|---|---|
| `--color-system-success` | `#39C582` | `#39C582` | Online/verified status, `.btn-growth-*` hover |
| `--btn-growth` (`--color-extended-green-800`) | `#01854B` | `#01854B` | Legacy `.btn-growth-lg` / `.btn-primary-lg` green Play/Buy CTA (hover `#39C582`) |
| `--color-system-alert` | `#DF281F` | `#DF281F` | System alert / error banner |
| `--color-action-alert-foreground` | `#D91C15` | `#F04433` | Destructive action text |
| `--color-action-alert-background` | `rgba(27,37,75,.12)` | `rgba(208,217,251,.12)` | Destructive action button fill |
| Verified live danger (StyleGuide) | `#E2231A` | `#E2231A` | Legacy error / danger badge |
| `--color-system-warning` | `#F2BA2A` | `#F2BA2A` | Warning banner / caution indicator |

### 1.6 Overlay, Shadow & Skeleton / Shimmer

| Token / Role | Light Mode | Dark Mode | Notes |
|---|---|---|---|
| `--color-common-backdrop` / `--color-common-scrim` | `rgba(10,10,14,.5)` | `rgba(10,10,14,.5)` | Modal backdrop / scrim |
| `--color-common-shadow` | `rgba(0,0,0,.5)` | `rgba(0,0,0,.5)` | Heavy drop shadow base |
| `--alpha-color-shadow-subtle` | `rgba(0,0,0,.08)` | `rgba(4,4,8,.25)` | `shadow-transient-low` (chat drawer, popovers) |
| `--color-over-media-0` / `-200` | `color-mix(in srgb, #FFF 92%, transparent)` | `color-mix(in srgb, #202227 92%, transparent)` | Frosted controls over thumbnails |
| `--color-over-media-100` / `-300` | `color-mix(in srgb, #F7F7F8 92%, transparent)` | `color-mix(in srgb, #272930 92%, transparent)` | Frosted secondary pills over media |
| `--color-common-shimmer` | `rgba(27,37,75,.12)` | `rgba(208,217,251,.12)` | `.thumbnail-2d-container` skeleton base |
| Loading card glass (`.loading-info-card`) | `rgb(32 34 39 / 80%)` | `rgb(32 34 39 / 80%)` | Play loading overlay card |
| Loading gradient (`.loading-dark-gradient`) | `linear-gradient(180deg, rgb(0 0 0 / 0) 0, rgb(0 0 0 / 0) 50%, rgb(0 0 0 / 50%))` | same (`rgb(0 0 0 / 70%)` on error) | Background vignette |
| Loading icon shimmer (`#loading-icon-shell:after`) | `#656668` base + `linear-gradient(115deg, rgb(255 255 255 / 0) 35%, rgb(255 255 255 / 42%) 50%, rgb(255 255 255 / 0) 65%)` | same | `2s linear infinite` sweep |
| Tab-lock shadow | `0 8px 24px rgb(0 94 148 / 28%)` | same | `#loading-overlay.tab-lock-contended #status` |

---

## 2. Typography

Primary web font stack (`--config-text-font`): `"Builder Sans", -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, "Helvetica Neue", sans-serif`.
Extended display stack: `"Builder Extended", "Builder Sans", sans-serif`.
Play error dialog stack (`013764c92c3496c2.css`): `"Source Sans Pro", sans-serif`.
Base unit: `--config-text-interval: 4px`.

| Role | Foundation Token / Selector | `font-family` | `font-size` | `line-height` | `font-weight` | `letter-spacing` | `text-transform` | `text-overflow` |
|---|---|---|---|---|---|---|---|---|
| Display Large | `--typography-display-large-font` | `Builder Sans` | `80px` | `96px` (`1.2`) | `700` | `-0.01em` | `none` | `clip` |
| Display Medium | `--typography-display-medium-font` | `Builder Sans` | `56px` | `68px` (`1.214`) | `700` | `-0.01em` | `none` | `clip` |
| Display Small | `--typography-display-small-font` | `Builder Sans` | `40px` | `48px` (`1.2`) | `700` | `-0.01em` | `none` | `clip` |
| Heading `h1` | `--typography-heading-large-font` | `Builder Sans` | `28px` | `34px` (`1.214`) | `700` | `-0.01em` | `none` | `ellipsis` |
| Heading `h2` | `--typography-heading-medium-font` | `Builder Sans` | `24px` | `32px` (`1.333`) | `700` | `-0.01em` | `none` | `ellipsis` |
| Heading `h3` | `--typography-heading-small-font` | `Builder Sans` | `20px` | `24px` (`1.2`) | `700` | `-0.01em` | `none` | `ellipsis` |
| Title Large (card / section) | `--typography-title-large-font` | `Builder Sans` | `16px` | `22px` (`1.375`) | `700` | `0em` | `none` | `ellipsis` (2-line clamp on game cards) |
| Title Medium (tile / chat header / user) | `--typography-title-medium-font` | `Builder Sans` | `14px` | `20px` (`1.429`) | `700` | `0em` | `none` | `ellipsis` (`white-space: nowrap`) |
| Title Small | `--typography-title-small-font` | `Builder Sans` | `12px` | `18px` (`1.5`) | `700` | `0em` | `none` | `ellipsis` |
| Subtitle / FAQ Question | `--faq-question-heading-font` / `--typography-body-large-font` | `Builder Sans` | `16px` | `22px` (`1.375`) | `400` | `0em` | `none` | `clip` |
| Body Large | `--typography-body-large-font` | `Builder Sans` | `16px` | `22px` (`1.375`) | `400` | `0em` | `none` | `clip` |
| Body Medium (default body / `@handle`) | `--typography-body-medium-font` | `Builder Sans` | `14px` | `20px` (`1.429`) | `400` | `0em` | `none` | `ellipsis` on single-line rows |
| Body Small | `--typography-body-small-font` | `Builder Sans` | `12px` | `18px` (`1.5`) | `400` | `0em` | `none` | `clip` |
| Caption Large (meta / vote % / playing) | `--typography-caption-large-font` | `Builder Sans` | `14px` | `20px` (`1.429`) | `600` | `0em` | `none` | `ellipsis` |
| Caption Medium (card meta / Robux price) | `--typography-caption-medium-font` | `Builder Sans` | `12px` | `18px` (`1.5`) | `600` | `0em` | `none` | `ellipsis` |
| Caption Small / Badge | `--typography-caption-small-font` | `Builder Sans` | `10px` | `14px` (`1.4`) | `600` | `0em` | `none` | `ellipsis` |
| Label Large / Primary Button | `--typography-label-large-font` | `Builder Sans` | `16px` | `16px` (`1.0`) | `600` | `0em` | `none` | `ellipsis` |
| Label Medium / Nav Link / Tab | `--typography-label-medium-font` | `Builder Sans` | `14px` | `14px` (`1.0`) | `600` | `0em` | `none` | `ellipsis` |
| Label Small / Chip / Pill Button | `--typography-label-small-font` | `Builder Sans` | `12px` | `12px` (`1.0`) | `600` | `0em` | `none` | `ellipsis` |
| Input & Placeholder | `.foundation-web-input` (`--typography-body-medium-font`) | `Builder Sans` | `14px` | `20px` (`1.429`) | `400` | `0em` | `none` | `ellipsis` (placeholder uses `--color-content-muted`) |
| Loading Experience Title | `#loading-experience-title` | `Builder Sans` | `28.5714px` (`15.873px` coarse) | `36px` (`20px` coarse) | `700` | `0em` | `none` | `ellipsis` (`overflow-wrap: anywhere`) |
| Loading Creator Line | `.loading-creator-line` | `Builder Sans` | `15.873px` | `20px` | `400` | `0em` | `none` | `clip` |
| Loading Status | `#status` | `Builder Sans` | `9.5238px` | `12px` | `500` | `0em` | `none` | `clip` |
| Loading Error Title / Body / CTA | `#loading-error-*` | `Source Sans Pro` | `19.8886px` / `15.9109px` | `28px` / `20px` / `36px` | `600` / `400` | `0em` | `none` | `clip` |

---

## 3. Spacing, Layout & Component Dimensions

### 3.1 Foundation Scale Tokens (4px Base Grid)

| Category | Tokens & Exact Values |
|---|---|
| Gap (`--gap-*`) | `none: 0px`, `xxsmall: 2px`, `xsmall: 4px`, `small: 8px`, `medium: 12px`, `large: 16px`, `xlarge: 20px`, `xxlarge: 24px` |
| Padding (`--padding-*`) | `none: 0px`, `xxsmall: 2px`, `xsmall: 4px`, `small: 8px`, `medium: 12px`, `large: 16px`, `xlarge: 20px`, `xxlarge: 24px` |
| Margin (`--margin-*`) | `none: 0px`, `small: 20px`, `medium: 24px`, `large: 48px` |
| Radius (`--radius-*`) | `none: 0px`, `xsmall: 2px`, `small: 4px`, `medium: 8px`, `large: 16px`, `circle: 9999px` |
| Stroke (`--stroke-*`) | `none: 0px`, `thin: 0.5px`, `standard: 1px`, `thick: 1.5px`, `thicker: 3px` |
| Icon Size (`--icon-size-*`) | `xsmall: 12px`, `small: 16px`, `medium: 20px`, `large: 24px`, `xlarge: 28px`, `xxlarge: 32px` |
| Input / Control Height (`--input-size-*`) | `xsmall: 24px`, `small: 32px`, `medium: 40px`, `large: 48px` |
| Toggle Size (`--toggle-size-*`) | `xsmall: 16px`, `small: 20px`, `medium: 24px`, `large: 28px` |
| Size Ramp (`--size-*`) | `50: 2px`, `100: 4px`, `150: 6px`, `200: 8px`, `250: 10px`, `300: 12px`, `350: 14px`, `400: 16px`, `450: 18px`, `500: 20px`, `550: 22px`, `600: 24px`, `700: 28px`, `800: 32px`, `850: 34px`, `900: 36px`, `1000: 40px`, `1200: 48px`, `1800: 72px`, ..., `3000: 120px` |

### 3.2 Shell Chrome & Page Geometry (`1920x1080` Desktop)

| Component | Exact Measured Values |
|---|---|
| Top Header (`div#header.navbar-fixed-top.rbx-header`) | `position: fixed; top: 0; left: 0; right: 0; height: 40px; z-index: 1030` |
| Left Sidebar (`.left-nav`, authenticated) | `position: fixed; top: 40px; left: 0; width: 289px` (`288px` inner + `1px` `stroke-default` right divider), `height: calc(100vh - 40px); z-index: 1001`; inner padding `16px` horizontal / `12px` vertical, `gap: 16px`; profile headshot `48px` circle (`size-1800` in some builds `72px` avatar container), nav icon box `40px` (`size-1000`), icon `24px` (`size-600`). Not rendered when logged out (`0px`). |
| Main Content (`main#container-main`) | Authenticated at `1920x1080`: `x: 289px, y: 40px, width: 976px` (`--games-feed-width: 1877px` on full-bleed feeds). |
| Footer (`footer#footer-container` / `.footer`) | `max-width: 1070px; margin: 0 auto; border-top: 1px solid var(--color-extended-gray-500); padding-top: 24px`. Measured height: `187px` (authenticated, `width: 976px`), `152px` (logged-out). |
| Floating Chat Drawer (`.react-chat-root`) | `position: fixed; right: 20px (--margin-small); bottom: 0; z-index: 1020`. Collapsed `<section>`: `width: 286px; height: 48px`, `border-top-left-radius: 16px; border-top-right-radius: 16px` (`--radius-large`), `border: 1px solid var(--color-stroke-muted)`, `box-shadow: 0 2px 8px var(--alpha-color-shadow-subtle)`. Compose button: `32px x 32px` circle (`size-800`), icon `20px` (`size-500`). |

### 3.3 Route-Specific Cards, Thumbnails & Controls

| Component | Exact Dimensions & Styling |
|---|---|
| Home Wide Game Tile (`.game-card-link` in Recommended / Continue) | Card `301.31px x 223.48px`; `16:9` thumbnail `301.31px x 169.48px` (`384x216` asset), `border-radius: 8px` (`--radius-medium`), metadata `padding-top: 8px`. |
| Home Square Game Tile (`.thumbnail-2d-container`) | Thumbnail `150px x 150px` (`1:1`), `border-radius: 8px`. |
| Home Friend Carousel Tile (`.friends-carousel-tile`) | Width `90px`, circular avatar `90px x 90px` (or `72px`), label height `18px`, gap `4px`. |
| Charts Game Tile (`/charts`) | Card `150px x 240px`; `1:1` icon thumbnail `150px x 150px`, `border-radius: 8px`, grid gap `12px`–`16px`. |
| Catalog Item Card (`/catalog`) | Card `221.5px x 303.5px`; `1:1` thumbnail `221.5px x 221.5px` (`border-radius: 8px`), info block `82px` height. |
| Avatar Editor (`/my/avatar`) | Left 2D/3D viewport column `277px x 352px` (`x: 305, y: 110`); right wardrobe grid fills remaining width. |
| Friends Card (`/users/friends`) | Card `323.3px x 132px`, `border-radius: 8px`, `padding: 12px`, 3-column grid inside `976px`. |
| Inventory Item Card (`/users/inventory#!/accessories`) | Card `126px x 230px`; `1:1` thumbnail `126px x 126px`. |
| Transactions Table (`/transactions`) | Table box `976px x 414.66px` (`y: 266.8px`), row height `44px`–`48px`, `border-bottom: 1px solid var(--color-stroke-default)`. |
| Experience Detail Hero (`/games/<placeId>`) | Media carousel `640px x 360px` (`16:9`, `x: 292, y: 64`); Play CTA button `300px x 60px` (`x: 950, y: 330`, `border-radius: 8px`). |
| Vote Bar (`.game-card-vote .vote-bar`) | Height `16px` (legacy `20px`), `.vote-background` width `100%`, fill `.vote-percentage`; inline tile label `.vote-percentage-label` `padding: 0 12px 0 3px`. |
| Buttons (`.btn-growth-*`, `.btn-primary-*`, `.btn-secondary-*`) | Large (`-lg`): height `48px`–`60px` (Play `60px`), `border-radius: 8px`, `padding: 12px 16px` (`9px` on `<=767px`); Medium (`-md`): height `40px`, `padding: 9px 12px`, `border-radius: 8px`; Small (`-sm`): height `32px`, `padding: 6px 10px`, `border-radius: 8px`; XS (`-xs`): height `24px`, `padding: 4px 8px`. |
| Inputs & Comboboxes (`.foundation-web-input`) | Heights `24px` (`xsmall`), `32px` (`small`), `40px` (`medium`, default `height-1000`), `48px` (`large`); `padding: 0 12px` (`padding-x-medium`); `border-radius: 8px` (`radius-medium`); `border: 1px solid var(--color-stroke-contrast-alpha)`. |
| Horizontal Tabs (`.rbx-tabs-horizontal .rbx-tab`) | Tab height `40px`–`44px`; active indicator `box-shadow: 0 -4px 0 0 var(--color-extended-blue-500) inset`; `border-bottom: 1px solid #ddd`. |
| Modal Panel (`.modal-dialog` / `.modal-content`) | Desktop `width: 600px; margin: 30px auto` (mobile `width: auto; margin: 10px`); `border-radius: 6px` (Foundation dialogs `16px`); `border: 1px solid rgba(0,0,0,.2)`; header/body/footer `padding: 15px`; Play error modal `width: clamp(320px, calc(100vw - 40px), 400px); min-height: 250px; max-height: calc(100vh - 100px)`. |
| Toast / System Feedback (`.alert-system-feedback`) | `width: 100%; position: relative; min-height: 36px; padding: 8px 16px; border-radius: 4px`. |

### 3.4 Responsive Breakpoints (`navigation.css` & `styleguide.css`)

| Breakpoint | Rule | Layout Effect |
|---|---|---|
| `<= 600px` / `>= 601px` | `@media (max-width: 600px)` | Mobile compact header, search collapses to icon |
| `>= 651px` | `@media (min-width: 651px)` | Tablet search bar expansion |
| `<= 767px` | `@media (max-width: 767px)` | Bootstrap `xs` mobile: `.btn-growth-lg` `border-radius: 3px; padding: 9px; font-size: 16px`; stacked single-column cards |
| `<= 991px` / `>= 992px` | `@media (max-width: 991px)` / `(min-width: 992px)` | Bootstrap `sm` -> `md`: navbar header margins (`0 5px`), desktop nav links visible |
| `>= 1141px` | `@media (min-width: 1141px)` | Wide content container enabled |
| `<= 1199px` / `>= 1200px` | `@media (max-width: 1199px)` / `(min-width: 1200px)` | Bootstrap `lg`: full horizontal nav links + search width |
| `>= 1521px` | `@media (min-width: 1521px)` | `.left-nav` pinned permanently visible (`width: 289px`, `transform: unset`) |
| `(pointer: coarse)` / `(hover: none)` | Loading overlay | `--loading-padding-top/bottom: 44px`; experience title drops to `15.873px / 20px` |

---

## 4. DOM Skeleton Per Route (Depth-4, Astro 1:1 Blueprint)

### 4.1 Global Shell Chrome (`body#rbx-body.rbx-body.theme-default.builder-font.color-mode-light`)
```text
<div#wrap.wrap.no-gutter-ads> [1905x1099]
  <div#navigation-container.builder-font> [1905x0]
    <div#header.navbar-fixed-top.rbx-header role="navigation"> [1905x40]
      <div.container-fluid>
        <div.rbx-navbar-header> (<a#nav-logo-link.navbar-brand><span.icon-logo>)
        <ul.nav.rbx-navbar> (Charts | Marketplace | Create | Robux)
        <div#navbar-universal-search> (scoped search input + dropdown)
        <div.navbar-right.rbx-navbar-right> (Robux pill | Notifications | Settings | User)
    <div.left-nav.fixed.left-[0].bg-surface-0> [289x1040, auth only]
      <div.flex.width-[289px].height-full.scroll-y>
        <div.width-[288px]> (Profile headshot + Home, Profile, Messages, Friends, Avatar, Inventory, Trade, Communities)
        <div.width-[1px].bg-stroke-default>
  <main#container-main.container-main.content-no-ads> [x:289 y:40 w:976]
    <div.alert-container><div#account-security-prompt-container>
    <div#prompts-orchestrator>
    <div#content.content>  <!-- Route content mounts here -->
  <footer#footer-container.container-footer> [x:289 w:976 h:187 auth | h:152 anon]
    <div.footer> (ul.footer-links + div.copyright-container + language combobox)
  <div#chat-container.chat.chat-container> [auth only]
    <div.react-chat-root.fixed.bottom-[0].right-[var(--margin-small)]>
      <section.react-chat-top-radius.width-[286px].height-[48px].bg-surface-100>
        <div role="button"> (<span.text-title-medium>Chat</span> + <button.size-800.radius-circle>)
```

### 4.2 `/home` (Authenticated; redirects to `/Login` when logged out)
```text
<div#HomeContainer.row.home-container.expand-max-width> [976x26120]
  <div.section><div.col-xs-12.container-header><h1>Home</h1>
  <div.place-list-container>
    <div.game-home-page-container data-testid="HomePageContainerTestId">
      <div.friend-carousel-container>
        <div.react-friends-carousel-container>
          <div.container-header.people-list-header> (<h2>Friends <span.friends-count> + <a.btn-more>)
          <div.friends-carousel-list-container> (<div.friends-carousel-tile> [90px])
      <div.game-sort-carousel-wrapper> (Recommended For You — wide tiles 301.31x223.48)
        <a.game-card-link>
          <div.featured-game-icon-container><span.thumbnail-2d-container> [301.31x169.48]
          <div.info-container><div.game-card-name> + <div.game-card-info> (rating %)
      <div.game-sort-carousel-wrapper> (Continue / Friends Playing — square tiles 150x150)
```

### 4.3 `/charts` (`/charts?device=computer&country=us`)
```text
<div#game-carousel-web-app> [976x1821]
  <div.games-page-container>
    <div.section>
      <div.games-list-header> (<h1>Charts</h1> + device/country filter pills)
      <div.game-carousel-container> (Top Trending | Up-and-Coming | Top Playing Now)
        <div.game-sort-header> (<h2> + inline info <svg 16x16> + See All link)
        <ul.hlist.game-cards> (<li.list-item.game-card> [150x240])
```

### 4.4 `/catalog` (`/catalog?taxonomy=...&salesTypeFilter=1`)
```text
<div#catalog-react-container> [976x9820]
  <div#catalog-react-page.catalog-revamp>
    <div.alert-system-feedback><div.alert.alert-warning>
    <div.catalog-header> (<h1>Marketplace</h1> + topic pills + sort select)
    <div.catalog-layout>
      <aside.catalog-filters-sidebar> (Category, Price, Creator, Sales Type)
      <div.catalog-results-grid> (<li.item-card-container> [221.5x303.5])
```

### 4.5 `/my/avatar` (Authenticated; redirects to `/NewLogin?ReturnUrl=%2Fmy%2Favatar` when logged out)
```text
<div#avatar-web-app> [1265x1529]
  <div.avatar-editor-header> (<h1>Avatar Editor</h1> + R6/R15 toggle)
  <div.avatar-editor-columns>
    <div.avatar-left-column> [x:305 y:110 w:277 h:352] (2D/3D canvas + Redraw)
    <div.avatar-right-column> (Recent | Clothing | Accessories | Head & Body | Animations | Characters tabs + item grid)
```

### 4.6 `/users/friends` (`/users/friends#!/friends`, auth)
```text
<div#friends-web-app> [976x1121]
  <div.row.page-content>
    <div.page-header.section><div.container-header><h1>Friends</h1>
    <ul.rbx-tabs-horizontal> (Friends | Following | Followers | Requests)
    <ul.hlist.avatar-cards> (<li.list-item.avatar-card> [323.3x132])
```

### 4.7 `/communities` (Auth -> `/communities/<id>/<slug>#!/about`; Anon -> `/search/communities`)
```text
<!-- Authenticated -->
<div#group-container.ng-scope> [976x1923]
  <div.group-details-container>
    <div.group-list-sidebar> (User's joined communities + Create Community CTA)
    <div.group-details-main> (Banner + Emblems + About | Store | Affiliates | Wall tabs)

<!-- Logged-out (/search/communities) -->
<div#group-search-web-app> (Search input + featured community cards)
```

### 4.8 `/transactions` (Authenticated)
```text
<div#transactions-web-app> [976x681]
  <div.user-transactions-container>
    <div.container-header><h1>My Transactions</h1>
    <div.transactions-controls> (Transaction Type dropdown: Summary | Purchases | Sales | Payouts | Stipends + Period dropdown)
    <div.summary-table-container> [976x414.66] (<table.table> Incoming / Outgoing / Pending Robux)
```

### 4.9 `/users/inventory#!/accessories` (Note: `/inventory` returns HTTP 404)
```text
<div#inventory-container> [976x900]
  <div.row.page-content>
    <h1>Inventory</h1>
    <div.col-xs-12.rbx-tabs-vertical.assets-explorer-main-content>
      <ul.rbx-tabs-vertical-menu> (Accessories | Animations | Audio | Badges | Clothing | Passes | Places)
      <ul.hlist.item-cards> (<li.list-item.item-card> [126x230])
```

### 4.10 `/trades` (`/trades?tab=Inbound`, Authenticated)
```text
<div#trades-web-app.trades-container> [976x1181]
  <div.message-banner.money-page-banner> (<span.icon-robux-gray-16x16> + notice)
  <div.trades-layout>
    <div.trades-list-column> (Tab dropdown: Inbound | Outbound | Completed | Inactive + trade rows)
    <div.trade-detail-panel> (Items You Will Give | Items You Will Receive + Robux + Accept/Decline/Counter)
```

### 4.11 `/games/<placeId>/<slug>` (e.g. `/games/2753915549/Blox-Fruits`)
```text
<div#game-detail-page.row.page-content.inline-social> [976x2093]
  <div.system-feedback> (<div.alert-success> + <div.alert-warning>)
  <div.col-xs-12.section-content.game-main-content>
    <div#game-details-carousel-container> [x:292 y:64 w:640 h:360] (16:9 media carousel)
    <div.game-calls-to-action> (Title, Creator, <button.btn-growth-lg> [300x60], Vote bar, Favorite, Follow)
  <ul.rbx-tabs-horizontal> (About | Store | Servers)
  <div.tab-content>
    <!-- About: description, stats grid (Active, Favorites, Visits, Created, Updated, Server Size, Genre), Badges -->
    <!-- Store: div#game-store-v2-container -> section.game-passes -> ul.hlist.store-cards -->
    <!-- Servers: div#running-game-instances-container -> Private Servers + Friends + Public Servers -->
```

### 4.12 `/users/1/profile` & `/Login` (CDP Verified)
```text
<!-- /users/1/profile -->
<div#profile-web-app> (Profile Header: 150px headshot, display name, @handle, Friends/Followers/Following counts, About | Creations tabs, Wearing avatar card, Collections, Badges)

<!-- /Login & /NewLogin -->
<div#login-base.login-container> (<h1>Login to Roblox</h1>, Username/Email input, Password input, Log In button, One-Time Code / Quick Sign-In / Passkey buttons, Sign Up link)
```

---

## 5. Icon & Font Inventory

### 5.1 Inline `<svg>` Inventory

| Purpose | Source / Route | `viewBox` | Size | `outerHTML` Snippet |
|---|---|---|---|---|
| Charts Sort Info Tooltip Icon | `/charts` (`probe.json`, `page.html`) | `0 0 16 16` | `16x16` | `<svg width="16" height="16" viewBox="0 0 16 16" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M8.97 5.44H7V4H8.97V5.44Z" fill="currentColor"></path><path d="M8.94347 11.9999H7.05347V6.37988H8.94347V11.9999Z" fill="currentColor"></path><path fill-rule="evenodd" clip-rule="evenodd" d="M8 16C12.4183 16 16 12.4183 16 8C16 3.58172 12.4183 0 8 0C3.58172 0 0 3.58172 0 8C0 12.4183 3.58172 16 8 16ZM8 14.5C11.5899 14.5 14.5 11.5899 14.5 8C14.5 4.41015 11.5899 1.5 8 1.5C4.41015 1.5 1.5 4.41015 1.5 8C1.5 11.5899 4.41015 14.5 8 14.5Z" fill="currentColor"></path></svg>` |
| Roblox App Mark / Favicon | `fresh dump/.../assets/favicon.svg` | `0 0 1024 1024` | `32x32` (`#logo`) | `<svg width="1024" height="1024" viewBox="0 0 1024 1024" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M0 365.856...Z" fill="#335FFF"/><path d="M307.201 157.281L157.281 716.799L716.799 866.719L866.719 307.201L307.201 157.281ZM569.242 611.157L412.893 569.242L454.807 412.893L611.219 454.807L569.242 611.157Z" fill="white"/></svg>` |

### 5.2 Foundation CSS Mask-Image Icons & Legacy Sprite Classes

Live `www.roblox.com` renders almost all UI icons via CSS `mask-image: var(--svg)` (`<span class="icon icon-regular-*">`) rather than inline `<svg>` DOM nodes:
- **Mechanism**: `.icon { width: 1em; height: 1em; mask-image: var(--svg); background-color: currentColor; display: inline-block; mask-size: 100% 100%; }`
- **Observed Foundation mask icons**: `icon-regular-pencil-square` (chat compose, `size-500`), `icon-regular-chevron-small-down` (account switcher, `size-600`), `icon-filled-plus-large` (Add Friends tile, `--icon-size-xlarge`), `icon-regular-discord`, `icon-regular-facebook`, `icon-regular-guilded`, `icon-regular-twitch`, `icon-regular-twitter`, `icon-regular-youtube` (`viewBox='0 0 32 32'`).
- **Observed legacy StyleGuide sprite/icon classes**: `.icon-logo`, `.icon-votes-gray`, `.icon-robux-gray-16x16`, `.icon-nav-home`, `.icon-nav-profile`, `.icon-nav-message`, `.icon-nav-friends`, `.icon-nav-charactercustomizer`, `.icon-nav-inventory`, `.icon-nav-trade`, `.icon-nav-group`, `.icon-nav-robux`, `.icon-nav-settings`, `.icon-nav-notification-stream`.
- **Loading overlay raster icons** (`assets/loading/`): `VerifiedBadgeNameIcon.png` (`16x16`), `cancelButton.png` (`32x32`).

### 5.3 Font Binary & `@font-face` Inventory

#### Local Bundled Font Binaries (Zero External Dependency)
Directory: `/home/dev/src/roblox/fresh dump/spa/038e4bd621bee962e64ed84fac16608407267adc/assets/loading/`

| File | Family | Weight | Style | Format | Size |
|---|---|---|---|---|---|
| `BuilderSans-Regular.otf` | `Builder Sans` | `400` | `normal` | `opentype` | `77,352 B` |
| `BuilderSans-Medium.otf` | `Builder Sans` | `500` | `normal` | `opentype` | `77,856 B` |
| `BuilderSans-Bold.otf` | `Builder Sans` | `700` | `normal` | `opentype` | `77,840 B` |
| `SourceSansPro-Regular.ttf` | `Source Sans Pro` | `400` | `normal` | `truetype` | `269,108 B` |
| `SourceSansPro-Semibold.ttf` | `Source Sans Pro` | `600` | `normal` | `truetype` | `268,280 B` |

#### Live CDN `@font-face` Matrix (`Builder.css` — `cdn.foundation.roblox.com/current/fonts/`)
- **`Builder Sans`** (`.woff2`): weights `100` (Thin), `300` (Light), `400` (Regular), `500` (Medium), `600` (SemiBold), `700` (Bold), `800` (ExtraBold) — normal + italic (14 faces).
- **`Builder Extended`** (`.woff2`): weights `300` (Light), `400` (Regular), `600` (SemiBold), `700` (Bold), `800` (ExtraBold) — normal + italic (10 faces).
- **Loaded on live desktop routes (`document.fonts` status=`loaded`)**: `Builder Sans` `400`, `500`, `600`, `700`, `800` (`/charts`, `/catalog`); `400`, `500`, `600`, `700` (`/users/1/profile`).
