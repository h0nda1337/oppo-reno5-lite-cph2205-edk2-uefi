# SPDX-License-Identifier: BSD-2-Clause
"""Offline guarded-prefix parsing and virtual comparison regression tests."""
import json
from pathlib import Path
import unittest
from unittest.mock import patch

from linux_ram_accounting import check_phone_prefix, check_phone_rank, prefix_accounting
from test_linux_ram_screen import GUARDED_KIB, check_guarded_layout, compare_layouts

# This arithmetic fixture is intentionally different from any measurement.
SYNTHETIC = """LINUX PREFIX KIB X 8 N 1
EFI LOW 1632320 HIGH 2717892
EFI TOTAL 4350212 GAP 98296
MEMTOTAL 4142740 CMA 65536
TAIL 317440 REACH 0
SSMR 409600 SWIOTLB 65536
F 1024 B 0 P 182400 S 0
RANK 262144 HOLD 0 G 0
PRESENT 4489756 HELD 0
BOOT 350484 RD 332 INIT 3136
TYPE 9 ATTR 0000000000000009
RESET IN 60 SECONDS"""


class PrefixTests(unittest.TestCase):
    def test_decoder_separates_fences_and_unclassified_memory(self):
        data = check_phone_prefix(SYNTHETIC.splitlines())
        self.assertEqual(data['delta_rank_control_kib'], 171400)
        self.assertEqual(data['delta_efi_low_kib'], 182400)
        self.assertEqual(data['delta_efi_high_kib'], 0)
        self.assertEqual(data['residual_kib'], 0)
        self.assertEqual(data['fence_coverage_kib'], 0)
        self.assertEqual(data['high_other_kib'], 8)
        with self.assertRaises(ValueError):
            check_phone_rank(SYNTHETIC.splitlines())
        for value in (4, 14208):
            other = SYNTHETIC.replace('G 0', f'G {value}').splitlines()
            self.assertEqual(prefix_accounting(other)['fence_coverage_kib'], value)
            with self.assertRaises(ValueError):
                check_phone_prefix(other)
        for value in (-4, 1, 14212):
            with self.assertRaises(ValueError):
                prefix_accounting(SYNTHETIC.replace('G 0', f'G {value}').splitlines())

    def test_mutations_fail_closed(self):
        for before, after in [('PREFIX', 'RANK'), (' G 0', ''), ('G 0', 'G ０'), ('P 182400', 'P 182396'),
                              ('B 0', 'B 4'), ('S 0', 'S 4'), ('REACH 0', 'REACH 4'), ('317440', '317436'),
                              ('TYPE 9', 'TYPE 8'), ('N 1', 'N 2'), ('00000009', '00000008'),
                              ('409600', '409596'), ('HOLD 0', 'HOLD 4'), ('HELD 0', 'HELD 4'),
                              ('262144', '262140'), ('350484', '350480'), ('F 1024', 'F 1020'),
                              ('SWIOTLB 65536', 'SWIOTLB 32768'), ('CMA 65536', 'CMA 32768'),
                              ('RESET IN 60 SECONDS', 'RESET IN 5 SECONDS')]:
            with self.subTest(change=after), self.assertRaises(ValueError):
                check_phone_prefix(SYNTHETIC.replace(before, after).splitlines())
        low = SYNTHETIC.replace('1632320', '1632316').replace('4350212', '4350208')
        with self.assertRaises(ValueError):
            check_phone_prefix(low.splitlines())

    def test_virtual_runs(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/linux-prefix-qemu-2026-12-15.json'
        evidence = json.loads(path.read_text(encoding='utf-8'))
        self.assertEqual(set(evidence['by_vcpu']), {'2', '8'})
        self.assertEqual(set(evidence['inputs']), {'AAVMF', 'LINUX.EFI', 'INITRD.GZ', 'RESERVE.EFI'})
        for cpu, experiments in evidence['by_vcpu'].items():
            self.assertEqual(set(experiments), {'6400', '7168'})
            for memory, runs in experiments.items():
                self.assertEqual(set(runs), set(GUARDED_KIB))
                for name, counters in runs.items():
                    self.assertEqual(counters['guest_mib'], int(memory))
                    check_guarded_layout(int(memory), name, counters)
                    for key in ('fence_coverage_kib', 'rank_efi_kib', 'prefix_efi_kib', 'residual_kib'):
                        with self.subTest(key=key), self.assertRaises(ValueError):
                            check_guarded_layout(int(memory), name, counters | {key: counters[key] + 4})
                def replay(*args, split_band, smp=2):
                    self.assertEqual(smp, int(cpu))
                    original = {k: v for k, v in runs[split_band].items() if not k.startswith('delta_')}
                    return original | {'inputs': evidence['inputs']}
                with patch('test_linux_ram_screen.measure', side_effect=replay):
                    result = compare_layouts(GUARDED_KIB, smp=int(cpu))
                self.assertEqual(result['runs'], runs)
                self.assertEqual(runs['guard-half']['delta_memtotal_kib'], 91020)
                self.assertEqual(runs['guard-full']['delta_memtotal_kib'], 182040)


if __name__ == '__main__':
    unittest.main()
