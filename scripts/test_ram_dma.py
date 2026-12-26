# SPDX-License-Identifier: BSD-2-Clause
"""SWIOTLB bounds, negative device controls and replay of the mapping counters."""
from copy import deepcopy
import json
import struct
import unittest

import run_ram_dma as dma


class DMATest(unittest.TestCase):
    def test_tree(self):
        for request in dma.REQUESTS:
            shape = dma.sw.layouts()['slot']
            a, b, c = (dma.binding(shape, 444000, request=request, mode=mode) for mode in dma.MODES)
            size = dma.checks.pool_profile(request)[1]
            for mode, tree in (('idle', b), ('test', c)):
                self.assertEqual(tree['/chosen'].pop(f'oppo-lab,dma-{mode}-mib'), struct.pack('>I', size))
                self.assertEqual(tree, a)
            self.assertEqual(a, dma.sw.prepare(shape, 444000, request=request))
        for args in ((shape, 9, 'other'), (shape, 3, 'idle'),
                     (dma.sw.layouts()[dma.sw.FILTERED], 4, 'test')):
            with self.assertRaises(ValueError):
                dma.binding(args[0], 444000, request=args[1], mode=args[2])

    def test_counters(self):
        rows = ['POOL 4096 0 0', 'RAMLAB full 64 rejected 1', 'RAMLAB gaps 32 rejected 2',
                'RAMLAB pair 33 mapped 66', 'RAMLAB maps 130 unmaps 130 rejected 3',
                'RAMLAB result 0 chunks 64', 'INIT 0', 'POOL 4096 0 4096']
        missing = ['POOL 4096 0 0', 'INIT 19', 'POOL 4096 0 0']
        self.assertEqual(dma.pressure(rows, 8, 'test'), rows)
        for mode in ('plain', 'idle'):
            self.assertEqual(dma.pressure(missing, 8, mode), missing)
            with self.assertRaises(ValueError):
                dma.pressure(rows, 8, mode)
        for script in (missing, rows[::-1], rows + [rows[-1]]):
            with self.assertRaises(ValueError):
                dma.pressure(script, 8, 'test')
        for i, text in enumerate(rows):
            for bad in ([], [text, text], [text + '0']):
                with self.assertRaises(ValueError):
                    dma.pressure(rows[:i] + bad + rows[i+1:], 8, 'test')
        for size in (1, 4, 9, 32, 64, 128):
            with self.assertRaises(ValueError):
                dma.pressure(rows, size, 'test')

    def test_record(self):
        doc = json.loads(dma.CONTROL.with_name('ram-dma-2026-12-25.json').read_text())
        self.assertEqual(doc['reference'], dma.CONTROL.name)
        self.assertEqual(doc['guest_resets'], 27)
        self.assertEqual(set(doc['guest_files_sha256']), {'init', 'lab_dma.ko'})
        rows = doc['boots']
        summary = dma.summarize(rows, doc, doc['initrd_bytes'])
        self.assertEqual(doc['summary'], summary)
        self.assertEqual(summary['auto'], summary['64'])
        for name, child in summary.items():
            n = child['concurrent_128k']
            self.assertEqual(child['allocated_high_kib'], n*128 + 384)
            self.assertEqual(child['free_when_fragmented_kib'], n*64)
            self.assertEqual(child['peak_slots'], n*64)
            self.assertEqual(child['managed_kib'], rows[name]['idle']['budget']['memtotal_kib'])
        for mutate in (
            lambda d: d.pop('8'),
            lambda d: d['2'].pop('plain'),
            lambda d: d['16']['test']['pressure'].pop(2),
            lambda d: d['16']['idle'].update(pressure=d['16']['test']['pressure']),
            lambda d: d['4']['test'].update(shutdown='host'),
            lambda d: d['32']['test']['budget'].update(boot_reserved_kib=1),
            lambda d: d['64']['test']['budget'].update(dtb_sha256=d['auto']['test']['budget']['dtb_sha256']),
        ):
            changed = deepcopy(rows)
            mutate(changed)
            with self.assertRaises(ValueError):
                dma.summarize(changed, doc, doc['initrd_bytes'])


if __name__ == '__main__':
    unittest.main()
