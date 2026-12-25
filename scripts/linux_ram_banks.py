#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Read the BANK panel. Internal consistency alone cannot identify hardware."""
import json
import re
import sys

from ram_virt_checks import require

ARCHIVE = 'ad726822978b8bccce1ef6667d07e7005dcc6fed03aea6ccad4ca873231d09de'
SIZE = 349395
TYPES = ('0', '1', '2', '3', '4', '5', '6', '7', '9')
EFI = 4220824
LOW, HIGH = 1486824, 2734000
SAMPLE = 3584 * 1024
SWEEP = dict(tail=317440, rank=262144, slot=36864, gap=98304, edges=16140)
ROWS = (
    'LINUX BANK KIB N {count} PASS 2',
    'M {total} L {low} H {high}',
    'TYPES {types}',
    'LD {loader_code} {loader_data} BS {boot_code} {boot_data}',
    'PCP {pcp0} {pcp1} {pcp2}',
    'U {used} L {used_low} H {used_high}',
    'TAIL {tail} {used_tail}',
    'RANK {rank} {used_rank}',
    'SLOT {slot} {used_slot} F {conventional}',
    'GAP {gap} {used_gap} E {edges} {used_edges}',
    'FREE {free0} {free1} {free2}',
    'RESET IN 60 SECONDS',
)


def read_panel(lines):
    values = {}
    for template, line in zip(ROWS, lines, strict=True):
        fields = re.findall(r'\{(\w+)\}', template)
        match = re.fullmatch(template.format(**{
            field: '([0-9A-F]{18})' if field == 'types' else '(0|[1-9][0-9]{0,6})'
            for field in fields}), line, re.ASCII)
        require(match and len(line) <= 30, f'Unexpected BANK row {line!r}')
        for field, val in zip(fields, match.groups(), strict=True):
            values[field] = val if field == 'types' else int(val)
    return values


def placements(low, high, groups):
    """The edge row joins 40 KiB below 4 GiB and 16,100 KiB above it."""
    lower = sum(groups[n] for n in ('tail', 'rank', 'slot'))
    upper = groups['gap']
    return lower <= low and upper <= high and groups['edges'] <= min(40, low-lower) + min(16100, high-upper)


def accounting(lines):
    d = read_panel(lines)
    kinds = dict(zip(TYPES, bytes.fromhex(d.pop('types')), strict=True))
    count = d.pop('count')
    require(all(n % 4 == 0 for n in d.values()), 'All KiB values must describe whole pages')
    general = {str(i): d[k] for i, k in zip((1, 2, 3, 4, 7),
               ('loader_code', 'loader_data', 'boot_code', 'boot_data', 'conventional'), strict=True)}
    # Only general-purpose sizes are printed. Fixed, runtime and ACPI totals
    # are enforced by PID 1 on this exact diagnostic, not read from this row.
    capacity = general | {'0': 547020, '5': 1152, '6': 960, '9': 12}
    require(sum(general.values()) == EFI and 85 <= count == sum(kinds.values()) <= 169 and
            kinds['5'] + kinds['6'] == 9 and all(0 < n * 4 <= capacity[k] for k, n in kinds.items()),
            'Invalid EFI type counts or total')
    total = d['total']
    low, high = d['low'], d['high']
    a, b = d['used_low'], d['used_high']
    require(low + high == total >= SAMPLE + 256*1024 and 0 < a <= low <= LOW and 0 < b <= high <= HIGH
            and a + b == d['used'] == SAMPLE, 'Invalid managed or assigned memory')
    managed = {k: d[k] for k in SWEEP}
    assigned = {k: d['used_'+k] for k in SWEEP}
    idle = {k: managed[k] - assigned[k] for k in SWEEP}
    outside = {k: SWEEP[k] - managed[k] for k in SWEEP}
    require(all(assigned[k] <= managed[k] <= SWEEP[k] for k in SWEEP) and
            0 < sum(assigned.values()) <= sum(managed.values()) <= 730892 and
            placements(a, b, assigned) and placements(low-a, high-b, idle) and
            placements(LOW-low, HIGH-high, outside), 'Inconsistent sweep ranges')
    # Eight KiB of the high edge contain the accepted ACPI reclaim descriptor map.
    # Match the sum to the firmware geometry, never count these pages twice.
    free = [d[f'free{i}'] for i in range(3)]
    pcp = [d[f'pcp{i}'] for i in range(3)]
    combined = [x+y for x, y in zip(free, pcp, strict=True)]
    require(free[0] >= SAMPLE + 256*1024 and free[1] >= 128*1024 and min(free) > 0 and
            max(combined) <= total + 1024 and combined[1] + SAMPLE <= total + 1024 and
            -2048 <= combined[0] - combined[1] - SAMPLE <= 16384 + 2048 and
            abs(combined[0] - combined[2]) <= 3072, 'Check the free list readings')
    return dict(descriptors=count, by_type=kinds, general_by_type_kib=general,
                memtotal_kib=total, managed_kib=dict(below_4g=low, above_4g=high, sweep=sum(managed.values()),
                                                   **managed),
                load_kib=dict(total=SAMPLE, below_4g=a, above_4g=b, sweep=sum(assigned.values()), **assigned),
                free_kib=free, per_cpu_kib=pcp, combined_kib=combined,
                before_minus_after_kib=combined[0]-combined[2])


if __name__ == '__main__':
    print(json.dumps(accounting(sys.stdin.read().splitlines()), indent=2))
