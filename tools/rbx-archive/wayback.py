#!/usr/bin/env python3
"""Wayback Machine era metadata extractor for the holyWisp Roblox archive.

Queries the Internet Archive CDX API for classic and modern Roblox place URL
shapes, selects the earliest capture per year plus the latest capture per URL
shape (statuscode == 200 only), fetches each archived HTML snapshot, extracts
era-accurate game metadata without inventing absent fields, and writes:

  - tools/rbx-archive/metadata.jsonl  (one row per game per epoch)
  - docs/rbx-archive-wayback.md       (per-field era parity & coverage report)

Python 3.13+, standard library only. Resumable and rate-limit polite.
"""

from __future__ import annotations

import argparse
import gzip
import hashlib
import html as html_mod
import json
import os
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from collections import defaultdict
from html.parser import HTMLParser
from pathlib import Path
from typing import Any

USER_AGENT = "holyWisp-rbx-archive/1.0 (+https://github.com/holywisp)"

ALL_FIELDS: list[str] = [
    "title",
    "description",
    "creator_name",
    "creator_user_id",
    "visits",
    "playing",
    "likes",
    "dislikes",
    "favorited_count",
    "created_date",
    "updated_date",
    "max_players",
    "price",
    "genre",
    "thumbnail_url",
    "screenshot_urls",
    "gamepasses",
    "badges",
    "is_published",
    "copying_allowed",
    "comments_count",
    "last_update_note",
]

ERA_BUCKETS: list[tuple[str, int, int]] = [
    ("2007-2010", 2007, 2010),
    ("2011-2014", 2011, 2014),
    ("2015-2018", 2015, 2018),
    ("2019-2022", 2019, 2022),
    ("2023-2026", 2023, 2026),
]

DEFAULT_CACHE_DIR = Path("/tmp/holywisp-wayback-cache")


def era_bucket_for_year(year: int) -> str:
    for label, lo, hi in ERA_BUCKETS:
        if lo <= year <= hi:
            return label
    if year < 2007:
        return "pre-2007"
    return "2027+"


def slugify_roblox(title: str) -> str:
    """Produce a Roblox-style URL slug (e.g. 'Work at a Pizza Place' -> 'Work-at-a-Pizza-Place')."""
    s = re.sub(r"[^A-Za-z0-9]+", "-", title).strip("-")
    return s or "unnamed"


def clean_text(raw: str) -> str:
    s = html_mod.unescape(raw)
    s = re.sub(r"<[^>]+>", " ", s)
    s = re.sub(r"\s+", " ", s).strip()
    return s


def parse_int_token(raw: str | None) -> int | None:
    if not raw:
        return None
    s = html_mod.unescape(raw).strip().replace(",", "").replace(" ", "")
    if not s:
        return None
    m = re.match(r"^(\d+(?:\.\d+)?)([KMB])?\+?$", s, re.I)
    if not m:
        m2 = re.search(r"(\d[\d,]*)", raw)
        if m2:
            try:
                return int(m2.group(1).replace(",", ""))
            except ValueError:
                return None
        return None
    num = float(m.group(1))
    suffix = (m.group(2) or "").upper()
    mult = {"": 1, "K": 1_000, "M": 1_000_000, "B": 1_000_000_000}[suffix]
    return int(round(num * mult))


def decompress_if_gzip(raw: bytes) -> bytes:
    if len(raw) >= 2 and raw[0] == 0x1F and raw[1] == 0x8B:
        try:
            return gzip.decompress(raw)
        except Exception:
            return raw
    return raw


class _MetaTagParser(HTMLParser):
    """Lightweight HTMLParser to extract <meta>, <title>, and key data-* divs cleanly,
    handling unquoted HTML attributes and omitted closing tags."""

    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.title: str | None = None
        self._in_title = False
        self._title_parts: list[str] = []
        self.metas: list[dict[str, str]] = []
        self.meta_data_div: dict[str, str] = {}
        self.voting_attrs: dict[str, str] = {}
        self.carousel_imgs: list[str] = []
        self.badge_names: list[str] = []
        self.gamepasses: list[dict[str, Any]] = []

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        t = tag.lower()
        ad = {k.lower(): (v or "") for k, v in attrs}
        if t == "title":
            self._in_title = True
            self._title_parts = []
        elif t == "meta":
            self.metas.append(ad)
        elif t == "div":
            el_id = ad.get("id", "")
            if el_id == "game-detail-meta-data":
                self.meta_data_div = ad
            elif el_id == "voting-section" or "data-total-up-votes" in ad:
                self.voting_attrs.update(ad)
        elif t == "img":
            cls = ad.get("class", "")
            src = ad.get("src", "") or ad.get("data-src", "")
            if src and "carousel-thumb" in cls.split():
                if src not in self.carousel_imgs:
                    self.carousel_imgs.append(src)

    def handle_endtag(self, tag: str) -> None:
        if tag.lower() == "title" and self._in_title:
            self._in_title = False
            txt = "".join(self._title_parts).strip()
            if txt and self.title is None:
                self.title = re.sub(r"\s+", " ", txt)

    def handle_data(self, data: str) -> None:
        if self._in_title:
            self._title_parts.append(data)


def _extract_attr(tag_html: str, attr_name: str) -> str | None:
    m = re.search(
        rf'\b{re.escape(attr_name)}\s*=\s*(?:"([^"]*)"|\'([^\']*)\'|([^\s>]+))',
        tag_html,
        re.I,
    )
    if not m:
        return None
    val = m.group(1) if m.group(1) is not None else (
        m.group(2) if m.group(2) is not None else m.group(3)
    )
    return html_mod.unescape(val).strip()


def _extract_update_note(description: str | None) -> str | None:
    if not description:
        return None
    m = re.search(
        r"(?:^|\n)\s*(?:last\s+update|latest\s+update|update\s+log|changelog|new\s+update|recent\s+updates?)\s*[:\-–]\s*(.+?)(?:\n\s*\n|\Z)",
        description,
        re.I | re.S,
    )
    if m:
        note = re.sub(r"\s+", " ", m.group(1)).strip()
        if note:
            return note[:500]
    return None


