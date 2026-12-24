# SPDX-License-Identifier: BSD-2-Clause
from copy import deepcopy
from unittest.mock import patch
import unittest

from inspect_coloros_zones import EVIDENCE, load
from inspect_ram_budget import MIB
import ram_migration_checks as c
import run_ram_migration as run

PUBLIC = EVIDENCE / 'ram-cma-migration-2026-12-24.json'
START, END = c.HIGH_POOL
FIRST = 'CYCLE BORROW bytes=268435456 dma=0x00000001a6000000\n'
SECOND = 'CYCLE BORROW bytes=83886080 dma=0x00000001b6000000\n'
OWNER = 'RAM OWNER BOUND base=0x1a6000000 size=0x19000000 driver=lab-cma-cycle\n'
VALID = FIRST + SECOND + 'CYCLE VERIFIED pages=86016\n' + OWNER
RELEASE = (SECOND + FIRST).replace('BORROW', 'RETURN')
ABSENT = 'CYCLE REJECT pool\nRAM OWNER NO DRIVER\n'


class MigrationTests(unittest.TestCase):
    def test_board_binding(self):
        modes = c.scenarios()
        shape = modes['slot_separate']
        for name in c.CASES:
            node = run.binding(shape, 1024, name)[run.DEVICE]
            self.assertEqual(node.get('memory-region'), None if name == 'missing' else run.LINK)
            self.assertEqual('oppo-lab,whole' in node, name == 'whole')
            self.assertIn('oppo-lab,virtual-cycle', node)
        for wrong in ('slot', 'slot_rejected', 'all_low_separate'):
            with self.assertRaises(ValueError):
                run.binding(modes[wrong], 1024, 'whole')
        with self.assertRaises(ValueError):
            run.binding(shape, 1024, 'normal')

    def test_reverse_cleanup(self):
        expected = [(START, START + 256 * MIB), (START + 256 * MIB, START + 336 * MIB)]
        self.assertEqual(c.lifetime('split', 1, VALID, RELEASE), expected)
        for request, cleanup in ((VALID, ''), (VALID, RELEASE + RELEASE),
                                 (VALID.replace('1b6000000', '1a6000000'), RELEASE),
                                 (VALID.replace('1b6000000', '1bf000000'), RELEASE),
                                 (VALID.replace('86016', '86015'), RELEASE),
                                 (VALID.replace(OWNER, ''), RELEASE),
                                 (VALID.replace(OWNER, OWNER + OWNER), RELEASE),
                                 (VALID.replace('0x19000000', '0x18000000'), RELEASE),
                                 (VALID, (FIRST + SECOND).replace('BORROW', 'RETURN'))):
            with self.assertRaises(ValueError):
                c.lifetime('split', 1, request, cleanup)

    def test_rejection_and_abort_cannot_claim_ownership(self):
        abort = FIRST + 'CYCLE ABORT after-first\n' + FIRST.replace('BORROW', 'RETURN') + 'RAM OWNER NO DRIVER\n'
        self.assertEqual(c.lifetime('abort', 1, abort, ''), [(START, START + 256 * MIB)])
        self.assertEqual(c.lifetime('missing', 1, ABSENT, ''), [])
        for mode, message in (('missing', ABSENT + OWNER), ('abort', abort.replace('RETURN', 'BORROW')),
                              ('abort', abort.replace('RAM OWNER NO DRIVER\n', OWNER)),
                              ('split', ABSENT), ('whole', ABSENT)):
            with self.assertRaises(ValueError):
                c.lifetime(mode, 1, message, '')

    def test_pfn_motion(self):
        a = START >> 12
        area = [(START, START + 4096)]
        before = [3, 7, a, a + 1]
        with patch.object(c.load, 'PAGES', len(before)):
            self.assertEqual(c.relocation(before, [3, 7, 11, a + 1], area), (1, 1))
            for after in (before, [7, 3, 11, a + 1], [3, 7, 11, a], [3, 7, 11]):
                with self.assertRaises(ValueError):
                    c.relocation(before, after, area)
            with self.assertRaises(ValueError):
                c.relocation(before, [3, 7, 11, a + 1], [])

    def test_tcg_order_and_result(self):
        data = 'trace 8 0 0\n' + ''.join(f'pass {i}\n40000 1\n' for i in range(8)) + 'end\n'
        self.assertEqual(c.trace_passes(data), ['40000 1'] * 8)
        for other in (data.replace('8 0 0', '8 0 1'), data.replace('pass 3', 'pass 2'),
                      data.replace('pass 7\n', ''), data[:-1], data + 'end\n'):
            with self.assertRaises(ValueError):
                c.trace_passes(other)

    def test_free_list_balance(self):
        lines = ['FILE /proc/virt_cma_pages', 'AREA 0 15616 0 0 768', 'AREA 1 100411 1989 0 0']
        pools = c.pool_counts(lines)
        state = dict(pools=pools, free_cma_kib=464108, free_pcp_kib=60536,
                     high_pool_pages=0, low_pool_pages=0)
        self.assertEqual(c.verify_pools(state, 0), 472064)
        for alter in (lambda s: s.update(free_cma_kib=472064), lambda s: s.update(free_pcp_kib=1024),
                      lambda s: s['pools']['high'].update(pcp=1990),
                      lambda s: s['pools']['high'].update(pcp=1988, mapped=1),
                      lambda s: s['pools']['high'].update(pcp=1988, referenced=1)):
            other = deepcopy(state)
            alter(other)
            with self.assertRaises(ValueError):
                c.verify_pools(other, 0)
        for bad in (lines[:2], [lines[0], *lines[1:][::-1]], [*lines[:2], lines[2] + ' 1']):
            with self.assertRaises(ValueError):
                c.pool_counts(bad)

    def test_aggregated_public_record(self):
        report = load(PUBLIC)
        self.assertEqual(report['plugin_header_sha256'], run.watch.HEADER)
        self.assertEqual(report['observer_sha256'],
                         run.d.v.digest((run.d.SOURCE / 'ram-migrate-watch.c').read_bytes()))
        self.assertEqual(set(report['guest_files_sha256']), {'init', *(n + '.ko' for n in run.MODULES)})
        self.assertEqual(tuple(r['mode'] for r in report['tests']), c.CASES)
        self.assertEqual(len({r['budget']['dtb_sha256'] for r in report['tests']}), 5)
        for case in report['tests']:
            with self.subTest(case['mode']):
                self.assertTrue(case['unmapped_after'] and case['reset'])
                self.assertEqual(case['private_pages'], 917504)
                self.assertEqual(case['verified_tcg_word_accesses'], 8 * 469762048)
                self.assertEqual(case['budget']['cma_kib'], 475136)
                self.assertEqual(case['budget']['present_kib'], 4769968)
                self.assertEqual(case['budget']['policy'], 'separate')
                self.assertFalse(case['budget']['negative_control'])
                self.assertEqual(len(case['cycles']), 2)
                rows = case['snapshots']
                self.assertEqual(len(rows), 7)
                self.assertGreater(rows[1]['high_pool_pages'], 0)
                self.assertEqual(rows[0]['physical_runs'], 0)
                self.assertEqual(rows[6]['physical_runs'], 0)
                self.assertEqual(c.verify_pools(rows[0], 0), 472064)
                c.verify_pools(rows[1], 0)
                self.assertEqual(c.verify_pools(rows[6], 0), 472064)
                self.assertEqual(case['residual_kib'], rows[0]['free_lists_kib'] - rows[6]['free_lists_kib'])
                self.assertLessEqual(abs(case['residual_kib']), 256)
                for i, record in enumerate(case['cycles'], 1):
                    expected = {'whole': [400], 'split': [256, 80], 'reverse': [80, 256],
                                'abort': [256], 'missing': []}[case['mode']]
                    if i == 2 and expected:
                        expected = [400]
                    abort = case['mode'] == 'abort' and i == 1
                    self.assertIs(record['rolled_back'], abort)
                    self.assertEqual(record['borrowed_mib'], expected)
                    self.assertIs(record['bound'], bool(expected) and not abort)
                    self.assertEqual(record['overlapping_live_pages'], 0)
                    before, active, after = rows[i*2-1:i*2+2]
                    expected_kib = 0 if abort else sum(expected) * 1024
                    c.verify_pools(active, expected_kib)
                    c.verify_pools(after, 0)
                    self.assertEqual(before['high_pool_pages'] - after['high_pool_pages'],
                                     record['migrated_pages'])
                    self.assertEqual(record['to_low_pages'] + record['to_high_pages'], record['migrated_pages'])
                    self.assertEqual(after['migrated'] - before['migrated'], record['migrated_pages'])
                    self.assertEqual(after['allocations'] - before['allocations'], len(expected))
                migrations = 0 if case['mode'] == 'missing' else rows[1]['high_pool_pages']
                self.assertEqual(rows[6]['migrated'], migrations)


if __name__ == '__main__':
    unittest.main()
