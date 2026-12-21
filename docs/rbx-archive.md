# Archive.org Roblox Place Harvest Pipeline

This document describes the `archive.org` harvest pipeline for Roblox place files (`.rbxl`, `.rbxlx`, `.rbxm`), implemented in `tools/rbx-archive/harvest.py` (Python 3.13+, stdlib-only) and indexed in `tools/rbx-archive/manifest.jsonl`.

## Sources

| Source | IA Identifier / Pattern | Cataloged Files | Cataloged Size (GB) | Downloaded & SHA-256 Verified | Verified Size (GB) | Notes |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| Bulk archive | `roblox-rbxlx-bulk-archive` | 60,662 | 442.659 | 2,026 *(priority subset; remaining 58,636 running detached)* | 15.038 | 99% saveinstances; priority subset covers `uncopylocked\|classic\|legacy\|original\|alpha\|beta\|v1\|backup` |
| esz's Place Archive v2.4.3 | `eszs-roblox-place-archive-v-2.4.3` | 10,296 | 72.534 | 10,296 | 72.534 | 1.760 GB `.7z` (`sha256=190cbd392bf4e32016f00783fc52887a213e8afb706a0278eab6f33052d5eb76`), fully extracted via `7z`; rows include `esz_title` |
| Individual place items | `roblox-place-<placeId>` | 570 | 19.891 | 570 | 19.891 | IA `identifier:roblox-place-*` returns 572 items: 570 numeric `roblox-place-<placeId>` items (all indexed with `ia_title` from `metadata.title`) plus 2 non-place collection items (`roblox-place-2025-2026`, `roblox-place-collection-1`) |
| **Total** | **3 sources** | **71,528** | **535.083** | **12,892** | **107.462** | **0 failures** |

## Manifest Schema (`tools/rbx-archive/manifest.jsonl`)

Each line is a JSON object keyed uniquely by `(item, item_path)`:

- `item`: Archive.org item identifier.
- `item_path`: Path inside the item (for `eszs`, `<archive.7z>!/<relative/path>`).
- `name`: Basename of the place file.
- `bytes`: File size in bytes.
- `kind`: One of `uncopylocked`, `recovered`, `backup`, `alpha`, `beta`, `classic`, `legacy`, `original`, `versioned`, `saveinstance`.
- `year`: Extracted 4-digit year (`2006`–`2026`) or `null`.
- `version_tag`: Extracted version/build tag (e.g. `v1.4`, `2008 Christmas Version`, `Alpha`) or `null`.
- `place_id_guess`: Numeric Roblox place ID (exact for `roblox-place-<placeId>`, regex-extracted otherwise) or `null`.
- `url`: Direct `https://archive.org/download/...` URL.
- `sha256`: Lowercase hex SHA-256 of the downloaded/extracted file, or `null` if not yet downloaded.
- `ia_title` *(optional)*: Archive.org item `metadata.title` for `roblox-place-<placeId>` items.
- `esz_title` *(optional)*: Cleaned canonical place title for `eszs-roblox-place-archive-v-2.4.3` members.
- `download_error` *(optional)*: Present only if a download failed after retries.

## Counts by Kind

| Kind | Files | Size (GB) |
| --- | ---: | ---: |
| `saveinstance` | 64,783 | 462.520 |
| `uncopylocked` | 2,710 | 42.543 |
| `versioned` | 2,391 | 17.125 |
| `classic` | 499 | 4.014 |
| `beta` | 414 | 3.088 |
| `original` | 377 | 2.549 |
| `alpha` | 247 | 1.736 |
| `legacy` | 76 | 1.297 |
| `recovered` | 23 | 0.151 |
| `backup` | 8 | 0.059 |
| **Total** | **71,528** | **535.083** |

## Counts by Year

| Year | Files |
| --- | ---: |
| 2006 | 2,517 |
| 2007 | 975 |
| 2008 | 3,061 |
| 2009 | 1,581 |
| 2010 | 771 |
| 2011 | 803 |
| 2012 | 3,168 |
| 2013 | 484 |
| 2014 | 533 |
| 2015 | 526 |
| 2016 | 334 |
| 2017 | 252 |
| 2018 | 162 |
| 2019 | 44 |
| 2020 | 29 |
| 2021 | 32 |
| 2022 | 9 |
| 2023 | 13 |
| 2024 | 9 |
| 2025 | 4 |
| 2026 | 3 |
| `unknown` | 56,218 |
| **Total** | **71,528** |

