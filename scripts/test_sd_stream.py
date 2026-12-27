# SPDX-License-Identifier: BSD-2-Clause
"""Check PC-side controls for the isolated microSD stream measurement."""
import json
from pathlib import Path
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
