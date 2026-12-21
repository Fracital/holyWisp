# Roblox Catalog and Market (`roblox_catalog`, `roblox_market`)

First-party holyWisp app modules (`hw_app_module`, ABI v1 in `include/holywisp/app.h:170-187`) backed by the shared host Postgres pool (`host->pg`, implemented in `src/server/app_pools.c:498-547`).

Files:
- `src/apps/roblox_catalog.h`, `src/apps/roblox_catalog.c`: public browse and search API over Roblox places and games (`/roblox/catalog`).
- `src/apps/roblox_market.h`, `src/apps/roblox_market.c`: listings, balances, ownership, and idempotent double-entry trade ledger (`/roblox/market`).

## Integration Boundaries

- **Account sessions (`roblox-accounts`)**: `src/apps/roblox_market.h:14` includes `include/holywisp/roblox_session.h`, which defines `hw_roblox_account_session` and `hw_roblox_session_lookup_fn`. `roblox-accounts` may register `hw_roblox_accounts_lookup_session` at startup via `hw_roblox_market_set_session_lookup()` and `hw_roblox_catalog_set_session_lookup()`. Without an explicit registration, both modules fall back to `hw_roblox_market_default_session_lookup()` (`src/apps/roblox_market.c`), which hashes the `hw_roblox_sid` cookie (or `Authorization: Bearer <token>`) with SHA-256 (`include/holywisp/sha256.h:32`) and queries `roblox_sessions (session_id, account_id, username, token_hash, is_admin, expires_at, revoked_at)` where `expires_at` and `revoked_at` are Unix epoch `BIGINT` seconds (`expires_at > EXTRACT(EPOCH FROM NOW())::bigint`). Unauthenticated requests to protected routes return `401 {"error":"not signed in"}`. Neither module reads `.ROBLOSECURITY`.
- **Rooms (`rcc-rooms`)**: catalog entries carry `placeId` (`BIGINT`), `placeFile` (the `.rbxl` filename passed to `POST /rcc/rooms`), and `roomJoinPath` (default `/rcc/rooms`, configurable via `use roblox_catalog <rooms_base>;`).
- **Registry parity (`pm-catalog`)**: `placeId` is the shared positive 64-bit key across `roblox_catalog`, `roblox_market`, `rcc_rooms`, and registry package metadata.
- **STomp thumbnails (`roblox-web`)**: both modules talk only to Postgres. Entry `thumbnail` values are restricted to `/stomp/thumb/...` or `https://thumbnails.rbxcdn.com/...` (`src/apps/roblox_catalog.c:192-199`).

---

## Catalog API (`roblox_catalog`, mount `/roblox/catalog`)

All responses use `Content-Type: application/json; charset=utf-8`. Request bodies are capped at 64 KiB (`HW_ROBLOX_CATALOG_MAX_BODY`, `src/apps/roblox_catalog.h:24`). Page sizes are bounded to `[1, 100]` with default `20`.

### `GET /roblox/catalog/health`

Request:
```http
GET /roblox/catalog/health HTTP/1.1
Host: roblox.int.eli.gift
```

Response (`200 OK`):
```json
{"ok":true,"module":"roblox_catalog","pg":true,"schemaReady":true}
```

### `GET /roblox/catalog/entries` (alias `GET /roblox/catalog`)

Query parameters:
- `sort`: `curated` (default), `popular`, or `updated`
- `limit`: integer in `1..100` (default `20`)
- `cursor`: opaque keyset cursor returned as `nextCursor` (`curated_rank|popularity_score|place_id` for `curated`, `popularity_score|updated_at_iso|place_id` for `popular`, `updated_at_iso|place_id` for `updated`)
- `tag`: optional lowercase tag (`[a-z0-9_-]`, max 32 bytes)

Request:
```http
GET /roblox/catalog/entries?sort=curated&limit=2 HTTP/1.1
Host: roblox.int.eli.gift
```

Response (`200 OK`):
```json
{
  "sort": "curated",
  "limit": 2,
  "entries": [
    {
      "placeId": 1818,
      "slug": "classic-baseplate",
      "placeFile": "Baseplate.rbxl",
      "title": "Classic Baseplate",
      "description": "Default starter place for RCC rooms",
      "thumbnail": "/stomp/thumb/v1/gameicons/1818.png",
      "tags": ["sandbox", "starter"],
      "author": {"accountId": 101, "username": "builder"},
      "curatedRank": 100,
      "popularityScore": 4200,
      "activePlayers": 12,
      "activeRooms": 2,
      "roomJoinPath": "/rcc/rooms",
      "updatedAt": "2026-12-20T05:33:27Z",
      "createdAt": "2026-12-20T05:33:27Z"
    }
  ],
  "hasMore": false,
  "nextCursor": null
}
```

### `GET /roblox/catalog/search`

Query parameters:
- `q`: search text (max 128 bytes; matches full-text `search_vec` and `title_lower` prefix)
- `tag`: optional tag filter (`[a-z0-9_-]`)
- `sort`: `relevance` (default when `q` is set), `curated`, or `popular`
- `limit`: integer in `1..100` (default `20`)
- `offset`: bounded integer in `0..1000` (default `0`)

At least one of `q` or `tag` is required (`400` otherwise).

Request:
```http
GET /roblox/catalog/search?q=baseplate&tag=sandbox&limit=10 HTTP/1.1
Host: roblox.int.eli.gift
```

