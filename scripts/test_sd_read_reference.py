# SPDX-License-Identifier: BSD-2-Clause
import json
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from sd_read_reference import summarize


class Reference(unittest.TestCase):
    def setUp(self):
        self.trial = dict(pattern='seq', size=16384, start_kib=0, span_kib=16,
                          block_kib=4, count=4, request_ns=[300, 200, 400, 100],
                          wall_ns=2000, read_bytes=16384, mode='direct',
                          fnv64='f' * 16, advice_errno=0, evict_errno=0)

    def test_nearest_rank_and_wall(self):
        result = summarize([self.trial] * 5)
        self.assertEqual(result['p50_ns'], 200)
        self.assertEqual(result['p95_ns'], 400)
        self.assertEqual(result['requests'], 20)
        self.assertEqual(result['median_read_kib_s'], 16000000)
        self.assertEqual(result['median_with_fnv_kib_s'], 8000000)

    def test_reject_incompatible_trials(self):
        for key, value in [('read_bytes', 0), ('read_bytes', 16383), ('size', 32768),
                           ('fnv64', '1' * 16), ('mode', 'buffered'), ('count', 3),
                           ('pattern', 'rand'), ('request_ns', [1, 2, 3, 0]),
                           ('wall_ns', 999), ('advice_errno', 5), ('evict_errno', 1)]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                summarize([self.trial, {**self.trial, key: value}])
        with self.assertRaises(ValueError):
            summarize([])

    def test_cache_control(self):
        data = dict(self.trial, read_bytes=0, mode='buffered', path='private')
        result = summarize([data])
        self.assertEqual(result['trials'][0]['read_bytes'], 0)
        self.assertNotIn('private', json.dumps(result))


@unittest.skipUnless(shutil.which('cc') and Path('/proc/self/io').exists(), 'Linux host')
class Reader(unittest.TestCase):
    def test_regular_file_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'read'
            src = Path(__file__).with_name('sd_coloros_read.c')
            subprocess.run(['cc', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                            src, '-o', exe], check=True)
            f = Path(tmp) / 'fixture'
            payload = b''.join(bytes([i]) * 4096 for i in range(64))
            f.write_bytes(payload)
            alias = Path(tmp) / 'alias'
            alias.symlink_to(f)
            def run(path, spec):
                return subprocess.run([exe, path, *spec.split()],
                                      capture_output=True, timeout=10)
            for path in (alias, tmp, '/dev/null'):
                self.assertNotEqual(run(path, '0 16 4 4 seq buffered').returncode, 0)
            for spec in ('0 0 4 0', '0 16 0 4', '0 16 4 8', '4 256 4 64',
                         '0 16 1 16', '0 256 4 16', '-1 16 4 4'):
                self.assertNotEqual(run(f, spec + ' seq buffered').returncode, 0)
            for spec, order in [('4 16 4 4 seq', [1, 2, 3, 4]),
                                ('0 256 4 8 rand', [58, 9, 4, 52, 47, 31, 18, 37])]:
                row = json.loads(run(f, spec + ' buffered').stdout)
                digest = 14695981039346656037
                for i in order:
                    for byte in payload[i * 4096:(i + 1) * 4096]:
                        digest = ((digest ^ byte) * 1099511628211) % (1 << 64)
                self.assertEqual(row['fnv64'], f'{digest:016x}')
                self.assertEqual(summarize([row])['requests'], len(order))
            self.assertEqual(f.read_bytes(), payload)
