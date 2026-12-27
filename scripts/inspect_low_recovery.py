#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare the proposed virtual fragments with the earlier F.72 recovery, offline."""
import argparse
from collections import Counter
from itertools import permutations
import json
from pathlib import Path

import inspect_lk_memory as lk
import inspect_low_owners as owners
import inspect_recovery_pages as rec
from inspect_ram_budget import KIB, spans
from ram_virt_checks import DRAM, require, same
from run_ram_low_guards import CELLS, PIECES, GAPS
from run_ram_low_windows import BLOCK, EVIDENCE, layout_inputs, load

RECORD = EVIDENCE / 'low-recovery-2026-12-26.json'


def check_operations(ops, expected):
    require(Counter(op for op, _, _ in ops.values()) == expected and len(ops) == 287,
            'Incomplete boot trace')
    for _, span, _ in ops.values():
        require(not lk.intersect([span], [BLOCK]), 'A recorded memblock operation touches the LK block')
    return dict(operations=len(ops), intersecting=0)


def compare_orders(fixed, requests, claims):
    """Check each order independently, including changes that cancel out in a histogram."""
    known = tuple(sorted((name, spans([row])[0]) for name, row in claims.items()))
    require(len(requests) == len(claims) == 6 and {r.name for r in requests} == set(claims),
            'Need the six dynamic requests')
    distances = {}
    for name, (a, b) in known:
        require(a >= BLOCK[1] and a < b and a % 4096 == 0, 'Unexpected recovery placement')
        distances[owners.LABELS[name]] = (a - CELLS[-1][1]) // 1024
    # A model of top-down allocation, independent of EFI. Compare intact DRAM
    # minus the fixed reservations with the same model masking part/all of BLOCK.
    spaces = [lk.subtract(DRAM, fixed + mask) for mask in
              ([], lk.subtract([BLOCK], CELLS), lk.subtract([BLOCK], PIECES), [BLOCK])]
    layouts = Counter()
    for order in permutations(requests):
        base, *others = [lk.descending_layout(space, order) for space in spaces]
        require(base and all(p == base for p in others), 'Placement depends on block availability')
        require(not lk.intersect([area for _, area in base], [BLOCK]), 'Placement inside block')
        layouts[base] += 1
    require(len(layouts) == 2 and layouts[known] == 360 and sum(layouts.values()) == 720,
            'Unexpected top-down placement count')
    alternate, = [p for p in layouts if p != known]
    changed = sorted(owners.LABELS[k] for k, span in alternate if (k, span) not in known)
    require(changed == ['CONN', 'WiFi'], 'Unexpected alternate placement')
    return dict(orders=sum(layouts.values()), distinct=len(layouts), matching_recovery=layouts[known],
                changed_in_alternate=changed, masks_checked=len(spaces), changed_orders=0,
                gap_from_last_cell_kib=distances)


def projection(classes):
    groups = dict(block=[BLOCK], fragments=PIECES, holes=GAPS)
    result = {}
    for key, regions in groups.items():
        same(lk.intersect(regions, classes['managed']), regions, 'recovery ' + key)
        require(not lk.intersect(regions, classes['removed'] + classes['held']), 'Overlapping ownership')
        result[key] = KIB(regions)
    require(result == dict(block=509568, fragments=184248, holes=72), 'Unexpected block geometry')
    return result


def report(capture=None):
    sample = rec.validate(load(rec.PUBLIC))['observations']
    classes, _ = rec.inventory(sample)
    if capture is not None:
        require(rec.observe(capture) == sample, 'Unexpected recovery capture')
        trace = rec.trace.records((capture / 'ram-trace.txt').read_text(encoding='ascii'))
        counts = check_operations(rec.trace.operations(trace), sample['operations'])
        tree = lk.parse_fdt((capture / 'runtime.dtb').read_bytes())
    else:
        # Only the aggregates survive publication. Rechecking the intersection
        # of each operation specifically requires the archived trace.
        counts = load(RECORD)['archived_trace']
        require(counts == dict(operations=sum(sample['operations'].values()), intersecting=0),
                'Invalid published observation')
        tree = None
    fixed, requests = layout_inputs(tree)
    return dict(scope='Historical F.72 recovery and top-down model only. No new boot or RAM admission.',
                limits='Managed pages and memblock operations are not a DMA or previous-owner trace.',
                recovery_managed_kib=projection(classes), archived_trace=counts,
                model=compare_orders(fixed, requests, load(rec.zones.RECOVERY)['placement_observations']),
                added_kib=0)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    src = parser.add_mutually_exclusive_group(required=True)
    src.add_argument('--capture', type=Path, help='Private verified F.72 recovery trace')
    src.add_argument('--verify', action='store_true', help='Recompute public geometry and model only')
    args = parser.parse_args()
    result = report(args.capture)
    if args.verify:
        require(result == load(RECORD), 'Published comparison mismatch')
    print(json.dumps(result, indent=2))
