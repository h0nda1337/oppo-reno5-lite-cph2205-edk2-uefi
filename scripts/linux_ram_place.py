#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check a 12-line PLACE transcription. A screen cannot identify the booted files on its own."""
import json
import re
import sys
import zlib

import ram_order_ranges as ranges
from ram_virt_checks import require

ARCHIVE = 'e3fe49118e0030b84ddb1b1a91850f4d498dae9dbc7eb642789dbc6728721b6a'
SIZE = 349186
IMAGE = 37888 * 1024
PE = IMAGE + 65536
ALIGN = 2 << 20
EFI = 4220824
LOW, HIGH = 1486824, 2734000
ROWS = (
    'LINUX PLACE KIB N {count} R {images}',
    'PE {pe} A {aligned}',
    'K {code} D {data}',
    'COPY {copy} MAP {address}',
    'EQ {first} {last} ORD {order} MASK {mask}',
    'PRE {before} END {final}',
    'MEM {total} L {low} Z {swiotlb}',
    'H {ld} {ldata} {bs} {bdata} {conventional}',
    'GAP {gap} PE {available} INIT {init}',
    'DIFF {index} T {kind} CRC {crc}',
    'FROM {start} TO {end}',
    'RESET IN 60 SECONDS',
)
ADDRESS = ('pe', 'aligned', 'code', 'data', 'copy', 'address', 'start', 'end')
WIDTHS = {**dict.fromkeys(ADDRESS, 9), 'mask': 3, 'crc': 8}
KINDS = (0, 1, 2, 3, 4, 5, 6, 7, 9)
GENERAL = ('ld', 'ldata', 'bs', 'bdata', 'conventional')


def read_panel(lines):
    values = {}
    for template, line in zip(ROWS, lines, strict=True):
        names = re.findall(r'\{(\w+)\}', template)
        patterns = {name: '([0-9A-F]{%d})' % WIDTHS[name] if name in WIDTHS else '(0|[1-9][0-9]{0,6})'
                    for name in names}
        found = re.fullmatch(template.format(**patterns), line, re.ASCII)
        require(found and len(line) <= 30, f'Unexpected PLACE row {line!r}')
        for name, raw in zip(names, found.groups(), strict=True):
            values[name] = int(raw, 16 if name in WIDTHS else 10)
    return values


