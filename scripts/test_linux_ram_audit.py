# SPDX-License-Identifier: BSD-2-Clause
import json
from pathlib import Path
import unittest

import linux_ram_audit as audit
from test_ram_virt import model


MODEL = """LINUX AUDIT KIB N 102 X 00
EFI L 1486824 H 2734000
MEM 4024252 PRESENT 4360368
FIX 137420 S 409600 D 0
F 236 R 4 K 36864 M 8
RTC 1152 RTD 960 A 12 T 2
WB 4360368 C 65536 Z 65536
PRE 3798788 END 4113940
RES 51 ALLOC 10 GCD 91
AT 3145728 GAP 98304 E 8
BOOT 339584 R 332 I 3136
RESET IN 60 SECONDS"""


class AuditTests(unittest.TestCase):
    def test_complete(self):
        result, trace = audit.cross_check(MODEL.splitlines(), model('slot'))
        self.assertEqual(result['efi_total_kib'], 4220824)
        self.assertEqual(result['residual_kib'], 0)
        self.assertEqual(result['memtotal_kib'], 4024252)
        self.assertEqual(trace['sweep_low_kib'] + trace['sweep_high_kib'], 730900)

    def test_partial_or_wrong_profile(self):
        for screen in (MODEL[2:], MODEL[:-2], MODEL + '\nEXTRA', MODEL.replace('AUDIT', 'TYPES'),
                       MODEL.replace('X 00', 'X 04'), MODEL.replace('D 0', 'D 8'), MODEL.replace('N 102', 'N 0102'),
                       MODEL.replace('N 102', 'N 72'), MODEL.replace('R 332', 'R 332 ')):
            with self.subTest(screen=screen), self.assertRaises(ValueError):
                audit.accounting(screen.splitlines())

    def test_bad_totals(self):
        for bad, change in [('1486824', '1486820'), ('2734000', '2734004'), ('4024252', '4024256'),
                            ('409600', '409596'), ('K 36864', 'K 36860'), ('R 4 K', 'R 8 K'),
                            ('M 8', 'M 4'), ('RTC 1152', 'RTC 1156'), ('A 12', 'A 16'),
                            ('WB 4360368', 'WB 4360364'), ('T 2', 'T 1'), ('END 4113940', 'END 1'),
                            ('3798788', '4100000'), ('3145728', '1572864'), ('98304', '98296'),
                            ('ALLOC 10', 'ALLOC 9'), ('RES 51', 'RES 97'), ('GCD 91', 'GCD 0'),
                            ('R 332', 'R 336'), ('I 3136', 'I 0'), ('339584', '339583')]:
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                audit.accounting(MODEL.replace(bad, change).splitlines())

    def test_plausible_drift_requires_the_independent_trace(self):
        for before, after in [('GCD 91', 'GCD 92'), ('RES 51', 'RES 52'), ('ALLOC 10', 'ALLOC 11'),
                              ('T 2', 'T 3'), ('3798788', '3798792'), ('4113940', '4113900'),
                              ('RTC 1152 RTD 960', 'RTC 1088 RTD 1024')]:
            lines = MODEL.replace(before, after).splitlines()
            audit.accounting(lines)
            with self.subTest(before=before), self.assertRaises(ValueError):
                audit.cross_check(lines, model('slot'))
        with self.assertRaises(ValueError):
            audit.cross_check(MODEL.splitlines(), model('edge'))

    def test_physical_audit_v2(self):
        root = Path(__file__).resolve().parents[1] / 'evidence'
        report = json.loads((root / 'linux-audit-cph2205-2026-12-25.json').read_text())
        lines = (root / report['transcription']).read_text(encoding='ascii').splitlines()
        data = audit.accounting(lines)
        self.assertEqual(data, report['counters'])
        self.assertEqual((data['descriptors'], data['runtime_records']), (101, 9))
        self.assertEqual((data['resources'], data['allocations'], data['gcd']), (64, 37, 173))
        self.assertEqual((data['efi_total_kib'], data['memtotal_kib']), (4220824, 4024252))
        self.assertEqual(data['residual_kib'], 0)
        gap = data['present_kib'] - data['efi_total_kib']
        self.assertEqual(gap, sum(data[n + '_kib'] for n in ('fixed_wb', 'runtime_code', 'runtime_data', 'acpi')))
        self.assertEqual(report['accounting_kib'], {
            'fixed_plus_runtime_plus_acpi': gap, 'present_minus_efi': gap,
            'dxe_net_conventional': data['final_kib'] - data['before_kib'],
            'android_gap': 5746096 - data['memtotal_kib'],
        })
        previous = json.loads((root / 'linux-slot-cph2205-2026-12-24.json').read_text())
        keys = previous['counters'].keys() & data.keys()
        changes = {k: data[k] - previous['counters'][k] for k in keys if data[k] != previous['counters'][k]}
        self.assertEqual(report['physical_slot_comparison'], dict(compared=len(keys), differences=changes))
        self.assertEqual(changes, {'boot_reserved_kib': 4, 'initrd_freed_kib': 4})
        self.assertEqual(report['media_sha256']['INITRD.GZ'], audit.ARCHIVE)
        self.assertEqual(report['media_sha256']['LINUX.EFI'], previous['media_sha256']['LINUX.EFI'])
        self.assertEqual(report['restore'], previous['restore'])

    def test_published_virtual_screen(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/linux-ram-audit-2026-12-24.json'
        run = json.loads(path.read_text())
        self.assertEqual(run['sha256']['INITRD.GZ'], audit.ARCHIVE)
        self.assertEqual(audit.accounting(run['screen']), run['linux'])
        self.assertEqual(run['shutdown'], 'guest-reset')
        self.assertEqual(run['virtual_audit_minus_physical_slot']['efi_total_kib'], 0)
        self.assertIn('QEMU', run['scope'])


if __name__ == '__main__':
    unittest.main()
