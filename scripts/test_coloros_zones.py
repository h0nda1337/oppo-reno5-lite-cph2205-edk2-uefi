# SPDX-License-Identifier: BSD-2-Clause
from copy import deepcopy
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

import inspect_coloros_zones as zones


def sample(n):
    return dict(time=f'2026-12-24T00:00:0{n}+00:00',
                battery=[dict(percent=20, usb_powered=True)],
                meminfo=f"""MemTotal:        5746100 kB
HardwareCorrupted:     0 kB
CmaTotal:         409600 kB
CmaFree:               {4*n} kB""",
                zoneinfo=f"""Node 0, zone    DMA32
        spanned  786432
        present  719759
        managed  678703
      nr_free_cma  0
  start_pfn:           262144
Node 0, zone   Normal
        spanned  786431
        present  786431
        managed  757822
      nr_free_cma  {n+2}
  start_pfn:           1048576
Node 0, zone  Movable
        spanned  0
        present  0
        managed  0""",
                **(dict(page_bytes=4096, normal=True) if n == 3 else {}))


def capture(change=None):
    with TemporaryDirectory() as tmp:
        for n in range(1, 4):
            data = sample(n)
            if n == 1:
                data['meminfo'] += '\nSwapTotal:       100 kB'
            if change:
                change(n, data)
            path = Path(tmp) / f'coloros-memory-{n:02d}.json'
            path.write_text(json.dumps(data), encoding='utf-8')
        return zones.observe(Path(tmp))


class ColorOSTest(unittest.TestCase):
    def test_public_consistency_and_redaction(self):
        record = zones.load(zones.PUBLIC)
        self.assertEqual(zones.report(capture()), zones.validate(record))
        self.assertEqual(record['coloros']['memtotal_kib'], 5746100)
        for forbidden in ('nr_free_cma', 'CmaFree', 'Swap', 'time', 'battery', 'usb_powered'):
            self.assertNotIn(forbidden, json.dumps(record))
        self.assertEqual(record['added_kib'], 0)

    def test_comparisons_and_bounds(self):
        r = zones.report(capture())
        self.assertEqual(r['reference_minus_slot_kib'], 1721844)
        self.assertEqual(r['coloros_minus_slot_kib']['memtotal_delta'], 1721848)
        self.assertEqual(r['coloros_minus_slot_kib']['present_delta'], 1664392)
        self.assertEqual(r['recovery_minus_coloros_kib']['low_present_delta'], 94400)
        self.assertEqual(r['recovery_minus_coloros_kib']['high_present_delta'], 0)
        self.assertEqual(r['recovery_minus_coloros_kib']['memtotal_delta'], 210140)
        self.assertEqual(r['conditional_ceiling_kib']['below_reference'], 130936)
        self.assertEqual(r['conditional_ceiling_kib']['below_coloros_if_low_managed_unchanged'], 295164)

    def test_duplicate_or_malformed_meminfo(self):
        good = sample(1)['meminfo']
        for row in (good + '\nMemTotal: 5746100 kB', good.replace('MemTotal:', 'value:'),
                    good.replace(' kB', ' KB'), good.replace('4 kB', '999999 kB'), good.replace('0 kB', '0.0 kB')):
            with self.subTest(row=row), self.assertRaises(ValueError):
                zones.parse_meminfo(row)

    def test_node_records_required(self):
        good = sample(1)['zoneinfo']
        for bad in (good + '\nNode 0, zone DMA32', good.replace('Node 0', 'Node 1', 1),
                    good.replace('Normal', 'DMA32'), good.replace('present  719759', 'managed  719759'),
                    good.replace('start_pfn:', 'start:'), good.replace('757822', '-1'),
                    good.replace('786431', '０'), good.replace('nr_free_cma  0', 'nr_free_cma  900000')):
            with self.assertRaises(ValueError):
                zones.parse_zones(bad)

    def test_aggregation_requires_consistent_samples(self):
        for n, bad in ((3, dict(normal=False)), (3, dict(page_bytes=16384)),
                       (2, dict(time=sample(1)['time'])), (1, dict(battery=[])),
                       (3, dict(battery=[dict(percent=19.9, usb_powered=True)])),
                       (2, dict(battery=[dict(percent=40, usb_powered=False)])),
                       (1, dict(meminfo=sample(1)['meminfo'].replace('5746100', '5746104'))),
                       (2, dict(zoneinfo=sample(1)['zoneinfo'].replace('719759', '719760')))):
            with self.subTest(n=n, bad=bad), self.assertRaises(ValueError):
                capture(lambda i, data: data.update(bad) if i == n else None)

    def test_reject_shifted_boundaries_even_with_same_total(self):
        good = capture()
        for zone, k, v in (('DMA32', 'start_pfn', 262145), ('Normal', 'start_pfn', 1048575),
                           ('Normal', 'spanned', 786432), ('DMA32', 'managed', 678704),
                           ('DMA32', 'present', 678702), ('Normal', 'present', 786430),
                           ('Movable', 'managed', 1), ('Movable', 'managed', False)):
            changed = deepcopy(good)
            changed['pages'][zone][k] = v
            with self.subTest(zone=zone, k=k, v=v), self.assertRaises(ValueError):
                zones.report(changed)

    def test_no_hidden_fields_or_compensating_drift(self):
        for key, value in (('scope', 'hardware'), ('unfiltered', 'private'), ('added_kib', False)):
            with self.subTest(key=key), self.assertRaises(ValueError):
                zones.validate(zones.report(capture()) | {key: value})
        changed = zones.report(capture())
        changed['observations']['pages']['DMA32']['managed'] -= 1
        changed['observations']['pages']['Normal']['managed'] += 1
        with self.assertRaises(ValueError):
            zones.validate(changed)
        with self.assertRaises(ValueError):
            zones.unique([('present', 1), ('present', 1)])


if __name__ == '__main__':
    unittest.main()