def geometry(d):
    lo, pe, copy = d['aligned'], d['pe'], d['copy']
    require(d['images'] == 1 + bool(copy) and 1 << 32 <= pe <= 0x1c0000000 - PE and
            not pe % 4096 and lo == ((pe + 65535) & -65536) and
            bool(lo % ALIGN) == bool(copy), 'Unexpected PE allocation or alignment')
    if copy:
        require(not copy % ALIGN and 1 << 32 <= copy <= 0x1c0000000 - IMAGE and
                (copy + IMAGE <= pe or pe + PE <= copy), 'Bad second image')
    require(d['code'] == (copy or lo) and d['data'] == d['code'] + 0x2040000,
            'Disagreement with kernel resources')
    addr = d['address']
    require(addr % 4096 == 64 and 0x1bf044000 <= addr and addr + d['count']*48 <= 0x1bffff000 and
            (addr + d['count']*48 - 1)//4096 - addr//4096 == 1, 'EFI map extent')
    for base, size in ((pe, PE), (copy, IMAGE)):
        require(not base or base + size <= addr - 64 or base >= addr - 64 + 8192,
                'EFI map overlaps a loader image')


def compare(d, doc):
    """Use independent binary traces. Accept a partial match and report it as such."""
    ref = 'last' if d['copy'] else 'first'
    selected = doc[ref]['observer']
    obs = selected['exit_boot_services']
    rows = {key: ranges.read(doc[key]['observer']) for key in ranges.BASES}
    size, n = len(rows[ref]), d['count']
    common = len(set(rows['first']) & set(rows['last']))
    a, b = d['first'], d['last']
    require(85 <= n <= 169 and a <= min(len(rows['first']), n) and b <= min(len(rows['last']), n) and
            max(0, a+b-n, a+common-len(rows['first']), b+common-len(rows['last'])) <= min(common, a, b) and
            d['order'] <= d[ref], 'Inconsistent match counts')
    require(not (d['mask'] & ~sum(1 << k for k in KINDS)), 'Bad difference mask')
    # Both maps describe the identical total span. A strict subset cannot
    # cover the same number of bytes with disjoint, nonempty ranges.
    require(n == size or d[ref] < min(n, size), 'Incomplete map with no changed intervals')
    exact = n == size == d[ref]
    require((not d['mask']) == exact, 'Inconsistent difference mask')
    if exact:
        require((a, b) == (size, common) if ref == 'first' else (a, b) == (common, size),
                'Unexpected intersection with other geometry')
        require(d['order'] != n-1, 'A permutation cannot move only one row')
        area, = [x for _, kind, (x, z), _ in rows[ref] if kind == 1 and z-x == PE]
        block, = [x for _, kind, (x, z), _ in rows[ref] if kind == 9 and z-x == 8192]
        require(d['pe'] == area and d['code'] == int(obs['kernel_base'], 16) and
                d['address'] == block + 64, 'Exact map with inconsistent image or map address')
        for k, label in zip((1, 2, 3, 4, 7), GENERAL, strict=True):
            require(d[label] <= obs['final_by_type_kib'][str(k)], 'Retention larger than EFI type')
        if d['order'] == n:
            binary = b''.join(map(ranges.decode, selected['physical_ranges']))
            require(zlib.crc32(binary) == d['crc'], 'Unexpected reconstructed map checksum')
    require(bool(d['index']) == (n > d[ref]), 'Missing or unexpected difference')
    if d['index']:
        kind, lo, hi = d['kind'], d['start'], d['end']
        require(d['index'] <= min(n, d[ref]+1) and kind in KINDS and d['mask'] & (1 << kind) and
                0x40000000 <= lo < hi <= 0x1c0000000 and not (lo | hi) % 4096 and
                not any(k == kind and span == (lo, hi) for _, k, span, _ in rows[ref]),
                'Invalid first unmatched interval')
    else:
        require(d['kind'] == d['start'] == d['end'] == 0, 'Extra difference data')
    return ref, exact


def accounting(lines):
    d = read_panel(lines)
    geometry(d)
    ref, exact = compare(d, json.loads(ranges.RECORD.read_text()))
    values = ('low', 'total', 'before', 'final', 'gap', 'available', *GENERAL)
    require(all(not d[k] % 4 for k in values) and d['swiotlb'] == 65536 and d['init'] == 3136 and
            0 < d['low'] <= LOW and 0 < d['total']-d['low'] <= HIGH and
            0 < d['before'] < d['final'] <= EFI and d['gap'] <= 98304 and d['available'] <= PE // 1024,
            'Inconsistent Linux or DXE measurements')
    held = dict(zip(('1', '2', '3', '4', '7'), (d[k] for k in GENERAL), strict=True))
    cost = sum(held.values())
    live = IMAGE//1024 - d['init']
    # The low SWIOTLB pool and the loaded high image cannot be managed.
    # Kinit is the only released part of the executable itself.
    require(LOW - d['low'] >= d['swiotlb'] and HIGH - (d['total'] - d['low']) >= d['ld'] and
            (bool(d['copy']) or d['init'] <= d['available'] <= d['init'] + 64),
            'Inconsistent low pool or high image placement')
    if 0x1a0000000 <= d['code'] and d['code'] + IMAGE <= 0x1a6000000:
        require(d['init'] <= d['gap'] <= 98304 - live, 'Impossible managed GAP')
    require(d['total'] + cost == EFI and cost >= live + d['swiotlb'] and d['ld'] >= live and
            d['ld'] + d['available'] == PE//1024 + (live if d['copy'] else 0),
            'Inconsistent retained amounts')
    return dict(descriptors=d['count'], loader_images=d['images'], addresses={k: hex(d[k]) for k in ADDRESS[:6]},
                reference=ref, matched=[d['first'], d['last']], same_position=d['order'],
                exact_physical_fields=exact, same_order=exact and d['order'] == d['count'],
                different_types=[k for k in KINDS if d['mask'] & (1 << k)],
                first_difference=None if not d['index'] else
                dict(index=d['index'], type=d['kind'], start=hex(d['start']), end=hex(d['end'])),
                reconstructed_crc32=f"{d['crc']:08x}", before_kib=d['before'], final_kib=d['final'],
                memtotal_kib=d['total'], low_kib=d['low'], high_kib=d['total']-d['low'],
                held_by_type_kib=held, held_kib=cost, swiotlb_kib=d['swiotlb'],
                managed_gap_kib=d['gap'], managed_pe_kib=d['available'], freed_init_kib=d['init'])


if __name__ == '__main__':
    print(json.dumps(accounting(sys.stdin.read().splitlines()), indent=2))
