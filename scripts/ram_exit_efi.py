# SPDX-License-Identifier: BSD-2-Clause
"""Memory intervals at Linux EFI application entry, ExitBootServices and arm64 primary entry."""
from collections import Counter
from hashlib import sha256
import struct
import uuid
import zlib

from inspect_lk_memory import disjoint, intersect, parse_fdt, subtract
from inspect_ram_budget import KIB, LOW, HIGH
import ram_virt_checks as rv
from ram_virt_checks import require, same, select

ACPI = '8868e871-e4f1-11d3-bc22-0080c73c8881'
MAT = 'dcfa911d-26eb-469f-a220-38b7dc461220'
INITRD = '5568e427-68fc-4f3d-ac74-ca555231cc68'
BOOTMAP = '800f683f-d08b-423a-a293-965c3c6fe2b4'
MEMRESERVE = '888eb0c6-8ede-4ff5-a8f0-9aee5cb977c2'
DESC = struct.Struct('<IIQQQQQ')
META = struct.Struct('<QQI4xQQ')
PAGE = 4096
RO = 0x20000
XP = 0x4000


def u64(data, offset):
    return struct.unpack_from('<Q', data, offset)[0]


def within(rows, kind, address, size):
    require(size > 0 and not subtract([(address, address + size)], select(rows, 'E', ids=[kind])),
            f'Object outside EFI type {kind}')


def table(data, signature, size):
    require(len(data) == size and size >= 24, 'Bad EFI header size')
    sig, rev, length, crc, reserved = struct.unpack_from('<8sIIII', data)
    require((sig, rev, length, reserved) == (signature, 0x20046, size, 0) and
            crc == zlib.crc32(data[:16] + bytes(4) + data[20:]), 'Invalid EFI table or CRC')


def config(data):
    require(data and not len(data) % 24, 'Invalid configuration table size')
    out = {}
    for guid, address in struct.iter_unpack('<16sQ', data):
        name = str(uuid.UUID(bytes_le=guid))
        require(name not in out and address, 'Unexpected configuration table')
        out[name] = address
    return out


def verify_tables(snapshots, rows, st, services):
    first, before, after, kernel = snapshots
    require(after == kernel and first['bs'] == before['bs'], 'EFI handoff drift')
    for i, stage in enumerate(snapshots):
        system = stage['st'][1]
        table(system, b'IBI SYST', 120)
        require(stage['st'][0] == st and u64(system, 32) == 1 and u64(system, 24),
                'System table or revision changed')
        within(rows, 6, st, 120)
        within(rows, 6, u64(system, 24), 200)
        runtime = stage['rs'][1]
        table(runtime, b'RUNTSERV', 136)
        require(stage['rs'] == first['rs'] and stage['rs'][0] == u64(system, 88), 'Runtime table changed')
        within(rows, 6, stage['rs'][0], len(runtime))
        if i < 2:
            bs, boot = stage['bs']
            table(boot, b'BOOTSERV', 376)
            # The boot services structure is part of the loaded DXE core image.
            within(rows, 3, bs, len(boot))
            require(u64(system, 96) == bs and (u64(boot, 56), u64(boot, 232)) == services,
                    'Unmatched UEFI service target')
            for pc in services:
                within(rows, 3, pc, 4)
        else:
            require(system[40:88] == bytes(48) and not u64(system, 96), 'Live boot services after exit')
        start, entries = stage['cfg']
        require(start == u64(system, 112) and len(entries) == u64(system, 104) * 24,
                'EFI configuration pointer mismatch')
        within(rows, 6, start, len(entries))
        cfg = config(entries)
        require(stage['mat'] == first['mat'] and cfg.get(MAT) == stage['mat'][0], 'Missing memory attributes')
        within(rows, 4, stage['mat'][0], len(stage['mat'][1]))
        if i == 0:
            original = cfg
            require(len(original) == 6 and ACPI in original, 'Unexpected initial configuration')
        else:
            require(len(cfg) == 9 and original.items() <= cfg.items() and
                    cfg.keys() - original.keys() == {INITRD, MEMRESERVE, BOOTMAP},
                    'Unexpected Linux configuration table changes')
    require(before['cfg'] == after['cfg'] and before['st'][1][24:40] == after['st'][1][24:40] and
            before['st'][1][104:] == after['st'][1][104:], 'Unexpected changes to persistent EFI fields')
    return cfg