Response (`200 OK`):
```json
{
  "limit": 10,
  "offset": 0,
  "entries": [
    {
      "placeId": 1818,
      "slug": "classic-baseplate",
      "placeFile": "Baseplate.rbxl",
      "title": "Classic Baseplate",
      "description": "Default starter place for RCC rooms",
      "thumbnail": "/stomp/thumb/v1/gameicons/1818.png",
      "tags": ["sandbox", "starter"],
      "author": {"accountId": 101, "username": "builder"},
      "curatedRank": 100,
      "popularityScore": 0,
      "activePlayers": 0,
      "activeRooms": 0,
      "roomJoinPath": "/rcc/rooms",
      "updatedAt": "2026-12-20T05:33:27Z",
      "createdAt": "2026-12-20T05:33:27Z"
    }
  ],
  "hasMore": false
}
```

### `GET /roblox/catalog/entries/<placeId>`

Request:
```http
GET /roblox/catalog/entries/1818 HTTP/1.1
Host: roblox.int.eli.gift
```

Response (`200 OK` or `404 {"error":"catalog entry not found"}`):
```json
{
  "placeId": 1818,
  "slug": "classic-baseplate",
  "placeFile": "Baseplate.rbxl",
  "title": "Classic Baseplate",
  "description": "Default starter place for RCC rooms",
  "thumbnail": "/stomp/thumb/v1/gameicons/1818.png",
  "tags": ["sandbox", "starter"],
  "author": {"accountId": 101, "username": "builder"},
  "curatedRank": 100,
  "popularityScore": 0,
  "activePlayers": 0,
  "activeRooms": 0,
  "roomJoinPath": "/rcc/rooms",
  "updatedAt": "2026-12-20T05:33:27Z",
  "createdAt": "2026-12-20T05:33:27Z"
}
```

### `POST /roblox/catalog/entries` (authenticated)

Creates or updates an entry owned by the authenticated `account_id`. Only admin sessions may set `curatedRank`.

Request:
```http
POST /roblox/catalog/entries HTTP/1.1
Host: roblox.int.eli.gift
Cookie: hw_roblox_sid=<session-token>
Content-Type: application/json

{
  "placeId": 1818,
  "slug": "classic-baseplate",
  "placeFile": "Baseplate.rbxl",
  "title": "Classic Baseplate",
  "description": "Default starter place for RCC rooms",
  "thumbnail": "/stomp/thumb/v1/gameicons/1818.png",
  "tags": ["sandbox", "starter"],
  "curatedRank": 100
}
```

Response (`201 Created`, or `401` unauthenticated, `403` non-owner, `409` slug conflict):
```json
{
  "placeId": 1818,
  "slug": "classic-baseplate",
  "placeFile": "Baseplate.rbxl",
  "title": "Classic Baseplate",
  "description": "Default starter place for RCC rooms",
  "thumbnail": "/stomp/thumb/v1/gameicons/1818.png",
  "tags": ["sandbox", "starter"],
  "author": {"accountId": 101, "username": "builder"},
  "curatedRank": 100,
  "popularityScore": 0,
  "activePlayers": 0,
  "activeRooms": 0,
  "roomJoinPath": "/rcc/rooms",
  "updatedAt": "2026-12-20T05:33:27Z",
  "createdAt": "2026-12-20T05:33:27Z"
}
```

---

## Market API (`roblox_market`, mount `/roblox/market`)

Currency values (`priceUnits`, `totalPriceUnits`, `balanceUnits`, `deltaUnits`) are signed/unsigned 64-bit integers (`BIGINT`), never floating point.

### `GET /roblox/market/health`

Request:
```http
GET /roblox/market/health HTTP/1.1
Host: roblox.int.eli.gift
```

Response (`200 OK`):
```json
{"ok":true,"module":"roblox_market","pg":true,"schemaReady":true}
```

### `GET /roblox/market/listings`

Query parameters: `place_id` (optional), `item_type` (`place` | `room_item`), `limit` (`1..100`, default `20`), `cursor` (`created_at_iso|listing_id`).

Request:
```http
GET /roblox/market/listings?place_id=1818&item_type=room_item&limit=20 HTTP/1.1
Host: roblox.int.eli.gift
```

Response (`200 OK`):
```json
{
  "limit": 20,
  "listings": [
    {
      "listingId": 1,
      "sellerAccountId": 101,
      "itemType": "room_item",
      "placeId": 1818,
      "itemKey": "sword-gold",
      "title": "Golden Sword",
      "priceUnits": 200,
      "quantityTotal": 3,
      "quantityRemaining": 3,
      "status": "active",
      "createdAt": "2026-12-20T05:33:27Z",
      "updatedAt": "2026-12-20T05:33:27Z"
    }
  ],
  "hasMore": false,
  "nextCursor": null
}
```

### `GET /roblox/market/listings/<listingId>`

Request:
```http
GET /roblox/market/listings/1 HTTP/1.1
Host: roblox.int.eli.gift
```

Response (`200 OK` or `404 {"error":"listing not found"}`):
```json
{
  "listingId": 1,
  "sellerAccountId": 101,
  "itemType": "room_item",
  "placeId": 1818,
  "itemKey": "sword-gold",
  "title": "Golden Sword",
  "priceUnits": 200,
  "quantityTotal": 3,
  "quantityRemaining": 1,
  "status": "active",
  "createdAt": "2026-12-20T05:33:27Z",
  "updatedAt": "2026-12-20T05:33:27Z"
}
```

### `POST /roblox/market/listings` (authenticated)

