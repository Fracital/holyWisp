#!/usr/bin/env python3
"""Archive.org harvest pipeline for Roblox place files (.rbxl/.rbxlx/.rbxm).

Stdlib-only (Python 3.13+). Supports resumable metadata enumeration across:
  1. roblox-rbxlx-bulk-archive (60,662 files, 442.66 GB)
  2. eszs-roblox-place-archive-v-2.4.3 (1.76 GB 7z archive)
  3. roblox-place-<placeId> (572 individual place items)

And resumable, rate-limit-tolerant downloading + SHA-256 verification.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import os
import random
import re
import shutil
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from collections import Counter
from pathlib import Path
from typing import Any

USER_AGENT = "holyWisp-rbx-archive/1.0 (+https://github.com/MercuryWorkshop/wisp-protocol)"
BULK_ITEM = "roblox-rbxlx-bulk-archive"
ESZS_ITEM = "eszs-roblox-place-archive-v-2.4.3"
ESZS_ARCHIVE_NAME = "esz's Roblox Place Archive v2.4.3.7z"
RBX_EXTS = (".rbxl", ".rbxlx", ".rbxm")

MAX_CONCURRENCY = 8
DEFAULT_TIMEOUT = 60
DOWNLOAD_TIMEOUT = 120
MAX_RETRIES = 6
MIN_FREE_BYTES = 10 * 1024 * 1024 * 1024  # Keep >= 10 GiB free on host-bench

# Classification regexes (checked in priority order).
KIND_RULES: list[tuple[str, re.Pattern[str]]] = [
    ("uncopylocked", re.compile(r"\buncopylocked\b|un-?copy-?locked", re.I)),
    ("recovered", re.compile(r"\brecovered\b|\brecovery\b|\brestore[d]?\b|\breconstruct(?:ed|ion)?\b", re.I)),
    ("backup", re.compile(r"\bbackup\b|\bback-?up\b", re.I)),
    ("alpha", re.compile(r"\b(?:pre-?)?alpha\b", re.I)),
    ("beta", re.compile(r"\bbeta\b", re.I)),
    ("classic", re.compile(r"\bclassic\b", re.I)),
    ("legacy", re.compile(r"\blegacy\b", re.I)),
    ("original", re.compile(r"\boriginal\b", re.I)),
    (
        "versioned",
        re.compile(
            r"\b(?:v\.?\s*\d+(?:[.,]\d+)*[a-z]?|ver(?:sion)?\.?\s*\d+(?:[.,]\d+)*[a-z]?|"
            r"20(?:0[6-9]|1\d|2[0-6])\s+(?:[A-Za-z]+\s+)?version)\b|"
            r"[\(\[]\s*\d+\.\d+[a-z]?\s*[,)\]]",
            re.I,
        ),
    ),
]

PRIORITY_BULK_RE = re.compile(
    r"uncopylocked|un-?copy-?locked|\bclassic\b|\blegacy\b|\boriginal\b|"
    r"\b(?:pre-?)?alpha\b|\bbeta\b|\bbackup\b|\bback-?up\b|\bv\.?\s*1(?:\.\d+)*\b",
    re.I,
)

YEAR_RE = re.compile(r"(?<!\d)(20(?:0[6-9]|1\d|2[0-6]))(?!\d)")

VERSION_TAG_PATTERNS: list[re.Pattern[str]] = [
    re.compile(r"\b(v\.?\s*\d+(?:[.,]\d+)*[a-z]?)\b", re.I),
    re.compile(r"\b(ver(?:sion)?\.?\s*\d+(?:[.,]\d+)*[a-z]?)\b", re.I),
    re.compile(r"\b(20(?:0[6-9]|1\d|2[0-6])\s+(?:[A-Za-z]+\s+)?version)\b", re.I),
    re.compile(r"\b((?:pre-?alpha|alpha|beta|rc\d*)(?:\s+v?\d+(?:\.\d+)*)?)\b", re.I),
    re.compile(r"[\(\[]\s*(\d+\.\d+[a-z]?)(?:\s*[,)\]])", re.I),
]

PLACE_ID_ITEM_RE = re.compile(r"^roblox-place-(\d+)$")
PLACE_ID_NAME_PATTERNS: list[re.Pattern[str]] = [
    re.compile(r"\bplace[\s_#-]+(\d{4,16})\b", re.I),
    re.compile(r"\b(?:placeid|gameid|id)[\s_:=#-]+(\d{4,16})\b", re.I),
    re.compile(r"[\(\[](\d{6,16})[\)\]]"),
]
DATE_8_RE = re.compile(r"^20(?:0[6-9]|1\d|2[0-6])(?:0[1-9]|1[0-2])(?:0[1-9]|[12]\d|3[01])$")


def is_rbx_file(name: str) -> bool:
    return name.lower().endswith(RBX_EXTS)


def classify_name(name: str) -> str:
    for kind, pat in KIND_RULES:
        if pat.search(name):
            return kind
    return "saveinstance"


def extract_year(text: str) -> int | None:
    m = YEAR_RE.search(text)
    return int(m.group(1)) if m else None


def extract_version_tag(name: str) -> str | None:
    for pat in VERSION_TAG_PATTERNS:
        m = pat.search(name)
        if m:
            return re.sub(r"\s+", " ", m.group(1)).strip()
    return None


def guess_place_id(item: str, name: str) -> int | None:
    m = PLACE_ID_ITEM_RE.match(item)
    if m:
        return int(m.group(1))
    for pat in PLACE_ID_NAME_PATTERNS:
        m = pat.search(name)
        if m:
            val = m.group(1)
            if not DATE_8_RE.match(val):
                return int(val)
    return None


def is_priority_bulk(row: dict[str, Any]) -> bool:
    if row.get("item") != BULK_ITEM:
        return False
    if row.get("kind") in {"uncopylocked", "classic", "legacy", "original", "alpha", "beta", "backup"}:
        return True
    return bool(PRIORITY_BULK_RE.search(row.get("name", "")))


def ia_download_url(item: str, item_path: str) -> str:
    quoted = urllib.parse.quote(item_path, safe="/")
    return f"https://archive.org/download/{item}/{quoted}"


def fetch_json(url: str, timeout: int = DEFAULT_TIMEOUT) -> Any:
    last_err: Exception | None = None
    for attempt in range(MAX_RETRIES):
        req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
        try:
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                return json.loads(resp.read())
        except urllib.error.HTTPError as e:
            last_err = e
            if e.code in (429, 500, 502, 503, 504):
                retry_after = e.headers.get("Retry-After")
                if retry_after and retry_after.isdigit():
                    delay = min(float(retry_after), 60.0)
                else:
                    delay = min(2.0 * (2**attempt) + random.uniform(0, 1.0), 60.0)
                time.sleep(delay)
                continue
            raise
        except (urllib.error.URLError, TimeoutError, OSError, json.JSONDecodeError) as e:
            last_err = e
            delay = min(1.5 * (2**attempt) + random.uniform(0, 1.0), 45.0)
            time.sleep(delay)
    raise RuntimeError(f"fetch_json failed after {MAX_RETRIES} attempts for {url}: {last_err}")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def load_manifest(path: Path) -> dict[tuple[str, str], dict[str, Any]]:
    rows: dict[tuple[str, str], dict[str, Any]] = {}
    if not path.exists():
        return rows
    with path.open("r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            obj = json.loads(line)
            rows[(obj["item"], obj["item_path"])] = obj
    return rows


def save_manifest(path: Path, rows: dict[tuple[str, str], dict[str, Any]]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + ".tmp")
    with tmp.open("w", encoding="utf-8") as f:
        for key in sorted(rows.keys()):
            f.write(json.dumps(rows[key], ensure_ascii=False, separators=(",", ":")) + "\n")
    os.replace(tmp, path)


def clean_esz_title(item_path: str) -> str:
    """Derive a clean canonical place title from an eszs archive member path."""
    rel = item_path.split("!/", 1)[-1]
    stem = os.path.splitext(os.path.basename(rel))[0]
    # Strip trailing copy counters like (1), [2]
    stem = re.sub(r"\s*[\(\[]\d+[\)\]]\s*$", "", stem)
    # Normalize underscores/multiple spaces
    stem = re.sub(r"_+", " ", stem)
    stem = re.sub(r"\s+", " ", stem).strip(" -_")
    return stem or os.path.basename(rel)


def make_row(
    item: str,
    item_path: str,
    size_bytes: int,
    url: str,
    sha256: str | None = None,
    extra_text_for_meta: str = "",
    ia_title: str | None = None,
    esz_title: str | None = None,
) -> dict[str, Any]:
    name = os.path.basename(item_path)
    meta_text = f"{item_path} {extra_text_for_meta}".strip()
    row: dict[str, Any] = {
        "item": item,
        "item_path": item_path,
        "name": name,
        "bytes": int(size_bytes),
        "kind": classify_name(name),
        "year": extract_year(meta_text),
        "version_tag": extract_version_tag(name),
        "place_id_guess": guess_place_id(item, name),
        "url": url,
        "sha256": sha256,
    }
    if ia_title:
        row["ia_title"] = ia_title
    if esz_title:
        row["esz_title"] = esz_title
    return row


def enumerate_bulk(existing: dict[tuple[str, str], dict[str, Any]]) -> int:
    print(f"[enumerate] fetching metadata for {BULK_ITEM}...", file=sys.stderr, flush=True)
    meta = fetch_json(f"https://archive.org/metadata/{BULK_ITEM}", timeout=120)
    added = 0
    for entry in meta.get("files", []):
        item_path = entry.get("name", "")
        if not is_rbx_file(item_path):
            continue
        key = (BULK_ITEM, item_path)
        if key in existing:
            continue
        size = int(entry.get("size") or 0)
        existing[key] = make_row(
            item=BULK_ITEM,
            item_path=item_path,
            size_bytes=size,
            url=ia_download_url(BULK_ITEM, item_path),
        )
        added += 1
    print(f"[enumerate] {BULK_ITEM}: +{added} new rows", file=sys.stderr, flush=True)
    return added


def fetch_roblox_place_identifiers() -> list[tuple[str, str]]:
    items: list[tuple[str, str]] = []
    page = 1
    rows_per_page = 1000
    while True:
        url = (
            "https://archive.org/advancedsearch.php"
            "?q=identifier:roblox-place-*"
            "&fl[]=identifier&fl[]=title"
            f"&rows={rows_per_page}&page={page}&output=json"
        )
        data = fetch_json(url)
        resp = data.get("response", {})
        docs = resp.get("docs", [])
        for d in docs:
            ident = d.get("identifier", "")
            if PLACE_ID_ITEM_RE.match(ident):
                items.append((ident, str(d.get("title") or "")))
        num_found = int(resp.get("numFound") or 0)
        if len(items) >= num_found or not docs:
            break
        page += 1
    return sorted(set(items))


def enumerate_roblox_places(
    existing: dict[tuple[str, str], dict[str, Any]],
    concurrency: int,
    manifest_path: Path,
) -> int:
    print("[enumerate] searching roblox-place-* items...", file=sys.stderr, flush=True)
    items = fetch_roblox_place_identifiers()
    existing_items = {k[0] for k in existing.keys() if k[0].startswith("roblox-place-")}
    todo = [(ident, title) for ident, title in items if ident not in existing_items]
    print(
        f"[enumerate] roblox-place-*: total={len(items)}, already_indexed={len(existing_items)}, todo={len(todo)}",
        file=sys.stderr,
        flush=True,
    )
    if not todo:
        return 0

    lock = threading.Lock()
    added = 0
    done = 0

    def worker(ident_title: tuple[str, str]) -> tuple[str, list[dict[str, Any]], str | None]:
        ident, title = ident_title
        try:
            meta = fetch_json(f"https://archive.org/metadata/{ident}", timeout=45)
        except Exception as e:
            return ident, [], str(e)
        found: list[dict[str, Any]] = []
        meta_title = str((meta.get("metadata") or {}).get("title") or title)
        for entry in meta.get("files", []):
            fname = entry.get("name", "")
            # Include .rbxl/.rbxlx/.rbxm, or a raw payload literally named "place"
            if is_rbx_file(fname) or fname.lower() == "place":
                size = int(entry.get("size") or 0)
                found.append(
                    make_row(
                        item=ident,
                        item_path=fname,
                        size_bytes=size,
                        url=ia_download_url(ident, fname),
                        extra_text_for_meta=meta_title,
                        ia_title=meta_title or None,
                    )
                )
        return ident, found, None

    with concurrent.futures.ThreadPoolExecutor(max_workers=min(concurrency, MAX_CONCURRENCY)) as ex:
        for ident, found, err in ex.map(worker, todo):
            with lock:
                done += 1
                if err:
                    print(f"[enumerate] WARN {ident}: {err}", file=sys.stderr, flush=True)
                for row in found:
                    key = (row["item"], row["item_path"])
                    if key not in existing:
                        existing[key] = row
                        added += 1
                if done % 50 == 0 or done == len(todo):
                    save_manifest(manifest_path, existing)
                    print(
                        f"[enumerate] roblox-place-*: {done}/{len(todo)} items (+{added} rows)",
                        file=sys.stderr,
                        flush=True,
                    )
    return added


def index_eszs_extracted(
    extracted_dir: Path,
    existing: dict[tuple[str, str], dict[str, Any]],
) -> int:
    url = ia_download_url(ESZS_ITEM, ESZS_ARCHIVE_NAME)
    added = 0
    updated = 0
    for root, _, files in os.walk(extracted_dir):
        for fname in sorted(files):
            if not is_rbx_file(fname):
                continue
            fpath = Path(root) / fname
            rel = fpath.relative_to(extracted_dir).as_posix()
            item_path = f"{ESZS_ARCHIVE_NAME}!/{rel}"
            key = (ESZS_ITEM, item_path)
            if key in existing and existing[key].get("sha256") and existing[key].get("esz_title"):
                continue
            size = fpath.stat().st_size
            digest = sha256_file(fpath)
            row = make_row(
                item=ESZS_ITEM,
                item_path=item_path,
                size_bytes=size,
                url=url,
                sha256=digest,
                esz_title=clean_esz_title(item_path),
            )
            if key in existing:
                updated += 1
            else:
                added += 1
            existing[key] = row
    print(f"[eszs] indexed extracted dir: +{added} new, {updated} updated", file=sys.stderr, flush=True)
    return added + updated


def parse_7z_slt(archive_path: Path, sevenz: str) -> list[tuple[str, int]]:
    """Return list of (member_path, size_bytes) for .rbxl/.rbxlx/.rbxm inside a 7z."""
    proc = subprocess.run(
        [sevenz, "l", "-slt", str(archive_path)],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=True,
    )
    entries: list[tuple[str, int]] = []
    cur_path: str | None = None
    cur_size: int = 0
    cur_folder = False
    for line in proc.stdout.splitlines():
        if line == "":
            if cur_path and not cur_folder and is_rbx_file(cur_path):
                entries.append((cur_path, cur_size))
            cur_path = None
            cur_size = 0
            cur_folder = False
            continue
        if line.startswith("Path = "):
            cur_path = line[7:].strip()
        elif line.startswith("Size = "):
            val = line[7:].strip()
            cur_size = int(val) if val.isdigit() else 0
        elif line.startswith("Folder = "):
            cur_folder = line[9:].strip() == "+"
    if cur_path and not cur_folder and is_rbx_file(cur_path):
        entries.append((cur_path, cur_size))
    return entries


def index_eszs_archive_listing(
    archive_path: Path,
    sevenz: str,
    existing: dict[tuple[str, str], dict[str, Any]],
) -> tuple[int, int]:
    """Index .rbxl/.rbxlx/.rbxm entries from 7z listing without full extraction."""
    url = ia_download_url(ESZS_ITEM, ESZS_ARCHIVE_NAME)
    members = parse_7z_slt(archive_path, sevenz)
    total_uncompressed = sum(sz for _, sz in members)
    added = 0
    for rel, sz in members:
        item_path = f"{ESZS_ARCHIVE_NAME}!/{rel}"
        key = (ESZS_ITEM, item_path)
        if key in existing:
            if not existing[key].get("esz_title"):
                existing[key]["esz_title"] = clean_esz_title(item_path)
            continue
        existing[key] = make_row(
            item=ESZS_ITEM,
            item_path=item_path,
            size_bytes=sz,
            url=url,
            sha256=None,
            esz_title=clean_esz_title(item_path),
        )
        added += 1
    print(
        f"[eszs] listed 7z: {len(members)} rbx files ({total_uncompressed/1e9:.2f} GB uncompressed), +{added} new",
        file=sys.stderr,
        flush=True,
    )
    return added, total_uncompressed


def cmd_backfill_titles(args: argparse.Namespace) -> int:
    manifest_path = Path(args.manifest)
    rows = load_manifest(manifest_path)
    items = fetch_roblox_place_identifiers()
    title_map = {ident: title for ident, title in items if title}
    updated = 0
    for row in rows.values():
        ident = row["item"]
        if ident in title_map and row.get("ia_title") != title_map[ident]:
            row["ia_title"] = title_map[ident]
            if not row.get("year"):
                row["year"] = extract_year(f"{row['item_path']} {title_map[ident]}")
            updated += 1
    save_manifest(manifest_path, rows)
    print(f"[backfill-titles] updated ia_title on {updated} rows", file=sys.stderr, flush=True)
    return 0


def download_file_with_retry(
    url: str,
    dest: Path,
    expected_bytes: int | None = None,
) -> tuple[str, int]:
    """Download url to dest atomically, returning (sha256_hex, actual_bytes)."""
    dest.parent.mkdir(parents=True, exist_ok=True)
    part = dest.with_name(dest.name + ".part")
    last_err: Exception | None = None

    for attempt in range(MAX_RETRIES):
        try:
            resume_pos = part.stat().st_size if part.exists() else 0
            headers = {"User-Agent": USER_AGENT}
            if resume_pos > 0:
                headers["Range"] = f"bytes={resume_pos}-"
            req = urllib.request.Request(url, headers=headers)
            with urllib.request.urlopen(req, timeout=DOWNLOAD_TIMEOUT) as resp:
                status = getattr(resp, "status", 200)
                if resume_pos > 0 and status == 200:
                    # Server ignored Range; restart from 0
                    resume_pos = 0
                mode = "ab" if (resume_pos > 0 and status == 206) else "wb"
                with part.open(mode) as out:
                    while True:
                        chunk = resp.read(256 * 1024)
                        if not chunk:
                            break
                        out.write(chunk)
            actual = part.stat().st_size
            if expected_bytes and expected_bytes > 0 and actual != expected_bytes:
                if actual < expected_bytes:
                    raise OSError(f"truncated download: got {actual} of {expected_bytes} bytes")
                # Oversized: restart clean
                part.unlink(missing_ok=True)
                raise OSError(f"oversized download: got {actual} of {expected_bytes} bytes")
            digest = sha256_file(part)
            os.replace(part, dest)
            return digest, actual
        except urllib.error.HTTPError as e:
            last_err = e
            if e.code == 416:
                part.unlink(missing_ok=True)
                continue
            if e.code in (429, 500, 502, 503, 504):
                retry_after = e.headers.get("Retry-After")
                if retry_after and retry_after.isdigit():
                    delay = min(float(retry_after), 60.0)
                else:
                    delay = min(2.0 * (2**attempt) + random.uniform(0, 1.5), 60.0)
                time.sleep(delay)
                continue
            part.unlink(missing_ok=True)
            raise
        except (urllib.error.URLError, TimeoutError, OSError) as e:
            last_err = e
            delay = min(2.0 * (2**attempt) + random.uniform(0, 1.5), 60.0)
            time.sleep(delay)
    raise RuntimeError(f"download failed after {MAX_RETRIES} attempts: {last_err}")


def safe_rel_path(item_path: str) -> Path:
    parts = [p for p in item_path.split("/") if p not in ("", ".", "..")]
    return Path(*parts) if parts else Path("unnamed")


def cmd_enumerate(args: argparse.Namespace) -> int:
    manifest_path = Path(args.manifest)
    existing = load_manifest(manifest_path)
    print(f"[enumerate] loaded {len(existing)} existing rows from {manifest_path}", file=sys.stderr, flush=True)

    if not args.skip_bulk:
        enumerate_bulk(existing)
        save_manifest(manifest_path, existing)

    if not args.skip_places:
        enumerate_roblox_places(existing, args.concurrency, manifest_path)
        save_manifest(manifest_path, existing)

    if args.eszs_dir:
        index_eszs_extracted(Path(args.eszs_dir), existing)
        save_manifest(manifest_path, existing)

    print(f"[enumerate] done. total manifest rows={len(existing)}", file=sys.stderr, flush=True)
    return 0


def cmd_download_eszs(args: argparse.Namespace) -> int:
    dest_root = Path(args.dest)
    eszs_dir = dest_root / ESZS_ITEM
    archive_path = eszs_dir / ESZS_ARCHIVE_NAME
    extracted_dir = eszs_dir / "extracted"
    readme_path = eszs_dir / "README.txt"

    meta = fetch_json(f"https://archive.org/metadata/{ESZS_ITEM}")
    expected_size = None
    for f in meta.get("files", []):
        if f.get("name") == ESZS_ARCHIVE_NAME:
            expected_size = int(f.get("size") or 0)
            break

    if not readme_path.exists():
        print("[eszs] downloading README.txt...", file=sys.stderr, flush=True)
        download_file_with_retry(ia_download_url(ESZS_ITEM, "README.txt"), readme_path)

    if archive_path.exists() and expected_size and archive_path.stat().st_size == expected_size:
        print(f"[eszs] archive already present ({expected_size} B), verifying sha256...", file=sys.stderr, flush=True)
        digest = sha256_file(archive_path)
    else:
        print(f"[eszs] downloading {ESZS_ARCHIVE_NAME} ({expected_size} B)...", file=sys.stderr, flush=True)
        digest, _ = download_file_with_retry(
            ia_download_url(ESZS_ITEM, ESZS_ARCHIVE_NAME),
            archive_path,
            expected_bytes=expected_size,
        )
    print(f"[eszs] archive sha256={digest}", file=sys.stderr, flush=True)

    sevenz = shutil.which("7z") or shutil.which("7zr") or shutil.which("7za")
    if not sevenz:
        raise RuntimeError("7z/7zr/7za not found in PATH")

    manifest_path = Path(args.manifest)
    existing = load_manifest(manifest_path)

    # First list the archive to check uncompressed size vs free disk space.
    _, total_uncompressed = index_eszs_archive_listing(archive_path, sevenz, existing)
    save_manifest(manifest_path, existing)

    free_bytes = shutil.disk_usage(dest_root).free
    marker = extracted_dir / ".extracted_ok"
    if not marker.exists():
        if total_uncompressed + MIN_FREE_BYTES > free_bytes and not args.force_extract:
            print(
                f"[eszs] SKIP full extraction: uncompressed={total_uncompressed/1e9:.2f} GB, "
                f"free={free_bytes/1e9:.2f} GB (would breach {MIN_FREE_BYTES/1e9:.0f} GB safety margin). "
                f"Archive verified on disk (sha256={digest}) and all members indexed in manifest.",
                file=sys.stderr,
                flush=True,
            )
            return 0
        extracted_dir.mkdir(parents=True, exist_ok=True)
        print(f"[eszs] extracting with {sevenz} to {extracted_dir}...", file=sys.stderr, flush=True)
        subprocess.run(
            [sevenz, "x", "-y", f"-o{extracted_dir}", str(archive_path)],
            check=True,
        )
        marker.write_text(f"sha256={digest}\n", encoding="utf-8")

    index_eszs_extracted(extracted_dir, existing)
    save_manifest(manifest_path, existing)
    return 0


def append_ledger_entries(ledger_path: Path, entries: list[dict[str, Any]]) -> None:
    if not entries:
        return
    ledger_path.parent.mkdir(parents=True, exist_ok=True)
    with ledger_path.open("a", encoding="utf-8") as f:
        for e in entries:
            f.write(json.dumps(e, ensure_ascii=False, separators=(",", ":")) + "\n")


def load_ledger(ledger_path: Path) -> dict[tuple[str, str], str]:
    seen: dict[tuple[str, str], str] = {}
    if not ledger_path.exists():
        return seen
    with ledger_path.open("r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                obj = json.loads(line)
            except json.JSONDecodeError:
                continue
            if obj.get("item") and obj.get("item_path") and obj.get("sha256"):
                seen[(obj["item"], obj["item_path"])] = obj["sha256"]
    return seen


def priority_sort_key(row: dict[str, Any]) -> tuple[int, int, str, str]:
    """Order downloads: roblox-place-* -> uncopylocked -> 2006-2016/priority -> versioned -> rest."""
    item = row["item"]
    item_path = row["item_path"]
    kind = row.get("kind", "saveinstance")
    year = row.get("year")
    if item.startswith("roblox-place-"):
        tier = 0
    elif kind == "uncopylocked":
        tier = 1
    elif (isinstance(year, int) and 2006 <= year <= 2016) or is_priority_bulk(row):
        tier = 2
    elif kind == "versioned" or row.get("version_tag"):
        tier = 3
    else:
        tier = 4
    yr_key = year if isinstance(year, int) else 9999
    return (tier, yr_key, item, item_path)


def cmd_merge(args: argparse.Namespace) -> int:
    primary = Path(args.manifest)
    rows = load_manifest(primary)
    added = 0
    updated = 0
    for src_str in args.sources:
        src = Path(src_str)
        if not src.exists():
            print(f"[merge] skip missing {src}", file=sys.stderr, flush=True)
            continue
        other = load_manifest(src)
        for key, row in other.items():
            if key not in rows:
                rows[key] = row
                added += 1
            else:
                cur = rows[key]
                changed = False
                if row.get("sha256") and not cur.get("sha256"):
                    cur["sha256"] = row["sha256"]
                    cur.pop("download_error", None)
                    changed = True
                if row.get("ia_title") and not cur.get("ia_title"):
                    cur["ia_title"] = row["ia_title"]
                    changed = True
                if row.get("esz_title") and not cur.get("esz_title"):
                    cur["esz_title"] = row["esz_title"]
                    changed = True
                if row.get("download_error") and not cur.get("sha256") and not cur.get("download_error"):
                    cur["download_error"] = row["download_error"]
                    changed = True
                if changed:
                    updated += 1
    save_manifest(primary, rows)
    print(f"[merge] done: +{added} new, {updated} updated, total={len(rows)}", file=sys.stderr, flush=True)
    return 0


def cmd_sync_ledger(args: argparse.Namespace) -> int:
    manifest_path = Path(args.manifest)
    ledger_path = Path(args.ledger)
    rows = load_manifest(manifest_path)
    seen = load_ledger(ledger_path)

    # 1. Merge ledger sha256s into manifest
    manifest_updated = 0
    for key, digest in seen.items():
        if key in rows and not rows[key].get("sha256"):
            rows[key]["sha256"] = digest
            rows[key].pop("download_error", None)
            manifest_updated += 1
    if manifest_updated:
        save_manifest(manifest_path, rows)

    # 2. Append manifest sha256s missing from ledger
    to_append: list[dict[str, Any]] = []
    now = int(time.time())
    for key in sorted(rows.keys()):
        row = rows[key]
        if row.get("sha256") and key not in seen:
            to_append.append(
                {
                    "item": row["item"],
                    "item_path": row["item_path"],
                    "bytes": row["bytes"],
                    "sha256": row["sha256"],
                    "ts": now,
                }
            )
    append_ledger_entries(ledger_path, to_append)
    print(
        f"[sync-ledger] ledger={ledger_path} (+{len(to_append)} appended, total={len(seen) + len(to_append)}), "
        f"manifest_updated={manifest_updated}",
        file=sys.stderr,
        flush=True,
    )
    return 0


def cmd_download(args: argparse.Namespace) -> int:
    manifest_path = Path(args.manifest)
    dest_root = Path(args.dest)
    ledger_path = Path(args.sha256_ledger) if args.sha256_ledger else None
    rows = load_manifest(manifest_path)
    ledger_seen = load_ledger(ledger_path) if ledger_path else {}

    # Hydrate manifest from ledger if any entries are missing in manifest
    for key, digest in ledger_seen.items():
        if key in rows and not rows[key].get("sha256"):
            rows[key]["sha256"] = digest
            rows[key].pop("download_error", None)

    targets: list[tuple[str, str]] = []
    for key, row in rows.items():
        item = row["item"]
        if item == ESZS_ITEM:
            continue
        if args.source == "priority-bulk":
            if not is_priority_bulk(row):
                continue
        elif args.source == "roblox-place":
            if not item.startswith("roblox-place-"):
                continue
        elif args.source == "all-priority":
            if not (is_priority_bulk(row) or item.startswith("roblox-place-")):
                continue
        elif args.source == "all":
            pass
        else:
            raise ValueError(f"unknown source: {args.source}")
        targets.append(key)

    # Priority order: roblox-place-* -> uncopylocked -> 2006-2016/priority -> versioned -> rest
    targets.sort(key=lambda k: priority_sort_key(rows[k]))
    if args.limit and args.limit > 0:
        targets = targets[: args.limit]

    # Filter already completed
    todo: list[tuple[str, str]] = []
    already_ok = 0
    new_ledger_rows: list[dict[str, Any]] = []
    now = int(time.time())
    for key in targets:
        row = rows[key]
        out_path = dest_root / row["item"] / safe_rel_path(row["item_path"])
        if row.get("sha256") and out_path.exists() and (not row["bytes"] or out_path.stat().st_size == row["bytes"]):
            already_ok += 1
            if ledger_path and key not in ledger_seen:
                new_ledger_rows.append(
                    {
                        "item": row["item"],
                        "item_path": row["item_path"],
                        "bytes": row["bytes"],
                        "sha256": row["sha256"],
                        "ts": now,
                    }
                )
                ledger_seen[key] = row["sha256"]
            continue
        if out_path.exists() and row["bytes"] and out_path.stat().st_size == row["bytes"]:
            # Already on disk with exact size; hash and record
            digest = sha256_file(out_path)
            row["sha256"] = digest
            row.pop("download_error", None)
            already_ok += 1
            if ledger_path and key not in ledger_seen:
                new_ledger_rows.append(
                    {
                        "item": row["item"],
                        "item_path": row["item_path"],
                        "bytes": row["bytes"],
                        "sha256": digest,
                        "ts": now,
                    }
                )
                ledger_seen[key] = digest
            continue
        todo.append(key)

    if already_ok:
        save_manifest(manifest_path, rows)
    if ledger_path and new_ledger_rows:
        append_ledger_entries(ledger_path, new_ledger_rows)

    total_bytes = sum(rows[k]["bytes"] for k in todo)
    print(
        f"[download] source={args.source} matched={len(targets)} already_ok={already_ok} "
        f"todo={len(todo)} ({total_bytes/1e9:.2f} GB) concurrency={min(args.concurrency, MAX_CONCURRENCY)}",
        file=sys.stderr,
        flush=True,
    )
    if not todo:
        return 0

    lock = threading.Lock()
    done_count = 0
    ok_count = 0
    err_count = 0
    bytes_done = 0
    pending_ledger: list[dict[str, Any]] = []
    t0 = time.monotonic()

    def worker(key: tuple[str, str]) -> tuple[tuple[str, str], str | None, int, str | None]:
        row = rows[key]
        out_path = dest_root / row["item"] / safe_rel_path(row["item_path"])
        try:
            digest, actual = download_file_with_retry(row["url"], out_path, expected_bytes=row["bytes"])
            return key, digest, actual, None
        except Exception as e:
            return key, None, 0, str(e)

    with concurrent.futures.ThreadPoolExecutor(max_workers=min(args.concurrency, MAX_CONCURRENCY)) as ex:
        for key, digest, actual, err in ex.map(worker, todo):
            with lock:
                done_count += 1
                row = rows[key]
                if err:
                    err_count += 1
                    row["download_error"] = err
                    print(f"[download] FAIL {key[0]}/{key[1]}: {err}", file=sys.stderr, flush=True)
                else:
                    ok_count += 1
                    bytes_done += actual
                    row["sha256"] = digest
                    if actual and not row["bytes"]:
                        row["bytes"] = actual
                    row.pop("download_error", None)
                    if ledger_path and digest:
                        pending_ledger.append(
                            {
                                "item": row["item"],
                                "item_path": row["item_path"],
                                "bytes": row["bytes"],
                                "sha256": digest,
                                "ts": int(time.time()),
                            }
                        )
                if done_count % 25 == 0 or done_count == len(todo):
                    save_manifest(manifest_path, rows)
                    if ledger_path and pending_ledger:
                        append_ledger_entries(ledger_path, pending_ledger)
                        pending_ledger.clear()
                    elapsed = max(time.monotonic() - t0, 0.001)
                    rate_mb = (bytes_done / 1e6) / elapsed
                    print(
                        f"[download] {done_count}/{len(todo)} ok={ok_count} err={err_count} "
                        f"downloaded={bytes_done/1e9:.2f} GB rate={rate_mb:.2f} MB/s",
                        file=sys.stderr,
                        flush=True,
                    )

    save_manifest(manifest_path, rows)
    if ledger_path and pending_ledger:
        append_ledger_entries(ledger_path, pending_ledger)
    return 0


def cmd_stats(args: argparse.Namespace) -> int:
    rows = load_manifest(Path(args.manifest))
    by_source: Counter[str] = Counter()
    bytes_by_source: Counter[str] = Counter()
    dl_by_source: Counter[str] = Counter()
    dl_bytes_by_source: Counter[str] = Counter()
    by_kind: Counter[str] = Counter()
    bytes_by_kind: Counter[str] = Counter()
    by_year: Counter[str] = Counter()
    failures: list[dict[str, Any]] = []

    total_bytes = 0
    dl_files = 0
    dl_bytes = 0
    prio_bulk_count = 0
    prio_bulk_bytes = 0

    for row in rows.values():
        item = row["item"]
        src = "roblox-place-*" if item.startswith("roblox-place-") else item
        b = int(row.get("bytes") or 0)
        total_bytes += b
        by_source[src] += 1
        bytes_by_source[src] += b
        by_kind[row["kind"]] += 1
        bytes_by_kind[row["kind"]] += b
        y = str(row["year"]) if row.get("year") else "unknown"
        by_year[y] += 1

        if is_priority_bulk(row):
            prio_bulk_count += 1
            prio_bulk_bytes += b

        if row.get("sha256"):
            dl_files += 1
            dl_bytes += b
            dl_by_source[src] += 1
            dl_bytes_by_source[src] += b
        if row.get("download_error"):
            failures.append(row)

    summary = {
        "total_rows": len(rows),
        "total_gb": round(total_bytes / 1e9, 3),
        "downloaded_files": dl_files,
        "downloaded_gb": round(dl_bytes / 1e9, 3),
        "priority_bulk_files": prio_bulk_count,
        "priority_bulk_gb": round(prio_bulk_bytes / 1e9, 3),
        "by_source": {
            s: {
                "files": by_source[s],
                "gb": round(bytes_by_source[s] / 1e9, 3),
                "downloaded_files": dl_by_source[s],
                "downloaded_gb": round(dl_bytes_by_source[s] / 1e9, 3),
            }
            for s in sorted(by_source)
        },
        "by_kind": {
            k: {"files": by_kind[k], "gb": round(bytes_by_kind[k] / 1e9, 3)}
            for k, _ in by_kind.most_common()
        },
        "by_year": dict(sorted(by_year.items())),
        "failure_count": len(failures),
        "failures": [
            {"item": f["item"], "item_path": f["item_path"], "error": f["download_error"]}
            for f in failures
        ],
    }
    print(json.dumps(summary, indent=2))
    return 0


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description="Archive.org Roblox place harvest pipeline")
    p.add_argument(
        "--manifest",
        default="tools/rbx-archive/manifest.jsonl",
        help="Path to manifest.jsonl",
    )
    sub = p.add_subparsers(dest="cmd", required=True)

    pe = sub.add_parser("enumerate", help="Enumerate IA metadata into manifest.jsonl")
    pe.add_argument("--concurrency", type=int, default=4, help="Max concurrent IA metadata requests (<= 4)")
    pe.add_argument("--skip-bulk", action="store_true")
    pe.add_argument("--skip-places", action="store_true")
    pe.add_argument("--eszs-dir", default=None, help="Path to extracted eszs directory to index")
    pe.set_defaults(func=cmd_enumerate)

    pz = sub.add_parser("download-eszs", help="Download, extract, and index eszs 7z archive")
    pz.add_argument("--dest", required=True, help="Root download directory (on host-bench)")
    pz.add_argument("--force-extract", action="store_true", help="Extract even if disk headroom < 10 GiB")
    pz.set_defaults(func=cmd_download_eszs)

    pt = sub.add_parser("backfill-titles", help="Backfill ia_title on roblox-place-* manifest rows")
    pt.set_defaults(func=cmd_backfill_titles)

    pd = sub.add_parser("download", help="Download selected files and verify sha256")
    pd.add_argument("--dest", required=True, help="Root download directory (on host-bench)")
    pd.add_argument(
        "--source",
        choices=("priority-bulk", "roblox-place", "all-priority", "all"),
        default="all-priority",
    )
    pd.add_argument("--concurrency", type=int, default=6, help="Max concurrent downloads (<= 8)")
    pd.add_argument("--limit", type=int, default=0, help="Optional cap on number of files")
    pd.add_argument("--sha256-ledger", default=None, help="Append-only sha256 JSONL ledger path")
    pd.set_defaults(func=cmd_download)

    pm = sub.add_parser("merge", help="Merge secondary manifest JSONL files into --manifest")
    pm.add_argument("sources", nargs="+", help="Secondary manifest JSONL paths")
    pm.set_defaults(func=cmd_merge)

    pl = sub.add_parser("sync-ledger", help="Bidirectionally sync sha256.jsonl ledger and manifest")
    pl.add_argument("--ledger", required=True, help="Path to sha256.jsonl ledger")
    pl.set_defaults(func=cmd_sync_ledger)

    ps = sub.add_parser("stats", help="Print JSON summary of manifest.jsonl")
    ps.set_defaults(func=cmd_stats)

    return p


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if hasattr(args, "concurrency"):
        args.concurrency = max(1, min(args.concurrency, MAX_CONCURRENCY))
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
