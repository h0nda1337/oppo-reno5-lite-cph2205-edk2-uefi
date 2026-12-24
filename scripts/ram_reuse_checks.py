# SPDX-License-Identifier: BSD-2-Clause
"""Track the transition from EFI allocations to Linux PFNs within one virtual boot."""
import re

from inspect_lk_memory import disjoint, intersect, subtract
from inspect_ram_budget import DRAM, HIGH, INITIAL, LOW, KIB, TAILS
import ram_load_checks as load
import ram_page_accounting as pa
import ram_virt_checks as rv
from ram_virt_checks import require, same, select

FIRST, STOP = DRAM
PAGE = pa.PAGE
PAGES = (STOP - FIRST) // PAGE


def accesses(text):
    """Expand the end-exclusive PFN runs into one byte of data-access flags per page."""
    require(0 < len(text) < 16 << 20 and text.endswith('\nend\n'), 'Truncated RAM coverage')
    lines = iter(text.splitlines())
    m = re.fullmatch(r'data(?: ([1-9][0-9]{0,18}|0)){4}', next(lines, ''))
    require(m, 'Missing access totals')
    counts = [int(n) for n in m[0].split()[1:]]
    require(min(counts[:2]) >= 2 * load.WORDS, 'Fewer events than observed user accesses')
    data = bytearray()
    last = -1
    for line in lines:
        if line == 'end':
            break
        m = re.fullmatch(r'([1-9a-f][a-f0-9]{0,5}) ([0-3])', line)
        require(m, 'Invalid access run')
        end, flags = int(m[1], 16), int(m[2])
        require(len(data) < end <= PAGES and flags != last, 'Missing, duplicate or unmerged access run')
        data.extend(bytes([flags]) * (end - len(data)))
        last = flags
    require(next(lines, None) is None and len(data) == PAGES, 'Expected coverage of both virtual banks')
    return bytes(data), dict(dram_loads=counts[0], dram_stores=counts[1], io_loads=counts[2], io_stores=counts[3])


