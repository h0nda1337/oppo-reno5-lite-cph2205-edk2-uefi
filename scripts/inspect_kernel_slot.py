#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit a smaller replacement for the effective Image, not a generic LK buffer release."""
import argparse
import json
from pathlib import Path
import re
import struct

import inspect_dsp_memory as dsp
import inspect_lk_memory as lk
from inspect_ram_budget import BOUNDARIES, EXTRA, INITIAL, SLOT, spans
import inspect_second_rank as rank
import inspect_sparse_trace as trace

IMAGE = (0x40080000, 0x42caa000)
OWNER = (IMAGE[0], 0x47c80000)
INIT = (0x42100000, 0x42290000)
PAGING = (0x42ca8000, IMAGE[1])
RESOURCES = [(False, 'System RAM', (0x40000000, OWNER[1])),
             (True, 'Kernel code', (IMAGE[0], INIT[0])),
             (True, 'reserved', INIT),
             (True, 'Kernel data', (INIT[1], IMAGE[1]))]


def check_image(header, length):
    """Require the F.72 ARM64 file and effective sizes separately, including zero-fill."""
    if (len(header) != 64 or header[56:60] != b'ARM\x64' or
            struct.unpack_from('<QQQ', header, 8) != (0x80000, IMAGE[1] - IMAGE[0], 10) or
            length != 38860800 or not INIT[1] <= IMAGE[0] + length < SLOT[1]):
        raise ValueError('Unexpected OPPO Image geometry')
    if (INITIAL[0] != (IMAGE[0], SLOT[0]) or SLOT[1] - IMAGE[0] != 44 << 20 or
            SLOT[1] > PAGING[0] or lk.intersect([SLOT], INITIAL + BOUNDARIES + EXTRA) or
            lk.subtract([IMAGE, INITIAL[1]], [OWNER])):
        raise ValueError('Replacement footprint conflicts with the native map')


def check_owner(nodes):
    _, _, owners = lk.lk_layout(nodes['/memory'])
    buffers = lk.final_lk_owners(nodes, owners)
    if buffers.get('kernel_addr_mb') != OWNER:
        raise ValueError('Missing exact temporary kernel owner')
    raw = nodes['/memory']['mblock_info']
    if struct.unpack_from('<I', raw, 3096 + owners.index(OWNER) * 152 + 16) != (0,):
        raise ValueError('Kernel buffer mapping differs from LK')
    for key in ('tee_reserved_mem', 'lca_reserved_mem'):
        base, length = struct.unpack('<QQ', nodes['/memory'][key])
        if length and lk.intersect([OWNER], [lk.interval(base, length)]):
            raise ValueError('Special reservation inside kernel owner')
    for path, props in nodes.items():
        if path.startswith('/reserved-memory/') and 'reg' in props:
            span = lk.interval(*struct.unpack('>QQ', props['reg']))
            if lk.intersect([OWNER], [span]):
                raise ValueError('Final fixed reservation inside kernel owner')


def check_resources(text):
    entries = [r for r in lk.iomem_entries(text) if lk.intersect([IMAGE], [r[2]])]
    if entries != RESOURCES:
        raise ValueError('Unexpected kernel sections or overlapping owner')


def check_lk_order(log, count):
    """dsp.inspect has already checked all releases, run boundaries and final addresses."""
    patterns = (r'mblock_reserve-R start: 0x40080000, sz: 0x7c00000 map:0 name:kernel_addr_mb',
                r'\[PROFILE\] ::: lvl\(1\) decompress_kernel takes [0-9]+ ms',
                r'mblock_create mblock start: 0x40080000 size: 0x7c00000 name: kernel_addr_mb',
                r'mblock_sanity_check:PASS',
                r'booting linux @ 0x40080000, ramdisk @ 0x[0-9a-f]+ \([0-9]+\)')
    matched = 0
    for lines in dsp.sequences(log):
        if not any('booting linux @' in line for line in lines):
            continue
        observed = []
        for line in lines:
            if not re.search(r'\bkernel_addr_mb\b|decompress_kernel|mblock_sanity_check:|booting linux @', line):
                continue
            event = dsp.TICK.fullmatch(line)
            if not event or len(observed) >= len(patterns) or not re.fullmatch(patterns[len(observed)], event[2]):
                raise ValueError('Unrecognized kernel load or release order')
            observed.append(int(event[1]))
        if len(observed) != len(patterns) or sorted(observed) != observed:
            raise ValueError('Missing or disordered LK evidence')
        matched += 1
    if matched != count or not matched:
        raise ValueError('Mismatched LK run counts')
    return matched


