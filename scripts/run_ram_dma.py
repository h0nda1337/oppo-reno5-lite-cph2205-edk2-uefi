#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise SWIOTLB mapping pressure on private high pages in a diskless QEMU virt guest."""
import argparse
from functools import partial
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile

import ram_budget_checks as checks
import ram_virt_direct as d
import ram_virt_modules as guest
from ram_virt_checks import require
import run_ram_swiotlb as sw

CONTROL = sw.REFERENCE.with_name('ram-swiotlb-2026-12-25.json')
REQUESTS = (None, 64, 32, 16, 9, 8, 4, 2, 1)
MODES = ('plain', 'idle', 'test')


def binding(shape, length, *, request, mode):
    require(mode in MODES and request in REQUESTS and shape.name == 'slot' and shape.policy == 'low',
            'Expected the direct SLOT guest')
    props = sw.prepare(shape, length, request=request)
    if mode != 'plain':
        # Same serialized length, different property. The module must reject idle.
        size = checks.pool_profile(request)[1]
        props['/chosen'][f'oppo-lab,dma-{mode}-mib'] = struct.pack('>I', size)
    return props


def archive(work, headers):
    subprocess.run(['aarch64-linux-gnu-gcc', '-Wall', '-Wextra', '-Werror', '-O2', '-static',
                    '-I', d.SOURCE, d.SOURCE / 'virt-dma.c', '-o', work / 'init'], check=True, timeout=120)
    modules = guest.modules(work, headers, {'lab_dma': d.SOURCE / 'swiotlb-consumer'})
    return guest.pack(work, modules)


def pressure(lines, size, mode):
    """Compare ordered events and debugfs measurements. The module uses no real device."""
    require(mode in MODES and size in (2, 4, 8, 16, 32, 64), 'Bad test parameters')
    slots, n = size * 512, size * 8
    expected = [f'POOL {slots} 0 0']
    if mode == 'test':
        expected.extend([f'RAMLAB full {n} rejected 1', f'RAMLAB gaps {n//2} rejected 2',
                         f'RAMLAB pair {n//2+1} mapped {n+2}',
                         f'RAMLAB maps {n*2+2} unmaps {n*2+2} rejected 3',
                         f'RAMLAB result 0 chunks {n}', 'INIT 0', f'POOL {slots} 0 {slots}'])
    else:
        expected.extend(['INIT 19', f'POOL {slots} 0 0'])
    require(lines == expected, 'Incomplete or inconsistent mapping activity ' + str(lines))
    return lines


def analyze(serial, shape, length, digest, request, mode):
    require(serial.count('PRESSURE\n') == serial.count('END ') == serial.count('END 0\n') == 1,
            'Missing pressure test or clean result')
    before, report = serial.split('PRESSURE\n')
    body, after = report.split('END 0\n')
    require(all(key not in before + after for key in ('RAMLAB', 'lab_dma:', 'POOL ', 'INIT ')),
            'Out-of-order DMA report')
    size = checks.pool_profile(request)[1]
    pattern = r'\[\s*\d+\.\d+\] '
    messages = [re.sub('^' + pattern, '', line) for line in body.splitlines()]
    notices = ['lab_dma: loading out-of-tree module taints kernel.',
               'lab_dma: module verification failed: signature and/or required key missing - tainting kernel']
    require(messages[1:3] == notices, 'Unexpected guest module diagnostics')
    events = pressure(messages[:1] + messages[3:], size, mode)
    # Leave the reset and original pre-module page inventory intact.
    counters = checks.analyze(before + 'END 0\n' + after, shape, length, digest, request_mib=request)
    start = 0xfc000000 - (size << 20)
    require(f'software IO TLB: mapped [mem {start:#018x}-0x00000000fc000000] ({size}MB)' in before,
            'Unexpected bounce area')
    return dict(budget=counters, pressure=events, shutdown='guest-reset')


