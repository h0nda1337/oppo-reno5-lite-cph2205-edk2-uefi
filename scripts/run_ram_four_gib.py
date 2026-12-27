#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Replay the SLOT plan limit and cross-check a 4 GiB anonymous allocation. QEMU only."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from inspect_coloros_zones import EVIDENCE, load
import inspect_lk_memory as lk
from inspect_ram_budget import KIB, LOW, TAILS
import ram_load_checks as checks
from ram_load_checks import FOUR
import ram_pfn_checks as frames
from ram_virt_checks import Geometry, decode, require, same
from ram_virt_fixture import low_ranges
from ram_virt_guards import Guard
import run_ram_guard_watch as guard
import run_ram_load as runner
import run_ram_low_guards as lab
import run_ram_pages as observer
import run_ram_virt as virt

RECORD = EVIDENCE / 'ram-four-gib-2026-12-26.json'
PIECES = low_ranges(Guard.LIMIT)
GROUPS = (*checks.PINS, 'tails', 'fragments')


def overlay_sources():
    """Generate exactly the three QEMU-only source changes used by the two compilers."""
    edits = {
        'virt-load-state.h': [('MAX_BYTES (3584 * MIB)', 'MAX_BYTES (4096 * MIB)')],
        'ram-load-watch.c': [('BYTES (UINT64_C(3584) << 20)', 'BYTES (UINT64_C(4096) << 20)')],
        'virt-load.c': [('s.total < 4000000 || s.total > 4050000', 's.total < 4259840 || s.total > 4350000'),
                        ('bytes + 256 * MIB', 'bytes + 64 * MIB')],
    }
    files = {}
    for name, pairs in edits.items():
        src = (runner.GUEST / name).read_text(encoding='utf-8')
        for old, new in pairs:
            require(src.count(old) == 1, f'Review the 4 GiB overlay against {name}')
            src = src.replace(old, new)
        files[name] = src.encode('utf-8')
    return files


def compile_four(work, header):
    """Keep the historical 3.5 GiB defaults unchanged outside this private directory."""
    for name in ('virt-load-pfns.h', 'virt-page-info.h', 'virt-report.h'):
        shutil.copyfile(runner.GUEST / name, work / name)
    files = overlay_sources()
    for name, data in files.items():
        (work / name).write_bytes(data)
    runner.build_word_test(work, work / 'virt-load.c', pfns=True)
    sources = guard.plugin(work, header, limit=True)
    (work / 'observer.so').rename(work / 'guard.so')
    runner.watch.plugin(work, header, work / 'ram-load-watch.c')
    sources.update({p: virt.digest(data) for p, data in files.items()})
    return observer.pack_init(work / 'init')[1], sources


def read_map(stream, local, text):
    require(text.count('\nLOAD ') == 1, 'Missing anonymous allocation report')
    raw = text.split('\nLOAD ')[0] + '\n'
    _, capacity = lab.read_capacity(stream, local, raw)
    return text, capacity


def observe(guest, local):
    def read(raw):
        require(len(raw) == observer.SIZE, 'Short QMP read')
        return runner.frame(raw, observer.SIZE)
    return virt.wait_payload(guest, local, observer.ADDRESS, observer.SIZE, read,
                             timeout=600, observe_map=read_map)


def refusal(text, uart, size, capacity):
    # The same PID 1 must refuse the narrower 18-cell plan before mmap.
    meta, events = text.split('\nLOAD ')
    lines = events.splitlines()
    require(len(lines) == 3 and lines[0] == str(FOUR) and lines[2] == 'END 1'
            and text.endswith('\n'), 'Expected a refusal before the first allocation')
    row, _ = lab.analyze(meta + '\n', uart, size, Guard.ALL, capacity)
    before = checks.counters(lines[1], 'BEFORE', row['memtotal_kib'])
    require(before['free'] < FOUR, 'Control had enough free memory')
    return dict(boot=row, before_kib=before, refused_before_mmap=True, guest_reset=True)