def check_trace(ops, placements, init_kib):
    dynamic = sorted(r['sequence'] for r in placements.values())
    hits = [(i, row) for i, row in sorted(ops.items()) if lk.intersect([row[1]], [IMAGE])]
    if (init_kib != trace.kib([INIT]) or len(dynamic) != 6 or
            dynamic != sorted(i for i, row in ops.items() if row[2] == trace.DYNAMIC) or
            lk.intersect([IMAGE], spans(placements.values())) or
            [row for _, row in hits] != [('reserve', IMAGE, 'arm64_memblock_init'), ('free', PAGING, 'paging_init')] or
            not hits[0][0] < dynamic[0] <= dynamic[-1] < hits[1][0]):
        raise ValueError('Kernel not reserved throughout all dynamic placements')
    return dict(image_reserved_seq=hits[0][0], dynamic_seqs=dynamic, paging_free_seq=hits[1][0])


def audit(backups, capture, compact, recovery_log):
    initial, image = rank.factory_inputs(*[(backups / name).read_bytes()
                                            for name in ('recovery.bin', 'boot.bin', 'lk.bin', 'lk2.bin')])
    check_image(image[:64], len(image))
    raw = (compact / 'runtime.dtb').read_bytes()
    iomem = (compact / 'iomem.txt').read_text(encoding='utf-8-sig')
    log = recovery_log.read_text(encoding='utf-8-sig')
    history = dsp.inspect(raw, iomem, log)
    count = check_lk_order(log, history['lk']['complete_recovery_sequences'])
    check_owner(lk.parse_fdt(raw))
    check_resources(iomem)
    inputs = rank.verified_inputs(capture)
    raw = inputs['runtime.dtb']
    nodes = lk.parse_fdt(raw)
    rank.compare_nodes(initial, nodes)
    check_owner(nodes)
    iomem = inputs['iomem.txt'].decode('ascii')
    check_resources(iomem)
    messages = inputs['ram-trace.txt'].decode('ascii')
    report = trace.phone_report(raw, iomem, messages, inputs['meminfo.txt'].decode('ascii'))
    records = trace.records(messages)
    summary, = (match for msg in records.values() if (match := trace.BOOT.fullmatch(msg)))
    order = check_trace(trace.operations(records), report['placement_observations'], int(summary[3]))
    return dict(scope='Two archived recovery captures. LK sequences may repeat. '
                      'No replacement boot, live isolation test or memory grant.',
                lk_load_sequences=count, lk_kernel_buffer_kib=trace.kib([OWNER]),
                factory_file_bytes=len(image), factory_effective_kib=trace.kib([IMAGE]),
                nested_init_kib=trace.kib([INIT]), final_paging_free_kib=trace.kib([PAGING]),
                events=order, replacement_fd_kib=trace.kib([INITIAL[0]]),
                replacement_effective_kib=trace.kib([(IMAGE[0], SLOT[1])]),
                proposed_kib=trace.kib([SLOT]), omitted_tail_kib=(IMAGE[1] - SLOT[1]) // 1024, added_kib=0)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('backups', 'capture', 'compact', 'recovery_log'):
        parser.add_argument(name, type=Path)
    print(json.dumps(audit(**vars(parser.parse_args())), indent=2))
