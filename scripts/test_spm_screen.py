# SPDX-License-Identifier: BSD-2-Clause
"""Cross-check the four synthetic SEC cases and reject miscopied panels."""
import json
from pathlib import Path
import unittest

import inspect_spm_screen as panel
import run_spm_machine as vm

RECORD = Path(__file__).resolve().parents[1] / 'evidence/spm-machine-2026-12-26.json'
STEADY = """LK SPM N 257 HZ 128 LATE 0
R13 80000840 80000840
Q0  00000000 00000000
Q1  00000000 00000000
Q2  00000000 00000000
Q3  00000000 00000000
CLK 257 APS 0 STATE 257
WAKE 0 BOX 0 CHG 0
DSP 0 SCP 0 CONN 0 MD 0
ISO 00 AND 00 CHG 00 BAD 0
LOW KIB 509568 ADDED 0
RESET IN 60 SECONDS""".splitlines()
PULSE = [STEADY[0], 'R13 800008C0 80000000', 'Q0  00080004 00000000',
         'Q1  00000808 00000000', 'Q2  00080000 00000000', 'Q3  01000000 00000000',
         'CLK 255 APS 2 STATE 255', 'WAKE 128 BOX 128 CHG 256',
         'DSP 128 SCP 128 CONN 128 MD 128', 'ISO 10 AND 00 CHG 10 BAD 0', *STEADY[10:]]
BAD = [*STEADY[:3], 'Q1  00000FFF 00000000', *STEADY[4:7], 'WAKE 0 BOX 0 CHG 2',
       'DSP 1 SCP 1 CONN 0 MD 0', 'ISO 00 AND 00 CHG 00 BAD 1', *STEADY[10:]]
LOG = 'SPM-MODEL 3341 3'


