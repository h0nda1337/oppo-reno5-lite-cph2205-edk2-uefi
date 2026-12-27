#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Test 18 one-page gaps and 72 named allocation HOBs in virtual SLOT only."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import struct
import tempfile

from inspect_coloros_zones import EVIDENCE, load
import inspect_lk_memory as lk
import inspect_low_owners as owners
from inspect_ram_budget import KIB, MIB
import ram_page_accounting as pages
import ram_virt_checks as ck
from ram_virt_checks import require, same, Geometry
from ram_virt_fixture import low_ranges, make_handoff
from ram_virt_guards import Guard, MIDDLE, PAGE
import run_ram_low_windows as windows
import run_ram_pages as observer
import run_ram_virt as virt
from run_ram_virt import OUT, ROOT

RECORD = EVIDENCE / 'ram-low-guards-2026-12-26.json'
CASES = (MIDDLE, Guard.OPEN, Guard.NEW, Guard.ALL)
CELLS = low_ranges(MIDDLE)
PIECES = low_ranges(Guard.ALL)
GAPS = lk.subtract(CELLS, PIECES)


def coverage(available, requests, *, pieces=None):
    """Compare explicit starts and unions in physical coordinates."""
    pieces = PIECES if pieces is None else pieces
    blocked = lk.subtract(ck.DRAM, available)
    reached = {}
    for request in requests:
        possible = lk.possible_allocations(available, [request.window], request.size, request.alignment)
        count, areas = owners.by_start(request, blocked, pieces)
        same(lk.intersect(possible, pieces), areas, 'request envelope')
        if count:
            reached[owners.LABELS[request.name]] = dict(starts=count, kib=KIB(areas))
    return reached


def check_geometry(tree=None, *, limit=False):
    """Separate a pre-existing client from a new request that obeys the published holes."""
    plan = Guard.LIMIT if limit else Guard.ALL
    cells = low_ranges((0, 31))[1:-1] if limit else CELLS
    pieces = low_ranges(plan) if limit else PIECES
    gaps = lk.subtract(cells, pieces) if limit else GAPS
    n = 29 if limit else 18
    added = 10236 * n
    barriers, requests = windows.layout_inputs(tree)
    same(gaps, [(a + 5 * MIB, a + 5 * MIB + PAGE) for a, _ in cells], 'one-page holes')
    require(len(pieces) == 2 * n and KIB(pieces) == added and KIB(gaps) == 4 * n, 'Unexpected split cells')
    before = lk.subtract(ck.DRAM, barriers)
    masks = lk.subtract([windows.BLOCK], pieces)
    allowed = lk.subtract(before, masks + ck.SSMR)
    prior = coverage(before, requests, pieces=pieces)
    require(set(prior) == {'SSPM', 'ADSP', 'SSMR'} and all(v['kib'] == added for v in prior.values()),
            'Do not infer prior inactivity from later placement')
    system = Geometry('slot', low_windows=plan).system
    later = coverage(allowed, requests, pieces=pieces)
    require(not later and not coverage(system, requests, pieces=pieces), 'Request can touch a piece')
    full = coverage(lk.merge_ranges(allowed + gaps), requests, pieces=pieces)
    require(full == {'SSPM': dict(starts=80 * n, kib=added)}, 'Unexpected continuous placement')
    sspm, = [r for r in requests if r.name == lk.SSPM_NAME]
    for i, gap in enumerate(gaps):
        available = lk.merge_ranges(allowed + [gap])
        reachable = lk.possible_allocations(available, [sspm.window], sspm.size, sspm.alignment)
        same(lk.intersect(reachable, pieces), pieces[2*i:2*i+2], 'restored pair')
        require(coverage(available, [sspm], pieces=pieces) == {'SSPM': dict(starts=80, kib=10236)}, 'Hole control')
    return dict(first=hex(cells[0][0]), end_exclusive=hex(cells[-1][1]), cells=len(cells),
                fragments=len(pieces), added_kib=KIB(pieces), missing_pages=len(gaps),
                possible_before=prior, possible_after=later, all_holes_restored=full,
                single_hole_tests=len(gaps), starts_per_restored_hole=80)


