# SPDX-License-Identifier: BSD-2-Clause
"""Reject inconsistent BANK transcriptions and compare counts with TCG."""
import json
import unittest

import linux_ram_banks as bank
import run_ram_banks as replay


class BankReport(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.control = json.loads(replay.CONTROL.read_text())
        record = replay.CONTROL.with_name('ram-banks-replay-2026-12-25.json')
        cls.original = json.loads(record.with_name('ram-banks-2026-12-25.json').read_text())
        cls.record = json.loads(record.read_text())
        cls.traced, cls.plain = cls.record['boots']
        cls.screen = cls.traced['screen']

    def bad(self, rows):
        with self.assertRaises(ValueError):
            bank.accounting(rows)

    def test_shape(self):
        self.bad(self.screen[:-1])
        self.bad(self.screen + [''])
        self.bad(self.screen[1:] + self.screen[:1])
        for i, original in enumerate(self.screen):
            for wrong in (original + ' ', original.lower(), original.replace(' ', '  ', 1)):
                rows = self.screen.copy()
                rows[i] = wrong
                self.bad(rows)

    def test_checks(self):
        d = bank.read_panel(self.screen)
        for field, wrong in [
                ('count', d['count']+1), ('count', '0'+str(d['count'])), ('types', '0000'+d['types'][4:]),
                ('types', '0'*18), ('types', 'FF'*9), ('types', d['types'].lower()), ('types', 'Z'*18),
                ('total', d['total']-4), ('low', d['low']-4), ('high', d['high']+4), ('used', bank.SAMPLE-4),
                ('used_low', 0), ('used_high', 0), ('slot', 36868), ('tail', 317444), ('gap', 98308),
                ('used_rank', 262148), ('used_slot', 36868), ('used_edges', 16148), ('edges', 16144),
                ('loader_data', 0), ('conventional', d['conventional']+4), ('free0', 3932156),
                ('free1', 0), ('free2', d['free2']-8192), ('pcp2', 0), ('pcp0', 9999996),
                ('pcp1', 3)]:
            with self.subTest(field=field, bad=wrong):
                self.bad([line.format(**(d | {field: wrong})) for line in bank.ROWS])

    def test_split(self):
        g = dict(tail=4, rank=4, slot=4, gap=4, edges=16140)
        self.assertTrue(bank.placements(52, 16104, g))
        self.assertFalse(bank.placements(48, 20000, g))
        self.assertFalse(bank.placements(20000, 16100, g))

    def test_same_native_firmware(self):
        doc = self.record
        self.assertEqual(doc['sha256'], self.control['sha256'] | {'INITRD.GZ': bank.ARCHIVE})
        self.assertEqual(doc['load_observer_sha256'], replay.build.sha(replay.SOURCE))
        self.assertEqual(doc['guest_resets'], 2)
        self.assertEqual(int(doc['symbols']['read'], 16) - int(doc['symbols']['store'], 16), 32)
        for r in doc['boots']:
            self.assertEqual(r['shutdown'], 'guest-reset')
            self.assertEqual(r['counters'], bank.accounting(r['screen']))
            self.assertEqual(r['counters']['memtotal_kib'], self.control['accepted']['linux']['memtotal_kib'])
            self.assertEqual(r['media']['volume']['observed'], r['media']['volume']['required'])
            self.assertEqual(r['media']['volume']['observed']['INITRD.GZ'], (bank.SIZE+511)//512)
        self.assertEqual(self.traced['media'], self.plain['media'])
        self.assertNotIn('observed', self.plain)

    def test_original_comparison(self):
        # Keep the actual baseline cited by the phone record. Only the
        # observer changed among the inputs. PFN placement can vary.
        old = self.original
        expected = self.record['sha256'].copy()
        expected['fixture'] = expected['fixture'] | {
            'ram-exit-watch.c': '645f6ed277e53bfc5a712dec5fb9e92f9c7f228a1f2afa2a0658ec7e5f2b99fc'}
        self.assertEqual(old['sha256'], expected)
        self.assertEqual(old['boots'][0]['handoff'], self.traced['handoff'])
        self.assertEqual(old['load_observer_sha256'], self.record['load_observer_sha256'])
        for before, after in zip(old['boots'], self.record['boots'], strict=True):
            self.assertEqual(before['counters'], bank.accounting(before['screen']))
            self.assertEqual(before['media'], after['media'])
            for key in ('descriptors', 'by_type', 'general_by_type_kib', 'managed_kib', 'memtotal_kib'):
                self.assertEqual(before['counters'][key], after['counters'][key])

    def test_physical_bank(self):
        report = replay.CONTROL.with_name('linux-banks-cph2205-2026-12-25.json')
        doc = json.loads(report.read_text())
        rows = report.with_suffix('.txt')
        self.assertEqual(rows.name, doc['transcription'])
        actual = bank.accounting(rows.read_text().splitlines())
        self.assertEqual(doc['counters'], actual)
        digests = self.record['sha256']
        self.assertEqual(doc['fd_sha256'], digests['native_fd'])
        self.assertEqual(doc['media_sha256'], {k: digests[k] for k in ('LINUX.EFI', 'INITRD.GZ')})
        audit = json.loads(report.with_name('linux-audit-cph2205-2026-12-25.json').read_text())
        self.assertEqual(doc['fd_sha256'], audit['fd_sha256'])
        for field in ('descriptors', 'memtotal_kib'):
            self.assertEqual(actual[field], audit['counters'][field])
        self.assertEqual(sum(actual['general_by_type_kib'].values()), audit['counters']['efi_total_kib'])
        self.assertEqual(actual['combined_kib'], [4000440, 323240, 4000440])
        self.assertEqual(actual['load_kib']['total']//4, 917504)
        self.assertEqual(actual['load_kib']['above_4g'], 2530676)
        self.assertEqual(actual['managed_kib']['sweep'], 679732)
        self.assertEqual(actual['load_kib']['sweep'], 631460)
        comparison = doc['comparison']
        self.assertEqual(comparison['control'], 'ram-banks-2026-12-25.json')
        trace = self.original['boots'][0]['counters']
        delta = {k: value - trace['general_by_type_kib'][k]
                 for k, value in actual['general_by_type_kib'].items()}
        self.assertEqual(comparison['physical_minus_traced_efi_kib'], delta)
        self.assertEqual(sum(delta.values()), 0)
        for section, label in (('managed_kib', 'managed'), ('load_kib', 'used')):
            diff = actual[section]['sweep'] - trace[section]['sweep']
            self.assertEqual(comparison[f'physical_minus_traced_sweep_{label}_kib'], diff)
            self.assertEqual(diff, actual[section]['gap'] - trace[section]['gap'])

    def test_trace(self):
        handoff = self.traced['handoff']
        reference = self.control['accepted']['observer']['exit_boot_services']
        self.assertEqual(handoff['accepted_map_sha256'], reference['accepted_map_sha256'])
        self.assertEqual(handoff['matched_archive_bytes'], bank.SIZE)
        self.assertTrue(self.traced['matched_native_map'])
        seen = self.traced['observed']
        metrics = self.traced['counters']
        self.assertEqual(seen['descriptor_counts'], metrics['by_type'])
        self.assertEqual(seen['distinct_dram_pages'], bank.SAMPLE//4)
        for event in ('stores', 'loads'):
            self.assertEqual(seen[event], 2 * bank.SAMPLE * 128)
        for name in ('pre_start_efi_kib', 'accepted_efi_kib'):
            self.assertEqual(sum(seen[name].values()), bank.SAMPLE)
        pins = seen['previously_held_kib']
        used = metrics['load_kib']
        self.assertEqual([used[k] for k in ('below_4g', 'above_4g', 'tail')],
                         [seen[k] for k in ('below_4g_kib', 'above_4g_kib', 'tail_kib')])
        for group in ('slot', 'rank', 'gap'):
            self.assertEqual(used[group], pins[group])
        self.assertEqual(used['edges'], pins['edge_low'] + pins['edge_high'])


if __name__ == '__main__':
    unittest.main()
