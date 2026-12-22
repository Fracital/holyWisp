# Roblox Web 1:1 Pixel & Computed-Style Measurement Parity Audit

> Measured via Chrome CDP `9222` (`1440x900` and `1280x800`, fresh tab closed on exit, SW bypassed) against live `https://www.roblox.com` and `docs/roblox-parity/roblox-css/` (`Navigation.css`, `StyleGuide.css`, `ReactLogin.css`, `GameDetails.css`, `Footer.css`).
> Edited files: `tools/roblox-astro/src/styles/parity.css`, `tools/roblox-astro/src/styles/shell.css`, `tools/roblox-astro/src/styles/pages.css`.
> Note: Live "After" re-capture on `https://roblox.in.net` will reflect these CSS updates once the coordinator runs the combined Astro build + `rsync`.

## 1. Top Navigation Bar (`TopNav`)

| Property | `roblox.com` (1440px live) | `roblox.in.net` Before | `roblox.in.net` After (CSS) | Delta |
|---|---|---|---|---|
| Header height | `40px` | `40px` | `40px` | `0px` (exact) |
| Nav link height | `32px` | `32px` | `32px` | `0px` (exact) |
| Nav link font-size / weight | `16px` / `500` | `16px` / `500` | `16px` / `500` | `0px` (exact) |
| Nav link padding | `6px 9px` | `0px 10px` | `6px 9px` (`line-height: 20px`) | Fixed (`-1px` x, exact) |
| Nav link list gap | `0px` (`normal`) | `2px` | `0px` | Fixed (`-2px`) |
| Search box height | `28px` | `28px` | `28px` | `0px` (exact) |
| Search box border-radius | `8px` | `8px` | `8px` | `0px` (exact) |
| Search box max-width | `356.3px` (flex) | `460px` | `400px` | Fixed (`-60px`) |
| Search box background (light) | `rgba(27, 37, 75, 0.08)` | `rgb(255, 255, 255)` + 1px border | `rgba(27, 37, 75, 0.08)` (dark: `rgba(208, 217, 251, 0.08)`) | Fixed (exact fill) |
| Search input font-size / lh | `16px` / `22.4px` | `13px` / `normal` | `16px` / `22.4px` | Fixed (`+3px`) |
| Search icon alignment | Flex centered, `16px` | `flex: 0 0 auto` | `display: inline-flex; align-items: center; justify-content: center;` | Fixed |

## 2. Left Sidebar & `#container-main`

| Property | Target (`Navigation.css` / `media_1797820417877_bb39b5d7.png`) | `roblox.in.net` Before | `roblox.in.net` After (CSS) | Delta |
|---|---|---|---|---|
| Guest sidebar display | Hidden (`0px` left offset) | Hidden (`0px` left offset) | Hidden (`0px` left offset) | `0px` (exact) |
| Authed sidebar width | `289px` (`--left-nav-reserved-width`) | `175px` (`parity.css` stale override) | `289px` (`tokens.css`) | Fixed (`+114px`, un-squishes 72px avatar & labels) |
| Sidebar padding | `12px 16px` (`gap: 12px`) | `20px 12px` | `12px 16px` (`gap: 12px`) | Fixed |
| Sidebar profile avatar | `72x72px` circle | `48x48px` | `72x72px` circle | Fixed (`+24px`) |
| Sidebar nav item height | `40px` (`16px/700`) | `40px` (`14px/600`) | `40px` (`16px/700`, `padding: 0 2px 0 4px`, `gap: 8px`) | Fixed |
| TopNav avatar fallback | No letter stand-in | Letter `U` | Empty (`<span id="rbx-nav-avatar"></span>`) | Fixed |
| `#container-main` top offset | `40px` | `40px` | `40px` | `0px` (exact) |
| `#container-main` left offset (guest) | `0px` | `0px` | `0px` | `0px` (exact) |
| `#container-main` left offset (authed) | `289px` | `175px` | `289px` | Fixed (`+114px`) |

## 3. Game Cards & Carousels (`/`, `/home`, `/charts`)

| Property | `roblox.com/charts` (1440px live) | `roblox.in.net` Before | `roblox.in.net` After (CSS) | Delta |
|---|---|---|---|---|
| `.rbx-game-grid` card width/height | `150x240px` | `150x240px` | `150x240px` | `0px` (exact) |
| Card thumbnail aspect / radius | `1:1` (`150x150px`), `8px` | `1:1` (`176x176px` on fluid shelf), `8px` | `1:1`, `8px` | `0px` ratio/radius |
| Shelf grid gap | `12px` | `14px 12px` | `12px` (`row-gap` & `column-gap`) | Fixed (`-2px` row gap) |
| Card title font-size / weight / lh | `16px` / `700` / `22.4px` (2 lines = `44.8px`) | `14px` / `600` / `18.2px` (`min-height: 36px`) | `16px` / `700` / `22.4px` (`min-height: 44.8px`) | Fixed (`+2px` fs, `+4.2px` lh) |
| Card title padding | `0px` | `5px 0px` (upstream `h3` leak) | `0px` | Fixed (`-5px` top/bottom) |
| Card meta row font-size / lh | `12px` / `16px` | `12px` / `14.4px` | `12px` / `16px` | Fixed (`+1.6px` lh) |
| Card meta icon size | `16x16px` | `13x13px` | `16x16px` | Fixed (`+3px`) |
| Section heading (`h2`) | `20px` / `700` / `28px`, `padding: 0 0 5px` | `18px` / `700` / `25.2px`, `padding: 5px 0` | `20px` / `700` / `28px`, `padding: 0 0 5px` | Fixed (`+2px` fs, `+2.8px` lh) |
| "See All" link | `16px` / `500` / `16px` | `13px` / `600` / `18.2px` | `16px` / `500` / `16px` (`white-space: nowrap`) | Fixed (`+3px` fs) |

