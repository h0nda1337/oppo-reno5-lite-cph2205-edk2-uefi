# SPDX-License-Identifier: BSD-2-Clause
"""Cross-check pagemap runs from the synthetic guest against TCG in virtual order."""
import re

import inspect_lk_memory as lk
import inspect_ram_budget as b
import ram_load_checks as load
import ram_page_accounting as pa
from ram_virt_checks import Geometry, require, same

FIRST, STOP = (x // pa.PAGE for x in b.DRAM)
MMAP, ANON = 1 << 11, 1 << 12
FLAG_MASK = MMAP | ANON | pa.RESERVED | pa.NOPAGE | (1 << 15) | (1 << 16) | (1 << 22)
HEX = r'(?:0|[1-9a-f][0-9a-f]{0,8})'
PAIR = re.compile(HEX + ' ' + HEX)


def pair(line):
    require(PAIR.fullmatch(line), 'Invalid PFN pair')
    a, c = line.split()
    return int(a, 16), int(c, 16)


def ordered(rows, *, kib=load.KIB):
    """Each pair gives the first frame and length of a maximal ascending run."""
    intervals = []
    for row in rows:
        first, size = pair(row)
        last = first + size
        require(FIRST <= first < last <= STOP, 'PFN run outside the virtual DRAM')
        require(not intervals or intervals[-1][1] != first * pa.PAGE, 'Unmerged PFN run')
        intervals.append((first * pa.PAGE, last * pa.PAGE))
    require(kib in (load.KIB, load.FOUR) and b.KIB(lk.disjoint(intervals)) == kib, 'Expected the whole allocation exactly once')
    return intervals


def flags(rows, baseline):
    """Map the guest's end-exclusive PFNs and masked kernel flags onto disjoint sets."""
    require(0 < len(rows) <= 65536, 'Invalid flag run count')
    start, prior = FIRST, None
    stable = {0: [], pa.RESERVED: [], pa.NOPAGE: []}
    private = []
    for row in rows:
        end, value = pair(row)
        require(start < end <= STOP and not value & ~FLAG_MASK and value != prior,
                'Incomplete, offline or invalid PFN flags')
        state = value & (pa.NOPAGE | pa.RESERVED)
        require((not value & pa.NOPAGE or value == pa.NOPAGE) and state in stable,
                'Conflicting PFN states')
        span = (start * pa.PAGE, end * pa.PAGE)
        stable[state].append(span)
        if value == (MMAP | ANON):
            private.append(span)
        start, prior = end, value
    require(start == STOP, 'Missing flag coverage')
    for key, spans in stable.items():
        same(spans, baseline[key], f'PFN class {key:#x}')
    return private


def snapshot(lines, phase, baseline, host, *, kib=load.KIB):
    start, check, middle, end = (f'MAP{phase}', f'CHECKED {kib // 4}', f'FLAGS{phase}', f'ENDMAP{phase}')
    require(lines and lines[0] == start and lines.count(end) == 1 and
            lines.count(middle) == 1 and check in lines, 'Missing PFN phase')
    a, z = lines.index(middle), lines.index(end)
    require(a >= 2 and a < z and lines[a-1] == check, 'PFN frame count or order')
    if phase in (1, 2):
        require(ordered(lines[1:a-1], kib=kib) == host, 'VA-to-PFN order differs from reference')
    else:
        require(a == 2, 'Unexpected PFN before writing or after unmap')
    private = flags(lines[a+1:z], baseline)
    if phase in (1, 2):
        require(not lk.subtract(host, private), 'Allocated mapping missing ordinary anonymous pages')
    return private, lines[z+1:]


def mapping_snapshots(text, host, total, *, kib=load.KIB):
    """Check every guest snapshot against the supplied ordered reference frames."""
    require(text.endswith('\n') and text.count('\nLOAD ') == 1, 'Missing load information')
    meta, events = text.split('\nLOAD ')
    data = meta + '\n'
    baseline = pa.page_runs(pa.split_report(data)[-1])
    managed = baseline[0]
    require(b.KIB(managed) == total, 'Managed PFNs differ from MemTotal')
    require(not lk.subtract(host, managed), 'Page outside managed memory')
    metadata = ['LOAD ' + events.splitlines()[0]]
    rest = events.splitlines()[1:]
    mapped = []
    for phase, count in enumerate((2, 2, 3, 1)):
        metadata.extend(rest[:count])
        anon, rest = snapshot(rest[count:], phase, baseline, host, kib=kib)
        mapped.append(b.KIB(lk.intersect(host, anon)))
    guest = load.parse_guest(metadata + rest, total, kib=kib)
    return data, guest, mapped


def examine(text, order, transactions, total, *, kib=load.KIB):
    """Return plain load telemetry and an independent physical/virtual comparison."""
    host = ordered(order, kib=kib)
    same(host, load.used_ranges(transactions, kib=kib), 'guest, TCG mapping and physical coverage')
    data, guest, mapped = mapping_snapshots(text, host, total, kib=kib)
    result = dict(virtual_pages_per_snapshot=kib // 4, pagemap_snapshots=4, kpageflags_snapshots=5,
                  flag_pages_per_snapshot=STOP-FIRST, identical_va_to_pfn_passes=2, ordered_runs=len(host),
                  mapped_anonymous_in_tcg_frames_kib=mapped, before_and_after_window_empty=True,
                  stable_page_classes=True)
    return data, guest, result


def breakdown(areas, transactions, *, callers=None, kib=load.KIB):
    """Within the firmware sweep, distinguish kernel reservations and pages picked by the allocator."""
    used = load.used_ranges(transactions, kib=kib)
    pins = dict(zip(load.PINS, [[p] for p in Geometry('slot').pins], strict=True))
    groups = dict(**pins, tails=b.TAILS)
    if kib == load.FOUR:
        groups['fragments'] = load.low_ranges(load.Guard.LIMIT)
    targets = lk.disjoint([s for group in groups.values() for s in group])
    require(b.KIB(targets) == (1027744 if kib == load.FOUR else 730900), 'Wrong firmware lab size')
    groups['total'] = targets
    primary = ['runtime', 'memmap', 'acpi', 'swiotlb', 'code', 'rw', 'orphan']
    out = {}
    for name, group in groups.items():
        def count(spans):
            return b.KIB(lk.intersect(group, spans))
        reserved = {label: size for label in primary if (size := count(areas[label]))}
        rest = lk.intersect(group, areas['other'])
        if rest:
            if callers is None:
                reserved['other'] = b.KIB(rest)
            else:
                reserved.update(caller_pages(rest, callers))
        total, managed, allocation = b.KIB(group), count(areas['managed']), count(used)
        require(total == sum(reserved.values()) + managed and allocation <= managed,
                'Sweep pages not fully explained')
        out[name] = dict(region=total, held=total - managed, owners=reserved, managed=managed,
                         load=allocation, managed_outside_load=managed - allocation)
    return out


def caller_pages(ranges, live):
    """Charge shared pages once, even for several separate early reservations."""
    from ram_virt_memblock import small_owners
    spans = []
    by_name = {}
    for owner, claims in live.items():
        whole = [(a, z) for a, z in claims if not (a | z) % pa.PAGE]
        covered = lk.intersect(ranges, whole)
        if covered:
            spans.extend(covered)
            by_name[owner] = b.KIB(covered)
    small = small_owners(lk.subtract(ranges, lk.disjoint(spans)), live)
    for name, size in small.items():
        by_name[name] = by_name.get(name, 0) + size
    require(sum(by_name.values()) == b.KIB(ranges), 'Unexplained pages after tracing')
    return dict(sorted(by_name.items()))
