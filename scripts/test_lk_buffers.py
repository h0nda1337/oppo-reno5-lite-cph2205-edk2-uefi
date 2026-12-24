# SPDX-License-Identifier: BSD-2-Clause
"""Historical LK lifetimes and independent reach of the two buffers."""
import json
import struct
import unittest
from unittest.mock import patch

import inspect_lk_buffers as b
from test_low_owners import inputs


RD = (b.RAMDISK[0], 0x51c516dd)
ALIGNED = (RD[0], 0x51c52000)


def fixture():
    sources = inputs()
    intervals, reqs = sources[2:]
    fixed = {'/reserved-memory/mblock-' + str(i):
             {'reg': struct.pack('>QQ', lo, hi - lo), 'no-map': b''}
             for i, (lo, hi) in enumerate(intervals)}
    return fixed, reqs


class BufferTests(unittest.TestCase):
    def test_handoff(self):
        lines = ['[0] welcome to lk',
                 '[1] mblock_reserve-R start: 0x48c00000, sz: 0x8000000 map:0 name:scratch_addr_mb',
                 '[2] mblock_reserve-R start: 0x51c00000, sz: 0x4000000 map:0 name:ramdisk_addr_mb',
                 '[3] [PROFILE] ::: lvl(1) decompress_kernel takes 1 ms',
                 '[4] mblock_create mblock start: 0x51c00000 size: 0x4000000 name: ramdisk_addr_mb',
                 '[5] mblock_create mblock start: 0x48c00000 size: 0x8000000 name: scratch_addr_mb',
                 '[5] mblock_sanity_check:PASS',
                 '[55] booting linux @ 0x40080000, ramdisk @ 0x51c00000 (332556)']
        log = '\n'.join(lines)
        self.assertEqual(b.verify_handoff(log, 1), [50])
        for i in range(1, len(lines)):
            with self.subTest(i=i), self.assertRaises(ValueError):
                b.verify_handoff('\n'.join(lines[:i] + lines[i+1:]), 1)
        for old, new in (('map:0', 'map:1'), ('332556', '333533'), ('[4]', '[1]'),
                         ('[55]', '[5]'), ('[55]', '[8] download_base:0x48c00000\n[55]')):
            with self.subTest(old=old), self.assertRaises(ValueError):
                b.verify_handoff(log.replace(old, new), 1)
        with self.assertRaises(ValueError):
            b.verify_handoff(log + '\n' + log, 1)

    def test_trace(self):
        ops = {5: ('remove', ALIGNED, b.BOOT), 6: ('add', ALIGNED, b.BOOT), 7: ('reserve', ALIGNED, b.BOOT),
               9: ('reserve', RD, b.BOOT), 1383: ('free', RD, 'free_initrd_mem')}
        positions = {}
        for i in range(6):
            lo = 0x80000000 + 4096 * i
            positions[i] = dict(sequence=26+i, base=hex(lo), end_exclusive=hex(lo + 4096))
            ops[26+i] = ('remove', (lo, lo + 4096), b.trace.DYNAMIC)
        self.assertEqual(b.verify_trace(ops, RD, ALIGNED, positions)['covered_kib'], 328)
        for i in ops:
            with self.subTest(i=i), self.assertRaises(ValueError):
                b.verify_trace({k: v for k, v in ops.items() if k != i}, RD, ALIGNED, positions)
        for span in (b.SCRATCH, b.RAMDISK, (b.SCRATCH[1] - 4096, b.SCRATCH[1] + 4096)):
            with self.assertRaises(ValueError):
                b.verify_trace(ops | {10: ('reserve', span, 'other')}, RD, ALIGNED, positions)
        with self.assertRaises(ValueError):
            b.verify_trace(ops | {1383: ('free', ALIGNED, 'free_initrd_mem')}, RD, ALIGNED, positions)

    def test_two_views(self):
        tree, reqs = fixture()
        proof = json.loads((b.EVIDENCE / 'lk-buffers-2026-12-24.json').read_text(encoding='ascii'))
        baseline = json.loads((b.EVIDENCE / 'linux-slot-cph2205-2026-12-24.json').read_text(encoding='ascii'))
        shortage = b.FOUR_GIB - baseline['counters']['memtotal_kib']
        with patch.object(b.lk, 'board_requests', return_value=reqs):
            model = b.ranges(tree, [], ALIGNED)
            self.assertEqual(model, proof['independent_requests'])
            with self.assertRaises(ValueError):
                b.ranges(tree, [], RD)
        self.assertEqual(proof['original_buffers_kib'], b.trace.kib(b.POOL))
        self.assertEqual(proof['admitted_kib'], 0)
        self.assertEqual(model['historical_remainder_kib'], 196608 - 328)
        self.assertEqual(model['radio_union_kib'], 12 * 6144)
        self.assertEqual(model['outside_all_request_envelopes_kib'], 0)
        self.assertEqual(proof['slot_to_four_gib_kib'], shortage)
        self.assertEqual(proof['minimum_remaining_if_radio_envelope_excluded_kib'],
                         shortage - model['outside_radio_union_kib'])

    def test_all_orders(self):
        tree, reqs = fixture()
        for address, length in ((0x7fbc0000, 0x40000), (0x7fa00000, 0x41000)):
            tree['/reserved-memory/mblock-' + hex(address)] = dict(reg=struct.pack('>QQ', address, length))
        observed = {
            'reserve-memory-sspm_share': (0x9faf0000, 0xa0000000),
            'wifi-reserve-memory': (0xbf000000, 0xbf600000),
            'consys-reserve-memory': (0xbe000000, 0xbe400000),
            'reserve-memory-adsp_share': (0x7e800000, 0x7f800000),
            'reserve-memory-scp_share': (0x8f000000, 0x8f380000),
            b.lk.CMA_NAME: (0x1a6000000, 0x1bf000000)}
        events = {name: dict(base=hex(a), end_exclusive=hex(z)) for name, (a, z) in observed.items()}
        args = (tree, [(0x40000000, 0xc0000000), (0xc0000000, 0x1c0000000)],
                {'dtb_kernel_addr_mb': (0x57300000, 0x57380000)}, ALIGNED, events)
        expected = dict(orders=720, distinct=2, orders_matching_trace=360, intersections=0)
        with patch.object(b.lk, 'board_requests', return_value=reqs):
            self.assertEqual(b.historical_layouts(*args), expected)
            with patch.object(b.lk, 'descending_layout', return_value=(('test', b.SCRATCH),)):
                with self.assertRaises(ValueError):
                    b.historical_layouts(*args)
            events[b.lk.CMA_NAME]['base'] = hex(0x1a6001000)
            with self.assertRaises(ValueError):
                b.historical_layouts(*args)
