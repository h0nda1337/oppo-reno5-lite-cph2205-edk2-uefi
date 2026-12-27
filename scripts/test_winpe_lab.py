# SPDX-License-Identifier: BSD-2-Clause
"""Host-only checks for the PE43/44 media audit and shared firmware transcript."""
import copy
from pathlib import Path
import struct
import tempfile
import unittest
from unittest import mock

import run_winpe_lab as lab
from winpe import check_pixels, inventory, prepare as media


class MediaTests(unittest.TestCase):
    def test_probe_machine_and_subsystem(self):
        data = bytearray(256)
        data[:2] = b'MZ'
        struct.pack_into('<I', data, 60, 100)
        data[100:106] = b'PE\0\0\x64\xaa'
        struct.pack_into('<H', data, 124, 0x20b)
        struct.pack_into('<H', data, 192, 3)
        media.console_image(data)
        for i in (0, 61, 100, 104, 125, 192):
            with self.subTest(i=i), self.assertRaises(ValueError):
                changed = data.copy()
                changed[i] ^= 7
                media.console_image(changed)

    def test_rectangle_panel_and_startnet_are_paired(self):
        with mock.patch.object(media, 'console_image'):
            for pixels, path in ((False, media.PROBE), (True, media.PIXELS)):
                marker = (Path(path).stem + '\0').encode('utf-16le')
                probe, batch = media.panel(marker, pixels)
                self.assertEqual(probe, path)
                self.assertEqual(batch.count(Path(path).name), 1)
                self.assertIn('OPPO PE44' if pixels else 'OPPO PE43', batch)
                other = media.PROBE if pixels else media.PIXELS
                for wrong in (b'', marker + (Path(other).stem + '\0').encode('utf-16le')):
                    with self.assertRaises(ValueError):
                        media.panel(wrong, pixels)
                with self.assertRaises(ValueError):
                    media.panel(marker, not pixels)

    def test_medium_identity(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'sources').mkdir()
            (root / media.WIM).write_bytes(b'x')
            bcd = root / 'BCD'
            bcd.write_bytes(b'ab')
            files = media.manifest(root)
            expected = media.media_digest(files)
            self.assertEqual(media.media_digest(reversed(files)), expected)
            bcd.write_bytes(b'ba')
            self.assertNotEqual(media.media_digest(media.manifest(root)), expected)
            bcd.write_bytes(b'ab')
            bcd.rename(root / 'BCD2')
            self.assertNotEqual(media.media_digest(media.manifest(root)), expected)
            for output in (root, root / 'inside'):
                with self.assertRaises(ValueError):
                    media.prepare(root, root / 'none', output, 'unused')

    def test_inf_inspection_handles_win_sxs_and_rejects_parent_paths(self):
        path = '/Windows/WinSxS/arm64_component..name/driver.INF'
        self.assertEqual(inventory.inf_paths(f'Full Path = "{path}"'), [path])
        for bad in ('/Windows/../other.inf', '/Windows/*.inf', '/other/part.inf'):
            with self.assertRaises(ValueError):
                inventory.inf_paths(f'Full Path = "{bad}"')

    def test_inf_text_does_not_infer_a_platform_from_a_generic_sd_id(self):
        self.assertEqual(inventory.text_hits(b'ACPI\\PNP0D40'), ['sd'])
        value = 'Acpi\\VEN_MTK6779\nMSDC1\nACPI\\PNP0D10'
        self.assertEqual(inventory.text_hits(value.encode('utf-16')), ['platform', 'vendor', 'usb'])
        self.assertEqual(inventory.text_hits('MT6779'.encode('ascii')), ['platform'])

    def test_wim_scope(self):
        a = {str(i): {} for i in range(17532)}
        a[media.START] = dict(hash=['old'], links=1, acl=['boot'])
        b = {**a, media.START: dict(a[media.START], hash=['new']), media.PROBE: dict(links=1)}
        def audit(right, groups=(), probe=media.PROBE):
            with mock.patch.object(media, 'inventory', side_effect=[(a, ()), (right, groups)]):
                return media.audit('original', 'trial', probe)
        self.assertEqual(audit(b), (17533, 17534))
        pixels = b.copy()
        pixels[media.PIXELS] = pixels.pop(media.PROBE)
        self.assertEqual(audit(pixels, probe=media.PIXELS), (17533, 17534))
        with self.assertRaises(ValueError):
            audit(pixels)
        with self.assertRaises(ValueError):
            audit(b, probe=media.PIXELS)
        unknown = pixels.copy()
        unknown['other.exe'] = unknown.pop(media.PIXELS)
        with self.assertRaises(ValueError):
            audit(unknown, probe='other.exe')
        for change in ({media.START: a[media.START]}, {media.START: dict(b[media.START], acl=[])},
                       {'1': dict(hash=['changed'])}, {'extra': {}}, {media.PROBE: dict(links=2)}):
            with self.subTest(change=change), self.assertRaises(ValueError):
                audit({**b, **change})
        with self.assertRaises(ValueError):
            audit(b, (('1', '2'),))


