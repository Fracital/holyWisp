# Roblox Stack Production Readiness & Operations Guide

This runbook documents production hardening for the holyWisp Roblox stack (`roblox_health`,
`rcc_rooms`, `roblox_accounts`, `roblox_archive`, `roblox_catalog`, `roblox_market`,
`roblox_hwpk`, `roblox_portal`, `roblox_web`, and `captcha_app`): deep readiness probing,
Prometheus telemetry, security headers, rate-limit tuning, backup/rollback procedures, and
alerting thresholds.

---

## 1. Deep Readiness Probe (`GET /roblox/healthz`)

Implemented in `src/apps/roblox_health.h` and `src/apps/roblox_health.c` (`use roblox_health;`).

`GET /roblox/healthz` (and `HEAD /roblox/healthz`) performs a live readiness check across five
critical subsystems and returns `application/json` with `Cache-Control: no-store`:

| Subsystem | Check Performed | Ready Condition | Degraded Reason(s) |
| --- | --- | --- | --- |
| `postgres` | Executes `SELECT 1` on `host->pg` and reads pool stats | Query succeeds (`rc == 0`) | `not_configured`, `query_failed` |
| `rcc_rooms` | Reads live room/player counts vs configured `max_rooms` | `capacity > 0 && active < capacity` | `zero_capacity`, `at_capacity`, `probe_failed` |
| `roblox_archive` | Checks live archive probe or non-empty catalog (`games.json` / `manifest.jsonl`) | Catalog loaded (`st_size > 2` or live probe returns `1`) | `catalog_not_loaded`, `probe_failed` |
| `webclient_wasm` | `stat()` + reads first 4 bytes of `WebClient.wasm` | Regular file, `>= 8` bytes, valid `\0asm` magic | `not_configured`, `missing`, `unreadable`, `invalid_wasm` |
| `hwpk_remote` | Validates `hwpk_remote` / `HW_HWPK_REMOTE_URL` syntax | Non-empty `http://` or `https://` URL with host | `not_configured`, `invalid_url` |

- **HTTP `200 OK`**: all 5 subsystems are ready (`"status":"ready","ready":true,"failing":[]`).
- **HTTP `503 Service Unavailable`**: one or more subsystems failed (`"status":"degraded","ready":false,"failing":[...]`).
- **Zero Secret Leaks**: raw libpq error strings, DSNs, `HW_HWPK_REMOTE_URL` (which may carry
  embedded credentials), `HW_HWPK_REMOTE_PASS`, `HW_HWPK_HMAC_SECRET`, and local filesystem paths
  are **never** emitted in JSON responses or logs.

### Configuration Keys & Environment Variables

| Directive Key (`use roblox_health ...;`) | Environment Override | Default | Description |
| --- | --- | --- | --- |
| `max_rooms=<N>` | `HW_ROBLOX_HEALTH_MAX_ROOMS` | `128` | `rcc_rooms` capacity threshold (`active >= max_rooms` marks degraded). |
| `wasm_path=<path>` | `HW_ROBLOX_WASM_PATH` | `<cdn_dir>/WebClient.wasm` or `WebClient.wasm` | Path to `WebClient.wasm` verified on disk. |
| `cdn_dir=<path>` | `HW_ROBLOX_PORTAL_CDN_DIR` | `""` | Fallback directory used to locate `WebClient.wasm` when `wasm_path` is unset. |
| `archive_games=<path>` | `HW_ARCHIVE_GAMES` | `tools/rbx-archive/games.json` | Primary archive catalog file checked when no live probe is registered. |
| `archive_manifest=<path>` | `HW_ARCHIVE_MANIFEST` | `tools/rbx-archive/manifest.jsonl` | Secondary archive manifest file checked if `archive_games` is absent. |
| `hwpk_remote=<url>` | `HW_HWPK_REMOTE_URL` | `""` | Loopback `rclone serve http` remote URL (scheme validated only; never echoed). |

`SIGHUP` triggers `on_reload`, re-reading environment variables without dropping active tunnels.

