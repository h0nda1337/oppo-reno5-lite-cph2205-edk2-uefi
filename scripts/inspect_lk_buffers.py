#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Account for two released LK buffers, keeping release, use and ownership distinct."""
import argparse
from itertools import permutations
import json
from pathlib import Path
import re
import struct

import inspect_dsp_memory as dsp
import inspect_kernel_slot as slot
import inspect_lk_memory as lk
import inspect_low_owners as low
import inspect_ram_budget as budget
import inspect_second_rank as rank
import inspect_sparse_trace as trace

SCRATCH = (0x48c00000, 0x50c00000)
RAMDISK = (0x51c00000, 0x55c00000)
POOL = [SCRATCH, RAMDISK]
BUFFER = dict(scratch_addr_mb=SCRATCH, ramdisk_addr_mb=RAMDISK)
FOUR_GIB = 4 * 1024 * 1024
BOOT = 'arm64_memblock_init'
EVIDENCE = Path(__file__).resolve().parents[1] / 'evidence'


def verify_handoff(log, expected):
    """Match each complete historical transfer. A fastboot download is a different path."""
    # The full seven releases and LK mode are checked by inspect_kernel_slot.
    sequence = (r'mblock_reserve-R start: 0x48c00000, sz: 0x8000000 map:0 name:scratch_addr_mb',
                r'mblock_reserve-R start: 0x51c00000, sz: 0x4000000 map:0 name:ramdisk_addr_mb',
                r'\[PROFILE\] ::: lvl\(1\) decompress_kernel takes [0-9]+ ms',
                r'mblock_create mblock start: 0x51c00000 size: 0x4000000 name: ramdisk_addr_mb',
                r'mblock_create mblock start: 0x48c00000 size: 0x8000000 name: scratch_addr_mb',
                r'mblock_sanity_check:PASS',
                r'booting linux @ 0x40080000, ramdisk @ 0x51c00000 \(332556\)')
    selected = re.compile(r'ramdisk_addr_mb|scratch_addr_mb|booting linux @|decompress_kernel|'
                          r'mblock_sanity_check:|download_base:', re.I)
    gaps = []
    for lines in dsp.sequences(log):
        if not any('booting linux @' in line for line in lines):
            continue
        seen = []
        for line in lines:
            if not selected.search(line):
                continue
            event = dsp.TICK.fullmatch(line)
            if not event or len(seen) >= len(sequence) or not re.fullmatch(sequence[len(seen)], event[2]):
                raise ValueError('Ambiguous or conflicting LK buffer use')
            seen.append(int(event[1]))
        if len(seen) != len(sequence) or seen != sorted(seen) or seen[-1] <= seen[-2]:
            raise ValueError('Incomplete LK buffer handoff')
        gaps.append(seen[-1] - seen[4])
    if not gaps or len(gaps) != expected:
        raise ValueError('LK sequence counts disagree')
    return sorted(gaps)


def read_capture(raw, iomem, expected_bytes):
    tree = lk.parse_fdt(raw)
    ranks, free, owners = lk.lk_layout(tree['/memory'])
    lk.check_recovery_tags(tree)
    buffers = lk.final_lk_owners(tree, owners)
    table = tree['/memory']['mblock_info']
    if lk.reservations(raw) or len(owners) != 23 or len(free) != 14 or lk.intersect(free, POOL):
        raise ValueError('Unexpected LK reservations or free blocks')
    for name, span in BUFFER.items():
        if buffers[name] != span or struct.unpack_from('<I', table, 3096 + owners.index(span) * 152 + 16) != (0,):
            raise ValueError('Historical buffer geometry changed')
    rd = tuple(struct.unpack('>I', tree['/chosen']['linux,initrd-' + k])[0] for k in ('start', 'end'))
    if not 0 < expected_bytes < RAMDISK[1] - RAMDISK[0] or rd != (RAMDISK[0], RAMDISK[0] + expected_bytes):
        raise ValueError('Changed initial ramdisk')
    aligned = (rd[0], (rd[1] + 4095) & -4096)
    resources = [(child, title, span) for child, title, span in lk.iomem_entries(iomem)
                 if lk.intersect([span], POOL)]
    if resources != [(False, 'System RAM', (SCRATCH[0], 0x76520000)), (True, 'reserved', aligned)]:
        raise ValueError('Conflict or missing initrd in the resource tree')
    return tree, ranks, buffers, rd, aligned


def verify_trace(ops, rd, aligned, placements):
    inside = [(i, op, span, owner) for i, (op, span, owner) in sorted(ops.items())
              if lk.intersect([span], POOL)]
    expected = [(5, 'remove', aligned, BOOT), (6, 'add', aligned, BOOT),
                (7, 'reserve', aligned, BOOT), (9, 'reserve', rd, BOOT),
                (1383, 'free', rd, 'free_initrd_mem')]
    dynamic = sorted(i for i, row in ops.items() if row[2] == trace.DYNAMIC)
    if (inside != expected or len(dynamic) != 6 or not 9 < dynamic[0] <= dynamic[-1] < 1383 or
            dynamic != sorted(v['sequence'] for v in placements.values()) or
            lk.intersect(POOL, budget.spans(placements.values()))):
        raise ValueError('Missing boot lifetime or overlapping request')
    # free_initrd_mem passes the byte interval to memblock. Only complete
    # pages contribute to the later counter. Never credit those pages here.
    return dict(envelope_reserve_seq=7, payload_reserve_seq=9, payload_free_seq=1383,
                covered_kib=trace.kib([aligned]), complete_pages_kib=trace.kib(lk.complete_pages([rd])),
                scratch_interactions=0)


