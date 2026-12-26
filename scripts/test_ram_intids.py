# SPDX-License-Identifier: BSD-2-Clause
"""Verify the PLACE controls from the public record without hardware or a build."""
from copy import deepcopy
import json
from pathlib import Path
import tempfile
import unittest

import run_ram_intids as run
from run_ram_intids import check
from test_ram_layouts import example, HASHES


class IntidInputs(unittest.TestCase):
    def test_distributors(self):
        self.assertEqual(check.profiles(), (288, 512))
        self.assertEqual(check.ids(0x037a0008), 288)
        self.assertEqual(check.ids(0x037a000f), 512)
        for typer in (-1, 1 << 32, 0x10f, 31):
            with self.assertRaises(ValueError):
                check.ids(typer)

    def test_variant(self):
        source = '#define NUM_IRQS 256\nqdev_prop_set_uint32(vms->gic, "num-irq", NUM_IRQS + 32);\n'
        self.assertEqual(run.build.intid_variant(source), source.replace('256', '480'))
        for bad in (source.replace('32);', '64);'), source.replace('256', '480'), source * 2):
            with self.assertRaises(ValueError):
                run.build.intid_variant(bad)

    def test_same_names_and_payload_in_one_sector_rotation(self):
        data, _, root = example(16, 0)
        efi = data[root:root+32]
        data[root+32:root+64] = efi
        data[root:root+32] = b'QEMURAM    \x08' + bytes(20)
        sectors = run.media.layout(data, HASHES)
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            (work/'linux.fat').write_bytes(data)
            pair = run.directories(work, HASHES, sectors)
        self.assertEqual(set(pair), {16, 27})
        for n, disk in pair.items():
            self.assertEqual(run.media.layout(disk, HASHES), sectors)
            entries = [disk[i:i+32] for i in range(root+32, root+29*32, 32)]
            self.assertEqual(entries.pop(n), efi)
            self.assertEqual(b''.join(entries), run.order.directory(data)[1])
        self.assertEqual(run.changed_sectors(*pair.values()), [512])
        pair[16] = bytearray(pair[16])
        pair[16][root] ^= 1
        self.assertEqual(run.changed_sectors(*pair.values()), [511, 512])
        with self.assertRaises(ValueError):
            run.changed_sectors(pair[16], b'')

    def test_trace(self):
        rows = run.ranges.read(json.loads(run.ranges.RECORD.read_text())['last']['observer'])
        trace = ('read c000004\ntyper 037a0008\nrequest 2304\n'
                 'convert 19fe5d000 1 1 4\npointer 19fe5d018\nend 1 0 0\n')
        self.assertEqual(check.allocation(trace, 288, rows)['pages'], 1)
        for a, b in (('c000004', 'c000008'), ('037a0008', '037a000f'), ('2304', '4096'),
                     ('1 1 4', '2 1 4'), ('1 1 4', '1 1 3'), ('d018', 'd010'),
                     ('end 1 0 0', 'end 1 0 1'), ('end 1 0 0', ''), ('read', 'read c000004\nread')):
            with self.subTest(change=a), self.assertRaises(ValueError):
                check.allocation(trace.replace(a, b), 288, rows)


