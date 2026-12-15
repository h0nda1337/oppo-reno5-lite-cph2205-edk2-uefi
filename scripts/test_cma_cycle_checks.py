# SPDX-License-Identifier: BSD-2-Clause
"""Reject incomplete ownership, out-of-pool DMA and one-page holes in virtual traces."""
import json
from pathlib import Path
import struct
import unittest

import test_linux_cma_cycle as cycle


def descriptor(low=cycle.START, end=cycle.END, kind='Loader Data', flags='WB'):
    return f'efi:  {low:#x}-{end-1:#x} [{kind}|  |{flags}|  ]'


def virtual_log():
    log = ['EFI stub: Exiting boot services...', descriptor(),
           'OF: reserved mem: 0x1a6000000..0x1beffffff (409600 KiB) map reusable high-pool']
    for i in (1, 2, 3):
        step = f'CYCLE STEP {i} '
        log.append(step + 'before total=7091540 cma=491520 free=488448')
        pair = ['bytes=268435456 dma=0x1a6000000', 'bytes=83886080 dma=0x1b6000000']
        buffers = pair if i < 3 else ['bytes=419430400 dma=0x1a6000000']
        log.extend('CYCLE BORROW ' + buf for buf in buffers)
        log.append('CYCLE VERIFIED pages=86016' if i < 3 else 'CYCLE REACQUIRED pages=102400')
        log.append('RAM OWNER BOUND base=0x1a6000000 size=0x19000000 driver=lab-cma-cycle')
        log.append(step + 'loaded total=7091540 cma=491520 free=' + ('144384' if i < 3 else '78848'))
        log.extend('CYCLE RETURN ' + buf for buf in reversed(buffers))
        log.append(step + 'after total=7091540 cma=491520 free=474984')
    log += ['OS MEMORY kernel=synthetic arch=aarch64 page=4096 policy=baseline total_kib=7091540 cma_kib=491520',
            'PASS Linux ARM64 EFI memory']
    return '\n'.join(log)


def tree():
    result = {'/': {'compatible': b'linux,dummy-virt\0'},
              cycle.DEVICE: {'compatible': b'oppo-lab,qemu-cma-consumer\0', 'oppo-lab,virtual-cycle': b'',
                             'memory-region': struct.pack('>I', 1)}}
    for i, name, addr, size in [(1, 'high', 0x1a6000000, 400 << 20), (2, 'low', 0xa0000000, 16 << 20)]:
        result['/reserved-memory/' + name + '-pool'] = {
            'phandle': struct.pack('>I', i), 'compatible': b'shared-dma-pool\0', 'reusable': b'',
            'size': struct.pack('>Q', size), 'alignment': struct.pack('>Q', 16 << 20),
            'alloc-ranges': struct.pack('>QQ', addr, size)}
    return result


class CycleTests(unittest.TestCase):
    def test_efi_coverage(self):
        middle = cycle.START + (128 << 20)
        first = descriptor(end=middle)
        self.assertEqual(cycle.pool_type(first + '\n' + descriptor(low=middle)), 'Loader Data')
        for invalid in (descriptor(low=middle + 4096), descriptor(low=middle - 4096),
                        descriptor(low=middle, kind='Reserved'), descriptor(low=middle, flags='WB|RUN'),
                        descriptor(low=middle + 1)):
            with self.assertRaises(ValueError):
                cycle.pool_type(first + '\n' + invalid)

    def test_ownership(self):
        log = virtual_log()
        self.assertEqual(cycle.check(log, 'loader')['rounds'][2]['dma'], ['0x1a6000000'])
        for name in ('wrong', 'blocked', 'missing', 'control', 'reverse', 'abort'):
            with self.assertRaises(ValueError):
                cycle.check(log, name)
        for old, new in [('REACQUIRED pages=102400', 'REACQUIRED pages=102399'),
                         ('CYCLE BORROW', 'CYCLE RETURN'), ('RETURN bytes=83886080', 'RETURN bytes=83886079'),
                         ('CYCLE VERIFIED', 'CYCLE REACQUIRED'), ('loaded', 'after'), ('WB', 'WB|RUN'),
                         ('dma=0x1b6000000', 'dma=0x1b5fff000'), ('dma=0x1b6000000', 'dma=0x1bf000000'),
                         ('bytes=419430400', 'bytes=419426304'), ('free=144384', 'free=491520'),
                         ('driver=lab-cma-cycle', 'driver=other'), ('high-pool', 'low-pool'),
                         ('PASS Linux', 'FAIL Linux')]:
            with self.subTest(old=old), self.assertRaises(ValueError):
                cycle.check(log.replace(old, new, 1), 'loader')

    def test_tree_scenarios(self):
        cycle.check_tree(tree(), 'loader')
        for key in ('missing', 'reverse', 'wrong', 'abort'):
            with self.assertRaises(ValueError):
                cycle.check_tree(tree(), key)
        t = tree()
        t[cycle.DEVICE].pop('memory-region')
        cycle.check_tree(t, 'missing')
        t[cycle.DEVICE]['memory-region'] = struct.pack('>I', 2)
        cycle.check_tree(t, 'wrong')
        for token in (0, 2, 0xffffffff):
            t = tree()
            t['/reserved-memory/high-pool']['phandle'] = t[cycle.DEVICE]['memory-region'] = struct.pack('>I', token)
            with self.assertRaises(ValueError):
                cycle.check_tree(t, 'loader')

    def test_unique_owner(self):
        for prop in ('phandle', 'linux,phandle', 'memory-region'):
            t = tree()
            t['/unrelated'] = {prop: struct.pack('>I', 1)}
            with self.assertRaises(ValueError):
                cycle.check_tree(t, 'loader')

    def test_public_profiles(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/ssmr-cycle-qemu-2026-12-15.json'
        report = json.loads(path.read_text(encoding='ascii'))
        profiles = report['profiles']
        self.assertEqual([(r['memory_mib'], r['cpus']) for r in profiles], [(7168, 2), (6400, 8)])
        self.assertEqual(int(report['base'], 16), cycle.START)
        self.assertEqual(report['size_kib'], 409600)
        for profile in profiles:
            cases = profile['cases']
            self.assertEqual(set(cases), set(cycle.CASES))
            self.assertEqual(profile['loader_vs_blocked_kib'], 408800)
            self.assertEqual(cases['loader']['total_kib'] - cases['blocked']['total_kib'], 408800)
            self.assertEqual(profile['loader_rounds'][2]['dma'], [hex(cycle.START)])
            for name, row in cases.items():
                active = name in ('control', 'loader', 'reverse', 'abort')
                self.assertEqual(row['reacquired_kib'], 409600 if active else 0)
                self.assertEqual(row['cma_kib'], 81920 if name == 'blocked' else 491520)
                self.assertEqual(row['borrowed_by_round'],
                                 [1, 1, 1] if name == 'abort' else [2, 2, 1] if active else [0, 0, 0])


if __name__ == '__main__':
    unittest.main()
