# SPDX-License-Identifier: BSD-2-Clause
"""Unit tests for the PC-only accounting. No boot or private capture required."""
import struct
import unittest

import ram_page_accounting as pages
import ram_virt_memblock as trace
from ram_virt_checks import decode, Geometry
from run_ram_pages import decode_frame, MARKER, SIZE
from test_ram_virt import model


def final_map():
    before = decode(model('slot'))[1][5]
    first, last = 0x1bfff9000, 0x1bfffb000
    rows = []
    for _, t, (a, b), flags in before:
        parts = [(t, a, b)]
        if a < first < last < b:
            parts = [(t, a, first), (9, first, last), (t, last, b)]
        attr = ('RUN|' if t in (5, 6) else '') + ('WB|UC' if flags else '|')
        for n, x, y in parts:
            rows.append(f'efi: 0x{x:x}-0x{y-1:x} [{pages.TYPES[n]}|{attr}]')
    return before, '\n'.join([
        'efi: MemMap Address : 0x1bfff9800', f'efi: MemMap Size : {48*len(rows):#x}',
        'efi: MemMap Desc. Size : 0x30', 'efi: MemMap Desc. Version : 0x1',
        'efi: ACPI 2.0=0x180210000', 'efi: Processing EFI memory map:', *rows])


class LinuxPageTests(unittest.TestCase):
    def test_efi_map_is_acpi_reclaim(self):
        before, log = final_map()
        report = pages.efi_map(log, Geometry('slot'), before)[-1]
        self.assertEqual(report['general_kib'], 4220824)
        self.assertEqual(report['map_pages_kib'], 8)
        self.assertEqual(report['tables_kib'], 4)
        self.assertEqual(report['runtime_kib'], 2112)
        for old, new in [('1bfff9800', '1bfff7040'), ('180210000', '180211000'),
                         ('[Runtime Data|RUN|WB|UC]', '[Runtime Data|WB|UC]'),
                         ('Desc. Size : 0x30', 'Desc. Size : 0x40'), ('ACPI Reclaim', 'Conventional')]:
            with self.subTest(change=old), self.assertRaises(ValueError):
                pages.efi_map(log.replace(old, new, 1), Geometry('slot'), before)
        with self.assertRaises(ValueError):
            pages.efi_map(log.rsplit('\n', 1)[0], Geometry('slot'), before)

    def test_outward_rounding_and_overlap(self):
        text = ' 0: 0x40000000..0x40000ffe  0 NONE\n 1: 0x40000fff..0x40001000  0 NONE'
        parts = pages.blocks(text, reservations=True)['NONE']
        self.assertEqual(pages.round_out(parts), [(0x40000000, 0x40002000)])
        self.assertRaises(ValueError, pages.blocks, text)
        for bad in ['40000ffe', '3fffffff', '1c0000000']:
            self.assertRaises(ValueError, pages.blocks, text.replace('40000fff', bad), reservations=True)
        self.assertRaises(ValueError, pages.blocks, text.replace(' 1:', ' 2:'), reservations=True)
        self.assertRaises(ValueError, pages.blocks, text.replace('NONE', 'NOMAP'), reservations=True)

    def test_page_flags(self):
        rows = '40000000 100000000 0\n100000000 1c0000000 100000000'
        self.assertEqual(pages.page_runs(rows)[pages.RESERVED], [(1 << 32, 0x1c0000000)])
        for bad in [rows[:-1] + '1', rows[:20], rows.replace('1c0000000', '1bffff000'),
                    rows.replace('0 0\n', '1 0\n'), rows.replace('000 0\n', '000 800000\n')]:
            self.assertRaises(ValueError, pages.page_runs, bad)

    def test_boot_not_free(self):
        log = ('Memory: 3951680K/4360368K available (15744K kernel code, 339540K reserved, 65536K cma-reserved)\n'
               'Freeing initrd memory: 288K\nFreeing unused kernel memory: 3136K')
        info = 'MemTotal: 4024252 kB\nCmaTotal: 65536 kB'
        self.assertEqual(pages.linux_counts(log, info, 294947)['memtotal_kib'], 4024252)
        for bad in [log.replace('3951680', '4024252'), log.replace('339540', '339536'),
                    log.replace('288K', '284K'), log + '\n' + log]:
            self.assertRaises(ValueError, pages.linux_counts, bad, info, 294947)
        self.assertRaises(ValueError, pages.linux_counts, log, info, 299008)

    def test_frame(self):
        data = b'LOG\nA\nEND 0\n'
        frame = bytearray(SIZE)
        self.assertIsNone(decode_frame(frame))
        frame[:16] = MARKER
        self.assertRaises(ValueError, decode_frame, frame)
        struct.pack_into('<I', frame, 16, len(data))
        frame[32:32+len(data)] = data
        self.assertEqual(decode_frame(frame), data.decode('ascii'))
        self.assertRaises(ValueError, decode_frame, frame[:-1])
        frame[32+len(data)-2] = ord('1')
        self.assertRaises(ValueError, decode_frame, frame)
        struct.pack_into('<I', frame, 16, SIZE)
        self.assertRaises(ValueError, decode_frame, frame)

    def test_section_and_table_boundaries(self):
        segments = [(0x40100000, 0x40200000), (0x40204000, 0x40301000)]
        self.assertEqual(pages.window_count(segments, 21), 2)
        self.assertEqual(pages.window_count(segments, 27), 1)
        self.assertEqual(pages.window_count(segments + [(0x100000000, 0x100001000)], 27), 2)

    def test_first_claim_before_memblock_events(self):
        rows = [
            'memblock_reserve: [0x40000400-0x400004ff] efi_memattr_init+0x10/0x20',
            'memblock_reserve: [0x40001000-0x4000100f] efi_config_parse_tables+0x10/0x20',
            ' memory size = 0x00000000 reserved size = 0x310',
            ' reserved.cnt  = 0x3',
            ' reserved[0x0]\t[0x40000400-0x400004ff], 0x100 bytes flags: 0x0',
            ' reserved[0x1]\t[0x40001000-0x4000100f], 0x10 bytes flags: 0x0',
            ' reserved[0x2]\t[0x40002000-0x400021ff], 0x200 bytes flags: 0x0',
            'memblock_remove: [0x0-0xfffffffffffffffe] reserve_regions+0x10/0x20']
        self.assertEqual(trace.initial_record(rows), [(0x40002000, 0x40002200)])
        self.assertRaises(ValueError, trace.initial_record, rows[1:])
        self.assertRaises(ValueError, trace.initial_record, rows[:-2] + rows[-1:])
        self.assertRaises(ValueError, trace.initial_record, [l.replace('0x310', '0x210') for l in rows])
        reserve = 'memblock_reserve: [0x40003000-0x40003fff] memblock_alloc_range_nid+0x10/0x20'
        request = ('memblock_phys_alloc_range: 4096 bytes align=0x1000 from=0x0 max_addr=0x1 '
                   'early_pgtable_alloc+0x28/0x50')
        for extra in [[request], [request, request], [request, reserve.replace('3fff', '3ffe')],
                      [request, reserve.replace('memblock_alloc_range_nid', 'other')],
                      ['memblock_phys_free: [0x40003000-0x40003fff] free_initmem+0x10/0x20']]:
            with self.subTest(extra=extra), self.assertRaises(ValueError):
                trace.replay(rows + extra, [])

    def test_shared_pages_count_once(self):
        owners = {'one': [(4096, 4396)], 'two': [(4500, 4520), (8192, 8242)]}
        result = trace.small_owners([(4096, 12288)], owners)
        self.assertEqual(result, {'one + two': 4, 'two': 4})
        self.assertRaises(ValueError, trace.small_owners, [(4096, 16384)], owners)

    def test_console_split_requires_init(self):
        serial = ['END', '[    0.0] Booting Linux on physical CPU 0x0',
                  '[    0.0] earlycon: pl11 at MMIO 0x0000000009000000 (options)',
                  '[    0.0] Kernel command line: initrd=TEST memblock=debug more',
                  '[    1.2] Run /init as init process']
        self.assertEqual(trace.split_uart(serial)[0], ['END'])
        for i in range(len(serial)):
            self.assertRaises(ValueError, trace.split_uart, serial[:i] + serial[i+1:])


if __name__ == '__main__':
    unittest.main()