Request:
```http
POST /roblox/market/listings HTTP/1.1
Host: roblox.int.eli.gift
Cookie: hw_roblox_sid=<seller-token>
Content-Type: application/json

{
  "itemType": "room_item",
  "placeId": 1818,
  "itemKey": "sword-gold",
  "title": "Golden Sword",
  "priceUnits": 200,
  "quantity": 3
}
```

Response (`201 Created`):
```json
{
  "listingId": 1,
  "sellerAccountId": 101,
  "itemType": "room_item",
  "placeId": 1818,
  "itemKey": "sword-gold",
  "title": "Golden Sword",
  "priceUnits": 200,
  "quantityTotal": 3,
  "quantityRemaining": 3,
  "status": "active",
  "createdAt": "2026-12-20T05:33:27Z",
  "updatedAt": "2026-12-20T05:33:27Z"
}
```

### `DELETE /roblox/market/listings/<listingId>` (authenticated seller or admin)

Request:
```http
DELETE /roblox/market/listings/1 HTTP/1.1
Host: roblox.int.eli.gift
Cookie: hw_roblox_sid=<seller-token>
```

Response (`200 OK`):
```json
{
  "listingId": 1,
  "sellerAccountId": 101,
  "itemType": "room_item",
  "placeId": 1818,
  "itemKey": "sword-gold",
  "title": "Golden Sword",
  "priceUnits": 200,
  "quantityTotal": 3,
  "quantityRemaining": 1,
  "status": "cancelled",
  "createdAt": "2026-12-20T05:33:27Z",
  "updatedAt": "2026-12-20T05:34:00Z"
}
```

### `POST /roblox/market/trades` (authenticated buyer, idempotent)

Requires `Idempotency-Key` header (1..128 printable ASCII bytes) or `idempotencyKey` JSON field. Runs inside a single pinned Postgres `BEGIN ... COMMIT` transaction (`src/apps/roblox_market.c:838-1079`).

Request:
```http
POST /roblox/market/trades HTTP/1.1
Host: roblox.int.eli.gift
Cookie: hw_roblox_sid=<buyer-token>
Idempotency-Key: trade-key-001
Content-Type: application/json

{"listingId": 1, "quantity": 2}
```

Initial response (`201 Created`):
```json
{
  "tradeId": 1,
  "buyerAccountId": 202,
  "sellerAccountId": 101,
  "listingId": 1,
  "itemType": "room_item",
  "placeId": 1818,
  "itemKey": "sword-gold",
  "quantity": 2,
  "unitPriceUnits": 200,
  "totalPriceUnits": 400,
  "idempotencyKey": "trade-key-001",
  "status": "committed",
  "idempotentReplay": false,
  "createdAt": "2026-12-20T05:33:27Z"
}
```

Retry with the same `Idempotency-Key` (`200 OK`, zero additional debit or ledger rows):
```json
{
  "tradeId": 1,
  "buyerAccountId": 202,
  "sellerAccountId": 101,
  "listingId": 1,
  "itemType": "room_item",
  "placeId": 1818,
  "itemKey": "sword-gold",
  "quantity": 2,
  "unitPriceUnits": 200,
  "totalPriceUnits": 400,
  "idempotencyKey": "trade-key-001",
  "status": "committed",
  "idempotentReplay": true,
  "createdAt": "2026-12-20T05:33:27Z"
}
```

Failure codes: `400` missing/invalid key or self-purchase, `401` unauthenticated, `402` insufficient balance, `404` listing not found, `409` listing sold/cancelled or insufficient quantity. Every failure executes `ROLLBACK` and leaves zero partial balance or ledger mutations.

### `GET /roblox/market/trades/<tradeId>` (authenticated buyer, seller, or admin)

Request:
```http
GET /roblox/market/trades/1 HTTP/1.1
Host: roblox.int.eli.gift
Cookie: hw_roblox_sid=<buyer-token>
```

Response (`200 OK`):
```json
{
  "tradeId": 1,
  "buyerAccountId": 202,
  "sellerAccountId": 101,
  "listingId": 1,
  "itemType": "room_item",
  "placeId": 1818,
  "itemKey": "sword-gold",
  "quantity": 2,
  "unitPriceUnits": 200,
  "totalPriceUnits": 400,
  "idempotencyKey": "trade-key-001",
  "status": "committed",
  "idempotentReplay": false,
  "createdAt": "2026-12-20T05:33:27Z"
}
```

### `GET /roblox/market/balances/me` (authenticated)

Request:
```http
GET /roblox/market/balances/me?limit=20 HTTP/1.1
Host: roblox.int.eli.gift
Cookie: hw_roblox_sid=<buyer-token>
```

Response (`200 OK`):
```json
{
  "accountId": 202,
  "balanceUnits": 100,
  "updatedAt": "2026-12-20T05:33:27Z",
  "ledger": [
    {
      "ledgerId": 1,
      "tradeId": 1,
      "entryType": "trade_debit",
      "deltaUnits": -400,
      "balanceAfterUnits": 100,
      "idempotencyKey": "trade-key-001",
      "createdAt": "2026-12-20T05:33:27Z"
    }
  ]
}
```

### `GET /roblox/market/ownership/me` (authenticated)

Request:
```http
GET /roblox/market/ownership/me?limit=20 HTTP/1.1
Host: roblox.int.eli.gift
Cookie: hw_roblox_sid=<buyer-token>
```

