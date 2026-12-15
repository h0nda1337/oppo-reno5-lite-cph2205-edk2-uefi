# SPDX-License-Identifier: BSD-2-Clause
"""Physical rank transcription, synthetic rows and AAVMF control groups. No device I/O."""
from copy import deepcopy
import json
from pathlib import Path
import unittest
from unittest.mock import patch

from linux_ram_accounting import check_phone_rank, rank_accounting
from test_linux_ram_screen import RANK_KIB, check_rank_layout, compare_layouts


SYNTHETIC = """LINUX RANK KIB X 8 N 1
EFI LOW 1449920 HIGH 2717892
EFI TOTAL 4167812 GAP 98296
MEMTOTAL 3975436 CMA 65536
TAIL 317440 REACH 0
SSMR 409600 SWIOTLB 65536
F 1024 B 0 P 0 S 0
RANK 262144 HOLD 0
PRESENT 4307356 HELD 0
BOOT 335388 RD 332 INIT 3136
TYPE 6 ATTR 8000000000000008
RESET IN 60 SECONDS"""


def inputs():
    path = Path(__file__).resolve().parents[1] / 'evidence/linux-rank-qemu-2026-12-15.json'
    return json.loads(path.read_text(encoding='utf-8'))


class RankScreenTests(unittest.TestCase):
    def test_physical_display_is_distinct_from_simulation(self):
        folder = Path(__file__).resolve().parents[1] / 'evidence'
        photo = json.loads((folder / 'linux-rank-cph2205-2026-12-15.json').read_text(encoding='utf-8'))
        self.assertEqual(photo['transcription'], 'linux-rank-cph2205-2026-12-15.txt')
        result = check_phone_rank((folder / photo['transcription']).read_text(encoding='ascii').splitlines())
        self.assertEqual(photo['ram_rank'], 'PASS')
        self.assertEqual(photo['occupied_kib'], 0)
        self.assertEqual(photo['plan_kib'], photo['verified_low_kib'] + photo['verified_high_kib'])
        self.assertEqual(photo['verified_low_kib'], result['tail_efi_kib'] + result['rank_efi_kib'])
        self.assertEqual(photo['verified_high_kib'], result['high_gap_kib'] + result['high_other_kib'])
        self.assertEqual(result['residual_kib'], 0)
        self.assertEqual(result['high_other_type'], 9)
        self.assertEqual(result['high_other_count'], 1)
        self.assertEqual(result['high_other_attributes'], '0x0000000000000009')
        self.assertEqual(result['delta_high_control_kib'], 257536)
        self.assertEqual(result['android_gap_kib'], 1774756)
        for key in ('memtotal_kib', 'delta_high_control_kib', 'android_gap_kib'):
            self.assertEqual(result[key], photo[key])
        for key, field in [('type', 'type'), ('count', 'count'), ('attribute', 'attributes'), ('kib', 'kib')]:
            self.assertEqual(photo['high_other'][key], result['high_other_' + field])
        binary = inputs()['inputs']
        self.assertEqual(photo['media_sha256'], {n: binary[n]['sha256'] for n in ('LINUX.EFI', 'INITRD.GZ')})
        self.assertEqual(photo['restore']['temporary_files_removed'], 2)
        self.assertTrue(photo['restore']['stock_recovery_write_acknowledged'])
        self.assertTrue(photo['restore']['android_boot_completed'])
        self.assertFalse(photo['restore']['partition_readback'])

    def test_synthetic_report(self):
        data = check_phone_rank(SYNTHETIC.splitlines())
        self.assertEqual(data['delta_efi_low_kib'], 262144)
        self.assertEqual(data['delta_efi_high_kib'], 0)
        self.assertEqual(data['delta_high_control_kib'], 261632)
        self.assertEqual(data['residual_kib'], 0)
        self.assertEqual(data['high_other_kib'], 8)
        self.assertEqual(data['high_other_type'], 6)
        self.assertEqual(data['high_other_attributes'], '0x8000000000000008')
        self.assertEqual(data['high_absent_kib'], 0)
        self.assertEqual(data['rank_unclassified_kib'], 0)
        mixed = SYNTHETIC.replace('N 1', 'N 2').replace('TYPE 6', 'TYPE 255')
        self.assertEqual(check_phone_rank(mixed.splitlines())['high_other_type'], 255)
        absent = SYNTHETIC.replace('X 8 N 1', 'X 0 N 0').replace('6 ATTR 8', '0 ATTR 0').replace('0008\n', '0000\n')
        self.assertEqual(rank_accounting(absent.splitlines())['high_absent_kib'], 8)
        with self.assertRaises(ValueError):
            check_phone_rank(absent.splitlines())
        full = absent.replace('GAP 98296', 'GAP 98304')
        self.assertEqual(check_phone_rank(full.splitlines())['high_other_kib'], 0)

    def test_invalid_descriptor_and_screen(self):
        cases = [('N 1', 'N 3'), ('N 1', 'N 0'), ('X 8', 'X 12'), ('TYPE 6', 'TYPE 255'),
                 ('TYPE 6', 'TYPE 16'), ('ATTR 8', 'ATTR f'), ('ATTR 8', 'ATTR '),
                 ('RANK 262144', 'RANK 262145'), ('HOLD 0', 'HOLD 4'), ('HELD 0', 'HELD 4'),
                 ('GAP 98296', 'GAP 98298'), (' TOTAL 4167812', ' TOTAL 4167816'),
                 ('6 ATTR 8', '0 ATTR 0'), ('INIT 3136', 'INIT 000003136')]
        cases += [('6 ATTR 8', f'{kind} ATTR 0') for kind in (1, 2, 3, 4, 7)]
        for before, after in cases:
            with self.subTest(change=after), self.assertRaises(ValueError):
                rank_accounting(SYNTHETIC.replace(before, after).splitlines())
        rows = SYNTHETIC.splitlines()
        for bad in (rows[1:], rows + rows[:1], rows[:7] + rows[6:7] + rows[8:]):
            with self.assertRaises(ValueError):
                rank_accounting(bad)

    def test_profile_drift_and_visible_residual(self):
        for before, after in [('262144 HOLD 0', '262140 HOLD 4'), ('262144 HOLD 0', '262140 HOLD 0'),
                              ('REACH 0', 'REACH 4'), ('CMA 65536', 'CMA 65532'),
                              ('SSMR 409600', 'SSMR 409596'), ('B 0', 'B 4'), ('P 0', 'P 4'),
                              ('SWIOTLB 65536', 'SWIOTLB 32768'), ('4307356', '4307352')]:
            with self.subTest(change=after), self.assertRaises(ValueError):
                check_phone_rank(SYNTHETIC.replace(before, after).splitlines())
        changed = check_phone_rank(SYNTHETIC.replace('335388', '335384').splitlines())
        self.assertEqual(changed['residual_kib'], -4)

    def test_virtual_profiles(self):
        evidence = inputs()
        self.assertEqual(set(evidence['by_vcpu']), {'2', '8'})
        self.assertEqual(set(evidence['inputs']), {'AAVMF', 'LINUX.EFI', 'INITRD.GZ', 'RESERVE.EFI'})
        for cpu, experiments in evidence['by_vcpu'].items():
            self.assertEqual(set(experiments), {'6400', '7168'})
            for memory, runs in experiments.items():
                self.assertEqual(set(runs), set(RANK_KIB))
                for name, counters in runs.items():
                    self.assertEqual(counters['guest_mib'], int(memory))
                    check_rank_layout(int(memory), name, counters)
                    with self.assertRaises(ValueError):
                        check_rank_layout(int(memory), name, counters | {'rank_unclassified_kib': 4})
                def replay(*args, split_band, smp=2):
                    self.assertEqual(smp, int(cpu))
                    result = {k: v for k, v in runs[split_band].items() if not k.startswith('delta_')}
                    return result | {'inputs': evidence['inputs']}
                with patch('test_linux_ram_screen.measure', side_effect=replay):
                    result = compare_layouts(RANK_KIB, smp=int(cpu))
                self.assertEqual(result['runs'], runs)
                self.assertEqual(runs['rank-full']['delta_memtotal_kib'], 261632)

    def test_virtual_comparison_detects_moving_high_or_changed_image(self):
        evidence = inputs()
        runs = evidence['by_vcpu']['2']['6400']
        for key in ('efi_high_kib', 'efi_low_kib', 'swiotlb_kib', 'initrd_freed_kib', 'inputs'):
            def replay(*args, split_band):
                run = deepcopy(runs[split_band] | {'inputs': evidence['inputs']})
                if split_band == 'rank-full':
                    if key == 'inputs':
                        run[key]['INITRD.GZ']['sha256'] = '0' * 64
                    else:
                        run[key] += 4
                return run
            with patch('test_linux_ram_screen.measure', side_effect=replay), self.subTest(key=key):
                with self.assertRaises(ValueError):
                    compare_layouts(RANK_KIB)


if __name__ == '__main__':
    unittest.main()
