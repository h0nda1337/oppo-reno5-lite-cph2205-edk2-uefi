#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check historical CPH2205 preloader strings. Print aggregate evidence only."""
import json
from pathlib import Path
import re
import sys


START = '[PMIC]Preloader Start'
LK = re.compile(r'\[\d+\] welcome to lk')
SSPM = (0x7fac0000, 0x7fbc0000)
FREE = (0x80000000, 0xbff00000)
RANKS = ((0x40000000, 0xc0000000), (0xc0000000, 0x1c0000000))
HEX = r'(0x[0-9a-fA-F]{1,16})'
ALLOC = re.compile(rf'mblock_alloc_range: start: {HEX}, sz: {HEX} lower_bound: {HEX} '
                   rf'limit: {HEX} map:0 name:SSPM-reserved align: {HEX}')
LAUNCH = re.compile(r'\[BLDR\] SSPM Start without ddr reserved mode \((normal|abnormal) boot\)')
TABLE_LINE = re.compile(r'^(?:mblock |orig_dram |magic=.*reserve num:)')
CHANGE = re.compile(rf'mblock_alloc_range: start: {HEX}, sz: {HEX} |'
                    r'mblock_free_with_size mblock start ([0-9a-fA-F]{1,16}) size: ([0-9a-fA-F]{1,16}),')
SSPM_EVENT = re.compile(r'sspm[-_]reserved|sspm_share|sspm start', re.I)


def require(condition):
    if not condition:
        raise ValueError('Incomplete or inconsistent preloader evidence')


def check_table(lines, pos):
    """Parse contiguous rows. A name alone cannot identify its range or mapping."""
    def field(prefix, pattern=HEX):
        nonlocal pos
        require(pos < len(lines))
        match = re.fullmatch(re.escape(prefix + ': ') + pattern, lines[pos])
        require(match)
        pos += 1
        return int(match[1], 16) if pattern == HEX else match[1]

    def span(prefix):
        start = field(prefix + ' start')
        size = field(prefix + ' size')
        return start, start + size

    regions = []
    free_count = field('mblock num')
    for _ in range(free_count):
        start, end = span('mblock')
        rank = field('mblock rank')
        require(rank < len(RANKS) and RANKS[rank][0] <= start < end <= RANKS[rank][1])
        regions.append((start, end))
    require(FREE in regions)

    # This preloader prints a malformed format string at the table boundary.
    # It identifies the section but does not provide a reliable owner count.
    require(pos < len(lines) and lines[pos] == 'magic=0xx version=0xx reserve num: 0x99999999')
    pos += 1
    owners = 0
    while pos < len(lines) and lines[pos].startswith('mblock start:'):
        region = span('mblock')
        mapping = field('mblock mapping')
        name = field('mblock name', r'([a-zA-Z0-9_.-]+)')
        require(mapping in (0, 1))
        if 'sspm' in name.lower() or region == SSPM:
            require(name == 'SSPM-reserved' and region == SSPM and mapping == 0)
            owners += 1
        regions.append(region)
    require(owners == 1 and field('orig_dram num') == len(RANKS))
    for expected in (*RANKS, (0, 0), (0, 0)):
        require(span('orig_dram') == expected)

    # The two ranks are contiguous. Reject any extra or missing bytes, even
    # when the rows of interest individually look right.
    cursor = RANKS[0][0]
    for start, end in sorted(regions):
        require(start == cursor and end > start)
        cursor = end
    require(cursor == RANKS[-1][1])
    return pos


def check_sequence(lines):
    allocated = False
    launch = None
    inventory = False
    pos = 0
    while pos < len(lines):
        line = lines[pos]
        pos += 1
        if line.startswith('mblock num:'):
            require(launch and not inventory)
            pos = check_table(lines, pos - 1)
            inventory = True
        elif match := ALLOC.fullmatch(line):
            require(not allocated)
            require(tuple(int(value, 16) for value in match.groups()) ==
                    (SSPM[0], SSPM[1] - SSPM[0], 0, 0x80000000, 0x10000))
            allocated = True
        elif match := LAUNCH.fullmatch(line):
            require(allocated and not launch)
            launch = match[1]
        else:
            require(not TABLE_LINE.match(line))
            require(not SSPM_EVENT.search(line))
            if line.startswith(('mblock_alloc', 'mblock_free')):
                # Some unrelated early log entries are truncated. From the
                # SSPM claim onward every change must have readable bounds.
                change = CHANGE.match(line)
                require(not inventory and (change or not allocated))
                if not change:
                    continue
                start, size = [int(value, 16) for value in change.groups() if value is not None]
                require(size and start + size <= 1 << 64)
                require(not any(start < end and start + size > base for base, end in (SSPM, FREE)))
    require(inventory)
    return launch


def inspect(lines):
    """Count bounded sequences, including repeated copies of the same boot."""
    counts = {'normal': 0, 'abnormal': 0}
    unpaired = 0
    current = None
    for raw in lines:
        require('\x00' not in raw)
        line = raw.strip()
        if line == START:
            require(current is None)
            current = []
        elif LK.fullmatch(line):
            if current is None:
                # A retained LK banner without a preceding preloader is not
                # a sample. Never extend an open sample beyond a banner.
                unpaired += 1
            else:
                counts[check_sequence(current)] += 1
                current = None
        else:
            require(not re.search(r'preloader start|welcome to lk', line, re.I))
            if current is not None:
                current.append(line)
            else:
                require(not SSPM_EVENT.search(line) and not TABLE_LINE.match(line))
                require(not line.startswith(('mblock_alloc', 'mblock_free')))
    require(current is None and sum(counts.values()))
    return {'status': 'matched', 'sequences': sum(counts.values()), 'by_boot_label': counts,
            'unpaired_lk_banners': unpaired, 'unique_boot_count': None,
            'fixed_sspm_kib': (SSPM[1] - SSPM[0]) // 1024,
            'free_block_kib': (FREE[1] - FREE[0]) // 1024,
            'shared_memory_access_established': False}


def main(args):
    if args in (['-h'], ['--help']):
        print('Usage: inspect_sspm_boot.py PRELOADER_STRINGS.txt')
        return 0
    try:
        require(len(args) == 1)
        with Path(args[0]).open(encoding='utf-8-sig') as source:
            result = inspect(source)
    except (OSError, ValueError):
        # Exception messages may include private paths or input fragments.
        print(json.dumps({'status': 'rejected'}))
        return 1
    print(json.dumps(result, indent=2))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
