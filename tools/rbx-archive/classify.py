#!/usr/bin/env python3
"""Canonical game list + legacy edition grouping for the Roblox archive harvest.

Reads ``tools/rbx-archive/manifest.jsonl`` (produced by ``harvest.py``),
groups variants of the same game by a normalized canonical title, selects the
most recent version as ``primary`` while preserving every other variant as a
legacy edition, recovers ``place_id`` / ``universe_id`` values, and emits:

  - ``tools/rbx-archive/games.json``
  - ``docs/rbx-archive-classification.md``

Zero third-party dependencies (Python 3.13 stdlib only).
Run ``python3 tools/rbx-archive/classify.py --self-test`` to execute the
built-in unit tests.
"""

from __future__ import annotations

import argparse
import collections
import json
import os
import re
import sys
import tempfile
import unicodedata
import unittest
from pathlib import Path
from typing import Any

DEFAULT_MANIFEST = Path("tools/rbx-archive/manifest.jsonl")
DEFAULT_GAMES_JSON = Path("tools/rbx-archive/games.json")
DEFAULT_DOC = Path("docs/rbx-archive-classification.md")

# File extensions stripped from archived Roblox place/model names.
EXT_RE = re.compile(
    r"(?:\.(?:rbxlx|rbxl|rbxmx|rbxm|zip|7z|gz|xz|bz2|bak|xml|bin))+$",
    re.IGNORECASE,
)

# Valid Roblox era year range.
MIN_YEAR = 2004
MAX_YEAR = 2029

# Explicit place_id / universe_id patterns.
ITEM_PLACE_ID_RE = re.compile(r"^roblox-place-(\d+)$", re.IGNORECASE)
EXPLICIT_PLACE_PREFIX_RE = re.compile(
    r"^(?:roblox[-_\s]*)?(?:place|game|id)[-_:\s#]+(\d{2,18})(?:[-_:\s]+|$)",
    re.IGNORECASE,
)
EXPLICIT_PLACE_ANY_RE = re.compile(
    r"(?:\bplace[_\-\s]*id\s*[=:#\s]\s*|\bplace[_\-\s]+|"
    r"Item\.aspx\?ID=|/games/|/library/|Games-(?:item|place)\?id=)(\d{2,18})\b",
    re.IGNORECASE,
)
BARE_LEADING_ID_RE = re.compile(
    r"^[\[\(]?(\d{4,18})[\]\)]?\s*[-_:]\s+(.+)$"
)
EXPLICIT_UNIVERSE_RE = re.compile(
    r"\b(?:universe[_\-\s]*id|universe|univ)[-_:\s=#]+(\d{2,18})\b",
    re.IGNORECASE,
)

# esz's curated archive filename format:
#   "<title>, ID <placeId>, Created YYYY-MM-DD, by UserId <userId>"
ESZ_TITLE_TAIL_RE = re.compile(
    r",\s*ID\s*(\d{2,18})"
    r"(?:,\s*Created\s*(\d{4}-\d{1,2}-\d{1,2}))?"
    r"(?:,\s*by\s*UserId\s*(\d{1,18}))?\s*$",
    re.IGNORECASE,
)

# Date / year patterns.
ISO_DATE_RE = re.compile(r"\b(20[0-2]\d)[-./_](0?[1-9]|1[0-2])(?:[-./_](0?[1-9]|[12]\d|3[01]))?\b")
SLASH_DATE_RE = re.compile(r"\b(0?[1-9]|1[0-2])[-./](0?[1-9]|[12]\d|3[01])[-./](20[0-2]\d)\b")
YEAR_RE = re.compile(r"\b(200[4-9]|201\d|202[0-9])\b")

# Version token extraction.
VERSION_NUM_RE = re.compile(
    r"\b(?:version|ver\.?|v\.?|rev\.?|r|build|b)\s*(\d+(?:[.,]\d+)*)([a-z])?\b",
    re.IGNORECASE,
)

# Qualifier tokens allowed inside a parenthetical/bracketed group for it to be
# classified as an edition/version/archive qualifier and stripped.
QUALIFIER_TOKENS = (
    r"(?:"
    r"very\s+old|super\s+old|really\s+old|pre[-\s]?alpha|pre[-\s]?beta|"
    r"work\s+in\s+progress|open\s+source|save\s*instanced?|release\s+candidate|"
    r"april\s+fools?|new\s+years?(?:\s+eve)?|filtering\s+enabled|non[-\s]?fe|"
    r"no\s+scripts?|with\s+scripts?|scripts?\s+fixed|re[-\s]?upload(?:ed)?|"
    r"copy\s+\d+|"
    r"version|ver\.?|v\.?\s*\d+(?:[.,]\d+)*[a-z]?|rev\.?\s*\d*|r\d+|build\s*\d+|edition|ed\.?|"
    r"\d+\.\d+(?:\.\d+)*[a-z]?|"
    r"uncopylocked!?|copylocked|opensource|unencrypted|public|free!?|"
    r"saved|decompiled|dumped|dump|ripped|rip|stolen|steal|leaked|leak|"
    r"original!?|orig\.?|classic|legacy|old|older|oldest|early|mid|late|"
    r"new|newer|newest|modern|updated?|latest|final|current|"
    r"alpha|beta|gamma|prototype|proto|wip|demo|test(?:ing)?|dev(?:elopment)?|"
    r"experimental|indev|infdev|rc\d*|preview|unreleased|cancell?ed|scrapped|"
    r"reconstruct(?:ion|ed)|remake|remaster(?:ed)?|restor(?:ed|e)|reviv(?:al|ed)|"
    r"fixed|fix|patched|working|broken|unfixed|backup|bak|recover(?:ed|y)|"
    r"archiv(?:e|ed)|copy|clone|mirror|playable|unplayable|fe|"
    r"xmas|christmas|halloween|easter|thanksgiving|valentines?|summer|winter|"
    r"spring|fall|autumn|holiday|event|anniversary|"
    r"jan(?:uary)?|feb(?:ruary)?|mar(?:ch)?|apr(?:il)?|may|jun(?:e)?|"
    r"jul(?:y)?|aug(?:ust)?|sep(?:t(?:ember)?)?|oct(?:ober)?|nov(?:ember)?|dec(?:ember)?|"
    r"200[4-9](?:[-–—]20[0-2]\d)?|20[12]\d(?:[-–—]20[0-2]\d)?|"
    r"\d{4}[-./]\d{1,2}(?:[-./]\d{1,2})?|\d{1,2}[-./]\d{1,2}[-./]\d{2,4}|"
    r"\d+(?:st|nd|rd|th)|#\d+|"
    r"and|or|of|the|from|circa|approx\.?"
    r")"
)

