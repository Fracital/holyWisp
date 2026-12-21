#!/usr/bin/env python3
"""Mirror real Roblox game icons & 16:9 thumbnails locally for holyWisp.

Downloads iconUrl and thumbnailUrl for all 165 games in
tools/rbx-archive/trending.json into tools/roblox-astro/public/thumbs/,
validates image magic bytes, generates crisp SVG artwork for krunk.io,
and updates trending.json with same-origin /thumbs/... paths (setting
iconUrl, thumbnailUrl, localIconUrl, localThumbUrl) so zero *.rbxcdn.com
URLs leak to clients.
"""

from __future__ import annotations

import concurrent.futures
import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[2]
TRENDING_PATH = REPO_ROOT / "tools" / "rbx-archive" / "trending.json"
MODERN_PATH = REPO_ROOT / "tools" / "rbx-archive" / "modern.json"
THUMBS_DIR = REPO_ROOT / "tools" / "roblox-astro" / "public" / "thumbs"

USER_AGENT = (
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/128.0.0.0 Safari/537.36"
)

KRUNK_ICON_SVG = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512" width="512" height="512">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#111622"/>
      <stop offset="55%" stop-color="#1e2b4d"/>
      <stop offset="100%" stop-color="#335fff"/>
    </linearGradient>
    <linearGradient id="accent" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#60a5fa"/>
      <stop offset="100%" stop-color="#335fff"/>
    </linearGradient>
  </defs>
  <rect width="512" height="512" rx="48" fill="url(#bg)"/>
  <g opacity="0.16" stroke="#93c5fd" stroke-width="2">
    <path d="M0 128H512M0 256H512M0 384H512M128 0V512M256 0V512M384 0V512"/>
  </g>
  <circle cx="256" cy="216" r="112" fill="none" stroke="url(#accent)" stroke-width="14"/>
  <path d="M256 76v42M256 314v42M116 216h42M354 216h42" stroke="#60a5fa" stroke-width="14" stroke-linecap="round"/>
  <circle cx="256" cy="216" r="16" fill="#f8fafc"/>
  <text x="256" y="424" text-anchor="middle" font-family="system-ui,-apple-system,Segoe UI,Roboto,sans-serif" font-size="68" font-weight="900" letter-spacing="4" fill="#ffffff">KRUNK</text>
  <rect x="176" y="446" width="160" height="8" rx="4" fill="#60a5fa"/>
</svg>
"""

KRUNK_THUMB_SVG = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 768 432" width="768" height="432">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#0f1524"/>
      <stop offset="50%" stop-color="#1b2a4e"/>
      <stop offset="100%" stop-color="#335fff"/>
    </linearGradient>
  </defs>
  <rect width="768" height="432" fill="url(#bg)"/>
  <g opacity="0.14" stroke="#93c5fd" stroke-width="2">
    <path d="M0 108H768M0 216H768M0 324H768M128 0V432M256 0V432M384 0V432M512 0V432M640 0V432"/>
  </g>
  <circle cx="220" cy="216" r="96" fill="none" stroke="#60a5fa" stroke-width="12"/>
  <path d="M220 96v36M220 300v36M100 216h36M304 216h36" stroke="#60a5fa" stroke-width="12" stroke-linecap="round"/>
  <circle cx="220" cy="216" r="14" fill="#ffffff"/>
  <text x="364" y="212" font-family="system-ui,-apple-system,Segoe UI,Roboto,sans-serif" font-size="72" font-weight="900" letter-spacing="3" fill="#ffffff">krunk.io</text>
  <text x="368" y="258" font-family="system-ui,-apple-system,Segoe UI,Roboto,sans-serif" font-size="24" font-weight="600" fill="#bfdbfe">Browser FPS Arena</text>
</svg>
"""


def detect_image_ext(data: bytes) -> str | None:
    """Return canonical image extension if magic bytes match a real image."""
    if len(data) < 12:
        return None
    if data[:8] == b"\x89PNG\r\n\x1a\n":
        return "png"
    if data[:3] == b"\xff\xd8\xff":
        return "jpg"
    if data[:6] in (b"GIF87a", b"GIF89a"):
        return "gif"
    if data[:4] == b"RIFF" and data[8:12] == b"WEBP":
        return "webp"
    return None


def is_remote_url(url: Any) -> bool:
    return isinstance(url, str) and (url.startswith("https://") or url.startswith("http://"))


