# HWPK Google Drive Offload & Loopback `rclone` Serving Bridge

This document describes the end-to-end pipeline for batch-packing archived Roblox places
(`.rbxl`/`.rbxlx`) and community assets into **HWPK v1** super-bundles, offloading them to
Google Drive (`gdrive:holywisp-roblox-archive/packs/`) via user-space `rclone`, and serving
individual places, deduplicated assets, and raw `.hwpk` packs from `holywisp` (`roblox_hwpk`)
with bounded NVMe caching and zero credential leakage.

## Architecture

```
host-bench:~/rbx-archive/data/
        │  hwpk_pack.py (Zstd + SHA-256 CAS + sorted TOC)
        ▼
  *.hwpk + packs_manifest.json
        │  rclone_offload.py push --remote gdrive:holywisp-roblox-archive/packs
        ▼
Google Drive (gdrive:holywisp-roblox-archive/packs/)
        │  rclone_offload.py serve --remote gdrive:holywisp-roblox-archive/packs
        │                          --host 127.0.0.1 --port 18089 --read-only
        ▼
Loopback HTTP/1.1 Range server (127.0.0.1:18089, Basic Auth)
        │  HTTP Range requests (Header 80B + Footer 80B + TOC + single place block)
        ▼
holywisp (`roblox_hwpk on ...;`)
  ├── Local mmap'd `.hwpk` packs (optional)
  ├── Bounded NVMe LRU cache (`cache_max_mb=512` default — safe on 11 GiB free edges)
  ├── Mandatory SHA-256 verification (index + compressed block + decompressed content)
  └── Public/edge routes under `/roblox/hwpk/*` (ready for `wisp.baby`)
```

## 1. User-Space `rclone` Installation (No Sudo)

Official static Linux amd64 `rclone` binary is installed at `~/.local/bin/rclone` on both
`devbox` and `host-bench`.

Credentials live strictly outside git at `~/.config/rclone/rclone.conf` with `0600` permissions
inside a `0700` directory. To generate a fresh template (including an optional `rclone crypt`
overlay):

```bash
python3 tools/rbx-archive/rclone_offload.py setup-gdrive \
  --config ~/.config/rclone/rclone-hwpk.conf
```

> **Note:** Always isolate archive uploads inside `gdrive:holywisp-roblox-archive/packs/`.
> Never touch unrelated folders such as `gdrive:divide-backups/`.

## 2. Batch Packing into HWPK v1 (`hwpk_pack.py`)

```bash
python3 tools/rbx-archive/hwpk_pack.py pack \
  --in ~/rbx-archive/data \
  --in ~/rbx-archive/assets \
  --out ~/rbx-archive/packs \
  --prefix rbx_classic \
  --max-pack-mb 256 \
  --level 9
```

Inspect and verify any pack's Header, Footer, and `index_sha256`:

```bash
python3 tools/rbx-archive/hwpk_pack.py inspect ~/rbx-archive/packs/rbx_classic_0001.hwpk
```

## 3. Offload to Google Drive & Verify (`rclone_offload.py`)

```bash
# Push packs + packs_manifest.json + packs.sha256 with checksum verification
python3 tools/rbx-archive/rclone_offload.py push \
  --src ~/rbx-archive/packs \
  --remote gdrive:holywisp-roblox-archive/packs

# Check remote connectivity, pack count, and total size
python3 tools/rbx-archive/rclone_offload.py status \
  --remote gdrive:holywisp-roblox-archive/packs
```

## 4. Private Loopback `rclone serve http`

`rclone_offload.py serve` enforces loopback-only binding (`127.0.0.1` or `[::1]`), `--read-only`,
and Basic Auth passed via `RCLONE_USER`/`RCLONE_PASS` environment variables (never visible in
`/proc/<pid>/cmdline`):

```bash
export HW_RCLONE_PASS="$(openssl rand -hex 24)"
python3 tools/rbx-archive/rclone_offload.py serve \
  --remote gdrive:holywisp-roblox-archive/packs \
  --host 127.0.0.1 \
  --port 18089 \
  --user hwpk \
  --pass-env HW_RCLONE_PASS
```

## 5. `holywisp` Configuration (`roblox_hwpk` Directive)

Ready for `wisp.baby` exposure inside any `server { ... }` block:

```nginx
server {
    listen 8080;
    server_name wisp.baby;

    roblox_hwpk on
        remote=http://127.0.0.1:18089/
        cache_dir=/var/cache/holywisp/hwpk
        cache_max_mb=512
        allow_cidr=127.0.0.1/32,10.0.0.0/8;
}
```

Sensitive credentials (`HW_HWPK_REMOTE_USER`, `HW_HWPK_REMOTE_PASS`, `HW_HWPK_HMAC_SECRET`)
should be supplied via environment variables rather than inline config files.

### Endpoints

| Route | Purpose | Guard / Caching |
|---|---|---|
| `GET /roblox/hwpk/health` | JSON status, pack/place/asset counts, NVMe LRU stats | Never leaks credentials or secrets |
| `GET /roblox/hwpk/index` | Paginated JSON catalog of mounted packs & places (`?limit=&offset=`) | Read-only |
| `GET /roblox/hwpk/place/<id>` | Extracts & streams a single place (mmap or HTTP `Range`) | Block + content SHA-256 verified, NVMe LRU cached |
| `GET /roblox/hwpk/asset/<sha256>` | Extracts & streams a TOC asset or CAS blob | Immutable `ETag`, SHA-256 verified, NVMe LRU cached |
| `GET /roblox/hwpk/pack/<name>` | Raw `.hwpk` pack download with HTTP `Range` (`206`/`416`) | Strict filename check + optional `allow_cidr` / HMAC-SHA256 `?token=<hex>&exp=<sec>` |