QUALIFIER_GROUP_CONTENT_RE = re.compile(
    rf"^\s*{QUALIFIER_TOKENS}(?:[\s,;/&|+\-–—:]+{QUALIFIER_TOKENS})*\s*$",
    re.IGNORECASE,
)

# Duplicate download counter at start or end, e.g. "(1)", "(2)", "[3]".
DUP_COUNTER_RE = re.compile(r"\s*[\(\[]\s*\d{1,2}\s*[\)\]]\s*$")
LEADING_DUP_COUNTER_RE = re.compile(r"^\s*[\(\[]\s*\d{1,2}\s*[\)\]]\s*")

# Unclosed trailing qualifier group (truncated archive filenames), e.g. "(uncopylocked"
UNCLOSED_QUALIFIER_RE = re.compile(
    r"\s*[\(\[\{]\s*(?:uncopylocked|save\s*instanced?|original|classic|legacy|alpha|beta|20[0-2]\d)\b[^\)\]\}]*$",
    re.IGNORECASE,
)

# Any inline parenthetical/bracketed group.
ANY_GROUP_RE = re.compile(r"([\(\[\{])([^\(\)\[\]\{\}]*)([\)\]\}])")

# Trailing unparenthesized version/edition suffixes.
TRAILING_SUFFIX_RE = re.compile(
    r"(?:[\s\-–—_|,:]+)"
    r"(?:"
    r"(?:version|ver\.?)\s*\d+(?:\.\d+)*[a-z]?|"
    r"20[0-2]\d\s*(?:version|ver\.?)|"
    r"v\.?\s*\d+(?:\.\d+)*[a-z]?|"
    r"(?:rev\.?|build)\s*\d+|"
    r"pre[-\s]?(?:alpha|beta)(?:\s*\d+(?:\.\d+)*)?|"
    r"(?:alpha|beta)(?:\s*(?:v?\.?\d+(?:\.\d+)*))?|"
    r"uncopylocked!?|save\s*instanced?|decompiled|leaked|stolen|ripped|dumped|"
    r"reconstruct(?:ion|ed)|remaster(?:ed)?|remake|restored|revival|"
    r"original!?|classic|legacy|backup|recovered|re[-\s]?upload(?:ed)?|"
    r"prototype|wip|free!?|"
    r"(?:xmas|christmas|halloween|easter|summer|winter|spring|fall|autumn)\s+20[0-2]\d|"
    r"(?:early|mid|late)\s+20[0-2]\d|"
    r"20[0-2]\d[-./]\d{1,2}(?:[-./]\d{1,2})?|"
    r"200[4-9]|201\d|202[0-9]"
    r")[\s\-–—_|,:.!]*$",
    re.IGNORECASE,
)

# Trailing separator + bare year (only when preceded by explicit separator like `- 2008` or `| 2009`).
TRAILING_SEP_YEAR_RE = re.compile(r"\s*[-–—|,:]\s*(200[4-9]|201\d|202[0-9])\s*$")

MONTH_HINTS: list[tuple[re.Pattern[str], int]] = [
    (re.compile(r"\b(?:jan(?:uary)?|new\s+year)\b", re.IGNORECASE), 1),
    (re.compile(r"\b(?:feb(?:ruary)?|valentine)\b", re.IGNORECASE), 2),
    (re.compile(r"\b(?:mar(?:ch)?|early)\b", re.IGNORECASE), 3),
    (re.compile(r"\b(?:apr(?:il)?|easter|april\s+fools?|spring)\b", re.IGNORECASE), 4),
    (re.compile(r"\bmay\b", re.IGNORECASE), 5),
    (re.compile(r"\b(?:jun(?:e)?|mid|summer)\b", re.IGNORECASE), 6),
    (re.compile(r"\bjul(?:y)?\b", re.IGNORECASE), 7),
    (re.compile(r"\baug(?:ust)?\b", re.IGNORECASE), 8),
    (re.compile(r"\b(?:sep(?:t(?:ember)?)?|fall|autumn)\b", re.IGNORECASE), 9),
    (re.compile(r"\b(?:oct(?:ober)?|halloween)\b", re.IGNORECASE), 10),
    (re.compile(r"\b(?:nov(?:ember)?|thanksgiving|late)\b", re.IGNORECASE), 11),
    (re.compile(r"\b(?:dec(?:ember)?|xmas|christmas|winter)\b", re.IGNORECASE), 12),
]

STAGE_PATTERNS: list[tuple[re.Pattern[str], float]] = [
    (re.compile(r"\b(?:very\s+old|super\s+old|pre[-\s]?alpha|proto(?:type)?|indev|infdev)\b", re.IGNORECASE), 0.0),
    (re.compile(r"\balpha\b", re.IGNORECASE), 1.0),
    (re.compile(r"\b(?:pre[-\s]?beta|wip|demo|test(?:ing)?)\b", re.IGNORECASE), 1.5),
    (re.compile(r"\bbeta\b", re.IGNORECASE), 2.0),
    (re.compile(r"\b(?:rc\d*|release\s+candidate|preview)\b", re.IGNORECASE), 2.5),
    (re.compile(r"\b(?:final|latest|remaster(?:ed)?|updated?)\b", re.IGNORECASE), 4.0),
]

UNCOPYLOCKED_RE = re.compile(r"\b(?:uncopylocked|open\s*source)\b", re.IGNORECASE)