class ProbeTests(unittest.TestCase):
    def test_synthetic_record(self):
        known = json.loads(RECORD.read_text())
        self.assertEqual(known['inputs']['register_model'], vm.build.sha(vm.build.TEMPLATE / 'oppo-spm.inc'))
        self.assertEqual(known['inputs']['qemu_source'], vm.build.PIN)
        self.assertEqual(known['inputs']['synthetic_tree'], vm.vm.checks.DT)
        self.assertEqual(known['inputs']['entry_el1'], vm.tables.ENTRY_SHA)
        rows = dict(steady=STEADY, pulse=PULSE, bad=BAD, reject=vm.NEGATIVE)
        expected = {}
        for name, el in vm.CASES:
            log = LOG if name != 'reject' else 'SPM-MODEL 0 3'
            expected[name] = dict(entry_el=el, exit='guest-reset', **vm.check(name, rows[name], log))
        self.assertEqual(known['cases'], expected)

    def test_cph2205_panel(self):
        path = RECORD.with_name('lk-spm-cph2205-2026-12-26.json')
        actual = json.loads(path.read_text())
        raw = path.with_suffix('.txt')
        self.assertEqual(actual['transcription'], raw.name)
        self.assertEqual(actual['fd_sha256'], json.loads(RECORD.read_text())['inputs']['native_fd'])
        sample = panel.report(raw.read_text().splitlines())
        self.assertEqual(sample, actual['measured'])
        self.assertEqual((sample['late_samples'], sample['invalid_samples'], sample['changed_steps']), (0, 0, 0))
        self.assertEqual(sample['masks']['R13'], dict(any='0x80000800', all='0x80000800'))
        self.assertTrue(all(v == dict(any='0x00000000', all='0x00000000')
                            for k, v in sample['masks'].items() if k.startswith('Q')))
        self.assertEqual(sample['nonzero_samples'], {k: 257 if k == 'sspm_state' else 0 for k in panel.GROUPS})
        old = json.loads(RECORD.with_name('lk-isolation-cph2205-2026-12-24.json').read_text())['measured']
        fault = old['fault_mask']
        self.assertEqual(sample['isolation'], dict(fault_any=fault, fault_all=fault, changed_words='0x00'))
        self.assertEqual(sample['lk_block_kib'], old['low_kib'][6])
        self.assertEqual(sample['mapped_or_tested_kib'], 0)
        restore = actual['restore']
        self.assertTrue(restore['stock_recovery_write_acknowledged'] and restore['android_boot_completed'])
        self.assertFalse(restore['partition_readback'])
        self.assertEqual(restore['sd_files_written'], 0)
        self.assertTrue(20 <= restore['battery_percent'] <= 100)

    def test_rejections(self):
        for i in range(12):
            with self.assertRaises(ValueError):
                panel.report(STEADY[:i] + STEADY[i+1:])
        for i, old, new in ((0, '257', '256'), (0, '128', '127'), (0, 'LATE 0', 'LATE 258'),
                            (1, '80000840', '80000841'), (2, '00000000', '00100000'),
                            (4, '00000000', '00002000'), (5, '00000000', '02000000'),
                            (6, 'CLK 257', 'CLK 256'), (7, 'BOX 0', 'BOX 1'),
                            (7, 'CHG 0', 'CHG 1'), (8, 'DSP 0', 'DSP 1'), (9, 'BAD 0', 'BAD 1'),
                            (9, 'ISO 00', 'ISO 10'), (9, 'AND 00', 'AND 01'), (10, 'ADDED 0', 'ADDED 4'),
                            (10, '509568', '509564'), (11, '60', '61')):
            bad = STEADY.copy()
            bad[i] = bad[i].replace(old, new, 1)
            with self.subTest(line=bad[i]), self.assertRaises(ValueError):
                panel.report(bad)
        with self.assertRaises(ValueError):
            panel.report([*PULSE[:7], 'WAKE 128 BOX 128 CHG 257', *PULSE[8:]])
        with self.assertRaises(ValueError):
            panel.report([*BAD[:7], 'WAKE 0 BOX 0 CHG 5', *BAD[8:]])
        with self.assertRaises(ValueError):
            panel.report([*STEADY[:2], 'Q0  00000000 00000001', *STEADY[3:]])

    def test_population_and_bit_changes(self):
        lines = STEADY.copy()
        lines[4] = 'Q2  00010000 00000000'
        lines[7] = 'WAKE 1 BOX 0 CHG 2'
        self.assertEqual(panel.report(lines)['changed_steps'], 2)
        lines[7] = 'WAKE 1 BOX 0 CHG 3'
        with self.assertRaises(ValueError):
            panel.report(lines)
        lines[7] = 'WAKE 257 BOX 0 CHG 256'
        with self.assertRaises(ValueError):
            panel.report(lines)
        # Two different bits can alternate while the group stays active.
        lines[4] = 'Q2  00030000 00000000'
        self.assertEqual(panel.report(lines)['nonzero_samples']['sspm_wake'], 257)
        lines = STEADY.copy()
        lines[1] = 'R13 80002840 80000840'
        lines[7] = 'WAKE 0 BOX 0 CHG 256'
        self.assertEqual(panel.report(lines)['changed_steps'], 256)

    def test_faults_and_timing_do_not_allow_pages(self):
        lines = [STEADY[0][:-1] + '133', *STEADY[1:9], 'ISO 70 AND 70 CHG 00 BAD 0', *STEADY[10:]]
        result = panel.report(lines)
        self.assertEqual((result['late_samples'], result['mapped_or_tested_kib']), (133, 0))
        self.assertEqual(result['isolation']['fault_all'], '0x70')
        self.assertEqual(panel.report(BAD)['invalid_samples'], 1)
        with self.assertRaises(ValueError):
            vm.check('steady', [lines[0], *STEADY[1:]], LOG)

    def test_separate_models(self):
        with self.assertRaisesRegex(ValueError, 'INTID'):
            vm.build.build(None, None, 1, spm=True, phone_intids=True)

    def test_strict_model(self):
        different = [*PULSE[:2], 'Q0  00080008 00000000', *PULSE[3:]]
        self.assertEqual(panel.report(PULSE)['nonzero_samples'], panel.report(different)['nonzero_samples'])
        for name, lines, log in (('pulse', different, LOG), ('steady', PULSE, LOG),
                                 ('steady', STEADY, LOG + '\nwrite'), ('bad', BAD, 'SPM-MODEL 3340 3'),
                                 ('reject', vm.NEGATIVE, LOG), ('steady', STEADY, 'SPM-MODEL 3341 2'),
                                 ('reject', STEADY, 'SPM-MODEL 0 3'), ('unknown', STEADY, LOG)):
            with self.assertRaises(ValueError):
                vm.check(name, lines, log)
        with self.assertRaises(ValueError):
            vm.read_panel(b'', {})