Response (`200 OK`):
```json
{
  "accountId": 202,
  "items": [
    {
      "itemType": "room_item",
      "placeId": 1818,
      "itemKey": "sword-gold",
      "quantity": 2,
      "lastTradeId": 1,
      "updatedAt": "2026-12-20T05:33:27Z"
    }
  ]
}
```

---

## SQL Schema and Migrations

Both modules run idempotent versioned migrations on `init()` (`catalog_init_schema()` at `src/apps/roblox_catalog.c:414-525` and `market_init_schema()` at `src/apps/roblox_market.c:478-625`), tracked in `roblox_schema_migrations`.

### Migration `roblox_catalog` v1

```sql
CREATE TABLE IF NOT EXISTS roblox_schema_migrations (
    module TEXT NOT NULL,
    version INTEGER NOT NULL,
    applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    PRIMARY KEY (module, version)
);

CREATE TABLE IF NOT EXISTS roblox_catalog_entries (
    place_id BIGINT PRIMARY KEY CHECK (place_id > 0),
    slug TEXT NOT NULL UNIQUE,
    place_file TEXT NOT NULL,
    title TEXT NOT NULL,
    description TEXT NOT NULL DEFAULT '',
    thumbnail_url TEXT NOT NULL DEFAULT '',
    tags TEXT[] NOT NULL DEFAULT '{}',
    author_account_id BIGINT NOT NULL,
    author_username TEXT NOT NULL,
    curated_rank INTEGER NOT NULL DEFAULT 0,
    popularity_score BIGINT NOT NULL DEFAULT 0,
    active_players INTEGER NOT NULL DEFAULT 0,
    active_rooms INTEGER NOT NULL DEFAULT 0,
    is_published BOOLEAN NOT NULL DEFAULT TRUE,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE TABLE IF NOT EXISTS roblox_catalog_search (
    place_id BIGINT PRIMARY KEY REFERENCES roblox_catalog_entries(place_id) ON DELETE CASCADE,
    search_vec TSVECTOR NOT NULL,
    title_lower TEXT NOT NULL,
    tags TEXT[] NOT NULL DEFAULT '{}',
    curated_rank INTEGER NOT NULL DEFAULT 0,
    popularity_score BIGINT NOT NULL DEFAULT 0,
    updated_at TIMESTAMPTZ NOT NULL,
    is_published BOOLEAN NOT NULL DEFAULT TRUE
);

CREATE OR REPLACE FUNCTION roblox_catalog_sync_search() RETURNS TRIGGER AS $$
BEGIN
    INSERT INTO roblox_catalog_search
        (place_id, search_vec, title_lower, tags, curated_rank, popularity_score, updated_at, is_published)
    VALUES (
        NEW.place_id,
        setweight(to_tsvector('simple', COALESCE(NEW.title, '')), 'A') ||
        setweight(to_tsvector('simple', COALESCE(array_to_string(NEW.tags, ' '), '')), 'B') ||
        setweight(to_tsvector('simple', COALESCE(NEW.description, '')), 'C'),
        lower(NEW.title), NEW.tags, NEW.curated_rank, NEW.popularity_score, NEW.updated_at, NEW.is_published
    )
    ON CONFLICT (place_id) DO UPDATE SET
        search_vec = EXCLUDED.search_vec,
        title_lower = EXCLUDED.title_lower,
        tags = EXCLUDED.tags,
        curated_rank = EXCLUDED.curated_rank,
        popularity_score = EXCLUDED.popularity_score,
        updated_at = EXCLUDED.updated_at,
        is_published = EXCLUDED.is_published;
    RETURN NEW;
END;
$$ LANGUAGE plpgsql;

DROP TRIGGER IF EXISTS trg_roblox_catalog_sync_search ON roblox_catalog_entries;
CREATE TRIGGER trg_roblox_catalog_sync_search
    AFTER INSERT OR UPDATE ON roblox_catalog_entries
    FOR EACH ROW EXECUTE FUNCTION roblox_catalog_sync_search();

CREATE INDEX IF NOT EXISTS idx_roblox_catalog_curated
    ON roblox_catalog_entries (curated_rank DESC, popularity_score DESC, place_id ASC)
    WHERE is_published = TRUE;

CREATE INDEX IF NOT EXISTS idx_roblox_catalog_popular
    ON roblox_catalog_entries (popularity_score DESC, updated_at DESC, place_id ASC)
    WHERE is_published = TRUE;

CREATE INDEX IF NOT EXISTS idx_roblox_catalog_updated
    ON roblox_catalog_entries (updated_at DESC, place_id ASC)
    WHERE is_published = TRUE;

CREATE INDEX IF NOT EXISTS idx_roblox_catalog_search_fts
    ON roblox_catalog_search USING GIN (search_vec)
    WHERE is_published = TRUE;

CREATE INDEX IF NOT EXISTS idx_roblox_catalog_search_tags
    ON roblox_catalog_search USING GIN (tags)
    WHERE is_published = TRUE;

CREATE INDEX IF NOT EXISTS idx_roblox_catalog_search_title_prefix
    ON roblox_catalog_search (title_lower text_pattern_ops, place_id ASC)
    WHERE is_published = TRUE;
```

### Migration `roblox_market` v1

