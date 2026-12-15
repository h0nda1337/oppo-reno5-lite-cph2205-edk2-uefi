#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare CPH2205 SSMR feature metadata with historical kernel initialization."""
import argparse
import json
from pathlib import Path
import re
import struct

import inspect_lk_memory as lk
import inspect_second_rank as rank
import inspect_sparse_trace as trace
from inspect_sspm_layout import check_config

MIB = 1 << 20
FEATURE_NODE = '/memory-ssmr-features'
VIDEO = {'svp-region-based-size': 256 * MIB, 'wfd-size': 80 * MIB}
FEATURES = ('svp-region-based-size', 'prot-region-based-size', 'wfd-size', 'ta-elf-size',
            'ta-stack-heap-size', 'sdsp-firmware-size', 'sdsp-tee-sharedmem-size', '2d_fr-size', 'tui-size')
SCHEMES = ('svp_scheme', 'face_registration_scheme', 'face_payment_scheme', 'face_unlock_scheme', 'tui_scheme')
SYMBOLS = ('CMA', 'DMA_CMA', 'OF_RESERVED_MEM', 'MTK_TRUSTED_MEMORY_SUBSYSTEM',
           'MTK_SEC_VIDEO_PATH_SUPPORT', 'MTK_SSMR')
# Observed ARM64 kernel layout. No commands or addresses are taken from this table.
ENTRY = struct.Struct('<2x32s32s128x64s46xI36x')
SCHEME = struct.Struct('<32sQI4x')


def field(text):
    value, nul, suffix = text.partition(b'\0')
    if not nul or any(suffix):
        raise ValueError('Invalid name in feature table')
    return value.decode('ascii')


def read_features(kernel):
    """Check all nine feature flags and five masks, including the disabled entries."""
    anchor = FEATURES[0].encode() + b'\0'
    if kernel.count(anchor) != 1:
        raise ValueError('Expected one stock feature table')
    start = kernel.index(anchor) - 2
    boundary = start + len(FEATURES) * ENTRY.size
    end = boundary + len(SCHEMES) * SCHEME.size
    if start < 0 or start % 8 or end > len(kernel):
        raise ValueError('Misaligned or truncated feature table')
    masks = (1, 14, 1, 14, 14, 8, 14, 14, 16)
    active = {}
    for expected, mask, row in zip(FEATURES, masks, ENTRY.iter_unpack(kernel[start:boundary]), strict=True):
        prop, name, flag, bits = row
        enabled = expected in VIDEO
        if (field(prop) != expected or field(flag) != ('on' if enabled else 'off') or bits != mask):
            raise ValueError('Unexpected SSMR feature selection')
        if enabled:
            active[field(name)] = expected
    if active != {'svp': FEATURES[0], 'wfd': FEATURES[2]}:
        raise ValueError('Inconsistent feature bindings')
    for i, (name, count, mask) in enumerate(SCHEME.iter_unpack(kernel[boundary:end])):
        if field(name) != SCHEMES[i] or count or mask != 1 << i:
            raise ValueError('Unexpected scenario table')
    return active


def video_profile(tree):
    properties = tree[FEATURE_NODE]
    if (set(properties) != {'compatible', 'phandle', *VIDEO} or
            properties['compatible'] != b'mediatek,memory-ssmr-features\0' or
            any(properties[name] != struct.pack('>Q', value) for name, value in VIDEO.items())):
        raise ValueError('Wrong SVP or WFD size')
    for path, node in tree.items():
        if ((path != FEATURE_NODE and path.split('/')[-1].split('@')[0] == FEATURE_NODE[1:]) or
                b'mediatek,memory-svp' in node.get('compatible', b'').split(b'\0')):
            raise ValueError('Ambiguous feature node or static SVP memory')
    return {key: int.from_bytes(properties[key], 'big') for key in VIDEO}