def plain(text, uart, size, capacity):
    """Use pagemap alone for the order in a control boot without any TCG plugin."""
    data, events = text.split('\nLOAD ')
    boot, _ = lab.analyze(data + '\n', uart, size, Guard.LIMIT, capacity)
    lines = events.splitlines()
    require(lines.count('MAP1') == 1 and 'ENDMAP1' in lines, 'Missing first filled map')
    begin = lines.index('MAP1') + 1
    end = lines.index('ENDMAP1')
    stop = f'CHECKED {FOUR // 4}'
    require(stop in lines[begin:end], 'No filled control mapping')
    order = frames.ordered(lines[begin:lines.index(stop, begin, end)], kib=FOUR)
    _, guest, mapped = frames.mapping_snapshots(text, order, boot['memtotal_kib'], kib=FOUR)
    same(lk.intersect(order, PIECES), PIECES, 'control mapping over all fragments')
    return dict(boot=boot, guest=guest, guest_reset=True, ordered_runs=len(order),
                below_4g_kib=KIB(lk.intersect(order, [LOW])), fragments_kib=KIB(PIECES),
                mapped_anonymous_in_guest_frames_kib=mapped)


def analyze(work, text, uart, size, capacity):
    def lines(name):
        return (work / (name + '.tsv')).read_text().splitlines()
    data = text.split('\nLOAD ')[0] + '\n'
    row, areas = lab.analyze(data, uart, size, Guard.LIMIT, capacity)
    order, transactions = lines('order'), lines('load')
    payload, guest, cross = frames.examine(text, order, transactions, row['memtotal_kib'], kib=FOUR)
    require(payload == data, 'Different kernel metadata')
    cpu = checks.parse_load(transactions, decode(uart)[1][5], kib=FOUR)
    early = guard.checks.check(lines('watch'), True, guarded=Guard.LIMIT)
    late = lines('guard')
    gaps = guard.check_gaps(late, limit=True)
    reads, writes = map(int, late[1].split()[1:3])
    sweep = frames.breakdown(areas, transactions, kib=FOUR)
    used = checks.used_ranges(transactions, kib=FOUR)
    same(lk.intersect(used, PIECES), PIECES, 'allocation in all 58 fragments')
    require(KIB(lk.intersect(used, [LOW])) == cpu['below_4g_kib'], 'Address-band mismatch')
    return dict(boot=row, guest_reset=True, guest=guest, cpu=cpu, page_checks=cross,
                firmware_sweep_kib=sweep, firmware=early, holes=gaps,
                late_loads=reads, late_stores=writes)


def check_boot(boot, size, *, limit):
    """Account for an aligned initramfs separately from persistent reservations."""
    efi, linux, pages = boot['efi'], boot['linux'], boot['pages']
    require(type(size) is int and 0 < size < 2 << 20 and not size % 4096, 'Invalid archive')
    cells = 29 if limit else 18
    added = 10236 * cells
    lab.windows.check_row(boot, 4024256, added)
    total = 4308224 if limit else 4197896
    descriptors = 157 if limit else 138
    require(boot['excluded_pages'] == cells and boot['verified_kib'] == boot['pinned_kib'] == 730900 + added
            and boot['pin_count'] == 36 + 2 * cells, 'Sweep, holes or pins')
    require(efi['map_bytes'] == 48 * descriptors and efi['descriptors'] == descriptors
            and boot['map_capacity_bytes'] == (descriptors + 35) * 48 and efi['map_pages_kib'] == 12
            and efi['low_kib'] == 1486824 + added and efi['high_kib'] == 2733996
            and efi['general_kib'] == efi['low_kib'] + efi['high_kib']
            and efi['runtime_kib'] == 2112 and efi['tables_kib'] == 4, 'Unbalanced EFI map')
    require(linux['memtotal_kib'] == pages['managed_kib'] == boot['memtotal_kib'] == total
            and linux['initrd_freed_kib'] == size // 1024 and linux['init_freed_kib'] == 3136
            and linux['present_kib'] == 4360368 + added == pages['normal_kib'] + pages['nomap_kib']
            and linux['present_kib'] - linux['boot_reserved_kib'] + size // 1024 + 3136 == total,
            'Inconsistent Linux totals')
    require(pages['nomap_kib'] == 139532 and pages['normal_kib'] - total == pages['reserved_normal_kib']
            == pages['reserved_pages_kib'] - pages['cma_managed_kib'] == (209456 if limit else 207188)
            and pages['cma_managed_kib'] == linux['cma_kib'] == 65536
            and pages['reserved_outside_present_kib'] == 10064 + cells * 4
            and pages['nopage_kib'] + pages['reserved_outside_present_kib'] + linux['present_kib'] == 6 << 20
            and pages['regions_128mib'] == (42 if limit else 41)
            and pages['normal_windows_2mib'] == (2211 if limit else 2156), 'Inconsistent PFN totals')
    gap = boot['efi_minus_memtotal']
    require(gap['total_kib'] == efi['general_kib'] - total == sum(
        gap[k] for k in ('swiotlb_kib', 'kernel_code_kib', 'kernel_data_kib', 'other_reserved_kib'))
        and gap['swiotlb_kib'] == 65536 and gap['partial_page_kib'] == 0, 'EFI to MemTotal mismatch')