## Download & Storage Procedure (`host-bench`)

All place-file downloads target **`host-bench:~/rbx-archive/data`** (never devbox). On `host-bench`, `/home` has ~1.1 TB available after extracting `eszs` (72.53 GB) and downloading the full priority batch (34.93 GB).

Observed sustained throughput from `host-bench` to Archive.org at `concurrency=6`: **15.25 MB/s** across 2,531 priority files (33.27 GB in 36m26s, 0 rate-limit errors).

### 1. Enumerate metadata (resumable)

```bash
python3 tools/rbx-archive/harvest.py enumerate --concurrency 4
python3 tools/rbx-archive/harvest.py backfill-titles
```

### 2. Download, extract, and index `eszs` on `host-bench`

```bash
ssh host-bench 'python3 ~/rbx-archive/harvest.py \
  --manifest ~/rbx-archive/eszs-manifest.jsonl \
  download-eszs --dest ~/rbx-archive/data'
```

`download-eszs` verifies the 1.760 GB `.7z` size, computes its SHA-256, checks disk headroom (`>= 10 GiB` safety margin) via `7z l -slt`, extracts with `7z x -y`, and hashes every `.rbxl`/`.rbxlx`/`.rbxm` member.

### 3. Download priority set or full bulk archive with SHA-256 ledger

```bash
# Priority set (roblox-place-* + priority-bulk):
ssh host-bench 'python3 ~/rbx-archive/harvest.py \
  --manifest ~/rbx-archive/manifest.jsonl \
  download --dest ~/rbx-archive/data \
  --source all-priority --concurrency 6 \
  --sha256-ledger ~/rbx-archive/sha256.jsonl'

# Detached full-bulk continuation (remaining 58,636 files, 427.62 GB):
ssh host-bench 'nohup python3 ~/rbx-archive/harvest.py \
  --manifest ~/rbx-archive/manifest.jsonl \
  download --dest ~/rbx-archive/data \
  --source all --concurrency 6 \
  --sha256-ledger ~/rbx-archive/sha256.jsonl \
  > ~/rbx-archive/bulk-download.log 2>&1 < /dev/null &'
```

Download ordering for `--source all` prioritizes:
1. `roblox-place-*` (Tier 0)
2. `uncopylocked` (Tier 1)
3. Classic 2006–2016 + priority kinds (`classic`, `legacy`, `original`, `alpha`, `beta`, `backup`, `v1`) (Tier 2)
4. Multi-variant / `versioned` files (Tier 3)
5. Remaining bulk `saveinstance` files (Tier 4)

### 4. Resume & sync instructions

- **Resume downloads**: Re-run the exact `download` command above. Every completed file on disk with matching byte size is skipped; partial `.part` files resume via HTTP `Range` headers; HTTP `429`/`5xx` and transient network errors retry with exponential backoff + jitter (respecting `Retry-After`).
- **SHA-256 ledger**: `host-bench:~/rbx-archive/sha256.jsonl` is an append-only resumable JSONL ledger (`{item, item_path, bytes, sha256, ts}`) seeded with 12,892 entries and appended continuously as the detached bulk download progresses.
- **Sync back to devbox**:
  ```bash
  ssh host-bench 'python3 ~/rbx-archive/harvest.py \
    --manifest ~/rbx-archive/manifest.jsonl \
    sync-ledger --ledger ~/rbx-archive/sha256.jsonl'
  scp host-bench:~/rbx-archive/manifest.jsonl tools/rbx-archive/manifest.jsonl
  ```
- **Check live progress on `host-bench`**:
  ```bash
  ssh host-bench 'tail -n 10 ~/rbx-archive/bulk-download.log; wc -l ~/rbx-archive/sha256.jsonl'
  ```

## Failure List

**0 failures** across all 12,892 downloaded/extracted files (`failure_count: 0`). Any future download failure during the detached bulk run is recorded in the manifest row's `download_error` field without aborting the batch and will be retried on the next resume.