```sql
CREATE TABLE IF NOT EXISTS roblox_market_balances (
    account_id BIGINT PRIMARY KEY CHECK (account_id > 0),
    balance_units BIGINT NOT NULL DEFAULT 0 CHECK (balance_units >= 0),
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE TABLE IF NOT EXISTS roblox_market_listings (
    listing_id BIGSERIAL PRIMARY KEY,
    seller_account_id BIGINT NOT NULL CHECK (seller_account_id > 0),
    item_type TEXT NOT NULL CHECK (item_type IN ('place', 'room_item')),
    place_id BIGINT NOT NULL CHECK (place_id > 0),
    item_key TEXT NOT NULL DEFAULT '',
    title TEXT NOT NULL,
    price_units BIGINT NOT NULL CHECK (price_units > 0),
    quantity_total INTEGER NOT NULL CHECK (quantity_total > 0),
    quantity_remaining INTEGER NOT NULL CHECK (quantity_remaining >= 0 AND quantity_remaining <= quantity_total),
    status TEXT NOT NULL DEFAULT 'active' CHECK (status IN ('active', 'sold', 'cancelled')),
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    CHECK ((item_type = 'place' AND item_key = '') OR (item_type = 'room_item' AND item_key <> ''))
);

CREATE INDEX IF NOT EXISTS idx_roblox_market_listings_active
    ON roblox_market_listings (created_at DESC, listing_id DESC)
    WHERE status = 'active';

CREATE INDEX IF NOT EXISTS idx_roblox_market_listings_place
    ON roblox_market_listings (place_id, item_type, price_units ASC, listing_id ASC)
    WHERE status = 'active';

CREATE INDEX IF NOT EXISTS idx_roblox_market_listings_seller
    ON roblox_market_listings (seller_account_id, created_at DESC, listing_id DESC);

CREATE TABLE IF NOT EXISTS roblox_market_trades (
    trade_id BIGSERIAL PRIMARY KEY,
    buyer_account_id BIGINT NOT NULL CHECK (buyer_account_id > 0),
    seller_account_id BIGINT NOT NULL CHECK (seller_account_id > 0),
    listing_id BIGINT NOT NULL REFERENCES roblox_market_listings(listing_id),
    item_type TEXT NOT NULL CHECK (item_type IN ('place', 'room_item')),
    place_id BIGINT NOT NULL CHECK (place_id > 0),
    item_key TEXT NOT NULL DEFAULT '',
    quantity INTEGER NOT NULL CHECK (quantity > 0),
    unit_price_units BIGINT NOT NULL CHECK (unit_price_units > 0),
    total_price_units BIGINT NOT NULL CHECK (total_price_units > 0),
    idempotency_key TEXT NOT NULL,
    status TEXT NOT NULL DEFAULT 'committed' CHECK (status IN ('committed')),
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    CHECK (buyer_account_id <> seller_account_id)
);

CREATE UNIQUE INDEX IF NOT EXISTS idx_roblox_market_trades_idem
    ON roblox_market_trades (buyer_account_id, idempotency_key);

CREATE INDEX IF NOT EXISTS idx_roblox_market_trades_buyer
    ON roblox_market_trades (buyer_account_id, created_at DESC, trade_id DESC);

CREATE INDEX IF NOT EXISTS idx_roblox_market_trades_seller
    ON roblox_market_trades (seller_account_id, created_at DESC, trade_id DESC);

CREATE TABLE IF NOT EXISTS roblox_market_ledger (
    ledger_id BIGSERIAL PRIMARY KEY,
    trade_id BIGINT REFERENCES roblox_market_trades(trade_id),
    account_id BIGINT NOT NULL CHECK (account_id > 0),
    entry_type TEXT NOT NULL CHECK (entry_type IN ('trade_debit', 'trade_credit', 'grant')),
    delta_units BIGINT NOT NULL CHECK (delta_units <> 0),
    balance_after_units BIGINT NOT NULL CHECK (balance_after_units >= 0),
    idempotency_key TEXT NOT NULL,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE UNIQUE INDEX IF NOT EXISTS idx_roblox_market_ledger_trade_side
    ON roblox_market_ledger (trade_id, account_id, entry_type)
    WHERE trade_id IS NOT NULL;

CREATE INDEX IF NOT EXISTS idx_roblox_market_ledger_account
    ON roblox_market_ledger (account_id, created_at DESC, ledger_id DESC);

CREATE OR REPLACE FUNCTION roblox_market_ledger_no_mutate() RETURNS TRIGGER AS $$
BEGIN
    RAISE EXCEPTION 'roblox_market_ledger is append-only';
END;
$$ LANGUAGE plpgsql;

DROP TRIGGER IF EXISTS trg_roblox_market_ledger_no_mutate ON roblox_market_ledger;
CREATE TRIGGER trg_roblox_market_ledger_no_mutate
    BEFORE UPDATE OR DELETE ON roblox_market_ledger
    FOR EACH ROW EXECUTE FUNCTION roblox_market_ledger_no_mutate();

CREATE TABLE IF NOT EXISTS roblox_market_ownership (
    account_id BIGINT NOT NULL CHECK (account_id > 0),
    item_type TEXT NOT NULL CHECK (item_type IN ('place', 'room_item')),
    place_id BIGINT NOT NULL CHECK (place_id > 0),
    item_key TEXT NOT NULL DEFAULT '',
    quantity INTEGER NOT NULL CHECK (quantity > 0),
    last_trade_id BIGINT REFERENCES roblox_market_trades(trade_id),
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    PRIMARY KEY (account_id, item_type, place_id, item_key)
);
```

---

## Query Plans (`EXPLAIN (ANALYZE, BUFFERS)`)

