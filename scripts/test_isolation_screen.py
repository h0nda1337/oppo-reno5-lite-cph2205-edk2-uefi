# SPDX-License-Identifier: BSD-2-Clause
"""Physical SEC transcription and synthetic isolation reports for CPH2205."""
import json
from pathlib import Path
import unittest
from inspect_ram_isolation import report

SCREEN = """LK READ ONLY 5 SAMPLES
PWR 00004308 00004308
MD  00000002 CONN 00000012
EN  00000098 00000040
ACK 00046098 00000440
FAULT 50 CHANGE 00 LAST 50
LOW KIB 512 320 192 6144
LOW KIB 16384 23552 509568 8128
EDGES KIB 40 16108
NO EXTRA RAM ACCESSED
RESET IN 60 SECONDS"""


class IsolationTest(unittest.TestCase):
    def test_cph2205_recovery_observation(self):
        folder = Path(__file__).resolve().parents[1] / 'evidence'
        data = json.loads((folder / 'lk-isolation-cph2205-2026-12-24.json').read_text(encoding='ascii'))
        reading = report((folder / data['transcription']).read_text(encoding='ascii').splitlines())
        self.assertEqual(reading, data['measured'])
        self.assertEqual(reading['failed'], ['enable', 'ack', 'enable2'])
        self.assertFalse(reading['changed'] or reading['stable_and_isolated'])
        self.assertEqual(reading['low_total_kib'], 564800)
        self.assertEqual(reading['edges_kib'], [40, 16108])
        self.assertEqual(reading['mapped_or_tested_kib'], 0)
        for key, value in zip(('enable', 'ack', 'enable2', 'ack2'), (0x46000, 0x6000, 0x400, 0)):
            self.assertEqual(reading['missing_last'][key], dict(modem='0x00000000', connectivity=f'0x{value:08x}'))
        self.assertTrue(data['restore']['stock_recovery_write_acknowledged'])
        self.assertTrue(data['restore']['android_boot_completed'])
        self.assertFalse(data['restore']['partition_readback'])

    def test_missing_requests_are_not_acknowledgements(self):
        r = report(SCREEN.splitlines())
        self.assertEqual((r['failed'], r['changed']), (['enable', 'enable2'], []))
        self.assertEqual(r['low_total_kib'], 564800)
        self.assertEqual(r['missing_last']['enable']['connectivity'], '0x00046000')
        self.assertEqual(r['missing_last']['ack']['connectivity'], '0x00000000')
        self.assertFalse(r['stable_and_isolated'])
        self.assertEqual(r['mapped_or_tested_kib'], 0)

    def test_complete_and_transient(self):
        good = SCREEN.replace('00000098 00000040','00046098 00000440').replace('50 CHANGE 00 LAST 50',
                                                                              '00 CHANGE 00 LAST 00')
        self.assertTrue(report(good.splitlines())['stable_and_isolated'])
        for earlier in ('10 CHANGE 10', '00 CHANGE 80'):
            self.assertFalse(report(good.replace('00 CHANGE 00', earlier).splitlines())['stable_and_isolated'])

    def test_reject_inconsistent_rows(self):
        for a, b in [('50 CHANGE','40 CHANGE'), ('50 CHANGE','70 CHANGE'), ('LAST 50','LAST 10'),
                     ('00004308','00004309'), ('509568','509572'), ('40 16108','40 16107'),
                     ('00000002','0000002'), ('512 320','0512 320'), ('RESET IN','RESET')]:
            with self.subTest(a=a), self.assertRaises(ValueError):
                report(SCREEN.replace(a, b).splitlines())
