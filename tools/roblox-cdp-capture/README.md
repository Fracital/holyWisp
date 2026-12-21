# roblox-cdp-capture

Read-only Chrome DevTools Protocol (CDP) capture harness for inspecting live
Roblox Web routes via an already-running browser debug endpoint.

## Prerequisites

- A live Chromium-based browser exposing CDP on `http://127.0.0.1:9222`
  (override with `CDP_URL`).
- The `ws` package available at `/home/dev/src/roblox/node_modules/ws`
  (loaded via `createRequire`; no `npm install` needed).

## Usage

```bash
node --check tools/roblox-cdp-capture/capture.cjs
node tools/roblox-cdp-capture/capture.cjs
```

Optional environment variables:

- `CDP_URL`: CDP HTTP base URL (default: `http://127.0.0.1:9222`).
- `ROUTES`: comma-separated subset of routes to capture.
- `READY_TIMEOUT_MS`: `document.readyState === "complete"` poll cap (default: `45000`).
- `SETTLE_MS`: extra wait after load completes (default: `3500`).

## Output

All outputs are written under `tools/roblox-cdp-capture/out/` (gitignored):

- `out/<route>/page.html` — full `document.documentElement.outerHTML`
- `out/<route>/probe.json` — landmarks, `:root` CSS custom properties, body/html styles,
  headings/buttons/links/nav texts, `document.fonts`, stylesheets, first 25 `<img>`,
  first 30 inline `<svg>`, and a depth-4 DOM skeleton
- `out/<route>/network.json` — request metadata (`url`, `status`, `mime`, `resourceType`,
  `fromDiskCache`, `encodedDataLength`)
- `out/<route>/screenshot.png` — full-page screenshot (`captureBeyondViewport: true`)
- `out/<route>/viewport.png` — viewport-only screenshot (`1920x1080`)
- `out/cookie-inventory.json` — cookie names, domains, and flags only (never values)
- `out/summary.json` — per-route url, title, request count, status, and errors

## Safety rules

- Strictly read-only: only navigates to the fixed list of GET routes.
- Never stores or prints cookie values, `.ROBLOSECURITY`, auth headers, or tokens.
- Closes every CDP target it opens via `GET /json/close/<id>`.
