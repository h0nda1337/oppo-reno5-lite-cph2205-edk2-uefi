# SPDX-License-Identifier: BSD-2-Clause
"""Independent F.72 package, clock, and power fixtures. No binary inputs required."""
from copy import deepcopy
import json
from pathlib import Path
import struct
import unittest

import inspect_connectivity_modules as modules


def domains():
    infra = struct.pack('>QQ', 0x10001000, 0x1000)
    spm = struct.pack('>QQ', 0x10006000, 0x1000)
    one = struct.pack('>I', 1)
    return {
        modules.INFRA: {'reg': infra, '#clock-cells': one, 'phandle': struct.pack('>I', 14),
                        'compatible': (b'mediatek,common-infracfg_ao\0mediatek,infracfg_ao\0'
                                       b'mediatek,mt6779-infracfg_ao\0syscon\0simple-mfd\0')},
        modules.SPM: {'reg': spm, 'compatible': b'mediatek,spm\0'},
        modules.POWER: {'reg': infra + spm + bytes(48), 'compatible': b'mediatek,mt6779-scpsys\0',
                        '#clock-cells': one, '#power-domain-cells': one, 'phandle': struct.pack('>I', 11)},
        modules.CONN: {'reg': bytes(32) + infra + spm + bytes(128), 'clock-names': b'conn\0ccif\0',
                       'clocks': struct.pack('>4I', 11, 2, 14, 102)}}


class ModuleEvidence(unittest.TestCase):
    def test_clock_and_power_bindings(self):
        nodes = domains()
        modules.check_domains(nodes)
        for key in (modules.INFRA, modules.POWER, modules.SPM):
            changed = deepcopy(nodes)
            changed[key]['status'] = b'disabled\0'
            with self.assertRaises(ValueError):
                modules.check_domains(changed)
        for key, row in nodes.items():
            for prop, data in row.items():
                index = 32 if key == modules.CONN and prop == 'reg' else 0
                changed = deepcopy(nodes)
                changed[key][prop] = data[:index] + bytes([data[index] ^ 1]) + data[index + 1:]
                with self.subTest(key=key, prop=prop), self.assertRaises(ValueError):
                    modules.check_domains(changed)
        for key in (modules.INFRA, modules.POWER):
            for prop in ('phandle', 'linux,phandle'):
                with self.assertRaises(ValueError):
                    modules.check_domains(nodes | {'/other': {prop: nodes[key]['phandle']}})
        for offset in (0, 1, 2, 3):
            changed = deepcopy(nodes)
            clock = [11, 2, 14, 102]
            clock[offset] += 1
            changed[modules.CONN]['clocks'] = struct.pack('>4I', *clock)
            with self.assertRaises(ValueError):
                modules.check_domains(changed)

    def test_package_bindings(self):
        order = ['wmt_drv.ko', 'wmt_chrdev_wifi.ko', 'wlan_drv_gen4m.ko']
        a, b, c = ['/vendor/lib/modules/' + name for name in order]
        deps = f'{a}:\n{b}: {a}\n{c}: {b} {a}'
        trigger = f'on boot\n    insmod {a}\n'
        modules.check_packages('\n'.join(order), deps, trigger)
        for lines, edges, init in [(order[::-1], deps, trigger), (order * 2, deps, trigger),
                                   (order, deps.rsplit(' ', 1)[0], trigger),
                                   (order, deps, trigger.replace('boot', 'init')),
                                   (order, deps, trigger.replace(a, b))]:
            with self.assertRaises(ValueError):
                modules.check_packages('\n'.join(lines), edges, init)

    def test_published_link_metadata_remains_offline(self):
        path = Path(__file__).resolve().parents[1] / 'evidence/connectivity-modules-2026-12-15.json'
        obj = json.loads(path.read_text(encoding='utf-8'))
        self.assertFalse(obj['autonomous_access_measured'])
        self.assertEqual((obj['candidate_kib'], obj['added_kib']), (30 * (6144 - 64), 0))
        self.assertEqual(tuple(obj['load_order']), modules.MODULES)
        self.assertEqual(tuple(obj['shared_symbols']), modules.HANDOFF)
        self.assertEqual({m: {(c['caller'], c['api']): c['references'] for c in calls}
                          for m, calls in obj['memory_calls'].items()}, modules.CALLS)


if __name__ == '__main__':
    unittest.main()