Captured on PostgreSQL 17.12 (`x86_64-pc-linux-gnu`) with 10,001 published rows in `roblox_catalog_entries` and `roblox_catalog_search` after `VACUUM ANALYZE`.

### List Curated (`sort=curated`)

```text
Limit  (cost=0.29..3.08 rows=21 width=40) (actual time=0.008..0.017 rows=21 loops=1)
  Buffers: shared hit=3
  ->  Index Scan using idx_roblox_catalog_curated on roblox_catalog_entries e  (cost=0.29..1330.51 rows=10001 width=40) (actual time=0.007..0.015 rows=21 loops=1)
        Buffers: shared hit=3
Planning Time: 0.232 ms
Execution Time: 0.027 ms
```

### List Popular (`sort=popular`)

```text
Limit  (cost=0.29..4.20 rows=21 width=44) (actual time=0.006..0.014 rows=21 loops=1)
  Buffers: shared hit=23
  ->  Index Scan using idx_roblox_catalog_popular on roblox_catalog_entries e  (cost=0.29..1862.43 rows=10001 width=44) (actual time=0.006..0.013 rows=21 loops=1)
        Buffers: shared hit=23
Planning Time: 0.037 ms
Execution Time: 0.018 ms
```

### Search by Name (`q=baseplate`)

```text
Limit  (cost=250.04..250.09 rows=21 width=52) (actual time=0.129..0.131 rows=21 loops=1)
  Buffers: shared hit=93
  ->  Sort  (cost=250.04..250.09 rows=22 width=52) (actual time=0.128..0.129 rows=21 loops=1)
        Sort Key: (ts_rank_cd(s.search_vec, '''baseplate'''::tsquery)) DESC, s.curated_rank DESC, s.popularity_score DESC, e.place_id
        Sort Method: quicksort  Memory: 27kB
        ->  Nested Loop  (cost=17.52..249.55 rows=22 width=52) (actual time=0.028..0.112 rows=21 loops=1)
              ->  Bitmap Heap Scan on roblox_catalog_search s  (cost=17.23..86.83 rows=22 width=194) (actual time=0.023..0.045 rows=21 loops=1)
                    Heap Blocks: exact=21
                    ->  BitmapOr  (cost=17.23..17.23 rows=21 width=0) (actual time=0.017..0.017 rows=0 loops=1)
                          ->  Bitmap Index Scan on idx_roblox_catalog_search_fts  (actual time=0.010..0.011 rows=21 loops=1)
                                Index Cond: (search_vec @@ '''baseplate'''::tsquery)
                          ->  Bitmap Index Scan on idx_roblox_catalog_search_title_prefix  (actual time=0.006..0.006 rows=20 loops=1)
                                Index Cond: ((title_lower ~>=~ 'baseplate'::text) AND (title_lower ~<~ 'baseplatf'::text))
              ->  Index Scan using roblox_catalog_entries_pkey on roblox_catalog_entries e  (actual time=0.002..0.002 rows=1 loops=21)
                    Index Cond: (place_id = s.place_id)
Planning Time: 0.363 ms
Execution Time: 0.150 ms
```

### Search by Tag (`tag=sandbox`)

```text
Limit  (cost=471.38..471.43 rows=21 width=48) (actual time=0.673..0.676 rows=21 loops=1)
  Buffers: shared hit=212
  ->  Sort  (cost=471.38..471.51 rows=51 width=48) (actual time=0.672..0.673 rows=21 loops=1)
        Sort Key: s.curated_rank DESC, s.popularity_score DESC, e.place_id
        Sort Method: top-N heapsort  Memory: 29kB
        ->  Nested Loop  (cost=9.07..470.01 rows=51 width=48) (actual time=0.026..0.638 rows=51 loops=1)
              ->  Bitmap Heap Scan on roblox_catalog_search s  (actual time=0.020..0.270 rows=51 loops=1)
                    Recheck Cond: ((tags @> '{sandbox}'::text[]) AND is_published)
                    ->  Bitmap Index Scan on idx_roblox_catalog_search_tags  (actual time=0.012..0.012 rows=51 loops=1)
                          Index Cond: (tags @> '{sandbox}'::text[])
                          Buffers: shared hit=2
              ->  Index Scan using roblox_catalog_entries_pkey on roblox_catalog_entries e  (actual time=0.007..0.007 rows=1 loops=51)
                    Index Cond: (place_id = s.place_id)
Planning Time: 0.763 ms
Execution Time: 0.724 ms
```

### Search by Name and Tag (`q=baseplate&tag=sandbox`)

```text
Limit  (cost=95.19..95.20 rows=1 width=52) (actual time=0.194..0.196 rows=11 loops=1)
  Buffers: shared hit=66
  ->  Sort  (cost=95.19..95.20 rows=1 width=52) (actual time=0.194..0.195 rows=11 loops=1)
        ->  Nested Loop  (cost=17.51..95.18 rows=1 width=52) (actual time=0.073..0.175 rows=11 loops=1)
              ->  Bitmap Heap Scan on roblox_catalog_search s  (actual time=0.042..0.110 rows=11 loops=1)
                    Filter: ((tags @> '{sandbox}'::text[]) AND ((search_vec @@ '''baseplate'''::tsquery) OR (title_lower ~~ 'baseplate%'::text)))
                    ->  BitmapOr  (actual time=0.024..0.025 rows=0 loops=1)
                          ->  Bitmap Index Scan on idx_roblox_catalog_search_fts  (actual time=0.017..0.018 rows=21 loops=1)
                          ->  Bitmap Index Scan on idx_roblox_catalog_search_title_prefix  (actual time=0.007..0.007 rows=20 loops=1)
              ->  Index Scan using roblox_catalog_entries_pkey on roblox_catalog_entries e  (actual time=0.003..0.003 rows=1 loops=11)
Planning Time: 0.360 ms
Execution Time: 0.224 ms
```

