# Roblox Archive Catalog & Place-Load Verification

End-to-end verification of the holyWisp Roblox archive catalog (`src/apps/roblox_archive.{h,c}`) and the binary place loader (`hw_rcc_place_load()` in `src/apps/rcc_rooms.c:1194`).

Reproducible runner: [`tools/rbx-archive/verify_e2e.py`](../tools/rbx-archive/verify_e2e.py).

## 1. Archive Census

Computed directly from `tools/rbx-archive/games.json` (`63.6 MB`) and `tools/rbx-archive/manifest.jsonl` (`21.3 MB`):

| Metric | Value |
| --- | ---: |
| Manifest rows (archived place files) | **61,232** |
| Total archived bytes | **462.55 GB** (`430.78 GiB`) |
| Canonical games (`games.json`) | **51,495** |
| Games with `>= 2` versions (legacy editions) | **3,945** |
| Games with an `uncopylocked` variant | **370** |
| Variants / manifest rows with `bytes > 0` | **61,232 / 61,232** (`100.0%`) |
| Variants / manifest rows with non-null `sha256` | **0 / 61,232** (`0.0%`, see note below) |
| Wayback `metadata.jsonl` rows at verification time | **20** (crawl still running) |
| Modern `modern.json` entries at verification time | **0** (file not yet written by `@modern-parity`) |

### Manifest Breakdown by File Extension & Size

| Category | Count | Share |
| --- | ---: | ---: |
| `.rbxlx` (XML) | 37,242 | 60.8% |
| `.rbxl` (total) | 23,990 | 39.2% |
| `.rbxl` dated `<= 2013` (pre-binary XML era) | 6,676 | 10.9% |
| `.rbxl` dated `>= 2014` (binary era) | 1,219 | 2.0% |
| `.rbxl` with `year: null` (mixed XML/binary) | 16,095 | 26.3% |
| Files exceeding `RCC_MAX_FILE_BYTES` (`64 MiB`) | 583 | 0.95% |

### Manifest Breakdown by Kind

| Kind | Count |
| --- | ---: |
| `saveinstance` | 57,895 |
| `versioned` | 1,579 |
| `classic` | 452 |
| `beta` | 394 |
| `original` | 354 |
| `uncopylocked` | 261 |
| `alpha` | 195 |
| `legacy` | 75 |
| `recovered` | 21 |
| `backup` | 6 |

### Canonical Game Era Histogram (`games.json`)

| Era | Canonical Games | Era | Canonical Games |
| --- | ---: | --- | ---: |
| `unknown` | 45,479 | `2016` | 178 |
| `2008` | 1,703 | `2017` | 147 |
| `2007` | 134 | `2018` | 41 |
| `2009` | 916 | `2019` | 19 |
| `2010` | 568 | `2020` | 28 |
| `2011` | 607 | `2021` | 21 |
| `2012` | 496 | `2022` | 8 |
| `2013` | 305 | `2023` | 13 |
| `2014` | 452 | `2024` | 9 |
| `2015` | 331 | `2025` | 3 |
| `2006` | 33 | `2026` | 2 |
| `2005` | 1 | `2004` | 1 |

## 2. Live HTTP E2E Assertions (`holywisp` + `curl`)

Executed via `python3 tools/rbx-archive/verify_e2e.py` against a live `build/release/holywisp --host 127.0.0.1 --port <ephemeral> --workers 1 --nginx-config <use roblox_archive;>` process with `HW_ARCHIVE_MANIFEST`, `HW_ARCHIVE_GAMES`, `HW_ARCHIVE_METADATA`, and `HW_ARCHIVE_MODERN` pointed at `tools/rbx-archive/*`.

**Result: 15 passed, 1 failed (16 checks).**