# Flattened placeholder titles in roblox-rbxlx-bulk-archive (not real named games).
PLACEHOLDER_TITLE_RE = re.compile(
    r"^(?:#\d+(?:\s*-\s*unknown name\s*#\d+)?|"
    r"content deleted|blank|nothing|nothing yet|empty|na|n/a|idk|none|"
    r"testing|test|tests|under construction|coming soon|not done|"
    r"welcome to my profile|my place|my house|untitled|place|game|wip|hi|a|content)$",
    re.IGNORECASE,
)


def _is_valid_year(val: int) -> bool:
    return MIN_YEAR <= val <= MAX_YEAR


def _parse_int(val: Any) -> int | None:
    if val is None or isinstance(val, bool):
        return None
    if isinstance(val, int):
        return val
    if isinstance(val, str):
        s = val.strip()
        if s.isdigit():
            return int(s)
    return None


def parse_esz_title(raw: str) -> tuple[str, int | None, str | None, str | None]:
    """Split an esz archive title into (clean title, place_id, iso date, user id).

    esz's curated archive names look like
    ``the santa inn, ID 21281, Created 2006-12-21, by UserId 9523``.
    """
    text = unicodedata.normalize("NFKC", str(raw or "")).strip()
    m = ESZ_TITLE_TAIL_RE.search(text)
    if not m:
        return text, None, None, None
    place_id = int(m.group(1))
    iso = m.group(2)
    user_id = m.group(3)
    clean = text[: m.start()].strip(" ,;")
    return (clean or text), place_id, iso, user_id


def extract_ids(row: dict[str, Any]) -> tuple[list[int], list[int]]:
    """Recover (place_ids, universe_ids) from a manifest row."""
    place_ids: set[int] = set()
    universe_ids: set[int] = set()

    # 1. Explicit manifest fields
    pid = _parse_int(row.get("place_id_guess"))
    if pid is not None and pid > 0:
        place_ids.add(pid)
    uid = _parse_int(row.get("universe_id"))
    if uid is not None and uid > 0:
        universe_ids.add(uid)

    # 2. Item identifier: roblox-place-<id>
    item = str(row.get("item") or "").strip()
    m = ITEM_PLACE_ID_RE.match(item)
    if m:
        place_ids.add(int(m.group(1)))

    # 3. Name and item_path inspection
    for field in (row.get("name"), row.get("item_path")):
        if not field:
            continue
        text = str(field)
        base = os.path.basename(text.replace("\\", "/"))
        stem = EXT_RE.sub("", base).strip()

        m = EXPLICIT_PLACE_PREFIX_RE.match(stem)
        if m:
            place_ids.add(int(m.group(1)))

        for m in EXPLICIT_PLACE_ANY_RE.finditer(text):
            val = int(m.group(1))
            if val > 0:
                place_ids.add(val)

        m = BARE_LEADING_ID_RE.match(stem)
        if m:
            val = int(m.group(1))
            if not _is_valid_year(val):
                place_ids.add(val)

        for m in EXPLICIT_UNIVERSE_RE.finditer(text):
            val = int(m.group(1))
            if val > 0:
                universe_ids.add(val)

    # 4. Curated esz titles: "<title>, ID <placeId>, Created <date>, by UserId <uid>"
    esz = row.get("esz_title")
    if esz:
        _, pid, _, _ = parse_esz_title(str(esz))
        if pid is not None:
            place_ids.add(pid)

    return sorted(place_ids), sorted(universe_ids)


def extract_year(row: dict[str, Any]) -> int | None:
    """Return the best 4-digit year for a variant, or None."""
    pid = _parse_int(row.get("place_id_guess"))
    raw_name = str(row.get("name") or "")
    y = _parse_int(row.get("year"))
    if y is not None and _is_valid_year(y):
        # Guard against harvester mistaking `place 2009 ...` place_id for a year.
        if not (pid is not None and y == pid and re.search(rf"\bplace[-_\s]+{y}\b", raw_name, re.I)):
            return y

    for field in (row.get("version_tag"), row.get("name"), row.get("item_path")):
        if not field:
            continue
        text = str(field)
        # Do not mistake a place ID like "place 2009 Content Deleted" for a year.
        text = EXPLICIT_PLACE_PREFIX_RE.sub("", text)
        text = EXPLICIT_PLACE_ANY_RE.sub("", text)
        m = ISO_DATE_RE.search(text)
        if m:
            return int(m.group(1))
        m = SLASH_DATE_RE.search(text)
        if m:
            return int(m.group(3))
        matches = [int(x) for x in YEAR_RE.findall(text)]
        if matches:
            # Prefer the last year mentioned in the filename/version tag.
            return matches[-1]
    return None


def extract_version_tag(row: dict[str, Any]) -> str:
    """Return existing version_tag or infer a concise one from the filename."""
    vt = str(row.get("version_tag") or "").strip()
    if vt:
        return vt

    name = str(row.get("name") or "")
    base = EXT_RE.sub("", os.path.basename(name.replace("\\", "/"))).strip()

    tags: list[str] = []
    for m in ANY_GROUP_RE.finditer(base):
        inner = m.group(2).strip()
        if inner and QUALIFIER_GROUP_CONTENT_RE.match(inner):
            tags.append(inner)
    if tags:
        return ", ".join(tags)

    m = VERSION_NUM_RE.search(base)
    if m:
        return m.group(0).strip()
    return ""


