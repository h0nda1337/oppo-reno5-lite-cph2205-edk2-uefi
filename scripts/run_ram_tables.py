#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check the unmodified virtual AUDIT firmware at EL1 and EL2 on diskless QEMU."""
import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

import ram_table_checks as tables
from ram_virt_checks import require
import run_ram_watch as w
import run_ram_virt as v

SOURCE = w.SOURCE.with_name('ram-table-watch.c')
ENTRY = w.SOURCE.with_name('virt-el1.S')
ENTRY_SHA = '356a463d4e18ad52c521b8c9ca353542c5d137b486e860155ac50e537c4699c1'
RAM = 6 << 30


def build_entry(work):
    subprocess.run(['aarch64-linux-gnu-gcc', '-c', ENTRY, '-o', 'el1.o'], cwd=work, check=True, timeout=30)
    subprocess.run(['aarch64-linux-gnu-objcopy', '-O', 'binary', '-j', '.text', 'el1.o', 'el1.bin'],
                   cwd=work, check=True, timeout=30)
    data = (work / 'el1.bin').read_bytes()
    require(len(data) == 100 and v.digest(data) == ENTRY_SHA, 'Check the QEMU EL1 fixture')


def loaders(level):
    require(level in (1, 2) and v.LOADER[-2:] == ['-device', 'loader,addr=0x4006fffc,cpu-num=0'],
            'Unknown QEMU entry')
    if level == 2:
        return list(v.LOADER)
    return v.LOADER[:-1] + ['loader,file=el1.bin,addr=0x40060000,force-raw=on',
                            '-device', 'loader,addr=0x40060000,cpu-num=0']


@contextmanager
def launch(work, args, level, mode):
    require(mode in ('tables', 'exit', 'reuse'), 'Unknown guest observer')
    # Only the disposable guest RAM and short-lived observations use tmpfs.
    # Avoid reading arbitrary guest VAs through a translation we are testing.
    with tempfile.TemporaryDirectory(dir='/dev/shm', prefix='ram-tables-') as tmp:
        local = Path(tmp)
        require(shutil.disk_usage(local).free > RAM + (32 << 20), 'Need 6 GiB plus scratch space in /dev/shm')
        with (local / 'virt.ram').open('xb') as ram:
            os.fchmod(ram.fileno(), 0o600)
            ram.truncate(RAM)
        plugins = ['-plugin', f'./observer.so,fixture={mode}']
        extra = ()
        if mode == 'reuse':
            extra = ('table.so', 'load.so')
            plugins.extend(['-plugin', './table.so,fixture=tables', '-plugin', './load.so,fixture=load'])
        for name in ('observer.so', 'handoff.dtb', 'virtual.fd', 'linux.fat', 'el1.bin', *extra):
            (local / name).symlink_to(work / name)
        cmd = [v.QEMU, '-machine', v.MACHINE + ',memory-backend=ram',
               '-object', 'memory-backend-file,id=ram,size=6144M,mem-path=virt.ram,share=on',
               *args, '-kernel', 'virtual.fd', *loaders(level), '-serial', f'file:{local}/serial',
               '-qmp', f'unix:{local}/qmp,server=on,wait=off', *plugins]
        with subprocess.Popen(cmd, cwd=local) as guest:
            try:
                yield guest, local
            finally:
                if guest.poll() is None:
                    guest.kill()


def capture(work, args, level, ref, mode):
    require(mode in ('tables', 'exit'), 'Expected the AUDIT screen')
    with launch(work, args, level, mode) as (guest, local):
        screen = v.wait_report(guest, local, 'audit')
        require(guest.wait(timeout=10) == 0, 'Nonzero QEMU exit')
        raw = (local / 'serial').read_bytes()
        uart = raw.decode('ascii').splitlines()
        linux, trace = w.audit.cross_check(screen, uart)
        require(screen == ref['screen'] and linux == ref['linux'] and trace == ref['trace'],
                'Virtual AUDIT outcome changed')
        return (local / 'maps.tsv').read_text(), raw


def boot(work, args, level, ref):
    report, raw = capture(work, args, level, ref, 'tables')
    result, leaves = tables.analyze(report, raw.decode('ascii').splitlines(), level)
    result.update(memtotal_kib=ref['linux']['memtotal_kib'], reset=True)
    return result, leaves, raw


def run(media, header):
    require(v.ROOT in v.OUT.resolve().parents, 'Virtual build outside project')
    v.OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=v.OUT, prefix='tables-') as directory:
        work = Path(directory).resolve()
        ref, version, args, original, hashes = w.setup(work, media, header, source=SOURCE)
        (work / 'handoff.dtb').write_bytes(original)
        build_entry(work)
        one, leaves, serial = boot(work, args, 1, ref)
        two, other, second_serial = boot(work, args, 2, ref)
        require(serial == second_serial and leaves == other, 'EL1 and EL2 translations or UART differ')
        normalized = b''.join(struct.pack('<QQBBB', *leaf) for leaf in leaves)
        return dict(scope='QEMU virt AUDIT v2 only. No phone or physical DMA.',
                    window='BEGIN 1 through END 5, before StartImage. Ten snapshots per boot.',
                    qemu=version, sha256=hashes, plugin_header_sha256=w.HEADER,
                    source_sha256=v.digest(SOURCE.read_bytes()), entry_el1_sha256=ENTRY_SHA,
                    uart_sha256=v.digest(serial), normalized_leaves_sha256=v.digest(normalized),
                    identical_leaves=len(leaves), identical_screen_lines=len(ref['screen']), boots=[one, two])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path, help='Virtual AUDIT media folder')
    parser.add_argument('header', type=Path, help='Pinned QEMU 10.0.13 qemu-plugin.h')
    args = parser.parse_args()
    print(json.dumps(run(args.media, args.header), indent=2))