def extract_metadata_from_html(raw_bytes: bytes, capture_year: int) -> dict[str, Any]:
    """Extract all visible Roblox place metadata from an archived HTML page.

    Returns a dict with:
      - fields: dict of only the extracted non-absent fields
      - absent_fields: sorted list of ALL_FIELDS keys not present in this capture
      - is_error_page: bool (True if Wayback returned an error/login/404 page)
    """
    data = decompress_if_gzip(raw_bytes)
    text = data.decode("utf-8", errors="replace")

    parser = _MetaTagParser()
    try:
        parser.feed(text)
    except Exception:
        pass

    meta_prop: dict[str, str] = {}
    meta_name: dict[str, str] = {}
    for m in parser.metas:
        if "property" in m and "content" in m:
            meta_prop[m["property"].lower()] = m["content"].strip()
        if "name" in m and "content" in m:
            meta_name[m["name"].lower()] = m["content"].strip()

    fields: dict[str, Any] = {}

    # Detect non-place / error / login pages
    page_title = parser.title or ""
    low_title = page_title.lower()
    if any(
        bad in low_title
        for bad in (
            "page cannot be found",
            "404",
            "error - roblox",
            "log in to roblox",
            "login - roblox",
            "access denied",
        )
    ):
        return {
            "fields": {},
            "absent_fields": list(ALL_FIELDS),
            "is_error_page": True,
        }

    # --- 1. TITLE ---
    title: str | None = None
    if parser.meta_data_div.get("data-place-name"):
        title = parser.meta_data_div["data-place-name"].strip()
    if not title and meta_prop.get("og:title"):
        t = meta_prop["og:title"].strip()
        if t.lower() not in ("roblox", "roblox.com"):
            title = t
    if not title:
        # 2015-2026 <h1/h2 class="game-name">
        m = re.search(
            r'<h[12][^>]*class=(?:"[^"]*game-name[^"]*"|game-name)[^>]*>(.*?)</h[12]>',
            text,
            re.I | re.S,
        )
        if m:
            title = clean_text(m.group(1))
    if not title:
        # 2007-2014 <div id="Item"...><h2>Title</h2> or <h1 class="notranslate">
        m = re.search(r'id=(?:"Item"|Item)[^>]*>\s*<h[12][^>]*>(.*?)</h[12]>', text, re.I | re.S)
        if m:
            title = clean_text(m.group(1))
    if not title and page_title:
        # e.g. "Crossroads by ROBLOX - ROBLOX Places"
        # e.g. "Crossroads, a Free Game by ROBLOX - ROBLOX (updated 12/8/2009 3:18:39 PM)"
        # e.g. "Classic: Crossroads - ROBLOX"
        t = page_title
        t = re.sub(r"\s*\(updated\s+[^)]+\)\s*$", "", t, flags=re.I)
        t = re.sub(r"\s*-\s*ROBLOX(?:\s+Places)?\s*$", "", t, flags=re.I)
        t = re.sub(r",?\s+a\s+Free\s+Game\s+by\s+.+$", "", t, flags=re.I)
        t = re.sub(r"\s+by\s+[^-]+$", "", t, flags=re.I)
        t = t.strip()
        if t and t.lower() != "roblox":
            title = t
    if title:
        fields["title"] = title

    # --- 2. DESCRIPTION ---
    desc: str | None = None
    # 2015-2026 game-description
    m = re.search(
        r'<(?:pre|p|div)[^>]*class=(?:"[^"]*game-description[^"]*"|game-description)[^>]*>(.*?)</(?:pre|p|div)>',
        text,
        re.I | re.S,
    )
    if m:
        d = clean_text(m.group(1))
        if d:
            desc = d
    if not desc:
        # 2008-2014 DescriptionPanel / <div class="Description">
        m = re.search(
            r'id=(?:"ctl00_cphRoblox_DescriptionPanel"|ctl00_cphRoblox_DescriptionPanel)[^>]*>.*?class=(?:"Description"|Description)[^>]*>(.*?)</div>',
            text,
            re.I | re.S,
        )
        if m:
            d = clean_text(m.group(1))
            if d:
                desc = d
    if not desc:
        # 2011-2014 <pre class="Description body ...">
        m = re.search(
            r'<pre[^>]*class=(?:"[^"]*Description[^"]*"|Description)[^>]*>(.*?)</pre>',
            text,
            re.I | re.S,
        )
        if m:
            d = clean_text(m.group(1))
            if d:
                desc = d
    if not desc and meta_prop.get("og:description"):
        d = meta_prop["og:description"].strip()
        # Strip Roblox boilerplate prefix added in 2019+
        d = re.sub(
            r"^Check out .+?\. It[’']s one of the millions of unique, user-generated 3D experiences created on Roblox\.\s*",
            "",
            d,
        ).strip()
        if d and "growing community of over" not in d.lower():
            desc = d
    if desc:
        fields["description"] = desc

    # --- 3. CREATOR NAME + USER ID ---
    creator_name: str | None = None
    creator_uid: int | None = None
    # 2007-2014 CreatorHyperLink
    m = re.search(
        r'<a[^>]*id=(?:"ctl00_cphRoblox_CreatorHyperLink"|ctl00_cphRoblox_CreatorHyperLink)[^>]*>(.*?)</a>',
        text,
        re.I | re.S,
    )
    if m:
        creator_name = clean_text(m.group(1))
        href = _extract_attr(m.group(0), "href") or ""
        mu = re.search(r"ID=(\d+)", href, re.I)
        if mu:
            creator_uid = int(mu.group(1))
    if not creator_name:
        # 2015-2026 .game-creator
        m = re.search(
            r'class=(?:"[^"]*game-creator[^"]*"|game-creator)[^>]*>.*?<a\s+([^>]+)>(.*?)</a>',
            text,
            re.I | re.S,
        )
        if m:
            creator_name = clean_text(m.group(2))
            href = _extract_attr(m.group(1), "href") or ""
            mu = re.search(r"/(?:users|groups)/(\d+)", href, re.I)
            if mu:
                creator_uid = int(mu.group(1))
    if not creator_name:
        # Fallback: "Creator: <a href='/User.aspx?ID=1'>ROBLOX</a>"
        m = re.search(
            r'Creator:\s*<a\s+([^>]+)>(.*?)</a>',
            text,
            re.I | re.S,
        )
        if m:
            creator_name = clean_text(m.group(2))
            href = _extract_attr(m.group(1), "href") or ""
            mu = re.search(r"(?:ID=|/users/)(\d+)", href, re.I)
            if mu:
                creator_uid = int(mu.group(1))
    if creator_name:
        fields["creator_name"] = creator_name
    if creator_uid is not None:
        fields["creator_user_id"] = creator_uid

    # --- 4. STATS FROM MODERN .game-stats-container (2015-2026) ---
    # Supports both well-formed <li>...</li> and minified 2020 HTML with omitted </p></li>
    stats_m = re.search(
        r'<ul[^>]*class=(?:"[^"]*game-stats-container[^"]*"|game-stats-container)[^>]*>(.*?)</ul>',
        text,
        re.I | re.S,
    )
    if stats_m:
        stats_html = stats_m.group(1)
        items = re.split(r"<li\b[^>]*>", stats_html, flags=re.I)[1:]
        for item in items:
            # Find the first two <p ...> segments
            p_tags = list(re.finditer(r"<p\b([^>]*)>([^<]*(?:<(?!/?p\b|/?li\b|/?ul\b)[^>]*>[^<]*)*)", item, re.I | re.S))
            if len(p_tags) >= 2:
                label = clean_text(p_tags[0].group(2)).lower()
                val_attrs = p_tags[1].group(1)
                val_text = clean_text(p_tags[1].group(2))
                val_title = _extract_attr(val_attrs, "title")
                if label in ("active", "playing"):
                    v = parse_int_token(val_title or val_text)
                    if v is not None:
                        fields["playing"] = v
                elif label in ("favorites", "favorited"):
                    v = parse_int_token(val_title or val_text)
                    if v is not None:
                        fields["favorited_count"] = v
                elif label == "visits":
                    v = parse_int_token(val_title or val_text)
                    if v is not None:
                        fields["visits"] = v
                elif label == "created":
                    if val_text and val_text != "--":
                        fields["created_date"] = val_text
                elif label == "updated":
                    if val_text and val_text != "--":
                        fields["updated_date"] = val_text
                elif label in ("max players", "server size"):
                    v = parse_int_token(val_text)
                    if v is not None:
                        fields["max_players"] = v
                elif label == "genre":
                    if val_text and val_text != "--":
                        fields["genre"] = val_text

    # --- 5. CLASSIC STATS (2007-2014 Item.aspx / Games-place) ---
    if "visits" not in fields:
        m = re.search(r"Visited:\s*([\d,]+)\s*times?", text, re.I)
        if not m:
            m = re.search(r'id=(?:"game-visit-count"|game-visit-count)[^>]*title=(?:"([^"]+)"|([^\s>]+))', text, re.I)
            if m:
                v = parse_int_token(m.group(1) or m.group(2))
                if v is not None:
                    fields["visits"] = v
        else:
            v = parse_int_token(m.group(1))
            if v is not None:
                fields["visits"] = v

    if "favorited_count" not in fields:
        m = re.search(r"Favorited:\s*([\d,]+)\s*times?", text, re.I)
        if not m:
            m = re.search(r'class=(?:"[^"]*game-favorite-count[^"]*"|game-favorite-count)[^>]*>([\d,]+)<', text, re.I)
        if m:
            v = parse_int_token(m.group(1))
            if v is not None:
                fields["favorited_count"] = v

    if "created_date" not in fields:
        m = re.search(r">\s*Created:\s*([^<\r\n]+)", text, re.I)
        if m:
            val = clean_text(m.group(1))
            if val:
                fields["created_date"] = val

    if "updated_date" not in fields:
        # 2010 <title> often has exact "(updated 12/8/2009 3:18:39 PM)"
        m_title_upd = re.search(r"\(updated\s+([^)]+)\)", page_title, re.I)
        if m_title_upd:
            fields["updated_date"] = m_title_upd.group(1).strip()
        else:
            m = re.search(r'id=(?:"LastUpdate"|LastUpdate)[^>]*>\s*Updated:\s*([^<]+)', text, re.I)
            if not m:
                m = re.search(r">\s*Updated:\s*([^<\r\n]+)", text, re.I)
            if m:
                val = clean_text(m.group(1))
                if val:
                    fields["updated_date"] = val

    if "max_players" not in fields:
        m = re.search(r"Max\s+Players:\s*(\d+)", text, re.I)
        if m:
            fields["max_players"] = int(m.group(1))

    if "genre" not in fields:
        m = re.search(
            r'id=(?:"ctl00_cphRoblox_Genres"|ctl00_cphRoblox_Genres)[^>]*>(.*?)</div>\s*</div>',
            text,
            re.I | re.S,
        )
        if m:
            g = clean_text(m.group(1))
            g = re.sub(r"^Genres?:\s*", "", g, flags=re.I).strip()
            if g:
                fields["genre"] = g

    # --- 6. LIKES / DISLIKES ---
    if parser.voting_attrs.get("data-total-up-votes"):
        v = parse_int_token(parser.voting_attrs["data-total-up-votes"])
        if v is not None:
            fields["likes"] = v
    if parser.voting_attrs.get("data-total-down-votes"):
        v = parse_int_token(parser.voting_attrs["data-total-down-votes"])
        if v is not None:
            fields["dislikes"] = v

    if "likes" not in fields:
        m = re.search(r'<span[^>]*id=(?:"vote-up-text"|vote-up-text)[^>]*>(.*?)</span>', text, re.I | re.S)
        if m:
            t_attr = _extract_attr(m.group(0), "title")
            v = parse_int_token(t_attr or clean_text(m.group(1)))
            if v is not None:
                fields["likes"] = v
    if "dislikes" not in fields:
        m = re.search(r'<span[^>]*id=(?:"vote-down-text"|vote-down-text)[^>]*>(.*?)</span>', text, re.I | re.S)
        if m:
            t_attr = _extract_attr(m.group(0), "title")
            v = parse_int_token(t_attr or clean_text(m.group(1)))
            if v is not None:
                fields["dislikes"] = v

    # --- 7. PRICE ---
    # Paid access button or "a Free Game" or free play button
    m_paid = re.search(r'data-expected-price=(?:"(\d+)"|(\d+))', text, re.I)
    if m_paid:
        fields["price"] = int(m_paid.group(1) or m_paid.group(2))
    elif re.search(r"\ba\s+Free\s+Game\b", page_title, re.I):
        fields["price"] = 0
    elif re.search(r'class=(?:"[^"]*VisitButtonPlay[^"]*"|"[^"]*btn-common-play-game-lg[^"]*")', text, re.I):
        if not re.search(r"Purchase\s+Access|Buy\s+Access|Paid\s+Access", text, re.I):
            fields["price"] = 0
    elif re.search(r'id=(?:"ctl00_cphRoblox_VisitButtons_hlMultiplayerVisit"|ctl00_cphRoblox_VisitButtons_hlMultiplayerVisit)', text, re.I):
        fields["price"] = 0

    # --- 8. THUMBNAIL URL & SCREENSHOT URLS ---
    thumb_url: str | None = None
    if meta_prop.get("og:image"):
        thumb_url = meta_prop["og:image"].strip()
    if not thumb_url:
        m = re.search(
            r'id=(?:"Thumbnail_Place"|Thumbnail_Place)[^>]*>.*?<img\s+([^>]+)>',
            text,
            re.I | re.S,
        )
        if m:
            thumb_url = _extract_attr(m.group(1), "src")
    if not thumb_url and parser.carousel_imgs:
        thumb_url = parser.carousel_imgs[0]
    if thumb_url:
        fields["thumbnail_url"] = thumb_url

    if parser.carousel_imgs:
        fields["screenshot_urls"] = list(parser.carousel_imgs)

    # --- 9. GAMEPASSES & BADGES (only when server-rendered in HTML) ---
    passes: list[dict[str, Any]] = []
    for pm in re.finditer(
        r'<li[^>]*class=(?:"[^"]*store-card[^"]*"|"[^"]*rbx-passes-item[^"]*")[^>]*>(.*?)</li>',
        text,
        re.I | re.S,
    ):
        block = pm.group(1)
        nm = re.search(r'class=(?:"[^"]*store-card-name[^"]*"|"[^"]*item-name[^"]*")[^>]*>(.*?)</', block, re.I | re.S)
        if nm:
            name = clean_text(nm.group(1))
            if name:
                entry: dict[str, Any] = {"name": name}
                pr = re.search(r'class=(?:"[^"]*text-robux[^"]*")[^>]*>([\d,]+)<', block, re.I)
                if pr:
                    entry["price"] = parse_int_token(pr.group(1))
                passes.append(entry)
    if passes:
        fields["gamepasses"] = passes

    badges: list[dict[str, Any]] = []
    for bm in re.finditer(
        r'<li[^>]*class=(?:"[^"]*badge-row[^"]*")[^>]*>(.*?)</li>',
        text,
        re.I | re.S,
    ):
        block = bm.group(1)
        nm = re.search(r'class=(?:"[^"]*badge-name[^"]*")[^>]*>(.*?)</', block, re.I | re.S)
        if nm:
            name = clean_text(nm.group(1))
            if name:
                badges.append({"name": name})
    if badges:
        fields["badges"] = badges

    # --- 10. IS_PUBLISHED & COPYING_ALLOWED ---
    # Classic 2007-2014 PlaceAccessIndicator
    m_pub = re.search(
        r'id=(?:"ctl00_cphRoblox_PlaceAccessIndicator_Public"|ctl00_cphRoblox_PlaceAccessIndicator_Public)[^>]*style=(?:"([^"]*)"|([^\s>]+))',
        text,
        re.I,
    )
    if m_pub:
        st = (m_pub.group(1) or m_pub.group(2) or "").lower()
        fields["is_published"] = "none" not in st
    elif re.search(r"This\s+(?:place|game|experience)\s+is\s+(?:private|not\s+active|currently\s+unavailable)", text, re.I):
        fields["is_published"] = False
    elif "title" in fields and (
        re.search(r'VisitButtonPlay|btn-common-play-game-lg|game-play-buttons', text, re.I)
        or parser.meta_data_div.get("data-place-id")
    ):
        fields["is_published"] = True

    # Copying allowed
    if "data-can-copy-place" in parser.meta_data_div:
        fields["copying_allowed"] = parser.meta_data_div["data-can-copy-place"].lower() == "true"
    elif re.search(r"Copy\s+Protection:\s*Shared", text, re.I):
        fields["copying_allowed"] = True
    elif re.search(r"Copy\s+Protection:\s*(?:Copy\s*Locked|Locked)", text, re.I):
        fields["copying_allowed"] = False

    # --- 11. COMMENTS COUNT ---
    m_comm = re.search(r"<h[23][^>]*>\s*Comments\s*\((\d[\d,]*)\)\s*</h[23]>", text, re.I)
    if m_comm:
        v = parse_int_token(m_comm.group(1))
        if v is not None:
            fields["comments_count"] = v

    # --- 12. LAST UPDATE NOTE ---
    note = _extract_update_note(fields.get("description"))
    if note:
        fields["last_update_note"] = note

    absent = [k for k in ALL_FIELDS if k not in fields]
    return {
        "fields": fields,
        "absent_fields": absent,
        "is_error_page": False,
    }


