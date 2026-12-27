#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Bracket four usable GiB in virtual guests, keeping both temporary LK buffers out."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import re
import struct
import tempfile

from inspect_coloros_zones import EVIDENCE, load
import inspect_lk_memory as lk
import inspect_low_owners as owners
from inspect_ram_budget import KIB, LOW, MIB, TAILS, spans
import ram_budget_checks as checks
import ram_budget_shapes as model
import ram_page_accounting as pages
from ram_virt_checks import Geometry, require, same
import ram_virt_checks as ck
import ram_virt_direct as direct
import ram_virt_fixture as fixture
from ram_virt_guards import Guard
import run_ram_budget as budget
import run_ram_pages as observer
import run_ram_swiotlb as bounce
import run_ram_virt as virt
from run_ram_virt import OUT, ROOT

FOUR_GIB = 4 << 20
WINDOWS = [(0, 0), *((i, n) for n in (17, 18) for i in range(32 - n)), (0, 31)]
SLOT = model.scenarios()['slot']
BLOCK = (0x57380000, 0x76520000)
RECORD = EVIDENCE / 'ram-low-windows-2026-12-25.json'
PAGES = EVIDENCE / 'linux-ram-pages-2026-12-24.json'
REJECTED = (0, 31)
MATCH = EVIDENCE / 'linux-match-cph2205-2026-12-25.json'
BOUNCE = EVIDENCE / 'ram-swiotlb-2026-12-25.json'


def name(window):
    first, n = window
    return f'{n:02d}-at-{first:02d}'


def layout_inputs(tree=None):
    """Derive intervals from LK and the six request envelopes, independent of the overlay."""
    low = load(EVIDENCE / 'low-owners-2026-12-24.json')
    barriers = spans(low['barriers'])
    require(BLOCK in spans(low['candidates']), 'Missing low candidate')
    if tree is None:
        # Published metadata is enough to repeat the arithmetic without a DT compiler.
        requests = []
        for key, label in owners.LABELS.items():
            row = low['requests'][label]
            requests.append(lk.DynamicRequest(key, row['size_kib'] * 1024, row['alignment_kib'] * 1024,
                                              spans([row['window']])[0]))
    else:
        ranks, free, allocations = lk.lk_layout(tree['/memory'])
        require(BLOCK in free and not lk.intersect([BLOCK], allocations), 'Missing the single LK block')
        fixed = [lk.interval(*struct.unpack('>QQ', node['reg'])) for path, node in tree.items()
                 if path.startswith('/reserved-memory/mblock-') and node.get('no-map') == b'']
        require(sorted(barriers) == sorted(fixed), 'Unexpected fixed no-map set')
        requests = lk.board_requests(tree, ranks)
    coverage = owners.classify(spans(low['candidates']), barriers, requests)
    require(coverage['requests'] == low['requests'], 'Changed request geometry')
    return barriers, requests


def geometry(tree=None):
    barriers, requests = layout_inputs(tree)
    cut = []
    for request in requests:
        if owners.LABELS[request.name] in ('SCP', 'WiFi', 'CONN'):
            cut.extend(owners.by_start(request, barriers, [BLOCK])[1])
    parts = lk.subtract([BLOCK], lk.merge_ranges(cut))
    # Leave the short piece just before the framebuffer out of this experiment.
    windows = [pair for pair in parts if pair[1] - pair[0] == 10 * MIB]
    rest = lk.subtract([BLOCK], windows)
    require(windows == fixture.low_ranges((0, 31)) and not lk.intersect(Geometry('slot').covered, windows)
            and KIB(windows + rest) == 509568, 'Unexpected low windows')
    groups = owners.classify(windows, barriers, requests)
    require(groups['groups'] == [dict(requests=['ADSP', 'SSMR', 'SSPM'], kib=317440, spans=31)]
            and groups['clear_kib'] == 0, 'Review outstanding clients')
    return dict(block=lk.describe([BLOCK])[0], first=hex(windows[0][0]), stride_mib=16, size_mib=10,
                count=len(windows), outside_test_kib=KIB(rest), unclaimed_kib=groups['clear_kib'],
                possible_starts={k: v['starts_touching_low'] for k, v in groups['requests'].items()})


def shape(window):
    extra = fixture.low_ranges(window)
    memory = tuple(lk.merge_ranges(lk.disjoint([*SLOT.memory, *extra])))
    return model.Shape(name(window), memory, 'low')


