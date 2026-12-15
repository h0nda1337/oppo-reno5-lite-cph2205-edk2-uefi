# SPDX-License-Identifier: BSD-2-Clause
"""Replay synthetic allocations and verify the reduced CPH2205 evidence."""
import json
from pathlib import Path
import struct
import unittest

import inspect_rank_edges as edges


LOW, HIGH = edges.BOUNDARIES
RAM = (False, 'System RAM', (0xc0000000, 0x1bffff000))
REQUEST = ('memblock_virt_alloc_try_nid_nopanic: {} bytes align=0x1000 nid=-1 '
           'from=0x0 max_addr=0xffffffff {}')


def low_boot():
    messages = {10: REQUEST.format(4096, 'swiotlb_init'), 20: REQUEST.format(32768, 'swiotlb_init_with_tbl')}
    ops = {5: ('reserve', (0xfffffa80, 0xffffffc0), edges.EARLY),
           11: ('reserve', (0xffffe000, 0xfffff000), edges.VIRTUAL),
           21: ('reserve', (0xffff6000, 0xffffe000), edges.VIRTUAL)}
    resources = [RAM, (True, 'reserved', (0xffff6000, 0xfffff000)),
                 (True, 'reserved', (0xfffff000, 0x100000000))]
    return messages, ops, resources


class EdgeTests(unittest.TestCase):
    def test_first_replay_is_byte_exact(self):
        data = edges.replay(LOW, *low_boot())
        self.assertEqual(data['pages'], 10)
        self.assertEqual(data['live_bytes'], 38208)
        self.assertEqual(data['padding_bytes'], 2752)
        self.assertEqual(data['allocated_again_bytes'], 0)
        self.assertEqual(edges.outwards([(8191, 8193), (8200, 8201)]), [(4096, 12288)])

    def test_never_attribute_unpaired_allocation(self):
        messages, ops, resources = low_boot()
        for before, after in [('4096 bytes', '4095 bytes'), ('swiotlb_init', 'another'),
                              ('align=0x1000', 'align=0x300'), ('0xffffffff', '0x0')]:
            changed = messages | {10: messages[10].replace(before, after)}
            with self.subTest(change=after), self.assertRaises(ValueError):
                edges.replay(LOW, changed, ops, resources)
        with self.assertRaises(ValueError):
            edges.replay(LOW, {9: messages[10], 20: messages[20]}, ops, resources)

    def test_reject_invalid_union_or_owner(self):
        messages, ops, resources = low_boot()
        for change in [ops[5], ('reserve', (LOW[0] - 1, LOW[0] + 1), edges.VIRTUAL),
                       ('free', (0xfffff000, 0x100000000), 'paging_init'),
                       ('remove', (0xfffff000, 0xfffff001), edges.trace.FIXED)]:
            with self.subTest(change=change), self.assertRaises(ValueError):
                edges.replay(LOW, messages, ops | {31: change}, resources)
        for changed in (resources[1:], resources[:-1], resources + [resources[-1]],
                        [RAM, (True, 'reserved', (LOW[0] - 4096, LOW[1]))],
                        [RAM, (True, 'unknown', LOW)]):
            with self.assertRaises(ValueError):
                edges.replay(LOW, messages, ops, changed)

    def test_last_page_must_stay_out(self):
        node = {'compatible': b'mediatek,dramc-rk1\0', 'reg': struct.pack('>QQ', 0x1bffff000, 4096),
                'no-map': b''}
        tree = {edges.DRAMC: node}
        data = {4: 'memblock_remove: [0x1bffff000-0x1bfffffff] early_init_dt_reserve_memory_arch'}
        free = [(0xd0000000, edges.LAST[0])]
        owners = [edges.LAST]
        self.assertIn(4, edges.cross_check(tree, free, owners, data, []))
        for key in node:
            with self.assertRaises(ValueError):
                edges.cross_check({edges.DRAMC: {k: v for k, v in node.items() if k != key}}, free, owners, data, [])
        for bad in (([], owners, data), (free, [], data), (free, owners, {}),
                    (free + [edges.LAST], owners, data), (free, owners + [HIGH], data)):
            with self.assertRaises(ValueError):
                edges.cross_check(tree, *bad, [])
        for start, end in edges.BOUNDARIES:
            for byte in (start, end - 1):
                with self.assertRaises(ValueError):
                    edges.cross_check(tree, free, owners, data, [(byte, byte + 1)])

    def test_high_rejects_unpaired_free_or_invalid_descending_page(self):
        for row in [('free', (HIGH[1] - 4096, HIGH[1]), 'paging_init'),
                    ('reserve', (HIGH[1] - 8192, HIGH[1] - 4096), edges.RANGE)]:
            with self.assertRaises(ValueError):
                edges.replay(HIGH, {}, {1: row}, [RAM, (True, 'reserved', HIGH)])

    def test_published_edge_totals(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/ram-rank-edges-2026-12-15.json'
        report = json.loads(path.read_text(encoding='utf-8'))
        self.assertEqual(report['below_4g'], edges.replay(LOW, *low_boot()))
        high = report['above_ssmr']
        self.assertEqual(high['allocated_bytes'], edges.HIGH_BYTES)
        self.assertEqual(high['pages'], 4027)
        self.assertEqual(high['reused_by_bytes'], {'sparse_index_alloc': 4096, 'swiotlb_init_with_tbl': 8192})
        self.assertEqual(high['allocated_again_bytes'], sum(high['freed_bytes'].values()))
        for field in ('below_4g', 'above_ssmr'):
            data = report[field]
            length = int(data['end_exclusive'], 16) - int(data['start'], 16)
            self.assertEqual(sum(data['allocated_bytes'].values()) - sum(data['freed_bytes'].values()), data['live_bytes'])
            self.assertEqual(length, data['pages'] * 4096)
            self.assertEqual(length, data['live_bytes'] + data['padding_bytes'])
        self.assertEqual(report['lk_free_kernel_reserved_kib'], (10 + 4027) * 4)
        self.assertEqual((report['dramc_no_map_kib'], report['added_kib']), (4, 0))


if __name__ == '__main__':
    unittest.main()
