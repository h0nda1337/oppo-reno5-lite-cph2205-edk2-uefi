# SPDX-License-Identifier: BSD-2-Clause
"""Control comparisons for the disposable AAVMF guests, without starting QEMU."""
import unittest
from unittest.mock import patch

from test_linux_ram_screen import compare_split_band, measure


def comparison(**changes):
    def sample(*, split_band):
        extra = {'withheld': 0, 'pilot': 143304, 'full': 322372}[split_band]
        low = 2619456 + extra
        high = 3775976 - (4 if split_band == 'full' else 0)
        data = dict(inputs={'RESERVE.EFI': 'same'}, cma_kib=65536, ssmr_reserved_kib=409600,
                    sspm_fixed_kib=1024, sspm_band_kib=524288,
                    tail_efi_kib=317440, cma_reach_union_kib=0, efi_low_kib=low,
                    efi_high_kib=high, efi_total_kib=low + high, memtotal_kib=6154424 + extra)
        if split_band == 'full':
            data.update(changes)
        return data

    with patch('test_linux_ram_screen.measure', side_effect=sample):
        return compare_split_band()


class SplitBandTests(unittest.TestCase):
    def test_high_page_is_reported_separately(self):
        runs = comparison()['runs']
        self.assertEqual(runs['withheld']['delta_memtotal_kib'], 0)
        self.assertEqual(runs['pilot']['delta_efi_total_kib'], 143304)
        self.assertEqual(runs['full']['delta_efi_low_kib'], 322372)
        self.assertEqual(runs['full']['delta_efi_high_kib'], -4)
        self.assertEqual(runs['full']['delta_efi_total_kib'], 322368)

    def test_reject_changed_inputs_reservations_and_counts(self):
        for change in [
            dict(inputs={'RESERVE.EFI': 'different'}), dict(ssmr_reserved_kib=0),
            dict(sspm_fixed_kib=1020), dict(sspm_band_kib=524284),
            dict(cma_kib=0), dict(cma_reach_union_kib=4), dict(tail_efi_kib=317436),
            dict(efi_low_kib=2941824, efi_high_kib=3775976),  # Same total, wrong band.
            dict(efi_high_kib=3775968, efi_total_kib=6717796), dict(efi_total_kib=6717804),
            dict(memtotal_kib=6154424), dict(memtotal_kib=6154424 + 322376),
            dict(memtotal_kib=6219960), dict(memtotal_kib=6476151),
        ]:
            with self.subTest(change=change), self.assertRaises(ValueError):
                comparison(**change)

    def test_reject_incompatible_guests_before_building(self):
        options = dict(memory=7168, reserve_mib=400, tails=True, fence_candidates=True, split_band='pilot')
        for change in [dict(memory=4096), dict(reserve_mib=399), dict(tails=False),
                       dict(fence_candidates=False), dict(reserve_first_tail=True), dict(split_band='other')]:
            with self.subTest(change=change), self.assertRaises(ValueError):
                measure(media=None, firmware=None, **(options | change))


if __name__ == '__main__':
    unittest.main()
