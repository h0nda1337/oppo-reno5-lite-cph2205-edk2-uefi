# SPDX-License-Identifier: BSD-2-Clause
"""Validate UART records from synthetic EDGE and SLOT replays in QEMU."""
from collections import Counter
import re

import inspect_lk_memory as lk
import inspect_ram_budget as b
import linux_map_types as types
from ram_virt_guards import Guard
from linux_ram_accounting import edge_accounting, slot_accounting

DRAM = [b.DRAM]
SSMR = [b.rank.HIGH]
FRAMEBUFFER = [(0x76520000, 0x78800000)]
LOGS = [(0x7fa00000, 0x7fa41000), (0x7fbc0000, 0x7fc00000)]
FDT = (0x57300000, 0x5733b000)
RAMDISK = (0x51c00000, 0x51c01000)
RESERVED = lk.disjoint(types.FIXED + SSMR)
DISK = (0x110000000, 0x114000000)
RUN = 1 << 63


MARKS = ('pre_sweep', 'post_sweep', 'post_acpi', 'pre_load', 'pre_start')


class Geometry:
    def __init__(self, mode, *, low_windows=None):
        if mode not in ('slot', 'edge'):
            raise ValueError('Unknown replay mode')
        self.mode = mode
        self.slot = [b.SLOT] if mode == 'slot' else []
        self.system = lk.disjoint(types.SLOT + [FDT, RAMDISK])
        if low_windows is not None:
            from ram_virt_fixture import low_ranges
            require(mode == 'slot', 'Only SLOT can model low windows')
            self.system = lk.disjoint(self.system + low_ranges(low_windows))
        if not self.slot:
            self.system = lk.subtract(self.system, [b.SLOT])
        self.covered = lk.disjoint(self.system + RESERVED)
        self.holes = lk.subtract(DRAM, self.covered)
        self.absent = lk.subtract(DRAM, self.system + LOGS + FRAMEBUFFER)
        self.pins = [*self.slot, (0xc0000000, 0xd0000000), (0x1a0000000, 0x1a6000000), *b.BOUNDARIES]
        self.low_sweep = 579624 + b.KIB(self.slot)
        self.high_sweep = 114412
        if low_windows in (Guard.NEW, Guard.ALL, Guard.LIMIT):
            added = low_ranges(low_windows)
            self.pins.extend(added)
            self.low_sweep += b.KIB(added)
            if low_windows in (Guard.ALL, Guard.LIMIT):
                # These were already counted in low_sweep before being pinned.
                self.pins.extend(b.TAILS)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def same(actual, wanted, name):
    parts = lk.disjoint(actual)
    require(lk.complete_pages(parts) == parts and lk.merge_ranges(parts) == lk.merge_ranges(wanted),
            f'Unexpected {name} coverage')
    return b.KIB(parts)


def decode(lines):
    stages = {}
    active = None
    events = []
    for line in lines:
        if not line:
            continue
        if active is None:
            start = re.fullmatch(r'BEGIN ([1-5]) Success', line)
            if start:
                active = int(start[1])
                require(active == len(stages) + 1, 'Wrong DXE checkpoint order')
                stages[active] = []
                events.append(active)
            else:
                events.append(line)
        elif line == 'END':
            active = None
        else:
            m = re.fullmatch(r'([EHGAM]) ([0-9]{1,3}) ([0-9A-F]{1,16}) ([0-9A-F]{1,16}) ([0-9A-F]{1,16})', line)
            require(m and (active == 2 or m[1] == 'E'), 'Unexpected or malformed UART record')
            start, length, attributes = (int(x, 16) for x in m.groups()[2:])
            if m[1] == 'E':
                length *= 4096
            end = start + length
            require(b.DRAM[0] <= start < end <= b.DRAM[1] and (start | length) % 4096 == 0,
                    'Outside DRAM or non-page-aligned')
            stages[active].append((m[1], int(m[2]), (start, end), attributes))
    require(active is None, 'Truncated checkpoint')
    return events, stages


def select(rows, kind, *, ids=None, mask=0, flags=None):
    return [span for k, n, span, a in rows if k == kind and (ids is None or n in ids) and
            a & mask == mask and (flags is None or a == flags)]