| # | Assertion | Route | Status | Evidence |
| -: | --- | --- | :---: | --- |
| 1 | `health_live_counts` | `GET /roblox/archive/health` | PASS | `200`, `backend="file"`, `games=51495`, `places=61232`, `metadata=20`, `modern=0` |
| 2 | `games_default_pagination_and_era_view` | `GET /roblox/archive/games` | PASS | `page=1`, `limit=50`, `total=51495`, `total_pages=1030`, `view="era"`, `len=50` |
| 3 | `games_page1_page2_disjoint` | `GET /roblox/archive/games?page=1..2&limit=10&sort=title` | PASS | 10 items each, `overlap=0` |
| 4 | `games_limit_clamped_500` | `GET /roblox/archive/games?limit=999` | PASS | Clamped to `limit=500`, `len=500` |
| 5 | `filter_era_2008` | `GET /roblox/archive/games?era=2008&limit=25` | PASS | `total=1703` (matches census), all 25 sampled items are era `2008` |
| 6 | `filter_uncopylocked` | `GET /roblox/archive/games?uncopylocked=1&limit=25` | PASS | `total=370` (matches census), all 25 have `has_uncopylocked=true` |
| 7 | `filter_q_crossroads` | `GET /roblox/archive/games?q=crossroads&limit=25` | PASS | `total=81`, all 25 match `"crossroads"` case-insensitively |
| 8 | `sort_variant_count_desc` | `GET /roblox/archive/games?sort=variant_count&limit=5` | PASS | Top 5 counts descending: `[550, 413, 328, 248, 196]` |
| 9 | `detail_default_is_era` | `GET /roblox/archive/games/pirates-1` | PASS | `view="era"`, real Wayback `metadata` (`epoch="2014"`), `modern` and `modern_diff` absent |
| 10 | `detail_view_modern_and_diff` | `GET /roblox/archive/games/pirates-1?view=modern` | PASS | `view="modern"`, `modern_diff` has keys `["era", "modern"]` (`modern=null` while `modern.json` absent) |
| 11 | `variants_endpoint_and_bytes` | `GET /roblox/archive/games/pirates-1/variants` | PASS | `variant_count=33`, `metadata` excluded, `all_bytes_gt0=true` |
| 12 | `variants_sha256_populated` | `GET /roblox/archive/games/pirates-1/variants` | **FAIL** | `0/33` non-empty `sha256` (`0/61,232` manifest-wide; IA XML metadata lacks `sha256` until files are downloaded and hashed) |
| 13 | `place_lookup_200` | `GET /roblox/archive/place/10001072360` | PASS | `200`, `name="place 10001072360 Stranger Things Chrissy Crumble.rbxlx"`, `bytes=3535774`, `kind="saveinstance"` |
| 14 | `place_lookup_404` | `GET /roblox/archive/place/999999999999999` | PASS | `404` JSON error |
| 15 | `modern_overlay_era_default_isolated` | `GET /roblox/archive/games/pirates-1` (with `modern.json` overlay) | PASS | `has_modern=true`, `view="era"`, sentinel modern value **not** leaked into default response |
| 16 | `modern_overlay_view_modern_diff` | `GET /roblox/archive/games/pirates-1?view=modern` (with overlay) | PASS | `modern.visits=987654321` returned; `modern_diff.era` carries real Wayback fields `['title', 'updated_date', 'likes', 'dislikes', 'price', 'is_published']` |

### Data-Pipeline Findings From E2E
1. **`sha256` is `null` across all 61,232 manifest rows**: Internet Archive item XML metadata provides `md5`/`sha1`/`crc32`, not `sha256`. The C catalog serves `sha256` faithfully when present (verified by `test_roblox_archive`), so populating `sha256` requires hashing downloaded files (or recording `sha1`/`md5` alongside `sha256`) in the harvester.
2. **`modern.json` not yet on disk**: `@modern-parity` had not yet written `tools/rbx-archive/modern.json` when this pass ran. Both the absent-file path (`has_modern=false`, `modern=null`) and the populated-file path (via temporary `HW_ARCHIVE_MODERN` overlay) were verified end-to-end.

## 3. Real Place-Load Smoke Test (`hw_rcc_place_load`)

Probed with a standalone C binary linked against `build/release/libholywisp-server.a` calling `hw_rcc_place_load()` (`src/apps/rcc_rooms.c:1194`) directly, without modifying `rcc_rooms.c`.

Note on `eszs` extraction: `host-bench:~/rbx-archive/data/eszs-roblox-place-archive-v-2.4.3/esz's Roblox Place Archive v2.4.3.7z.part` was still downloading (`512 MiB` downloaded so far), so no extracted `eszs` file was on disk yet. Six real archive places covering the remaining four categories plus a 2019 binary `.rbxl` (to exercise `SSTR` shared strings) were probed:

