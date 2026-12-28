# SPDX-License-Identifier: BSD-2-Clause
"""Visibility checks use row masks only. No screenshot or Windows image needed."""
import random
import unittest

import check_windows_touch as motion


def viewport(first, selected=False):
    # A deterministic field of unequal short marks with space between lines.
    def row(y):
        if y % 62 > 11:
            return 0
        return random.Random(y).getrandbits(79)

    return dict(title='title', confirm='button', has_button=True,
                selected=[1144, 1202] if selected else [], body=str(first),
                ink=[row(y) for y in range(first, first + 622)])


class VisibleMotion(unittest.TestCase):
    def setUp(self):
        self.start = viewport(0, True)
        self.mid = viewport(432)
        self.end = viewport(106)

    def test_text_moved_in_both_directions(self):
        result = motion.verify(self.start, self.mid, self.end)
        self.assertEqual(result['up']['dy'], -432)
        self.assertEqual(result['down']['dy'], 326)
        self.assertTrue(result['matched_offsets'])
        self.assertFalse(result['exact_return'])

    def test_full_page_fling_needs_exact_return(self):
        far = viewport(800)
        verdict = motion.verify(self.start, far, self.start)
        self.assertTrue(verdict['exact_return'])
        self.assertFalse(verdict['matched_offsets'])
        with self.assertRaises(ValueError):
            motion.verify(self.start, far, self.end)

    def test_static_and_one_way(self):
        for middle, last in [(self.start, self.start), (self.mid, self.mid),
                             (self.mid, viewport(603)), (viewport(-260), self.start),
                             (viewport(9), self.start), (viewport(0), self.start)]:
            with self.subTest(m=middle['body'], t=last['body']), self.assertRaises(ValueError):
                motion.verify(self.start, middle, last)

    def test_wrong_area_or_missing_letters(self):
        for patch in [dict(confirm='new'), dict(has_button=False), dict(title='other'),
                      dict(ink=[0] * 622), dict(ink=[0xffffffff] * 7), dict(selected=[1210, 1245])]:
            with self.assertRaises(ValueError):
                motion.verify(self.start, self.mid | patch, self.end)

    def test_cursor_only(self):
        rows = self.start['ink'].copy()
        rows[112:124] = [0] * 12
        with self.assertRaises(ValueError):
            motion.verify(self.start, self.mid | dict(ink=rows), self.start)
