#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare SSPM ownership metadata in factory inputs with a private recovery trace."""
import argparse
import json
from pathlib import Path
import struct
import zlib

import inspect_lk_memory as lk
import inspect_second_rank as rank
import inspect_sparse_trace as sparse

SHARE = '/reserved-memory/' + lk.SSPM_NAME
DEVICE = '/soc/sspm@10400000'
FIXED = (0x7fac0000, 0x7fbc0000)
OBSERVED = (0x9faf0000, 0xa0000000)
SIZES = (0x100100, 0x300, 0xc00, 0x1800, 0x1000, 0x1800, 0x400000, 0x9000)
IDS = ('SSPM', 'PWRAP', 'PMIC', 'UPD', 'QOS', 'SWPM', 'MET', 'SMI')
COMPATIBLE = b'mediatek,reserve-memory-sspm_share\0'
DEVICE_ID = b'mediatek,mt6779-sspm\0'
MARKERS = (COMPATIBLE, b'mt6779-sspm_module_init', b'SSPM platform service is ready',
           b'logger IPI init fail')
CONFIG = dict(MTK_PLATFORM='"mt6779"', OF_RESERVED_MEM='y', MTK_TINYSYS_SSPM_SUPPORT='y',
              MTK_TINYSYS_SSPM_VERSION='""', MTK_TINYSYS_SSPM_V2=None, MTK_TINYSYS_SSPM_V3=None,
              MTK_GMO_RAM_OPTIMIZE=None, MTK_MET_MEM_ALLOC=None)


def check_config(kernel, symbols=CONFIG):
    """Check the selected layout against the actual kernel's embedded configuration."""
    start, end = b'IKCFG_ST', b'IKCFG_ED'
    if kernel.count(start) != 1 or kernel.count(end) != 1 or kernel.index(end) <= kernel.index(start):
        raise ValueError('Expected a unique embedded kernel config')
    compressed = kernel.partition(start)[2].partition(end)[0]
    stream = zlib.decompressobj(31)
    try:
        raw = stream.decompress(compressed, 1 << 20)
    except zlib.error as exc:
        raise ValueError('Corrupt embedded configuration') from exc
    if not stream.eof or stream.unused_data or stream.unconsumed_tail or b'\0' in raw:
        raise ValueError('Malformed or oversized embedded configuration')
    lines = raw.decode('ascii').splitlines()
    for name, expected in symbols.items():
        symbol = 'CONFIG_' + name
        entries = [line for line in lines if line.startswith((symbol + '=', '# ' + symbol + ' '))]
        if entries != [f'# {symbol} is not set' if expected is None else f'{symbol}={expected}']:
            raise ValueError('Unexpected configuration for ' + symbol)


def check_kernel(kernel):
    check_config(kernel)
    # The MT6779 reference uses one 32-bit ID, padding, two initially
    # zero address slots and a 64-bit byte count per ARM64 entry.
    pattern = b''.join(struct.pack('<I4xQQQ', i, 0, 0, size) for i, size in enumerate(SIZES))
    if (any(kernel.count(marker) != 1 for marker in MARKERS) or
            kernel.count(pattern) != 1 or kernel.index(pattern) % 8):
        raise ValueError('Missing or ambiguous shared-memory table or driver strings')


def check_nodes(tree):
    """Keep the size request distinct from the fixed, early firmware owner."""
    for name, compat in ((SHARE, COMPATIBLE), (DEVICE, DEVICE_ID)):
        hits = [key for key, props in tree.items() if compat[:-1] in props.get('compatible', b'').split(b'\0')]
        if (hits != [name] or tree[name].get('compatible') != compat or
                tree[name].get('status') not in (None, b'okay\0', b'ok\0')):
            raise ValueError('Missing, disabled or duplicated SSPM node')
    if (tree['/soc'].get('status') not in (None, b'ok\0', b'okay\0') or
            tree[SHARE] != {'compatible': COMPATIBLE, 'status': b'okay\0', 'no-map': b'',
                            'size': struct.pack('>Q', OBSERVED[1] - OBSERVED[0]),
                            'alignment': struct.pack('>Q', 0x10000),
                            'alloc-ranges': struct.pack('>QQ', 0x40000000, 0x60000000)}):
        raise ValueError('Unexpected shared-memory allocation profile')


def check_span(free, owners, placement, ops):
    """Check the unique memblock operation, not just a simulated placement."""
    span = tuple(int(placement[k], 16) for k in ('base', 'end_exclusive'))
    if (span != OBSERVED or placement['operation'] != 'remove' or
            lk.subtract([span], free) or lk.intersect([span], owners) or owners.count(FIXED) != 1):
        raise ValueError('SSPM coverage or ownership mismatch')
    hits = [(seq, op, interval, caller) for seq, (op, interval, caller) in ops.items()
            if lk.intersect([interval], [span])]
    if hits != [(placement['sequence'], 'remove', span, sparse.DYNAMIC)]:
        raise ValueError('Missing or conflicting SSPM operation')


def audit(backups, capture):
    initial, image = rank.factory_inputs(*[(backups / name).read_bytes()
                                          for name in ('recovery.bin', 'boot.bin', 'lk.bin', 'lk2.bin')])
    return audit_inputs(initial, image, rank.verified_inputs(capture))


def audit_inputs(initial, image, inputs):
    check_kernel(image)
    raw = inputs['runtime.dtb']
    trace = inputs['ram-trace.txt'].decode('ascii')
    tree = lk.parse_fdt(raw)
    rank.compare_nodes(initial, tree)
    check_nodes(initial)
    check_nodes(tree)
    _, free, owners = lk.lk_layout(tree['/memory'])
    if not lk.sspm_firmware_matches(tree, owners) or initial[DEVICE] != tree[DEVICE]:
        raise ValueError('Fixed SSPM owner or factory device mismatch')
    report = sparse.phone_report(raw, inputs['iomem.txt'].decode('ascii'), trace,
                                 inputs['meminfo.txt'].decode('ascii'))
    placement = report['placement_observations'][lk.SSPM_NAME]
    check_span(free, owners, placement, sparse.operations(sparse.records(trace)))
    return dict(scope='Offline factory metadata and recovery trace. No inference of live firmware inactivity.',
                fixed_owner=lk.describe([FIXED])[0], fixed_kib=sparse.kib([FIXED]),
                shared_allocation=placement, shared_kib=sparse.kib([OBSERVED]),
                shared_alignment_kib=64, identical_boot_and_recovery_kernel=True,
                embedded_config_matches=True, driver_markers=len(MARKERS), table_matches=1,
                table_sizes_bytes=dict(zip(IDS, SIZES)), table_total_bytes=sum(SIZES),
                padding_bytes=OBSERVED[1] - OBSERVED[0] - sum(SIZES),
                firmware_ack_observed=False, added_kib=0)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('backups', type=Path)
    parser.add_argument('capture', type=Path)
    args = parser.parse_args()
    print(json.dumps(audit(args.backups, args.capture), indent=2))