def fetch_bytes(url: str, timeout: float = 15.0, retries: int = 3) -> bytes | None:
    last_err: Exception | None = None
    for attempt in range(retries):
        req = urllib.request.Request(
            url,
            headers={
                "User-Agent": USER_AGENT,
                "Accept": "image/avif,image/webp,image/png,image/jpeg,image/*,*/*;q=0.8",
            },
        )
        try:
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                if resp.status != 200:
                    continue
                data = resp.read(12 * 1024 * 1024)
                if detect_image_ext(data):
                    return data
        except (urllib.error.URLError, TimeoutError, OSError) as exc:
            last_err = exc
        if attempt + 1 < retries:
            time.sleep(0.4 * (attempt + 1))
    _ = last_err
    return None


def fetch_roblox_place_icons(place_ids: list[int]) -> dict[int, str]:
    """Best-effort lookup of missing 512x512 icons via Roblox thumbnails API."""
    found: dict[int, str] = {}
    if not place_ids:
        return found
    for i in range(0, len(place_ids), 50):
        batch = place_ids[i : i + 50]
        qs = urllib.parse.urlencode(
            {
                "placeIds": ",".join(str(p) for p in batch),
                "returnPolicy": "PlaceHolder",
                "size": "512x512",
                "format": "Png",
                "isCircular": "false",
            }
        )
        url = f"https://thumbnails.roblox.com/v1/places/gameicons?{qs}"
        req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT, "Accept": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=15.0) as resp:
                payload = json.loads(resp.read().decode("utf-8"))
            for row in payload.get("data", []):
                tid = row.get("targetId")
                img = row.get("imageUrl")
                if isinstance(tid, int) and is_remote_url(img):
                    found[tid] = img
        except Exception:
            continue
    return found


def fetch_roblox_place_thumbs(place_ids: list[int], existing_universes: dict[int, int]) -> dict[int, str]:
    """Best-effort lookup of missing 768x432 16:9 thumbnails via Roblox APIs."""
    found: dict[int, str] = {}
    if not place_ids:
        return found
    pid_to_uid: dict[int, int] = {}
    for pid in place_ids:
        uid = existing_universes.get(pid)
        if isinstance(uid, int) and uid > 0:
            pid_to_uid[pid] = uid
            continue
        url = f"https://apis.roblox.com/universes/v1/places/{pid}/universe"
        req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT, "Accept": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=10.0) as resp:
                data = json.loads(resp.read().decode("utf-8"))
            u = data.get("universeId")
            if isinstance(u, int) and u > 0:
                pid_to_uid[pid] = u
        except Exception:
            continue

    uid_to_pids: dict[int, list[int]] = {}
    for pid, uid in pid_to_uid.items():
        uid_to_pids.setdefault(uid, []).append(pid)

    uids = sorted(uid_to_pids.keys())
    for i in range(0, len(uids), 50):
        batch = uids[i : i + 50]
        qs = urllib.parse.urlencode(
            {
                "universeIds": ",".join(str(u) for u in batch),
                "countPerUniverse": "1",
                "defaults": "true",
                "size": "768x432",
                "format": "Png",
                "isCircular": "false",
            }
        )
        url = f"https://thumbnails.roblox.com/v1/games/multiget/thumbnails?{qs}"
        req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT, "Accept": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=15.0) as resp:
                payload = json.loads(resp.read().decode("utf-8"))
            for row in payload.get("data", []):
                uid = row.get("universeId")
                thumbs = row.get("thumbnails") or []
                if isinstance(uid, int) and thumbs and is_remote_url(thumbs[0].get("imageUrl")):
                    img = thumbs[0]["imageUrl"]
                    for pid in uid_to_pids.get(uid, []):
                        found[pid] = img
        except Exception:
            continue
    return found


def find_existing_local(place_id: int, kind: str) -> str | None:
    """Return existing /thumbs/<placeId>-<kind>.<ext> if valid on disk."""
    for ext in ("png", "jpg", "webp", "gif"):
        p = THUMBS_DIR / f"{place_id}-{kind}.{ext}"
        if p.is_file() and p.stat().st_size >= 64:
            with p.open("rb") as fh:
                head = fh.read(16)
            if detect_image_ext(head):
                return f"/thumbs/{p.name}"
    return None


