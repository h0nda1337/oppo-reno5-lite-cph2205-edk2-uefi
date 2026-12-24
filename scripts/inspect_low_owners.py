#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit possible low-memory placements on CPH2205, without accessing a phone."""
import argparse
import json
from pathlib import Path
import struct

import inspect_lk_memory as lk
import inspect_ram_budget as budget
import inspect_ram_isolation as isolation
import inspect_second_rank as rank
import inspect_sparse_trace as trace
import inspect_sspm_layout as sspm

EVIDENCE = Path(__file__).resolve().parents[1] / 'evidence'
LOW = (0x40000000, 0x80000000)
LABELS = {lk.SSPM_NAME: 'SSPM', 'reserve-memory-adsp_share': 'ADSP',
          'reserve-memory-scp_share': 'SCP', 'consys-reserve-memory': 'CONN',
          'wifi-reserve-memory': 'WiFi', lk.CMA_NAME: 'SSMR'}


def pages(spans):
    ordered = lk.disjoint(spans)
    if (not ordered or ordered != lk.complete_pages(ordered) or
            ordered[0][0] < budget.DRAM[0] or ordered[-1][1] > budget.DRAM[1]):
        raise ValueError('Expected nonempty disjoint pages in installed DRAM')
    return ordered


def by_start(request, protected, candidates):
    """Independently visit every aligned start, including those outside LK free blocks."""
    first, limit = request.window
    step, size = request.alignment, request.size
    if (not budget.DRAM[0] <= first < limit <= budget.DRAM[1] or
            not 65536 <= step <= limit - first or step & (step - 1) or
            not 0 < size <= limit - first or size % 4096):
        raise ValueError('Invalid allocation geometry')
    hits = []
    starts = 0
    for address in range(-(-first // step) * step, limit - size + 1, step):
        end = address + size
        if any(a < end and address < b for a, b in protected):
            continue
        if any(a < end and address < b for a, b in candidates):
            starts += 1
            hits.append((address, end))
    return starts, lk.intersect(candidates, lk.merge_ranges(hits))


def classify(candidates, protected, requests):
    """Group each page by the full set of requests that could reach it."""
    candidates, protected = pages(candidates), pages(protected)
    if lk.intersect(candidates, protected) or lk.subtract(candidates, [LOW]):
        raise ValueError('Low candidates overlap a static exclusion or leave the band')
    if len(requests) != len(LABELS) or {r.name for r in requests} != LABELS.keys():
        raise ValueError('Need six unique known requests')
    available = lk.subtract([budget.DRAM], protected)
    cover, entries = {}, {}
    for request in sorted(requests, key=lambda r: LABELS[r.name]):
        name = LABELS[request.name]
        count, found = by_start(request, protected, candidates)
        possible = lk.possible_allocations(available, [request.window], request.size, request.alignment)
        if not possible or found != lk.intersect(candidates, possible):
            raise ValueError('Start enumeration and allocation envelope disagree')
        cover[name] = found
        entries[name] = dict(size_kib=request.size // 1024, alignment_kib=request.alignment // 1024,
                             window=lk.describe([request.window])[0], starts_touching_low=count,
                             reachable_kib=trace.kib(found))

    # Split at half-open interval endpoints. Independent request unions can
    # overlap, but the grouped spans below must cover each input page once.
    groups = {}
    for base, end in candidates:
        cuts = sorted({base, end} | {addr for spans in cover.values() for span in spans
                                     for addr in span if base < addr < end})
        for a, b in zip(cuts, cuts[1:]):
            mask = tuple(name for name, spans in cover.items() if lk.intersect([(a, b)], spans))
            groups.setdefault(mask, []).append((a, b))
    sizes = budget.partition(groups, candidates)
    for name, spans in cover.items():
        if trace.kib(spans) != sum(n for group, n in sizes.items() if name in group):
            raise ValueError('Owner union mismatch')
    return dict(requests=entries, groups=[dict(requests=list(group), kib=sizes[group], spans=len(spans))
                                         for group, spans in sorted(groups.items())],
                only_sspm=lk.describe(groups.get(('SSPM',), [])), clear_kib=sizes.get((), 0))


def rows(path):
    return path.read_text(encoding='ascii').splitlines()


def audit(capture):
    source = rank.verified_inputs(capture)
    raw = source['runtime.dtb']
    tree = lk.parse_fdt(raw)
    ranks, free, owners = lk.lk_layout(tree['/memory'])
    lk.check_recovery_tags(tree)
    rank.properties(tree, 400)
    lk.final_lk_owners(tree, owners)
    sspm.check_nodes(tree)
    if not lk.sspm_firmware_matches(tree, owners):
        raise ValueError('Missing fixed SSPM reservation')
    report = trace.phone_report(raw, source['iomem.txt'].decode('ascii'), source['ram-trace.txt'].decode('ascii'),
                                source['meminfo.txt'].decode('ascii'))
    inventory = lk.inspect(raw, source['iomem.txt'].decode('ascii'), replay=True)
    candidates = lk.intersect(budget.spans(inventory['candidate_ranges']), [LOW])
    low = pages(lk.subtract(candidates, budget.EXTRA))
    fixed = [lk.interval(*struct.unpack('>QQ', node['reg'])) for path, node in tree.items()
             if path.startswith('/reserved-memory/mblock-') and node.get('no-map') == b'']
    physical = isolation.report(rows(EVIDENCE / 'lk-isolation-cph2205-2026-12-24.txt'))
    edge = budget.check_phone_edge(rows(EVIDENCE / 'linux-edge-cph2205-2026-12-24.txt'))
    summary = json.loads((EVIDENCE / 'ram-budget-edge-2026-12-24.json').read_text(encoding='ascii'))
    placements = budget.spans(report['placement_observations'].values())
    if (low != lk.subtract(lk.intersect(free, [LOW]), budget.EXTRA) or lk.intersect(low, owners) or
            lk.intersect(low, placements + budget.INITIAL + budget.BOUNDARIES + [budget.ALTERNATE]) or
            [trace.kib([span]) for span in low] != physical['low_kib'] or
            trace.kib(low) != summary['historical_candidates_kib']['below_2g'] or
            trace.kib(fixed) != summary['recovery_partition_kib']['fixed_no_map'] or
            edge['memtotal_kib'] != summary['edge_comparison']['memtotal_kib']):
        raise ValueError('Low candidates disagree with the captured boots or budget')
    requests = lk.board_requests(tree, ranks)
    result = classify(low, fixed, requests)
    if result['clear_kib'] or result['requests']['SSPM']['reachable_kib'] != trace.kib(low):
        raise ValueError('Unexpected low memory coverage for this snapshot')
    return dict(scope='Independent possible placements, not concurrent owners or DMA state. PC only.',
                candidates=lk.describe(low), candidate_kib=trace.kib(low), barriers=lk.describe(pages(fixed)),
                observed_recovery_overlap_kib=0, isolation_fault_mask=physical['fault_mask'],
                **result, added_kib=0)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(audit(args.capture), indent=2))
    except (ValueError, KeyError, IndexError, OSError, struct.error):
        parser.exit(1, 'Incomplete low memory evidence or inconsistent address geometry\n')
