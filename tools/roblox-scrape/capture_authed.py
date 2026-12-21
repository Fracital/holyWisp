#!/usr/bin/env python3
"""Authenticated read-only Roblox API contract & route capture via Firefox WebDriver BiDi.

Drives an already-authenticated cloned Firefox profile over ws://127.0.0.1:9224/session
using tools/roblox-scrape/bidi_firefox.py.

HARD SECURITY / SAFETY RULES:
- Read-only: navigates and performs GET probes only. Never POSTs, PUTs, DELETEs,
  buys, trades, joins, or mutates any Roblox state.
- NEVER writes, prints, logs, or commits cookie values, auth tokens, session IDs,
  or localStorage/sessionStorage VALUES. Records KEY NAMES and recursive JSON SHAPES only.
- Rate-limited to <= 2 requests/second, strictly sequential, one tab at a time.
- If ANY route displays a CAPTCHA, Turnstile, or anti-bot challenge, stops on that
  route immediately, records status="blocked_by_challenge", and moves on.

Usage:
    python3 tools/roblox-scrape/capture_authed.py \
        --bidi ws://127.0.0.1:9224/session \
        --out-json docs/roblox-parity/api-contracts-authed.json \
        --out-md docs/roblox-parity/AUTHED-ROUTES.md
"""
import argparse
import asyncio
import datetime
import json
import os
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

from bidi_firefox import BiDi  # noqa: E402

CANONICAL_AUTHED_ROUTES = [
    "/users/profile",
    "/my/avatar",
    "/my/messages",
    "/my/account",
    "/catalog",
    "/upgrades/robux",
    "/trades",
    "https://create.roblox.com/store/plugins",
    "https://create.roblox.com/docs",
    "https://create.roblox.com/store/models",
]

DEFAULT_ROUTES = [
    "/home",
    "/friends",
    "/users/me",
    "/username",
    "/inventory",
    "/avatar",
    "/avatar/editor",
    "/messages",
    "/notifications",
    "/settings",
    "/marketplace",
    "/library",
    "/groups",
    "/develop",
    "/create",
    "/plugins",
    "/docs",
    "/membership",
    "/transactions",
    "/giftcards",
    "/codes",
    "/referrals",
] + CANONICAL_AUTHED_ROUTES

# Read-only GET probes for the specified API hosts.
# Executed sequentially at <= 2 req/s via credentials-included GET in Firefox
# (or public GET for CDN hosts where CORS blocks credentialed fetch).
API_HOST_PROBES = [
    # apis.roblox.com
    {"group": "apis.roblox.com", "url": "https://apis.roblox.com/explore-api/v1/get-sorts?sessionId=00000000-0000-0000-0000-000000000000", "auth": True},
    {"group": "apis.roblox.com", "url": "https://apis.roblox.com/universal-app-configuration/v1/behaviors/account-settings-ui/content", "auth": True},
    {"group": "apis.roblox.com", "url": "https://apis.roblox.com/search-api/omni-search?searchQuery=classic&sessionId=00000000-0000-0000-0000-000000000000", "auth": True},
    {"group": "apis.roblox.com", "url": "https://apis.roblox.com/notifications/v2/stream-notifications/unread-count", "auth": True},
    {"group": "apis.roblox.com", "url": "https://apis.roblox.com/user-settings-api/v1/user-settings", "auth": True},
    {"group": "apis.roblox.com", "url": "https://apis.roblox.com/discovery-api/omni-recommendation-metadata", "auth": True},
    # apis.roblox.com/mesh-api
    {"group": "apis.roblox.com/mesh-api", "url": "https://apis.roblox.com/mesh-api/v1/health", "auth": True},
    {"group": "apis.roblox.com/mesh-api", "url": "https://apis.roblox.com/mesh-api/v1/meshes/1818", "auth": True},
    {"group": "apis.roblox.com/mesh-api", "url": "https://apis.roblox.com/mesh-api/v1/assets/1818", "auth": True},
    # economy.roblox.com
    {"group": "economy.roblox.com", "url": "https://economy.roblox.com/v1/user/currency", "auth": True},
    {"group": "economy.roblox.com", "url": "https://economy.roblox.com/v2/assets/1818/details", "auth": True},
    {"group": "economy.roblox.com", "url": "https://economy.roblox.com/v1/assets/1818/resellers?limit=10", "auth": True},
    {"group": "economy.roblox.com", "url": "https://economy.roblox.com/v2/metadata", "auth": True},
    # develop.roblox.com
    {"group": "develop.roblox.com", "url": "https://develop.roblox.com/v1/user/universes?isArchived=false&limit=10&sortOrder=Asc", "auth": True},
    {"group": "develop.roblox.com", "url": "https://develop.roblox.com/v1/user/groups/canmanage", "auth": True},
    {"group": "develop.roblox.com", "url": "https://develop.roblox.com/v1/user/studiodata?clientKey=default", "auth": True},
    {"group": "develop.roblox.com", "url": "https://develop.roblox.com/v1/assets/genres", "auth": True},
    # clientsettingscdn.roblox.com (public CDN, no credentials)
    {"group": "clientsettingscdn.roblox.com", "url": "https://clientsettingscdn.roblox.com/v2/client-settings.json", "auth": False},
    {"group": "clientsettingscdn.roblox.com", "url": "https://clientsettingscdn.roblox.com/v2/client-version.json", "auth": False},
    {"group": "clientsettingscdn.roblox.com", "url": "https://clientsettingscdn.roblox.com/v2/client-version/WindowsPlayer", "auth": False},
    {"group": "clientsettingscdn.roblox.com", "url": "https://clientsettingscdn.roblox.com/v2/settings/application/PCDesktopClient", "auth": False},
]

