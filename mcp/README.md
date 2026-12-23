# holywisp-mcp

Zero-dependency Node.js (v24+) stdio MCP server and CLI companion for managing holyWisp builds, local dev servers, git worktrees, live edge deployments, service lifecycle, config updates, and telemetry.

## Cross-platform CLI install and auto-update

Install the standalone CLI (`holywisp`) and MCP stdio server (`holywisp-mcp`) on Linux, macOS, or Windows (requires Node.js >= 20):

```sh
# Linux / macOS
curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh
```

```powershell
# Windows (PowerShell)
irm https://raw.githubusercontent.com/Fracital/holyWisp/master/install.ps1 | iex
```

The standalone CLI installs into `~/.holywisp/mcp` (`%USERPROFILE%\.holywisp\mcp` on Windows), writes shell/PowerShell shims in `~/.local/bin` (`%USERPROFILE%\.holywisp\bin` on Windows), verifies GitHub git blob SHA-1 checksums before swapping files atomically, downloads and verifies (`SHA256SUMS`) the native `holywisp` binary (`holywisp-bin` / `holywisp-bin.exe`) for Linux, macOS, and Windows (`--no-binary` skips it), and spawns a detached background update check every 6 hours (`HOLYWISP_NO_AUTO_UPDATE=1` disables it). Run `holywisp update` (`--check`, `--force`, `--source DIR`) or `holywisp version` manually at any time.

## Entry points

- MCP stdio server: native C11 `holywisp mcp` (wrapped by `/home/dev/.local/bin/holywisp-mcp`); there is no Node entry point
- CLI commands:
  - `holywisp list [--json] [--local-only] [--remote-only]`: pm2-style table of local dev/forked holyWisp processes and remote `edge` systemd units with server + per-service uptime, PID, status, restarts, CPU%, and memory MB.
  - `holywisp stats [--json] [--url URL] [--local PORT] [--watch [SEC]]`: live telemetry dashboard matching `https://wisp.baby/live` with edge server + holyWisp uptime, throughput, active sessions/streams, 24h peak, totals, and per-site/per-domain breakdown.
  - `holywisp audit [--lines N] [--action ACT] [--user USER] [--days N] [--json]`: SSH-secured server-side audit log (`/var/log/holywisp/audit.jsonl`, 7-day retention) with server-verified request IP, username, hostname, and desktop.
  - `holywisp anomalies [--since EXPR] [--persist] [--json]`: scan attack/error logs, detect `wisp.baby` influxes/inconsistencies, and flag PSI/IO/CPU/memory/connectivity bogs.
  - `holywisp libs [--no-probe] [--json]`: inspect loaded `.so` modules, ABI symbols, `/proc/<pid>/maps` status, and per-library health endpoints.
  - `holywisp test [--list [proj]] | [<target> [--suite S] [--filter RE] [--worktree DIR] [--accelerate] [--parallel N] [--concurrency N] [--fail-fast] [--json]]`: drive CTest, Cargo, `node --test`, npm/pnpm/vitest/playwright, config tests, or composite suites (`quick`, `core`, `edge`, `apps`, `web`, `mcp`, `all`).
  - `holywisp roblox <search|class|doc|wiki|enum> <arg> [--source all|creator|wiki] [--limit N] [--inherited] [--raw] [--no-cache] [--json]`: pure C11 Roblox Creator Docs, Engine API-Dump, and Community Wiki lookup CLI with SHA-256 disk cache (`~/.cache/holywisp/roblox-docs`).
  - `holywisp mdn <search|doc|compat|interface> <arg> [--json] [--no-cache] [--cache-dir DIR] [--ttl SEC] [--limit N] [--locale LOC]`: pure C11 MDN Web Docs search, page summary, per-feature BCD compatibility lookup, and Web API interface overview with SHA-256 disk caching (see `docs/mdn.md`).
  - `holywisp node-docs <versions|search|get|api|diff> [args] [--version V] [--module M] [--no-cache] [--json]`: version-aware Node.js documentation lookup with SHA-256 disk caching (`~/.cache/holywisp/node-docs/<version>/`).

## Tools (41)

### Backbone and telemetry

