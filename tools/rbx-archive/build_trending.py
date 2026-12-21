#!/usr/bin/env python3
"""
build_trending.py - Build real historical Roblox top/trending game charts.

Joins verified Archive.org/Wayback snapshots (`metadata.jsonl`), live modern
Roblox API metadata (`modern.json`), and canonical archive game entries
(`games.json`) into `tools/rbx-archive/trending.json`.

Design invariants:
  - Stdlib-only Python 3 (no third-party packages).
  - Never invents fake counts: uses only real archived/API metrics and keeps
    absent fields `null`.
  - Pre-ranks lists per era (`2006-2010`, `2011-2014`, `2015-2018`,
    `2019-2022`, `2023-2026`, `all`) and per sort (`trending`, `top_visits`,
    `most_playing`, `top_rated`, `up_and_coming`).
"""

from __future__ import annotations

import argparse
import datetime
import json
import math
import os
import re
import sys
from pathlib import Path
from typing import Any

ERAS = [
    "2006-2010",
    "2011-2014",
    "2015-2018",
    "2019-2022",
    "2023-2026",
    "all",
]

CONCRETE_ERAS = [
    "2006-2010",
    "2011-2014",
    "2015-2018",
    "2019-2022",
    "2023-2026",
]

SORTS = [
    "trending",
    "top_visits",
    "most_playing",
    "top_rated",
    "up_and_coming",
]

SHA1_SUFFIX_RE = re.compile(r"__sha1-[0-9a-fA-F]+$")
YEAR_RE = re.compile(r"\b(20\d{2})\b")


def year_to_era(year: int | None) -> str | None:
    if year is None:
        return None
    if year <= 2010:
        return "2006-2010"
    if year <= 2014:
        return "2011-2014"
    if year <= 2018:
        return "2015-2018"
    if year <= 2022:
        return "2019-2022"
    return "2023-2026"


def normalize_era_bucket(bucket: str | None) -> str | None:
    if not bucket:
        return None
    if bucket == "2007-2010":
        return "2006-2010"
    if bucket in CONCRETE_ERAS:
        return bucket
    return None


def parse_year_from_date(val: Any) -> int | None:
    if val is None:
        return None
    s = str(val).strip()
    if not s:
        return None
    # ISO 8601: "2008-07-25T14:03:28.187Z"
    if len(s) >= 4 and s[:4].isdigit():
        y = int(s[:4])
        if 2004 <= y <= 2030:
            return y
    # US date: "7/25/2008" or "7/30/2014 1:29:11 PM"
    m = YEAR_RE.search(s)
    if m:
        y = int(m.group(1))
        if 2004 <= y <= 2030:
            return y
    return None


def clean_str(val: Any, max_len: int | None = None) -> str | None:
    if val is None:
        return None
    s = str(val).strip()
    if not s:
        return None
    if max_len is not None and len(s) > max_len:
        s = s[:max_len].rstrip()
    return s


def clean_creator(val: Any) -> str | None:
    s = clean_str(val, 128)
    if s and s.startswith("@") and len(s) > 1:
        s = s[1:]
    return s


def clean_int(val: Any) -> int | None:
    if val is None or isinstance(val, bool):
        return None
    if isinstance(val, int):
        return val if val >= 0 else None
    if isinstance(val, float):
        if math.isnan(val) or math.isinf(val) or val < 0:
            return None
        return int(val)
    if isinstance(val, str):
        s = val.strip().replace(",", "")
        if s.isdigit():
            return int(s)
    return None


def slugify(title: str) -> str:
    s = SHA1_SUFFIX_RE.sub("", title).lower()
    s = re.sub(r"[^a-z0-9]+", "-", s).strip("-")
    return s or "game"


def compute_like_ratio(upvotes: int | None, downvotes: int | None) -> float | None:
    if upvotes is None and downvotes is None:
        return None
    up = upvotes or 0
    down = downvotes or 0
    total = up + down
    if total <= 0:
        return None
    return round(up / total, 4)


def wilson_lower_bound(upvotes: int | None, downvotes: int | None, z: float = 1.96) -> float:
    if upvotes is None and downvotes is None:
        return -1.0
    up = upvotes or 0
    down = downvotes or 0
    n = up + down
    if n <= 0:
        return -1.0
    phat = up / n
    z2 = z * z
    denom = 1.0 + z2 / n
    center = phat + z2 / (2.0 * n)
    margin = z * math.sqrt((phat * (1.0 - phat) + z2 / (4.0 * n)) / n)
    return (center - margin) / denom