def entries(data):
    require(data and not len(data) % DESC.size, 'Invalid EFI descriptor stride')
    rows = []
    for kind, pad, base, va, pages, attr, tail in DESC.iter_unpack(data):
        require(not (pad or tail or va or base % PAGE) and 0 < pages <= (1 << 22) and
                rv.b.DRAM[0] <= base < base + pages * PAGE <= rv.b.DRAM[1], 'Invalid physical descriptor')
        rows.append(('E', kind, (base, base + pages * PAGE), attr))
    disjoint(select(rows, 'E'))
    return rows


def check_mat(data, runtime, rows, *, native=False):
    count = 21 if native else 20
    require(len(data) >= 16 and struct.unpack_from('<4I', data) == (2, count, DESC.size, 0)
            and len(data) == 16 + count * DESC.size, 'Unexpected EFI MAT layout')
    mat = entries(data[16:])
    require(all(t in (5, 6) and flags in (rv.RUN | RO, rv.RUN | XP, rv.RUN | RO | XP) and
                (t == 5 or flags == rv.RUN | XP) and (start | end) % 65536 == 0
                for _, t, (start, end), flags in mat), 'Bad runtime subrange')
    # Every subrange must stay inside a single runtime descriptor of its type.
    for _, t, (a, b), _ in mat:
        require(sum(x <= a < b <= z for x, z in select(rows, 'E', ids=[t])) == 1, 'Misplaced MAT interval')
    for kind in (5, 6):
        same(select(mat, 'E', ids=[kind]), select(rows, 'E', ids=[kind]), 'runtime partition')
    calls = [p for p, in struct.iter_unpack('<Q', runtime[24:])]
    code = select(mat, 'E', ids=[5], flags=rv.RUN | RO)
    for pc in calls:
        require(pc % 4 == 0 and not subtract([(pc, pc + 4)], code), 'Runtime entry outside declared code')
    return dict(entries=len(mat), services=len(calls), code_kib=KIB(code),
                data_xp_kib=KIB(select(mat, 'E', flags=rv.RUN | XP)),
                readonly_xp_kib=KIB(select(mat, 'E', flags=rv.RUN | RO | XP)))


def physical(data, start):
    rows = entries(data)
    same(select(rows, 'E'), select(start, 'E'), 'handoff physical coverage')
    require(all(n in (0, 1, 2, 3, 4, 5, 6, 7, 9) and (not n or a == (rv.RUN | 9 if n in (5, 6) else 9))
                for _, n, span, a in rows), 'Wrong map type or attribute')
    same(select(rows, 'E', ids=[0], flags=9), rv.types.FIXED, 'static exclusions')
    same(select(rows, 'E', ids=[0], flags=0), rv.SSMR, 'SSMR exclusion')
    same(select(rows, 'E', ids=[0]), rv.RESERVED, 'all reservations')
    for n in (5, 6):
        require(select(rows, 'E', ids=[n]) == select(start, 'E', ids=[n]), 'Runtime descriptors moved')
    return rows


def changes(a, b):
    totals = Counter()
    for _, x, (s, e), _ in a:
        for _, y, (u, v), _ in b:
            if x != y and s < v and u < e:
                totals[x, y] += (min(e, v) - max(s, u)) // 1024
    return totals


def normalized(data, *, native=False):
    """Only runtime VirtualStart fields may change before exit."""
    expected = bytearray(data)
    count = 0
    for i, (_, kind, (base, _), attr) in enumerate(entries(data)):
        if attr & rv.RUN:
            require(kind in (5, 6), 'Unexpected runtime descriptor')
            struct.pack_into('<Q', expected, i * DESC.size + 16, base)
            count += 1
    require(count == (9 if native else 7), 'Runtime count changed')
    return bytes(expected)


def placement(start):
    original = select(start, 'E', ids=[1])
    require(len(original) == 1, 'Unexpected loader images')
    a, z = original[0]
    base = (a + 65535) & -65536
    return base, a, z


def check_image(header, start, rows, stub, primary, *, native=False):
    pe = struct.unpack_from('<I', header, 60)[0]
    require(pe == 64 and header[pe:pe+6] == b'PE\0\0\x64\xaa' and header[56:60] == b'ARM\x64', 'Bad guest header')
    entry, align, image = [struct.unpack_from('<I', header, pe + off)[0] for off in (40, 56, 80)]
    size = u64(header, 16)
    require(align == 65536 and image == size and entry < size, 'Unexpected ARM64 image size or alignment')
    original = select(start, 'E', ids=[1])
    base, a, z = placement(start)
    require(z - a == size + align and base + size <= z and base + entry == stub, 'EFI entry mismatch')
    copies = subtract(select(rows, 'E', ids=[1]), original)
    branch = struct.unpack_from('<I', header, 4)[0]
    if native and base % (2 << 20) == 0:
        require(not copies, 'Unexpected native image relocation')
        target = base
    else:
        require(len(copies) == 1 and copies[0][1] - copies[0][0] == size and
                copies[0][0] % (2 << 20) == 0, 'Unexpected Linux relocation')
        target = copies[0][0]
    require(branch >> 25 == 10 and target + 4 + 4 * (branch & 0x3ffffff) == primary < target + size,
            'Linux Image entry mismatch')
    same(select(rows, 'E', ids=[1]), original + copies, 'Linux images')
    return dict(pe_allocation_kib=KIB(original), kernel_copy_kib=KIB(copies), kernel_base=hex(target))


