#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Count color and reserved bytes in private 1080 x 2400 PE44 GOP captures."""
import argparse
import json
import re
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


# Exact samples of the PE44 5x7 cells on this board. No OCR of photographs.
# X, Y and scale in Panel44.h units (3 screen pixels), then character count.
FIELDS = {
    'logo': (28, 16, 2, 12), 'attempt': (220, 16, 2, 9),
    'memory': (14, 82, 5, 10), 'total': (16, 129, 2, 26),
    'available': (16, 151, 2, 26), 'info': (16, 190, 2, 26),
    'init': (16, 217, 2, 13), 'cells': (181, 217, 2, 12),
    'input': (16, 242, 2, 26), 'drives': (16, 267, 2, 26),
    'ver': (16, 308, 2, 26), 'time': (16, 372, 2, 26),
}


def panel_rows(data):
    """Recover labels from raw BGR, ignoring the reserved byte. Reject ambiguous cells."""
    if len(data) != HEIGHT * STRIDE:
        raise ValueError('Expected one complete CPH2205 GOP capture')
    source = Path(__file__).with_name('Panel44.h').read_text(encoding='utf-8')
    alphabet = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ .:=/-?'
    cells = re.findall(r'\{([0-9]+(?:,[0-9]+){6})\}', source.split('static const BYTE *glyph')[0])
    lookup = {tuple(map(int, rows.split(','))): ch for rows, ch in zip(cells, alphabet, strict=True)}
    if len(lookup) != len(alphabet):
        raise ValueError('Ambiguous PE44 glyphs')

    def bit(x, y):
        left, top, _, _ = REGIONS['panel']
        i = (top + 3*y + 1)*STRIDE + (left + 3*x + 1)*4
        return int(data[i:i+3] != b'\x29\x1b\x0f')

    result = {}
    for key, (x, y, scale, count) in FIELDS.items():
        text = []
        for i in range(count):
            left = x + 6*scale*i + scale//2
            top = y + scale//2
            glyph = tuple(sum(bit(left + c*scale, top + r*scale) << (4-c) for c in range(5))
                          for r in range(7))
            if glyph not in lookup:
                raise ValueError(f'Unrecognized PE44 cell in {key}')
            text.append(lookup[glyph])
        result[key] = ''.join(text).strip()
    if result['logo'] != 'WINPE ARM64' or result['attempt'] != 'OPPO / 44':
        raise ValueError('PE44 panel absent or incomplete')
    return result


def analyze(path, *, panel=False):
    with path.open('rb') as f:
        pixels = f.read(HEIGHT * STRIDE + 1)
    result = {name: region(pixels, rect) for name, rect in REGIONS.items()}
    if panel:
        result['labels'] = panel_rows(pixels)
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('captures', nargs='+', type=Path)
    parser.add_argument('--panel', action='store_true', help='Read PE44 labels at native coordinates')
    args = parser.parse_args()
    print(json.dumps([analyze(p, panel=args.panel) for p in args.captures], indent=2))
