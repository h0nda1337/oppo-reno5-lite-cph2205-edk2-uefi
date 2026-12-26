# SPDX-License-Identifier: BSD-2-Clause
"""Independent interval checks on QEMU's copy of the native AUDIT v2 state."""
import re
import struct
from uuid import UUID

import linux_ram_audit as audit
import ram_exit_checks as ex
import ram_exit_efi as e
import ram_virt_checks as rv
import ram_watch_checks as watch
import ram_table_checks as tables
from ram_virt_checks import require
from run_ram_virt import digest

FD = '3f92476a986b54d7e608ad106da15bffbde80e1d8993f9d8dfc422046167010d'
DT = 'e53f9c68a5890b34c1c502f6ce57ff010fe3a1bb1c7364390d12e33b290e933e'
DXE_FDT = [(0x57300000, 0x57301000), (0x57306000, 0x57308000)]
RETURNS = (0x9904, 0xa130, 0xa2d4, 0x8b80, 0x8ef8)
BDS_CODE = '597a65f9e504a6a5591d63d5627d72bb0ebcfac08c3326e14aac6f004ce908e2'
NAMED = UUID('7e6a1bbd-09bd-4c38-8a46-b32955c1d419').bytes_le
MODULE = UUID('f8e21975-0899-4f58-a4be-5525a9c6d77a').bytes_le
MMIO = [(0x0c000000, 0x0c240000), (0x10000000, 0x10002000), (0x10005000, 0x10006000),
        (0x10007000, 0x10008000), (0x11016000, 0x11017000), (0x11240000, 0x11250000),
        (0x11c20000, 0x11c21000)]
START, END = rv.b.DRAM


def row(key, kind, base, size, flags):
    require(START <= base < base + size <= END and not ((base | size) & 4095), 'Invalid physical span')
    return (key, kind, (base, base + size), flags)


def hobs(raw):
    result = []
    pos, limit = 0, len(raw)
    while pos + 8 <= limit:
        kind, length = struct.unpack_from('<HH', raw, pos)
        require(length >= 8 and not length % 8 and length <= limit - pos and
                ((kind == 1) == (pos == 0)) and (pos or length == 56), 'Bad HOB boundary')
        if kind == 0xffff:
            require(pos + 8 == limit and length == 8, 'Surplus HOB data')
            return result
        if kind == 3:
            require(length == 48, 'Bad resource HOB size')
            ident, attr, base, size = struct.unpack_from('<IIQQ', raw, pos + 24)
            result.append(row('H', ident, base, size, attr))
        elif kind == 2:
            guid = raw[pos + 8:pos + 24]
            module = guid == MODULE
            require(length == (72 if module else 48), 'Bad allocation HOB size')
            base, size, ident = struct.unpack_from('<QQI', raw, pos + 24)
            require((ident == 2) == (guid == NAMED), 'Unrecognized pin')
            if module:
                entry, = struct.unpack_from('<Q', raw, pos + 64)
                require(ident == 3 and base <= entry < base + size, 'DXE core entry outside module')
            result.append(row('A', ident, base, size, int(module)))
        pos += length
    raise ValueError('HOB list has no end marker')


def step_entry(line, label, size=None):
    m = re.fullmatch(label + r' ([0-9a-f]{8,9}) ([0-9a-f]+)', line)
    require(m and 2 <= len(m[2]) <= 131072 and not len(m[2]) % 2, f'Invalid {label} record')
    base, blob = int(m[1], 16), bytes.fromhex(m[2])
    require(START <= base < base + len(blob) <= END and (size is None or len(blob) == size),
            f'Bad {label} size or range')
    return base, blob


GCD_TYPES = {
    (0, 0, 0), (1, rv.RUN, 0), (1, 0x8700000000000009, 0),
    (1, 0x8700000000026009, 0), (1, 0x8700000000026009, 8),
    (2, 0x8000000000026009, 8), (2, 0x8000000000026009, 0x4008),
    (2, 0x8000000000026009, 0x20008),
}