def coverage(data, spans):
    """Return KiB of pages with no CPU data event, only loads, only stores, or both."""
    totals = [0] * 4
    for start, end in disjoint(spans):
        require(FIRST <= start < end <= STOP and not (start | end) % PAGE, 'Invalid monitored range')
        for flag in range(4):
            totals[flag] += 4 * data.count(flag, (start-FIRST)//PAGE, (end-FIRST)//PAGE)
    require(sum(totals) == KIB(spans), 'Inconsistent page access coverage')
    return totals


def verify_map(log, handoff):
    address, length, rows = pa.efi_rows(log)
    require(handoff['map_address'] == address and handoff['rows'] == rows and length == len(rows) * 48,
            'EFI descriptors differ between the accepted map and the kernel log')
    return rows


def profile(spans, managed, used, data):
    managed_kib = KIB(intersect(spans, managed))
    allocation = KIB(intersect(spans, used))
    idle, read, written, both = coverage(data, spans)
    require(allocation <= min(both, managed_kib), 'Test pages missing from PFN or CPU data coverage')
    return dict(total=KIB(spans), managed=managed_kib, load=allocation,
                read=read+both, written=written+both, both=both, untouched=idle)

def ensure_idle(data, ranges, name):
    require(coverage(data, ranges)[0] == KIB(ranges), 'Unexpected CPU data access to ' + name)


def check_access(data, groups, allocation):
    """Allow ordinary RAM and the virtual framebuffer, including the report area."""
    for name in ('excluded', 'logs', 'ssmr'):
        ensure_idle(data, groups[name], name)
    require(coverage(data, allocation)[3] == load.KIB, 'Missing user page reads or writes')
    display = groups['display']
    active = [(display[0][0], display[0][0] + 4352 * 2400)]
    same(intersect(active, display), active, 'visible display')
    require(coverage(data, active) == [0, 0, 10200, 0], 'Unexpected display writes')
    ensure_idle(data, subtract(display, active), 'unused display pages')
    for name in ('runtime_code', 'runtime_data', 'acpi'):
        require(not any(coverage(data, groups[name])[2:]), 'CPU write in retained runtime or ACPI pages')


def objects(start, rows, handoff, frames, areas):
    """Partition the former EFI payload and link physical table pages across the handoff."""
    pe = select(start, 'E', ids=[1])
    relocated = subtract(select(rows, 'E', ids=[1]), pe)
    rd, size = handoff['archive']
    archive = [(rd, rd + ((size + 65535) & -65536))]
    loaded = [(rd, rd + ((size + PAGE - 1) & -PAGE))]
    fdt = [(handoff['fdt'], rd)]
    other = subtract(select(rows, 'E', ids=[2]), [rv.DISK] + fdt + archive)
    require(KIB(other) == 4 and KIB(fdt) == 2048, 'Payload layout')
    same(fdt + [rv.DISK] + archive + other, select(rows, 'E', ids=[2]), 'loader data split')
    same(intersect(loaded, areas['held']), areas['orphan'], 'partial archive page')
    same(intersect(relocated, areas['held']), areas['code'] + areas['rw'], 'live kernel image')
    tables = [(a, a+PAGE) for a in frames]
    require(len(frames) == 25 and not subtract(tables, select(rows, 'E', ids=[4])),
            'EFI tables no longer boot data at exit')
    low, high = intersect(tables, [LOW]), intersect(tables, [HIGH])
    require(KIB(low) == 88 and KIB(high) == 12, 'Wrong table split')
    same(intersect(tables, areas['managed']), tables, 'reclaimed EFI table pages')
    same(intersect([rv.DISK], areas['managed']), [rv.DISK], 'synthetic medium')
    return dict(pe_image=pe, kernel_copy=relocated, fdt_capacity=fdt, archive_pages=loaded,
                archive_padding=subtract(archive, loaded), loader_pool=other, virtual_disk=[rv.DISK],
                tables_low=low, tables_high=high)


def groups_by_type(rows):
    return dict(reserved=select(rows, 'E', ids=[0]),
                **{name: select(rows, 'E', ids=[kind]) for kind, name in load.EFI.items()},
                runtime_code=select(rows, 'E', ids=[5]), runtime_data=select(rows, 'E', ids=[6]),
                acpi=select(rows, 'E', ids=[9]), outside_efi=rv.Geometry('slot').holes)


def tally(rows, start, handoff, frames, areas, allocation, data):
    general, managed = areas['general'], areas['managed']
    require(not subtract(allocation, managed), 'Allocation outside managed memory')
    by_type = groups_by_type(rows)
    same([span for group in by_type.values() for span in group], [DRAM], 'EFI classes including holes')
    same([span for name in load.EFI.values() for span in by_type[name]], general, 'EFI general pages')
    reserved = dict(excluded=rv.Geometry('slot').absent, ssmr=rv.SSMR, logs=rv.LOGS, display=rv.FRAMEBUFFER)
    same(reserved['excluded'] + rv.LOGS + rv.FRAMEBUFFER, by_type['reserved'] + by_type['outside_efi'],
         'excluded partition')
    check_access(data, {**by_type, **reserved}, allocation)
    payload = objects(start, rows, handoff, frames, areas)

    def summaries(items):
        return {key: profile(value, managed, allocation, data) for key, value in items.items()}

    shape = rv.Geometry('slot')
    windows = dict(firmware=[INITIAL[0]], pool=[INITIAL[1]], tails=TAILS,
                   **{key: [span] for key, span in zip(load.PINS, shape.pins, strict=True)})
    sweep = disjoint(TAILS + shape.pins)
    require(KIB(sweep) == 730900, 'Unexpected DXE sweep')
    same(subtract(sweep, general), areas['memmap'], 'sweep pages retained for EFI map')
    windows['sweep'] = sweep
    categories = summaries(by_type)
    total = profile([DRAM], managed, allocation, data)
    require(all(sum(row[k] for row in categories.values()) == n for k, n in total.items()),
            'Per-type page accounting does not close')
    sums = [profile([span], managed, allocation, data) for _, _, span, _ in rows]
    require(all(sum(item[k] for item in sums) + categories['outside_efi'][k] == n for k, n in total.items()),
            'Per-descriptor accounting does not close')
    banks = summaries(dict(below_4g=[LOW], above_4g=[HIGH]))
    require(all(sum(b[k] for b in banks.values()) == n for k, n in total.items()),
            'DRAM bands overlap or leave a gap')
    return dict(all_dram=total, banks=banks, by_type=categories, payload=summaries(payload),
                firmware=summaries(windows),
                restrictions=summaries(reserved), descriptors=len(sums),
                descriptors_used=sum(bool(item['load']) for item in sums))


def reservations(live, released, rows, start, handoff, frames, areas):
    """Resolve early Linux consumers separately from the anonymous memory workload."""
    from ram_pfn_checks import caller_pages

    groups = {name: select(rows, 'E', ids=[kind]) for kind, name in load.EFI.items()}
    payload = objects(start, rows, handoff, frames, areas)
    same(intersect(live['memmap_alloc'], payload['pe_image']), payload['pe_image'], 'reused PE allocation')
    same(released['free_initmem'], intersect(payload['kernel_copy'], areas['managed']), 'released init code')
    same(released['free_initrd_mem'], payload['archive_pages'], 'released archive extent')
    require(KIB(intersect(live['early_pgtable_alloc'], payload['fdt_capacity'])) == 2044,
            'FDT memory not accounted for')

    def classify(group):
        kept = intersect(group, areas['held'])
        owners = {}
        for key in ('code', 'rw', 'orphan', 'swiotlb'):
            n = KIB(intersect(kept, areas[key]))
            if n:
                owners[key] = n
        rest = intersect(kept, areas['other'])
        if rest:
            owners.update(caller_pages(rest, live))
        require(sum(owners.values()) + KIB(intersect(group, areas['managed'])) == KIB(group),
                'Unassigned EFI pages')
        return owners

    totals = {name: classify(group) for name, group in groups.items()}
    require(sum(sum(obj.values()) for obj in totals.values()) == KIB(areas['general']) - KIB(areas['managed']),
            'Linux gap by EFI type')
    return dict(by_type=totals, payload={key: classify(value) for key, value in payload.items()})
