#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Replay the two remaining rank edges from one archived CPH2205 recovery boot."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import struct

import inspect_lk_memory as lk
from inspect_ram_budget import BOUNDARIES, DRAM, EXTRA, INITIAL, spans
import inspect_second_rank as rank
import inspect_sparse_trace as trace


PAGE = 4096
LAST = (DRAM[1] - PAGE, DRAM[1])
DRAMC = '/reserved-memory/mblock-2-dramc-rk1'
VIRTUAL = 'memblock_virt_alloc_internal'
RANGE = 'memblock_alloc_range_nid'
EARLY = '__alloc_memory_core_early'
REQUEST = re.compile(r'memblock_virt_alloc_try_nid(?:_nopanic|_raw)?: (\d+) bytes '
                     rf'align=({trace.NUMBER}) nid=(?:0|-1) from={trace.NUMBER} max_addr=({trace.NUMBER}) (\w+)')
LOW_BYTES = {'swiotlb_init': 4096, 'swiotlb_init_with_tbl': 32768, EARLY: 1344}
HIGH_BYTES = {
    RANGE: 220 * PAGE, 'early_init_dt_alloc_memory_arch': 881160, 'memory_present': 8192,
    'sparse_index_alloc': 4096, 'sparse_init_nid': 768, '__earlyonly_bootmem_alloc': 4096,
    'setup_command_line': 3624, 'pcpu_alloc_alloc_info': 4096, 'pcpu_embed_first_chunk': 4096,
    'pcpu_dfl_fc_alloc': 2097152, 'pcpu_setup_first_chunk': 400, 'pcpu_alloc_first_chunk': 3276,
    'setup_log_buf': 4194304, 'alloc_large_system_hash': 8388608, 'swiotlb_init_with_tbl': 8192,
}


def virtual_request(text, span, low):
    match = REQUEST.fullmatch(text)
    if not match:
        raise ValueError('Missing adjacent virtual memory request')
    start, end = span
    length, alignment, limit = int(match[1]), int(match[2], 16), int(match[3], 16)
    if (length != end - start or alignment & (alignment - 1) or (alignment and start % alignment) or
            limit != (0xffffffff if low else 0) or (limit and end - 1 > limit)):
        raise ValueError('Request does not match the following reservation')
    return match[4]


def outwards(intervals):
    return lk.merge_ranges([(a & -PAGE, (b + PAGE - 1) & -PAGE) for a, b in intervals])


