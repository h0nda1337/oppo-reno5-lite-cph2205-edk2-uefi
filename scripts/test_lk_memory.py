# SPDX-License-Identifier: BSD-2-Clause
import struct
import unittest

from inspect_lk_memory import intersect, linux_ram, lk_layout, subtract


def fixture():
    ranks = bytearray(72)
    blocks = bytearray(22552)
    struct.pack_into("<I", ranks, 0, 2)
    struct.pack_into("<QQQQ", ranks, 8, 0x40000000, 0x80000000, 0xc0000000, 0x100000000)
    struct.pack_into("<I", blocks, 0, 2)
    struct.pack_into("<QQI", blocks, 8, 0x50000000, 0x2000, 0)
    struct.pack_into("<QQI", blocks, 32, 0x120000000, 0x8000, 1)
    struct.pack_into("<III", blocks, 3080, 0x99999999, 2, 1)
    struct.pack_into("<QQ", blocks, 3096, 0x120008000, 0x1000)
    return {"orig_dram_info": ranks, "mblock_info": blocks}


class LkMemoryTests(unittest.TestCase):
    def test_above_four_gib_and_kernel_children(self):
        ranks, free, owners = lk_layout(fixture())
        self.assertEqual(sum(b-a for a, b in ranks), 6 << 30)
        ram = linux_ram("120000000-12000ffff : System RAM\n  120002000-120002fff : Kernel code")
        self.assertEqual(subtract(intersect(free, ram), owners),
                         [(0x120000000, 0x120002000), (0x120003000, 0x120008000)])

    def test_rejects_unknown_versions_counts_and_conflicts(self):
        cases = ((3084, "<I", 3), (0, "<I", 129), (3088, "<I", 129),
                 (48, "<I", 0), (3096, "<Q", 0x120000000), (32, "<Q", (1 << 64)-4096))
        for off, fmt, value in cases:
            with self.subTest(offset=off, value=value):
                props = fixture()
                struct.pack_into(fmt, props["mblock_info"], off, value)
                with self.assertRaises(ValueError):
                    lk_layout(props)

    def test_rejects_inaccessible_or_damaged_map(self):
        for text in ("", "bad line", "00000000-00000000 : reserved",
                     "10-1f : System RAM\n18-20 : System RAM"):
            with self.subTest(text=text), self.assertRaises(ValueError):
                linux_ram(text)
