# SPDX-License-Identifier: BSD-2-Clause
"""Replay the AAVMF rank-edge controls with no device or emulator access."""
from copy import deepcopy
import json
from pathlib import Path
import unittest
from unittest.mock import patch

from linux_ram_accounting import check_phone_edge, edge_accounting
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

    def test_dedicated_edge_media(self):
        edge = json.loads((EVIDENCE / 'linux-edge-media-qemu-2026-12-24.json').read_text(encoding='utf-8'))
        for name in ('AAVMF', 'RESERVE.EFI', 'LINUX.EFI'):
            self.assertEqual(edge['inputs'][name], self.data['inputs'][name])
        self.assertNotEqual(edge['inputs']['INITRD.GZ'], self.data['inputs']['INITRD.GZ'])
        for cpu, groups in self.data['by_vcpu'].items():
            for memory, controls in groups.items():
                for mode, baseline in controls.items():
                    row = edge['by_vcpu'][cpu][memory][mode]
                    check_edge_layout(int(memory), mode, row, edge_media=True)
                    self.assertEqual({k: row[k] for k in baseline}, baseline)
                    for k in ('edge_low_kib', 'edge_high_kib', 'edge_acpi_kib', 'dramc_type'):
                        with self.subTest(k=k), self.assertRaises(ValueError):
                            check_edge_layout(int(memory), mode, row | {k: row[k]+4}, edge_media=True)

    def test_synthetic_edge_acpi_shift(self):
        # A synthetic conservation check, deliberately independent of board results.
        lines = ['LINUX EDGE KIB X 0 N 0', 'EFI LOW 1449960 HIGH 2734000', 'EFI TOTAL 4183960 GAP 98304',
                 'MEMTOTAL 3987340 CMA 65536', 'TAIL 317440 REACH 0 D 0', 'SSMR 409600 SWIOTLB 65536',
                 'F 1024 B 0 P 0 S 0 A 8', 'RANK 262144 HOLD 0 L 40', 'PRESENT 4323504 HELD 0 H 16100',
                 'BOOT 339632 RD 332 INIT 3136', 'TYPE 0 ATTR 0000000000000000', 'RESET IN 60 SECONDS']
        self.assertEqual(check_phone_edge(lines)['delta_rank_control_kib'], 16000)
        for idx, old, new in ((0, 'EDGE', 'RANK'), (4, 'D 0', 'D 8'), (4, 'D 0', 'D 7'),
                              (6, 'A 8', 'A 4'), (7, 'L 40', 'L 36'), (7, 'L 40', 'L 44'),
                              (8, '16100', '16104'), (8, '16100', '16096'), (8, '16100', '16099'),
                              (9, '339632', '339636')):
            corrupted = list(lines)
            corrupted[idx] = lines[idx].replace(old, new)
            with self.subTest(key=new), self.assertRaises(ValueError):
                check_phone_edge(corrupted)
        lines[0] = 'LINUX EDGE KIB X 8 N 1'
        lines[2] = 'EFI TOTAL 4183960 GAP 98296'
        lines[6] = 'F 1024 B 0 P 0 S 0 A 0'
        lines[8] = 'PRESENT 4323504 HELD 0 H 16108'
        lines[10] = 'TYPE 9 ATTR 0000000000000009'
        self.assertEqual(check_phone_edge(lines)['high_other_kib'], 8)
        lines[4] = 'TAIL 317440 REACH 0 D 8'
        self.assertEqual(edge_accounting(lines)['dramc_type'], 8)
        with self.assertRaises(ValueError):
            check_phone_edge(lines)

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