def verify_pages(intervals, managed, counts, low, total):
    """The new low ranges must themselves be managed. Charge costs elsewhere separately."""
    same(lk.intersect(intervals, managed), intervals, 'managed windows')
    low_kib = KIB(lk.intersect(managed, [LOW]))
    added = KIB(intervals)
    require(low_kib == low + added and KIB(managed) == counts['memtotal_kib'] and
            counts['present_kib'] == SLOT.present + added and counts['cma_kib'] == 65536,
            'Unexpected low or total page count')
    cost = total + added - KIB(managed)
    require(cost >= 0, 'Unexpected decrease in non-window costs')
    return dict(memtotal_kib=KIB(managed), low_kib=low_kib, cost_kib=cost, margin_kib=KIB(managed)-FOUR_GIB)


def run_direct(work, kernel, workers):
    sources, archive = budget.prepare_guest(work, kernel)
    ref = load(bounce.REFERENCE)
    for key, value in sources.items():
        require(value == ref[key], 'Changed direct boot input')
    radio = load(BOUNCE)['boots'][bounce.FILTERED]['auto']
    control = ref['boots']['slot']
    extra_cases = [model.scenarios()['buffers'], bounce.layouts()[bounce.FILTERED]]

    def simulate(case):
        log, digest = direct.boot(work, case, archive)
        size = sources['initrd_bytes']
        stats = checks.analyze(log, case, size, digest)
        if case in extra_cases or case.name == name((0, 0)):
            expected = {'buffers': ref['boots']['buffers'], bounce.FILTERED: radio,
                        name((0, 0)): control}
            require(stats == expected[case.name], 'Changed historical control')
        data = log.split('VIRT BUDGET\n')[1].split('END 0\n')[0] + 'END 0\n'
        managed = pages.page_runs(pages.split_report(data)[-1])[0]
        intervals = lk.subtract(case.memory, SLOT.memory)
        row = verify_pages(intervals, managed, stats, control['low_managed_kib'], control['memtotal_kib'])
        return case.name, dict(**row, cache_kib=stats['vfs_hash_kib'], dtb_sha256=digest)

    with ThreadPoolExecutor(max_workers=workers) as pool:
        rows = dict(pool.map(simulate, [shape(w) for w in WINDOWS] + extra_cases))
    require(len({r['dtb_sha256'] for r in rows.values()}) == len(rows), 'Duplicated virtual handoff')
    return dict(**sources, rows=rows)



def padded_reference():
    control, = [r for r in load(PAGES)['runs'] if r['profile'] == 'PADDED']
    return control



def decline_message(window):
    require(window in (REJECTED, Guard.OPEN, Guard.NEW), 'No refusal expected')
    shape = Geometry('slot', low_windows=window)
    return f'SWEEP high sweep coverage {shape.low_sweep + shape.high_sweep} 0 0 4'


def check_decline(uart, window=REJECTED):
    """Use both EFI maps and the real sweep guard. Never count a failed launch as Linux RAM."""
    shape = Geometry('slot', low_windows=window)
    events, stages = ck.decode(uart)
    require(events == ['QEMU VIRT BDS', 1, decline_message(window), 2],
            'Missing or unexpected sweep refusal')
    ck.verify_spaces(stages[2], shape)
    busy = [(0xb4fff000, 0xb5000000)] if window == REJECTED else [(0xaffff000, 0xb0000000)]
    for i, rows in stages.items():
        ck.check_efi(rows, i, shape, stages[1])
        same(lk.subtract(TAILS, ck.select(rows, 'E', ids=[7])), busy, 'occupied sweep page')
        same(lk.intersect(TAILS, ck.select(rows, 'E', ids=[4])), busy, 'boot-services data')
    return dict(reason='high sweep coverage', occupied_kib=KIB(busy), efi_type=4,
                address=hex(busy[0][0]), verified_kib=0, linux_started=False)


def capture_decline(work, kernel, payload, window=REJECTED):
    def watch(guest, local):
        return virt.wait_payload(guest, local, observer.ADDRESS, observer.SIZE, observer.decode_frame,
                                 uart_stop=decline_message(window))

    expected = observer.stage_media(work, kernel, 'slot', payload)
    data, uart, hashes = virt.boot_guest(work, 'slot', expected, watch, low_windows=window)
    require(data is None, 'The negative control reached Linux')
    return check_decline(uart, window), hashes


