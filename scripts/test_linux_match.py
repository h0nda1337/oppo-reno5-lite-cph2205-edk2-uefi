# SPDX-License-Identifier: BSD-2-Clause
"""Exercise the MATCH control, the two Linux views and the synthetic media offline."""
from contextlib import redirect_stdout
from copy import deepcopy
import gzip
from io import StringIO
import json
import random
import struct
import unittest
from unittest.mock import patch

import run_ram_match as run
from run_ram_match import match
import test_ram_layouts as layouts


class MatchMedia(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.input = gzip.compress(random.Random(1).randbytes(343000), mtime=0)

    def test_padding(self):
        payload = match.aligned(self.input)
        self.assertEqual(len(payload) % match.PAGE, 0)
        self.assertEqual(payload, self.input.ljust(len(payload), b'\0'))
        self.assertEqual(gzip.decompress(payload[:-1]), gzip.decompress(self.input))
        self.assertEqual(match.aligned(payload), payload + bytes(match.PAGE))
        for bad in (bytes(320 << 10), bytes(match.LIMIT), self.input[:-2]):
            with self.assertRaises((gzip.BadGzipFile, EOFError, ValueError)):
                match.aligned(bad)

    def test_change_length_not_storage(self):
        payload = match.aligned(self.input)
        files = layouts.FILES | {run.RAMDISK: payload}
        with patch.object(layouts, 'FILES', files):
            disk, _, _ = layouts.example(16, 0)
        hashes = {k: run.virt.digest(v) for k, v in files.items()}
        sectors = run.media.layout(disk, hashes)
        short, new, at = run.shortened(disk, payload, hashes, sectors)
        self.assertEqual((short[:at], short[at+4:]), (disk[:at], disk[at+4:]))
        self.assertEqual(short[at:at+4], struct.pack('<I', len(payload) - 1))
        self.assertEqual(new, hashes | {run.RAMDISK: run.virt.digest(payload[:-1])})
        for other, data in ((short, payload), (disk, payload[:-1]), (disk, payload[:-1]+b'X')):
            with self.assertRaises(ValueError):
                run.shortened(other, data, hashes, sectors)


class MatchMap(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ref = match.reference()
        cls.doc = json.loads(match.REFERENCE.read_text())
        cls.order = json.loads(match.ranges.RECORD.read_text())

    def test_reference(self):
        output = StringIO()
        with redirect_stdout(output):
            match.emit(self.ref)
        generated = output.getvalue().splitlines()
        self.assertEqual(len(generated), 103)
        self.assertIn('0x19adef000ULL', output.getvalue())
        self.assertIn('0x1a3a00000ULL', output.getvalue())
        with self.assertRaises(ValueError):
            match.emit(self.ref[:-1])

    def test_order_and_fields(self):
        case = self.doc['cases'][match.PROFILE]
        values = dict(matching=101, same_position=101, different_types=[], first_difference=None,
                      exact_in_order=True)
        rows = match.check.recover(case, self.order['last']['observer']['physical_ranges'])[1]
        run.compare_rows(values, rows, self.ref)
        swapped = rows[1::-1] + rows[2:]
        with self.assertRaises(ValueError):
            run.compare_rows(values, swapped, self.ref)
        run.compare_rows(values | dict(same_position=99, exact_in_order=False), swapped, self.ref)
        label, kind, span, attr = rows[0]
        for other in ((label, kind, span, attr ^ 1), (label, 4, span, attr),
                      (label, kind, (span[0]+4096, span[1]), attr)):
            with self.assertRaises(ValueError):
                run.compare_rows(values, [other] + rows[1:], self.ref)

    def test_mismatch(self):
        base = self.order['last']['observer']['physical_ranges']
        rows = match.check.recover(self.doc['cases']['288-16'], base)[1]
        d = dict(count=96, images=1, equal=84, ordered=47, diff=44, kind=7, mask=0x29a,
                 start=0xc0000000, end=0x19adf2000, crc=0xa892ff68)
        values = match.comparison(d, self.ref)
        run.compare_rows(values, rows, self.ref)
        for change in (dict(diff=0), dict(diff=86), dict(start=0xc0000001), dict(end=0xc0000000),
                       dict(kind=8), dict(kind=0), dict(mask=0), dict(mask=0x39a), dict(ordered=85)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                match.comparison(d | change, self.ref)

    def test_complete(self):
        d = dict(count=101, images=2, equal=101, ordered=101, diff=0, kind=0, mask=0,
                 start=0, end=0, crc=0xe37cbaa8)
        result = match.comparison(d, self.ref)
        self.assertTrue(result['exact_in_order'])
        self.assertFalse(match.comparison(d | dict(ordered=99), self.ref)['exact_in_order'])
        for change in (dict(crc=0), dict(images=1), dict(ordered=100), dict(mask=8),
                       dict(start=0x40000000), dict(diff=1), dict(count=102)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                match.comparison(d | change, self.ref)


class MatchRecord(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.data = json.loads(match.REFERENCE.with_name('ram-match-2026-12-25.json').read_text())
        cls.cases = cls.data['cases']
        cls.full = cls.cases[match.PROFILE]
        cls.trim = cls.cases[match.PROFILE+'-short']
        cls.ref = match.reference()

    def test_all_traces(self):
        record = json.loads(match.REFERENCE.read_text())
        baseline = json.loads(match.ranges.RECORD.read_text())['last']['observer']['physical_ranges']
        self.assertEqual(self.data['reference'], match.REFERENCE.name)
        self.assertEqual(self.data['sha256'], record['sha256'] | {run.RAMDISK: match.ARCHIVE})
        self.assertEqual(self.data['guest_resets'], 8)
        self.assertEqual(list(self.cases), [key + ('-short' if trim else '') for key, trim in run.NAMES])
        for name, trim in run.NAMES:
            with self.subTest(profile=name, trimmed=trim):
                case = self.cases[name + ('-short' if trim else '')]
                before = record['cases'][name]
                self.assertEqual(case['profile'], name)
                self.assertEqual(case['size'], match.SIZE - int(trim))
                self.assertEqual(case['archive_sha256'],
                                 'aad077b35190db11648e0725365fb339036cfa27710ac7ab4dfa5d949ac323e2'
                                 if trim else match.ARCHIVE)
                for field in ('physical_map_sha256', 'accepted_map_sha256'):
                    self.assertEqual(case[field], before['handoff'][field])
                self.assertTrue(case['plain_match'])
                self.assertEqual(case['shutdown'], 'guest-reset')
                rows = match.check.recover(before, baseline)[1]
                values = match.accounting(case['screen'])
                run.compare(values, before, rows, case['size'])
                self.assertEqual(values['exact_in_order'], name == match.PROFILE)
                self.assertEqual(values['memtotal_kib'], 4024252 if trim else 4024256)

    def test_partial_page_only(self):
        self.assertEqual(run.pair(self.trim, self.full), self.data['padded_minus_short'])
        for bad in (self.full | dict(size=match.SIZE+1), self.full | dict(profile='288-27'), self.trim):
            with self.assertRaises(ValueError):
                run.pair(self.trim, bad)
        changed = deepcopy(self.full)
        changed['screen'][4] = 'PRE 3791316 END 4166720'
        with self.assertRaises(ValueError):
            run.pair(self.trim, changed)

    def test_mistranscriptions(self):
        lines = self.full['screen']
        with patch.object(match, 'reference', return_value=self.ref):
            for bad in (lines[:11], lines + lines[:1], lines[::-1]):
                with self.assertRaises(ValueError):
                    match.accounting(bad)
            for i, old, new in ((0, '101', '0101'), (1, 'E37CBAA8', 'E37CBAA0'), (1, 'AA8', 'aa8'),
                                (2, '000', '008'), (3, 'TO ', 'TO 0'), (4, '3791312', '3791313'),
                                (5, '4024256', '4024252'), (6, '139532', '139536'),
                                (7, '262116', '262112'), (7, '65536', '65532'),
                                (8, 'FC000000', 'F8000000'), (8, 'F8000000', 'F8000001'),
                                (9, '10064', '10060'), (10, 'MISS 0', 'MISS 4'),
                                (10, '339592', '339588'), (11, '60', '600')):
                bad = lines.copy()
                self.assertIn(old, bad[i])
                bad[i] = bad[i].replace(old, new)
                with self.subTest(line=bad[i]), self.assertRaises(ValueError):
                    match.accounting(bad)


if __name__ == '__main__':
    unittest.main()