def header(data, address, size):
    """Pinned arm64 Linux efi_boot_memmap. Skip the map key, keep only size and capacity."""
    require(len(data) == 40, 'Truncated map header')
    used, stride, version, capacity = struct.unpack('<QQI12xQ', data)
    require(used == size and stride == 48 and version == 1 and used % 48 == 0 and used > 0
            and capacity - used == 35 * stride, 'Disagreement with efi=debug')
    pages.map_allocation(address, size, capacity)
    return capacity


def read_capacity(sock, local, display):
    """Inspect just 40 bytes inside a known virtual ACPI reclaim allocation."""
    address, size, rows = pages.efi_rows(pages.split_report(display)[0])
    require(address in (0x1bfff8040, 0x1bfff9040), 'Unexpected virtual map base')
    field = [(address - 40, address)]
    require(not lk.subtract(field, ck.select(rows, 'E', ids=[9])), 'Map header outside ACPI reclaim')
    path = local / 'map-header'
    reply = virt.qmp_command(sock, 'pmemsave', val=address - 40, size=40, filename=str(path))
    require('return' in reply, 'Missing virtual map header')
    return display, header(path.read_bytes(), address, size)


def boot(work, kernel, payload, which):
    def watch(guest, local):
        return virt.wait_payload(guest, local, observer.ADDRESS, observer.SIZE, observer.decode_frame,
                                 observe_map=read_capacity)

    expected = observer.stage_media(work, kernel, 'slot', payload)
    (data, capacity), uart, hashes = virt.boot_guest(work, 'slot', expected, watch, low_windows=which)
    return analyze(data, uart, len(payload), which, capacity), hashes


def analyze(data, uart, length, which, capacity):
    require(which in (MIDDLE, Guard.ALL, Guard.LIMIT), 'Unexpected boot')
    trace = ck.check_trace(uart, 'slot', low_windows=which)
    stats, areas = pages.inspect(data, uart, 'slot', length, low_windows=which, capacity=capacity)
    rows = ck.decode(uart)[1][2]
    pins = ck.select(rows, 'A', ids=[2])
    added = low_ranges(which)
    counts = windows.verify_pages(added, areas['managed'], stats['linux'], 1421288, 4024256)
    # Check each hole in both the firmware tables and the kernel's page classification.
    holes = lk.subtract(low_ranges((0, 31))[1:-1], added) if which == Guard.LIMIT else GAPS
    gaps = [] if which == MIDDLE else holes
    for label, intervals in (('GCD', ck.select(rows, 'G', ids=[0], flags=0)),
                             ('translation', ck.select(rows, 'M', ids=[256])),
                             ('reserved PFN', pages.page_runs(pages.split_report(data)[-1])[pages.RESERVED])):
        same(lk.intersect(holes, intervals), gaps, label)
    require(not lk.intersect(areas['normal'], gaps), 'A withheld page is in memblock normal RAM')
    row = dict(**counts, pin_count=len(pins), pinned_kib=KIB(pins), map_capacity_bytes=capacity,
               verified_kib=trace['sweep_low_kib'] + trace['sweep_high_kib'],
               excluded_pages=len(gaps), **stats)
    return row, areas


def compare(whole, split):
    """Compare sets because higher allocations can move even if their size stays fixed."""
    for key in ('runtime', 'swiotlb', 'code', 'rw'):
        same(whole[key], split[key], key)
    same(whole['normal'], split['normal'] + GAPS, 'normal RAM change')
    require(KIB(whole['acpi']) == KIB(split['acpi']) == 4, 'Unexpected table allocation')
    same(whole['general'] + whole['memmap'] + whole['acpi'],
         split['general'] + split['memmap'] + split['acpi'] + GAPS, 'EFI RAM and ACPI change')
    require(not lk.subtract(whole['memmap'], split['memmap']), 'The map is not an extension')
    same(lk.intersect(whole['managed'], GAPS), GAPS, 'previously managed holes')
    lost = lk.subtract(whole['managed'], split['managed'])
    gained = lk.subtract(split['managed'], whole['managed'])
    same(lk.intersect(lost, CELLS), GAPS, 'holes within cells')
    return dict(formerly_managed_kib=KIB(lost), newly_managed_kib=KIB(gained),
                moved_acpi_root_kib=KIB(lk.subtract(whole['acpi'], split['acpi'])),
                map_growth_kib=KIB(lk.subtract(split['memmap'], whole['memmap'])),
                net_loss_kib=KIB(lost) - KIB(gained))


