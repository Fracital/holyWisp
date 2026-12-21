# roblox-astro-verify

Side-by-side visual and DOM landmark geometry comparison harness for the Astro 1:1 rebuild (`tools/roblox-astro/dist`) against live `https://www.roblox.com` via the local CDP browser (`http://127.0.0.1:9222`).

## Dependencies

- Node.js with `ws` resolved from `/home/dev/src/roblox/node_modules/ws` (no local `npm install`).
- Python 3 with Pillow (`PIL`).
- Running CDP browser on `http://127.0.0.1:9222`.

## Usage

```bash
# Default run against tools/roblox-astro/dist
node tools/roblox-astro-verify/compare.cjs

# Run against a custom dist directory (e.g., temporary stub)
node tools/roblox-astro-verify/compare.cjs --dist /tmp/roblox-astro-stub

# Re-run diff against our updated build while reusing already-captured live PNGs
node tools/roblox-astro-verify/compare.cjs --skip-live

# Subset of routes
node tools/roblox-astro-verify/compare.cjs --routes /home,/charts,/catalog
```

## Outputs (gitignored under `out/`)

- `out/<route>/live.png`: live `https://www.roblox.com<route>` full-page screenshot at `1920x1080`.
- `out/<route>/ours.png`: local build screenshot at the same route and viewport.
- `out/<route>/diff.png`: visual diff (dimmed ours + red/magenta diff pixels + cyan ignored user-specific regions).
- `out/geometry.json`: extracted landmark bounding boxes (`nav`, `sidebar`, `main`, `firstCard`, `firstThumbnail`, `chatDrawer`), px deltas (`ours - live`), ignored regions, and diff metrics.
- `out/summary.md`: per-route mismatch table and top 10 CSS/layout fixes ranked by measured deltas.
