#!/usr/bin/env python3
"""
seed_clothing_pg.py - Idempotent Postgres seeder for downloadable clothing and catalog assets
in `roblox_catalog_entries`.

Reads:
  1. `tools/rbx-archive/clothing.jsonl` (manifest of IA clothing/mesh/texture assets)
  2. `tools/rbx-archive/clothing.downloaded.jsonl` (locally verified downloaded files)

For each manifest row with a matching downloaded file, upserts a row into
`roblox_catalog_entries` using a deterministic placeholder `place_id` and `asset_id`
derived from `(item, filename)`.

Uses ctypes against `libpq.so.5` (zero third-party Python dependencies) and
parameterized `PQexecParams` inside a single transaction. Never prints, logs,
or exposes any Postgres DSN, password, or token.
"""

from __future__ import annotations

import argparse
import ctypes
import ctypes.util
import hashlib
import json
import os
import re
import sys
from collections import Counter
from pathlib import Path
from typing import Any


# Placeholder place_id namespace for non-place catalog assets (clothing, meshes, textures).
# `roblox_catalog_entries.place_id` is `BIGINT PRIMARY KEY CHECK (place_id > 0)`, so every
# seeded asset needs a unique positive place_id that cannot collide with real Roblox place IDs
# (which are < 1e12) and stays strictly below JS Number.MAX_SAFE_INTEGER (9_007_199_254_740_991).
# Each asset gets `CLOTHING_PLACE_ID_BASE + (40-bit SHA-256 of item + NUL + filename)`,
# placing all IDs in [900_000_000_000_000, 901_099_511_627_775].
CLOTHING_PLACE_ID_BASE = 900_000_000_000_000
CLOTHING_ID_MASK = (1 << 40) - 1

VALID_ASSET_TYPES = frozenset({
    "shirt",
    "pants",
    "hat",
    "accessory",
    "face",
    "texture",
    "mesh",
    "other",
})


def _deterministic_asset_id(item: str, filename: str) -> int:
    key = f"{item}\0{filename}".encode("utf-8")
    digest = hashlib.sha256(key).digest()
    offset = int.from_bytes(digest[:5], "big") & CLOTHING_ID_MASK
    return CLOTHING_PLACE_ID_BASE + offset


def _derive_asset_type(category: str, kind: str) -> str:
    cat = re.sub(r"[^a-z0-9_-]+", "", (category or "").strip().lower())
    knd = re.sub(r"[^a-z0-9_-]+", "", (kind or "").strip().lower())
    if cat in VALID_ASSET_TYPES:
        if cat == "other" and knd == "mesh":
            return "mesh"
        return cat
    if knd == "mesh":
        return "mesh"
    if knd == "image":
        return "texture"
    return "other"


def _slugify(text: str, asset_id: int) -> str:
    s = re.sub(r"[^a-z0-9]+", "-", (text or "").lower()).strip("-")
    suffix = f"-{asset_id}"
    max_prefix = 96 - len(suffix)
    if not s:
        s = "asset"
    s = s[:max_prefix].rstrip("-") or "asset"
    return f"{s}{suffix}"


def _valid_tag(tag: str) -> str | None:
    t = re.sub(r"[^a-z0-9_-]+", "-", tag.lower()).strip("-")
    if not t:
        return None
    return t[:32]


def _pg_text_array(tags: list[str]) -> str:
    clean: list[str] = []
    seen: set[str] = set()
    for raw in tags:
        t = _valid_tag(raw)
        if t and t not in seen:
            seen.add(t)
            clean.append(t)
            if len(clean) >= 8:
                break
    return "{" + ",".join(clean) + "}"


def _clamp_int(val: Any, lo: int, hi: int, default: int = 0) -> int:
    try:
        n = int(val)
    except (TypeError, ValueError):
        return default
    if n < lo:
        return lo
    if n > hi:
        return hi
    return n