---

## 2. Prometheus Metrics (`GET /roblox/metrics`)

Served as `Content-Type: text/plain; version=0.0.4; charset=utf-8` with `Cache-Control: no-store`.
All counters use lock-free `_Atomic uint64_t` increments safe from any worker thread.

| Metric | Type | Description |
| --- | --- | --- |
| `roblox_active_rooms` | `gauge` | Current number of active RCC game rooms. |
| `roblox_active_players` | `gauge` | Current number of connected players across all rooms. |
| `roblox_place_cache_hits_total` | `counter` | Total NVMe/memory place cache hits (`roblox_hwpk`). |
| `roblox_place_cache_misses_total` | `counter` | Total NVMe/memory place cache misses (`roblox_hwpk`). |
| `roblox_auth_rejects_total` | `counter` | Total rejected Roblox authentication attempts (`roblox_accounts` / `estrogen_gate`). |
| `roblox_captcha_rejects_total` | `counter` | Total rejected captcha challenges (`captcha_app`). |
| `roblox_http_5xx_total` | `counter` | Total HTTP 5xx responses emitted by the Roblox stack. |
| `roblox_uptime_seconds` | `gauge` | Monotonic seconds since `roblox_health` initialized. |

### Prometheus Scrape Config Example

Restrict `/roblox/metrics` and `/roblox/healthz` at the edge proxy to loopback / internal
monitoring CIDRs (`127.0.0.1/32`, `10.0.0.0/8`):

```yaml
scrape_configs:
  - job_name: holywisp_roblox
    metrics_path: /roblox/metrics
    scrape_interval: 15s
    scrape_timeout: 5s
    static_configs:
      - targets: ["127.0.0.1:8443"]
```

---

## 3. Production Security Headers Profile

Every HTTPS response on the Roblox vhost (`roblox.int.eli.gift` / `wisp.baby`) must ship the
following baseline security headers. The HTML shell and WASM loader require cross-origin
isolation (`COOP` + `COEP`) so browsers expose `SharedArrayBuffer` for Emscripten `WebClient.wasm`
pthreads.

### Required Headers

```nginx
# Transport security (2 years, subdomains, preload-ready; HTTPS only)
add_header Strict-Transport-Security "max-age=63072000; includeSubDomains; preload" always;

# Cross-Origin Isolation (mandatory for WebClient.wasm SharedArrayBuffer / pthreads)
add_header Cross-Origin-Opener-Policy "same-origin" always;
add_header Cross-Origin-Embedder-Policy "require-corp" always;
add_header Cross-Origin-Resource-Policy "same-origin" always;

# Content sniffing & referrer leakage prevention
add_header X-Content-Type-Options "nosniff" always;
add_header Referrer-Policy "no-referrer" always;

# Strict CSP permitting same-origin assets, WASM compilation, and WebSocket/WebTransport relay
add_header Content-Security-Policy "default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; worker-src 'self' blob:; connect-src 'self' ws: wss: https://*.rbxcdn.com https://*.roblox.com; img-src 'self' data: blob: https://*.rbxcdn.com https://*.roblox.com; style-src 'self' 'unsafe-inline'; font-src 'self'; object-src 'none'; base-uri 'self'; frame-ancestors 'none'; form-action 'self'" always;
```

### Header Notes

- **`COOP` + `COEP`**: Verify `window.crossOriginIsolated === true` in browser DevTools on
  `/games/<id>`. Every subresource fetched by the shell (including `/_astro/*`, `WasmLoader.js`,
  `WebClient.wasm`, and `/stomp/up/cdn/*`) must carry `Cross-Origin-Resource-Policy: same-origin`
  (or `cross-origin` for explicitly CORS-enabled CDN assets) so COEP does not block it.
- **`'wasm-unsafe-eval'`**: Required by Chromium/Firefox/Safari to compile `WebClient.wasm`
  via `WebAssembly.instantiateStreaming()` without opening `'unsafe-eval'` for JavaScript.