def decoded_stages(lines, code, table):
    """The observer saves CPU return values. Cross-check them against each current EFI copy."""
    results = []
    for i in range(1, 6):
        begin = re.fullmatch(rf'start {i} ([0-9a-f]{{8,9}})', next(lines, ''))
        require(begin and int(begin[1], 16) - code == RETURNS[i-1],
                'Missing return site')
        current = next(lines, '')
        gcd, translations = [], []
        cursor = START
        while current.startswith('gcd '):
            m = re.fullmatch(r'gcd ([a-f0-9]{8,9}) ([a-f0-9]{8,9}) ([012]) ([a-f0-9]{1,16}) ([a-f0-9]{1,16})',
                             current)
            require(m and len(gcd) < 4096, 'Bad GCD descriptor')
            base, end, typ, caps, attr = (int(x, 16) for x in m.groups())
            require(base == cursor and (typ, caps, attr) in GCD_TYPES, 'GCD order or attributes')
            gcd.append(row('G', typ, base, end-base, caps))
            cursor, current = end, next(lines, '')
        require(cursor == END, 'Truncated GCD scan')
        cursor = START
        while current.startswith('at '):
            m = re.fullmatch(r'at ([a-f0-9]{8,9}) ([a-f0-9]{8,9}) (68|255|256)', current)
            require(m and i in (1, 5) and len(translations) < 4096, 'Unexpected AT result')
            base, end, attr = int(m[1], 16), int(m[2], 16), int(m[3])
            require(base == cursor, 'Discontinuous translation scan')
            translations.append(row('M', attr, base, end-base, 0))
            cursor, current = end, next(lines, '')
        require(cursor == (END if i in (1, 5) else START), 'Incomplete AT scan')
        address, state = step_entry(current, 'state', 48)
        stage, resources, allocations, count, pages, before, final, acpi, runs = struct.unpack('<7I4xQQ', state)
        require(address == code + 0xd258 and stage == i and pages == (2 if i == 5 else 1)*1572864,
                'Wrong AUDIT receipt')
        address, raw = step_entry(next(lines, ''), 'map')
        require(address == code + 0xeaa8 and len(raw) <= 65536, 'Unknown map buffer')
        maps = e.entries(raw)
        location, raw = step_entry(next(lines, ''), 'hobs')
        records = hobs(raw)
        require(not rv.lk.subtract([(location, location + len(raw))], rv.select(maps, 'E', ids=[4])),
                'HOB list outside its EFI owner')
        require(len(rv.select(records, 'H')) == resources and len(rv.select(records, 'A')) == allocations and
                runs == len(rv.select(maps, 'E', ids=[5, 6])), 'Receipt counts differ from raw entries')
        acpi_bytes, system, vendor = None, None, None
        if i >= 3:
            base, acpi_bytes = step_entry(next(lines, ''), 'acpi', 4096)
            require(acpi == base and rv.select(maps, 'E', ids=[9]) == [(base, base+4096)], 'Unknown ACPI page')
        else:
            require(not acpi, 'Premature ACPI installation')
        if i == 5:
            st, system = step_entry(next(lines, ''), 'system', 120)
            address, vendor = step_entry(next(lines, ''), 'vendor', 200)
            require(st == table and address == struct.unpack_from('<Q', system, 24)[0] and
                    not rv.lk.subtract([(address, address+200)], rv.select(maps, 'E', ids=[6])),
                    'Wrong vendor placement')
        require(count == len(gcd) and next(lines, '') == f'end {i} {len(gcd)}', 'Missing stage end')
        results.append(dict(pc=int(begin[1], 16), records=records, gcd=gcd, at=translations, efi=maps,
                            before=before, final=final, acpi=acpi, acpi_bytes=acpi_bytes, system=system,
                            vendor=vendor, gcd_count=count, runtime=runs))
    require(next(lines, '') == 'done 1 5 5 2 0' and next(lines, None) is None, 'Unexpected observer exit')
    return results


