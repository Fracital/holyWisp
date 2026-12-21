#!/usr/bin/env python3
"""Fast visual diff utility for roblox-astro-verify using Pillow."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw


def parse_box(spec: str) -> tuple[int, int, int, int]:
    parts = [p.strip() for p in spec.split(",")]
    if len(parts) != 4:
        raise ValueError(f"Expected x,y,w,h box, got: {spec!r}")
    x, y, w, h = (int(round(float(p))) for p in parts)
    return (x, y, w, h)


def diff_images(
    live_path: Path,
    ours_path: Path,
    diff_out: Path,
    threshold: int = 12,
    ignore_boxes: list[tuple[int, int, int, int]] | None = None,
    viewport_height: int = 1080,
    max_height: int | None = None,
) -> dict:
    ignore_boxes = ignore_boxes or []

    live = Image.open(live_path).convert("RGB")
    ours = Image.open(ours_path).convert("RGB")

    live_w, live_h = live.size
    ours_w, ours_h = ours.size

    cmp_w = max(live_w, ours_w)
    cmp_h = max(live_h, ours_h)
    if max_height is not None and cmp_h > max_height:
        cmp_h = max_height

    if live.size != (cmp_w, cmp_h):
        canvas = Image.new("RGB", (cmp_w, cmp_h), (255, 255, 255))
        canvas.paste(live.crop((0, 0, min(live_w, cmp_w), min(live_h, cmp_h))), (0, 0))
        live_cmp = canvas
    else:
        live_cmp = live

    if ours.size != (cmp_w, cmp_h):
        canvas = Image.new("RGB", (cmp_w, cmp_h), (255, 255, 255))
        canvas.paste(ours.crop((0, 0, min(ours_w, cmp_w), min(ours_h, cmp_h))), (0, 0))
        ours_cmp = canvas
    else:
        ours_cmp = ours

    # Per-channel absolute difference -> binary mask where any channel > threshold.
    ch_diff = ImageChops.difference(live_cmp, ours_cmp)
    r, g, b = ch_diff.split()
    lut = [255 if i > threshold else 0 for i in range(256)]
    mask = ImageChops.lighter(ImageChops.lighter(r.point(lut), g.point(lut)), b.point(lut))

    # Build ignore mask (white = ignored).
    ignore_mask = Image.new("L", (cmp_w, cmp_h), 0)
    ignored_draw = ImageDraw.Draw(ignore_mask)
    for x, y, w, h in ignore_boxes:
        if w <= 0 or h <= 0:
            continue
        x0 = max(0, x)
        y0 = max(0, y)
        x1 = min(cmp_w, x + w)
        y1 = min(cmp_h, y + h)
        if x1 > x0 and y1 > y0:
            ignored_draw.rectangle([x0, y0, x1 - 1, y1 - 1], fill=255)

    # Zero out ignored pixels from diff mask.
    keep_mask = ignore_mask.point([0 if i > 0 else 255 for i in range(256)])
    active_diff_mask = ImageChops.multiply(mask, keep_mask)

    total_pixels = cmp_w * cmp_h
    ignored_pixels = ignore_mask.histogram()[255]
    compared_pixels = max(0, total_pixels - ignored_pixels)
    diff_pixels = active_diff_mask.histogram()[255]
    mismatch_pct = (diff_pixels / compared_pixels * 100.0) if compared_pixels else 0.0

    # Viewport (top 1080px) metrics.
    vp_h = min(viewport_height, cmp_h)
    vp_total = cmp_w * vp_h
    vp_ignored = ignore_mask.crop((0, 0, cmp_w, vp_h)).histogram()[255]
    vp_compared = max(0, vp_total - vp_ignored)
    vp_diff = active_diff_mask.crop((0, 0, cmp_w, vp_h)).histogram()[255]
    vp_mismatch_pct = (vp_diff / vp_compared * 100.0) if vp_compared else 0.0

    # Render diff image: dimmed grayscale of ours + red/magenta diff highlight + cyan ignored tint.
    base_gray = ours_cmp.convert("L").convert("RGB")
    base_dim = Image.eval(base_gray, lambda v: int(v * 0.35 + 24))
    red_layer = Image.new("RGB", (cmp_w, cmp_h), (255, 0, 85))
    diff_img = Image.composite(red_layer, base_dim, active_diff_mask)

    if ignored_pixels > 0:
        cyan_layer = Image.new("RGB", (cmp_w, cmp_h), (40, 120, 160))
        diff_img = Image.composite(
            Image.blend(diff_img, cyan_layer, 0.35), diff_img, ignore_mask
        )

    diff_out.parent.mkdir(parents=True, exist_ok=True)
    diff_img.save(diff_out, format="PNG")

    return {
        "liveSize": [live_w, live_h],
        "oursSize": [ours_w, ours_h],
        "comparedSize": [cmp_w, cmp_h],
        "threshold": threshold,
        "totalPixels": total_pixels,
        "ignoredPixels": ignored_pixels,
        "comparedPixels": compared_pixels,
        "diffPixels": diff_pixels,
        "mismatchPct": round(mismatch_pct, 2),
        "viewportHeight": vp_h,
        "viewportDiffPixels": vp_diff,
        "viewportComparedPixels": vp_compared,
        "viewportMismatchPct": round(vp_mismatch_pct, 2),
        "heightDelta": ours_h - live_h,
        "widthDelta": ours_w - live_w,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Diff two PNG screenshots with Pillow.")
    parser.add_argument("--live", required=True, type=Path, help="Path to live reference PNG")
    parser.add_argument("--ours", required=True, type=Path, help="Path to our build PNG")
    parser.add_argument("--diff-out", required=True, type=Path, help="Path to write diff PNG")
    parser.add_argument("--threshold", type=int, default=12, help="Per-channel diff threshold")
    parser.add_argument(
        "--ignore-box",
        action="append",
        default=[],
        help="Ignore rectangle x,y,w,h (repeatable)",
    )
    parser.add_argument(
        "--ignore-json",
        type=str,
        default=None,
        help="JSON array of {x,y,width,height} boxes to ignore",
    )
    parser.add_argument("--viewport-height", type=int, default=1080)
    parser.add_argument("--max-height", type=int, default=None)
    args = parser.parse_args()

    ignore_boxes: list[tuple[int, int, int, int]] = []
    for spec in args.ignore_box:
        ignore_boxes.append(parse_box(spec))
    if args.ignore_json:
        raw = json.loads(args.ignore_json)
        for item in raw:
            if isinstance(item, dict):
                ignore_boxes.append(
                    (
                        int(round(item.get("x", 0))),
                        int(round(item.get("y", 0))),
                        int(round(item.get("width", 0))),
                        int(round(item.get("height", 0))),
                    )
                )

    result = diff_images(
        live_path=args.live,
        ours_path=args.ours,
        diff_out=args.diff_out,
        threshold=args.threshold,
        ignore_boxes=ignore_boxes,
        viewport_height=args.viewport_height,
        max_height=args.max_height,
    )
    print(json.dumps(result))
    return 0


if __name__ == "__main__":
    sys.exit(main())