- **No credential forwarding**: `roblox_web` strips `Cookie`, `Authorization`, and
  `Proxy-Authorization` on all upstream STomp rewrite rules; session cookies (`hw_roblox_sid`,
  `__estrogen_fw`) remain `HttpOnly; Secure; SameSite=Lax; Path=/`.
- **Health/Metrics endpoints**: `/roblox/healthz` and `/roblox/metrics` emit
  `Cache-Control: no-store`, `X-Content-Type-Options: nosniff`, and `Referrer-Policy: no-referrer`
  directly from `roblox_health.c`.

---

## 4. Rate-Limit & Capacity Tuning

Configure limits in `holywisp.conf` and per-module directives so a single abusive client cannot
exhaust file descriptors, Postgres connections, NVMe cache, or RCC room slots:

| Layer | Parameter | Recommended Production Value | Rationale |
| --- | --- | --- | --- |
| Edge HTTP / WS | `connections-limit-per-ip` | `60` / `60s` window | Absorbs multi-asset page loads + WS reconnects while throttling floods (HTTP 429). |
| Edge HTTP / WS | `max-concurrent-connections-per-ip` | `24` | Allows parallel browser tabs + game WS without exhausting worker FDs. |
| Edge Wisp Relay | `server-queue-max` | `256 MiB` (<= 25% of cgroup `memory.max`) | Prevents OOM kills under slow-client backpressure. |
| `rcc_rooms` | `HW_ROBLOX_HEALTH_MAX_ROOMS` | `128` (default) | Cap active rooms per node; trigger autoscaling/failover at 80% (`>= 102`). |
| `rcc_rooms` | `max_players` | `1024` (default `HW_RCC_DEFAULT_MAX_PLAYERS`) | Bounds per-worker broadcast fan-out and slab memory. |
| `roblox_accounts` | Login / session creation rate | `10 req/min` per IP (`estrogen_gate` + `captcha_app`) | Stops credential stuffing and session table bloat. |
| `captcha_app` | Challenge solve rate | `20 req/min` per IP; 1-time token TTL `120s` | Blocks automated solver farms while tolerating legitimate retries. |
| `roblox_hwpk` | `cache_max_mb` | `512` (11 GiB free edges) to `4096` (dedicated NVMe) | Bounds local disk usage via LRU eviction; mandatory SHA-256 verification. |
| `roblox_hwpk` | `allow_cidr` | `127.0.0.1/32,10.0.0.0/8` (or edge subnet) | Prevents unauthenticated public scraping of raw `.hwpk` packs. |
| Postgres pool | `max_conns` | `16`–`32` per `holywisp` process | Keeps Postgres `max_connections` headroom for migrations and `pg_dump`. |

---

## 5. Backup & Rollback Runbook

### 5.1 Daily Backups

1. **Postgres (`roblox_accounts`, `roblox_catalog`, `roblox_market`, `roblox_archive_*`)**:
   ```bash
   umask 077
   pg_dump --format=custom --compress=6 --no-owner \
     --file="/var/backups/holywisp/roblox-$(date -u +%Y%m%dT%H%M%SZ).dump" \
     "$DATABASE_URL"
   ```
   Retain 7 daily + 4 weekly dumps encrypted at rest outside the webroot. Test restore weekly into
   a staging database (`pg_restore --clean --if-exists -d roblox_staging <dump>`).
2. **HWPK Archive Packs (`gdrive:holywisp-roblox-archive/packs/`)**:
   Verify remote integrity and `packs.sha256` before any pack rotation:
   ```bash
   python3 tools/rbx-archive/rclone_offload.py status \
     --remote gdrive:holywisp-roblox-archive/packs
   ```
   Never touch unrelated Drive directories (e.g., `gdrive:divide-backups/`).
3. **Immutable Release Artifacts**:
   Pin `holywisp` binary SHA-256, `WebClient.wasm` SHA-256, and `tools/roblox-astro/dist` tarball
   per release tag so rollbacks do not require rebuilding.