def chosen(fdt, st, address, length):
    nodes = parse_fdt(fdt)
    require(nodes.keys() == {'/', '/chosen'} and len(fdt) == int.from_bytes(fdt[4:8], 'big'),
            'Unexpected kernel FDT')
    for name, size, value in (('system-table', 8, st), ('mmap-start', 8, address), ('mmap-size', 4, length),
                              ('mmap-desc-size', 4, DESC.size), ('mmap-desc-ver', 4, 1)):
        require(nodes['/chosen'].get('linux,uefi-' + name) == value.to_bytes(size, 'big'),
                'EFI handoff differs from /chosen')


def reconcile(start, first, final, block, cfg, fdt, initrd, linux, *, native=False):
    rows = physical(final, start)
    interim = physical(first, start)
    if native and placement(start)[0] % (2 << 20):
        # The shifted native PE needs an aligned kernel copy. The first
        # map buffer contributes two pages to BootServicesData.
        second = {(7, 1): 37888, (7, 2): 2432, (7, 9): 8, (2, 4): 8}
        net = {(7, 1): 37888, (7, 2): 2436, (7, 9): 8, (7, 4): 8}
    elif native:
        # Two pages from the first loader buffer become the accepted map.
        second = {(7, 2): 2432, (2, 9): 8}
        net = {(7, 2): 2436, (7, 9): 8}
    else:
        second = {(7, 1): 37888, (7, 2): 2432, (7, 4): 4, (2, 4): 8, (7, 9): 8}
        net = {(7, 1): 37888, (7, 2): 2436, (7, 4): 12, (7, 9): 8}
    require(changes(start, interim) == {(7, 2): 12} and changes(interim, rows) == second and
            changes(start, rows) == net, 'Unexpected memory transitions')
    require(cfg[BOOTMAP] == block and block % PAGE == 24, 'Bad Linux map configuration record')
    within(rows, 2, cfg[INITRD], 16)
    within(rows, 2, cfg[MEMRESERVE], 16)
    rd, size = initrd
    require(rd == fdt + (2 << 20) and rd % 65536 == fdt % 65536 == 0, 'Boot payload alignment')
    data = [(fdt, rd + ((size + 65535) & -65536)), (cfg[INITRD] & -PAGE, (cfg[INITRD] & -PAGE) + PAGE)]
    same(select(rows, 'E', ids=[2]), data if native else data + [rv.DISK], 'loader data')
    acpi = select(start, 'E', ids=[9])
    same(acpi, [(cfg[ACPI], cfg[ACPI] + PAGE)], 'ACPI configuration')
    span = [(block & -PAGE, (block + META.size + len(final) + PAGE - 1) & -PAGE)]
    same(select(rows, 'E', ids=[9]), acpi + span, 'ACPI and accepted map')
    general = select(rows, 'E', ids=[1, 2, 3, 4, 7])
    for name, value in dict(efi_total_kib=KIB(general), efi_low_kib=KIB(intersect(general, [LOW])),
                            efi_high_kib=KIB(intersect(general, [HIGH])), descriptors=len(rows),
                            runtime_records=len(select(rows, 'E', ids=[5, 6])), map_kib=KIB(span),
                            acpi_kib=KIB(acpi + span), runtime_code_kib=KIB(select(rows, 'E', ids=[5])),
                            runtime_data_kib=KIB(select(rows, 'E', ids=[6]))).items():
        require(linux[name] == value, f'Linux and handoff disagree on {name}')
    return dict(conventional_kib=[KIB(select(m, 'E', ids=[7])) for m in (start, interim, rows)],
                descriptors=[len(select(m, 'E')) for m in (start, interim, rows)],
                data_gain_kib=KIB(data), boot_data_gain_kib=net.get((7, 4), 0), map_gain_kib=KIB(span),
                final_by_type_kib={str(i): KIB(select(rows, 'E', ids=[i])) for i in (0, 1, 2, 3, 4, 5, 6, 7, 9)},
                physical_map_sha256=sha256(final).hexdigest()), rows