class IntidRecord(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.control = json.loads(run.ranges.RECORD.read_text())
        cls.doc = json.loads(run.ranges.RECORD.with_name('ram-intids-2026-12-25.json').read_text())
        cls.cases = cls.doc['cases']
        cls.ref = cls.control['last']['observer']['physical_ranges']

    def test_reconcile(self):
        d = self.doc
        self.assertEqual((d['panel'], d['gic'], d['control'], d['base']),
                         (check.PHONE.name, check.GIC.name, run.ranges.RECORD.name, 'last'))
        self.assertEqual(d['qemu'], self.control['qemu'])
        self.assertEqual(d['sha256'], self.control['sha256'] | {
            'intid_observer': run.build.sha(run.PLUGIN), 'INITRD.GZ': run.place.ARCHIVE})
        self.assertEqual(d['guest_resets'], 8)
        self.assertEqual(d['changed_sectors'], [512])
        self.assertEqual(d['comparison'], check.reconcile(self.cases, self.control))
        self.assertEqual(d['comparison']['panel_lines'], 12)
        self.assertEqual(d['comparison']['panel_reproduced'], '512-16')
        self.assertEqual(d['comparison']['memtotal_kib'], 4024252)
        self.assertEqual(d['media']['volume']['required'], d['media']['volume']['observed'])
        self.assertEqual([self.cases[k]['handoff']['kernel_copy_kib']
                          for k in ('288-16', '288-27', '512-16', '512-27')], [0, 37888, 37888, 37888])

    def test_leaf_comparison(self):
        start = 0x19fc01000
        before = [(start+i*4096, start+(i+1)*4096, check.tables.WB, i % 2 == 0, i % 2 != 0)
                  for i in range(20)]
        after = [(lo, hi, a, not rw, not xn) for lo, hi, a, rw, xn in before]
        source = run.ranges.read(self.control['last']['observer'])
        _, target = check.recover(self.cases['512-16'], self.ref)
        delta = check.compare_leaves(before, after, source, target)
        self.assertEqual(delta['changed_pages'], 20)
        self.assertEqual(delta['spans'], [(hex(start), hex(start+20*4096))])
        for bad in (before, after[:-1], after[::-1], after[:-1] + before[-1:]):
            with self.assertRaises(ValueError):
                check.compare_leaves(before, bad, source, target)
        with self.assertRaises(ValueError):
            check.compare_leaves(before, after, source, source)
        proof = self.doc['mmu']
        self.assertEqual((proof['leaves'], proof['changed_pages']), (7111, 20))
        self.assertEqual(sum(int(z, 16)-int(a, 16) for a, z in proof['spans']), 20*4096)
        for name, key in (('288-16', 'baseline_sha256'), ('512-16', 'expanded_sha256')):
            self.assertEqual(proof[key], self.cases[name]['mmu']['normalized_leaves_sha256'])

    def test_differences(self):
        rows, _ = check.recover(self.cases['512-16'], self.ref)
        self.assertEqual(len(rows), len(self.ref))
        self.assertEqual([i for i, row in enumerate(rows, 1) if row not in self.ref], [53, 54, 59, 60, 61, 62])
        self.assertEqual([i for i, row in enumerate(self.ref, 1) if row not in rows], [53, 54, 55, 56, 61, 62])
        self.assertEqual(rows[54:58], self.ref[56:60])
        self.assertEqual(rows[52], '4 19fc00000 19fc01000 9')
        self.assertEqual(self.cases['512-16']['rsdp'], '0x19fd07000')

    def test_bad_observations(self):
        for key, val in (('files_before_efi', 27), ('plain_match', False), ('rsdp', '0x19fc03000'),
                         ('allocation.pages', 1), ('allocation.typer', '0x037a0008'),
                         ('allocation.table_bytes', 4095), ('allocation.handler_pointer', '0x19fe5c010'),
                         ('mmu.cpu_table_stores', 1), ('stages.pre_start', 4166716),
                         ('handoff.matched_archive_bytes', 345594), ('handoff.exit_status', 1),
                         ('handoff.last_key_matched', False), ('handoff.physical_map_sha256', '0'*64),
                         ('handoff.accepted_map_sha256', '0'*64), ('handoff.kernel_copy_kib', 0),
                         ('handoff.final_by_type_kib.7', 0), ('changed_rows.53', self.ref[52]),
                         ('changed_rows.102', self.ref[0])):
            cases = deepcopy(self.cases)
            field = cases['512-16']
            *parts, leaf = key.split('.')
            for part in parts:
                field = field[part]
            field[leaf] = val
            with self.subTest(field=key), self.assertRaises(ValueError):
                check.reconcile(cases, self.control)
        cases = deepcopy(self.cases)
        cases['288-16']['screen'][9] = cases['288-16']['screen'][9][:-8] + '00000000'
        with self.assertRaises(ValueError):
            check.reconcile(cases, self.control)
        with self.assertRaises(ValueError):
            check.reconcile({'512-16': self.cases['512-16']}, self.control)
