# SPDX-License-Identifier: BSD-2-Clause
"""Adversarial fixtures for the second-rank attribution checks."""
import hashlib
import json
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest

import inspect_second_rank as audit

LOW, HIGH, MIB = audit.LOW, audit.HIGH, audit.MIB
NAME = audit.lk.CMA_NAME
OTHERS = ('reserve-memory-sspm_share', 'consys-reserve-memory', 'reserve-memory-adsp_share',
          'reserve-memory-scp_share', 'wifi-reserve-memory')


def tree(size):
    handle = struct.pack('>I', 179)
    data = {
        '/ssmr': {'compatible': b'mediatek,trusted_mem\0', 'memory-region': handle},
        audit.NODE: {'size': struct.pack('>Q', size * MIB), 'reusable': b'',
                     'alloc-range': struct.pack('>QQ', LOW[0], 256 * MIB),
                     'alignment': struct.pack('>Q', 16 * MIB), 'phandle': handle,
                     'compatible': b'shared-dma-pool\0'},
    }
    for item in OTHERS:
        data['/reserved-memory/' + item] = {'size': struct.pack('>Q', MIB)}
    return data


def inputs():
    args = [audit.lk.DynamicRequest(NAME, 400 * MIB, 16 * MIB, (0x40000000, 0x1c0000000))]
    placements = {NAME: audit.lk.describe([HIGH])[0]}
    for n, item in enumerate(OTHERS):
        base = LOW[0] - (n + 1) * MIB
        args.append(audit.lk.DynamicRequest(item, MIB, MIB, (0x40000000, LOW[0])))
        placements[item] = audit.lk.describe([(base, base + MIB)])[0]
    return dict(free=[LOW], owners=[HIGH], candidates=[LOW], available=[LOW], requests=args,
                placements=placements, ops={1: ('reserve', HIGH, 'ssmr')})


class SecondRankTests(unittest.TestCase):
    def test_only_size_differs(self):
        audit.compare_nodes(tree(256), tree(400))
        for field, value in (('reg', b''), ('alloc-ranges', b''), ('no-map', b''),
                             ('alignment', struct.pack('>Q', MIB)), ('alloc-range', bytes(16)),
                             ('size', struct.pack('>Q', 256 * MIB))):
            runtime = tree(400)
            runtime[audit.NODE][field] = value
            with self.subTest(field=field), self.assertRaises(ValueError):
                audit.compare_nodes(tree(256), runtime)

    def test_conflicting_consumer_or_extra_request(self):
        for key, props in [('/peer', {'memory-region': bytes(4) + struct.pack('>I', 179)}),
                           ('/peer', {'memory-region': b'xx'}),
                           ('/peer', {'alloc-range': bytes(16)}),
                           ('/reserved-memory/extra', {'size': bytes(8)}),
                           ('/reserved-memory/sub/' + OTHERS[0], {'size': bytes(8)}),
                           ('/reserved-memory/' + OTHERS[3], {'size': bytes(8)})]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                audit.compare_nodes(tree(256), tree(400) | {key: props})

    def test_one_byte_exclusions(self):
        audit.check_coverage(**inputs())
        for end in (LOW[0], LOW[1] - 1):
            span = (end, end + 1)
            for source in ('owners', 'available', 'candidates', 'free', 'ops'):
                row = inputs()
                row[source] = ({8: ('reserve', span, 'other')} if source == 'ops' else
                               [span] if source == 'owners' else audit.lk.subtract([LOW], [span]))
                with self.subTest(end=end, source=source), self.assertRaises(ValueError):
                    audit.check_coverage(**row)

    def test_boundaries_and_ssmr(self):
        row = inputs()
        row['ops'][2] = ('reserve', (LOW[0] - 1, LOW[0]), 'left')
        row['ops'][3] = ('reserve', (LOW[1], LOW[1] + 1), 'right')
        audit.check_coverage(**row)
        row['requests'][1] = row['requests'][1]._replace(window=(0x40000000, LOW[0] + 1))
        with self.assertRaises(ValueError):
            audit.check_coverage(**row)
        row = inputs()
        row['placements'][NAME] = audit.lk.describe([tuple(v - 16 * MIB for v in HIGH)])[0]
        with self.assertRaises(ValueError):
            audit.check_coverage(**row)

    def test_name_counts(self):
        plural, singular = b'alloc-ranges\0', b'alloc-range\0'
        audit.check_literals((plural, b''))
        for chunks in ((singular,), (plural, singular), (plural, plural), (b'',)):
            with self.assertRaises(ValueError):
                audit.check_literals(chunks)

    def test_incomplete_or_damaged_trace(self):
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            report = dict(phase='capture_complete', files={}, linux_diagnostic_execution_verified=True,
                          protocol_transfer_complete=True, trace_received=True, trace_requested=True)
            for name in ('runtime.dtb', 'iomem.txt', 'ram-trace.txt', 'meminfo.txt'):
                (folder / name).write_bytes(b'test')
                report['files'][name] = dict(size=4, sha256=hashlib.sha256(b'test').hexdigest())
            (folder / 'capture.json').write_text(json.dumps(report))
            self.assertEqual(audit.verified_inputs(folder)['runtime.dtb'], b'test')
            (folder / 'ram-trace.txt').write_bytes(b'xxxx')
            with self.assertRaises(ValueError):
                audit.verified_inputs(folder)
            (folder / 'ram-trace.txt').write_bytes(b'test')
            report['trace_received'] = False
            (folder / 'capture.json').write_text(json.dumps(report))
            with self.assertRaises(ValueError):
                audit.verified_inputs(folder)

    def test_record(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/second-rank-review-2026-12-15.json'
        record = json.loads(path.read_text(encoding='ascii'))
        self.assertEqual(record['window'], audit.lk.describe([LOW])[0])
        self.assertEqual(record['window_kib'] * 1024, LOW[1] - LOW[0])
        self.assertEqual(record['runtime_ssmr_request_kib'] * 1024, HIGH[1] - HIGH[0])
        self.assertEqual(record['observed_ssmr']['base'], hex(HIGH[0]))
        self.assertEqual(record['added_kib'], 0)
        self.assertFalse(record['instance_validated_in_edk2'])


if __name__ == '__main__':
    unittest.main()
