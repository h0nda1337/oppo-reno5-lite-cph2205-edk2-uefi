# SPDX-License-Identifier: BSD-2-Clause
"""Check the two controlled root orders, the accepted EFI maps and both BANK samples."""
from copy import deepcopy
import json
import unittest

import run_ram_order as order
from test_ram_layouts import example, HASHES


class RootOrder(unittest.TestCase):
    def test_directory_order_only(self):
        data, fat, root = example(16, 0)
        self.assertEqual(root, order.ROOT)
        data[root+32:root+64] = data[root:root+32]
        data[root:root+32] = b'QEMURAM    \x08' + bytes(20)
        expected = order.media.layout(data, HASHES)
        first = order.ordered(data, False)
        last = order.ordered(data, True)
        self.assertEqual(order.verify_pair(first, last), [511, 512])
        for disk in (first, last):
            self.assertEqual(order.media.layout(disk, HASHES), expected)
            with self.assertRaises(ValueError):
                order.ordered(disk, True)
        for pos in (0, fat, root, root + 32, root + 64, root + 64 + 26, order.END - 1, order.END,
                    min(expected['LINUX.EFI']) * 512):
            first[pos] ^= 1
            with self.subTest(pos=pos), self.assertRaises(ValueError):
                order.verify_pair(first, last)
            first[pos] ^= 1
        # Identical corruption in both rotations must still be rejected.
        for pos in (0, 11, 20, 26, 28):
            first[root+64+pos] ^= 1
            last[root+32+pos] ^= 1
            with self.subTest(empty=pos), self.assertRaises(ValueError):
                order.verify_pair(first, last)
            first[root+64+pos] ^= 1
            last[root+32+pos] ^= 1
        for pos in (root, root + 32, root + 52, root + 58, root + 64):
            data[pos] ^= 1
            with self.subTest(source=pos), self.assertRaises(ValueError):
                order.directory(data)
            data[pos] ^= 1


class Placement(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        base = order.banks.CONTROL
        cls.original = json.loads(base.read_text())
        cls.doc = json.loads(base.with_name('ram-order-2026-12-25.json').read_text())
        cls.phone = json.loads(base.with_name(order.AUDIT).read_text())['counters']
        cls.bank = json.loads(base.with_name(order.BANK).read_text())['counters']
        cls.first, cls.last = (cls.doc[key] for key in ('first', 'last'))

    def test_pair(self):
        d = self.doc
        self.assertEqual((d['physical_audit'], d['physical_bank']), (order.AUDIT, order.BANK))
        self.assertEqual(d['sha256'], self.original['sha256'])
        self.assertEqual(d['qemu'], self.original['qemu'])
        self.assertEqual((d['guest_resets'], d['empty_files'], d['changed_sectors']), (6, 27, [511, 512]))
        self.assertTrue(d['audit_matched_unobserved'])
        self.assertEqual(self.first['screen'], self.original['accepted']['screen'])
        self.assertEqual(self.first['observer']['exit_boot_services'],
                         self.original['accepted']['observer']['exit_boot_services'])
        diff = order.compare(self.first, self.last, self.phone, self.bank)
        self.assertEqual(diff, d['comparison'])
        self.assertEqual(diff['physical_audit_minus_last'], {'before_kib': -4})
        self.assertEqual(diff['last_minus_first_conventional_kib']['pre_load'], -8)
        for case in (self.first, self.last):
            self.assertEqual(case['media']['volume']['required']['metadata'], 6)
            self.assertEqual(case['linux']['memtotal_kib'], 4024252)
            proof = case['observer']['exit_boot_services']
            self.assertEqual(proof['after_primary']['descriptors_read'], case['linux']['descriptors'])
            self.assertEqual(proof['conventional_kib'][-1], proof['final_by_type_kib']['7'])
            self.assertEqual(int(proof['linux_pc'], 16) - int(proof['kernel_base'], 16), 0x1d240f0)

    def test_intervals(self):
        series = []
        for case in (self.first, self.last):
            obs = case['observer']
            rows = order.ranges.read(obs)
            self.assertEqual(order.checks.describe(rows), obs['physical_ranges'])
            series.append(set(rows))
            for key in ('physical_map_sha256', 'accepted_map_sha256'):
                proof = obs['exit_boot_services'] | {key: '0'*64}
                with self.subTest(key=key), self.assertRaises(ValueError):
                    order.ranges.read(obs | {'exit_boot_services': proof})
            with self.assertRaises(ValueError):
                order.ranges.read(obs | {'physical_ranges': obs['physical_ranges'][::-1]})
        self.assertEqual(len(series[0] & series[1]), 88)
        for bad in ('8 40000000 40001000 9', '1 40000001 40001000 9', '2 40002000 40001000 9',
                    '5 40000000 40001000 9', '7 40000000 40001000 0', '4 40000000 40001000 9 '):
            with self.subTest(row=bad), self.assertRaises(ValueError):
                order.ranges.decode(bad)

    def test_reject_mismatches(self):
        for path in ('screen', 'media.MSDC.done', 'observer.trace.maps.pre_load.conventional_kib',
                     'observer.exit_boot_services.kernel_copy_kib', 'observer.exit_boot_services.exit_status',
                     'observer.exit_boot_services.final_by_type_kib.4'):
            copy = deepcopy(self.last)
            keys = path.split('.')
            obj = copy
            for key in keys[:-1]:
                obj = obj[key]
            if path == 'screen':
                copy['screen'].pop()
            else:
                obj[keys[-1]] += 4
            with self.subTest(path=path), self.assertRaises(ValueError):
                order.compare(self.first, copy, self.phone, self.bank)
        for key in ('final_kib', 'before_kib', 'memtotal_kib'):
            with self.subTest(phone=key), self.assertRaises(ValueError):
                order.compare(self.first, self.last, self.phone | {key: self.phone[key]+4}, self.bank)

    def test_bank(self):
        d = self.doc['bank']
        self.assertEqual(d['archive_sha256'], order.banks.bank.ARCHIVE)
        self.assertEqual(d['observer_sha256'], order.build.sha(order.banks.SOURCE))
        traced, plain = d['last']
        order.check_media(traced['media'], plain['media'])
        for row in d['last']:
            self.assertEqual(row['shutdown'], 'guest-reset')
            self.assertEqual(row['counters'], order.banks.bank.accounting(row['screen']))
            for k in ('memtotal_kib', 'descriptors', 'by_type', 'general_by_type_kib', 'managed_kib'):
                self.assertEqual(row['counters'][k], self.bank[k])
        self.assertEqual(traced['handoff']['accepted_map_sha256'],
                         self.last['observer']['exit_boot_services']['accepted_map_sha256'])
        self.assertTrue(traced['matched_native_map'])
        self.assertNotIn('observed', plain)
        self.assertEqual(traced['observed']['distinct_dram_pages'], 917504)
        self.assertEqual(traced['observed']['descriptor_counts'], self.bank['by_type'])
        for direction in ('loads', 'stores'):
            self.assertEqual(traced['observed'][direction], 2 * 128 * order.banks.bank.SAMPLE)


if __name__ == '__main__':
    unittest.main()