def summarize(results, inputs, length):
    ref = json.loads(CONTROL.read_text())
    for key in ('qemu', 'image_sha256', 'entry_sha256', 'original_dtb_sha256'):
        require(inputs[key] == ref[key], 'Different guest control ' + key)
    require(set(results) == {sw.key(r) for r in REQUESTS}, 'Incomplete request matrix')
    require(type(length) is int and 0 < length < d.IMAGE - d.INITRD, 'Unexpected guest image length')
    hashes, totals = set(), {}
    for request in REQUESTS:
        key = sw.key(request)
        group = results[key]
        control = ref['boots']['slot'][key]
        size = checks.pool_profile(request)[1]
        require(size == ref['effective_mib'][key] and set(group) == set(MODES), 'Unexpected effective size or cases')
        for mode, result in group.items():
            rows = result['pressure']
            pressure(rows, size, mode)
            require(result['shutdown'] == 'guest-reset', 'Invalid pressure receipt')
            budget = result['budget']
            digest = budget['dtb_sha256']
            require(re.fullmatch(r'[0-9a-f]{64}', digest) and digest not in hashes and
                    digest != control['dtb_sha256'], 'Unexpected DTB digest')
            hashes.add(digest)
            change = length // 4096 * 4 - control['initrd_freed_kib']
            delta = budget['upper_edge_held_kib'] - control['upper_edge_held_kib']
            require(delta in ((0,) if mode == 'plain' else (0, 4)), 'Unexpected change in high memory')
            expected = dict(control, dtb_sha256=digest, initrd_freed_kib=length // 4096 * 4,
                            boot_reserved_kib=control['boot_reserved_kib'] + change + delta,
                            upper_edge_held_kib=control['upper_edge_held_kib'] + delta,
                            high_managed_kib=control['high_managed_kib'] - delta,
                            memtotal_kib=control['memtotal_kib'] - delta)
            require(budget == expected, f'Unexpected budget for {key}/{mode}')
        active = group['test']['budget']
        require(group['idle']['budget'] | {'dtb_sha256': active['dtb_sha256']} == active,
                'Different memory before inserting the guest module')
        totals[key] = dict(effective_mib=size, managed_kib=active['memtotal_kib'],
                           free_when_fragmented_kib=size*512, concurrent_128k=size*8,
                           peak_slots=size*512, maps_and_unmaps_each=size*16+2, rejected=3,
                           allocated_high_kib=size*1024+384,
                           plain_minus_active_kib=control['memtotal_kib'] - active['memtotal_kib'])
    return totals


def run(kernel, headers):
    require(d.v.ROOT in d.v.OUT.resolve().parents, 'Virtual build outside project')
    d.v.OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=d.v.OUT, prefix='swiotlb-load-') as directory:
        work = Path(directory)
        inputs = d.base_inputs(work, kernel)
        rd, files = archive(work, headers)
        length = rd.stat().st_size
        shape = sw.layouts()['slot']
        results = {}
        for request in REQUESTS:
            group = results[sw.key(request)] = {}
            for mode in MODES:
                params = partial(binding, request=request, mode=mode)
                serial, digest = d.boot(work, shape, rd, prepare=params)
                group[mode] = analyze(serial, shape, length, digest, request, mode)
        return dict(scope='Diskless QEMU virt. DMA API on allocated RAM with a synthetic platform device.',
                    limits='Software maps only. No device transactions, hardware DMA, IOMMU, EFI or phone.',
                    reference=CONTROL.name, **inputs, initrd_sha256=d.v.digest(rd.read_bytes()),
                    initrd_bytes=length, guest_files_sha256=files, guest_resets=len(results)*len(MODES),
                    summary=summarize(results, inputs, length), boots=results)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path)
    parser.add_argument('headers', type=Path)
    args = parser.parse_args()
    print(json.dumps(run(args.kernel, args.headers), indent=2))