def expected_messages(sizes, active, region):
    """Only the driver messages below are compared; never export the raw log."""
    messages = ['SSPM is ready to service IPI', 'SSPM platform service is ready',
                'boot_with_console: boot_mode = 0']
    requests = ['memory_ssmr driver probe done']
    requests += [f'setup_feature_size, {k}: {sizes.get(k, 0):#018x}' for k in FEATURES]
    requests += [f'finalize_scenario_size, {k}: {(sum(sizes.values()) if i == 0 else 0):#018x}'
                 for i, k in enumerate(SCHEMES)]
    requests.append('get_svp_memory_info, svp no use static reserved memory')
    requests += [f'memory_ssmr_init_feature: {name} is enable with size: {sizes[key]:#018x}'
                 for name, key in active.items()]
    requests.append(f'resource base={region[0]:#018x}, size={region[1] - region[0]:#018x}')
    messages += ['memory-ssmr: ' + row for row in requests]
    messages.append('trusted_mem ssmr: assigned reserved memory node ' + lk.CMA_NAME)
    return messages


def check_log(log, expected):
    pattern = re.compile(r'^\[\s*(\d+)\.(\d{6})\] \(\d+\)\[1:swapper/0\](.+)$')
    matched = []
    previous = -1
    for line in log.splitlines():
        if not any(marker in line for marker in ('memory-ssmr:', 'trusted_mem ssmr:', 'boot_with_console: boot_mode',
                                                 'SSPM is ready to service IPI', 'SSPM platform service is ready')):
            continue
        event = pattern.fullmatch(line)
        if not event:
            raise ValueError('Unrecognized or partial platform log')
        timestamp = int(event[1]) * 1000000 + int(event[2])
        if timestamp <= previous:
            raise ValueError('Unordered or repeated platform messages')
        previous = timestamp
        matched.append(event[3])
    if matched != expected:
        raise ValueError('Incomplete or incompatible SSMR initialization evidence')


def audit(backups, capture, logs):
    initial, kernel = rank.factory_inputs(*[(backups / name).read_bytes()
                                           for name in ('recovery.bin', 'boot.bin', 'lk.bin', 'lk2.bin')])
    check_config(kernel, {key: 'y' for key in SYMBOLS})
    active = read_features(kernel)
    data = rank.verified_inputs(capture)
    tree = lk.parse_fdt(data['runtime.dtb'])
    rank.compare_nodes(initial, tree)
    sizes = video_profile(tree)
    if sizes != video_profile(initial):
        raise ValueError('Different packaged and recovery feature sizes')
    report = trace.phone_report(data['runtime.dtb'], data['iomem.txt'].decode('ascii'),
                                data['ram-trace.txt'].decode('ascii'), data['meminfo.txt'].decode('ascii'))
    region = tuple(int(report['ssmr'][key], 16) for key in ('base', 'end_exclusive'))
    if region != rank.HIGH or region[1] - region[0] != report['CmaTotal'] * 1024:
        raise ValueError('Unexpected SSMR location or size')
    expected = expected_messages(sizes, active, region)
    if not logs or len({p.resolve() for p in logs}) != len(logs):
        raise ValueError('Pass at least one distinct historical log')
    for path in logs:
        check_log(path.read_bytes().decode('ascii', 'replace'), expected)
    return dict(scope='Stock image metadata, historical Android init logs and separate recovery capture.',
                boot_mode_of_logs=0, files_checked=len(logs), messages_per_log=len(expected),
                sspm_platform_ready_message=True, feature_entries=len(FEATURES), schemes=len(SCHEMES),
                configured_kib={name: sizes[key] // 1024 for name, key in active.items()},
                video_scenario_kib=sum(sizes.values()) // 1024, shared_pool_kib=report['CmaTotal'],
                unassigned_by_scenario_kib=report['CmaTotal'] - sum(sizes.values()) // 1024,
                observed_pool=report['ssmr'], observed_checkout_and_return=False, added_kib=0)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('backups', type=Path)
    parser.add_argument('capture', type=Path)
    parser.add_argument('logs', type=Path, nargs='+')
    args = parser.parse_args()
    print(json.dumps(audit(args.backups, args.capture, args.logs), indent=2))
