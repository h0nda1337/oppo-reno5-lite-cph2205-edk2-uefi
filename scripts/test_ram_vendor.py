# SPDX-License-Identifier: BSD-2-Clause
import unittest

import run_ram_vendor as verify
from ram_watch_checks import FIRST, TOTAL, PAGE, DISK, FRAME, FDT, LOGS, RAMDISK

BASE = 0x1bf03f000
RUNTIME = 1 << 63
VENDOR = 'post 5 0 0 21 1bf03f198'
OLD = 'post 5 0 1 1 0'


def fixture(*, header=VENDOR, extra=None, media=1, display=2):
    regions = [(BASE, BASE + PAGE, 1), (*FRAME, display), (DISK[0], DISK[0] + PAGE, media),
               (0x1a0000000, 0x1a0001000, 3), (0x1bf044000, 0x1bf045000, 3)]
    if extra:
        regions.append(extra)
    rows = [header]
    cursor = 0
    for start, stop, flags in sorted(regions):
        a, z = (start - FIRST) // PAGE, (stop - FIRST) // PAGE
        if a != cursor:
            rows.append(f'{cursor:x} {a:x} 0')
        rows.append(f'{a:x} {z:x} {flags}')
        cursor = z
    rows.extend((f'{cursor:x} {TOTAL:x} 0', 'end'))
    return rows


def stages():
    return {i: [('E', 6, (BASE, BASE + PAGE), RUNTIME | 9)] for i in range(1, 6)}


class VendorTests(unittest.TestCase):
    def test_control(self):
        data = verify.verify(fixture(), stages())
        self.assertEqual(data['vendor']['observed_halfwords'], 21)
        self.assertEqual(data['vendor']['verified_runtime_window_bytes'], 200)
        self.assertEqual(data['written_pages_kib']['all_dram'], 10208)
        self.assertEqual(data['read_pages_kib']['all_dram'], 16)
        self.assertEqual(data['read_pages_kib']['released_intervals']['edge_high'], 4)
        self.assertEqual(verify.verify(fixture(header=OLD), stages(), prior=True)['vendor']['address'], '0x0')

    def test_legacy_or_incomplete_read(self):
        for header in [OLD, VENDOR + ' 1', VENDOR.replace(' 5 ', ' 4 '), VENDOR.replace(' 0 0 ', ' 1 0 '),
                       VENDOR.replace(' 0 0 ', ' 0 1 '), VENDOR.replace('21', '20'),
                       VENDOR.replace('198', '199'), VENDOR.replace('198', 'f40')]:
            with self.subTest(header=header), self.assertRaises(ValueError):
                verify.verify(fixture(header=header), stages())
        for bad in (VENDOR, OLD + '2', OLD.replace('1 1', '0 1')):
            with self.assertRaises(ValueError):
                verify.verify(fixture(header=bad), stages(), prior=True)

    def test_runtime_window(self):
        for i in range(1, 6):
            for damaged in [('E', 5, (BASE, BASE + PAGE), RUNTIME | 9), ('E', 6, (BASE, BASE + PAGE), 9),
                            ('E', 6, (BASE, BASE + 0x198 + 199), RUNTIME | 9)]:
                maps = stages()
                maps[i] = [damaged]
                with self.subTest(stage=i, row=damaged), self.assertRaises(ValueError):
                    verify.verify(fixture(), maps)
        with self.assertRaisesRegex(ValueError, 'Unobserved'):
            verify.verify_vendor(VENDOR, False, stages(), [(BASE, BASE + 0x198 + 40)])

    def test_footprints(self):
        for zone in [FDT, RAMDISK, *LOGS, (0x1bffff000, 0x1c0000000)]:
            for flags in [1, 2]:
                with self.subTest(zone=zone, flags=flags), self.assertRaises(ValueError):
                    verify.verify(fixture(extra=(*zone, flags)), stages())
        for changed in (fixture(media=3), fixture(media=0), fixture(display=0), fixture()[:-1],
                        fixture()[:1] + fixture()[2:], fixture()[:-2] + ['end']):
            with self.assertRaises(ValueError):
                verify.verify(changed, stages())


if __name__ == '__main__':
    unittest.main()
