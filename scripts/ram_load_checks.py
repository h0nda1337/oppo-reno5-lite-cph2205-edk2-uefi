# SPDX-License-Identifier: BSD-2-Clause
"""Cross-check guest counters, independent TCG page coverage and the last pre-start EFI map."""
import re

import inspect_lk_memory as lk
import inspect_ram_budget as b
from ram_virt_checks import Geometry, select, require
from ram_virt_fixture import low_ranges
from ram_virt_guards import Guard
from ram_watch_checks import FIRST, PAGE, TOTAL

KIB = 3584 * 1024
FOUR = 4096 * 1024
PAGES = KIB // 4
WORDS = KIB * 128
FIELDS = ('total', 'free', 'available', 'anonymous', 'tables', 'swap', 'cma', 'free_cma', 'per_cpu', 'buddy')
EFI = {1: 'loader_code', 2: 'loader_data', 3: 'boot_code', 4: 'boot_data', 7: 'conventional'}
PINS = ('slot', 'rank', 'gap', 'edge_low', 'edge_high')


def counters(line, name, total, *, expected_cma=65536):
    require(re.fullmatch(name + r'(?: (?:0|[1-9][0-9]{0,6})){10}', line), 'Malformed Linux counters')
    values = dict(zip(FIELDS, map(int, line.split()[1:]), strict=True))
    require(all(value <= total and value % 4 == 0 for value in values.values()),
            'Oversize or unaligned page counts')
    require(values['total'] == total and not values['swap'] and values['cma'] == expected_cma and
            values['free_cma'] <= values['cma'], 'Changed MemTotal, swap, or unexpected CMA')
    require(abs(values['free'] - values['buddy']) <= 16384 and
            values['per_cpu'] + values['buddy'] + values['anonymous'] + values['tables'] <= total,
            'Free lists do not fit the guest')
    return values


def parse_guest(rows, total, *, kib=KIB):
    require(kib in (KIB, FOUR), 'Unknown test size')
    require(len(rows) == 21 and rows[0] == f'LOAD {kib}' and rows[2] == 'MINCORE 0 0' and
            rows[-1] == 'END 0', 'Missing guest control, empty mapping or unmap')
    before = counters(rows[1], 'BEFORE', total)
    require(before['free'] >= kib + (64 if kib == FOUR else 256) * 1024, 'Insufficient guest headroom')
    snapshots = {'before': before}
    for p, name in enumerate(('FILLED', 'VERIFIED'), 1):
        start = 3 * p
        require(rows[start:start+2] == [f'PASS {p} {kib * 128}', f'MINCORE {p} {kib // 4}'],
                'Incomplete write, verification or residency')
        state = counters(rows[start+2], name, total)
        require(abs(state['anonymous'] - before['anonymous'] - kib) <= 1024 and
                state['free'] < total - kib, 'Missing anonymous allocation')
        snapshots[name.lower()] = state
    snapshots['released'] = counters(rows[9], 'RELEASED', total)
    for i in range(1, 11):
        state = counters(rows[9+i], f'AFTER{i}', total)
        require(abs(state['anonymous'] - before['anonymous']) <= 1024,
                'Large anonymous allocation still accounted after release')
        snapshots[f'after_{i}s'] = state
    # The per-CPU lists are separate from the free areas. Procfs samples are
    # successive reads, not an atomic snapshot. Allow 1 MiB of incidental drift.
    def combined(s):
        return s['buddy'] + s['per_cpu']
    final = snapshots['after_10s']
    residual = combined(before) - combined(final)
    require(abs(residual) <= 1024, 'Free pages did not return after ten seconds')
    return dict(allocated_kib=kib, resident_pages_each_pass=kib // 4, completed_patterns=2,
                initial_free_lists_kib=combined(before), final_free_lists_kib=combined(final),
                before_minus_after_kib=residual, counters_kib=snapshots)


def used_ranges(rows, *, kib=KIB):
    require(kib in (KIB, FOUR), 'Unknown test size')
    require(3 <= len(rows) <= 65536 and rows[0] == 'load 4 0 0' and rows[-1] == 'end',
            'Incomplete passes, alias, unexpected remapping or wrong word value')
    used, cursor = [], 0
    for row in rows[1:-1]:
        require(re.fullmatch(r'[0-9a-f]{1,6} [0-9a-f]{1,6} (0|15)', row), 'Bad coverage flag or range')
        x, y, mask = row.split()
        start, stop = int(x, 16), int(y, 16)
        require(cursor == start < stop <= TOTAL, 'Missing, duplicate or out-of-range page')
        cursor = stop
        if mask == '15':
            used.append((FIRST + start * PAGE, FIRST + stop * PAGE))
    require(cursor == TOTAL and b.KIB(used) == kib, 'Wrong DRAM or resident size')
    return used


def parse_load(rows, final, *, kib=KIB):
    used = used_ranges(rows, kib=kib)
    shape = Geometry('slot', low_windows=Guard.LIMIT if kib == FOUR else None)
    require(not lk.subtract(used, shape.system), 'Page outside the synthetic system memory')
    require(not lk.subtract(used, select(final, 'E', ids=EFI)), 'Unexpected EFI memory type')
    by_type = {name: b.KIB(lk.intersect(used, select(final, 'E', ids=[kind]))) for kind, name in EFI.items()}
    require(sum(by_type.values()) == kib, 'EFI footprint mismatch')
    above = b.KIB(lk.intersect(used, [(1 << 32, b.DRAM[1])]))
    require(0 < above < kib, 'Expected both address bands')
    intervals = {name: b.KIB(lk.intersect(used, [pin])) for name, pin in zip(PINS, Geometry('slot').pins, strict=True)}
    if kib == FOUR:
        intervals['fragments'] = b.KIB(lk.intersect(used, low_ranges(Guard.LIMIT)))
    tails = b.KIB(lk.intersect(used, b.TAILS))
    return dict(distinct_dram_pages=kib // 4, stores=kib * 256, loads=kib * 256,
                below_4g_kib=kib - above, above_4g_kib=above, pre_start_efi_kib=by_type,
                previously_held_kib=intervals, tail_kib=tails)
