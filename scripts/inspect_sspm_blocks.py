#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Bound potential SSPM sub-block overlap on the host. Never inspect live mailboxes."""
import argparse
import json
from pathlib import Path
import struct

import inspect_lk_memory as lk
import inspect_low_owners as low
import inspect_rank_edges as edges
import inspect_second_rank as rank
import inspect_sspm_layout as layout
from inspect_coloros_zones import EVIDENCE, load
from inspect_lk_memory import intersect, merge_ranges as union, subtract
from inspect_ram_budget import KIB, spans
from ram_virt_checks import require

PUBLIC = EVIDENCE / 'sspm-blocks-2026-12-25.json'
PREVIOUS = EVIDENCE / 'sspm-layout-2026-12-15.json'
SOURCE = EVIDENCE / 'low-owners-2026-12-24.json'
FOCUS = [(0x47d80000, 0x47dd0000), (0x47fd0000, 0x48000000), (0x48600000, 0x48a00000)]
LK_BUFFER = (0x48000000, 0x48400000)
ALIGNMENT = 65536
SIZE = layout.OBSERVED[1] - layout.OBSERVED[0]
SIZES = dict(zip(layout.IDS, layout.SIZES, strict=True))
CONFIG = dict(MACH_MT6779='y', MACH_MT6833=None, MACH_MT6877=None, MACH_MT6781=None,
              MTK_SMI_VARIANT=None, MTK_SMI='y', MTK_SMI_EXT='y',
              MTK_MET=None, MTK_MET_CORE=None, MTK_SWPM=None)
MARKERS = (b'sspm_alive\0', b'sspm_sbuf_get\0', b'sspm_reserve_mem_get_phys\0',
           b'sspm_reserve_mem_get_size\0', b'sspm_reserve_mem_get_virt\0')
SEPARATE = (b'mtk_ipi_register:%d failed:', b'ioremap_wc phys=%pa failed:')


def resources(props):
    # MT6779's static peripheral blocks are independent of the dynamically
    # allocated DRAM. Validate all five data/control resource pairs together.
    names = props['reg-names'].split(b'\0')
    expected = [b'sspm_base', b'cfgreg']
    ranges = [(0x10400000, 0x28000), (0x10440000, 0x10000)]
    for i in range(5):
        expected += [f'mbox{i}_base'.encode(), f'mbox{i}_ctrl'.encode()]
        base = 0x10450000 + i * ALIGNMENT
        ranges += [(base, 256), (base + 4096, 8)]
    require(names == expected + [b''] and list(struct.iter_unpack('>QQ', props['reg'])) == ranges,
            'Unexpected MT6779 SSPM register resources')
    return dict(static_window_bytes=ranges[0][1], mailbox_pairs=5,
                mailbox_data_bytes=ranges[2][1], mailbox_control_bytes=ranges[3][1])


def observe(backups, capture):
    initial, kernel = rank.factory_inputs(*[(backups / name).read_bytes()
                                           for name in ('recovery.bin', 'boot.bin', 'lk.bin', 'lk2.bin')])
    inputs = rank.verified_inputs(capture)
    nodes = lk.parse_fdt(inputs['runtime.dtb'])
    _, free, owners = lk.lk_layout(nodes['/memory'])
    buffers = lk.final_lk_owners(nodes, owners)
    require(buffers['lk_addr_mb'] == LK_BUFFER and not intersect([LK_BUFFER], free),
            'Unexpected temporary LK owner')
    require(layout.audit_inputs(initial, kernel, inputs) == load(PREVIOUS)
            and low.audit(capture) == load(SOURCE), 'Changed recovery or factory observations')
    layout.check_config(kernel, CONFIG)
    require(all(kernel.count(tag) == 1 for tag in MARKERS) and not any(tag in kernel for tag in SEPARATE),
            'Unexpected set of SSPM or SMI markers')
    return dict(config=CONFIG, present_marker_count=len(MARKERS), absent_marker_count=len(SEPARATE),
                lk_addr_mb=lk.describe([LK_BUFFER])[0], resources=resources(initial[layout.DEVICE]))


