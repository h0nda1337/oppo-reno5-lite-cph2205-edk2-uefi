# SPDX-License-Identifier: BSD-2-Clause
"""Independent page coverage checks for ram-watch.c on the synthetic AUDIT guest."""
import re
import struct
from typing import NamedTuple

import inspect_lk_memory as lk
import inspect_ram_budget as b
from ram_virt_checks import DISK, FDT, FRAMEBUFFER, LOGS, RAMDISK, Geometry, require, same

PAGE = 4096
FIRST, END = b.DRAM
TOTAL = (END - FIRST) // PAGE
FRAME = (FRAMEBUFFER[0][0], FRAMEBUFFER[0][0] + 4352 * 2400)
SEC = b.INITIAL[0]
TAGS = (('/chosen', 'atag,boot', 0x62e4, 16),
        ('/chosen', 'atag,mdinfo', 0x6300, 12),
        ('/chosen', 'ccci,modem_info_v2', 0x6318, 48),
        ('/mddriver', 'ccci,modem_info_v2', 0x63a8, 48))


def variants(fdt):
    """Mutate one value at a time in the pinned dtc output, with a parsed cross-check."""
    nodes = lk.parse_fdt(fdt)
    lk.check_recovery_tags(nodes)

    def alternative(edits):
        changed = bytearray(fdt)
        expected = nodes.copy()
        first = len(fdt)
        for index, payload in edits:
            path, key, start, width = TAGS[index]
            require(len(payload) == width, 'Unexpected tag size')
            original = nodes[path][key]
            require(fdt[start:start + width] == original != payload, 'Unexpected tag position')
            first = min(first, start + next(i for i in range(width) if original[i] != payload[i]))
            expected[path] = {**expected[path], key: payload}
            changed[start:start + width] = payload
        raw = bytes(changed)
        require(lk.parse_fdt(raw) == expected, 'Tag replacement changed another property')
        try:
            lk.check_recovery_tags(expected)
        except ValueError:
            return first, raw
        raise ValueError('Negative fixture matches recovery')

    for index, (path, key, _, size) in enumerate(TAGS):
        for offset in range(size):
            data = bytearray(nodes[path][key])
            data[offset] ^= 1
            yield key, alternative([(index, bytes(data))])
    yield 'mode0', alternative([(0, struct.pack('<4I', 3, 0x41000802, 0, 2))])
    # Only the three known fields of the historical headers. No modem payload.
    header = struct.pack('<QI8xI24x', 0xbff60000, 0xb38, 22)
    for indices in ((2,), (3,), (2, 3)):
        yield 'ccci_fields', alternative([(i, header) for i in indices])


class Span(NamedTuple):
    start: int
    end: int
    read: int
    write: int
    step: int


def parse(lines, accepted):
    """Require a contiguous, complete 6 GiB partition including untouched pages."""
    require(5 <= len(lines) <= 8192 and lines[-1] == 'end', 'Missing observer footer or bad size')
    require(lines[0] == ('stages 1 5 5 1' if accepted else 'stages 0 0 0 1'),
            'Unexpected boot progress or missing SEC probe')
    status = r'status 0 0 0 0 ' + (r'[1-9][0-9]{0,11}' if accepted else '0')
    require(re.fullmatch(status, lines[1]), 'Invalid callbacks, sequencing, translation or MMIO')
    shape = Geometry('slot')
    pairs = (b.KIB(b.TAILS) + b.KIB(shape.pins)) * 128 if accepted else 0
    pins = b.KIB(shape.pins) * 128 if accepted else 0
    require(lines[2] == 'words' + f' {pairs}' * 4 + f' {pins}', 'Bad transaction count')
    cursor, spans = 0, []
    for line in lines[3:-1]:
        require(re.fullmatch(r'[a-f0-9]{1,6} [a-f0-9]{1,6} [0-9]{1,2} [0-9]{1,2} (0|2048|2560) 0 0', line),
                'Malformed range, incomplete check, mutation or extra write')
        a, z, r, w, step, _, _ = line.split()
        start, end = int(a, 16), int(z, 16)
        require(start == cursor < end <= TOTAL, 'Missing, overlapping or out-of-range page')
        require(int(r) < 64 and int(w) < 64, 'Unknown phase')
        spans.append(Span(FIRST + PAGE * start, FIRST + PAGE * end, int(r), int(w), int(step)))
        cursor = end
    require(cursor == TOTAL, 'Truncated coverage')
    return spans


def check(lines, accepted):
    spans = parse(lines, accepted)
    reads = [(s.start, s.end) for s in spans if s.read]
    writes = [(s.start, s.end) for s in spans if s.write]
    if not accepted:
        require(all(s.step == 0 and s.write <= 1 and s.read <= 1 for s in spans),
                'Unexpected activity after invalid handoff')
        require(reads and writes and lk.intersect(reads, [FDT]) and
                not lk.subtract(reads, [SEC, FDT]) and not lk.subtract(writes, [SEC]),
                'Access outside the SEC image and read-only FDT')
        return dict(fd_read_kib=b.KIB(lk.intersect(reads, [SEC])), fd_write_kib=b.KIB(writes),
                    fdt_read_kib=b.KIB(lk.intersect(reads, [FDT])), sweep_kib=0)

    shape = Geometry('slot')
    tails, pins = [], []
    for s in spans:
        if s.step:
            # Bit 1 covers the sweep. Bit 4 spans LoadImage and the final pin check.
            require(s.write == 2 and s.read == (2 if s.step == 2048 else 18), 'Wrong pattern phases')
            (tails if s.step == 2048 else pins).append((s.start, s.end))
        if lk.intersect([(s.start, s.end)], [DISK]):
            require(not s.write and not s.read & ~24, 'Unexpected virtual media access')
        if lk.intersect([(s.start, s.end)], [FDT]):
            require(not s.write and s.read <= 1, 'Unexpected FDT access')
    held = same(pins, shape.pins, 'pinned memory')
    freed = same(tails, b.TAILS, 'tail memory')
    require(not lk.subtract(reads, shape.system) and not lk.subtract(writes, shape.system + [FRAME]),
            'Access to excluded memory')
    require(not lk.intersect(reads + writes, [RAMDISK] + LOGS), 'Access to ramdisk or logs')
    frame = same(lk.intersect(writes, FRAMEBUFFER), [FRAME], 'display')
    media = b.KIB(lk.intersect(reads, [DISK]))
    require(media and lk.intersect(reads, [FDT]), 'Missing virtual disk or FDT reads')
    return dict(total_pages=TOTAL, sweep_pages=(held + freed) // 4, paired_words=(held + freed) * 128,
                final_pin_words=held * 128, tails_kib=freed, pins_kib=held,
                reads_kib=b.KIB(reads), writes_kib=b.KIB(writes), display_writes_kib=frame,
                disk_reads_kib=media, disk_writes_kib=0, absent_kib=b.KIB(shape.absent),
                absent_accesses=0, log_accesses=0, ramdisk_accesses=0)