def run_efi(work, kernel, workers):
    """Keep the virtual observer, padded archive and original sweep identical in every boot."""
    control = padded_reference()
    payload = observer.build_archive(work)[1]
    require(len(payload) == control['initrd_bytes'], 'Changed padded initrd length')

    def simulate(window):
        extra = fixture.low_ranges(window)
        with tempfile.TemporaryDirectory(dir=work) as temp:
            if window == REJECTED:
                result, hashes = capture_decline(Path(temp), kernel, payload)
            else:
                data, uart, hashes = observer.capture(Path(temp), kernel, 'slot', payload, low_windows=window)
        require(all(hashes[k] == control['sha256'][k] for k in ('LINUX.EFI', 'INITRD.GZ')),
                'Changed EFI guest inputs')
        if window == REJECTED:
            result['dtb_sha256'] = hashes['synthetic_fdt']
            return name(window), result, hashes['qemu_only_fd']
        stats, areas = pages.inspect(data, uart, 'slot', len(payload), low_windows=window)
        if not extra:
            require(all(control[k] == v for k, v in stats.items()), 'Changed EFI control')
        efi, physical = stats['efi'], stats['pages']
        require(efi['general_kib'] == 4220824 + KIB(extra) and efi['low_kib'] == 1486824 + KIB(extra)
                and efi['high_kib'] == 2734000 and efi['runtime_kib'] == 2112 and efi['tables_kib'] == 4
                and physical['nomap_kib'] == 139532 and physical['reserved_outside_present_kib'] == 10064,
                'Unexpected EFI or NOMAP change')
        counts = verify_pages(extra, areas['managed'], stats['linux'], 1421288, control['linux']['memtotal_kib'])
        row = dict(**counts, descriptors=efi['descriptors'], regions_128mib=physical['regions_128mib'],
                   dtb_sha256=hashes['synthetic_fdt'])
        return name(window), row, hashes['qemu_only_fd']

    with ThreadPoolExecutor(max_workers=workers) as pool:
        results = list(pool.map(simulate, WINDOWS))
    firmware, = {fd for _, _, fd in results}
    rows = {key: row for key, row, _ in results}
    require(len({r['dtb_sha256'] for r in rows.values()}) == len(WINDOWS), 'Duplicated EFI handoff')
    return dict(qemu_only_fd_sha256=firmware, kernel_sha256=control['sha256']['LINUX.EFI'],
                initrd_sha256=control['sha256']['INITRD.GZ'], initrd_bytes=len(payload), rows=rows)


def digest_ok(value):
    return isinstance(value, str) and re.fullmatch('[0-9a-f]{64}', value) is not None


def check_row(row, baseline, added):
    require(all(type(row[k]) is int and row[k] % 4 == 0 for k in
                ('low_kib', 'cost_kib', 'memtotal_kib', 'margin_kib')), 'Expected whole pages')
    require(row['low_kib'] == 1421288 + added and 0 <= row['cost_kib'] <= added and
            row['memtotal_kib'] == baseline + added - row['cost_kib'] == FOUR_GIB + row['margin_kib'],
            'Cost or margin mismatch')


