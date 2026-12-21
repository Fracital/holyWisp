#!/usr/bin/env python3
"""
seed_catalog_pg.py - Idempotent Postgres seeder for `roblox_catalog_entries`.

Publishes:
  1. ALL real trending games from `tools/rbx-archive/trending.json` (165 games)
  2. All Wayback-enriched games from `tools/rbx-archive/metadata.jsonl`
  3. Top 1,200+ archived classic games from `tools/rbx-archive/games.json`
     (including #74232401 "Murder")

Uses ctypes against `libpq.so.5` (zero third-party Python dependencies) and
parameterized `PQexecParams` inside a single transaction. Never prints, logs,
or exposes any Postgres DSN, password, or token.
"""

from __future__ import annotations

import argparse
import ctypes
import ctypes.util
import json
import os
import re
import sys
from pathlib import Path
from typing import Any


# Pinned place_ids that must always be included if present in games.json
PINNED_PLACE_IDS = {
    74232401,    # Murder (2014)
    4924922222,  # Brookhaven RP
    1818,        # Crossroads
    189707,      # Natural Disaster Survival
    192800,      # Work at a Pizza Place
    155615604,   # Prison Life
    183364845,   # Speed Run 4
    142823291,   # Murder Mystery 2
    1215581239,  # Doomspire Brickbattle
    47324,       # Sword Fights on the Heights IV
    16746,       # Chaos Canyon
}

# Explicit place_id -> staged place_file mapping for iconic games
EXPLICIT_PLACE_FILES: dict[int, str] = {
    1818: "Crossroads.rbxl",
    16746: "Chaos_Canyon.rbxl",
    47324: "Sword_Fights_on_the_Heights_IV.rbxl",
    189707: "Natural_Disaster_Survival.rbxlx",
    192800: "Work_at_a_Pizza_Place.rbxl",
    155615604: "Prison_Life.rbxl",
    183364845: "Speed_Run_4.rbxl",
    142823291: "Murder_Mystery.rbxlx",
    74232401: "Murder_Mystery.rbxlx",
    1215581239: "Doomspire_Brickbattle.rbxl",
    2569453732: "Doomspire_Brickbattle.rbxl",
    32990482: "Flood_Escape.rbxl",
    738339342: "Flood_Escape.rbxl",
    13822889: "Lumber_Tycoon.rbxlx",
    18164449: "Base_Wars.rbxl",
    25415: "Glass_Houses.rbxl",
    65033: "Haunted_Mansion.rbxl",
    112420803: "Catalog_Heaven.rbxl",
    258258996: "Paintball_Classic.rbxl",
    180364455: "Survive_the_Disasters.rbxl",
    16895215: "Rocket_Arena.rbxlx",
    2609668898: "Happy_Home_in_Robloxia.rbxl",
}

DEFAULT_STAGED_PLACES = [
    "Base_Wars.rbxl",
    "Catalog_Heaven.rbxl",
    "Chaos_Canyon.rbxl",
    "Crossroads.rbxl",
    "Doomspire_Brickbattle.rbxl",
    "Flood_Escape.rbxl",
    "Glass_Houses.rbxl",
    "Happy_Home_in_Robloxia.rbxl",
    "Haunted_Mansion.rbxl",
    "Lumber_Tycoon.rbxlx",
    "Murder_Mystery.rbxlx",
    "Natural_Disaster_Survival.rbxlx",
    "Paintball_Classic.rbxl",
    "Prison_Life.rbxl",
    "Rocket_Arena.rbxlx",
    "Speed_Run_4.rbxl",
    "Survive_the_Disasters.rbxl",
    "Sword_Fights_on_the_Heights_IV.rbxl",
    "Work_at_a_Pizza_Place.rbxl",
    "baseplate.rbxl",
]


def _norm_key(text: str) -> str:
    return re.sub(r"[^a-z0-9]+", "", text.lower())


