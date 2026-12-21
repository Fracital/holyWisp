# holyWisp Captcha Conveyor MCP Server

MCP tool surface for inspecting, auditing, generating, and verifying tiles and challenges on the holyWisp captcha conveyor belt — **without exposing or reading the tile corpus**.

## Architecture & Privacy Model

- **Loopback / Unix socket only**: talks exclusively to the local holyWisp C captcha service over `127.0.0.1` (`HW_CAPTCHA_URL`, default `http://127.0.0.1:6080`) or a local Unix socket (`HW_CAPTCHA_SOCKET`). Non-loopback HTTP hosts are rejected.
- **No direct disk corpus access**: this MCP server never reads tile corpus files from disk. All generation, pooling, signing, and verification stay inside the C service's private memory.
- **Strict response privacy invariant**: every tool response is sanitized and runtime-asserted by `assertPrivacyInvariant()` in `lib/store.mjs` before returning. No tool response may ever contain:
  - answer sets, solution hashes, matching/correct indices, or ground truth (`answer`, `answers`, `answerSet`, `solution`, `solutionHash`, `matchingIndices`, `groundTruth`, …)
  - seeds (`seed`, `tileSeed`, `rngSeed`, `corpusSeed`, `HW_CAPTCHA_SEED`) — even when a caller supplies a `seed` to `captcha_generate_tiles` or `captcha_export_sheet`, it is never echoed back
  - tile labels on challenge payloads (`tileLabels`, `labels`, `classes`, `matches`, `targetIndex`)
  - corpus file paths or enumerable URLs (`corpusPath`, `tilePath`, `tileUrl`, `corpusUrl`, `filePath`)
- **Actionable offline errors**: if the local C service is not running, every tool returns `{ ok: false, code: "SERVICE_UNAVAILABLE", error: "Captcha service not running at <url>. Start it with: ..." }` instead of throwing a stack trace.

## Why `captcha_export_sheet` Is Not Scrapable

`captcha_export_sheet` exists solely so a human operator can eyeball procedural tile quality and debug rendering regressions. It is explicitly hardened against scraping:

1. **Mandatory human gate**: refuses any call unless `human_review: true` (strict boolean `true`) is explicitly passed.
2. **Sliding-window rate limit**: bounded to a small number of exports per minute (default 5 per 60 seconds); excess calls return `RATE_LIMITED` without touching the C service.
3. **Non-web-servable temp path only**: sheets are written ONLY into a private `0700` directory under `os.tmpdir()` (`holywisp-captcha-review-<pid>/sheet-<ts>-<rand>.png`) with `0600` file permissions. Web-servable roots (`/var/www`, `/srv/www`, `/etc/holywisp`, `/opt/cloaks-fracital`, etc.) are explicitly rejected.
4. **No corpus enumeration**: sheets are generated via the C service on bounded sample sizes (1–100 tiles) and never expose corpus handles, seeds, or answer keys.

## Exposed Tools

| Tool | Purpose |
| --- | --- |
| `captcha_status` | Read-only conveyor stats: `poolDepth`, `generatedTotal`, `servedTotal`, `droppedTotal`, `rate`, `mode` (`idle`/`ramping`/`active`), and `watermarks`. |
| `captcha_generate_tiles` | Generate `count` tiles (1..1000) with an explicit `seed` for reproducibility; returns metadata (`class`, `difficulty`, `bytes`) and summary only. |
| `captcha_make_challenge` | Build one challenge of family `grid-select`, `dot-target`, `count`, `odd-one-out`, or `sequence` at `difficulty` 1..10; returns ONLY the client-safe payload (`challengeId`, `imageRef`, `query`, `expectedCount`, `expiresAt`). |
| `captcha_verify` | Verify a proposed `answer` against `challengeId` via the C service's loopback HTTP endpoint; returns `accepted`, `verdict` (`accept`/`reject`), and `reasonCode`. |
| `captcha_audit` | Health/quality report: `tilesPerClass`, `difficultyDistribution`, `pendingChallenges`, `poolAgeDistribution`, and `anomalies` (e.g. `MISSING_TILE_CLASSES`, `POOL_NOT_REFILLING`, `POOL_REFILL_STALLED`, `STALE_POOL`). |
| `captcha_export_sheet` | Render a PNG contact sheet for human visual inspection (`human_review: true` required, rate-limited, non-web-servable temp file). |

## Running

Standalone stdio MCP server:

```bash
HW_CAPTCHA_URL=http://127.0.0.1:6080 node mcp/captcha/server.mjs
```

Or via `mcp/server.mjs` (which routes all `captcha_*` tool calls to `mcp/captcha/server.mjs`).

## Testing

```bash
node --test mcp/captcha/test/conveyor.test.mjs
```
