# SPDX-License-Identifier: BSD-2-Clause
import unittest

import ram_pfn_checks as m
from test_ram_load import guest, PAGES, KIB, TOTAL, PAGE

MEM = 4024252
FIRST = m.FIRST
END = FIRST + MEM // 4
USED = FIRST + PAGES
HALF = PAGES // 2
ORDER = [f'{FIRST + HALF:x} {HALF:x}', f'{FIRST:x} {HALF:x}']
COVERAGE = ['load 4 0 0', f'0 {PAGES:x} 15', f'{PAGES:x} {TOTAL:x} 0', 'end']


def specimen():
    meta = ['LOG', 'FILE /proc/meminfo', 'FILE /proc/iomem',
            'FILE /sys/kernel/debug/memblock/memory', 'FILE /sys/kernel/debug/memblock/reserved',
            'PFN', f'{FIRST * PAGE:x} {END * PAGE:x} 0', f'{END * PAGE:x} {m.STOP * PAGE:x} 100000', 'END 0']
    body = guest()
    for phase, pos in reversed(list(enumerate([3, 5, 8, 9]))):
        mapped = phase in (1, 2)
        sequence = [f'MAP{phase}', *(ORDER if mapped else []), f'CHECKED {PAGES}', f'FLAGS{phase}']
        if mapped:
            sequence.append(f'{USED:x} 1800')
        sequence.extend([f'{END:x} 0', f'{m.STOP:x} 100000', f'ENDMAP{phase}'])
        body[pos:pos] = sequence
    return '\n'.join([*meta, *body, ''])


class PfnTest(unittest.TestCase):
    def test_mapping_and_flags(self):
        _, telemetry, checks = m.examine(specimen(), ORDER, COVERAGE, MEM)
        self.assertEqual(telemetry['allocated_kib'], KIB)
        self.assertEqual(checks['mapped_anonymous_in_tcg_frames_kib'], [0, KIB, KIB, 0])
        self.assertEqual(checks['ordered_runs'], 2)
        self.assertEqual(checks['pagemap_snapshots'], 4)
        self.assertEqual(checks['kpageflags_snapshots'], 5)

    def test_virtual_order_not_just_a_set(self):
        self.assertEqual(sorted(m.ordered(ORDER)), [(FIRST * PAGE, (FIRST+HALF) * PAGE),
                                                    ((FIRST+HALF) * PAGE, USED * PAGE)])
        wrong = [*ORDER[::-1], ORDER[1]]
        for change in (wrong, ORDER[1:], ORDER[:1] * 2, ['0 e0000'], [f'{FIRST:x} dffff'],
                       [f'{m.STOP:x} e0000'], [ORDER[0], '0123 5678'], ORDER[::-1]):
            with self.subTest(change=change), self.assertRaises(ValueError):
                m.ordered(change)
        # Reverse two chunks without changing the covered page set.
        third = [f'{FIRST+3*HALF//2:x} {HALF//2:x}', f'{FIRST+HALF:x} {HALF//2:x}', ORDER[1]]
        self.assertEqual(m.lk.merge_ranges(m.ordered(third)), m.lk.merge_ranges(m.ordered(ORDER)))
        with self.assertRaises(ValueError):
            m.examine(specimen(), third, COVERAGE, MEM)

    def test_missing_or_conflicting_guest_evidence(self):
        raw = specimen()
        for source, target in [('MAP0\n', 'MAP0\n' + ORDER[0] + '\n'), ('MAP2', 'MAP1'),
                               ('ENDMAP3\n', ''), ('FLAGS1', 'FLAGS2'), ('CHECKED 917504', 'CHECKED 917503'),
                               (f'{USED:x} 1800', f'{USED - 1:x} 1800'),
                               (' 1800\n', ' 1000\n'), (' 1800\n', ' 100001800\n'),
                               (' 1800\n', ' 801800\n'), (' 1800\n', ' 41800\n'),
                               (f'{m.STOP:x} 100000', f'{m.STOP - 1:x} 100000'),
                               (f'{END:x} 0', f'{END+1:x} 0'),
                               (f'{END:x} 0', f'{END:x} 100000000'), (' 100000\nENDMAP', ' 100800\nENDMAP')]:
            with self.subTest(source=source, target=target), self.assertRaises(ValueError):
                m.examine(raw.replace(source, target, 1), ORDER, COVERAGE, MEM)

    def test_counters_and_physical_coverage(self):
        shifted = [COVERAGE[0], '0 1 0', f'1 {PAGES + 1:x} 15', f'{PAGES + 1:x} {TOTAL:x} 0', 'end']
        for counts, total in ((shifted, MEM), (COVERAGE, MEM + 4), (COVERAGE[:-1], MEM)):
            with self.assertRaises(ValueError):
                m.examine(specimen(), ORDER, counts, total)

    def test_shared_owners_are_charged_once(self):
        p = FIRST * PAGE
        area = [(p, p + 2*PAGE)]
        owners = dict(alpha=[(p, p+4)], beta=[(p+100, p+104)], gamma=[(p + PAGE, p + 2*PAGE)])
        self.assertEqual(m.caller_pages(area, owners), {'alpha + beta': 4, 'gamma': 4})
        with self.assertRaises(ValueError):
            m.caller_pages(area, dict(alpha=owners['alpha']))