def strip_title(raw_name: str, item: str = "", item_path: str = "") -> str:
    """Strip file extensions, place-id prefixes, and version/archive suffixes."""
    text = str(raw_name or "").strip()
    if not text and item_path:
        text = item_path
    # Take basename if it looks like a path.
    text = os.path.basename(text.replace("\\", "/"))
    text = unicodedata.normalize("NFKC", text)
    text = EXT_RE.sub("", text).strip()

    # If the file is literally named "place" (common in roblox-place-<id>), use item.
    if text.lower() in ("", "place", "game", "main", "index") and item:
        text = item

    original_stem = text

    # Strip leading explicit place prefix: "place 132247642420063 BlockSpin New Players"
    m = EXPLICIT_PLACE_PREFIX_RE.match(text)
    if m:
        rest = text[m.end():].strip(" -_:|")
        if rest:
            text = rest

    # Strip bare leading place ID: "1818 - Crossroads" (not years like "2008 - ...")
    m = BARE_LEADING_ID_RE.match(text)
    if m and not _is_valid_year(int(m.group(1))):
        rest = m.group(2).strip()
        if rest:
            text = rest

    # Replace underscores with spaces if the title has no spaces (e.g. Work_at_a_Pizza_Place)
    if "_" in text and " " not in text:
        text = text.replace("_", " ")

    # Strip leading duplicate counter like "(1) Face your fears"
    candidate_lead = LEADING_DUP_COUNTER_RE.sub("", text).strip()
    if candidate_lead:
        text = candidate_lead

    # Strip unclosed trailing qualifier like "(uncopylocked"
    candidate_unclosed = UNCLOSED_QUALIFIER_RE.sub("", text).strip(" -–—_|,:")
    if candidate_unclosed:
        text = candidate_unclosed

    # Iteratively strip qualifier groups and trailing version/edition suffixes.
    for _ in range(12):
        prev = text

        # Remove trailing duplicate download counters like (1), (2)
        text = DUP_COUNTER_RE.sub("", text).strip()

        # Remove any parenthetical/bracketed group whose entire content is qualifiers
        def _strip_qual_group(match: re.Match[str]) -> str:
            inner = match.group(2).strip()
            if not inner or QUALIFIER_GROUP_CONTENT_RE.match(inner):
                return " "
            return match.group(0)

        candidate = ANY_GROUP_RE.sub(_strip_qual_group, text)
        candidate = re.sub(r"\s+", " ", candidate).strip(" -–—_|,:")
        if candidate:
            text = candidate

        # Strip trailing unparenthesized suffix (e.g. "v2.1", "Alpha", "leaked", "2008")
        candidate = TRAILING_SUFFIX_RE.sub("", text).strip(" -–—_|,:")
        if candidate:
            text = candidate

        # Strip trailing separator + year
        candidate = TRAILING_SEP_YEAR_RE.sub("", text).strip(" -–—_|,:")
        if candidate:
            text = candidate

        if text == prev:
            break

    # Final whitespace cleanup
    text = re.sub(r"\s+", " ", text).strip(" -–—_|,:")

    # Never collapse to empty string: fall back to original stem.
    if not text:
        text = re.sub(r"\s+", " ", original_stem).strip()
    return text


def normalize_key(title: str) -> str:
    """Produce a case/punctuation/whitespace-insensitive grouping key."""
    s = unicodedata.normalize("NFKC", title).lower()
    # Normalize smart quotes/dashes and ampersand
    s = s.replace("\u2019", "'").replace("\u2018", "'")
    s = s.replace("\u201c", '"').replace("\u201d", '"')
    s = re.sub(r"\s*&\s*", " and ", s)
    # Remove apostrophes inside words so "esz's" == "eszs" and "builder's" == "builders"
    s = s.replace("'", "")
    # Replace remaining non-alphanumeric chars with spaces
    s = re.sub(r"[^a-z0-9]+", " ", s)
    s = re.sub(r"\s+", " ", s).strip()
    if not s:
        # Fallback for purely non-ASCII titles (e.g. CJK/Cyrillic)
        s = re.sub(r"\W+", " ", unicodedata.normalize("NFKC", title).lower()).strip()
    return s or "untitled"


def make_canonical_id(norm_key: str) -> str:
    """URL-safe slug for a canonical game."""
    slug = re.sub(r"[^a-z0-9]+", "-", norm_key.lower()).strip("-")
    return slug or "untitled"


def _parse_version_tuple(text: str) -> tuple[int, ...]:
    """Extract numeric version tuple like (2, 1, 0) from version_tag/name."""
    best: tuple[int, ...] = ()
    for m in VERSION_NUM_RE.finditer(text):
        parts = tuple(int(p) for p in re.split(r"[.,]", m.group(1)) if p)
        if m.group(2):
            parts = parts + (ord(m.group(2).lower()) - ord("a") + 1,)
        if parts > best:
            best = parts
    return best


def _parse_stage_rank(text: str) -> float:
    for pat, rank in STAGE_PATTERNS:
        if pat.search(text):
            return rank
    return 3.0  # Unqualified release beats alpha/beta/rc of same year


def _parse_month_hint(text: str) -> int:
    m = ISO_DATE_RE.search(text)
    if m:
        return int(m.group(2))
    m = SLASH_DATE_RE.search(text)
    if m:
        return int(m.group(1))
    for pat, month in MONTH_HINTS:
        if pat.search(text):
            return month
    return 6


def variant_recency_key(variant: dict[str, Any]) -> tuple[Any, ...]:
    """Sort key for selecting the most recent variant as primary (higher = newer)."""
    year = variant["year"] if isinstance(variant.get("year"), int) else 0
    combined = f"{variant.get('version_tag', '')} {variant.get('name', '')}"
    vtuple = _parse_version_tuple(combined)
    # Pad version tuple to 4 elements for consistent comparison
    vpad = (vtuple + (0, 0, 0, 0))[:4]
    has_v = 1 if vtuple else 0
    stage = _parse_stage_rank(combined)
    month = _parse_month_hint(combined)
    no_err = 0 if variant.get("download_error") else 1
    is_uncopy = 1 if variant.get("_uncopylocked") else 0
    size = int(variant.get("bytes") or 0)
    name = str(variant.get("name") or "")
    return (year, has_v, vpad, stage, month, no_err, is_uncopy, size, name)


def is_uncopylocked_variant(row: dict[str, Any]) -> bool:
    kind = str(row.get("kind") or "").lower()
    if kind == "uncopylocked":
        return True
    for field in (row.get("name"), row.get("version_tag"), row.get("item_path")):
        if field and UNCOPYLOCKED_RE.search(str(field)):
            return True
    return False


