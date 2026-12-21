# Roblox Archive Catalog (`roblox_archive`)

First-party C11 app module (`src/apps/roblox_archive.{h,c}`) mounted at `/roblox/archive` that serves a read-only JSON catalog of archived Roblox places, canonical games, era-accurate Wayback metadata, and optional modern comparisons.

## Configuration

| Environment variable | Default | Format |
| --- | --- | --- |
| `HW_ARCHIVE_MANIFEST` | `tools/rbx-archive/manifest.jsonl` | JSONL: `{item, item_path, name, bytes, kind, year, version_tag, place_id_guess, url, sha256}` |
| `HW_ARCHIVE_GAMES` | `tools/rbx-archive/games.json` | JSON array (or `{"games":[...]}`): `{canonical_title, era, place_ids, variants[], primary, has_uncopylocked, variant_count}` |
| `HW_ARCHIVE_METADATA` | `tools/rbx-archive/metadata.jsonl` | JSONL: `{canonical_title, place_id, epoch, capture_timestamp, url, fields{...}}` |
| `HW_ARCHIVE_MODERN` | `tools/rbx-archive/modern.json` | JSON map keyed by `canonical_title` or array of modern parity objects |

All four files are optional at startup and at runtime; absent files degrade cleanly to empty collections.

## HTTP Routes

All routes are read-only (`GET`; other methods return `405`).

### `GET /roblox/archive/health`

Returns backend mode (`"file"` or `"postgres"`) and loaded record counts.

### `GET /roblox/archive/games`

Paginated canonical game list.

Query parameters:
- `page`: 1-based page number (default `1`).
- `limit`: page size (default `50`, max `500`).
- `era`: filter by era tag or 4-digit year (e.g. `2008`).
- `uncopylocked`: `0` or `1` (or `false` / `true`).
- `q`: case-insensitive substring match against `canonical_title` or `canonical_id`.
- `sort`: `title` (default), `year` (ascending), or `variant_count` (descending).
- `view`: `era` (default) or `modern`.

### `GET /roblox/archive/games/<canonicalId>`

Full canonical game record, matching `<canonicalId>` by slug, `canonical_title` (case-insensitive), or numeric `place_id`.

- **Default (`view=era`)**: serves Wayback-derived `metadata`, all `epochs`, `era_screenshots`, enriched `variants`, and `has_modern` (boolean). Modern live values are never returned by default.
- **`?view=modern`**: additionally includes `modern` and `modern_diff: { era, modern }`.

### `GET /roblox/archive/games/<canonicalId>/variants`

Returns only the legacy-edition variant list (`canonical_id`, `canonical_title`, `variant_count`, `variants[]`).

### `GET /roblox/archive/place/<placeId>`

Returns the archived place manifest row (`place_id`, `name`, `bytes`, `item`, `item_path`, `sha256`, `year`, `version_tag`, `kind`, `place_id_guess`, `url`). Matches numeric `place_id_guess` first, then `sha256` or `item_path`.

## Storage & Performance

- **File-backed index (default)**: parsed once at startup into an immutable `archive_index` backed by a slab string arena, open-addressed hash tables (`game_by_id`, `game_by_title`, `game_by_place_id`, `place_by_id`, `place_by_sha`, `place_by_path`), and pre-sorted order arrays (`by_title`, `by_year`, `by_variants`).
- **Hot-reload**: `stat()` checks `(exists, st_mtime, st_size, st_ino)` across the four paths. When any file changes, a new `archive_index` is built off-lock and swapped atomically under `pthread_rwlock_wrlock`. SIGHUP (`on_reload`) also forces a reload.
- **Zero per-request heap allocation**: request handlers decode query/path parameters on the stack, filter and paginate over the pre-sorted index arrays without allocating temporary arrays, and serialize JSON directly into `hw_app_http_resp`'s inline/response buffer.
- **Postgres-backed mode**: when `host->pg` (`hw_app_pg_pool`) is attached, queries run against `roblox_archive_games`, `roblox_archive_places`, `roblox_archive_metadata`, and `roblox_archive_modern` with the same JSON response contract and era-first default.
