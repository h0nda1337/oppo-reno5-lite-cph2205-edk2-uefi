#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check one complete SEC panel. Indicator activity cannot establish DMA ownership."""
import json
import re
import sys

from inspect_ram_isolation import fields, HEX
from ram_virt_checks import require

COUNT = r'(0|[1-9][0-9]{0,2})'
N = 257
MASKS = {'R13': 0x8144e8d0, 'Q0': 0xfffff, 'Q1': 0xfff, 'Q2': 0xf0000, 'Q3': 0x1000000}
GROUPS = {
    'sspm_srcclkena': ('R13', 1 << 6), 'sspm_apsrc': ('R13', 1 << 7),
    'sspm_state': ('R13', 1 << 11), 'sspm_wake': ('Q2', 0xf0000),
    'sspm_mailbox_state': ('Q3', 1 << 24), 'adsp_requests': ('Q1', 0xfc0),
    'scp_requests': ('Q1', 0x3f), 'conn_requests': ('Q0', 0xfc000),
    'modem_requests': ('Q0', 0x3fff),
}


def report(lines):
    require(len(lines) == 12 and all(len(line) <= 36 for line in lines) and
            lines[-2:] == ['LOW KIB 509568 ADDED 0', 'RESET IN 60 SECONDS'],
            'Need an entire 257-sample panel with the LK coverage and reset footer')
    late, = fields(lines[0], f'LK SPM N 257 HZ 128 LATE {COUNT}', 10)
    pair = {}
    for name, line in zip(MASKS, lines[1:6], strict=True):
        union, common = fields(line, f'{name} +{HEX} {HEX}')
        require(not union & ~MASKS[name] and common & union == common, 'Inconsistent SPM bits')
        pair[name] = union, common
    clk, aps, state = fields(lines[6], f'CLK {COUNT} APS {COUNT} STATE {COUNT}', 10)
    wake, box, changes = fields(lines[7], f'WAKE {COUNT} BOX {COUNT} CHG {COUNT}', 10)
    dsp, scp, conn, md = fields(lines[8], f'DSP {COUNT} SCP {COUNT} CONN {COUNT} MD {COUNT}', 10)
    status = re.fullmatch(r'ISO ([0-9A-F]{2}) AND ([0-9A-F]{2}) CHG ([0-9A-F]{2}) BAD ' + COUNT, lines[9])
    require(status, 'Malformed isolation summary')
    ever, always, changed = [int(token, 16) for token in status.groups()[:3]]
    bad = int(status[4])
    require(always & ever == always and not (ever ^ always) & ~changed, 'Inconsistent isolation change')
    require(max(bad, late) <= N and changes < N and
            bool(changes) == any(a != b for a, b in pair.values()), 'Inconsistent sample totals')
    # Without a word that could have read back as all ones, a bad
    # sample needs a simultaneous all-zero read across all five words.
    require(not bad or not any(a for _, a in pair.values()) or
            any(pair[name][0] == mask for name, mask in MASKS.items()), 'Impossible invalid count')
    bound = 0
    uncounted = {name: union ^ common for name, (union, common) in pair.items()}
    counts = dict(zip(GROUPS, (clk, aps, state, wake, box, dsp, scp, conn, md), strict=True))
    for key, (name, mask) in GROUPS.items():
        count = counts[key]
        union, common = pair[name]
        bits = union & mask
        require(count <= N and bool(count) == bool(bits) and
                (not common & mask or count == N) and
                (count != N or bits.bit_count() > 1 or common & mask) and
                (count != 1 or not common & mask), 'Inconsistent ' + key)
        uncounted[name] &= ~mask
        # A single toggling bit has at most two edges per minority
        # sample. Multiple bits can alternate even at 100% activity.
        if (union ^ common) & mask:
            bound += 2 * (min(count, N - count) if bits.bit_count() == 1 else count)
    require(any(uncounted.values()) or changes <= bound, 'Too many transitions')
    return dict(scope='Early recovery SEC. Sequential status samples, no address or DMA attribution.',
                samples=N, target_hz=128, late_samples=late, invalid_samples=bad, changed_steps=changes,
                masks={k: dict(any=f'0x{u:08x}', all=f'0x{a:08x}') for k, (u, a) in pair.items()},
                nonzero_samples=counts,
                isolation=dict(fault_any=f'0x{ever:02x}', fault_all=f'0x{always:02x}',
                               changed_words=f'0x{changed:02x}'),
                lk_block_kib=509568, mapped_or_tested_kib=0)


if __name__ == '__main__':
    print(json.dumps(report(sys.stdin.read().splitlines()), indent=2))
