#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Measure the SWIOTLB RAM budget on diskless QEMU virt, independently of the native firmware."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from functools import partial
import json
from pathlib import Path
import tempfile

from inspect_coloros_zones import EVIDENCE, load
from inspect_lk_memory import disjoint, intersect, subtract, merge_ranges
import inspect_ram_budget as b
import ram_budget_checks as checks
import ram_budget_shapes as model
from ram_virt_checks import require
import ram_virt_direct as d
from run_ram_budget import prepare_guest

REFERENCE = EVIDENCE / 'ram-budget-model-2026-12-24.json'
REQUESTS = (None, 64, 32, 17, 16, 9, 8, 4, 2, 1)
FILTERED = 'buffers_outside_radio'
WIDE = 'without_prefixes_separate'


def layouts():
    shapes = model.scenarios()
    slot = shapes['slot']
    buffers = subtract(shapes['buffers'].memory, slot.memory)
    # At every permitted 16 MiB boundary the 6 MiB Wi-Fi envelope
    # includes the 4 MiB CONN envelope. Other owners remain unresolved.
    radio = [(a, a + 6 * b.MIB) for a in range(0x40000000, 0xc0000000, 16 * b.MIB)]
    pieces = subtract(buffers, radio)
    old = load(EVIDENCE / 'lk-buffers-2026-12-24.json')['independent_requests']
    require(b.KIB(intersect(buffers, radio)) == old['radio_union_kib'] == 73728 and
            b.KIB(pieces) == old['outside_radio_union_kib'] == 122552 and
            old['outside_all_request_envelopes_kib'] == 0, 'Unexpected buffer geometry')
    memory = tuple(merge_ranges(disjoint([*slot.memory, *pieces])))
    filtered = model.Shape(FILTERED, memory, 'low')
    return {s.name: s for s in (slot, filtered, shapes[WIDE])}


def prepare(shape, length, *, request):
    props = d.properties(shape, length)
    extra, _ = checks.pool_profile(request)
    props['/chosen']['bootargs'] = d.bootargs(shape)[:-1] + extra + b'\0'
    return props


def key(request):
    return 'auto' if request is None else str(request)


def summarize(sources, results):
    """Check each case against its own default. Compare measured gains with the slot cost model."""
    ref = load(REFERENCE)
    shapes = layouts()
    require(set(shapes) == set(results), 'Incomplete layout set')
    for name in ('image_sha256', 'entry_sha256', 'original_dtb_sha256', 'initrd_sha256', 'initrd_bytes'):
        require(sources[name] == ref[name], 'Changed direct guest input ' + name)
    totals, hashes = {}, set()
    for name, shape in shapes.items():
        group = results[name]
        require(set(group) == {key(n) for n in REQUESTS}, 'Incomplete SWIOTLB matrix')
        auto = group['auto']
        if name in ref['boots']:
            require(auto == ref['boots'][name], 'Changed control ' + name)
        target = b.TARGET if name == WIDE else 4 << 20
        margins = {}
        for request in REQUESTS:
            row = group[key(request)]
            _, size = checks.pool_profile(request)
            # 512 slots per MiB. The ARM64 slot metadata occupies 24 bytes
            # per slot on this kernel, so each MiB needs another 12 KiB.
            low = (64 - size) * 1024
            high = (64 - size) * 12
            require(row['policy'] == shape.policy and row['negative_control'] is False and
                    row['present_kib'] == shape.present and row['cma_kib'] == b.KIB(shape.pools) and
                    row['initrd_freed_kib'] == sources['initrd_bytes'] // 4096 * 4 and
                    row['init_freed_kib'] == 3136 and row['vfs_hash_kib'] == auto['vfs_hash_kib'] and
                    row['memtotal_kib'] == row['low_managed_kib'] + row['high_managed_kib'] ==
                    shape.present - row['boot_reserved_kib'] + row['initrd_freed_kib'] + row['init_freed_kib'] and
                    row['low_managed_kib'] - auto['low_managed_kib'] == low and
                    row['high_managed_kib'] - auto['high_managed_kib'] == high,
                    f'Unexpected RAM change for {name}/{key(request)}')
            hashes.add(row['dtb_sha256'])
            margins[key(request)] = row['memtotal_kib'] - target
        totals[name] = dict(target_kib=target, margin_kib=margins)
    require(len(hashes) == len(results)*len(REQUESTS) and
            all(len(h) == 64 and set(h) <= set('0123456789abcdef') for h in hashes),
            'Missing or duplicate kernel input')
    return dict(effective_mib={key(n): checks.pool_profile(n)[1] for n in REQUESTS}, by_layout=totals)


def run(kernel, jobs):
    require(d.v.ROOT in d.v.OUT.resolve().parents and jobs in (1, 2), 'Invalid workspace or jobs')
    d.v.OUT.mkdir(parents=True, exist_ok=True)
    shapes = layouts()
    results = {name: {} for name in shapes}
    with tempfile.TemporaryDirectory(dir=d.v.OUT, prefix='bounce-') as directory:
        work = Path(directory)
        sources, archive = prepare_guest(work, kernel)

        def simulate(case):
            shape, request = case
            log, digest = d.boot(work, shape, archive, prepare=partial(prepare, request=request))
            row = checks.analyze(log, shape, sources['initrd_bytes'], digest, request_mib=request)
            return shape.name, key(request), row

        cases = [(s, n) for s in shapes.values() for n in REQUESTS]
        with ThreadPoolExecutor(max_workers=jobs) as pool:
            for name, label, row in pool.map(simulate, cases):
                results[name][label] = row
    return dict(scope='Diskless direct Linux on QEMU virt. One CPU online, eight possible. No UEFI.',
                limits='No DMA load or evidence of owner release. The two expanded layouts are hypothetical.',
                reference=REFERENCE.name, **sources, **summarize(sources, results), boots=results)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path)
    parser.add_argument('--jobs', type=int, choices=(1, 2), default=1)
    args = parser.parse_args()
    print(json.dumps(run(args.kernel, args.jobs), indent=2))