def historical_layouts(tree, ranks, buffers, aligned, placements):
    fixed = [lk.interval(*struct.unpack('>QQ', item['reg'])) for name, item in tree.items()
             if name.startswith('/reserved-memory/mblock-')]
    requests = lk.board_requests(tree, ranks)
    if len(requests) != 6 or set(placements) != {r.name for r in requests}:
        raise ValueError('Incomplete set of requests')
    # Reconstruct the historical top-down placements with both slots
    # eligible, except the actual initrd. Reject any overlap in any order.
    space = lk.subtract(ranks, [*fixed, slot.IMAGE, buffers['dtb_kernel_addr_mb'], aligned])
    layouts = set()
    matches = total = 0
    if lk.subtract(lk.subtract(POOL, [aligned]), space):
        raise ValueError('Both buffer interiors must be offered to the replay')
    for order in permutations(requests):
        plan = lk.descending_layout(space, order)
        if plan is None or lk.intersect(POOL, [span for _, span in plan]):
            raise ValueError('Top-down replay unavailable or intersects a buffer')
        placements_here = dict(plan)
        matches += all(budget.spans([entry]) == [placements_here[name]] for name, entry in placements.items())
        layouts.add(plan)
        total += 1
    if (total != 720 or len(layouts) != 2 or matches != 360 or
            lk.subtract(lk.merge_ranges(s for plan in layouts for _, s in plan),
                        budget.spans(placements.values()) + [budget.ALTERNATE])):
        raise ValueError('Unexpected top-down layouts')
    return dict(orders=total, distinct=len(layouts), orders_matching_trace=matches, intersections=0)


def ranges(tree, ranks, aligned):
    fixed = [lk.interval(*struct.unpack('>QQ', props['reg'])) for k, props in tree.items()
             if k.startswith('/reserved-memory/mblock-') and props.get('no-map') == b'']
    if aligned != (RAMDISK[0], 0x51c52000):
        raise ValueError('Unreported ramdisk footprint')
    pieces = lk.subtract(POOL, [aligned])
    if lk.intersect(pieces, budget.INITIAL + budget.EXTRA + budget.BOUNDARIES + [budget.SLOT]):
        raise ValueError('Would double count a prior range')
    reach = low.classify(pieces, fixed, lk.board_requests(tree, ranks))
    if (reach['clear_kib'] or any(reach['requests'][k]['reachable_kib'] != trace.kib(pieces)
                                 for k in ('SSPM', 'ADSP'))):
        raise ValueError('Independent placements no longer cover both slots')
    # Count the union, never the sum, of overlapping radio envelopes.
    radio = sum(g['kib'] for g in reach['groups'] if {'WiFi', 'CONN'} & set(g['requests']))
    return dict(by_buffer_kib={name: trace.kib(lk.intersect(pieces, [span])) for name, span in BUFFER.items()},
                historical_remainder_kib=trace.kib(pieces), radio_union_kib=radio,
                outside_radio_union_kib=trace.kib(pieces) - radio,
                reachable_kib={n: r['reachable_kib'] for n, r in reach['requests'].items()},
                outside_all_request_envelopes_kib=reach['clear_kib'])


def audit(backups, capture, compact, recovery_log):
    img = slot.audit(backups, capture, compact, recovery_log)
    log = recovery_log.read_text(encoding='utf-8-sig')
    ticks = verify_handoff(log, img['lk_load_sequences'])
    a = read_capture((compact / 'runtime.dtb').read_bytes(),
                     (compact / 'iomem.txt').read_text(encoding='utf-8-sig'), 332556)
    source = rank.verified_inputs(capture)
    raw = source['runtime.dtb']
    iomem = source['iomem.txt'].decode('ascii')
    tree, ranks, buffers, rd, aligned = read_capture(raw, iomem, 333533)
    if ((a[1], a[2], a[4]) != (ranks, buffers, aligned) or
            lk.board_requests(a[0], a[1]) != lk.board_requests(tree, ranks)):
        raise ValueError('The two historical snapshots differ')
    messages = source['ram-trace.txt'].decode('ascii')
    report = trace.phone_report(raw, iomem, messages, source['meminfo.txt'].decode('ascii'))
    events = report['placement_observations']
    timeline = verify_trace(trace.operations(trace.records(messages)), rd, aligned, events)
    replay = historical_layouts(tree, ranks, buffers, aligned, events)
    limits = ranges(tree, ranks, aligned)
    screen = budget.check_phone_slot(low.rows(EVIDENCE / 'linux-slot-cph2205-2026-12-24.txt'))
    short = FOUR_GIB - screen['memtotal_kib']
    if not 0 < limits['outside_radio_union_kib'] < short < limits['historical_remainder_kib']:
        raise ValueError('Review the measured baseline')
    return dict(scope='PC only. Two separate stock-kernel recovery snapshots and an independent SLOT measurement. '
                      'Log sequences may repeat. Neither LK release nor a replay proves current DMA state.',
                lk_release_to_transfer_ticks=ticks, original_buffers_kib=trace.kib(POOL),
                initrd_bytes=[a[3][1] - a[3][0], rd[1] - rd[0]], trace=timeline,
                historical_top_down=replay, independent_requests=limits,
                slot_to_four_gib_kib=short,
                minimum_remaining_if_radio_envelope_excluded_kib=short - limits['outside_radio_union_kib'],
                admitted_kib=0)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('backups', 'capture', 'compact', 'recovery_log'):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(audit(**vars(args)), indent=2))
    except (ValueError, OSError, IndexError, KeyError, struct.error):
        parser.exit(1, 'Incomplete or inconsistent historical buffer evidence\n')
