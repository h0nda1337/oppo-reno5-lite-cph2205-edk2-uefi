# SPDX-License-Identifier: BSD-2-Clause
"""No QEMU or board required. Build a minimal five-checkpoint trace in memory."""
from pathlib import Path
import shutil
import struct
import tempfile
import unittest

import inspect_lk_memory as lk
import inspect_ram_budget as budget
from linux_map_types import FIXED
from build_ram_virt import check_virtual_entry
import ram_virt_checks as verify
from ram_virt_fixture import FDT_BYTES, handoff_sources, make_handoff
from run_ram_virt import check_machine, decode_pixels, reference


def model(mode):
    shape = verify.Geometry(mode)
    low, high = shape.low_sweep, shape.high_sweep
    lines = ['QEMU VIRT BDS']
    module = (0x46000000, 0x46027000)
    rt = [(0x180000000, 0x180120000), (0x180120000, 0x180210000)]
    acpi = (0x180210000, 0x180211000)
    kernel = (0x120000000, 0x122000000)
    fd = budget.INITIAL[0]
    boot = [verify.FDT, verify.RAMDISK]

    def emit(kind, number, parts, flags=0):
        for a, b in parts:
            length = (b - a) // (4096 if kind == 'E' else 1)
            lines.append(f'{kind} {number} {a:X} {length:X} {flags:X}')

    for i in range(1, 6):
        if i == 2:
            lines.append(f'SWEEP PASS {low+high} {low} {high} 0')
        if i == 3:
            lines.append('ACPI Success')
        if i == 4:
            lines.append('VIRTUAL FAT READY')
        lines.append(f'BEGIN {i} Success')
        groups = {1: [kernel] if i == 5 else [],
                  2: (shape.pins if i < 5 else []) + ([verify.DISK] if i >= 4 else []),
                  3: [fd, module], 4: boot, 5: rt[:1], 6: rt[1:], 9: [acpi] if i >= 3 else []}
        groups[7] = lk.subtract(shape.system, [span for parts in groups.values() for span in parts])
        emit('E', 0, FIXED, 9)
        emit('E', 0, verify.SSMR)
        for n, parts in groups.items():
            emit('E', n, parts, verify.RUN | 9 if n in (5, 6) else 9)
        if i == 2:
            emit('H', 0, shape.system, 0x2407)
            emit('H', 5, FIXED, 0x2407)
            emit('H', 5, verify.SSMR)
            emit('A', 3, [module], 1)
            for n in (2, 3, 4):
                emit('A', n, groups[n])
            emit('G', 0, shape.holes)
            emit('G', 1, FIXED, 9)
            emit('G', 1, verify.SSMR, verify.RUN)
            emit('G', 2, shape.system, verify.RUN | 9)
            emit('M', 255, shape.system + verify.LOGS)
            emit('M', 68, verify.FRAMEBUFFER)
            emit('M', 256, shape.absent)
        lines.append('END')
    return lines


