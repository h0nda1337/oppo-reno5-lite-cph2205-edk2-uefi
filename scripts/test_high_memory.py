# SPDX-License-Identifier: BSD-2-Clause
"""Geometry checks only. No access to the target physical range."""
import unittest

from check_arm64_page_layout import autoconf
from inspect_lk_memory import vmemmap_geometry

LAYOUT = dict(page_struct_bytes=64, page_align_bytes=16, page_bytes=4096, pmd_shift=21, section_shift=30)
CONFIG = """CONFIG_ARM64=y
CONFIG_64BIT=y
CONFIG_ARM64_4K_PAGES=y
CONFIG_PGTABLE_LEVELS=3
CONFIG_SPARSEMEM=y
CONFIG_SPARSEMEM_VMEMMAP=y
# CONFIG_NUMA is not set
"""
IOMEM = """40000000-41ffffff : System RAM
43000000-7fffffff : System RAM
80000000-bfffffff : System RAM
c0000000-1bfffefff : System RAM
  1a0000000-1beffffff : reserved
  1bf044000-1bfc44fff : reserved
"""
RANKS = [(0x40000000, 0xc0000000), (0xc0000000, 0x1c0000000)]
SSMR = (0x1a6000000, 0x1bf000000)


def model(**changes):
    options = dict(config=CONFIG, layout=LAYOUT, ranks=RANKS, available=RANKS,
                   iomem=IOMEM, ssmr=SSMR)
    return vmemmap_geometry(**(options | changes))


class HighMemoryTests(unittest.TestCase):
    def test_autoconf(self):
        macros, hz = autoconf('CONFIG_HZ=250\nCONFIG_M=m\nCONFIG_A=y\n# CONFIG_B is not set\n')
        self.assertEqual(hz, '250')
        self.assertEqual(macros, '#define CONFIG_HZ 250\n#define CONFIG_M_MODULE 1\n#define CONFIG_A 1\n')
        for text in ('CONFIG_HZ=m', 'CONFIG_A=x', 'CONFIG_HZ=250\nCONFIG_HZ=300', 'CONFIG_HZ=250\nCONFIG_A=-'):
            with self.assertRaises(ValueError):
                autoconf(text)

    def test_fragmented_sections_count_once(self):
        result = model(available=[(1 << 32, 0x1a3000000), (0x1a3000000, 0x1bffff000)])
        self.assertEqual(result['sections'], 6)
        self.assertEqual(result['section_map_bytes'], 16 << 20)
        self.assertEqual(result['predicted'], dict(base='0x1a0000000', end_exclusive='0x1a6000000'))
        self.assertEqual(result['predicted_kib'], 98304)
        self.assertEqual(result['adjacent_ssmr_kib'], 409600)
        self.assertEqual(result['admitted_kib'], 0)

    def test_reject_changed_linux_tree_or_owner(self):
        for text in (
            IOMEM.replace('80000000-bfffffff : System RAM\n', ''),
            IOMEM.replace('1a0000000', '1a0001000'),
            IOMEM.replace('1beffffff', '1beffefff'),
            IOMEM.replace('  1a0000000', '1a0000000'),
            IOMEM.replace('reserved', 'private'),
            IOMEM + '  1a0123000-1a0123fff : occupied\n',
            IOMEM + '1c0000000-1c0000fff : System RAM\n',
        ):
            with self.subTest(text=text), self.assertRaises(ValueError):
                model(iomem=text)

    def test_require_whole_free_range_and_reference_profile(self):
        for addr in (0x1a0000000, 0x1a5ffffff, 0x1a6000000, 0x1beffffff):
            with self.subTest(addr=addr), self.assertRaises(ValueError):
                model(available=[(1 << 32, addr), (addr+1, 0x1bffff000)])
        for changes in (
            dict(ssmr=None), dict(ssmr=(SSMR[0]+4096, SSMR[1])),
            dict(available=[]), dict(ranks=RANKS[:1]), dict(layout=None),
            *(dict(layout=LAYOUT | {key: value + 1}) for key, value in LAYOUT.items()),
            dict(config=CONFIG + 'CONFIG_NUMA=y\n'),
            dict(config=CONFIG.replace('VMEMMAP=y', 'VMEMMAP=n')),
            dict(config=CONFIG.replace('4K_PAGES', '16K_PAGES')),
        ):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                model(**changes)


if __name__ == '__main__':
    unittest.main()