def mirror_one(place_id: int, kind: str, candidates: list[str]) -> tuple[int, str, str | None, bool]:
    """Download first valid candidate for (place_id, kind). Returns (pid, kind, local_url, cached)."""
    existing = find_existing_local(place_id, kind)
    if existing:
        return (place_id, kind, existing, True)

    seen: set[str] = set()
    ordered: list[str] = []
    # Prefer https over http
    for url in sorted(candidates, key=lambda u: 0 if u.startswith("https://") else 1):
        if is_remote_url(url) and url not in seen:
            seen.add(url)
            ordered.append(url)

    for url in ordered:
        data = fetch_bytes(url)
        if not data:
            continue
        ext = detect_image_ext(data)
        if not ext:
            continue
        out_path = THUMBS_DIR / f"{place_id}-{kind}.{ext}"
        tmp_path = THUMBS_DIR / f".{place_id}-{kind}.{ext}.tmp"
        tmp_path.write_bytes(data)
        os.replace(tmp_path, out_path)
        return (place_id, kind, f"/thumbs/{out_path.name}", False)

    return (place_id, kind, None, False)


def load_modern_urls() -> tuple[dict[int, list[str]], dict[int, list[str]]]:
    """Extract extra iconUrl and thumbnailUrls[0] candidates from modern.json."""
    icons: dict[int, list[str]] = {}
    thumbs: dict[int, list[str]] = {}
    if not MODERN_PATH.is_file():
        return icons, thumbs
    try:
        raw = json.loads(MODERN_PATH.read_text(encoding="utf-8"))
    except Exception:
        return icons, thumbs
    if not isinstance(raw, dict):
        return icons, thumbs
    for entry in raw.values():
        if not isinstance(entry, dict):
            continue
        pid = entry.get("resolved_place_id") or entry.get("place_id")
        if not isinstance(pid, int):
            continue
        mod = entry.get("modern")
        if not isinstance(mod, dict):
            continue
        iu = mod.get("iconUrl")
        if is_remote_url(iu):
            icons.setdefault(pid, []).append(iu)
        turls = mod.get("thumbnailUrls")
        if isinstance(turls, list):
            for tu in turls:
                if is_remote_url(tu):
                    thumbs.setdefault(pid, []).append(tu)
                    break
        tu_single = mod.get("thumbnailUrl")
        if is_remote_url(tu_single):
            thumbs.setdefault(pid, []).append(tu_single)
    return icons, thumbs