def verify_acpi(page, base):
    """Inspect the one reclaim page. Validate checksums, internal pointers and CPU bindings."""
    require(len(page) == 4096 and base % 4096 == 0 and base > 0xffffffff and
            page[:8] == b'RSD PTR ' and page[15] == 2 and not sum(page[:20]) & 255 and
            not sum(page[:36]) & 255 and struct.unpack_from('<IIQ', page, 16) == (0, 36, base+40),
            'Invalid native RSDP')
    pos = 36
    for tag, at, size in ((b'XSDT', 40, 60), (b'FACP', 104, 276), (b'DSDT', 384, 332),
                          (b'APIC', 720, 708), (b'GTDT', 1432, 96)):
        require(not any(page[pos:at]) and struct.unpack_from('<4sI', page, at) == (tag, size)
                and page[at+10:at+24] == b'OPNATVCPH2205 ' and not sum(page[at:at+size]) & 255,
                'Bad ACPI table, checksum or layout')
        pos = at + size
    require(not any(page[pos:]) and struct.unpack_from('<3Q', page, 76) == (base+104, base+720, base+1432)
            and e.u64(page, 104+140) == base+384 and page[104+40:104+44] == bytes(4)
            and page[104+129:104+131] == b'\x01\x00' and struct.unpack_from('<I', page, 104+112)[0] == 1 << 20,
            'XSDT or PSCI profile mismatch')
    for cpu in range(8):
        gicc = 720 + 44 + 80 * cpu
        at = 384 + 44 + 36 * cpu
        device = (b'\x5b\x82\x22CP0' + bytes([48+cpu]) + b'\x08_HID\x0dACPI0007\0\x08_UID\x0a' +
                  bytes([cpu]) + b'\x08_STA\x0a\x0f')
        require(page[at:at+36] == device and
                struct.unpack_from('<BB6xII4xI', page, gicc) == (11, 80, cpu, 1, 23) and
                struct.unpack_from('<IQQ', page, gicc+56) == (25, 0x0c040000 + cpu*0x20000, cpu << 8),
                'GICC or CPU namespace mismatch')
    require(struct.unpack_from('<BB6xQ4xB', page, 1404) == (12, 24, 0xc000000, 3) and
            struct.unpack_from('<8I', page, 1432+48) == (29, 2, 30, 2, 27, 2, 26, 2), 'GICD or timer mismatch')
    return dict(rsdp=hex(base), bytes=pos, cpus=8, psci='smc', gic_version=3, sha256=digest(page))


def decode(report, level):
    require(len(report) < 4 << 20 and report.endswith('\n') and level == 1, 'Expected a full EL1 trace')
    it = iter(report.splitlines())
    require(next(it, '') == 'boot 1 412fd050 80000000 13000000 30c50838 57300000 0 0 0',
            'Unexpected state at the native entry point')
    require(next(it, '') == f'hash firmware {FD}' and next(it, '') == f'hash dt {DT}',
            'FD or LK image changed before entry')
    m = re.fullmatch(r'module ([0-9a-f]{9}) ([0-9a-f]{9})', next(it, ''))
    require(m and next(it, '') == f'hash code {BDS_CODE}', 'Unrecognized BDS image')
    code, st = (int(x, 16) for x in m.groups())
    require(not code % 4096 and not st % 8, 'Misaligned BDS or system table')
    return code, st, decoded_stages(it, code, st)


def check_stages(code, st, stages, linux):
    shape = rv.Geometry('slot')
    first, end = stages[0], stages[-1]
    require(first['at'] == end['at'], 'AT changed over boot')
    result = dict(sweep_low_kib=shape.low_sweep, sweep_high_kib=shape.high_sweep, maps={})
    for i, stage in enumerate(stages, 1):
        handoff = stage['records'] + stage['gcd'] + first['at']
        coverage = rv.verify_spaces(handoff, shape)
        if i == 1:
            result['coverage'] = coverage
        require(coverage == result['coverage'] and stage['records'] == first['records'] and
                stage['gcd'] == first['gcd'], 'HOB or GCD drift')
        maps = stage['efi']
        # The DXE image spans one EFI code allocation. Permissions are
        # finer grained in the hardware translation tables below.
        e.within(maps, 3, code, 0xeaa8 + 48 * len(maps))
        e.within(maps, 6, st, 120)
        totals = rv.check_efi(maps + stage['records'], i, shape, first['efi'], virtual_disk=False)
        result['maps'][rv.MARKS[i-1]] = totals
        require(stage['before'] == result['maps']['pre_sweep']['conventional_kib'] and
                stage['final'] == (totals['conventional_kib'] if i == 5 else 0), 'Bad free counts')
        if i >= 3:
            require(stage['acpi'] == end['acpi'] and stage['acpi_bytes'] == end['acpi_bytes'],
                    'ACPI data changed after installation')
    result['acpi'] = verify_acpi(end['acpi_bytes'], end['acpi'])
    system = end['system']
    e.table(system, b'IBI SYST', 120)
    require(e.u64(system, 32) == 1 and e.u64(system, 104) == 6 and
            end['vendor'] == 'CPH2205 EDK2 Project'.encode('utf-16-le').ljust(200, b'\0'),
            'Unexpected firmware vendor or revision')
    e.within(end['efi'], 6, e.u64(system, 88), 136)
    e.within(end['efi'], 3, e.u64(system, 96), 376)
    e.within(end['efi'], 6, e.u64(system, 112), 6*24)
    audit.verify_receipt(linux, result, end['efi'])
    return result


