# SPDX-License-Identifier: BSD-2-Clause
"""Independent PLACE transcriptions, physical interval checks and native TCG controls."""
import json
import unittest

import linux_ram_place as p
import run_ram_place as run

# Known input shapes. Expected results come from the independent observations
# in ram-order, not from these two snippets.
FIRST = """LINUX PLACE KIB N 97 R 1
PE 19ADF1000 A 19AE00000
K 19AE00000 D 19CE40000
COPY 000000000 MAP 1BFFFC040
EQ 97 88 ORD 97 MASK 000
PRE 3791316 END 4166728
MEM 4024252 L 1421288 Z 65536
H 34752 2096 0 4 159720
GAP 17664 PE 3200 INIT 3136
DIFF 0 T 0 CRC 170E826C
FROM 000000000 TO 000000000
RESET IN 60 SECONDS""".splitlines()
LAST = """LINUX PLACE KIB N 101 R 2
PE 19ADEF000 A 19ADF0000
K 1A3A00000 D 1A5A40000
COPY 1A3A00000 MAP 1BFFFA040
EQ 88 101 ORD 101 MASK 000
PRE 3791316 END 4166720
MEM 4024252 L 1421288 Z 65536
H 72704 2096 0 12 121760
GAP 62784 PE 0 INIT 3136
DIFF 0 T 0 CRC 6C84CD82
FROM 000000000 TO 000000000
RESET IN 60 SECONDS""".splitlines()


def replace(screen, **changes):
    values = p.read_panel(screen) | changes
    for name, width in p.WIDTHS.items():
        values[name] = f'{values[name]:0{width}X}'
    return [pattern.format(**values) for pattern in p.ROWS]


class Panel(unittest.TestCase):
    def test_shape(self):
        for rows in (FIRST, LAST):
            self.assertEqual(replace(rows), rows)
            result = p.accounting(rows)
            self.assertTrue(result['same_order'] and result['exact_physical_fields'])
            self.assertEqual(result['held_kib'], 196572)
            for bad in (rows[1:], rows[::-1], rows + [''], [rows[0].replace('N ', 'N 0')] + rows[1:]):
                with self.assertRaises(ValueError):
                    p.accounting(bad)
            for i, row in enumerate(rows):
                for wrong in (row.lower(), row + ' ', row.replace(' ', '  ', 1)):
                    with self.subTest(line=i), self.assertRaises(ValueError):
                        p.accounting(rows[:i] + [wrong] + rows[i+1:])

    def test_bad_geometry(self):
        for rows in (FIRST, LAST):
            d = p.read_panel(rows)
            for change in (
                    dict(pe=d['pe']+1), dict(aligned=d['aligned']+65536), dict(code=d['code']+4096),
                    dict(data=d['data']-4096), dict(copy=0x19ae00000), dict(images=0),
                    dict(address=d['address']-64), dict(address=0x1bffff040), dict(address=0x1bfff1040),
                    dict(count=172), dict(first=98), dict(last=102), dict(order=d['count']-1),
                    dict(mask=1), dict(mask=256), dict(index=2), dict(kind=5), dict(crc=d['crc'] ^ 4),
                    dict(total=d['total']+4), dict(available=37952), dict(gap=98308), dict(low=1486824),
                    dict(before=d['final']), dict(swiotlb=512), dict(init=0), dict(ld=0),
                    dict(bs=10000, conventional=d['conventional']-10000),
                    dict(ldata=4, conventional=d['conventional']+d['ldata']-4, low=d['total']-p.HIGH)):
                with self.subTest(change=change), self.assertRaises(ValueError):
                    p.accounting(replace(rows, **change))
        with self.assertRaises(ValueError):
            p.accounting(replace(LAST, gap=98304))

    def test_partial_report(self):
        # A different physical boundary may be interesting. Never relabel it as
        # a complete match, discard the first different span, or claim its CRC.
        partial = replace(LAST, order=99, last=99, first=86, mask=0x90, index=2, kind=7,
                          start=0x40880000, end=0x42c7f000, crc=0x1177)
        data = p.accounting(partial)
        self.assertFalse(data['same_order'] or data['exact_physical_fields'])
        self.assertEqual(data['different_types'], [4, 7])
        self.assertEqual(data['first_difference']['index'], 2)
        for item in (dict(index=0), dict(index=101), dict(kind=0), dict(mask=16), dict(mask=0),
                     dict(end=0x42c80000), dict(end=0x42c7ffff), dict(end=0x40880000), dict(order=100)):
            with self.subTest(change=item), self.assertRaises(ValueError):
                p.accounting(replace(partial, **item))
        permuted = p.accounting(replace(FIRST, order=95, crc=10))
        self.assertFalse(permuted['same_order'])
        self.assertTrue(permuted['exact_physical_fields'])


