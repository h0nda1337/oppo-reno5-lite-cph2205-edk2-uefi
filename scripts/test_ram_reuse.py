# SPDX-License-Identifier: BSD-2-Clause
"""Tests for same-boot EFI handoff, page reuse and TCG coverage in QEMU."""
import json
import unittest

import ram_reuse_checks as c
from ram_virt_checks import FRAMEBUFFER
import run_ram_reuse as r
from test_ram_pages import final_map

TOP = 'data 2000000000 1200000000 5 1\n'
SAMPLE = TOP + '1 1\n3 2\n4 3\n180000 0\nend\n'
FIRST, PAGE = c.FIRST, c.PAGE
KB = 1 << 10


class ReuseTests(unittest.TestCase):
    def test_expand(self):
        data, totals = c.accesses(SAMPLE)
        self.assertEqual(len(data), 1572864)
        self.assertEqual(totals['dram_stores'], 1200000000)
        self.assertEqual(c.coverage(data, [(FIRST, FIRST + 6*PAGE)]), [8, 4, 8, 4])
        self.assertEqual(c.coverage(data, [(c.STOP-PAGE, c.STOP)]), [4, 0, 0, 0])
        self.assertEqual(c.coverage(data, []), [0, 0, 0, 0])

    def test_bad_coverage(self):
        for old, new in (('1200000000', '1'), (' 1\n3', ' 7\n3'), ('180000', '180001'),
                         ('180000', '17ffff'), ('1 1\n3', '1 1\n1'), ('4 3', '4 2'),
                         ('1 1\n3', '10 1\n3'), ('end\n', ''), ('end\n', 'end\nend\n'),
                         ('3 2', '03 2'), ('data', 'other')):
            with self.subTest(old=old, new=new), self.assertRaises(ValueError):
                c.accesses(SAMPLE.replace(old, new))

    def test_page_geometry(self):
        data = c.accesses(SAMPLE)[0]
        for spans in ([(FIRST, FIRST+1)], [(FIRST-PAGE, FIRST)], [(FIRST, FIRST)],
                      [(c.STOP, c.STOP+PAGE)], [(FIRST, FIRST+2*PAGE), (FIRST+PAGE, FIRST+3*PAGE)]):
            with self.subTest(spans=spans), self.assertRaises(ValueError):
                c.coverage(data, spans)
        with self.assertRaises(ValueError):
            c.coverage(bytes([4]), [(FIRST, FIRST+PAGE)])

    def test_reservations_require_no_data_events(self):
        span = [(c.STOP-PAGE, c.STOP)]
        data = bytearray(c.PAGES)
        c.ensure_idle(data, span, 'end')
        for event in (1, 2, 3):
            data[-1] = event
            with self.assertRaises(ValueError):
                c.ensure_idle(data, span, 'end')

    def test_required_load_and_reserved_ranges(self):
        used = [(FIRST, FIRST + c.load.KIB*KB)]
        # Use disjoint test ranges far from the allocation in this unit model.
        first = FIRST + c.load.KIB*KB
        names = ('excluded', 'logs', 'ssmr', 'runtime_code', 'runtime_data', 'acpi')
        groups = {name: [(first+i*PAGE, first+(i+1)*PAGE)] for i, name in enumerate(names)}
        base = first + 64*PAGE
        groups['display'] = [(base, base + FRAMEBUFFER[0][1] - FRAMEBUFFER[0][0])]
        data = bytearray(c.PAGES)
        data[:c.load.PAGES] = b'\x03' * c.load.PAGES
        frame = (base - FIRST) // PAGE
        visible = 4352 * 2400 // PAGE
        data[frame:frame+visible] = b'\x02' * visible
        c.check_access(data, groups, used)
        for name in names:
            pos = (groups[name][0][0] - FIRST) // PAGE
            for event in ((1, 2, 3) if name in names[:3] else (2, 3)):
                data[pos] = event
                with self.subTest(name=name, event=event), self.assertRaises(ValueError):
                    c.check_access(data, groups, used)
            data[pos] = 0
        for pos, value in ((0, 1), (c.load.PAGES-1, 2), (frame, 3),
                           (frame+visible-1, 0), (frame+visible, 2)):
            prior, data[pos] = data[pos], value
            with self.subTest(pos=pos), self.assertRaises(ValueError):
                c.check_access(data, groups, used)
            data[pos] = prior

    def test_map_identity_includes_order_flags_and_pointer(self):
        _, log = final_map()
        base, size, rows = c.pa.efi_rows(log)
        self.assertEqual(size, 48 * len(rows))
        expected = dict(map_address=base, rows=rows)
        self.assertEqual(c.verify_map(log, expected), rows)
        changed = [(*rows[0][:3], rows[0][-1] ^ 1), *rows[1:]]
        for diff in (dict(map_address=base+8), dict(rows=changed),
                     dict(rows=rows[1:] + rows[:1]), dict(rows=rows[:-1])):
            with self.assertRaises(ValueError):
                c.verify_map(log, expected | diff)

    def test_access_and_allocation(self):
        data = c.accesses(SAMPLE)[0]
        spans = [(FIRST, FIRST+4*PAGE)]
        last = [(FIRST+3*PAGE, FIRST+4*PAGE)]
        self.assertEqual(c.profile(spans, last, last, data),
                         dict(total=16, managed=4, load=4, read=8, written=12, both=4, untouched=0))
        for managed, used in (([], last), (spans, spans)):
            with self.assertRaises(ValueError):
                c.profile(spans, managed, used, data)

    def test_aggregate(self):
        result = json.loads(r.PFN_REF.with_name('ram-reuse-order-2026-12-25.json').read_text())
        # PFN choice and per-boot access counts can vary. Preserve the complete
        # accepted map, reservations, managed totals, input and observer contracts.
        for date in ('2026-12-24', '2026-12-25'):
            prior = json.loads(r.PFN_REF.with_name(f'ram-reuse-{date}.json').read_text())
            self.assertEqual(result, prior | {'plugins': result['plugins'], 'boots': result['boots']})
            self.assertEqual(result['plugins'].keys(), prior['plugins'].keys())
            self.check_boots(prior)
        self.check_boots(result)
        for p in (r.machine.SOURCE, r.runner.SOURCE, r.exit_run.SOURCE):
            self.assertEqual(result['plugins'][p.name], r.v.digest(p.read_bytes()))

    def check_boots(self, result):
        accepted = json.loads(r.EXIT_REF.read_text())['handoff']
        common = result['common']
        self.assertEqual(common['accepted_map_sha256'], accepted['accepted_map_sha256'])
        self.assertEqual(result['inputs'], r.inputs(False)['inputs'])
        self.assertEqual(result['traced_fd_sha256'], r.pfns.TRACE)
        pairs = [(boot['el'], boot['traced']) for boot in result['boots']]
        self.assertEqual(pairs, [(1, False), (1, True), (2, False), (2, True)])
        self.assertEqual(common['table_pages'], 25)
        self.assertEqual(common['descriptor_count'], 98)
        self.assertEqual(sum(common['managed_kib'].values()), 4024252)
        self.assertEqual(common['memtotal_kib'], 4024252)
        costs = result['linux_reservations_kib']
        self.assertEqual(costs['payload']['pe_image'], {'memmap_alloc': accepted['pe_allocation_kib']})
        self.assertEqual(costs['payload']['fdt_capacity']['early_pgtable_alloc'], 2044)
        self.assertEqual(costs['payload']['archive_pages'], {'orphan': 4})
        self.assertEqual(sum(sum(record.values()) for record in costs['by_type'].values()), 196572)
        for boot in result['boots']:
            self.assertTrue(boot['reset'])
            self.assertEqual((boot['passes'], boot['snapshots'], boot['stores_to_tables_in_dxe']), (2, 10, 0))
            self.assertLessEqual(abs(boot['guest_free_list_residual_kib']), 1024)
            life = boot['pages_kib']
            self.assertEqual(life['descriptors'], 98)
            self.assertTrue(0 < life['descriptors_used'] < 98)
            full = life['all_dram']
            self.assertEqual((full['total'], full['managed'], full['load']), (6291456, 4024252, 3670016))
            for key in ('banks', 'by_type'):
                for name, expected in full.items():
                    self.assertEqual(sum(item[name] for item in life[key].values()), expected)
            for name, item in life['by_type'].items():
                self.assertEqual(item['managed'], common['managed_kib'][name])
                if name in costs['by_type']:
                    self.assertEqual(sum(costs['by_type'][name].values()) + item['managed'], item['total'])
            self.assertEqual(life['firmware']['sweep']['managed'], 679732)
            self.assertEqual(life['banks']['below_4g']['managed'], 1421288)
            self.assertEqual(life['banks']['above_4g']['managed'], 2602964)
            for k in ('below_4g', 'above_4g'):
                self.assertGreater(life['banks'][k]['load'], 0)
            for group in ('by_type', 'payload', 'firmware', 'restrictions'):
                for obj in life[group].values():
                    self.assertLessEqual(obj['load'], min(obj['managed'], obj['both']))
                    self.assertEqual(obj['read'] + obj['written'] - obj['both'] + obj['untouched'], obj['total'])
            for name in ('excluded', 'ssmr', 'logs'):
                area = life['restrictions'][name]
                self.assertEqual(area['untouched'], area['total'])
            for name, size in (('virtual_disk', 65536), ('tables_low', 88), ('tables_high', 12)):
                self.assertEqual(life['payload'][name]['managed'], size)


if __name__ == '__main__':
    unittest.main()
