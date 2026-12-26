#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Replay the BANK payload with the unmodified native AUDIT v2 FD on synthetic hardware."""
import argparse
import gzip
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

import linux_ram_banks as bank
import ram_load_checks as load
from recovery_image import parse_newc
import run_ram_machine as machine
from run_ram_machine import build, checks, media, require, tables, virt, watch

CONTROL = virt.ROOT / 'evidence/ram-machine-2026-12-25.json'
SOURCE = watch.SOURCE.with_name('ram-load-watch.c')


def instrument(work, root, header):
    archive = root / 'EFI/OPPO/AUDIT/INITRD.GZ'
    build.verified(archive, bank.ARCHIVE)
    require(archive.stat().st_size == bank.SIZE, 'Archive size changed')
    entries = parse_newc(gzip.decompress(archive.read_bytes()))
    require([item.name for item in entries] == ['init', 'proc', 'sys', 'dev'], 'Unexpected initrd layout')
    (work / 'init').write_bytes(entries[0].data)
    nm = subprocess.check_output(['aarch64-linux-gnu-nm', 'init'], cwd=work, text=True, timeout=20)
    symbols = {}
    for key in ('store', 'read'):
        found = re.findall('^([0-9a-f]{16}) T load_test_' + key + '$', nm, re.M)
        require(len(found) == 1, 'Missing or duplicate loop symbol')
        symbols[key] = int(found[0], 16)
    require(0x400000 <= symbols['store'] < 0x500000 and symbols['read'] == symbols['store'] + 32 and
            not symbols['store'] % 4, 'Bad BANK instruction pair')
    text = ''.join(f'#define {name.upper()}_PC {address:#x}\n' for name, address in symbols.items())
    (work / 'load-markers.h').write_text(text)
    (work / 'observer.so').rename(work / 'native.so')
    watch.plugin(work, header, source=SOURCE)
    (work / 'observer.so').rename(work / 'load.so')
    return {key: hex(value) for key, value in symbols.items()}


def compare_pages(measured, start, final, transactions, handoff):
    """Count the observed word accesses independently of Linux's PFN decoder."""
    cpu = load.parse_load(transactions, start)
    used = load.used_ranges(transactions)
    require(not load.lk.subtract(used, load.select(final, 'E', ids=load.EFI)), 'PFN outside accepted RAM')
    counts = {kind: len(load.select(final, 'E', ids=[int(kind)])) for kind in bank.TYPES}
    require(counts == measured['by_type'] and sum(counts.values()) == len(final) == measured['descriptors'],
            'Accepted EFI type counts changed')
    sizes = handoff['final_by_type_kib']
    require({str(k): sizes[str(k)] for k in load.EFI} == measured['general_by_type_kib'],
            'Wrong final per-type KiB')
    by_type = {name: load.b.KIB(load.lk.intersect(used, load.select(final, 'E', ids=[kind])))
               for kind, name in load.EFI.items()}
    require(sum(by_type.values()) == bank.SAMPLE, 'Unclassified transactions')
    pins = cpu['previously_held_kib']
    rows = dict(below_4g=cpu['below_4g_kib'], above_4g=cpu['above_4g_kib'], tail=cpu['tail_kib'],
                slot=pins['slot'], rank=pins['rank'], gap=pins['gap'], edges=pins['edge_low']+pins['edge_high'])
    require(all(measured['load_kib'][k] == v for k, v in rows.items()), 'PFN counters disagree with TCG')
    return dict(**cpu, accepted_efi_kib=by_type, descriptor_counts=counts)


def replay(work, program, sectors, baseline, observed, *, shifted=False):
    with tempfile.TemporaryDirectory(dir='/dev/shm', prefix='native-bank-') as tmp:
        local = Path(tmp)
        require(shutil.disk_usage(local).free > (tables.RAM if observed else 0) + (128 << 20),
                'Insufficient tmpfs space')
        for name in ('linux.fat', 'board-lk.dtb', 'native.fd', 'el1.bin'):
            shutil.copyfile(work / name, local / name)
        plugin = work / 'native.so' if observed else None
        loops = work / 'load.so' if observed else None
        panel, debug, shutdown = machine.launch(program, local, 'ok', plugin,
                                                 panel_check=bank.accounting, load_plugin=loops,
                                                 shifted=shifted)
        io = media.validate((local / 'summary').read_text(), sectors, 'ok')
        build.verified(local / 'linux.fat', build.sha(work / 'linux.fat'))
        measured = bank.accounting(panel)
        result = dict(shutdown=shutdown, screen=panel, counters=measured, media=io)
        if observed:
            reports = ((local / (name + '.tsv')).read_text() for name in ('checkpoints', 'maps', 'watch', 'exit'))
            with (work / 'linux.fat').open('rb') as disk:
                disk.seek(min(sectors['LINUX.EFI']) * 512)
                header = disk.read(4096)
            # The BANK panel replaces the DXE counters. Use the previous native
            # control as a reference and check those fields against this trace.
            proof, start, final = checks.observe(*reports, 1, baseline['linux'], header, bank.ARCHIVE, bank.SIZE)
            exit_proof = proof['exit_boot_services']
            pointer = proof['trace']['acpi']['rsdp']
            require('OS ACPI INSTALLED=1 RSDP=' + pointer[2:].upper() + ' PAGES=1 BYTES=1528' in debug,
                    'ACPI readback mismatch')
            transactions = (local / 'load.tsv').read_text().splitlines()
            result['observed'] = compare_pages(measured, start, final, transactions, exit_proof)
            require(exit_proof['accepted_map_sha256'] ==
                    baseline['observer']['exit_boot_services']['accepted_map_sha256'], 'Native EFI map changed')
            result['handoff'] = exit_proof
            result['matched_native_map'] = True
        return result


def run(program, native, root, header):
    require(virt.ROOT in virt.OUT.resolve().parents, 'Build outside project')
    virt.OUT.mkdir(parents=True, exist_ok=True)
    baseline = json.loads(CONTROL.read_text())
    with tempfile.TemporaryDirectory(dir=virt.OUT, prefix='ram-bank-') as d:
        work = Path(d).resolve()
        version, stamps, sectors = machine.prepare(work, program, native, root, header, archive=bank.ARCHIVE)
        require(version == baseline['qemu'] and stamps == baseline['sha256'] | {'INITRD.GZ': bank.ARCHIVE},
                'Changed AUDIT control inputs')
        symbols = instrument(work, root, header)
        cases = [replay(work, program, sectors, baseline['accepted'], trace) for trace in (True, False)]
        stable = ('memtotal_kib', 'managed_kib', 'descriptors', 'by_type', 'general_by_type_kib')
        require(all(cases[0]['counters'][k] == cases[1]['counters'][k] for k in stable) and
                cases[0]['media'] == cases[1]['media'] and
                cases[0]['counters']['memtotal_kib'] == baseline['accepted']['linux']['memtotal_kib'],
                'Observer, geometry or kernel accounting drift')
        return dict(scope='Two synthetic EL1 boots of native AUDIT v2 with the BANK initrd, one with TCG observers.',
                    limits='No physical board, timing, DMA or owner-release evidence. PFN placement can vary.',
                    qemu=version, control=CONTROL.name, sha256=stamps, load_observer_sha256=build.sha(SOURCE),
                    symbols=symbols, guest_resets=len(cases), boots=cases)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('program', 'fd', 'root', 'header'):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    print(json.dumps(run(args.program.resolve(), args.fd, args.root.resolve(), args.header), indent=2))
