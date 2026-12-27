# SPDX-License-Identifier: BSD-2-Clause
"""Extra checks for synthetic GRAIN guests. No access to a physical address space."""
import re
import struct

import linux_ram_grain as screen
from ram_page_accounting import map_allocation
from ram_virt_checks import (DRAM, FDT, RAMDISK, RUN, SSMR, Geometry, b, lk,
                             require, same, select, types)

GENERAL = (1, 2, 3, 4, 7)
HIDDEN = [RAMDISK, FDT, *SSMR]
EXCLUDED = [(a, (a+65535) & ~65535) for _, a in (RAMDISK, FDT)]
FDT_READS = [(0x57300000, 0x57303000), (0x57306000, 0x57308000)]
FRAME = [(0x76520000, 0x76520000 + 4352 * 2400)]


def fingerprint(records):
    """As in PID 1, omit pointers, VirtualStart, padding, and the map key."""
    h = 2166136261
    for _, kind, (a, z), flags in sorted(records, key=lambda r: r[2][0]):
        for byte in struct.pack('<IQQQ', kind, a, (z-a)//4096, flags):
            h = ((h ^ byte) * 16777619) & 0xffffffff
    return '%08X' % h


def reconcile(raw, rows):
    """Decode the EFI stub's live copy independently of Linux's text log."""
    panel = screen.accounting(rows)
    n = panel['descriptors']
    addr = int(panel['map_address'], 16)
    require(len(raw) == 40 + 48*n, 'Truncated boot map')
    size, stride, ver, key, capacity = struct.unpack_from('<QQI4xQQ', raw)
    require((size, stride, ver) == (48*n, 48, 1) and key > 0, 'Unexpected EFI map header')
    area = map_allocation(addr, size, capacity)
    records, virtual = [], []
    for at in range(40, len(raw), stride):
        kind, start, va, pages, flags = struct.unpack_from('<I4xQQQQ', raw, at)
        end = start + pages * 4096
        runtime = kind in (5, 6)
        require(kind in (0, *GENERAL, 5, 6, 9) and not start % 4096 and pages and
                b.DRAM[0] <= start < end <= b.DRAM[1], 'Unexpected descriptor geometry')
        require(flags in ((0, 9) if not kind else (9 | RUN,) if runtime else (9,)),
                'Unexpected memory attributes')
        if runtime:
            require(va and not (start | end | va) % 65536 and va + end - start <= 1 << 64,
                    'Runtime alignment error')
            virtual.append((va, va + end - start))
        else:
            require(not va, 'Unexpected virtual address')
        records.append(('E', kind, (start, end), flags))

    lk.disjoint(virtual)
    lk.disjoint(select(records, 'E'))
    same(select(records, 'E', ids=[0], flags=0), HIDDEN, 'LK buffers and SSMR')
    same(select(records, 'E', ids=[0], flags=9), types.FIXED, 'fixed reservations')
    same(select(records, 'E', ids=(*GENERAL, 5, 6, 9)), types.SLOT, 'SLOT')
    general = select(records, 'E', ids=GENERAL)
    acpi = select(records, 'E', ids=[9])
    root, = (a for a, e in acpi if e-a == 4096)
    both = lk.merge_ranges(types.SLOT + types.FIXED)
    full = lk.merge_ranges([((a+65535) & ~65535, e & ~65535)
                            for a, e in lk.merge_ranges(general) if ((a+65535) & ~65535) < (e & ~65535)])
    same(acpi, [(root, root+4096), *area], 'ACPI and map')
    require(all(not (a | e) % 65536 for a, e in both) and
            not lk.intersect(EXCLUDED, both) and b.KIB(EXCLUDED) == 80 and
            b.KIB(both) == panel['present_kib'], '64 KiB rounding reached a hole')
    require(b.KIB(general) == panel['efi_kib'] and b.KIB(lk.intersect(general, [b.LOW])) == types.LOW and
            b.KIB(select(records, 'E', ids=[5])) == 1152 and
            b.KIB(select(records, 'E', ids=[6])) == 960 and b.KIB(acpi) == 12,
            'Unexpected map charges')
    require(all(b.KIB(lk.intersect(full, [zone])) >= panel[name]
                for zone, name in ((b.LOW, 'low_kib'), (b.HIGH, 'high_kib'))) and
            not lk.subtract(b.TAILS + [b.SLOT], full), 'Too few fully eligible granules')
    require(fingerprint(records) == panel['map_fnv32'], 'EFI fingerprint differs from Linux')
    return dict(key=key, size=size, capacity=capacity, stride=stride, rsdp=hex(root),
                full_granules_kib=b.KIB(full), fixed_kib=b.KIB(types.FIXED),
                hidden_kib=b.KIB(HIDDEN), efi_fnv32=fingerprint(records),
                excluded_rounding_kib=b.KIB(EXCLUDED))


def observe(text):
    """Verify the 4 KiB run-length encoding of CPU data accesses up to reset."""
    head, *body, end = text.splitlines()
    require(re.fullmatch(r'GRAIN(?: (?:0|[1-9][0-9]{0,14})){5}', head) and
            end == 'END' and body and body[0] == '0 0', 'Truncated GRAIN trace')
    reads, writes, mmio, split, invalid = map(int, head.split()[1:])
    require(min(reads, writes, mmio, split) > 0 and split <= reads + writes and not invalid,
            'Unclassified CPU accesses')
    entries = []
    stop = b.KIB(DRAM) // 4
    for line in body:
        require(re.fullmatch(r'(?:0|[1-9a-f][0-9a-f]{0,5}) [0-3]', line), 'Invalid access mask')
        page, flag = (int(v, 16) for v in line.split())
        require(page < stop and (not entries or (page > entries[-1][0] and flag != entries[-1][1])),
                'Invalid access boundary')
        entries.append((page, flag))

    def regions(mask):
        return lk.merge_ranges([(b.DRAM[0]+4096*a, b.DRAM[0]+4096*e)
                                for (a, f), (e, _) in zip(entries, entries[1:]+[(stop, 0)])
                                if f & mask == mask])

    read, written, both = (regions(i) for i in (1, 2, 3))
    same(lk.subtract(read, types.SLOT), FDT_READS, 'non-SLOT reads')
    same(lk.subtract(written, types.SLOT), FRAME, 'non-SLOT writes')
    sweep = lk.disjoint(Geometry('slot').pins + b.TAILS)
    require(b.KIB(sweep) == 730900 and not lk.subtract(sweep, both) and
            not lk.intersect(EXCLUDED, read+written), 'Missing sweep coverage or stray access')
    return dict(loads=reads, stores=writes, mmio=mmio, split=split, invalid=invalid,
                read_kib=b.KIB(read), written_kib=b.KIB(written), both_kib=b.KIB(both),
                swept_pages_read_and_written=b.KIB(sweep)//4,
                fdt_read_kib=b.KIB(FDT_READS), framebuffer_written_kib=b.KIB(FRAME),
                excluded_rounding_touched_kib=0)
