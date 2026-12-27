#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Count color and reserved bytes in private 1080 x 2400 PE44 GOP captures."""
import argparse
import json
from pathlib import Path

WIDTH, HEIGHT, STRIDE = 1080, 2400, 4352
# Coordinates in pixels, right/bottom exclusive. Ignore row padding.
REGIONS = {
    'panel': (30, 800, 1050, 2060),
    'console': (65, 85, 980, 521),
    'desktop': (66, 2210, 1010, 2320),
}


def region(data, bounds):
    left, top, right, bottom = bounds
    if len(data) != HEIGHT * STRIDE or not (0 <= left < right <= WIDTH and 0 <= top < bottom <= HEIGHT):
        raise ValueError('Expected a raw CPH2205 GOP capture and a visible rectangle')
    zero = full = 0
    colors = set()
    for y in range(top, bottom):
        row = data[y * STRIDE + left * 4:y * STRIDE + right * 4]
        reserved = row[3::4]
        zero += reserved.count(0)
        full += reserved.count(255)
        colors.update(zip(row[2::4], row[1::4], row[0::4]))
    return dict(xyxy=list(bounds), pixels=(right - left) * (bottom - top),
                rgb_colors=len(colors), reserved_zero=zero, reserved_full=full)


def analyze(path):
    with path.open('rb') as f:
        pixels = f.read(HEIGHT * STRIDE + 1)
    return {name: region(pixels, rect) for name, rect in REGIONS.items()}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('captures', nargs='+', type=Path)
    args = parser.parse_args()
    print(json.dumps([analyze(p) for p in args.captures], indent=2))
