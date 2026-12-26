#!/usr/bin/env python3
"""Sync missing real Roblox thumbnails/icons referenced by the live catalog.

Usage:
  python3 tools/rbx-archive/auto_sync_all.py [--dry-run] [--check-edge-places]

Never invents or generates placeholder images. If Roblox does not return a
Completed image URL for a placeId, the missing file is logged and skipped.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import ssl
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

BASE_URL = "https://roblox.int.eli.gift"
THUMBS_DIR = Path("tools/roblox-astro/public/thumbs")
BATCH_SIZE = 50
THUMB_RE = re.compile(r"^/thumbs/(\d+)-(icon|thumb)\.png$")


def make_ssl_ctx() -> ssl.SSLContext:
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    return ctx


def fetch_json(url: str, ctx: ssl.SSLContext | None = None, timeout: int = 20):
    req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
    try:
        with urllib.request.urlopen(req, context=ctx, timeout=timeout) as resp:
            return json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as e:
        print(f"  HTTP {e.code} for {url}", file=sys.stderr)
        return None
    except Exception as e:
        print(f"  ERR {e} for {url}", file=sys.stderr)
        return None


def download_file(url: str, dest: Path, timeout: int = 20) -> bool:
    req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            data = resp.read()
        if len(data) < 128 or not data.startswith(b"\x89PNG"):
            return False
        dest.write_bytes(data)
        return True
    except Exception as e:
        print(f"  download failed {dest.name}: {e}", file=sys.stderr)
        return False


def collect_referenced_thumbs(ctx: ssl.SSLContext) -> tuple[set[int], set[int], list[dict]]:
    icons: set[int] = set()
    thumbs: set[int] = set()
    entries: list[dict] = []

    def add_url(u: str | None) -> None:
        if not u:
            return
        m = THUMB_RE.match(u.strip())
        if not m:
            return
        pid = int(m.group(1))
        if m.group(2) == "icon":
            icons.add(pid)
        else:
            thumbs.add(pid)

    # Walk catalog entries via sort=updated so every published row is visited.
    cursor = None
    for _ in range(60):
        url = f"{BASE_URL}/roblox/catalog/entries?sort=updated&limit=100"
        if cursor:
            url += "&cursor=" + urllib.parse.quote(cursor)
        data = fetch_json(url, ctx=ctx)
        if not data:
            break
        batch = data.get("entries") or []
        entries.extend(batch)
        for e in batch:
            add_url(e.get("thumbnail"))
        if not data.get("hasMore") or not data.get("nextCursor"):
            break
        cursor = data["nextCursor"]

    # Also check /roblox/catalog/home shelves.
    home = fetch_json(f"{BASE_URL}/roblox/catalog/home", ctx=ctx) or {}
    for key in ("sorts", "items", "entries", "games"):
        val = home.get(key)
        if isinstance(val, list):
            for item in val:
                if isinstance(item, dict):
                    add_url(item.get("thumbnail"))
                    for g in item.get("games") or []:
                        if isinstance(g, dict):
                            add_url(g.get("thumbnail"))
                            add_url(g.get("icon"))
    return icons, thumbs, entries


def sync_icons(missing: list[int], dry_run: bool) -> tuple[int, list[int]]:
    saved = 0
    failed: list[int] = []
    for i in range(0, len(missing), BATCH_SIZE):
        chunk = missing[i : i + BATCH_SIZE]
        ids = ",".join(str(x) for x in chunk)
        url = (
            "https://thumbnails.roblox.com/v1/places/gameicons"
            f"?placeIds={ids}&returnPolicy=PlaceHolder&size=256x256&format=Png&isCircular=false"
        )
        data = fetch_json(url)
        img_map: dict[int, str] = {}
        for row in (data or {}).get("data") or []:
            if row.get("state") == "Completed" and row.get("imageUrl"):
                img_map[int(row["targetId"])] = row["imageUrl"]
        for pid in chunk:
            img_url = img_map.get(pid)
            if not img_url:
                failed.append(pid)
                continue
            dest = THUMBS_DIR / f"{pid}-icon.png"
            if dry_run:
                print(f"  [dry-run] would fetch {dest.name}")
                saved += 1
            elif download_file(img_url, dest):
                saved += 1
                print(f"  saved {dest.name}")
            else:
                failed.append(pid)
        time.sleep(0.3)
    return saved, failed


def sync_thumbs(missing: list[int], dry_run: bool) -> tuple[int, list[int]]:
    saved = 0
    failed: list[int] = []
    pid_to_uid: dict[int, int] = {}
    for pid in missing:
        u = fetch_json(f"https://apis.roblox.com/universes/v1/places/{pid}/universe")
        uid = (u or {}).get("universeId")
        if uid:
            pid_to_uid[pid] = int(uid)
        else:
            failed.append(pid)
        time.sleep(0.1)

    uid_to_pids: dict[int, list[int]] = {}
    for pid, uid in pid_to_uid.items():
        uid_to_pids.setdefault(uid, []).append(pid)

    uids = list(uid_to_pids.keys())
    for i in range(0, len(uids), BATCH_SIZE):
        chunk = uids[i : i + BATCH_SIZE]
        ids = ",".join(str(x) for x in chunk)
        url = (
            "https://thumbnails.roblox.com/v1/games/multiget/thumbnails"
            f"?universeIds={ids}&countPerUniverse=1&defaults=true&size=768x432&format=Png&isCircular=false"
        )
        data = fetch_json(url)
        img_map: dict[int, str] = {}
        for row in (data or {}).get("data") or []:
            uid = row.get("universeId")
            tlist = row.get("thumbnails") or []
            if uid and tlist and tlist[0].get("state") == "Completed" and tlist[0].get("imageUrl"):
                img_map[int(uid)] = tlist[0]["imageUrl"]
        for uid in chunk:
            img_url = img_map.get(uid)
            for pid in uid_to_pids[uid]:
                if not img_url:
                    failed.append(pid)
                    continue
                dest = THUMBS_DIR / f"{pid}-thumb.png"
                if dry_run:
                    print(f"  [dry-run] would fetch {dest.name}")
                    saved += 1
                elif download_file(img_url, dest):
                    saved += 1
                    print(f"  saved {dest.name}")
                else:
                    failed.append(pid)
        time.sleep(0.3)
    return saved, failed


def norm_key(s: str) -> str:
    s = re.sub(r"\.(rbxlx?|rbxmx?)$", "", (s or "").lower())
    return re.sub(r"[^a-z0-9]+", "", s)


def check_edge_place_mismatches(entries: list[dict]) -> None:
    try:
        out = subprocess.check_output(
            ["ssh", "-o", "ConnectTimeout=5", "edge", "ls -1 /var/www/roblox/places"],
            text=True,
            timeout=15,
        )
    except Exception as e:
        print(f"edge place check skipped: {e}", file=sys.stderr)
        return
    staged_map: dict[str, str] = {}
    for line in out.splitlines():
        name = line.strip()
        if not name:
            continue
        staged_map[norm_key(name)] = name

    mismatches = []
    for e in entries:
        pid = e.get("placeId", 0)
        pf = e.get("placeFile") or ""
        title = e.get("title") or ""
        if pid >= 900000000:
            continue
        if pf in ("", "baseplate"):
            tk = norm_key(title)
            if tk in staged_map:
                mismatches.append((pid, title, staged_map[tk]))
    print(f"real-id baseplate entries matching a staged edge file: {len(mismatches)}")
    for pid, title, fname in mismatches[:20]:
        print(f"  placeId={pid} title={title!r} staged={fname}")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--check-edge-places", action="store_true")
    args = ap.parse_args()

    THUMBS_DIR.mkdir(parents=True, exist_ok=True)
    ctx = make_ssl_ctx()
    icons, thumbs, entries = collect_referenced_thumbs(ctx)
    # Seed the known 404s seen on live /home and /charts in case they come from non-catalog lists.
    icons.update({57846707, 6253885732, 4628156432})
    thumbs.update({22818077, 160198211, 19040261, 342910})

    missing_icons = sorted(pid for pid in icons if not (THUMBS_DIR / f"{pid}-icon.png").exists())
    missing_thumbs = sorted(pid for pid in thumbs if not (THUMBS_DIR / f"{pid}-thumb.png").exists())

    print(f"catalog entries walked: {len(entries)}")
    print(f"icons referenced={len(icons)} missing={len(missing_icons)}")
    print(f"thumbs referenced={len(thumbs)} missing={len(missing_thumbs)}")

    ic_saved, ic_fail = sync_icons(missing_icons, args.dry_run) if missing_icons else (0, [])
    th_saved, th_fail = sync_thumbs(missing_thumbs, args.dry_run) if missing_thumbs else (0, [])

    print(f"icons saved={ic_saved} failed={len(ic_fail)}")
    if ic_fail:
        print(f"  missing icon placeIds: {ic_fail[:25]}")
    print(f"thumbs saved={th_saved} failed={len(th_fail)}")
    if th_fail:
        print(f"  missing thumb placeIds: {th_fail[:25]}")

    if args.check_edge_places:
        check_edge_place_mismatches(entries)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
