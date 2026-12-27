# SPDX-License-Identifier: BSD-2-Clause
"""Failure controls for GRAIN's transcript, independent map and data trace."""
from copy import deepcopy
import json
import struct
import unittest

import ram_grain_checks as g
import run_ram_grain as run


def synthetic_map():
    """Build 96 descriptors from interval sets, without using any QMP dump."""
    entries = [('E', 0, span, 0) for span in g.HIDDEN]
    entries.extend(('E', 0, span, 9) for span in g.types.FIXED)
    for n, a, kb in ((5, 0x19f000000, 1152), (6, 0x19f200000, 960),
                     (9, 0x19fd0e000, 4), (9, 0x1bfff9000, 8)):
        entries.append(('E', n, (a, a+kb*1024), 9 | (g.RUN if n in (5, 6) else 0)))
    rest = g.lk.subtract(g.types.SLOT, g.select(entries, 'E'))
    a, e = rest[0]
    while len(entries) + len(rest) < 96:
        entries.append(('E', 7, (a, a+4096), 9))
        a += 4096
    rest[0] = a, e
    entries.extend(('E', 7, span, 9) for span in rest)
    return entries


def encode(entries):
    raw = bytearray(struct.pack('<QQI4xQQ', len(entries)*48, 48, 1, 7, 6288))
    va = 0x20000000
    for _, kind, (a, e), flags in entries:
        raw.extend(struct.pack('<I4xQQQQ8x', kind, a, va if flags & g.RUN else 0,
                               (e-a)//4096, flags))
        if flags & g.RUN:
            va += e-a
    return raw


def synthetic_trace(*extra):
    spans = [(a, e, 3) for a, e in g.Geometry('slot').pins + g.b.TAILS]
    spans.extend((a, e, 1) for a, e in g.FDT_READS)
    spans.extend((a, e, 2) for a, e in g.FRAME)
    spans.extend(extra)
    boundaries = {0: 0}
    for a, e, mask in sorted(spans):
        boundaries[(a - g.b.DRAM[0])//4096] = mask
        boundaries[(e - g.b.DRAM[0])//4096] = 0
    text = ['GRAIN 450000 500000 3840 4 0']
    prior = None
    for i, v in sorted(boundaries.items()):
        if prior != v:
            text.append(f'{i:x} {v}')
        prior = v
    return '\n'.join([*text, 'END', ''])


class Grain(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.doc = json.loads(run.RECORD.read_text())
        cls.rows = cls.doc['cases']['late']['screen']

    def test_report(self):
        self.assertEqual(run.report(self.doc['cases']), self.doc)
        for case in ('plain', 'watched', 'expanded', 'late', 'late_watched'):
            m = g.screen.accounting(self.doc['cases'][case]['screen'])
            self.assertEqual((m['delta_match_kib'], m['delta_4g_total_kib'], m['delta_4g_free_kib']),
                             (175680, 5632, -8064))

    def test_physical_transcription(self):
        evidence = run.RECORD.parent
        d = json.loads((evidence/'linux-grain-cph2205-2026-12-26.json').read_text())
        rows = (evidence/d['transcription']).read_text(encoding='ascii').splitlines()
        self.assertEqual(g.screen.accounting(rows), d['counters'])
        self.assertEqual((d['fd_sha256'], d['media_sha256']), (run.FD, run.FILES))
        comp = d['comparison']
        previous = json.loads((evidence/comp['previous_phone']).read_text())
        self.assertEqual(d['counters']['memtotal_kib'] - previous['counters']['memtotal_kib'],
                         d['counters']['delta_match_kib'])
        self.assertEqual(comp['coloros_target_kib'] - d['counters']['memtotal_kib'], comp['remaining_kib'])
        self.assertEqual(comp['control'], run.RECORD.name)
        self.assertEqual([k for k, v in self.doc['cases'].items() if v.get('screen') == rows],
                         comp['matching_screens'])
        self.assertEqual(d['dxe']['plan_kib'], d['dxe']['verified_low_kib'] + d['dxe']['verified_high_kib'])

    def test_rows(self):
        for raw, wrong in (('N 96', 'N 999'), ('P 64', 'P 4'), ('BAD 0', 'BAD 1'),
                           ('4199936', '4199872'), ('1486584', '1486824'),
                           ('1567232', '1567231'), ('384 INIT', '320 INIT'),
                           ('CMA 0', 'CMA 65536'), ('36864', '36800'), ('CPU 1', 'CPU 8'),
                           ('1BFFF9040', '1BFFF9000'), ('1BFFF9040', '1A6000040'),
                           ('C65AB528', 'c65ab528'), ('4186240', '4186244')):
            with self.subTest(raw=raw), self.assertRaises(ValueError):
                g.screen.accounting([line.replace(raw, wrong) for line in self.rows])
        for rows in (self.rows[1:], self.rows[::-1], self.rows+[''], self.rows[:3]*4):
            with self.assertRaises(ValueError):
                g.screen.accounting(rows)

    def test_map(self):
        table = synthetic_map()
        rows = self.rows.copy()
        rows[10] = 'EFI ' + g.fingerprint(table) + ' PFN 00000000'
        raw = encode(table)
        self.assertEqual(g.reconcile(raw, rows)['full_granules_kib'], 4220352)
        self.assertEqual(g.reconcile(encode(table[::-1]), rows), g.reconcile(raw, rows))
        for pos in (0, 8, 16, 32, 40, 48, 56, 64, 72, len(raw)-16):
            changed = raw.copy()
            changed[pos] ^= 8
            with self.subTest(pos=pos), self.assertRaises(ValueError):
                g.reconcile(changed, rows)
        with self.assertRaises(ValueError):
            g.reconcile(raw[:-1], rows)
        with self.assertRaises(ValueError):
            g.reconcile(raw, self.rows)

    def test_holes_even_with_matching_hash(self):
        for start, end in g.EXCLUDED:
            table = synthetic_map()
            i = next(i for i, (_, n, _, _) in enumerate(table) if n == 7)
            table[i] = ('E', 7, (start, start+4096), 9)
            rows = self.rows.copy()
            rows[10] = 'EFI ' + g.fingerprint(table) + ' PFN 00000000'
            with self.assertRaises(ValueError):
                g.reconcile(encode(table), rows)

    def test_observer(self):
        trace = synthetic_trace()
        self.assertEqual(g.observe(trace)['swept_pages_read_and_written'], 182725)
        for a, z in (*g.EXCLUDED, g.RAMDISK, *g.SSMR, (0x80000000, 0x80001000)):
            for flag in (1, 2, 3):
                with self.subTest(a=a, flag=flag), self.assertRaises(ValueError):
                    g.observe(synthetic_trace((a, min(a+4096, z), flag)))
        for wrong in (trace.replace('3840 4 0', '3840 4 1'), trace.replace('END', 'wrong'),
                      trace.replace('0 0\n', '0 0\n0 0\n', 1), trace.replace(' 3\n', ' 2\n')):
            with self.assertRaises(ValueError):
                g.observe(wrong)

    def test_closed(self):
        for case, field, key, value in (('late', 'efi', 'fixed_kib', 9),
                                         ('watched', 'observer', 'invalid', 1),
                                         ('expanded', 'acpi', 'cpus', 1),
                                         ('data-crc', 'media', 'gicd_typer2_read_as_zero', 1)):
            cases = deepcopy(self.doc['cases'])
            cases[case][field][key] = value
            with self.assertRaises(ValueError):
                run.compare(cases)
        cases = deepcopy(self.doc['cases'])
        cases['data-crc']['media']['volume']['observed']['LINUX.EFI'] = 1
        with self.assertRaises(ValueError):
            run.compare(cases)

    def test_scrolled_crc(self):
        media = run.media
        rows = [*media.COMMON[-2:], media.CLOSED['data-crc'][0],
                media.SUCCESS[1], media.CLOSED['data-crc'][1], media.RESET]
        media.check_screen(rows, 'data-crc', profile='grain')
        for n in range(len(rows)):
            with self.assertRaises(ValueError):
                media.check_screen(rows[:n]+rows[n+1:], 'data-crc', profile='grain')
        with self.assertRaises(ValueError):
            media.check_screen(rows, 'data-crc')
        with self.assertRaises(ValueError):
            media.check_screen(rows + [media.READY], 'data-crc', profile='grain')
