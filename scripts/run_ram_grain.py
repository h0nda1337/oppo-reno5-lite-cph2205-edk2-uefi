#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Replay the diskless GRAIN boot and a failed SD read. Local QEMU fixtures only."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

import ram_grain_checks as grain
import run_ram_machine as machine
from run_ram_machine import build, checks, media, require, tables, virt, watch
from run_ram_order import ROOT, ordered

FD = '97fa3c61c52cd4457e20fc1910a160b9901d53a57d0af13aa1de243071bd950f'
FILES = {'LINUX.EFI': 'd55ff2639b77eeb05e52d9ec63f6da4ca9ee54f0fbe68fd2569d29c06080509e',
         'INITRD.GZ': '6a07f519a80ffc1e8a179b9d1d3589cf7e4872bbfa13faa5c6aa1460e653faa8'}
WATCH = machine.SOURCE.with_name('ram-grain-watch.c')
RECORD = virt.ROOT / 'evidence/ram-grain-2026-12-26.json'
# Standard/private interrupt IDs, index of EFI in the volume root, CPU access trace.
CASES = {'plain': (288, 1, False), 'watched': (288, 1, True), 'expanded': (512, 1, False),
         'late': (512, 16, False), 'late_watched': (512, 16, True), 'data-crc': (288, 1, False)}


def files():
    code = [build.TEMPLATE / n for n in (*build.FILES, 'board.dtsi')]
    return dict(**FILES, native_fd=FD, synthetic_fdt=checks.DT, entry_el1=tables.ENTRY_SHA,
                qemu_source=build.PIN, plugin_header=watch.HEADER, observer=build.sha(WATCH),
                machine={p.name: build.sha(p) for p in code})


def prepare(work, program, native, root, header):
    build.verified(native, FD)
    shutil.copyfile(native, work/'native.fd')
    machine.board_tree(work)
    tables.build_entry(work)
    watch.plugin(work, header, source=WATCH)
    require(virt.make_disk(work, root, 'grain') == FILES, 'Unexpected media')
    for binary in program.values():
        version = subprocess.check_output([binary, '--version'], timeout=30, text=True).splitlines()[0]
        require(version.split()[:4] == ['QEMU', 'emulator', 'version', '10.0.13'], 'Expected QEMU 10.0.13')
        subprocess.run([binary, '-machine', machine.MACHINE+',dumpdtb=virt.dtb', *machine.OPTIONS],
                       cwd=work, env=machine.environment('ok'), check=True, timeout=40, capture_output=True)
        machine.check_machine(virt.lk.parse_fdt((work/'virt.dtb').read_bytes()))
    data = (work/'linux.fat').read_bytes()
    sectors = media.layout(data, FILES, profile='grain')
    # The earlier PLACE experiment varied this directory order. Move EFI
    # to the start of sector two without changing either payload.
    first = ordered(data, False)
    start, end = ROOT+32, ROOT+17*32
    late = first[:start] + first[start+32:end] + first[start:start+32] + first[end:]
    other = media.layout(late, FILES, profile='grain')
    require(other == sectors and late[512*512:512*512+11] == b'EFI        ', 'Wrong late layout')
    other['metadata'].add(512)
    (work/'late.fat').write_bytes(late)
    return {1: sectors, 16: other}


def capture(stream, local, rows):
    def save(name, addr, length):
        dest = local / name
        reply = virt.qmp_command(stream, 'pmemsave', val=addr, size=length, filename=str(dest))
        require('return' in reply and dest.stat().st_size == length, 'Incomplete QMP capture')
        return dest.read_bytes()

    d = grain.screen.accounting(rows)
    raw = save('map', int(d['map_address'], 16)-40, 40+48*d['descriptors'])
    control = grain.reconcile(raw, rows)
    address = int(control['rsdp'], 16)
    acpi = checks.verify_acpi(save('acpi', address, 4096), address)
    return dict(efi=control, acpi=acpi)


def boot(work, program, sectors, name):
    count, pos, trace = CASES[name]
    scenario = 'data-crc' if name == 'data-crc' else 'ok'
    disk = work / ('linux.fat' if pos == 1 else 'late.fat')
    with tempfile.TemporaryDirectory(dir='/dev/shm', prefix='grain-') as tmp:
        local = Path(tmp)
        require(shutil.disk_usage(local).free > 128 << 20, 'Insufficient tmpfs space')
        for source in [disk, work/'native.fd', work/'board-lk.dtb', work/'el1.bin']:
            shutil.copyfile(source, local / ('linux.fat' if source == disk else source.name))
        build.verified(local/'native.fd', FD)
        result = dict(intids=count, efi_index=pos, case=scenario)
        rows, _, reset = machine.launch(
            program[count], local, scenario, None, profile='grain', panel_check=grain.screen.accounting,
            grain_plugin=work/'observer.so' if trace else None,
            read_map=(lambda *args: result.update(capture(*args))) if scenario == 'ok' else None)
        stats = media.validate((local/'summary').read_text(), sectors[pos], scenario)
        build.verified(local/'linux.fat', build.sha(disk))
        result.update(shutdown=reset, media=stats)
        if rows:
            result.update(screen=rows, linux=grain.screen.accounting(rows))
        else:
            result.update(stopped=list(media.CLOSED[scenario]))
        if trace:
            result['observer'] = grain.observe((local/'grain.tsv').read_text('ascii'))
        return result