class WaybackClient:
    """Rate-limited, retry-capable, disk-cached Wayback Machine client."""

    def __init__(
        self,
        cache_dir: Path = DEFAULT_CACHE_DIR,
        delay_s: float = 5.0,
        timeout_s: float = 30.0,
        max_retries: int = 4,
    ) -> None:
        self.cache_dir = cache_dir
        self.cdx_dir = cache_dir / "cdx"
        self.html_dir = cache_dir / "html"
        self.cdx_dir.mkdir(parents=True, exist_ok=True)
        self.html_dir.mkdir(parents=True, exist_ok=True)
        self.delay_s = delay_s
        self.timeout_s = timeout_s
        self.max_retries = max_retries
        self._last_req_ts = 0.0
        self.net_requests = 0

    def _sleep_polite(self) -> None:
        now = time.monotonic()
        elapsed = now - self._last_req_ts
        if self._last_req_ts > 0 and elapsed < self.delay_s:
            time.sleep(self.delay_s - elapsed)
        self._last_req_ts = time.monotonic()

    def _http_get(self, url: str) -> bytes | None:
        for attempt in range(self.max_retries):
            self._sleep_polite()
            self.net_requests += 1
            req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
            try:
                with urllib.request.urlopen(req, timeout=self.timeout_s) as resp:
                    return resp.read()
            except urllib.error.HTTPError as e:
                if e.code in (404, 410):
                    return None
                if e.code in (429, 500, 502, 503, 504):
                    wait = min(60.0, (2 ** attempt) * 6.0)
                    print(f"[warn] HTTP {e.code} for {url}, sleeping {wait:.0f}s", file=sys.stderr)
                    time.sleep(wait)
                    continue
                print(f"[warn] HTTP {e.code} for {url}", file=sys.stderr)
                return None
            except (urllib.error.URLError, TimeoutError, ConnectionError, OSError) as e:
                wait = min(90.0, (2 ** attempt) * 10.0)
                print(f"[warn] net err ({e}) for {url}, sleeping {wait:.0f}s", file=sys.stderr)
                time.sleep(wait)
        return None

    def query_cdx(self, url_pattern: str, collapse_year: bool = False) -> list[tuple[str, str, str]]:
        """Query Wayback CDX API for statuscode==200 captures of url_pattern.
        Returns list of (timestamp, original, statuscode). Cached on disk."""
        key = hashlib.sha256(f"{url_pattern}|cy={collapse_year}".encode()).hexdigest()[:24]
        cache_path = self.cdx_dir / f"{key}.json"
        if cache_path.exists():
            try:
                return [tuple(r) for r in json.loads(cache_path.read_text())]  # type: ignore[misc]
            except Exception:
                pass

        q = urllib.parse.quote(url_pattern, safe="")
        params = f"url={q}&output=json&fl=timestamp,original,statuscode&filter=statuscode:200&limit=500"
        if collapse_year:
            params += "&collapse=timestamp:4"
        cdx_url = f"https://web.archive.org/cdx/search/cdx?{params}"
        raw = self._http_get(cdx_url)
        rows: list[tuple[str, str, str]] = []
        if raw:
            try:
                data = json.loads(raw.decode("utf-8", errors="replace"))
                if isinstance(data, list) and len(data) > 1:
                    for row in data[1:]:
                        if len(row) >= 3 and row[2] == "200":
                            rows.append((str(row[0]), str(row[1]), str(row[2])))
            except Exception as e:
                print(f"[warn] CDX JSON parse err for {url_pattern}: {e}", file=sys.stderr)
        cache_path.write_text(json.dumps(rows))
        return rows

    def query_available(self, url: str, timestamp: str = "20140101") -> tuple[str, str] | None:
        """Query archive.org/wayback/available (separate host from web.archive.org)."""
        key = hashlib.sha256(f"avail|{url}|{timestamp}".encode()).hexdigest()[:24]
        cache_path = self.cdx_dir / f"{key}.json"
        if cache_path.exists():
            try:
                d = json.loads(cache_path.read_text())
                return (d["timestamp"], d["original"]) if d else None
            except Exception:
                pass

        q = urllib.parse.quote(url, safe="")
        api_url = f"https://archive.org/wayback/available?url={q}&timestamp={timestamp}"
        raw = self._http_get(api_url)
        result: dict[str, str] | None = None
        if raw:
            try:
                data = json.loads(raw.decode("utf-8", errors="replace"))
                closest = data.get("archived_snapshots", {}).get("closest", {})
                if closest.get("available") and str(closest.get("status")) == "200":
                    ts = str(closest["timestamp"])
                    wb_url = str(closest["url"])
                    # Extract original URL from http://web.archive.org/web/<ts>/<orig>
                    m = re.match(r"https?://web\.archive\.org/web/\d+[^/]*/(.+)", wb_url)
                    orig = m.group(1) if m else url
                    result = {"timestamp": ts, "original": orig}
            except Exception:
                pass
        cache_path.write_text(json.dumps(result))
        return (result["timestamp"], result["original"]) if result else None

    def fetch_capture(self, timestamp: str, original: str) -> bytes | None:
        """Fetch raw capture bytes from https://web.archive.org/web/<ts>id_/<orig>."""
        key = hashlib.sha256(f"{timestamp}|{original}".encode()).hexdigest()[:24]
        cache_path = self.html_dir / f"{key}.bin"
        if cache_path.exists():
            return cache_path.read_bytes()
        url = f"https://web.archive.org/web/{timestamp}id_/{original}"
        raw = self._http_get(url)
        if raw is not None:
            cache_path.write_bytes(raw)
        return raw


