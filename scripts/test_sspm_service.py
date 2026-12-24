# SPDX-License-Identifier: BSD-2-Clause
"""Only a coherent, single-boot service sequence counts as readiness."""
import json
from pathlib import Path
import unittest

import inspect_sspm_service as svc


def sample(recovery=False):
    stamp = '(7)[1:swapper/0]'
    rows = ([svc.LINK + ('SUBSYSTEM=platform' if recovery else '')] +
            list(svc.EVENTS) + [svc.MODE + ('2' if recovery else '0')])
    if recovery:
        return (['[0] welcome to lk', '[110] booting linux @ 0x40080000, ramdisk @ 0x51c00000 (332556)'] +
                [stamp + r for r in rows[:-1]] + ['f ' + stamp + rows[-1]])
    return ['[    0.%06d] ' % (300000 + 24 * i) + stamp + r for i, r in enumerate(rows)]


class ServiceTests(unittest.TestCase):
    def test_archived_summary_and_timestamps(self):
        measured = svc.service(sample(), 0)
        self.assertEqual(measured['between_messages_us'], 24)
        data = (Path(__file__).resolve().parents[1] / 'evidence' / 'sspm-service-2026-12-24.json')
        record = json.loads(data.read_text(encoding='ascii'))
        self.assertEqual(svc.service(sample(True), 2), record['recovery'])
        for elapsed, row in zip((26, 27), record['android'], strict=True):
            self.assertEqual(row['between_messages_us'], elapsed)
            self.assertEqual(row['platform_ready_us'] - row['ipi_ready_us'], elapsed)
            self.assertTrue(row['platform_ready'])
            self.assertFalse(row['raw_ack_observed'] or row['mpu_programming_confirmed'])
        self.assertEqual(record['added_kib'], 0)

    def test_omitted_reordered_or_repeated(self):
        for mode in (0, 2):
            rows = sample(mode == 2)
            for idx in range(len(rows)):
                with self.subTest(mode=mode, idx=idx), self.assertRaises(ValueError):
                    svc.service(rows[:idx] + rows[idx + 1:], mode)
            for invalid in (rows * 2, rows[:-3] + [rows[-2], rows[-3], rows[-1]], rows[::-1],
                            rows[:-2] + ['[SSPM] Platform Init Failed'] + rows[-2:],
                            rows[:-2] + ['unexpected intervening record'] + rows[-2:],
                            rows + ['SSPM: logger IPI fail ret=1'], rows + ['[SSPM] MPU SSPM Share region']):
                with self.subTest(mode=mode), self.assertRaises(ValueError):
                    svc.service(invalid, mode)

    def test_reject_mixed_modes_tasks_and_clocks(self):
        rows = sample()
        for old, new in [('boot_mode = 0', 'boot_mode = 2'), ('irq=28', 'irq=31'),
                         ('0.300120', '0.300080'), ('(7)[1:swapper/0]SSPM is', '(3)[1:swapper/0]SSPM is'),
                         ('[1:swapper/0]', '[2:swapper/0]'), ('[    0.300000] ', '')]:
            with self.subTest(old=old), self.assertRaises(ValueError):
                svc.service([line.replace(old, new) for line in rows], 0)
        r = sample(True)
        for invalid in (r[2:], r[:1] + r[2:] + r[1:2], r[:2] + r[1:]):
            with self.assertRaises(ValueError):
                svc.service(invalid, 2)
        with self.assertRaises(ValueError):
            svc.service(rows, 1)


if __name__ == '__main__':
    unittest.main()