def summarize(direct_run, efi_run):
    """Cross-check two observers without applying a fixed offset to either measurement."""
    direct_rows, efi_rows = direct_run['rows'], efi_run['rows']
    board = load(MATCH)
    counted = board['counters']
    base, padded = load(bounce.REFERENCE), padded_reference()
    names = {name(w) for w in WINDOWS}
    require(set(efi_rows) == names and set(direct_rows) == names | {'buffers', bounce.FILTERED},
            'Incomplete or unrecognised case list')
    for key in ('image_sha256', 'entry_sha256', 'original_dtb_sha256', 'initrd_sha256', 'initrd_bytes', 'qemu'):
        require(direct_run[key] == base[key], 'Changed direct inputs')
    require(digest_ok(efi_run['qemu_only_fd_sha256']) and
            efi_run['kernel_sha256'] == direct_run['image_sha256'] == board['media_sha256']['LINUX.EFI'] and
            efi_run['initrd_sha256'] == padded['sha256']['INITRD.GZ'] and
            efi_run['initrd_bytes'] == padded['initrd_bytes'] and
            len({efi_run['initrd_sha256'], direct_run['initrd_sha256'], board['media_sha256']['INITRD.GZ']}) == 3,
            'Unexpected EFI identity or observer mix')
    trees = [row['dtb_sha256'] for rows in (direct_rows, efi_rows) for row in rows.values()]
    require(all(map(digest_ok, trees)) and len(set(trees)) == len(trees), 'Missing or repeated test tree')
    total = counted['memtotal_kib']
    direct_total = base['boots']['slot']['memtotal_kib']
    require(total == padded['linux']['memtotal_kib'] == 4024256 and counted['low_kib'] == 1421288
            and direct_total == 4024184, 'Changed reference size')
    require(direct_rows[name((0, 0))]['dtb_sha256'] == base['boots']['slot']['dtb_sha256'],
            'Unexpected direct control tree')
    controls = {'buffers': base['boots']['buffers'],
                bounce.FILTERED: load(BOUNCE)['boots'][bounce.FILTERED]['auto']}
    for label, ref in controls.items():
        row = direct_rows[label]
        check_row(row, direct_total, ref['present_kib'] - SLOT.present)
        require(row['memtotal_kib'] == ref['memtotal_kib'] and row['low_kib'] == ref['low_managed_kib']
                and row['cache_kib'] == ref['vfs_hash_kib'] and row['dtb_sha256'] == ref['dtb_sha256'],
                'Changed direct control')
    by_count = {}
    deltas = set()
    for w in WINDOWS:
        count = w[1]
        d, e = direct_rows[name(w)], efi_rows[name(w)]
        added = KIB(fixture.low_ranges(w))
        check_row(d, direct_total, added)
        require(d['cache_kib'] == (12288 if count else 6144), 'Changed direct VFS tables')
        if w == REJECTED:
            require(e == dict(reason='high sweep coverage', occupied_kib=4, efi_type=4, address='0xb4fff000',
                              verified_kib=0, linux_started=False, dtb_sha256=e['dtb_sha256']),
                    'Do not count a stopped EFI control')
            continue
        check_row(e, total, added)
        regions = pages.window_count(shape(w).memory, 27)
        require(e['regions_128mib'] == regions and e['descriptors'] == {0: 102, 17: 120, 18: 125}[count],
                'Unexpected region or descriptor count')
        deltas.add(e['memtotal_kib'] - d['memtotal_kib'])
        for row in (d, e):
            require((count == 18 and row['margin_kib'] > 0) or
                    (count < 18 and row['margin_kib'] < 0), 'The four-GiB bracket changed')
        by_count.setdefault(count, []).append((d, e))
    require(deltas == {68, 72}, 'Changed raw differences between observers')
    def bounds(values):
        return [min(values), max(values)]

    bracket = {}
    for n in (17, 18):
        pairs = by_count[n]
        bracket[str(n)] = dict(cases=len(pairs), added_kib=n * 10240,
                               direct_margin_kib=bounds([d['margin_kib'] for d, _ in pairs]),
                               efi_margin_kib=bounds([e['margin_kib'] for _, e in pairs]),
                               efi_cost_kib=bounds([e['cost_kib'] for _, e in pairs]))
    return dict(threshold_kib=FOUR_GIB, physical_match_kib=total, missing_kib=FOUR_GIB - total,
                direct_boots=len(direct_rows), efi_linux_boots=len(efi_rows)-1, efi_refusals=1,
                efi_minus_direct_kib=sorted(deltas), consecutive_windows=bracket)


def report(layout, direct_run, efi_run):
    return dict(scope='QEMU virt. 6 GiB, one online CPU. Physical MATCH is a separate reference.',
                limits='Both LK buffers excluded from window cases. SSPM, ADSP and SSMR remain unresolved. '
                       'No board admission or DMA claim. Consecutive windows only.',
                geometry=layout, summary=summarize(direct_run, efi_run), direct=direct_run, efi=efi_run)


def run(kernel, jobs):
    require(ROOT in OUT.resolve().parents and jobs in (1, 2), 'Invalid build root or job count')
    OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=OUT, prefix='windows-') as temp:
        work = Path(temp)
        layout = geometry(lk.parse_fdt(fixture.make_handoff(work)))
        direct_run = run_direct(work, kernel, jobs)
        efi_run = run_efi(work, kernel, jobs)
    return report(layout, direct_run, efi_run)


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
        require(report(geometry(), known['direct'], known['efi']) == known, 'Published summary mismatch')
        print(json.dumps(known['summary'], indent=2))
    else:
        print(json.dumps(run(args.kernel, args.jobs), indent=2))
