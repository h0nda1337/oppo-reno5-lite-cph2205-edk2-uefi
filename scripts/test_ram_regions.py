# SPDX-License-Identifier: BSD-2-Clause
"""Cross-check region accounting without running the VM or using a phone."""
from copy import deepcopy
import hashlib
import json
import struct
import unittest
from unittest.mock import patch

import ram_region_checks as rc


class Observer(unittest.TestCase):
    GOOD = """P 040000000 R
M 0 040080000 042c80000 N
R 0 040080100 040080200 N
R 1 040080308 040080310 N
P 040081000 M
M 1 047c80000 047d80000 Y
P 042c80000 X
end 2 2 1572864 0
"""

    def test_two_cursors(self):
        got = rc.parse(self.GOOD)
        self.assertEqual(got['memory_entries'], 2)
        self.assertEqual(got['flag_runs'], 3)
        self.assertEqual(got['reservations'], [['0x40080100', '0x40080200'], ['0x40080308', '0x40080310']])
        flags = [(0x40000000, 0x40081000, b'R'), (0x40081000, 0x42c80000, b'M'),
                 (0x42c80000, 0x1c0000000, b'X')]
        raw = b''.join(struct.pack('<QQc', *r) for r in flags)
        self.assertEqual(got['flags_sha256'], hashlib.sha256(raw).hexdigest())
        self.assertEqual(rc.pages.round_out([(int(a, 16), int(b, 16)) for a, b in got['reservations']]),
                         [(0x40080000, 0x40081000)])

    def test_cursor_rejects_skips_overlaps_and_unknown_flags(self):
        for old, new in (('M 1 ', 'M 2 '), ('R 1 ', 'R 0 '), ('040080308', '0400801ff'),
                         ('040080310 N', '040080310 Y'), ('047c80000', '047c80001'),
                         ('047d80000 Y', '1c0001000 Y'), ('047d80000 Y', '047d80000 Z'),
                         ('P 040000000', 'P 040001000'), ('040081000 M', '040081000 R'),
                         ('040081000 M', '042c81000 M'), ('040081000 M', '040081010 M'),
                         ('1572864 0', '1572863 0'), ('1572864 0', '1572864 1'),
                         ('end 2', 'end 3'), ('end 2', 'unexpected\nend 2')):
            with self.subTest(old=old, new=new), self.assertRaises(ValueError):
                rc.parse(self.GOOD.replace(old, new))
        for bad in ('', self.GOOD.rstrip() + '\n\n', self.GOOD.split('end')[0]):
            with self.assertRaises(ValueError):
                rc.parse(bad)

    def test_signature_covers_full_ranks(self):
        self.assertEqual(rc.signature({'M': [rc.LOW, rc.HIGH]}), rc.signature({'M': [rc.DRAM]}))
        for parts in ({'X': [rc.LOW]}, {'M': [rc.DRAM], 'R': [rc.HIGH]},
                      {'M': [(rc.DRAM[0] + 1, rc.DRAM[1])]}):
            with self.assertRaises(ValueError):
                rc.signature(parts)


class Ledger(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.record = json.loads(rc.PUBLIC.read_text())
        cls.inputs = cls.record['observations']
        cls.regions = rc.reconstruction(cls.inputs)

    def test_margins(self):
        self.assertEqual(rc.validate(self.record), self.record)
        total = self.record['full_kib']
        self.assertEqual(sum(total.values()), 6 << 20)
        self.assertEqual((total['managed'], total['held'], total['fringe']), (4024256, 196580, 10064))
        self.assertEqual(len(self.record['reserved_outside_present']), 9)
        for region in self.record['reserved_outside_present']:
            self.assertLessEqual(int(region['end_exclusive'], 16), 1 << 32)
        self.assertEqual(self.record['reserved_bytes'], 268400645)
        self.assertEqual(self.record['outward_rounding_bytes'], 6139)
        self.assertEqual(self.record['added_kib'], 0)

    def test_pfn_intersection_oracle(self):
        # Repeat by marking per-page categories in byte arrays instead of using interval subtraction.
        def marks(classes):
            buf = bytearray(rc.PFNS)
            for index, extents in enumerate(classes.values(), 1):
                for x, y in extents:
                    i, j = ((n-rc.DRAM[0]) // 4096 for n in (x, y))
                    self.assertFalse(any(buf[i:j]))
                    buf[i:j] = bytes([index]) * (j-i)
            self.assertNotIn(0, buf)
            return buf

        previous = json.loads(rc.recovery.PUBLIC.read_text())
        stock, _ = rc.recovery.inventory(previous['observations'])
        full = self.regions['512-16']
        a, b = marks(stock), marks(full)
        cells = self.record['recovery_to_full_kib']
        for side, start in (('low', 0), ('high', rc.PFNS // 2)):
            stop = start + rc.PFNS // 2
            tally = [[0] * (1 + len(full)) for _ in range(1 + len(stock))]
            for row, col in zip(a[start:stop], b[start:stop], strict=True):
                tally[row][col] += 4
            for i, old in enumerate(stock, 1):
                for j, now in enumerate(full, 1):
                    self.assertEqual(cells[side][old][now], tally[i][j])
        self.assertEqual(self.record['recovery_to_full']['shared_kib'], 3914976)

    def test_changed_page_sets(self):
        changes = self.record['other_to_full']
        self.assertEqual(changes['288-27']['only_first_kib'], 4)
        self.assertEqual(changes['288-27']['net_second_kib'], 0)
        self.assertEqual(changes['288-16']['only_second_kib'], 45128)
        relocation = rc.change(self.regions['288-16'], self.regions['288-27'])
        self.assertEqual(relocation['only_first_kib'], 45124)
        self.assertEqual(relocation['only_second_kib'], 45124)
        self.assertEqual(changes['512-16-short']['net_second_kib'], 4)
        self.assertEqual(self.inputs['512-16-short']['reservations'], self.inputs['512-16']['reservations'])
        self.assertNotEqual(self.inputs['512-16-short']['flags_sha256'], self.inputs['512-16']['flags_sha256'])

    def test_missing_byte_and_false_digests(self):
        for key, value in (('flags_sha256', '0' * 64), ('flag_runs', 1), ('memory_entries', 0),
                           ('memory_sha256', ''), ('reservations_sha256', '0' * 64),
                           ('reservations', [])):
            obs = deepcopy(self.inputs)
            obs['288-16'][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                rc.reconstruction(obs)
        obs = deepcopy(self.inputs)
        bounds = obs['288-16']['reservations'][-1]
        bounds[0] = hex(int(bounds[0], 16) + 1)
        with self.assertRaises(ValueError):
            rc.reconstruction(obs)
        with patch.object(rc, 'outward', lambda spans, width: rc.union(spans)), self.assertRaises(ValueError):
            rc.reconstruction(self.inputs)


if __name__ == '__main__':
    unittest.main()
