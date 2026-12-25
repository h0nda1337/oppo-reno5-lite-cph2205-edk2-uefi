#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Verify a transcribed AUDIT screen, or boot a separate QEMU-only replay."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys

import linux_map_types as layout
import ram_virt_checks as rv
import run_ram_virt as virt
from linux_ram_accounting import slot_accounting

ARCHIVE = '714413839f378436e26fa929ce17d9c836b64c0cd6fc28f598b46b2993e53cf7'
ROWS = (
    'LINUX AUDIT KIB N {descriptors} X 00',
    'EFI L {efi_low} H {efi_high}',
    'MEM {memtotal} PRESENT {present}',
    'FIX {fixed_wb} S {ssmr_reserved} D 0',
    'F {dtb_boot} R {ramdisk_boot} K {slot} M {map}',
    'RTC {runtime_code} RTD {runtime_data} A {acpi} T {runtime_records}',
    'WB {wb} C {cma} Z {swiotlb}',
    'PRE {before} END {final}',
    'RES {resources} ALLOC {allocations} GCD {gcd}',
    'AT {queries} GAP {high_gap} E {edge_acpi}',
    'BOOT {boot_reserved} R {initrd_freed} I {init_freed}',
    'RESET IN 60 SECONDS',
)
COUNTS = {'descriptors', 'runtime_records', 'resources', 'allocations', 'gcd', 'queries'}


def accounting(lines):
    """Validate measurements, not their provenance. Never infer unprinted addresses."""
    d = {}
    for template, line in zip(ROWS, lines, strict=True):
        names = re.findall(r'\{(\w+)\}', template)
        pattern = template.format(**{name: r'(0|[1-9][0-9]{0,7})' for name in names})
        m = re.fullmatch(pattern, line, re.ASCII)
        if not m or len(line) > 30:
            raise ValueError(f'Unexpected AUDIT row: {line!r}')
        d.update(zip(names, map(int, m.groups()), strict=True))
    total = d['efi_low'] + d['efi_high']
    runtime = d['runtime_code'] + d['runtime_data']
    freed = d['initrd_freed'] + d['init_freed']
    system = layout.LOW + layout.HIGH + 240
    fixed = rv.b.KIB(layout.FIXED)
    if (any(not v or v % 4 for k, v in d.items() if k not in COUNTS) or
            d['queries'] != 2 * rv.b.KIB(rv.DRAM) // 4 or
            not 1 <= d['resources'] <= 96 or not 10 <= d['allocations'] <= 112 or
            not 1 <= d['gcd'] <= 4096 or not 2 <= d['runtime_records'] <= 32 or
            not 4096 < 64 + 48 * d['descriptors'] <= 8192 or
            (d['runtime_code'] | d['runtime_data']) % 64 or runtime < d['runtime_records'] * 64 or
            d['fixed_wb'] != fixed or d['ssmr_reserved'] != 409600 or d['high_gap'] != 98304 or
            d['dtb_boot'] != 236 or d['ramdisk_boot'] != 4 or d['slot'] != 36864 or
            d['edge_acpi'] != 8 or d['map'] != 8 or d['acpi'] != 12 or
            d['efi_low'] != layout.LOW + 240 or d['efi_high'] + runtime + d['acpi'] != layout.HIGH or
            d['wb'] != d['present'] or d['wb'] != system + fixed or
            d['present'] - d['boot_reserved'] + freed != d['memtotal'] or
            not d['cma'] <= d['memtotal'] <= total or
            not d['swiotlb'] <= d['boot_reserved'] - freed or d['boot_reserved'] + d['cma'] >= d['present'] or
            not 0 < d['before'] <= system - runtime - 413460 or
            not d['before'] < d['final'] <= total + d['map']):
        raise ValueError('Inconsistent DXE receipt or Linux memory accounting')
    d.update(efi_total=total, efi_minus_memtotal=total-d['memtotal'], residual=system-total-runtime-d['acpi'])
    return {key if key in COUNTS else key + '_kib': value for key, value in d.items()}


def cross_check(lines, uart):
    result = accounting(lines)
    trace = rv.check_trace(uart, 'slot')
    _, checkpoints = rv.decode(uart)
    verify_receipt(result, trace, checkpoints[5])
    return result, trace


def verify_receipt(result, trace, final_rows):
    """Compare the on-screen receipt to a separately observed DXE map."""
    first, last = (trace['maps'][k] for k in ('pre_sweep', 'pre_start'))
    coverage = trace['coverage']
    expected = dict(resources=coverage['resource_hobs'], allocations=coverage['allocation_hobs'],
                    gcd=coverage['gcd_ranges'], queries=coverage['pages'] * 2,
                    before_kib=first['conventional_kib'], final_kib=last['conventional_kib'],
                    runtime_code_kib=last['runtime_code_kib'], runtime_data_kib=last['runtime_data_kib'],
                    runtime_records=len(rv.select(final_rows, 'E', ids=[5, 6])),
                    acpi_kib=last['acpi_kib'] + result['map_kib'],
                    efi_total_kib=last['general_kib'] - result['map_kib'])
    for key, value in expected.items():
        if result[key] != value:
            raise ValueError(f'DXE and AUDIT disagree on {key}: {value} vs {result[key]}')


def replay(media):
    baseline, inputs = virt.reference('slot')
    expected = dict(inputs, **{'INITRD.GZ': ARCHIVE})
    version = subprocess.check_output([virt.QEMU, '--version'], text=True).splitlines()[0]
    lines, uart, hashes = virt.boot_guest(media, 'audit', expected, lambda g, buf: virt.wait_report(g, buf, 'audit'))
    result, trace = cross_check(lines, uart)
    slot = slot_accounting(baseline)
    delta = {k: result[k] - slot[k] for k in sorted(set(slot) & set(result))}
    return dict(scope='QEMU virt only, synthetic LK and virtual FAT. No AUDIT observation on the phone.',
                qemu=version, machine=virt.MACHINE, ram_mib=6144, virtual_cpus=8, linux_maxcpus=1,
                sha256=hashes, trace=trace, screen=lines, linux=result, shutdown='guest-reset',
                virtual_audit_minus_physical_slot=delta)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--screen', action='store_true', help='Read 12 transcribed rows from stdin')
    source.add_argument('--qemu', type=Path, metavar='MEDIA', help='Replay the dedicated AUDIT files under QEMU')
    args = parser.parse_args()
    print(json.dumps(accounting(sys.stdin.read().splitlines()) if args.screen else replay(args.qemu), indent=2))