def choose_display_title(candidates: list[str]) -> str:
    """Pick the cleanest human-readable canonical title from stripped candidates."""
    counts = collections.Counter(candidates)

    def _is_slug(t: str) -> bool:
        return "-" in t and " " not in t and t == t.lower()

    def _score(title: str) -> tuple[int, int, int, int, int, str]:
        not_slug = 0 if _is_slug(title) else 1
        has_upper = any(c.isupper() for c in title)
        has_lower = any(c.islower() for c in title)
        mixed_case = 1 if (has_upper and has_lower) else 0
        clean_punct = 0 if any(c in title for c in "_[]{}") else 1
        freq = counts[title]
        return (not_slug, mixed_case, freq, clean_punct, -len(title), title)

    best = max(counts.keys(), key=_score)
    if _is_slug(best) and len(best.split("-")) >= 2:
        best = " ".join(w.capitalize() for w in best.split("-") if w)
    return best


def era_bucket(era: str) -> str:
    if not era or not era.isdigit():
        return "unknown"
    y = int(era)
    if y <= 2008:
        return "2004-2008 (Classic)"
    if y <= 2011:
        return "2009-2011 (Golden)"
    if y <= 2015:
        return "2012-2015 (Modern Classic)"
    if y <= 2019:
        return "2016-2019 (R15)"
    return "2020-2029 (Current)"


def classify_rows(rows: list[dict[str, Any]]) -> tuple[list[dict[str, Any]], dict[str, Any]]:
    """Group manifest rows into canonical game records and compute summary stats."""
    groups: dict[str, list[tuple[str, dict[str, Any], list[int], list[int], list[int]]]] = (
        collections.defaultdict(list)
    )

    for row in rows:
        raw_name = str(row.get("name") or "")
        item = str(row.get("item") or "")
        item_path = str(row.get("item_path") or "")

        # Curated titles win over raw filenames when harvester attaches them.
        esz = str(row.get("esz_title") or "").strip()
        ia_title = str(row.get("ia_title") or "").strip()
        if esz:
            clean_title, esz_pid, esz_iso, esz_uid = parse_esz_title(esz)
            title_source = clean_title
            if esz_pid is not None:
                row = {**row, "place_id_guess": row.get("place_id_guess") or esz_pid}
            if esz_iso:
                y = int(esz_iso[:4])
                if _is_valid_year(y):
                    row = {**row, "year": row.get("year") or y}
            creator_ids = [int(esz_uid)] if esz_uid and esz_uid.isdigit() else []
        elif ia_title:
            title_source = ia_title
            creator_ids = []
        else:
            title_source = raw_name
            creator_ids = []

        stripped = strip_title(title_source, item=item, item_path=item_path)
        key = normalize_key(stripped)

        place_ids, universe_ids = extract_ids(row)
        year = extract_year(row)
        vtag = extract_version_tag(row)
        uncopy = is_uncopylocked_variant(row)

        variant_rec: dict[str, Any] = {
            "name": raw_name,
            "year": year,
            "bytes": int(row.get("bytes") or 0),
            "kind": str(row.get("kind") or "unknown"),
            "version_tag": vtag,
            "item": item,
            "item_path": item_path,
            "url": str(row.get("url") or ""),
            "sha256": row.get("sha256"),
            "_uncopylocked": uncopy,
        }
        if creator_ids:
            variant_rec["creator_user_ids"] = creator_ids
        if row.get("download_error"):
            variant_rec["download_error"] = row["download_error"]
        if place_ids:
            variant_rec["place_id_guess"] = place_ids[0]

        groups[key].append((stripped, variant_rec, place_ids, universe_ids, creator_ids))

    games: list[dict[str, Any]] = []
    used_slugs: dict[str, int] = {}

    for key, entries in groups.items():
        display_title = choose_display_title([e[0] for e in entries])
        all_place_ids: set[int] = set()
        all_universe_ids: set[int] = set()
        all_creator_ids: set[int] = set()
        variants_internal: list[dict[str, Any]] = []
        has_uncopy = False

        for _, vrec, pids, uids, cids in entries:
            all_place_ids.update(pids)
            all_universe_ids.update(uids)
            all_creator_ids.update(cids)
            if vrec["_uncopylocked"]:
                has_uncopy = True
            variants_internal.append(vrec)

        # Sort variants most-recent first; primary is variants_internal[0].
        variants_internal.sort(key=variant_recency_key, reverse=True)

        # Era = earliest known year across variants (the game's origin era).
        known_years = [v["year"] for v in variants_internal if isinstance(v["year"], int)]
        era = str(min(known_years)) if known_years else "unknown"

        # Strip internal helper key before emitting.
        clean_variants: list[dict[str, Any]] = []
        for v in variants_internal:
            cv = {k: val for k, val in v.items() if not k.startswith("_")}
            clean_variants.append(cv)

        primary = dict(clean_variants[0])

        base_slug = make_canonical_id(key)
        if base_slug in used_slugs:
            used_slugs[base_slug] += 1
            slug = f"{base_slug}-{used_slugs[base_slug]}"
        else:
            used_slugs[base_slug] = 1
            slug = base_slug

        game_obj: dict[str, Any] = {
            "canonical_id": slug,
            "canonical_title": display_title,
            "era": era,
            "place_ids": sorted(all_place_ids),
            "universe_ids": sorted(all_universe_ids),
            "creator_user_ids": sorted(all_creator_ids),
            "variants": clean_variants,
            "primary": primary,
            "has_uncopylocked": has_uncopy,
            "variant_count": len(clean_variants),
        }
        games.append(game_obj)

    # Sort deterministically: most variants first, then alphabetical.
    games.sort(key=lambda g: (-g["variant_count"], g["canonical_title"].lower(), g["canonical_id"]))

    # Compute summary statistics
    era_hist: collections.Counter[str] = collections.Counter()
    bucket_hist: collections.Counter[str] = collections.Counter()
    multi_version = 0
    legacy_editions_total = 0
    uncopylocked_games = 0
    games_with_place_id = 0
    unique_place_ids: set[int] = set()

    for g in games:
        era_hist[g["era"]] += 1
        bucket_hist[era_bucket(g["era"])] += 1
        if g["variant_count"] >= 2:
            multi_version += 1
            legacy_editions_total += g["variant_count"] - 1
        if g["has_uncopylocked"]:
            uncopylocked_games += 1
        if g["place_ids"]:
            games_with_place_id += 1
            unique_place_ids.update(g["place_ids"])

    stats = {
        "total_rows": len(rows),
        "total_canonical_games": len(games),
        "games_with_legacy_editions": multi_version,
        "total_legacy_variants": legacy_editions_total,
        "games_with_uncopylocked": uncopylocked_games,
        "games_with_place_id": games_with_place_id,
        "unique_place_ids": len(unique_place_ids),
        "era_histogram": dict(sorted(era_hist.items())),
        "era_bucket_histogram": dict(sorted(bucket_hist.items())),
    }
    return games, stats


