# SPDX-License-Identifier: BSD-2-Clause
"""Check the public recovery accounting with synthetic byte claims, no phone or raw logs."""
from copy import deepcopy
import struct
import unittest

import inspect_recovery_pages as pages
from inspect_recovery_pages import budget, lk, slot, trace, zones


def fixture():
    """Construct a small equivalent union. This is not a reconstruction of trace messages."""
    sample = zones.load(pages.PUBLIC)['observations']
    inventory, _ = pages.inventory(sample)
    boot = zones.load(zones.RECOVERY)['boot']
    tree = [(pages.FDT[0], pages.FDT[0]+236*1024)]
    parents = lk.subtract([budget.DRAM], inventory['removed'])
    disk = (pages.RAMDISK[0], pages.RAMDISK[0]+333533)
    padded = pages.edge.outwards([disk])[0]
    kernel = 'arm64_memblock_init'
    ops = {5: ('remove', padded, kernel), 6: ('add', padded, kernel),
           7: ('reserve', padded, kernel), 8: ('reserve', slot.IMAGE, kernel),
           9: ('reserve', disk, kernel)}
    for i, p in enumerate(inventory['removed'], 10):
        ops[i] = ('remove', p, trace.FIXED)
    other = lk.subtract(inventory['held'], tree + [slot.IMAGE, padded]) + [budget.rank.HIGH]
    for i, p in enumerate(other, 50):
        ops[i] = ('reserve', p, 'synthetic')
    ops[263] = ('free', slot.PAGING, 'paging_init')
    ops[boot['initrd_free_seq']] = ('free', disk, 'free_initrd_mem')
    return ops, boot, parents, other + tree + [padded, slot.IMAGE], tree


class RecoveryPageTests(unittest.TestCase):
    def test_tree_before_debug(self):
        raw = struct.pack('>II', 0xd00dfeed, 4097) + bytes(4089)
        tree = pages.tree_pages(raw, pages.FDT)
        self.assertEqual(tree, [(pages.FDT[0], pages.FDT[0]+8192)])
        with self.assertRaises(ValueError):
            pages.tree_pages(raw[:-1], pages.FDT)
        with self.assertRaises(ValueError):
            pages.tree_pages(raw, slot.OWNER)

    def test_byte_history(self):
        ops, boot, parents, children, tree = fixture()
        _, classes = pages.replay(ops, boot, parents, children, tree)
        expected, _ = pages.inventory(zones.load(pages.PUBLIC)['observations'])
        self.assertEqual(classes, expected)
        for n, change in ((263, ('free', tree[0], 'paging_init')), (100, ops[8]), (600, ops[9]),
                          (99, ('reserve', tree[0], 'synthetic')), (122, ('free', (0x40000000, 0x40000100), 'test')),
                          (7, ops[9]), (11, ops[10])):
            bad = dict(sorted((ops | {n: change}).items()))
            with self.subTest(seq=n), self.assertRaises(ValueError):
                pages.replay(bad, boot, parents, children, tree)
        with self.assertRaises(ValueError):
            pages.replay(ops, boot, parents, children[:-1], tree)
        with self.assertRaises(ValueError):
            pages.replay(ops, boot, parents, children, [])
        with self.assertRaises(ValueError):
            pages.replay(ops, boot | dict(predicted_memtotal_kib=0), parents, children, tree)

    def test_log_ends_share_pages(self):
        a = (1 << 32) + 4
        end = a + (4 << 20)
        msg = 'memblock_virt_alloc_try_nid_nopanic: ' + (
            '4194304 bytes align=0x4 nid=-1 from=0x0 max_addr=0x0 setup_log_buf')
        claim = {2: ('reserve', (a, end), pages.edge.VIRTUAL)}
        totals = pages.log_footprint({1: msg}, claim, [(a-4, end+4)])
        self.assertEqual((totals['touched_kib'], totals['shared_kib'], totals['exclusive_kib']),
                         (4100, 8, 4092))
        with self.assertRaises(ValueError):
            pages.log_footprint({1: msg}, claim, [(a-4, end)])
        with self.assertRaises(ValueError):
            pages.log_footprint({1: msg, 3: msg}, claim, [(a-4, end+4)])

    def test_aggregate_does_not_authorize_pages(self):
        checked = pages.validate(zones.load(pages.PUBLIC))
        self.assertEqual(checked['added_kib'], 0)
        self.assertEqual(checked['deltas_kib'], dict(recovery_managed_outside_model=1895532,
                                                    inside_model_minus_place=36456,
                                                    recovery_minus_coloros_managed=210140))
        cuts = checked['by_address_kib']
        self.assertEqual(cuts['low']['recovery']['managed'], 2929024)
        self.assertEqual(cuts['high']['recovery']['managed'], 3027216)
        self.assertEqual(cuts['high']['recovery_minus_coloros_managed'], -4072)
        self.assertEqual(checked['recovery_by_group_kib']['temporary']['held'], 164)
        self.assertEqual(checked['recovery_by_group_kib']['system']['managed'], 4060708)

    def test_moved_page_and_changed_counts(self):
        record = zones.load(pages.PUBLIC)
        for field in ('removed', 'held'):
            copy = deepcopy(record)
            span = copy['observations'][field][0]
            for key in span:
                span[key] = hex(int(span[key], 16)+4096)
            with self.assertRaises(ValueError):
                pages.validate(copy)
        for path in ('observations.log.exclusive_kib', 'observations.tree_kib', 'added_kib',
                     'by_address_kib.low.recovery.managed', 'recovery_by_group_kib.high.managed'):
            copy = deepcopy(record)
            *fields, leaf = path.split('.')
            item = copy
            for key in fields:
                item = item[key]
            item[leaf] += 4
            with self.subTest(path=path), self.assertRaises(ValueError):
                pages.validate(copy)


if __name__ == '__main__':
    unittest.main()