### 5.2 Zero-Downtime Deploy & Rollback Procedure

holyWisp supports connection draining via `drain-timeout-s = 30` (see `docs/operations.md`).

1. **Pre-flight**: verify new binary passes `holywisp --config /etc/holywisp/holywisp.conf --check-config`.
2. **Blue/Green Cutover**:
   ```bash
   systemctl kill -s TERM holywisp@blue   # closes listeners immediately, drains active rooms <= 30s
   systemctl start holywisp@green         # binds port immediately with new release
   ```
3. **Post-cutover Verification (within 30s)**:
   ```bash
   curl -fsS http://127.0.0.1:8443/roblox/healthz
   curl -fsS http://127.0.0.1:8443/roblox/metrics | grep -E '^roblox_'
   ```
   Confirm HTTP `200`, `"ready":true`, and `"failing":[]`.
4. **Immediate Rollback** (if `/roblox/healthz` returns `503` for > 30s or `roblox_http_5xx_total`
   spikes):
   ```bash
   systemctl kill -s TERM holywisp@green
   systemctl start holywisp@blue          # previous known-good binary + Astro dist + WebClient.wasm
   ```
   If a Postgres schema migration caused the regression, restore the pre-deploy custom dump:
   ```bash
   pg_restore --clean --if-exists --single-transaction -d "$DATABASE_URL" \
     /var/backups/holywisp/roblox-<pre-deploy>.dump
   ```

---

## 6. Alert Thresholds

| Alert Name | Expression / Condition | Severity | For | Action |
| --- | --- | --- | --- | --- |
| `RobloxHealthzDegraded` | HTTP probe `GET /roblox/healthz` != `200` | **Critical** | `30s` | Inspect `failing` array in JSON; remove node from LB pool; check Postgres/WASM/HWPK. |
| `RobloxRoomsNearCapacity` | `roblox_active_rooms / max_rooms > 0.85` | **Warning** | `2m` | Scale out additional `rcc_rooms` node or raise `max_rooms` if CPU/RAM allow. |
| `RobloxRoomsSaturated` | `roblox_active_rooms >= max_rooms` | **Critical** | `1m` | New room joins will fail and `/roblox/healthz` will return `503`; add capacity immediately. |
| `RobloxPlaceCacheHitRatioLow` | `rate(roblox_place_cache_hits_total[5m]) / (rate(roblox_place_cache_hits_total[5m]) + rate(roblox_place_cache_misses_total[5m])) < 0.70` | **Warning** | `10m` | Check `roblox_hwpk` NVMe `cache_max_mb` thrashing or loopback `rclone serve http` latency. |
| `RobloxAuthRejectSpike` | `rate(roblox_auth_rejects_total[5m]) > 5` | **Warning** | `5m` | Check for credential stuffing or expired `.ROBLOSECURITY` / session secret rotation. |
| `RobloxCaptchaRejectSpike` | `rate(roblox_captcha_rejects_total[5m]) > 10` | **Warning** | `5m` | Check for automated bot wave or client clock/token mismatch in `captcha_app`. |
| `RobloxHttp5xxBurn` | `rate(roblox_http_5xx_total[5m]) > 0.5` | **Critical** | `2m` | Inspect `holywisp` error logs and `/roblox/healthz`; prepare rollback if post-deploy. |
| `RobloxProcessRestarted` | `roblox_uptime_seconds < 60` | **Warning** | `0m` | Check crash report (`journalctl -u holywisp`) and `worker-watchdog-s` logs. |
| `HolyWispWorkerLoopStalled` | `/stats` `liveness.workerLoopAgeMaxMs > 5000` | **Critical** | `15s` | Worker thread wedged; `worker-watchdog-s` will abort with stack trace (`docs/operations.md`). |
| `HolyWispCgroupMemoryHigh` | `/stats` `memory.cgroupBytes / memory.cgroupMaxBytes > 0.80` | **Warning** | `5m` | Check `server-queue-max`, `rcc_rooms` player count, and `roblox_hwpk` mmap footprint. |