def _slugify(text: str, place_id: int) -> str:
    s = re.sub(r"[^a-z0-9]+", "-", (text or "").lower()).strip("-")
    if not s:
        s = f"place-{place_id}"
    return s[:80].rstrip("-") or f"place-{place_id}"


def _valid_genre(genre: str | None) -> str:
    if not genre:
        return "all"
    g = re.sub(r"[^a-z0-9_-]+", "-", genre.lower()).strip("-")
    if g in ("", "all-genres", "all", "unknown"):
        return "all"
    return g[:32]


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


def _discover_staged_places(places_dir: Path | None) -> dict[str, str]:
    files: list[str] = []
    if places_dir and places_dir.is_dir():
        for entry in sorted(places_dir.iterdir()):
            if entry.is_file() and entry.suffix.lower() in (".rbxl", ".rbxlx", ".rbxm", ".rbxmx"):
                files.append(entry.name)
    if not files:
        files = list(DEFAULT_STAGED_PLACES)
    mapping: dict[str, str] = {}
    for fname in files:
        stem = Path(fname).stem
        k = _norm_key(stem)
        if k and k != "baseplate":
            mapping[k] = fname
    return mapping


def _resolve_place_file(place_id: int, title: str, canonical_id: str, staged_map: dict[str, str]) -> str:
    if place_id in EXPLICIT_PLACE_FILES:
        return EXPLICIT_PLACE_FILES[place_id]
    for candidate in (title, canonical_id):
        k = _norm_key(candidate or "")
        if not k:
            continue
        if k in staged_map:
            return staged_map[k]
        # Match prefix/substring for iconic staged places (e.g. "Crossroads" in "Classic: Crossroads")
        for sk, fname in staged_map.items():
            if len(sk) >= 8 and (sk == k or sk in k):
                return fname
    return "baseplate"


