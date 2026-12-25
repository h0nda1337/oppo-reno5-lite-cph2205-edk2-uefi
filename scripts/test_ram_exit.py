# SPDX-License-Identifier: BSD-2-Clause
from collections import Counter
import struct
import unittest
import uuid
import zlib

import ram_exit_checks as c
import ram_exit_efi as e
from inspect_coloros_zones import load, EVIDENCE
import run_ram_exit as run

PUBLIC = EVIDENCE / 'ram-exit-2026-12-25.json'
PAGE = 4096


def descriptor(base, kind=5, attr=e.rv.RUN | 9, pages=16):
    return e.DESC.pack(kind, 0, base, 0, pages, attr, 0)


def flip(data, offset):
    updated = bytearray(data)
    updated[offset] ^= 1
    return bytes(updated)


class ExitTests(unittest.TestCase):
    def test_efi_crc_and_guid(self):
        data = bytearray(struct.pack('<8sIIII', b'IBI SYST', 0x20046, 120, 0, 0) + bytes(96))
        struct.pack_into('<I', data, 16, zlib.crc32(data))
        e.table(data, b'IBI SYST', 120)
        for i in range(120):
            with self.assertRaises(ValueError):
                e.table(flip(data, i), b'IBI SYST', 120)
        cfg = uuid.UUID(e.BOOTMAP).bytes_le + struct.pack('<Q', 0x1bfff9018)
        self.assertEqual(e.config(cfg), {e.BOOTMAP: 0x1bfff9018})
        for bad in (cfg[:23], cfg * 2, cfg[:16] + bytes(8)):
            with self.assertRaises(ValueError):
                e.config(bad)

    def test_descriptor_bytes(self):
        raw = descriptor(1 << 32)
        self.assertEqual(e.entries(raw), [('E', 5, (1 << 32, (1 << 32) + 65536), e.rv.RUN | 9)])
        for invalid in (raw[:-1], raw*2, raw + descriptor((1 << 32) + PAGE), raw + bytes(48),
                        descriptor(1 << 30, pages=0), descriptor(0x1c0000000), descriptor(0x20000000),
                        flip(raw, 4), flip(raw, 8), flip(raw, 16), flip(raw, 40)):
            with self.assertRaises(ValueError):
                e.entries(invalid)

    def test_runtime_virtual_fields(self):
        data = b''.join(descriptor((1 << 32) + 65536*i) for i in range(7))
        other = descriptor(0x50000000, kind=4, attr=9)
        result = e.normalized(other + data)
        self.assertEqual(result[:48], other)
        for i in range(7):
            self.assertEqual(e.u64(result, (i+1)*48 + 16), (1 << 32) + 65536*i)
        for invalid in (data[:-48], data + descriptor(0x80000000), data + descriptor(0x80000000, kind=4)):
            with self.assertRaises(ValueError):
                e.normalized(invalid)

    def test_mat_and_runtime_destinations(self):
        start = 1 << 32
        blocks = [descriptor(start + i*65536, kind=5 if i < 4 else 6,
                             attr=e.rv.RUN | (e.RO if i < 4 else e.XP)) for i in range(20)]
        rows = e.entries(descriptor(start, pages=64) + descriptor(start + 4*65536, kind=6, pages=256))
        rt = bytes(24) + struct.pack('<14Q', *(start + i*4 for i in range(14)))
        mat = struct.pack('<4I', 2, 20, 48, 0) + b''.join(blocks)
        result = e.check_mat(mat, rt, rows)
        self.assertEqual(result['services'], 14)
        self.assertEqual(result['code_kib'], 256)
        for offset in (0, 4, 8, 12, 16, 16+8, 16+32, 16+4*48+32):
            with self.assertRaises(ValueError):
                e.check_mat(flip(mat, offset), rt, rows)
        for dst in (0, start + 1, start + 4*65536):
            with self.assertRaises(ValueError):
                e.check_mat(mat, rt[:-8] + struct.pack('<Q', dst), rows)

    def test_read_before_write(self):
        fields = [(4, True), (4, False), (8, True)]
        self.assertEqual(c.loads('5555000055555555', fields), 12)
        for text in ('555500005555555', '5550000055555555', '5555200055555555', '5555000055555557'):
            with self.assertRaises(ValueError):
                c.loads(text, fields)
        for line in ('', 'call 1 2', 'result 0 0\n', 'call -1 0\n', 'call ff 0a\n'):
            with self.assertRaises(ValueError):
                c.Trace(line).numbers('call', 'xd')

    def test_tracking_type_changes(self):
        def span(t, a, b):
            return ('E', t, (a * PAGE, b * PAGE), 9)
        initial = [span(7, 1, 8), span(2, 8, 10)]
        after = [span(7, 1, 2), span(2, 2, 5), span(7, 5, 6), span(9, 6, 8), span(4, 8, 10)]
        self.assertEqual(e.changes(initial, after), Counter({(7, 2): 12, (7, 9): 8, (2, 4): 8}))
        self.assertEqual(e.changes(initial, list(reversed(initial))), {})

    def test_verified_record(self):
        doc = load(PUBLIC)
        prior = load(EVIDENCE / 'ram-exit-2026-12-24.json')
        self.assertEqual(doc, prior | {'source_sha256': doc['source_sha256']})
        reference = load(run.w.REF)
        self.assertEqual(doc['linux'], reference['linux'])
        self.assertEqual(doc['sha256'], reference['sha256'])
        self.assertEqual(doc['source_sha256'], run.v.digest(run.SOURCE.read_bytes()))
        self.assertEqual(doc['plugin_header_sha256'], run.w.HEADER)
        self.assertEqual(doc['entry_el1_sha256'], run.tables.ENTRY_SHA)
        self.assertEqual(doc['uart_sha256'], load(run.BASE)['uart_sha256'])
        self.assertEqual(doc['exception_levels'], [1, 2])
        self.assertEqual(doc['guest_resets'], 2)
        report = doc['handoff']
        self.assertEqual(report['descriptors'], [91, 92, 98])
        self.assertEqual(report['successful_map_bytes'], [48*92, 48*98])
        self.assertEqual(report['matched_archive_bytes'], 345594)
        self.assertTrue(report['last_key_matched'] and report['stable_through_primary'])
        self.assertEqual(report['exit_status'], 0)
        self.assertEqual(report['identity_virtual_fields'], 7)
        consumed = report['after_primary']
        self.assertEqual(consumed['writes_to_observed_objects'], 0)
        self.assertEqual(consumed['descriptors_read'], doc['linux']['descriptors'])
        self.assertGreaterEqual(consumed['descriptor_bytes_read'], 28*98 + 7*8)
        self.assertEqual(consumed['runtime_virtual_fields_read'], 7)
        self.assertGreaterEqual(consumed['mat_bytes_read'], 16 + 40*20)
        self.assertEqual(report['mat']['entries'], 20)
        self.assertEqual(report['mat']['services'], 14)
        total = report['final_by_type_kib']
        self.assertEqual(sum(total[str(i)] for i in (1, 2, 3, 4, 7)), doc['linux']['efi_total_kib'])
        self.assertEqual(total['1'], report['pe_allocation_kib'] + report['kernel_copy_kib'])
        self.assertEqual(total['9'], report['map_gain_kib'] + 4)
        self.assertEqual(total['7'], report['conventional_kib'][-1])
        gains = ('kernel_copy_kib', 'data_gain_kib', 'boot_data_gain_kib', 'map_gain_kib')
        self.assertEqual(report['conventional_kib'][0] - total['7'], sum(report[key] for key in gains))
        self.assertEqual(total['5'] + total['6'],
                         sum(report['mat'][k] for k in ('code_kib', 'data_xp_kib', 'readonly_xp_kib')))


if __name__ == '__main__':
    unittest.main()