class Replay(unittest.TestCase):
    def test_physical(self):
        report = p.ranges.RECORD.with_name('linux-place-cph2205-2026-12-25.json')
        board = json.loads(report.read_text())
        rows = report.with_suffix('.txt')
        self.assertEqual(rows.name, board['transcription'])
        actual = p.accounting(rows.read_text().splitlines())
        self.assertEqual(board['counters'], actual)
        comparison = board['comparison']
        self.assertEqual(comparison['control'], 'ram-place-2026-12-25.json')
        doc = json.loads(report.with_name(comparison['control']).read_text())
        digests = doc['sha256']
        self.assertEqual(board['fd_sha256'], digests['native_fd'])
        self.assertEqual(board['media_sha256'], {k: digests[k] for k in ('LINUX.EFI', 'INITRD.GZ')})
        self.assertEqual(actual['reference'], comparison['case'])
        self.assertEqual(actual['reference'], 'last')
        self.assertFalse(actual['exact_physical_fields'] or actual['same_order'])
        self.assertEqual(actual['matched'], [82, 95])
        self.assertEqual(actual['same_position'], 91)
        self.assertEqual(actual['different_types'], [3, 4, 9])
        self.assertEqual(actual['reconstructed_crc32'], 'e37cbaa8')
        self.assertEqual(actual['first_difference'], dict(index=53, type=4,
                                                          start='0x19fc00000', end='0x19fc01000'))
        traced = doc['cases']['last']['linux']
        self.assertEqual(comparison['differing_fields'], [k for k in actual if actual[k] != traced[k]])
        self.assertEqual(set(comparison['differing_fields']),
                         {'matched', 'same_position', 'exact_physical_fields', 'same_order', 'different_types',
                          'first_difference', 'reconstructed_crc32', 'before_kib'})
        self.assertEqual(actual['before_kib'] - traced['before_kib'], -4)
        self.assertEqual(comparison['physical_minus_simulated_before_kib'], -4)
        self.assertEqual(comparison['unmatched_descriptors'], actual['descriptors'] - actual['matched'][1])
        self.assertEqual(comparison['matching_descriptors_at_other_indices'], actual['matched'][1] - actual['same_position'])
        audit = json.loads(report.with_name('linux-audit-cph2205-2026-12-25.json').read_text())['counters']
        bank = json.loads(report.with_name('linux-banks-cph2205-2026-12-25.json').read_text())['counters']
        for field in ('descriptors', 'before_kib', 'final_kib', 'memtotal_kib', 'swiotlb_kib'):
            self.assertEqual(actual[field], audit[field])
        for field, name in (('low_kib', 'below_4g'), ('high_kib', 'above_4g'), ('managed_gap_kib', 'gap')):
            self.assertEqual(actual[field], bank['managed_kib'][name])
        self.assertEqual(sum(actual['held_by_type_kib'].values()), audit['efi_minus_memtotal_kib'])
        self.assertEqual(actual['memtotal_kib'] + actual['held_kib'], sum(bank['general_by_type_kib'].values()))

    def test_cross_checks(self):
        control = json.loads(p.ranges.RECORD.read_text())
        doc = json.loads(p.ranges.RECORD.with_name('ram-place-2026-12-25.json').read_text())
        self.assertEqual(doc['control'], p.ranges.RECORD.name)
        self.assertEqual(doc['sha256'], control['sha256'] | {'INITRD.GZ': p.ARCHIVE})
        self.assertEqual(doc['guest_resets'], 4)
        self.assertTrue(doc['matched_without_observer'])
        self.assertEqual(set(doc['cases']), set(p.ranges.BASES))
        for name, case in doc['cases'].items():
            measured = p.accounting(case['screen'])
            self.assertEqual(measured, case['linux'])
            self.assertEqual(measured['reference'], name)
            self.assertEqual(measured['descriptors'], case['matched_tcg_ranges'])
            self.assertEqual(case['shutdown'], 'guest-reset')
            self.assertEqual(case['media']['volume']['observed'], case['media']['volume']['required'])
            proof = case['handoff']
            run.compare(measured, control[name], proof)
            with self.assertRaises(ValueError):
                run.compare(measured, control[name], proof | {'accepted_map_sha256': '0'*64})
            with self.assertRaises(ValueError):
                run.compare(measured | {'memtotal_kib': 0}, control[name], proof)
        a, b = (doc['cases'][k]['linux']['held_by_type_kib'] for k in p.ranges.BASES)
        self.assertEqual(doc['last_minus_first_held_kib'], {k: b[k] - a[k] for k in a})
        self.assertEqual(sum(a.values()), sum(b.values()))


if __name__ == '__main__':
    unittest.main()
