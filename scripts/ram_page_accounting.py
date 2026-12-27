# SPDX-License-Identifier: BSD-2-Clause
"""Correlate metadata in one synthetic Linux boot. All intervals are half-open."""
import re

from inspect_lk_memory import disjoint, intersect, merge_ranges as union, subtract
from inspect_ram_budget import KIB, LOW, HIGH
from linux_map_types import FIXED
from ram_virt_checks import DRAM, SSMR, RUN, Geometry, decode, require, same, select

PAGE = 4096
NOPAGE, RESERVED = 1 << 20, 1 << 32
TYPES = ('Reserved', 'Loader Code', 'Loader Data', 'Boot Code', 'Boot Data',
         'Runtime Code', 'Runtime Data', 'Conventional', 'Unusable', 'ACPI Reclaim')
FILES = ('LOG', 'FILE /proc/meminfo', 'FILE /proc/iomem',
         'FILE /sys/kernel/debug/memblock/memory', 'FILE /sys/kernel/debug/memblock/reserved',
         'PFN', 'END 0')


def once(pattern, text):
    matches = re.findall(pattern, text, re.M)
    require(len(matches) == 1, 'Missing or repeated field ' + pattern)
    return matches[0]


def split_report(text):
    names = re.findall(r'^(?:LOG|FILE .*|PFN|END .*)$', text, re.M)
    require(tuple(names) == FILES and text.startswith('LOG\n') and text.endswith('END 0\n'),
            'Incomplete virtual page report')
    return [text.split(first + '\n', 1)[1].split('\n' + second + '\n', 1)[0]
            for first, second in zip(FILES, FILES[1:])]


