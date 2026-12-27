# SPDX-License-Identifier: BSD-2-Clause
"""Independent page coverage checks for ram-watch.c on the synthetic AUDIT guest."""
import re
import struct
from typing import NamedTuple

import inspect_lk_memory as lk
import inspect_ram_budget as b
from ram_virt_checks import DISK, FDT, FRAMEBUFFER, LOGS, RAMDISK, Geometry, require, same
from ram_virt_guards import Guard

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
    later: int
    error: int


def geometry(guarded):
    require(guarded is True or guarded is False or guarded == Guard.LIMIT, 'Invalid virtual pin layout')
    plan = Guard.ALL if guarded is True else Guard.LIMIT if guarded else None
    return Geometry('slot', low_windows=plan)


def parse(lines, accepted, *, mismatch_after=None, guarded=False):
    """Require a contiguous, complete 6 GiB partition including untouched pages."""
    require(5 <= len(lines) <= 8192 and lines[-1] == 'end', 'Missing observer footer or bad size')
    require(lines[0] == ('stages 1 5 5 1' if accepted else 'stages 0 0 0 1'),
            'Unexpected boot progress or missing SEC probe')
    extra = int(mismatch_after is not None)
    status = f'status {extra} 0 0 0 ' + (r'[1-9][0-9]{0,11}' if accepted else '0')
    require(re.fullmatch(status, lines[1]), 'Invalid callbacks, sequencing, translation or MMIO')
    require(not guarded or (accepted and mismatch_after is None), 'Invalid full-pin case')
    shape = geometry(guarded)
    tails = [] if guarded else b.TAILS
    pairs = (b.KIB(tails) + b.KIB(shape.pins)) * 128 if accepted else 0
    pins = b.KIB(shape.pins) * 128 if accepted else 0
    if mismatch_after is not None:
        require(0 <= mismatch_after < pins, 'Bad pin progress')
        pins = mismatch_after
    require(lines[2] == 'words' + f' {pairs}' * 4 + f' {pins}', 'Bad transaction count')
    cursor, spans = 0, []
    for line in lines[3:-1]:
        require(re.fullmatch(r'[a-f0-9]{1,6} [a-f0-9]{1,6} [0-9]{1,2} [0-9]{1,2} [0-9]{1,4} [0-9]{1,2} [0-9]', line),
                'Malformed range, incomplete check, mutation or extra write')
        a, z, r, w, step, later, error = line.split()
        if mismatch_after is None:
            require(step in ('0', '2048', '2560') and later == error == '0', 'Bad sequence or extra store')
        start, end = int(a, 16), int(z, 16)
        require(start == cursor < end <= TOTAL, 'Missing, overlapping or out-of-range page')
        require(int(r) < 64 and int(w) < 64, 'Unknown phase')
        spans.append(Span(FIRST + PAGE * start, FIRST + PAGE * end, int(r), int(w), int(step), int(later), int(error)))
        cursor = end
    require(cursor == TOTAL, 'Truncated coverage')
    return spans


def footprint(spans, *, virtual_disk=True, dxe_fdt=(), guarded=False):
    shape = geometry(guarded)
    reads = [(s.start, s.end) for s in spans if s.read]
    writes = [(s.start, s.end) for s in spans if s.write]
    later_fdt = []
    for s in spans:
        if virtual_disk and lk.intersect([(s.start, s.end)], [DISK]):
            require(not s.write and not s.read & ~24, 'Unexpected virtual media access')
        part = lk.intersect([(s.start, s.end)], [FDT])
        if part:
            require(not s.write and not s.read & ~5, 'Unexpected FDT access')
            if s.read & 4:
                later_fdt.extend(part)
    same(later_fdt, list(dxe_fdt), 'DXE FDT reads')
    require(not lk.subtract(reads, shape.system) and not lk.subtract(writes, shape.system + [FRAME]),
            'Access to excluded memory')
    require(not lk.intersect(reads + writes, [RAMDISK] + LOGS), 'Access to ramdisk or logs')
    frame = same(lk.intersect(writes, FRAMEBUFFER), [FRAME], 'display')
    media = b.KIB(lk.intersect(reads, [DISK])) if virtual_disk else 0
    require((media or not virtual_disk) and lk.intersect(reads, [FDT]), 'Missing virtual disk or FDT reads')
    return dict(reads_kib=b.KIB(reads), writes_kib=b.KIB(writes), display_writes_kib=frame,
                disk_reads_kib=media, disk_writes_kib=0, absent_kib=b.KIB(shape.absent),
                absent_accesses=0, log_accesses=0, ramdisk_accesses=0)


def check(lines, accepted, *, virtual_disk=True, dxe_fdt=(), guarded=False):
    spans = parse(lines, accepted, guarded=guarded)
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

    shape = geometry(guarded)
    tails, pins = [], []
    for s in spans:
        if s.step:
            # Bit 1 covers the sweep. Bit 4 spans LoadImage and the final pin check.
            require(s.write == 2 and s.read == (2 if s.step == 2048 else 18), 'Wrong pattern phases')
            (tails if s.step == 2048 else pins).append((s.start, s.end))
    held = same(pins, shape.pins, 'pinned memory')
    freed = same(tails, [] if guarded else b.TAILS, 'tail memory')
    return dict(total_pages=TOTAL, sweep_pages=(held + freed) // 4, paired_words=(held + freed) * 128,
                final_pin_words=held * 128, tails_kib=freed, pins_kib=held,
                **footprint(spans, virtual_disk=virtual_disk, dxe_fdt=dxe_fdt, guarded=guarded))


def fault_target(case):
    """Pin order of the final reread. Addresses are derived from the independent budget."""
    require(1 <= case <= 10, 'Invalid fault selector')
    pins = Geometry('slot').pins
    order = pins[1:] + pins[:1]
    i, last = divmod(case - 1, 2)
    start, stop = order[i]
    at = stop - 8 if last else start
    before = sum((z - a) // 8 for a, z in order[:i]) + (at - start) // 8
    return at, before, order, i


def check_late(lines, case):
    """One extra store, a mismatched reread, and exactly the expected verified prefix."""
    at, words, order, i = fault_target(case)
    spans = parse(lines, True, mismatch_after=words)
    start, end = order[i]
    page = at & -PAGE
    before = list(order[:i])
    after = list(order[i+1:]) + b.TAILS
    if start < page:
        before.append((start, page))
    if page + PAGE < end:
        after.append((page + PAGE, end))
    # The observer credits only correct reads. At offset zero a mismatch
    # prevents starting the last pass. At the end it interrupts a pass.
    offset = (at - page) // 8
    wanted = {
        (18, 2, 2560, 0, 0): before,
        (2, 2, 2048, 0, 0): after,
        (18, 18, 2048 + offset, 16, 2 if offset else 0): [(page, page + PAGE)],
    }
    grouped = {key: [] for key in wanted}
    for s in spans:
        if s.step or s.later or s.error:
            key = s[2:]
            require(key in wanted, 'Unexpected pin activity after late store')
            grouped[key].append((s.start, s.end))
    for key in wanted:
        same(grouped[key], wanted[key], 'pin prefix, affected page or suffix')
    footprint(spans)
    return at, words
