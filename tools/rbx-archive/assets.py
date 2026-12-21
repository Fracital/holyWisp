#!/usr/bin/env python3
"""Archive.org Roblox asset, legacy client, Studio, and source harvest pipeline.

Stdlib-only (Python 3.10+). Supports:
  - `enumerate`: builds `tools/rbx-archive/assets.jsonl` from the 6 core IA items
    (`roblox-studio-textures`, `ROBLOX20072013`, `studio-2013-archive`, `dynablocks`,
    `roblox-2009-client`, `2019-2020-roblox-client`) plus the top 200 Roblox
    `mediatype:image` items (covers/thumbnails).
  - `download`: resumable, rate-limit-tolerant downloader for the high-value subset
    into a target directory (e.g. `~/rbx-archive/assets` on host-bench), preserving
    >= 10 GiB free disk space.
  - `hunt`: probes Archive.org for leaked Roblox engine source and CoreScripts,
    including remote ZIP central-directory inspection via HTTP Range requests.
  - `stats`: prints category/item/era inventory counts and sizes from `assets.jsonl`.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
import random
import re
import shutil
import struct
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from collections import Counter, defaultdict
from pathlib import Path
from typing import Any

USER_AGENT = "holyWisp-rbx-archive/1.0 (+https://github.com/MercuryWorkshop/wisp-protocol)"

CORE_ITEMS = [
    "roblox-studio-textures",
    "ROBLOX20072013",
    "studio-2013-archive",
    "dynablocks",
    "roblox-2009-client",
    "2019-2020-roblox-client",
]

META_SKIP_SUFFIXES = (
    "_files.xml",
    "_meta.xml",
    "_meta.sqlite",
    "_reviews.xml",
    "_archive.torrent",
)

IMAGE_EXTS = (".png", ".jpg", ".jpeg", ".gif", ".webp", ".bmp", ".ico", ".dds", ".tga")
ARCHIVE_EXTS = (".zip", ".7z", ".rar", ".exe", ".msi", ".tar.gz", ".tgz")

MAX_RETRIES = 6
DEFAULT_TIMEOUT = 45
DOWNLOAD_TIMEOUT = 180
MIN_FREE_BYTES = 10 * 1024 * 1024 * 1024  # Keep >= 10 GiB free
MAX_IMAGE_FILE_BYTES = 10 * 1024 * 1024  # 10 MiB cap for individual cover/image downloads

YEAR_RE = re.compile(r"(?<!\d)(20(?:0[4-9]|1\d|2[0-6]))(?!\d)")
YEAR_RANGE_RE = re.compile(r"(?<!\d)(20(?:0[4-9]|1\d|2[0-6]))\s*[-–]\s*(20(?:0[4-9]|1\d|2[0-6]))(?!\d)")


def ia_download_url(item: str, filename: str) -> str:
    quoted = urllib.parse.quote(filename, safe="/")
    return f"https://archive.org/download/{urllib.parse.quote(item, safe='')}/{quoted}"


def http_get_json(url: str, timeout: int = DEFAULT_TIMEOUT) -> dict[str, Any]:
    last_err: Exception | None = None
    for attempt in range(MAX_RETRIES):
        req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
        try:
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                return json.loads(resp.read().decode("utf-8", "replace"))
        except urllib.error.HTTPError as e:
            last_err = e
            if e.code in (429, 500, 502, 503, 504):
                sleep_s = min(30.0, (1.8 ** attempt) + random.uniform(0.1, 0.8))
                time.sleep(sleep_s)
                continue
            raise
        except (urllib.error.URLError, TimeoutError, OSError) as e:
            last_err = e
            sleep_s = min(20.0, (1.6 ** attempt) + random.uniform(0.1, 0.7))
            time.sleep(sleep_s)
    raise RuntimeError(f"Failed GET {url}: {last_err}")


def fetch_item_metadata(item: str) -> dict[str, Any]:
    return http_get_json(f"https://archive.org/metadata/{urllib.parse.quote(item, safe='')}")


def ia_advanced_search(
    query: str,
    rows: int = 100,
    page: int = 1,
    sort: str = "downloads desc",
    fields: list[str] | None = None,
) -> dict[str, Any]:
    fl = fields or ["identifier", "title", "mediatype", "item_size", "downloads", "date"]
    params = urllib.parse.urlencode(
        {
            "q": query,
            "fl[]": fl,
            "sort[]": sort,
            "rows": rows,
            "page": page,
            "output": "json",
        },
        doseq=True,
    )
    return http_get_json(f"https://archive.org/advancedsearch.php?{params}")


def infer_era(text: str, default: str = "unknown") -> str:
    m_range = YEAR_RANGE_RE.search(text)
    if m_range:
        return f"{m_range.group(1)}-{m_range.group(2)}"
    m_year = YEAR_RE.search(text)
    if m_year:
        return m_year.group(1)
    low = text.lower()
    if "0.3.368" in low or "0.3.488" in low or "0.3.503" in low or "0.3.562" in low or "0.3.631" in low or "0.3.634" in low or "0.3.676" in low:
        return "2007"
    if "0.3.696" in low or "0.3.699" in low or "0.3.719" in low or "0.3.764" in low or "0.3.783" in low or "0.3.807" in low or "0.3.809" in low or "0.4.2" in low:
        return "2008"
    return default


def is_meta_file(name: str) -> bool:
    low = name.lower()
    if any(low.endswith(suf) for suf in META_SKIP_SUFFIXES):
        return True
    if low.endswith(".xml") and "/" not in name and ("_files" in low or "_meta" in low or "_reviews" in low):
        return True
    return False


def enumerate_core_item(item: str) -> list[dict[str, Any]]:
    meta = fetch_item_metadata(item)
    files = meta.get("files", [])
    rows: list[dict[str, Any]] = []

    for f in files:
        name = str(f.get("name", ""))
        if not name or is_meta_file(name):
            continue
        low = name.lower()
        size = int(f.get("size") or 0)
        fmt = str(f.get("format") or "Unknown")
        source = str(f.get("source") or "")

        if item == "roblox-studio-textures":
            if low == "__ia_thumb.jpg" or fmt == "Item Tile":
                kind = "cover"
            elif low.endswith(IMAGE_EXTS):
                # Skip IA-generated derivative thumbnails of individual PNGs if any
                if source == "derivative" and low.endswith("_thumb.jpg"):
                    continue
                kind = "texture"
            else:
                continue
            era = "2013-2020"

        elif item == "ROBLOX20072013":
            if low == "__ia_thumb.jpg" or fmt == "Item Tile":
                kind = "cover"
                era = "2007-2013"
            elif low.endswith(ARCHIVE_EXTS):
                kind = "client"
                era = infer_era(name, default="2007-2013")
            else:
                continue

        elif item == "studio-2013-archive":
            if low == "__ia_thumb.jpg" or fmt == "Item Tile":
                kind = "cover"
            elif low.endswith(".lua"):
                kind = "lua_source"
            elif low.endswith(IMAGE_EXTS):
                if source == "derivative" and low.endswith("_thumb.jpg"):
                    continue
                kind = "texture"
            else:
                if source == "derivative":
                    continue
                kind = "studio"
            era = "2013"

        elif item == "dynablocks":
            if low == "__ia_thumb.jpg" or fmt == "Item Tile":
                kind = "cover"
            else:
                if source == "derivative":
                    continue
                kind = "client"
            era = "2004"

        elif item == "roblox-2009-client":
            if low == "__ia_thumb.jpg" or fmt == "Item Tile":
                kind = "cover"
            else:
                if source == "derivative":
                    continue
                kind = "client"
            era = "2009"

        elif item == "2019-2020-roblox-client":
            if low == "__ia_thumb.jpg" or fmt == "Item Tile":
                kind = "cover"
            elif low.endswith(ARCHIVE_EXTS):
                kind = "client"
            else:
                continue
            era = "2015-2020"

        else:
            continue

        rows.append(
            {
                "kind": kind,
                "name": name,
                "item": item,
                "bytes": size,
                "format": fmt,
                "url": ia_download_url(item, name),
                "era": era,
            }
        )

    return rows


def pick_primary_image_file(item: str, title: str, item_date: str) -> dict[str, Any] | None:
    try:
        meta = fetch_item_metadata(item)
    except Exception:
        return None
    files = meta.get("files", [])
    orig_imgs = []
    thumb = None
    for f in files:
        name = str(f.get("name", ""))
        if not name or is_meta_file(name):
            continue
        low = name.lower()
        size = int(f.get("size") or 0)
        fmt = str(f.get("format") or "Unknown")
        source = str(f.get("source") or "")
        if low == "__ia_thumb.jpg" or fmt == "Item Tile":
            thumb = (name, size, fmt)
            continue
        if source == "original" and low.endswith(IMAGE_EXTS) and 0 < size <= MAX_IMAGE_FILE_BYTES:
            orig_imgs.append((name, size, fmt))

    chosen = None
    if orig_imgs:
        # Prefer cover/thumb/logo/png/jpg
        orig_imgs.sort(key=lambda x: (0 if any(k in x[0].lower() for k in ("cover", "thumb", "logo", "icon")) else 1, x[1]))
        chosen = orig_imgs[0]
    elif thumb:
        chosen = thumb
    else:
        return None

    name, size, fmt = chosen
    combined = f"{item} {title} {name}"
    low_comb = combined.lower()
    kind = "cover" if any(k in low_comb for k in ("cover", "thumb", "logo", "icon", "banner", "tile")) or name == "__ia_thumb.jpg" else "image"
    era = infer_era(f"{title} {item_date} {name}", default="unknown")
    return {
        "kind": kind,
        "name": name,
        "item": item,
        "bytes": size,
        "format": fmt,
        "url": ia_download_url(item, name),
        "era": era,
    }


def enumerate_top_images(limit: int = 200, workers: int = 8) -> tuple[int, list[dict[str, Any]]]:
    # Query roblox AND mediatype:image and collect the top `limit` genuine Roblox items
    selected: list[dict[str, Any]] = []
    seen_ids: set[str] = set()
    total_found = 0
    page = 1
    while len(selected) < limit and page <= 10:
        res = ia_advanced_search("roblox AND mediatype:image", rows=100, page=page)
        if page == 1:
            total_found = int(res.get("response", {}).get("numFound", 0))
        docs = res.get("response", {}).get("docs", [])
        if not docs:
            break
        for d in docs:
            ident = str(d.get("identifier") or "")
            title = str(d.get("title") or "")
            if not ident or ident in seen_ids or ident in CORE_ITEMS:
                continue
            # Filter to genuine Roblox image items (roblox/rbx in identifier or title)
            comb = f"{ident} {title}".lower()
            if "roblox" not in comb and "rbx" not in comb:
                continue
            seen_ids.add(ident)
            selected.append(d)
            if len(selected) >= limit:
                break
        page += 1

    rows: list[dict[str, Any]] = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as ex:
        futs = [
            ex.submit(
                pick_primary_image_file,
                str(d.get("identifier", "")),
                str(d.get("title", "")),
                str(d.get("date", "")),
            )
            for d in selected
        ]
        for fut in concurrent.futures.as_completed(futs):
            row = fut.result()
            if row:
                rows.append(row)

    rows.sort(key=lambda r: (r["item"], r["name"]))
    return total_found, rows


CLOTHING_QUERIES = [
    "roblox AND catalog",
    "roblox AND clothing",
    "roblox AND shirt",
    "roblox AND pants",
    "roblox AND hat",
    "roblox AND accessory",
    "roblox AND outfit",
    "roblox AND avatar",
    "roblox AND rbxm",
    "roblox AND model",
    "roblox AND dress",
    "roblox AND uniform",
    "roblox AND costume",
    "roblox AND shoes",
    "roblox AND mask",
    "roblox AND tool",
    "roblox AND decal",
    "roblox AND texture",
    'roblox AND "classic catalog"',
    'roblox AND "free catalog"',
    "roblox AND limited",
    "roblox AND vip",
    "roblox AND premium",
    "roblox AND badges",
    "roblox AND audio",
    "roblox AND animation",
    "roblox AND mesh",
    "roblox AND png",
    "roblox AND thumbnails",
    "subject:roblox",
    "creator:roblox",
    "collection:roblox",
    "title:(roblox catalog)",
]

CLOTHING_ASSET_EXTS = (".rbxm", ".rbxmx", ".obj", ".fbx")
CLOTHING_NAME_RE = re.compile(
    r"(cloth|shirt|t-?shirt|pants|hat|cap|helmet|crown|accessor|outfit|avatar|"
    r"dress|uniform|costume|shoe|mask|face|template|catalog)",
    re.I,
)


def enumerate_clothing_items(limit: int = 100, workers: int = 4) -> list[dict[str, Any]]:
    """Sweep clothing-related Archive.org queries and emit assets.jsonl-compatible rows."""
    if limit <= 0:
        return []
    seen_ids: set[str] = set(CORE_ITEMS)
    selected: list[dict[str, Any]] = []
    max_workers = max(1, min(workers, 4))

    for q in CLOTHING_QUERIES:
        if len(selected) >= limit:
            break
        try:
            res = ia_advanced_search(q, rows=50, page=1)
        except Exception:
            continue
        time.sleep(1.0)
        for d in res.get("response", {}).get("docs", []):
            ident = str(d.get("identifier") or "")
            title = str(d.get("title") or "")
            if not ident or ident in seen_ids:
                continue
            comb = f"{ident} {title}".lower()
            if "roblox" not in comb and "rbx" not in comb:
                continue
            seen_ids.add(ident)
            selected.append(d)
            if len(selected) >= limit:
                break

    def inspect_one(doc: dict[str, Any]) -> list[dict[str, Any]]:
        ident = str(doc.get("identifier") or "")
        title = str(doc.get("title") or "")
        item_date = str(doc.get("date") or "")
        try:
            meta = fetch_item_metadata(ident)
        except Exception:
            return []
        out: list[dict[str, Any]] = []
        era = infer_era(f"{title} {item_date}", default="unknown")
        for f in meta.get("files", []):
            name = str(f.get("name") or "")
            if not name or is_meta_file(name):
                continue
            low = name.lower()
            if low.endswith(CLOTHING_ASSET_EXTS) or (low.endswith(".png") and CLOTHING_NAME_RE.search(name)):
                size = int(f.get("size") or 0)
                fmt = str(f.get("format") or "Unknown")
                out.append(
                    {
                        "kind": "clothing",
                        "name": name,
                        "item": ident,
                        "bytes": size,
                        "format": fmt,
                        "url": ia_download_url(ident, name),
                        "era": era,
                    }
                )
        time.sleep(1.0)
        return out

    rows: list[dict[str, Any]] = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=max_workers) as ex:
        for batch in ex.map(inspect_one, selected):
            rows.extend(batch)
    rows.sort(key=lambda r: (r["item"], r["name"]))
    return rows


def cmd_enumerate(args: argparse.Namespace) -> int:
    out_path = Path(args.output)
    all_rows: list[dict[str, Any]] = []

    print(f"[enumerate] Fetching metadata for {len(CORE_ITEMS)} core items...", flush=True)
    for item in CORE_ITEMS:
        item_rows = enumerate_core_item(item)
        total_b = sum(r["bytes"] for r in item_rows)
        print(f"  {item}: {len(item_rows)} files ({total_b / (1024*1024):.2f} MiB)", flush=True)
        all_rows.extend(item_rows)

    print(f"[enumerate] Fetching top {args.image_limit} roblox mediatype:image items...", flush=True)
    total_found, img_rows = enumerate_top_images(limit=args.image_limit, workers=args.workers)
    img_b = sum(r["bytes"] for r in img_rows)
    print(f"  mediatype:image: {len(img_rows)} items enumerated (out of {total_found} total IA matches, {img_b / (1024*1024):.2f} MiB)", flush=True)
    all_rows.extend(img_rows)

    if args.clothing_limit > 0:
        print(f"[enumerate] Sweeping clothing queries (limit={args.clothing_limit} items)...", flush=True)
        clothing_rows = enumerate_clothing_items(limit=args.clothing_limit, workers=min(args.workers, 4))
        c_b = sum(r["bytes"] for r in clothing_rows)
        print(f"  clothing: {len(clothing_rows)} files ({c_b / (1024*1024):.2f} MiB)", flush=True)
        all_rows.extend(clothing_rows)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = out_path.with_suffix(".jsonl.tmp")
    with tmp_path.open("w", encoding="utf-8") as fh:
        for r in all_rows:
            fh.write(json.dumps(r, ensure_ascii=False) + "\n")
    tmp_path.replace(out_path)
    print(f"[enumerate] Wrote {len(all_rows)} rows to {out_path}", flush=True)
    return 0


def is_high_value(row: dict[str, Any]) -> bool:
    item = row["item"]
    name = row["name"]
    kind = row["kind"]
    if item == "roblox-studio-textures":
        return True
    if item == "ROBLOX20072013":
        return kind in ("client", "cover")
    if item == "studio-2013-archive":
        low = name.lower()
        return kind == "lua_source" or low.endswith("/appsettings.xml") or low == "appsettings.xml"
    if item in ("dynablocks", "roblox-2009-client", "2019-2020-roblox-client"):
        return True
    # Top 200 mediatype:image items
    if kind in ("cover", "image") and row["bytes"] <= MAX_IMAGE_FILE_BYTES:
        return True
    return False


def download_one(row: dict[str, Any], dest_root: Path) -> tuple[str, int, str]:
    rel_item = row["item"]
    rel_name = row["name"].lstrip("/")
    dest = dest_root / rel_item / rel_name
    expected = int(row.get("bytes") or 0)

    if dest.exists() and (expected == 0 or dest.stat().st_size == expected):
        return ("skipped", dest.stat().st_size, str(dest))

    # Disk space guard
    usage = shutil.disk_usage(dest_root)
    if usage.free < MIN_FREE_BYTES:
        return ("disk_full", 0, str(dest))

    dest.parent.mkdir(parents=True, exist_ok=True)
    part = dest.with_name(dest.name + ".part")

    last_err = ""
    for attempt in range(MAX_RETRIES):
        try:
            existing = part.stat().st_size if part.exists() else 0
            headers = {"User-Agent": USER_AGENT}
            if existing > 0 and (expected == 0 or existing < expected):
                headers["Range"] = f"bytes={existing}-"
            else:
                existing = 0

            req = urllib.request.Request(row["url"], headers=headers)
            with urllib.request.urlopen(req, timeout=DOWNLOAD_TIMEOUT) as resp:
                status = getattr(resp, "status", 200)
                mode = "ab" if (existing > 0 and status == 206) else "wb"
                if mode == "wb":
                    existing = 0
                with part.open(mode) as fh:
                    while True:
                        chunk = resp.read(262144)
                        if not chunk:
                            break
                        fh.write(chunk)

            got = part.stat().st_size
            if expected > 0 and got != expected:
                last_err = f"size mismatch got={got} expected={expected}"
                if got > expected:
                    part.unlink(missing_ok=True)
                time.sleep(min(15.0, 1.5 ** attempt))
                continue
            part.replace(dest)
            return ("downloaded", got, str(dest))
        except urllib.error.HTTPError as e:
            last_err = f"HTTP {e.code}"
            if e.code == 416:
                part.unlink(missing_ok=True)
            if e.code in (429, 500, 502, 503, 504, 416):
                time.sleep(min(30.0, (1.8 ** attempt) + random.uniform(0.2, 1.0)))
                continue
            return ("error", 0, f"{row['url']}: {last_err}")
        except (urllib.error.URLError, TimeoutError, OSError) as e:
            last_err = str(e)
            time.sleep(min(20.0, (1.6 ** attempt) + random.uniform(0.2, 1.0)))

    return ("error", 0, f"{row['url']}: {last_err}")


def cmd_download(args: argparse.Namespace) -> int:
    manifest_path = Path(args.manifest)
    dest_root = Path(args.dest)
    dest_root.mkdir(parents=True, exist_ok=True)

    rows: list[dict[str, Any]] = []
    with manifest_path.open("r", encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            row = json.loads(line)
            if args.all or is_high_value(row):
                rows.append(row)

    total_expected = sum(int(r.get("bytes") or 0) for r in rows)
    print(
        f"[download] Selected {len(rows)} files ({total_expected / (1024**3):.3f} GiB) -> {dest_root} (workers={args.workers})",
        flush=True,
    )

    counts = Counter()
    bytes_by_kind: Counter[str] = Counter()
    files_by_kind: Counter[str] = Counter()
    bytes_by_item: Counter[str] = Counter()
    errors: list[str] = []
    lock = threading.Lock()
    done = 0
    t0 = time.monotonic()

    def worker(row: dict[str, Any]) -> None:
        nonlocal done
        status, nbytes, info = download_one(row, dest_root)
        with lock:
            done += 1
            counts[status] += 1
            if status in ("downloaded", "skipped"):
                bytes_by_kind[row["kind"]] += nbytes
                files_by_kind[row["kind"]] += 1
                bytes_by_item[row["item"]] += nbytes
            else:
                errors.append(info)
            if done % 25 == 0 or done == len(rows) or nbytes > 20 * 1024 * 1024:
                elapsed = max(0.001, time.monotonic() - t0)
                tot_b = sum(bytes_by_kind.values())
                print(
                    f"  [{done}/{len(rows)}] ok={counts['downloaded'] + counts['skipped']} "
                    f"(new={counts['downloaded']}, skip={counts['skipped']}, err={counts['error']}) "
                    f"{tot_b / (1024*1024):.1f} MiB ({elapsed:.1f}s)",
                    flush=True,
                )

    # Sort so small files complete quickly alongside large ones (interleaved by size)
    rows.sort(key=lambda r: int(r.get("bytes") or 0))
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.workers) as ex:
        futs = [ex.submit(worker, r) for r in rows]
        for fut in concurrent.futures.as_completed(futs):
            fut.result()

    summary = {
        "dest": str(dest_root),
        "selected_files": len(rows),
        "counts": dict(counts),
        "files_by_kind": dict(files_by_kind),
        "bytes_by_kind": dict(bytes_by_kind),
        "total_bytes": sum(bytes_by_kind.values()),
        "total_gib": round(sum(bytes_by_kind.values()) / (1024**3), 4),
        "elapsed_s": round(time.monotonic() - t0, 2),
        "errors": errors[:50],
    }
    (dest_root / "download-summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print("[download] Summary:", json.dumps(summary, indent=2), flush=True)
    return 0 if not errors else 1


def peek_zip_toc(url: str) -> tuple[int, int, list[tuple[str, int]]]:
    req = urllib.request.Request(url, method="HEAD", headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=30) as r:
        size = int(r.headers.get("Content-Length", 0))
        final_url = r.geturl()
    start = max(0, size - 65557)
    req = urllib.request.Request(final_url, headers={"User-Agent": USER_AGENT, "Range": f"bytes={start}-{size-1}"})
    with urllib.request.urlopen(req, timeout=30) as r:
        buf = r.read()
    eocd = buf.rfind(b"PK\x05\x06")
    if eocd < 0:
        return size, 0, []
    _, _, _, _, total_entries, cd_size, cd_offset, _ = struct.unpack_from("<IHHHHIIH", buf, eocd)
    if cd_size > 4 * 1024 * 1024:
        return size, total_entries, []
    req = urllib.request.Request(final_url, headers={"User-Agent": USER_AGENT, "Range": f"bytes={cd_offset}-{cd_offset+cd_size-1}"})
    with urllib.request.urlopen(req, timeout=60) as r:
        cd = r.read()
    pos = 0
    names: list[tuple[str, int]] = []
    while pos + 46 <= len(cd):
        if cd[pos : pos + 4] != b"PK\x01\x02":
            break
        nlen, xlen, clen = struct.unpack_from("<HHH", cd, pos + 28)
        uncomp = struct.unpack_from("<I", cd, pos + 24)[0]
        name = cd[pos + 46 : pos + 46 + nlen].decode("utf-8", "replace")
        names.append((name, uncomp))
        pos += 46 + nlen + xlen + clen
    return size, total_entries, names


def cmd_hunt(args: argparse.Namespace) -> int:
    queries = [
        "roblox AND source",
        '"roblox engine"',
        '"roblox source code"',
        '"rbxl source"',
        "roblox AND leak",
        'roblox AND (corescripts OR "core scripts" OR rccservice)',
    ]
    report: dict[str, Any] = {"queries": {}, "confirmed_source_items": {}}
    for q in queries:
        res = ia_advanced_search(q, rows=15, page=1)
        report["queries"][q] = {
            "numFound": res.get("response", {}).get("numFound", 0),
            "top": res.get("response", {}).get("docs", [])[:10],
        }
    for ident in ("roblox-master", "sixteensrc_202610", "roblox-2016-source-code", "20152021RCC", "roblox-20220921T185242Z"):
        meta = fetch_item_metadata(ident)
        orig = [
            {"name": f.get("name"), "size": int(f.get("size") or 0), "format": f.get("format")}
            for f in meta.get("files", [])
            if f.get("source") == "original" and not is_meta_file(str(f.get("name", "")))
        ]
        report["confirmed_source_items"][ident] = {
            "title": meta.get("metadata", {}).get("title"),
            "files": orig[:30],
            "file_count": len(orig),
        }
    sz, total_entries, entries = peek_zip_toc(ia_download_url("sixteensrc_202610", "sixteensrc.zip"))
    report["sixteensrc_zip_toc"] = {
        "zip_bytes": sz,
        "entries": len(entries),
        "cpp_files": sum(1 for n, _ in entries if n.endswith((".cpp", ".h", ".hpp", ".c"))),
        "lua_files": sum(1 for n, _ in entries if n.endswith(".lua")),
        "corescripts": [n for n, _ in entries if "content/scripts/" in n and n.endswith(".lua")],
    }
    print(json.dumps(report, indent=2))
    return 0


def cmd_stats(args: argparse.Namespace) -> int:
    manifest_path = Path(args.manifest)
    by_kind_n: Counter[str] = Counter()
    by_kind_b: Counter[str] = Counter()
    by_item_n: Counter[str] = Counter()
    by_item_b: Counter[str] = Counter()
    by_era_n: Counter[str] = Counter()
    total_n = 0
    total_b = 0

    with manifest_path.open("r", encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            r = json.loads(line)
            b = int(r.get("bytes") or 0)
            total_n += 1
            total_b += b
            by_kind_n[r["kind"]] += 1
            by_kind_b[r["kind"]] += b
            by_item_n[r["item"]] += 1
            by_item_b[r["item"]] += b
            by_era_n[r["era"]] += 1

    print(f"Total rows: {total_n} ({total_b / (1024**3):.4f} GiB / {total_b:,} B)")
    print("\nBy kind:")
    for k, n in by_kind_n.most_common():
        print(f"  {k:12s} {n:6d} files  {by_kind_b[k] / (1024*1024):8.2f} MiB")
    print("\nCore items:")
    for it in CORE_ITEMS:
        print(f"  {it:26s} {by_item_n[it]:6d} files  {by_item_b[it] / (1024*1024):8.2f} MiB")
    print("\nBy era (top 15):")
    for era, n in by_era_n.most_common(15):
        print(f"  {era:12s} {n:6d}")
    return 0


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description="Roblox archive asset + legacy client harvester")
    sub = p.add_subparsers(dest="cmd", required=True)

    pe = sub.add_parser("enumerate", help="Enumerate Archive.org asset items into assets.jsonl")
    pe.add_argument("-o", "--output", default="tools/rbx-archive/assets.jsonl")
    pe.add_argument("--image-limit", type=int, default=200)
    pe.add_argument("--clothing-limit", type=int, default=100, help="Max clothing-query IA items to sweep (0 = skip)")
    pe.add_argument("--workers", type=int, default=8)
    pe.set_defaults(func=cmd_enumerate)

    pd = sub.add_parser("download", help="Download high-value asset subset")
    pd.add_argument("-m", "--manifest", default="tools/rbx-archive/assets.jsonl")
    pd.add_argument("-d", "--dest", default=os.path.expanduser("~/rbx-archive/assets"))
    pd.add_argument("--workers", type=int, default=6)
    pd.add_argument("--all", action="store_true", help="Download every row in manifest, not just high-value subset")
    pd.set_defaults(func=cmd_download)

    ph = sub.add_parser("hunt", help="Search IA for leaked Roblox engine source and CoreScripts")
    ph.set_defaults(func=cmd_hunt)

    ps = sub.add_parser("stats", help="Show summary statistics for assets.jsonl")
    ps.add_argument("-m", "--manifest", default="tools/rbx-archive/assets.jsonl")
    ps.set_defaults(func=cmd_stats)

    args = p.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
