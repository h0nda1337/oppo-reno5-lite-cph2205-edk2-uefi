# SPDX-License-Identifier: BSD-2-Clause
"""Cross-check the kernel image, placement order, QEMU controls and board counters."""
from copy import deepcopy
import json
from pathlib import Path
import struct
import unittest
from unittest.mock import patch

import inspect_kernel_slot as slot
import inspect_ram_budget as budget
from linux_ram_accounting import check_phone_slot, slot_accounting
from test_linux_ram_screen import SLOT_KIB, check_slot_layout, compare_layouts

EVIDENCE = Path(__file__).resolve().parents[1] / 'evidence'


class KernelWorkspace(unittest.TestCase):
    def test_image(self):
        header = bytearray(64)
        header[56:60] = b'ARM\x64'
        struct.pack_into('<QQQ', header, 8, 0x80000, 0x2c2a000, 10)
        size = 38860800
        slot.check_image(header, size)
        for index in (8, 16, 24, 56):
            broken = bytearray(header)
            broken[index] ^= 1
            with self.subTest(index=index), self.assertRaises(ValueError):
                slot.check_image(broken, size)
        for n in (size - 1, size + 1, 0x2c2a000):
            with self.assertRaises(ValueError):
                slot.check_image(header, n)

    def test_resource_boundaries(self):
        text = ('40000000-47c7ffff : System RAM\n  40080000-420fffff : Kernel code\n'
                '  42100000-4228ffff : reserved\n  42290000-42ca9fff : Kernel data\n')
        slot.check_resources(text)
        for bad in (text.replace('42100000', '42101000'), text.replace('reserved', 'unknown'),
                    text.replace('42ca9fff', '42ca8fff'), text + '  40900000-40900fff : overlap\n'):
            with self.assertRaises(ValueError):
                slot.check_resources(bad)

    def test_lk_order(self):
        events = ['[0] welcome to lk',
                  '[1] mblock_reserve-R start: 0x40080000, sz: 0x7c00000 map:0 name:kernel_addr_mb',
                  '[2] [PROFILE] ::: lvl(1) decompress_kernel takes 100 ms',
                  '[3] mblock_create mblock start: 0x40080000 size: 0x7c00000 name: kernel_addr_mb',
                  '[3] mblock_sanity_check:PASS',
                  '[4] booting linux @ 0x40080000, ramdisk @ 0x50000000 (100)']
        text = '\n'.join(events)
        self.assertEqual(slot.check_lk_order(text, 1), 1)
        for bad in (text.replace('map:0', 'map:1'), text.replace('0x7c00000', '0x7b00000'),
                    text.replace('[2]', '[4]'), text.replace('decompress_kernel', 'unknown'),
                    text.replace(events[3], events[3] + '\n' + events[3]), text + '\n' + text):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                slot.check_lk_order(bad, 1)

    def test_owner_mapping_and_aliases(self):
        nodes = {'/memory': {'mblock_info': bytearray(3400), 'lca_reserved_mem': bytes(16),
                             'tee_reserved_mem': bytes(16)}}
        with patch.object(slot.lk, 'lk_layout', return_value=([], [], [slot.OWNER])), \
                patch.object(slot.lk, 'final_lk_owners', return_value={'kernel_addr_mb': slot.OWNER}) as owner:
            slot.check_owner(nodes)
            nodes['/memory']['mblock_info'][3112] = 1
            with self.assertRaises(ValueError):
                slot.check_owner(nodes)
            nodes['/memory']['mblock_info'][3112] = 0
            for name in ('lca_reserved_mem', 'tee_reserved_mem'):
                nodes['/memory'][name] = struct.pack('<QQ', slot.SLOT[1] - 1, 1)
                with self.assertRaises(ValueError):
                    slot.check_owner(nodes)
                nodes['/memory'][name] = bytes(16)
            nodes['/reserved-memory/late'] = {'reg': struct.pack('>QQ', slot.SLOT[0], 4096)}
            with self.assertRaises(ValueError):
                slot.check_owner(nodes)
            del nodes['/reserved-memory/late']
            owner.return_value = {'kernel_addr_mb': slot.IMAGE}
            with self.assertRaises(ValueError):
                slot.check_owner(nodes)

    def test_closed_placement_window(self):
        ops = {8: ('reserve', slot.IMAGE, 'arm64_memblock_init'), 263: ('free', slot.PAGING, 'paging_init')}
        requests = {}
        for i in (26, 27, 30, 31, 33, 36):
            base = 0x80000000 + i * 4096
            ops[i] = ('remove', (base, base + 4096), slot.trace.DYNAMIC)
            requests[i] = dict(sequence=i, base=hex(base), end_exclusive=hex(base + 4096))
        report = json.loads((EVIDENCE / 'kernel-slot-2026-12-24.json').read_text(encoding='utf-8'))
        self.assertEqual(slot.check_trace(ops, requests, 1600), report['events'])
        self.assertEqual(report['proposed_kib'], 36864)
        self.assertEqual(report['added_kib'], 0)
        for bad in ({8: ('reserve', slot.SLOT, 'arm64_memblock_init')},
                    {37: ('reserve', slot.SLOT, 'driver')}, {263: ('free', slot.IMAGE, 'paging_init')},
                    {6: ('remove', (0x70000000, 0x71000000), slot.trace.DYNAMIC)}):
            with self.assertRaises(ValueError):
                slot.check_trace(ops | bad, requests, 1600)
        with self.assertRaises(ValueError):
            slot.check_trace(ops, requests, 1596)
        for key, new in ((8, 28), (263, 35)):
            shifted = ops.copy()
            shifted[new] = shifted.pop(key)
            with self.assertRaises(ValueError):
                slot.check_trace(shifted, requests, 1600)


