#!/usr/bin/env python3
"""
End-to-end verifier for the holyWisp Roblox archive catalog.

Runs:
  1. Census over tools/rbx-archive/games.json and tools/rbx-archive/manifest.jsonl.
  2. Live HTTP E2E against a freshly started `holywisp` binary (`use roblox_archive;`)
     driving all four routes with real `curl` calls:
       - GET /roblox/archive/games
       - GET /roblox/archive/games/<canonicalId> (default era vs ?view=modern)
       - GET /roblox/archive/games/<canonicalId>/variants
       - GET /roblox/archive/place/<placeId>
"""

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.parse
from collections import Counter
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_BINARY = REPO_ROOT / "build" / "release" / "holywisp"
DEFAULT_MANIFEST = REPO_ROOT / "tools" / "rbx-archive" / "manifest.jsonl"
DEFAULT_GAMES = REPO_ROOT / "tools" / "rbx-archive" / "games.json"
DEFAULT_METADATA = REPO_ROOT / "tools" / "rbx-archive" / "metadata.jsonl"
DEFAULT_MODERN = REPO_ROOT / "tools" / "rbx-archive" / "modern.json"


def compute_census(manifest_path: Path, games_path: Path, metadata_path: Path, modern_path: Path) -> dict:
    with games_path.open("r", encoding="utf-8") as f:
        games = json.load(f)
    if isinstance(games, dict):
        games = games.get("games") or games.get("items") or []

    canonical_games = len(games)
    legacy_editions = 0
    uncopylocked_games = 0
    era_hist: Counter[str] = Counter()
    total_variants = 0
    variants_with_bytes = 0
    variants_with_sha256 = 0
    game_by_title_lower = {}

    for g in games:
        vlist = g.get("variants") or []
        vcount = g.get("variant_count") if g.get("variant_count") is not None else len(vlist)
        if vcount >= 2:
            legacy_editions += 1
        if g.get("has_uncopylocked"):
            uncopylocked_games += 1
        era_hist[str(g.get("era") or "unknown")] += 1
        title = (g.get("canonical_title") or "").strip().lower()
        if title and title not in game_by_title_lower:
            game_by_title_lower[title] = g
        for v in vlist:
            total_variants += 1
            if isinstance(v, dict):
                if (v.get("bytes") or 0) > 0:
                    variants_with_bytes += 1
                if v.get("sha256"):
                    variants_with_sha256 += 1

    manifest_rows = 0
    manifest_bytes_total = 0
    manifest_with_bytes = 0
    manifest_with_sha256 = 0
    manifest_kinds: Counter[str] = Counter()
    manifest_years: Counter[int] = Counter()
    manifest_exts: Counter[str] = Counter()
    manifest_over_64mib = 0

    with manifest_path.open("r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            r = json.loads(line)
            manifest_rows += 1
            b = r.get("bytes") or 0
            manifest_bytes_total += b
            if b > 0:
                manifest_with_bytes += 1
            if b > (64 << 20):
                manifest_over_64mib += 1
            if r.get("sha256"):
                manifest_with_sha256 += 1
            manifest_kinds[str(r.get("kind") or "unknown")] += 1
            if r.get("year"):
                manifest_years[int(r["year"])] += 1
            name_l = (r.get("name") or "").lower()
            if name_l.endswith(".rbxlx"):
                manifest_exts[".rbxlx"] += 1
            elif name_l.endswith(".rbxl"):
                manifest_exts[".rbxl"] += 1
            elif name_l.endswith(".rbxm"):
                manifest_exts[".rbxm"] += 1
            else:
                manifest_exts["other"] += 1

    meta_rows = 0
    meta_sample_titles = []
    if metadata_path.exists() and metadata_path.stat().st_size > 0:
        with metadata_path.open("r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if not line:
                    continue
                try:
                    row = json.loads(line)
                except json.JSONDecodeError:
                    continue
                meta_rows += 1
                ct = (row.get("canonical_title") or "").strip()
                if ct and ct not in meta_sample_titles:
                    meta_sample_titles.append(ct)

    modern_entries = 0
    modern_keys = []
    if modern_path.exists() and modern_path.stat().st_size > 0:
        with modern_path.open("r", encoding="utf-8") as f:
            mdata = json.load(f)
        if isinstance(mdata, dict):
            modern_entries = len(mdata)
            modern_keys = list(mdata.keys())
        elif isinstance(mdata, list):
            modern_entries = len(mdata)

    return {
        "canonical_games": canonical_games,
        "legacy_editions_ge2": legacy_editions,
        "uncopylocked_games": uncopylocked_games,
        "era_histogram": dict(era_hist.most_common()),
        "games_variants_total": total_variants,
        "games_variants_with_bytes": variants_with_bytes,
        "games_variants_with_sha256": variants_with_sha256,
        "manifest_rows": manifest_rows,
        "manifest_bytes_total": manifest_bytes_total,
        "manifest_with_bytes": manifest_with_bytes,
        "manifest_with_sha256": manifest_with_sha256,
        "manifest_kinds": dict(manifest_kinds.most_common()),
        "manifest_years": {str(k): v for k, v in sorted(manifest_years.items())},
        "manifest_exts": dict(manifest_exts),
        "manifest_over_64mib": manifest_over_64mib,
        "metadata_rows": meta_rows,
        "metadata_sample_titles": meta_sample_titles[:20],
        "modern_entries": modern_entries,
        "modern_sample_keys": modern_keys[:20],
    }


def pick_free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def curl_json(base_url: str, path: str) -> tuple[int, dict]:
    url = base_url + path
    proc = subprocess.run(
        ["curl", "-sS", "--max-time", "15", "-w", "\n%{http_code}", url],
        capture_output=True,
        text=True,
        check=True,
    )
    body, code_s = proc.stdout.rsplit("\n", 1)
    status = int(code_s.strip())
    data = json.loads(body) if body.strip() else {}
    return status, data


class CheckRecorder:
    def __init__(self) -> None:
        self.results: list[dict] = []

    def record(self, name: str, passed: bool, detail: str) -> None:
        self.results.append({"name": name, "passed": passed, "detail": detail})
        tag = "PASS" if passed else "FAIL"
        print(f"  [{tag}] {name}: {detail}")

    @property
    def failed(self) -> int:
        return sum(1 for r in self.results if not r["passed"])


def start_holywisp(
    binary: Path,
    manifest: Path,
    games: Path,
    metadata: Path,
    modern: Path,
) -> tuple[subprocess.Popen, str, Path]:
    port = pick_free_port()
    tmpdir = Path(tempfile.mkdtemp(prefix="hw-archive-e2e-"))
    conf = tmpdir / "archive.conf"
    conf.write_text(
        f"""server {{
    listen {port};
    server_name localhost 127.0.0.1;
    use roblox_archive;
}}
""",
        encoding="utf-8",
    )
    env = os.environ.copy()
    env["HW_ARCHIVE_MANIFEST"] = str(manifest)
    env["HW_ARCHIVE_GAMES"] = str(games)
    env["HW_ARCHIVE_METADATA"] = str(metadata)
    env["HW_ARCHIVE_MODERN"] = str(modern)

    log_f = (tmpdir / "holywisp.log").open("w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(binary),
            "--host",
            "127.0.0.1",
            "--port",
            str(port),
            "--workers",
            "1",
            "--nginx-config",
            str(conf),
        ],
        env=env,
        stdout=log_f,
        stderr=subprocess.STDOUT,
    )
    base_url = f"http://127.0.0.1:{port}"
    deadline = time.monotonic() + 15.0
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            log_f.close()
            raise RuntimeError(
                f"holywisp exited early (rc={proc.returncode}):\n{(tmpdir / 'holywisp.log').read_text()}"
            )
        try:
            st, body = curl_json(base_url, "/roblox/archive/health")
            if st == 200 and body.get("status") == "ok":
                return proc, base_url, tmpdir
        except Exception:
            time.sleep(0.15)
    proc.terminate()
    log_f.close()
    raise RuntimeError(f"holywisp did not become healthy:\n{(tmpdir / 'holywisp.log').read_text()}")


def run_e2e_suite(
    binary: Path,
    manifest: Path,
    games: Path,
    metadata: Path,
    modern: Path,
    census: dict,
) -> dict:
    rec = CheckRecorder()
    proc, base_url, tmpdir = start_holywisp(binary, manifest, games, metadata, modern)
    try:
        # 1. Health check
        st, health = curl_json(base_url, "/roblox/archive/health")
        rec.record(
            "health_live_counts",
            st == 200
            and health.get("backend") == "file"
            and health.get("games") == census["canonical_games"]
            and health.get("places") == census["manifest_rows"],
            f"status={st} {json.dumps(health)}",
        )

        # 2. Pagination: default limit=50, page=1, view=era
        st, p1 = curl_json(base_url, "/roblox/archive/games")
        rec.record(
            "games_default_pagination_and_era_view",
            st == 200
            and p1.get("page") == 1
            and p1.get("limit") == 50
            and p1.get("total") == census["canonical_games"]
            and p1.get("view") == "era"
            and len(p1.get("games", [])) == 50,
            f"page={p1.get('page')} limit={p1.get('limit')} total={p1.get('total')} "
            f"total_pages={p1.get('total_pages')} view={p1.get('view')} count={len(p1.get('games', []))}",
        )

        # 3. Pagination: page 1 vs page 2 disjoint, limit clamp to 500
        st1, gp1 = curl_json(base_url, "/roblox/archive/games?page=1&limit=10&sort=title")
        st2, gp2 = curl_json(base_url, "/roblox/archive/games?page=2&limit=10&sort=title")
        ids1 = {g["canonical_id"] for g in gp1.get("games", [])}
        ids2 = {g["canonical_id"] for g in gp2.get("games", [])}
        rec.record(
            "games_page1_page2_disjoint",
            st1 == 200 and st2 == 200 and len(ids1) == 10 and len(ids2) == 10 and ids1.isdisjoint(ids2),
            f"p1={len(ids1)} p2={len(ids2)} overlap={len(ids1 & ids2)}",
        )

        st_max, gmax = curl_json(base_url, "/roblox/archive/games?limit=999")
        rec.record(
            "games_limit_clamped_500",
            st_max == 200 and gmax.get("limit") == 500 and len(gmax.get("games", [])) == 500,
            f"requested=999 returned_limit={gmax.get('limit')} len={len(gmax.get('games', []))}",
        )

        # 4. Filters: era=2008, uncopylocked=1, q=crossroads, sort=variant_count
        st_era, gera = curl_json(base_url, "/roblox/archive/games?era=2008&limit=25")
        era_ok = (
            st_era == 200
            and gera.get("total") == census["era_histogram"].get("2008", 0)
            and all(g.get("era") == "2008" or g.get("year") == 2008 for g in gera.get("games", []))
        )
        rec.record(
            "filter_era_2008",
            era_ok,
            f"total={gera.get('total')} expected={census['era_histogram'].get('2008', 0)} sample={len(gera.get('games', []))}",
        )

        st_u, guncopy = curl_json(base_url, "/roblox/archive/games?uncopylocked=1&limit=25")
        uncopy_ok = (
            st_u == 200
            and guncopy.get("total") == census["uncopylocked_games"]
            and all(g.get("has_uncopylocked") is True for g in guncopy.get("games", []))
        )
        rec.record(
            "filter_uncopylocked",
            uncopy_ok,
            f"total={guncopy.get('total')} expected={census['uncopylocked_games']}",
        )

        st_q, gq = curl_json(base_url, "/roblox/archive/games?q=crossroads&limit=25")
        q_ok = (
            st_q == 200
            and gq.get("total", 0) > 0
            and all(
                "crossroads" in (g.get("canonical_title", "").lower() + " " + g.get("canonical_id", "").lower())
                for g in gq.get("games", [])
            )
        )
        rec.record("filter_q_crossroads", q_ok, f"total={gq.get('total')} sample={len(gq.get('games', []))}")

        st_sv, gsv = curl_json(base_url, "/roblox/archive/games?sort=variant_count&limit=5")
        vcounts = [g.get("variant_count", 0) for g in gsv.get("games", [])]
        rec.record(
            "sort_variant_count_desc",
            st_sv == 200 and len(vcounts) == 5 and vcounts == sorted(vcounts, reverse=True) and vcounts[0] >= 2,
            f"top5_variant_counts={vcounts}",
        )

        # 5. Game detail: pick a game with real Wayback metadata if available, else top multi-variant game
        target_id = None
        target_note = ""
        for title in census.get("metadata_sample_titles", []):
            st_try, res_try = curl_json(base_url, f"/roblox/archive/games?q={urllib.parse.quote(title)}&limit=5")
            if st_try == 200:
                for g in res_try.get("games", []):
                    if g.get("canonical_title", "").lower() == title.lower() and g.get("metadata") is not None:
                        target_id = g["canonical_id"]
                        target_note = f"matched metadata title '{title}'"
                        break
            if target_id:
                break
        if not target_id:
            target_id = gsv["games"][0]["canonical_id"]
            target_note = "fallback to top variant_count game"

        st_d, detail_era = curl_json(base_url, f"/roblox/archive/games/{urllib.parse.quote(target_id)}")
        default_era_ok = (
            st_d == 200
            and detail_era.get("view") == "era"
            and "modern" not in detail_era
            and "modern_diff" not in detail_era
        )
        has_real_era_meta = detail_era.get("metadata") is not None
        rec.record(
            "detail_default_is_era",
            default_era_ok and (has_real_era_meta if census["metadata_rows"] > 0 else True),
            f"id={target_id} ({target_note}) view={detail_era.get('view')} "
            f"has_metadata={has_real_era_meta} epoch={(detail_era.get('metadata') or {}).get('epoch')} "
            f"modern_key_present={'modern' in detail_era}",
        )

        st_m, detail_mod = curl_json(base_url, f"/roblox/archive/games/{urllib.parse.quote(target_id)}?view=modern")
        mod_ok = (
            st_m == 200
            and detail_mod.get("view") == "modern"
            and "modern" in detail_mod
            and isinstance(detail_mod.get("modern_diff"), dict)
            and "era" in detail_mod["modern_diff"]
            and "modern" in detail_mod["modern_diff"]
        )
        rec.record(
            "detail_view_modern_and_diff",
            mod_ok,
            f"id={target_id} view={detail_mod.get('view')} has_modern={detail_mod.get('has_modern')} "
            f"diff_keys={list((detail_mod.get('modern_diff') or {}).keys())} "
            f"modern_nonnull={detail_mod.get('modern') is not None}",
        )

        # 6. Variants endpoint + bytes / sha256 check
        st_v, vres = curl_json(base_url, f"/roblox/archive/games/{urllib.parse.quote(target_id)}/variants")
        variants = vres.get("variants", [])
        all_bytes_pos = len(variants) > 0 and all((v.get("bytes") or 0) > 0 for v in variants)
        sha_present = sum(1 for v in variants if v.get("sha256"))
        rec.record(
            "variants_endpoint_and_bytes",
            st_v == 200
            and "metadata" not in vres
            and vres.get("variant_count") == len(variants)
            and all_bytes_pos,
            f"id={target_id} variant_count={vres.get('variant_count')} all_bytes_gt0={all_bytes_pos} "
            f"nonempty_sha256={sha_present}/{len(variants)}",
        )
        rec.record(
            "variants_sha256_populated",
            sha_present == len(variants) and len(variants) > 0,
            f"nonempty_sha256={sha_present}/{len(variants)} (manifest-wide sha256 non-null="
            f"{census['manifest_with_sha256']}/{census['manifest_rows']})",
        )

        # 7. Place manifest lookup (known place_id + 404 check)
        st_pl, pl = curl_json(base_url, "/roblox/archive/place/10001072360")
        rec.record(
            "place_lookup_200",
            st_pl == 200 and pl.get("place_id") == 10001072360 and (pl.get("bytes") or 0) > 0,
            f"status={st_pl} name={pl.get('name')} bytes={pl.get('bytes')} kind={pl.get('kind')} sha256={pl.get('sha256')!r}",
        )

        st_404, _ = curl_json(base_url, "/roblox/archive/place/999999999999999")
        rec.record("place_lookup_404", st_404 == 404, f"status={st_404}")

        # 8. If modern.json is absent on disk, verify ?view=modern + modern_diff end-to-end
        #    via hot-reload or a secondary instance with a synthetic modern overlay on the real
        #    games.json + metadata.jsonl (proving default NEVER leaks modern values).
        if census["modern_entries"] == 0:
            overlay_dir = Path(tempfile.mkdtemp(prefix="hw-archive-modern-overlay-"))
            try:
                overlay_modern = overlay_dir / "modern.json"
                target_title = detail_era.get("canonical_title") or "Pirates 1"
                overlay_modern.write_text(
                    json.dumps(
                        {
                            target_title: {
                                "place_id": (detail_era.get("place_ids") or [3137940])[0],
                                "name": f"{target_title} [MODERN-SENTINEL]",
                                "visits": 987654321,
                                "status": "live",
                            }
                        }
                    ),
                    encoding="utf-8",
                )
                p2, u2, d2 = start_holywisp(binary, manifest, games, metadata, overlay_modern)
                try:
                    st_e, d_era = curl_json(u2, f"/roblox/archive/games/{urllib.parse.quote(target_id)}")
                    st_m2, d_mod = curl_json(
                        u2, f"/roblox/archive/games/{urllib.parse.quote(target_id)}?view=modern"
                    )
                    era_clean = (
                        st_e == 200
                        and d_era.get("view") == "era"
                        and d_era.get("has_modern") is True
                        and "modern" not in d_era
                        and "modern_diff" not in d_era
                        and "MODERN-SENTINEL" not in json.dumps(d_era)
                    )
                    mod_active = (
                        st_m2 == 200
                        and d_mod.get("view") == "modern"
                        and isinstance(d_mod.get("modern"), dict)
                        and d_mod["modern"].get("visits") == 987654321
                        and isinstance(d_mod.get("modern_diff"), dict)
                        and isinstance(d_mod["modern_diff"].get("modern"), dict)
                        and d_mod["modern_diff"]["modern"].get("visits") == 987654321
                        and d_mod["modern_diff"].get("era") is not None
                    )
                    rec.record(
                        "modern_overlay_era_default_isolated",
                        era_clean,
                        f"id={target_id} has_modern={d_era.get('has_modern')} modern_leaked={'MODERN-SENTINEL' in json.dumps(d_era)}",
                    )
                    rec.record(
                        "modern_overlay_view_modern_diff",
                        mod_active,
                        f"id={target_id} modern.visits={(d_mod.get('modern') or {}).get('visits')} "
                        f"diff.era_keys={list((d_mod.get('modern_diff') or {}).get('era', {}).keys()) if isinstance((d_mod.get('modern_diff') or {}).get('era'), dict) else None}",
                    )
                finally:
                    p2.terminate()
                    try:
                        p2.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        p2.kill()
                    shutil.rmtree(d2, ignore_errors=True)
            finally:
                shutil.rmtree(overlay_dir, ignore_errors=True)

    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        shutil.rmtree(tmpdir, ignore_errors=True)

    return {
        "checks": rec.results,
        "passed": len(rec.results) - rec.failed,
        "failed": rec.failed,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Verify holyWisp Roblox archive catalog end-to-end.")
    ap.add_argument("--binary", type=Path, default=DEFAULT_BINARY)
    ap.add_argument("--manifest", type=Path, default=DEFAULT_MANIFEST)
    ap.add_argument("--games", type=Path, default=DEFAULT_GAMES)
    ap.add_argument("--metadata", type=Path, default=DEFAULT_METADATA)
    ap.add_argument("--modern", type=Path, default=DEFAULT_MODERN)
    ap.add_argument("--census-only", action="store_true")
    ap.add_argument("--json-out", type=Path, default=None)
    args = ap.parse_args()

    print("=== 1. Archive Census ===")
    census = compute_census(args.manifest, args.games, args.metadata, args.modern)
    print(f"  canonical_games       : {census['canonical_games']:,}")
    print(f"  legacy_editions (>=2) : {census['legacy_editions_ge2']:,}")
    print(f"  uncopylocked_games    : {census['uncopylocked_games']:,}")
    print(f"  manifest_rows         : {census['manifest_rows']:,} ({census['manifest_bytes_total'] / (1024**3):.2f} GiB)")
    print(f"  manifest bytes>0      : {census['manifest_with_bytes']:,}/{census['manifest_rows']:,}")
    print(f"  manifest sha256       : {census['manifest_with_sha256']:,}/{census['manifest_rows']:,}")
    print(f"  metadata.jsonl rows   : {census['metadata_rows']:,}")
    print(f"  modern.json entries   : {census['modern_entries']:,}")

    report = {"census": census, "e2e": None}
    if not args.census_only:
        print("\n=== 2. Live HTTP E2E (real holywisp + curl) ===")
        report["e2e"] = run_e2e_suite(
            args.binary, args.manifest, args.games, args.metadata, args.modern, census
        )
        print(
            f"\nSummary: {report['e2e']['passed']} passed, {report['e2e']['failed']} failed "
            f"out of {len(report['e2e']['checks'])} checks."
        )

    if args.json_out:
        args.json_out.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    return 0 if (report["e2e"] is None or report["e2e"]["failed"] == 0) else 1


if __name__ == "__main__":
    sys.exit(main())
