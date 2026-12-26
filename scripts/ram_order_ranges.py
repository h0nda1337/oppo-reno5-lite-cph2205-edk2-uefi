#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Verify synthetic interval lists against both binary map digests and emit reference data."""
from hashlib import sha256
import json
from pathlib import Path
import re

import ram_exit_efi as e
from ram_virt_checks import require

RECORD = Path(__file__).resolve().parents[1] / 'evidence/ram-order-2026-12-25.json'
BASES = ('first', 'last')


def decode(row):
    """Type, byte start, exclusive byte limit and attributes. Only TCG data goes here."""
    match = re.fullmatch(r'([0-79]) ([1-9a-f][0-9a-f]{7,8}) ([1-9a-f][0-9a-f]{7,8}) (0|9|8000000000000009)', row)
    require(match, 'Unexpected range syntax')
    kind, lo, hi, attr = (int(x, 16) for x in match.groups())
    require(lo < hi and not (lo | hi) % e.PAGE and
            (attr == (9 | e.rv.RUN) if kind in (5, 6) else attr == 9 or (kind == attr == 0)),
            'Unaligned range or mismatched attribute')
    return e.DESC.pack(kind, 0, lo, 0, (hi-lo)//e.PAGE, attr, 0)


def read(observer):
    proof = observer['exit_boot_services']
    data = b''.join(decode(row) for row in observer['physical_ranges'])
    rows = e.entries(data)
    require(len(rows) == proof['descriptors'][-1] and
            sha256(data).hexdigest() == proof['physical_map_sha256'] and
            sha256(e.normalized(data, native=True)).hexdigest() == proof['accepted_map_sha256'],
            'Synthetic map differs from the EFI trace')
    return rows


def emit(doc):
    """C metadata only. These byte intervals never authorize any memory access."""
    for key, size in zip(BASES, (97, 101), strict=True):
        rows = read(doc[key]['observer'])
        require(len(rows) == size, 'Unknown reference geometry')
        print('static const struct place_region ref_' + key + '[] = {')
        for _, kind, (lo, hi), attr in rows:
            print(f'    {{{kind}, 0x{lo:x}ULL, 0x{hi:x}ULL, 0x{attr:x}ULL}},')
        print('};')


if __name__ == '__main__':
    emit(json.loads(RECORD.read_text()))
