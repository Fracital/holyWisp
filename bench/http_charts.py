#!/usr/bin/env python3
"""
bench/http_charts.py - render light + dark SVG/PNG charts for holyWisp vs nginx vs Caddy.

Matches bench/charts.py visual style: 960px width, system font stack, 4px rounded data-end
horizontal bars, colorblind-safe categorical palette (holyWisp blue, nginx orange, Caddy teal),
light + dark themes. Rasterizes PNGs at 2x scale via headless Chrome (local or via ssh host-bench).
"""
import argparse
import html
import json
import math
import pathlib
import re
import subprocess
import sys

LIGHT = {
    "s1": "#2a78d6",
    "s2": "#eb6834",
    "s3": "#1baf7a",
    "surface": "#fcfcfb",
    "ink": "#0b0b0b",
    "ink2": "#52514e",
    "muted": "#898781",
    "grid": "#e1e0d9",
    "axis": "#c3c2b7",
}
DARK = {
    "s1": "#3987e5",
    "s2": "#d95926",
    "s3": "#199e70",
    "surface": "#1a1a19",
    "ink": "#f0efec",
    "ink2": "#c3c2b7",
    "muted": "#898781",
    "grid": "#2c2c2a",
    "axis": "#383835",
}
THEMES = {"light": LIGHT, "dark": DARK}
FONT = 'system-ui, -apple-system, "Segoe UI", sans-serif'

SERVERS = [
    ("holywisp", "holyWisp", "s1"),
    ("nginx", "nginx", "s2"),
    ("caddy", "Caddy", "s3"),
]


def esc(s):
    return html.escape(str(s), quote=True)


def nice_ticks(vmax, n=5):
    if vmax <= 0:
        return [0, 1]
    raw = vmax / n
    mag = 10 ** math.floor(math.log10(raw))
    for m in (1, 2, 2.5, 5, 10):
        step = m * mag
        if vmax / step <= n:
            break
    ticks = []
    t = 0.0
    while t <= vmax + 1e-9:
        ticks.append(round(t, 6))
        t += step
    if ticks[-1] < vmax:
        ticks.append(round(t, 6))
    return ticks


def tick_label(v, ticks):
    if max(ticks) >= 10000:
        return f"{v / 1000:g}K" if v else "0"
    return f"{v:,.0f}" if float(v).is_integer() else f"{v:g}"


def fmt_val(v, digits=0, suffix=""):
    if v is None:
        return "n/a"
    s = f"{v:,.0f}" if digits == 0 else f"{v:,.{digits}f}"
    return f"{s}{suffix}"