| Category | File | Size (B) | Magic Header | Parse | Classes | Instances | Shared Strings | Scripts (`NonEmpty/Total`: S / LS / MS) | Source Bytes | Exact Error |
| --- | --- | ---: | --- | :---: | ---: | ---: | ---: | --- | ---: | --- |
| 2008 classic | `#1 - Classic Nintendo Obstacle Course! HARD. (June 21st, 2008).rbxl` | 3,199,680 | `<roblox xmlns:` (XML) | FAIL | 0 | 0 | 0 | `0/0` | 0 | `not a binary .rbxl/.rbxm` |
| Uncopylocked (2008 XML) | `#1 - Bread Factory V 2 [UNCOPYLOCKED] (March 15th, 2008).rbxl` | 1,679,443 | `<roblox xmlns:` (XML) | FAIL | 0 | 0 | 0 | `0/0` | 0 | `not a binary .rbxl/.rbxm` |
| Uncopylocked (2015 binary) | `#19 - Goradiel Rpg - 4 [Uncopylocked] (January 6th, 2015).rbxl` | 1,011,730 | `<roblox!\x89\xff\r\n\x1a\n` | **PASS** | 91 | 33,617 | 0 | `22/22` (`12/12`, `5/5`, `5/5`) | 421,788 | — |
| Versioned (2015 binary) | `#1 (1.3b, 2015).rbxl` | 1,058,661 | `<roblox!\x89\xff\r\n\x1a\n` | **PASS** | 78 | 33,087 | 0 | `232/232` (`13/13`, `19/19`, `200/200`) | 811,825 | — |
| Modern `roblox-place-*` (from `host-bench`) | `place 10001072360 Stranger Things Chrissy Crumble.rbxlx` | 3,535,774 | `<!-- Saved by ` (XML) | FAIL | 0 | 0 | 0 | `0/0` | 0 | `not a binary .rbxl/.rbxm` |
| Alpha (2019 binary, `SSTR` test) | `#10 - School Detective Alpha 2.25 (May 18th, 2019).rbxl` | 169,095 | `<roblox!\x89\xff\r\n\x1a\n` | **PASS** | 83 | 4,465 | 1 | `201/201` (`178/178`, `23/23`, `0/0`) | 92,481 | — |

Key takeaway: **every binary `.rbxl` probed (3/3) parsed cleanly** and yielded 100% non-empty `Source` properties across all 455 `Script`/`LocalScript`/`ModuleScript` instances (`1,326,094` bytes of Lua/Luau source ready for `hw_luau_load_source()`).

## 4. Loader Limitations Found (`src/apps/rcc_rooms.c`)

1. **No XML `.rbxlx` / pre-2014 `.rbxl` support (`src/apps/rcc_rooms.c:48,1221`)**:
   - `hw_rcc_place_load()` requires the 14-byte binary signature `<roblox!\x89\xff\r\n\x1a\n` and immediately returns `"not a binary .rbxl/.rbxm"` otherwise.
   - Impact on the archive: rejects **100% of `.rbxlx` files (37,242 / 61,232 = 60.8%)** and **all pre-2014 classic `.rbxl` files (at least 6,676 dated `<= 2013`, plus XML files among the 16,095 undated `.rbxl` rows)** — because Roblox only introduced the binary `.rbxl` format in 2013, earlier `.rbxl` files are XML (`<roblox xmlns:xmime=...>`).
   - Supporting 2006–2013 classics and `saveinstance` `.rbxlx` places requires either an XML `.rbxlx` parser in `rcc_rooms.c` or an offline XML-to-binary converter (`rbx_xml` -> `rbx_binary`).
2. **64 MiB hard file size cap (`RCC_MAX_FILE_BYTES = 64u << 20`, `src/apps/rcc_rooms.c:40,1207`)**:
   - Files larger than 64 MiB fail with `"invalid place file size"`.
   - Impact on the archive: **583 / 61,232** rows (mostly large modern `roblox-place-*` dumps up to `181+ MiB`).
3. **Skipped binary property types (`src/apps/rcc_rooms.c:1043-1188`)**:
   - `parse_prop()` decodes `String`, `Content`, `Bool`, `Int32`, `Enum`, `BrickColor`, `Float`, `Vector2`, `Vector3`, `Color3`, `Color3uint8`, `Ref`, `CFrame`, and `OptionalCFrame`.
   - Other property types (`SharedString` `0x1C`, `Int64` `0x1B`, `Double` `0x05`, `UDim`/`UDim2`, `Font`, `UniqueId`, `Attributes`, `PhysicalProperties`) hit `default: c->pos = c->len; break;` and are silently skipped without failing the load. `SSTR` chunks themselves are parsed (`shared_string_count=1` on the 2019 file), and `Script`/`LocalScript`/`ModuleScript` `Source` (type `0x01` `String`) is unaffected.
4. **Optional Zstd dependency (`src/apps/rcc_rooms.c:877-887`)**:
   - Modern binary `.rbxl` files may use Zstd-compressed chunks (`magic == 0xFD2FB528`). `rcc_rooms.c` loads `libzstd` via `dlopen`; on hosts without `libzstd.so`, those chunks fail with `"chunk decompress failed"`.