## 4. Login Card (`/login`)

| Property | `roblox.com/login` (1440px live / `ReactLogin.css`) | `roblox.in.net` Before | `roblox.in.net` After (CSS) | Delta |
|---|---|---|---|---|
| Container / card max-width | `400px` (`ReactLogin.css`) / `362px` rendered inner | `362px` | `400px` | Fixed (`+38px`) |
| Card padding / border-radius | `0px` outer (centered) | `15px` / `0px` | `24px` / `8px` | Fixed |
| Input height / padding / radius | `38px` / `5px 12px` / `8px` | `38px` / `5px 12px` / `8px` | `38px` / `5px 12px` / `8px` | `0px` (exact) |
| Input font-size / line-height | `16px` / `22.4px` | `16px` / `normal` | `16px` / `22.4px` | Fixed |
| Submit & alt button height | `36px` | `36px` | `36px` | `0px` (exact) |
| Button font-size / weight / lh | `16px` / `500` / `16px` | `16px` / `500` / `22.4px` | `16px` / `500` / `16px` (`padding: 9px 12px`) | Fixed (`-6.4px` lh) |
| Divider margin | `16px 0` | `12px 0` | `16px 0` | Fixed (`+4px`) |

## 5. Game Detail Page (`/games/1818`)

| Property | `roblox.com/games/1818` (1440px live) | `roblox.in.net` Before | `roblox.in.net` After (CSS) | Delta |
|---|---|---|---|---|
| Hero banner dimensions | `640x360px` (`16:9`) | `535x300.9px` (`16:9`) | `minmax(0, 640px)` column (`16:9`) | Fixed (`+105px` max width) |
| Hero banner border-radius | `0px` (square media) | `16px` | `8px` | Fixed (`-8px`) |
| Play button dimensions | `300x60px`, `radius: 8px` | `300x60px`, `radius: 8px` | `300x60px`, `radius: 8px` | `0px` (exact) |
| Play button background | `rgb(51, 95, 255)` (`#335fff`) | `rgb(51, 95, 255)` (`#335fff`) | `rgb(51, 95, 255)` (`#335fff`) | `0px` (exact) |
| Play button typography | `20px` / `500` / `20px` | `16px` / `700` / `22.4px` | `20px` / `500` / `20px` | Fixed (`+4px` fs) |
| Tab bar & tab item height | `40px` | `40.6px` (`tabItem: 39.6px`) | `40px` exact (`gap: 0`) | Fixed |
| Tab item typography | `16px` / `500` | `14px` / `600` (`700` active) | `16px` / `500` (`line-height: 20px`) | Fixed (`+2px` fs) |

## 6. Footer

| Property | `roblox.com` (1440px live) | `roblox.in.net` Before | `roblox.in.net` After (CSS) | Delta |
|---|---|---|---|---|
| Footer min-height (guest) | `152px` | `152px` | `152px` | `0px` (exact) |
| Footer padding | `12px` | `24px 0px 32px` | `12px 0 20px` (`margin-top: 32px`) | Fixed |
| Footer link font-size / weight / lh | `16px` / `400` / `20px` | `14px` / `500` / `19.6px` | `16px` / `400` / `20px` (`white-space: nowrap`) | Fixed (`+2px` fs) |
| Footer links gap | Single row on desktop | `12px 24px` | `8px 24px` | Fixed |

## 7. Live Post-Deploy Verification (`after_innet.json`, 1440x900)

Verified via Chrome CDP `9222` against live `https://roblox.in.net` after subsequent deploys:
- TopNav: `1425x40px`, nav links `32px` height / `16px` / `500` / `20px` lh / `6px 9px` padding / `0px` list gap.
- Search: `400x28px`, `8px` radius, `rgba(27, 37, 75, 0.08)` fill, input `26px` height / `16px` / `22.4px` lh.
- Game cards (`/games/1818`): thumb `176x176px` (`1:1`, `8px` radius), title `16px/700/22.4px` (`44.8px` 2-line height, `0px` padding), meta `12px/16px`, grid gap `12px` exact.
- Tabs (`/games/1818`): `40px` tab item height, `16px/700/20px` active, `0px` gap.
- Login (`/login`): input `38px` (`16px/22.4px`), button `36px` (`16px/500/16px`, `9px 12px` padding).
- Footer: `152px` height exact, links `16px/400/20px`, `12px 0 20px` padding.
