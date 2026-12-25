#!/usr/bin/env python3
"""Differential parity test: C11 luau_lift vs Python oracle luau_v7_decoder.py.

Compares prototype tables (names, numparams, nups, sizek, constant tags,
sizecode, version, types_version, bytes_consumed) on real .rbxm scripts from
RobloxStudio.app, reports lift coverage stats, and verifies/updates the
golden corpus under src/studio_decomp/testdata/.
"""

import argparse
import json
import os
import subprocess
import sys
import tempfile
from collections import Counter

RECON_SRC = "/home/dev/src/roblox-studio-recon/src"
APP_RES = "/home/dev/src/roblox-studio-recon/vendor/robloxstudio/RobloxStudio.app/Contents/Resources"
sys.path.insert(0, RECON_SRC)
import luau_v7_decoder as oracle  # noqa: E402


def find_rbxms(max_files: int = 12):
    preferred = [
        "DataModelPatch.rbxm",
        "UIEditor.rbxm",
        "AvatarImporter.rbxm",
        "TransformDragger.rbxm",
        "ViewSelector.rbxm",
        "ExplorerPlugin.rbxm",
        "PropertiesPlugin.rbxm",
        "Ribbon.rbxm",
    ]
    found = []
    seen = set()
    all_paths = []
    for root, _, files in os.walk(APP_RES):
        for fn in sorted(files):
            if fn.endswith(".rbxm"):
                all_paths.append((fn, os.path.join(root, fn)))
    for want in preferred:
        for fn, p in all_paths:
            if fn == want and p not in seen:
                found.append(p)
                seen.add(p)
                break
    for fn, p in all_paths:
        if len(found) >= max_files:
            break
        if p not in seen:
            found.append(p)
            seen.add(p)
    return found