def candidates(d):
    # Check the entire request against static no-map owners before
    # intersecting any part of it with the three intervals.
    req = d['requests']['SSPM']
    window = spans([req['window']])[0]
    areas, barriers = (low.pages(spans(d[k])) for k in ('only_sspm', 'barriers'))
    require(areas == FOCUS and window == (0x40000000, 0xa0000000)
            and req['size_kib'] * 1024 == SIZE and req['alignment_kib'] * 1024 == ALIGNMENT
            and not intersect(areas, barriers), 'Changed request or low address geometry')
    request = lk.DynamicRequest(lk.SSPM_NAME, SIZE, ALIGNMENT, window)
    count, covered = low.by_start(request, barriers, areas)
    starts = []
    for a, b in subtract([window], barriers):
        for base in range(-(-a // ALIGNMENT)*ALIGNMENT, b - SIZE + 1, ALIGNMENT):
            if intersect([(base, base+SIZE)], areas):
                starts.append(base)
    require(len(starts) == count and covered == areas, 'Start enumerations disagree')
    return starts


def coverage(starts, area, table):
    require(table == SIZES and list(table) == list(SIZES), 'Different SSPM layout')
    require(starts == sorted(set(starts)) and starts and all(a % ALIGNMENT == 0 for a in starts),
            'Require distinct aligned addresses')
    require(low.pages([area]) == [area], 'Expected whole pages')
    begins = [a for a in starts if intersect([(a, a+SIZE)], [area])]
    pad = SIZE - sum(table.values())
    require(begins and pad == 8192, 'Missing contact or altered padding')
    blocks = {}
    offset = 0
    possible = []
    for name, length in (table | {'padding': pad}).items():
        # Some blocks share a page. Clip by byte before rounding outwards.
        hits = intersect([area], [(a+offset, a+offset+length) for a in begins])
        pages = edges.outwards(hits)
        if hits:
            blocks[name] = dict(starts=len(hits), union_kib=KIB(pages),
                                largest_single_contact_bytes=max(z - a for a, z in hits))
        if name != 'padding':
            possible.extend(pages)
        offset += length
    require(offset == SIZE and union(possible) == edges.outwards(intersect(
        [area], [(a, a+SIZE-pad) for a in begins])), 'Invalid sub-block geometry')
    outside = subtract([area], possible)
    return dict(**lk.describe([area])[0], kib=KIB([area]), starts=len(begins),
                blocks=blocks, outside_named_blocks=lk.describe(outside),
                outside_named_blocks_kib=KIB(outside))


def review(observed):
    require(observed == dict(config=CONFIG, lk_addr_mb=lk.describe([LK_BUFFER])[0],
                             present_marker_count=len(MARKERS), absent_marker_count=len(SEPARATE),
                             resources=dict(static_window_bytes=0x28000, mailbox_pairs=5,
                                            mailbox_data_bytes=256, mailbox_control_bytes=8)),
            'Recheck the static SSPM resources and F.72 configuration')
    old, shared = load(SOURCE), load(PREVIOUS)
    require(spans([shared['shared_allocation']]) == [layout.OBSERVED] and
            not intersect([layout.OBSERVED], FOCUS) and shared['padding_bytes'] == 8192
            and shared['shared_kib'] == SIZE // 1024, 'Unexpected archived allocation')
    starts = candidates(old)
    table = shared['table_sizes_bytes']
    cells = [coverage(starts, area, table) for area in FOCUS]
    maximum = max(KIB(intersect(FOCUS, [(a, a+SIZE)])) for a in starts)
    # A second, conditional bound. LK later returns its named buffer.
    # Do not assume it protects these addresses during a native boot.
    shared = {a: KIB(intersect([(a, a+SIZE)], [LK_BUFFER])) for a in starts}
    first = [n for a, n in shared.items() if intersect([(a, a+SIZE)], FOCUS[:2])]
    avoiding = [a for a, n in shared.items() if not n]
    require(avoiding == list(range(0x48400000, 0x48500000, ALIGNMENT)) and
            len(first) == 40 and min(first) == 2624 and
            all(not subtract([(a, a+SIZE)], spans(old['candidates'])) for a in avoiding),
            'Unexpected overlap with LK')
    overlap = dict(touching_lk=len(shared)-len(avoiding), touching_first_two=len(first),
                   minimum_lk_overlap_for_first_two_kib=min(first), avoiding_lk=len(avoiding),
                   first_base_avoiding_lk=hex(avoiding[0]), last_base_avoiding_lk=hex(avoiding[-1]))
    # Largest intersection in any single placement, as distinct from
    # the union across mutually exclusive starts.
    ceiling = max(KIB(edges.outwards(intersect(FOCUS, [(a, a+sum(table.values()))]))) for a in starts)
    padding_only = [p for c in cells for p in c['outside_named_blocks']]
    require(len(starts) == 104 and maximum == 4096 and ceiling == 4088 and
            spans(padding_only) == [(0x489fe000, 0x48a00000)], 'Wrong maximum or padding bound')
    return dict(scope='Host calculation. One contiguous MT6779 request with fixed no-map exclusions.',
                limits='Hypothetical placements only. Driver configuration, marker absence and unused table '
                       'padding cannot establish the state of a coprocessor, DMA ownership or a prior message.',
                layout=PREVIOUS.name, focus=SOURCE.name, factory=observed, candidates_kib=KIB(FOCUS),
                possible_starts=len(starts), conditional_lk_overlap=overlap, maximum_single_request_kib=maximum,
                maximum_single_named_kib=ceiling, intervals=cells, observed_recovery_overlap_kib=0,
                added_kib=0)


def validate(record):
    computed = review(record['factory'])
    require(json.dumps(record, sort_keys=True) == json.dumps(computed, sort_keys=True),
            'Changed SSPM reachability')
    return computed


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--verify', action='store_true', help='Check geometry from published measurements')
    mode.add_argument('--capture', type=Path, help='Private recovery capture, used with --backups')
    parser.add_argument('--backups', type=Path)
    args = parser.parse_args()
    if bool(args.backups) != bool(args.capture):
        parser.error('Pass --verify alone, or both --capture and --backups')
    try:
        result = validate(load(PUBLIC)) if args.verify else review(observe(args.backups, args.capture))
        print(json.dumps(result, indent=2))
    except (ValueError, KeyError, OSError, IndexError, struct.error):
        parser.exit(1, 'Invalid F.72 SSPM evidence or allocation model\n')
