# SPDX-License-Identifier: BSD-2-Clause
"""Synthetic modem records. No private strings are needed for these tests."""
import json
from pathlib import Path
import unittest
from unittest.mock import patch

import inspect_modem_memory as md
from test_sspm_service import sample


def events(recovery=False):
    rows = ['ccci_util_fo_init 0.', 'start', 'FO:opt_md1_support -> 00000001',
            'lk info.lk_info_base_addr: 0x0', 'lk info.lk_info_size:      0x0',
            'lk info.lk_info_tag_num:   0x0']
    task = '(1)[1:swapper/0]'
    if recovery:
        rows += ['no image enabled', 'using v3.', 'ccci attr cnt 11',
                 'ioremap_wc: (0 0000000000000000 0)', 'md sib mem info: (0x0 0x0           (null) 0)']
        return sample(True) + [task + md.UTIL + s for s in rows]
    rows[3:6] = ['lk info.lk_info_base_addr: 0xBFF60000', 'lk info.lk_info_size:      0xb38',
                 'lk info.lk_info_tag_num:   0x16']
    rows.extend(['other'] * (85 - len(rows)))
    rows[6] = 'ioremap_wc: (bff60000 0000000000001000 65536)'
    rows[14:19] = ['md_num:1', 'md1 lk_load_img_err_no: 0',
                   'md1 MemStart: 0x00000000ac000000, MemSize:0x0F800000',
                   '------curr tags:retrieve_num----------', 'retrieve number is 5.']
    for i, (base, kib) in enumerate(zip((0xb2e80000, 0xae020000, 0xaf430000, 0xb2d10000, 0xbb800000),
                                         (108032, 16256, 3904, 960, 8192), strict=True)):
        end = base + kib * 1024
        low = base - 0xac000000
        rows[19+i*5:24+i*5] = [
            f'------curr tags:retrieve{i}----------',
            f'AP view(0x{base:x} ~ 0x{end:x}), MD view(0x{low:x} ~ 0x{low+kib*1024:x})',
            '------curr tags:free_in_kernel----------',
            f'Freeing modem memory: {kib}K from phys {base:x}', 'free_reserved_memory result=0']
    rows[48] = 'ccci_util get ccb: data:8c500000 data_size:23068672'
    rows[65:69] = ['smem cachable offset 0xC000000',
                   'AP  <--> MD1 SMEM(0x00900000):000000008e000000~000000008e8fffff',
                   'MD1 <--> MD3 SMEM(0x00000000):000000008e000000~000000008dffffff',
                   'AP  <--> MD3 SMEM(0x00000000):000000008e000000~000000008dffffff']
    sizes = [4194304, 393216, 655360, 23068672, 0]
    for index, item in enumerate((22, 24, 26, 1, 28)):
        rows[75+index] = f'csmem_region[{index}][{item}]: data_offset:{sum(sizes[:index]):x} data_size:{sizes[index]}'
    rows[80:82] = ['md3: both lk and kernel dis', 'using v3.']
    trace = [f'[    0.{210000+i:06d}] ' + task + ('' if row.startswith(md.FREE) else md.UTIL) + row
             for i, row in enumerate(rows)]
    worker = '(5)[40:kworker/5:0]'
    shared = [md.UTIL + 'ioremap_wc: (8e000000 0000000000002000 9437184)',
              md.UTIL + 'ioremap_wc: (8c000000 0000000000003000 28311552)',
              md.DRIVER + 'ccb totoal :offset = 0x500000, size = 0x1600000',
              md.DRIVER + 'smem info: (8e000000 40000000 0000000000002000 9437184) '
                          '(8c000000 4c000000 0000000000003000 28311552)']
    return trace + sample() + [f'[    0.{700000+i:06d}] ' + worker + row for i, row in enumerate(shared)]


