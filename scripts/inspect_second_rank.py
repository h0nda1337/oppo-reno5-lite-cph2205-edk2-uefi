#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit the first 256 MiB of rank 1 using private CPH2205 captures on the host."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib

import inspect_lk_memory as lk
import inspect_sparse_trace as sparse
from prepare_recovery_diagnostic import STOCK_SHA256
from recovery_image import AndroidV2

MIB = 1 << 20
LOW = (0xc0000000, 0xd0000000)
HIGH = (0x1a6000000, 0x1bf000000)
NODE = '/reserved-memory/' + lk.CMA_NAME


def properties(nodes, expected_mib):
    """Require one SSMR consumer and a size request, never a static reg."""
    props = nodes[NODE]
    if (not lk.ssmr_consumer_matches(nodes) or
            set(props) != {'compatible', 'reusable', 'size', 'alignment', 'alloc-range', 'phandle'} or
            props['size'] != struct.pack('>Q', expected_mib * MIB) or
            props['alignment'] != struct.pack('>Q', 16 * MIB) or
            props['alloc-range'] != struct.pack('>QQ', LOW[0], LOW[1] - LOW[0])):
        raise ValueError('Unexpected SSMR request or consumer')
    refs = []
    for path, node in nodes.items():
        if 'alloc-range' in node and path != NODE:
            raise ValueError('Additional singular property')
        handles = node.get('memory-region', b'')
        if len(handles) % 4:
            raise ValueError('Malformed memory-region reference')
        refs.extend(path for offset in range(0, len(handles), 4)
                    if handles[offset:offset + 4] == props['phandle'])
    if refs != ['/ssmr']:
        raise ValueError('Unaccounted SSMR consumer')
    return props


def compare_nodes(initial, runtime):
    """Allow just the size change in the six dynamic requests."""
    before = properties(initial, 256)
    after = properties(runtime, 400)
    expected = {'reserve-memory-sspm_share', 'consys-reserve-memory',
                'reserve-memory-adsp_share', 'reserve-memory-scp_share',
                'wifi-reserve-memory', lk.CMA_NAME}
    for tree in (initial, runtime):
        if ({k for k, v in tree.items() if k.startswith('/reserved-memory/') and 'size' in v} !=
                {'/reserved-memory/' + key for key in expected}):
            raise ValueError('Unexpected dynamic node set')
    if (dict(before, size=after['size']) != after or
            any(initial['/reserved-memory/' + k] != runtime['/reserved-memory/' + k]
                for k in expected - {lk.CMA_NAME})):
        raise ValueError('Unexpected changes between packaged and runtime reservations')


def check_coverage(free, owners, candidates, available, requests, placements, ops):
    """Every independent source must cover the entire half-open window."""
    if (free.count(LOW) != 1 or lk.intersect([LOW], owners) or
            lk.subtract([LOW], candidates) or lk.subtract([LOW], available)):
        raise ValueError('Incomplete or occupied second-rank block')
    if (len(requests) != 6 or len(placements) != 6 or lk.CMA_NAME not in placements or
            {r.name for r in requests} != set(placements)):
        raise ValueError('Incomplete dynamic profile')
    for req in requests:
        if req.name != lk.CMA_NAME and req.window[1] > LOW[0]:
            raise ValueError('Low device request could reach the second rank')
        hit = placements[req.name]
        span = tuple(int(hit[key], 16) for key in ('base', 'end_exclusive'))
        if (span[1] - span[0] != req.size or span[0] % req.alignment or
                lk.subtract([span], [req.window]) or lk.intersect([LOW], [span]) or
                (req.name == lk.CMA_NAME and span != HIGH)):
            raise ValueError('Misplaced dynamic request')
    for action, span, _ in ops.values():
        if lk.intersect([LOW], [span]) and action != 'add':
            raise ValueError('Memory operation touches the second-rank window')


def packaged_inputs(stock, boot, primary, secondary):
    return factory_inputs(stock, boot, primary, secondary)[0]