def select_epoch_captures(rows: list[tuple[str, str, str]]) -> list[tuple[str, str]]:
    """From CDX (timestamp, original, statuscode) rows (all 200), pick:
    - the earliest capture per year
    - plus the latest capture overall for this URL shape.
    Returns sorted deduplicated list of (timestamp, original)."""
    if not rows:
        return []
    valid = [(ts, orig) for ts, orig, sc in rows if sc == "200" and len(ts) >= 8]
    if not valid:
        return []
    valid.sort(key=lambda x: x[0])

    by_year: dict[str, tuple[str, str]] = {}
    for ts, orig in valid:
        yr = ts[:4]
        if yr not in by_year:
            by_year[yr] = (ts, orig)

    chosen: dict[str, tuple[str, str]] = {ts: (ts, orig) for ts, orig in by_year.values()}
    latest_ts, latest_orig = valid[-1]
    chosen[latest_ts] = (latest_ts, latest_orig)
    return sorted(chosen.values(), key=lambda x: x[0])


def url_shapes_for_place(place_id: int, canonical_title: str | None = None) -> list[tuple[str, str, bool]]:
    """Return list of (shape_name, cdx_url_pattern, collapse_year) to probe for a place."""
    shapes: list[tuple[str, str, bool]] = [
        ("Item.aspx", f"roblox.com/Item.aspx?ID={place_id}", False),
        ("Games-item", f"roblox.com/Games-item?id={place_id}", False),
        ("Games-place", f"roblox.com/Games-place?id={place_id}", False),
        ("library", f"roblox.com/library/{place_id}", False),
    ]
    if canonical_title:
        slug = slugify_roblox(canonical_title)
        shapes.append(("slug-place", f"roblox.com/{slug}-place?id={place_id}", False))
        shapes.append(("games-slug", f"roblox.com/games/{place_id}/{slug}", True))
    # Wildcard games/<id>/* catches renamed slugs (e.g. Classic-Crossroads for Crossroads)
    shapes.append(("games-wild", f"roblox.com/games/{place_id}/*", True))
    return shapes