def main() -> int:
    THUMBS_DIR.mkdir(parents=True, exist_ok=True)

    # Always write crisp krunk.io SVGs
    (THUMBS_DIR / "krunk-icon.svg").write_text(KRUNK_ICON_SVG, encoding="utf-8")
    (THUMBS_DIR / "krunk-thumb.svg").write_text(KRUNK_THUMB_SVG, encoding="utf-8")

    trending = json.loads(TRENDING_PATH.read_text(encoding="utf-8"))
    modern_icons, modern_thumbs = load_modern_urls()

    icon_candidates: dict[int, list[str]] = {}
    thumb_candidates: dict[int, list[str]] = {}
    existing_universes: dict[int, int] = {}
    all_pids: set[int] = set()

    for era_data in trending.get("charts", {}).values():
        for item in era_data.get("items", []):
            pid = item.get("placeId")
            if not isinstance(pid, int):
                continue
            all_pids.add(pid)
            uid = item.get("universeId")
            if isinstance(uid, int) and uid > 0:
                existing_universes[pid] = uid
            for key in ("origIconUrl", "iconUrl"):
                val = item.get(key)
                if is_remote_url(val):
                    icon_candidates.setdefault(pid, []).append(val)
            for key in ("origThumbnailUrl", "thumbnailUrl"):
                val = item.get(key)
                if is_remote_url(val):
                    thumb_candidates.setdefault(pid, []).append(val)
            turls = item.get("thumbnailUrls")
            if isinstance(turls, list) and turls and is_remote_url(turls[0]):
                thumb_candidates.setdefault(pid, []).append(turls[0])

    for pid in all_pids:
        if pid in modern_icons:
            icon_candidates.setdefault(pid, []).extend(modern_icons[pid])
        if pid in modern_thumbs:
            thumb_candidates.setdefault(pid, []).extend(modern_thumbs[pid])

    # Lookup missing icons from Roblox thumbnails API
    missing_icon_pids = [
        pid for pid in sorted(all_pids) if not icon_candidates.get(pid) and not find_existing_local(pid, "icon")
    ]
    if missing_icon_pids:
        fetched = fetch_roblox_place_icons(missing_icon_pids)
        for pid, url in fetched.items():
            icon_candidates.setdefault(pid, []).append(url)
        print(f"Resolved {len(fetched)}/{len(missing_icon_pids)} missing iconUrls via thumbnails.roblox.com")

    tasks: list[tuple[int, str, list[str]]] = []
    for pid in sorted(all_pids):
        tasks.append((pid, "icon", icon_candidates.get(pid, [])))
        tasks.append((pid, "thumb", thumb_candidates.get(pid, [])))

    local_icons: dict[int, str] = {}
    local_thumbs: dict[int, str] = {}
    downloaded_icons = 0
    downloaded_thumbs = 0
    cached_icons = 0
    cached_thumbs = 0

    with concurrent.futures.ThreadPoolExecutor(max_workers=16) as pool:
        futures = [pool.submit(mirror_one, pid, kind, cands) for pid, kind, cands in tasks]
        for fut in concurrent.futures.as_completed(futures):
            pid, kind, local_url, was_cached = fut.result()
            if local_url:
                if kind == "icon":
                    local_icons[pid] = local_url
                    if was_cached:
                        cached_icons += 1
                    else:
                        downloaded_icons += 1
                else:
                    local_thumbs[pid] = local_url
                    if was_cached:
                        cached_thumbs += 1
                    else:
                        downloaded_thumbs += 1

    # Second pass: for any game still missing a real 16:9 thumb, resolve via Roblox multiget API
    missing_thumb_pids = [pid for pid in sorted(all_pids) if pid not in local_thumbs]
    if missing_thumb_pids:
        resolved_thumbs = fetch_roblox_place_thumbs(missing_thumb_pids, existing_universes)
        if resolved_thumbs:
            print(f"Resolved {len(resolved_thumbs)}/{len(missing_thumb_pids)} missing 16:9 thumbs via thumbnails.roblox.com")
            with concurrent.futures.ThreadPoolExecutor(max_workers=12) as pool:
                futs = [pool.submit(mirror_one, pid, "thumb", [url]) for pid, url in resolved_thumbs.items()]
                for fut in concurrent.futures.as_completed(futs):
                    pid, _kind, local_url, was_cached = fut.result()
                    if local_url:
                        local_thumbs[pid] = local_url
                        if was_cached:
                            cached_thumbs += 1
                        else:
                            downloaded_thumbs += 1

    # Update trending.json across all eras (preserve orig* URLs, rewrite iconUrl & thumbnailUrl to /thumbs/...)
    updated_items = 0
    leaked_urls = 0
    for era_data in trending.get("charts", {}).values():
        for item in era_data.get("items", []):
            pid = item.get("placeId")
            if not isinstance(pid, int):
                continue
            if is_remote_url(item.get("iconUrl")) and not item.get("origIconUrl"):
                item["origIconUrl"] = item["iconUrl"]
            if is_remote_url(item.get("thumbnailUrl")) and not item.get("origThumbnailUrl"):
                item["origThumbnailUrl"] = item["thumbnailUrl"]

            li = local_icons.get(pid) or local_thumbs.get(pid)
            lt = local_thumbs.get(pid) or local_icons.get(pid)

            item["localIconUrl"] = li
            item["localThumbUrl"] = lt
            item["iconUrl"] = li
            item["thumbnailUrl"] = lt
            updated_items += 1

            for check_key in ("iconUrl", "thumbnailUrl", "localIconUrl", "localThumbUrl"):
                v = item.get(check_key)
                if isinstance(v, str) and ("rbxcdn.com" in v or v.startswith("http://") or v.startswith("https://")):
                    leaked_urls += 1

    tmp_json = TRENDING_PATH.with_suffix(".json.tmp")
    tmp_json.write_text(json.dumps(trending, separators=(",", ":"), ensure_ascii=False), encoding="utf-8")
    os.replace(tmp_json, TRENDING_PATH)

    print(f"Total unique games: {len(all_pids)}")
    print(f"Mirrored icons: {len(local_icons)}/{len(all_pids)} (new={downloaded_icons}, cached={cached_icons})")
    print(f"Mirrored thumbs: {len(local_thumbs)}/{len(all_pids)} (new={downloaded_thumbs}, cached={cached_thumbs})")
    print(f"Games with at least one mirrored image: {len(set(local_icons) | set(local_thumbs))}/{len(all_pids)}")
    print(f"Updated era items: {updated_items}, leaked remote URLs in iconUrl/thumbnailUrl: {leaked_urls}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
