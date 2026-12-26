# SPDX-License-Identifier: BSD-2-Clause
"""Synthetic selectors, memory boundaries and the published four-GiB comparison."""
from copy import deepcopy
import unittest

import build_ram_virt as build
import inspect_lk_memory as lk
import run_ram_low_windows as lab


class WindowGeometryTests(unittest.TestCase):
    def test_exact_selectors(self):
        accepted = set()
        for a in range(-1, 33):
            for n in range(-1, 33):
                try:
                    ranges = lab.fixture.low_ranges((a, n))
                except ValueError:
                    continue
                self.assertEqual(n, len(ranges))
                self.assertEqual(lab.KIB(ranges), n * 10240)
                accepted.add((a, n))
        self.assertEqual(accepted, set(lab.WINDOWS))
        self.assertEqual(len(accepted), 31)
        for bad in (None, 0, [0, 18], (0,), (True, 17), (0, 17.0), (0, 18, 1), (255, 18)):
            with self.assertRaises(ValueError):
                lab.fixture.low_ranges(bad)

    def test_layout(self):
        windows = lab.fixture.low_ranges((0, 31))
        self.assertEqual(windows[0], (0x57600000, 0x58000000))
        self.assertEqual(windows[-1], (0x75600000, 0x76000000))
        self.assertEqual(lk.intersect(lab.SLOT.memory, windows), [])
        self.assertEqual(lk.intersect([lab.model.RAMDISK, lab.model.SCRATCH], windows), [])
        for a, n in lab.WINDOWS:
            self.assertEqual(lk.subtract(lab.shape((a, n)).memory, lab.SLOT.memory), windows[a:a+n])

    def test_no_relaxed_profile(self):
        normal = lab.Geometry('slot')
        virtual = lab.Geometry('slot', low_windows=(0, 18))
        self.assertEqual(normal.pins, virtual.pins)
        self.assertEqual(normal.low_sweep + normal.high_sweep, 730900)
        self.assertEqual(len(virtual.covered), len(normal.covered) + 18)
        for profile, traced in (('slot', True), ('audit', False), ('edge', False)):
            with self.assertRaises(ValueError):
                build.build_firmware(profile, traced=traced, low_windows=True)
        with self.assertRaises(ValueError):
            lab.Geometry('edge', low_windows=(0, 18))

    def test_missing_page_cannot_be_offset(self):
        added = lab.fixture.low_ranges((0, 18))
        start, stop = added[0]
        wrong = [(start + 4096, stop + 4096)] + added[1:]
        self.assertEqual(lab.KIB(added), lab.KIB(wrong))
        with self.assertRaisesRegex(ValueError, 'managed windows'):
            lab.verify_pages(added, wrong, {}, 0, 0)

    def test_no_silent_stop(self):
        for partial in ([], ['QEMU VIRT BDS'], ['QEMU VIRT BDS', 'SWEEP high sweep coverage 730900 0 0 4']):
            with self.assertRaises(ValueError):
                lab.check_decline(partial)


class WindowEvidenceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.record = lab.load(lab.RECORD)

    def test_recompute(self):
        r = self.record
        self.assertEqual(lab.report(lab.geometry(), r['direct'], r['efi']), r)
        self.assertEqual(r['geometry']['unclaimed_kib'], 0)
        self.assertEqual(r['geometry']['possible_starts'],
                         dict(ADSP=7922, CONN=0, SCP=0, SSMR=21, SSPM=7440, WiFi=0))
        self.assertEqual(r['summary']['missing_kib'], 170048)

    def test_threshold(self):
        ranges = self.record['summary']['consecutive_windows']
        self.assertEqual(ranges['17']['cases'], 15)
        self.assertEqual(ranges['18']['cases'], 14)
        self.assertEqual(ranges['17']['direct_margin_kib'], [-8672, -6624])
        self.assertEqual(ranges['18']['direct_margin_kib'], [1552, 3596])
        self.assertEqual(ranges['17']['efi_margin_kib'], [-8600, -6552])
        self.assertEqual(ranges['18']['efi_margin_kib'], [1620, 3668])

    def test_no_skips_or_invented_success(self):
        direct, efi = self.record['direct'], self.record['efi']
        for case in ('00-at-00', '17-at-14', '18-at-09', '31-at-00'):
            bad = deepcopy(efi)
            bad['rows'].pop(case)
            with self.assertRaises(ValueError):
                lab.summarize(direct, bad)
        for field, value in [('linux_started', True), ('address', '0xb5000000'), ('memtotal_kib', 4328716)]:
            bad = deepcopy(efi)
            bad['rows']['31-at-00'][field] = value
            with self.assertRaises(ValueError):
                lab.summarize(direct, bad)

    def test_invalid_control_or_shared_input(self):
        direct, efi = self.record['direct'], self.record['efi']
        for key, field, value in [('18-at-00', 'cost_kib', 0), ('17-at-11', 'low_kib', 1595364),
                                  ('18-at-09', 'margin_kib', -4), ('18-at-13', 'regions_128mib', 39),
                                  ('00-at-00', 'dtb_sha256', direct['rows']['buffers']['dtb_sha256'])]:
            bad = deepcopy(efi)
            bad['rows'][key][field] = value
            with self.assertRaises(ValueError):
                lab.summarize(direct, bad)
        bad = deepcopy(direct)
        bad['rows'][lab.bounce.FILTERED]['dtb_sha256'] = '0' * 64
        with self.assertRaises(ValueError):
            lab.summarize(bad, efi)


if __name__ == '__main__':
    unittest.main()
