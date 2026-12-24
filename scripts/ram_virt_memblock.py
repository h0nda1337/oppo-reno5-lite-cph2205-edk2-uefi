# SPDX-License-Identifier: BSD-2-Clause
"""Replay the synthetic kernel's early console, tracking byte claims before rounding."""
from collections import Counter, defaultdict
import re

import ram_page_accounting as pa
from inspect_lk_memory import subtract, disjoint, intersect, merge_ranges as union
from inspect_ram_budget import KIB
from ram_virt_checks import DRAM, require, same

REQUEST = re.compile(r'memblock_(?:phys_alloc_range|alloc_\w+): (\d+) bytes '
                     r'align=(0x[\da-f]+) .* (\w+)\+0x[\da-f]+/0x[\da-f]+')
CHANGE = re.compile(r'memblock_(reserve|phys_free): \[(0x[\da-f]+)-(0x[\da-f]+)\] '
                    r'(\w+)\+0x[\da-f]+/0x[\da-f]+')
PAGE = pa.PAGE


def split_uart(uart):
    split = [i for i, line in enumerate(uart) if re.match(r'^\[ *[\d.]+\] Booting Linux on physical CPU ', line)]
    require(len(split) == 1 and split[0] and uart[split[0]-1] == 'END', 'Incomplete virtual DXE handoff')
    dxe, kernel = uart[:split[0]], uart[split[0]:]
    messages = [re.sub(r'^\[ *[\d.]+\] ', '', line) for line in kernel]
    require(any(t.startswith('earlycon: pl11 at MMIO 0x0000000009000000 ') for t in messages) and
            any(t.startswith('Kernel command line: ') and ' memblock=debug ' in t for t in messages) and
            any(t.startswith('Run /init as init process') for t in messages), 'Incomplete PL011 trace')
    return dxe, messages


def initial_record(messages):
    """Find the claim visible in the first dump before an allocation caller was logged."""
    until = next((i for i, t in enumerate(messages) if t.startswith('memblock_remove:')), 0)
    log = '\n'.join(messages[:until])
    total = int(pa.once(r'^ memory size = 0x0+ reserved size = (0x[\da-f]+)$', log), 16)
    count = int(pa.once(r'^ reserved.cnt  = (0x[\da-f]+)$', log), 16)
    items = re.findall(r'^ reserved\[(0x[\da-f]+)\]\s+\[(0x[\da-f]+)-(0x[\da-f]+)\], '
                       r'(0x[\da-f]+) bytes flags: 0x0$', log, re.M)
    require(count == len(items) == 3, 'Missing initial reservations')
    entries = []
    for i, fields in enumerate(items):
        index, a, last, size = (int(n, 16) for n in fields)
        require(index == i and last+1 == a+size and size, 'Malformed initial claim')
        entries.append((a, last+1))
    known = [CHANGE.fullmatch(t) for t in messages[:until] if t.startswith('memblock_reserve:')]
    require(len(known) == 2 and all(known) and
            {m[4] for m in known} == {'efi_memattr_init', 'efi_config_parse_tables'}, 'Missing EFI setup')
    spans = [(int(m[2], 16), int(m[3], 16)+1) for m in known]
    unknown = subtract(disjoint(entries), spans)
    require(total == sum(y-x for x, y in entries) and len(unknown) == 1 and
            0 < unknown[0][1]-unknown[0][0] < PAGE and not subtract(spans, entries),
            'Initial claim size or coverage')
    return unknown


def replay(messages, memmap):
    """Match immediate allocations only. Two unlabelled calls stay unlabelled here."""
    live = defaultdict(list)
    live['initial'] = initial_record(messages)
    releases = defaultdict(list)
    counts = Counter()
    pending = None
    duplicate = 0
    for line in messages:
        request = REQUEST.fullmatch(line)
        change = CHANGE.fullmatch(line)
        if request:
            require(not pending, 'Back-to-back allocation requests')
            pending = int(request[1]), int(request[2], 16), request[3]
            continue
        if not change:
            require(not pending and not re.match(r'memblock_(reserve|phys_free|.*alloc\w*):', line),
                    'Incomplete or invalid reservation record')
            continue
        op, a, last, caller = change.groups()
        start, end = int(a, 16), int(last, 16) + 1
        require(DRAM[0][0] <= start <= end <= DRAM[0][1], 'Reservation outside DRAM')
        part = [(start, end)]
        counts[op] += 1
        if op == 'phys_free':
            require(not pending, 'Free immediately after request')
            if start == end:
                require(caller == 'pcpu_embed_first_chunk', 'Unexpected empty release')
                counts['zero_free'] += 1
                continue
            released = 0
            for owner, regions in live.items():
                released += sum(y-x for x, y in intersect(regions, part))
                live[owner] = subtract(regions, part)
            require(released == end-start, 'Release did not match active reservation')
            releases[caller].extend(part)
            continue
        require(start < end, 'Empty reserve')
        if pending:
            length, align, src = pending
            require(caller == 'memblock_alloc_range_nid' and end-start == length and
                    align and not (align & (align-1)) and start % align == 0, 'Request/reserve mismatch')
            if src == 'early_pgtable_alloc':
                require(length == align == PAGE, 'Wrong early page table size')
            caller = src
            counts['paired'] += 1
            pending = None
        elif caller == 'memblock_alloc_range_nid':
            counts['unlabelled'] += 1
        if caller == 'efi_init':
            require(part == memmap and part[0] in live['reserve_regions'] and not duplicate,
                    'Unexpected EFI memory map repetition')
            duplicate += 1
            continue
        live[caller].append((start, end))
    require(not pending and duplicate == 1 and counts['unlabelled'] == 2 and
            counts['phys_free'] == 12 and counts['zero_free'] == 8, 'Incomplete memblock timeline')
    # Only the EFI memory-map claim above may be a duplicated *live* range.
    active = disjoint([part for spans in live.values() for part in spans])
    return live, active, releases, counts


