# SPDX-License-Identifier: BSD-2-Clause
"""Negative fixtures for the factory SSPM memory comparison."""
import gzip
import json
from pathlib import Path
import struct
import unittest

import inspect_sspm_layout as audit

TABLE = b''.join(struct.pack('<QQQQ', i, 0, 0, n) for i, n in
                 enumerate((1048832, 768, 3072, 6144, 4096, 6144, 4194304, 36864)))
CONFIG = b"""CONFIG_MTK_PLATFORM="mt6779"
CONFIG_OF_RESERVED_MEM=y
CONFIG_MTK_TINYSYS_SSPM_SUPPORT=y
CONFIG_MTK_TINYSYS_SSPM_VERSION=""
# CONFIG_MTK_TINYSYS_SSPM_V2 is not set
# CONFIG_MTK_TINYSYS_SSPM_V3 is not set
# CONFIG_MTK_GMO_RAM_OPTIMIZE is not set
# CONFIG_MTK_MET_MEM_ALLOC is not set
"""


def fixture(text=CONFIG):
    return TABLE + b'\0'.join(audit.MARKERS) + b'IKCFG_ST' + gzip.compress(text, mtime=0) + b'IKCFG_ED'


def tree():
    return {'/soc': {}, audit.DEVICE: {'compatible': audit.DEVICE_ID},
            audit.SHARE: {'compatible': audit.COMPATIBLE, 'status': b'okay\0', 'no-map': b'',
                          'size': struct.pack('>Q', 5184 * 1024),
                          'alignment': struct.pack('>Q', 65536),
                          'alloc-ranges': struct.pack('>QQ', 1 << 30, 1536 << 20)}}


def inputs():
    return dict(free=[(0x80000000, 0xbff00000)], owners=[audit.FIXED],
                placement=dict(base='0x9faf0000', end_exclusive='0xa0000000',
                               operation='remove', sequence=36),
                ops={36: ('remove', audit.OBSERVED, audit.sparse.DYNAMIC)})


class SspmAuditTests(unittest.TestCase):
    def test_table_and_markers(self):
        image = fixture()
        audit.check_kernel(image)
        for invalid in (TABLE + image, b'X' + image, image[32:], image + audit.MARKERS[1],
                        image.replace(audit.MARKERS[-1], b'')):
            with self.assertRaises(ValueError):
                audit.check_kernel(invalid)
        for index in range(8):
            bad = bytearray(image)
            bad[32 * index + 24] ^= 1
            with self.assertRaises(ValueError):
                audit.check_kernel(bytes(bad))

    def test_embedded_config(self):
        image = fixture()
        for candidate in (image[:-1], image + b'IKCFG_ST', image.replace(b'IKCFG_ST', b'IKCFG_STx'),
                          image.replace(b'IKCFG_ED', b'xIKCFG_ED'), fixture(CONFIG + b'x' * (1 << 20)),
                          fixture(CONFIG + b'CONFIG_MTK_MET_MEM_ALLOC=y\n'),
                          fixture(CONFIG.replace(b'="mt6779"', b'="unknown"')),
                          fixture(CONFIG.replace(b'CONFIG_OF_RESERVED_MEM=y', b'CONFIG_OF_RESERVED_MEM=m'))):
            with self.assertRaises(ValueError):
                audit.check_config(candidate)

    def test_compatible_and_geometry(self):
        audit.check_nodes(tree())
        for path, key, val in (('/soc', 'status', b'disabled\0'), (audit.DEVICE, 'status', b'disabled\0'),
                               (audit.SHARE, 'status', b'disabled\0'), (audit.SHARE, 'reg', bytes(16)),
                               (audit.SHARE, 'reusable', b''), (audit.SHARE, 'size', bytes(8)),
                               (audit.SHARE, 'alignment', bytes(8)), (audit.SHARE, 'no-map', bytes(1))):
            state = tree()
            state[path][key] = val
            with self.assertRaises(ValueError):
                audit.check_nodes(state)
        for compat in (audit.COMPATIBLE, audit.DEVICE_ID):
            with self.assertRaises(ValueError):
                audit.check_nodes(dict(tree(), alias={'compatible': b'peer\0' + compat}))

    def test_coverage_and_lifetime(self):
        start, end = audit.OBSERVED
        state = inputs()
        audit.check_span(**state)
        for key, value in (('free', [(start + 1, end)]), ('free', [(start, end - 1)]),
                           ('owners', []), ('owners', [audit.FIXED, (end - 1, end)]),
                           ('ops', {}), ('ops', {36: ('remove', audit.OBSERVED, 'unknown')}),
                           ('placement', dict(state['placement'], sequence=37)),
                           ('placement', dict(state['placement'], base=hex(start - 65536)))):
            with self.assertRaises(ValueError):
                audit.check_span(**dict(state, **{key: value}))
        state['ops'][37] = ('add', (end - 1, end), 'peer')
        with self.assertRaises(ValueError):
            audit.check_span(**state)

    def test_record(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/sspm-layout-2026-12-15.json'
        data = json.loads(path.read_text(encoding='ascii'))
        self.assertEqual(data['shared_allocation'], inputs()['placement'])
        self.assertEqual(data['fixed_kib'], 1024)
        self.assertEqual(data['shared_kib'], 5184)
        self.assertEqual(data['table_sizes_bytes'], dict(zip(audit.IDS, audit.SIZES)))
        self.assertEqual(data['table_total_bytes'], sum(audit.SIZES))
        self.assertEqual(data['shared_kib'] * 1024 - sum(audit.SIZES), data['padding_bytes'])
        self.assertEqual(data['padding_bytes'], 8192)
        self.assertFalse(data['firmware_ack_observed'])
        self.assertEqual(data['added_kib'], 0)


if __name__ == '__main__':
    unittest.main()
