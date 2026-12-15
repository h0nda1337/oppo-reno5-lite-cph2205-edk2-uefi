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


def placement_fixture():
    placements, data = [], {}
    for seq, name in enumerate((trace.lk.CMA_NAME, trace.lk.SSPM_NAME, trace.dsp.ADSP_REQUEST,
                                trace.dsp.SCP_REQUEST, 'consys-reserve-memory', 'wifi-reserve-memory')):
        base = 0x80000000 + seq * 0x200000
        placements.append(dict(request=name, base=hex(base), end_exclusive=hex(base + 0x100000)))
        op = 'reserve' if seq == 0 else 'remove'
        data[seq] = f'memblock_{op}: [{base:#x}-{base+0xfffff:#x}] {trace.DYNAMIC}'
    return placements, data


INITRD = (0x50000000, 0x50051001)
PARENTS = [(False, 'System RAM', (0x40000000, 0x1bffff000))]
COUNTERS = {'MemTotal': 6291452 - 150000 + 1600 + 324, 'CmaTotal': 409600}
BOOT_DATA = {
    1: 'memblock_remove: [0x50000000-0x50051fff] arm64_memblock_init',
    2: 'memblock_add: [0x50000000-0x50051fff] arm64_memblock_init',
    3: 'memblock_reserve: [0x50000000-0x50051fff] arm64_memblock_init',
    4: 'memblock_reserve: [0x50000000-0x50051000] arm64_memblock_init',
    5: 'memblock_remove: [0x1bffff000-0x1bfffffff] early_init_dt_reserve_memory_arch',
    6: 'Memory: 5731852K/6291452K available (1K kernel code, 1K rwdata, 1K rodata, '
       '1600K init, 1K bss, 150000K reserved, 409600K cma-reserved)',
    7: 'memblock_free: [0x50000000-0x50051000] free_initrd_mem',
}


class SparseTests(unittest.TestCase):
    def test_six_exact_placements_only(self):
        placements, data = placement_fixture()
        report = trace.match_placements(data, placements)
        self.assertEqual(report[trace.lk.CMA_NAME]['operation'], 'reserve')
        self.assertEqual(report['consys-reserve-memory']['sequence'], 4)
        for bad in (placements[:-1], placements + placements[1:2], placements[:-1] + placements[:1],
                    placements[:1] + [dict(placements[0], request=placements[1]['request'])] + placements[2:]):
            with self.assertRaises(ValueError):
                trace.match_placements(data, bad)
        for key, text in ((1, data[1].replace('remove', 'reserve')), (0, data[0].replace('reserve:', 'remove:')),
                          (1, data[1].replace(trace.DYNAMIC, trace.FIXED)), (1, data[1].replace('fff]', 'ffe]')),
                          (6, data[1]), (6, data[2].replace('0x804', '0x814')),
                          (6, 'memblock_free: [0x800fffff-0x80100000] test'), (0, 'unexpected')):
            with self.subTest(line=text), self.assertRaises(ValueError):
                trace.match_placements({**data, key: text}, placements)

    def test_boot_counter_closure_includes_cma_once(self):
        result = trace.boot_totals(BOOT_DATA, PARENTS, INITRD, COUNTERS)
        self.assertEqual(result['residual_kib'], 0)
        self.assertEqual(result['initrd_whole_pages_kib'], 324)
        self.assertEqual(result['removed_kib'], 4)
        for key in BOOT_DATA:
            with self.subTest(seq=key), self.assertRaises(ValueError):
                trace.boot_totals({k: v for k, v in BOOT_DATA.items() if k != key}, PARENTS, INITRD, COUNTERS)
        for data, tree, initrd, counters in (
                ({**BOOT_DATA, 8: BOOT_DATA[6]}, PARENTS, INITRD, COUNTERS),
                ({**BOOT_DATA, 6: BOOT_DATA[7], 7: BOOT_DATA[6]}, PARENTS, INITRD, COUNTERS),
                ({**BOOT_DATA, 6: BOOT_DATA[6].replace('5731852', '5731853')}, PARENTS, INITRD, COUNTERS),
                (BOOT_DATA, [(False, 'System RAM', trace.DRAM)], INITRD, COUNTERS),
                (BOOT_DATA, PARENTS, (INITRD[0], INITRD[1] + 1), COUNTERS),
                (BOOT_DATA, PARENTS, INITRD, dict(COUNTERS, CmaTotal=0)),
                (BOOT_DATA, PARENTS, INITRD, dict(COUNTERS, MemTotal=COUNTERS['MemTotal'] + 4))):
            with self.assertRaises(ValueError):
                trace.boot_totals(data, tree, initrd, counters)

    def test_high_reuse_rounds_only_live_allocations(self):
        rows = {
            1: 'memblock_reserve: [0x1bf000001-0x1bf002ffe] alloc',
            2: 'memblock_free: [0x1bf001000-0x1bf001fff] release',
            3: 'memblock_reserve: [0x1bf002fff-0x1bf002fff] other',
        }
        spans = [(0x1bf000000, 0x1bf001000), (0x1bf002000, 0x1bf003000)]
        tree = PARENTS + [(True, 'reserved', span) for span in spans]
        self.assertEqual(trace.high_reservations(rows, tree), spans)
        self.assertEqual(trace.high_reservations(
            {**rows, 4: rows[2].replace('free', 'reserve')},
            tree + [(True, 'reserved', (0x1bf001000, 0x1bf002000))]), [(0x1bf000000, 0x1bf003000)])
        for bad, bad_tree in ((rows[1], tree), (rows[2], tree), ('ignored', tree[:-1]),
                              ('ignored', tree + tree[-1:]), ('ignored', tree + [(True, 'device', spans[0])]),
                              ('memblock_reserve: [0xfffff000-0x100000000] straddling', tree)):
            with self.assertRaises(ValueError):
                trace.high_reservations({**rows, 4: bad}, bad_tree)

    def test_adjacent_hash_must_match_request(self):
        rows = {5: BOOT_DATA[5], **trace.records(GOOD)}
        rows.update({
            44: 'memblock_virt_alloc_try_nid_nopanic: 4194304 bytes align=0x0 nid=-1 '
                'from=0x0 max_addr=0x0 alloc_large_system_hash',
            45: 'memblock_reserve: [0x19fc00000-0x19fffffff] memblock_virt_alloc_internal',
            46: 'memblock_reserve: [0x1bf044001-0x1bfffefff] other',
        })
        tree = PARENTS + [(True, 'reserved', (0x19fc00000, 0x1bf000000)),
                          (True, 'reserved', (0x1bf044000, 0x1bffff000))]
        self.assertEqual(trace.high_report(rows, tree)['above_ssmr_reserved_kib'], 16108)
        with self.assertRaises(ValueError):
            trace.high_report({**rows, 44: rows[44].replace('alloc_large_system_hash', 'setup_log_buf')}, tree)
        with self.assertRaises(ValueError):
            trace.high_report({**rows, 5: rows[5].replace(trace.FIXED, trace.DYNAMIC)}, tree)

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