def check_boot(row, split):
    added = KIB(PIECES if split else CELLS)
    efi, kernel, pfns = row['efi'], row['linux'], row['pages']
    windows.check_row(row, 4024256, added)
    n = 18 if split else 0
    extra = 4 if split else 0
    require(row['verified_kib'] == (915148 if split else 730900) and row['excluded_pages'] == n and
            row['pin_count'] == (72 if split else 5) and row['pinned_kib'] == (915148 if split else 413460),
            'Unexpected sweep or pin set')
    require(efi['descriptors'] == (138 if split else 125) and efi['map_bytes'] == efi['descriptors'] * 48
            and row['map_capacity_bytes'] == efi['map_bytes'] + 35 * 48
            and efi['map_pages_kib'] == ((64 + row['map_capacity_bytes'] + PAGE - 1) // PAGE) * 4 == 8 + extra,
            'Inconsistent final EFI map')
    require(efi['general_kib'] == efi['low_kib'] + efi['high_kib'] and
            efi['low_kib'] == 1486824 + added and efi['high_kib'] == 2734000 - extra and
            efi['runtime_kib'] == 2112 and efi['tables_kib'] == 4, 'EFI accounting mismatch')
    total = kernel['memtotal_kib']
    require(total == row['memtotal_kib'] == pfns['managed_kib'] > windows.FOUR_GIB and
            kernel['present_kib'] == windows.SLOT.present + added == pfns['normal_kib'] + pfns['nomap_kib']
            and kernel['boot_reserved_kib'] == 350144 + extra and kernel['initrd_freed_kib'] == 292
            and kernel['init_freed_kib'] == 3136 and kernel['cma_kib'] == 65536 and
            total == kernel['present_kib'] - kernel['boot_reserved_kib'] + 292 + 3136, 'Linux count mismatch')
    require(pfns['nomap_kib'] == 139532 and pfns['normal_kib'] - total == pfns['reserved_normal_kib']
            == pfns['reserved_pages_kib'] - pfns['cma_managed_kib'] == 207184 + extra
            and pfns['cma_managed_kib'] == 65536 and pfns['reserved_outside_present_kib'] == 10064 + 4 * n
            and pfns['nopage_kib'] == 1736704 and pfns['regions_128mib'] == 41
            and pfns['normal_windows_2mib'] == 2156, 'Unexpected Linux page classification')
    gap = row['efi_minus_memtotal']
    require(gap['total_kib'] == efi['general_kib'] - total == 207172 and gap['swiotlb_kib'] == 65536
            and gap['partial_page_kib'] == 0 and sum(v for k, v in gap.items() if k != 'total_kib') == 207172,
            'Unexpected cost beyond the EFI map')


def report(layout, inputs, stops, whole, split, changes):
    reference = load(windows.RECORD)['efi']
    control = reference['rows'][windows.name(MIDDLE)]
    require(set(inputs) == {'whole', 'open', 'new', 'all'} and set(stops) == {'open', 'new'},
            'Missing a case')
    for key, hashes in inputs.items():
        require(set(hashes) == {'synthetic_fdt', 'qemu_only_fd', 'LINUX.EFI', 'INITRD.GZ'} and
                all(map(windows.digest_ok, hashes.values())) and
                hashes['LINUX.EFI'] == reference['kernel_sha256'] and
                hashes['INITRD.GZ'] == reference['initrd_sha256'], 'Unexpected EFI inputs')
        if key == 'whole':
            require(hashes['synthetic_fdt'] == control['dtb_sha256'], 'Changed reference tree')
        else:
            require(hashes['synthetic_fdt'] == inputs['all']['synthetic_fdt'] != control['dtb_sha256'],
                    'Each guard requires the very same handoff')
    require(len({v['qemu_only_fd'] for v in inputs.values()}) == 4, 'Repeated virtual build')
    for key, stop in stops.items():
        require(stop['linux_started'] is False, 'A refusal cannot start Linux')
        require(stop == dict(reason='high sweep coverage', occupied_kib=4, efi_type=4, address='0xaffff000',
                             verified_kib=0, linux_started=False, pin_count=5 if key == 'open' else 41,
                             requested_kib=730900 if key == 'open' else 915148), 'Unexpected refusal')
    check_boot(whole, False)
    check_boot(split, True)
    require(all(whole[k] == control[k] for k in ('memtotal_kib', 'low_kib', 'cost_kib', 'margin_kib')) and
            whole['efi_minus_memtotal'] == split['efi_minus_memtotal'], 'Changed measurements')
    delta = whole['memtotal_kib'] - split['memtotal_kib']
    require(changes['formerly_managed_kib'] - changes['newly_managed_kib'] == changes['net_loss_kib']
            and changes['net_loss_kib'] == delta == KIB(GAPS) + changes['map_growth_kib'] == 76 and
            changes['moved_acpi_root_kib'] == changes['map_growth_kib'] == 4 and
            changes['formerly_managed_kib'] == 88 and changes['newly_managed_kib'] == 12, 'Page delta')
    return dict(scope='QEMU virt only. One online CPU. Four guest resets including two pre-Linux stops.',
                limits='Future allocations must obey all holes. No inference about prior users or DMA. '
                       'No new physical ranges authorized.',
                geometry=layout, inputs=inputs, stops=stops, whole=whole, split=split, changes=changes)


def run(kernel, jobs):
    require(ROOT in OUT.resolve().parents and jobs in (1, 2), 'Invalid build root or job count')
    OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=OUT, prefix='guards-') as temp:
        work = Path(temp)
        layout = check_geometry(lk.parse_fdt(make_handoff(work)))
        payload = observer.build_archive(work)[1]
        require(len(payload) == windows.padded_reference()['initrd_bytes'], 'Changed virtual observer size')

        def simulate(which):
            with tempfile.TemporaryDirectory(dir=work) as folder:
                if which in (Guard.OPEN, Guard.NEW):
                    row, hashes = windows.capture_decline(Path(folder), kernel, payload, which)
                    shape = Geometry('slot', low_windows=which)
                    row.update(pin_count=len(shape.pins), requested_kib=shape.low_sweep + shape.high_sweep)
                    return row, hashes
                return boot(Path(folder), kernel, payload, which)

        with ThreadPoolExecutor(max_workers=jobs) as pool:
            runs = dict(zip(('whole', 'open', 'new', 'all'), pool.map(simulate, CASES)))
    inputs = {k: v[1] for k, v in runs.items()}
    stops = {k: runs[k][0] for k in ('open', 'new')}
    whole, first = runs['whole'][0]
    split, second = runs['all'][0]
    return report(layout, inputs, stops, whole, split, compare(first, second))


def verify(known, *, published=True):
    if published:
        require(known['inputs']['whole']['qemu_only_fd'] == load(windows.RECORD)['efi']['qemu_only_fd_sha256'],
                'Different published reference FD')
    result = report(check_geometry(), *(known[k] for k in ('inputs', 'stops', 'whole', 'split', 'changes')))
    require(json.dumps(result, sort_keys=True) == json.dumps(known, sort_keys=True),
            'Published control mismatch')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path, nargs='?')
    parser.add_argument('--jobs', type=int, choices=(1, 2), default=1)
    parser.add_argument('--verify', action='store_true', help='check the published arithmetic offline')
    args = parser.parse_args()
    if args.verify == bool(args.kernel):
        parser.error('Supply a pinned kernel path or --verify')
    if args.verify:
        known = load(RECORD)
        verify(known)
        print(json.dumps(known['changes'], indent=2))
    else:
        print(json.dumps(run(args.kernel, args.jobs), indent=2))