- `hw_list`: pm2-style local + edge service table with server + per-service uptime, CPU%, and memory MB.
- `hw_stats`: `wisp.baby`-parity live telemetry plus edge server & holyWisp service uptime.
- `hw_services_list`: catalog of managed repos, build/test/dev/deploy modes, edge units, and hosted services.
- `hw_edge_status`: edge SSH latency, holyWisp version, systemd unit states, enabled sites, and live HTTPS checks.
- `hw_service_control`: start, stop, restart, SIGHUP-reload, or inspect any edge systemd service (`holywisp`, `edge-router`, `cloudflared`, `edge-mail`, `kewl-tunnel`, `kn-coord`, `kn-finder`, `kn-rentd`, or `*.service`). Runs `holywisp -t` before restarting/reloading holyWisp.
- `hw_service_add`, `hw_service_delete`: create/enable or remove edge site configs (`kind: "site"` with `holywisp -t` validation and auto-rollback), edge systemd units (`kind: "systemd"`), or persistent custom project definitions in `~/.config/holywisp-mcp/services.json` (`kind: "registry"`). Core sites/units require `force: true` to delete.
- `hw_edge_reload`: validate `/etc/holywisp/holywisp.conf` and reload/restart `abulxt-edge-wisp.service`.
- `hw_site_toggle`: enable or disable `/etc/holywisp/sites-enabled/<site>.conf`, validate, and reload live.
- `hw_cloak`: list, create, build, run local dev servers, deploy/enable, or delete cloaks (`~/src/cloaks-fracital` <-> `edge:/opt/cloaks-fracital`).
- `hw_domain`: list edge vhost routes, add domains to existing or standalone sites, switch active site frontends (`fracital`, `vibeos`, `wispbaby`, `kewl`, `fg`, `abstract`, `cloak:<domain>`, custom root/proxy), or delete domains with `holywisp -t` validation.
- `hw_linkbot`: inspect mapped `libhw_fracital_bot.so` + `libfracital_bot_features.so` status or trigger SIGHUP/hard reset.
- `hw_libs_health`: inspect `/usr/lib/holywisp/apps/*.so` ABI symbols (`hw_app_module_v1`, `hw_app_health_v1`), live `/proc/<pid>/maps` state, and HTTP health endpoints.
- `hw_audit`, `hw_anomalies`: view the SSH-secured 7-day action audit log (`requestIp`, `user@hostname`, `desktop`) and scan attack/error logs, `wisp.baby` influxes, and PSI/IO/resource bogs.

### Config validation and atomic updates

- `hw_config_test`: validate `edge`, `local`, or `infra` (`~/src/infra/scripts/check-holywisp-configs.sh`) configs and return structured errors.
- `hw_config_read`: list files in `/etc/holywisp/` or read a specific config file (including `/etc/abulxt/holywisp.conf`).
- `hw_config_apply`, `hw_config_edit`, `hw_config_delete`: dry-run stage or atomically write/edit (search-and-replace pairs) or safely delete configs under `/etc/holywisp/` (plus `/etc/abulxt/holywisp.conf` edits) with `.prev` backup, auto-rollback on `holywisp -t` failure, live `SIGHUP` reload, and audit logging. Core configs require `force: true` to delete.

### Build, test, and error diagnostics

- `hw_build`: build a project or `worktreePath` and extract structured GCC/Clang, Rust/Cargo, `tsc`, CMake, and Vite/esbuild errors.
- `hw_test`: run any project's suite (`ctest`, `cargo`, `node --test`, `npm`/`pnpm` scripts, backbone `config-edge`/`edge-smoke`/`libs-health`/`anomalies`, or `powermouse` accelerated native-holywisp mode) with parsed pass/fail counts.
- `hw_test_list`, `hw_test_suite`: auto-discover runnable suites across repos (`browserSuites` included) and execute multi-project or custom `targets[]` suites in parallel with live progress and summary tables.
- `hw_diagnose_error`: parse arbitrary compiler/bundler/config/SSH log text into `{ tool, severity, file, line, col, code, message }`.

### Single-call deploys and callbacks

- `hw_verify`: run local `format -> lint -> prose/changelog -> typecheck -> build -> test` in order. Uses `@sysce/estrogen` (`fmt`, `lint`, `tidy`, `check`) automatically when the binary exposes those subcommands, and falls back to repo npm or make scripts until ready. Supports `steps`, `fix`, `failFast`, `useEstrogen`, and `dryRun`.
- `hw_ship`: run `hw_verify` as a hard local gate first (aborting before deploy on any failure), then run `hw_deploy` (skipping a duplicate build when `verify` already ran `build`), sync and restart `stomp-remote-worker.service` on `edge` for `powermouse` (or `syncRemoteWorker: true`), reload edge via `hw_edge_reload`, and probe live health URLs.
- `hw_deploy`: run `preflight -> build -> test -> config-check -> backup .prev & swap/rsync -> HTTP verify` in one call. Emits MCP `notifications/progress` and `notifications/message` events when `_meta.progressToken` is supplied, and optionally notifies `callbackAgent` via `/home/dev/.local/share/fuck/agy-agents send` or posts JSON to `callbackUrl`. Automatically restores `.prev` if a binary or `.so` health check fails (`autoRollback: true`).
- `hw_deploy_status`, `hw_deploy_list`: inspect running or completed deploy jobs and tail `/tmp/holywisp-mcp/jobs/<jobId>.log`.
- `hw_deploy_rollback`: restore `.prev` for `holywisp`, `powermouse` (`libstomp_edge.so`), `holt` (`libhw_holt.so`), or `fg` (`libhw_flyinggorilla.so`), restart `abulxt-edge-wisp.service`, and verify HTTPS.

