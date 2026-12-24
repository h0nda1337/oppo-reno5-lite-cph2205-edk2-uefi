# SPDX-License-Identifier: BSD-2-Clause
"""Checks for the optional SLOT EFI type breakdown."""
import unittest
from unittest.mock import patch

import linux_map_types as mt
import test_linux_ram_screen as guest

# Deliberately synthetic. Includes all recognized kinds, with different
# runtime and ACPI totals from any previous physical observation.
SAMPLE = """LINUX TYPES KIB N 97 X 00
EFI L 1486824 H 2734544
MEM 4023840 PRESENT 4360368
C 3895496 B 8432 L 317440
FIX 137420 S 409600 D 0
F 236 R 4 U 0 V 0
LOSS L 0 H 1580 GAP 0
RTC 512 RTD 1024 A 8 N 4
RES 32 O 0 WB 4360368
K 36864 E 8 T 65536 Z 65536
BOOT 340000 R 336 I 3136
RESET IN 60 SECONDS"""

VIRT = """LINUX TYPES KIB N 158 X 7E
EFI L 2423808 H 2989540
MEM 5186548 PRESENT 6553600
C 5308964 B 25260 L 79124
FIX 1024 S 409600 D 8
F 0 R 0 U 937224 V 253416
LOSS L 0 H 0 GAP 0
RTC 0 RTD 0 A 0 N 0
RES 0 O 0 WB 6553600
K 36864 E 0 T 65536 Z 65536
BOOT 1370520 R 332 I 3136
RESET IN 60 SECONDS"""


class MapTypes(unittest.TestCase):
    def test_disjoint_geometry(self):
        ranges = mt.geometry()
        self.assertEqual((len(mt.SLOT), len(ranges)), (39, 52))
        self.assertTrue(all(a < b and not ((a | b) & 4095) for a, b, _ in ranges))
        self.assertTrue(all(a[1] <= b[0] for a, b in zip(ranges, ranges[1:])))
        self.assertEqual(sum((b - a) >> 10 for a, b, k in ranges if k.startswith('PLAN_')), 4222708)
        self.assertFalse(any(a < 1 << 32 < b for a, b, _ in ranges))

    def test_reject_overlapping_envelopes(self):
        with patch.object(mt, 'DTB', mt.RAMDISK), self.assertRaises(ValueError):
            mt.geometry()

    def test_types(self):
        d = mt.check_phone_types(SAMPLE.splitlines())
        self.assertEqual(d['efi_total_kib'], 4221368)
        self.assertEqual(d['present_minus_efi_kib'], 137420 + 1580)
        self.assertEqual(d['present_minus_wb_kib'], 0)
        self.assertEqual(d['efi_minus_memtotal_kib'], 197528)
        self.assertEqual(d['residual_kib'], 0)
        self.assertEqual(d['descriptors'], 97)
        # Do not infer a fixed runtime policy from a single picture.
        changed = SAMPLE.replace('RTC 512 RTD 1024', 'RTC 128 RTD 1408')
        self.assertEqual(mt.check_phone_types(changed.splitlines())['runtime_code_kib'], 128)

    def test_virt(self):
        d = mt.accounting(VIRT.splitlines())
        self.assertEqual(d['flags'], 0x7e)
        guest.check_types_layout(6400, 'slot-full', d)
        for memory, mode in ((6400, 'slot-code'), (7168, 'slot-full')):
            with self.assertRaises(ValueError):
                guest.check_types_layout(memory, mode, d)
        with self.assertRaises(ValueError):
            mt.check_phone_types(VIRT.splitlines())
        with self.assertRaises(ValueError):
            guest.check_types_layout(6400, 'slot-full', mt.accounting(SAMPLE.splitlines()))

    def test_input_shape(self):
        for text in (SAMPLE[:-1], SAMPLE + '\nX', SAMPLE[1:], SAMPLE.replace('EFI', 'EfI'),
                     SAMPLE.replace('97 X', '000000097 X'), SAMPLE.replace('N 97', 'N ０７'),
                     SAMPLE.replace('X 00', 'X FF'), SAMPLE.replace('D 0', 'D 8')):
            with self.subTest(text=text), self.assertRaises(ValueError):
                mt.check_phone_types(text.splitlines())

    def test_detect_bad_counts(self):
        for old, new in [('N 97', 'N 0'), ('B 8432', 'B 8428'), ('L 317440', 'L 317444'),
                         ('C 3895496', 'C 3895492'), ('R 4', 'R 8'), ('R 336', 'R 344'),
                         ('H 2734544', 'H 2734540'), ('H 1580', 'H 1576'), ('FIX 137420', 'FIX 137416'),
                         ('S 409600', 'S 409596'), ('T 65536', 'T 65540'), ('E 8', 'E 12'),
                         ('A 8', 'A 4'), ('D 1024', 'D 1028'), ('C 512', 'C 510'), ('O 0', 'O 4'),
                         ('K 36864', 'K 24576'), ('WB 4360368', 'WB 4360372'), ('MEM 4023840', 'MEM 4023836')]:
            self.assertIn(old, SAMPLE)
            with self.subTest(old=old), self.assertRaises(ValueError):
                mt.check_phone_types(SAMPLE.replace(old, new).splitlines())

    def test_balanced_hole_still_fails(self):
        gap = SAMPLE.replace('GAP 0', 'GAP 4').replace('RES 32', 'RES 28').splitlines()
        self.assertEqual(mt.accounting(gap)['missing_kib'], 4)
        with self.assertRaises(ValueError):
            mt.check_phone_types(gap)
        gap = SAMPLE.replace('F 236 R 4 U 0', 'F 232 R 4 U 4').splitlines()
        self.assertEqual(mt.accounting(gap)['extra_low_kib'], 4)
        with self.assertRaises(ValueError):
            mt.check_phone_types(gap)


if __name__ == '__main__':
    unittest.main()
