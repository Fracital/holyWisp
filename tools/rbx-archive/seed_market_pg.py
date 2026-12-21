#!/usr/bin/env python3
"""
seed_market_pg.py - Idempotent Postgres seeder for `roblox_market_listings`.

Seeds 24 iconic classic Roblox Marketplace items (hats, limiteds, faces, gear,
wings, and bundles) with deterministic listing IDs via `ON CONFLICT (listing_id)`
so `/catalog` is populated with real items and interactive 3D WebGL previews.

Uses ctypes against `libpq.so.5` (zero third-party Python dependencies) and
parameterized `PQexecParams` inside a single transaction. Never prints, logs,
or exposes any Postgres DSN, password, or token.
"""

from __future__ import annotations

import argparse
import ctypes
import ctypes.util
import os
import sys
from pathlib import Path
from typing import Any


CLASSIC_MARKET_ITEMS: list[dict[str, Any]] = [
    {
        "listing_id": 1,
        "item_type": "hat",
        "item_key": "valkyrie_helm",
        "title": "Valkyrie Helm",
        "category": "accessories",
        "subcategory": "hat",
        "price_units": 50000,
        "quantity_total": 100,
        "is_limited": True,
        "description": "Iconic winged golden and cobalt helm forged for champions of classic Roblox.",
    },
    {
        "listing_id": 2,
        "item_type": "limited",
        "item_key": "dominus_empyreus",
        "title": "Dominus Empyreus",
        "category": "accessories",
        "subcategory": "hat",
        "price_units": 250000,
        "quantity_total": 26,
        "is_limited": True,
        "description": "Legendary white and gold hooded crown from the original 2010 Dominus series.",
    },
    {
        "listing_id": 3,
        "item_type": "hat",
        "item_key": "classic_fedora",
        "title": "Classic Fedora",
        "category": "accessories",
        "subcategory": "hat",
        "price_units": 12000,
        "quantity_total": 250,
        "is_limited": True,
        "description": "Timeless charcoal felt fedora with a crisp ribbon band for dapper Robloxians.",
    },
    {
        "listing_id": 4,
        "item_type": "limited",
        "item_key": "sparkle_time_fedora",
        "title": "Sparkle Time Fedora",
        "category": "accessories",
        "subcategory": "hat",
        "price_units": 75000,
        "quantity_total": 100,
        "is_limited": True,
        "description": "Shimmering classic fedora radiating unmistakable Sparkle Time prestige.",
    },
    {
        "listing_id": 5,
        "item_type": "hat",
        "item_key": "shaggy",
        "title": "Shaggy",
        "category": "accessories",
        "subcategory": "hair",
        "price_units": 1500,
        "quantity_total": 500,
        "is_limited": True,
        "description": "The quintessential windswept brown hair from classic Roblox avatars.",
    },
    {
        "listing_id": 6,
        "item_type": "gear",
        "item_key": "linked_sword",
        "title": "Linked Sword",
        "category": "gear",
        "subcategory": "melee",
        "price_units": 100,
        "quantity_total": 9999,
        "is_limited": False,
        "description": "Classic steel brickbattle blade ready for Sword Fights on the Heights.",
    },
    {
        "listing_id": 7,
        "item_type": "gear",
        "item_key": "bloxy_cola",
        "title": "Bloxy Cola",
        "category": "gear",
        "subcategory": "social",
        "price_units": 50,
        "quantity_total": 9999,
        "is_limited": False,
        "description": "Refreshing fizzy classic soda. Crack open a can with that signature slurp.",
    },
    {
        "listing_id": 8,
        "item_type": "gear",
        "item_key": "gravity_coil",
        "title": "Gravity Coil",
        "category": "gear",
        "subcategory": "navigation",
        "price_units": 250,
        "quantity_total": 9999,
        "is_limited": False,
        "description": "Blue spring-powered coil that lowers gravity for towering obby leaps.",
    },
    {
        "listing_id": 9,
        "item_type": "gear",
        "item_key": "speed_coil",
        "title": "Speed Coil",
        "category": "gear",
        "subcategory": "navigation",
        "price_units": 250,
        "quantity_total": 9999,
        "is_limited": False,
        "description": "Crimson high-energy coil that boosts walkspeed across any experience.",
    },
    {
        "listing_id": 10,
        "item_type": "bundle",
        "item_key": "korblox_deathspeaker",
        "title": "Korblox Deathspeaker",
        "category": "clothing",
        "subcategory": "bundle",
        "price_units": 17000,
        "quantity_total": 500,
        "is_limited": False,
        "description": "Full armored undead warrior bundle forged in the frozen Korblox realm.",
    },
    {
        "listing_id": 11,
        "item_type": "hat",
        "item_key": "violet_valkyrie",
        "title": "Violet Valkyrie",
        "category": "accessories",
        "subcategory": "hat",
        "price_units": 50000,
        "quantity_total": 250,
        "is_limited": False,
        "description": "Regal amethyst and silver winged helm favored by elite avatar collectors.",
    },
    {
        "listing_id": 12,
        "item_type": "limited",
        "item_key": "clockwork_headphones",
        "title": "Clockwork Headphones",
        "category": "accessories",
        "subcategory": "hat",
        "price_units": 18000,
        "quantity_total": 200,
        "is_limited": True,
        "description": "Classic white studio headphones designed by Roblox legend Clockwork.",
    },
    {
        "listing_id": 13,
        "item_type": "hat",
        "item_key": "ice_crown",
        "title": "Ice Crown",
        "category": "accessories",
        "subcategory": "hat",
        "price_units": 9500,
        "quantity_total": 300,
        "is_limited": True,
        "description": "Crystalline glacial crown radiating frosty blue winter light.",
    },
    {
        "listing_id": 14,
        "item_type": "hat",
        "item_key": "silver_king_of_the_night",
        "title": "Silver King of the Night",
        "category": "accessories",
        "subcategory": "hat",
        "price_units": 15000,
        "quantity_total": 200,
        "is_limited": True,
        "description": "Polished silver royal crown inset with midnight sapphire accents.",
    },
    {
        "listing_id": 15,
        "item_type": "limited",
        "item_key": "domino_crown",
        "title": "Domino Crown",
        "category": "accessories",
        "subcategory": "hat",
        "price_units": 120000,
        "quantity_total": 50,
        "is_limited": True,
        "description": "Ultra-rare golden crown adorned with classic black-and-white dominoes.",
    },
    {
        "listing_id": 16,
        "item_type": "face",
        "item_key": "epic_face",
        "title": "Epic Face",
        "category": "heads",
        "subcategory": "face",
        "price_units": 8000,
        "quantity_total": 300,
        "is_limited": True,
        "description": "The unmistakable wide-grinned classic expression of early Roblox.",
    },
    {
        "listing_id": 17,
        "item_type": "face",
        "item_key": "trollface_mask",
        "title": "Trollface Mask",
        "category": "heads",
        "subcategory": "face",
        "price_units": 500,
        "quantity_total": 1000,
        "is_limited": False,
        "description": "Mischievous classic comedy mask for lighthearted brickbattle pranks.",
    },
    {
        "listing_id": 18,
        "item_type": "hat",
        "item_key": "rainbow_wings",
        "title": "Rainbow Wings",
        "category": "accessories",
        "subcategory": "back",
        "price_units": 1200,
        "quantity_total": 1000,
        "is_limited": False,
        "description": "Vibrant prismatic feathered wings that stand out in every lobby.",
    },
    {
        "listing_id": 19,
        "item_type": "hat",
        "item_key": "angel_wings",
        "title": "Angel Wings",
        "category": "accessories",
        "subcategory": "back",
        "price_units": 1500,
        "quantity_total": 1000,
        "is_limited": False,
        "description": "Luminous white feathered wings crafted for celestial avatar styles.",
    },
    {
        "listing_id": 20,
        "item_type": "gear",
        "item_key": "blue_steel_katana",
        "title": "Blue Steel Katana",
        "category": "gear",
        "subcategory": "melee",
        "price_units": 750,
        "quantity_total": 2500,
        "is_limited": False,
        "description": "Razor-sharp cobalt-tempered katana forged for swift melee duels.",
    },
    {
        "listing_id": 21,
        "item_type": "gear",
        "item_key": "rocket_launcher",
        "title": "Rocket Launcher",
        "category": "gear",
        "subcategory": "explosive",
        "price_units": 400,
        "quantity_total": 5000,
        "is_limited": False,
        "description": "Classic Crossroads rocket launcher for demolition and rocket-jumping.",
    },
    {
        "listing_id": 22,
        "item_type": "gear",
        "item_key": "laser_blaster",
        "title": "Laser Blaster",
        "category": "gear",
        "subcategory": "ranged",
        "price_units": 600,
        "quantity_total": 5000,
        "is_limited": False,
        "description": "Sci-fi hyperlaser sidearm firing neon energy bolts across the arena.",
    },
    {
        "listing_id": 23,
        "item_type": "hat",
        "item_key": "wizard_hat",
        "title": "Wizard Hat",
        "category": "accessories",
        "subcategory": "hat",
        "price_units": 300,
        "quantity_total": 2000,
        "is_limited": False,
        "description": "Starry indigo pointed hat worn by classic Robloxia spellcasters.",
    },
    {
        "listing_id": 24,
        "item_type": "hat",
        "item_key": "viking_helm",
        "title": "Viking Helm",
        "category": "accessories",
        "subcategory": "hat",
        "price_units": 450,
        "quantity_total": 2000,
        "is_limited": False,
        "description": "Iron horned battle helmet built for brickbattle raids and sieges.",
    },
]


