#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Synthetic AArch64 guest allocating 3.5 GiB. No physical target or Android packaging."""
import argparse
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile

from ram_virt_checks import check_trace, decode, require
import run_ram_pages as pages
import run_ram_virt as v
import run_ram_watch as watch
import ram_load_checks as checks

DIR = Path(__file__).resolve().parent
GUEST = DIR / 'qemu-hardware'
SOURCE = GUEST / 'ram-load-watch.c'
SIZE = 8192


def frame(raw, size=SIZE):
    require(len(raw) == size, 'Short guest frame')
    if not raw.startswith(pages.MARKER):
        return None
    length, = struct.unpack_from('<I', raw, 16)
    require(0 < length < size - 32, 'Invalid guest report size')
    return raw[32:32+length].decode('ascii')


def build_word_test(work, guest, *, pfns=False):
    """Use ELF symbols of the local non-PIE build to limit TCG callbacks to two instructions."""
    flags = ['aarch64-linux-gnu-gcc', '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror',
             '-static', '-fno-pie', '-no-pie']
    # GCC otherwise leaves a random temporary assembler object name in
    # the ELF symbol table and in the compressed archive.
    if pfns:
        flags.append('-DOPPO_VIRT_PFNS')
    subprocess.run([*flags, '-c', str(GUEST / 'virt-load.S'), '-o', 'virt-load.o'],
                   cwd=work, check=True, timeout=90)
    for name, src in (('check', DIR / 'test_virt_load.c'), ('init', guest)):
        subprocess.run([*flags, str(src), 'virt-load.o', '-o', name],
                       cwd=work, check=True, timeout=90)
    result = subprocess.check_output(['qemu-aarch64', './check'], cwd=work, timeout=30)
    require(b'passed 6146 single-bit changes' in result, 'Guest loop unit test failed')
    nm = subprocess.check_output(['aarch64-linux-gnu-nm', 'init'], cwd=work, text=True, timeout=30)
    symbols = {}
    for key in ('store', 'read'):
        matches = re.findall(r'^([0-9a-f]{16}) T load_test_' + key + '$', nm, re.M)
        require(len(matches) == 1, 'Invalid guest load symbol')
        address = int(matches[0], 16)
        require(0x400000 <= address < 0x500000 and not address % 4, 'Unexpected label position')
        symbols[key] = address
    require(symbols['read'] - symbols['store'] == 32, 'Unexpected loop layout')
    markers = ''.join(f'#define {key.upper()}_PC {value:#x}\n' for key, value in symbols.items())
    if pfns:
        markers += '#define OPPO_VIRT_PFNS\n'
    (work / 'load-markers.h').write_text(markers)


def compile_guest(work, kernel, *, pfns=False):
    build_word_test(work, GUEST / 'virt-load.c', pfns=pfns)
    archive = pages.pack_init(work / 'init')[0]
    target = work / 'EFI/OPPO/AUDIT'
    target.mkdir(parents=True)
    require(kernel.is_file() and 0 < kernel.stat().st_size < 64 << 20, 'Bad kernel size')
    image = kernel.read_bytes()
    require(v.digest(image) == v.reference('audit')[1]['LINUX.EFI'], 'Unexpected Linux build')
    (target / 'LINUX.EFI').write_bytes(image)
    (target / 'INITRD.GZ').write_bytes(archive)
    return archive


def capture(work, kernel, header, *, pfns=False, trace_sha=None):
    archive = compile_guest(work, kernel, pfns=pfns)
    ref, version, args, _, hashes = watch.setup(work, work, header, source=SOURCE, test_archive=archive)
    if trace_sha is not None:
        traced = (v.OUT / 'traced' / 'audit-qemu-only.fd').read_bytes()
        v.check_virtual_entry(traced)
        require(pfns and v.digest(traced) == trace_sha, 'Unexpected virtual trace firmware')
        hashes['qemu_only_fd'] = trace_sha
        (work / 'virtual.fd').write_bytes(traced)
    size = pages.SIZE if pfns else SIZE
    with tempfile.TemporaryDirectory(dir='/tmp') as tmp:
        local = Path(tmp)
        cmd = [v.QEMU, '-machine', v.MACHINE, *args, '-kernel', 'virtual.fd', *v.LOADER,
               '-serial', f'file:{local}/serial', '-qmp', f'unix:{local}/qmp,server=on,wait=off',
               '-plugin', './observer.so,fixture=load']
        with subprocess.Popen(cmd, cwd=work) as guest:
            try:
                data = v.wait_payload(guest, local, pages.ADDRESS, size,
                                      lambda raw: frame(raw, size), timeout=600)
                require(guest.wait(timeout=15) == 0, 'Nonzero QEMU exit')
            finally:
                if guest.poll() is None:
                    guest.kill()
        uart = (local / 'serial').read_text().splitlines()
    return ref, version, hashes, data, uart, len(archive)


def boot(work, kernel, header):
    ref, version, hashes, data, uart, _ = capture(work, kernel, header)
    trace = check_trace(uart, 'slot')
    require(trace == ref['trace'], 'Different EDK2 memory accounting')
    _, stages = decode(uart)
    metrics = checks.parse_guest(data.splitlines(), ref['linux']['memtotal_kib'])
    footprint = checks.parse_load((work / 'load.tsv').read_text().splitlines(), stages[5])
    return dict(scope='QEMU only. Anonymous user allocation in a custom Linux PID 1, one CPU online.',
                limits='A single synthetic boot. Counts may vary. Not hardware, DMA, or a full memory test.',
                qemu=version, inputs=hashes, plugin_header_sha256=watch.HEADER,
                observer_source_sha256=v.digest(SOURCE.read_bytes()), guest_reset=True,
                same_five_stage_accounting=True, guest=metrics, cpu=footprint)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path)
    parser.add_argument('header', type=Path)
    args = parser.parse_args()
    require(v.ROOT in v.OUT.resolve().parents, 'Virtual build outside project')
    with tempfile.TemporaryDirectory(dir=v.OUT) as tmp:
        print(json.dumps(boot(Path(tmp), args.kernel, args.header), indent=2))


if __name__ == '__main__':
    main()