---

## Wave-1 Parity Additions (`W1-CAT-1`, `W1-MKT-1`)

### `W1-CAT-1` (`roblox_catalog` migration v2)
- `PATCH /roblox/catalog/entries/<placeId>` (authenticated author or admin): partial metadata update for `title`, `description`, `thumbnail`, `placeFile`, `genre`, `tags`, `isPublished`, `maxPlayers` (`1..100`), and `curatedRank` (admin only). Returns `403` for non-owners, `404` when absent.
- `PUT /roblox/catalog/entries/<placeId>/vote` (authenticated): body `{"vote": 1 | -1 | 0}` (or `"up" | "down" | "clear"`). Runs inside a single Postgres transaction locking the entry and vote row so repeated votes are idempotent and `upvotes`/`downvotes` stay exact.
- `POST /roblox/catalog/entries/<placeId>/favorite` and `DELETE /roblox/catalog/entries/<placeId>/favorite` (authenticated): idempotent toggle updating `roblox_catalog_favorites` and `favorites_count` atomically.
- `GET /roblox/catalog/favorites/me?limit=20` (authenticated): caller's favorited entries ordered by most recent.
- `POST /roblox/catalog/entries/<placeId>/visit`: atomically increments `visits` and `popularity_score`.
- `GET /roblox/catalog/entries?sort=top_rated`: keyset pagination backed by partial expression index `idx_roblox_catalog_top_rated ON roblox_catalog_entries ((upvotes - downvotes) DESC, upvotes DESC, place_id ASC) WHERE is_published = TRUE`.
- Entry responses now include `genre`, `upvotes`, `downvotes`, `favoritesCount`, `visits`, `maxPlayers`, and `isPublished`.

### `W1-MKT-1` (`roblox_market` migration v2)
- Expanded `item_type` across listings, trades, and ownership to: `place`, `room_item`, `hat`, `shirt`, `pants`, `face`, `gear`, `bundle`, `game_pass`, `limited`. Added `category`, `subcategory`, `description`, `thumbnail_url`, and `is_limited` to `roblox_market_listings`.
- Extended `GET /roblox/market/listings` with filters `q`, `category`, `subcategory`, `min_price`, `max_price`, `seller_id`, `limited`, and sorts `sort=newest|price_asc|price_desc` with keyset cursors.
- P2P trade offers (`roblox_market_trade_offers`):
  - `POST /roblox/market/trade-offers` (authenticated proposer; verifies proposer owns offered item quantity)
  - `GET /roblox/market/trade-offers?tab=inbound|outbound|completed&limit=20`
  - `GET /roblox/market/trade-offers/inbound/count` (compatible with `trades.roblox.com/v1/trades/inbound/count`)
  - `POST /roblox/market/trade-offers/<id>/accept` (recipient only; single ACID transaction swapping both ownership legs under `FOR UPDATE`, locking balances in ascending `account_id` order, updating balances, and appending immutable `p2p_debit`/`p2p_credit` ledger rows)
  - `POST /roblox/market/trade-offers/<id>/decline`, `/cancel`, `/counter`
- `GET /roblox/market/transactions?type=all|trade_debit|trade_credit|grant|p2p_debit|p2p_credit&cursor=&limit=20`: returns `{accountId, type, summary: {incomingUnits, outgoingUnits, pendingUnits}, transactions, hasMore, nextCursor}`.
- `GET /roblox/market/items/<itemKey>/rap`: Recent Average Price across the last 10 committed trades for `<itemKey>` (`{itemKey, rapUnits, sampleCount, minPriceUnits, maxPriceUnits}`).

## Wave-2 Parity Additions (`W2-CAT-1`, `W2-MKT-1`)

### `W2-CAT-1` (`roblox_catalog` migration v3, mounts `/roblox/catalog`, `/roblox/thumbnails`)
- Game Passes (`roblox_catalog_passes`): `GET /roblox/catalog/entries/<placeId>/passes`, `POST /roblox/catalog/entries/<placeId>/passes` (authenticated owner/admin).
- Developer Products (`roblox_catalog_dev_products`): `GET /roblox/catalog/entries/<placeId>/dev-products`, `POST /roblox/catalog/entries/<placeId>/dev-products` (authenticated owner/admin).
- Badges (`roblox_catalog_badges`, `roblox_catalog_badge_awards`): `GET /roblox/catalog/entries/<placeId>/badges` (compatible with `badges.roblox.com/v1/universes/{id}/badges`), `POST /roblox/catalog/entries/<placeId>/badges` (owner/admin), `POST /roblox/catalog/badges/<badgeId>/award` (transactional idempotent award incrementing `awarded_count`).
- Recommendations: `GET /roblox/catalog/entries/<placeId>/recommendations?limit=10` (same-genre + popularity ordering).
- Thumbnails Batch: `POST /roblox/thumbnails/batch` (compatible with `thumbnails.roblox.com/v1/batch`, up to 64 items per batch, resolves `GameIcon`/`GameThumbnail`/`PlaceIcon` from `roblox_catalog_entries.thumbnail_url` with `/stomp/thumb/...` fallback).