def render_grouped_bars_h(title, subtitle, groups, unit_label, theme_name, digits=0, suffix=""):
    """
    groups: list of (group_label, {server_key: numeric_value})
    """
    th = THEMES[theme_name]
    style = "".join(f"--{k}:{v};" for k, v in th.items())
    w = 960
    left = 228
    right = 110
    top = 86
    bar_h = 20
    bar_gap = 5
    group_gap = 22
    per_group = len(SERVERS) * bar_h + (len(SERVERS) - 1) * bar_gap
    plot_h = len(groups) * per_group + max(0, len(groups) - 1) * group_gap
    bottom = 48
    h = top + plot_h + bottom
    plot_w = w - left - right

    vmax = max(
        (vals.get(k) or 0 for _, vals in groups for k, _, _ in SERVERS),
        default=1,
    )
    ticks = nice_ticks(vmax * 1.05, 5)
    tmax = ticks[-1] if ticks else 1

    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}" '
        f'role="img" aria-label="{esc(title)}" font-family=\'{FONT}\' style="{style}">',
        f'<rect width="{w}" height="{h}" fill="var(--surface)"/>',
        f'<text x="24" y="30" font-size="16" font-weight="600" fill="var(--ink)">{esc(title)}</text>',
        f'<text x="24" y="50" font-size="12" fill="var(--ink2)">{esc(subtitle)}</text>',
    ]

    # Legend
    cx = 24
    for _, label, slot in SERVERS:
        parts.append(f'<rect x="{cx}" y="62" width="10" height="10" rx="2" fill="var(--{slot})"/>')
        parts.append(f'<text x="{cx + 15}" y="71" font-size="12" fill="var(--ink2)">{esc(label)}</text>')
        cx += 15 + 7 * len(label) + 22

    # Grid & X ticks
    for tv in ticks:
        x = left + (tv / tmax) * plot_w
        parts.append(f'<line x1="{x:.1f}" y1="{top - 6}" x2="{x:.1f}" y2="{top + plot_h}" stroke="var(--grid)" stroke-width="1"/>')
        parts.append(
            f'<text x="{x:.1f}" y="{top + plot_h + 18}" font-size="11" fill="var(--muted)" text-anchor="middle">'
            f'{esc(tick_label(tv, ticks))}</text>'
        )
    parts.append(f'<line x1="{left}" y1="{top - 6}" x2="{left}" y2="{top + plot_h}" stroke="var(--axis)" stroke-width="1"/>')
    parts.append(
        f'<text x="{left + plot_w / 2:.1f}" y="{h - 10}" font-size="11" fill="var(--muted)" text-anchor="middle">'
        f'{esc(unit_label)}</text>'
    )

    # Groups & bars
    y = top
    for glabel, vals in groups:
        mid_y = y + per_group / 2 + 4
        parts.append(
            f'<text x="{left - 14}" y="{mid_y:.1f}" font-size="12" font-weight="500" fill="var(--ink)" text-anchor="end">'
            f'{esc(glabel)}</text>'
        )
        for idx, (skey, slabel, slot) in enumerate(SERVERS):
            v = vals.get(skey, 0) or 0
            by = y + idx * (bar_h + bar_gap)
            bw = (v / tmax) * plot_w if tmax > 0 else 0
            if bw > 0:
                r = min(4.0, bw / 2.0, bar_h / 2.0)
                d = (
                    f"M{left:.1f},{by:.1f} H{left + bw - r:.1f} Q{left + bw:.1f},{by:.1f} {left + bw:.1f},{by + r:.1f} "
                    f"V{by + bar_h - r:.1f} Q{left + bw:.1f},{by + bar_h:.1f} {left + bw - r:.1f},{by + bar_h:.1f} H{left:.1f} Z"
                )
                parts.append(f'<path d="{d}" fill="var(--{slot})"><title>{esc(slabel)}: {esc(fmt_val(v, digits, suffix))}</title></path>')
            val_x = left + bw + 7
            weight = "600" if skey == "holywisp" else "normal"
            fill = "var(--ink)" if skey == "holywisp" else "var(--ink2)"
            parts.append(
                f'<text x="{val_x:.1f}" y="{by + bar_h - 5:.1f}" font-size="11.5" font-weight="{weight}" fill="{fill}">'
                f'{esc(fmt_val(v, digits, suffix))}</text>'
            )
        y += per_group + group_gap

    parts.append("</svg>\n")
    return "".join(parts), w, h