UUID_RE = re.compile(r"^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$", re.I)
INT_RE = re.compile(r"^\d+$")
INT_LIST_RE = re.compile(r"^\d+(,\d+)+$")
HEX_HASH_RE = re.compile(r"^[0-9a-f]{24,}$", re.I)
STATIC_EXT_RE = re.compile(
    r"\.(js|mjs|css|png|jpe?g|gif|webp|avif|svg|ico|woff2?|ttf|otf|eot|mp4|webm|mp3|ogg|map)(\?|$)",
    re.I,
)
SENSITIVE_HEADER_RE = re.compile(r"(cookie|token|auth|secret|key|session|credential|password)", re.I)
CHALLENGE_TEXT_RE = re.compile(
    r"(verify you are human|checking your browser|just a moment\.\.\.|attention required! \| cloudflare|"
    r"arkose|funcaptcha|turnstile|cf-challenge|challenge-platform|bot verification|complete the puzzle|"
    r"press & hold|hcaptcha|recaptcha)",
    re.I,
)
CHALLENGE_URL_RE = re.compile(
    r"(arkoselabs\.com|funcaptcha\.com|challenges\.cloudflare\.com|cdn-cgi/challenge|hcaptcha\.com|recaptcha/api)",
    re.I,
)


def merge_schemas(a, b):
    if a is None:
        return b
    if b is None:
        return a
    if a == b:
        return a

    if isinstance(a, str) and isinstance(b, str):
        parts = set(a.split("|")) | set(b.split("|"))
        if "integer" in parts and "number" in parts:
            parts.discard("integer")
        return "|".join(sorted(parts))

    if isinstance(a, list) and isinstance(b, list):
        if not a:
            return b
        if not b:
            return a
        return [merge_schemas(a[0], b[0])]

    if isinstance(a, dict) and isinstance(b, dict):
        out = {}
        for k in sorted(set(a.keys()) | set(b.keys())):
            if k in a and k in b:
                out[k] = merge_schemas(a[k], b[k])
            elif k in a:
                out[k] = a[k]
            else:
                out[k] = b[k]
        return out

    if b == "null" and isinstance(a, (dict, list)):
        return a
    if a == "null" and isinstance(b, (dict, list)):
        return b

    def describe(x):
        if isinstance(x, str):
            return x
        if isinstance(x, list):
            return "array"
        if isinstance(x, dict):
            return "object"
        return type(x).__name__

    return "|".join(sorted({describe(a), describe(b)}))


def infer_schema(val, depth=0):
    """Recursively infer JSON type schema. Never emits any actual data values."""
    if val is None:
        return "null"
    if isinstance(val, bool):
        return "boolean"
    if isinstance(val, int):
        return "integer"
    if isinstance(val, float):
        return "number"
    if isinstance(val, str):
        return "string"
    if depth >= 8:
        return ["<max-depth>"] if isinstance(val, list) else "<max-depth>"

    if isinstance(val, list):
        if not val:
            return []
        merged = None
        for item in val[:25]:
            merged = merge_schemas(merged, infer_schema(item, depth + 1))
        return [merged]

    if isinstance(val, dict):
        keys = sorted(str(k) for k in val.keys())
        if len(keys) > 80:
            val_schema = None
            for k in keys[:50]:
                val_schema = merge_schemas(val_schema, infer_schema(val[k], depth + 1))
            return {
                "<dynamicMapKeyCount>": "integer",
                "<sampleKeys>": keys[:10],
                "<valueSchema>": val_schema,
            }
        return {k: infer_schema(val[k], depth + 1) for k in keys}

    return type(val).__name__


