# SPDX-License-Identifier: BSD-2-Clause
"""Synthetic, offline counterexamples to the QEMU observer acceptance rules."""
from pathlib import Path
import json
import shutil
import tempfile
import unittest
from unittest.mock import patch

import ram_watch_checks as watch
import run_ram_watch as run


def summary(accepted=True, extra=(), *, guarded=False):
    base = watch.FIRST
    if accepted:
        lines = ['stages 1 5 5 1', 'status 0 0 0 0 21201', 'words' + ' 93555200' * 4 + ' 52922880']
        active = [(watch.FDT, 1, 0, 0), (watch.FRAME, 0, 1, 0), (watch.DISK, 24, 0, 0)]
        if guarded:
            lines[2] = 'words' + ' 117138944' * 5
            pins = watch.Geometry('slot', low_windows=watch.Guard.ALL).pins
        else:
            active += [(s, 2, 2, 2048) for s in watch.b.TAILS]
            pins = watch.Geometry('slot').pins
        active += [(s, 18, 2, 2560) for s in pins]
    else:
        lines = ['stages 0 0 0 1', 'status 0 0 0 0 0', 'words 0 0 0 0 0']
        active = [(watch.SEC, 1, 1, 0), (watch.FDT, 1, 0, 0)]
    cursor = 0
    for (start, stop), r, w, step in sorted(active + list(extra)):
        a = (start - base) // watch.PAGE
        z = (stop - base) // watch.PAGE
        if cursor < a:
            lines.append(f'{cursor:x} {a:x} 0 0 0 0 0')
        lines.append(f'{a:x} {z:x} {r} {w} {step} 0 0')
        cursor = z
    if cursor < watch.TOTAL:
        lines.append(f'{cursor:x} {watch.TOTAL:x} 0 0 0 0 0')
    return lines + ['end']