def load_manifest(path: Path) -> list[dict[str, Any]]:
    rows: list[dict[str, Any]] = []
    with path.open("r", encoding="utf-8") as fh:
        for lineno, line in enumerate(fh, 1):
            line = line.strip()
            if not line:
                continue
            try:
                rows.append(json.loads(line))
            except json.JSONDecodeError as exc:
                print(
                    f"warning: skipping malformed JSONL line {lineno} in {path}: {exc}",
                    file=sys.stderr,
                )
    return rows


def _md_escape(text: str) -> str:
    return text.replace("|", "\\|").replace("\n", " ").replace("\r", " ")


def render_report(games: list[dict[str, Any]], stats: dict[str, Any], manifest_path: Path) -> str:
    lines: list[str] = []
    lines.append("# Roblox Archive Classification & Legacy Editions")
    lines.append("")
    lines.append(
        "Canonical game grouping generated by `tools/rbx-archive/classify.py` "
        f"from `{manifest_path}` into `tools/rbx-archive/games.json`."
    )
    lines.append("")
    lines.append("## Summary Counts")
    lines.append("")
    lines.append("| Metric | Count |")
    lines.append("| --- | ---: |")
    lines.append(f"| Total manifest rows processed | {stats['total_rows']:,} |")
    lines.append(f"| **Total canonical games** | **{stats['total_canonical_games']:,}** |")
    lines.append(
        f"| **Games with >= 2 versions (legacy editions)** | **{stats['games_with_legacy_editions']:,}** |"
    )
    lines.append(f"| Total legacy edition variants (non-primary) | {stats['total_legacy_variants']:,} |")
    lines.append(
        f"| **Games with an `uncopylocked` variant** | **{stats['games_with_uncopylocked']:,}** |"
    )
    lines.append(f"| Games with recoverable `place_id` | {stats['games_with_place_id']:,} |")
    lines.append(f"| Unique recovered `place_id`s | {stats['unique_place_ids']:,} |")
    lines.append("")

    lines.append("## Histogram by Era (Bucket)")
    lines.append("")
    lines.append("| Era Bucket | Canonical Games | Share |")
    lines.append("| --- | ---: | ---: |")
    total = max(stats["total_canonical_games"], 1)
    bucket_order = [
        "2004-2008 (Classic)",
        "2009-2011 (Golden)",
        "2012-2015 (Modern Classic)",
        "2016-2019 (R15)",
        "2020-2029 (Current)",
        "unknown",
    ]
    for b in bucket_order:
        cnt = stats["era_bucket_histogram"].get(b, 0)
        if cnt > 0 or b == "unknown":
            lines.append(f"| {b} | {cnt:,} | {cnt * 100.0 / total:.2f}% |")
    lines.append("")

    lines.append("## Histogram by Era (Year)")
    lines.append("")
    lines.append("| Year | Canonical Games | Share |")
    lines.append("| --- | ---: | ---: |")
    for yr, cnt in sorted(
        stats["era_histogram"].items(),
        key=lambda kv: (kv[0] == "unknown", kv[0]),
    ):
        lines.append(f"| {yr} | {cnt:,} | {cnt * 100.0 / total:.2f}% |")
    lines.append("")

    def _append_top_table(heading: str, subset: list[dict[str, Any]]) -> None:
        lines.append(heading)
        lines.append("")
        lines.append(
            "| Rank | Canonical Title | Variants | Era | Primary Year | Uncopylocked | Place IDs | Legacy Years |"
        )
        lines.append("| ---: | --- | ---: | --- | --- | --- | --- | --- |")
        for idx, g in enumerate(subset, 1):
            pyear = str(g["primary"]["year"]) if g["primary"].get("year") else "unknown"
            uncopy = "yes" if g["has_uncopylocked"] else "no"
            pids = ", ".join(str(p) for p in g["place_ids"][:3])
            if len(g["place_ids"]) > 3:
                pids += f" (+{len(g['place_ids']) - 3})"
            if not pids:
                pids = "—"
            years_set = sorted({v["year"] for v in g["variants"] if isinstance(v.get("year"), int)})
            years_str = ", ".join(str(y) for y in years_set[:6])
            if len(years_set) > 6:
                years_str += f" … {years_set[-1]}"
            if not years_str:
                years_str = "—"
            lines.append(
                f"| {idx} | {_md_escape(g['canonical_title'])} | {g['variant_count']:,} | "
                f"{g['era']} | {pyear} | {uncopy} | {pids} | {years_str} |"
            )
        lines.append("")

    named_games = [g for g in games if not PLACEHOLDER_TITLE_RE.match(g["canonical_title"].strip())]
    _append_top_table(
        f"## Top {min(50, len(named_games))} Named Canonical Titles by Variant Count (Excluding Bulk Placeholders)",
        named_games[:50],
    )
    _append_top_table(
        f"## Top {min(50, len(games))} Canonical Titles by Variant Count (All, Including Bulk Placeholders)",
        games[:50],
    )

    lines.append("## Normalization & Primary Selection Rules")
    lines.append("")
    lines.append(
        "1. **Title normalization**: strips Roblox extensions (`.rbxl`/`.rbxlx`/`.rbxm`), "
        "leading `place <id>` / `<id> - ` prefixes, parenthetical/bracketed edition qualifiers "
        "(e.g. `(2008 version)`, `(2010 version, uncopylocked)`, `(very old version, late 2008)`, "
        "`[Alpha]`, `(Beta)`, `(Original)`, `(saveinstanced)`, `(Xmas 2008)`), and trailing "
        "version/archive suffixes (`v1`, `v2.1`, `reconstruction`, `leaked`, `stolen`, years), "
        "then folds NFKC/case/punctuation/whitespace for grouping while keeping a clean display title."
    )
    lines.append(
        "2. **Primary selection**: picks the most recent variant by `(year, numeric version_tag, "
        "release stage, month/season hint, no download_error, uncopylocked, bytes)` and preserves "
        "every other variant in `variants[]` as a legacy edition."
    )
    lines.append(
        "3. **ID recovery**: extracts `place_ids` from `place_id_guess`, `roblox-place-<id>` "
        "item names, `place <id> ...` prefixes, URL patterns, and non-year leading IDs; "
        "extracts `universe_ids` when explicitly tagged."
    )
    lines.append("")
    lines.append("## Reproducing")
    lines.append("")
    lines.append("```bash")
    lines.append("python3 tools/rbx-archive/classify.py --self-test")
    lines.append("python3 tools/rbx-archive/classify.py")
    lines.append("```")
    lines.append("")
    return "\n".join(lines)