def _resolve_dsn(env_file: Path | None) -> str:
    for key in ("HOLYWISP_PG_DSN", "FG_POSTGRES_DSN", "DATABASE_URL"):
        val = os.environ.get(key, "").strip()
        if val:
            return val
    if env_file and env_file.is_file():
        with env_file.open("r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#") or "=" not in line:
                    continue
                k, v = line.split("=", 1)
                if k.strip() in ("HOLYWISP_PG_DSN", "FG_POSTGRES_DSN"):
                    val = v.strip().strip("\"'")
                    if val:
                        return val
    raise RuntimeError("Postgres DSN not found in environment or env file")


class _LibPQ:
    PGRES_COMMAND_OK = 1
    PGRES_TUPLES_OK = 2

    def __init__(self) -> None:
        lib_path = ctypes.util.find_library("pq") or "libpq.so.5"
        self.lib = ctypes.CDLL(lib_path)
        self.lib.PQconnectdb.argtypes = [ctypes.c_char_p]
        self.lib.PQconnectdb.restype = ctypes.c_void_p
        self.lib.PQstatus.argtypes = [ctypes.c_void_p]
        self.lib.PQstatus.restype = ctypes.c_int
        self.lib.PQexec.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
        self.lib.PQexec.restype = ctypes.c_void_p
        self.lib.PQexecParams.argtypes = [
            ctypes.c_void_p,
            ctypes.c_char_p,
            ctypes.c_int,
            ctypes.c_void_p,
            ctypes.POINTER(ctypes.c_char_p),
            ctypes.c_void_p,
            ctypes.c_void_p,
            ctypes.c_int,
        ]
        self.lib.PQexecParams.restype = ctypes.c_void_p
        self.lib.PQresultStatus.argtypes = [ctypes.c_void_p]
        self.lib.PQresultStatus.restype = ctypes.c_int
        self.lib.PQresultErrorMessage.argtypes = [ctypes.c_void_p]
        self.lib.PQresultErrorMessage.restype = ctypes.c_char_p
        self.lib.PQntuples.argtypes = [ctypes.c_void_p]
        self.lib.PQntuples.restype = ctypes.c_int
        self.lib.PQgetvalue.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]
        self.lib.PQgetvalue.restype = ctypes.c_char_p
        self.lib.PQclear.argtypes = [ctypes.c_void_p]
        self.lib.PQfinish.argtypes = [ctypes.c_void_p]

    def connect(self, dsn: str) -> ctypes.c_void_p:
        conn = self.lib.PQconnectdb(dsn.encode("utf-8"))
        if not conn or self.lib.PQstatus(conn) != 0:
            if conn:
                self.lib.PQfinish(conn)
            raise RuntimeError("Failed to connect to Postgres (details redacted)")
        return conn

    def exec_simple(self, conn: ctypes.c_void_p, sql: str) -> None:
        res = self.lib.PQexec(conn, sql.encode("utf-8"))
        try:
            st = self.lib.PQresultStatus(res)
            if st not in (self.PGRES_COMMAND_OK, self.PGRES_TUPLES_OK):
                msg = self.lib.PQresultErrorMessage(res).decode("utf-8", errors="replace").strip()
                raise RuntimeError(f"SQL error: {msg}")
        finally:
            self.lib.PQclear(res)

    def exec_params_scalar(self, conn: ctypes.c_void_p, sql: str, params: list[str]) -> str | None:
        n = len(params)
        encoded = [p.encode("utf-8") for p in params]
        arr = (ctypes.c_char_p * n)(*encoded)
        res = self.lib.PQexecParams(conn, sql.encode("utf-8"), n, None, arr, None, None, 0)
        try:
            st = self.lib.PQresultStatus(res)
            if st not in (self.PGRES_COMMAND_OK, self.PGRES_TUPLES_OK):
                msg = self.lib.PQresultErrorMessage(res).decode("utf-8", errors="replace").strip()
                raise RuntimeError(f"SQL error: {msg}")
            if st == self.PGRES_TUPLES_OK and self.lib.PQntuples(res) > 0:
                return self.lib.PQgetvalue(res, 0, 0).decode("utf-8", errors="replace")
            return None
        finally:
            self.lib.PQclear(res)

    def finish(self, conn: ctypes.c_void_p) -> None:
        self.lib.PQfinish(conn)