def inspect_tables(report, level, code, stages):
    snapshots, stores = tables.records(report)
    first, original = snapshots[0]
    shape = rv.Geometry('slot')
    for i, (regs, frames) in enumerate(snapshots):
        stage = stages[i//2]
        require(regs['pc'] == (stage['pc'] if i % 2 else code + 0x5914) and frames == original and
                all(regs[k] == first[k] for k in tables.NAMES if k not in ('cpsr', 'pc')),
                'Table, call site or register drift')
        leaves, decoded = tables.walk(regs, frames, level)
        require(not rv.lk.subtract([(code+0x1000, code+0xb000)], tables.ranges(leaves, tables.WB, False, False))
                and not rv.lk.subtract([(code+0xd258, code+0xeaa8+len(stage['efi'])*48)],
                                       tables.ranges(leaves, tables.WB, True, True)), 'Bad BDS permissions')
        handoff = stage['records'] + stage['gcd'] + stages[0]['at']
        stats = tables.reconcile(regs, frames, leaves, stage['efi'], handoff, shape, mmio=MMIO,
                                 virtual_disk=False)
        if i == 0:
            initial = stats
        require(stats == initial, 'Translation accounting changed')
    normalized = b''.join(struct.pack('<QQBBB', *leaf) for leaf in leaves)
    return dict(snapshots=len(snapshots), cpu_stores=stores, cpu_table_stores=0,
                normalized_leaves_sha256=digest(normalized), **decoded, **stats)


def analyze(checkpoints, maps, transaction, exit_trace, level, linux, header, *, keep_ranges=False):
    report, _, rows = observe(checkpoints, maps, transaction, exit_trace, level, linux, header, audit.ARCHIVE, 345594)
    if keep_ranges:
        report['physical_ranges'] = describe(rows)
    return report


def describe(rows):
    """Synthetic EFI intervals in the original order, without virtual addresses or payload bytes."""
    return [f'{kind} {start:x} {end:x} {attr:x}' for _, kind, (start, end), attr in rows]


def observe(checkpoints, maps, transaction, exit_trace, level, linux, header, archive, size):
    code, st, stages = decode(checkpoints, level)
    trace = check_stages(code, st, stages, linux)
    reference = {'linux': linux, 'sha256': {'INITRD.GZ': archive}}
    end = stages[-1]
    exit_proof, objects = ex.handoff(exit_trace, end['efi'], level, reference, header,
                                     native=True, archive_size=size)
    require(objects['system'] == (st, end['system']) and objects['acpi'] == end['acpi'] and
            exit_proof['conventional_kib'][0] == end['final'], 'StartImage handoff drift')
    exit_proof.update(firmware_pc='0x40080000', lk_fdt_x0='0x57300000')
    mmu = inspect_tables(maps, level, code, stages)
    activity = watch.check(transaction.splitlines(), True, virtual_disk=False, dxe_fdt=DXE_FDT)
    activity.pop('disk_reads_kib')
    activity.pop('disk_writes_kib')
    activity['dxe_fdt_reads_kib'] = rv.b.KIB(DXE_FDT)
    proof = dict(entry_el=level, code_sha256=BDS_CODE, matched_fd_and_dtb=True, trace=trace, mmu=mmu,
                 traffic=activity, exit_boot_services=exit_proof)
    return proof, end['efi'], objects['rows']