def load_games_with_place_ids(games_path: Path) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    """Load tools/rbx-archive/games.json and split into (with_place_id, without_place_id)."""
    data = json.loads(games_path.read_text(encoding="utf-8"))
    if isinstance(data, dict):
        # Support {"games": [...]} or {title: {...}}
        if "games" in data and isinstance(data["games"], list):
            games = data["games"]
        else:
            games = list(data.values())
    else:
        games = data

    with_pid: list[dict[str, Any]] = []
    without_pid: list[dict[str, Any]] = []
    for g in games:
        pids = g.get("place_ids") or []
        if not pids and g.get("place_id"):
            pids = [g["place_id"]]
        clean_pids: list[int] = []
        for p in pids:
            try:
                pi = int(p)
                if pi > 0 and pi not in clean_pids:
                    clean_pids.append(pi)
            except (TypeError, ValueError):
                pass
        # Deprioritize/strip 4-digit year numbers (e.g. 2009, 2010) mistaken for place IDs
        non_year_pids = [p for p in clean_pids if not (2005 <= p <= 2027)]
        if non_year_pids:
            clean_pids = non_year_pids
        if clean_pids:
            g_copy = dict(g)
            g_copy["_clean_place_ids"] = clean_pids
            with_pid.append(g_copy)
        else:
            without_pid.append(g)
    return with_pid, without_pid