class VirtualRamTests(unittest.TestCase):
    def test_shape(self):
        self.assertEqual([len(v) for v in handoff_sources()[:2]], [72, 22552])
        for profile, system in [('edge', 4186084), ('slot', 4222948)]:
            with self.subTest(profile=profile):
                trace = verify.check_trace(model(profile), profile)
                coverage = trace['coverage']
                self.assertEqual(coverage['system_kib'], system)
                self.assertEqual(coverage['pages'], 1572864)
                self.assertEqual(coverage['module_alias_kib'], 156)
                self.assertEqual(coverage['wb_translation_kib'], system+516)
                self.assertEqual(coverage['pinned_kib'], system-3809488)
                self.assertEqual(trace['maps']['pre_start']['loader_data_kib'], 65536)
                screen = reference(profile)[0]
                counters = verify.compare_linux(trace, screen, profile, screen)
                self.assertEqual(counters['residual_kib'], 0)

    @unittest.skipUnless(shutil.which('dtc'), 'requires dtc')
    def test_synthetic_handoff(self):
        with tempfile.TemporaryDirectory() as tmp:
            raw = make_handoff(Path(tmp))
            self.assertEqual(len(raw), FDT_BYTES)
            nodes = lk.parse_fdt(raw)
            self.assertNotIn('bootargs', nodes['/chosen'])
            self.assertEqual(nodes['/chosen']['linux,initrd-end'], bytes.fromhex('51c0002e'))
            ranks, free, owners = lk.lk_layout(nodes['/memory'])
            self.assertEqual(list(map(len, (ranks, free, owners))), [2, 14, 23])
            self.assertFalse(lk.subtract(ranks, free + owners))

    def test_only_guarded_sec_entry(self):
        raw = bytearray(8 << 20)
        struct.pack_into('<I', raw, 0, 0x14000400)
        struct.pack_into('<I', raw, 0x1000, 0x14003000)
        struct.pack_into('<4I', raw, 0xd000, 0xd28a2ac9, 0xeb09003f, 0x540005c1, 0xaa1f03e1)
        struct.pack_into('<2I', raw, 0xd0c0, 0xd503205f, 0x17ffffff)
        check_virtual_entry(raw)
        for off in (0, 0x1000, 0xd000, 0xd004, 0xd008, 0xd00c, 0xd0c0, 0xd0c4):
            with self.subTest(offset=off), self.assertRaises(ValueError):
                raw[off] ^= 1
                check_virtual_entry(raw)
            raw[off] ^= 1

    def test_types_reconcile_only_the_same_boot_layout(self):
        trace = verify.check_trace(model('slot'), 'slot')
        original = reference('slot')[0]
        rows = ['LINUX TYPES KIB N 102 X 00', 'EFI L 1486824 H 2734000', 'MEM 4024252 PRESENT 4360368',
                'C 4060940 B 16072 L 143812', 'FIX 137420 S 409600 D 0', 'F 236 R 4 U 0 V 0',
                'LOSS L 0 H 2124 GAP 0', 'RTC 1152 RTD 960 A 12 N 0', 'RES 0 O 0 WB 4360368',
                'K 36864 E 8 T 65536 Z 65536', 'BOOT 339584 R 332 I 3136', 'RESET IN 60 SECONDS']
        matched = verify.compare_linux(trace, rows, 'types', original)
        self.assertEqual(matched['loss_high_kib'], 2124)
        for i, bad in [(0, 'LINUX TYPES KIB N 102 X 40'), (7, 'RTC 1148 RTD 964 A 12 N 0'),
                       (5, 'F 232 R 8 U 0 V 0'), (7, 'RTC 1152 RTD 960 A 8 N 4')]:
            with self.subTest(change=bad), self.assertRaises(ValueError):
                verify.compare_linux(trace, [*rows[:i], bad, *rows[i+1:]], 'types', original)

    def test_wrong_inputs(self):
        with self.assertRaises(ValueError):
            check_machine({})
        with self.assertRaises(ValueError):
            decode_pixels(b'', {})
        with self.assertRaises(ValueError):
            verify.check_trace(model('slot'), 'edge')
        with self.assertRaises(ValueError):
            verify.check_trace(model('edge'), 'slot')

    def test_missing_or_bad_records(self):
        valid = model('slot')
        for prefix in ('H 0 ', 'H 5 ', 'G 0 ', 'G 1 ', 'G 2 ', 'M 68 ', 'M 255 ', 'M 256 ',
                       'A 2 ', 'A 3 ', 'A 4 ', 'E 0 ', 'E 1 ', 'E 2 ', 'E 3 ', 'E 4 ',
                       'E 5 ', 'E 6 ', 'E 7 ', 'E 9 ', 'SWEEP ', 'ACPI ', 'VIRTUAL FAT '):
            with self.subTest(prefix=prefix):
                index = next(i for i, line in enumerate(valid) if line.startswith(prefix))
                with self.assertRaises(ValueError):
                    verify.check_trace(valid[:index] + valid[index+1:], 'slot')
                with self.assertRaises(ValueError):
                    verify.check_trace(valid[:index] + valid[index:index+1] + valid[index:], 'slot')
        for line in ('E 5 40000000 0 9', 'M 255 40001001 1000 0', 'E 7 1BFFFF000 2 9',
                     'H 0 40000000 1000 2407', 'FAIL AT STATUS', 'BEGIN 2 Success'):
            with self.subTest(invalid=line), self.assertRaises(ValueError):
                verify.check_trace(valid[:2] + [line] + valid[2:], 'slot')
        with self.assertRaises(ValueError):
            verify.check_trace(valid[:-1], 'slot')

    def test_attributes_and_lifetime(self):
        raw = '\n'.join(model('slot'))
        for old, new in (
            ('SWEEP PASS 730900 616488 114412 0', 'SWEEP PASS 730900 616488 114412 4'),
            ('A 3 46000000 27000 1', 'A 3 46000000 27000 0'),
            ('M 68 76520000', 'M 255 76520000'),
            ('G 1 1A6000000 19000000 8000000000000000', 'G 1 1A6000000 19000000 8000000000000008'),
            ('H 5 1A6000000 19000000 0', 'H 5 1A6000000 19000000 2407'),
            ('E 2 40880000', 'E 7 40880000'),
            ('E 2 110000000', 'E 4 110000000'),
            ('E 4 57300000', 'E 7 57300000'),
            ('E 5 180000000 120 8000000000000009', 'E 5 180000000 120 9'),
            ('E 6 180120000', 'E 5 180120000'),
            ('E 9 180210000', 'E 7 180210000'),
            ('E 7 40880000', 'E 2 40880000'),
        ):
            with self.subTest(before=old):
                self.assertIn(old, raw)
                with self.assertRaises(ValueError):
                    verify.check_trace(raw.replace(old, new, 1).splitlines(), 'slot')

    def test_no_substitute_for_reference(self):
        trace = verify.check_trace(model('slot'), 'slot')
        expected = reference('slot')[0]
        different = expected.copy()
        different[3] = different[3].replace('4024252', '4024248')
        different[9] = different[9].replace('339584', '339588')
        with self.assertRaisesRegex(ValueError, 'differs'):
            verify.compare_linux(trace, different, 'slot', expected)
