#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Follow the same guest pages through DXE, EFI exit, Linux and memory pressure."""
import argparse
import json
from pathlib import Path
import struct
import tempfile

import ram_exit_checks as handoff
import ram_load_checks as load
import ram_reuse_checks as reuse
import ram_table_checks as tables
import ram_virt_checks as rv
from ram_virt_checks import require
import ram_virt_memblock as trace
import run_ram_exit as exit_run
import run_ram_load as runner
import run_ram_pfns as pfns
import run_ram_tables as machine
import run_ram_virt as v
import run_ram_watch as w

PFN_REF = w.REF.with_name('ram-pfns-2026-12-24.json')
EXIT_REF = w.REF.with_name('ram-exit-2026-12-24.json')


def inputs(traced):
    evidence = json.loads(PFN_REF.read_text())
    return evidence['traced' if traced else 'control']


def boot(work, kernel, header, level, traced):
    archive = runner.compile_guest(work, kernel, pfns=True)
    ref, version, args, fdt, hashes = w.setup(work, work, header, source=runner.SOURCE, test_archive=archive)
    if traced:
        data = (v.OUT / 'traced/audit-qemu-only.fd').read_bytes()
        v.check_virtual_entry(data)
        hashes['qemu_only_fd'] = v.digest(data)
        require(hashes['qemu_only_fd'] == pfns.TRACE, 'Unexpected trace build')
        (work / 'virtual.fd').write_bytes(data)
    expected = inputs(traced)
    require(expected['inputs'] == hashes and len(archive) == expected['initrd_bytes'], 'Changed PFN workload')
    (work / 'handoff.dtb').write_bytes(fdt)
    (work / 'observer.so').rename(work / 'load.so')
    w.plugin(work, header, machine.SOURCE)
    (work / 'observer.so').rename(work / 'table.so')
    w.plugin(work, header, exit_run.SOURCE)
    machine.build_entry(work)
    size = runner.pages.SIZE
    with machine.launch(work, args, level, 'reuse') as (guest, local):
        data = v.wait_payload(guest, local, runner.pages.ADDRESS, size, lambda raw: runner.frame(raw, size),
                              timeout=720)
        require(guest.wait(timeout=15) == 0, 'Nonzero QEMU exit')
        for name in ('serial', 'maps.tsv', 'exit.tsv', 'order.tsv', 'load.tsv', 'access.tsv'):
            (work / name).write_bytes((local / name).read_bytes())
    return version, ref, data


def inspect(work, ref, text, level, reference=None):
    traced = reference is not None
    fixture = inputs(traced)
    archive = fixture['initrd_bytes']
    hashes = fixture['inputs']
    uart = (work / 'serial').read_text().splitlines()
    dxe, lines = trace.split_uart(uart) if traced else (uart, [])
    report, reference = pfns.analyze(work, ref, hashes, text, uart, archive, reference)
    require(report['linux'] == fixture['linux'], 'Unexpected Linux totals')
    _, areas = reference
    result, leaves, frames = tables.inspect((work / 'maps.tsv').read_text(), dxe, level)
    normalized = b''.join(struct.pack('<QQBBB', *leaf) for leaf in leaves)
    require(v.digest(normalized) == json.loads(exit_run.BASE.read_text())['normalized_leaves_sha256'],
            'Changed table attributes')
    with (work / 'EFI/OPPO/AUDIT/LINUX.EFI').open('rb') as image:
        header = image.read(256)
    summary, info = handoff.read_handoff((work / 'exit.tsv').read_text(), dxe, level,
                                         dict(ref, sha256=hashes), header, archive_size=archive)
    expected = json.loads(EXIT_REF.read_text())['handoff']
    require(summary == dict(expected, el=level, matched_archive_bytes=archive,
                            linux_fdt_bytes=733 if traced else 665), 'Unexpected handoff for this workload')
    rows = reuse.verify_map('\n'.join(lines) if traced else areas['log'], info)
    pre = rv.decode(dxe)[1][5]
    used = load.used_ranges((work / 'load.tsv').read_text().splitlines())
    data, events = reuse.accesses((work / 'access.tsv').read_text())
    life = reuse.tally(rows, pre, info, frames, areas, used, data)
    require(life['firmware']['sweep']['load'] == report['firmware_sweep_kib']['total']['load'] and
            life['banks']['above_4g']['load'] == report['cpu']['above_4g_kib'], 'PFN coverage disagreement')
    extra = None
    if traced:
        live, _, released, _ = trace.replay(lines, areas['memmap'])
        extra = reuse.reservations(live, released, rows, pre, info, frames, areas)
    stable = dict(accepted_map_sha256=summary['accepted_map_sha256'], table_pages=len(frames),
                  normalized_leaves_sha256=v.digest(normalized), memtotal_kib=report['linux']['memtotal_kib'],
                  frame_location_sha256=v.digest(struct.pack('<25Q', *frames)),
                  descriptor_count=len(rows), managed_kib={k: m['managed'] for k, m in life['by_type'].items()})
    check = report['page_checks']
    per_boot = dict(el=level, traced=traced, reset=True, snapshots=result['snapshots'],
                    stores_to_tables_in_dxe=result['cpu_table_stores'],
                    va_to_pfn_runs=check['ordered_runs'], passes=check['identical_va_to_pfn_passes'],
                    guest_free_list_residual_kib=report['guest']['before_minus_after_kib'],
                    events=events, pages_kib=life)
    return per_boot, stable, extra, reference


def run(kernel, header):
    require(v.ROOT in v.OUT.resolve().parents, 'Virtual build outside project')
    v.OUT.mkdir(parents=True, exist_ok=True)
    series, common, costs = [], None, None
    for level in (1, 2):
        reference = None
        for traced in (False, True):
            with tempfile.TemporaryDirectory(dir=v.OUT, prefix='reuse-') as tmp:
                work = Path(tmp)
                version, ref, data = boot(work, kernel, header, level, traced)
                report, stable, owners, reference = inspect(work, ref, data, level, reference)
                if common is not None:
                    require(common == stable, 'Map, classification or frame location drift')
                common = stable
                if traced:
                    require(owners and (costs is None or costs == owners), 'Kernel owners changed between levels')
                    costs = owners
                series.append(report)
    plugins = {path.name: v.digest(path.read_bytes()) for path in (machine.SOURCE, runner.SOURCE, exit_run.SOURCE)}
    return dict(scope='Four QEMU AUDIT guests. One Linux CPU, simulated RAM, no phone or DMA.',
                window='Data events after primary_entry, excluding instruction fetches and page table walks.',
                limits='Page totals reflect observed TCG events. Reuse by a process is allocator dependent.',
                qemu=version, inputs=inputs(False)['inputs'], traced_fd_sha256=pfns.TRACE,
                entry_el1_sha256=machine.ENTRY_SHA, plugin_header_sha256=w.HEADER, plugins=plugins,
                common=common, linux_reservations_kib=costs, boots=series)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path)
    parser.add_argument('header', type=Path)
    args = parser.parse_args()
    print(json.dumps(run(args.kernel, args.header), indent=2))