def extract_request_body_keys(raw_body, content_type=""):
    """Extract only key names from a request body. Never returns values."""
    if not raw_body:
        return []
    trimmed = raw_body.strip()
    ct = (content_type or "").lower()
    if trimmed.startswith("{") or trimmed.startswith("[") or "json" in ct:
        try:
            parsed = json.loads(trimmed)
            if isinstance(parsed, dict):
                return sorted(str(k) for k in parsed.keys())
            if isinstance(parsed, list):
                keys = set()
                for item in parsed[:10]:
                    if isinstance(item, dict):
                        keys.update(str(k) for k in item.keys())
                return [f"[].{','.join(sorted(keys))}"] if keys else ["<json-array>"]
            return [f"<json-{type(parsed).__name__}>"]
        except Exception:
            return ["<unparseable-json>"]
    if "x-www-form-urlencoded" in ct:
        try:
            parsed = urllib.parse.parse_qs(trimmed, keep_blank_values=True)
            return sorted(parsed.keys())
        except Exception:
            return ["<form-urlencoded>"]
    mime = ct.split(";")[0].strip() if ct else "unknown"
    return [f"<body:{mime}>"]


def normalize_url_pattern(url_str):
    """Normalize a URL into host + parameterized path + sorted query param key names."""
    try:
        u = urllib.parse.urlsplit(url_str)
    except Exception:
        return {
            "urlPattern": url_str,
            "host": "",
            "pathPattern": url_str,
            "queryParamKeys": [],
        }

    segs = []
    for seg in u.path.split("/"):
        if not seg:
            segs.append(seg)
        elif UUID_RE.match(seg):
            segs.append(":uuid")
        elif INT_RE.match(seg):
            segs.append(":id")
        elif INT_LIST_RE.match(seg):
            segs.append(":ids")
        elif HEX_HASH_RE.match(seg):
            segs.append(":hash")
        else:
            segs.append(seg)

    path_pattern = "/".join(segs) or "/"
    qkeys = sorted({k for k, _ in urllib.parse.parse_qsl(u.query, keep_blank_values=True)})
    q_suffix = "?" + "&".join(f"{k}=*" for k in qkeys) if qkeys else ""
    scheme = u.scheme or "https"
    host = (u.hostname or "").lower()
    url_pattern = f"{scheme}://{host}{path_pattern}{q_suffix}"
    return {
        "urlPattern": url_pattern,
        "host": host,
        "pathPattern": path_pattern,
        "queryParamKeys": qkeys,
    }


def is_roblox_api_candidate(url_str, content_type=""):
    """Keep all *.roblox.com non-static requests and any JSON responses on roblox/rbxcdn."""
    try:
        u = urllib.parse.urlsplit(url_str)
    except Exception:
        return False
    host = (u.hostname or "").lower()
    if not (host == "roblox.com" or host.endswith(".roblox.com") or host.endswith(".rbxcdn.com")):
        return False
    if "json" in (content_type or "").lower():
        return True
    if host.endswith(".rbxcdn.com"):
        return False
    if STATIC_EXT_RE.search(u.path):
        return False
    return True


def get_header(headers_list, name):
    target = name.lower()
    for h in headers_list or []:
        if (h.get("name") or "").lower() == target:
            val = h.get("value")
            if isinstance(val, dict):
                return val.get("value", "")
            return str(val or "")
    return ""


async def wait_for_network_idle(bidi, min_wait=2.0, idle_window=1.5, max_wait=8.0):
    """Collect events until network is quiet for idle_window seconds."""
    collected = []
    start = time.monotonic()
    last_activity = start
    while True:
        await asyncio.sleep(0.3)
        now = time.monotonic()
        evts = bidi.drain_events()
        if evts:
            collected.extend(evts)
            for e in evts:
                if e.get("method") in ("network.beforeRequestSent", "network.responseCompleted"):
                    last_activity = now
        elapsed = now - start
        if elapsed >= max_wait:
            break
        if elapsed >= min_wait and (now - last_activity) >= idle_window:
            break
    # One final drain
    collected.extend(bidi.drain_events())
    return collected


async def inspect_page_state(bidi, ctx):
    """Read-only DOM inspection: title, normalized URL, challenge check, storage KEY NAMES only."""
    expr = """(() => {
        const title = document.title || "";
        const href = location.href || "";
        const bodyText = (document.body ? document.body.innerText : "").slice(0, 2000);
        const iframeSrcs = Array.from(document.querySelectorAll("iframe"))
            .map(f => f.getAttribute("src") || "")
            .filter(Boolean)
            .slice(0, 20);
        let localKeys = [];
        let sessionKeys = [];
        let cookieNames = [];
        try { localKeys = Object.keys(localStorage).sort(); } catch {}
        try { sessionKeys = Object.keys(sessionStorage).sort(); } catch {}
        try {
            // ONLY extract cookie names (before '='); NEVER read or return cookie values.
            const raw = document.cookie || "";
            cookieNames = Array.from(new Set(
                raw.split(";").map(p => p.split("=")[0].trim()).filter(Boolean)
            )).sort();
        } catch {}
        const hasLoginForm = !!document.querySelector('input[name="username"], #login-username, #login-button');
        const hasAuthedNav = !!document.querySelector('#nav-robux-amount, #nav-robux-icon, .rbx-header .age-bracket-label, #navigation');
        return JSON.stringify({
            title,
            href,
            bodySampleLen: bodyText.length,
            bodySampleForChallengeCheck: bodyText,
            iframeSrcs,
            localStorageKeys: localKeys,
            sessionStorageKeys: sessionKeys,
            cookieNames,
            hasLoginForm,
            hasAuthedNav,
        });
    })()"""
    res = await bidi.eval(ctx, expr, await_promise=False)
    val = res.get("result", {}).get("value")
    if not val:
        return {}
    return json.loads(val)


