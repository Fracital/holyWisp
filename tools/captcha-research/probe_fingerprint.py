#!/usr/bin/env python3
"""Read-only, polite, identifiable probe of Roblox's public web fingerprinting surface.

Inspects cookies, HTTP headers, <meta> tags, /device-probe, /hba-service/v1/getServerNonce,
/rotating-client-service/v1/prelude/latest, and (optionally) byte offsets of fingerprint
collectors inside Roblox's shipped static JS bundles. No bypass or evasion logic.
"""

from __future__ import annotations

import argparse
import html
import json
import re
import sys
import time
import urllib.error
import urllib.request
from typing import Any

USER_AGENT = "holyWisp-captcha-research/1.0 (read-only design study)"


def get_bytes(url: str, timeout: float = 15.0) -> tuple[int, dict[str, list[str]], bytes]:
    req = urllib.request.Request(url, method="GET", headers={"User-Agent": USER_AGENT})
    headers: dict[str, list[str]] = {}
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            for k, v in resp.headers.items():
                headers.setdefault(k.lower(), []).append(v)
            return resp.status, headers, resp.read()
    except urllib.error.HTTPError as exc:
        for k, v in exc.headers.items():
            headers.setdefault(k.lower(), []).append(v)
        return exc.code, headers, exc.read()


def find_offsets(data: bytes, patterns: list[str]) -> dict[str, list[int]]:
    text = data.decode("utf-8", errors="replace")
    out: dict[str, list[int]] = {}
    for pat in patterns:
        out[pat] = [m.start() for m in re.finditer(pat, text)][:5]
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description="Read-only probe of Roblox web fingerprinting endpoints.")
    parser.add_argument("--delay", type=float, default=0.5, help="Polite delay between requests (seconds).")
    parser.add_argument(
        "--inspect-bundles",
        action="store_true",
        help="Also fetch Challenge.js, CoreUtilities.js, and px-cloud main.min.js to verify byte offsets.",
    )
    parser.add_argument("--json", action="store_true", help="Emit JSON output.")
    args = parser.parse_args()

    report: dict[str, Any] = {}

    status, hdrs, login_raw = get_bytes("https://www.roblox.com/login")
    login_html = login_raw.decode("utf-8", errors="replace")
    cookies = hdrs.get("set-cookie", [])
    machine_id = hdrs.get("roblox-machine-id", [])

    meta_tags: dict[str, str] = {}
    for name in ("device-meta", "hardware-backed-authentication-data", "csrf-token", "page-meta"):
        m = re.search(rf'<meta\s+name="{name}"[^>]*>', login_html, re.I | re.S)
        if m:
            meta_tags[name] = html.unescape(m.group(0))

    srcs = re.findall(r'<script[^>]+src=["\']([^"\']+)["\']', login_html, re.I)
    key_bundles = {
        "Challenge.js": next((s for s in srcs if s.endswith("-Challenge.js")), None),
        "CoreUtilities.js": next((s for s in srcs if s.endswith("-CoreUtilities.js")), None),
        "px_main.min.js": next((s for s in srcs if "px-cloud.net" in s), None),
    }

    report["login_page"] = {
        "status": status,
        "roblox_machine_id": machine_id,
        "set_cookie": cookies,
        "meta_tags_present": sorted(meta_tags.keys()),
        "key_bundles": key_bundles,
    }

    time.sleep(max(0.2, args.delay))
    st_dp, _, body_dp = get_bytes("https://www.roblox.com/device-probe?v=1.6.1")
    report["device_probe"] = {
        "status": st_dp,
        "bytes": len(body_dp),
        "body": body_dp.decode("utf-8", errors="replace").strip(),
    }

    time.sleep(max(0.2, args.delay))
    st_hba, _, body_hba = get_bytes("https://apis.roblox.com/hba-service/v1/getServerNonce")
    report["hba_server_nonce"] = {
        "status": st_hba,
        "body": body_hba.decode("utf-8", errors="replace").strip(),
    }

    time.sleep(max(0.2, args.delay))
    st_rot, _, body_rot = get_bytes("https://apis.roblox.com/rotating-client-service/v1/prelude/latest")
    report["rotating_prelude"] = {
        "status": st_rot,
        "bytes": len(body_rot),
        "preview": body_rot[:180].decode("utf-8", errors="replace"),
    }

    if args.inspect_bundles:
        bundles_report: dict[str, Any] = {}
        bundle_patterns = {
            "Challenge.js": [
                r'CH=\{fonts:',
                r'videoCard:function\(',
                r'audio:function\(',
                r'canvas:function\(',
                r'buttonClicked:!0',
                r'ROSTILE_PUZZLE_TYPE_VISIBLE',
                r'px-captcha',
                r'turnstile-service/v1/metadata',
            ],
            "CoreUtilities.js": [
                r'rbx-device-probe:result',
                r'x-bound-auth-token',
                r'hbaObjectStore',
                r'ECDSA',
                r'RBXEventTrackerV2=',
                r'ChefScript\.thunks',
            ],
            "px_main.min.js": [
                r'_pxAppId',
                r'webglVendor',
                r'OfflineAudioContext',
                r'hardwareConcurrency',
                r'deviceMemory',
                r'webdriver',
                r'collector-a\.px-cloud\.net',
            ],
        }
        for name, url in key_bundles.items():
            if not url:
                continue
            time.sleep(max(0.2, args.delay))
            st_b, _, raw_b = get_bytes(url)
            bundles_report[name] = {
                "url": url,
                "status": st_b,
                "bytes": len(raw_b),
                "offsets": find_offsets(raw_b, bundle_patterns[name]),
            }
        report["bundles"] = bundles_report

    if args.json:
        json.dump(report, sys.stdout, indent=2)
        sys.stdout.write("\n")
    else:
        print(json.dumps(report, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
