# SPDX-License-Identifier: BSD-2-Clause
from copy import deepcopy
from pathlib import Path
import tempfile
import unittest

import verify_ram_replays as replay


class ReplayTest(unittest.TestCase):
    def setUp(self):
        self.public = replay.load(replay.PUBLIC)
        self.pairs = self.public['old_to_new_fd_sha256']
        self.baselines = [replay.load(replay.DIR / (name + replay.DATE)) for name in replay.REPORTS[:2]]
        self.runs = replay.replace(self.baselines, self.pairs)

    def test_both_directions(self):
        self.assertEqual(replay.summarize(pairs=self.pairs), self.public)
        self.assertEqual(replay.summarize(self.runs), self.public)
        self.assertEqual(self.public['boots'], 149)
        self.assertEqual(self.public['other_field_changes'], 0)
        self.assertEqual(replay.replace(self.runs, {v: k for k, v in self.pairs.items()}), self.baselines)

    def test_all_digests_and_reports_must_agree(self):
        for name, value in (('qemu_only_fd', '0' * 64), ('LINUX.EFI', '0' * 64),
                            ('INITRD.GZ', '1' * 64), ('synthetic_fdt', None)):
            changed = deepcopy(self.runs)
            changed[1]['runs'][1]['sha256'][name] = value
            with self.subTest(field=name), self.assertRaises(ValueError):
                replay.summarize(changed)
        for case in ('bool', 'missing', 'swap', 'empty', 'unreported'):
            changed = deepcopy(self.runs)
            if case == 'bool':
                changed[0]['slot_minus_edge_kib']['residual'] = False
            elif case == 'missing':
                del changed[0]['runs'][0]
            elif case == 'swap':
                changed[1]['runs'].reverse()
            elif case == 'empty':
                changed[1]['trace']['slot']['sha256'][replay.KEY] = ''
            else:
                changed[0]['extra'] = 1
            with self.subTest(case=case), self.assertRaises(ValueError):
                replay.summarize(changed)
        with self.assertRaises(ValueError):
            replay.summarize(self.baselines)

    def test_duplicate_key(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / 'a.json'
            path.write_text('{"field":1, "field":1}')
            with self.assertRaises(ValueError):
                replay.load(path)
