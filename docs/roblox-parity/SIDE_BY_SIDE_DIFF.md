# Side-by-Side Parity Diff: `/games/1818`

Comparison of live `https://www.roblox.com/games/1818/Classic-Crossroads` (redirected to `/games/1818/Crossroads`) vs `https://roblox.in.net/games/1818` before and after updating `tools/roblox-astro/src/pages/games/[placeId].astro`.

Reference captures:
- `/tmp/roblox-side-by-side/roblox-com-games-1818.txt` and `.json`
- `/tmp/roblox-side-by-side/roblox-in-net-games-1818.txt` and `.json`

---

## Before vs Reference (`document.body.innerText`)

### Reference (`roblox.com/games/1818`)
```text
Skip to Main Content Charts Marketplace Create Robux Sign Up Log In Purchase Completed Error occurred Crossroads By Roblox Maturity: Mild Favorite 95K+ 10K+ About Store Servers Description The classic Roblox level is back! Crossroads is Roblox's very first multiplayer game. It is a classic brick battle game with a destructible environment. All great warriors find themselves here. "I joined the Roblox team just as they were rolling out the first multiplayer Roblox level - a very early version of Crossroads. This version featured a castle made by Erik and a white house and playground constructed by Builderman. There were two weapons: the slingshot and the rocket launcher. I remember the first time we noticed a user, “dergenx”, actually playing our game, everyone on the team got on and played with him for an hour. It was very exciting. Since the original Crossroads was published, it has been added onto many times as we push the state of the art forward." ~ Shedletsky, December 11th, 2006 "Now We are 10,000" - Celebrating the 10,000th Roblox user. Maturity: MildViolence (Repeated/Mild) Active 28 Favorites 322,106 Visits 40.2M+ Voice Chat Not Supported Camera Not Supported Updated 12/7/2026 Server Size 15 Genre Action Subgenre Battlegrounds & Fighting This experience's source can be copied. Report Abuse Badge Combat Initiation (The Hunt: Roblox 20 Main Quest) ... About Us Jobs Newsroom Parents Buy Gift Cards Help Terms Accessibility Privacy Your Privacy Choices Sitemap ©2026 Roblox Corporation. Roblox, the Roblox logo and Powering Imagination are among our registered and unregistered trademarks in the U.S. and other countries.
```

### Ours — Before (`roblox.in.net/games/1818`)
```text
Charts Marketplace Create Log In Sign Up Prev 1 / 2 Next Crossroads By Roblox Era 2006-2010 2007 fighting Play Like ( 95.8K ) Dislike ( 11.0K ) Favorite ( 322.1K ) Follow 90% Positive Rating 106.7K votes About Store Servers Description The classic Roblox level is back! Crossroads is Roblox's very first multiplayer game. It is a classic brick battle game with a destructible environment. All great warriors find themselves here. "I joined the Roblox team just as they were rolling out the first multiplayer Roblox level - a very early version of Crossroads. This version featured a castle made by Erik and a white house and playground Active 21 Favorites 322.1K Visits 40.3M Max Players 15 Genre fighting Updated 2026-12-20 Events No upcoming virtual events scheduled for this experience. Badges No badges published for this experience yet. Recommended Experiences Brookhaven RP 86% 376.7K ...
```

