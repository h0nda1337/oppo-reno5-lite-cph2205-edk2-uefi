#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Order historical SSPM and EMI driver messages without inferring pre-OS DMA ownership."""
import argparse
import json
from pathlib import Path
import re
import struct

import inspect_dsp_memory as dsp
import inspect_lk_memory as lk
import inspect_second_rank as rank
import inspect_sspm_service as service

MPU = '/soc/emimpu@10226000'
CENTRAL = '/soc/emicen@10219000'
OFFSETS = (0x1f0, 0x1f8, 0x1fc)
CHANGES = {MPU: dict(dram_start=struct.pack('>Q', 0x40000000), dram_end=struct.pack('>Q', 0x1bfffffff)),
           CENTRAL: dict(ch_cnt=struct.pack('>I', 2), rk_cnt=struct.pack('>I', 2),
                         rk_size=struct.pack('>QQ', 0x80000000, 0x100000000))}
SELECT = re.compile(r'emimpu|emi\(|MPU SSPM Share|SSPM platform service is ready|boot_with_console:', re.I)
ROW = re.compile(r'emi\(0\),off\(([0-9a-f]+)\),val\(([0-9a-f]{1,8})\);')
INIT = r'\([0-7]\)\[1:swapper/0\]'
WORK = r'\([0-7]\)\[\d+:kworker/[0-7]:\d+\]'
SHAPE = ('emimpu_probe: region_cnt(32),domain_cnt(16),addr_align(16),'
         'dram_start(40000000),dram_end(1bfffffff),ctrl_intf(1)')


def check_tree(initial, tree):
    for node, fields in CHANGES.items():
        if (fields.keys() & initial[node].keys() or tree[node] != initial[node] | fields or
                tree[node].get('status') not in (None, b'ok\0', b'okay\0')):
            raise ValueError('Unexpected EMI handoff')
    m, center = tree[MPU], tree[CENTRAL]
    key = center['phandle']
    if (len(key) != 4 or key in (bytes(4), b'\xff' * 4) or m['mediatek,emi-reg'] != key or
            [name for name, props in tree.items() if props.get('phandle') == key] != [CENTRAL] or
            center['compatible'] != b'mediatek,mt6779-emicen\0mediatek,common-emicen\0' or
            m['compatible'] != b'mediatek,mt6779-emimpu\0mediatek,common-emimpu\0' or
            struct.unpack('>QQ', center['reg']) != (0x10219000, 4096) or
            struct.unpack('>QQ', m['reg']) != (0x10226000, 4096) or
            struct.unpack('>3I', m['dump']) != OFFSETS or
            tuple(struct.unpack('>I', m[k])[0] for k in ('region_cnt', 'domain_cnt', 'addr_align',
                                                         'ap_region', 'ctrl_intf')) != (32, 16, 16, 31, 1) or
            len(m['ap_apc']) != 16 * 4):
        raise ValueError('Unexpected EMI topology')