def _load_metadata(meta_path: Path) -> dict[int, dict[str, Any]]:
    merged: dict[int, dict[str, Any]] = {}
    if not meta_path.is_file():
        return merged
    with meta_path.open("r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                rec = json.loads(line)
            except json.JSONDecodeError:
                continue
            pid = _clamp_int(rec.get("place_id"), 0, (1 << 62) - 1, 0)
            if pid <= 0:
                continue
            fields = rec.get("fields") or {}
            cur = merged.setdefault(pid, {})
            if rec.get("canonical_title") and not cur.get("canonical_title"):
                cur["canonical_title"] = rec["canonical_title"]
            if rec.get("era_bucket") and not cur.get("era_bucket"):
                cur["era_bucket"] = rec["era_bucket"]
            for k, v in fields.items():
                if v is not None and v != "":
                    if k not in cur or isinstance(v, (int, float)) and v > (cur.get(k) or 0):
                        cur[k] = v
    return merged


def _default_thumbs_dir() -> Path:
    repo_thumbs = Path(__file__).resolve().parent.parent / "roblox-astro" / "public" / "thumbs"
    if repo_thumbs.is_dir():
        return repo_thumbs
    dist_thumbs = Path("/var/www/roblox/dist/thumbs")
    if dist_thumbs.is_dir():
        return dist_thumbs
    return repo_thumbs


def _discover_existing_thumbs(thumbs_dir: Path) -> set[str]:
    if not thumbs_dir.is_dir():
        raise RuntimeError(f"Thumbs directory not found: {thumbs_dir}")
    return {entry.name for entry in thumbs_dir.iterdir() if entry.is_file()}


def _resolve_thumb_url(candidates: list[Any], pid: int, existing_thumbs: set[str]) -> str:
    to_try: list[Any] = list(candidates) + [f"/thumbs/{pid}-thumb.png", f"/thumbs/{pid}-icon.png"]
    for raw in to_try:
        if not isinstance(raw, str):
            continue
        url = raw.strip()
        if not url.startswith("/thumbs/"):
            continue
        fname = url[len("/thumbs/") :].split("?", 1)[0]
        if fname and "/" not in fname and fname in existing_thumbs:
            return f"/thumbs/{fname}"
    return ""


def _build_entries(
    archive_dir: Path,
    places_dir: Path | None,
    thumbs_dir: Path,
    archive_limit: int,
) -> tuple[list[dict[str, Any]], set[str]]:
    staged_map = _discover_staged_places(places_dir)
    existing_thumbs = _discover_existing_thumbs(thumbs_dir)
    meta_by_pid = _load_metadata(archive_dir / "metadata.jsonl")

    entries_by_pid: dict[int, dict[str, Any]] = {}
    used_slugs: set[str] = set()

    def alloc_slug(base: str, place_id: int) -> str:
        s = _slugify(base, place_id)
        if s not in used_slugs:
            used_slugs.add(s)
            return s
        s2 = f"{s[:76].rstrip('-')}-{place_id}"
        used_slugs.add(s2)
        return s2

    # 1. ALL real trending games from trending.json
    trending_path = archive_dir / "trending.json"
    with trending_path.open("r", encoding="utf-8") as f:
        tdata = json.load(f)

    all_chart = (tdata.get("charts") or {}).get("all") or {}
    trending_items = all_chart.get("items") or []
    trending_rank_order = (all_chart.get("rankings") or {}).get("trending") or []
    rank_pos = {int(pid): idx for idx, pid in enumerate(trending_rank_order)}

    for idx, item in enumerate(trending_items):
        pid = _clamp_int(item.get("placeId"), 0, (1 << 62) - 1, 0)
        if pid <= 0:
            continue
        title = (item.get("title") or f"Experience {pid}").strip()[:200]
        canonical_id = str(item.get("canonicalId") or "")
        desc = (item.get("description") or "").strip()[:4000]
        thumb = _resolve_thumb_url(
            [item.get("localThumbUrl"), item.get("thumbnailUrl"), item.get("localIconUrl"), item.get("iconUrl")],
            pid,
            existing_thumbs,
        )
        genre = _valid_genre(item.get("genre"))
        era = str(item.get("era") or "")
        tags = ["trending"]
        if era:
            tags.append(era)
        if genre and genre != "all":
            tags.append(genre)
        if item.get("hasUncopylocked"):
            tags.append("uncopylocked")

        visits = _clamp_int(item.get("visits"), 0, (1 << 62) - 1, 0)
        playing = _clamp_int(item.get("playing"), 0, 2_000_000_000, 0)
        upvotes = _clamp_int(item.get("upvotes"), 0, (1 << 62) - 1, 0)
        downvotes = _clamp_int(item.get("downvotes"), 0, (1 << 62) - 1, 0)
        favorites = _clamp_int(item.get("favoritesCount"), 0, (1 << 62) - 1, 0)
        max_players = _clamp_int(item.get("maxPlayers"), 1, 700, 12)
        author_id = _clamp_int(item.get("creatorUserId"), 1, (1 << 62) - 1, 1)
        author_name = (item.get("creator") or "Roblox").strip()[:64] or "Roblox"

        pos = rank_pos.get(pid, idx)
        curated_rank = max(500, 1000 - pos)
        popularity_score = playing * 10_000 + min(visits // 1_000_000, 9_999)
        if popularity_score <= 0:
            popularity_score = max(1, visits // 1000 + upvotes)
        active_rooms = max(1, min(500, playing // max(1, max_players))) if playing > 0 else 0
        place_file = _resolve_place_file(pid, title, canonical_id, staged_map)

        entries_by_pid[pid] = {
            "place_id": pid,
            "slug": alloc_slug(canonical_id or title, pid),
            "place_file": place_file,
            "title": title,
            "description": desc,
            "thumbnail_url": str(thumb)[:512],
            "tags": _pg_text_array(tags),
            "author_account_id": author_id,
            "author_username": author_name,
            "curated_rank": curated_rank,
            "popularity_score": popularity_score,
            "active_players": playing,
            "active_rooms": active_rooms,
            "is_published": True,
            "genre": genre,
            "upvotes": upvotes,
            "downvotes": downvotes,
            "favorites_count": favorites,
            "visits": visits,
            "max_players": max_players,
            "followers_count": favorites // 10,
        }

    # 2. Archived classic games from games.json + metadata.jsonl
    games_path = archive_dir / "games.json"
    with games_path.open("r", encoding="utf-8") as f:
        games_list = json.load(f)

    # Index games.json candidates, prioritizing pinned, metadata-rich, uncopylocked, multi-variant classics
    candidates: list[tuple[tuple[int, int, int, int, int], int, dict[str, Any]]] = []
    seen_archive_pids: set[int] = set()

    for g in games_list:
        title = (g.get("canonical_title") or "").strip()
        if not title or title.lower() in ("content deleted", "[ content deleted ]", "untitled"):
            continue
        place_ids = g.get("place_ids") or []
        if not place_ids:
            continue

        # Check if any place_id in this group is pinned or has metadata
        chosen_pids: list[int] = []
        for raw_pid in place_ids:
            pid = _clamp_int(raw_pid, 0, (1 << 62) - 1, 0)
            if pid <= 0 or pid in entries_by_pid or pid in seen_archive_pids:
                continue
            if pid in PINNED_PLACE_IDS or pid in meta_by_pid:
                chosen_pids.append(pid)

        # Also take the primary (first) valid place_id if not already chosen
        primary_pid = 0
        for raw_pid in place_ids:
            pid = _clamp_int(raw_pid, 0, (1 << 62) - 1, 0)
            if pid > 0 and pid not in entries_by_pid and pid not in seen_archive_pids:
                primary_pid = pid
                break
        if primary_pid > 0 and primary_pid not in chosen_pids:
            chosen_pids.append(primary_pid)

        era = str(g.get("era") or "unknown")
        has_known_era = 1 if era and era != "unknown" else 0
        has_uncopy = 1 if g.get("has_uncopylocked") else 0
        vcount = _clamp_int(g.get("variant_count"), 1, 10000, 1)

        for pid in chosen_pids:
            if pid in seen_archive_pids:
                continue
            seen_archive_pids.add(pid)
            is_pinned = 1 if pid in PINNED_PLACE_IDS else 0
            has_meta = 1 if pid in meta_by_pid else 0
            sort_key = (is_pinned, has_meta, has_uncopy, vcount, has_known_era, -pid)
            candidates.append((sort_key, pid, g))

    # Also ensure any metadata.jsonl place_id not in trending or games.json is included
    for pid, m in meta_by_pid.items():
        if pid in entries_by_pid or pid in seen_archive_pids:
            continue
        seen_archive_pids.add(pid)
        fake_g = {
            "canonical_id": _slugify(m.get("title") or m.get("canonical_title") or f"place-{pid}", pid),
            "canonical_title": m.get("title") or m.get("canonical_title") or f"Classic Place #{pid}",
            "era": m.get("era_bucket") or "classic",
            "variant_count": 1,
            "has_uncopylocked": bool(m.get("copying_allowed")),
        }
        candidates.append(((1, 1, 0, 1, 1, -pid), pid, fake_g))

    candidates.sort(key=lambda x: x[0], reverse=True)
    selected = candidates[:archive_limit]

    for rank_idx, (_, pid, g) in enumerate(selected):
        m = meta_by_pid.get(pid) or {}
        title = (m.get("title") or g.get("canonical_title") or f"Classic Place #{pid}").strip()[:200]
        canonical_id = str(g.get("canonical_id") or "")
        era = str(m.get("era_bucket") or g.get("era") or "classic")
        vcount = _clamp_int(g.get("variant_count"), 1, 10000, 1)
        desc = (m.get("description") or "").strip()
        if not desc:
            era_label = f" ({era})" if era and era != "unknown" else ""
            desc = f"Archived Roblox classic{era_label} preserved with {vcount} snapshot(s) in the holyWisp archive."
        desc = desc[:4000]

        thumb = _resolve_thumb_url(
            [m.get("thumbnail_url"), m.get("icon_url")],
            pid,
            existing_thumbs,
        )
        genre = _valid_genre(m.get("genre"))
        tags = ["archive", "classic"]
        if era and era != "unknown":
            tags.append(era)
        if genre and genre != "all":
            tags.append(genre)
        if g.get("has_uncopylocked") or m.get("copying_allowed"):
            tags.append("uncopylocked")

        visits = _clamp_int(m.get("visits"), 0, (1 << 62) - 1, 0)
        playing = _clamp_int(m.get("playing"), 0, 2_000_000_000, 0)
        upvotes = _clamp_int(m.get("likes"), 0, (1 << 62) - 1, 0)
        downvotes = _clamp_int(m.get("dislikes"), 0, (1 << 62) - 1, 0)
        favorites = _clamp_int(m.get("favorited_count"), 0, (1 << 62) - 1, 0)
        max_players = _clamp_int(m.get("max_players"), 1, 700, 12)
        author_id = _clamp_int(m.get("creator_user_id"), 1, (1 << 62) - 1, 1)
        author_name = (m.get("creator_name") or "Roblox Archive").strip()[:64] or "Roblox Archive"

        curated_rank = 120 if (pid in PINNED_PLACE_IDS or m) else (60 if g.get("has_uncopylocked") else 10)
        popularity_score = playing * 10_000 + min(visits // 1000, 500_000) + vcount * 10 + upvotes
        if popularity_score <= 0:
            popularity_score = max(1, vcount * 10)
        place_file = _resolve_place_file(pid, title, canonical_id, staged_map)

        entries_by_pid[pid] = {
            "place_id": pid,
            "slug": alloc_slug(canonical_id or title, pid),
            "place_file": place_file,
            "title": title,
            "description": desc,
            "thumbnail_url": str(thumb)[:512],
            "tags": _pg_text_array(tags),
            "author_account_id": author_id,
            "author_username": author_name,
            "curated_rank": curated_rank,
            "popularity_score": popularity_score,
            "active_players": playing,
            "active_rooms": 0,
            "is_published": True,
            "genre": genre,
            "upvotes": upvotes,
            "downvotes": downvotes,
            "favorites_count": favorites,
            "visits": visits,
            "max_players": max_players,
            "followers_count": favorites // 10,
        }

    return list(entries_by_pid.values()), existing_thumbs


def _resolve_dsn(env_file: Path | None) -> str:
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
                if k.strip() in ("HOLYWISP_PG_DSN", "FG_POSTGRES_DSN"):
                    val = v.strip().strip("\"'")
                    if val:
                        return val
    raise RuntimeError("Postgres DSN not found in environment or env file")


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
    author_account_id, author_username, curated_rank, popularity_score,
    active_players, active_rooms, is_published, genre, upvotes, downvotes,
    favorites_count, visits, max_players, followers_count, updated_at
) VALUES (
    $1::bigint, $2::text, $3::text, $4::text, $5::text, $6::text, $7::text[],
    $8::bigint, $9::text, $10::integer, $11::bigint,
    $12::integer, $13::integer, $14::boolean, $15::text, $16::bigint, $17::bigint,
    $18::bigint, $19::bigint, $20::integer, $21::bigint, NOW()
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
    curated_rank = EXCLUDED.curated_rank,
    popularity_score = EXCLUDED.popularity_score,
    active_players = EXCLUDED.active_players,
    active_rooms = EXCLUDED.active_rooms,
    is_published = EXCLUDED.is_published,
    genre = EXCLUDED.genre,
    upvotes = EXCLUDED.upvotes,
    downvotes = EXCLUDED.downvotes,
    favorites_count = EXCLUDED.favorites_count,
    visits = EXCLUDED.visits,
    max_players = EXCLUDED.max_players,
    followers_count = EXCLUDED.followers_count,
    updated_at = NOW()
RETURNING (xmax = 0)::text;
"""


def main() -> int:
    parser = argparse.ArgumentParser(description="Idempotently seed roblox_catalog_entries in Postgres.")
    parser.add_argument(
        "--archive-dir",
        type=Path,
        default=Path(__file__).resolve().parent,
        help="Directory containing trending.json, games.json, metadata.jsonl",
    )
    parser.add_argument(
        "--places-dir",
        type=Path,
        default=Path("/var/www/roblox/places"),
        help="Directory containing staged .rbxl/.rbxlx place files",
    )
    parser.add_argument(
        "--thumbs-dir",
        type=Path,
        default=_default_thumbs_dir(),
        help="Directory containing local /thumbs/* image files",
    )
    parser.add_argument(
        "--env-file",
        type=Path,
        default=Path("/etc/holywisp/fg.env"),
        help="Optional env file containing HOLYWISP_PG_DSN",
    )
    parser.add_argument(
        "--archive-limit",
        type=int,
        default=1200,
        help="Number of archived classic games from games.json/metadata.jsonl to seed (in addition to all trending)",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Build entries and print summary without touching Postgres",
    )
    args = parser.parse_args()

    entries, existing_thumbs = _build_entries(args.archive_dir, args.places_dir, args.thumbs_dir, args.archive_limit)
    staged_hits = sum(1 for e in entries if e["place_file"] != "baseplate")
    thumb_hits = sum(1 for e in entries if e["thumbnail_url"])
    has_brookhaven = any(e["place_id"] == 4924922222 for e in entries)
    has_murder = any(e["place_id"] == 74232401 for e in entries)

    print(
        f"Prepared {len(entries)} catalog entries "
        f"(staged_places={staged_hits}, valid_thumbs={thumb_hits}, "
        f"thumbs_on_disk={len(existing_thumbs)}, brookhaven_4924922222={has_brookhaven}, murder_74232401={has_murder})"
    )
    if args.dry_run:
        return 0

    dsn = _resolve_dsn(args.env_file)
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
                str(e["curated_rank"]),
                str(e["popularity_score"]),
                str(e["active_players"]),
                str(e["active_rooms"]),
                "true" if e["is_published"] else "false",
                e["genre"],
                str(e["upvotes"]),
                str(e["downvotes"]),
                str(e["favorites_count"]),
                str(e["visits"]),
                str(e["max_players"]),
                str(e["followers_count"]),
            ]
            flag = pq.exec_params_scalar(conn, UPSERT_SQL, params)
            if flag in ("t", "true"):
                inserted += 1
            else:
                updated += 1
        safe_thumbs = sorted(f for f in existing_thumbs if re.fullmatch(r"[A-Za-z0-9._-]+", f))
        thumbs_arr = "{" + ",".join(safe_thumbs) + "}"
        cleared = pq.exec_params_scalar(
            conn,
            "WITH cleaned AS ("
            "  UPDATE roblox_catalog_entries "
            "  SET thumbnail_url = '', updated_at = NOW() "
            "  WHERE thumbnail_url LIKE '/thumbs/%' "
            "    AND NOT (substring(thumbnail_url FROM 9) = ANY($1::text[])) "
            "  RETURNING 1"
            ") SELECT count(*)::text FROM cleaned",
            [thumbs_arr],
        )
        pq.exec_simple(conn, "COMMIT")
        total = pq.exec_params_scalar(conn, "SELECT count(*)::text FROM roblox_catalog_entries", [])
        search_total = pq.exec_params_scalar(conn, "SELECT count(*)::text FROM roblox_catalog_search", [])
    except Exception:
        try:
            pq.exec_simple(conn, "ROLLBACK")
        except Exception:
            pass
        raise
    finally:
        pq.finish(conn)

    print(
        f"Seeded roblox_catalog_entries: inserted={inserted}, updated={updated}, "
        f"cleared_broken_thumbs={cleared}, total_entries={total}, total_search_rows={search_total}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