def verify_guest(guest):
    """Rebuild the short counter stream, including all ten samples after munmap."""
    snapshots = guest['counters_kib']

    def line(key, label):
        counters = snapshots[key]
        return ' '.join([label, *(str(counters[field]) for field in checks.FIELDS)])

    rows = [f'LOAD {FOUR}', line('before', 'BEFORE'), 'MINCORE 0 0']
    for i, name in enumerate(('filled', 'verified'), 1):
        rows.extend([f'PASS {i} {FOUR * 128}', f'MINCORE {i} {FOUR // 4}', line(name, name.upper())])
    rows.append(line('released', 'RELEASED'))
    rows.extend(line(f'after_{i}s', f'AFTER{i}') for i in range(1, 11))
    require(checks.parse_guest(rows + ['END 0'], 4308224, kib=FOUR) == guest, 'Changed counters')


def verify_cpu(run):
    cpu, pages, sweep = run['cpu'], run['page_checks'], run['firmware_sweep_kib']
    require(cpu['stores'] == cpu['loads'] == FOUR * 256 and
            cpu['distinct_dram_pages'] == pages['virtual_pages_per_snapshot'] == FOUR // 4
            and 0 < cpu['below_4g_kib'] <= run['boot']['low_kib']
            and 0 < cpu['above_4g_kib'] <= run['boot']['memtotal_kib'] - run['boot']['low_kib']
            and cpu['above_4g_kib'] + cpu['below_4g_kib'] == FOUR
            and sum(cpu['pre_start_efi_kib'].values()) == FOUR
            and set(cpu['pre_start_efi_kib']) == set(checks.EFI.values()), 'CPU load size or type')
    require(pages['pagemap_snapshots'] == 4 and pages['kpageflags_snapshots'] == 5
            and pages['flag_pages_per_snapshot'] == 1572864 and pages['identical_va_to_pfn_passes'] == 2
            and pages['stable_page_classes'] is True and pages['before_and_after_window_empty'] is True
            and pages['mapped_anonymous_in_tcg_frames_kib'] == [0, FOUR, FOUR, 0]
            and 0 < pages['ordered_runs'] <= FOUR // 4, 'Independent PFN check')
    loaded = dict(cpu['previously_held_kib'], tails=cpu['tail_kib'])
    require(set(loaded) == set(GROUPS) and set(sweep) == set(GROUPS) | {'total'}
            and loaded['fragments'] == KIB(PIECES) == 296844
            and sweep['total']['region'] == 1027744, 'Incomplete segment coverage')
    pin_sizes = {k: KIB([pin]) for k, pin in zip(checks.PINS, Geometry('slot').pins, strict=True)}
    pin_sizes.update(tails=KIB(TAILS), fragments=KIB(PIECES))
    require(all(sweep[k]['region'] == v for k, v in pin_sizes.items()), 'Wrong pin capacities')
    low = sum(loaded[k] for k in ('slot', 'rank', 'tails', 'fragments', 'edge_low'))
    high = loaded['gap'] + loaded['edge_high']
    require(low <= cpu['below_4g_kib'] and high <= cpu['above_4g_kib'], 'Misplaced load in pins')
    owners = {}
    for name, group in sweep.items():
        if name != 'total':
            for label, value in group['owners'].items():
                require(label in {'runtime', 'memmap', 'acpi', 'swiotlb', 'code', 'rw', 'orphan', 'other'}
                        and value, 'Unknown or empty reservation')
                owners[label] = owners.get(label, 0) + value
        require(group['region'] == group['held'] + group['managed']
                and group['held'] == sum(group['owners'].values())
                and group['managed'] == group['load'] + group['managed_outside_load']
                and group['load'] == (loaded[name] if name != 'total' else sum(loaded.values())),
                'Firmware sweep and anonymous pages disagree')
    require(owners == sweep['total']['owners'], 'Inconsistent reservation classes')
    for field in ('region', 'held', 'managed', 'load', 'managed_outside_load'):
        require(sweep['total'][field] == sum(sweep[k][field] for k in GROUPS), 'Wrong sweep subtotal')
    early, holes = run['firmware'], run['holes']
    require(early['total_pages'] == 1572864 and early['sweep_pages'] * 4 == early['pins_kib'] == 1027744
            and early['tails_kib'] == 0 and early['paired_words'] == early['final_pin_words'] == 1027744 * 128
            and early['absent_kib'] == 1735436 and early['display_writes_kib'] == 10200
            and early['reads_kib'] >= early['pins_kib'] + early['disk_reads_kib']
            and early['writes_kib'] >= early['pins_kib'] + early['display_writes_kib']
            and 0 < early['disk_reads_kib'] <= 65536 and early['disk_writes_kib'] == 0
            and early['absent_accesses'] == early['log_accesses'] == early['ramdisk_accesses'] == 0,
            'Unexpected CPU access during firmware')
    require(type(run['late_loads']) is int and type(run['late_stores']) is int and
            holes['untouched_pages'] == 29 and holes['adjacent_pages'] == 58 and
            holes['final_marker_bytes'] == 16 and holes['late_hole_reads'] == holes['late_hole_writes'] == 0
            and holes['late_reads_observed'] is True and holes['late_writes_observed'] is True and
            run['late_loads'] > cpu['loads'] and run['late_stores'] > cpu['stores'],
            'Lost coverage during Linux')


def verify(report, *, published=True):
    def whole_pages(obj):
        if isinstance(obj, dict):
            for item in obj.values():
                whole_pages(item)
        elif isinstance(obj, (list, tuple)):
            for item in obj:
                whole_pages(item)
        else:
            require(type(obj) is int and 0 <= obj <= 6 << 20 and obj % 4 == 0, 'Bad KiB count')

    require(report['geometry'] == lab.check_geometry(limit=True), 'Model geometry changed')
    require(report['qemu'].startswith('QEMU emulator version 10.0.13 ')
            and report['plugin_header'] == runner.watch.HEADER, 'Unexpected QEMU inputs')
    reference = load(lab.RECORD)['inputs']
    for name, key in (('control', 'all'), ('limit', None)):
        inputs = report['inputs'][name]
        require(set(inputs) == set(reference['all']) and all(re.fullmatch('[a-f0-9]{64}', v)
                for v in inputs.values()) and inputs['LINUX.EFI'] == reference['all']['LINUX.EFI']
                and (not key or inputs['synthetic_fdt'] == reference[key]['synthetic_fdt']),
                'Kernel or media mismatch')
    a, b = report['inputs']['control'], report['inputs']['limit']
    require((not published or a['qemu_only_fd'] == reference['all']['qemu_only_fd'])
            and a['INITRD.GZ'] == b['INITRD.GZ'] and a['synthetic_fdt'] != b['synthetic_fdt']
            and a['qemu_only_fd'] != b['qemu_only_fd'], 'Expected one archive and two different plans')
    source_files = overlay_sources()
    for name in ('ram-watch.c', 'ram-pattern-capture.h', 'ram-guard-post.h'):
        source_files[name] = (runner.GUEST / name).read_bytes()
    require(report['sources'] == {p: virt.digest(data) for p, data in source_files.items()},
            'Changed guest, overlay or observer')
    control = report['control']
    check_boot(control['boot'], report['initrd_bytes'], limit=False)
    before = control['before_kib']
    whole_pages(before)
    row = 'BEFORE ' + ' '.join(str(before[k]) for k in checks.FIELDS)
    require(checks.counters(row, 'BEFORE', 4197896) == before and before['free'] < FOUR and
            control['refused_before_mmap'] is True and control['guest_reset'] is True, 'Wrong refusal')
    require(len(report['runs']) == 2, 'Need two independent replays')
    unobserved = report['plain']
    require(unobserved['guest_reset'] is True and unobserved['boot'] == report['runs'][0]['boot']
            and type(unobserved['ordered_runs']) is int and 0 < unobserved['ordered_runs'] <= FOUR // 4
            and KIB(PIECES) == unobserved['fragments_kib'] <= unobserved['below_4g_kib'] <= 1718132
            and 0 < FOUR - unobserved['below_4g_kib'] <= 2590092
            and unobserved['mapped_anonymous_in_guest_frames_kib'] == [0, FOUR, FOUR, 0],
            'Uninstrumented run differs from boot or coverage')
    whole_pages((unobserved['guest']['counters_kib'], unobserved['below_4g_kib'],
                 unobserved['mapped_anonymous_in_guest_frames_kib']))
    verify_guest(unobserved['guest'])
    for run in report['runs']:
        require(run['guest_reset'] is True and run['boot'] == report['runs'][0]['boot'],
                'Replays did not agree on the boot map')
        check_boot(run['boot'], report['initrd_bytes'], limit=True)
        cpu = run['cpu']
        whole_pages((run['guest']['counters_kib'], run['firmware_sweep_kib'],
                     cpu['pre_start_efi_kib'], cpu['previously_held_kib'], cpu['tail_kib'],
                     cpu['below_4g_kib'], cpu['above_4g_kib'],
                     run['page_checks']['mapped_anonymous_in_tcg_frames_kib'],
                     run['firmware']['reads_kib'], run['firmware']['writes_kib']))
        verify_guest(run['guest'])
        verify_cpu(run)


def run(root, kernel, header):
    version = subprocess.check_output([virt.QEMU, '--version'], text=True).splitlines()[0]
    require(version.startswith('QEMU emulator version 10.0.13 '), 'Expected QEMU 10.0.13')
    archive, sources = compile_four(root, header)
    media = observer.stage_media(root, kernel, 'slot', archive)
    (text, capacity), uart, original = virt.boot_guest(root, 'slot', media, observe, low_windows=Guard.ALL)
    control = refusal(text, uart, len(archive), capacity)
    (text, capacity), uart, bare = virt.boot_guest(root, 'slot', media, observe, low_windows=Guard.LIMIT)
    control_limit = plain(text, uart, len(archive), capacity)
    runs = []
    result = dict(scope='QEMU only. One Linux CPU online. Two observers watch the same replay.',
                  limits='Anonymous allocation under pressure. No device, DMA or stability conclusion.',
                  qemu=version, plugin_header=runner.watch.HEADER, sources=sources, initrd_bytes=len(archive),
                  inputs=dict(control=original, limit=bare), geometry=lab.check_geometry(limit=True),
                  control=control, plain=control_limit, runs=runs)
    for i in range(2):
        work = root / f'replay-{i}'
        work.mkdir()
        for name in ('guard.so', 'observer.so'):
            shutil.copyfile(root / name, work / name)
        require(observer.stage_media(work, kernel, 'slot', archive) == media, 'Mismatched archives')
        (text, capacity), uart, hashes = virt.boot_guest(work, 'slot', media, observe,
                                                       low_windows=Guard.LIMIT, load_watch=work)
        require(bare == hashes, 'Replays used different inputs')
        runs.append(analyze(work, text, uart, len(archive), capacity))
    verify(result, published=False)
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path, nargs='?')
    parser.add_argument('header', type=Path, nargs='?')
    parser.add_argument('--verify', action='store_true', help='Check the published counters offline')
    args = parser.parse_args()
    if args.verify:
        if args.kernel or args.header:
            parser.error('Supply only --verify for the offline check')
        report = load(RECORD)
        verify(report)
        print(json.dumps([r['page_checks'] for r in report['runs']], indent=2))
    else:
        if not (args.kernel and args.header):
            parser.error('Supply the kernel and QEMU 10.0.13 plugin header')
        require(virt.ROOT in virt.OUT.resolve().parents, 'Outside project build tree')
        with tempfile.TemporaryDirectory(dir=virt.OUT, prefix='four-gib-') as tmp:
            print(json.dumps(run(Path(tmp), args.kernel, args.header), indent=2))
