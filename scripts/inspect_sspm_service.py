#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Correlate historical MT6779 SSPM readiness markers without exporting logs."""
import argparse
import json
from pathlib import Path
import re
import struct

import inspect_dsp_memory as dsp
import inspect_lk_memory as lk
import inspect_second_rank as rank
import inspect_sspm_layout as layout

CONFIG = {'MTK_EMI': 'y', 'MTK_EMI_LEGACY': None, 'MTK_EMI_MPU': None,
          'MTK_TINYSYS_SSPM_PLT_SUPPORT': None}
LINK = 'platform 10400000.sspm: Linked as a consumer to 10001000.clock-reset-controller'
EVENTS = ('[SSPM] mt6779-sspm irq=28, cfgreg=0x(____ptrval____)',
          '[SSPM] mt6779-sspm_probe Done.', '[SSPM] mt6779-sspm_module_init.',
          'SSPM is ready to service IPI', 'SSPM platform service is ready')
MODE = 'boot_with_console: boot_mode = '
SELECT = re.compile(r'10400000\.sspm: Linked|\[SSPM\]|mt6779-sspm|SSPM is ready|SSPM platform|'
                    r'SSPM:|logger IPI|MPU SSPM Share|boot_with_console:|SSPM timesync init fail',
                    re.IGNORECASE)
TASK = re.compile(r'\(([0-7])\)\[1:swapper/0\](.*)')
TIME = re.compile(r'\[\s*(\d{1,3})\.(\d{6})\] (.*)')


def service(lines, mode):
    """Require a single continuous probe and explicit boot mode in one log segment."""
    if mode not in (0, 2):
        raise ValueError('Unsupported boot mode')
    messages, rows, times, cores = [], [], [], []
    for i, line in enumerate(lines):
        if not SELECT.search(line):
            continue
        if mode == 0:
            stamp = TIME.fullmatch(line)
            if not stamp:
                raise ValueError('Missing time in Android log')
            tick = int(stamp[1]) * 1000000 + int(stamp[2])
            if times and tick <= times[-1]:
                raise ValueError('Ambiguous timestamp order')
            times.append(tick)
            line = stamp[3]
        elif line.startswith('f (') and line.endswith(MODE + '2'):
            # The extracted recovery strings retain a byte before this one row.
            line = line[2:]
        task = TASK.fullmatch(line)
        if not task:
            raise ValueError('Missing kernel task prefix')
        rows.append(i)
        cores.append(task[1])
        messages.append(task[2])
    link = LINK + ('SUBSYSTEM=platform' if mode == 2 else '')
    if (messages != [link, *EVENTS, MODE + str(mode)] or
            rows[1:-1] != list(range(rows[1], rows[1] + len(EVENTS))) or len(set(cores[1:-1])) != 1):
        raise ValueError('Ambiguous or incomplete SSPM service sequence')
    result = dict(boot_mode=mode, continuous_probe_messages=len(EVENTS), ipi_ready=True,
                  platform_ready=True, raw_ack_observed=False, share_address_in_sequence=False,
                  mpu_programming_confirmed=False)
    if mode == 0:
        result.update(ipi_ready_us=times[-3], platform_ready_us=times[-2],
                      between_messages_us=times[-2] - times[-3])
    else:
        handoffs = [i for i, line in enumerate(lines) if 'booting linux @' in line]
        if (lines[0] != '[0] welcome to lk' or len(handoffs) != 1 or handoffs[0] >= rows[0]):
            raise ValueError('Missing LK handoff before the recovery service markers')
    return result


def check_recovery(log, compact, iomem, other_tree):
    # The smaller initrd belongs to the original recovery trace. The later
    # memblock capture supplies a separate placement, never a same-boot address.
    tree = dsp.parse_recovery_fdt(compact)
    layout.check_nodes(tree)
    if any(tree[k] != other_tree[k] for k in (layout.DEVICE, layout.SHARE)):
        raise ValueError('SSPM resources changed between captures')
    dsp.inspect(compact, iomem, log)
    blocks = [block for block in dsp.sequences(log) if any(SELECT.search(row) for row in block)]
    if len(blocks) != 1:
        raise ValueError('Missing or mixed recovery logs')
    _, _, owners = lk.lk_layout(tree['/memory'])
    if not lk.sspm_firmware_matches(tree, owners):
        raise ValueError('Unexpected fixed owner')
    ramdisk = tuple(int.from_bytes(tree['/chosen']['linux,initrd-' + bound], 'big')
                    for bound in ('start', 'end'))
    dsp.check_runs('\n'.join(blocks[0]), lk.final_lk_owners(tree, owners), ramdisk)
    return service(blocks[0], 2)


def audit(backups, capture, compact, recovery_log, android_logs):
    initial, kernel = rank.factory_inputs(*[(backups / name).read_bytes()
                                             for name in ('recovery.bin', 'boot.bin', 'lk.bin', 'lk2.bin')])
    inputs = rank.verified_inputs(capture)
    placement = layout.audit_inputs(initial, kernel, inputs)
    layout.check_config(kernel, CONFIG)
    markers = (b'MPU SSPM Share region', b'SSPM is ready to service IPI', b'mt6779-sspm_probe Done',
               b'logger IPI fail', b'IPI Init Failed', b'Platform Init Failed')
    if any(kernel.count(needle) != 1 for needle in markers):
        raise ValueError('Missing or ambiguous MT6779 kernel markers')
    current = lk.parse_fdt(inputs['runtime.dtb'])
    recovery = check_recovery(recovery_log.read_text(encoding='utf-8-sig'), (compact / 'runtime.dtb').read_bytes(),
                              (compact / 'iomem.txt').read_text(encoding='utf-8-sig'), current)
    android = [service(p.read_bytes().decode('ascii', 'replace').splitlines(), 0) for p in android_logs]
    if len({r['ipi_ready_us'] for r in android}) != len(android) or len(android) != 2:
        raise ValueError('Expected distinct Android observations')
    return dict(scope='Historical logs from two failed Android starts and a separate recovery segment. '
                      'No proof of pre-OS DMA isolation or live addresses.',
                reference_config=CONFIG, checked_additional_kernel_markers=len(markers),
                recovery=recovery, android=sorted(android, key=lambda r: r['ipi_ready_us']),
                separate_trace_shared_kib=placement['shared_kib'],
                first_block_bytes=placement['table_sizes_bytes']['SSPM'], added_kib=0)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('backups', 'capture', 'compact', 'recovery_log'):
        parser.add_argument(name, type=Path)
    parser.add_argument('android_logs', nargs=2, type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(audit(**vars(args)), indent=2))
    except (OSError, ValueError, IndexError, KeyError, struct.error):
        parser.exit(1, 'Incomplete or inconsistent SSPM service evidence\n')
