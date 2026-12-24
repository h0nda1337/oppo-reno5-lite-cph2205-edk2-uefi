# SPDX-License-Identifier: BSD-2-Clause
"""Disjoint address-space accounting and separate RANK and EDGE transcriptions."""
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

    def test_edge_terms_reconcile_without_charging_the_boundary_again(self):
        record, screen = inputs()
        layers = record['outside_exclusions_kib'].copy()
        # Synthetic example with 148 KiB of extra kernel costs.
        updated = dict(screen, efi_low_kib=1449960, efi_high_kib=2734000, efi_total_kib=4183960,
                       edge_low_kib=40, edge_high_kib=16100, edge_acpi_kib=8, dramc_type=0,
                       present_kib=4323504, memtotal_kib=3987340, efi_minus_memtotal_kib=196620,
                       android_gap_kib=1758756, delta_rank_control_kib=16000)
        result = budget.compare_edges(layers, screen, updated)
        self.assertEqual(result['added_linux_kib'], 16000)
        self.assertEqual(result['added_efi_kib'], 16148)
        self.assertEqual(result['edge_comparison']['gap_terms_kib']['kernel_boundaries'], 0)
        self.assertEqual(result['reduction_by_term_kib']['efi_to_linux'], -148)
        self.assertEqual(layers, record['outside_exclusions_kib'])
        for key in ('efi_total_kib', 'edge_low_kib', 'edge_high_kib', 'edge_acpi_kib', 'dramc_type',
                    'present_kib', 'delta_rank_control_kib', 'android_gap_kib'):
            with self.subTest(key=key), self.assertRaises(ValueError):
                budget.compare_edges(layers, screen, updated | {key: updated[key] + 4})

    def test_physical_edges_match_screen_budget_and_vm_deltas(self):
        record, control = inputs()

        def read(name):
            return json.loads((EVIDENCE / name).read_text(encoding='ascii'))

        device = read('linux-edge-cph2205-2026-12-24.json')
        text = (EVIDENCE / device['transcription']).read_text(encoding='ascii')
        measured = budget.check_phone_edge(text.splitlines())
        self.assertEqual(measured, device['counters'])
        self.assertEqual(measured['edge_acpi_kib'], control['high_other_kib'])
        self.assertEqual(measured['high_other_kib'], 0)
        self.assertEqual(measured['android_gap_kib'], 1758636)
        result = budget.compare_edges(record['outside_exclusions_kib'], control, measured)
        self.assertEqual(result['added_efi_kib'], 16148)
        self.assertEqual(result['added_linux_kib'], 16120)
        self.assertEqual(result['reduction_by_term_kib']['efi_to_linux'], -28)
        del record['added_kib']
        self.assertEqual(record | result, read('ram-budget-edge-2026-12-24.json'))

        qemu = read('linux-edge-media-qemu-2026-12-24.json')
        self.assertEqual(device['media_sha256'], {name: qemu['inputs'][name]['sha256']
                                                  for name in ('LINUX.EFI', 'INITRD.GZ')})
        for cpus in ('2', '8'):
            for mib in ('6400', '7168'):
                vm = qemu['by_vcpu'][cpus][mib]['edges-both']
                self.assertEqual(vm['delta_memtotal_kib'], result['added_linux_kib'])
                self.assertEqual(vm['delta_efi_total_kib'], result['added_efi_kib'])
                self.assertEqual((vm['dramc_type'], measured['dramc_type']), (8, 0))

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