def verify_spaces(rows, shape):
    r = {}
    same(select(rows, 'H'), shape.covered, 'HOB')
    same(select(rows, 'H', ids=[0], flags=0x2407), shape.system, 'HOB system')
    same(select(rows, 'H', ids=[5], flags=0x2407), types.FIXED, 'HOB static')
    same(select(rows, 'H', ids=[5], flags=0), SSMR, 'HOB SSMR')
    all_allocations = select(rows, 'A')
    dupes = [part for part, count in Counter(all_allocations).items() if count == 2]
    require(len(dupes) == 1 and len(set(all_allocations)) == len(all_allocations) - 1 and
            select(rows, 'A', ids=[3], flags=0).count(dupes[0]) == 1 and
            select(rows, 'A', flags=1) == select(rows, 'A', ids=[3], flags=1) == dupes and
            not lk.subtract(dupes, [b.INITIAL[1]]), 'Unexpected allocation duplication')
    allocations = lk.disjoint(set(all_allocations))
    r['module_alias_kib'] = b.KIB(dupes)
    require(not lk.subtract(allocations, shape.system) and
            all(n in (2, 3, 4) and a in (0, 1) for k, n, span, a in rows if k == 'A'),
            'HOB allocation outside system memory or wrong type')
    r['pinned_kib'] = same(select(rows, 'A', ids=[2]), shape.pins, 'named pins')
    boot = select(rows, 'A', ids=[4])
    require(FDT in boot and RAMDISK in boot and b.INITIAL[0] in select(rows, 'A', ids=[3]),
            'Missing FDT, ramdisk or FD allocation')
    same(select(rows, 'G'), DRAM, 'GCD')
    r['excluded_kib'] = same(select(rows, 'G', ids=[0], flags=0), shape.holes, 'GCD holes')
    r['system_kib'] = same(select(rows, 'G', ids=[2], mask=8), shape.system, 'GCD system WB')
    same(select(rows, 'G', ids=[1]), RESERVED, 'GCD reserved')
    same(select(rows, 'G', ids=[1], flags=RUN), SSMR, 'GCD SSMR')
    same(select(rows, 'G', ids=[1], mask=8), types.FIXED, 'GCD fixed WB capability')
    same(select(rows, 'M', flags=0), DRAM, 'read translations')
    r['wb_translation_kib'] = same(select(rows, 'M', ids=[255]), shape.system + LOGS, 'translated WB')
    r['framebuffer_kib'] = same(select(rows, 'M', ids=[68]), FRAMEBUFFER, 'non-cacheable framebuffer')
    r['translation_fault_kib'] = same(select(rows, 'M', ids=[256]), shape.absent, 'unmapped')
    r.update(fixed_kib=b.KIB(types.FIXED), ssmr_kib=b.KIB(SSMR), fixed_logs_kib=b.KIB(LOGS),
             pages=b.KIB(DRAM)//4, resource_hobs=len(select(rows, 'H')), allocation_hobs=len(all_allocations),
             gcd_ranges=len(select(rows, 'G')), translation_runs=len(select(rows, 'M')))
    return r


