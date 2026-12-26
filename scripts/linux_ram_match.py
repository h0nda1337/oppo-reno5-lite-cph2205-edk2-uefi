#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare physical EFI fields with a TCG reference and audit Linux's page accounting."""
import argparse
import gzip
import json
from pathlib import Path
import re
import sys
import zlib

import ram_intid_checks as check
from ram_intid_checks import place, ranges, require

REFERENCE = ranges.RECORD.with_name('ram-intids-2026-12-25.json')
PROFILE = '512-16'
ARCHIVE = '9cc7eb5b300e8e1d4a14efe2903089d8eaefaf21c3090b03119879c4d55d63f8'
SIZE = 352256
PAGE = 4096
LIMIT = 384 * 1024


def reference():
    doc = json.loads(REFERENCE.read_text())
    control = json.loads(ranges.RECORD.read_text())
    case = doc['cases'][PROFILE]
    require(check.reconcile(doc['cases'], control) == doc['comparison'] and
            doc['comparison']['panel_reproduced'] == PROFILE, 'Invalid PLACE control')
    return check.recover(case, control[check.REFERENCE]['observer']['physical_ranges'])[1]


def emit(rows):
    require(len(rows) == 101, 'Unexpected reference')
    print('static const struct place_region ref_match[] = {')
    for _, kind, (lo, hi), attr in rows:
        print(f'    {{{kind}, 0x{lo:x}ULL, 0x{hi:x}ULL, 0x{attr:x}ULL}},')
    print('};')


def aligned(data):
    """Keep the same 384 KiB EFI allocation and at least one byte of zero padding."""
    require(320 * 1024 < len(data) < LIMIT, 'Unexpected size for this test')
    result = data + bytes(PAGE - len(data) % PAGE)
    require(gzip.decompress(result) == gzip.decompress(data), 'Changed initramfs')
    return result


ROWS = (
    'LINUX MATCH KIB N {count} R {images}',
    'EQ {equal} ORD {ordered} CRC {crc}',
    'DIFF {diff} T {kind} MASK {mask}',
    'FROM {start} TO {end}',
    'PRE {pre} END {final}',
    'MEM {total} L {low}',
    'NORMAL {normal} NOMAP {nomap}',
    'RSV {rounded} CMA {cma} A {acpi}',
    'C {cma_base} Z {sw_base}',
    'OUT {outside} ABSENT {absent}',
    'RD {released} MISS {partial} BOOT {boot}',
    'RESET IN 60 SECONDS',
)
WIDTHS = dict(start=9, end=9, crc=8, mask=3, cma_base=8, sw_base=8)


def read_panel(lines):
    values = {}
    for line, row in zip(lines, ROWS, strict=True):
        fields = re.findall(r'{(\w+)}', row)
        patterns = {k: '([0-9A-F]{%d})' % WIDTHS[k] if k in WIDTHS else '(0|[1-9][0-9]{0,6})'
                    for k in fields}
        match = re.fullmatch(row.format(**patterns), line, re.ASCII)
        require(match and len(line) <= 30, f'Unexpected MATCH row {line!r}')
        for k, raw in zip(fields, match.groups(), strict=True):
            values[k] = int(raw, 16 if k in WIDTHS else 10)
    return values


def comparison(d, ref):
    n, size = d['count'], len(ref)
    eq, order = d['equal'], d['ordered']
    i, start, end, kind = (d[k] for k in ('diff', 'start', 'end', 'kind'))
    exact = eq == size == n
    require(85 <= n <= 169 and d['images'] in (1, 2) and order <= eq <= min(n, size) and
            (exact or eq < min(n, size)) and bool(i) != exact and
            bool(d['mask']) != exact and not d['mask'] & ~sum(1 << k for k in place.KINDS),
            'Inconsistent descriptor counts or difference mask')
    if exact:
        require(not (kind or start or end) and order != n-1 and
                d['images'] == sum(k == 1 for _, k, _, _ in ref), 'Exact map with inconsistent evidence')
        if order == n:
            packed = b''.join(ranges.e.DESC.pack(k, 0, a, 0, (b-a)//PAGE, attr, 0)
                              for _, k, (a, b), attr in ref)
            require(zlib.crc32(packed) == d['crc'], 'Bad checksum of the matching rows')
    else:
        require(i <= eq + 1 and kind in place.KINDS and d['mask'] & (1 << kind) and
                0x40000000 <= start < end <= 0x1c0000000 and not (start | end) % PAGE and
                not any(k == kind and span == (start, end) for _, k, span, _ in ref),
                'Bad first unmatched row')
    return dict(descriptors=n, loader_images=d['images'], matching=eq, same_position=order,
                exact_in_order=exact and order == n, reconstructed_crc32=f"{d['crc']:08x}",
                different_types=[k for k in place.KINDS if d['mask'] & (1 << k)],
                first_difference=None if not i else dict(index=i, type=kind, start=hex(start), end=hex(end)))


def accounting(lines):
    d = read_panel(lines)
    matching = comparison(d, reference())
    total, low, normal, nomap = (d[k] for k in ('total', 'low', 'normal', 'nomap'))
    rounded, cma, partial, rd = (d[k] for k in ('rounded', 'cma', 'partial', 'released'))
    a, b = d['cma_base'], d['sw_base']
    require(cma == 65536 and not (a | b) % PAGE and
            min(a, b) >= 0x40000000 and max(a, b) <= (1 << 32) - (64 << 20) and
            abs(a-b) >= 64 << 20, 'Invalid low DMA windows')
    require(all(d[k] % 4 == 0 for k in ('total', 'low', 'outside', 'absent', 'pre', 'final', 'released')) and
            0 < d['pre'] < d['final'] <= place.EFI and cma <= low <= place.LOW - 65536 and
            0 < total - low <= place.HIGH - 34752 and d['acpi'] == 12 and
            normal == place.EFI + d['acpi'] and nomap == 137420 + 1152 + 960 and
            normal + nomap + d['outside'] + d['absent'] == 6 << 20, 'Inconsistent page classes')
    require(partial in (0, 4) and 320 <= rd <= 384 - partial and
            normal + cma == total + rounded + partial and
            total + d['boot'] == normal + nomap + 3136 + rd, 'Unbalanced reservation or release')
    return dict(**matching, before_kib=d['pre'], final_kib=d['final'], memtotal_kib=total,
                low_kib=low, high_kib=total-low, normal_kib=normal, nomap_kib=nomap,
                rounded_reservations_kib=rounded, cma_managed_kib=cma, acpi_held_kib=d['acpi'],
                cma_base=hex(a), swiotlb_base=hex(b), swiotlb_kib=65536,
                reserved_outside_present_kib=d['outside'],
                nopage_kib=d['absent'], initrd_freed_kib=rd, held_outside_reservations_kib=partial,
                boot_reserved_kib=d['boot'], efi_minus_memtotal_kib=place.EFI-total)

if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    mode = cli.add_mutually_exclusive_group()
    mode.add_argument('--emit', action='store_true')
    mode.add_argument('--align', type=Path)
    args = cli.parse_args()
    if args.emit:
        emit(reference())
    elif args.align:
        args.align.write_bytes(aligned(args.align.read_bytes()))
    else:
        print(json.dumps(accounting(sys.stdin.read().splitlines()), indent=2))
