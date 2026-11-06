#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Measure the pixel offset between two screenshots of the same, static screen.

    tools/shift-measure.py before.png after.png [max]

Prints the (dx, dy) that best maps `before` onto `after`, i.e. how far the
image moved, plus the residual difference (0 means a pixel-exact match).
Requires Pillow.
"""
import sys

from PIL import Image, ImageChops, ImageStat


def residual(a, b, dx, dy, m):
    w, h = a.size
    # Region of `after` that, moved back by (dx, dy), stays inside `before`.
    box_b = (m + dx, m + dy, w - m + dx, h - m + dy)
    box_a = (m, m, w - m, h - m)
    diff = ImageChops.difference(a.crop(box_a), b.crop(box_b))
    return sum(ImageStat.Stat(diff).mean)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    a = Image.open(sys.argv[1]).convert("L")
    b = Image.open(sys.argv[2]).convert("L")
    if a.size != b.size:
        print(f"size mismatch {a.size} vs {b.size}")
        return 1
    m = int(sys.argv[3]) if len(sys.argv) > 3 else 8
    best = None
    for dy in range(-m, m + 1):
        for dx in range(-m, m + 1):
            r = residual(a, b, dx, dy, m)
            if best is None or r < best[0]:
                best = (r, dx, dy)
    r, dx, dy = best
    print(f"offset dx={dx} dy={dy} residual={r:.4f} size={a.size[0]}x{a.size[1]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
