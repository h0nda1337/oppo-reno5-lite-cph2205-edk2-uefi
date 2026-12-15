# SPDX-License-Identifier: BSD-2-Clause
import unittest

import inspect_sparse_trace as trace


CMA = '11 memblock_reserve: [0x1a6000000-0x1beffffff] memblock_alloc_base_nid'
POOL = '12 Reserved memory: created CMA memory pool at 0x1a6000000, size 400 MiB'
REQUEST = ('35 memblock_virt_alloc_try_nid_raw: 100663296 bytes align=0x1000 nid=0 '
           'from=0x40000000 max_addr=0x0 sparse_init_nid')
SPAN = '36 memblock_reserve: [0x1a0000000-0x1a5ffffff] memblock_virt_alloc_internal'
TREE = '40000000-1bfffefff : System RAM\n  1a0000000-1beffffff : reserved\n'


def frame(*rows):
    return '\n'.join(['RAMTRACE 1', *rows, f'END 0 1000 {len(rows)}', ''])


GOOD = frame(CMA, POOL, REQUEST, SPAN)


class SparseTests(unittest.TestCase):
    def test_adjacent_and_nested_valid(self):
        report = trace.inspect(GOOD, TREE)
        self.assertEqual((report['request_seq'], report['reservation_seq']), (35, 36))
        self.assertEqual((report['sparse_kib'], report['cma_kib'], report['admitted_kib']), (98304, 409600, 0))
        self.assertEqual(report['resource_extra_kib'], 0)
        bigger = TREE.replace('1a0000000', '19fc00000')
        self.assertEqual(trace.inspect(GOOD, bigger)['resource_extra_kib'], 4096)

    def test_silent_guest_does_not_identify_owner_from_addresses(self):
        with self.assertRaisesRegex(ValueError, 'Need one named'):
            trace.inspect(frame(POOL), TREE)

    def test_incomplete_or_ambiguous_frames(self):
        for bad in ('', GOOD[:-1], GOOD.replace('END 0', 'END 1'), GOOD.replace('1000 4', '1000 5'),
                    GOOD.replace('1000 4', '35 4'), GOOD.replace('1000 4', '131072 4'),
                    GOOD.replace('12 ', '11 '), GOOD.replace('12 ', '10 '),
                    GOOD.replace('RAMTRACE 1', 'RAMTRACE 2'), GOOD.replace('35 ', '35 \x0b'),
                    GOOD + 'END 0 1000 4\n', 'a' * (2**20 + 1)):
            with self.subTest(case=bad[:65]), self.assertRaises(ValueError):
                trace.records(bad)

    def test_changed_caller_order_size_and_geometry(self):
        for bad in (GOOD.replace('36 ', '37 '), GOOD.replace('0x1000 ', '0x2000 '),
                    GOOD.replace('sparse_init_nid', 'alloc_large_system_hash'),
                    GOOD.replace('memblock_virt_alloc_internal', 'setup_log_buf'),
                    GOOD.replace('1a5ffffff', '1a5fffffe'), GOOD.replace('1beffffff', '1bfffffff'),
                    GOOD.replace('0x1a6000000', '0x1a7000000'), GOOD.replace('100663296', '100663295'),
                    frame(CMA, REQUEST, SPAN, POOL.replace('12 ', '37 ')),
                    frame(CMA, POOL, REQUEST, SPAN, REQUEST.replace('35 ', '38 ')),
                    frame(CMA, POOL, REQUEST, SPAN, POOL.replace('12 ', '38 ')),
                    frame(POOL, REQUEST, SPAN), frame(CMA, POOL, REQUEST)):
            with self.subTest(case=bad), self.assertRaises(ValueError):
                trace.inspect(bad, TREE)

    def test_late_or_earlier_overlap(self):
        for op in ('add', 'remove', 'reserve', 'free', 'free_late', 'free_early', 'mark_nomap'):
            item = f'memblock_{op}: [0x1a0000000-0x1a0000fff] example'
            for bad in (frame('8 ' + item, CMA, POOL, REQUEST, SPAN),
                        frame(CMA, POOL, REQUEST, SPAN, '39 ' + item)):
                with self.subTest(case=op), self.assertRaisesRegex(ValueError, 'Conflicting'):
                    trace.inspect(bad, TREE)

    def test_disagreeing_resource_tree(self):
        for tree in (TREE.replace('  ', ''), TREE.replace('1a0000000', '1a0001000'),
                     TREE.replace('1beffffff', '1beffefff'), TREE.replace('reserved', 'System RAM'),
                     TREE.replace('1bfffefff', '1beffffff').replace('1beffffff : reserved', '1bfffffff : reserved'),
                     TREE + '  1a6000000-1a7000000 : device\n', TREE + 'bad row\n'):
            with self.subTest(tree=tree), self.assertRaises(ValueError):
                trace.inspect(GOOD, tree)

    def test_only_arch_upper_cutoff_may_wrap(self):
        cutoff = '4 memblock_remove: [0x4040000000-0x403ffffffe] arm64_memblock_init'
        empty = '5 memblock_free: [0x8000-0x7fff] pcpu'
        trace.inspect(frame(cutoff, empty, CMA, POOL, REQUEST, SPAN), TREE)
        for item in (cutoff.replace('arm64_memblock_init', 'other'),
                     cutoff.replace('4040000000-0x403ffffffe', '8000-0x7ffe'),
                     empty.replace('free', 'reserve'), '4 memblock_free: invalid',
                     '4 OF: reserved mem: OVERLAP DETECTED!'):
            with self.assertRaises(ValueError):
                trace.inspect(frame(item, CMA, POOL, REQUEST, SPAN), TREE)

    def test_same_boot_counters(self):
        counters = 'MemTotal:   5746096 kB\nMemFree:     32 kB\nCmaTotal: 409600 kB\n'
        self.assertEqual(trace.mem_totals(counters), {'MemTotal': 5746096, 'CmaTotal': 409600})
        for bad in (counters * 2, counters.replace('kB', 'B'), counters.replace('409600', '65536'),
                    counters.replace('5746096', '6291456'), counters.replace('5746096', '1')):
            with self.assertRaises(ValueError):
                trace.mem_totals(bad)


if __name__ == '__main__':
    unittest.main()