def detect_challenge(page_state, events):
    """Return a challenge reason string if a CAPTCHA/Turnstile/anti-bot page is detected."""
    title = page_state.get("title") or ""
    body = page_state.get("bodySampleForChallengeCheck") or ""
    href = page_state.get("href") or ""
    iframes = page_state.get("iframeSrcs") or []

    if CHALLENGE_URL_RE.search(href):
        return f"challenge_url:{normalize_url_pattern(href)['host']}"
    for src in iframes:
        if CHALLENGE_URL_RE.search(src):
            return f"challenge_iframe:{normalize_url_pattern(src)['host']}"
    m = CHALLENGE_TEXT_RE.search(title) or CHALLENGE_TEXT_RE.search(body)
    if m:
        return f"challenge_text:{m.group(0).lower()[:40]}"

    # Check if any main document response returned 403/429 with challenge headers
    for e in events:
        if e.get("method") != "network.responseCompleted":
            continue
        p = e.get("params") or {}
        req = p.get("request") or {}
        resp = p.get("response") or {}
        if req.get("url") == href and resp.get("status") in (403, 429):
            cf_mit = get_header(resp.get("headers"), "cf-mitigated")
            if cf_mit:
                return f"cf_mitigated:{cf_mit}"
    return None


async def process_network_events(bidi, collector_id, events):
    """Extract normalized endpoints, request body keys, and recursive JSON response schemas."""
    # Map request id -> request info from beforeRequestSent
    req_meta = {}
    for e in events:
        if e.get("method") == "network.beforeRequestSent":
            p = e.get("params") or {}
            req = p.get("request") or {}
            rid = req.get("request")
            if rid:
                req_meta[rid] = req

    endpoints_by_key = {}
    total_events = 0
    captured_requests = 0

    for e in events:
        if e.get("method") != "network.responseCompleted":
            continue
        total_events += 1
        p = e.get("params") or {}
        req = p.get("request") or {}
        resp = p.get("response") or {}
        rid = req.get("request")
        url = req.get("url") or ""
        method = (req.get("method") or "GET").upper()
        status = resp.get("status")
        resp_ct = get_header(resp.get("headers"), "content-type")

        if not is_roblox_api_candidate(url, resp_ct):
            continue

        captured_requests += 1
        norm = normalize_url_pattern(url)

        # Request body keys (if any) via BiDi network.getData
        req_body_keys = []
        if method not in ("GET", "HEAD", "OPTIONS") and rid:
            req_ct = get_header(req.get("headers") or req_meta.get(rid, {}).get("headers"), "content-type")
            try:
                rdata = await bidi.call(
                    "network.getData",
                    {"dataType": "request", "request": rid, "collector": collector_id},
                    timeout=5,
                )
                raw_req = (rdata.get("bytes") or {}).get("value") or ""
                if raw_req:
                    req_body_keys = extract_request_body_keys(raw_req, req_ct)
            except Exception:
                pass

        # Response JSON recursive schema via BiDi network.getData
        resp_schema = None
        if rid and ("json" in resp_ct.lower() or "javascript" not in resp_ct.lower() and "html" not in resp_ct.lower() and "text/plain" in resp_ct.lower()):
            try:
                bdata = await bidi.call(
                    "network.getData",
                    {"dataType": "response", "request": rid, "collector": collector_id},
                    timeout=5,
                )
                raw_resp = (bdata.get("bytes") or {}).get("value") or ""
                if raw_resp and raw_resp.lstrip()[:1] in ("{", "["):
                    parsed = json.loads(raw_resp)
                    resp_schema = infer_schema(parsed)
            except Exception:
                pass

        key = (method, norm["urlPattern"])
        existing = endpoints_by_key.get(key)
        if existing is None:
            endpoints_by_key[key] = {
                "urlPattern": norm["urlPattern"],
                "host": norm["host"],
                "pathPattern": norm["pathPattern"],
                "queryParamKeys": norm["queryParamKeys"],
                "method": method,
                "statuses": sorted({status}) if status is not None else [],
                "contentTypes": sorted({resp_ct.split(";")[0].strip().lower()}) if resp_ct else [],
                "requestBodyKeys": sorted(set(req_body_keys)),
                "responseSchema": resp_schema,
                "hitCount": 1,
            }
        else:
            existing["hitCount"] += 1
            if status is not None and status not in existing["statuses"]:
                existing["statuses"] = sorted(set(existing["statuses"]) | {status})
            if resp_ct:
                mime = resp_ct.split(";")[0].strip().lower()
                if mime not in existing["contentTypes"]:
                    existing["contentTypes"] = sorted(set(existing["contentTypes"]) | {mime})
            if req_body_keys:
                existing["requestBodyKeys"] = sorted(set(existing["requestBodyKeys"]) | set(req_body_keys))
            if resp_schema is not None:
                existing["responseSchema"] = merge_schemas(existing["responseSchema"], resp_schema)

    endpoints = sorted(endpoints_by_key.values(), key=lambda x: (x["host"], x["pathPattern"], x["method"]))
    return endpoints, total_events, captured_requests