def factory_inputs(stock, boot, primary, secondary):
    """Compare delivered objects. Literal counts do not prove control flow."""
    if hashlib.sha256(stock).hexdigest() != STOCK_SHA256:
        raise ValueError('Wrong stock recovery backup')
    components = AndroidV2(stock).components
    android = AndroidV2(boot).components
    if any(components[k] != android[k] for k in ('dtb', 'kernel')):
        raise ValueError('Stock boot and recovery do not have the same inputs')
    wrapper = components['dtb']
    tree = wrapper[64:]
    if (len(wrapper) < 104 or wrapper[:4] != bytes.fromhex('d7b7ab1e') or
            int.from_bytes(wrapper[4:8], 'big') != len(wrapper) or
            int.from_bytes(tree[4:8], 'big') != len(tree)):
        raise ValueError('Unexpected packaged tree layout')
    kernel = zlib.decompressobj(31)
    image = kernel.decompress(components['kernel'], 64 * MIB)
    if (not kernel.eof or kernel.unused_data or kernel.unconsumed_tail or
            image[56:60] != b'ARM\x64' or len(image) >= 64 * MIB):
        raise ValueError('Expected one bounded ARM64 image')
    for loader in (primary, secondary):
        if loader.count(tree) != 1:
            raise ValueError('Missing or repeated factory tree in LK')
        start = loader.index(tree)
        outside = (loader[:start], loader[start + len(tree):])
        check_literals(outside)
    check_literals((image,))
    initial = lk.parse_fdt(tree)
    strings, length = (int.from_bytes(tree[i:i+4], 'big') for i in (12, 32))
    if (tree.count(b'alloc-range\0') != 1 or
            tree[strings:strings + length].count(b'alloc-range\0') != 1):
        raise ValueError('Singular property not confined to the FDT string table')
    return initial, image


def check_literals(chunks):
    if (sum(b.count(b'alloc-range\0') for b in chunks) or
            sum(b.count(b'alloc-ranges\0') for b in chunks) != 1):
        raise ValueError('Unexpected literal property-name evidence')


def verified_inputs(capture):
    """Read just the four necessary files and bind them to a complete transfer."""
    report = json.loads((capture / 'capture.json').read_text(encoding='utf-8'))
    if report['phase'] != 'capture_complete' or any(report[k] is not True for k in (
            'linux_diagnostic_execution_verified', 'protocol_transfer_complete', 'trace_received', 'trace_requested')):
        raise ValueError('Incomplete recovery trace')
    result = {}
    for name in ('runtime.dtb', 'iomem.txt', 'ram-trace.txt', 'meminfo.txt'):
        data = (capture / name).read_bytes()
        meta = report['files'][name]
        if len(data) != meta['size'] or hashlib.sha256(data).hexdigest() != meta['sha256']:
            raise ValueError(f'Input differs from capture manifest: {name}')
        result[name] = data
    return result


def audit(backups, capture):
    initial = packaged_inputs(*[(backups / name).read_bytes()
                                for name in ('recovery.bin', 'boot.bin', 'lk.bin', 'lk2.bin')])
    inputs = verified_inputs(capture)
    raw = inputs['runtime.dtb']
    tree = lk.parse_fdt(raw)
    compare_nodes(initial, tree)
    iomem = inputs['iomem.txt'].decode('ascii')
    trace = inputs['ram-trace.txt'].decode('ascii')
    meminfo = inputs['meminfo.txt'].decode('ascii')
    report = sparse.phone_report(raw, iomem, trace, meminfo)
    data = sparse.records(trace)
    ops = sparse.operations(data)
    observed = report['placement_observations']
    ranks, free, owners = lk.lk_layout(tree['/memory'])
    inventory = lk.inspect(raw, iomem, '\n'.join(data.values()), analyze_dynamic=True, replay=True)
    candidates = [(int(r['base'], 16), int(r['end_exclusive'], 16)) for r in inventory['candidate_ranges']]
    check_coverage(free, owners, candidates, lk.linux_ram(iomem), lk.board_requests(tree, ranks), observed, ops)
    return dict(scope='Private factory inputs and one Linux recovery trace, offline. No EDK2 pages added.',
                window=lk.describe([LOW])[0], window_kib=sparse.kib([LOW]),
                identical_tree_in_boot_recovery_and_both_lk=True,
                singular_lk_literal_only_in_fdt_strings=True, singular_kernel_literal=False,
                initial_ssmr_request_kib=256 * 1024, runtime_ssmr_request_kib=400 * 1024,
                observed_ssmr=observed[lk.CMA_NAME], dynamic_requests=len(observed),
                other_requests_reaching_window=0, trace_operations=len(ops),
                overlapping_non_add_operations=0, fully_in_lk_free_and_linux_ram=True,
                instance_validated_in_edk2=False, added_kib=0)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('backups', type=Path, help='Private folder of the original factory partition backups')
    parser.add_argument('capture', type=Path, help='Private recovery trace capture')
    args = parser.parse_args()
    print(json.dumps(audit(args.backups, args.capture), indent=2))