def small_owners(remainder, live):
    """Count a page once even if it contains several tiny allocations."""
    spans = [(x, y, caller) for caller, parts in live.items() for x, y in parts]
    sizes = Counter()
    require(KIB(remainder) <= 1024, 'Too many unexplained pages')
    for start, end in remainder:
        for p in range(start, end, PAGE):
            names = sorted({caller for x, y, caller in spans if y > p and x < p+PAGE})
            require(names, 'No reservation intersects held page')
            sizes[' + '.join(names)] += 4
    return dict(sorted(sizes.items()))


def compare(data, uart, mode, length, reference):
    from ram_virt_checks import check_trace
    dxe, rows = split_uart(uart)
    check_trace(dxe, mode)
    # The early console retains records that have already left the kernel ring.
    # File/PFN records must come from the *same* guest.
    pa.split_report(data)
    text = 'LOG\n' + '\n'.join(rows) + '\nFILE /proc/meminfo' + data.split('FILE /proc/meminfo')[1]
    result, areas = pa.inspect(text, dxe, mode, length)
    expected, control = reference
    require(result == expected, 'Instrumentation changed guest counters')
    for label in ('managed', 'normal', 'reserved', 'general', 'runtime', 'memmap', 'acpi', 'orphan',
                  'swiotlb', 'code', 'rw'):
        same(areas[label], control[label], 'trace and control ' + label)
    live, active, releases, counts = replay(rows, areas['memmap'])
    raw = pa.blocks(pa.split_report(data)[4], reservations=True)['NONE']
    require(union(active) == union(raw), 'Replayed byte claims differ from debugfs memblock')
    same(pa.round_out(active), areas['reserved'], 'rounded byte claims')
    same(live['arm64_memblock_init'], areas['code'] + areas['rw'], 'kernel stays after init')
    same(live['reserve_regions'], areas['acpi'] + areas['memmap'], 'EFI table and memory map')
    require(KIB(releases['free_initmem']) == result['linux']['init_freed_kib'], 'Kernel init release')
    rd = releases['free_initrd_mem']
    require(len(rd) == 1 and rd[0][0] % PAGE == 0 and (rd[0][1]-rd[0][0]) == (length+PAGE-1)//PAGE*PAGE,
            'Unexpected initrd allocation')
    same([(rd[0][1]-PAGE, rd[0][1])], areas['orphan'], 'last partial initrd page')
    sw = [r for r in live['swiotlb_init_remap'] if not ((r[0] | r[1]) % PAGE)]
    require(len(sw) == 2 and not subtract(areas['swiotlb'], sw), 'Missing SWIOTLB')
    sections = result['pages']['regions_128mib']
    require(len(live['memmap_alloc']) == 1 and KIB(live['memmap_alloc']) == sections*2048,
            'Page metadata geometry')
    costs = {
        'sparse_memmap': live['memmap_alloc'], 'early_page_tables': live['early_pgtable_alloc'],
        'system_hashes': live['alloc_large_system_hash'], 'per_cpu': live['pcpu_fc_alloc'],
        'swiotlb_metadata': subtract(sw, areas['swiotlb'])}
    whole = disjoint([r for parts in costs.values() for r in parts])
    other = areas['other']
    require(all(parts for parts in costs.values()), 'Missing kernel reservation class')
    same(intersect(union(whole), other), union(whole), 'attributed whole pages')
    remaining = subtract(other, union(whole))
    small = small_owners(remaining, live)
    by_name = {label: KIB(parts) for label, parts in costs.items()}
    require(sum(by_name.values()) + sum(small.values()) == result['efi_minus_memtotal']['other_reserved_kib'],
            'Page classification not exhaustive')
    return dict(reserve_events=counts['reserve'], paired_requests=counts['paired'],
                no_request_label=counts['unlabelled'], free_events=counts['phys_free'],
                zero_size_frees=counts['zero_free'], repeated_map_claims=1,
                initial_unlabelled_bytes=live['initial'][0][1]-live['initial'][0][0],
                debugfs_reserved_bytes=sum(y-x for x, y in raw), byte_difference=0,
                page_totals_kib=by_name, small_and_shared_kib=small)
