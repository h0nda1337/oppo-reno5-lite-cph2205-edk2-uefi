# SPDX-License-Identifier: BSD-2-Clause
import struct
import unittest

import ram_load_checks as checks
from ram_load_checks import FIRST, KIB, PAGE, PAGES, TOTAL, WORDS
from run_ram_load import frame, pages, SIZE


def guest():
    rest = '4024252 3990000 3914000 960 64 0 65536 64000 10000 3990000'
    busy = '4024252 300000 225000 3670976 7248 0 65536 64000 25000 300000'
    return [f'LOAD {KIB}', 'BEFORE ' + rest, 'MINCORE 0 0',
            f'PASS 1 {WORDS}', f'MINCORE 1 {PAGES}', 'FILLED ' + busy,
            f'PASS 2 {WORDS}', f'MINCORE 2 {PAGES}', 'VERIFIED ' + busy,
            'RELEASED ' + rest, *[f'AFTER{i} ' + rest for i in range(1, 11)], 'END 0']


def footprint():
    # Fill a subset of the eligible space with a page-exact synthetic record.
    remaining = PAGES
    rows, pos, efi = ['load 4 0 0'], 0, []
    for lo, hi in checks.lk.merge_ranges(checks.Geometry('slot').system):
        a = (lo - FIRST) // PAGE
        count = min(remaining, (hi - lo) // PAGE)
        if pos != a:
            rows.append(f'{pos:x} {a:x} 0')
        pos = a + count
        rows.append(f'{a:x} {pos:x} 15')
        efi.append(('E', 7, (lo, lo + count * PAGE), 9))
        remaining -= count
        if not remaining:
            break
    if pos < TOTAL:
        rows.append(f'{pos:x} {TOTAL:x} 0')
    return rows + ['end'], efi


class LoadTest(unittest.TestCase):
    def test_telemetry(self):
        report = '\n'.join(guest()).encode('ascii')
        payload = pages.MARKER + struct.pack('<I', len(report)) + bytes(12) + report
        self.assertEqual(frame(payload.ljust(SIZE, b'\0')).splitlines(), guest())
        self.assertIsNone(frame(bytes(SIZE)))
        for bad in (payload, pages.MARKER.ljust(SIZE, b'\0'),
                    (pages.MARKER + struct.pack('<I', SIZE)).ljust(SIZE, b'\0')):
            with self.assertRaises(ValueError):
                frame(bad)

    def test_residency_release_and_accounting(self):
        rows = guest()
        self.assertEqual(checks.parse_guest(rows, 4024252)['before_minus_after_kib'], 0)
        for index in range(len(rows)):
            with self.subTest(missing=index), self.assertRaises(ValueError):
                checks.parse_guest(rows[:index] + rows[index+1:], 4024252)
        for at, before, after in [(0, str(KIB), '0'), (1, '3990000', '100000'), (2, '0 0', '0 1'),
                                  (3, str(WORDS), '1'), (4, str(PAGES), '917503'), (5, '3670976', '960'),
                                  (8, ' 0 65536', ' 4 65536'), (9, '65536', '1024'),
                                  (10, ' 960 ', ' 7000 '), (14, 'AFTER5', 'AFTER6'),
                                  (19, '10000', '8000'), (20, '0', '7')]:
            changed = rows.copy()
            changed[at] = rows[at].replace(before, after)
            self.assertNotEqual(changed, rows)
            with self.subTest(index=at), self.assertRaises(ValueError):
                checks.parse_guest(changed, 4024252)

    def test_host_observer(self):
        rows, efi = footprint()
        result = checks.parse_load(rows, efi)
        self.assertEqual(result['loads'], 2 * WORDS)
        self.assertEqual(result['below_4g_kib'] + result['above_4g_kib'], KIB)
        for invalid in [rows[:-1], rows[:1] + rows[2:], ['load 3 0 0'] + rows[1:],
                        ['load 4 0 1'] + rows[1:], ['load 4 1 0'] + rows[1:],
                        rows[:2] + rows[1:], [row.replace(' 15', ' 7') for row in rows]]:
            with self.assertRaises(ValueError):
                checks.parse_load(invalid, efi)
        for kind in [0, 5, 6, 8, 9, 10, 11]:
            with self.subTest(efi=kind), self.assertRaises(ValueError):
                checks.parse_load(rows, [('E', kind, efi[0][2], 9)] + efi[1:])
        # Correct byte total in the wrong place must fail even with a fabricated EFI entry.
        with self.assertRaisesRegex(ValueError, 'outside'):
            checks.parse_load(['load 4 0 0', f'0 {PAGES:x} 15', f'{PAGES:x} {TOTAL:x} 0', 'end'],
                              [('E', 7, (FIRST, FIRST + KIB * 1024), 9)])


if __name__ == '__main__':
    unittest.main()