def replay(cut, records, ops, resources):
    """Free exact byte ranges, then round the final live union outwards once."""
    low = cut == BOUNDARIES[0]
    live = []
    totals, freed = Counter(), Counter()
    counts = Counter()
    reused = []
    successors = Counter()
    released = []
    for seq, (action, (a, b), api) in ops.items():
        if b <= cut[0] or a >= cut[1]:
            continue
        if a < cut[0] or b > cut[1]:
            raise ValueError('Crossing allocation at rank edge')
        delta = [(a, b)]
        if action == 'reserve':
            if lk.intersect(live, delta):
                raise ValueError('Double allocation')
            if api == VIRTUAL:
                user = virtual_request(records.get(seq - 1, ''), (a, b), low)
                if user not in (LOW_BYTES if low else HIGH_BYTES) or user in (EARLY, RANGE):
                    raise ValueError('Unexpected adjacent user')
                counts['paired_requests'] += 1
            elif api == RANGE and not low and b - a == PAGE and a % PAGE == 0:
                if b != cut[1] - counts['range_pages'] * PAGE:
                    raise ValueError('Changed descending allocator sequence')
                counts['range_pages'] += 1
                user = api
            elif api == EARLY and low and (a, b) == (0xfffffa80, 0xffffffc0):
                counts['early_allocations'] += 1
                user = api
            else:
                raise ValueError('Unrecognized allocator')
            totals[user] += b - a
            overlaps = lk.intersect(released, delta)
            if overlaps:
                successors[user] += sum(y - x for x, y in overlaps)
                reused += overlaps
            live += delta
        elif (action == 'free' and not low and api in ('paging_init', '__memblock_free_early') and
              b - a == PAGE and not a % PAGE and not lk.subtract(delta, live)):
            freed[api] += b - a
            live = lk.subtract(live, delta)
            released += delta
        else:
            raise ValueError('Unexpected removal or release')
    if totals != (LOW_BYTES if low else HIGH_BYTES):
        raise ValueError('Unexpected request profile')
    if freed != ({} if low else {'paging_init': PAGE, '__memblock_free_early': 2 * PAGE}):
        raise ValueError('Unexpected release profile')
    if counts != (dict(paired_requests=2, early_allocations=1) if low else dict(paired_requests=28, range_pages=220)):
        raise ValueError('Changed allocator counts')
    if successors != ({} if low else {'sparse_index_alloc': PAGE, 'swiotlb_init_with_tbl': 2 * PAGE}):
        raise ValueError('Unexpected reuse of a released page')
    nested = []
    parents = []
    for child, name, interval in resources:
        if not lk.intersect([cut], [interval]):
            continue
        if child and name == 'reserved' and not lk.subtract([interval], [cut]):
            nested.append(interval)
        elif not child and name == 'System RAM' and not lk.subtract([cut], [interval]):
            parents.append(interval)
        else:
            raise ValueError('Unknown boundary resource')
    covered = outwards(live)
    if len(parents) != 1 or covered != [cut] or lk.merge_ranges(lk.disjoint(nested)) != covered:
        raise ValueError('Rounded live byte union differs from the resource tree')
    length = cut[1] - cut[0]
    remaining = sum(b - a for a, b in live)
    if remaining != sum(totals.values()) - sum(freed.values()):
        raise ValueError('Nonzero byte residual')
    return dict(start=hex(cut[0]), end_exclusive=hex(cut[1]), requests=dict(counts),
                allocated_bytes=dict(totals), freed_bytes=dict(freed),
                reused_by_bytes=dict(successors),
                allocated_again_bytes=sum(b - a for a, b in lk.disjoint(reused)),
                live_bytes=remaining, padding_bytes=length - remaining, pages=length // PAGE,
                reserved_resource_count=len(nested))


def cross_check(nodes, free, owners, data, placements):
    expected = {'compatible': b'mediatek,dramc-rk1\0', 'reg': struct.pack('>QQ', LAST[0], PAGE), 'no-map': b''}
    ops = trace.operations(data)
    if (nodes.get(DRAMC) != expected or owners.count(LAST) != 1 or lk.intersect(free, [LAST]) or
            [v for v in ops.values() if lk.intersect([LAST], [v[1]])] != [('remove', LAST, trace.FIXED)]):
        raise ValueError('Missing or changed last-page owner')
    if (lk.subtract(BOUNDARIES, free) or lk.intersect(BOUNDARIES, owners + EXTRA + INITIAL + placements) or
            trace.kib(BOUNDARIES) != 16148):
        raise ValueError('Conflict with an earlier owner, test profile or placement')
    return ops


def audit(capture):
    inputs = rank.verified_inputs(capture)
    raw = inputs['runtime.dtb']
    iomem = inputs['iomem.txt'].decode('ascii')
    log = inputs['ram-trace.txt'].decode('ascii')
    report = trace.phone_report(raw, iomem, log, inputs['meminfo.txt'].decode('ascii'))
    nodes = lk.parse_fdt(raw)
    _, free, owners = lk.lk_layout(nodes['/memory'])
    data = trace.records(log)
    ops = cross_check(nodes, free, owners, data, spans(report['placement_observations'].values()))
    resources = list(lk.iomem_entries(iomem))
    low, high = [replay(cut, data, ops, resources) for cut in BOUNDARIES]
    if report['high']['above_ssmr_reserved_kib'] != high['pages'] * 4:
        raise ValueError('Mismatch with the independent high reservation replay')
    return dict(scope='One original recovery kernel boot. No additional EFI pages tested or released.',
                below_4g=low, above_ssmr=high, lk_free_kernel_reserved_kib=trace.kib(BOUNDARIES),
                dramc_no_map_kib=4, added_kib=0)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    args = parser.parse_args()
    print(json.dumps(audit(args.capture), indent=2))