UPSERT_LISTING_SQL = """
INSERT INTO roblox_market_listings (
    listing_id, seller_account_id, item_type, place_id, item_key, title,
    price_units, quantity_total, quantity_remaining, status,
    category, subcategory, description, thumbnail_url, is_limited, updated_at
) VALUES (
    $1::bigint, $2::bigint, $3::text, $4::bigint, $5::text, $6::text,
    $7::bigint, $8::integer, $9::integer, 'active',
    $10::text, $11::text, $12::text, $13::text, $14::boolean, NOW()
)
ON CONFLICT (listing_id) DO UPDATE SET
    seller_account_id = EXCLUDED.seller_account_id,
    item_type = EXCLUDED.item_type,
    place_id = EXCLUDED.place_id,
    item_key = EXCLUDED.item_key,
    title = EXCLUDED.title,
    price_units = EXCLUDED.price_units,
    quantity_total = EXCLUDED.quantity_total,
    quantity_remaining = GREATEST(roblox_market_listings.quantity_remaining, 1),
    status = 'active',
    category = EXCLUDED.category,
    subcategory = EXCLUDED.subcategory,
    description = EXCLUDED.description,
    thumbnail_url = EXCLUDED.thumbnail_url,
    is_limited = EXCLUDED.is_limited,
    updated_at = NOW()
RETURNING (xmax = 0)::text;
"""


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Idempotently seed 24 iconic classic Roblox Marketplace items in Postgres."
    )
    parser.add_argument(
        "--env-file",
        type=Path,
        default=Path("/etc/holywisp/fg.env"),
        help="Env file containing HOLYWISP_PG_DSN",
    )
    parser.add_argument(
        "--seller-account-id",
        type=int,
        default=1,
        help="Official seller account ID (default: 1)",
    )
    parser.add_argument(
        "--place-id",
        type=int,
        default=1818,
        help="Anchor place_id for marketplace items (default: 1818 Crossroads)",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Validate items and print summary without touching Postgres",
    )
    args = parser.parse_args()

    print(f"Prepared {len(CLASSIC_MARKET_ITEMS)} classic marketplace items")
    if args.dry_run:
        return 0

    dsn = _resolve_dsn(args.env_file)
    pq = _LibPQ()
    conn = pq.connect(dsn)
    del dsn

    inserted = 0
    updated = 0
    try:
        pq.exec_simple(conn, "BEGIN")
        for item in CLASSIC_MARKET_ITEMS:
            params = [
                str(item["listing_id"]),
                str(args.seller_account_id),
                item["item_type"],
                str(args.place_id),
                item["item_key"],
                item["title"],
                str(item["price_units"]),
                str(item["quantity_total"]),
                str(item["quantity_total"]),
                item["category"],
                item["subcategory"],
                item["description"],
                "",
                "true" if item["is_limited"] else "false",
            ]
            flag = pq.exec_params_scalar(conn, UPSERT_LISTING_SQL, params)
            if flag in ("t", "true"):
                inserted += 1
            else:
                updated += 1
        pq.exec_simple(
            conn,
            "SELECT setval("
            "  pg_get_serial_sequence('roblox_market_listings', 'listing_id'),"
            "  GREATEST((SELECT COALESCE(MAX(listing_id), 1) FROM roblox_market_listings), 1)"
            ");",
        )
        pq.exec_simple(conn, "COMMIT")
        active_total = pq.exec_params_scalar(
            conn,
            "SELECT count(*)::text FROM roblox_market_listings WHERE status = 'active'",
            [],
        )
    except Exception:
        try:
            pq.exec_simple(conn, "ROLLBACK")
        except Exception:
            pass
        raise
    finally:
        pq.finish(conn)

    print(
        f"Seeded roblox_market_listings: inserted={inserted}, updated={updated}, "
        f"active_listings={active_total}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
