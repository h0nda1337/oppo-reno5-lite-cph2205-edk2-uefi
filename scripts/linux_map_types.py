#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare the printed Linux EFI map to the CPH2205 SLOT geometry. No memory reads."""
import argparse
import json
from pathlib import Path
import re
import struct
import sys

import inspect_lk_memory as lk
import inspect_ram_budget as budget
from inspect_lk_buffers import RAMDISK

# Union of the 16 fixed F.72 mblock entries, NOT LK's transient boot buffers.
# Verify the union against a private capture with --check-layout before use.
FIXED = [(0x47c80000, 0x47d80000), (0x48a00000, 0x48c00000),
         (0x76520000, 0x7e010000), (0x7f800000, 0x7fa41000),
         (0x7fac0000, 0x80000000), (0xbff00000, 0xbff40000),
         (0xbff70000, 0xbfff0000), (0xbffff000, 0xc0000000),
         (0x1bffff000, 0x1c0000000)]
DTB = (0x57300000, 0x57380000)
SLOT = lk.merge_ranges(lk.disjoint(budget.INITIAL + budget.EXTRA + budget.BOUNDARIES + [budget.SLOT]))
LOW = budget.KIB(lk.intersect(SLOT, [budget.LOW]))
HIGH = budget.KIB(lk.intersect(SLOT, [budget.HIGH]))


def geometry():
    """Split at 4 GiB even when the 256 MiB window joins the high bank."""
    groups = {'PLAN_LOW': lk.intersect(SLOT, [budget.LOW]), 'PLAN_HIGH': lk.intersect(SLOT, [budget.HIGH]),
              'FIXED': FIXED, 'SSMR': [budget.rank.HIGH], 'DTB': [DTB], 'RAMDISK': [RAMDISK]}
    others = lk.subtract([budget.DRAM], [r for ranges in groups.values() for r in ranges])
    counts = budget.partition(dict(**groups, UNLISTED=others), [budget.DRAM])
    if (len(SLOT) != 39 or (LOW, HIGH) != (1486584, 2736124) or
            counts['FIXED'] != 137420 or counts['SSMR'] != 409600):
        raise ValueError('Unexpected SLOT or reserved geometry')
    return sorted((start, end, name) for name, ranges in groups.items() for start, end in ranges)


