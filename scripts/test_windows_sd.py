# SPDX-License-Identifier: BSD-2-Clause
"""Packing/transport tests with small sparse synthetic inputs, no phone or OS media."""
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest

import pack_windows_sd as disk
from run_windows_lab import synthetic_table
from prepare_native_lab import require_lab_manifest


class DesktopTests(unittest.TestCase):
    def test_disk_budget_counts_the_index(self):
        with self.assertRaises(ValueError):
            disk.budget_pages(24)
        for mib in (25, 1024, 24320, 28672):
            pages = disk.budget_pages(mib)
            used = pages * disk.PAGE + disk.HEADER.size + disk.PAGES * disk.ENTRY.size
            self.assertLessEqual(used, mib << 20)
            self.assertGreater(used + disk.PAGE, mib << 20)
        self.assertEqual(disk.budget_pages(65536), disk.MAX_PARTS * disk.PER_PART)

    def test_require_opaque_boot_profile_and_explicit_entry(self):
        profile = dict(purpose='native-dxe-shell-lab', probe_only=False, kernel_transport='gzip',
                       bootshim_used=False, reset_request_after_seconds=1800, sd_windows_lab=True,
                       sd_winpe_lab=True, sd_winpe_opaque_lab=True, display_handoff=True,
                       sd_acpi_boot_lab=True, os_lk_ram_lab=True)
        require_lab_manifest(profile, True, True)
        for key, val in (('sd_windows_lab', 1), ('sd_acpi_boot_lab', False), ('os_lk_ram_lab', False),
                         ('sd_winpe_lab', False), ('sd_winpe_opaque_lab', False), ('display_handoff', False),
                         ('sd_linux_ram_lab', True), ('sd_burst_lab', True), ('reset_request_after_seconds', 90)):
            with self.subTest(field=key), self.assertRaises(ValueError):
                require_lab_manifest(profile | {key: val}, True, True)
        for flags in ((True, False), (False, True)):
            with self.assertRaises(ValueError):
                require_lab_manifest(profile, *flags)


class IndexTests(unittest.TestCase):
    @staticmethod
    def index(count=disk.PILOT):
        return bytearray(disk.HEADER.pack(disk.MAGIC, 1, 512, disk.PAGE, disk.PAGES, disk.PER_PART,
                                          count, 0)) + bytearray(disk.PAGES * disk.ENTRY.size)

    def test_sparse_and_cross_part_ordinals(self):
        count = disk.PER_PART + 1
        data = self.index(count)
        for i in range(count):
            disk.ENTRY.pack_into(data, 64 + i * 8, i + 1, i)
        struct.pack_into('<I', data, 32, disk.checksum(memoryview(data)[64:]))
        self.assertEqual(disk.load_index(data)[0], count)
        for offset in (0, 8, 12, 16, 20, 24, 28, 32, 36, 63, 64, len(data) - 1):
            data[offset] ^= 1
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                disk.load_index(data)
            data[offset] ^= 1

    def test_corrupt_positions_even_with_matching_table_crc(self):
        data = self.index()
        for i in range(disk.PILOT):
            disk.ENTRY.pack_into(data, 64 + i * 8, i + 1, 0)
        for index, ordinal, crc in ((0, 0, 0), (5, 1, 1), (128, 130, 0),
                                    (disk.PILOT, disk.PILOT + 1, 0), (disk.PILOT, 0, 9)):
            pos = 64 + index * 8
            before = data[pos:pos+8]
            disk.ENTRY.pack_into(data, pos, ordinal, crc)
            struct.pack_into('<I', data, 32, disk.checksum(memoryview(data)[64:]))
            with self.subTest(index=index), self.assertRaises(ValueError):
                disk.load_index(data)
            data[pos:pos+8] = before

    def test_reject_directory_link_and_existing_destination(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root)
            with self.assertRaises(ValueError):
                disk.pack(path, path / 'out')
            with self.assertRaises(ValueError):
                disk.pack(path / 'missing', path)
            if os.name == 'posix':
                (path / 'real').touch()
                (path / 'link').symlink_to(path / 'real')
                with self.assertRaises(ValueError):
                    disk.regular(path / 'link')