def rasterize_svg(svg_path, png_path, w, h, theme):
    """ImageMagick does not resolve CSS variables, so a temporary copy gets literal colours."""
    text = svg_path.read_text()
    for k, v in theme.items():
        text = text.replace(f"var(--{k})", v)
    text = re.sub(r' style="--[^"]*"', "", text, count=1)
    tmp = svg_path.with_suffix(".flat.svg")
    tmp.write_text(text)
    try:
        rc = subprocess.run(
            ["convert", "-density", "192", "-background", theme["surface"], str(tmp), "-resize", f"{w * 2}x{h * 2}", str(png_path)],
            capture_output=True,
        )
    finally:
        tmp.unlink(missing_ok=True)
    if rc.returncode != 0 or not png_path.exists() or png_path.stat().st_size == 0:
        raise RuntimeError(f"failed to rasterize {svg_path}: {rc.stderr.decode()}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("results_json", nargs="?", default="bench/results/http/results.json")
    ap.add_argument("--out-dir", default="bench/charts")
    ap.add_argument("--png", action="store_true")
    args = ap.parse_args()

    data = json.loads(pathlib.Path(args.results_json).read_text())
    s = data["summary"]
    env = data["env"]
    out_dir = pathlib.Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    meta = (
        f"Medians of {env['rounds']} rotated {env['duration_s']}s runs ({env['workers']} workers, "
        f"{env['wrk_threads']} wrk threads, 128 conns) on {data['date']}"
    )

    charts = [
        (
            "http-rps",
            "HTTP & HTTPS request throughput (holyWisp vs nginx vs Caddy)",
            f"Requests per second (higher is better). {meta}.",
            [
                ("HTTP/1.1 static 4 KiB", {k: s[k]["static_4k"]["rps"] for k, _, _ in SERVERS}),
                ("HTTP/1.1 precompressed .gz 64 KiB", {k: s[k]["static_gz_64k"]["rps"] for k, _, _ in SERVERS}),
                ("HTTP/1.1 reverse proxy (keep-alive)", {k: s[k]["rproxy_ping"]["rps"] for k, _, _ in SERVERS}),
                ("HTTPS (TLS 1.3) static 4 KiB", {k: s[k]["https_4k"]["rps"] for k, _, _ in SERVERS}),
            ],
            "Requests / sec (higher is better)",
            0,
            "",
        ),
        (
            "http-latency",
            "Tail latency p99 (holyWisp vs nginx vs Caddy)",
            f"p99 request latency in milliseconds (lower is better). {meta}.",
            [
                ("HTTP/1.1 static 4 KiB", {k: s[k]["static_4k"]["p99_ms"] for k, _, _ in SERVERS}),
                ("HTTP/1.1 precompressed .gz 64 KiB", {k: s[k]["static_gz_64k"]["p99_ms"] for k, _, _ in SERVERS}),
                ("HTTP/1.1 reverse proxy (keep-alive)", {k: s[k]["rproxy_ping"]["p99_ms"] for k, _, _ in SERVERS}),
                ("HTTPS (TLS 1.3) static 4 KiB", {k: s[k]["https_4k"]["p99_ms"] for k, _, _ in SERVERS}),
            ],
            "p99 latency in ms (lower is better)",
            2,
            " ms",
        ),
        (
            "http-throughput-footprint",
            "Large-file streaming & memory footprint (holyWisp vs nginx vs Caddy)",
            f"1 MiB static streaming throughput (MiB/s, higher is better) and steady-state RSS (MiB, lower is better).",
            [
                ("1 MiB static streaming (MiB/s)", {k: s[k]["static_1m"]["mib_s"] for k, _, _ in SERVERS}),
            ],
            "Throughput in MiB/s (higher is better)",
            0,
            " MiB/s",
        ),
        (
            "http-footprint",
            "Memory & binary footprint (holyWisp vs nginx vs Caddy)",
            f"Steady-state RSS across master + {env['workers']} workers (MiB) and on-disk binary size (MiB). Lower is better.",
            [
                (f"Steady-state RSS ({env['workers']} workers)", {k: s[k]["rss_mib"] for k, _, _ in SERVERS}),
                ("Binary size on disk", {k: data["binary_mib"][k] for k, _, _ in SERVERS}),
            ],
            "MiB (lower is better)",
            2,
            " MiB",
        ),
    ]

    for name, title, subtitle, groups, unit, digits, suffix in charts:
        for theme_name in ("light", "dark"):
            svg_text, w, h = render_grouped_bars_h(title, subtitle, groups, unit, theme_name, digits, suffix)
            stem = name if theme_name == "light" else f"{name}-dark"
            svg_path = out_dir / f"{stem}.svg"
            svg_path.write_text(svg_text)
            if args.png:
                png_path = out_dir / f"{stem}.png"
                rasterize_svg(svg_path, png_path, w, h, THEMES[theme_name])
                print(f"wrote {png_path}")
            else:
                print(f"wrote {svg_path}")


if __name__ == "__main__":
    main()
