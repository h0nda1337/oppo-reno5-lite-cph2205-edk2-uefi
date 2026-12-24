# SPDX-License-Identifier: BSD-2-Clause
from copy import deepcopy
import struct
import unittest

from inspect_coloros_zones import EVIDENCE, load
from inspect_lk_memory import intersect, subtract
import inspect_ram_budget as b
import ram_budget_checks as checks
import ram_budget_shapes as model
import ram_virt_direct as d

PUBLIC = EVIDENCE / 'ram-budget-model-2026-12-24.json'
LOW = 'cma: Reserved 64 MiB at 0x00000000fc000000 on node -1\n'
HIGH = 'Reserved memory: created CMA memory pool at 0x00000001a6000000, size 400 MiB\n'
FAIL = ('cma: Size (0x0000000019000000) of region at 0x00000001a6000000 exceeds limit '
        '(0x0000000100000000)\ncma: Failed to reserve 400 MiB on node -1\n')


class BudgetTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.shapes = model.scenarios()
        cls.result = load(PUBLIC)

    def test_pairs(self):
        self.assertEqual(len(self.shapes), 18)
        for root in model.PAIRS:
            normal = self.shapes[root]
            dual, bad = (self.shapes[root + mode] for mode in ('_separate', '_rejected'))
            self.assertEqual(dual.memory, bad.memory)
            self.assertEqual(normal.present + 409600, dual.present)
            self.assertFalse(intersect(normal.memory, [model.HIGH_POOL]))
            self.assertEqual(subtract(dual.memory, normal.memory), [model.HIGH_POOL])
            self.assertEqual(dual.pools, [model.LOW_POOL, model.HIGH_POOL])
            self.assertEqual(bad.pools, [])

    def test_disjoint_choices(self):
        g = model.groups()
        self.assertEqual(len(g['prefixes']), 30)
        self.assertEqual(len(g['low']), 8)
        for name, shape in self.shapes.items():
            with self.subTest(name=name):
                self.assertFalse(intersect(g['removed'], shape.memory))
                self.assertFalse(intersect(model.NOMAP, shape.normal))
                self.assertFalse(subtract(model.NOMAP, shape.memory))
                self.assertFalse(subtract(shape.pools, shape.normal))
        self.assertFalse(intersect(g['prefixes'], self.shapes['without_prefixes_separate'].memory))
        self.assertEqual(b.KIB(subtract(g['prefixes'], self.shapes['prefixes_except_guards'].memory)), 1920)
        self.assertFalse(subtract(self.shapes['buffers'].memory, self.shapes['temporary'].memory))

    def test_separate_pools_only_in_positive_guest(self):
        for shape in self.shapes.values():
            props = d.properties(shape, 294326)
            self.assertEqual(props[d.MEMORY]['reg'], d.reg(shape.memory))
            self.assertEqual(props['/chosen']['linux,initrd-end'], struct.pack('>Q', d.INITRD + 294326))
            self.assertIn(b'maxcpus=1', props['/chosen']['bootargs'])
            self.assertEqual(b'400M@' in props['/chosen']['bootargs'], shape.policy == 'rejected')
            self.assertEqual(d.POOL in props, shape.policy == 'separate')
            if d.POOL in props:
                self.assertEqual(props[d.POOL], {'compatible': b'shared-dma-pool\0',
                                                'reg': d.reg([model.HIGH_POOL]), 'reusable': b''})

    def test_policy_rejects_wrong_pool_even_with_same_total(self):
        cases = [(LOW, 'slot'), (LOW + HIGH, 'slot_separate'), (FAIL, 'slot_rejected')]
        for expected, name in cases:
            shape = self.shapes[name]
            self.assertEqual(checks.cma_log(expected, shape), shape.pools)
            for other in ('', expected * 2, expected.replace('0000', '0010'),
                          *(text for text, key in cases if key != name)):
                with self.assertRaises(ValueError, msg=name):
                    checks.cma_log(other, shape)

    def test_counters(self):
        summary = checks.summarize(self.result['boots'])
        self.assertEqual(summary['board_minus_direct_kib'], {n: 68 for n in model.CALIBRATION})
        for key, value in summary.items():
            self.assertEqual(self.result[key], value)
        gains = summary['direct_gain_over_slot_kib']
        self.assertFalse(any('rejected' in name for name in gains))
        self.assertEqual(gains['slot_separate'], 404704)
        self.assertLess(gains['without_prefixes_separate'] + summary['slot_measured_kib'], b.TARGET)
        self.assertGreater(gains['all_low_separate'] + summary['slot_measured_kib'], b.TARGET)

    def test_missing_case_and_false_positive(self):
        base = self.result['boots']
        for bad in (lambda r: r.pop('tail'), lambda r: r.pop('slot_rejected'),
                    lambda r: r['slot_rejected'].update(negative_control=False),
                    lambda r: r['slot_separate'].update(cma_kib=0),
                    lambda r: r['rank'].update(dtb_sha256=r['edge']['dtb_sha256']),
                    lambda r: r['high'].update(present_kib=r['rank']['present_kib']),
                    lambda r: r['all_low_separate'].update(upper_edge_held_kib=0),
                    lambda r: r['slot_rejected'].update(vfs_hash_kib=6144)):
            rows = deepcopy(base)
            bad(rows)
            with self.assertRaises(ValueError):
                checks.summarize(rows)

    def test_balanced_but_incorrect_gain(self):
        rows = deepcopy(self.result['boots'])
        row = rows['rank']
        row['memtotal_kib'] += 4
        row['low_managed_kib'] += 4
        row['boot_reserved_kib'] -= 4
        with self.assertRaises(ValueError):
            checks.summarize(rows)


if __name__ == '__main__':
    unittest.main()