### Local dev servers (worktree-safe)

- `hw_dev_start`: start an isolated dev server (`holywisp`, `powermouse`, `vibeos`, `fracital`, `wispbaby`, `static`, or custom `command`) on a free ephemeral `127.0.0.1` port inside any `worktreePath`.
- `hw_dev_stop`, `hw_dev_restart`, `hw_dev_list`, `hw_dev_logs`: manage process-group-isolated dev servers and parse their logs for errors.

### Agentic git worktrees

- `hw_worktree_list`: list worktrees with dirty/conflict counts, ahead/behind, heavy build dir MB usage, active dev servers, and free disk on devbox.
- `hw_worktree_create`: create a worktree cleanly, rejecting `github2` origins and warning when `>= 3` worktrees exist or free disk drops below 25G.
- `hw_worktree_status`: inspect branch, uncommitted changes, rebase/merge conflicts, origin remote, and build dir sizes.
- `hw_worktree_sync`: run `fetch`, `ff`, or `rebase` with explicit conflict reporting.
- `hw_worktree_cleanup`: refuse dirty worktrees unless `force: true`, stop dev servers inside the worktree, remove heavy build dirs (`target/`, `build/`, `dist/`, `.astro/`), prune git metadata, and report freed MB.

### Logs and local runtime control

- `hw_logs`: pull systemd `journalctl` logs over SSH for any edge unit or vhost (`holywisp`, `powermouse`, `vibeos`, `fracital`, `vault`, `wispbaby`, `kewl`, `holt`, `fg`, `snootyrecords`, `krunk`, `kn-coord`, `kn-finder`, `kn-rentd`, `edge-router`, `cloudflared`, `edge-mail`, `pages`, `holyunblocker`, `splash`) or a managed local dev server ID.
- `hw_runtime_api`: query loopback `http://127.0.0.1:<port>/_hw/*` endpoints.

### Roblox documentation and wiki (pure C11, cached)

- `hw_roblox_search`: search official Roblox Creator Documentation (`create.roblox.com/docs/sitemap.1.xml`) and the Community Wiki (`roblox.fandom.com/api.php`) with `source` filter (`all`, `creator`, `wiki`).
- `hw_roblox_class`: look up an Engine class or datatype reference (inheritance chain, properties, methods, events, callbacks, security, serialization, tags, deprecation notes) backed by pinned Roblox-Client-Tracker `API-Dump.json` (`0.751.0.7511598`) and Creator Docs Markdown.
- `hw_roblox_doc`: fetch and summarize a Creator Documentation guide or reference page (`create.roblox.com/docs/<slug>.md`) with title, summary, headings, and body content.
- `hw_roblox_wiki`: search and read a Community Wiki article on `roblox.fandom.com` with title, summary, categories, cleaned plain text, and optional raw wikitext.
- `hw_roblox_enum`: look up an Engine enum and its values (names, numeric values, tags, Creator Docs descriptions) from pinned `API-Dump.json`.

### MDN Web Docs and BCD (pure C11, cached)

- `hw_mdn_search`: search MDN Web Docs via `developer.mozilla.org/api/v1/search` with local SHA-256 disk cache (`~/.cache/holywisp/mdn`).
- `hw_mdn_doc`: fetch and summarize an MDN page (title, description, syntax, properties, methods, examples, and browser compatibility).
- `hw_mdn_compat`: lookup Browser Compatibility Data for a Web API, feature, or member via per-feature BCD endpoints and raw GitHub per-API files (never pulls monolithic `data.json`).
- `hw_mdn_interface`: fetch a Web API interface overview (inheritance chain, constructors, properties, methods, events, and browser compatibility).

### Node.js documentation (version-aware, cached)

- `node_doc_versions`: list available Node.js versions from cached `https://nodejs.org/dist/index.json` (latest stable, latest LTS, active major lines, cached versions on disk).
- `node_doc_search`: full-text search across Node.js API documentation pinned to one or more versions (e.g. `v18.20.4`, `v20.11.1`, `v22`, `latest`, `lts/*`) with SHA-256 disk caching in `~/.cache/holywisp/node-docs/<version>/`.
- `node_doc_get`: fetch a specific Node.js documentation page (e.g. `api/fs.html`, `api/vm.html`) for a given version as cleaned text, raw HTML, or API JSON.
- `node_doc_api_section`: return a structured API summary (classes, methods, properties, events, stability, added/deprecated versions) for one module and version.
- `node_doc_diff`: compare a Node.js module or documentation page between two versions and report added, removed, newly deprecated, stability-changed, and signature-changed APIs.
