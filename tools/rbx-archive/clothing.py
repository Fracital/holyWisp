#!/usr/bin/env python3
"""Broad, resumable Archive.org sweep for Roblox clothing and assets.

Stdlib-only (Python 3.10+). Supports:
  - `enumerate`: sweeps Archive.org advancedsearch queries and known Roblox
    archive items, expands `/metadata/<identifier>` file lists, classifies each
    file by extension and path, and appends rows to `tools/rbx-archive/clothing.jsonl`
    with a resumable cursor in `tools/rbx-archive/clothing.state.json`.
  - `download`: resumable, hash-verified downloader into `~/rbx-archive/clothing`
    with >= 10 GiB free-space guard and rate limiting.
  - `stats`: prints counts by kind, category, IA item, total bytes, and
    downloaded count.
  - `hunt`: probes Archive.org for additional archived Roblox catalogs using
    ZIP central-directory inspection over HTTP Range and appends new
    identifiers as `kind: "archive"`.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import datetime as dt
import email.utils
import hashlib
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
from collections import Counter
from pathlib import Path
from typing import Any

USER_AGENT = "holyWisp-rbx-archive/1.0 (+https://github.com/MercuryWorkshop/wisp-protocol)"

KNOWN_ITEMS = [
    "roblox-studio-textures",
    "ROBLOX20072013",
    "studio-2013-archive",
    "dynablocks",
    "roblox-2009-client",
    "2019-2020-roblox-client",
    "roblox-rbxlx-bulk-archive",
    "eszs-roblox-place-archive-v-2.4.3",
]

CLOTHING_TERMS = [
    "catalog",
    "clothing",
    "shirt",
    "pants",
    "hat",
    "accessory",
    "outfit",
    "avatar",
    "rbxm",
    "model",
    "dress",
    "uniform",
    "costume",
    "shoes",
    "mask",
    "tool",
    "decal",
    "texture",
    "classic catalog",
    "free catalog",
    "limited",
    "vip",
    "premium",
    "badges",
    "audio",
    "animation",
    "mesh",
    "png",
    "thumbnails",
]

DEFAULT_QUERIES = [
    *(f'roblox AND "{term}"' if " " in term else f"roblox AND {term}" for term in CLOTHING_TERMS),
    "subject:roblox",
    "creator:roblox",
    "collection:roblox",
    "title:(roblox catalog)",
]

META_SKIP_SUFFIXES = (
    "_files.xml",
    "_meta.xml",
    "_meta.sqlite",
    "_reviews.xml",
    "_archive.torrent",
)

CLOTHING_MODEL_EXTS = (".rbxm", ".rbxmx", ".obj", ".fbx")
MESH_ARCHIVE_EXTS = (".zip", ".7z", ".rar")
IMAGE_EXTS = (".png", ".jpg", ".jpeg", ".gif", ".webp", ".bmp", ".tga", ".dds")

CLOTHING_PATH_RE = re.compile(
    r"(?:^|[/_\-. ])(cloth(?:es|ing)?|shirt|t-?shirt|pants|jeans|shorts|hat|cap|"
    r"helmet|crown|accessory|accessories|outfit|avatar|dress|skirt|uniform|"
    r"costume|suit|jacket|hoodie|sweater|vest|shoe|shoes|boot|boots|sneaker|"
    r"mask|hair|face|glasses|wings|cape|shoulder|waist|neck|catalog|template)(?:$|[/_\-. ])",
    re.I,
)

CATEGORY_RULES: list[tuple[str, re.Pattern[str]]] = [
    ("shirt", re.compile(r"(?:^|[/_\-. ])(t-?shirt|shirt|hoodie|sweater|jacket|vest|top|jersey)(?:$|[/_\-. ])", re.I)),
    ("pants", re.compile(r"(?:^|[/_\-. ])(pants|jeans|shorts|trousers|leggings)(?:$|[/_\-. ])", re.I)),
    ("dress", re.compile(r"(?:^|[/_\-. ])(dress|skirt|gown)(?:$|[/_\-. ])", re.I)),
    ("uniform", re.compile(r"(?:^|[/_\-. ])(uniform|military|police|guard|army)(?:$|[/_\-. ])", re.I)),
    ("costume", re.compile(r"(?:^|[/_\-. ])(costume|cosplay|halloween|suit)(?:$|[/_\-. ])", re.I)),
    ("shoes", re.compile(r"(?:^|[/_\-. ])(shoes?|boots?|sneakers?|sandals?)(?:$|[/_\-. ])", re.I)),
    ("mask", re.compile(r"(?:^|[/_\-. ])(mask|balaclava|visor)(?:$|[/_\-. ])", re.I)),
    ("hat", re.compile(r"(?:^|[/_\-. ])(hat|cap|helmet|crown|beanie|fedora|tophat|bandana|headgear)(?:$|[/_\-. ])", re.I)),
    ("face", re.compile(r"(?:^|[/_\-. ])(face|eyes|smile|expression)(?:$|[/_\-. ])", re.I)),
    ("accessory", re.compile(r"(?:^|[/_\-. ])(accessor(?:y|ies)|glasses|wings|cape|scarf|neck|shoulder|waist|back|gear|hair|bag)(?:$|[/_\-. ])", re.I)),
    ("outfit", re.compile(r"(?:^|[/_\-. ])(outfit|avatar|bundle|package|look)(?:$|[/_\-. ])", re.I)),
    ("tool", re.compile(r"(?:^|[/_\-. ])(tool|sword|gun|weapon|blaster|gear)(?:$|[/_\-. ])", re.I)),
    ("decal", re.compile(r"(?:^|[/_\-. ])(decal|sticker|spray|poster|sign)(?:$|[/_\-. ])", re.I)),
    ("audio", re.compile(r"(?:^|[/_\-. ])(audio|sound|music|sfx|song|track)(?:$|[/_\-. ])", re.I)),
    ("animation", re.compile(r"(?:^|[/_\-. ])(anim(?:ation)?|emote|dance|pose|rig)(?:$|[/_\-. ])", re.I)),
    ("mesh", re.compile(r"(?:^|[/_\-. ])(mesh|obj|fbx|3d)(?:$|[/_\-. ])", re.I)),
    ("model", re.compile(r"(?:^|[/_\-. ])(model|rbxm|rbxmx|prefab|pack)(?:$|[/_\-. ])", re.I)),
    ("texture", re.compile(r"(?:^|[/_\-. ])(texture|tex|material|skybox|gui|ui|icon|sprite|thumb(?:nail)?|tile|cover|logo)(?:$|[/_\-. ])", re.I)),
]

YEAR_RE = re.compile(r"(?<!\d)(20(?:0[4-9]|1\d|2[0-6]))(?!\d)")

MAX_CONCURRENCY = 4
MIN_HOST_INTERVAL = 1.0
MAX_RETRIES = 6
DEFAULT_TIMEOUT = 45
DOWNLOAD_TIMEOUT = 180
MIN_FREE_BYTES = 10 * 1024 * 1024 * 1024  # Keep >= 10 GiB free
DEFAULT_OUT = "tools/rbx-archive/clothing.jsonl"
DEFAULT_STATE = "tools/rbx-archive/clothing.state.json"
DEFAULT_DOWNLOADED = "tools/rbx-archive/clothing.downloaded.jsonl"
DEFAULT_DEST = os.path.expanduser("~/rbx-archive/clothing")


def utc_now_iso() -> str:
    return dt.datetime.now(dt.timezone.utc).replace(microsecond=0).isoformat().replace("+00:00", "Z")


def parse_retry_after(value: str | None) -> float | None:
    if not value:
        return None
    val = value.strip()
    if val.isdigit():
        return max(0.0, min(float(val), 120.0))
    try:
        parsed = email.utils.parsedate_to_datetime(val)
        if parsed.tzinfo is None:
            parsed = parsed.replace(tzinfo=dt.timezone.utc)
        delta = (parsed - dt.datetime.now(dt.timezone.utc)).total_seconds()
        return max(0.0, min(delta, 120.0))
    except (TypeError, ValueError):
        return None


class HostRateLimiter:
    """Enforces max concurrent requests and minimum spacing per host."""

    def __init__(self, max_per_host: int = MAX_CONCURRENCY, min_interval: float = MIN_HOST_INTERVAL) -> None:
        self.max_per_host = max(1, min(max_per_host, MAX_CONCURRENCY))
        self.min_interval = max(0.0, min_interval)
        self._guard = threading.Lock()
        self._sems: dict[str, threading.Semaphore] = {}
        self._next_at: dict[str, float] = {}

    def _host_key(self, url: str) -> str:
        return urllib.parse.urlsplit(url).netloc.lower()

    def _get_sem(self, host: str) -> threading.Semaphore:
        with self._guard:
            sem = self._sems.get(host)
            if sem is None:
                sem = threading.Semaphore(self.max_per_host)
                self._sems[host] = sem
            return sem

    def _wait_slot(self, host: str) -> None:
        if self.min_interval <= 0:
            return
        while True:
            with self._guard:
                now = time.monotonic()
                target = self._next_at.get(host, 0.0)
                if now >= target:
                    self._next_at[host] = now + self.min_interval
                    return
                wait_s = target - now
            time.sleep(wait_s)

    def acquire(self, url: str) -> tuple[str, threading.Semaphore]:
        host = self._host_key(url)
        sem = self._get_sem(host)
        sem.acquire()
        self._wait_slot(host)
        return host, sem

    def backoff_host(self, host: str, delay_s: float) -> None:
        with self._guard:
            target = time.monotonic() + delay_s
            if target > self._next_at.get(host, 0.0):
                self._next_at[host] = target


LIMITER = HostRateLimiter(max_per_host=MAX_CONCURRENCY, min_interval=MIN_HOST_INTERVAL)


def ia_download_url(item: str, filename: str) -> str:
    quoted = urllib.parse.quote(filename, safe="/")
    return f"https://archive.org/download/{urllib.parse.quote(item, safe='')}/{quoted}"


def http_get_json(url: str, timeout: int = DEFAULT_TIMEOUT) -> dict[str, Any]:
    last_err: Exception | None = None
    for attempt in range(MAX_RETRIES):
        host, sem = LIMITER.acquire(url)
        try:
            req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                return json.loads(resp.read().decode("utf-8", "replace"))
        except urllib.error.HTTPError as e:
            last_err = e
            if e.code in (429, 500, 502, 503, 504):
                ra = parse_retry_after(e.headers.get("Retry-After"))
                delay = ra if ra is not None else min(60.0, (2.0 ** attempt) + random.uniform(0.2, 1.0))
                LIMITER.backoff_host(host, min(delay, 30.0))
                sem.release()
                sem = None
                time.sleep(delay)
                continue
            raise
        except (urllib.error.URLError, TimeoutError, OSError, json.JSONDecodeError) as e:
            last_err = e
            delay = min(30.0, (1.8 ** attempt) + random.uniform(0.2, 0.8))
            sem.release()
            sem = None
            time.sleep(delay)
        finally:
            if sem is not None:
                sem.release()
    raise RuntimeError(f"Failed GET {url}: {last_err}")


def fetch_item_metadata(item: str, timeout: int = DEFAULT_TIMEOUT) -> dict[str, Any]:
    return http_get_json(f"https://archive.org/metadata/{urllib.parse.quote(item, safe='')}", timeout=timeout)


def ia_advanced_search(
    query: str,
    rows: int = 200,
    page: int = 1,
    sort: str = "downloads desc",
    fields: list[str] | None = None,
) -> dict[str, Any]:
    fl = fields or ["identifier", "title", "item_size", "year"]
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


def is_meta_file(name: str) -> bool:
    low = name.lower()
    if low == "__ia_thumb.jpg":
        return True
    if any(low.endswith(suf) for suf in META_SKIP_SUFFIXES):
        return True
    if low.endswith(".xml") and "/" not in name and ("_files" in low or "_meta" in low or "_reviews" in low):
        return True
    return False


def normalize_year(raw: Any, fallback_text: str = "") -> str:
    if raw is not None:
        s = str(raw).strip()
        m = YEAR_RE.search(s)
        if m:
            return m.group(1)
        if s.isdigit() and len(s) == 4:
            return s
    m = YEAR_RE.search(fallback_text)
    if m:
        return m.group(1)
    return ""


def normalize_title(raw: Any) -> str:
    if isinstance(raw, list):
        return str(raw[0]) if raw else ""
    return str(raw or "").strip()


def derive_category(filename: str, item_title: str = "", item_id: str = "") -> str:
    # Check filename first for highest precision, then item context.
    for cat, pat in CATEGORY_RULES:
        if pat.search(filename):
            return cat
    ctx = f"{item_id} {item_title}"
    for cat, pat in CATEGORY_RULES:
        if pat.search(ctx):
            return cat
    low = filename.lower()
    if low.endswith((".obj", ".fbx")):
        return "mesh"
    if low.endswith((".rbxm", ".rbxmx")):
        return "model"
    if low.endswith((".png", ".jpg", ".jpeg", ".gif", ".webp", ".bmp", ".tga", ".dds")):
        return "texture"
    if low.endswith((".mp3", ".ogg", ".wav", ".flac", ".m4a")):
        return "audio"
    return "other"


def classify_file(filename: str, fmt: str = "") -> str:
    low = filename.lower()
    if low.endswith(CLOTHING_MODEL_EXTS):
        return "clothing"
    if low.endswith(MESH_ARCHIVE_EXTS):
        return "mesh"
    if low.endswith(IMAGE_EXTS):
        if CLOTHING_PATH_RE.search(filename) and low.endswith(".png"):
            return "clothing"
        return "image"
    if fmt.lower() in ("png", "jpeg", "jpg", "gif", "webp"):
        return "image"
    return "other"


def is_roblox_relevant(ident: str, title: str) -> bool:
    comb = f"{ident} {title}".lower()
    return any(tok in comb for tok in ("roblox", "rbx", "dynablock", "bloxia", "bloxburg"))


def build_file_row(
    item: str,
    title: str,
    year: str,
    finfo: dict[str, Any],
    discovered_at: str,
) -> dict[str, Any] | None:
    name = str(finfo.get("name") or "").strip()
    if not name or is_meta_file(name):
        return None
    source = str(finfo.get("source") or "")
    low = name.lower()
    if source == "derivative" and (low.endswith("_thumb.jpg") or low.endswith(".thumbs")):
        return None
    fmt = str(finfo.get("format") or "")
    if fmt == "Item Tile":
        return None
    kind = classify_file(name, fmt)
    category = derive_category(name, title, item)
    size_raw = finfo.get("size")
    try:
        size = int(size_raw) if size_raw not in (None, "") else 0
    except (TypeError, ValueError):
        size = 0
    sha1 = str(finfo.get("sha1") or "").lower()
    md5 = str(finfo.get("md5") or "").lower()
    return {
        "kind": kind,
        "item": item,
        "title": title,
        "year": year,
        "filename": name,
        "url": ia_download_url(item, name),
        "size": size,
        "sha1": sha1,
        "md5": md5,
        "format": fmt,
        "category": category,
        "discovered_at": discovered_at,
    }


def load_queries(spec: str | None) -> list[str]:
    if not spec:
        return list(DEFAULT_QUERIES)
    if spec.startswith("@"):
        p = Path(spec[1:])
        return [ln.strip() for ln in p.read_text(encoding="utf-8").splitlines() if ln.strip() and not ln.strip().startswith("#")]
    return [q.strip() for q in spec.split(",") if q.strip()]


def load_state(state_path: Path) -> dict[str, Any]:
    if state_path.exists():
        try:
            data = json.loads(state_path.read_text(encoding="utf-8"))
            if isinstance(data, dict):
                return data
        except (OSError, json.JSONDecodeError):
            pass
    return {
        "known_done": [],
        "query_index": 0,
        "page": 1,
        "last_identifier": "",
        "seen_items": [],
        "updated_at": "",
    }


def save_state(state_path: Path, state: dict[str, Any]) -> None:
    state_path.parent.mkdir(parents=True, exist_ok=True)
    state["updated_at"] = utc_now_iso()
    tmp = state_path.with_suffix(state_path.suffix + ".tmp")
    tmp.write_text(json.dumps(state, indent=2) + "\n", encoding="utf-8")
    os.replace(tmp, state_path)


def expand_item(item: str, hint_title: str = "", hint_year: str = "", max_files: int = 0) -> tuple[str, list[dict[str, Any]], str | None]:
    timeout = 120 if item == "roblox-rbxlx-bulk-archive" else DEFAULT_TIMEOUT
    try:
        meta = fetch_item_metadata(item, timeout=timeout)
    except Exception as exc:
        return item, [], str(exc)
    md = meta.get("metadata") or {}
    title = normalize_title(md.get("title")) or hint_title or item
    year = normalize_year(md.get("year") or md.get("date") or hint_year, f"{title} {item}")
    files = meta.get("files") or []
    now = utc_now_iso()
    rows: list[dict[str, Any]] = []
    for finfo in files:
        row = build_file_row(item, title, year, finfo, now)
        if row is not None:
            rows.append(row)
            if max_files > 0 and len(rows) >= max_files:
                break
    return item, rows, None


def append_jsonl(path: Path, rows: list[dict[str, Any]]) -> None:
    if not rows:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("a", encoding="utf-8") as fh:
        for r in rows:
            fh.write(json.dumps(r, ensure_ascii=False) + "\n")


def cmd_enumerate(args: argparse.Namespace) -> int:
    global LIMITER
    LIMITER = HostRateLimiter(max_per_host=min(args.workers, MAX_CONCURRENCY), min_interval=args.min_interval)

    out_path = Path(args.out)
    state_path = Path(args.state)
    queries = load_queries(args.queries)

    if args.reset:
        out_path.unlink(missing_ok=True)
        state_path.unlink(missing_ok=True)
        print(f"[enumerate] reset {out_path} and {state_path}", flush=True)

    state = load_state(state_path)
    seen_items: set[str] = set(state.get("seen_items") or [])
    known_done: set[str] = set(state.get("known_done") or [])
    total_rows_added = 0
    items_expanded = 0

    def record_batch(batch: list[tuple[str, str, str]], is_known: bool = False) -> None:
        nonlocal total_rows_added, items_expanded
        if not batch:
            return
        with concurrent.futures.ThreadPoolExecutor(max_workers=min(args.workers, MAX_CONCURRENCY)) as ex:
            futs = [ex.submit(expand_item, ident, title, year, args.max_files_per_item) for ident, title, year in batch]
            for fut in concurrent.futures.as_completed(futs):
                ident, rows, err = fut.result()
                items_expanded += 1
                if err:
                    print(f"[enumerate] WARN {ident}: {err}", file=sys.stderr, flush=True)
                    seen_items.add(ident)
                    if is_known:
                        known_done.add(ident)
                    continue
                if rows:
                    append_jsonl(out_path, rows)
                    total_rows_added += len(rows)
                seen_items.add(ident)
                if is_known:
                    known_done.add(ident)
                state["last_identifier"] = ident
                state["seen_items"] = sorted(seen_items)
                state["known_done"] = sorted(known_done)
                if items_expanded % 10 == 0 or is_known:
                    save_state(state_path, state)
                print(
                    f"  [item {items_expanded}] {ident}: +{len(rows)} rows (total added={total_rows_added})",
                    flush=True,
                )

    # 1. Expand well-known IA identifiers first.
    if not args.skip_known:
        known_todo = [(ident, "", "") for ident in KNOWN_ITEMS if ident not in known_done and ident not in seen_items]
        if known_todo:
            print(f"[enumerate] Expanding {len(known_todo)} known IA items...", flush=True)
            for ident, title, year in known_todo:
                if len(seen_items) >= args.max_items:
                    break
                record_batch([(ident, title, year)], is_known=True)
            save_state(state_path, state)

    # 2. Sweep advancedsearch queries with resumable cursor.
    q_idx = int(state.get("query_index") or 0)
    page = int(state.get("page") or 1)
    print(
        f"[enumerate] Sweeping {len(queries)} queries (start query_index={q_idx}, page={page}, "
        f"rows={args.rows}, max_pages={args.max_pages}, max_items={args.max_items})",
        flush=True,
    )

    while q_idx < len(queries) and len(seen_items) < args.max_items:
        query = queries[q_idx]
        while page <= args.max_pages and len(seen_items) < args.max_items:
            try:
                res = ia_advanced_search(query, rows=args.rows, page=page)
            except Exception as exc:
                print(f"[enumerate] WARN search q={query!r} page={page}: {exc}", file=sys.stderr, flush=True)
                break
            resp = res.get("response") or {}
            num_found = int(resp.get("numFound") or 0)
            docs = resp.get("docs") or []
            print(
                f"[search] q[{q_idx + 1}/{len(queries)}]={query!r} page={page} docs={len(docs)} numFound={num_found}",
                flush=True,
            )
            if not docs:
                break

            batch: list[tuple[str, str, str]] = []
            for doc in docs:
                ident = str(doc.get("identifier") or "").strip()
                if not ident or ident in seen_items:
                    continue
                title = normalize_title(doc.get("title"))
                if not is_roblox_relevant(ident, title):
                    continue
                year = normalize_year(doc.get("year"), title)
                batch.append((ident, title, year))
                if len(seen_items) + len(batch) >= args.max_items:
                    break

            record_batch(batch, is_known=False)

            page += 1
            state["query_index"] = q_idx
            state["page"] = page
            state["seen_items"] = sorted(seen_items)
            state["known_done"] = sorted(known_done)
            save_state(state_path, state)

            if page * args.rows > num_found + args.rows:
                break
            if len(docs) < args.rows:
                break

        q_idx += 1
        page = 1
        state["query_index"] = q_idx
        state["page"] = page
        save_state(state_path, state)

    print(
        f"[enumerate] Done. items_expanded={items_expanded}, total_seen={len(seen_items)}, rows_added={total_rows_added}, out={out_path}",
        flush=True,
    )
    return 0


def file_hashes(path: Path, need_sha1: bool, need_md5: bool) -> tuple[str, str]:
    h1 = hashlib.sha1() if need_sha1 else None
    h5 = hashlib.md5() if need_md5 else None
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(1024 * 1024)
            if not chunk:
                break
            if h1 is not None:
                h1.update(chunk)
            if h5 is not None:
                h5.update(chunk)
    return (h1.hexdigest() if h1 else "", h5.hexdigest() if h5 else "")


def safe_rel_name(filename: str) -> str:
    parts = [p for p in filename.replace("\\", "/").split("/") if p not in ("", ".", "..")]
    return "/".join(parts) if parts else "unnamed"


def verify_existing(dest: Path, expected_size: int, expected_sha1: str, expected_md5: str) -> tuple[bool, str]:
    if not dest.exists():
        return False, ""
    actual_size = dest.stat().st_size
    if expected_size > 0 and actual_size != expected_size:
        return False, ""
    if expected_sha1 or expected_md5:
        got_sha1, got_md5 = file_hashes(dest, need_sha1=bool(expected_sha1) or True, need_md5=bool(expected_md5))
        if expected_sha1 and got_sha1 != expected_sha1:
            return False, ""
        if expected_md5 and got_md5 != expected_md5:
            return False, ""
        return True, got_sha1
    got_sha1, _ = file_hashes(dest, need_sha1=True, need_md5=False)
    return True, got_sha1


def download_one(row: dict[str, Any], dest_root: Path) -> tuple[str, int, str, str]:
    item = str(row.get("item") or "unknown")
    rel_name = safe_rel_name(str(row.get("filename") or "unnamed"))
    dest = dest_root / item / rel_name
    expected_size = int(row.get("size") or 0)
    expected_sha1 = str(row.get("sha1") or "").lower()
    expected_md5 = str(row.get("md5") or "").lower()

    ok, sha1_hex = verify_existing(dest, expected_size, expected_sha1, expected_md5)
    if ok:
        return ("skipped", dest.stat().st_size, str(dest.resolve()), sha1_hex)

    usage = shutil.disk_usage(dest_root)
    if usage.free < MIN_FREE_BYTES:
        return ("disk_full", 0, str(dest), "")

    dest.parent.mkdir(parents=True, exist_ok=True)
    part = dest.with_name(dest.name + ".part")
    url = str(row.get("url") or "")
    last_err = ""

    for attempt in range(MAX_RETRIES):
        host, sem = LIMITER.acquire(url)
        try:
            existing = part.stat().st_size if part.exists() else 0
            headers = {"User-Agent": USER_AGENT}
            if existing > 0 and (expected_size == 0 or existing < expected_size):
                headers["Range"] = f"bytes={existing}-"
            else:
                existing = 0

            req = urllib.request.Request(url, headers=headers)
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
            if expected_size > 0 and got != expected_size:
                last_err = f"size mismatch got={got} expected={expected_size}"
                if got > expected_size:
                    part.unlink(missing_ok=True)
                sem.release()
                sem = None
                time.sleep(min(20.0, 1.5 ** attempt))
                continue

            got_sha1, got_md5 = file_hashes(part, need_sha1=True, need_md5=bool(expected_md5))
            if expected_sha1 and got_sha1 != expected_sha1:
                last_err = f"sha1 mismatch got={got_sha1} expected={expected_sha1}"
                part.unlink(missing_ok=True)
                sem.release()
                sem = None
                time.sleep(min(20.0, 1.5 ** attempt))
                continue
            if expected_md5 and got_md5 != expected_md5:
                last_err = f"md5 mismatch got={got_md5} expected={expected_md5}"
                part.unlink(missing_ok=True)
                sem.release()
                sem = None
                time.sleep(min(20.0, 1.5 ** attempt))
                continue

            os.replace(part, dest)
            return ("downloaded", got, str(dest.resolve()), got_sha1)
        except urllib.error.HTTPError as e:
            last_err = f"HTTP {e.code}"
            if e.code == 416:
                part.unlink(missing_ok=True)
            if e.code in (429, 500, 502, 503, 504, 416):
                ra = parse_retry_after(e.headers.get("Retry-After"))
                delay = ra if ra is not None else min(60.0, (2.0 ** attempt) + random.uniform(0.2, 1.0))
                LIMITER.backoff_host(host, min(delay, 30.0))
                sem.release()
                sem = None
                time.sleep(delay)
                continue
            return ("error", 0, f"{url}: {last_err}", "")
        except (urllib.error.URLError, TimeoutError, OSError) as e:
            last_err = str(e)
            sem.release()
            sem = None
            time.sleep(min(30.0, (1.8 ** attempt) + random.uniform(0.2, 1.0)))
        finally:
            if sem is not None:
                sem.release()

    return ("error", 0, f"{url}: {last_err}", "")


def priority_sort_key(row: dict[str, Any]) -> tuple[int, int, str, str]:
    kind_order = {"clothing": 0, "image": 1, "mesh": 2, "other": 3, "archive": 4}
    k = kind_order.get(str(row.get("kind") or "other"), 3)
    sz = int(row.get("size") or 0)
    return (k, sz, str(row.get("item") or ""), str(row.get("filename") or ""))


def cmd_download(args: argparse.Namespace) -> int:
    global LIMITER
    LIMITER = HostRateLimiter(max_per_host=min(args.workers, MAX_CONCURRENCY), min_interval=args.min_interval)

    manifest_path = Path(args.manifest)
    dest_root = Path(args.dest)
    downloaded_log = Path(args.downloaded)
    dest_root.mkdir(parents=True, exist_ok=True)

    rows: list[dict[str, Any]] = []
    with manifest_path.open("r", encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            row = json.loads(line)
            if row.get("kind") == "archive" or not row.get("url"):
                continue
            if args.kind and row.get("kind") != args.kind:
                continue
            sz = int(row.get("size") or 0)
            if args.max_file_bytes > 0 and sz > args.max_file_bytes:
                continue
            rows.append(row)

    rows.sort(key=priority_sort_key)
    if args.limit > 0:
        rows = rows[: args.limit]

    total_expected = sum(int(r.get("size") or 0) for r in rows)
    print(
        f"[download] Selected {len(rows)} files ({total_expected / (1024 * 1024):.2f} MiB) -> {dest_root} "
        f"(workers={min(args.workers, MAX_CONCURRENCY)}, min_interval={args.min_interval}s)",
        flush=True,
    )

    counts: Counter[str] = Counter()
    bytes_ok = 0
    done = 0
    errors: list[str] = []
    lock = threading.Lock()
    disk_full = threading.Event()
    t0 = time.monotonic()

    def worker(row: dict[str, Any]) -> None:
        nonlocal done, bytes_ok
        if disk_full.is_set():
            return
        status, nbytes, info, sha1_hex = download_one(row, dest_root)
        with lock:
            done += 1
            counts[status] += 1
            if status in ("downloaded", "skipped"):
                bytes_ok += nbytes
                if status == "downloaded":
                    append_jsonl(
                        downloaded_log,
                        [
                            {
                                "downloaded_at": utc_now_iso(),
                                "path": info,
                                "bytes": nbytes,
                                "sha1": sha1_hex,
                            }
                        ],
                    )
            elif status == "disk_full":
                disk_full.set()
                errors.append(f"DISK_FULL: {info}")
            else:
                errors.append(info)
            if done % 25 == 0 or done == len(rows):
                elapsed = max(0.001, time.monotonic() - t0)
                print(
                    f"  [{done}/{len(rows)}] new={counts['downloaded']} skip={counts['skipped']} "
                    f"err={counts['error']} {bytes_ok / (1024 * 1024):.2f} MiB ({elapsed:.1f}s)",
                    flush=True,
                )

    with concurrent.futures.ThreadPoolExecutor(max_workers=min(args.workers, MAX_CONCURRENCY)) as ex:
        futs = [ex.submit(worker, r) for r in rows]
        for fut in concurrent.futures.as_completed(futs):
            fut.result()

    print(
        f"[download] Done. new={counts['downloaded']} skip={counts['skipped']} "
        f"err={counts['error']} disk_full={counts['disk_full']} bytes={bytes_ok}",
        flush=True,
    )
    if errors:
        for e in errors[:20]:
            print(f"  ERR: {e}", file=sys.stderr, flush=True)
    return 0 if not disk_full.is_set() else 2


def cmd_stats(args: argparse.Namespace) -> int:
    manifest_path = Path(args.manifest)
    downloaded_path = Path(args.downloaded)

    by_kind_n: Counter[str] = Counter()
    by_kind_b: Counter[str] = Counter()
    by_cat_n: Counter[str] = Counter()
    by_cat_b: Counter[str] = Counter()
    by_item_n: Counter[str] = Counter()
    by_item_b: Counter[str] = Counter()
    total_n = 0
    total_b = 0

    with manifest_path.open("r", encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            r = json.loads(line)
            b = int(r.get("size") or 0)
            k = str(r.get("kind") or "other")
            c = str(r.get("category") or "other")
            it = str(r.get("item") or "unknown")
            total_n += 1
            total_b += b
            by_kind_n[k] += 1
            by_kind_b[k] += b
            by_cat_n[c] += 1
            by_cat_b[c] += b
            by_item_n[it] += 1
            by_item_b[it] += b

    dl_n = 0
    dl_b = 0
    if downloaded_path.exists():
        seen_paths: set[str] = set()
        with downloaded_path.open("r", encoding="utf-8") as fh:
            for line in fh:
                line = line.strip()
                if not line:
                    continue
                try:
                    d = json.loads(line)
                except json.JSONDecodeError:
                    continue
                p = str(d.get("path") or "")
                if p and p not in seen_paths:
                    seen_paths.add(p)
                    dl_n += 1
                    dl_b += int(d.get("bytes") or 0)

    print(f"Total rows: {total_n} ({total_b / (1024 ** 3):.4f} GiB / {total_b:,} B)")
    print(f"Unique IA items: {len(by_item_n)}")
    print(f"Downloaded: {dl_n} files ({dl_b / (1024 * 1024):.2f} MiB / {dl_b:,} B)")
    print("\nBy kind:")
    for k, n in by_kind_n.most_common():
        print(f"  {k:12s} {n:8d} files  {by_kind_b[k] / (1024 * 1024):10.2f} MiB")
    print("\nBy category:")
    for c, n in by_cat_n.most_common():
        print(f"  {c:12s} {n:8d} files  {by_cat_b[c] / (1024 * 1024):10.2f} MiB")
    print("\nTop 20 IA items:")
    for it, n in by_item_n.most_common(20):
        print(f"  {it:44s} {n:7d} files  {by_item_b[it] / (1024 * 1024):10.2f} MiB")
    return 0


def peek_zip_toc(url: str) -> tuple[int, int, list[tuple[str, int]]]:
    host, sem = LIMITER.acquire(url)
    try:
        req = urllib.request.Request(url, method="HEAD", headers={"User-Agent": USER_AGENT})
        with urllib.request.urlopen(req, timeout=30) as r:
            size = int(r.headers.get("Content-Length", 0))
            final_url = r.geturl()
    finally:
        sem.release()

    if size <= 22:
        return size, 0, []
    start = max(0, size - 65557)
    host, sem = LIMITER.acquire(final_url)
    try:
        req = urllib.request.Request(final_url, headers={"User-Agent": USER_AGENT, "Range": f"bytes={start}-{size - 1}"})
        with urllib.request.urlopen(req, timeout=30) as r:
            buf = r.read()
    finally:
        sem.release()

    eocd = buf.rfind(b"PK\x05\x06")
    if eocd < 0:
        return size, 0, []
    _, _, _, _, total_entries, cd_size, cd_offset, _ = struct.unpack_from("<IHHHHIIH", buf, eocd)
    if cd_size == 0 or cd_size > 4 * 1024 * 1024:
        return size, total_entries, []

    host, sem = LIMITER.acquire(final_url)
    try:
        req = urllib.request.Request(
            final_url, headers={"User-Agent": USER_AGENT, "Range": f"bytes={cd_offset}-{cd_offset + cd_size - 1}"}
        )
        with urllib.request.urlopen(req, timeout=60) as r:
            cd = r.read()
    finally:
        sem.release()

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
    global LIMITER
    LIMITER = HostRateLimiter(max_per_host=MAX_CONCURRENCY, min_interval=args.min_interval)

    out_path = Path(args.out)
    known: set[str] = set(KNOWN_ITEMS)
    if out_path.exists():
        with out_path.open("r", encoding="utf-8") as fh:
            for line in fh:
                line = line.strip()
                if not line:
                    continue
                try:
                    known.add(str(json.loads(line).get("item") or ""))
                except json.JSONDecodeError:
                    continue

    hunt_queries = [
        'roblox AND catalog AND (zip OR 7z OR archive OR pack)',
        'roblox AND (clothing OR hats OR accessories) AND (archive OR pack OR collection)',
        'roblox AND (rbxm OR rbxmx) AND (pack OR archive OR collection)',
        'roblox AND (shirt OR pants) AND (template OR archive OR pack)',
    ]

    found_rows: list[dict[str, Any]] = []
    inspected = 0
    for q in hunt_queries:
        try:
            res = ia_advanced_search(q, rows=args.rows, page=1)
        except Exception as exc:
            print(f"[hunt] WARN search {q!r}: {exc}", file=sys.stderr, flush=True)
            continue
        docs = (res.get("response") or {}).get("docs") or []
        print(f"[hunt] q={q!r} -> {len(docs)} candidates", flush=True)
        for doc in docs:
            ident = str(doc.get("identifier") or "").strip()
            if not ident or ident in known:
                continue
            title = normalize_title(doc.get("title"))
            if not is_roblox_relevant(ident, title):
                continue
            year = normalize_year(doc.get("year"), title)
            known.add(ident)
            zip_hits = 0
            try:
                meta = fetch_item_metadata(ident)
                for finfo in meta.get("files") or []:
                    fname = str(finfo.get("name") or "")
                    if not fname.lower().endswith(".zip") or is_meta_file(fname):
                        continue
                    try:
                        _, total_entries, entries = peek_zip_toc(ia_download_url(ident, fname))
                        asset_hits = sum(
                            1 for n, _ in entries if n.lower().endswith((".rbxm", ".rbxmx", ".obj", ".fbx", ".png"))
                        )
                        if asset_hits > 0 or total_entries > 0:
                            zip_hits += asset_hits
                            break
                    except Exception:
                        continue
            except Exception as exc:
                print(f"[hunt] WARN metadata {ident}: {exc}", file=sys.stderr, flush=True)
                continue
            inspected += 1
            size = int(doc.get("item_size") or 0)
            row = {
                "kind": "archive",
                "item": ident,
                "title": title,
                "year": year,
                "filename": "",
                "url": f"https://archive.org/details/{urllib.parse.quote(ident, safe='')}",
                "size": size,
                "sha1": "",
                "md5": "",
                "format": f"ia_item;zip_asset_hits={zip_hits}",
                "category": derive_category(ident, title, ident),
                "discovered_at": utc_now_iso(),
            }
            found_rows.append(row)
            if args.max_new > 0 and len(found_rows) >= args.max_new:
                break
        if args.max_new > 0 and len(found_rows) >= args.max_new:
            break

    append_jsonl(out_path, found_rows)
    print(f"[hunt] Done. inspected={inspected}, appended={len(found_rows)} archive rows to {out_path}", flush=True)
    return 0


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description="Broad resumable Archive.org Roblox clothing and asset harvester")
    sub = p.add_subparsers(dest="cmd", required=True)

    pe = sub.add_parser("enumerate", help="Sweep Archive.org queries and expand item metadata into clothing.jsonl")
    pe.add_argument("--queries", default=None, help="Comma-separated queries or @path/to/queries.txt")
    pe.add_argument("--rows", type=int, default=200, help="Per-query page size (default 200)")
    pe.add_argument("--max-pages", type=int, default=50, help="Max pages per query (default 50)")
    pe.add_argument("--max-items", type=int, default=20000, help="Global cap on IA items seen (default 20000)")
    pe.add_argument("--max-files-per-item", type=int, default=0, help="Optional cap on files recorded per item (0 = unlimited)")
    pe.add_argument("--out", default=DEFAULT_OUT, help=f"Output JSONL path (default {DEFAULT_OUT})")
    pe.add_argument("--state", default=DEFAULT_STATE, help=f"Resume state JSON path (default {DEFAULT_STATE})")
    pe.add_argument("--reset", action="store_true", help="Reset state and output JSONL before running")
    pe.add_argument("--skip-known", action="store_true", help="Skip KNOWN_ITEMS bootstrap")
    pe.add_argument("--workers", type=int, default=MAX_CONCURRENCY, help="Max concurrent workers (capped at 4)")
    pe.add_argument("--min-interval", type=float, default=MIN_HOST_INTERVAL, help="Min seconds between archive.org requests")
    pe.set_defaults(func=cmd_enumerate)

    pd = sub.add_parser("download", help="Resumable hash-verified downloader for clothing.jsonl")
    pd.add_argument("-m", "--manifest", default=DEFAULT_OUT, help=f"Input JSONL path (default {DEFAULT_OUT})")
    pd.add_argument("-d", "--dest", default=DEFAULT_DEST, help=f"Destination directory (default {DEFAULT_DEST})")
    pd.add_argument("--downloaded", default=DEFAULT_DOWNLOADED, help=f"Download ledger JSONL (default {DEFAULT_DOWNLOADED})")
    pd.add_argument("--limit", type=int, default=0, help="Max number of files to download (0 = unlimited)")
    pd.add_argument("--kind", default=None, help="Filter by kind (clothing|image|mesh|other)")
    pd.add_argument("--max-file-bytes", type=int, default=50 * 1024 * 1024, help="Skip files larger than this (0 = unlimited)")
    pd.add_argument("--workers", type=int, default=MAX_CONCURRENCY, help="Max concurrent workers (capped at 4)")
    pd.add_argument("--min-interval", type=float, default=MIN_HOST_INTERVAL, help="Min seconds between archive.org requests")
    pd.set_defaults(func=cmd_download)

    ps = sub.add_parser("stats", help="Show summary statistics for clothing.jsonl")
    ps.add_argument("-m", "--manifest", default=DEFAULT_OUT, help=f"Input JSONL path (default {DEFAULT_OUT})")
    ps.add_argument("--downloaded", default=DEFAULT_DOWNLOADED, help=f"Download ledger JSONL (default {DEFAULT_DOWNLOADED})")
    ps.set_defaults(func=cmd_stats)

    ph = sub.add_parser("hunt", help="Probe Archive.org for additional archived Roblox catalog ZIPs")
    ph.add_argument("--out", default=DEFAULT_OUT, help=f"Output JSONL path (default {DEFAULT_OUT})")
    ph.add_argument("--rows", type=int, default=25, help="Candidates per hunt query")
    ph.add_argument("--max-new", type=int, default=20, help="Cap on new archive rows appended")
    ph.add_argument("--min-interval", type=float, default=MIN_HOST_INTERVAL, help="Min seconds between archive.org requests")
    ph.set_defaults(func=cmd_hunt)

    args = p.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
