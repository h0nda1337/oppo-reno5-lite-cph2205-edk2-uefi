# SPDX-License-Identifier: BSD-2-Clause
"""Reject mixed boots, reordered events and inconsistent duplicate IRQ data."""
import copy
import json
from pathlib import Path
import struct
import unittest

import inspect_emi_timeline as emi
from test_sspm_service import sample


def log(recovery=False):
    task = '(0)[1:swapper/0]'
    work = '(1)[23:kworker/1:1]'
    words = ['emi(0),off(%x),val(%x);' % (k, i) for i, k in enumerate(emi.OFFSETS)]
    lines = [task + 'emimpu_probe: module probe.', task + emi.SHAPE,
             '-(3)[0:swapper/3]emimpu_violation_irq: violation', *words,
             work + 'emimpu_dump_msg: call aee',
             work + 'AEE kernel exception: <drivers/memory/mediatek/emimpu.c:123> violation',
             *words, task + 'emimpu_ap_region_init: enable AP region']
    if recovery:
        return sample(True) + lines
    ticks = [400000, 400006, *([400018] * 4), 400087, *([400204] * 4), 800001]
    return sample() + ['[    0.%06d] ' % t + line for t, line in zip(ticks, lines, strict=True)]


class EmiTests(unittest.TestCase):
    def test_boot_modes(self):
        measured, triple = emi.chronology(log(), 0)
        self.assertEqual(triple, (0, 1, 2))
        self.assertEqual(measured['probe_to_irq_us'], 18)
        self.assertEqual(measured['irq_to_ap_message_us'], 399983)
        self.assertEqual(measured['service_to_irq_us'], 400018 - 300120)
        other, repeat = emi.chronology(log(True), 2)
        self.assertNotIn('probe_to_irq_us', other)
        self.assertEqual(repeat, triple)
        with self.assertRaises(ValueError):
            emi.chronology(log(True), 0)
        full = (Path(__file__).resolve().parents[1] / 'evidence' / 'emi-timeline-2026-12-24.json')
        data = json.loads(full.read_text(encoding='ascii'))
        self.assertEqual(data['recovery'], other)
        self.assertEqual([s['probe_to_irq_us'] for s in data['android']], [60, 60])
        self.assertTrue(data['same_three_words_across_logs'])
        self.assertFalse(data['owner_identified'] or data['dma_quiescence_proved'] or data['added_kib'])

    def test_conflicts(self):
        for rec in (False, True):
            lines = log(rec)
            for k in range(len(lines) - 12, len(lines)):
                with self.subTest(k=k, rec=rec), self.assertRaises(ValueError):
                    emi.chronology(lines[:k] + lines[k+1:], 2 * rec)
            for old, new in (('val(1);', 'val(f);'), ('off(1f0)', 'off(1fc)'), ('region_cnt(32)', 'region_cnt(16)'),
                             ('emi(0)', 'emi(1)'), ('kworker/1:1', 'kworker/1:0'), ('(3)[0:swapper/3]', '(3)[0:swapper/2]')):
                bad = '\n'.join(lines).replace(old, new, 1)
                with self.subTest(old=old, rec=rec), self.assertRaises(ValueError):
                    emi.chronology(bad.splitlines(), 2 * rec)
            for bad in (lines * 2, lines + ['MPU SSPM Share'], lines[:-2] + ['unexpected'] + lines[-2:]):
                with self.assertRaises(ValueError):
                    emi.chronology(bad, 2 * rec)
        with self.assertRaises(ValueError):
            emi.chronology('\n'.join(log()).replace('0.400018', '0.400016', 1).splitlines(), 0)

    def test_handoff(self):
        mp = dict(compatible=b'mediatek,mt6779-emimpu\0mediatek,common-emimpu\0',
                  reg=struct.pack('>QQ', 0x10226000, 4096), dump=struct.pack('>3I', *emi.OFFSETS),
                  ap_apc=bytes(64))
        mp.update({k: struct.pack('>I', n) for k, n in [('region_cnt', 32), ('domain_cnt', 16), ('addr_align', 16),
                                                         ('ap_region', 31), ('ctrl_intf', 1), ('mediatek,emi-reg', 2)]})
        ce = dict(compatible=b'mediatek,mt6779-emicen\0mediatek,common-emicen\0',
                  reg=struct.pack('>QQ', 0x10219000, 4096), phandle=struct.pack('>I', 2))
        initial = {emi.MPU: mp, emi.CENTRAL: ce}
        live = {k: v | emi.CHANGES[k] for k, v in initial.items()}
        emi.check_tree(initial, live)
        for node in live:
            for key in live[node]:
                bad = copy.deepcopy(live)
                bad[node][key] = bytes([bad[node][key][0] ^ 1]) + bad[node][key][1:]
                with self.subTest(node=node, prop=key), self.assertRaises(ValueError):
                    emi.check_tree(initial, bad)
        with self.assertRaises(ValueError):
            emi.check_tree(initial, live | {'/other': ce})
