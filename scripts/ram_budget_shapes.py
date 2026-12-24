# SPDX-License-Identifier: BSD-2-Clause
"""Counterfactual layouts for QEMU virt only. These are not EDK2 publication plans."""
from dataclasses import dataclass
from functools import partial

from inspect_coloros_zones import EVIDENCE, load
from inspect_lk_buffers import RAMDISK, SCRATCH
from inspect_lk_memory import disjoint, merge_ranges as union, subtract
import inspect_ram_budget as b
import linux_ram_accounting as phone
from linux_map_types import FIXED
from ram_virt_checks import Geometry, require, same

# Three merged runtime windows from the synthetic SLOT replay. Keep the
# 4 KiB RSDP and model the 8 KiB EFI map cost on pages common to all cases.
RUNTIME = [(0x19fbc0000, 0x19fc00000), (0x19fca0000, 0x19fe60000),
           (0x1bf030000, 0x1bf040000)]
RETAINED = [(0x19fc75000, 0x19fc76000), (0x19fc77000, 0x19fc79000)]
NOMAP = disjoint(FIXED + RUNTIME)
LOW_POOL = (0xfc000000, 1 << 32)
EARLY_POOL = (0xfbe00000, 0xffe00000)  # Before EDGE closed the 40 KiB hole below 4 GiB.
HIGH_POOL = b.rank.HIGH
HIGH_GAP = (0x1a0000000, 0x1a6000000)
CALIBRATION = {
    'tail': ('linux-ram-accounting-cph2205-2026-12-14', phone.check_phone_control),
    'high': ('linux-high-accounting-cph2205-2026-12-15',
             partial(phone.check_phone_control, observe_high=True)),
    'rank': ('linux-rank-cph2205-2026-12-15', phone.check_phone_rank),
    'edge': ('linux-edge-cph2205-2026-12-24', phone.check_phone_edge),
    'slot': ('linux-slot-cph2205-2026-12-24', phone.check_phone_slot),
}
PAIRS = ('slot', 'without_prefixes', 'all_low')


def observations():
    return {name: check((EVIDENCE / (source + '.txt')).read_text().splitlines())
            for name, (source, check) in CALIBRATION.items()}


@dataclass(frozen=True)
class Shape:
    name: str
    memory: tuple
    policy: str

    @property
    def pools(self):
        low = EARLY_POOL if self.name in ('tail', 'high', 'rank') else LOW_POOL
        return {'low': [low], 'separate': [low, HIGH_POOL], 'rejected': []}[self.policy]

    @property
    def present(self):
        return b.KIB(self.memory)

    @property
    def normal(self):
        return subtract(self.memory, NOMAP)


def groups():
    recovery = load(EVIDENCE / 'linux-recovery-ram-cph2205-2026-12-15.json')
    removals = b.spans(r for r in recovery['placement_observations'].values()
                       if r['operation'] == 'remove') + [b.ALTERNATE]
    fixed = disjoint(FIXED + removals + [HIGH_POOL])
    system = union(Geometry('slot').system)
    low = b.spans(load(EVIDENCE / 'low-owners-2026-12-24.json')['candidates'])
    band = subtract([(0x80000000, 0xa0000000)], fixed)
    prefixes = [(x, x + 6 * b.MIB) for x in range(0xa0000000, 0xbe000000, 16 * b.MIB)]
    temporary = subtract([b.DRAM], system + fixed + low + band + prefixes)
    parts = dict(system=system, fixed=FIXED, removed=removals, high=[HIGH_POOL],
                 low=low, band=band, prefixes=prefixes, temporary=temporary)
    require(b.partition(parts, [b.DRAM]) ==
            dict(system=4222948, fixed=137420, removed=37440, high=409600,
                 low=564800, band=515520, prefixes=184320, temporary=219408),
            'Unrecognized recovery partition')
    return parts


def scenarios():
    g = groups()
    slot = g['system']
    edge = subtract(slot, [b.SLOT])
    rank = subtract(edge, b.BOUNDARIES)
    high = subtract(rank, [b.rank.LOW])
    tail = subtract(high, [HIGH_GAP])
    buffers = subtract([SCRATCH, RAMDISK], [(RAMDISK[0], RAMDISK[0] + 328 * 1024)])
    require(not subtract(buffers, g['temporary']) and b.KIB(buffers) == 196280,
            'Invalid partial LK buffer case')
    guarded = [(a + 65536, z) for a, z in g['prefixes']]
    require(b.KIB(guarded) == 182400, 'Unexpected guarded prefix total')
    rest = slot + g['low'] + g['band'] + g['temporary']
    raw = dict(tail=tail, high=high, rank=rank, edge=edge, slot=slot,
               buffers=slot + buffers, prefixes_except_guards=slot + guarded,
               low=slot + g['low'], band=slot + g['band'], temporary=slot + g['temporary'],
               without_prefixes=rest, all_low=rest + g['prefixes'])
    same(raw['all_low'], subtract([b.DRAM], FIXED + g['removed'] + [HIGH_POOL]),
         'upper counterfactual')
    shapes = {}
    for name, ranges in raw.items():
        memory = tuple(union(disjoint(ranges + FIXED)))
        shapes[name] = Shape(name, memory, 'low')
        if name in PAIRS:
            extended = tuple(union(disjoint(ranges + FIXED + [HIGH_POOL])))
            for policy in ('separate', 'rejected'):
                key = name + '_' + policy
                shapes[key] = Shape(key, extended, policy)
    for shape in shapes.values():
        require(not subtract(NOMAP, shape.memory) and
                not subtract(RETAINED + shape.pools, shape.normal), 'Missing simulated reservation')
    return shapes
