# `pm.eli.gift/e9x` Maintainer Profile

The native C11 static site generator (`src/npm/pm_site.c`, invoked via `holywisp pm-build [out_dir]`) emits maintainer attribution across the `pm.eli.gift` registry and generates the dedicated author profile at `/e9x/index.html`, with lightweight canonical redirect pages at `/@e9x/index.html` and `/u/e9x/index.html`.

## Routes & Attribution

- **`/` (Homepage)**: Adds an inline `@e9x` maintainer chip (mini circular avatar + link to `/e9x`) in the header sub-row, in a dedicated `Maintainer` column on every catalog row, and in the footer.
- **`/pkg/<slug>/` (Package pages)**: Adds the `@e9x` maintainer chip in `.links-row` and `author: { "@type": "Person", "name": "@e9x", "url": "https://pm.eli.gift/e9x" }` in JSON-LD.
- **`/e9x` (with legacy redirects at `/@e9x` and `/u/e9x`)**: Full themed author profile page with canonical URL `https://pm.eli.gift/e9x`, Open Graph + Twitter Card metadata (`/assets/e9x/poster.png?v=<hash>`), and favicon set to her mirrored avatar. `/@e9x/index.html` and `/u/e9x/index.html` serve lightweight `<meta http-equiv="refresh" content="0; url=/e9x">` + `<link rel="canonical" href="https://pm.eli.gift/e9x">` redirects so legacy links never 404.
- **Discovery**: Listed as `https://pm.eli.gift/e9x` in `sitemap.xml`, `agents.txt`, and `llms.txt`.

## Aesthetic & Card Structure

- **Fiery ember surface & typography (`tools/pm-site/style.css`, scoped under `body.e9x-page`)**: Dark ember backdrop (`#0c0908` / `#161110`) with a flame-gradient display header (`vida∞` / `@e9x`), `Montserrat Alternates` display headings, `Catamaran` / `Lato` body text, and monospace handles/metadata.
- **Holt-style Discord profile card**: Full-width banner with bottom gradient scrim, overlapping circular avatar frame, `vida∞ [WASM]` display name with `WASM` clan badge chiplet, `@darcyfrvr` / `darcy / vida` / `she/her`, inset `About Me` and `Member Since` panels, and a strictly public connections row (`GitHub`, `holyunb.locker`, `wisp.baby`, `fracit.al`, `estro.help`, `pm.eli.gift`).
- **Live client-side account-age ticker (`tools/pm-site/app.js`)**: Computes account age every second purely client-side from Discord snowflake `431190024596226050` (`(BigInt(sf) >> 22n) + 1420070400000n`, `2018-04-04`).
- **Maintained packages grid**: Rendered dynamically from the live catalog at build time and refreshed every 30s via `/-/v1/catalog`.

## Self-Hosted Assets & Privacy Invariants

All Discord images are mirrored locally in `tools/pm-site/brand/` and copied with BLAKE3 content hashes into `/assets/e9x/` during `pm-build`:

- `tools/pm-site/brand/e9x-avatar.png` -> `/assets/e9x/avatar-<hash>.png`
- `tools/pm-site/brand/e9x-banner.png` -> `/assets/e9x/banner-<hash>.png`
- `tools/pm-site/brand/e9x-wasm-badge.png` -> `/assets/e9x/wasm-<hash>.png`

`holywisp pm-verify` enforces:

1. `e9x/index.html`, `@e9x/index.html`, and `u/e9x/index.html` exist along with a valid PNG at `assets/e9x/poster.png`, and `sitemap.xml` includes `https://pm.eli.gift/e9x`.
2. Required public fields and connections are present on `e9x/index.html`, and `@e9x/index.html` and `u/e9x/index.html` redirect to `/e9x`.
3. Zero `cdn.discordapp.com` hotlinks, zero guild IDs, and zero local filesystem paths leak into the generated HTML. `Referrer-Policy: no-referrer` is set via `_headers` and `<meta name="referrer" content="no-referrer">`.

## Build & Verify

```sh
clang-format --dry-run --Werror src/npm/pm_site.c
cmake --build build/release -j --target holywisp-bin
./build/release/holywisp pm-build /tmp/pm-site-verify
./build/release/holywisp pm-verify /tmp/pm-site-verify
```
