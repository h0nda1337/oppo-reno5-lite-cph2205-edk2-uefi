# SPDX-License-Identifier: BSD-2-Clause
"""Adversarial SSMR initialization inputs. All logs in this test are synthetic."""
import json
from pathlib import Path
import struct
import unittest

import inspect_ssmr_features as audit


def feature_blob():
    data = bytearray(9 * 344 + 5 * 48)
    bits = (1, 14, 1, 14, 14, 8, 14, 14, 16)
    for i, prop in enumerate(audit.FEATURES):
        start = 344 * i
        enabled = i in (0, 2)
        name = {0: b'svp', 2: b'wfd'}.get(i, b'disabled')
        struct.pack_into('<32s32s', data, start + 2, prop.encode(), name)
        struct.pack_into('<64s', data, start + 194, b'on' if enabled else b'off')
        struct.pack_into('<I', data, start + 304, bits[i])
    for i, name in enumerate(audit.SCHEMES):
        struct.pack_into('<32sQI', data, 9 * 344 + 48 * i, name.encode(), 0, 1 << i)
    return bytes(data)


def dt():
    return {audit.FEATURE_NODE: {'compatible': b'mediatek,memory-ssmr-features\0',
                                 'phandle': bytes.fromhex('00000142'),
                                 'svp-region-based-size': struct.pack('>Q', 256 << 20),
                                 'wfd-size': struct.pack('>Q', 80 << 20)}}


class FeatureAuditTests(unittest.TestCase):
    def test_binary(self):
        stock = feature_blob()
        self.assertEqual(audit.read_features(stock), {'svp': 'svp-region-based-size', 'wfd': 'wfd-size'})
        for blob in (stock[:-1], b'x' + stock, stock + stock, stock.replace(b'wfd\0', b'xyz\0')):
            with self.assertRaises(ValueError):
                audit.read_features(blob)
        positions = [344 * i + offset for i in range(9) for offset in (2, 194, 304)]
        positions += [9 * 344 + i * 48 + offset for i in range(5) for offset in (0, 32, 40)]
        for index in positions:
            broken = bytearray(stock)
            broken[index] ^= 1
            with self.subTest(index=index), self.assertRaises(ValueError):
                audit.read_features(bytes(broken))

    def test_tree(self):
        self.assertEqual(audit.video_profile(dt()), audit.VIDEO)
        for key in ('wfd-size', 'svp-region-based-size', 'other'):
            tree = dt()
            tree[audit.FEATURE_NODE][key] = bytes(8)
            with self.assertRaises(ValueError):
                audit.video_profile(tree)
        for item in ({'/memory-ssmr-features@0': {}},
                     {'/peer': {'compatible': b'other\0mediatek,memory-svp\0'}}):
            with self.assertRaises(ValueError):
                audit.video_profile({**dt(), **item})

    def test_early_log(self):
        expected = audit.expected_messages(audit.video_profile(dt()), audit.read_features(feature_blob()),
                                           audit.rank.HIGH)
        self.assertEqual(len(expected), 23)
        self.assertTrue(any('svp_scheme: 0x0000000015000000' in v for v in expected))
        lines = [f'[    0.{i:06d}] (1)[1:swapper/0]{msg}' for i, msg in enumerate(expected, 1)]
        valid = '\n'.join(lines)
        audit.check_log(valid, expected)
        for i in range(len(lines)):
            with self.subTest(missing=i), self.assertRaises(ValueError):
                audit.check_log('\n'.join(lines[:i] + lines[i+1:]), expected)
        for bad in (valid + '\n' + valid, valid.replace('boot_mode = 0', 'boot_mode = 2'),
                    valid.replace('0x0000000015000000', '0x0000000019000000'),
                    valid.replace('0.000002', '0.000001'), valid.replace('swapper/0', 'other')):
            with self.assertRaises(ValueError):
                audit.check_log(bad, expected)

    def test_public_result(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/ssmr-features-2026-12-15.json'
        report = json.loads(path.read_text(encoding='ascii'))
        self.assertEqual(report['configured_kib'], {'svp': 262144, 'wfd': 81920})
        self.assertEqual(report['video_scenario_kib'], sum(report['configured_kib'].values()))
        self.assertEqual(report['shared_pool_kib'] - report['video_scenario_kib'], 65536)
        self.assertEqual(report['unassigned_by_scenario_kib'], 65536)
        self.assertEqual(report['messages_per_log'], 23)
        self.assertTrue(report['sspm_platform_ready_message'])
        self.assertFalse(report['observed_checkout_and_return'])
        self.assertEqual(report['added_kib'], 0)


if __name__ == '__main__':
    unittest.main()
