# SPDX-License-Identifier: BSD-2-Clause
"""Physical CPH2205 control and independent AAVMF memory comparisons."""
import json
from pathlib import Path
import unittest
from unittest.mock import patch

from linux_ram_accounting import accounting, check_phone_control
from test_linux_ram_screen import (HIGH_KIB, PREFIX_KIB, check_high_layout, check_prefix_layout,
                                  compare_layouts, measure)


def rows(mode='control'):
    low, high, reserved, total, prefix, split = {
        'control': (2423808, 2989544, 1370512, 5186552, 0, 0),
        'expanded': (2606208, 2989544, 1188472, 5368592, 182400, 0),
        'combined': (2928580, 2989540, 866744, 5690320, 182400, 322372),
    }[mode]
    return [
        'LINUX RAM ACCOUNTING KIB', f'EFI LOW {low} HIGH {high}', f'EFI TOTAL {low + high}',
        f'MEMTOTAL {total} CMA 65536', 'TAIL 317440 REACH 0', 'SSMR 409600 SWIOTLB 65536',
        'SSPM FIXED 1024 BAND 524288', f'PREFIX {prefix} SPLIT {split}', 'PRESENT 6553600',
        f'BOOT RESERVED {reserved}', 'FREED INITRD 328 INIT 3136', 'RESET IN 60 SECONDS',
    ]


def comparison(**changes):
    def sample(*, split_band):
        data = accounting(rows(split_band))
        check_prefix_layout(6400, split_band, data)
        data['inputs'] = {'AAVMF': 'same'}
        if split_band == 'combined':
            data.update(changes)
        return data

    with patch('test_linux_ram_screen.measure', side_effect=sample):
        return compare_layouts(PREFIX_KIB)['runs']


def high_rows(mode):
    gain = HIGH_KIB[mode]
    held = 98304 - gain
    lines = rows()
    lines[1] = f'EFI LOW 2423808 HIGH {2989544 - held}'
    lines[2] = f'EFI TOTAL {5413352 - held} GAP {gain}'
    lines[3] = f'MEMTOTAL {5186552 - held} CMA 65536'
    lines[8] += f' HELD {held}'
    lines[9] = f'BOOT RESERVED {1370512 + held}'
    return lines


