# SPDX-License-Identifier: BSD-2-Clause
"""Packing/transport tests with small sparse synthetic inputs, no phone or OS media."""
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch as mock_patch

import pack_windows_sd as disk
import pack_windows_update as patch
from run_windows_lab import synthetic_table
import run_windows_client as client
from prepare_native_lab import require_lab_manifest


class DesktopTests(unittest.TestCase):
    # These counts describe a synthetic model report, without any Windows files.
    LOG = """RX-BLEND 0 8 1 1
RX-MMIO 100 90 1 1 31 3
RX-RAILS 29 5 1 1 1 192 170 192 64 42
RX-MSDC 50000 4 49000 49004 0 13967616 4 395 17 0
RX-STREAM 362 362 362 1024 0
RX-RATE 1 1 4 4 360
RX-PACE 1 1 102 1
RX-BURST 74 73984 0
RX-DMA 1 89 89 89 75780 0 0
RX-CARD 60456960 75740
"""

    def test_repeated_touch_pixels_preserve_return_but_suppress_idle_and_boot_loops(self):
        keys = ['boot', 'wait', 'boot', 'country', 'country', 'scroll', 'scroll', 'country', 'country']
        armed = [0, 0, 0, 0, 1, 1, 2, 2, 2]
        seen = set()
        saved = [key for i, key in enumerate(keys)
                 if client.save_transition(seen, keys[i - 1] if i else None, key, armed[i])]
        self.assertEqual(saved, ['boot', 'wait', 'country', 'scroll', 'country'])
        self.assertFalse(client.save_transition(seen, 'scroll', 'country', 0))
        self.assertTrue(client.save_transition(seen, 'country', 'scroll', 2))

    def test_touch_report_distinguishes_requests_and_delivery(self):
        prefix = 'RX-FT3518 '
        for motion, strokes, armed in ((0, 0, 0), (0, 0, 1), (24, 0, 1), (25, 1, 1), (50, 2, 2)):
            record = f'{prefix}222 4 80 {motion} {strokes} 0\n'
            result = client.card_status(record + self.LOG, True, armed)
            self.assertEqual(result['FT3518']['strokes'], strokes)
        for stats in ('3 2 2 0 0 0', '2 1 0 0 0 0', '2 2 0 0 0 2048',
                      '60 2 49 50 2 0', '60 2 50 24 1 0', '60 2 50 25 0 0', '60 2 50 27 1 0'):
            with self.subTest(stats=stats), self.assertRaises(ValueError):
                client.card_status(prefix + stats + '\n' + self.LOG, True, 1)
        with self.assertRaises(ValueError):
            client.card_status(self.LOG, True)
        with self.assertRaises(ValueError):
            client.card_status(prefix + '80 4 30 1 0 0\n' + self.LOG, True)

    def test_strokes_are_observer_initiated_and_sequential(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            observer, work = root / 'out', root / 'emulator'
            observer.mkdir()
            work.mkdir()
            first, second = observer / 'touch-scroll', observer / 'touch-return'
            self.assertEqual(client.arm_stroke(observer, work, 0), 0)
            first.write_text('not an empty request')
            with self.assertRaises(ValueError):
                client.arm_stroke(observer, work, 0)
            first.write_bytes(b'')
            second.touch()
            with self.assertRaises(ValueError):
                client.arm_stroke(observer, work, 0)
            second.unlink()
            self.assertEqual(list(work.iterdir()), [])
            self.assertEqual(client.arm_stroke(observer, work, 0), 1)
            self.assertTrue((work / first.name).is_file())
            self.assertFalse((work / second.name).exists())
            self.assertEqual(client.arm_stroke(observer, work, 1), 1)
            if os.name == 'posix':
                second.symlink_to(first)
                with self.assertRaises(ValueError):
                    client.arm_stroke(observer, work, 1)
                second.unlink()
            second.touch()
            self.assertEqual(client.arm_stroke(observer, work, 1), 2)
            self.assertTrue((work / second.name).is_file())
            self.assertEqual(client.arm_stroke(observer, work, 2), 2)
            with self.assertRaises(ValueError):
                client.arm_stroke(observer, work, 3)

    def test_whole_delay_cycles_and_partial_tail(self):
        self.assertNotIn('DELAY', client.card_status(self.LOG))
        for count in (0, 1, 7, 8, 9, 4095, 4096, 4097, 8195):
            total = sum(180 + 40 * (i % 8) + 6000 * ((i + 1) % 4096 == 0) for i in range(count))
            record = f'SD-DELAY {89 if count else 0} {count} {count // 4096} {total} {count * 38}\n'
            result = client.card_status(self.LOG + record)
            self.assertEqual(result['DELAY']['delay_us'], total)
            self.assertEqual(result['DELAY']['reads'], count)
        with self.assertRaises(ValueError):
            client.card_status(self.LOG + record * 2)

    def test_reject_unconfirmed_delay_and_bus_activity(self):
        for row in ('0 0 0 0 1', '1 0 0 0 0', '32 1 0 180 0', '88 1 0 180 3', '90 1 0 180 3',
                    '89 4096 0 1310720 0', '89 3 0 661 1', '89 01 0 180 2',
                    '89 1 0 180 -1', '89 1 0 180 18446744073709551616',
                    '89 1 0 180 1 2', '89 1 0 180', '89 49001 11 0 5'):
            with self.subTest(row=row), self.assertRaises(ValueError):
                client.card_status(self.LOG + 'SD-DELAY ' + row)
        for bad in ('1 89 88 88 75780 0 0', '1 89 89 89 75780 1 0', '0 89 89 89 75780 0 0'):
            with self.assertRaises(ValueError):
                client.card_status(self.LOG.replace('1 89 89 89 75780 0 0', bad))
        for old, damaged in (('60456960', '60456959'), ('362 362 362', '362 361 361'),
                             ('4 395 17 0', '4 395 17 1'), ('0 8 1 1', '0 8 1 0')):
            with self.assertRaises(ValueError):
                client.card_status(self.LOG.replace(old, damaged))

    @mock_patch.object(client.board, 'SECTORS', 16384)
    def test_card_layout_validation(self):
        for alt, start, spc, kind in ((False, 2048, 64, 12), (True, 8192, 32, 11)):
            geom = client.layout(alt)
            self.assertEqual(geom, dict(first_lba=start, cluster_sectors=spc, part_type=kind))
            with tempfile.TemporaryDirectory() as d:
                card = Path(d) / 'card'
                mbr, boot = bytearray(512), bytearray(512)
                mbr[510:] = boot[510:] = b'\x55\xaa'
                mbr[450] = kind
                struct.pack_into('<II', mbr, 454, start, client.board.SECTORS - start)
                struct.pack_into('<HB', boot, 11, 512, spc)
                struct.pack_into('<I', boot, 28, start)
                empty = {'files': {}}
                with card.open('xb') as f:
                    f.truncate(512 * client.board.SECTORS)
                    f.write(mbr)
                    f.seek(start * 512)
                    f.write(boot)
                client.verify_card(card, empty, empty, geom)
                with self.assertRaises(ValueError):
                    client.verify_card(card, empty, empty, client.layout(not alt))
                for base, buf, offs in ((0, mbr, (450, 454, 458, 510)),
                                        (start * 512, boot, (11, 13, 28, 510))):
                    for i in offs:
                        with card.open('r+b') as f:
                            f.seek(base + i)
                            f.write(bytes([buf[i] ^ 1]))
                        with self.assertRaises(ValueError):
                            client.verify_card(card, empty, empty, geom)
                        with card.open('r+b') as f:
                            f.seek(base + i)
                            f.write(buf[i:i + 1])

    def test_client_uses_only_the_platform_card(self):
        for cpu in ('a55', 'a76'):
            args = client.arguments(cpu)
            self.assertEqual(args[args.index('-cpu') + 1], 'cortex-' + cpu + ',cntfrq=13000000')
            self.assertEqual(args[args.index('-nic') + 1], 'none')
            self.assertEqual(args[args.index('-m') + 1], '6144')
            self.assertIn('-nodefaults', args)
            self.assertFalse({'-drive', '-blockdev', '-cdrom', '-bios', '-initrd'} & set(args))
            self.assertTrue(all(args[i + 1].startswith('loader,') for i, arg in enumerate(args) if arg == '-device'))
        with self.assertRaises(ValueError):
            client.arguments('max')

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
        require_lab_manifest(profile | dict(sd_windows_port_lab=True), True, True)
        for extra in (dict(sd_windows_lab=False, sd_windows_port_lab=True), dict(sd_windows_port_lab=1)):
            with self.assertRaises(ValueError):
                require_lab_manifest(profile | extra, True, True)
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

    def test_block_checks_bind_both_receipts(self):
        target = self.parts.parent / 'blocks'
        old, new = (self.parts.parent / x for x in ('parent.json', 'blocks.json'))
        original = disk.pack(self.raw, self.parts)
        previous = patch.pack(self.raw, self.parts, target, disk.budget_pages(64))
        old.write_text(json.dumps(original))
        new.write_text(json.dumps(previous))
        with self.assertRaises(ValueError):
            client.verified_sources(self.parts, old, target, new, True)
        report = client.blocks.build(self.parts, target, False)
        with self.assertRaises(ValueError):
            client.verified_sources(self.parts, old, target, new, True)
        new.write_text(json.dumps(report))
        self.assertEqual(client.verified_sources(self.parts, old, target, new, True),
                         (original, report))
        with self.assertRaises(ValueError):
            client.verified_sources(self.parts, old, target, new)
        data = target / client.blocks.NAME
        data.write_bytes(data.read_bytes()[::-1])
        with self.assertRaises(ValueError):
            client.verified_sources(self.parts, old, target, new, True)

    def test_client_checks_both_receipts_before_start(self):
        target = self.parts.parent / 'update'
        old = self.parts.parent / 'base.json'
        new = self.parts.parent / 'incremental.json'
        original = disk.pack(self.raw, self.parts)
        report = patch.pack(self.raw, self.parts, target, disk.budget_pages(64))
        old.write_text(json.dumps(original))
        new.write_text(json.dumps(report))
        self.assertEqual(client.verified_sources(self.parts, old, target, new), (original, report))
        new.write_text(json.dumps(dict(report, update_pages=1)))
        with self.assertRaises(ValueError):
            client.verified_sources(self.parts, old, target, new)
        new.write_text(json.dumps(report))
        old.write_text(json.dumps(dict(original, packed_bytes=1)))
        with self.assertRaises(ValueError):
            client.verified_sources(self.parts, old, target, new)

    def test_paired_image_inheritance_zero_overrides_and_receipt(self):
        target = self.parts.parent / 'update'
        original = disk.pack(self.raw, self.parts)
        with self.raw.open('r+b') as f:
            f.seek((64 << 30) - 4)
            f.write(bytes(8))
            f.seek((4 << 30) + 30)
            f.write(b'new data')
        report = patch.pack(self.raw, self.parts, target, disk.budget_pages(64))
        self.assertEqual(report, patch.receipt(self.parts, target))
        self.assertEqual(report['update_pages'], disk.PILOT + 3)
        base = patch.read_index(self.parts)
        change = patch.read_index(target)
        count, rows = patch.decode(base, change)
        self.assertEqual(report['base_index_sha256'], original['files']['INDEX.BIN']['sha256'])
        with patch.reader(target, count) as page:
            for i in ((64 << 30) // disk.PAGE - 1, (64 << 30) // disk.PAGE):
                row = disk.ENTRY.unpack_from(rows, i * 8)
                self.assertNotEqual(row[0], 0)
                self.assertEqual(page(row), disk.ZERO)
            self.assertEqual(disk.ENTRY.unpack_from(rows, (559104 // 128) * 8), (0, 0))
        with (target / 'PART00.BIN').open('r+b') as f:
            f.seek(-1, 2)
            f.write(b'X')
        with self.assertRaises(ValueError):
            patch.receipt(self.parts, target)

    def test_update_binding_and_index(self):
        disk.pack(self.raw, self.parts)
        base = patch.read_index(self.parts)
        target = self.parts.parent / 'patch'
        patch.pack(self.raw, self.parts, target, disk.PILOT)
        change = bytearray(patch.read_index(target))
        for offset in (0, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48, 63, 64, len(change)-1):
            change[offset] ^= 1
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                patch.decode(base, change)
            change[offset] ^= 1
        wrong = bytearray(base)
        wrong[68] ^= 1
        struct.pack_into('<I', wrong, 32, disk.checksum(wrong[64:]))
        disk.load_index(wrong)
        with self.assertRaises(ValueError):
            patch.decode(wrong, change)
        with self.assertRaises(ValueError):
            patch.pack(self.raw, self.parts, self.parts / 'inside', disk.PILOT)
        self.assertFalse((self.parts / 'inside').exists())
        for j, pages in enumerate(([(1, disk.ZERO)], [(0, disk.ZERO)] * 2, [(0, bytes(512))])):
            with self.assertRaises(ValueError):
                patch.write_pages(base, self.parts.parent / f'invalid{j}', pages, disk.PILOT)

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
