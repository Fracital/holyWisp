#!/usr/bin/env python3
"""Modern Roblox parity fetcher and era-vs-modern comparison generator.

Reads canonical games from tools/rbx-archive/games.json and Wayback era
snapshots from tools/rbx-archive/metadata.jsonl, queries live Roblox APIs for
modern metadata, detects dead/unavailable universes (`[TITLE UNAVAILABLE]`),
writes tools/rbx-archive/modern.json, and generates docs/rbx-modern-parity.md.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import datetime as dt
import json
import os
import re
import sys
import threading
import time
import urllib.error
import urllib.request
from typing import Any

USER_AGENT = "holyWisp-modern-parity/1.0"
UNAVAILABLE_TITLES = {
    "[title unavailable]",
    "title unavailable",
}
CONTENT_DELETED_MARKERS = (
    "[ content deleted ]",
    "[content deleted]",
)

MAX_RETRIES = 5
BASE_BACKOFF_S = 2.0
REQUEST_TIMEOUT_S = 15


class RateLimiter:
    """Thread-safe steady-rate pacer."""

    def __init__(self, rps: float) -> None:
        self._interval = (1.0 / rps) if rps > 0 else 0.0
        self._lock = threading.Lock()
        self._next_t = 0.0

    def wait(self) -> None:
        if self._interval <= 0:
            return
        with self._lock:
            now = time.monotonic()
            if now < self._next_t:
                sleep_s = self._next_t - now
                self._next_t += self._interval
            else:
                sleep_s = 0.0
                self._next_t = now + self._interval
        if sleep_s > 0:
            time.sleep(sleep_s)


def http_get_json(url: str, limiter: RateLimiter | None = None) -> tuple[int, Any]:
    """GET a JSON URL with polite pacing and Retry-After / x-ratelimit-reset handling."""
    last_err: Any = None
    for attempt in range(MAX_RETRIES):
        if limiter is not None:
            limiter.wait()
        req = urllib.request.Request(
            url,
            headers={
                "User-Agent": USER_AGENT,
                "Accept": "application/json",
            },
        )
        try:
            with urllib.request.urlopen(req, timeout=REQUEST_TIMEOUT_S) as resp:
                raw = resp.read().decode("utf-8", errors="replace")
                return resp.status, json.loads(raw)
        except urllib.error.HTTPError as exc:
            body = exc.read().decode("utf-8", errors="replace")[:300]
            if exc.code == 429 or exc.code >= 500:
                waits: list[float] = []
                for hdr in ("Retry-After", "x-ratelimit-reset"):
                    val = exc.headers.get(hdr)
                    if val:
                        try:
                            waits.append(float(val))
                        except ValueError:
                            pass
                if waits:
                    delay = min(max(waits) + 0.5, 65.0)
                else:
                    delay = min(BASE_BACKOFF_S * (2**attempt), 30.0)
                time.sleep(delay)
                last_err = (exc.code, body)
                continue
            return exc.code, body
        except (urllib.error.URLError, TimeoutError, json.JSONDecodeError, OSError) as exc:
            last_err = (-1, str(exc))
            time.sleep(BASE_BACKOFF_S * (2**attempt))
    if isinstance(last_err, tuple):
        return last_err
    return -1, str(last_err)


def resolve_place_to_universe(
    place_id: int, limiter: RateLimiter | None = None
) -> tuple[int | None, str | None]:
    """Resolve a Roblox placeId to its universeId."""
    url = f"https://apis.roblox.com/universes/v1/places/{place_id}/universe"
    status, data = http_get_json(url, limiter=limiter)
    if status == 200 and isinstance(data, dict):
        uid = data.get("universeId")
        if isinstance(uid, int) and uid > 0:
            return uid, None
        return None, "universe_id_null"
    return None, f"universe_lookup_http_{status}"


def chunked(items: list[Any], size: int) -> list[list[Any]]:
    return [items[i : i + size] for i in range(0, len(items), size)]


def fetch_games_batch(universe_ids: list[int]) -> dict[int, dict[str, Any]]:
    out: dict[int, dict[str, Any]] = {}
    for batch in chunked(universe_ids, 50):
        ids_str = ",".join(str(x) for x in batch)
        url = f"https://games.roblox.com/v1/games?universeIds={ids_str}"
        status, data = http_get_json(url)
        if status == 200 and isinstance(data, dict):
            for item in data.get("data", []):
                if isinstance(item, dict) and isinstance(item.get("id"), int):
                    out[item["id"]] = item
    return out


def fetch_votes_batch(universe_ids: list[int]) -> dict[int, dict[str, int | None]]:
    out: dict[int, dict[str, int | None]] = {}
    for batch in chunked(universe_ids, 50):
        ids_str = ",".join(str(x) for x in batch)
        url = f"https://games.roblox.com/v1/games/votes?universeIds={ids_str}"
        status, data = http_get_json(url)
        if status == 200 and isinstance(data, dict):
            for item in data.get("data", []):
                if isinstance(item, dict) and isinstance(item.get("id"), int):
                    out[item["id"]] = {
                        "upVotes": item.get("upVotes"),
                        "downVotes": item.get("downVotes"),
                    }
    return out


def fetch_icons_batch(universe_ids: list[int]) -> dict[int, str | None]:
    out: dict[int, str | None] = {}
    for batch in chunked(universe_ids, 50):
        ids_str = ",".join(str(x) for x in batch)
        url = (
            "https://thumbnails.roblox.com/v1/games/icons"
            f"?universeIds={ids_str}&returnPolicy=PlaceHolder&size=512x512&format=Png&isCircular=false"
        )
        status, data = http_get_json(url)
        if status == 200 and isinstance(data, dict):
            for item in data.get("data", []):
                if isinstance(item, dict) and isinstance(item.get("targetId"), int):
                    out[item["targetId"]] = item.get("imageUrl")
    return out


def fetch_thumbnails_batch(universe_ids: list[int]) -> dict[int, list[str]]:
    out: dict[int, list[str]] = {}
    for batch in chunked(universe_ids, 25):
        ids_str = ",".join(str(x) for x in batch)
        url = (
            "https://thumbnails.roblox.com/v1/games/multiget/thumbnails"
            f"?universeIds={ids_str}&countPerUniverse=5&defaults=true&size=768x432&format=Png&isCircular=false"
        )
        status, data = http_get_json(url)
        if status == 200 and isinstance(data, dict):
            for item in data.get("data", []):
                if isinstance(item, dict) and isinstance(item.get("universeId"), int):
                    urls = [
                        t.get("imageUrl")
                        for t in item.get("thumbnails", [])
                        if isinstance(t, dict) and t.get("imageUrl")
                    ]
                    out[item["universeId"]] = urls
    return out


def fetch_universe_extras(universe_id: int) -> dict[str, Any]:
    """Fetch per-universe endpoints: favorites/count, media, badges, game-passes."""
    extras: dict[str, Any] = {
        "favoritesCount": None,
        "media": [],
        "badges": [],
        "gamePasses": [],
    }

    st, data = http_get_json(
        f"https://games.roblox.com/v1/games/{universe_id}/favorites/count"
    )
    if st == 200 and isinstance(data, dict):
        extras["favoritesCount"] = data.get("favoritesCount")

    st, data = http_get_json(f"https://games.roblox.com/v1/games/{universe_id}/media")
    if st == 200 and isinstance(data, dict):
        extras["media"] = [
            {
                "id": m.get("id"),
                "assetTypeId": m.get("assetTypeId"),
                "assetType": m.get("assetType"),
                "imageId": m.get("imageId"),
                "videoHash": m.get("videoHash"),
                "videoTitle": m.get("videoTitle"),
                "approved": m.get("approved"),
                "altText": m.get("altText"),
            }
            for m in data.get("data", [])
            if isinstance(m, dict)
        ]

    st, data = http_get_json(
        f"https://badges.roblox.com/v1/universes/{universe_id}/badges?limit=100"
    )
    if st == 200 and isinstance(data, dict):
        extras["badges"] = [
            {
                "id": b.get("id"),
                "name": b.get("name"),
                "description": b.get("description"),
                "enabled": b.get("enabled"),
                "iconImageId": b.get("iconImageId"),
                "created": b.get("created"),
                "updated": b.get("updated"),
                "statistics": b.get("statistics"),
            }
            for b in data.get("data", [])
            if isinstance(b, dict)
        ]

    st, data = http_get_json(
        f"https://apis.roblox.com/game-passes/v1/universes/{universe_id}/game-passes?passView=Full&pageSize=100"
    )
    if st == 200 and isinstance(data, dict):
        extras["gamePasses"] = [
            {
                "id": gp.get("id"),
                "productId": gp.get("productId"),
                "name": gp.get("name"),
                "displayName": gp.get("displayName"),
                "isForSale": gp.get("isForSale"),
                "price": gp.get("price"),
                "displayIconImageAssetId": gp.get("displayIconImageAssetId"),
                "created": gp.get("created"),
                "updated": gp.get("updated"),
            }
            for gp in data.get("gamePasses", [])
            if isinstance(gp, dict)
        ]

    return extras


def is_unavailable_game(game_obj: dict[str, Any]) -> tuple[bool, str | None]:
    """Detect dead/unavailable universes that Roblox returns with placeholder titles/zeros."""
    name = (game_obj.get("name") or "").strip()
    name_low = name.lower()
    if name_low in UNAVAILABLE_TITLES or "[title unavailable]" in name_low:
        return True, "title_unavailable"

    visits = game_obj.get("visits") or 0
    playing = game_obj.get("playing") or 0
    favs = game_obj.get("favoritedCount") or 0
    creator = game_obj.get("creator")

    if any(m in name_low for m in CONTENT_DELETED_MARKERS) and visits == 0 and favs == 0:
        return True, "content_deleted_zeroed"

    if not name and visits == 0 and playing == 0 and favs == 0 and not creator:
        return True, "empty_zeroed_universe"

    return False, None


def extract_place_ids(game_entry: dict[str, Any]) -> list[int]:
    """Extract deduplicated integer place IDs from a games.json entry (primary first)."""
    raw: list[Any] = []
    primary = game_entry.get("primary")
    if isinstance(primary, dict) and primary.get("place_id_guess") is not None:
        raw.append(primary["place_id_guess"])
    if game_entry.get("place_id") is not None:
        raw.append(game_entry["place_id"])
    if game_entry.get("place_id_guess") is not None:
        raw.append(game_entry["place_id_guess"])
    if isinstance(game_entry.get("place_ids"), list):
        raw.extend(game_entry["place_ids"])

    seen: set[int] = set()
    out: list[int] = []
    for val in raw:
        try:
            pid = int(val)
        except (TypeError, ValueError):
            continue
        if pid > 0 and pid not in seen:
            seen.add(pid)
            out.append(pid)
    return out


def load_games_json(path: str) -> list[dict[str, Any]]:
    with open(path, "r", encoding="utf-8") as f:
        data = json.load(f)
    if isinstance(data, list):
        return data
    if isinstance(data, dict):
        if isinstance(data.get("games"), list):
            return data["games"]
        out = []
        for k, v in data.items():
            if isinstance(v, dict):
                item = dict(v)
                item.setdefault("canonical_title", k)
                out.append(item)
        return out
    raise ValueError(f"Unsupported games.json structure in {path}")


def load_wayback_jsonl(path: str) -> list[dict[str, Any]]:
    if not path or not os.path.exists(path):
        return []
    rows: list[dict[str, Any]] = []
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                rows.append(json.loads(line))
            except json.JSONDecodeError:
                continue
    return rows


def _priority_key(g: dict[str, Any], wb_titles: set[str]) -> tuple[int, int, int, int, str]:
    title = g.get("canonical_title") or g.get("name") or ""
    in_wb = 0 if title in wb_titles else 1
    era = str(g.get("era") or "unknown")
    has_era = 0 if era != "unknown" else 1
    uncopy = 0 if g.get("has_uncopylocked") else 1
    vcount = int(g.get("variant_count") or 1)
    return (in_wb, has_era, uncopy, -vcount, title.lower())


def build_modern_data(
    games: list[dict[str, Any]],
    concurrency: int = 4,
    wayback_pid_by_title: dict[str, int] | None = None,
    max_resolve: int = 0,
    max_extras: int = 100,
    existing: dict[str, dict[str, Any]] | None = None,
    universe_rps: float = 0.95,
    verbose: bool = False,
) -> tuple[dict[str, dict[str, Any]], dict[str, int]]:
    """Resolve primary placeId -> universeId and fetch modern Roblox metadata."""
    fetched_at = dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    wb_pids = wayback_pid_by_title or {}
    wb_titles = set(wb_pids.keys())
    existing = existing or {}

    ordered = sorted(games, key=lambda g: _priority_key(g, wb_titles))

    game_pids: dict[str, list[int]] = {}
    to_resolve_games: list[tuple[str, dict[str, Any], list[int]]] = []
    skipped_count = 0
    no_pid_count = 0
    reused: dict[str, dict[str, Any]] = {}

    for g in ordered:
        title = g.get("canonical_title") or g.get("name") or "unknown"
        if title in game_pids:
            continue
        pids = extract_place_ids(g)
        if title in wb_pids:
            wpid = wb_pids[title]
            pids = [wpid] + [p for p in pids if p != wpid]
        game_pids[title] = pids

        if title in existing and existing[title].get("status") in (
            "live",
            "content_deleted_modern",
            "unavailable_modern",
        ):
            reused[title] = existing[title]
            continue

        if not pids:
            no_pid_count += 1
        elif max_resolve <= 0 or len(to_resolve_games) < max_resolve:
            to_resolve_games.append((title, g, pids))
        else:
            skipped_count += 1

    # 1. Resolve ONLY the primary placeId per game first (paced under Roblox's 60/min cap)
    uni_limiter = RateLimiter(universe_rps)
    primary_pids = sorted({pids[0] for _, _, pids in to_resolve_games})
    pid_to_uid: dict[int, tuple[int | None, str | None]] = {}
    if primary_pids:
        t0 = time.time()
        done = 0
        with concurrent.futures.ThreadPoolExecutor(max_workers=min(concurrency, 4)) as pool:
            futs = {
                pool.submit(resolve_place_to_universe, pid, uni_limiter): pid
                for pid in primary_pids
            }
            for fut in concurrent.futures.as_completed(futs):
                pid = futs[fut]
                try:
                    pid_to_uid[pid] = fut.result()
                except Exception as exc:
                    pid_to_uid[pid] = (None, f"exception:{exc}")
                done += 1
                if verbose and (done % 25 == 0 or done == len(primary_pids)):
                    dt_s = max(time.time() - t0, 0.001)
                    print(
                        f"[modern] place->universe: {done}/{len(primary_pids)} ({done/dt_s:.2f}/s)",
                        file=sys.stderr,
                        flush=True,
                    )

    # 2. Fallback: for games whose primary placeId returned universe_id_null, try 2nd placeId
    fallback_pids: set[int] = set()
    for _title, _g, pids in to_resolve_games:
        uid0, err0 = pid_to_uid.get(pids[0], (None, None))
        if uid0 is None and err0 == "universe_id_null" and len(pids) > 1 and pids[1] not in pid_to_uid:
            fallback_pids.add(pids[1])
    if fallback_pids:
        with concurrent.futures.ThreadPoolExecutor(max_workers=min(concurrency, 4)) as pool:
            futs = {
                pool.submit(resolve_place_to_universe, pid, uni_limiter): pid
                for pid in sorted(fallback_pids)
            }
            for fut in concurrent.futures.as_completed(futs):
                pid = futs[fut]
                try:
                    pid_to_uid[pid] = fut.result()
                except Exception as exc:
                    pid_to_uid[pid] = (None, f"exception:{exc}")

    # 3. Map each resolved game to its universeId
    game_resolved: dict[str, tuple[int, int | None, str | None]] = {}
    uid_order: list[int] = []
    seen_uids: set[int] = set()
    for title, _g, pids in to_resolve_games:
        chosen_pid = pids[0]
        chosen_uid = None
        last_reason = "universe_id_null"
        for pid in pids[:2]:
            uid, reason = pid_to_uid.get(pid, (None, "not_queried"))
            if uid is not None:
                chosen_pid = pid
                chosen_uid = uid
                break
            if reason:
                last_reason = reason
        game_resolved[title] = (chosen_pid, chosen_uid, None if chosen_uid else last_reason)
        if chosen_uid is not None and chosen_uid not in seen_uids:
            seen_uids.add(chosen_uid)
            uid_order.append(chosen_uid)

    # 4. Batch-fetch games, votes, icons, thumbnails
    if verbose:
        print(f"[modern] batch-fetching {len(uid_order)} unique universes...", file=sys.stderr, flush=True)
    games_map = fetch_games_batch(uid_order) if uid_order else {}

    live_uids: list[int] = []
    unavail_reason: dict[int, str] = {}
    for uid in uid_order:
        gobj = games_map.get(uid)
        if gobj is None:
            unavail_reason[uid] = "universe_missing_from_games_api"
            continue
        unavail, reason = is_unavailable_game(gobj)
        if unavail:
            unavail_reason[uid] = reason or "title_unavailable"
        else:
            live_uids.append(uid)

    if verbose:
        print(
            f"[modern] live={len(live_uids)} unavailable={len(unavail_reason)}; fetching votes/icons/thumbs...",
            file=sys.stderr,
            flush=True,
        )
    votes_map = fetch_votes_batch(live_uids) if live_uids else {}
    icons_map = fetch_icons_batch(live_uids) if live_uids else {}
    thumbs_map = fetch_thumbnails_batch(live_uids) if live_uids else {}

    # 5. Per-universe extras (favorites/count, media, badges, game-passes) for top priority live universes
    extras_uids = live_uids if max_extras <= 0 else live_uids[:max_extras]
    extras_map: dict[int, dict[str, Any]] = {}
    if extras_uids:
        if verbose:
            print(
                f"[modern] fetching per-universe extras (favs/media/badges/passes) for {len(extras_uids)} live universes...",
                file=sys.stderr,
                flush=True,
            )
        t0 = time.time()
        done = 0
        with concurrent.futures.ThreadPoolExecutor(max_workers=min(concurrency, 8)) as pool:
            futs = {
                pool.submit(fetch_universe_extras, uid): uid for uid in extras_uids
            }
            for fut in concurrent.futures.as_completed(futs):
                uid = futs[fut]
                try:
                    extras_map[uid] = fut.result()
                except Exception:
                    extras_map[uid] = {
                        "favoritesCount": None,
                        "media": [],
                        "badges": [],
                        "gamePasses": [],
                    }
                done += 1
                if verbose and (done % 50 == 0 or done == len(extras_uids)):
                    dt_s = max(time.time() - t0, 0.001)
                    print(
                        f"[modern] extras: {done}/{len(extras_uids)} ({done/dt_s:.1f}/s)",
                        file=sys.stderr,
                        flush=True,
                    )

    # 6. Assemble modern.json keyed by canonical title
    result: dict[str, dict[str, Any]] = dict(reused)

    for title, g, pids in to_resolve_games:
        resolved_pid, uid, resolve_err = game_resolved[title]
        if uid is None:
            is_rl = bool(resolve_err and "429" in resolve_err)
            result[title] = {
                "canonical_title": title,
                "canonical_id": g.get("canonical_id"),
                "era": g.get("era"),
                "place_id": resolved_pid,
                "place_ids": pids[:10],
                "resolved_place_id": resolved_pid,
                "universe_id": None,
                "status": "rate_limited" if is_rl else "unavailable_modern",
                "reason": resolve_err or "universe_id_null",
                "fetched_at": fetched_at,
                "modern": None,
            }
            continue

        if uid in unavail_reason:
            result[title] = {
                "canonical_title": title,
                "canonical_id": g.get("canonical_id"),
                "era": g.get("era"),
                "place_id": resolved_pid,
                "place_ids": pids[:10],
                "resolved_place_id": resolved_pid,
                "universe_id": uid,
                "status": "unavailable_modern",
                "reason": unavail_reason[uid],
                "fetched_at": fetched_at,
                "modern": None,
            }
            continue

        gobj = games_map[uid]
        extras = extras_map.get(uid)
        votes = votes_map.get(uid, {"upVotes": None, "downVotes": None})
        modern_fields = {
            "id": gobj.get("id"),
            "rootPlaceId": gobj.get("rootPlaceId"),
            "name": gobj.get("name"),
            "description": gobj.get("description"),
            "creator": gobj.get("creator"),
            "price": gobj.get("price"),
            "allowedGearGenres": gobj.get("allowedGearGenres"),
            "allowedGearCategories": gobj.get("allowedGearCategories"),
            "copyingAllowed": gobj.get("copyingAllowed"),
            "playing": gobj.get("playing"),
            "visits": gobj.get("visits"),
            "maxPlayers": gobj.get("maxPlayers"),
            "created": gobj.get("created"),
            "updated": gobj.get("updated"),
            "studioAccessToApisAllowed": gobj.get("studioAccessToApisAllowed"),
            "createVipServersAllowed": gobj.get("createVipServersAllowed"),
            "universeAvatarType": gobj.get("universeAvatarType"),
            "genre": gobj.get("genre"),
            "genre_l1": gobj.get("genre_l1"),
            "genre_l2": gobj.get("genre_l2"),
            "isAllGenre": gobj.get("isAllGenre"),
            "favoritedCount": gobj.get("favoritedCount"),
            "favoritesCount": extras["favoritesCount"] if extras else gobj.get("favoritedCount"),
            "isContentRestricted": gobj.get("isContentRestricted"),
            "isOfficiallyLicensed": gobj.get("isOfficiallyLicensed"),
            "isCommunityLicensed": gobj.get("isCommunityLicensed"),
            "iconUrl": icons_map.get(uid),
            "thumbnailUrls": thumbs_map.get(uid, []),
            "votes": votes,
            "badges": extras["badges"] if extras is not None else None,
            "gamePasses": extras["gamePasses"] if extras is not None else None,
            "media": extras["media"] if extras is not None else None,
        }
        name_low = (gobj.get("name") or "").strip().lower()
        is_content_deleted = any(m in name_low for m in CONTENT_DELETED_MARKERS)
        result[title] = {
            "canonical_title": title,
            "canonical_id": g.get("canonical_id"),
            "era": g.get("era"),
            "place_id": resolved_pid,
            "place_ids": pids[:10],
            "resolved_place_id": resolved_pid,
            "universe_id": uid,
            "status": "content_deleted_modern" if is_content_deleted else "live",
            "reason": "content_deleted_title" if is_content_deleted else None,
            "fetched_at": fetched_at,
            "modern": modern_fields,
        }

    census = {
        "total_canonical": len(game_pids),
        "no_place_id": no_pid_count,
        "deferred": skipped_count,
    }
    return result, census


# ---------------------------------------------------------------------------
# Era-vs-Modern Parity Comparison & Markdown Report
# ---------------------------------------------------------------------------

def _norm_str(val: Any) -> str:
    if val is None:
        return ""
    return re.sub(r"\s+", " ", str(val)).strip().lower()


def _norm_date(val: Any) -> str:
    if not val:
        return ""
    s = str(val).strip()
    m = re.match(r"^(\d{4})-(\d{2})-(\d{2})", s)
    if m:
        return f"{m.group(1)}-{m.group(2)}-{m.group(3)}"
    m = re.match(r"^(\d{1,2})/(\d{1,2})/(\d{4})", s)
    if m:
        return f"{m.group(3)}-{int(m.group(1)):02d}-{int(m.group(2)):02d}"
    return s.lower()


def _extract_wayback_field(fields: dict[str, Any], *keys: str) -> Any:
    for k in keys:
        if k in fields and fields[k] is not None and fields[k] != "":
            return fields[k]
    return None


def _short(val: Any, maxlen: int = 44) -> str:
    if val is None:
        return "—"
    if isinstance(val, bool):
        return "true" if val else "false"
    if isinstance(val, (int, float)):
        return f"{val:,}" if isinstance(val, int) else str(val)
    if isinstance(val, list):
        if not val:
            return "[]"
        return f"[{len(val)} items]"
    if isinstance(val, dict):
        if "name" in val:
            return _short(val["name"], maxlen)
        return f"{{{len(val)} keys}}"
    s = re.sub(r"\s+", " ", str(val)).strip()
    s = s.replace("|", "\\|")
    if len(s) > maxlen:
        return s[: maxlen - 1] + "…"
    return s


PARITY_FIELDS: list[tuple[str, tuple[str, ...], Any, str, str]] = [
    ("title / name", ("title", "name"), lambda m: m.get("name"), "str", "era (fallback modern)"),
    ("description", ("description",), lambda m: m.get("description"), "str", "era (fallback modern)"),
    (
        "creator",
        ("creator_name", "creator", "creatorName"),
        lambda m: (m.get("creator") or {}).get("name") if isinstance(m.get("creator"), dict) else m.get("creator"),
        "str",
        "era (fallback modern)",
    ),
    ("visits", ("visits",), lambda m: m.get("visits"), "int", "era (historical) / modern (live)"),
    ("playing", ("playing",), lambda m: m.get("playing"), "int", "modern (or live server)"),
    (
        "upVotes / likes",
        ("upvotes", "likes", "upVotes"),
        lambda m: (m.get("votes") or {}).get("upVotes"),
        "int",
        "era (historical) / modern (live)",
    ),
    (
        "downVotes / dislikes",
        ("dislikes", "downvotes", "downVotes"),
        lambda m: (m.get("votes") or {}).get("downVotes"),
        "int",
        "era (historical) / modern (live)",
    ),
    (
        "favoritedCount",
        ("favorited_count", "favorites", "favoritedCount"),
        lambda m: m.get("favoritedCount") if m.get("favoritedCount") is not None else m.get("favoritesCount"),
        "int",
        "era (historical) / modern (live)",
    ),
    ("created", ("created", "created_date"), lambda m: m.get("created"), "date", "match / modern ISO"),
    ("updated", ("updated", "updated_date"), lambda m: m.get("updated"), "date", "era (snapshot date)"),
    ("maxPlayers", ("max_players", "maxPlayers"), lambda m: m.get("maxPlayers"), "int", "era (fallback modern)"),
    ("price", ("price",), lambda m: m.get("price"), "price", "era (fallback modern)"),
    ("genre", ("genre", "genres"), lambda m: m.get("genre"), "str", "era (classic genres removed)"),
    (
        "allowedGearGenres",
        ("allowed_gear_genres", "allowedGearGenres", "gear"),
        lambda m: m.get("allowedGearGenres"),
        "list",
        "era (fallback modern)",
    ),
    (
        "copyingAllowed",
        ("copying_allowed", "copyingAllowed"),
        lambda m: m.get("copyingAllowed"),
        "bool",
        "era (archive uncopylocked state)",
    ),
    (
        "icon / thumbnail",
        ("thumbnail_url", "thumbnailUrl", "icon_url"),
        lambda m: m.get("iconUrl"),
        "url",
        "era (classic box art)",
    ),
    (
        "screenshots / media",
        ("screenshot_urls", "screenshots", "media"),
        lambda m: m.get("media"),
        "count",
        "era (classic screenshots)",
    ),
    ("badges", ("badges",), lambda m: m.get("badges"), "count", "era (classic badges)"),
    ("gamePasses", ("gamepasses", "gamePasses"), lambda m: m.get("gamePasses"), "count", "era (classic passes)"),
    ("commentsCount", ("comments_count", "commentsCount"), lambda m: None, "era_only", "era ONLY (removed on modern)"),
    ("lastUpdateNote", ("last_update_note", "lastUpdateNote"), lambda m: None, "era_only", "era ONLY (removed on modern)"),
    ("universeAvatarType", (), lambda m: m.get("universeAvatarType"), "modern_only", "modern ONLY (R6/R15 era config)"),
    ("studioAccessToApisAllowed", (), lambda m: m.get("studioAccessToApisAllowed"), "modern_only", "modern ONLY"),
    ("createVipServersAllowed", (), lambda m: m.get("createVipServersAllowed"), "modern_only", "modern ONLY"),
    ("isContentRestricted", (), lambda m: m.get("isContentRestricted"), "modern_only", "modern ONLY"),
    ("isOfficiallyLicensed", (), lambda m: m.get("isOfficiallyLicensed"), "modern_only", "modern ONLY"),
    ("isCommunityLicensed", (), lambda m: m.get("isCommunityLicensed"), "modern_only", "modern ONLY"),
]


def compare_field(era_val: Any, mod_val: Any, kind: str, mod_is_gone: bool) -> str:
    if kind == "modern_only":
        if mod_is_gone or mod_val is None:
            return "gone"
        return "modern-only"
    if kind == "era_only":
        if era_val is not None:
            return "gone"
        return "absent"
    if kind == "price":
        if era_val is None and mod_is_gone:
            return "absent"
        if era_val is not None and mod_is_gone:
            return "gone"
        if era_val is None and not mod_is_gone:
            return "era-missing"
        # Modern API uses null for free (0 Robux); Wayback uses 0
        e_price = int(era_val) if str(era_val).isdigit() else 0
        m_price = 0 if mod_val is None else (int(mod_val) if str(mod_val).isdigit() else -1)
        return "match" if e_price == m_price else "diff"

    if era_val is None and (mod_is_gone or mod_val is None):
        return "absent"
    if era_val is not None and (mod_is_gone or mod_val is None):
        return "gone"
    if era_val is None and mod_val is not None:
        return "era-missing"

    if kind == "str":
        return "match" if _norm_str(era_val) == _norm_str(mod_val) else "diff"
    if kind == "int":
        try:
            return "match" if int(era_val) == int(mod_val) else "diff"
        except (TypeError, ValueError):
            return "diff"
    if kind == "bool":
        return "match" if bool(era_val) == bool(mod_val) else "diff"
    if kind == "date":
        return "match" if _norm_date(era_val) == _norm_date(mod_val) else "diff"
    if kind == "list":
        e_set = {_norm_str(x) for x in era_val} if isinstance(era_val, list) else {_norm_str(era_val)}
        m_set = {_norm_str(x) for x in mod_val} if isinstance(mod_val, list) else {_norm_str(mod_val)}
        return "match" if e_set == m_set else "diff"
    if kind == "count":
        e_len = len(era_val) if isinstance(era_val, list) else (int(era_val) if isinstance(era_val, int) else 1)
        m_len = len(mod_val) if isinstance(mod_val, list) else (int(mod_val) if isinstance(mod_val, int) else 1)
        return "match" if e_len == m_len else "diff"
    if kind == "url":
        return "match" if _norm_str(era_val) == _norm_str(mod_val) else "diff"
    return "diff"


def pick_representative_wayback(
    rows: list[dict[str, Any]],
) -> tuple[dict[str, dict[str, Any]], dict[int, dict[str, Any]]]:
    """Pick the richest (most non-null fields, preferring earliest classic epoch) Wayback row per game."""
    by_title: dict[str, dict[str, Any]] = {}
    by_pid: dict[int, dict[str, Any]] = {}

    def score(row: dict[str, Any]) -> tuple[int, str]:
        fields = row.get("fields") or {}
        populated = sum(1 for v in fields.values() if v is not None and v != "" and v != [])
        ts = str(row.get("capture_timestamp") or "99999999")
        return (populated, ts)

    for row in rows:
        title = row.get("canonical_title")
        pid = row.get("place_id")
        s = score(row)
        if title:
            prev = by_title.get(title)
            if prev is None or (s[0] > score(prev)[0]) or (s[0] == score(prev)[0] and s[1] < score(prev)[1]):
                by_title[title] = row
        if pid is not None:
            try:
                ipid = int(pid)
            except (TypeError, ValueError):
                ipid = None
            if ipid:
                prev = by_pid.get(ipid)
                if prev is None or (s[0] > score(prev)[0]) or (s[0] == score(prev)[0] and s[1] < score(prev)[1]):
                    by_pid[ipid] = row
    return by_title, by_pid


def generate_parity_doc(
    modern_data: dict[str, dict[str, Any]],
    wayback_rows: list[dict[str, Any]],
    out_path: str,
    census: dict[str, int] | None = None,
) -> dict[str, Any]:
    """Generate docs/rbx-modern-parity.md and return summary statistics."""
    wb_by_title, wb_by_pid = pick_representative_wayback(wayback_rows)

    live_count = sum(1 for v in modern_data.values() if v["status"] == "live")
    cd_count = sum(1 for v in modern_data.values() if v["status"] == "content_deleted_modern")
    unavail_count = sum(1 for v in modern_data.values() if v["status"] == "unavailable_modern")
    queried_count = live_count + cd_count + unavail_count
    no_pid_count = (census or {}).get("no_place_id", 0)
    deferred_count = (census or {}).get("deferred", 0)
    total = (census or {}).get("total_canonical", queried_count + no_pid_count + deferred_count)
    with_pid_count = total - no_pid_count

    unavail_reasons: dict[str, int] = {}
    for v in modern_data.values():
        if v["status"] in ("unavailable_modern", "content_deleted_modern"):
            r = v.get("reason") or "unknown"
            unavail_reasons[r] = unavail_reasons.get(r, 0) + 1

    paired_entries: list[tuple[str, dict[str, Any], dict[str, Any] | None]] = []
    wayback_matched = 0
    for title, entry in modern_data.items():
        wb = wb_by_title.get(title)
        if wb is None:
            for pid in entry.get("place_ids", []):
                if pid in wb_by_pid:
                    wb = wb_by_pid[pid]
                    break
        if wb is not None:
            wayback_matched += 1
        paired_entries.append((title, entry, wb))

    field_stats: dict[str, dict[str, int]] = {
        spec[0]: {"match": 0, "diff": 0, "gone": 0, "modern-only": 0, "era-missing": 0, "absent": 0}
        for spec in PARITY_FIELDS
    }

    for title, entry, wb in paired_entries:
        if entry["status"] in ("no_place_id", "not_queried") and wb is None:
            continue
        wb_fields = (wb or {}).get("fields") or {}
        mod = entry.get("modern")
        mod_is_gone = mod is None
        for label, wb_keys, mod_fn, kind, _src in PARITY_FIELDS:
            era_val = _extract_wayback_field(wb_fields, *wb_keys) if wb_keys else None
            mod_val = mod_fn(mod) if mod is not None else None
            verdict = compare_field(era_val, mod_val, kind, mod_is_gone)
            field_stats[label][verdict] += 1

    pct = lambda n, d: f"{(100.0 * n / d):.1f}%" if d else "0.0%"
    lines: list[str] = []
    lines.append("# Roblox Archive: Modern Live Parity vs. Era Wayback Metadata")
    lines.append("")
    lines.append(
        "Generated by `tools/rbx-archive/modern.py` from `tools/rbx-archive/games.json`, "
        "`tools/rbx-archive/modern.json`, and `tools/rbx-archive/metadata.jsonl`."
    )
    lines.append("")
    lines.append("## 1. Live vs. Delisted Summary")
    lines.append("")
    lines.append("| Metric | Count | Share |")
    lines.append("|---|---:|---:|")
    lines.append(f"| Total canonical games (`games.json`) | {total:,} | 100.0% |")
    lines.append(f"| Games with recoverable `placeId` | {with_pid_count:,} | {pct(with_pid_count, total)} |")
    lines.append(f"| Queried against live Roblox API | {queried_count:,} | {pct(queried_count, with_pid_count)} of ID'd |")
    lines.append(f"| **Still live on modern Roblox** (`status == live`) | **{live_count:,}** | {pct(live_count, queried_count)} of queried |")
    lines.append(f"| Moderated / `[ Content Deleted ]` with metadata (`content_deleted_modern`) | {cd_count:,} | {pct(cd_count, queried_count)} of queried |")
    lines.append(f"| **Delisted / Gone** (`unavailable_modern`, incl. `[TITLE UNAVAILABLE]`) | **{unavail_count:,}** | {pct(unavail_count, queried_count)} of queried |")
    if deferred_count:
        lines.append(f"| Deferred long-tail single-variant games (`not_queried`) | {deferred_count:,} | {pct(deferred_count, with_pid_count)} of ID'd |")
    lines.append(f"| No `placeId` in archive (`no_place_id`) | {no_pid_count:,} | {pct(no_pid_count, total)} |")
    lines.append(f"| Games with Wayback era snapshot (`metadata.jsonl`) | {wayback_matched:,} | {pct(wayback_matched, queried_count)} of queried |")
    lines.append("")

    if unavail_reasons:
        lines.append("### Delisted / Unavailable Breakdown")
        lines.append("")
        lines.append("| Reason | Count |")
        lines.append("|---|---:|")
        for r, c in sorted(unavail_reasons.items(), key=lambda kv: (-kv[1], kv[0])):
            lines.append(f"| `{r}` | {c:,} |")
        lines.append("")

    lines.append("## 2. Field-Level Parity Table (Era Wayback vs. Modern Live)")
    lines.append("")
    lines.append(
        "Aggregated across all queried canonical games and Wayback-matched games. "
        "Verdicts: `match` (equal after normalization), `diff` (both present, diverged), "
        "`gone` (present in era snapshot, missing/delisted on modern Roblox), "
        "`modern-only` (API field did not exist in classic era), `era-missing` (not recovered in Wayback)."
    )
    lines.append("")
    lines.append("| Field | `match` | `diff` | `gone` | `modern-only` | `era-missing` | C Catalog Source of Truth |")
    lines.append("|---|---:|---:|---:|---:|---:|---|")
    for label, _wbk, _mfn, _kind, src in PARITY_FIELDS:
        st = field_stats[label]
        lines.append(
            f"| `{label}` | {st['match']} | {st['diff']} | {st['gone']} | "
            f"{st['modern-only']} | {st['era-missing']} | {src} |"
        )
    lines.append("")

    lines.append("## 3. Fields Where Era Data Is the ONLY Source of Truth")
    lines.append("")
    lines.append(
        "The C catalog (`src/apps/roblox_archive.c` / `src/apps/roblox_catalog.c`) MUST serve "
        "era Wayback/archive values by default (falling back to modern only where noted) for:"
    )
    lines.append("")
    era_only_reasons = [
        ("`title / name` (delisted, moderated, or renamed classics)", "Delisted universes return `[TITLE UNAVAILABLE]` or `[ Content Deleted ]`; surviving classics are frequently renamed (e.g. event suffixes)."),
        ("`description`", "Modern descriptions are rewritten for nostalgia/events or wiped on moderated places; era HTML preserves the original author copy."),
        ("`visits`, `playing`, `upVotes`, `downVotes`, `favoritedCount` (era snapshot)", "Modern counters reflect 2026 totals (or `0` when delisted); era-authentic display requires the epoch snapshot values."),
        ("`updated` (era last-updated date)", "Modern `updated` reflects recent platform migrations or Studio re-saves (e.g. 2026), not the classic era revision date."),
        ("`genre` (classic Roblox genre taxonomy)", "Roblox replaced classic genres (`Town and City`, `Fighting`, `Building`, `Comedy`, `Naval`, etc.) with `genre_l1`/`genre_l2` or `All`."),
        ("`copyingAllowed` (era uncopylocked state)", "Many archived places were uncopylocked in their era and later locked (or vice versa); archive + era HTML is authoritative."),
        ("`icon / thumbnail` & `screenshots / media` (classic box art)", "Modern thumbnails are `tr.rbxcdn.com` 16:9 renders or placeholders; classic 4:3 thumbnails and era screenshots only exist in Wayback/archive."),
        ("`badges` & `gamePasses` (classic catalog items)", "Modern badges include recent events (e.g. The Hunt) while classic badges/gamepasses were deleted or migrated."),
        ("`commentsCount`", "Roblox permanently removed place comments; the modern API has no equivalent field (`gone` everywhere)."),
        ("`lastUpdateNote`", "Classic place update notes do not exist in modern Roblox APIs (`gone` everywhere)."),
        ("All metadata for `unavailable_modern` & `no_place_id` games", f"{unavail_count + no_pid_count:,} canonical games cannot be hydrated from live Roblox APIs at all."),
    ]
    for field_name, why in era_only_reasons:
        lines.append(f"- **{field_name}**: {why}")
    lines.append("")

    lines.append("## 4. Side-by-Side Comparison (Era Wayback Snapshot vs. Modern Live)")
    lines.append("")
    showcase = [
        (t, e, wb)
        for (t, e, wb) in paired_entries
        if wb is not None or e["status"] in ("live", "content_deleted_modern", "unavailable_modern")
    ]
    showcase.sort(
        key=lambda item: (
            0 if item[2] is not None else 1,
            0 if item[1]["status"] == "live" else (1 if item[1]["status"] == "content_deleted_modern" else 2),
            -(item[1].get("modern") or {}).get("visits", 0) if isinstance((item[1].get("modern") or {}).get("visits"), int) else 0,
            item[0].lower(),
        )
    )

    if not showcase:
        lines.append("_No queried games or Wayback snapshots were present._")
        lines.append("")
    else:
        lines.append("### 4.1 Per-Game Status Overview (Top 100)")
        lines.append("")
        lines.append("| Canonical Title | Place ID | Universe ID | Modern Status | Era Epoch | Modern Visits | Modern Name |")
        lines.append("|---|---:|---:|---|---|---:|---|")
        for title, entry, wb in showcase[:100]:
            mod = entry.get("modern") or {}
            pid = entry.get("resolved_place_id") or entry.get("place_id")
            uid = entry.get("universe_id")
            epoch = (wb or {}).get("epoch") or (wb or {}).get("capture_timestamp") or "—"
            visits = _short(mod.get("visits")) if mod else "—"
            mname = _short(mod.get("name"), 36) if mod else f"_{entry.get('reason') or entry['status']}_"
            lines.append(
                f"| {_short(title, 36)} | {pid or '—'} | {uid or '—'} | `{entry['status']}` | {epoch} | {visits} | {mname} |"
            )
        if len(showcase) > 100:
            lines.append(
                f"\n_Showing first 100 of {len(showcase):,} queried/matched games; full dataset in `tools/rbx-archive/modern.json`._"
            )
        lines.append("")

        detailed = showcase[:25]
        lines.append("### 4.2 Detailed Per-Field Side-by-Side Tables")
        lines.append("")
        core_fields = [s for s in PARITY_FIELDS if s[3] != "modern_only"]
        for title, entry, wb in detailed:
            pid = entry.get("resolved_place_id") or entry.get("place_id")
            uid = entry.get("universe_id")
            wb_fields = (wb or {}).get("fields") or {}
            wb_ts = (wb or {}).get("capture_timestamp") or "none"
            mod = entry.get("modern")
            mod_is_gone = mod is None
            lines.append(
                f"#### {title} (Place `{pid or '—'}`, Universe `{uid or '—'}`, Status `{entry['status']}`, Wayback `{wb_ts}`)"
            )
            lines.append("")
            lines.append("| Field | Era Wayback Value | Modern Live Value | Parity |")
            lines.append("|---|---|---|---|")
            for label, wb_keys, mod_fn, kind, _src in core_fields:
                era_val = _extract_wayback_field(wb_fields, *wb_keys) if wb_keys else None
                mod_val = mod_fn(mod) if mod is not None else None
                verdict = compare_field(era_val, mod_val, kind, mod_is_gone)
                if verdict == "absent":
                    continue
                lines.append(
                    f"| `{label}` | {_short(era_val)} | {_short(mod_val)} | `{verdict}` |"
                )
            lines.append("")

    os.makedirs(os.path.dirname(out_path) or ".", exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines).rstrip() + "\n")

    return {
        "total": total,
        "with_place_id": with_pid_count,
        "queried": queried_count,
        "live": live_count,
        "content_deleted_modern": cd_count,
        "unavailable_modern": unavail_count,
        "deferred": deferred_count,
        "no_place_id": no_pid_count,
        "wayback_matched": wayback_matched,
        "field_stats": field_stats,
    }


def run_self_test() -> int:
    """Smoke-test live API resolution + unavailable detection without writing repo outputs."""
    sample = [
        {"canonical_title": "Crossroads", "era": "2007", "place_ids": [1818]},
        {"canonical_title": "Nonexistent Place", "era": "2008", "place_ids": [999999999999999]},
        {"canonical_title": "Unidentified Archive Map", "era": "2009", "place_ids": []},
    ]
    res, census = build_modern_data(sample, concurrency=4, max_extras=10)
    assert res["Crossroads"]["status"] == "live", f"Expected Crossroads live, got {res['Crossroads']}"
    assert res["Crossroads"]["universe_id"] == 13058
    assert res["Crossroads"]["modern"]["name"] == "Crossroads"
    assert res["Crossroads"]["modern"]["iconUrl"]
    assert res["Crossroads"]["modern"]["votes"]["upVotes"] > 0
    assert res["Nonexistent Place"]["status"] == "unavailable_modern"
    assert res["Nonexistent Place"]["modern"] is None
    assert census["no_place_id"] == 1

    unavail, reason = is_unavailable_game(
        {"id": 123, "name": "[TITLE UNAVAILABLE]", "visits": 0, "playing": 0, "favoritedCount": 0}
    )
    assert unavail and reason == "title_unavailable"
    assert compare_field(0, None, "price", False) == "match"
    print("SELF-TEST PASSED:", json.dumps({k: v["status"] for k, v in res.items()}))
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Fetch modern Roblox parity data and generate comparison doc.")
    ap.add_argument("--games", default="tools/rbx-archive/games.json", help="Input canonical games JSON")
    ap.add_argument("--wayback", default="tools/rbx-archive/metadata.jsonl", help="Input Wayback metadata JSONL")
    ap.add_argument("--out", default="tools/rbx-archive/modern.json", help="Output modern metadata JSON")
    ap.add_argument("--doc", default="docs/rbx-modern-parity.md", help="Output Markdown parity report")
    ap.add_argument("--concurrency", type=int, default=4, help="Concurrent HTTP workers")
    ap.add_argument("--universe-rps", type=float, default=0.95, help="Requests/sec cap for place->universe API")
    ap.add_argument("--max-resolve", type=int, default=0, help="Max games with place_ids to resolve (0 = all)")
    ap.add_argument("--max-extras", type=int, default=200, help="Max live universes to fetch per-universe extras (0 = all)")
    ap.add_argument("--resume", action="store_true", help="Reuse already-fetched entries from --out")
    ap.add_argument("--verbose", action="store_true", help="Print progress to stderr")
    ap.add_argument("--self-test", action="store_true", help="Run smoke self-test against live API")
    args = ap.parse_args()

    if args.self_test:
        return run_self_test()

    if not os.path.exists(args.games):
        print(f"ERROR: input games file not found: {args.games}", file=sys.stderr)
        return 2

    games = load_games_json(args.games)
    wayback_rows = load_wayback_jsonl(args.wayback)
    wb_pid_by_title: dict[str, int] = {}
    for r in wayback_rows:
        t = r.get("canonical_title")
        p = r.get("place_id")
        if t and p and t not in wb_pid_by_title:
            try:
                wb_pid_by_title[t] = int(p)
            except (TypeError, ValueError):
                pass

    existing: dict[str, dict[str, Any]] = {}
    if args.resume and os.path.exists(args.out):
        try:
            with open(args.out, "r", encoding="utf-8") as f:
                existing = json.load(f)
        except (OSError, json.JSONDecodeError):
            existing = {}

    modern_data, census = build_modern_data(
        games,
        concurrency=args.concurrency,
        wayback_pid_by_title=wb_pid_by_title,
        max_resolve=args.max_resolve,
        max_extras=args.max_extras,
        existing=existing,
        universe_rps=args.universe_rps,
        verbose=args.verbose,
    )

    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as f:
        json.dump(modern_data, f, indent=2, ensure_ascii=False)
        f.write("\n")

    summary = generate_parity_doc(modern_data, wayback_rows, args.doc, census=census)
    print(json.dumps(summary, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
