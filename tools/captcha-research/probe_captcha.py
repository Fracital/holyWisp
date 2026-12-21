#!/usr/bin/env python3
"""Read-only, polite, identifiable probe of Roblox's public captcha & challenge endpoints.

This script performs ONLY unauthenticated GET/HEAD requests to public endpoints
to document HTTP status codes, headers, CSP directives, and public metadata JSON.
It contains NO captcha solving, bypassing, or authentication-automation logic.
"""

from __future__ import annotations

import argparse
import json
import sys
import time
import urllib.error
import urllib.request
from typing import Any

USER_AGENT = "holyWisp-captcha-research/1.0 (read-only design study)"

KEEP_HEADERS = {
    "content-type",
    "content-length",
    "cache-control",
    "server",
    "set-cookie",
    "roblox-machine-id",
    "x-roblox-edge",
    "x-ratelimit-limit",
    "x-ratelimit-remaining",
    "x-ratelimit-reset",
    "rblx-challenge-id",
    "rblx-challenge-type",
    "rblx-challenge-metadata",
    "accept-ch",
    "permissions-policy",
    "alt-svc",
    "capi-worker-type",
}


def fetch(url: str, method: str = "GET", timeout: float = 10.0) -> dict[str, Any]:
    req = urllib.request.Request(url, method=method, headers={"User-Agent": USER_AGENT})
    status = 0
    headers: dict[str, list[str]] = {}
    body = b""
    error = None
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            status = resp.status
            for k, v in resp.headers.items():
                lk = k.lower()
                if lk in KEEP_HEADERS:
                    headers.setdefault(lk, []).append(v)
            if method != "HEAD":
                body = resp.read(65536)
    except urllib.error.HTTPError as exc:
        status = exc.code
        for k, v in exc.headers.items():
            lk = k.lower()
            if lk in KEEP_HEADERS:
                headers.setdefault(lk, []).append(v)
        if method != "HEAD":
            body = exc.read(65536)
    except Exception as exc:  # noqa: BLE001
        error = str(exc)

    preview = body[:300].decode("utf-8", errors="replace").replace("\r", " ").replace("\n", " ")
    return {
        "method": method,
        "url": url,
        "status": status,
        "headers": headers,
        "body_bytes_read": len(body),
        "body_preview": preview,
        "error": error,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Read-only probe of public Roblox captcha endpoints.")
    parser.add_argument("--delay", type=float, default=0.5, help="Polite delay between requests (seconds).")
    parser.add_argument("--json", action="store_true", help="Emit machine-readable JSON.")
    args = parser.parse_args()

    results: list[dict[str, Any]] = []

    meta = fetch("https://apis.roblox.com/captcha/v1/metadata", "GET")
    results.append(meta)
    login_key = "476068BF-9607-4799-B53D-966BE98E2B81"
    if meta["status"] == 200:
        try:
            parsed = json.loads(meta["body_preview"] if meta["body_bytes_read"] <= 300 else "{}")
            login_key = parsed.get("funCaptchaPublicKeys", {}).get("ACTION_TYPE_WEB_LOGIN", login_key)
        except json.JSONDecodeError:
            pass

    targets = [
        ("GET", "https://www.roblox.com/captcha"),
        ("GET", "https://www.roblox.com/login"),
        ("GET", "https://www.roblox.com/"),
        ("GET", "https://apis.roblox.com/turnstile-service/v1/metadata"),
        ("GET", "https://apis.roblox.com/proof-of-work-service/v1/pow-puzzle"),
        ("GET", "https://apis.roblox.com/challenge/v1/continue"),
        ("GET", "https://apis.roblox.com/v2/captcha"),
        ("GET", "https://apis.roblox.com/rostile/v1/verify"),
        ("HEAD", f"https://arkoselabs.roblox.com/v2/{login_key}/api.js"),
    ]

    for method, url in targets:
        time.sleep(max(0.2, args.delay))
        results.append(fetch(url, method))

    if args.json:
        json.dump(results, sys.stdout, indent=2)
        sys.stdout.write("\n")
    else:
        for r in results:
            print(f"=== {r['method']} {r['url']} -> HTTP {r['status']} ===")
            for k, vals in sorted(r["headers"].items()):
                for v in vals:
                    print(f"  {k}: {v}")
            if r["body_preview"]:
                print(f"  body ({r['body_bytes_read']}B read): {r['body_preview'][:200]}")
            if r["error"]:
                print(f"  error: {r['error']}")
            print()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