def check_layout(raw):
    nodes = lk.parse_fdt(raw)
    ranks, free, owners = lk.lk_layout(nodes['/memory'])
    buffers = lk.final_lk_owners(nodes, owners)
    fixed = []
    for name, node in nodes.items():
        if not name.startswith('/reserved-memory/') or 'reg' not in node:
            continue
        if (not name.startswith('/reserved-memory/mblock-') or len(node['reg']) != 16 or
                node.get('status') not in (None, b'ok\0', b'okay\0')):
            raise ValueError('Unexpected static owner in FDT')
        fixed.append(lk.interval(*struct.unpack('>QQ', node['reg'])))
    if (len(fixed) != 16 or lk.merge_ranges(lk.disjoint(fixed)) != FIXED or
            buffers['ramdisk_addr_mb'] != RAMDISK or buffers['dtb_kernel_addr_mb'] != DTB or
            lk.subtract(SLOT, free + [buffers['kernel_addr_mb']]) or
            lk.merge_ranges(ranks) != [budget.DRAM] or lk.subtract([budget.rank.HIGH], free)):
        raise ValueError('SLOT geometry differs from the reference physical layout')
    size = int.from_bytes(raw[4:8], 'big')
    if not 0 < size <= DTB[1] - DTB[0]:
        raise ValueError('FDT exceeds its LK buffer')
    return dict(scope='Historical CPH2205 LK/FDT shape only. No final EFI descriptor observations.',
                intervals=len(geometry()), plan_intervals=len(SLOT), fixed_owners=len(fixed),
                fixed_intervals=len(FIXED), fixed_kib=budget.KIB(FIXED), ssmr_kib=budget.KIB([budget.rank.HIGH]),
                plan_low_kib=LOW, plan_high_kib=HIGH, fdt_bytes=size, fdt_rounded_kib=((size+4095)//4096)*4)


ROWS = (
    (r'LINUX TYPES KIB N (\d+) X ([0-9A-F]{2})', ('descriptors', 'flags')),
    (r'EFI L (\d+) H (\d+)', ('efi_low', 'efi_high')),
    (r'MEM (\d+) PRESENT (\d+)', ('memtotal', 'present')),
    (r'C (\d+) B (\d+) L (\d+)', ('conventional', 'boot_services', 'loader')),
    (r'FIX (\d+) S (\d+) D (\d+)', ('fixed_wb', 'ssmr_reserved', 'dramc_type')),
    (r'F (\d+) R (\d+) U (\d+) V (\d+)', ('dtb_boot', 'ramdisk_boot', 'extra_low', 'extra_high')),
    (r'LOSS L (\d+) H (\d+) GAP (\d+)', ('loss_low', 'loss_high', 'missing')),
    (r'RTC (\d+) RTD (\d+) A (\d+) N (\d+)', ('runtime_code', 'runtime_data', 'acpi', 'nvs')),
    (r'RES (\d+) O (\d+) WB (\d+)', ('reserved', 'other', 'wb')),
    (r'K (\d+) E (\d+) T (\d+) Z (\d+)', ('slot', 'edge_acpi', 'swiotlb', 'cma')),
    (r'BOOT (\d+) R (\d+) I (\d+)', ('boot_reserved', 'initrd_freed', 'init_freed')),
    ('RESET IN 60 SECONDS', ()),
)
SCALARS = ('descriptors', 'flags', 'dramc_type')


def accounting(lines):
    """Check disjoint page identities without assuming a specific firmware or RT size."""
    d = {}
    for (pattern, fields), line in zip(ROWS, lines, strict=True):
        m = re.fullmatch(pattern, line, re.ASCII)
        if not m or len(line) > 30:
            raise ValueError(f'Unexpected TYPES row: {line!r}')
        for name, value in zip(fields, m.groups(), strict=True):
            d[name] = int(value, 16 if name == 'flags' else 10)
    efi = d['efi_low'] + d['efi_high']
    loss = d['loss_low'] + d['loss_high']
    typed = sum(d[k] for k in ('runtime_code', 'runtime_data', 'acpi', 'nvs', 'reserved', 'other'))
    freed = d['initrd_freed'] + d['init_freed']
    boot = d['boot_reserved']
    if (not 0 < d['descriptors'] <= 99999 or d['dramc_type'] not in (0, 8) or
            any(v % 4 or v > 8192*1024 for k, v in d.items() if k not in SCALARS) or
            efi != d['conventional'] + d['boot_services'] + d['loader'] or
            d['loss_low'] > LOW or d['loss_high'] > HIGH or typed + d['missing'] != loss or
            d['fixed_wb'] > budget.KIB(FIXED) or d['ssmr_reserved'] > budget.KIB([budget.rank.HIGH]) or
            d['dtb_boot'] > budget.KIB([DTB]) or d['ramdisk_boot'] > budget.KIB([RAMDISK]) or
            d['dtb_boot'] + d['ramdisk_boot'] > d['boot_services'] or
            LOW - d['loss_low'] + d['dtb_boot'] + d['ramdisk_boot'] + d['extra_low'] != d['efi_low'] or
            HIGH - d['loss_high'] + d['extra_high'] != d['efi_high'] or
            not 0 < d['cma'] <= d['memtotal'] <= efi or efi + d['fixed_wb'] > d['wb'] or
            not 0 < d['swiotlb'] <= boot - freed or min(d['initrd_freed'], d['init_freed']) <= 0 or
            d['present'] - boot + freed != d['memtotal'] or boot + d['cma'] >= d['present'] or
            d['slot'] > 36864 or d['slot'] > LOW - d['loss_low'] or
            d['edge_acpi'] > min(16108, d['acpi'], d['loss_high'])):
        raise ValueError('Invalid EFI geometry, type partition or Linux totals')
    d.update(efi_total=efi, residual=d['present'] - boot + freed - d['memtotal'],
             present_minus_wb=d['present'] - d['wb'], present_minus_efi=d['present'] - efi,
             efi_minus_memtotal=efi - d['memtotal'])
    return {k if k in SCALARS else k + '_kib': value for k, value in d.items()}


def check_slot_geometry(lines):
    """Check the SLOT layout. Matching the profile alone cannot establish provenance."""
    d = accounting(lines)
    expected = dict(flags=0, dramc_type=0, fixed_wb_kib=budget.KIB(FIXED),
                    ssmr_reserved_kib=409600, slot_kib=36864, extra_low_kib=0, extra_high_kib=0,
                    missing_kib=0, other_kib=0, cma_kib=65536, swiotlb_kib=65536, present_minus_wb_kib=0)
    loss = d['loss_low_kib'] + d['loss_high_kib']
    if (any(d[k] != value for k, value in expected.items()) or
            not d['dtb_boot_kib'] or not d['ramdisk_boot_kib'] or
            d['present_minus_efi_kib'] != d['fixed_wb_kib'] + loss):
        raise ValueError('The typed observation does not close against the board profile')
    return d


def check_phone_types(lines):
    """For transcribed device observations. Keep QEMU results under their own scope."""
    return check_slot_geometry(lines)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_mutually_exclusive_group(required=True)
    actions.add_argument('--emit-layout', action='store_true', help='emit the table for the optional Linux guest')
    actions.add_argument('--check-layout', type=Path, metavar='DTB', help='compare the template to a private LK FDT')
    actions.add_argument('--phone', action='store_true', help='validate 12 transcribed board rows from stdin')
    args = parser.parse_args()
    if args.emit_layout:
        for a, b, kind in geometry():
            print(f'    {{0x{a:x}ULL, 0x{b:x}ULL, {kind}}},')
    elif args.check_layout:
        print(json.dumps(check_layout(args.check_layout.read_bytes()), indent=2))
    else:
        print(json.dumps(check_phone_types(sys.stdin.read().splitlines()), indent=2))