def score_trending(item: dict[str, Any]) -> float:
    score = 0.0
    playing = item["playing"]
    visits = item["visits"]
    upvotes = item["upvotes"]
    downvotes = item["downvotes"]
    favs = item["favoritesCount"]
    variants = item["variantCount"]

    if playing is not None and playing > 0:
        score += math.log10(playing + 1) * 4.0
    if visits is not None and visits > 0:
        score += math.log10(visits + 1) * 1.6
    if upvotes is not None or downvotes is not None:
        total_votes = (upvotes or 0) + (downvotes or 0)
        if total_votes > 0:
            ratio = (upvotes or 0) / total_votes
            confidence = min(1.0, math.log10(total_votes + 1) / 4.0)
            score += ratio * 2.5 * confidence
    if favs is not None and favs > 0:
        score += math.log10(favs + 1) * 0.6
    if variants > 0:
        score += min(2.0, math.log10(variants + 1)) * 0.4
    return score


def score_up_and_coming(item: dict[str, Any]) -> float:
    """Rank rising / high-engagement / well-rated experiences using only real signals."""
    score = 0.0
    playing = item["playing"]
    visits = item["visits"]
    upvotes = item["upvotes"]
    downvotes = item["downvotes"]
    favs = item["favoritesCount"]
    year = item["year"]
    variants = item["variantCount"]

    # Active player engagement relative to lifetime visits rewards active risers.
    if playing is not None and playing > 0:
        score += math.log10(playing + 1) * 3.5
        if visits is not None and visits > 0:
            ratio_per_m = (playing * 1_000_000.0) / max(visits, 1)
            score += min(6.0, math.log10(ratio_per_m + 1.0) * 2.0)

    # Strong vote quality (Wilson lower bound)
    wlb = wilson_lower_bound(upvotes, downvotes)
    if wlb >= 0.0:
        score += wlb * 5.0

    # Favorite-to-visit retention ratio
    if favs is not None and favs > 0 and visits is not None and visits > 0:
        fav_rate = min(1.0, favs / visits)
        score += fav_rate * 8.0

    # Moderate visit floor so real games with traction beat 0-visit stubs
    if visits is not None and visits > 0:
        score += min(6.0, math.log10(visits + 1) * 0.8)

    # Recency boost within the dataset (newer real creation dates)
    if year is not None and year >= 2006:
        score += ((year - 2006) / 20.0) * 1.5

    if item["hasUncopylocked"]:
        score += 0.35
    if variants > 1:
        score += min(1.0, math.log10(variants) * 0.3)

    return score


def rank_indices(items: list[dict[str, Any]], sort_name: str) -> list[int]:
    n = len(items)
    idxs = list(range(n))

    def tie_break(it: dict[str, Any]) -> tuple[int, int, int]:
        return (
            -(it["visits"] if it["visits"] is not None else -1),
            -it["variantCount"],
            it["placeId"],
        )

    if sort_name == "trending":
        idxs.sort(key=lambda i: (-score_trending(items[i]), *tie_break(items[i])))
    elif sort_name == "top_visits":
        idxs.sort(
            key=lambda i: (
                0 if items[i]["visits"] is not None else 1,
                -(items[i]["visits"] or 0),
                -items[i]["variantCount"],
                items[i]["placeId"],
            )
        )
    elif sort_name == "most_playing":
        idxs.sort(
            key=lambda i: (
                0 if items[i]["playing"] is not None else 1,
                -(items[i]["playing"] or 0),
                *tie_break(items[i]),
            )
        )
    elif sort_name == "top_rated":
        idxs.sort(
            key=lambda i: (
                0 if items[i]["likeRatio"] is not None else 1,
                -wilson_lower_bound(items[i]["upvotes"], items[i]["downvotes"]),
                -((items[i]["upvotes"] or 0)),
                *tie_break(items[i]),
            )
        )
    elif sort_name == "up_and_coming":
        idxs.sort(key=lambda i: (-score_up_and_coming(items[i]), *tie_break(items[i])))
    else:
        raise ValueError(f"unknown sort: {sort_name}")

    return idxs