class SlotMeasurements(unittest.TestCase):
    def test_dedicated_virtual_boots(self):
        data = json.loads((EVIDENCE / 'linux-slot-qemu-2026-12-24.json').read_text(encoding='utf-8'))
        edge = json.loads((EVIDENCE / 'linux-edge-media-qemu-2026-12-24.json').read_text(encoding='utf-8'))
        for key in ('LINUX.EFI', 'AAVMF'):
            self.assertEqual(data['inputs'][key], edge['inputs'][key])
        for key in ('INITRD.GZ', 'RESERVE.EFI'):
            self.assertNotEqual(data['inputs'][key], edge['inputs'][key])
        self.assertEqual(set(data['by_vcpu']), {'2', '8'})
        for cpu, groups in data['by_vcpu'].items():
            self.assertEqual(set(groups), {'6400', '7168'})
            for memory, runs in groups.items():
                self.assertEqual(set(runs), set(SLOT_KIB))
                for mode, row in runs.items():
                    self.assertEqual(row['guest_mib'], int(memory))
                    check_slot_layout(int(memory), mode, row)
                    self.assertEqual(row['memtotal_kib'], row['present_kib'] - row['boot_reserved_kib']
                                     + row['initrd_freed_kib'] + row['init_freed_kib'])
                    for field in ('slot_kib', 'dramc_type', 'high_held_kib', 'rank_efi_kib', 'edge_low_kib'):
                        with self.subTest(mode=mode, field=field), self.assertRaises(ValueError):
                            check_slot_layout(int(memory), mode, row | {field: row[field] + 4})

                def measure(*args, split_band, smp=2):
                    self.assertEqual(smp, int(cpu))
                    result = {k: v for k, v in runs[split_band].items() if not k.startswith('delta_')}
                    return result | {'inputs': deepcopy(data['inputs'])}

                with patch('test_linux_ram_screen.measure', side_effect=measure):
                    self.assertEqual(compare_layouts(SLOT_KIB, smp=int(cpu))['runs'], runs)
                self.assertEqual(runs['slot-code']['delta_memtotal_kib'], 24528)
                self.assertEqual(runs['slot-full']['delta_memtotal_kib'], 36796)

    def test_cph2205_workspace(self):
        def read(name):
            return json.loads((EVIDENCE / (name + '-2026-12-24.json')).read_text(encoding='ascii'))

        observed = read('linux-slot-cph2205')
        self.assertEqual(observed['transcription'], 'linux-slot-cph2205-2026-12-24.txt')
        lines = (EVIDENCE / observed['transcription']).read_text(encoding='ascii').splitlines()
        board = check_phone_slot(lines)
        self.assertEqual(board, observed['counters'])
        edge = read('linux-edge-cph2205')['counters']
        self.assertEqual(board['memtotal_kib'], 4024252)
        self.assertEqual(board['delta_edge_control_kib'], 36792)
        self.assertEqual(board['boot_reserved_kib'] - edge['boot_reserved_kib'], 72)
        self.assertEqual(board['android_gap_kib'], 1721844)
        for field in ('efi_high_kib', 'edge_acpi_kib', 'dramc_type', 'initrd_freed_kib', 'init_freed_kib'):
            self.assertEqual(board[field], edge[field])
        report = read('ram-budget-slot')
        old = read('ram-budget-edge')
        self.assertEqual({k: report[k] for k in old}, old)
        comparison = budget.compare_workspace(old['outside_exclusions_kib'], edge, board)
        self.assertEqual({k: report[k] for k in comparison}, comparison)
        self.assertEqual(comparison['reduction_from_edge_by_term_kib']['efi_to_linux'], -72)
        sim = read('linux-slot-qemu')
        self.assertEqual(observed['media_sha256'],
                         {k: sim['inputs'][k]['sha256'] for k in ('LINUX.EFI', 'INITRD.GZ')})
        for guests in sim['by_vcpu'].values():
            for runs in guests.values():
                delta = runs['slot-full']['delta_memtotal_kib']
                self.assertEqual(delta - board['delta_edge_control_kib'], 4)

    def test_synthetic_only_board_rules(self):
        # Illustrative gain deliberately distinct from any QEMU calculation.
        lines = ['LINUX SLOT KIB X 0 N 0 K 36864', 'EFI LOW 1486824 HIGH 2734000', 'EFI TOTAL 4220824 GAP 98304',
                 'MEMTOTAL 4023460 CMA 65536', 'TAIL 317440 REACH 0 D 0', 'SSMR 409600 SWIOTLB 65536',
                 'F 1024 B 0 P 0 S 0 A 8', 'RANK 262144 HOLD 0 L 40', 'PRESENT 4360368 HELD 0 H 16100',
                 'BOOT 340376 RD 332 INIT 3136', 'TYPE 0 ATTR 0000000000000000', 'RESET IN 60 SECONDS']
        board = check_phone_slot(lines)
        self.assertEqual(board['delta_edge_control_kib'], 36000)
        record = json.loads((EVIDENCE / 'ram-budget-edge-2026-12-24.json').read_text(encoding='ascii'))
        edge = json.loads((EVIDENCE / 'linux-edge-cph2205-2026-12-24.json').read_text(encoding='ascii'))['counters']
        layers = record['outside_exclusions_kib']
        comparison = budget.compare_workspace(layers, edge, board)
        self.assertEqual(comparison['added_efi_from_edge_kib'], 36864)
        self.assertEqual(comparison['reduction_from_edge_by_term_kib']['efi_to_linux'], -864)
        self.assertEqual(comparison['slot_comparison']['android_gap_kib'], 1758636 - 36000)
        for key in ('slot_kib', 'efi_low_kib', 'efi_high_kib', 'present_kib', 'delta_edge_control_kib'):
            with self.subTest(k=key), self.assertRaises(ValueError):
                budget.compare_workspace(layers, edge, board | {key: board[key] - 4})
        for idx, old, new in ((0, 'SLOT', 'EDGE'), (0, '36864', '36860'), (0, '36864', '36868'),
                              (0, '36864', '36863'), (4, 'D 0', 'D 8'), (4, 'D 0', 'D 7'),
                              (6, 'A 8', 'A 4'), (6, 'P 0', 'P 4'), (7, 'L 40', 'L 36'),
                              (8, '16100', '16104'), (9, '340376', '340372'), (11, '60', '120')):
            bad = lines.copy()
            bad[idx] = bad[idx].replace(old, new)
            with self.subTest(key=new), self.assertRaises(ValueError):
                check_phone_slot(bad)
        with self.assertRaises(ValueError):
            slot_accounting(lines[:-1])
        lines[0] = 'LINUX SLOT KIB X 0 N 0 K 24576'
        self.assertEqual(slot_accounting(lines)['slot_kib'], 24576)
        with self.assertRaises(ValueError):
            check_phone_slot(lines)