def generate_markdown_report(
    games_path: Path | None,
    metadata_path: Path,
    status_path: Path | None,
    out_doc_path: Path,
) -> dict[str, Any]:
    """Generate docs/rbx-archive-wayback.md from metadata.jsonl and status records."""
    rows: list[dict[str, Any]] = []
    if metadata_path.exists():
        with metadata_path.open("r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if line:
                    rows.append(json.loads(line))

    statuses: dict[str, dict[str, Any]] = {}
    if status_path and status_path.exists():
        try:
            statuses = json.loads(status_path.read_text(encoding="utf-8"))
        except Exception:
            statuses = {}

    total_games_with_pid = 0
    total_games_all = 0
    if games_path and games_path.exists():
        with_pid, without_pid = load_games_with_place_ids(games_path)
        total_games_with_pid = len(with_pid)
        total_games_all = len(with_pid) + len(without_pid)

    # Per-era field presence counts
    era_totals: dict[str, int] = defaultdict(int)
    era_field_hits: dict[str, dict[str, int]] = defaultdict(lambda: defaultdict(int))
    field_totals: dict[str, int] = defaultdict(int)

    # Per-game coverage
    by_game: dict[tuple[str, int], list[dict[str, Any]]] = defaultdict(list)
    for r in rows:
        bucket = r.get("era_bucket") or era_bucket_for_year(int(str(r["capture_timestamp"])[:4]))
        era_totals[bucket] += 1
        flds = r.get("fields") or {}
        for k in ALL_FIELDS:
            if k in flds and flds[k] is not None:
                era_field_hits[bucket][k] += 1
                field_totals[k] += 1
        by_game[(r["canonical_title"], int(r["place_id"]))].append(r)

    present_eras = [lbl for lbl, _, _ in ERA_BUCKETS if era_totals[lbl] > 0]
    for k in sorted(era_totals.keys()):
        if k not in present_eras and era_totals[k] > 0:
            present_eras.append(k)

    recovered_pids = {pid for _, pid in by_game.keys()}
    recovered_titles = {title for title, _ in by_game.keys()}

    unrecovered: list[tuple[str, int | None, str]] = []
    for key, st in sorted(statuses.items()):
        if st.get("status") != "recovered":
            unrecovered.append((st.get("canonical_title", key), st.get("place_id"), st.get("reason", "unknown")))

    attempted = len(recovered_titles) + len(unrecovered)
    attempted_pct = (100.0 * len(recovered_titles) / attempted) if attempted else 0.0
    denom = total_games_with_pid if total_games_with_pid > 0 else max(attempted, 1)
    coverage_pct = (100.0 * len(recovered_titles) / denom) if denom else 0.0

    lines: list[str] = []
    lines.append("# Wayback Machine Era Metadata Extraction (`tools/rbx-archive/metadata.jsonl`)")
    lines.append("")
    lines.append("Exact per-epoch Roblox game metadata recovered from Internet Archive Wayback Machine captures.")
    lines.append("Absent fields in any epoch are explicitly recorded in `absent_fields` and never fabricated.")
    lines.append("")
    lines.append("## Summary")
    lines.append("")
    lines.append(f"- **Total metadata rows (`metadata.jsonl`)**: `{len(rows)}` across all 5 eras (`2007-2010` through `2023-2026`)")
    lines.append(f"- **Canonical games in `games.json`**: `{total_games_all}` (`{total_games_with_pid}` with known `place_id`)")
    lines.append(f"- **Attempted priority batch coverage**: `{len(recovered_titles)}` / `{attempted}` (**{attempted_pct:.1f}%** recovered, `{len(unrecovered)}` unrecoverable)")
    lines.append(f"- **Full catalog coverage**: `{len(recovered_titles)}` / `{denom}` (**{coverage_pct:.2f}%** of all `place_id` games; bounded by `web.archive.org` ~15 req/min IP rate limit, resumable via `--skip-done`)")
    lines.append(f"- **Distinct place IDs recovered**: `{len(recovered_pids)}`")
    lines.append("")

    # Per-field parity table across eras
    lines.append("## Per-Field Recoverability by Era")
    lines.append("")
    header = "| Field | Total |" + "".join(f" {e} (n={era_totals[e]}) |" for e in present_eras)
    sep = "| --- | ---: |" + "".join(" ---: |" for _ in present_eras)
    lines.append(header)
    lines.append(sep)
    for field in ALL_FIELDS:
        tot = field_totals[field]
        tot_pct = (100.0 * tot / len(rows)) if rows else 0.0
        row_s = f"| `{field}` | {tot}/{len(rows)} ({tot_pct:.0f}%) |"
        for e in present_eras:
            h = era_field_hits[e][field]
            n = era_totals[e]
            pct = (100.0 * h / n) if n else 0.0
            row_s += f" {h}/{n} ({pct:.0f}%) |"
        lines.append(row_s)
    lines.append("")

    # Per-game capture coverage
    lines.append("## Capture-Timestamp Coverage per Game")
    lines.append("")
    lines.append("| Canonical Title | Place ID | Captures | Earliest | Latest | Years Covered | URL Shapes |")
    lines.append("| --- | ---: | ---: | --- | --- | --- | --- |")
    for (title, pid), grows in sorted(by_game.items(), key=lambda kv: (-len(kv[1]), kv[0][0].lower())):
        tss = sorted(r["capture_timestamp"] for r in grows)
        years = sorted({ts[:4] for ts in tss})
        shapes = sorted({r.get("url_shape", "?") for r in grows})
        lines.append(
            f"| {title.replace('|', '/')} | `{pid}` | {len(grows)} | `{tss[0]}` | `{tss[-1]}` | {', '.join(years)} | {', '.join(shapes)} |"
        )
    lines.append("")

    # Unrecoverable games
    lines.append("## Unrecoverable Games")
    lines.append("")
    if unrecovered:
        lines.append("| Canonical Title | Place ID | Reason |")
        lines.append("| --- | ---: | --- |")
        for title, pid, reason in unrecovered[:200]:
            pid_s = f"`{pid}`" if pid is not None else "—"
            lines.append(f"| {str(title).replace('|', '/')} | {pid_s} | `{reason}` |")
        if len(unrecovered) > 200:
            lines.append(f"\n*...and {len(unrecovered) - 200} more unrecoverable entries (see status cache).*")
    else:
        lines.append("All attempted place-ID games had at least one recoverable 200 capture.")
    lines.append("")

    out_doc_path.parent.mkdir(parents=True, exist_ok=True)
    out_doc_path.write_text("\n".join(lines) + "\n", encoding="utf-8")

    return {
        "rows": len(rows),
        "recovered_games": len(recovered_titles),
        "total_games_with_pid": denom,
        "coverage_pct": coverage_pct,
        "unrecovered_games": len(unrecovered),
        "present_eras": present_eras,
        "era_totals": dict(era_totals),
        "field_totals": dict(field_totals),
    }


def run_extraction(args: argparse.Namespace) -> int:
    games_path = Path(args.games)
    out_path = Path(args.output)
    doc_path = Path(args.doc)
    cache_dir = Path(args.cache_dir)
    status_path = cache_dir / "game_status.json"

    if not games_path.exists():
        print(f"[error] games file not found: {games_path}", file=sys.stderr)
        return 1

    with_pid, without_pid = load_games_with_place_ids(games_path)
    print(
        f"[info] Loaded {len(with_pid)} games with place_id ({len(without_pid)} without place_id)",
        file=sys.stderr,
    )

    noise_re = re.compile(
        r"^(#\d+|content deleted|blank|nothing|empty|testing|test|under construction|"
        r"coming soon|unnamed|place|new place|baseplate|my place|untitled|wip|none|idk|"
        r"place\s+\d+|\d+)$",
        re.I,
    )
    famous_pids = {
        1818, 192800, 189707, 1600503, 142823291, 155615604, 1215581239,
        370731277, 286090429, 606849621, 537413528, 4924922222, 342910,
        2987243, 3740380, 13822889, 47324, 6516141723, 4623386862, 2753915549,
        2534724415, 2788229376, 3137940, 3964309, 3637240,
    }

    # Sort games: prioritize famous iconic games, then named multi-variant classic games,
    # then other named games, pushing generic placeholders to the back.
    def _sort_key(g: dict[str, Any]) -> tuple[int, int, int, int, str]:
        title = str(g.get("canonical_title", "")).strip()
        is_noise = 1 if (noise_re.match(title) or len(title) < 3) else 0
        pids = g["_clean_place_ids"]
        is_famous = 0 if any(p in famous_pids for p in pids) else 1
        vc = int(g.get("variant_count") or len(g.get("variants") or []))
        min_pid = min(pids)
        is_classic = 0 if min_pid < 50_000_000 else 1
        return (is_noise, is_famous, is_classic, -vc, title.lower())

    with_pid.sort(key=_sort_key)
    if args.max_games > 0:
        with_pid = with_pid[: args.max_games]

    # Load already-extracted (place_id, capture_timestamp) pairs for resumability
    seen_pairs: set[tuple[int, str]] = set()
    if out_path.exists():
        with out_path.open("r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if not line:
                    continue
                try:
                    row = json.loads(line)
                    seen_pairs.add((int(row["place_id"]), str(row["capture_timestamp"])))
                except Exception:
                    pass
    print(f"[info] Resuming with {len(seen_pairs)} existing metadata rows", file=sys.stderr)

    statuses: dict[str, dict[str, Any]] = {}
    if status_path.exists():
        try:
            statuses = json.loads(status_path.read_text(encoding="utf-8"))
        except Exception:
            statuses = {}

    client = WaybackClient(
        cache_dir=cache_dir,
        delay_s=args.delay,
        timeout_s=args.timeout,
        max_retries=args.retries,
    )

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_f = out_path.open("a", encoding="utf-8")

    try:
        for idx, g in enumerate(with_pid, 1):
            title = str(g.get("canonical_title", "Unknown"))
            pids: list[int] = list(g["_clean_place_ids"])
            # Put any known iconic place_id first
            pids.sort(key=lambda p: (0 if p in famous_pids else 1, p))
            target_pids = pids[:1] if args.fast_shapes else pids[:2]

            for pid in target_pids:
                st_key = f"{pid}:{title}"
                if args.skip_done and st_key in statuses and statuses[st_key].get("status") in ("recovered", "no_captures"):
                    continue

                print(f"[{idx}/{len(with_pid)}] Probing pid={pid} ({title})", file=sys.stderr)
                all_chosen: list[tuple[str, str, str]] = []  # (ts, orig, shape_name)
                seen_ts: set[str] = set()

                shapes = url_shapes_for_place(pid, title)
                if args.fast_shapes:
                    slug = slugify_roblox(title)
                    if pid < 50_000_000:
                        shapes = [
                            ("Item.aspx", f"roblox.com/Item.aspx?ID={pid}", False),
                            ("slug-place", f"roblox.com/{slug}-place?id={pid}", False),
                            ("games-slug", f"roblox.com/games/{pid}/{slug}", True),
                        ]
                    else:
                        shapes = [
                            ("games-slug", f"roblox.com/games/{pid}/{slug}", True),
                        ]

                for shape_name, pattern, collapse_yr in shapes:
                    cdx_rows = client.query_cdx(pattern, collapse_year=collapse_yr)
                    picked = select_epoch_captures(cdx_rows)
                    for ts, orig in picked:
                        if ts not in seen_ts:
                            seen_ts.add(ts)
                            all_chosen.append((ts, orig, shape_name))

                # Fallback shapes if primary shapes returned 0 captures
                if not all_chosen and args.fast_shapes:
                    fallback_shapes = [
                        ("games-wild", f"roblox.com/games/{pid}/*", True),
                    ]
                    if pid < 50_000_000:
                        fallback_shapes.extend([
                            ("Games-place", f"roblox.com/Games-place?id={pid}", False),
                            ("Games-item", f"roblox.com/Games-item?id={pid}", False),
                            ("library", f"roblox.com/library/{pid}", False),
                        ])
                    for shape_name, pattern, collapse_yr in fallback_shapes:
                        cdx_rows = client.query_cdx(pattern, collapse_year=collapse_yr)
                        for ts, orig in select_epoch_captures(cdx_rows):
                            if ts not in seen_ts:
                                seen_ts.add(ts)
                                all_chosen.append((ts, orig, shape_name))
                        if all_chosen:
                            break

                if not all_chosen:
                    avail = client.query_available(f"roblox.com/games/{pid}", "20140101")
                    if avail:
                        ts, orig = avail
                        if ts not in seen_ts:
                            seen_ts.add(ts)
                            all_chosen.append((ts, orig, "available-api"))

                if not all_chosen:
                    statuses[st_key] = {
                        "canonical_title": title,
                        "place_id": pid,
                        "status": "no_captures",
                        "reason": "no_200_captures_in_cdx_or_available",
                    }
                    status_path.write_text(json.dumps(statuses, indent=2))
                    continue

                # Keep at most 1 capture per year + latest overall across all shapes to stay concise
                all_chosen.sort(key=lambda x: x[0])
                by_yr: dict[str, tuple[str, str, str]] = {}
                for item in all_chosen:
                    yr = item[0][:4]
                    if yr not in by_yr:
                        by_yr[yr] = item
                final_chosen = {item[0]: item for item in by_yr.values()}
                final_chosen[all_chosen[-1][0]] = all_chosen[-1]
                chosen_list = sorted(final_chosen.values(), key=lambda x: x[0])

                if args.max_captures_per_game > 0 and len(chosen_list) > args.max_captures_per_game:
                    # Evenly sample across years, always keeping earliest and latest
                    step = max(1, (len(chosen_list) - 1) // (args.max_captures_per_game - 1))
                    sampled = chosen_list[::step]
                    if chosen_list[-1] not in sampled:
                        sampled.append(chosen_list[-1])
                    chosen_list = sampled[: args.max_captures_per_game]

                recovered_for_pid = 0
                fetch_failures = 0
                error_pages = 0

                for ts, orig, shape_name in chosen_list:
                    if (pid, ts) in seen_pairs:
                        recovered_for_pid += 1
                        continue
                    raw = client.fetch_capture(ts, orig)
                    if raw is None:
                        fetch_failures += 1
                        continue
                    sha = hashlib.sha256(raw).hexdigest()
                    yr = int(ts[:4])
                    parsed = extract_metadata_from_html(raw, yr)
                    if parsed["is_error_page"] or not parsed["fields"]:
                        error_pages += 1
                        continue

                    row = {
                        "canonical_title": title,
                        "place_id": pid,
                        "epoch": str(yr),
                        "era_bucket": era_bucket_for_year(yr),
                        "capture_timestamp": ts,
                        "url": f"https://web.archive.org/web/{ts}id_/{orig}",
                        "original_url": orig,
                        "url_shape": shape_name,
                        "fields": parsed["fields"],
                        "absent_fields": parsed["absent_fields"],
                        "raw_len": len(raw),
                        "sha256": sha,
                    }
                    out_f.write(json.dumps(row, ensure_ascii=False) + "\n")
                    out_f.flush()
                    seen_pairs.add((pid, ts))
                    recovered_for_pid += 1

                if recovered_for_pid > 0:
                    statuses[st_key] = {
                        "canonical_title": title,
                        "place_id": pid,
                        "status": "recovered",
                        "captures": recovered_for_pid,
                    }
                else:
                    reason = (
                        "all_captures_error_or_empty"
                        if error_pages > 0
                        else ("fetch_failed_or_rate_limited" if fetch_failures > 0 else "no_parseable_metadata")
                    )
                    statuses[st_key] = {
                        "canonical_title": title,
                        "place_id": pid,
                        "status": "unrecoverable",
                        "reason": reason,
                    }
                status_path.write_text(json.dumps(statuses, indent=2))
    finally:
        out_f.close()

    summary = generate_markdown_report(games_path, out_path, status_path, doc_path)
    print(json.dumps(summary, indent=2))
    return 0


def run_local_test(sample_dir: Path) -> int:
    """Self-test the HTML extractor on local sample HTML files."""
    files = sorted(sample_dir.glob("*.html"))
    if not files:
        print(f"[error] No .html files in {sample_dir}", file=sys.stderr)
        return 1
    for p in files:
        m = re.search(r"(\d{4})", p.name)
        yr = int(m.group(1)) if m else 2010
        res = extract_metadata_from_html(p.read_bytes(), yr)
        print(f"=== {p.name} (year={yr}, fields={len(res['fields'])}/{len(ALL_FIELDS)}, err={res['is_error_page']}) ===")
        for k, v in res["fields"].items():
            s = repr(v)
            if len(s) > 100:
                s = s[:97] + "..."
            print(f"  {k:18s} = {s}")
        print(f"  ABSENT ({len(res['absent_fields'])}): {', '.join(res['absent_fields'])}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Wayback Machine era metadata extractor for holyWisp Roblox archive")
    ap.add_argument("--games", default="tools/rbx-archive/games.json", help="Input games.json path")
    ap.add_argument("--output", default="tools/rbx-archive/metadata.jsonl", help="Output metadata.jsonl path")
    ap.add_argument("--doc", default="docs/rbx-archive-wayback.md", help="Output Markdown report path")
    ap.add_argument("--cache-dir", default=str(DEFAULT_CACHE_DIR), help="Disk cache directory for CDX/HTML")
    ap.add_argument("--delay", type=float, default=5.0, help="Minimum seconds between Wayback requests")
    ap.add_argument("--timeout", type=float, default=30.0, help="HTTP request timeout in seconds")
    ap.add_argument("--retries", type=int, default=4, help="Max retries per request")
    ap.add_argument("--max-games", type=int, default=0, help="Limit number of games processed (0 = all)")
    ap.add_argument("--max-captures-per-game", type=int, default=0, help="Cap captures fetched per game (0 = all years+latest)")
    ap.add_argument("--fast-shapes", action="store_true", help="Prioritize highest-yield URL shapes per era")
    ap.add_argument("--skip-done", action="store_true", help="Skip games already recorded in status cache")
    ap.add_argument("--generate-docs-only", action="store_true", help="Only regenerate Markdown report from existing metadata.jsonl")
    ap.add_argument("--test-local", type=str, default="", help="Test HTML extraction on a directory of local .html samples")
    args = ap.parse_args()

    if args.test_local:
        return run_local_test(Path(args.test_local))
    if args.generate_docs_only:
        summary = generate_markdown_report(
            Path(args.games) if Path(args.games).exists() else None,
            Path(args.output),
            Path(args.cache_dir) / "game_status.json",
            Path(args.doc),
        )
        print(json.dumps(summary, indent=2))
        return 0
    return run_extraction(args)


if __name__ == "__main__":
    raise SystemExit(main())
