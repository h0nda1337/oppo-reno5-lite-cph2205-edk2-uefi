# SPDX-License-Identifier: BSD-2-Clause
from copy import deepcopy
from itertools import product
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

import inspect_coloros_cma as cma
import inspect_coloros_zones as zones
from test_coloros_zones import sample


REPORT = zones.validate(zones.load(zones.PUBLIC))


def capture(update=None):
    with TemporaryDirectory() as tmp:
        for n in (1, 2, 3):
            data = sample(n)
            record = dict(time=data['time'], percent=20, normal=True, page_bytes=4096, usb_powered=True,
                          before=data['meminfo'], zoneinfo=data['zoneinfo'], after=sample(n + 1)['meminfo'])
            if update and n == 2:
                record.update(update)
            path = Path(tmp) / f'coloros-cma-{n:02d}.json'
            path.write_text(json.dumps(record), encoding='utf-8')
        return cma.capture(Path(tmp), REPORT['observations'])


class ColorOSCmaTest(unittest.TestCase):
    def test_public_values_and_bounds(self):
        r = cma.validate(zones.load(cma.PUBLIC), REPORT)
        self.assertEqual(r['added_kib'], 0)
        self.assertEqual([row['high'] for row in r['free_kib']], [9208, 9108, 9476])
        self.assertEqual(r['global_changed_during_read'], 3)
        self.assertEqual(r['low_positive_samples'], 0)
        self.assertEqual(r['high_positive_samples'], 3)
        bounds = r['address_bounds_kib']
        self.assertEqual(bounds['high_ssmr_addresses']['managed_min'], 295164)
        self.assertEqual(bounds['eight_and_band']['managed_min'], 658172)
        self.assertEqual(bounds['largest_of_eight']['managed_min'], 78652)
        self.assertGreater(bounds['eight_and_band']['managed_min'],
                           bounds['eight_lk_regions']['managed_min'] + bounds['sspm_band']['managed_min'])
        for name in ('time', 'usb_powered', 'battery', 'page_bytes', 'zoneinfo', 'SwapTotal', 'start_pfn'):
            self.assertNotIn(name, json.dumps(r))

    def test_samples_are_sequential_and_not_atomic(self):
        r = cma.derive(capture(), REPORT)
        self.assertEqual(r['free_kib'][0], dict(global_before=4, low=0, high=12, global_after=8))
        self.assertEqual(r['global_changed_during_read'], 3)
        self.assertEqual(r['cma_total_kib'], 409600)

    def test_snapshot_rejects_bad_guards(self):
        z = sample(2)['zoneinfo']
        m = sample(2)['meminfo']
        for change in (dict(time=sample(3)['time']), dict(time='2026-12-24T01:12:24'),
                       dict(normal=1), dict(percent=19), dict(percent=20.0), dict(usb_powered=False),
                       dict(page_bytes=65536), dict(before=m.replace('5746100', '5746104')),
                       dict(after=m.replace('409600', '410000')), dict(zoneinfo=z.replace('719759', '719760')),
                       dict(zoneinfo=z.replace('nr_free_cma  4', 'nr_free_cma  0\n      nr_free_cma  4')),
                       dict(zoneinfo=z.replace('nr_free_cma  4', 'nr_free_cma  800000'))):
            with self.subTest(change=change), self.assertRaises(ValueError):
                capture(change)

    def test_derived_report_rejects_drift(self):
        good = capture()
        for change in (dict(high=1), dict(global_before=409604), dict(global_after=None),
                       dict(low=409600), dict(low=False), dict(extra=0)):
            with self.assertRaises(ValueError):
                cma.derive([good[0] | change, *good[1:]], REPORT)
        with self.assertRaises(ValueError):
            cma.derive(good[:2], REPORT)
        r = cma.derive(good, REPORT)
        for change in (dict(scope='linux'), dict(added_kib=False), dict(added_kib=295164)):
            with self.assertRaises(ValueError):
                cma.validate(r | change, REPORT)
        drift = deepcopy(r)
        drift['address_bounds_kib']['eight_lk_regions']['managed_min'] += 4
        with self.assertRaises(ValueError):
            cma.validate(drift, REPORT)

    def test_bounds_match_every_page_partition_through_eight_pages(self):
        # 0=absent, 1=present but unmanaged, 2=managed. Any fixed set of R
        # positions is equivalent to the first R by permuting the states.
        for size in range(1, 9):
            hits = {}
            for states in product(range(3), repeat=size):
                present = size - states.count(0)
                managed = states.count(2)
                for n in range(size + 1):
                    filled, used = hits.setdefault((n, present, managed), (set(), set()))
                    filled.add(n - states[:n].count(0))
                    used.add(states[:n].count(2))
            for (n, present, managed), (filled, used) in hits.items():
                got = cma.overlap(4 * n, 4 * size, 4 * present, 4 * managed)
                for kind, counts in [('present', filled), ('managed', used)]:
                    self.assertEqual(got[kind + '_min'], 4 * min(counts))
                    self.assertEqual(got[kind + '_max'], 4 * max(counts))

    def test_impossible_sizes(self):
        for sizes in ((16, 8, 4, 0), (8, 8, 0, 4), (4, 4, 8, 4), (4, 8, 5, 0), (1, 4, 4, 4), (4, 8, 4, -4)):
            with self.assertRaises(ValueError):
                cma.overlap(*sizes)
