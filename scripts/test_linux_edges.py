# SPDX-License-Identifier: BSD-2-Clause
"""Replay the AAVMF rank-edge controls with no device or emulator access."""
from copy import deepcopy
import json
from pathlib import Path
import unittest
from unittest.mock import patch

from test_linux_ram_screen import EDGES_KIB, check_edge_layout, compare_layouts

EVIDENCE = Path(__file__).resolve().parents[1] / 'evidence'


class RankEdgesTests(unittest.TestCase):
    def setUp(self):
        self.data = json.loads((EVIDENCE / 'linux-edges-qemu-2026-12-24.json').read_text(encoding='utf-8'))

    def replay(self, cpu, runs, modify=None):
        def measure(*args, split_band, smp=2):
            self.assertEqual(smp, int(cpu))
            row = {k: v for k, v in runs[split_band].items() if not k.startswith('delta_')}
            row['inputs'] = deepcopy(self.data['inputs'])
            if modify is not None and split_band == 'edges-both':
                modify(row)
            return row
        with patch('test_linux_ram_screen.measure', side_effect=measure):
            return compare_layouts(EDGES_KIB, smp=int(cpu))['runs']

    def test_virtual_controls(self):
        rank = json.loads((EVIDENCE / 'linux-rank-qemu-2026-12-15.json').read_text(encoding='utf-8'))
        for name in ('AAVMF', 'LINUX.EFI', 'INITRD.GZ'):
            self.assertEqual(self.data['inputs'][name], rank['inputs'][name])
        self.assertEqual(set(self.data['by_vcpu']), {'2', '8'})
        for cpu, groups in self.data['by_vcpu'].items():
            self.assertEqual(set(groups), {'6400', '7168'})
            for memory, runs in groups.items():
                self.assertEqual(set(runs), set(EDGES_KIB))
                for mode, row in runs.items():
                    self.assertEqual(row['guest_mib'], int(memory))
                    check_edge_layout(int(memory), mode, row)
                    actual = row['present_kib'] - row['boot_reserved_kib'] + row['initrd_freed_kib'] + row['init_freed_kib']
                    self.assertEqual(actual, row['memtotal_kib'])
                self.assertEqual(self.replay(cpu, runs), runs)
                self.assertEqual(runs['edges-high']['delta_memtotal_kib'], 16080)
                self.assertEqual(runs['edges-both']['delta_memtotal_kib'], 16120)

    def test_changed_map(self):
        row = self.data['by_vcpu']['8']['7168']['edges-both']
        for field in ('high_absent_kib', 'high_gap_kib', 'high_other_kib', 'rank_held_kib', 'rank_efi_kib',
                      'rank_unclassified_kib', 'ssmr_reserved_kib', 'efi_total_kib', 'residual_kib'):
            with self.subTest(field=field), self.assertRaises(ValueError):
                check_edge_layout(7168, 'edges-both', row | {field: row[field] + 4})

    def test_shifted_pages_overcredited_low_memory_or_changed_input(self):
        runs = self.data['by_vcpu']['2']['6400']
        for change in (lambda r: r.update(efi_low_kib=r['efi_low_kib'] - 4, efi_high_kib=r['efi_high_kib'] + 4),
                       lambda r: r.update(memtotal_kib=r['memtotal_kib'] + 4),
                       lambda r: r.update(memtotal_kib=r['memtotal_kib'] - 40),
                       lambda r: r.update(swiotlb_kib=0),
                       lambda r: r['inputs']['RESERVE.EFI'].update(sha256='0' * 64)):
            with self.assertRaises(ValueError):
                self.replay('2', runs, change)


if __name__ == '__main__':
    unittest.main()
