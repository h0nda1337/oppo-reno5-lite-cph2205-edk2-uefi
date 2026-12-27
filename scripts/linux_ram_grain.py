#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check a GRAIN screen using only the twelve transcribed rows. No device access."""
import argparse
import json
from pathlib import Path
import re
import sys

from ram_virt_checks import b, lk, types, require

FOUR = 4 * 1024 * 1024
MATCH = 4024256
STEP = 64
ROWS = (
    'LINUX GRAIN KIB N {count} P 64',
    'EFI {efi} L {efi_low} H {efi_high}',
    'MEM {total} L {low} H {high}',
    'PFN {pfns} USE {use} BAD {bad}',
    'RSV {reserved} NONE {none}',
    'PRESENT {present} BOOT {boot}',
    'RT {runtime} ACPI {acpi} LK 240',
    'RD {rd} INIT {init} SW {sw}',
    'CMA 0 TAIL {tails} SLOT {slot}',
    'CPU 1 FREE {free} M {address}',
    'EFI {map_sig} PFN {page_sig}',
    'RESET IN 60 SECONDS',
)
HEX = dict(address=9, map_sig=8, page_sig=8)


def read_panel(rows):
    out = {}
    for line, fmt in zip(rows, ROWS, strict=True):
        keys = re.findall(r'{(\w+)}', fmt)
        pattern = {k: '([0-9A-F]{%d})' % HEX[k] if k in HEX else '(0|[1-9][0-9]{0,6})'
                   for k in keys}
        result = re.fullmatch(fmt.format(**pattern), line, re.ASCII)
        require(result and len(line) <= 31, f'Unexpected GRAIN row {line!r}')
        for k, raw in zip(keys, result.groups(), strict=True):
            out[k] = int(raw, 16 if k in HEX else 10)
    return out


def accounting(rows):
    d = read_panel(rows)
    # Screen quantities are KiB except the descriptor and PFN counts, address
    # and fingerprints. Keep Linux present pages separate from kpageflags.
    require(85 <= d['count'] <= 256 and d['address'] % 4096 == 64 and
            not lk.subtract([(d['address'] - 40, d['address'] + 48 * d['count'])],
                            lk.intersect(types.SLOT, [b.HIGH])), 'Invalid EFI array')
    require((d['efi_low'], d['efi_high'], d['runtime'], d['acpi']) ==
            (types.LOW, types.HIGH - 2112 - 12, 2112, 12) and
            d['efi'] == d['efi_low'] + d['efi_high'] == 4220584, 'Wrong EFI totals')
    require(d['present'] == d['efi'] + d['runtime'] + d['acpi'] + b.KIB(types.FIXED)
            == 4360128, 'Wrong RAM geometry')
    require(all(d[k] % STEP == 0 for k in ('low', 'high', 'free', 'reserved', 'none',
                                          'boot', 'rd', 'init')), 'Partial Linux page')
    require(0 < d['low'] <= d['efi_low'] and 0 < d['high'] <= d['efi_high'] and
            d['total'] == d['low'] + d['high'] == d['use'] * STEP and
            0 < d['free'] <= d['total'], 'Inconsistent managed memory')
    require(d['bad'] == 0 and d['pfns'] == 98304 and
            d['total'] + d['reserved'] + d['none'] == STEP * d['pfns'] == b.KIB([b.DRAM]),
            'Inconsistent PFN classes')
    require((d['sw'], d['rd'], d['init']) == (8192, 384, 1088) and
            d['total'] == d['present'] - d['boot'] + d['rd'] + d['init'] and
            d['efi'] - d['total'] >= d['sw'], 'Unexpected kernel accounting')
    require(d['tails'] == b.KIB(b.TAILS) == 317440 and d['slot'] == b.KIB([b.SLOT]) == 36864,
            'Missing recovered pages')
    return dict(descriptors=d['count'], page_kib=STEP, pfns=d['pfns'], managed_pfns=d['use'],
                outside_efi=d['bad'], reserved_kib=d['reserved'], nopage_kib=d['none'],
                efi_kib=d['efi'], memtotal_kib=d['total'], low_kib=d['low'], high_kib=d['high'],
                memfree_kib=d['free'], present_kib=d['present'], boot_reserved_kib=d['boot'],
                boot_released_kib=d['rd'] + d['init'], swiotlb_kib=d['sw'],
                efi_minus_managed_kib=d['efi'] - d['total'], delta_match_kib=d['total'] - MATCH,
                delta_4g_total_kib=d['total'] - FOUR, delta_4g_free_kib=d['free'] - FOUR,
                map_address=hex(d['address']), map_fnv32='%08X' % d['map_sig'],
                pfn_fnv32='%08X' % d['page_sig'])


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('panel', type=Path, nargs='?')
    args = p.parse_args()
    raw = args.panel.read_text(encoding='ascii') if args.panel else sys.stdin.read()
    print(json.dumps(accounting(raw.splitlines()), indent=2))
