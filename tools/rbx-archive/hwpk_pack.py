#!/usr/bin/env python3
"""
hwpk_pack.py - Streaming batch & mega-chunk packer for Roblox places (.rbxl/.rbxlx) and assets into HWPK v1.

Produces exact HWPK v1 binary containers matching `src/engine/hwpk.h`:
  [0 .. 79]            Header (80 bytes, magic "HWPK\\x01\\x00\\r\\n")
  [strtab_offset ..]   String Table ([ULEB128 count] + [ULEB128 len][UTF-8 bytes], optional Zstd)
  [dict_offset ..]     Optional Zstd Dictionary (omitted when 0)
  [cas_blobs ..]       Content-Addressed Store blobs (SHA-256 deduplicated)
  [entry_blocks ..]    Independently compressed Place blocks (HTTP Range friendly)
  [cas_index_offset..] CAS Index Table (cas_count * 64-byte LE records)
  [toc_offset ..]      Entry TOC Table (toc_count * 112-byte LE records, sorted by place_id)
  [EOF - 80 .. EOF]    Footer (80 bytes, magic "HWPKEND\\x01", index_sha256 = SHA256(Header||CAS||TOC))

Streaming disk-backed blob staging keeps RSS well under 512 MiB even for 5,000-place / 40 GiB mega-chunks.
Pure Python 3 stdlib + optional ctypes libzstd.so.1 (automatic RAW fallback if libzstd is absent).
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import mimetypes
import os
import re
import resource
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any


HWPK_MAGIC = b"HWPK\x01\x00\r\n"
HWPK_FOOTER_MAGIC = b"HWPKEND\x01"
HWPK_VERSION = 1
HWPK_HEADER_SIZE = 80
HWPK_FOOTER_SIZE = 80
HWPK_CAS_RECORD_SIZE = 64
HWPK_TOC_RECORD_SIZE = 112
HWPK_STR_NONE = 0xFFFFFFFF
HWPK_CAS_NONE = 0xFFFFFFFF

HWPK_FLAG_STRTAB_ZSTD = 1 << 2
HWPK_FLAG_TOC_SORTED_ID = 1 << 3

HWPK_CODEC_RAW = 0
HWPK_CODEC_ZSTD = 1

HWPK_ENTRY_PLACE = 1
HWPK_ENTRY_ASSET = 2

HWPK_CAS_GENERIC = 0
HWPK_CAS_SCRIPT = 1
HWPK_CAS_MESH = 4
HWPK_CAS_TEXTURE = 5

ZSTD_c_compressionLevel = 100
ZSTD_c_nbWorkers = 400

PLACE_EXTS = {".rbxl", ".rbxlx"}
SKIP_EXTS = {".hwpk", ".part", ".tmp", ".download", ".aria2", ".sha256", ".7z", ".zip", ".tar", ".gz"}
MAX_ENTRY_BYTES = 0x7FFFFFFF  # Safe cap well under u32 max and single-place RAM ceiling

PLACE_ID_RE = re.compile(r"(?:roblox-place-|place[\s_-]+|\bID[\s_-]+)(\d{1,18})", re.I)
NUM_NAME_RE = re.compile(r"^(\d{1,18})(?:[\s_.-]|$)")


class ZstdCompressor:
    def __init__(self, force_raw: bool = False, level: int = 9, threads: int = 4) -> None:
        self.available = False
        self.level = int(level)
        self.threads = int(threads)
        self._lib: ctypes.CDLL | None = None
        self._cctx: ctypes.c_void_p | None = None
        if force_raw:
            return
        for name in ("libzstd.so.1", "libzstd.so", "libzstd.dylib"):
            try:
                lib = ctypes.CDLL(name)
                lib.ZSTD_compressBound.argtypes = [ctypes.c_size_t]
                lib.ZSTD_compressBound.restype = ctypes.c_size_t
                lib.ZSTD_compress.argtypes = [
                    ctypes.c_void_p,
                    ctypes.c_size_t,
                    ctypes.c_void_p,
                    ctypes.c_size_t,
                    ctypes.c_int,
                ]
                lib.ZSTD_compress.restype = ctypes.c_size_t
                lib.ZSTD_isError.argtypes = [ctypes.c_size_t]
                lib.ZSTD_isError.restype = ctypes.c_uint
                lib.ZSTD_createCCtx.argtypes = []
                lib.ZSTD_createCCtx.restype = ctypes.c_void_p
                lib.ZSTD_freeCCtx.argtypes = [ctypes.c_void_p]
                lib.ZSTD_freeCCtx.restype = ctypes.c_size_t
                lib.ZSTD_CCtx_setParameter.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]
                lib.ZSTD_CCtx_setParameter.restype = ctypes.c_size_t
                lib.ZSTD_compress2.argtypes = [
                    ctypes.c_void_p,
                    ctypes.c_void_p,
                    ctypes.c_size_t,
                    ctypes.c_void_p,
                    ctypes.c_size_t,
                ]
                lib.ZSTD_compress2.restype = ctypes.c_size_t
                self._lib = lib
                self._cctx = lib.ZSTD_createCCtx()
                if self._cctx:
                    lib.ZSTD_CCtx_setParameter(self._cctx, ZSTD_c_compressionLevel, self.level)
                    if self.threads > 1:
                        lib.ZSTD_CCtx_setParameter(self._cctx, ZSTD_c_nbWorkers, self.threads)
                self.available = True
                break
            except (OSError, AttributeError):
                continue

    def close(self) -> None:
        if self._lib and self._cctx:
            self._lib.ZSTD_freeCCtx(self._cctx)
            self._cctx = None

    def compress(self, data: bytes, level: int | None = None) -> tuple[bytes, int]:
        if not self.available or not self._lib or len(data) < 64:
            return data, HWPK_CODEC_RAW
        bound = int(self._lib.ZSTD_compressBound(len(data)))
        dst = ctypes.create_string_buffer(bound)
        if self._cctx and (level is None or level == self.level):
            rc = int(self._lib.ZSTD_compress2(self._cctx, dst, bound, data, len(data)))
        else:
            lvl = self.level if level is None else int(level)
            rc = int(self._lib.ZSTD_compress(dst, bound, data, len(data), lvl))
        if self._lib.ZSTD_isError(rc) or rc >= len(data):
            return data, HWPK_CODEC_RAW
        return dst.raw[:rc], HWPK_CODEC_ZSTD


def encode_uleb128(val: int) -> bytes:
    out = bytearray()
    while True:
        b = val & 0x7F
        val >>= 7
        if val:
            b |= 0x80
        out.append(b)
        if not val:
            break
    return bytes(out)


def infer_place_id(path: Path, rel_path: str) -> int:
    for text in (path.name, path.parent.name, rel_path):
        m = PLACE_ID_RE.search(text)
        if m:
            v = int(m.group(1))
            if 0 < v < (1 << 64):
                return v
    m = NUM_NAME_RE.match(path.stem)
    if m:
        v = int(m.group(1))
        if 0 < v < (1 << 64):
            return v
    h = hashlib.sha256(rel_path.encode("utf-8")).digest()
    return int.from_bytes(h[:8], "little") & ((1 << 63) - 1)


def infer_cas_kind(path: Path) -> int:
    ext = path.suffix.lower()
    if ext in (".lua", ".luau", ".txt", ".json", ".xml"):
        return HWPK_CAS_SCRIPT
    if ext in (".mesh", ".rbxm", ".obj", ".fbx", ".glb", ".gltf"):
        return HWPK_CAS_MESH
    if ext in (".png", ".jpg", ".jpeg", ".webp", ".dds", ".bmp", ".tga"):
        return HWPK_CAS_TEXTURE
    return HWPK_CAS_GENERIC


def current_rss_mib() -> float:
    # ru_maxrss is KiB on Linux
    return resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1024.0


class StreamingHwpkBuilder:
    """Disk-backed streaming HWPK v1 builder: keeps RSS tiny even for 5,000-place mega-chunks."""

    def __init__(self, zstd: ZstdCompressor, stage_dir: Path, level: int = 9) -> None:
        self.zstd = zstd
        self.level = level
        self.strings: list[str] = []
        self.string_map: dict[str, int] = {}
        self.cas_entries: list[dict[str, Any]] = []
        self.cas_map: dict[bytes, int] = {}
        self.places: list[dict[str, Any]] = []
        self.assets: list[dict[str, Any]] = []
        self.raw_bytes_total = 0
        self.comp_bytes_total = 0
        self.dedup_saved_bytes = 0

        stage_dir.mkdir(parents=True, exist_ok=True)
        fd, tmp_name = tempfile.mkstemp(prefix=".hwpk_stage_", suffix=".blobs", dir=str(stage_dir))
        self._blob_path = Path(tmp_name)
        self._blob_fp = os.fdopen(fd, "w+b")
        self._blob_pos = 0

    def close(self) -> None:
        if self._blob_fp and not self._blob_fp.closed:
            self._blob_fp.close()
        try:
            if self._blob_path.exists():
                self._blob_path.unlink()
        except OSError:
            pass

    def intern(self, s: str) -> int:
        idx = self.string_map.get(s)
        if idx is not None:
            return idx
        idx = len(self.strings)
        self.strings.append(s)
        self.string_map[s] = idx
        return idx

    def _intern_blob(self, content_sha: bytes, data: bytes, cas_kind: int) -> int:
        cas_id = self.cas_map.get(content_sha)
        if cas_id is not None:
            self.cas_entries[cas_id]["ref_count"] += 1
            self.dedup_saved_bytes += len(data)
            return cas_id

        comp, codec = self.zstd.compress(data, self.level)
        block_sha = hashlib.sha256(comp).digest()
        rel_off = self._blob_pos
        self._blob_fp.write(comp)
        self._blob_pos += len(comp)
        self.comp_bytes_total += len(comp)

        cas_id = len(self.cas_entries)
        self.cas_map[content_sha] = cas_id
        self.cas_entries.append(
            {
                "sha256": content_sha,
                "rel_offset": rel_off,
                "comp_len": len(comp),
                "raw_len": len(data),
                "codec": codec,
                "kind": cas_kind,
                "block_sha256": block_sha,
                "ref_count": 1,
            }
        )
        return cas_id

    def add_place(self, place_id: int, name: str, data: bytes) -> None:
        content_sha = hashlib.sha256(data).digest()
        cas_id = self._intern_blob(content_sha, data, HWPK_CAS_GENERIC)
        self.places.append(
            {
                "place_id": place_id,
                "name_str_id": self.intern(name),
                "cas_id": cas_id,
            }
        )
        self.raw_bytes_total += len(data)

    def add_asset(self, asset_id: int, name: str, mime: str, cas_kind: int, data: bytes) -> None:
        content_sha = hashlib.sha256(data).digest()
        cas_id = self._intern_blob(content_sha, data, cas_kind)
        self.assets.append(
            {
                "asset_id": asset_id,
                "name_str_id": self.intern(name),
                "mime_str_id": self.intern(mime),
                "cas_id": cas_id,
                "cas_kind": cas_kind,
            }
        )
        self.raw_bytes_total += len(data)

    def write(self, out_path: Path) -> dict[str, Any]:
        self._blob_fp.flush()

        # Encode string table: [ULEB128 count] + [ULEB128 len][utf8]
        st_buf = bytearray(encode_uleb128(len(self.strings)))
        for s in self.strings:
            b = s.encode("utf-8")
            st_buf.extend(encode_uleb128(len(b)))
            st_buf.extend(b)
        strtab_raw = bytes(st_buf)
        strtab_comp, strtab_codec = self.zstd.compress(strtab_raw, self.level)

        flags = HWPK_FLAG_TOC_SORTED_ID
        if strtab_codec == HWPK_CODEC_ZSTD:
            flags |= HWPK_FLAG_STRTAB_ZSTD

        strtab_offset = HWPK_HEADER_SIZE
        blobs_base_offset = strtab_offset + len(strtab_comp)
        cas_index_offset = blobs_base_offset + self._blob_pos

        cas_index_bytes = bytearray()
        for c in self.cas_entries:
            abs_off = blobs_base_offset + c["rel_offset"]
            c["abs_offset"] = abs_off
            rec = struct.pack(
                "<32sQIIBBHIQ",
                c["sha256"],
                abs_off,
                c["comp_len"],
                c["raw_len"],
                c["codec"],
                c["kind"],
                0,
                c["ref_count"],
                0,
            )
            cas_index_bytes.extend(rec)

        toc_items: list[tuple[int, bytes]] = []
        for p in self.places:
            c = self.cas_entries[p["cas_id"]]
            rec = struct.pack(
                "<QQIIBBHI32s32sIIII",
                p["place_id"],
                c["abs_offset"],
                c["comp_len"],
                c["raw_len"],
                HWPK_ENTRY_PLACE,
                c["codec"],
                0,
                p["name_str_id"],
                c["block_sha256"],
                c["sha256"],
                0,
                0,
                0,
                0,
            )
            toc_items.append((p["place_id"], rec))

        for a in self.assets:
            c = self.cas_entries[a["cas_id"]]
            rec = struct.pack(
                "<QQIIBBHI32s32sIIII",
                a["asset_id"],
                c["abs_offset"],
                c["comp_len"],
                c["raw_len"],
                HWPK_ENTRY_ASSET,
                c["codec"],
                0,
                a["name_str_id"],
                c["block_sha256"],
                c["sha256"],
                a["mime_str_id"],
                a["cas_id"],
                a["cas_kind"],
                0,
            )
            toc_items.append((a["asset_id"], rec))

        toc_items.sort(key=lambda x: x[0])
        toc_offset = cas_index_offset + len(cas_index_bytes)
        toc_bytes = b"".join(rec for _, rec in toc_items)
        file_size = toc_offset + len(toc_bytes) + HWPK_FOOTER_SIZE

        header_bytes = struct.pack(
            "<8sHHIQIIQIIQIIQQ",
            HWPK_MAGIC,
            HWPK_VERSION,
            HWPK_HEADER_SIZE,
            flags,
            strtab_offset,
            len(strtab_comp),
            len(strtab_raw),
            0,
            0,
            len(self.strings),
            cas_index_offset,
            len(self.cas_entries),
            len(toc_items),
            toc_offset,
            file_size,
        )

        idx_hasher = hashlib.sha256()
        idx_hasher.update(header_bytes)
        idx_hasher.update(cas_index_bytes)
        idx_hasher.update(toc_bytes)
        index_sha256 = idx_hasher.digest()

        footer_bytes = struct.pack(
            "<8sQIIQQII32s",
            HWPK_FOOTER_MAGIC,
            cas_index_offset,
            len(self.cas_entries),
            len(toc_items),
            toc_offset,
            strtab_offset,
            len(strtab_comp),
            len(strtab_raw),
            index_sha256,
        )

        out_path.parent.mkdir(parents=True, exist_ok=True)
        tmp_path = out_path.with_suffix(out_path.suffix + ".tmp")
        pack_hasher = hashlib.sha256()

        self._blob_fp.seek(0)
        with tmp_path.open("wb") as out_f:
            for chunk in (header_bytes, strtab_comp):
                out_f.write(chunk)
                pack_hasher.update(chunk)
            while True:
                buf = self._blob_fp.read(4 * 1024 * 1024)
                if not buf:
                    break
                out_f.write(buf)
                pack_hasher.update(buf)
            for chunk in (bytes(cas_index_bytes), toc_bytes, footer_bytes):
                out_f.write(chunk)
                pack_hasher.update(chunk)

        os.replace(tmp_path, out_path)
        self.close()

        return {
            "name": out_path.name,
            "size": file_size,
            "sha256": pack_hasher.hexdigest(),
            "places": len(self.places),
            "assets": len(self.assets),
            "cas_blobs": len(self.cas_entries),
            "dedup_saved_bytes": self.dedup_saved_bytes,
            "raw_bytes": self.raw_bytes_total,
            "ratio": round(self.raw_bytes_total / file_size, 3) if file_size > 0 else 1.0,
        }


def collect_files(inputs: list[Path], max_files: int | None) -> list[tuple[Path, str]]:
    found: list[tuple[Path, str]] = []
    for root in inputs:
        if root.is_file():
            found.append((root, root.name))
            continue
        if not root.is_dir():
            continue
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames.sort()
            for fn in sorted(filenames):
                p = Path(dirpath) / fn
                if p.suffix.lower() in SKIP_EXTS:
                    continue
                try:
                    st = p.stat()
                except OSError:
                    continue
                if st.st_size <= 0 or st.st_size > MAX_ENTRY_BYTES:
                    continue
                rel = str(p.relative_to(root))
                found.append((p, rel))
                if max_files and len(found) >= max_files:
                    return found
    return found


def verify_hwpk_file(path: Path) -> dict[str, Any]:
    size = path.stat().st_size
    if size < HWPK_HEADER_SIZE + HWPK_FOOTER_SIZE:
        raise ValueError("file too small for HWPK v1")
    with path.open("rb") as f:
        hdr_raw = f.read(HWPK_HEADER_SIZE)
        f.seek(size - HWPK_FOOTER_SIZE)
        ftr_raw = f.read(HWPK_FOOTER_SIZE)

        magic, ver, hsz, flags, st_off, st_clen, st_rlen, d_off, d_len, st_cnt, cas_off, cas_cnt, toc_cnt, toc_off, fsz = (
            struct.unpack("<8sHHIQIIQIIQIIQQ", hdr_raw)
        )
        if magic != HWPK_MAGIC or ver != HWPK_VERSION or hsz != HWPK_HEADER_SIZE or fsz != size:
            raise ValueError("invalid HWPK v1 header")

        f_magic, f_cas_off, f_cas_cnt, f_toc_cnt, f_toc_off, f_st_off, f_st_clen, f_st_rlen, f_sha = struct.unpack(
            "<8sQIIQQII32s", ftr_raw
        )
        if f_magic != HWPK_FOOTER_MAGIC:
            raise ValueError("invalid HWPK v1 footer magic")

        f.seek(cas_off)
        cas_raw = f.read(cas_cnt * HWPK_CAS_RECORD_SIZE)
        f.seek(toc_off)
        toc_raw = f.read(toc_cnt * HWPK_TOC_RECORD_SIZE)

    actual_sha = hashlib.sha256(hdr_raw + cas_raw + toc_raw).digest()
    return {
        "file": str(path),
        "size": size,
        "version": ver,
        "flags": flags,
        "strtab_count": st_cnt,
        "cas_count": cas_cnt,
        "toc_count": toc_cnt,
        "index_sha256_ok": actual_sha == f_sha,
    }


def cmd_pack(args: argparse.Namespace) -> int:
    zstd = ZstdCompressor(force_raw=args.raw, level=args.level, threads=args.threads)
    inputs = [Path(s).expanduser().resolve() for s in args.inputs]
    out_dir = Path(args.out).expanduser().resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    files = collect_files(inputs, args.max_files)
    if not files:
        print("error: no input files found", file=sys.stderr)
        zstd.close()
        return 1

    max_pack_bytes = int(args.max_pack_mb) * 1024 * 1024
    pack_idx = 0
    packs_meta: list[dict[str, Any]] = []
    builder = StreamingHwpkBuilder(zstd, out_dir, level=args.level)

    def flush_pack() -> None:
        nonlocal pack_idx, builder
        if not builder.places and not builder.assets:
            return
        pack_idx += 1
        out_name = f"{args.prefix}_{pack_idx:04d}.hwpk"
        out_path = out_dir / out_name
        meta = builder.write(out_path)
        packs_meta.append(meta)
        print(
            f"Wrote {out_name}: {meta['places']} places, {meta['assets']} assets, "
            f"{meta['raw_bytes']} -> {meta['size']} bytes ({meta['ratio']}x, RSS={current_rss_mib():.1f} MiB)",
            flush=True,
        )
        builder = StreamingHwpkBuilder(zstd, out_dir, level=args.level)

    try:
        for path, rel in files:
            try:
                data = path.read_bytes()
            except OSError as exc:
                print(f"warn: skipping unreadable {path}: {exc}", file=sys.stderr)
                continue

            if (builder.places or builder.assets) and (builder.comp_bytes_total + len(data) > max_pack_bytes):
                flush_pack()

            ext = path.suffix.lower()
            if ext in PLACE_EXTS:
                pid = infer_place_id(path, rel)
                builder.add_place(pid, path.name, data)
            else:
                aid = infer_place_id(path, rel)
                mime, _ = mimetypes.guess_type(path.name)
                builder.add_asset(aid, path.name, mime or "application/octet-stream", infer_cas_kind(path), data)

        flush_pack()
    finally:
        builder.close()
        zstd.close()

    manifest = {
        "version": 1,
        "pack_count": len(packs_meta),
        "total_bytes": sum(m["size"] for m in packs_meta),
        "total_raw_bytes": sum(m["raw_bytes"] for m in packs_meta),
        "packs": packs_meta,
    }
    (out_dir / "packs_manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Manifest written: {out_dir / 'packs_manifest.json'} ({len(packs_meta)} packs)")
    return 0


def classify_bucket(rel_path: str) -> str:
    top = rel_path.split("/", 1)[0]
    if top.startswith("eszs-roblox-place-archive"):
        return "eszs_classic"
    if top.startswith("roblox-place-"):
        return "roblox_places"
    if top.startswith("roblox-rbxlx-bulk-archive"):
        return "bulk_archive"
    return "misc_archive"


def find_rclone_bin() -> str:
    local = Path.home() / ".local" / "bin" / "rclone"
    if local.is_file() and os.access(local, os.X_OK):
        return str(local)
    found = shutil.which("rclone")
    if found:
        return found
    raise SystemExit("error: rclone binary not found")


def harvest_is_running() -> bool:
    try:
        out = subprocess.run(["pgrep", "-f", "harvest.py"], capture_output=True, text=True, check=False)
        return out.returncode == 0
    except OSError:
        return False


def cmd_mega_offload(args: argparse.Namespace) -> int:
    data_dir = Path(args.data_dir).expanduser().resolve()
    out_dir = Path(args.out_dir).expanduser().resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    rclone_bin = find_rclone_bin() if args.remote else ""

    ledger_path = out_dir / "packed_ledger.jsonl"
    manifest_path = out_dir / "packs_manifest.json"
    sha_path = out_dir / "packs.sha256"

    packed_rel: set[str] = set()
    if ledger_path.exists():
        for line in ledger_path.read_text(encoding="utf-8").splitlines():
            if not line.strip():
                continue
            try:
                rec = json.loads(line)
                packed_rel.add(rec["rel"])
            except Exception:
                continue

    packs_meta: list[dict[str, Any]] = []
    if manifest_path.exists():
        try:
            old_m = json.loads(manifest_path.read_text(encoding="utf-8"))
            packs_meta = list(old_m.get("packs", []))
        except Exception:
            packs_meta = []

    zstd = ZstdCompressor(force_raw=args.raw, level=args.level, threads=args.threads)
    packs_done_this_run = 0
    max_raw_bytes = int(args.max_raw_gb * 1024 * 1024 * 1024)

    def next_pack_index(bucket: str) -> int:
        pat = re.compile(rf"^{re.escape(bucket)}_(\d+)\.hwpk$")
        mx = 0
        for m in packs_meta:
            mm = pat.match(str(m.get("name", "")))
            if mm:
                mx = max(mx, int(mm.group(1)))
        for p in out_dir.glob(f"{bucket}_*.hwpk"):
            mm = pat.match(p.name)
            if mm:
                mx = max(mx, int(mm.group(1)))
        return mx + 1

    def write_manifests() -> None:
        manifest = {
            "version": 1,
            "pack_count": len(packs_meta),
            "total_bytes": sum(int(m.get("size", 0)) for m in packs_meta),
            "total_raw_bytes": sum(int(m.get("raw_bytes", 0)) for m in packs_meta),
            "packs": packs_meta,
        }
        manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        sha_lines = [f"{m['sha256']}  {m['name']}\n" for m in packs_meta if m.get("sha256")]
        sha_path.write_text("".join(sha_lines), encoding="utf-8")

    def upload_and_verify(pack_path: Path) -> bool:
        if not args.remote:
            return True
        files_to_push = [pack_path, manifest_path, sha_path]
        for fpath in files_to_push:
            cmd = [
                rclone_bin,
                "copyto",
                str(fpath),
                f"{args.remote.rstrip('/')}/{fpath.name}",
                "--bind",
                "0.0.0.0",
                "--drive-chunk-size",
                "64M",
                "--checksum",
                "--retries",
                "5",
                "--stats-one-line",
            ]
            rc = subprocess.run(cmd, check=False).returncode
            if rc != 0:
                print(f"error: rclone copyto failed for {fpath.name} (rc={rc})", file=sys.stderr, flush=True)
                return False

        chk_cmd = [
            rclone_bin,
            "check",
            str(out_dir),
            args.remote,
            "--bind",
            "0.0.0.0",
            "--one-way",
            "--checksum",
            "--include",
            pack_path.name,
            "--include",
            manifest_path.name,
            "--include",
            sha_path.name,
        ]
        chk = subprocess.run(chk_cmd, check=False).returncode
        if chk != 0:
            print(f"error: rclone check failed for {pack_path.name} (rc={chk})", file=sys.stderr, flush=True)
            return False
        return True

    try:
        while True:
            now = time.time()
            buckets: dict[str, list[tuple[Path, str, int]]] = {}
            for dirpath, dirnames, filenames in os.walk(data_dir):
                dirnames.sort()
                for fn in sorted(filenames):
                    p = Path(dirpath) / fn
                    if p.suffix.lower() not in PLACE_EXTS:
                        continue
                    rel = str(p.relative_to(data_dir))
                    if rel in packed_rel:
                        continue
                    try:
                        st = p.stat()
                    except OSError:
                        continue
                    if st.st_size <= 0 or st.st_size > MAX_ENTRY_BYTES:
                        continue
                    if now - st.st_mtime < args.min_age_sec:
                        continue
                    b = classify_bucket(rel)
                    buckets.setdefault(b, []).append((p, rel, st.st_size))

            # Prioritize largest classic/ready buckets first
            ordered_buckets = sorted(buckets.keys(), key=lambda k: (k != "eszs_classic", k != "roblox_places", k))
            did_work = False
            harvest_active = harvest_is_running()

            for bucket in ordered_buckets:
                items = buckets[bucket]
                # While harvest is still actively downloading, wait for full mega-chunks unless flushing
                if not args.flush_partial and harvest_active and len(items) < args.min_chunk_places:
                    continue

                pos = 0
                while pos < len(items):
                    chunk: list[tuple[Path, str, int]] = []
                    chunk_raw = 0
                    while pos < len(items) and len(chunk) < args.places_per_pack:
                        if chunk and chunk_raw + items[pos][2] > max_raw_bytes:
                            break
                        chunk.append(items[pos])
                        chunk_raw += items[pos][2]
                        pos += 1

                    if (
                        not args.flush_partial
                        and harvest_active
                        and len(chunk) < args.min_chunk_places
                        and chunk_raw < max_raw_bytes
                    ):
                        break

                    idx = next_pack_index(bucket)
                    pack_name = f"{bucket}_{idx:04d}.hwpk"
                    pack_path = out_dir / pack_name
                    t0 = time.time()
                    print(
                        f"[mega-offload] Packing {pack_name}: {len(chunk)} places "
                        f"({chunk_raw / (1024**3):.2f} GiB raw, level={args.level}, threads={args.threads})...",
                        flush=True,
                    )

                    builder = StreamingHwpkBuilder(zstd, out_dir, level=args.level)
                    chunk_rels: list[str] = []
                    try:
                        for i, (p, rel, _) in enumerate(chunk, 1):
                            try:
                                data = p.read_bytes()
                            except OSError as exc:
                                print(f"warn: skip unreadable {rel}: {exc}", file=sys.stderr, flush=True)
                                continue
                            pid = infer_place_id(p, rel)
                            builder.add_place(pid, p.name, data)
                            chunk_rels.append(rel)
                            if i % 500 == 0:
                                print(
                                    f"  ... {pack_name}: {i}/{len(chunk)} places, "
                                    f"raw={builder.raw_bytes_total/(1024**3):.2f} GiB -> "
                                    f"comp={builder.comp_bytes_total/(1024**2):.1f} MiB, "
                                    f"RSS={current_rss_mib():.1f} MiB",
                                    flush=True,
                                )
                        if not chunk_rels:
                            builder.close()
                            continue
                        meta = builder.write(pack_path)
                    finally:
                        builder.close()

                    ver = verify_hwpk_file(pack_path)
                    if not ver["index_sha256_ok"]:
                        raise RuntimeError(f"index_sha256 verification failed on {pack_path}")

                    elapsed = time.time() - t0
                    meta["bucket"] = bucket
                    meta["elapsed_sec"] = round(elapsed, 2)
                    packs_meta.append(meta)
                    write_manifests()

                    print(
                        f"[mega-offload] Built & verified {pack_name} in {elapsed:.1f}s: "
                        f"{meta['places']} places, {meta['raw_bytes']/(1024**3):.2f} GiB -> "
                        f"{meta['size']/(1024**2):.1f} MiB ({meta['ratio']}x, "
                        f"CAS dedup saved {meta['dedup_saved_bytes']/(1024**2):.1f} MiB, "
                        f"maxRSS={current_rss_mib():.1f} MiB)",
                        flush=True,
                    )

                    if not upload_and_verify(pack_path):
                        packs_meta.pop()
                        write_manifests()
                        return 1

                    with ledger_path.open("a", encoding="utf-8") as lf:
                        for rel in chunk_rels:
                            lf.write(json.dumps({"rel": rel, "pack": pack_name}) + "\n")
                            packed_rel.add(rel)

                    print(
                        f"[mega-offload] Uploaded & verified {pack_name} -> {args.remote or '(local-only)'}",
                        flush=True,
                    )

                    did_work = True
                    packs_done_this_run += 1
                    if args.max_packs and packs_done_this_run >= args.max_packs:
                        return 0

            if args.watch_interval <= 0:
                break
            if not did_work:
                if not harvest_is_running():
                    if not args.flush_partial:
                        # Final flush pass once harvest.py completes
                        args.flush_partial = True
                        continue
                    print("[mega-offload] All downloaded places packed & offloaded; harvest.py finished.", flush=True)
                    break
                print(
                    f"[mega-offload] Waiting {args.watch_interval}s for more places from harvest.py...",
                    flush=True,
                )
                time.sleep(args.watch_interval)
    finally:
        zstd.close()

    return 0


def cmd_inspect(args: argparse.Namespace) -> int:
    path = Path(args.pack).expanduser().resolve()
    try:
        info = verify_hwpk_file(path)
    except ValueError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    print(json.dumps(info, indent=2))
    return 0 if info["index_sha256_ok"] else 1


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(prog="hwpk_pack.py", description="Streaming HWPK v1 packer, mega-offloader & inspector.")
    sub = p.add_subparsers(dest="command", required=True)

    sp_pack = sub.add_parser("pack", help="Pack directories of .rbxl/.rbxlx and assets into .hwpk super-bundles")
    sp_pack.add_argument("--in", dest="inputs", action="append", required=True, help="Input file or directory (repeatable)")
    sp_pack.add_argument("--out", required=True, help="Output directory for .hwpk packs and packs_manifest.json")
    sp_pack.add_argument("--prefix", default="rbx_pack", help="Output pack filename prefix")
    sp_pack.add_argument("--max-pack-mb", type=int, default=256, help="Max compressed bytes per pack in MiB")
    sp_pack.add_argument("--level", type=int, default=9, help="Zstd compression level (1..19)")
    sp_pack.add_argument("--threads", type=int, default=4, help="Zstd worker threads")
    sp_pack.add_argument("--raw", action="store_true", help="Disable Zstd compression (store RAW)")
    sp_pack.add_argument("--max-files", type=int, help="Optional cap on number of input files to pack")
    sp_pack.set_defaults(func=cmd_pack)

    sp_mega = sub.add_parser("mega-offload", help="Pack 2,500-5,000 place mega-chunks & upload to Google Drive via rclone")
    sp_mega.add_argument("--data-dir", required=True, help="Archive data root (e.g. ~/rbx-archive/data)")
    sp_mega.add_argument("--out-dir", required=True, help="Output packs & ledger directory (e.g. ~/rbx-archive/packs)")
    sp_mega.add_argument("--remote", default="gdrive:holywisp-roblox-archive/packs", help="rclone destination remote:path")
    sp_mega.add_argument("--places-per-pack", type=int, default=3000, help="Target places per mega-pack (2500-5000)")
    sp_mega.add_argument("--min-chunk-places", type=int, default=2500, help="Min places before sealing a mega-chunk while harvesting")
    sp_mega.add_argument("--max-raw-gb", type=float, default=25.0, help="Max raw GiB per mega-pack")
    sp_mega.add_argument("--level", type=int, default=11, help="Zstd compression level (default 11)")
    sp_mega.add_argument("--threads", type=int, default=8, help="Zstd worker threads (Zen 4 friendly)")
    sp_mega.add_argument("--min-age-sec", type=int, default=15, help="Skip files modified in last N seconds")
    sp_mega.add_argument("--max-packs", type=int, default=0, help="Stop after N mega-packs (0 = unlimited)")
    sp_mega.add_argument("--watch-interval", type=int, default=0, help="Loop & poll every N seconds for newly harvested places")
    sp_mega.add_argument("--flush-partial", action="store_true", help="Flush remaining partial chunks below min-chunk-places")
    sp_mega.add_argument("--raw", action="store_true", help="Disable Zstd compression (store RAW)")
    sp_mega.set_defaults(func=cmd_mega_offload)

    sp_insp = sub.add_parser("inspect", help="Inspect and verify an existing .hwpk container")
    sp_insp.add_argument("pack", help="Path to .hwpk file")
    sp_insp.set_defaults(func=cmd_inspect)

    return p


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    return int(args.func(args))


if __name__ == "__main__":
    raise SystemExit(main())
