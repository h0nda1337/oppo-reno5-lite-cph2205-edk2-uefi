# SPDX-License-Identifier: BSD-2-Clause
"""Check PC-side controls for the isolated microSD stream measurement."""
import json
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch

from prepare_native_lab import require_lab_manifest
import run_sd_stream as stream
import stage_sd_fat as fat


class StreamPolicyTest(unittest.TestCase):
    def test_cache_policy_and_anchor(self):
        src = ('before\r\n' + fat.ANCHOR + '\r\nafter').encode()
        result = fat.adapt(src)
        self.assertEqual(result.replace(fat.POLICY.encode(), b''), src.replace(b'\r', b''))
        for guard in (b'Volume->ReadOnly', b'Media->BlockSize == 512', b'Volume->FatType == Fat32',
                      b'MIN (12U, Volume->ClusterAlignment)'):
            self.assertIn(guard, result)
        for wrong in (b'', src + src, result):
            with self.assertRaises(ValueError):
                fat.adapt(wrong)

    def test_private_copy_is_idempotent_and_drift_stops_build(self):
        with tempfile.TemporaryDirectory() as d, patch.object(fat, 'sources', return_value={'x': b'abc'}):
            root = Path(d)
            fat.stage(root, root)
            fat.stage(root, root)
            path = root / fat.MODULE / 'x'
            path.write_bytes(b'unreviewed')
            with self.assertRaises(ValueError):
                fat.stage(root, root)
            self.assertEqual(path.read_bytes(), b'unreviewed')

    def test_lab_identity(self):
        manifest = dict(sd_stream_small_fat=True, sd_stream_read_only_lab=True,
                        reset_request_after_seconds=90, purpose='native-dxe-shell-lab',
                        probe_only=False, kernel_transport='gzip', bootshim_used=False)
        require_lab_manifest(manifest, True, True)
        for changed in (dict(sd_stream_read_only_lab=False), dict(sd_stream_small_fat=1),
                        dict(sd_acpi_boot_lab=True), dict(reset_request_after_seconds=1800)):
            with self.subTest(changed=changed), self.assertRaises(ValueError):
                require_lab_manifest(manifest | changed, True, True)

    def test_physical_measurements_match_android_payload(self):
        base = Path(__file__).resolve().parents[1] / 'evidence'
        test = json.loads((base / 'msdc1-stream-13mhz-2026-12-26.json').read_text())
        ref = json.loads((base / test['coloros_reference']).read_text())
        for field in ('test_file', 'bytes', 'sha256'):
            self.assertEqual(test[field], ref[field])
        self.assertTrue(test['sha256_equal_before_after'])
        self.assertEqual(test['outcome'], test['back'])
        self.assertEqual(test['back'], 'SUCCESS')
        self.assertEqual(test['fault'], dict(command=0, interrupt=0))
        self.assertEqual([r['label'] for r in test['readings']], ['S17', 'R17', 'S18', 'R18'])
        multi = 1  # Four-sector verification before switching the benchmark.
        for row in test['readings']:
            reference = ref['direct_qd1'][row['coloros_workload']]
            self.assertEqual(row['fnv64'], reference['fnv64'])
            self.assertEqual(row['calls'], reference['count'])
            sectors = row['calls'] * reference['block_kib'] * 2
            self.assertGreaterEqual(row['sectors'], sectors)
            self.assertTrue(0 < row['p50_us'] <= row['p95_us'] <= row['p99_us'] <= row['max_us'])
            self.assertTrue(0 < row['with_fnv_kib_s'] <= row['read_kib_s'])
            self.assertLess(row['read_kib_s'] * 8192, test['clock_hz'] * test['bus_width'])
            if row['label'].endswith('18'):
                self.assertEqual(row['sectors'], sectors)
                multi += row['calls']
        for key in ('cmd18', 'stop', 'check'):
            self.assertEqual(test['command_counts'][key], multi)

    @unittest.skipUnless(shutil.which('patch'), 'requires patch')
    def test_derived_clock_model_is_fail_closed(self):
        build = stream.machine.build
        for modes in ({'rate': True, 'stream': True}, {'rate': True, 'spm': True},
                      {'rate': True, 'phone_intids': True}):
            with self.assertRaises(ValueError):
                build.build(None, None, 1, **modes)
        with tempfile.TemporaryDirectory() as tmp:
            w = Path(tmp)
            for name in build.FILES:
                shutil.copyfile(build.TEMPLATE / name, w / name)
            with self.assertRaises(ValueError):
                build.stage_rate(w)
            build.stage_stream(w)
            b = w / 'ram-devices.h'
            initial = b.read_bytes()
            b.write_bytes(initial + b'\n')
            with self.assertRaises(ValueError):
                build.stage_rate(w)
            b.write_bytes(initial)
            build.stage_rate(w)
            self.assertIn(b'0x1000c260', b.read_bytes())
            with self.assertRaises(ValueError):
                build.stage_rate(w)

    def test_rate_requires_both_parents_in_policy(self):
        valid = dict(sd_stream_small_fat=True, sd_stream_read_only_lab=True, sd_rate_lab=True,
                     reset_request_after_seconds=90, purpose='native-dxe-shell-lab',
                     probe_only=False, kernel_transport='gzip', bootshim_used=False)
        require_lab_manifest(valid, True, True)
        for changed in (dict(sd_stream_small_fat=False), dict(sd_stream_read_only_lab=False),
                        dict(sd_rate_lab=1), dict(sd_linux_grain_lab=True)):
            with self.subTest(changed=changed), self.assertRaises(ValueError):
                require_lab_manifest(valid | changed, True, True)

    def test_physical_rate_and_read_bounds(self):
        base = Path(__file__).resolve().parents[1] / 'evidence'
        test = json.loads((base / 'msdc1-rate-2026-12-26.json').read_bytes())
        ref = json.loads((base / test['coloros_reference']).read_bytes())
        for key in ('test_file', 'bytes', 'sha256'):
            self.assertEqual(test[key], ref[key])
        self.assertTrue(test['sha256_equal_before_after'] and all(test['recovery'].values()))
        for status in (test['outcome'], test['back'], test['selector']['restore'], test['cmd6']['status']):
            self.assertEqual(status, 'SUCCESS')
        self.assertEqual(test['fault'], dict(command=0, interrupt=0))
        self.assertEqual(test['cmd6']['mode'], 0)
        self.assertEqual(test['cmd6']['selection'], 0)
        self.assertTrue(test['cmd6']['functions'] & 2)
        clock = test['selector']
        for name, nominal in [('msdc', 384000000), ('main', 1092000000)]:
            control, word, power = (int(x, 16) for x in clock[name])
            self.assertEqual((control & 1, power & 3), (1, 1))
            rate = 26000000 * (word & 0x3fffff) / (1 << (14 + ((word >> 24) & 7)))
            self.assertLess(abs(rate - nominal), 200)
        self.assertEqual((clock['source'], clock['input_hz'], clock['divisor']), (2, 1092000000//6, 8))
        self.assertTrue(clock['verified'])
        self.assertEqual(test['clock_hz'], clock['input_hz'] // clock['divisor'])
        self.assertLessEqual(test['clock_hz'], test['csd_max_hz'])
        self.assertEqual([r['label'] for r in test['readings']], ['S13000', 'R13000', 'S22750', 'R22750'])
        for i, row in enumerate(test['readings']):
            hz = test['baseline_clock_hz'] if i < 2 else test['clock_hz']
            oracle = ref['direct_qd1']['random' if i % 2 else 'prefix']
            self.assertEqual(row['fnv64'], oracle['fnv64'])
            self.assertEqual(row['calls'], oracle['count'])
            self.assertEqual(row['sectors'], row['calls']*oracle['block_kib']*2 + (64 if i < 2 else 0))
            self.assertTrue(0 < row['p50_us'] <= row['p95_us'] <= row['p99_us'] <= row['max_us'])
            self.assertTrue(0 < row['with_fnv_kib_s'] <= row['read_kib_s'] < hz * test['bus_width']/8192)
        counts = test['command_counts']
        self.assertEqual(counts['cmd18'], counts['stop'])
        self.assertEqual(counts['cmd18'], counts['check'])
        self.assertGreaterEqual(counts['cmd18'], 3 + sum(r['calls'] for r in test['readings']))

    def test_pattern(self):
        p = stream.positions()
        self.assertEqual(p[:5], [25992, 36129, 23690, 27429, 40800])
        self.assertEqual(len(p), 512)
        self.assertEqual(sorted(x // 64 for x in p), list(range(320, 832)))
        self.assertEqual(stream.digest(p), '9ED97BA42F0DFB25')


class StreamReportTest(unittest.TestCase):
    def setUp(self):
        self.rows = [
            'SD FAST=SUCCESS WIDTH=4 CLOCK=13000000 MAX=25000000 SAMPLES=1',
            'SD STREAM SUCCESS STAGE 5 BACK SUCCESS HZ 13000000',
            'FAULT CMD 0 INT 00000000', 'CMD17 37749 CMD18 769 STOP 769 CHECK 769',
            'FNV S 1234 1234', 'FNV R 5678 5678', stream.END,
        ] + [f'{kind}{op} 4200 4100 100 150 180 300 {sectors} {calls}'
             for kind, sectors, calls in [('S', 32768, 256), ('R', 4096, 512)] for op in (17, 18)]
        self.log = '\n'.join([
            'RX-MMIO 11029179 314868 1 0 31 3',
            'RX-RAILS 29 5 1 1 1 192 170 192 64 42',
            'RX-MSDC 40092 8 38518 38526 8 9552000 4 139 17 0',
            'RX-STREAM 769 769 769 128 0',
            'RX-VOLUME ' + 'ff' * (stream.IMAGE // 4096)])

    def check(self, rows=None, log=None, reason='guest-reset', small=True):
        return stream.check(rows or self.rows, reason, log or self.log, 'ok', ['1234', '5678'], small)

    def test_data_and_completion(self):
        self.assertEqual(self.check()['reads']['R18']['sectors'], 4096)
        for old, new in (('128 0', '129 0'), ('128 0', '128 1'), ('769 769 769', '769 768 769'),
                         ('9552000', '0'), ('ff', '00'), ('RX-RAILS', 'RX-UNKNOWN')):
            with self.subTest(old=old, new=new), self.assertRaises(ValueError):
                self.check(log=self.log.replace(old, new))
        with self.assertRaises(ValueError):
            self.check(reason='host-qmp-quit')
        for old, new in (('1234', '2345'), ('150 180', '180 150'), ('STOP 769', 'STOP 768'),
                         ('BACK SUCCESS', 'BACK NOT STARTED'), ('4096 512', '4096 511')):
            with self.subTest(old=old), self.assertRaises(ValueError):
                self.check(rows=[r.replace(old, new) for r in self.rows])

    def test_4k_read_budget_is_profile_specific(self):
        slow = [r.replace('4096 512', '65536 512') for r in self.rows]
        self.check(rows=slow, small=False)
        with self.assertRaises(ValueError):
            self.check(rows=slow)

    def test_rate_report_and_alternate_source(self):
        for mux, hz in ((4, 25000000), (2, 22750000)):
            khz = hz // 1000
            case = 'ok' if mux == 4 else 'alt'
            rows = [r.replace('SD STREAM', 'SD RATE').replace(' 769', ' 1539')
                    .replace('S17 ', 'S13000 ').replace('R17 ', 'R13000 ')
                    .replace('S18 ', f'S{khz} ').replace('R18 ', f'R{khz} ') for r in self.rows]
            rows.extend([f'MUX {mux} INPUT {hz*8} SD {hz} VERIFY 1 RESTORE SUCCESS',
                         'QUERY SUCCESS MODES 03 SEL 0 VER 1 BUSY 00'])
            log = self.log.replace('769 769 769', '1539 1539 1539') + f'\nRX-RATE 1 2 {mux} 0 769'

            def check(lines, events):
                return stream.check(lines, 'guest-reset', events, case, ['1234', '5678'], True, True)

            self.assertEqual(check(rows, log)['RATE']['peak'], mux)
            for field in ('VERIFY 1', 'RESTORE SUCCESS', 'QUERY SUCCESS', 'MODES 03', 'SEL 0',
                          'SD RATE END', f'S{khz} ', 'S13000 '):
                with self.subTest(field=field), self.assertRaises(ValueError):
                    check([r.replace(field, 'invalid') for r in rows], log)
            for field in ('RATE 1 2', ' 0 769', ' 139 17 0', '1539 1539 1539'):
                with self.subTest(field=field), self.assertRaises(ValueError):
                    check(rows, log.replace(field, '0 0 0'))