class ModemTests(unittest.TestCase):
    def test_reference(self):
        self.assertEqual(md.android(events()), (210000, 700003))
        self.assertIsNone(md.empty_recovery(events(True)))
        report = md.reconcile()
        self.assertEqual(report['declared_md1_kib'], 248 * 1024)
        self.assertEqual(report['in_md1_kib'], 129152)
        self.assertEqual(report['outside_md1_kib'], 8192)
        self.assertEqual(report['all_returns_kib'], 137344)
        self.assertEqual(report['slot_kib_under_md1_or_tag_before_returns'], 155712)
        self.assertEqual(report['slot_kib_under_md1_without_logged_return'], 77376)
        self.assertEqual(report['projection_kib']['md1_without_logged_return']['total'], 124800)
        self.assertEqual(report['projection_kib']['shared']['total'], 36 * 1024)
        self.assertEqual(sum(report['cached_partitions_kib']), 27 * 1024)

    def test_missing_or_inconsistent_releases(self):
        for i in range(5):
            for part in range(5):
                trace = events()
                trace[19+5*i+part] += 'x'
                with self.subTest(i=i, part=part), self.assertRaises(ValueError):
                    md.android(trace)
        trace = events()
        for bad in (trace[1:], trace + trace, trace + [trace[22]], trace[0:22] + trace[23:],
                    trace[0:19] + trace[24:29] + trace[19:24] + trace[29:]):
            with self.assertRaises(ValueError):
                md.android(bad)

    def test_mode_worker_cache_and_pointer_consistency(self):
        for i, old, new in ((3, 'BFF60000', 'BFF50000'), (6, '65536', '61440'),
                            (15, 'no: 0', 'no: 1'), (20, '0x6e8', '0x6e7'),
                            (26, '0.210026', '0.210025'), (40, '0xf800000', '0xf800010'),
                            (48, '23068672', '23068671'), (66, '8e8fffff', '8e900000'),
                            (76, '400000', '3ff000'), (79, 'size:0', 'size:1'),
                            (-5, 'mode = 0', 'mode = 2'), (-4, '9437184', '9437185'),
                            (-3, 'kworker/5', 'kworker/4'), (-2, '0x500000', '0x600000'),
                            (-1, '0000000000002000', '0000000000004000'), (-1, '4c000000', '4d000000')):
            bad = events()
            self.assertIn(old, bad[i])
            bad[i] = bad[i].replace(old, new)
            with self.subTest(i=i, old=old), self.assertRaises(ValueError):
                md.android(bad)

    def test_mixed_or_ambiguous_mode(self):
        good = events(True)
        for bad in (events(), good[:-1], good + [events()[22]], good + [events()[-1]],
                    [s.replace('no image enabled', 'other') for s in good],
                    [s.replace('lk_info_base_addr: 0x0', 'lk_info_base_addr: 0xBFF60000') for s in good]):
            with self.assertRaises(ValueError):
                md.empty_recovery(bad)

    def test_range_and_double_count(self):
        for value in (md.RETURNED[:-1], md.RETURNED + [md.RETURNED[0]],
                      md.RETURNED[:-1] + [(0xbb800000, 0xbbc00000)]):
            with patch.object(md, 'RETURNED', value), self.assertRaises(ValueError):
                md.reconcile()
        with patch.object(md, 'CACHE', md.CACHE[1:]), self.assertRaises(ValueError):
            md.reconcile()
        with patch.object(md, 'TAGS', (0xac000000, 0xac010000)), self.assertRaises(ValueError):
            md.reconcile()

    def test_public_projection(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/modem-memory-2026-12-24.json'
        record = json.loads(path.read_text())
        self.assertEqual(record['added_kib'], 0)
        self.assertEqual(record['android']['matching_sequences'], 2)
        self.assertTrue(record['recovery']['no_image_enabled'])
        for key, value in md.reconcile().items():
            self.assertEqual(record['android'][key], value)


if __name__ == '__main__':
    unittest.main()