def round_out(spans):
    return union([(start // PAGE * PAGE, (end + PAGE - 1) // PAGE * PAGE) for start, end in spans])


def blocks(text, *, reservations=False):
    """The saved memblock entries are inclusive and can share a page."""
    out = {'NONE': [], 'NOMAP': []}
    previous = DRAM[0][0]
    for index, raw in enumerate(text.splitlines()):
        row = re.fullmatch(r' *(\d+): 0x([0-9a-f]+)\.\.0x([0-9a-f]+) +0 (NONE|NOMAP)', raw)
        require(row and int(row[1]) == index, 'Invalid memblock entry')
        a, end = int(row[2], 16), int(row[3], 16) + 1
        require(previous <= a < end <= DRAM[0][1], 'Invalid memblock order or extent')
        require(row[4] == 'NONE' if reservations else not (a | end) % PAGE, 'Unexpected memblock flags or size')
        out[row[4]].append((a, end))
        previous = end
    return out


def page_runs(text):
    """Require every 4 KiB PFN in the two simulated ranks, in address order."""
    out = {0: [], RESERVED: [], NOPAGE: []}
    previous, last = DRAM[0][0], None
    for raw in text.splitlines():
        require(re.fullmatch(r'[a-f0-9]+ [a-f0-9]+ [a-f0-9]+', raw), 'Invalid page record')
        a, end, flags = (int(n, 16) for n in raw.split())
        require(a == previous and a < end and end % PAGE == 0 and flags in out and flags != last,
                'Missing, repeated or unknown PFN state')
        out[flags].append((a, end))
        previous, last = end, flags
    require(previous == DRAM[0][1], 'Missing end of second bank')
    return out


def efi_rows(log):
    """Independent parse of the pinned kernel's efi=debug output, after ExitBootServices."""
    def field(name):
        return int(once(r'efi: +MemMap ' + re.escape(name) + r' +: (0x[0-9a-f]+)$', log), 16)

    address, size = field('Address'), field('Size')
    require(field('Desc. Size') == 48 and field('Desc. Version') == 1 and 0 < size <= 65536,
            'Unexpected EFI descriptor format')
    start = 'efi: Processing EFI memory map:\n'
    require(log.count(start) == 1, 'Missing EFI map')
    rows = []
    for line in log.split(start)[1].splitlines():
        if not re.search(r'efi: +0x', line):
            continue
        d = re.search(r'efi: +0x([\da-f]+)-0x([\da-f]+) \[([^|]+)\|([^\]]+)\]$', line)
        require(d and d[3].strip() in TYPES, 'Unknown Linux EFI record')
        n = TYPES.index(d[3].strip())
        flags = tuple(x.strip() for x in d[4].split('|') if x.strip())
        attrs = {('RUN', 'WB', 'UC'): RUN | 9, ('WB', 'UC'): 9, (): 0}
        require(flags in attrs and (n in (5, 6)) == ('RUN' in flags) and (flags or n == 0),
                'Unexpected printed EFI attributes')
        rows.append(('E', n, (int(d[1], 16), int(d[2], 16) + 1), attrs[flags]))
    require(size == 48 * len(rows), 'Unexpected EFI count')
    return address, size, rows


def map_allocation(address, size, capacity=None):
    used = round_out([(address, address + size)])
    require(KIB(used) == 8 and not subtract(used, [HIGH]), 'Unexpected memory map location')
    if capacity is None:
        return used
    # Optional arm64 efi_boot_memmap header. The final map size alone does
    # not include the unused descriptor slots at the end of the allocation.
    require(type(address) is int and address % PAGE == 64 and type(size) is int and size % 48 == 0
            and type(capacity) is int and 0 < size <= capacity <= 3 * PAGE - 64
            and capacity % 48 == 0, 'Invalid map capacity')
    allocated = round_out([(address - 40, address + capacity)])
    require(not subtract(allocated, [HIGH]), 'Map allocation outside high memory')
    return allocated


def efi_map(log, shape, pre_start, *, capacity=None):
    address, size, rows = efi_rows(log)
    same(select(rows, 'E'), shape.covered, 'Linux EFI map')
    same(select(rows, 'E', ids=[0], flags=9), FIXED, 'Linux fixed reservations')
    same(select(rows, 'E', ids=[0], flags=0), SSMR, 'Linux SSMR')
    for n in (5, 6):
        same(select(rows, 'E', ids=[n]), select(pre_start, 'E', ids=[n]), 'runtime lifetime')
    runtime = select(rows, 'E', ids=[5, 6])
    acpi = select(pre_start, 'E', ids=[9])
    memmap = map_allocation(address, size, capacity)
    acpi_root = int(once(r'efi: ACPI 2\.0=(0x[0-9a-f]+)', log), 16)
    same(round_out([(acpi_root, acpi_root + 1)]), acpi, 'installed ACPI')
    same(select(rows, 'E', ids=[9]), disjoint(acpi + memmap), 'ACPI reclaim and map buffer')
    general = select(rows, 'E', ids=[1, 2, 3, 4, 7])
    same(general + runtime + acpi + memmap, shape.system, 'EFI system RAM')
    return general, runtime, acpi, memmap, dict(descriptors=len(rows), map_bytes=size,
                                                map_pages_kib=KIB(memmap), general_kib=KIB(general),
                                                low_kib=KIB(intersect(general, [LOW])),
                                                high_kib=KIB(intersect(general, [HIGH])),
                                                runtime_kib=KIB(runtime), tables_kib=KIB(acpi))


def linux_counts(log, info, length, *, expected_cma=65536):
    available, present, boot, cma = map(int, once(
        r'Memory: (\d+)K/(\d+)K available \([^\n]+, (\d+)K reserved, (\d+)K cma-reserved\)$', log))
    mem = int(once(r'^MemTotal: +(\d+) kB$', info))
    rd = int(once(r'Freeing initrd memory: (\d+)K$', log))
    init = int(once(r'Freeing unused kernel memory: (\d+)K$', log))
    # The first numerator is nr_free_pages(), not totalram_pages().
    require(0 < available <= present - boot - cma, 'Impossible early free page count')
    require(present - boot + rd + init == mem, 'Unbalanced final RAM count')
    require(cma == int(once(r'^CmaTotal: +(\d+) kB$', info)) == expected_cma, 'Unexpected CMA')
    require(rd == length // PAGE * 4, 'Unexpected initrd release')
    return dict(present_kib=present, boot_reserved_kib=boot,
                cma_kib=cma, initrd_freed_kib=rd, init_freed_kib=init, memtotal_kib=mem)


def window_count(spans, shift):
    return len({i for a, b in spans for i in range(a >> shift, ((b - 1) >> shift) + 1)})


def category(name, iomem):
    a, last = once(r'^ *([\da-f]+)-([\da-f]+) : Kernel ' + name + '$', iomem)
    return [(int(a, 16), int(last, 16) + 1)]


def inspect(data, uart, mode, length, *, low_windows=None, capacity=None):
    log, info, iomem, mem, rsv, pfn = split_report(data)
    pre_start = decode(uart)[1][5]
    shape = Geometry(mode, low_windows=low_windows)
    general, runtime, acpi, memmap, efi = efi_map(log, shape, pre_start, capacity=capacity)
    counts = linux_counts(log, info, length)
    present, total = counts['present_kib'], counts['memtotal_kib']
    memory = blocks(mem)
    normal, nomap = memory['NONE'], memory['NOMAP']
    raw_reserved = blocks(rsv, reservations=True)['NONE']
    reserved = round_out(raw_reserved)
    same(normal, general + acpi + memmap, 'memblock normal')
    same(nomap, FIXED + runtime, 'memblock NOMAP')
    require(KIB(normal + nomap) == present, 'Mismatch in Linux present pages')

    pfns = page_runs(pfn)
    managed, kept, absent = pfns[0], pfns[RESERVED], pfns[NOPAGE]
    same(intersect(kept, nomap), nomap, 'NOMAP pages')
    outside = intersect(kept, shape.holes)
    same(absent + outside, shape.holes + SSMR, 'PFNs outside present RAM')
    require(not subtract(managed, normal) and KIB(managed) == total, 'PFNs disagree with MemTotal')
    held = intersect(kept, normal)
    same(held + managed, normal, 'normal PFN classification')
    require(present == KIB(nomap + held) + total, 'Present PFN discrepancy')
    require(not subtract(reserved, normal), 'Reservation outside normal memory')

    cma_mib, cma_start = once(r'cma: Reserved (\d+) MiB at (0x[\da-f]+) on node -?\d+', log)
    cma = [(int(cma_start, 16), int(cma_start, 16) + (int(cma_mib) << 20))]
    require(KIB(cma) == counts['cma_kib'], 'CMA size mismatch')
    same(subtract(reserved, held), cma, 'CMA is managed')
    require(not subtract(cma, managed), 'CMA PFN flags')
    orphan = subtract(held, reserved)
    require(KIB(orphan) == (4 if length % PAGE else 0), 'Unexplained PFN outside memblock reservations')
    same(subtract(reserved, cma) + orphan, held, 'memblock and PFNs')
    sw = once(r'software IO TLB: mapped \[mem (0x[\da-f]+)-(0x[\da-f]+)\] \(64MB\)', log)
    swiotlb = [tuple(int(i, 16) for i in sw)]
    require(KIB(swiotlb) == 65536, 'SWIOTLB length')
    code, rw = category('code', iomem), category('data', iomem)
    same(intersect(held, acpi + memmap), acpi + memmap, 'ACPI reclaim still held')
    held_general = intersect(held, general)
    tagged = disjoint(swiotlb + code + rw + orphan)
    same(intersect(held_general, tagged), tagged, 'labelled reservations')
    other = subtract(held_general, tagged)
    require(KIB(general) - total == KIB(held_general) == KIB(tagged) + KIB(other),
            'Mismatch between EFI and final PFNs')
    stats = dict(normal_kib=KIB(normal), nomap_kib=KIB(nomap), reserved_pages_kib=KIB(reserved),
                 cma_managed_kib=KIB(cma), reserved_normal_kib=KIB(held), managed_kib=KIB(managed),
                 reserved_outside_present_kib=KIB(outside), nopage_kib=KIB(absent),
                 regions_128mib=window_count(normal + nomap, 27), normal_windows_2mib=window_count(normal, 21))
    gap = dict(swiotlb_kib=KIB(swiotlb), kernel_code_kib=KIB(code), kernel_data_kib=KIB(rw),
               partial_page_kib=KIB(orphan), other_reserved_kib=KIB(other), total_kib=KIB(held_general))
    return dict(efi=efi, linux=counts, pages=stats, efi_minus_memtotal=gap), dict(
        general=general, reserved=reserved, managed=managed, normal=normal, orphan=orphan, other=other,
        acpi=acpi, memmap=memmap, held=held, log=log, runtime=runtime, swiotlb=swiotlb, code=code, rw=rw)


def pair(edge, slot, padded):
    """Compare the exact admitted addresses, not just differences in totals."""
    e, e_map = edge
    s, s_map = slot
    p, p_map = padded
    for key in ('general', 'normal', 'reserved', 'runtime', 'acpi', 'memmap',
                'code', 'rw', 'swiotlb'):
        same(p_map[key], s_map[key], 'padded ' + key)
    same(p_map['other'], s_map['other'], 'padding secondary costs')
    same(p_map['managed'], s_map['managed'] + s_map['orphan'], 'single padding page')
    require(not p_map['orphan'] and KIB(s_map['orphan']) == 4 and
            p['linux']['boot_reserved_kib'] == s['linux']['boot_reserved_kib'] and
            p['linux']['initrd_freed_kib'] - s['linux']['initrd_freed_kib'] == 4 and
            p['linux']['memtotal_kib'] - s['linux']['memtotal_kib'] == 4, 'Padding control failed')
    new = Geometry('slot').slot
    for key in ('general', 'normal'):
        same(s_map[key], e_map[key] + new, 'slot ' + key)
    for key in ('runtime', 'acpi', 'memmap', 'code', 'rw', 'orphan', 'swiotlb'):
        same(s_map[key], e_map[key], key + ' changed unexpectedly')
    same(intersect(s_map['managed'], new), new, 'new kernel workspace now managed')
    gained = KIB(subtract(s_map['managed'], e_map['managed']))
    lost = KIB(subtract(e_map['managed'], s_map['managed']))
    net = s['linux']['memtotal_kib'] - e['linux']['memtotal_kib']
    cost = s['linux']['boot_reserved_kib'] - e['linux']['boot_reserved_kib']
    windows = s['pages']['normal_windows_2mib'] - e['pages']['normal_windows_2mib']
    require(gained - lost == net == KIB(new) - cost and windows == 18 and
            cost == 72 and net == 36792 and s['pages']['regions_128mib'] == e['pages']['regions_128mib'],
            'Unexpected change between matched EDGE and SLOT boots')
    return dict(new_managed_in_slot_kib=KIB(new), other_new_managed_kib=gained-KIB(new),
                formerly_managed_now_reserved_kib=lost, net_cost_kib=cost, net_gain_kib=net,
                new_windows_2mib=windows, aligned_archive_gain_kib=4)
