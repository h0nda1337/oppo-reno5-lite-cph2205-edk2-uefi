# SPDX-License-Identifier: BSD-2-Clause
"""Negative cases on synthetic inputs and invariants of the native AUDIT replay."""
import json
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch

import ram_exit_efi as e
import run_ram_machine as run
from run_ram_machine import audit, build, checks, media

RECORD = Path(__file__).resolve().parents[1] / 'evidence/ram-machine-2026-12-25.json'


def fake_summary(case, stats, sectors):
    data = bytearray(media.VOLUME // 4096)
    for sector in sectors:
        data[sector // 8] |= 1 << (sector % 8)
    text = [media.TYPER2] if case == 'ok' else []
    for name, columns in media.COLUMNS.items():
        text.append('RX-' + name + ' ' + ' '.join(str(stats[name][k]) for k in columns.split()))
    return '\n'.join(text + ['RX-VOLUME ' + data.hex()])


class FixtureTests(unittest.TestCase):
    def test_inputs(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            sample = root / 'archive'
            sample.write_bytes(b'unrecognized archive')
            build.verified(sample, build.sha(sample))
            for n in (0, 1, 33):
                with self.assertRaises(ValueError):
                    build.build(sample, root / 'out', n)
            self.assertFalse((root / 'out').exists())
            with self.assertRaises(ValueError):
                build.changes('static void machvirt_init(MachineState *machine)')
            with self.assertRaises(ValueError):
                media.layout(bytes(512), {})
        for bad in ('uart', 'on', 'EL1'):
            with self.assertRaises(ValueError):
                run.environment(bad)
        with patch.dict('os.environ', RAM_LAB_FAULT='ldo-crc'):
            self.assertNotIn('RAM_LAB_FAULT', run.environment('ok'))
            self.assertNotIn('RAM_LAB_FAULT', run.environment('el2'))
            for fault in media.MEDIA_FAULTS:
                self.assertEqual(run.environment(fault)['RAM_LAB_FAULT'], fault)
        with self.assertRaises(ValueError):
            run.entry(3)

    def test_screen_order_and_scope(self):
        ok = list(media.COMMON + media.SUCCESS)
        media.check_screen(ok, 'ok')
        for bad in (ok[:-1], ok + [media.READY], ok[::-1], ok + [media.RESET]):
            with self.assertRaises(ValueError):
                media.check_screen(bad, 'ok')
        for name, stop in media.CLOSED.items():
            rows = list((media.BASE if name == 'el2' else media.COMMON) + stop + (media.RESET,))
            media.check_screen(rows, name)
            for bad in (rows[:-1], rows + [media.READY], rows + ['SD FILE PREFIX: SUCCESS']):
                with self.subTest(name=name), self.assertRaises(ValueError):
                    media.check_screen(bad, name)
        with self.assertRaises(ValueError):
            run.log_text(bytes(64), run.font())

    def test_hobs(self):
        first = struct.pack('<HH52x', 1, 56)
        end = struct.pack('<HH4x', 65535, 8)
        buf = struct.pack('<HH4x16sQQI4x', 2, 48, checks.NAMED, 0x100000000, 4096, 2)
        self.assertEqual(checks.hobs(first + buf + end), [('A', 2, (0x100000000, 0x100001000), 0)])
        for bad in (buf + end, first + buf, first + first + end, first + buf + end + end,
                    first + buf.replace(checks.NAMED, bytes(16)) + end, first + buf[1:] + end):
            with self.assertRaises(ValueError):
                checks.hobs(bad)
        for base, size in ((checks.START - 4096, 4096), (checks.START, 0), (checks.START, 1),
                           (checks.END - 4096, 8192), (checks.START + 1, 4096)):
            with self.assertRaises(ValueError):
                checks.row('A', 2, base, size, 0)

    def test_efi_header_and_placement(self):
        size, align = 37888 << 10, 65536
        base = 0x19ae00000
        image = bytearray(256)
        image[56:60] = b'ARM\x64'
        image[64:70] = b'PE\0\0\x64\xaa'
        for at, value in [(4, 0x14000000 | ((0x1d240f0 - 4) >> 2)), (16, size), (60, 64),
                          (104, 0x1db7610), (120, align), (144, size)]:
            struct.pack_into('<I', image, at, value)
        allocation = [('E', 1, (base - 61440, base + size + 4096), 9)]
        stub, pc = base + 0x1db7610, base + 0x1d240f0
        self.assertEqual(e.check_image(image, allocation, allocation, stub, pc, native=True)['kernel_copy_kib'], 0)
        with self.assertRaises(ValueError):
            e.check_image(image, allocation, allocation, stub, pc)
        copy = [('E', 1, (base - size - align, base - align), 9)]
        for rows, address in ((allocation + copy, pc), (allocation, pc + 4), ([], pc)):
            with self.assertRaises(ValueError):
                e.check_image(image, allocation, rows, stub, address, native=True)

        shifted = [('E', 1, (base - 61440 - align, base + size + 4096 - align), 9)]
        target = 0x1a3a00000
        relocated = target + 0x1d240f0
        second = [('E', 1, (target, target + size), 9)]
        result = e.check_image(image, shifted, shifted + second, stub - align, relocated, native=True)
        self.assertEqual(result, dict(pe_allocation_kib=37952, kernel_copy_kib=37888,
                                     kernel_base=hex(target)))
        for rows, start, branch in (
                (shifted, stub - align, pc - align),
                (second, stub - align, relocated),
                (shifted + second, stub, relocated),
                (shifted + second, stub - align, pc - align),
                (shifted + [('E', 1, (target, target + size - 4096), 9)], stub - align, relocated),
                (shifted + [('E', 1, (target + 4096, target + size + 4096), 9)],
                 stub - align, relocated + 4096)):
            with self.subTest(start=start, pc=branch), self.assertRaises(ValueError):
                e.check_image(image, shifted, rows, start, branch, native=True)

    def test_runtime_counts(self):
        descriptors = [e.DESC.pack(5, 0, 0x110000000 + n * 65536, 0, 16, e.rv.RUN | 9, 0)
                       for n in range(10)]
        for n in (6, 7, 8, 9, 10):
            raw = b''.join(descriptors[:n])
            if n == 9:
                identity = e.normalized(raw, native=True)
                for i in range(n):
                    self.assertEqual(e.u64(identity, 48*i + 16), e.u64(raw, 48*i + 8))
            else:
                with self.assertRaises(ValueError):
                    e.normalized(raw, native=True)


class NativeReplayTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.record = json.loads(RECORD.read_text())
        cls.ok = cls.record['accepted']
        cls.sectors = {'metadata': {0, 511, 543, 545, 547}, 'LINUX.EFI': set(range(549, 74245)),
                       'INITRD.GZ': set(range(74245, 74920))}

    def test_negatives(self):
        negative = self.record['rejected']
        self.assertEqual([event['case'] for event in negative], list(media.CLOSED))
        for event in negative:
            case = event['case']
            self.assertEqual(event['shutdown'], 'guest-reset')
            self.assertEqual(event['el'], 2 if case == 'el2' else 1)
            self.assertEqual(event['stopped'], list(media.CLOSED[case]))
            self.assertNotIn('linux', event)
            coverage = {0, 1, 64, 65, 66, 67} if case == 'el2' else {0, 1} if case in ('one-bit', 'data-crc') else set()
            log = fake_summary(case, event['media'], coverage)
            self.assertEqual(media.validate(log, self.sectors, case), event['media'])
            with self.assertRaises(ValueError):
                media.validate(fake_summary(case, event['media'], coverage | {549}), self.sectors, case)
            with self.assertRaises(ValueError):
                media.validate(log, self.sectors, 'ok')

    def test_media_errors(self):
        io = self.ok['media']
        for n in media.NAMES:
            self.assertEqual(io['volume']['observed'][n], len(self.sectors[n]))
        coverage = set.union(*self.sectors.values())
        sample = fake_summary('ok', io, coverage)
        tally = media.validate(sample, self.sectors, 'ok')
        self.assertEqual(tally['volume']['observed'], io['volume']['required'])
        for wrong in (sample[:-2], sample + '\nRX-Z 0', sample + '\n' + media.TYPER2,
                      sample.replace(media.TYPER2, 'ignored'), sample.replace('RX-MMIO', 'RX-MSDC'),
                      fake_summary('ok', io, coverage - {549}), fake_summary('ok', io, coverage - {74919})):
            with self.assertRaises(ValueError):
                media.validate(wrong, self.sectors, 'ok')
        for group, col in [('MSDC', 'words'), ('MSDC', 'width'), ('MSDC', 'crc'),
                           ('RAILS', 'reg5'), ('RAILS', 'restored'), ('MMIO', 'wdt')]:
            changed = io | {group: io[group] | {col: io[group][col] + 1}}
            with self.subTest(group=group, col=col), self.assertRaises(ValueError):
                media.validate(fake_summary('ok', changed, coverage), self.sectors, 'ok')

    def test_sources(self):
        files = self.record['sha256']
        self.assertEqual(files['native_fd'], checks.FD)
        self.assertEqual(files['qemu_source'], build.PIN)
        self.assertEqual(files['synthetic_fdt'], checks.DT)
        self.assertEqual(files['INITRD.GZ'], audit.ARCHIVE)
        self.assertEqual(files['plugin_header'], run.watch.HEADER)
        native = [build.TEMPLATE / name for name in (*build.FILES, 'board.dtsi')]
        observer = [run.SOURCE, run.EXIT_SOURCE, run.SOURCE.with_name('ram-pattern-capture.h'),
                    run.SOURCE.with_name('ram-table-capture.h')]
        self.assertEqual(files['fixture'], {p.name: build.sha(p) for p in native + observer})
        self.assertEqual(files['entry_el1'], run.tables.ENTRY_SHA)
        self.assertEqual(self.record['guest_resets'], len(media.CLOSED) + self.record['linux_boots'])
        self.assertTrue(self.record['matched_without_observer'])
        clean = {k: v for k, v in self.ok.items() if k != 'observer'}
        self.assertEqual(run.compare(clean, self.ok), self.record['comparison'])
        with self.assertRaises(ValueError):
            run.compare(clean | {'media': {}}, self.ok)

    def test_native_trace(self):
        linux = self.ok['linux']
        self.assertEqual(linux, audit.accounting(self.ok['screen']))
        observer = self.ok['observer']
        self.assertEqual(observer['code_sha256'], checks.BDS_CODE)
        traffic, mmu, trace = (observer[n] for n in ('traffic', 'mmu', 'trace'))
        self.assertEqual(trace['coverage']['pages'] * 2, linux['queries'])
        self.assertEqual(mmu['snapshots'], 10)
        self.assertEqual(sum(mmu['tables_by_level']), mmu['low_table_pages'] + mmu['high_table_pages'])
        self.assertEqual(sum(mmu['leaves_by_level']), 7111)
        self.assertEqual(mmu['wb_kib'] + mmu['framebuffer_kib'] + mmu['unmapped_kib'], 6144*1024)
        self.assertEqual(mmu['cpu_table_stores'], 0)
        self.assertEqual(mmu['mmio_kib'], sum(end - start for start, end in checks.MMIO) // 1024)
        self.assertEqual(traffic['sweep_pages'] * 4, trace['sweep_low_kib'] + trace['sweep_high_kib'])
        self.assertEqual(traffic['paired_words'], traffic['sweep_pages'] * 512)
        self.assertEqual(traffic['final_pin_words'], traffic['pins_kib'] * 128)
        self.assertEqual(traffic['absent_accesses'] + traffic['log_accesses'] + traffic['ramdisk_accesses'], 0)
        exit_map = observer['exit_boot_services']
        self.assertEqual(exit_map['descriptors'], [93, 94, linux['descriptors']])
        self.assertEqual(exit_map['after_primary']['descriptors_read'], linux['descriptors'])
        self.assertEqual(exit_map['after_primary']['writes_to_observed_objects'], 0)
        self.assertEqual(exit_map['identity_virtual_fields'], linux['runtime_records'])
        self.assertEqual(exit_map['conventional_kib'][0], linux['final_kib'])
        self.assertEqual(exit_map['conventional_kib'][0] - exit_map['conventional_kib'][-1],
                         exit_map['data_gain_kib'] + exit_map['map_gain_kib'])
        self.assertEqual(exit_map['kernel_copy_kib'], 0)
        self.assertEqual(exit_map['mat']['entries'], 21)
        self.assertTrue(exit_map['stable_through_primary'] and exit_map['last_key_matched'])
        self.assertEqual(exit_map['exit_status'], 0)
        self.assertEqual(sum(exit_map['final_by_type_kib'][str(x)] for x in (1, 2, 3, 4, 7)), linux['efi_total_kib'])

    def test_same_binary_on_hardware(self):
        phone = json.loads(RECORD.with_name('linux-audit-cph2205-2026-12-25.json').read_text())
        inputs = self.record['sha256']
        self.assertEqual(phone['fd_sha256'], inputs['native_fd'])
        self.assertEqual(phone['media_sha256'], {name: inputs[name] for name in media.NAMES})
        machine, physical = self.ok['linux'], phone['counters']
        self.assertEqual(machine.keys(), physical.keys())
        delta = {k: physical[k] - v for k, v in machine.items() if v != physical[k]}
        self.assertEqual(delta, {'before_kib': -4, 'final_kib': -8, 'descriptors': 4})


if __name__ == '__main__':
    unittest.main()
