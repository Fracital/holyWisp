#!/usr/bin/env python3
"""
fetch_seed_icons.py - Fetch real Roblox icons + 768x432 thumbnails for the seeded
classic place ids into tools/roblox-astro/public/thumbs/.

Paced politely: one place->universe lookup at a time with backoff on 429, then
batched icon and thumbnail requests (up to 50 universes per call). Placeholder
images (the default Roblox "no image" tiles) are rejected by size so a card never
shows a blank frame.
"""

from __future__ import annotations

import json
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path("/home/dev/src/holyWisp")
THUMBS = ROOT / "tools" / "roblox-astro" / "public" / "thumbs"
SEED = ROOT / "src" / "apps" / "roblox_archive_seed.h"
UA = {"User-Agent": "Mozilla/5.0 (X11; Linux x86_64) holywisp-seed/1.0"}

# Roblox returns these byte sizes for its "no image" placeholder.
PLACEHOLDER_SIZES = {7150, 9212, 11442, 29050, 28158}


def get(url: str, tries: int = 6) -> bytes:
    delay = 5.0
    for attempt in range(tries):
        try:
            req = urllib.request.Request(url, headers=UA)
            return urllib.request.urlopen(req, timeout=25).read()
        except urllib.error.HTTPError as e:
            if e.code in (429, 503) and attempt + 1 < tries:
                time.sleep(delay)
                delay *= 2
                continue
            raise
        except Exception:
            if attempt + 1 < tries:
                time.sleep(delay)
                delay *= 2
                continue
            raise
    raise RuntimeError("unreachable")


def main() -> int:
    text = SEED.read_text()
    real_ids = set()
    for line in text.splitlines():
        line = line.strip()
        if not line.startswith("{"):
            continue
        pid = line.split(",", 1)[0].strip().lstrip("{").strip()
        if pid.isdigit() and int(pid) < 900000000:
            real_ids.add(int(pid))
    ids: list[int] = sorted(real_ids)
    print(f"real place ids: {len(ids)}", flush=True)

    universe_of: dict[int, int] = {}
    for pid in ids:
        try:
            data = json.loads(get(f"https://apis.roblox.com/universes/v1/places/{pid}/universe"))
            uid = int(data["universeId"])
            universe_of[pid] = uid
        except Exception as e:  # noqa: BLE001
            print(f"universe {pid}: {str(e)[:60]}", flush=True)
        time.sleep(0.35)
    print(f"universes resolved: {len(universe_of)}", flush=True)
    json.dump(universe_of, open("/tmp/harv/universes.json", "w"))

    todo = [pid for pid in ids if pid in universe_of]
    items = list(universe_of.items())
    for i in range(0, len(items), 50):
        chunk = items[i : i + 50]
        uids = ",".join(str(u) for _, u in chunk)
        try:
            data = json.loads(get(f"https://thumbnails.roblox.com/v1/games/icons?universeIds={uids}&size=512x512&format=Png&isCircular=false"))
            for row in data.get("data", []):
                uid = int(row.get("targetId") or 0)
                url = row.get("imageUrl")
                if not url or not uid:
                    continue
                pid = next((p for p, u in chunk if u == uid), None)
                if pid is None:
                    continue
                blob = get(url)
                if blob[:4] != b"\x89PNG" or len(blob) in PLACEHOLDER_SIZES:
                    continue
                (THUMBS / f"{pid}-icon.png").write_bytes(blob)
                print(f"icon {pid} {len(blob)}", flush=True)
        except Exception as e:  # noqa: BLE001
            print(f"icons chunk {i}: {str(e)[:70]}", flush=True)
        time.sleep(1.0)

        try:
            data = json.loads(
                get(
                    f"https://thumbnails.roblox.com/v1/games/multiget/thumbnails?universeIds={uids}"
                    "&countPerUniverse=1&defaults=true&size=768x432&format=Png&isCircular=false"
                )
            )
            for row in data.get("data", []):
                uid = int(row.get("universeId") or row.get("targetId") or 0)
                shots = row.get("thumbnails") or []
                if not shots or not uid:
                    continue
                pid = next((p for p, u in chunk if u == uid), None)
                if pid is None:
                    continue
                blob = get(shots[0]["imageUrl"])
                if blob[:4] != b"\x89PNG" or len(blob) in PLACEHOLDER_SIZES:
                    continue
                (THUMBS / f"{pid}-thumb.png").write_bytes(blob)
                print(f"thumb {pid} {len(blob)}", flush=True)
        except Exception as e:  # noqa: BLE001
            print(f"thumbs chunk {i}: {str(e)[:70]}", flush=True)
        time.sleep(1.0)

    print("DONE", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
