# HWPK v1 — Ultra-Compressed Game & Community Asset Pack Format

`HWPK` is holyWisp's pure-C11 container format (`src/engine/hwpk.{h,c}`) for packing thousands of Roblox places (`hw_rcc_place`) and generic community assets (meshes, textures, audio, scripts) into a single content-addressed, O(1) random-access, HTTP `Range`-request friendly archive.

## Goals & Properties

- **Zero new hard dependencies**: `libzstd.so.1` is loaded lazily via `hw_sys_dlopen()`. When `libzstd` is present, HWPK uses dictionary training (`ZDICT_trainFromBuffer`) + Long-Distance Matching (`windowLog` up to 27 = 128 MiB). When absent, it transparently falls back to uncompressed (`HW_HWPK_CODEC_RAW`) blocks.
- **Global String Table**: Class names, property names, asset URLs, and short identifiers (`< 64 B`) are interned once across the entire archive and referenced by unsigned LEB128 varint IDs.
- **Global Content-Addressed Store (CAS)**: Keyed by SHA-256. Every unique `Script`/`LocalScript`/`ModuleScript` `Source`, `SharedString`, large `BinaryString` (`>= 64 B`), mesh, or texture is stored **once** across all places and assets in the archive.
- **Columnar SoA + Domain-Aware Structural Coding**:
  - **RLE class-index stream** + **delta-zigzag-varint parent indices** and `Ref` properties.
  - **5-bit orientation ID** (`1..24`) for the 24 valid right-handed axis-aligned `CFrame` rotation matrices (0.625 bytes vs 36 bytes), with bit-exact verification and byte-transposed fallback for arbitrary rotations.
  - **Bit-exact 1/16-stud quantized delta-varint** for `CFrame` positions and `Vector3`/`Vector2`/`Float` columns, falling back to byte-transposed IEEE-754 floats whenever any value is not bit-identically representable at `1/16`-stud granularity.
  - **Bit-packed booleans** (1 bit per instance).
  - **Palette-indexed colors** (`BrickColor`, `Color3`, `Color3uint8`) with 0/1/2/4/8-bit packed indices.
  - **Byte-transposed fixed-width numerics** (`Int32`, `Int64`, `Double`, `UDim`, `UDim2`, `UniqueId`, etc.).
- **O(1) Random-Access & HTTP `Range` Streaming**: Fixed 80-byte header & footer, 64-byte CAS index records, and 112-byte Entry TOC records. Any single place or asset can be extracted in `< 2 ms` via `pread(2)` or an HTTP `Range` request without unpacking the archive.
- **End-to-End SHA-256 Integrity**:
  - Footer `index_sha256` covers `Header || CAS_Index || Entry_TOC`.
  - Every TOC record carries both `block_sha256` (verified *before* decompression) and `content_sha256` (verified *after* decompression).
  - Every CAS blob carries its uncompressed `sha256`.

## Binary Container Layout

All fixed-width header, TOC, CAS index, and footer fields are **little-endian**.

```
+----------------------------------------------------------------------+
| 1. Fixed Header (80 bytes @ offset 0)                                |
+----------------------------------------------------------------------+
| 2. Global String Table (compressed block @ strtab_offset)            |
+----------------------------------------------------------------------+
| 3. Zstd Dictionary (optional @ dict_offset, length dict_len)         |
+----------------------------------------------------------------------+
| 4. Global CAS Blobs (independently compressed deduplicated blobs)    |
+----------------------------------------------------------------------+
| 5. Place Entry Blocks (independently compressed SoA or raw blocks)   |
+----------------------------------------------------------------------+
| 6. CAS Index Table (cas_count * 64 bytes @ cas_index_offset)         |
+----------------------------------------------------------------------+
| 7. Entry TOC Table (toc_count * 112 bytes @ toc_offset)              |
+----------------------------------------------------------------------+
| 8. Fixed Footer (80 bytes @ EOF - 80)                                |
+----------------------------------------------------------------------+
```

### Fixed Header (`80 bytes`, offset `0`)

| Offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 8 | `char[8]` | `magic` = `"HWPK\x01\x00\r\n"` |
| 8 | 2 | `u16` | `version` = `1` |
| 10 | 2 | `u16` | `header_size` = `80` |
| 12 | 4 | `u32` | `flags` (`bit0=HAS_DICT`, `bit1=LDM`, `bit2=STRTAB_ZSTD`, `bit3=TOC_SORTED_ID`) |
| 16 | 8 | `u64` | `strtab_offset` |
| 24 | 4 | `u32` | `strtab_comp_len` |
| 28 | 4 | `u32` | `strtab_raw_len` |
| 32 | 8 | `u64` | `dict_offset` (0 if none) |
| 40 | 4 | `u32` | `dict_len` (0 if none) |
| 44 | 4 | `u32` | `strtab_count` |
| 48 | 8 | `u64` | `cas_index_offset` |
| 56 | 4 | `u32` | `cas_count` |
| 60 | 4 | `u32` | `toc_count` |
| 64 | 8 | `u64` | `toc_offset` |
| 72 | 8 | `u64` | `file_size` |

### CAS Index Record (`64 bytes` each @ `cas_index_offset`)

| Offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 32 | `u8[32]` | `sha256` of uncompressed blob |
| 32 | 8 | `u64` | `offset` in file |
| 40 | 4 | `u32` | `comp_len` (on-disk bytes) |
| 44 | 4 | `u32` | `raw_len` (uncompressed bytes) |
| 48 | 1 | `u8` | `codec` (`0=raw`, `1=zstd`, `2=zstd+dict`) |
| 49 | 1 | `u8` | `kind` (`0=generic`, `1=script`, `2=shared_str`, `3=bin_str`, `4=mesh`, `5=texture`) |
| 50 | 2 | `u16` | reserved (`0`) |
| 52 | 4 | `u32` | `ref_count` |
| 56 | 8 | `u64` | reserved (`0`) |

### Entry TOC Record (`112 bytes` each @ `toc_offset`)

| Offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 8 | `u64` | `place_id` (or `asset_id`) |
| 8 | 8 | `u64` | `offset` of compressed block in file |
| 16 | 4 | `u32` | `comp_len` (on-disk bytes) |
| 20 | 4 | `u32` | `raw_len` (uncompressed bytes) |
| 24 | 1 | `u8` | `kind` (`1=PLACE`, `2=ASSET`) |
| 25 | 1 | `u8` | `codec` (`0=raw`, `1=zstd`, `2=zstd+dict`) |
| 26 | 2 | `u16` | `flags` (`bit0=USES_CAS`, `bit1=COLUMNAR_SOA`) |
| 28 | 4 | `u32` | `name_str_id` (`0xFFFFFFFF` if none) |
| 32 | 32 | `u8[32]` | `block_sha256` (on-disk compressed bytes) |
| 64 | 32 | `u8[32]` | `content_sha256` (uncompressed payload / raw asset) |
| 96 | 16 | `u32[4]` | `meta0..meta3` (`PLACE`: class/inst/shared_str counts; `ASSET`: mime_str_id, cas_id, cas_kind, 0) |

### Fixed Footer (`80 bytes`, at `EOF - 80`)

| Offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 8 | `char[8]` | `magic` = `"HWPKEND\x01"` |
| 8 | 8 | `u64` | `cas_index_offset` |
| 16 | 4 | `u32` | `cas_count` |
| 20 | 4 | `u32` | `toc_count` |
| 24 | 8 | `u64` | `toc_offset` |
| 32 | 8 | `u64` | `strtab_offset` |
| 40 | 4 | `u32` | `strtab_comp_len` |
| 44 | 4 | `u32` | `strtab_raw_len` |
| 48 | 32 | `u8[32]` | `index_sha256` = `SHA-256(Header || CAS_Index || Entry_TOC)` |

## Global String Table Format

Uncompressed payload:
```
[varint count]
repeat count times:
  [varint byte_len][raw UTF-8 bytes]
```

## HTTP `Range` Extraction Protocol

To extract a single place or asset from a remote `.hwpk` file (e.g. via `rclone serve http` or S3/R2):
1. `GET` `Range: bytes=-80` (or `bytes=0-79`) -> parse Footer/Header for `toc_offset`, `toc_count`, `cas_index_offset`, `cas_count`, `strtab_offset`, `dict_offset`.
2. `GET` `Range: bytes=toc_offset-(toc_offset + toc_count*112 - 1)` -> locate entry by `place_id` or `content_sha256`.
3. `GET` `Range: bytes=entry.offset-(entry.offset + entry.comp_len - 1)` -> verify `block_sha256`, decompress, verify `content_sha256`.

## Real-Archive Benchmarks

Measured with `build/release/test_hwpk --bench --level 19` (`libzstd 1.5.7` via lazy `dlopen`, dictionary training + LDM `windowLog=27`, 0 failures, 100% lossless round-trip):

| Corpus | Places | Raw Bytes | `.hwpk` Bytes | Ratio | Bytes / Place | Extrapolated 100M Places | CAS Blobs (Refs) |
|---|---:|---:|---:|---:|---:|---:|---|
| `Baseplate.rbxl` (binary `.rbxl`) | 1 | 10,019 | 2,203 | **4.55x** | 2,203 B (2.15 KiB) | **0.20 TiB** | 0 (0) |
| `assets/dynablocks` (`.rbxl`) | 6 | 11,850,189 | 52,215 | **226.95x** | 8,703 B (8.50 KiB) | **0.79 TiB** | 2 (2) |
| `eszs-roblox-place-archive` (2006 `.rbxl`) | 100 | 253,797,939 | 1,207,488 | **210.19x** | 12,075 B (11.79 KiB) | **1.10 TiB** | 175 (2,114) |
| `roblox-place-*` (modern `.rbxlx`) | 15 | 59,677,500 | 2,352,134 | **25.37x** | 156,809 B (153.13 KiB) | **14.26 TiB** | 802 (2,438) |
| **Combined Multi-Era Corpus** | **122** | **325,335,647** | **3,620,474** | **89.86x** | **29,676 B (28.98 KiB)** | **2.70 TiB** | **977 (4,554)** |

Random-access extraction latency: `0.030 ms` for `Baseplate.rbxl` and `0.025–0.042 ms` from a 1,000-place `.hwpk` archive on disk (`pread(2)` + SHA-256 verification + Zstd dictionary decompression).