class _ClassifierTests(unittest.TestCase):
    def test_strip_title_variants(self) -> None:
        cases = [
            ("Natural Disaster Survival (2008 version).rbxl", "Natural Disaster Survival"),
            ("Natural Disaster Survival (2010 version, uncopylocked).rbxlx", "Natural Disaster Survival"),
            ("Natural Disaster Survival v2.1.rbxl", "Natural Disaster Survival"),
            ("Natural Disaster Survival [Alpha].rbxl", "Natural Disaster Survival"),
            ("Natural Disaster Survival (Beta).rbxl", "Natural Disaster Survival"),
            ("Natural Disaster Survival (Original).rbxl", "Natural Disaster Survival"),
            ("Natural Disaster Survival (very old version, late 2008).rbxl", "Natural Disaster Survival"),
            ("Natural Disaster Survival (saveinstanced).rbxl", "Natural Disaster Survival"),
            ("Natural Disaster Survival (Xmas 2008).rbxl", "Natural Disaster Survival"),
            ("Natural Disaster Survival reconstruction.rbxl", "Natural Disaster Survival"),
            ("Natural Disaster Survival leaked.rbxl", "Natural Disaster Survival"),
            ("Natural Disaster Survival stolen.rbxl", "Natural Disaster Survival"),
            ("place 132247642420063 BlockSpin New Players.rbxlx", "BlockSpin New Players"),
            ("1818 - Crossroads (2007).rbxl", "Crossroads"),
            ("Murder Mystery 2 (leaked).rbxlx", "Murder Mystery 2"),
            ("Sword Fights on the Heights IV (2008 version, uncopylocked).rbxl", "Sword Fights on the Heights IV"),
            ("(UNCOPYLOCKED)Escape BOB Obby!.rbxl", "Escape BOB Obby!"),
            ("(1) Face your fears - Haunted hotel (uncopylocked.rbxl", "Face your fears - Haunted hotel"),
            ("Blox Attorney LEGACY - 2010 ver..rbxl", "Blox Attorney"),
            ("Welcome to the Neighborhood of Robloxia v.4.rbxl", "Welcome to the Neighborhood of Robloxia"),
        ]
        for raw, expected in cases:
            self.assertEqual(strip_title(raw), expected, f"failed on {raw!r}")

    def test_place_id_not_mistaken_for_year(self) -> None:
        self.assertIsNone(extract_year({
            "name": "place 2009 Content Deleted.rbxlx",
            "item": "roblox-rbxlx-bulk-archive",
            "item_path": "place 2009 Content Deleted.rbxlx",
            "year": 2009,
            "place_id_guess": 2009,
        }))

    def test_curated_title_fields(self) -> None:
        rows = [
            {
                "item": "roblox-place-108026644740814",
                "item_path": "place",
                "name": "place",
                "ia_title": "Keki Cutecore House",
                "bytes": 1000,
                "kind": "saveinstance",
                "year": None,
                "version_tag": None,
                "place_id_guess": 108026644740814,
                "url": "https://archive.org/download/roblox-place-108026644740814/place",
                "sha256": None,
            },
            {
                "item": "eszs-roblox-place-archive-v-2.4.3",
                "item_path": "2008/1818.rbxl",
                "name": "1818.rbxl",
                "esz_title": "Crossroads (2008 version)",
                "bytes": 2000,
                "kind": "classic",
                "year": 2008,
                "version_tag": "2008 version",
                "place_id_guess": 1818,
                "url": "",
                "sha256": "abc",
            },
        ]
        games, _ = classify_rows(rows)
        titles = {g["canonical_title"]: g["place_ids"] for g in games}
        self.assertEqual(titles["Keki Cutecore House"], [108026644740814])
        self.assertEqual(titles["Crossroads"], [1818])

    def test_place_and_universe_id_extraction(self) -> None:
        pids, uids = extract_ids({
            "name": "place 132247642420063 BlockSpin New Players.rbxlx",
            "item": "roblox-rbxlx-bulk-archive",
            "item_path": "place 132247642420063 BlockSpin New Players.rbxlx",
        })
        self.assertEqual(pids, [132247642420063])
        self.assertEqual(uids, [])

        pids2, uids2 = extract_ids({
            "name": "Keki Cutecore House",
            "item": "roblox-place-108026644740814",
            "item_path": "place",
            "place_id_guess": None,
        })
        self.assertEqual(pids2, [108026644740814])
        self.assertEqual(uids2, [])

        pids3, uids3 = extract_ids({
            "name": "Crossroads (universe 13058).rbxl",
            "item": "eszs-roblox-place-archive-v-2.4.3",
            "item_path": "2008/1818 - Crossroads (universe 13058).rbxl",
            "place_id_guess": 1818,
        })
        self.assertEqual(pids3, [1818])
        self.assertEqual(uids3, [13058])

    def test_grouping_and_primary_selection(self) -> None:
        fixture = [
            {
                "item": "eszs-roblox-place-archive-v-2.4.3",
                "item_path": "2008/Crossroads (2008 version).rbxl",
                "name": "Crossroads (2008 version).rbxl",
                "bytes": 120000,
                "kind": "classic",
                "year": 2008,
                "version_tag": "2008 version",
                "place_id_guess": 1818,
                "url": "https://archive.org/download/eszs/Crossroads2008.rbxl",
                "sha256": "aaa",
            },
            {
                "item": "roblox-rbxlx-bulk-archive",
                "item_path": "Crossroads (2010 version, uncopylocked).rbxl",
                "name": "Crossroads (2010 version, uncopylocked).rbxl",
                "bytes": 150000,
                "kind": "uncopylocked",
                "year": 2010,
                "version_tag": "2010 version",
                "place_id_guess": None,
                "url": "https://archive.org/download/bulk/Crossroads2010.rbxl",
                "sha256": "bbb",
            },
            {
                "item": "roblox-rbxlx-bulk-archive",
                "item_path": "Crossroads v2.1 (2010).rbxl",
                "name": "Crossroads v2.1 (2010).rbxl",
                "bytes": 155000,
                "kind": "versioned",
                "year": 2010,
                "version_tag": "v2.1",
                "place_id_guess": None,
                "url": "https://archive.org/download/bulk/Crossroads2010v21.rbxl",
                "sha256": "ccc",
            },
            {
                "item": "roblox-rbxlx-bulk-archive",
                "item_path": "Crossroads v1.5 (2010).rbxl",
                "name": "Crossroads v1.5 (2010).rbxl",
                "bytes": 154000,
                "kind": "versioned",
                "year": 2010,
                "version_tag": "v1.5",
                "place_id_guess": None,
                "url": "https://archive.org/download/bulk/Crossroads2010v15.rbxl",
                "sha256": "ddd",
            },
            {
                "item": "roblox-rbxlx-bulk-archive",
                "item_path": "place 132247642420063 BlockSpin New Players.rbxlx",
                "name": "place 132247642420063 BlockSpin New Players.rbxlx",
                "bytes": 5000000,
                "kind": "saveinstance",
                "year": 2024,
                "version_tag": "",
                "place_id_guess": None,
                "url": "https://archive.org/download/bulk/blockspin.rbxlx",
                "sha256": "eee",
            },
        ]

        games, stats = classify_rows(fixture)
        self.assertEqual(stats["total_canonical_games"], 2)
        self.assertEqual(stats["games_with_legacy_editions"], 1)
        self.assertEqual(stats["games_with_uncopylocked"], 1)
        self.assertEqual(stats["games_with_place_id"], 2)

        crossroads = games[0]
        self.assertEqual(crossroads["canonical_title"], "Crossroads")
        self.assertEqual(crossroads["variant_count"], 4)
        self.assertEqual(crossroads["era"], "2008")
        self.assertEqual(crossroads["primary"]["name"], "Crossroads v2.1 (2010).rbxl")
        self.assertTrue(crossroads["has_uncopylocked"])
        self.assertEqual(crossroads["place_ids"], [1818])

        blockspin = games[1]
        self.assertEqual(blockspin["canonical_title"], "BlockSpin New Players")
        self.assertEqual(blockspin["place_ids"], [132247642420063])
        self.assertFalse(blockspin["has_uncopylocked"])

        # End-to-end JSON + markdown report write check in a temp directory
        with tempfile.TemporaryDirectory() as td:
            mpath = Path(td) / "manifest.jsonl"
            mpath.write_text("\n".join(json.dumps(r) for r in fixture) + "\n", encoding="utf-8")
            loaded = load_manifest(mpath)
            self.assertEqual(len(loaded), len(fixture))
            md = render_report(games, stats, mpath)
            self.assertIn("Crossroads", md)
            self.assertIn("BlockSpin New Players", md)
            self.assertIn("132247642420063", md)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Classify Roblox archive manifest into canonical games.")
    parser.add_argument("--manifest", type=Path, default=DEFAULT_MANIFEST, help="Input manifest.jsonl path")
    parser.add_argument("--output", type=Path, default=DEFAULT_GAMES_JSON, help="Output games.json path")
    parser.add_argument("--doc", type=Path, default=DEFAULT_DOC, help="Output markdown report path")
    parser.add_argument("--self-test", action="store_true", help="Run built-in unit tests and exit")
    args = parser.parse_args(argv)

    if args.self_test:
        suite = unittest.defaultTestLoader.loadTestsFromTestCase(_ClassifierTests)
        result = unittest.TextTestRunner(verbosity=2).run(suite)
        return 0 if result.wasSuccessful() else 1

    if not args.manifest.exists():
        print(f"error: manifest not found: {args.manifest}", file=sys.stderr)
        return 2

    rows = load_manifest(args.manifest)
    games, stats = classify_rows(rows)

    args.output.parent.mkdir(parents=True, exist_ok=True)
    tmp_out = args.output.with_suffix(args.output.suffix + ".tmp")
    with tmp_out.open("w", encoding="utf-8") as fh:
        json.dump(games, fh, indent=2, ensure_ascii=False)
        fh.write("\n")
    tmp_out.replace(args.output)

    args.doc.parent.mkdir(parents=True, exist_ok=True)
    report = render_report(games, stats, args.manifest)
    args.doc.write_text(report, encoding="utf-8")

    print(
        f"Classified {stats['total_rows']:,} rows -> "
        f"{stats['total_canonical_games']:,} canonical games "
        f"({stats['games_with_legacy_editions']:,} with >=2 versions, "
        f"{stats['games_with_uncopylocked']:,} uncopylocked, "
        f"{stats['games_with_place_id']:,} with place_id)."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