### Ours — After (`tools/roblox-astro/src/pages/games/[placeId].astro`, built to `dist/games/1818/index.html`)
```text
Crossroads By Roblox Maturity: Mild Favorite 95K+ 10K+ About Store Servers Description <full description> Maturity: Mild Violence (Repeated/Mild) Active 21 Favorites 322,106 Visits 40.3M+ Voice Chat Not Supported Camera Not Supported Updated 12/20/2026 Server Size 15 Genre Action Subgenre Battlegrounds & Fighting
```
*(Live header/footer come from shared shell components outside this file's ownership; `Active`, `Visits`, and `Updated` reflect live backend values from `/roblox/catalog` + `/roblox/omni-bundle`. When `createdAt` is a real non-synthetic date, `Created` renders right before `Updated` in `M/D/YYYY` format. `Badges` renders cleanly without placeholder copy when empty; `Events` is removed.)*

---

## Button & Control Comparison

| Element | Reference (`roblox.com`) | Before (`roblox.in.net`) | After (`[placeId].astro`) |
| --- | --- | --- | --- |
| Hero title | `Crossroads` (32px bold) | `Crossroads` | `Crossroads` (32px 800, tight line-height) |
| Hero creator | `By Roblox` + verified badge | `By Roblox` + verified badge | `By Roblox` + verified badge (normalized `ROBLOX` -> `Roblox`) |
| Hero subtext / pills | `Maturity: Mild` (plain text, zero pills) | `Era 2006-2010` `2007` `fighting` pills | `Maturity: Mild` (plain text, zero pills) |
| Carousel controls | Clean overlay arrows on 16:9 banner | `Prev` `1 / 2` `Next` text row below banner | Overlay left/right chevron icon buttons (`#game-carousel-prev`, `#game-carousel-next`), hidden when <2 slides |
| Play button | `300x60`, `#335fff`, `8px` radius, centered white play icon (no text) | `280x60`, `#335fff`, `8px` radius, `Play` text + icon | `100%` (max `300px`) x `60px`, `#335fff`, `8px` radius, centered white play icon only (`#game-play-btn`, `aria-label="Play"`) |
| Favorite action | Star icon + `Favorite` label (no count) | `Favorite ( 322.1K )` bordered button | Star icon stacked above `Favorite` label (transparent, no count) |
| Follow action | Icon-only (no `Follow` text when logged out) | `Follow` bordered text button | Bell icon button (`#game-follow-btn`, `aria-label="Follow"`, no visible text) |
| Vote control | Thumbs up (`95K+`) + ratio bar + Thumbs down (`10K+`) | `Like ( 95.8K )` `Dislike ( 11.0K )` + `90% Positive Rating 106.7K votes` | Thumbs up (`#game-like-btn`) + ratio bar (`#game-vote-fill`) + Thumbs down (`#game-dislike-btn`) with `formatVotePlus` (`95K+`, `10K+`) |
| Tabs | `About`, `Store`, `Servers` (3-col bar, `#f2f4f5` bg, dark underline) | `About`, `Store`, `Servers` (loose left-aligned tabs) | `About`, `Store`, `Servers` (full-width 3-col grid, `#f2f4f5` bg, `3px` `#202227` active underline, tight spacing) |

---

## Attributes / Metrics Grid Comparison

| Order | Reference (`roblox.com/games/1818`) | Before (`roblox.in.net/games/1818`) | After (`[placeId].astro`) |
| --- | --- | --- | --- |
| 1 | `Active` `28` | `Active` `21` | `Active` (live value, `toLocaleString` below 100K) |
| 2 | `Favorites` `322,106` | `Favorites` `322.1K` | `Favorites` (`toLocaleString('en-US')`, e.g. `322,106`) |
| 3 | `Visits` `40.2M+` | `Visits` `40.3M` | `Visits` (`formatVisitsPlus`, e.g. `40.3M+`) |
| 4 | `Voice Chat` `Not Supported` | *(missing)* | `Voice Chat` `Not Supported` |
| 5 | `Camera` `Not Supported` | *(missing)* | `Camera` `Not Supported` |
| 6 | `Created` *(when present)* | *(missing)* | `Created` (`M/D/YYYY`, shown when real non-synthetic date exists) |
| 7 | `Updated` `12/7/2026` | `Updated` `2026-12-20` | `Updated` (`M/D/YYYY` via `formatShortUsDate`) |
| 8 | `Server Size` `15` | `Max Players` `15` | `Server Size` (`maxPlayers`) |
| 9 | `Genre` `Action` | `Genre` `fighting` | `Genre` (`Action` mapped from `fighting`, title-cased otherwise) |
| 10 | `Subgenre` `Battlegrounds & Fighting` | *(missing)* | `Subgenre` (`Battlegrounds & Fighting` for `fighting`, hidden if none) |

---

## WASM Player Hook Verification

Verified present in `tools/roblox-astro/dist/games/1818/index.html` and built JS bundle:
- `#game-play-btn`
- `#rbx-play-overlay`
- `#canvas`
- `window.__onRobloxGameExit`
- `#loading-overlay`
- `#loading-cancel`
- `#loading-error-leave`
- zero `.rbx-play-topbar`
- Escape passthrough (no Escape handler added)
- local `gamejoin` `status: 2` interceptor (`installClientSettingsInterceptor` / `buildLocalJoinResponse`)