@unittest.skipUnless(os.name == 'posix' and hasattr(os, 'SEEK_HOLE'), 'Requires sparse files')
class ImageTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.raw = Path(temp.name) / 'fixture.raw'
        self.parts = Path(temp.name) / 'parts'
        synthetic_table(self.raw)
        with self.raw.open('r+b') as f:
            for sector, off, signature in ((2048, 82, b'FAT32   '), (559104, 3, b'NTFS    ')):
                data = bytearray(512)
                data[off:off+8] = signature
                data[11:13] = b'\x00\x02'
                data[510:512] = b'\x55\xaa'
                f.seek(512 * sector)
                f.write(data)
            f.seek((64 << 30) - 4)
            f.write(b'boundary')
            f.flush()
            try:
                extent = os.lseek(f.fileno(), 0, os.SEEK_HOLE)
            except OSError:
                self.skipTest('No hole detection on the host filesystem')
            if extent == disk.SIZE:
                self.skipTest('Host reports a dense file')

    def test_gpt_and_boot_sector_damage(self):
        with self.raw.open('r+b') as f:
            for off in (450, 526, 1026, 1048576+82, (273 << 20)+3, disk.SIZE-513, disk.SIZE-512):
                original = disk.read_at(f, off, 1)
                f.seek(off)
                f.write(bytes([original[0] ^ 1]))
                with self.subTest(offset=off), self.assertRaises(ValueError):
                    disk.layout(f)
                f.seek(off)
                f.write(original)
            self.assertTrue(disk.layout(f))

    def test_round_trip_and_corruption(self):
        info = disk.pack(self.raw, self.parts)
        self.assertEqual(info['packed_pages'], disk.PILOT + 4)
        self.assertEqual(set(info['files']), {'INDEX.BIN', 'PART00.BIN'})
        with self.raw.open('rb') as f, (self.parts / 'PART00.BIN').open('r+b') as part:
            self.assertEqual(disk.read_at(part, (disk.PILOT + 2) * disk.PAGE - 4, 8), b'boundary')
            part.seek(0, 2)
            part.write(b'x')
            part.flush()
            with self.assertRaisesRegex(ValueError, 'Trailing'):
                disk.verify(f, self.parts)
            part.truncate(part.tell() - 1)
            part.seek(0)
            part.write(b'x')
            part.flush()
            with self.assertRaisesRegex(ValueError, 'Page mismatch'):
                disk.verify(f, self.parts)

    def test_recheck_with_only_the_receipt_and_copy(self):
        info = disk.pack(self.raw, self.parts)
        receipt = self.raw.parent / 'reference.json'
        receipt.write_text(json.dumps(info))
        self.raw.unlink()
        self.assertEqual(disk.check_copy(receipt, self.parts), info)
        receipt.write_text(json.dumps(info | {'disk': 'another disk'}))
        with self.assertRaisesRegex(ValueError, 'disk receipt'):
            disk.check_copy(receipt, self.parts)
        receipt.write_text(json.dumps(info))
        part = self.parts / 'PART00.BIN'
        with part.open('r+b') as f:
            f.seek(-1, 2)
            old = f.read(1)
            f.seek(-1, 2)
            f.write(bytes([old[0] ^ 1]))
        with self.assertRaisesRegex(ValueError, 'PART00'):
            disk.check_copy(receipt, self.parts)
        with part.open('ab') as f:
            f.write(b'x')
        with self.assertRaisesRegex(ValueError, 'Unexpected size'):
            disk.check_copy(receipt, self.parts)

    def test_reject_extra_and_incomplete_copy(self):
        info = disk.pack(self.raw, self.parts)
        receipt = self.raw.parent / 'reference.json'
        receipt.write_text(json.dumps(info))
        temp = self.parts / 'PART01.TMP'
        temp.touch()
        with self.assertRaisesRegex(ValueError, 'file set'):
            disk.check_copy(receipt, self.parts)
        temp.unlink()
        part = self.parts / 'PART00.BIN'
        part.rename(self.raw.parent / 'held')
        with self.assertRaisesRegex(ValueError, 'file set'):
            disk.check_copy(receipt, self.parts)
        part.symlink_to(self.raw.parent / 'held')
        with self.assertRaisesRegex(ValueError, 'regular file'):
            disk.check_copy(receipt, self.parts)

    def test_budget_exhaustion_never_writes_an_index(self):
        with self.assertRaisesRegex(ValueError, 'budget'):
            disk.pack(self.raw, self.parts, limit=disk.PILOT)
        self.assertFalse((self.parts / 'INDEX.BIN').exists())


if __name__ == '__main__':
    unittest.main()
