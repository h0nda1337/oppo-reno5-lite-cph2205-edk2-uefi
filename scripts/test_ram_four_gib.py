# SPDX-License-Identifier: BSD-2-Clause
"""The maximum virtual plan, refusal, complete-page coverage and simultaneous observers."""
from copy import deepcopy
from unittest.mock import patch
import unittest

import build_ram_virt as build
import run_ram_four_gib as lab
from ram_virt_guards import Guard
from ram_virt_checks import Geometry
from inspect_coloros_zones import load


class LimitTests(unittest.TestCase):
    def test_capacity_and_version(self):
        expected = [(0x58600000 + i * 0x1000000, 0x59000000 + i * 0x1000000) for i in range(29)]
        gaps = [(a + 0x500000, a + 0x501000) for a, _ in expected]
        self.assertEqual(lab.lk.subtract(expected, gaps), lab.PIECES)
        self.assertEqual(43 + len(lab.PIECES), 101)
        shape = Geometry('slot', low_windows=Guard.LIMIT)
        self.assertEqual((len(shape.pins), shape.low_sweep, shape.high_sweep), (94, 913332, 114412))
        self.assertEqual(lab.lk.subtract(shape.system, Geometry('slot').system), lab.PIECES)
        self.assertFalse(lab.lk.intersect(gaps, shape.covered + shape.pins))
        for value in ((1, 29), (0, 29), (1, 30), 'guard-limit'):
            with self.assertRaises(ValueError):
                lab.low_ranges(value)
        for mode, traced in (('edge', False), ('audit', False), ('slot', True)):
            with self.assertRaises(ValueError):
                build.build_firmware(mode, traced=traced, low_windows=Guard.LIMIT)
        with self.assertRaises(ValueError):
            lab.guard.checks.geometry(Guard.NEW)

    def test_different_holes(self):
        valid = ['before 29 58', 'after 2000000000 3000000000 65535 0 0']
        self.assertEqual(lab.guard.check_gaps(valid, limit=True)['untouched_pages'], 29)
        with self.assertRaises(ValueError):
            lab.guard.check_gaps(valid)
        for change in ('before 29 57', 'before 28 58', 'before 18 36'):
            with self.assertRaises(ValueError):
                lab.guard.check_gaps([change, valid[1]], limit=True)
        for change in ('65535 1 0', '65535 0 1', '65534 0 0'):
            with self.assertRaises(ValueError):
                lab.guard.check_gaps([valid[0], 'after 5 6 ' + change], limit=True)

    def test_one_million_pages(self):
        order = ['40000 100000']
        rows = ['load 4 0 0', '0 100000 15', '100000 180000 0', 'end']
        expected = [(0x40000000, 0x140000000)]
        self.assertEqual(lab.frames.ordered(order, kib=lab.FOUR), expected)
        self.assertEqual(lab.checks.used_ranges(rows, kib=lab.FOUR), expected)
        with self.assertRaises(ValueError):
            lab.frames.ordered(order)
        with self.assertRaises(ValueError):
            lab.checks.used_ranges(rows)
        for wrong in (['40000 fffff'], ['40000 100001'], ['40000 fffff', '40000 1']):
            with self.assertRaises(ValueError):
                lab.frames.ordered(wrong, kib=lab.FOUR)
        for status in ('load 3 0 0', 'load 4 1 0', 'load 4 0 5'):
            with self.assertRaises(ValueError):
                lab.checks.used_ranges([status, *rows[1:]], kib=lab.FOUR)


    def test_reference_and_pressure(self):
        doc = load(lab.RECORD)
        lab.verify(doc)
        control = doc['control']
        self.assertEqual(control['boot']['margin_kib'], 3592)
        self.assertEqual(lab.FOUR - control['before_kib']['free'], 30732)
        self.assertTrue(control['refused_before_mmap'])
        for run in doc['runs']:
            self.assertEqual(run['boot']['memtotal_kib'] - lab.FOUR, 113920)
            self.assertEqual(run['guest']['counters_kib']['verified']['available'], 0)
            self.assertEqual(run['cpu']['previously_held_kib']['fragments'], 296844)
            self.assertEqual(run['guest']['before_minus_after_kib'], -16)
            self.assertEqual(run['holes']['untouched_pages'], 29)
            self.assertEqual(run['cpu']['stores'], 1 << 30)

    def test_overlay_and_sources(self):
        files = lab.overlay_sources()
        self.assertIn(b'bytes + 64 * MIB', files['virt-load.c'])
        self.assertIn(b'MAX_BYTES (4096 * MIB)', files['virt-load-state.h'])
        self.assertIn(b'BYTES (UINT64_C(4096) << 20)', files['ram-load-watch.c'])
        self.assertIn(b'bytes + 256 * MIB', (lab.runner.GUEST / 'virt-load.c').read_bytes())
        record = load(lab.RECORD)
        for name in record['sources']:
            with self.subTest(file=name), self.assertRaises(ValueError), \
                    patch.object(lab.lab, 'check_geometry', return_value=record['geometry']):
                doc = deepcopy(record)
                doc['sources'][name] = 'a' * 64
                lab.verify(doc)

    def test_inconsistent_counters(self):
        record = load(lab.RECORD)
        faults = [
            (('control', 'before_kib', 'free'), lab.FOUR),
            (('control', 'refused_before_mmap'), False),
            (('plain', 'guest_reset'), False),
            (('plain', 'below_4g_kib'), 100),
            (('plain', 'mapped_anonymous_in_guest_frames_kib', 1), 0),
            (('plain', 'guest', 'counters_kib', 'after_10s', 'swap'), 4),
            (('control', 'boot', 'efi', 'descriptors'), 157),
            (('inputs', 'limit', 'INITRD.GZ'), '0' * 64),
            (('runs', 1, 'cpu', 'stores'), (1 << 30) - 1),
            (('runs', 1, 'cpu', 'previously_held_kib', 'fragments'), 296840),
            (('runs', 1, 'firmware', 'absent_accesses'), 1),
            (('runs', 0, 'holes', 'late_hole_writes'), 1),
            (('runs', 0, 'firmware_sweep_kib', 'total', 'held'), 0),
            (('runs', 1, 'guest', 'counters_kib', 'verified', 'swap'), 4),
            (('runs', 1, 'guest', 'counters_kib', 'after_10s', 'tables'), True),
            (('runs', 0, 'page_checks', 'mapped_anonymous_in_tcg_frames_kib', 3), 4),
            (('runs', 0, 'page_checks', 'ordered_runs'), 0),
            (('runs', 0, 'boot', 'low_kib'), 1718128),
            (('runs', 1, 'guest_reset'), False),
        ]
        with patch.object(lab.lab, 'check_geometry', return_value=record['geometry']):
            for path, value in faults:
                doc = deepcopy(record)
                item = doc
                for key in path[:-1]:
                    item = item[key]
                with self.subTest(path=path), self.assertRaises(ValueError):
                    item[path[-1]] = value
                    lab.verify(doc)
            with self.assertRaises(ValueError):
                lab.verify(dict(record, runs=record['runs'][:1]))

    def test_compensating_changes(self):
        record = load(lab.RECORD)
        run = deepcopy(record['runs'][0])
        run['cpu'].update(below_4g_kib=100, above_4g_kib=lab.FOUR - 100)
        with self.assertRaises(ValueError):
            lab.verify_cpu(run)
        run = deepcopy(record['runs'][0])
        owners = run['firmware_sweep_kib']['total']['owners']
        owners['other'] += 4
        owners['code'] -= 4
        with self.assertRaises(ValueError):
            lab.verify_cpu(run)
        run = deepcopy(record['runs'][0])
        areas = run['firmware_sweep_kib']
        for key in ('region', 'managed', 'managed_outside_load'):
            areas['tails'][key] -= 4
            areas['gap'][key] += 4
        with self.assertRaises(ValueError):
            lab.verify_cpu(run)


if __name__ == '__main__':
    unittest.main()
