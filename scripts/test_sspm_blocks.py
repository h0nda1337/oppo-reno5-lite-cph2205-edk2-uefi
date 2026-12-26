# SPDX-License-Identifier: BSD-2-Clause
"""Recheck each possible offset without kernel or device access."""
from copy import deepcopy
import struct
import unittest

import inspect_sspm_blocks as blocks


class SSPMBlocks(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.record = blocks.load(blocks.PUBLIC)
        cls.bases = blocks.candidates(blocks.load(blocks.SOURCE))

    def test_occupancy(self):
        verified = blocks.validate(self.record)
        self.assertEqual(verified['conditional_lk_overlap']['touching_lk'], 88)
        self.assertEqual(verified['conditional_lk_overlap']['avoiding_lk'], 16)
        self.assertEqual(verified['added_kib'], 0)
        self.assertEqual(verified['observed_recovery_overlap_kib'], 0)
        self.assertEqual(len(self.bases), 104)
        self.assertEqual([x['starts'] for x in verified['intervals']], [5, 40, 64])
        first, _, last = verified['intervals']
        self.assertEqual(list(first['blocks']), ['SSPM'])
        self.assertEqual(set(last['blocks']), {'MET', 'SMI', 'padding'})
        self.assertEqual(last['blocks']['MET']['union_kib'], 4052)
        self.assertEqual(last['blocks']['SMI']['union_kib'], 2304)
        self.assertEqual(last['outside_named_blocks_kib'], 8)

    def test_page_oracle(self):
        # Direct set membership instead of interval arithmetic, including
        # blocks smaller than one page and boundaries shared by two owners.
        for (a, b), report in zip(blocks.FOCUS, self.record['intervals'], strict=True):
            seen = set()
            for base in self.bases:
                pos = base
                for name, length in (blocks.SIZES | {'padding': 8192}).items():
                    first, last = max(pos, a), min(pos+length, b)
                    pos += length
                    if first < last:
                        seen.update((name, pfn) for pfn in range(first >> 12, 1 + ((last-1) >> 12)))
                self.assertEqual(pos-base, blocks.SIZE)
            self.assertEqual(set(x[0] for x in seen), set(report['blocks']))
            for name, values in report['blocks'].items():
                self.assertEqual(4*sum(owner == name for owner, _ in seen), values['union_kib'])
            self.assertEqual({pfn for _, pfn in seen}, set(range(a >> 12, b >> 12)))

    def test_neighbouring_intervals(self):
        # Starting at 0x480f0000 ends exactly where the third interval starts.
        self.assertNotIn(0x480f0000, self.bases)
        self.assertIn(0x48100000, self.bases)
        self.assertIn(0x484f0000, self.bases)
        self.assertNotIn(0x48500000, self.bases)
        for bases in ([], self.bases * 2, self.bases[::-1], [self.bases[0]+1]):
            with self.assertRaises(ValueError):
                blocks.coverage(bases, blocks.FOCUS[0], blocks.SIZES)
        for table in (dict(reversed(list(blocks.SIZES.items()))), blocks.SIZES | dict(MET=0)):
            with self.assertRaises(ValueError):
                blocks.coverage(self.bases, blocks.FOCUS[0], table)

    def test_resources(self):
        names = [b'sspm_base', b'cfgreg']
        spans = [(0x10400000, 0x28000), (0x10440000, 0x10000)]
        for i, start in enumerate(range(0x10450000, 0x104a0000, 0x10000)):
            names.extend([f'mbox{i}_base'.encode(), f'mbox{i}_ctrl'.encode()])
            spans.extend([(start, 0x100), (start+0x1000, 8)])
        raw = b''.join(struct.pack('>QQ', *s) for s in spans)
        props = {'reg-names': b'\0'.join(names)+b'\0', 'reg': raw}
        self.assertEqual(blocks.resources(props), self.record['factory']['resources'])
        for change in ({'reg-names': props['reg-names'].replace(b'mbox0', b'mbox1')},
                       {'reg': raw[:-16]}, {'reg': raw[:-1]+b'\x10'}):
            with self.assertRaises(ValueError):
                blocks.resources(props | change)

    def test_invalid_records(self):
        for path, value in (('added_kib', 8), ('factory.config.MTK_MET', 'y'),
                            ('factory.resources.mailbox_pairs', 4),
                            ('factory.lk_addr_mb.base', '0x48001000'), ('possible_starts', 109),
                            ('conditional_lk_overlap.minimum_lk_overlap_for_first_two_kib', 0)):
            altered = deepcopy(self.record)
            field = altered
            *chain, name = path.split('.')
            for key in chain:
                field = field[key]
            field[name] = value
            with self.subTest(path=path), self.assertRaises(ValueError):
                blocks.validate(altered)


if __name__ == '__main__':
    unittest.main()