class Watch(unittest.TestCase):
    def test_rebuilt_pattern_observer(self):
        now = json.loads(run.REF.with_name('ram-watch-v2-2026-12-25.json').read_text())
        prior = json.loads(run.REF.with_name('ram-watch-v2-2026-12-24.json').read_text())
        source = run.v.digest(run.SOURCE.read_bytes())
        self.assertEqual(now, prior | {'observer_source_sha256': source})
        self.assertEqual(now['guest_resets'], 129)

    def test_pair_and_late_check(self):
        result = watch.check(summary(), True)
        self.assertEqual(result['sweep_pages'], 182725)
        self.assertEqual(result['final_pin_words'], 52922880)
        self.assertEqual(result['absent_kib'], 2032280)
        self.assertEqual(watch.check(summary(False), False)['sweep_kib'], 0)

    def test_tamper(self):
        cases = (
            ('stages 1 5 5 1', 'stages 1 5 4 1'),
            ('status 0 0 0 0 21201', 'status 0 0 0 0 0'),
            ('93555200', '93555199'), ('52922880', '0'),
            ('\n0 880', '\n1 880'), ('880 2c80', '87f 2c80'),
            ('60600 61000', '60600 60fff'),
            ('18 2 2560', '18 2 2048'), ('18 2 2560', '16 2 2560'),
            ('18 2 2560', '2 2 2048'), ('18 2 2560', '18 2 2559'),
            ('2 2 2048', '2 2 0'), ('2 2 2048', '18 2 2560'),
            ('2560 0 0', '2560 0 1'), ('2560 0 0', '2560 16 0'),
            (' 24 0 0 0 0', ' 24 1 0 0 0'), (' 24 0 0 0 0', ' 4 0 0 0 0'),
            ('17300 1733b 1 0', '17300 1733b 1 1'),
            ('180000', '17ffff'), ('end', 'end\nend'),
        )
        good = '\n'.join(summary())
        for src, dst in cases:
            with self.subTest(src=src, dst=dst):
                self.assertIn(src, good)
                with self.assertRaises(ValueError):
                    watch.check(good.replace(src, dst, 1).splitlines(), True)

    def test_wrong_origin(self):
        for flag in range(4):
            lines = summary()
            row = lines[1].split()
            row[flag+1] = '1'
            lines[1] = ' '.join(row)
            with self.assertRaises(ValueError):
                watch.check(lines, True)

    def test_exclusions(self):
        for span in (watch.LOGS[0], watch.RAMDISK, (0x1a6000000, 0x1a6001000),
                     (0x1bffff000, watch.END), (0xa0000000, 0xa0001000),
                     (watch.FRAME[1], watch.FRAME[1] + 4096)):
            for masks in [(1, 0), (0, 1)]:
                with self.subTest(span=span, rw=masks), self.assertRaises(ValueError):
                    watch.check(summary(extra=[(span, *masks, 0)]), True)

    def test_early_reset(self):
        for index, incorrect in [(0, 'stages 0 0 0 0'), (0, 'stages 1 0 0 1'),
                                 (1, 'status 0 0 0 0 1'), (2, 'words 0 1 0 0 0')]:
            lines = summary(False)
            lines[index] = incorrect
            with self.assertRaises(ValueError):
                watch.check(lines, False)
        for extra in [(watch.b.SLOT, 1, 0, 0), (watch.FRAME, 0, 1, 0), (watch.DISK, 1, 0, 0)]:
            with self.assertRaises(ValueError):
                watch.check(summary(False, [extra]), False)
        with self.assertRaises(ValueError):
            watch.check(summary(False), True)
        with self.assertRaises(ValueError):
            watch.check(summary(), False)

    @unittest.skipUnless(shutil.which('dtc'), 'dtc required for synthetic FDT')
    def test_offsets(self):
        with tempfile.TemporaryDirectory() as d:
            fdt = run.v.make_handoff(Path(d))
        observed = set()
        for name, (probe, variant) in watch.variants(fdt):
            self.assertEqual(fdt[:probe], variant[:probe])
            self.assertNotEqual(fdt[probe], variant[probe])
            if name not in ('ccci_fields', 'mode0'):
                self.assertEqual(fdt[probe+1:], variant[probe+1:])
            observed.add(run.v.digest(variant))
        self.assertEqual(len(observed), 128)
        path, key, _, length = watch.TAGS[-1]
        with patch.object(watch, 'TAGS', ((path, key, 0, length),)):
            with self.assertRaises(ValueError):
                next(watch.variants(fdt))

    def test_header_pin(self):
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaises(ValueError):
                run.plugin(Path(d), Path(__file__))

    def test_fault_locations(self):
        # Independent endpoints and expected verified prefix in 64-bit words.
        targets = [(0xc0000000, 0), (0xcffffff8, 33554431),
                   (0x1a0000000, 33554432), (0x1a5fffff8, 46137343),
                   (0xffff6000, 46137344), (0xfffffff8, 46142463),
                   (0x1bf044000, 46142464), (0x1bfffeff8, 48204287),
                   (0x40880000, 48204288), (0x42c7fff8, 52922879)]
        for case, (addr, count) in enumerate(targets, 1):
            with self.subTest(case=case):
                self.assertEqual(watch.fault_target(case)[:2], (addr, count))
                with self.assertRaises(ValueError):
                    watch.check_late(summary(), case)
        for bad in (0, 11):
            with self.assertRaises(ValueError):
                watch.fault_target(bad)

    def test_late_mismatch(self):
        # First and last words of the entire pin verification sequence.
        for case, span, words in [
                (1, '80000 80001 18 18 2048 16 0\n80001 90000 2 2 2048 0 0', 0),
                (10, '880 2c7f 18 2 2560 0 0\n2c7f 2c80 18 18 2559 16 2', 52922879)]:
            text = '\n'.join(summary()).replace('status 0', 'status 1').replace('52922880', str(words))
            if case == 1:
                text = text.replace('18 2 2560', '2 2 2048').replace('80000 90000 2 2 2048 0 0', span)
            else:
                text = text.replace('880 2c80 18 2 2560 0 0', span)
            self.assertEqual(watch.check_late(text.splitlines(), case)[1], words)
            with self.assertRaises(ValueError):
                watch.check(text.splitlines(), True)
            for old, new in [(' 16 0\n', ' 0 0\n') if case == 1 else ('2559 16 2', '2558 16 2'),
                             ('18 18', '18 2'), ('status 1', 'status 2'),
                             ('60600 61000 2 2', '60600 61000 2 18')]:
                with self.assertRaises(ValueError):
                    watch.check_late(text.replace(old, new).splitlines(), case)


if __name__ == '__main__':
    unittest.main()