class AccountingTests(unittest.TestCase):
    def test_recorded_high_sweeps(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/linux-ram-high-gap-qemu-2026-12-14.json'
        record = json.loads(path.read_text(encoding='ascii'))
        self.check_high_sweeps(record['inputs'], record['by_guest_mib'])

    def test_high_boot_stopped_before_linux(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/linux-high-cph2205-2026-12-15.json'
        record = json.loads(path.read_text(encoding='ascii'))
        self.assertEqual(record['ram_high'], 'PASS')
        self.assertEqual(record['plan_kib'], record['verified_low_kib'] + record['verified_high_kib'])
        self.assertEqual(record['occupied_kib'], 0)
        end = int(record['high_end_exclusive'], 16)
        self.assertEqual(end - int(record['high_start'], 16), record['verified_high_kib'] * 1024)
        self.assertEqual(end - int(record['acpi']['rsdp'], 16), 4096 * record['acpi']['pages'])
        self.assertIn('REJECTED BEFORE LOADIMAGE', record['map'])
        self.assertFalse(record['linux_started'])
        self.assertIsNone(record['memtotal_kib'])

    def test_recorded_high_media_sweeps(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/linux-high-qemu-2026-12-15.json'
        record = json.loads(path.read_text(encoding='ascii'))
        self.assertEqual(set(record['by_vcpu']), {'2', '8'})
        for cpu, guests in record['by_vcpu'].items():
            with self.subTest(vcpus=cpu):
                self.check_high_sweeps(record['inputs'], guests)

    def check_high_sweeps(self, inputs, guests):
        self.assertEqual(set(guests), {'6400', '7168'})
        for mib in (6400, 7168):
            runs = guests[str(mib)]
            self.assertEqual(runs.keys(), HIGH_KIB.keys())
            for mode, data in runs.items():
                check_high_layout(mib, mode, data)
                self.assertEqual(data['memtotal_kib'], data['present_kib'] - data['boot_reserved_kib']
                                 + data['initrd_freed_kib'] + data['init_freed_kib'])
                measured = {'high-withheld': 0, 'high-half': 49056, 'high-full': 98112}
                self.assertEqual(data['delta_memtotal_kib'], measured[mode])

            def sample(*, split_band):
                return dict(runs[split_band], inputs=inputs)

            with patch('test_linux_ram_screen.measure', side_effect=sample):
                self.assertEqual(compare_layouts(HIGH_KIB)['runs'], runs)

    def test_high_controls(self):
        def sample(*, split_band):
            data = accounting(high_rows(split_band))
            check_high_layout(6400, split_band, data)
            return dict(data, inputs={'AAVMF': 'same'})

        with patch('test_linux_ram_screen.measure', side_effect=sample):
            runs = compare_layouts(HIGH_KIB)['runs']
        for mode, gain in HIGH_KIB.items():
            self.assertEqual(runs[mode]['delta_efi_low_kib'], 0)
            self.assertEqual(runs[mode]['delta_efi_high_kib'], gain)
            self.assertEqual(runs[mode]['delta_memtotal_kib'], gain)
        for key in ('high_gap', 'high_held', 'efi_high', 'ssmr_reserved', 'prefix_efi', 'split_efi'):
            with self.subTest(key=key), self.assertRaises(ValueError):
                check_high_layout(6400, 'high-half', runs['high-half'] | {key + '_kib': 4})
        for moved in (0, 4):
            def changed(*, split_band):
                data = sample(split_band=split_band)
                if split_band == 'high-half':
                    data['efi_low_kib'] += moved
                    data['efi_high_kib'] -= 4
                    data['efi_total_kib'] += moved - 4
                return data

            with patch('test_linux_ram_screen.measure', side_effect=changed), self.assertRaises(ValueError):
                compare_layouts(HIGH_KIB)

    def test_high_counters_are_paired_and_bounded(self):
        lines = high_rows('high-full')
        for index, value in [(2, rows()[2]), (8, rows()[8]), (8, 'PRESENT 6553600 HELD 4'),
                             (2, 'EFI TOTAL 5413352 GAP 98303')]:
            with self.subTest(value=value), self.assertRaises(ValueError):
                accounting(lines[:index] + [value] + lines[index + 1:])
        with self.assertRaises(ValueError):
            check_high_layout(6400, 'high-full', accounting(rows()))

    def test_high_lab_requires_all_counters_and_a_distinct_profile(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/linux-ram-accounting-cph2205-2026-12-14.txt'
        lines = path.read_text(encoding='ascii').splitlines()
        with self.assertRaises(ValueError):
            check_phone_control(lines, high=True)
        # Synthetic extension of the measured control, not a board result.
        lines[1:4] = ['EFI LOW 1187776 HIGH 2717892', 'EFI TOTAL 3905668 GAP 98304',
                      'MEMTOTAL 3715852 CMA 65536']
        lines[8:10] = ['PRESENT 4045212 HELD 0', 'BOOT RESERVED 332824']
        high = check_phone_control(lines, high=True)
        self.assertEqual(high['delta_efi_high_kib'], 98304)
        self.assertEqual(high['delta_efi_low_kib'], 0)
        self.assertEqual(high['delta_previous_tails_kib'], 98112)
        self.assertEqual(high['residual_kib'], 0)
        with self.assertRaises(ValueError):
            check_phone_control(lines)
        for index, text in ((1, 'EFI LOW 1187776 HIGH 2717896'), (2, 'EFI TOTAL 3905668 GAP 98300'),
                            (4, 'TAIL 317436 REACH 0'), (5, 'SSMR 409596 SWIOTLB 65536'),
                            (6, 'SSPM FIXED 1024 BAND 4'), (8, 'PRESENT 4045212 HELD 4'),
                            (8, 'PRESENT 4045212'), (5, 'SSMR 409600 SWIOTLB 32768')):
            with self.subTest(text=text), self.assertRaises(ValueError):
                check_phone_control(lines[:index] + [text] + lines[index + 1:], high=True)

    def test_high_phone_observation_does_not_certify_the_window(self):
        folder = Path(__file__).resolve().parents[1] / 'evidence'
        record = json.loads((folder / 'linux-high-v2-cph2205-2026-12-15.json').read_text(encoding='ascii'))
        self.assertEqual(record['ram_high'], 'PASS')
        self.assertTrue(record['linux_started'])
        self.assertEqual(record['plan_kib'], record['verified_low_kib'] + record['verified_high_kib'])
        self.assertEqual(record['verified_high_kib'], 98304)
        self.assertEqual(record['occupied_kib'], 0)
        self.assertLessEqual(int(record['acpi']['rsdp'], 16) + 4096 * record['acpi']['pages'],
                             int(record['high_start'], 16))
        lines = (folder / record['transcription']).read_text(encoding='ascii').splitlines()
        counters = check_phone_control(lines, observe_high=True)
        self.assertEqual(counters['memtotal_kib'], record['memtotal_kib'])
        self.assertEqual(counters['delta_efi_high_kib'], 98304)
        self.assertEqual(counters['delta_efi_low_kib'], 0)
        self.assertEqual(counters['high_unclassified_kib'], 8)
        self.assertEqual(counters['delta_boot_reserved_kib'], 2240)
        self.assertEqual(counters['delta_previous_tails_kib'], 96064)
        self.assertEqual(counters['residual_kib'], 0)
        self.assertEqual(counters['android_gap_kib'], 2032292)
        for mode in ({}, dict(high=True), dict(high=True, observe_high=True)):
            with self.assertRaises(ValueError):
                check_phone_control(lines, **mode)
        for index, text in ((1, 'EFI LOW 1187780 HIGH 2717888'), (2, 'EFI TOTAL 3905668 GAP 0'),
                            (8, 'PRESENT 4045212 HELD 4'), (8, 'PRESENT 4045208 HELD 0'),
                            (5, 'SSMR 409596 SWIOTLB 65536'), (6, 'SSPM FIXED 1024 BAND 4'),
                            (4, 'TAIL 317440 REACH 4')):
            with self.subTest(text=text), self.assertRaises(ValueError):
                check_phone_control(lines[:index] + [text] + lines[index + 1:], observe_high=True)

    def test_cph2205_control_20261214(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/linux-ram-accounting-cph2205-2026-12-14.txt'
        counters = check_phone_control(path.read_text(encoding='ascii').splitlines())
        self.assertEqual(counters['efi_low_kib'], 1187776)
        self.assertEqual(counters['efi_high_kib'], 2619588)
        self.assertEqual(counters['efi_total_kib'], 3807364)
        self.assertEqual(counters['memtotal_kib'], 3617740)
        self.assertEqual(counters['present_minus_efi_kib'], 139544)
        self.assertEqual(counters['efi_minus_memtotal_kib'], 189624)
        self.assertEqual(counters['delta_previous_tails_kib'], 0)
        self.assertEqual(counters['android_gap_kib'], 2128356)
        self.assertEqual(counters['residual_kib'], 0)
        lines = path.read_text(encoding='ascii').splitlines()
        lines[2] += ' GAP 0'
        lines[8] += ' HELD 0'
        self.assertEqual(check_phone_control(lines)['memtotal_kib'], 3617740)
        for index in (2, 8):
            with self.assertRaises(ValueError):
                check_phone_control(lines[:index] + [lines[index][:-1] + '4'] + lines[index + 1:])

    def test_synthetic_phone_geometry_is_distinct_from_virt(self):
        # Synthetic figures for the parser, not a measurement from the board.
        lines = rows()
        lines[1:4] = ['EFI LOW 1200000 HIGH 2600000', 'EFI TOTAL 3800000', 'MEMTOTAL 3600000 CMA 65536']
        lines[6] = 'SSPM FIXED 1024 BAND 0'
        lines[8:10] = ['PRESENT 4300000', 'BOOT RESERVED 703464']
        data = check_phone_control(lines)
        self.assertEqual(data['residual_kib'], 0)
        self.assertEqual(data['delta_previous_tails_kib'], -17740)
        self.assertEqual(data['android_gap_kib'], 2146096)
        lines[9] = 'BOOT RESERVED 703468'
        self.assertEqual(check_phone_control(lines)['residual_kib'], 4)
        for index, value in [
            (4, 'TAIL 317436 REACH 0'), (4, 'TAIL 317440 REACH 4'),
            (5, 'SSMR 409596 SWIOTLB 65536'), (6, 'SSPM FIXED 1020 BAND 0'),
            (6, 'SSPM FIXED 1024 BAND 4'), (7, 'PREFIX 4 SPLIT 0'), (8, 'PRESENT 6291460'),
            (1, 'EFI LOW 800000 HIGH 3000000'), (1, 'EFI LOW 3000000 HIGH 800000'),
        ]:
            with self.subTest(value=value), self.assertRaises(ValueError):
                check_phone_control(lines[:index] + [value] + lines[index + 1:])
        for mode in PREFIX_KIB:
            with self.subTest(mode=mode), self.assertRaises(ValueError):
                check_phone_control(rows(mode))

    def test_low_deltas_and_signed_high_page(self):
        runs = comparison()
        self.assertEqual(runs['control']['present_minus_efi_kib'], 1140248)
        self.assertEqual(runs['control']['efi_minus_memtotal_kib'], 226800)
        self.assertEqual(runs['expanded']['delta_memtotal_kib'], 182040)
        self.assertEqual(runs['combined']['delta_efi_low_kib'], 504772)
        self.assertEqual(runs['combined']['delta_efi_high_kib'], -4)
        self.assertEqual(runs['combined']['delta_memtotal_kib'], 503768)
        for data in runs.values():
            self.assertEqual(data['residual_kib'], 0)

    def test_report_signed_residual_but_reject_it_in_control(self):
        for delta in (-4, 4, 65536):
            lines = rows()
            lines[3] = f'MEMTOTAL {5186552 + delta} CMA 65536'
            counters = accounting(lines)
            self.assertEqual(counters['residual_kib'], delta)
            with self.assertRaises(ValueError):
                check_prefix_layout(6400, 'control', counters)

    def test_reject_bad_rows_and_totals(self):
        lines = rows()
        for report in [lines[:-1], lines + [''], lines[::-1], lines[:3] + lines[2:]]:
            with self.assertRaises(ValueError):
                accounting(report)
        for index, value in [
            (1, 'EFI LOW 2423808 HIGH 2989544 extra'), (2, 'EFI TOTAL 5413348'),
            (3, 'MEMTOTAL 5186553 CMA 65536'), (3, 'MEMTOTAL 5186552 CMA 0'),
            (4, 'TAIL 317444 REACH 0'), (5, 'SSMR 409600 SWIOTLB 0'),
            (6, 'SSPM FIXED 1028 BAND 524288'), (7, 'PREFIX 182404 SPLIT 0'),
            (7, 'PREFIX 0 SPLIT 322376'), (8, 'PRESENT 5413348'),
            (9, 'BOOT RESERVED 65536'), (10, 'FREED INITRD 0 INIT 3136'),
        ]:
            with self.subTest(value=value), self.assertRaises(ValueError):
                accounting(lines[:index] + [value] + lines[index + 1:])

    def test_reject_changed_guards_and_profile(self):
        data = accounting(rows('combined'))
        for name in ('prefix_efi', 'split_efi', 'sspm_fixed', 'sspm_band', 'ssmr_reserved',
                     'tail_efi', 'cma_reach_union', 'efi_low', 'efi_high', 'present'):
            key = name + '_kib'
            with self.subTest(key=key), self.assertRaises(ValueError):
                check_prefix_layout(6400, 'combined', data | {key: 0 if data[key] else 4})
        with self.assertRaises(ValueError):
            check_prefix_layout(6400, 'control', data)
        with self.assertRaises(ValueError):
            measure(None, 6400, None, 400, False, False, True, 'expanded')

    def test_reject_changed_comparison_controls(self):
        for change in [
            dict(inputs={'AAVMF': 'other'}), dict(cma_kib=65532), dict(swiotlb_kib=32768),
            dict(init_freed_kib=3132), dict(initrd_freed_kib=332), dict(efi_low_kib=2928576),
            dict(efi_high_kib=2989536, efi_total_kib=5918116),
        ]:
            with self.subTest(change=change), self.assertRaises(ValueError):
                comparison(**change)


if __name__ == '__main__':
    unittest.main()
