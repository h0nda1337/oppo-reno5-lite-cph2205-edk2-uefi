#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Synthetic preloader text only. No private capture or device required."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
import unittest
from unittest.mock import patch

from inspect_sspm_boot import inspect, main


ALLOC = ('mblock_alloc_range: start: 0x7FAC0000, sz: 0x100000 lower_bound: 0x0 '
         'limit: 0x80000000 map:0 name:SSPM-reserved align: 0x10000')
START = '[PMIC]Preloader Start'
LAUNCH = '[BLDR] SSPM Start without ddr reserved mode (normal boot)'
LK = '[0] welcome to lk'
BOOT = f"""{START}
{ALLOC}
{LAUNCH}
mblock num: 0x4
mblock start: 0x40000000
mblock size: 0x3fac0000
mblock rank: 0x0
mblock start: 0x7fbc0000
mblock size: 0x440000
mblock rank: 0x0
mblock start: 0x80000000
mblock size: 0x3ff00000
mblock rank: 0x0
mblock start: 0xc0000000
mblock size: 0x100000000
mblock rank: 0x1
magic=0xx version=0xx reserve num: 0x99999999
mblock start: 0x7fac0000
mblock size: 0x100000
mblock mapping: 0x0
mblock name: SSPM-reserved
mblock start: 0xbff00000
mblock size: 0x100000
mblock mapping: 0x1
mblock name: other
orig_dram num: 0x2
orig_dram start: 0x40000000
orig_dram size: 0x80000000
orig_dram start: 0xc0000000
orig_dram size: 0x100000000
orig_dram start: 0x0
orig_dram size: 0x0
orig_dram start: 0x0
orig_dram size: 0x0
{LK}
"""


class BootEvidenceTests(unittest.TestCase):
    def reject(self, text):
        with self.assertRaises(ValueError):
            inspect(io.StringIO(text))

    def test_count_sequences_only(self):
        text = BOOT * 2 + LK + '\n' + BOOT.replace('(normal boot)', '(abnormal boot)')
        result = inspect(io.StringIO(text))
        self.assertEqual(result['sequences'], 3)
        self.assertEqual(result['by_boot_label'], dict(normal=2, abnormal=1))
        self.assertEqual(result['unpaired_lk_banners'], 1)
        self.assertIsNone(result['unique_boot_count'])
        self.assertEqual(result['fixed_sspm_kib'], 1024)
        self.assertEqual(result['free_block_kib'], 1047552)
        self.assertFalse(result['shared_memory_access_established'])

    def test_no_splicing_across_boundaries(self):
        for text in ('', LK, BOOT.removeprefix(START), BOOT.replace(LK, ''),
                     BOOT + BOOT[:BOOT.index(LAUNCH)], BOOT.replace(START, START + '\n' + START),
                     BOOT.replace(ALLOC + '\n' + LAUNCH, LAUNCH + '\n' + ALLOC)):
            self.reject(text)
        for marker in (ALLOC, LAUNCH, 'mblock num:', 'mblock name:', 'orig_dram num:'):
            for boundary in (START, LK, LK + '\n' + START):
                with self.subTest(marker=marker, boundary=boundary):
                    self.reject(BOOT.replace(marker, boundary + '\n' + marker, 1))

    def test_allocation_and_final_table_must_agree(self):
        for old, new in [
                ('start: 0x7FAC0000', 'start: 0x7FAD0000'), ('sz: 0x100000', 'sz: 0x510000'),
                ('map:0', 'map:1'), ('name:SSPM-reserved', 'name:other'), ('align: 0x10000', 'align: 0x1000'),
                ('without ddr', 'with ddr'), ('mblock num: 0x4', 'mblock num: 0x3'),
                ('0x3ff00000', '0x3fe00000'), ('0x440000', '0x450000'), ('0x7fac0000', '0x7fad0000'),
                ('mblock rank: 0x0', 'mblock rank: 0x1'), ('mapping: 0x0', 'mapping: 0x1'),
                ('name: SSPM-reserved', 'name: unknown'), ('name: other', 'name: SSPM-reserved'),
                ('orig_dram num: 0x2', 'orig_dram num: 0x1'), ('orig_dram size: 0x0', 'orig_dram size: 0x1')]:
            with self.subTest(field=old):
                altered = BOOT.replace(old, new, 1)
                self.assertNotEqual(altered, BOOT)
                self.reject(BOOT + altered)

    def test_reject_duplicate_or_conflicting_events(self):
        for extra in (ALLOC, LAUNCH, ALLOC.replace('name:SSPM-reserved', 'name:other'),
                      ALLOC.replace('0x7FAC0000', '0x9FAF0000').replace('SSPM-reserved', 'other'),
                      'mblock_free_with_size mblock start 7FAC0000 size: 100000, name: other',
                      'mblock_alloc_range: start: 0x7fac', 'mblock_free_with_size mblock start',
                      'sspm_share', 'mblock num: 0x1', '\x00'):
            with self.subTest(extra=extra):
                self.reject(BOOT.replace(LAUNCH, LAUNCH + '\n' + extra))
        self.reject(BOOT.replace(LK, 'mblock_free_with_size\n' + LK))

    def test_cli_never_echoes_input_or_paths(self):
        sentinel = 'synthetic-private-value'
        for data, code in [(sentinel + '\n' + BOOT, 0), (BOOT.replace(LK, sentinel), 1), (None, 1)]:
            out, err = io.StringIO(), io.StringIO()
            with redirect_stdout(out), redirect_stderr(err), patch('inspect_sspm_boot.Path.open') as opening:
                if data is None:
                    opening.side_effect = OSError(sentinel)
                else:
                    opening.return_value = io.StringIO(data)
                self.assertEqual(main([sentinel]), code)
            self.assertNotIn(sentinel, out.getvalue())
            self.assertFalse(err.getvalue())
            self.assertEqual(json.loads(out.getvalue())['status'], 'rejected' if code else 'matched')


if __name__ == '__main__':
    unittest.main()
