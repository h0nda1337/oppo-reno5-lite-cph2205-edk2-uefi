# SPDX-License-Identifier: BSD-2-Clause
from copy import deepcopy
import unittest

from inspect_coloros_zones import EVIDENCE, load
from inspect_lk_memory import subtract, intersect
import run_ram_swiotlb as sim


class PoolBudgetTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.results = load(EVIDENCE / 'ram-swiotlb-2026-12-25.json')
        cls.shapes = sim.layouts()

    def test_argument_units(self):
        shape = self.shapes['slot']
        default = sim.d.properties(shape, 294326)
        self.assertEqual(default, sim.prepare(shape, 294326, request=None))
        for request, effective in ((1, 2), (2, 2), (4, 4), (9, 16), (16, 16), (17, 32), (64, 64)):
            suffix, n = sim.checks.pool_profile(request)
            self.assertEqual(suffix, f' swiotlb={request*512}'.encode())
            self.assertEqual(n, effective)
            props = sim.prepare(shape, 294326, request=request)
            props['/chosen']['bootargs'] = props['/chosen']['bootargs'].removesuffix(suffix + b'\0') + b'\0'
            self.assertEqual(props, default)
        for request in (0, True, -1, 65, 2.0, '1,force', 'off'):
            with self.assertRaises(ValueError):
                sim.checks.pool_profile(request)

    def test_exact_mapping(self):
        log = 'software IO TLB: mapped [mem 0xfa000000-0xfc000000] (32MB)\n'
        first = ('software IO TLB: area num 8.\n'
                 'software IO TLB: SWIOTLB bounce buffer size roundup to 32MB\n') + log
        check = sim.checks.check_pool
        self.assertEqual(check(first, log, 17), [(0xfa000000, 0xfc000000)])
        for original, changed in [('num 8', 'num 1'), ('32MB)', '17MB)'), ('roundup', 'size'),
                                  ('fa000000', 'fa000004'), ('fc000000', 'fb000000'),
                                  ('fa000000-0xfc000000', '100000000-0x102000000'),
                                  ('fa000000-0xfc000000', 'fa000001-0xfc000001')]:
            with self.subTest(changed=changed), self.assertRaises(ValueError):
                check(first.replace(original, changed), log.replace(original, changed), 17)
        for arguments in [(first, log, None), (first, log, 32), (first + log, log, 17),
                          (first, log + log, 17), (first, log.replace('0000', '1111'), 17)]:
            with self.assertRaises(ValueError):
                check(*arguments)

    def test_filtered_geometry(self):
        slot = self.shapes['slot']
        model = self.shapes[sim.FILTERED]
        delta = subtract(model.memory, slot.memory)
        self.assertFalse(subtract(slot.memory, model.memory))
        self.assertEqual(sim.b.KIB(delta), 122552)
        self.assertEqual(model.pools, slot.pools)
        self.assertFalse(subtract(delta, [sim.model.SCRATCH, sim.model.RAMDISK]))
        self.assertFalse(intersect(delta, [(0x51c00000, 0x51c52000)]))
        for a, z in delta:
            self.assertEqual(a >> 24, (z - 1) >> 24)
            self.assertGreaterEqual(a % (16 << 20), 6 << 20)
        self.assertEqual(self.shapes[sim.WIDE].pools, [sim.model.LOW_POOL, sim.model.HIGH_POOL])

    def test_totals(self):
        doc = self.results
        self.assertEqual(doc['reference'], sim.REFERENCE.name)
        summary = sim.summarize(doc, doc['boots'])
        for name, item in summary.items():
            self.assertEqual(doc[name], item)
        self.assertEqual(len(doc['boots'])*len(sim.REQUESTS), 30)
        row = doc['boots']['slot']
        self.assertEqual(row['16']['memtotal_kib'] - row['auto']['memtotal_kib'], 49728)
        for model, low, high in [(sim.WIDE, '16', '17'), (sim.FILTERED, '8', '9')]:
            margins = summary['by_layout'][model]['margin_kib']
            self.assertGreater(margins[low], 0)
            self.assertLess(margins[high], 0)

    def test_missing_or_inconsistent_measurements(self):
        for tamper in (lambda d: d.pop(sim.WIDE),
                       lambda d: d[sim.WIDE].pop('auto'),
                       lambda d: d['slot']['16'].update(cma_kib=0),
                       lambda d: d['slot']['16'].update(dtb_sha256=d['slot']['auto']['dtb_sha256']),
                       lambda d: d[sim.FILTERED]['32'].update(vfs_hash_kib=0),
                       lambda d: d['slot']['auto'].update(policy='rejected'),
                       lambda d: d['slot']['16'].update(low_managed_kib=1470444, high_managed_kib=2603468)):
            rows = deepcopy(self.results['boots'])
            tamper(rows)
            with self.assertRaises(ValueError):
                sim.summarize(self.results, rows)


if __name__ == '__main__':
    unittest.main()