def snapshot_recency(rec: dict[str, Any]) -> tuple[int, str, int]:
    fields = rec.get("fields") or {}
    has_core = 1 if (clean_int(fields.get("visits")) is not None or clean_int(fields.get("playing")) is not None) else 0
    ts = str(rec.get("capture_timestamp") or "")
    return (has_core, ts, len(fields))


def load_inputs(archive_dir: Path) -> tuple[list[dict[str, Any]], dict[str, Any], list[dict[str, Any]]]:
    meta_path = archive_dir / "metadata.jsonl"
    modern_path = archive_dir / "modern.json"
    games_path = archive_dir / "games.json"

    metadata: list[dict[str, Any]] = []
    if meta_path.exists():
        with meta_path.open("r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if line:
                    metadata.append(json.loads(line))

    modern: dict[str, Any] = {}
    if modern_path.exists():
        with modern_path.open("r", encoding="utf-8") as f:
            raw_mod = json.load(f)
            if isinstance(raw_mod, dict):
                modern = raw_mod

    games: list[dict[str, Any]] = []
    if games_path.exists():
        with games_path.open("r", encoding="utf-8") as f:
            raw_games = json.load(f)
            if isinstance(raw_games, list):
                games = raw_games

    return metadata, modern, games


def build_dataset(archive_dir: Path) -> dict[str, Any]:
    metadata, modern, games = load_inputs(archive_dir)

    # Index archive games by canonical_title and by place_id so we can enrich
    # every verified game with real archive variant_count, has_uncopylocked, era.
    games_by_title: dict[str, dict[str, Any]] = {}
    games_by_pid: dict[int, list[dict[str, Any]]] = {}
    for g in games:
        t = g.get("canonical_title")
        if t:
            games_by_title[t] = g
        for pid in g.get("place_ids") or []:
            ipid = clean_int(pid)
            if ipid is not None:
                games_by_pid.setdefault(ipid, []).append(g)

    # Collect all verified place_ids from metadata.jsonl and modern.json.
    # Deduplicate by place_id so e.g. "Natural Disaster Survival" and
    # "Natural Disaster Survival__sha1-cca86f6c60" (both place_id 189707) merge cleanly.
    meta_by_pid: dict[int, list[dict[str, Any]]] = {}
    for rec in metadata:
        pid = clean_int(rec.get("place_id"))
        if pid is None or pid <= 0:
            continue
        meta_by_pid.setdefault(pid, []).append(rec)

    modern_by_pid: dict[int, list[tuple[str, dict[str, Any]]]] = {}
    for title_key, rec in modern.items():
        if not isinstance(rec, dict):
            continue
        pid = clean_int(rec.get("resolved_place_id")) or clean_int(rec.get("place_id"))
        if pid is None or pid <= 0:
            continue
        modern_by_pid.setdefault(pid, []).append((title_key, rec))

    all_pids = sorted(set(meta_by_pid.keys()) | set(modern_by_pid.keys()))

    # Build canonical per-game profile.
    profiles: dict[int, dict[str, Any]] = {}
    for pid in all_pids:
        m_snaps = meta_by_pid.get(pid, [])
        mod_entries = modern_by_pid.get(pid, [])

        # Choose cleanest modern entry (prefer title without __sha1- suffix).
        mod_rec: dict[str, Any] | None = None
        mod_obj: dict[str, Any] | None = None
        if mod_entries:
            mod_entries.sort(key=lambda kv: (1 if SHA1_SUFFIX_RE.search(kv[0]) else 0, kv[0]))
            mod_rec = mod_entries[0][1]
            if isinstance(mod_rec.get("modern"), dict):
                mod_obj = mod_rec["modern"]

        # Aggregate archive game info across matching canonical entries.
        archive_matches: list[dict[str, Any]] = []
        seen_cid: set[str] = set()
        for title_key, _ in mod_entries:
            g = games_by_title.get(title_key)
            if g and g.get("canonical_id") not in seen_cid:
                seen_cid.add(str(g.get("canonical_id")))
                archive_matches.append(g)
        for rec in m_snaps:
            t = rec.get("canonical_title")
            if t and t in games_by_title:
                g = games_by_title[t]
                if g.get("canonical_id") not in seen_cid:
                    seen_cid.add(str(g.get("canonical_id")))
                    archive_matches.append(g)
        if not archive_matches and pid in games_by_pid:
            for g in games_by_pid[pid]:
                if g.get("canonical_id") not in seen_cid:
                    seen_cid.add(str(g.get("canonical_id")))
                    archive_matches.append(g)

        variant_count = sum(clean_int(g.get("variant_count")) or 0 for g in archive_matches)
        has_uncopylocked = any(bool(g.get("has_uncopylocked")) for g in archive_matches)

        # Pick canonical title and canonical_id (prefer non-__sha1- title).
        candidate_titles: list[str] = []
        for g in archive_matches:
            ct = clean_str(g.get("canonical_title"))
            if ct:
                candidate_titles.append(ct)
        if mod_rec:
            ct = clean_str(mod_rec.get("canonical_title"))
            if ct:
                candidate_titles.append(ct)
        for rec in m_snaps:
            ct = clean_str(rec.get("canonical_title"))
            if ct:
                candidate_titles.append(ct)
        if mod_obj:
            ct = clean_str(mod_obj.get("name"))
            if ct:
                candidate_titles.append(ct)

        candidate_titles.sort(key=lambda t: (1 if SHA1_SUFFIX_RE.search(t) else 0, len(t)))
        canonical_title = SHA1_SUFFIX_RE.sub("", candidate_titles[0]).strip() if candidate_titles else f"Place {pid}"

        canonical_id = None
        for g in archive_matches:
            cid = clean_str(g.get("canonical_id"))
            if cid and "sha1-" not in cid:
                canonical_id = cid
                break
        if not canonical_id and mod_rec:
            cid = clean_str(mod_rec.get("canonical_id"))
            if cid and "sha1-" not in cid:
                canonical_id = cid
        if not canonical_id:
            canonical_id = slugify(canonical_title)

        # Determine authoritative origin year & era.
        origin_year: int | None = None
        if mod_obj:
            origin_year = parse_year_from_date(mod_obj.get("created"))
        if origin_year is None:
            for rec in sorted(m_snaps, key=lambda r: str(r.get("capture_timestamp") or "")):
                y = parse_year_from_date((rec.get("fields") or {}).get("created_date"))
                if y is not None:
                    origin_year = y
                    break
        if origin_year is None:
            for g in archive_matches:
                y = parse_year_from_date(g.get("era"))
                if y is not None:
                    origin_year = y
                    break
        if origin_year is None and mod_rec:
            origin_year = parse_year_from_date(mod_rec.get("era"))

        origin_era = year_to_era(origin_year)
        if origin_era is None and m_snaps:
            snap_eras = [
                normalize_era_bucket(r.get("era_bucket"))
                for r in m_snaps
                if normalize_era_bucket(r.get("era_bucket")) is not None
            ]
            if snap_eras:
                origin_era = sorted(snap_eras, key=lambda e: CONCRETE_ERAS.index(e))[0]
        if origin_era is None:
            origin_era = "2006-2010"

        # Group Wayback snapshots by normalized era bucket.
        snaps_by_era: dict[str, list[dict[str, Any]]] = {}
        for rec in m_snaps:
            eb = normalize_era_bucket(rec.get("era_bucket"))
            if eb:
                snaps_by_era.setdefault(eb, []).append(rec)

        # Extract static fallback metadata (creator, genre, icon, thumbnail, description)
        # from modern.json or richest Wayback snapshot.
        universe_id = clean_int(mod_rec.get("universe_id")) if mod_rec else None
        if universe_id is None and mod_obj:
            universe_id = clean_int(mod_obj.get("id"))

        fallback_creator = None
        fallback_creator_id = None
        fallback_genre = None
        fallback_desc = None
        fallback_icon = None
        fallback_thumb = None
        fallback_max_players = None

        if mod_obj:
            creator_obj = mod_obj.get("creator") if isinstance(mod_obj.get("creator"), dict) else {}
            fallback_creator = clean_creator(creator_obj.get("name"))
            fallback_creator_id = clean_int(creator_obj.get("id"))
            fallback_genre = clean_str(mod_obj.get("genre"), 64)
            fallback_desc = clean_str(mod_obj.get("description"), 400)
            fallback_icon = clean_str(mod_obj.get("iconUrl"), 512)
            thumbs = mod_obj.get("thumbnailUrls")
            if isinstance(thumbs, list) and thumbs:
                fallback_thumb = clean_str(thumbs[0], 512)
            fallback_max_players = clean_int(mod_obj.get("maxPlayers"))

        for rec in sorted(m_snaps, key=snapshot_recency, reverse=True):
            f = rec.get("fields") or {}
            if fallback_creator is None:
                fallback_creator = clean_creator(f.get("creator_name"))
            if fallback_creator_id is None:
                fallback_creator_id = clean_int(f.get("creator_user_id"))
            if fallback_genre is None:
                fallback_genre = clean_str(f.get("genre"), 64)
            if fallback_desc is None:
                fallback_desc = clean_str(f.get("description"), 400)
            if fallback_thumb is None:
                fallback_thumb = clean_str(f.get("thumbnail_url"), 512)
            if fallback_max_players is None:
                fallback_max_players = clean_int(f.get("max_players"))

        profiles[pid] = {
            "placeId": pid,
            "universeId": universe_id,
            "canonicalId": canonical_id,
            "title": canonical_title,
            "originEra": origin_era,
            "year": origin_year,
            "variantCount": variant_count,
            "hasUncopylocked": has_uncopylocked,
            "modObj": mod_obj,
            "snapsByEra": snaps_by_era,
            "allSnaps": m_snaps,
            "fallback": {
                "creator": fallback_creator,
                "creatorUserId": fallback_creator_id,
                "genre": fallback_genre,
                "description": fallback_desc,
                "iconUrl": fallback_icon,
                "thumbnailUrl": fallback_thumb,
                "maxPlayers": fallback_max_players,
            },
        }

    def make_item_from_wayback(prof: dict[str, Any], snaps: list[dict[str, Any]], era_label: str) -> dict[str, Any]:
        # Choose the richest Wayback snapshot in this era; merge missing real fields
        # only from OTHER Wayback snapshots in the SAME era (never from modern API).
        ordered = sorted(snaps, key=snapshot_recency, reverse=True)
        best = ordered[0]
        fb = prof["fallback"]

        visits = None
        playing = None
        upvotes = None
        downvotes = None
        favs = None
        max_players = None
        creator = None
        creator_id = None
        genre = None
        desc = None
        thumb = None
        title = None
        capture_ts = clean_str(best.get("capture_timestamp"), 32)

        for rec in ordered:
            f = rec.get("fields") or {}
            if title is None:
                title = clean_str(f.get("title"), 160)
            if visits is None:
                visits = clean_int(f.get("visits"))
            if playing is None:
                playing = clean_int(f.get("playing"))
            if upvotes is None and dislikes_val(f) is not None or (upvotes is None and clean_int(f.get("likes")) is not None):
                upvotes = clean_int(f.get("likes"))
                downvotes = clean_int(f.get("dislikes"))
            if favs is None:
                favs = clean_int(f.get("favorited_count"))
            if max_players is None:
                max_players = clean_int(f.get("max_players"))
            if creator is None:
                creator = clean_creator(f.get("creator_name"))
            if creator_id is None:
                creator_id = clean_int(f.get("creator_user_id"))
            if genre is None:
                genre = clean_str(f.get("genre"), 64)
            if desc is None:
                desc = clean_str(f.get("description"), 400)
            if thumb is None:
                thumb = clean_str(f.get("thumbnail_url"), 512)

        return {
            "placeId": prof["placeId"],
            "universeId": prof["universeId"],
            "canonicalId": prof["canonicalId"],
            "title": prof["title"],
            "creator": creator or fb["creator"],
            "creatorUserId": creator_id if creator_id is not None else fb["creatorUserId"],
            "era": era_label,
            "year": prof["year"],
            "genre": genre or fb["genre"],
            "description": desc or fb["description"],
            "visits": visits,
            "playing": playing,
            "upvotes": upvotes,
            "downvotes": downvotes,
            "likeRatio": compute_like_ratio(upvotes, downvotes),
            "favoritesCount": favs,
            "maxPlayers": max_players if max_players is not None else fb["maxPlayers"],
            "iconUrl": fb["iconUrl"],
            "thumbnailUrl": thumb or fb["thumbnailUrl"],
            "variantCount": prof["variantCount"],
            "hasUncopylocked": prof["hasUncopylocked"],
            "source": "wayback+modern" if prof["modObj"] is not None else "wayback",
            "captureTimestamp": capture_ts,
        }

    def make_item_from_modern(prof: dict[str, Any], era_label: str) -> dict[str, Any]:
        m = prof["modObj"]
        assert m is not None
        fb = prof["fallback"]
        votes = m.get("votes") if isinstance(m.get("votes"), dict) else {}
        upvotes = clean_int(votes.get("upVotes"))
        downvotes = clean_int(votes.get("downVotes"))
        visits = clean_int(m.get("visits"))
        playing = clean_int(m.get("playing"))
        favs = clean_int(m.get("favoritedCount"))
        if favs is None:
            favs = clean_int(m.get("favoritesCount"))
        return {
            "placeId": prof["placeId"],
            "universeId": prof["universeId"],
            "canonicalId": prof["canonicalId"],
            "title": prof["title"],
            "creator": fb["creator"],
            "creatorUserId": fb["creatorUserId"],
            "era": era_label,
            "year": prof["year"],
            "genre": fb["genre"],
            "description": fb["description"],
            "visits": visits,
            "playing": playing,
            "upvotes": upvotes,
            "downvotes": downvotes,
            "likeRatio": compute_like_ratio(upvotes, downvotes),
            "favoritesCount": favs,
            "maxPlayers": fb["maxPlayers"],
            "iconUrl": fb["iconUrl"],
            "thumbnailUrl": fb["thumbnailUrl"],
            "variantCount": prof["variantCount"],
            "hasUncopylocked": prof["hasUncopylocked"],
            "source": "wayback+modern" if prof["allSnaps"] else "modern",
            "captureTimestamp": None,
        }

    charts: dict[str, dict[str, Any]] = {}
    era_counts: dict[str, int] = {}

    # Concrete era charts.
    for era in CONCRETE_ERAS:
        items: list[dict[str, Any]] = []
        for pid in all_pids:
            prof = profiles[pid]
            if era in prof["snapsByEra"]:
                items.append(make_item_from_wayback(prof, prof["snapsByEra"][era], era))
            elif prof["originEra"] == era and prof["modObj"] is not None:
                items.append(make_item_from_modern(prof, era))

        rankings = {s: rank_indices(items, s) for s in SORTS}
        charts[era] = {
            "items": items,
            "rankings": rankings,
        }
        era_counts[era] = len(items)

    # All-time chart: every verified game once, using live modern.json if present,
    # otherwise the richest/latest Wayback snapshot.
    all_items: list[dict[str, Any]] = []
    for pid in all_pids:
        prof = profiles[pid]
        if prof["modObj"] is not None:
            all_items.append(make_item_from_modern(prof, prof["originEra"]))
        elif prof["allSnaps"]:
            all_items.append(make_item_from_wayback(prof, prof["allSnaps"], prof["originEra"]))

    charts["all"] = {
        "items": all_items,
        "rankings": {s: rank_indices(all_items, s) for s in SORTS},
    }
    era_counts["all"] = len(all_items)

    return {
        "version": 1,
        "generatedAt": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "sources": {
            "metadata": "tools/rbx-archive/metadata.jsonl",
            "modern": "tools/rbx-archive/modern.json",
            "games": "tools/rbx-archive/games.json",
        },
        "totalGames": len(all_items),
        "eras": ERAS,
        "sorts": SORTS,
        "eraCounts": era_counts,
        "charts": charts,
    }


def dislikes_val(fields: dict[str, Any]) -> int | None:
    return clean_int(fields.get("dislikes"))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Build real historical Roblox trending charts JSON.")
    default_dir = Path(__file__).resolve().parent
    parser.add_argument(
        "--archive-dir",
        type=Path,
        default=default_dir,
        help="Directory containing metadata.jsonl, modern.json, and games.json",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=default_dir / "trending.json",
        help="Output path for trending.json",
    )
    args = parser.parse_args(argv)

    dataset = build_dataset(args.archive_dir)

    tmp_path = args.output.with_suffix(".json.tmp")
    with tmp_path.open("w", encoding="utf-8") as f:
        json.dump(dataset, f, ensure_ascii=False, separators=(",", ":"))
        f.write("\n")
    os.replace(tmp_path, args.output)

    print(f"Wrote {args.output} ({args.output.stat().st_size} bytes)")
    print("Era counts:", json.dumps(dataset["eraCounts"]))
    all_chart = dataset["charts"]["all"]
    print("Top 10 trending (all):")
    for rank, idx in enumerate(all_chart["rankings"]["trending"][:10], start=1):
        it = all_chart["items"][idx]
        print(
            f"  #{rank} {it['title']} (placeId={it['placeId']}, era={it['era']}, "
            f"visits={it['visits']}, playing={it['playing']}, likeRatio={it['likeRatio']}, source={it['source']})"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