def check_efi(rows, stage, shape, first, *, virtual_disk=True):
    """Use half-open physical intervals, independently of descriptor splits."""
    same(select(rows, 'E'), shape.covered, 'EFI')
    same(select(rows, 'E', ids=[0], flags=0), SSMR, 'EFI SSMR')
    same(select(rows, 'E', ids=[0], flags=9), types.FIXED, 'EFI fixed')
    same(select(rows, 'E', ids=[1, 2, 3, 4, 5, 6, 7, 9]), shape.system, 'EFI system')
    require(all(attr == (RUN | 9 if n in (5, 6) else 9)
                for k, n, _, attr in rows if k == 'E' and n), 'Wrong EFI attributes')
    data = select(rows, 'E', ids=[2])
    wanted = (shape.pins if stage < 5 else []) + ([DISK] if virtual_disk and stage >= 4 else [])
    same(data, wanted, 'pinned loader data and virtual disk')
    require((stage == 5) == bool(select(rows, 'E', ids=[1])), 'Linux image timing')
    for n, name in ((3, 'FD'), (4, 'FDT and ramdisk')):
        need = [b.INITIAL[0]] if n == 3 else [FDT, RAMDISK]
        require(not lk.subtract(need, select(rows, 'E', ids=[n])), 'Missing ' + name)
    if stage == 2:
        for n in (2, 3, 4):
            require(not lk.subtract(select(rows, 'A', ids=[n]), select(rows, 'E', ids=[n])),
                    'Allocation HOB disagrees with EFI type')
    for n in (5, 6):
        runtime = select(rows, 'E', ids=[n])
        same(runtime, select(first, 'E', ids=[n]), 'runtime')
        require(runtime and not lk.subtract(runtime, [b.HIGH]) and
                not any((x | y) % 65536 for x, y in runtime), 'Runtime absent, low or misaligned')
    acpi = select(rows, 'E', ids=[9])
    require(b.KIB(acpi) == (4 if stage >= 3 else 0) and not lk.subtract(acpi, [b.HIGH]),
            'Unexpected ACPI placement')
    general = select(rows, 'E', ids=[1, 2, 3, 4, 7])
    free = select(rows, 'E', ids=[7])
    require(not lk.subtract(shape.pins, free if stage == 5 else data), 'Named release failed')
    return dict(descriptors=len(select(rows, 'E')), conventional_kib=b.KIB(free),
                general_kib=b.KIB(general), loader_data_kib=b.KIB(data),
                runtime_code_kib=b.KIB(select(rows, 'E', ids=[5])),
                runtime_data_kib=b.KIB(select(rows, 'E', ids=[6])), acpi_kib=b.KIB(acpi))


def check_trace(lines, mode, *, low_windows=None):
    shape = Geometry(mode, low_windows=low_windows)
    events, stages = decode(lines)
    low, high = shape.low_sweep, shape.high_sweep
    require(events == ['QEMU VIRT BDS', 1, f'SWEEP PASS {low+high} {low} {high} 0', 2, 'ACPI Success',
                       3, 'VIRTUAL FAT READY', 4, 5], 'Boot sequence or pattern sweep failed')
    coverage = verify_spaces(stages[2], shape)
    checkpoints = {MARKS[i-1]: check_efi(rows, i, shape, stages[1]) for i, rows in stages.items()}
    for stage in (4, 5):
        same(select(stages[stage], 'E', ids=[9]), select(stages[3], 'E', ids=[9]), 'ACPI lifetime')
    return dict(coverage=coverage, sweep_low_kib=low, sweep_high_kib=high, maps=checkpoints)


def compare_linux(trace, screen, profile, reference):
    """Only compare measured rows. The types screen did not run on the phone."""
    final = trace['maps']['pre_start']
    coverage = trace['coverage']
    require(profile in ('slot', 'edge', 'types'), 'Unknown guest')
    parse = edge_accounting if profile == 'edge' else slot_accounting
    baseline = parse(reference)
    typed = profile == 'types'
    result = types.check_slot_geometry(screen) if typed else parse(screen)
    if not typed:
        require(screen == reference, 'Guest screen differs from the board transcription')
    else:
        require(all(result[k] == baseline[k] for k in result.keys() & baseline.keys()),
                'Common Linux counters disagree with the SLOT reference')
        require(result['runtime_code_kib'] == final['runtime_code_kib'] and
                result['runtime_data_kib'] == final['runtime_data_kib'] and
                result['acpi_kib'] == final['acpi_kib'] + result['edge_acpi_kib'] and
                not any(result[k + '_kib'] for k in ('reserved', 'other', 'nvs', 'missing', 'loss_low')) and
                result['dtb_boot_kib'] == b.KIB([FDT]) and result['ramdisk_boot_kib'] == b.KIB([RAMDISK]),
                'Unexplained handoff cost')
    require(result['efi_total_kib'] == final['general_kib'] - result['edge_acpi_kib'] and
            result['present_kib'] == coverage['system_kib'] + coverage['fixed_kib'] and
            result['ssmr_reserved_kib'] == coverage['ssmr_kib'] and not result['residual_kib'],
            'EFI to Linux reconciliation failed')
    return result