def compare(cases):
    require(cases.keys() == CASES.keys(), 'Missing GRAIN case')
    for name, (ids, index, traced) in CASES.items():
        r = cases[name]
        bad = name == 'data-crc'
        require((r['intids'], r['efi_index'], 'observer' in r) == (ids, index, traced) and
                r['case'] == ('data-crc' if bad else 'ok') and r['shutdown'] == 'guest-reset',
                'Wrong model or shutdown')
        m = r['media']
        require(m['RAILS']['restored'] == m['MMIO']['wdt'] == m['MMIO']['plane'] == 1 and
                m['MSDC']['width'] == 4 and m['MSDC']['crc'] == int(bad) and
                m['gicd_typer2_read_as_zero'] == int(not bad), 'Unexpected bus results')
        if bad:
            require(r['stopped'] == list(media.CLOSED[name]) and
                    not {'linux', 'screen', 'acpi', 'efi'}.intersection(r) and
                    not any(m['volume']['observed'][n] for n in media.NAMES), 'Late CRC rejection')
            continue
        p, e, ac = grain.screen.accounting(r['screen']), r['efi'], r['acpi']
        require(p == r['linux'] and p['memtotal_kib'] == 4199936 and
                p['descriptors'] == (100 if ids == 288 else 96) and
                e['size'] == p['descriptors']*48 and e['size'] <= e['capacity'] and
                e['efi_fnv32'] == p['map_fnv32'] and e['rsdp'] == ac['rsdp'] and
                e['excluded_rounding_kib'] == 80 and e['full_granules_kib'] == 4220352 and
                (ac['cpus'], ac['psci'], ac['gic_version']) == (8, 'smc', 3) and
                m['volume']['observed'] == m['volume']['required'], 'Inconsistent GRAIN report')
        if traced:
            obs = r['observer']
            require(obs['loads'] and obs['stores'] and obs['split'] and not obs['invalid'] and
                    obs['swept_pages_read_and_written'] == 182725 and
                    (obs['fdt_read_kib'], obs['framebuffer_written_kib'], obs['excluded_rounding_touched_kib'])
                    == (20, 10200, 0), 'Invalid CPU trace')
    for ref, watched in (('plain', 'watched'), ('late', 'late_watched')):
        require(cases[ref] == {k: v for k, v in cases[watched].items() if k != 'observer'},
                'Observer altered the result')
    a, b, c = (cases[k]['linux'] for k in ('plain', 'expanded', 'late'))
    require(len({x['map_fnv32'] for x in (a, b, c)}) == 3 and
            a['pfn_fnv32'] != b['pfn_fnv32'] == c['pfn_fnv32'], 'Missing placement control')
    return dict(boots=len(cases), linux_boots=len(cases)-1, traced_boots=2,
                **{k: a[k] for k in ('memtotal_kib', 'delta_4g_total_kib', 'delta_match_kib')})


def report(cases):
    return dict(platform='QEMU 10.0.13 TCG', cpu=machine.OPTIONS[1], ram_mib=6144,
                linux='6.12.117', sha256=files(), summary=compare(cases), cases=cases)


def run(standard, expanded, native, root, header, jobs):
    program = {288: standard, 512: expanded}
    require(virt.ROOT in virt.OUT.resolve().parents and not standard.samefile(expanded),
            'Select the two local QEMU builds')
    virt.OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=virt.OUT, prefix='grain-') as tmp:
        work = Path(tmp).resolve()
        sectors = prepare(work, program, native, root, header)
        with ThreadPoolExecutor(max_workers=jobs) as pool:
            results = pool.map(lambda k: boot(work, program, sectors, k), CASES)
            return report(dict(zip(CASES, results, strict=True)))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--verify', action='store_true', help='Check the saved summary without starting QEMU')
    parser.add_argument('--jobs', type=int, choices=(1, 2, 3), default=1)
    parser.add_argument('inputs', nargs='*', type=Path, metavar='PATH')
    args = parser.parse_args()
    if args.verify and not args.inputs:
        saved = json.loads(RECORD.read_text())
        require(report(saved['cases']) == saved, 'Wrong GRAIN reference')
        print('GRAIN reference checks passed')
    elif len(args.inputs) == 5 and not args.verify:
        print(json.dumps(run(*(p.resolve(strict=True) for p in args.inputs), args.jobs), indent=2))
    else:
        parser.error('Use --verify or provide QEMU_288 QEMU_512 NATIVE_FD MEDIA_ROOT QEMU_PLUGIN_H')
