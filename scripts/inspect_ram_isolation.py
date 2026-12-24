#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check the CPH2205 SEC isolation screen. No device I/O or memory permissions."""
import json
import re
import sys

WORDS = ('power', 'power2', 'md', 'conn', 'enable', 'ack', 'enable2', 'ack2')
LIMITS = (512, 320, 192, 6144, 16384, 23552, 509568, 8128, 40, 16108)
BUS_MD = (0x98, 0x40)
BUS_CONN = (0x46000, 0x400)
HEX = r'([0-9A-F]{8})'
SIZE = r'(0|[1-9][0-9]{0,5})'


def fields(text, pattern, base=16):
    m = re.fullmatch(pattern, text)
    if not m:
        raise ValueError(f'Malformed isolation row: {text!r}')
    return tuple(int(token, base) for token in m.groups())


def report(lines):
    if (len(lines) != 11 or lines[0] != 'LK READ ONLY 5 SAMPLES' or
            lines[-2:] != ['NO EXTRA RAM ACCESSED', 'RESET IN 60 SECONDS']):
        raise ValueError('Only a complete read-only report can be decoded')
    power, power2 = fields(lines[1], f'PWR {HEX} {HEX}')
    modem, conn = fields(lines[2], f'MD  {HEX} CONN {HEX}')
    en, en2 = fields(lines[3], f'EN  {HEX} {HEX}')
    ack, ack2 = fields(lines[4], f'ACK {HEX} {HEX}')
    seen, changes, last = fields(lines[5], r'FAULT ([0-9A-F]{2}) CHANGE ([0-9A-F]{2}) LAST ([0-9A-F]{2})')
    words = power, power2, modem, conn, en, ack, en2, ack2
    faults = [power & 11 != 8, power2 & 11 != 8, bool(modem & 4), bool(conn & 12)]
    missing = {}
    for idx, value in enumerate(words[4:]):
        group = idx // 2
        md = BUS_MD[group] & ~value
        radio = BUS_CONN[group] & ~value
        faults.append(bool(md or radio or value == 0xffffffff))
        missing[WORDS[idx + 4]] = dict(modem=f'0x{md:08x}', connectivity=f'0x{radio:08x}')
    calculated = sum(1 << idx for idx, fault in enumerate(faults) if fault)
    if last != calculated or last & ~seen or (seen ^ last) & ~changes:
        raise ValueError('Fault and change masks disagree with final readings')
    low = tuple(k for row in lines[6:8] for k in fields(row, 'LOW KIB ' + ' '.join([SIZE]*4), 10))
    edges = fields(lines[8], f'EDGES KIB {SIZE} {SIZE}', 10)
    if any(n > maximum or n % 4 for n, maximum in zip(low + edges, LIMITS, strict=True)):
        raise ValueError('Out-of-range or unaligned LK coverage')
    return dict(samples=5, duration_ms=2000, fault_mask=f'0x{seen:02x}', change_mask=f'0x{changes:02x}',
                last_fault_mask=f'0x{last:02x}', last={k: f'0x{v:08x}' for k, v in zip(WORDS, words, strict=True)},
                failed=[name for i, name in enumerate(WORDS) if seen & 1 << i],
                changed=[name for i, name in enumerate(WORDS) if changes & 1 << i],
                missing_last=missing, stable_and_isolated=not (seen or changes),
                low_kib=list(low), low_total_kib=sum(low), edges_kib=list(edges),
                mapped_or_tested_kib=0)


if __name__ == '__main__':
    print(json.dumps(report(sys.stdin.read().splitlines()), indent=2))
