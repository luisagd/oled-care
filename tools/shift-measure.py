#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Measure the pixel offset between two screenshots of the same screen.

    tools/shift-measure.py before.png after.png [--max N] [--crop X,Y,W,H]

Prints the (dx, dy) that best maps `before` onto `after`, i.e. how far the
image moved, plus the residual difference (0 means a pixel-exact match).
Use --crop to compare only a static region (e.g. the taskbar) when the rest
of the screen changed between the shots. Requires Pillow.
"""
import argparse
import sys

from PIL import Image, ImageChops, ImageStat


def main():
    p = argparse.ArgumentParser()
    p.add_argument("before")
    p.add_argument("after")
    p.add_argument("--max", type=int, default=8, help="largest offset to try")
    p.add_argument("--crop", help="X,Y,W,H region of `before` to match")
    args = p.parse_args()

    a = Image.open(args.before).convert("L")
    b = Image.open(args.after).convert("L")
    if a.size != b.size:
        print(f"size mismatch {a.size} vs {b.size}")
        return 1
    m = args.max
    w, h = a.size
    if args.crop:
        x, y, cw, ch = (int(v) for v in args.crop.split(","))
    else:
        x, y, cw, ch = 0, 0, w, h
    # Keep the reference box far enough from the borders for every candidate.
    x0, y0 = max(x, m), max(y, m)
    x1, y1 = min(x + cw, w - m), min(y + ch, h - m)
    ref = a.crop((x0, y0, x1, y1))

    best = None
    for dy in range(-m, m + 1):
        for dx in range(-m, m + 1):
            cand = b.crop((x0 + dx, y0 + dy, x1 + dx, y1 + dy))
            r = sum(ImageStat.Stat(ImageChops.difference(ref, cand)).mean)
            if best is None or r < best[0]:
                best = (r, dx, dy)
    r, dx, dy = best
    print(f"offset dx={dx} dy={dy} residual={r:.4f} region={x0},{y0},{x1 - x0}x{y1 - y0}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