def tag_name_to_id(tag_name: str) -> int:
    return {
        "nil": 0,
        "bool": 1,
        "num": 2,
        "str": 3,
        "import": 4,
        "table": 5,
        "closure": 6,
        "vec": 7,
        "table_const": 8,
    }.get(tag_name, -1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cli", required=True)
    ap.add_argument("--golden-dir", default="testdata")
    ap.add_argument("--max-scripts", type=int, default=250)
    ap.add_argument("--update-golden", action="store_true")
    args = ap.parse_args()

    os.makedirs(args.golden_dir, exist_ok=True)
    rbxms = find_rbxms(10)
    if not rbxms:
        print("FAIL: no .rbxm files found under", APP_RES)
        sys.exit(1)

    passed = 0
    failed = 0
    total_insns = 0
    covered_insns = 0
    partial_insns = 0
    uncovered_insns = 0
    full_scripts = 0
    partial_scripts = 0
    reason_counts = Counter()
    golden_written = 0
    golden_checked = 0
    golden_mismatches = 0

    with tempfile.TemporaryDirectory(prefix="hw_lift_diff_") as tmpdir:
        tested = 0
        for rbxm in rbxms:
            if tested >= args.max_scripts:
                break
            try:
                scripts, _ = oracle.parse_rbxm_scripts(rbxm)
            except Exception as e:
                print(f"SKIP {os.path.basename(rbxm)}: {e}")
                continue
            per_pkg = 0
            for sc in scripts:
                if tested >= args.max_scripts or per_pkg >= 35:
                    break
                if not sc["is_bytecode"]:
                    continue
                py_bc = oracle.parse_luau_bytecode(sc["raw"])
                if "error" in py_bc:
                    continue
                bin_path = os.path.join(tmpdir, f"s_{tested}.luau")
                with open(bin_path, "wb") as f:
                    f.write(sc["raw"])

                proc = subprocess.run(
                    [args.cli, "--json", bin_path],
                    capture_output=True,
                    text=True,
                    timeout=20,
                )
                if proc.returncode != 0:
                    failed += 1
                    print(f"FAIL [{os.path.basename(rbxm)}::{sc['path']}] rc={proc.returncode} {proc.stderr.strip()}")
                    tested += 1
                    per_pkg += 1
                    continue

                try:
                    c_out = json.loads(proc.stdout)
                except Exception as e:
                    failed += 1
                    print(f"FAIL [{os.path.basename(rbxm)}::{sc['path']}] bad json: {e}")
                    tested += 1
                    per_pkg += 1
                    continue

                c_protos = c_out.get("protos", [])
                py_protos = py_bc["protos"]
                st = c_out.get("stats", {})

                mismatch = None
                if st.get("version") != py_bc["version"]:
                    mismatch = f"version {st.get('version')} != {py_bc['version']}"
                elif st.get("types_version") != py_bc["types_version"]:
                    mismatch = f"types_version {st.get('types_version')} != {py_bc['types_version']}"
                elif st.get("bytes_consumed") != py_bc["bytes_consumed"]:
                    mismatch = f"bytes_consumed {st.get('bytes_consumed')} != {py_bc['bytes_consumed']}"
                elif len(c_protos) != len(py_protos):
                    mismatch = f"proto_count {len(c_protos)} != {len(py_protos)}"
                else:
                    for cp, pp in zip(c_protos, py_protos):
                        if cp["name"] != pp["debugname"]:
                            mismatch = f"proto {cp['id']} name {cp['name']!r} != {pp['debugname']!r}"
                            break
                        if cp["numparams"] != pp["numparams"]:
                            mismatch = f"proto {cp['id']} numparams {cp['numparams']} != {pp['numparams']}"
                            break
                        if cp["nups"] != pp["nups"]:
                            mismatch = f"proto {cp['id']} nups {cp['nups']} != {pp['nups']}"
                            break
                        if cp["sizecode"] != len(pp["code"]):
                            mismatch = f"proto {cp['id']} sizecode {cp['sizecode']} != {len(pp['code'])}"
                            break
                        py_tags = [tag_name_to_id(c[0]) for c in pp["consts"]]
                        if cp["consts"] != py_tags:
                            mismatch = f"proto {cp['id']} const tags mismatch"
                            break

                if mismatch:
                    failed += 1
                    print(f"FAIL [{os.path.basename(rbxm)}::{sc['path']}] {mismatch}")
                else:
                    passed += 1
                    total_insns += st.get("total_insns", 0)
                    covered_insns += st.get("covered_insns", 0)
                    partial_insns += st.get("partial_insns", 0)
                    uncovered_insns += st.get("uncovered_insns", 0)
                    if st.get("lift_status") == "full":
                        full_scripts += 1
                    else:
                        partial_scripts += 1
                    for r in st.get("reasons", []):
                        reason_counts[r["reason"]] += r["count"]

                    # Save/check golden corpus (first 5 clean scripts)
                    if golden_written < 5 and st.get("total_insns", 0) >= 8:
                        g_luau = os.path.join(args.golden_dir, f"golden_{golden_written}.luau")
                        g_src = os.path.join(args.golden_dir, f"golden_{golden_written}.expected.txt")
                        if args.update_golden or not os.path.exists(g_src):
                            with open(g_luau, "wb") as gf:
                                gf.write(sc["raw"])
                            with open(g_src, "w", encoding="utf-8") as gf:
                                gf.write(c_out.get("source", ""))
                        else:
                            golden_checked += 1
                            with open(g_src, "r", encoding="utf-8") as gf:
                                want = gf.read()
                            if c_out.get("source", "") != want:
                                golden_mismatches += 1
                                print(f"GOLDEN MISMATCH: {g_src}")
                        golden_written += 1

                tested += 1
                per_pkg += 1

    cov_pct = (100.0 * covered_insns / total_insns) if total_insns else 0.0
    part_pct = (100.0 * partial_insns / total_insns) if total_insns else 0.0
    print(f"PARITY: {passed} passed, {failed} failed (tested {passed + failed} scripts across {len(rbxms)} RBXMs)")
    print(f"LIFT: full={full_scripts} partial={partial_scripts} | "
          f"insns={total_insns} covered={covered_insns} ({cov_pct:.2f}%) "
          f"partial={partial_insns} ({part_pct:.2f}%) uncovered={uncovered_insns}")
    if golden_checked > 0:
        print(f"GOLDEN: {golden_checked - golden_mismatches}/{golden_checked} matched")
    else:
        print(f"GOLDEN: {golden_written} written to {args.golden_dir}")
    if reason_counts:
        print("TOP PARTIAL REASONS:")
        for reason, cnt in reason_counts.most_common(10):
            print(f"  {cnt:6d}  {reason}")

    if failed > 0 or golden_mismatches > 0:
        sys.exit(1)


if __name__ == "__main__":
    main()