class FrameTests(unittest.TestCase):
    def test_reserved_byte_is_independent_of_color(self):
        data = bytearray(check_pixels.HEIGHT * check_pixels.STRIDE)
        for y, high in enumerate((0, 127, 255)):
            offset = (y + 6) * check_pixels.STRIDE + 4 * (check_pixels.WIDTH - 1)
            data[offset:offset + 4] = bytes((41, 27, 15, high))
            data[offset + 4:offset + 8] = bytes((99, 0, 0, 255))
        rect = (1079, 6, 1080, 9)
        self.assertEqual(check_pixels.region(data, rect),
                         dict(xyxy=list(rect), pixels=3, rgb_colors=1,
                              reserved_zero=1, reserved_full=1))
        for wrong in ((1079, 6, 1081, 9), (1, 0, 1, 1), (0, 2399, 2, 2401)):
            with self.assertRaises(ValueError):
                check_pixels.region(data, wrong)

    def test_panel_reads_color_under_zero_or_opaque_reserved_byte(self):
        # Independently sample 5x7 rows of a minimal PE44 banner.
        glyphs = {'W': (17,17,17,21,21,21,10), 'I': (14,4,4,4,4,4,14),
                  'N': (17,25,25,21,19,19,17), 'P': (30,17,17,30,16,16,16),
                  'E': (31,16,16,30,16,16,31), 'A': (14,17,17,31,17,17,17),
                  'R': (30,17,17,30,20,18,17), 'M': (17,27,21,21,17,17,17),
                  '6': (6,8,16,30,17,17,14), '4': (2,6,10,18,31,2,2),
                  'O': (14,17,17,17,17,17,14), '/': (1,1,2,4,8,16,16),
                  ' ': (0,)*7}
        for high in (0, 255):
            data = bytearray((41, 27, 15, high)) * (2400*1088)
            with self.assertRaises(ValueError):
                check_pixels.panel_rows(data)
            for x, label in ((28, 'WINPE ARM64'), (220, 'OPPO / 44')):
                for i, letter in enumerate(label):
                    for row, value in enumerate(glyphs[letter]):
                        for col in range(5):
                            if value & (16 >> col):
                                pos = (852 + row*6)*4352 + (34 + x*3 + i*36 + col*6)*4
                                data[pos] = 192
            self.assertEqual(check_pixels.panel_rows(data)['attempt'], 'OPPO / 44')
            data[(852*4352) + (34 + 220*3)*4] = 192
            with self.assertRaises(ValueError):
                check_pixels.panel_rows(data)

    def test_reject_converted_or_short_frame(self):
        with self.assertRaises(ValueError):
            check_pixels.region(b'PNG', check_pixels.REGIONS['panel'])


