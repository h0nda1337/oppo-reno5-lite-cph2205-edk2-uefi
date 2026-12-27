# SPDX-License-Identifier: BSD-2-Clause
"""Virtual-only negative controls, exact EFI capacity and F.72 trace projections."""
from copy import deepcopy
import struct
import unittest
from unittest.mock import patch

import build_ram_virt as build
import inspect_low_recovery as stock
import run_ram_guard_watch as watch
import run_ram_low_guards as lab
from ram_virt_guards import Guard, MIDDLE, PAGE
from test_ram_watch import summary


class Coverage(unittest.TestCase):
    def test_fdt_and_pins(self):
        for mode, count in ((Guard.OPEN, 5), (Guard.NEW, 41), (Guard.ALL, 72)):
            shape = lab.Geometry('slot', low_windows=mode)
            self.assertEqual(len(shape.pins), count)
            self.assertEqual(lab.low_ranges(mode), lab.PIECES)
            self.assertFalse(lab.lk.intersect(shape.covered + shape.pins, lab.GAPS))
            self.assertEqual(lab.lk.subtract(shape.system, lab.Geometry('slot').system), lab.PIECES)
            with self.assertRaises(ValueError):
                lab.Geometry('edge', low_windows=mode)
            for profile, traced in (('edge', False), ('audit', False), ('slot', True)):
                with self.assertRaises(ValueError):
                    build.build_firmware(profile, traced=traced, low_windows=mode)
        self.assertEqual(len(lab.low_ranges(MIDDLE)), 18)
        for key in ('guard-all', [9, 18], (9, 18, 1)):
            with self.assertRaises(ValueError):
                lab.low_ranges(key)

    def test_one_missing_page_matters(self):
        self.assertEqual(len(lab.GAPS), 18)
        self.assertEqual([a for a, _ in lab.GAPS], list(range(0x60b00000, 0x72000000, 1 << 24)))
        self.assertEqual([b - a for a, b in lab.GAPS], [PAGE] * 18)
        self.assertEqual([(b-a)//1024 for a, b in lab.PIECES], [5120, 5116] * 18)
        layout = lab.check_geometry()
        self.assertEqual(layout['possible_after'], {})
        self.assertEqual(layout['possible_before']['SSPM']['starts'], 4320)
        self.assertEqual(layout['all_holes_restored']['SSPM']['starts'], 1440)
        self.assertEqual(layout['starts_per_restored_hole'], 80)

    def test_archive(self):
        result = stock.report()
        self.assertEqual(result, lab.load(stock.RECORD))
        self.assertEqual(result['recovery_managed_kib']['fragments'], 184248)
        self.assertEqual(result['added_kib'], 0)

    def test_no_boundary_rounding(self):
        a, b = stock.BLOCK
        entries = {n: ('reserve', (a-1, a), 'test') for n in range(287)}
        entries[1] = ('reserve', (b, b+1), 'test')
        counts = dict(reserve=287)
        self.assertEqual(stock.check_operations(entries, counts)['intersecting'], 0)
        for interval in ((a, a+1), (b-1, b), (a-1, b+1)):
            with self.assertRaises(ValueError):
                stock.check_operations(entries | {0: ('reserve', interval, 'test')}, counts)
        with self.assertRaises(ValueError):
            stock.check_operations(entries, dict(free=287))
        with self.assertRaises(ValueError):
            stock.projection(dict(managed=lab.PIECES, removed=[], held=[]))


class Capacity(unittest.TestCase):
    def test_map_allocation(self):
        for addr, size, cap, kib in ((0x1bfff9040, 6000, 7680, 8), (0x1bfff8040, 6624, 8304, 12)):
            raw = struct.pack('<QQI12xQ', size, 48, 1, cap)
            self.assertEqual(lab.header(raw, addr, size), cap)
            self.assertEqual(lab.KIB(lab.pages.map_allocation(addr, size)), 8)
            self.assertEqual(lab.KIB(lab.pages.map_allocation(addr, size, cap)), kib)
            for malformed in (raw[:-1], raw + b'x', struct.pack('<QQI12xQ', size, 40, 1, cap),
                              struct.pack('<QQI12xQ', size, 48, 2, cap),
                              struct.pack('<QQI12xQ', size, 48, 1, cap-48)):
                with self.assertRaises(ValueError):
                    lab.header(malformed, addr, size)
            for invalid in ((addr+1, size, cap), (addr, size+1, cap), (addr, size, size-48),
                            (addr, size, cap+1), (addr, size, 4*PAGE), (0x70000040, size, cap),
                            (0x1bfffe040, 6624, 8304)):
                with self.assertRaises(ValueError):
                    lab.pages.map_allocation(*invalid)

    def test_results(self):
        report = lab.load(lab.RECORD)
        lab.verify(report)
        self.assertEqual(report['split']['margin_kib'], 3592)
        self.assertEqual(report['whole']['margin_kib'], 3668)
        for path, value in (
                (('split', 'map_capacity_bytes'), 6624), (('whole', 'pin_count'), 72),
                (('split', 'verified_kib'), 730900), (('split', 'excluded_pages'), 17),
                (('split', 'pages', 'reserved_outside_present_kib'), 10064),
                (('split', 'efi', 'map_pages_kib'), 8), (('changes', 'map_growth_kib'), 0),
                (('geometry', 'possible_before', 'SSPM', 'starts'), 0),
                (('stops', 'open', 'address'), '0xb4fff000'), (('stops', 'new', 'linux_started'), True),
                (('inputs', 'new', 'synthetic_fdt'), report['inputs']['whole']['synthetic_fdt']),
                (('inputs', 'open', 'qemu_only_fd'), report['inputs']['new']['qemu_only_fd'])):
            with self.subTest(path=path):
                copy = deepcopy(report)
                target = copy
                for key in path[:-1]:
                    target = target[key]
                target[path[-1]] = value
                with patch.object(lab, 'check_geometry', return_value=report['geometry']), self.assertRaises(ValueError):
                    lab.verify(copy)


class CpuObserver(unittest.TestCase):
    def test_full_sweep(self):
        good = summary(guarded=True)
        result = watch.checks.check(good, True, guarded=True)
        self.assertEqual(result['sweep_pages'], 228787)
        self.assertEqual(result['paired_words'], result['final_pin_words'])
        self.assertEqual(result['paired_words'], 117138944)
        with self.assertRaises(ValueError):
            watch.checks.check(good, True)
        for bad in (summary(), summary(False),
                    summary(guarded=True, extra=[(lab.GAPS[0], 1, 0, 0)]),
                    summary(guarded=True, extra=[(lab.GAPS[-1], 0, 4, 0)]),
                    [line.replace('117138944', '117138943', 1) for line in good],
                    [line.replace('2560', '2048') for line in good]):
            with self.assertRaises(ValueError):
                watch.checks.check(bad, True, guarded=True)

    def test_watch_publication(self):
        record = lab.load(lab.RECORD)
        result = lab.load(watch.RECORD)
        watch.verify(result, record)
        for key, value in (('guest_reset', False), ('inputs', record['inputs']['whole']),
                           ('adjacent_pages', 35), ('late_hole_writes', 1), ('late_reads_observed', False),
                           ('sweep', result['sweep'] | dict(final_pin_words=0))):
            with self.assertRaises(ValueError):
                watch.verify(result | {key: value}, record)

    def test_late_checks(self):
        text = 'before 18 36\nafter 101 203 65535 0 0'
        self.assertEqual(watch.check_gaps(text.splitlines())['untouched_pages'], 18)
        for src, dst in (('18', '17'), ('36', '35'), ('101', '0'), ('203', '0'),
                         ('65535', '65534'), ('0 0', '1 0'), ('0 0', '0 1'), ('0 0', '0 0\nend')):
            with self.assertRaises(ValueError):
                watch.check_gaps(text.replace(src, dst).splitlines())


if __name__ == '__main__':
    unittest.main()