async def run_api_probe_in_browser(bidi, ctx, url, with_credentials=True):
    """Execute a strictly read-only GET probe inside Firefox so session cookies apply."""
    cred = "include" if with_credentials else "omit"
    expr = f"""(async () => {{
        try {{
            const resp = await fetch({json.dumps(url)}, {{
                method: "GET",
                credentials: {json.dumps(cred)},
                cache: "no-store"
            }});
            const ct = resp.headers.get("content-type") || "";
            const text = await resp.text();
            return JSON.stringify({{
                ok: true,
                status: resp.status,
                contentType: ct,
                body: text.slice(0, 500000)
            }});
        }} catch (e) {{
            return JSON.stringify({{
                ok: false,
                error: String(e)
            }});
        }}
    }})()"""
    res = await bidi.eval(ctx, expr, await_promise=True)
    val = res.get("result", {}).get("value")
    if not val:
        return {"ok": False, "error": "empty_eval_result"}
    return json.loads(val)


def run_public_get_probe(url, timeout=10):
    """Strictly read-only public GET probe (no cookies/auth) for CDN hosts."""
    req = urllib.request.Request(url, method="GET", headers={"User-Agent": "Mozilla/5.0"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            ct = r.headers.get("Content-Type", "")
            body = r.read(500000).decode("utf-8", errors="replace")
            return {"ok": True, "status": r.status, "contentType": ct, "body": body}
    except urllib.error.HTTPError as e:
        ct = e.headers.get("Content-Type", "") if e.headers else ""
        try:
            body = e.read(500000).decode("utf-8", errors="replace")
        except Exception:
            body = ""
        return {"ok": True, "status": e.code, "contentType": ct, "body": body}
    except Exception as e:
        return {"ok": False, "error": str(e)}


def generate_markdown(report):
    lines = [
        "# Authenticated Roblox Routes & API Contracts",
        "",
        f"- **Captured at**: `{report['capturedAt']}`",
        f"- **Capture mode**: Read-only Firefox WebDriver BiDi (`<= 2 req/s`, sequential, single tab)",
        f"- **Routes scanned**: `{report['summary']['routeCount']}`",
        f"- **API host probe groups**: `{report['summary']['apiProbeGroupCount']}`",
        f"- **Unique endpoints observed**: `{report['summary']['uniqueEndpointCount']}`",
        f"- **Blocked by challenge**: `{report['summary']['blockedByChallengeCount']}`",
        "- **Security**: Zero cookie values, auth tokens, session IDs, or storage values recorded (key names & recursive JSON schemas only).",
        "",
        "## Route Summary",
        "",
        "| Route | Status | HTTP | Final Path Pattern | Authed Shell | Endpoints | Notes |",
        "| --- | --- | --- | --- | --- | ---: | --- |",
    ]

    for route, info in report["routes"].items():
        status = info.get("status", "unknown")
        http_st = str(info.get("docStatus") or "-")
        final_pat = info.get("finalUrlPattern", "")
        authed = "yes" if info.get("hasAuthedNav") else ("login-form" if info.get("hasLoginForm") else "unknown")
        ep_count = len(info.get("endpoints", []))
        notes = info.get("note") or ""
        if status == "blocked_by_challenge":
            notes = f"BLOCKED: {info.get('challengeReason', 'challenge')}"
        lines.append(f"| `{route}` | `{status}` | `{http_st}` | `{final_pat}` | {authed} | {ep_count} | {notes} |")

    lines.extend([
        "",
        "## API Host Read-Only GET Probes",
        "",
        "| Host Group | Endpoint Pattern | Status | Content-Type | JSON Schema Top Keys |",
        "| --- | --- | --- | --- | --- |",
    ])
    for group, eps in report["apiHostProbes"].items():
        for ep in eps:
            st = ",".join(str(s) for s in ep.get("statuses", [])) or ep.get("error", "err")
            ct = ",".join(ep.get("contentTypes", []))
            schema = ep.get("responseSchema")
            if isinstance(schema, dict):
                top = ", ".join(list(schema.keys())[:8])
                if len(schema) > 8:
                    top += f" (+{len(schema) - 8})"
            elif isinstance(schema, list):
                top = "[array]"
            elif schema is not None:
                top = str(schema)
            else:
                top = "-"
            lines.append(f"| `{group}` | `{ep['urlPattern']}` | `{st}` | `{ct}` | `{top}` |")

    lines.extend([
        "",
        "## Per-Route Observed Endpoints",
        "",
    ])
    for route, info in report["routes"].items():
        lines.append(f"### `{route}` (`{info.get('status')}`)")
        lines.append("")
        if info.get("status") == "blocked_by_challenge":
            lines.append(f"> Stopped immediately: `{info.get('challengeReason')}`.")
            lines.append("")
            continue
        if info.get("note"):
            lines.append(f"- **Note**: {info['note']}")
        if info.get("finalUrlPattern"):
            lines.append(f"- **Final URL pattern**: `{info['finalUrlPattern']}`")
        if info.get("storageKeys"):
            sk = info["storageKeys"]
            lines.append(
                f"- **Storage/Cookie key counts** (names only, no values): "
                f"cookies={len(sk.get('cookieNames', []))}, "
                f"localStorage={len(sk.get('localStorageKeys', []))}, "
                f"sessionStorage={len(sk.get('sessionStorageKeys', []))}"
            )
        eps = info.get("endpoints", [])
        if not eps:
            lines.append("- No Roblox API endpoints captured on this route.")
            lines.append("")
            continue
        lines.append("")
        lines.append("| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |")
        lines.append("| --- | --- | --- | --- | --- |")
        for ep in eps:
            st = ",".join(str(s) for s in ep.get("statuses", []))
            rk = ", ".join(ep.get("requestBodyKeys", [])) or "-"
            sc = ep.get("responseSchema")
            if isinstance(sc, dict):
                sc_str = ", ".join(list(sc.keys())[:6])
                if len(sc) > 6:
                    sc_str += f" (+{len(sc) - 6})"
            elif isinstance(sc, list):
                sc_str = "[array]"
            elif sc is not None:
                sc_str = str(sc)
            else:
                sc_str = "-"
            lines.append(f"| `{ep['method']}` | `{st}` | `{ep['urlPattern']}` | `{rk}` | `{sc_str}` |")
        lines.append("")

    return "\n".join(lines) + "\n"


async def capture_all(args):
    base_url = args.base_url.rstrip("/")
    routes = [r.strip() for r in args.routes.split(",") if r.strip()] if args.routes else DEFAULT_ROUTES
    min_delay = max(0.6, args.rate_limit_ms / 1000.0)

    report = {
        "capturedAt": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "baseUrl": base_url,
        "mode": "authenticated-readonly-firefox-bidi",
        "rateLimitMs": int(min_delay * 1000),
        "routes": {},
        "apiHostProbes": {},
        "allEndpoints": [],
        "summary": {},
    }

    global_endpoints = {}

    def record_global(ep, source):
        key = (ep["method"], ep["urlPattern"])
        g = global_endpoints.get(key)
        if g is None:
            global_endpoints[key] = {
                "urlPattern": ep["urlPattern"],
                "host": ep["host"],
                "pathPattern": ep["pathPattern"],
                "queryParamKeys": ep["queryParamKeys"],
                "method": ep["method"],
                "statuses": list(ep.get("statuses", [])),
                "contentTypes": list(ep.get("contentTypes", [])),
                "requestBodyKeys": list(ep.get("requestBodyKeys", [])),
                "responseSchema": ep.get("responseSchema"),
                "sources": [source],
            }
        else:
            g["statuses"] = sorted(set(g["statuses"]) | set(ep.get("statuses", [])))
            g["contentTypes"] = sorted(set(g["contentTypes"]) | set(ep.get("contentTypes", [])))
            g["requestBodyKeys"] = sorted(set(g["requestBodyKeys"]) | set(ep.get("requestBodyKeys", [])))
            if ep.get("responseSchema") is not None:
                g["responseSchema"] = merge_schemas(g["responseSchema"], ep["responseSchema"])
            if source not in g["sources"]:
                g["sources"].append(source)

    if args.merge_from and os.path.exists(args.merge_from):
        with open(args.merge_from, "r", encoding="utf-8") as mf:
            prev = json.load(mf)
        for pr, pinfo in prev.get("routes", {}).items():
            # Backfill docStatus if absent
            if "docStatus" not in pinfo:
                final_path = normalize_url_pattern(pinfo.get("finalUrlPattern", ""))["pathPattern"]
                for ep in pinfo.get("endpoints", []):
                    if ep["method"] == "GET" and (ep["pathPattern"] == final_path or "text/html" in ep.get("contentTypes", [])):
                        if ep.get("statuses"):
                            pinfo["docStatus"] = ep["statuses"][-1]
                            break
            report["routes"][pr] = pinfo
            for ep in pinfo.get("endpoints", []):
                record_global(ep, pr)
        for grp, eps in prev.get("apiHostProbes", {}).items():
            report["apiHostProbes"][grp] = eps
            for ep in eps:
                record_global(ep, f"probe:{grp}")

    async with BiDi(args.bidi) as bidi:
        tree = await bidi.call("browsingContext.getTree", {})
        ctxs = tree.get("contexts") or []
        if not ctxs:
            raise RuntimeError("No browsing contexts available in Firefox BiDi session")
        ctx = ctxs[0]["context"]

        await bidi.call(
            "session.subscribe",
            {"events": ["network.beforeRequestSent", "network.responseCompleted", "network.fetchError", "log.entryAdded"]},
        )

        last_req_ts = 0.0

        for idx, route in enumerate(routes, 1):
            # Enforce <= 2 req/s
            wait_s = min_delay - (time.monotonic() - last_req_ts)
            if wait_s > 0:
                await asyncio.sleep(wait_s)
            last_req_ts = time.monotonic()

            url = f"{base_url}{route}" if route.startswith("/") else route
            bidi.drain_events()

            col = await bidi.call(
                "network.addDataCollector",
                {"dataTypes": ["response", "request"], "maxEncodedDataSize": 2_000_000},
            )
            col_id = col["collector"]

            route_entry = {
                "status": "ok",
                "finalUrlPattern": "",
                "hasAuthedNav": False,
                "hasLoginForm": False,
                "storageKeys": {},
                "endpoints": [],
                "note": "",
            }

            try:
                try:
                    await bidi.call(
                        "browsingContext.navigate",
                        {"context": ctx, "url": url, "wait": "complete"},
                        timeout=args.nav_timeout,
                    )
                except Exception as nav_err:
                    route_entry["note"] = f"nav_timeout_or_error: {type(nav_err).__name__}"

                events = await wait_for_network_idle(
                    bidi,
                    min_wait=args.min_settle,
                    idle_window=args.idle_window,
                    max_wait=args.max_settle,
                )

                page_state = {}
                try:
                    page_state = await inspect_page_state(bidi, ctx)
                except Exception as eval_err:
                    route_entry["note"] = (route_entry["note"] + "; " if route_entry["note"] else "") + f"eval_error:{type(eval_err).__name__}"

                final_href = page_state.get("href") or url
                norm_final = normalize_url_pattern(final_href)
                route_entry["finalUrlPattern"] = norm_final["urlPattern"]
                route_entry["hasAuthedNav"] = bool(page_state.get("hasAuthedNav"))
                route_entry["hasLoginForm"] = bool(page_state.get("hasLoginForm"))
                route_entry["storageKeys"] = {
                    "cookieNames": page_state.get("cookieNames", []),
                    "localStorageKeys": page_state.get("localStorageKeys", []),
                    "sessionStorageKeys": page_state.get("sessionStorageKeys", []),
                }

                # Check for CAPTCHA / Turnstile / anti-bot challenge immediately
                challenge = detect_challenge(page_state, events)
                if challenge:
                    route_entry["status"] = "blocked_by_challenge"
                    route_entry["challengeReason"] = challenge
                    route_entry["note"] = f"Stopped immediately due to challenge ({challenge})"
                    print(f"[{idx}/{len(routes)}] {route} -> BLOCKED_BY_CHALLENGE ({challenge})", flush=True)
                else:
                    endpoints, total_evts, cap_reqs = await process_network_events(bidi, col_id, events)
                    route_entry["endpoints"] = endpoints
                    for ep in endpoints:
                        if ep["method"] == "GET" and ep["host"] == norm_final["host"] and ep["pathPattern"] == norm_final["pathPattern"]:
                            if ep.get("statuses"):
                                route_entry["docStatus"] = ep["statuses"][-1]
                                break
                    route_entry["networkStats"] = {
                        "totalResponses": total_evts,
                        "capturedRobloxResponses": cap_reqs,
                    }
                    if "/login" in norm_final["pathPattern"].lower():
                        route_entry["status"] = "redirected_to_login"
                        route_entry["note"] = "Redirected to login page"
                    elif norm_final["host"] and norm_final["host"] != "www.roblox.com":
                        route_entry["note"] = f"Redirected to {norm_final['host']}"

                    for ep in endpoints:
                        record_global(ep, route)

                    print(
                        f"[{idx}/{len(routes)}] {route} -> {route_entry['status']} "
                        f"({len(endpoints)} unique endpoints, final={norm_final['host']}{norm_final['pathPattern']})",
                        flush=True,
                    )
            finally:
                try:
                    await bidi.call("network.removeDataCollector", {"collector": col_id})
                except Exception:
                    pass

            report["routes"][route] = route_entry

        # Navigate back to www.roblox.com/home before running authenticated GET probes
        # so fetch() origin matches www.roblox.com for CORS.
        if not args.skip_api_probes:
            await asyncio.sleep(min_delay)
            try:
                await bidi.call(
                    "browsingContext.navigate",
                    {"context": ctx, "url": f"{base_url}/home", "wait": "complete"},
                    timeout=args.nav_timeout,
                )
            except Exception:
                pass

            print(f"Running {len(API_HOST_PROBES)} read-only GET API host probes (<= 2 req/s)...", flush=True)
            for pidx, probe in enumerate(API_HOST_PROBES, 1):
                wait_s = min_delay - (time.monotonic() - last_req_ts)
                if wait_s > 0:
                    await asyncio.sleep(wait_s)
                last_req_ts = time.monotonic()

                group = probe["group"]
                purl = probe["url"]
                norm = normalize_url_pattern(purl)

                if probe["auth"]:
                    res = await run_api_probe_in_browser(bidi, ctx, purl, with_credentials=True)
                    if not res.get("ok"):
                        # Fallback to public GET if CORS blocked in browser
                        res = run_public_get_probe(purl)
                else:
                    res = run_public_get_probe(purl)

                ep = {
                    "urlPattern": norm["urlPattern"],
                    "host": norm["host"],
                    "pathPattern": norm["pathPattern"],
                    "queryParamKeys": norm["queryParamKeys"],
                    "method": "GET",
                    "statuses": [res["status"]] if res.get("ok") and "status" in res else [],
                    "contentTypes": [res["contentType"].split(";")[0].strip().lower()] if res.get("contentType") else [],
                    "requestBodyKeys": [],
                    "responseSchema": None,
                }
                if not res.get("ok"):
                    ep["error"] = res.get("error", "probe_failed")[:120]
                else:
                    body = (res.get("body") or "").strip()
                    if body[:1] in ("{", "["):
                        try:
                            ep["responseSchema"] = infer_schema(json.loads(body))
                        except Exception:
                            ep["responseSchema"] = "<unparseable-json>"

                report["apiHostProbes"].setdefault(group, []).append(ep)
                record_global(ep, f"probe:{group}")
                print(
                    f"[probe {pidx}/{len(API_HOST_PROBES)}] GET {norm['host']}{norm['pathPattern']} -> {ep['statuses'] or ep.get('error')}",
                    flush=True,
                )

    report["allEndpoints"] = sorted(
        global_endpoints.values(),
        key=lambda x: (x["host"], x["pathPattern"], x["method"]),
    )
    blocked = [r for r, info in report["routes"].items() if info.get("status") == "blocked_by_challenge"]
    report["summary"] = {
        "routeCount": len(report["routes"]),
        "apiProbeGroupCount": len(report["apiHostProbes"]),
        "uniqueEndpointCount": len(report["allEndpoints"]),
        "blockedByChallengeCount": len(blocked),
        "blockedRoutes": blocked,
    }

    os.makedirs(os.path.dirname(os.path.abspath(args.out_json)), exist_ok=True)
    with open(args.out_json, "w", encoding="utf-8") as f:
        json.dump(report, f, indent=2, sort_keys=False)
        f.write("\n")

    os.makedirs(os.path.dirname(os.path.abspath(args.out_md)), exist_ok=True)
    with open(args.out_md, "w", encoding="utf-8") as f:
        f.write(generate_markdown(report))

    print(
        f"DONE: routes={report['summary']['routeCount']} "
        f"unique_endpoints={report['summary']['uniqueEndpointCount']} "
        f"blocked={report['summary']['blockedByChallengeCount']}",
        flush=True,
    )


def main():
    p = argparse.ArgumentParser(description="Authenticated read-only Roblox capture via Firefox WebDriver BiDi")
    p.add_argument("--bidi", default="ws://127.0.0.1:9224/session")
    p.add_argument("--base-url", default="https://www.roblox.com")
    p.add_argument("--out-json", default="docs/roblox-parity/api-contracts-authed.json")
    p.add_argument("--out-md", default="docs/roblox-parity/AUTHED-ROUTES.md")
    p.add_argument("--routes", default=None, help="Comma-separated route list override")
    p.add_argument("--rate-limit-ms", type=int, default=750, help="Min ms between navigations/probes (>= 600)")
    p.add_argument("--min-settle", type=float, default=2.0)
    p.add_argument("--idle-window", type=float, default=1.5)
    p.add_argument("--max-settle", type=float, default=7.5)
    p.add_argument("--nav-timeout", type=float, default=35.0)
    p.add_argument("--skip-api-probes", action="store_true")
    p.add_argument("--merge-from", default=None, help="Existing JSON report to merge into")
    args = p.parse_args()
    asyncio.run(capture_all(args))


if __name__ == "__main__":
    main()