class TranscriptTests(unittest.TestCase):
    def setUp(self):
        self.fp = '89940E40E7A918DC'
        self.rows = ['DISPLAY HANDOFF SUCCESS WRITE 1 SRC 12 TO 10 STABLE 1',
                     'GOP CTRL 000031FF PITCH 21FF1100',
                     lab.SETUP, f'PE43 WIM KIBPS 1 FNV {self.fp} DMA 33 DONE 33 GUARD 33',
                     lab.GATE, 'SD EFI LOADIMAGE RETURNED: SUCCESS',
                     'SD EFI STARTIMAGE ATTEMPT FROM VERIFIED ARM64 PREFIX',
                     'PE43 EFI KIB 4220592 LOW 1486584 HIGH 2734008 FREE 4207748', lab.START]
        self.report = dict(MMIO=dict(wdt=1, plane=1), RAILS=dict(restored=1), MSDC=dict(width=4, crc=0),
                           STREAM=dict(batches=301, stops=301, checks=301, largest=1024, pending=0),
                           RATE=dict(peak=4), PACE=dict(raised=1, high_mode=1),
                           BURST=dict(long_reads=33, long_blocks=33160, altered=0),
                           DMA=dict(sample=1, starts=34, stops=34, restored=34, blocks=33164,
                                    active=0, programmed=0))

    def validate(self, rows=None, report=None, case='ok', sectors=33326, reason='guest-reset'):
        lab.validate(self.rows if rows is None else rows, reason, self.report if report is None else report,
                     sectors, case, self.fp)

    def test_loader(self):
        self.validate()
        for i in range(len(self.rows)):
            with self.subTest(i=i), self.assertRaises(ValueError):
                self.validate(self.rows[:i] + self.rows[i+1:])
        for old, new in ((self.fp, 'A' * 16), ('GUARD 33', 'GUARD 32'), ('1486584', '1486583'),
                         ('4207748', '4000000'), ('48000000', '24000000')):
            with self.subTest(old=old), self.assertRaises(ValueError):
                self.validate([r.replace(old, new) for r in self.rows])
        for kwargs in [dict(reason='host-reset'), dict(sectors=32768),
                       dict(rows=self.rows + [lab.START]), dict(rows=self.rows + [lab.STOP])]:
            with self.assertRaises(ValueError):
                self.validate(**kwargs)

    def test_constant_blending(self):
        self.assertEqual(len(lab.GOP_CASES), 4)
        for case, ctrl, status, reads, written, pitch, stable in (
                ('ok', '21FF', 'SUCCESS', 8, 1, '31FF1100', 1),
                ('gop-alt', '31FF', 'SUCCESS', 8, 1, '31FF1100', 1),
                ('gop-drift', '21FF', 'ABORTED', 5, 0, '00000000', 0),
                ('gop-lost', '21FF', 'DEVICE ERROR', 7, 1, '21FF1100', 0),
                ('gop-revert', '21FF', 'DEVICE ERROR', 8, 1, '31FF1100', 0)):
            blend = dict(alternate=int(case == 'gop-alt'), reads=reads, writes=written, constant=stable)
            report = self.report | dict(BLEND=blend)
            line = f'GOP OPAQUE {status} WRITE {written} READ {pitch} STABLE {stable}'
            rows = [self.rows[0], f'GOP CTRL 0000{ctrl} PITCH 21FF1100', line, *self.rows[2:]]
            with self.subTest(case=case):
                lab.validate(rows, 'guest-reset', report, 33326, case, self.fp, opaque=True)
                with self.assertRaises(ValueError):
                    lab.validate(rows, 'guest-reset', report, 33326, case, self.fp)
                for wrong in (rows[:2] + rows[3:], rows + [line], [*rows[:2], line + '0', *rows[3:]],
                              rows[:2] + rows[3:] + [line], [rows[0], rows[1].replace('21FF1100', '31FF1100'), *rows[2:]]):
                    with self.assertRaises(ValueError):
                        lab.validate(wrong, 'guest-reset', report, 33326, case, self.fp, opaque=True)
                for k in blend:
                    bad = report | dict(BLEND=blend | {k: blend[k] ^ 1})
                    with self.assertRaises(ValueError):
                        lab.validate(rows, 'guest-reset', bad, 33326, case, self.fp, opaque=True)
        with self.assertRaises(ValueError):
            lab.validate(self.rows, 'guest-reset', self.report, 33326, 'ok', self.fp, opaque=True)

    def test_final_handoff(self):
        for k, field in [('MMIO', 'wdt'), ('DMA', 'restored'), ('DMA', 'active'), ('DMA', 'blocks'),
                         ('BURST', 'long_reads'), ('STREAM', 'checks'), ('STREAM', 'pending')]:
            report = copy.deepcopy(self.report)
            report[k][field] ^= 1
            with self.subTest(k=k, field=field), self.assertRaises(ValueError):
                self.validate(report=report)

    def test_rejected_pilot(self):
        rows = self.rows[:2] + ['PE43 SD HZ 48000000 WIDTH 4 HIGH 1 PILOT 0 SETUP DEVICE ERROR',
                                'PE43 READ GATE=DEVICE ERROR CMD 18 INT 00003000', lab.STOP]
        self.report.update(BURST=dict(long_reads=0, long_blocks=0, altered=0),
                           STREAM=dict(batches=266, stops=265, checks=265, largest=128, pending=1),
                           DMA=dict(sample=1, starts=1, stops=1, restored=0, blocks=4, active=1, programmed=1))
        self.validate(rows, case='rx-stop')
        for extra in (lab.GATE, self.rows[5], self.rows[6], lab.START):
            with self.subTest(extra=extra), self.assertRaises(ValueError):
                self.validate(rows[:-1] + [extra, lab.STOP], case='rx-stop')
        self.report['DMA']['restored'] = 1
        with self.assertRaises(ValueError):
            self.validate(rows, case='rx-stop')