### `W2-MKT-1` (`roblox_market`)
- Resellers: `GET /roblox/market/items/<itemKey>/resellers?limit=20` (active listings ordered by `price_units ASC`) and `POST /roblox/market/items/<itemKey>/resellers` (authenticated owner verifies `roblox_market_ownership` quantity and posts a resale listing).
- Creator Hub Publish: `POST /roblox/market/assets` (authenticated ACID transaction creating the catalog listing and granting initial creator ownership).
- Marketplace Taxonomy & Economy Metadata:
  - `GET /roblox/market/categories` (`catalog.roblox.com/v1/categories` shape)
  - `GET /roblox/market/subcategories` (`catalog.roblox.com/v1/subcategories` shape)
  - `GET /roblox/market/topics` (`catalog.roblox.com/v1/topic/get-topics` shape)
  - `GET /roblox/market/metadata` (`economy.roblox.com/v2/metadata` shape)

## Wave-3 Parity Closure (`roblox_catalog`, `roblox_market`)

### `roblox_catalog`
- `GET /roblox/catalog/home?limit=12`: omni-recommendation feed returning `{"sorts":[{"topicId":"recommended"|"top_playing"|"top_rated"|"continue"|"favorites","topic":"...","entries":[...]}]}`. The `favorites` shelf is appended when the caller is authenticated.
- `POST /roblox/catalog/entries/<placeId>/unpublish` and `POST /roblox/catalog/entries/<placeId>/publish` (authenticated owner/admin): toggles `is_published` atomically and returns the updated entry JSON.
- Creator Hub management endpoints (authenticated owner/admin):
  - `PATCH /roblox/catalog/passes/<passId>` and `DELETE /roblox/catalog/passes/<passId>`
  - `PATCH /roblox/catalog/dev-products/<productId>` and `DELETE /roblox/catalog/dev-products/<productId>`
  - `PATCH /roblox/catalog/badges/<badgeId>` and `DELETE /roblox/catalog/badges/<badgeId>`

### `roblox_market`
- `POST /roblox/market/items/details/batch`: batch item lookup accepting `{"items":[{"itemKey":"..."},{"listingId":1}]}` or `{"itemKeys":["..."]}` (up to 64 items) and returning `{"data":[...]}` compatible with `catalog.roblox.com/v1/catalog/items/details`.
- `GET /roblox/market/items/<itemKey>/try-on` and `POST /roblox/market/items/<itemKey>/try-on`: returns a non-persistent avatar preview descriptor (`itemKey`, `listingId`, `itemType`, `slot`, `title`, `category`, `subcategory`, `priceUnits`, `owned`, `preview: {mode: "avatar_overlay", thumbnail, persistent: false}`).

## Wave-4 Final Parity Closure (`roblox_catalog` v4, `roblox_market` v3)

### `roblox_catalog`
- Migration v4: added `followers_count`, `group_id`, partial index `idx_roblox_catalog_group`, and tables `roblox_catalog_followers` and `roblox_catalog_events`.
- `POST /roblox/catalog/entries/<placeId>/follow` and `DELETE /roblox/catalog/entries/<placeId>/follow` (authenticated): transactional idempotent follow toggle returning `{"placeId":...,"following":true|false,"followersCount":...}`.
- `GET /roblox/catalog/entries/<placeId>/events` and `POST /roblox/catalog/entries/<placeId>/events` (authenticated owner/admin): virtual events list and create compatible with `apis.roblox.com/virtual-events/v1` (`id`, `placeId`, `title`, `subtitle`, `description`, `eventTime.{startUtc,endUtc}`, `eventStatus`, `createdUtc`).
- `POST /roblox/catalog/entries/<placeId>/presence` (body `{"activePlayers":N,"activeRooms":M}`) plus exported C helper `hw_roblox_catalog_sync_presence(pg, place_id, active_players, active_rooms)` (`src/apps/roblox_catalog.h`) for live `rcc_rooms` player/room count sync.
- Optional `group_id` / `groupId` filter on `GET /roblox/catalog/entries` (and optional `groupId` on `POST /roblox/catalog/entries`).

### `roblox_market`
- Migration v3: added `group_id` and partial index `idx_roblox_market_listings_group` on `roblox_market_listings`.
- Optional `group_id` / `groupId` filter on `GET /roblox/market/listings` (and optional `groupId` on `POST /roblox/market/listings`).

---

## Integrator Wire-Up Snippets

### 1. `CMakeLists.txt` (inside `add_library(holywisp-server STATIC ...)`, around line 204)

```cmake
  src/apps/roblox_catalog.c
  src/apps/roblox_market.c
```

### 2. `include/holywisp/app.h` (built-in app declarations, around line 240)

```c
const hw_app_module *hw_app_roblox_catalog_v1(void);
const hw_app_module *hw_app_roblox_market_v1(void);
```

### 3. `src/server/nginx_conf.c` (`use <name>` dispatch, around line 2991)

```c
					} else if (strcmp(u->name, "roblox_catalog") == 0) {
						mod = hw_app_roblox_catalog_v1();
					} else if (strcmp(u->name, "roblox_market") == 0) {
						mod = hw_app_roblox_market_v1();
```

### 4. Recommended vhost `use` order

```nginx
use estrogen_gate;
use roblox_accounts;
use roblox_catalog /rcc/rooms;
use roblox_market;
use rcc_rooms;
use stomp;
use roblox_web;
```
