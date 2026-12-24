#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Observe one virtual allocation in each of two Linux guests, with and without memblock tracing."""
import argparse
import json
from pathlib import Path
import tempfile

import ram_load_checks as checks
import ram_pfn_checks as frames
import ram_page_accounting as pa
import ram_virt_memblock as trace
from ram_virt_checks import check_trace, decode, require
import run_ram_load as runner

TRACE = '094e423994a867c89eb74e5fade7ddafa20f3b4ff8372ac9935d9c7907310d24'


def analyze(work, ref, hashes, text, uart, length, reference=None):
    transactions = (work / 'load.tsv').read_text().splitlines()
    order = (work / 'order.tsv').read_text().splitlines()
    payload, guest, cross = frames.examine(text, order, transactions, ref['linux']['memtotal_kib'])
    extra, live = {}, None
    if reference is None:
        dxe = uart
        reference = pa.inspect(payload, uart, 'slot', length)
    else:
        dxe, kernel = trace.split_uart(uart)
        extra['trace'] = trace.compare(payload, uart, 'slot', length, reference)
        # compare() proved equality of the critical address sets and counters,
        # including exact reserved-byte coverage from this boot's own debugfs.
        live = trace.replay(kernel, reference[1]['memmap'])[0]
    stats, areas = reference
    require(check_trace(dxe, 'slot') == ref['trace'], 'Changed five-stage AUDIT accounting')
    cpu = checks.parse_load(transactions, decode(dxe)[1][5])
    sweep = frames.breakdown(areas, transactions, callers=live)
    require(stats['linux']['memtotal_kib'] == ref['linux']['memtotal_kib'], 'Different MemTotal')
    require(sweep['total']['load'] == sum(cpu['previously_held_kib'].values()) + cpu['tail_kib'],
            'Mismatch between allocation and firmware sweep')
    return dict(inputs=hashes, guest_reset=True, same_five_stage_accounting=True,
                initrd_bytes=length, linux=stats['linux'], guest=guest, cpu=cpu,
                page_checks=cross, firmware_sweep_kib=sweep, **extra), reference


def run(kernel, header):
    pair = []
    reference = None
    for trace_sha in (None, TRACE):
        with tempfile.TemporaryDirectory(dir=runner.v.OUT) as temp:
            root = Path(temp)
            ref, version, hashes, text, uart, length = runner.capture(
                root, kernel, header, pfns=True, trace_sha=trace_sha)
            report, reference = analyze(root, ref, hashes, text, uart, length, reference)
            pair.append(report)
    first, second = pair
    require({**first['inputs'], 'qemu_only_fd': TRACE} == second['inputs'] and
            first['inputs']['qemu_only_fd'] != TRACE and first['initrd_bytes'] == second['initrd_bytes'],
            'Expected the same Linux, archive and FDT with a distinct trace FD')
    return dict(scope='Two synthetic QEMU boots with one Linux CPU online. No physical device.',
                limits='PFNs from this test process only. Counts can vary. No proof of device or DMA isolation.',
                qemu=version, plugin_header_sha256=runner.watch.HEADER,
                observer_source_sha256=runner.v.digest(runner.SOURCE.read_bytes()),
                equivalent_early_reservations=True, control=first, traced=second)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path)
    parser.add_argument('header', type=Path)
    args = parser.parse_args()
    require(runner.v.ROOT in runner.v.OUT.resolve().parents, 'Virtual build outside project')
    print(json.dumps(run(args.kernel, args.header), indent=2))