def chronology(lines, mode):
    ready = service.service(lines, mode)
    messages, times, rows = [], [], []
    for i, line in enumerate(lines):
        if not SELECT.search(line):
            continue
        if mode == 0:
            stamp = service.TIME.fullmatch(line)
            if not stamp:
                raise ValueError('Missing Android time')
            times.append(int(stamp[1]) * 1000000 + int(stamp[2]))
            line = stamp[3]
        elif line.startswith('f (') and line.endswith(service.MODE + '2'):
            line = line[2:]
        elif line == 'emi(0),off(1fc),val(0);7':
            # The extracted recovery fragment has an extra byte. Require
            # an exact, clean second copy of every word in the later report.
            if len(messages) != 7:
                raise ValueError('Unexpected suffix position')
            line = line[:-1]
        elif line.endswith('enable AP region>k'):
            line = line[:-2]
        rows.append(i)
        messages.append(line)
    patterns = {0: INIT + service.EVENTS[-1], 1: INIT + service.MODE + str(mode),
                2: INIT + r'emimpu_probe: module probe\.', 3: INIT + re.escape(SHAPE),
                4: r'-\(([0-7])\)\[0:swapper/\1\]emimpu_violation_irq: violation',
                8: WORK + 'emimpu_dump_msg: call aee',
                9: WORK + r'AEE kernel exception: <drivers/memory/mediatek/emimpu\.c:[0-9]+> violation',
                13: INIT + 'emimpu_ap_region_init: enable AP region'}
    if (len(messages) != 14 or any(not re.fullmatch(p, messages[i]) for i, p in patterns.items()) or
            any(rows[n:n+4] != list(range(rows[n], rows[n] + 4)) for n in (4, 9)) or
            messages[8].split(']')[0] != messages[9].split(']')[0]):
        raise ValueError('Unrecognized EMI timeline')
    words = []
    for start in (5, 10):
        triple = [ROW.fullmatch(row) for row in messages[start:start+3]]
        if not all(triple) or tuple(int(row[1], 16) for row in triple) != OFFSETS:
            raise ValueError('Missing or disordered EMI words')
        words.append(tuple(int(row[2], 16) for row in triple))
    if words[0] != words[1] or not any(words[0]):
        raise ValueError('Conflicting report')
    report = dict(boot_mode=mode, irq_reports=1, same_words_in_worker=True, service_before_irq=True,
                  irq_before_ap_message=True)
    if mode == 0:
        if (times[0] != ready['platform_ready_us'] or times != sorted(times) or
                not times[0] < times[1] < times[2] < times[3] < times[4] < times[8] < times[9] < times[13] or
                any(len(set(times[n:n+4])) != 1 for n in (4, 9))):
            raise ValueError('Ambiguous EMI time')
        report.update(service_to_irq_us=times[4] - times[0], probe_to_irq_us=times[4] - times[2],
                      irq_to_ap_message_us=times[13] - times[4])
    return report, words[0]


def audit(backups, capture, compact, recovery_log, android_logs):
    # Require the same LK, board, kernel, configuration and driver evidence
    # as the separate readiness study, before interpreting the later messages.
    service.audit(backups, capture, compact, recovery_log, android_logs)
    initial, kernel = rank.factory_inputs(*[(backups / f).read_bytes()
                                             for f in ('recovery.bin', 'boot.bin', 'lk.bin', 'lk2.bin')])
    markers = (b'enable AP region', b'emimpu_probe', b'emimpu_ap_region_init', b'emimpu_violation_irq',
               b'emimpu_dump_msg', b'no ap_region')
    if any(kernel.count(marker) != 1 for marker in markers):
        raise ValueError('Missing or ambiguous driver marker')
    for raw in ((compact / 'runtime.dtb').read_bytes(), rank.verified_inputs(capture)['runtime.dtb']):
        check_tree(initial, lk.parse_fdt(raw))
    blocks = [lines for lines in dsp.sequences(recovery_log.read_text(encoding='utf-8-sig'))
              if any(service.SELECT.search(line) for line in lines)]
    if len(blocks) != 1:
        raise ValueError('Mixed recovery logs')
    recovery, words = chronology(blocks[0], 2)
    android = [chronology(f.read_bytes().decode('ascii', 'replace').splitlines(), 0) for f in android_logs]
    if any(s != words for r, s in android):
        raise ValueError('Different EMI report words')
    return dict(scope='Archived factory-kernel messages. Two failed Android starts and a recovery segment. '
                      'No live EDK2 status or event attribution.',
                checked_kernel_markers=len(markers), runtime_trees=2, regions=32, domains=16,
                recovery=recovery, android=sorted([r for r, s in android], key=lambda r: r['service_to_irq_us']),
                same_three_words_across_logs=True, owner_identified=False, dma_quiescence_proved=False,
                added_kib=0)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('backups', 'capture', 'compact', 'recovery_log'):
        parser.add_argument(name, type=Path)
    parser.add_argument('android_logs', nargs=2, type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(audit(**vars(args)), indent=2))
    except (OSError, ValueError, IndexError, KeyError, struct.error):
        parser.exit(1, 'Incomplete or inconsistent historical EMI observations\n')