def _build_display_name(item_title: str, filename: str) -> str:
    title = (item_title or "").strip()
    stem = Path(filename or "").stem.strip()
    if title and stem:
        if title.lower() == stem.lower():
            name = title
        else:
            name = f"{title} - {stem}"
    else:
        name = title or stem or "Archived Asset"
    return name[:200]


def _load_downloaded_index(
    downloaded_path: Path,
) -> tuple[
    dict[str, dict[str, Any]],
    dict[tuple[str, str], dict[str, Any]],
    dict[str, dict[str, Any]],
    dict[str, list[dict[str, Any]]],
    int,
]:
    by_sha1: dict[str, dict[str, Any]] = {}
    by_item_file: dict[tuple[str, str], dict[str, Any]] = {}
    by_url: dict[str, dict[str, Any]] = {}
    by_basename: dict[str, list[dict[str, Any]]] = {}
    total_rows = 0

    if not downloaded_path.is_file():
        return by_sha1, by_item_file, by_url, by_basename, total_rows

    with downloaded_path.open("r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                rec = json.loads(line)
            except json.JSONDecodeError:
                continue
            if not isinstance(rec, dict):
                continue
            path_str = str(rec.get("path") or "").strip()
            if not path_str:
                continue
            total_rows += 1
            sha1 = str(rec.get("sha1") or "").strip().lower()
            if sha1:
                by_sha1[sha1] = rec
            item = str(rec.get("item") or "").strip()
            fname = str(rec.get("filename") or "").strip()
            if item and fname:
                by_item_file[(item, fname)] = rec
            url = str(rec.get("url") or "").strip()
            if url:
                by_url[url] = rec
            base = Path(path_str).name
            if base:
                by_basename.setdefault(base, []).append(rec)

    return by_sha1, by_item_file, by_url, by_basename, total_rows


def _match_downloaded(
    row: dict[str, Any],
    by_sha1: dict[str, dict[str, Any]],
    by_item_file: dict[tuple[str, str], dict[str, Any]],
    by_url: dict[str, dict[str, Any]],
    by_basename: dict[str, list[dict[str, Any]]],
) -> dict[str, Any] | None:
    item = str(row.get("item") or "").strip()
    filename = str(row.get("filename") or "").strip()
    if item and filename and (item, filename) in by_item_file:
        return by_item_file[(item, filename)]

    if item and filename:
        base = Path(filename).name
        candidates = by_basename.get(base) or []
        suffix = f"/{item}/{filename}"
        for cand in candidates:
            cpath = str(cand.get("path") or "")
            if cpath.endswith(suffix):
                return cand

    url = str(row.get("url") or "").strip()
    if url and url in by_url:
        return by_url[url]

    sha1 = str(row.get("sha1") or "").strip().lower()
    if sha1 and sha1 in by_sha1:
        return by_sha1[sha1]

    if filename:
        base = Path(filename).name
        candidates = by_basename.get(base) or []
        if len(candidates) == 1:
            return candidates[0]
    return None


def _build_entries(
    manifest_path: Path,
    downloaded_path: Path,
    limit: int,
) -> tuple[list[dict[str, Any]], int, int]:
    by_sha1, by_item_file, by_url, by_basename, dl_count = _load_downloaded_index(downloaded_path)
    entries_by_id: dict[int, dict[str, Any]] = {}
    manifest_rows = 0

    with manifest_path.open("r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                rec = json.loads(line)
            except json.JSONDecodeError:
                continue
            if not isinstance(rec, dict):
                continue
            manifest_rows += 1

            item = str(rec.get("item") or "").strip()
            filename = str(rec.get("filename") or "").strip()
            if not item or not filename:
                continue

            dl = _match_downloaded(rec, by_sha1, by_item_file, by_url, by_basename)
            if not dl:
                continue

            asset_type = _derive_asset_type(str(rec.get("category") or ""), str(rec.get("kind") or ""))
            asset_id = _deterministic_asset_id(item, filename)
            name = _build_display_name(str(rec.get("title") or ""), filename)
            creator = item[:128]
            download_url = str(rec.get("url") or "").strip()[:1024]
            archived_path = str(dl.get("path") or "").strip()[:1024]
            sha1 = (str(dl.get("sha1") or "").strip() or str(rec.get("sha1") or "").strip()).lower()[:64]
            file_size = _clamp_int(dl.get("bytes"), 0, (1 << 62) - 1, -1)
            if file_size < 0:
                file_size = _clamp_int(rec.get("size"), 0, (1 << 62) - 1, 0)
            year = str(rec.get("year") or "").strip()[:16]
            fmt = str(rec.get("format") or "").strip()[:64]

            desc_parts = [f"Archived {asset_type} asset from Internet Archive item {item}."]
            if fmt:
                desc_parts.append(f"Format: {fmt}.")
            if year:
                desc_parts.append(f"Year: {year}.")
            description = " ".join(desc_parts)[:2000]

            tags = ["archive", "asset", asset_type]
            if year:
                tags.append(year)

            entries_by_id[asset_id] = {
                "place_id": asset_id,
                "asset_id": asset_id,
                "slug": _slugify(f"{asset_type}-{Path(filename).stem}", asset_id),
                "place_file": "asset",
                "title": name,
                "description": description,
                "thumbnail_url": "",
                "thumbnail_asset_url": "",
                "tags": _pg_text_array(tags),
                "author_account_id": 1,
                "author_username": creator[:64] or "archive",
                "creator": creator,
                "asset_type": asset_type,
                "download_url": download_url,
                "archived_source": item[:256],
                "archived_path": archived_path,
                "sha1": sha1,
                "file_size": file_size,
                "year": year,
                "genre": asset_type,
                "is_published": True,
            }
            if limit > 0 and len(entries_by_id) >= limit:
                break

    return list(entries_by_id.values()), manifest_rows, dl_count


def _resolve_dsn(explicit_dsn: str | None, env_file: Path | None) -> str:
    if explicit_dsn and explicit_dsn.strip():
        return explicit_dsn.strip()
    for key in ("HOLYWISP_PG_DSN", "FG_POSTGRES_DSN", "DATABASE_URL"):
        val = os.environ.get(key, "").strip()
        if val:
            return val
    if env_file and env_file.is_file():
        with env_file.open("r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#") or "=" not in line:
                    continue
                k, v = line.split("=", 1)
                if k.strip() in ("HOLYWISP_PG_DSN", "FG_POSTGRES_DSN", "DATABASE_URL"):
                    val = v.strip().strip("\"'")
                    if val:
                        return val
    raise RuntimeError("Postgres DSN not found in --dsn, environment, or env file")


class _LibPQ:
    PGRES_COMMAND_OK = 1
    PGRES_TUPLES_OK = 2

    def __init__(self) -> None:
        lib_path = ctypes.util.find_library("pq") or "libpq.so.5"
        self.lib = ctypes.CDLL(lib_path)
        self.lib.PQconnectdb.argtypes = [ctypes.c_char_p]
        self.lib.PQconnectdb.restype = ctypes.c_void_p
        self.lib.PQstatus.argtypes = [ctypes.c_void_p]
        self.lib.PQstatus.restype = ctypes.c_int
        self.lib.PQexec.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
        self.lib.PQexec.restype = ctypes.c_void_p
        self.lib.PQexecParams.argtypes = [
            ctypes.c_void_p,
            ctypes.c_char_p,
            ctypes.c_int,
            ctypes.c_void_p,
            ctypes.POINTER(ctypes.c_char_p),
            ctypes.c_void_p,
            ctypes.c_void_p,
            ctypes.c_int,
        ]
        self.lib.PQexecParams.restype = ctypes.c_void_p
        self.lib.PQresultStatus.argtypes = [ctypes.c_void_p]
        self.lib.PQresultStatus.restype = ctypes.c_int
        self.lib.PQresultErrorMessage.argtypes = [ctypes.c_void_p]
        self.lib.PQresultErrorMessage.restype = ctypes.c_char_p
        self.lib.PQntuples.argtypes = [ctypes.c_void_p]
        self.lib.PQntuples.restype = ctypes.c_int
        self.lib.PQgetvalue.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]
        self.lib.PQgetvalue.restype = ctypes.c_char_p
        self.lib.PQclear.argtypes = [ctypes.c_void_p]
        self.lib.PQfinish.argtypes = [ctypes.c_void_p]

    def connect(self, dsn: str) -> ctypes.c_void_p:
        conn = self.lib.PQconnectdb(dsn.encode("utf-8"))
        if not conn or self.lib.PQstatus(conn) != 0:
            if conn:
                self.lib.PQfinish(conn)
            raise RuntimeError("Failed to connect to Postgres (details redacted)")
        return conn

    def exec_simple(self, conn: ctypes.c_void_p, sql: str) -> None:
        res = self.lib.PQexec(conn, sql.encode("utf-8"))
        try:
            st = self.lib.PQresultStatus(res)
            if st not in (self.PGRES_COMMAND_OK, self.PGRES_TUPLES_OK):
                msg = self.lib.PQresultErrorMessage(res).decode("utf-8", errors="replace").strip()
                raise RuntimeError(f"SQL error: {msg}")
        finally:
            self.lib.PQclear(res)

    def exec_params_scalar(self, conn: ctypes.c_void_p, sql: str, params: list[str]) -> str | None:
        n = len(params)
        encoded = [p.encode("utf-8") for p in params]
        arr = (ctypes.c_char_p * n)(*encoded)
        res = self.lib.PQexecParams(conn, sql.encode("utf-8"), n, None, arr, None, None, 0)
        try:
            st = self.lib.PQresultStatus(res)
            if st not in (self.PGRES_COMMAND_OK, self.PGRES_TUPLES_OK):
                msg = self.lib.PQresultErrorMessage(res).decode("utf-8", errors="replace").strip()
                raise RuntimeError(f"SQL error: {msg}")
            if st == self.PGRES_TUPLES_OK and self.lib.PQntuples(res) > 0:
                return self.lib.PQgetvalue(res, 0, 0).decode("utf-8", errors="replace")
            return None
        finally:
            self.lib.PQclear(res)

    def finish(self, conn: ctypes.c_void_p) -> None:
        self.lib.PQfinish(conn)


UPSERT_SQL = """
INSERT INTO roblox_catalog_entries (
    place_id, slug, place_file, title, description, thumbnail_url, tags,
    author_account_id, author_username, is_published, genre,
    asset_id, creator, asset_type, download_url, thumbnail_asset_url,
    archived_source, archived_path, sha1, file_size, year, updated_at
) VALUES (
    $1::bigint, $2::text, $3::text, $4::text, $5::text, $6::text, $7::text[],
    $8::bigint, $9::text, $10::boolean, $11::text,
    $12::bigint, $13::text, $14::text, $15::text, $16::text,
    $17::text, $18::text, $19::text, $20::bigint, $21::text, NOW()
)
ON CONFLICT (place_id) DO UPDATE SET
    slug = EXCLUDED.slug,
    place_file = EXCLUDED.place_file,
    title = EXCLUDED.title,
    description = EXCLUDED.description,
    thumbnail_url = EXCLUDED.thumbnail_url,
    tags = EXCLUDED.tags,
    author_account_id = EXCLUDED.author_account_id,
    author_username = EXCLUDED.author_username,
    is_published = EXCLUDED.is_published,
    genre = EXCLUDED.genre,
    asset_id = EXCLUDED.asset_id,
    creator = EXCLUDED.creator,
    asset_type = EXCLUDED.asset_type,
    download_url = EXCLUDED.download_url,
    thumbnail_asset_url = EXCLUDED.thumbnail_asset_url,
    archived_source = EXCLUDED.archived_source,
    archived_path = EXCLUDED.archived_path,
    sha1 = EXCLUDED.sha1,
    file_size = EXCLUDED.file_size,
    year = EXCLUDED.year,
    updated_at = NOW()
RETURNING (xmax = 0)::text;
"""


def main() -> int:
    default_dir = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(
        description="Idempotently seed downloaded clothing and catalog assets into roblox_catalog_entries."
    )
    parser.add_argument(
        "--manifest",
        type=Path,
        default=default_dir / "clothing.jsonl",
        help="Path to clothing.jsonl manifest",
    )
    parser.add_argument(
        "--downloaded",
        type=Path,
        default=default_dir / "clothing.downloaded.jsonl",
        help="Path to clothing.downloaded.jsonl download log",
    )
    parser.add_argument(
        "--dsn",
        type=str,
        default="",
        help="Optional Postgres DSN (defaults to HOLYWISP_PG_DSN / FG_POSTGRES_DSN / DATABASE_URL / --env-file)",
    )
    parser.add_argument(
        "--env-file",
        type=Path,
        default=Path("/etc/holywisp/fg.env"),
        help="Optional env file containing HOLYWISP_PG_DSN",
    )
    parser.add_argument(
        "--limit",
        type=int,
        default=0,
        help="Maximum number of matched entries to seed (0 for unlimited)",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Build entries and print summary without touching Postgres",
    )
    parser.add_argument(
        "--stats",
        action="store_true",
        help="Print per-asset_type breakdown and total byte size",
    )
    args = parser.parse_args()

    if not args.manifest.is_file():
        print(f"Manifest not present yet: {args.manifest} (nothing to seed)")
        return 0

    if not args.downloaded.is_file():
        print(f"Downloaded log not present yet: {args.downloaded} (0 matched entries to seed)")
        return 0

    entries, manifest_rows, dl_rows = _build_entries(args.manifest, args.downloaded, args.limit)
    type_counts = Counter(e["asset_type"] for e in entries)
    total_bytes = sum(int(e["file_size"]) for e in entries)

    print(
        f"Prepared {len(entries)} clothing/asset entries "
        f"(manifest_rows={manifest_rows}, downloaded_rows={dl_rows}, total_bytes={total_bytes})"
    )
    if args.stats or args.dry_run:
        if type_counts:
            breakdown = ", ".join(f"{k}={v}" for k, v in sorted(type_counts.items()))
            print(f"Asset type breakdown: {breakdown}")
        else:
            print("Asset type breakdown: none")

    if args.dry_run or not entries:
        return 0

    dsn = _resolve_dsn(args.dsn, args.env_file)
    pq = _LibPQ()
    conn = pq.connect(dsn)
    del dsn

    inserted = 0
    updated = 0
    try:
        pq.exec_simple(conn, "BEGIN")
        for e in entries:
            params = [
                str(e["place_id"]),
                e["slug"],
                e["place_file"],
                e["title"],
                e["description"],
                e["thumbnail_url"],
                e["tags"],
                str(e["author_account_id"]),
                e["author_username"],
                "true" if e["is_published"] else "false",
                e["genre"],
                str(e["asset_id"]),
                e["creator"],
                e["asset_type"],
                e["download_url"],
                e["thumbnail_asset_url"],
                e["archived_source"],
                e["archived_path"],
                e["sha1"],
                str(e["file_size"]),
                e["year"],
            ]
            flag = pq.exec_params_scalar(conn, UPSERT_SQL, params)
            if flag in ("t", "true"):
                inserted += 1
            else:
                updated += 1
        pq.exec_simple(conn, "COMMIT")
        total_assets = pq.exec_params_scalar(
            conn,
            "SELECT count(*)::text FROM roblox_catalog_entries WHERE asset_type <> 'place'",
            [],
        )
    except Exception:
        try:
            pq.exec_simple(conn, "ROLLBACK")
        except Exception:
            pass
        raise
    finally:
        pq.finish(conn)

    print(
        f"Seeded clothing/asset entries: inserted={inserted}, updated={updated}, "
        f"total_non_place_entries={total_assets}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
