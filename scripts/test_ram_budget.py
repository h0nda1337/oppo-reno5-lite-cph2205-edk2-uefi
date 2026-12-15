# SPDX-License-Identifier: BSD-2-Clause
"""Disjoint address-space accounting and the separate rank transcription."""
import json
from pathlib import Path
import unittest

import inspect_ram_budget as budget

EVIDENCE = Path(__file__).resolve().parents[1] / 'evidence'


def inputs():
    record = json.loads((EVIDENCE / 'ram-budget-rank-2026-12-15.json').read_text(encoding='ascii'))
    rows = (EVIDENCE / 'linux-rank-cph2205-2026-12-15.txt').read_text(encoding='ascii').splitlines()
    return record, budget.check_phone_rank(rows)


class BudgetTests(unittest.TestCase):
    def test_no_page_can_be_skipped_or_charged_twice(self):
        expected = [(0x1000, 0x5000)]
        groups = dict(a=[(0x1000, 0x2000), (0x3000, 0x5000)], b=[(0x2000, 0x3000)])
        self.assertEqual(budget.partition(groups, expected), dict(a=12, b=4))
        for span in ([], [(0x2001, 0x3000)], [(0x2000, 0x3001)], [(0, 0x1000)],
                     [(0x2000, 0x3000)] * 2, [(0x3000, 0x2000)],
                     [(0x2000, 0x2001), (0x2001, 0x3000)]):
            with self.subTest(span=span), self.assertRaises(ValueError):
                budget.partition(dict(groups, b=span), expected)

    def test_cumulative_bounds(self):
        record, _ = inputs()
        buckets = record['recovery_partition_kib']
        self.assertEqual(sum(buckets.values()), 6 * 1024 * 1024)
        self.assertEqual(record['installed_kib'], sum(buckets.values()))
        self.assertEqual(record['android_target_kib'], budget.TARGET)
        bounds = budget.ceilings(buckets)
        self.assertEqual(bounds, record['cumulative_exclusions'])
        self.assertEqual([item['shortfall_kib'] for item in bounds.values()], [1144, 1660, 37052, 39100])
        self.assertEqual(bounds['alternate']['ceiling_kib'], buckets['remaining'])
        self.assertEqual(sum(record['outside_exclusions_kib'].values()), buckets['remaining'])
        recovery = json.loads((EVIDENCE / 'linux-recovery-ram-cph2205-2026-12-15.json').read_text(encoding='ascii'))
        self.assertEqual(buckets['fixed_no_map'] + buckets['other_requests'], recovery['boot']['removed_kib'])
        self.assertEqual(buckets['ssmr'], recovery['CmaTotal'])

    def test_gap_closes(self):
        record, screen = inputs()
        layers = record['outside_exclusions_kib']
        self.assertEqual(layers['historical_candidates'], sum(record['historical_candidates_kib'].values()))
        self.assertEqual(layers['kernel_boundaries'], budget.KIB(budget.BOUNDARIES))
        self.assertEqual(layers['native_extra'], budget.KIB(budget.EXTRA))
        self.assertEqual(layers['native_image_pool'], budget.KIB(budget.INITIAL))
        self.assertEqual(len(budget.EXTRA), 40)
        self.assertEqual(budget.KIB(budget.TAILS), screen['tail_efi_kib'])
        self.assertEqual(record['rank_comparison'], budget.reconcile(layers, screen))
        terms = record['rank_comparison']['gap_terms_kib']
        self.assertEqual(terms['policy_minimum'], record['cumulative_exclusions']['alternate']['shortfall_kib'])
        self.assertEqual(sum(terms.values()), 1774756)
        self.assertEqual(record['added_kib'], 0)

    def test_inconsistent_rank_boot(self):
        record, screen = inputs()
        for key, value in (('efi_low_kib', 0), ('efi_low_kib', 1 << 24), ('efi_high_kib', 1 << 24),
                           ('memtotal_kib', 0), ('residual_kib', 4), ('android_gap_kib', 0),
                           ('efi_minus_memtotal_kib', 0), ('efi_total_kib', 1)):
            with self.subTest(key=key), self.assertRaises(ValueError):
                budget.reconcile(record['outside_exclusions_kib'], dict(screen, **{key: value}))


if __name__ == '__main__':
    unittest.main()
