# SPDX-License-Identifier: BSD-2-Clause
"""Compare a round trip on the Spanish Windows region list in the PC model.

The operator chooses the three settled PNGs, in order. This only checks
visible motion. Review the times, board report and guest independently.
"""
import argparse
from hashlib import sha256
import json
from pathlib import Path


def inspect(path):
    from PIL import Image
    if path.is_symlink() or not path.is_file() or path.stat().st_size > 12 << 20:
        raise ValueError('Expected a local VM frame')
    with Image.open(path, formats=['PNG']) as frame:
        if frame.size != (1080, 2400) or frame.mode != 'RGB' or frame.is_animated:
            raise ValueError('Expected the original 1080 x 2400 RGB capture')

        def digest(rect):
            return sha256(frame.crop(rect).tobytes()).hexdigest()

        def blue(x, y):
            r, g, b = frame.getpixel((x, y))
            return b > 105 and b > r + 75 and b > g + 30

        # The band excludes the scroll thumb, title, button and page background.
        rows = range(1142, 1764)
        bar = [y for y in rows if all(blue(x, y) for x in (480, 545, 790))]
        ink = []
        pixels = frame.load()
        for y in rows:
            line = 0
            for x in range(184, 418):
                line = (line << 1) | int(max(pixels[x, y]) < 142)
            ink.append(line)
        return dict(title=digest((150, 1042, 928, 1114)), confirm=digest((760, 1801, 922, 1883)),
                    body=digest((175, 1142, 890, 1764)), has_button=blue(788, 1832),
                    selected=[min(bar), max(bar)] if bar else [], ink=ink)


def alignment(a, b):
    """Find a shared strip of dark letters by intersecting their row masks."""
    if len(a) != 622 or len(b) != len(a):
        raise ValueError('Unexpected viewport')

    def compare(dy):
        left, right = (a[-dy:], b[:len(b) + dy]) if dy < 0 else (a[:len(a) - dy], b[dy:])
        hits = sum((u & v).bit_count() for u, v in zip(left, right))
        total = sum((u | v).bit_count() for u, v in zip(left, right))
        return (round(hits / total, 4) if hits >= 225 else 0, hits, dy)

    score, common, shift = max(compare(d) for d in range(-540, 541))
    return dict(dy=shift if score else None, matched=common, score=score)


def verify(start, middle, end):
    if any(s['title'] != start['title'] or s['confirm'] != start['confirm'] or
           not s['has_button'] or sum(x.bit_count() for x in s['ink']) < 500
           for s in (start, middle, end)):
        raise ValueError('The heading, button or list does not match this layout')
    if start['selected'] != [1144, 1202] or middle['selected']:
        raise ValueError('Expected the first row at the top and then off screen')
    if middle['body'] in (start['body'], end['body']):
        raise ValueError('List body unchanged')
    up = alignment(start['ink'], middle['ink'])
    down = alignment(middle['ink'], end['ink'])
    exact = start['body'] == end['body']
    matched = (up['score'] > .48 and up['dy'] < -60 and
               down['score'] > .48 and down['dy'] > 60)
    # Momentum may take the entire list of visible names out of view.
    # In this case insist on both a new set of names and an exact return.
    if not matched:
        changes = sum((a ^ b).bit_count() for a, b in zip(start['ink'], middle['ink']))
        if not exact or changes < 800 or (up['score'] > .48 and up['dy'] >= -60):
            raise ValueError('No round trip with verified direction or exact return')
    return dict(up=up, down=down, exact_return=exact, matched_offsets=matched)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('frames', nargs=3, type=Path, metavar='PNG')
    paths = parser.parse_args().frames
    if len(set(p.resolve() for p in paths)) != 3:
        parser.error('Select three different captures')
    verdict = verify(*(inspect(p) for p in paths))
    print(json.dumps(verdict, indent=2))


if __name__ == '__main__':
    main()
