#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run paired PC-only QEMU guests. The observer never enters a device package."""
import argparse
import gzip
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

from build_ram_virt import OUT, ROOT
from ram_virt_checks import check_trace, require
from recovery_image import Entry, pack_newc
import run_ram_virt as virt

SIZE = (2 << 20) + 32
MARKER = b'VIRT RAM REPORT!'
ADDRESS = 0x76520000 + virt.STRIDE * 1200


def decode_frame(raw):
    require(len(raw) == SIZE, 'Truncated virtual framebuffer')
    if not raw.startswith(MARKER):
        return None
    length, = struct.unpack_from('<I', raw, 16)
    require(0 < length < SIZE - 32, 'Invalid page report length')
    data = raw[32:32+length].decode('ascii')
    require(data.startswith('LOG\n') and data.endswith('\nEND 0\n'), 'Guest metadata unavailable')
    return data


def observe(guest, local):
    return virt.wait_payload(guest, local, ADDRESS, SIZE, decode_frame)


def build_archive(work):
    init = work / 'init'
    subprocess.run(['aarch64-linux-gnu-gcc', '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror',
                    '-static', 'scripts/qemu-hardware/virt-pages.c', '-o', str(init)], cwd=ROOT, check=True)
    return pack_init(init)


def pack_init(init):
    entries = [Entry(name, (i, 0o040755 if i > 1 else 0o100755, 0, 0, 2 if i > 1 else 1,
                            0, 0, 0, 0, 0, 0, 0, 0), b'' if i > 1 else init.read_bytes())
               for i, name in enumerate(('init', 'proc', 'sys', 'dev'), 1)]
    archive = pack_newc(entries)
    plain = subprocess.check_output(['gzip', '-n'], input=archive)
    aligned = plain.ljust((len(plain)+4095)//4096*4096, b'\0')
    require(len(plain) % 4096 and gzip.decompress(plain) == gzip.decompress(aligned) == archive,
            'Need a partial final page and identical CPIO contents')
    return plain, aligned


def stage_media(work, kernel, mode, initrd):
    media = work / 'EFI' / 'OPPO' / mode.upper()
    media.mkdir(parents=True, exist_ok=True)
    expected = {'LINUX.EFI': virt.reference(mode)[1]['LINUX.EFI'], 'INITRD.GZ': virt.digest(initrd)}
    if not (media / 'LINUX.EFI').exists():
        require(kernel.is_file() and 0 < kernel.stat().st_size < 64 << 20, 'Invalid Linux image')
        shutil.copyfile(kernel, media / 'LINUX.EFI')
    (media / 'INITRD.GZ').write_bytes(initrd)
    return expected


def capture(work, kernel, mode, initrd, *, verbose=False, low_windows=None):
    expected = stage_media(work, kernel, mode, initrd)
    data, uart, hashes = virt.boot_guest(work, mode, expected, observe, verbose=verbose,
                                         low_windows=low_windows)
    if not verbose:
        check_trace(uart, mode, low_windows=low_windows)
    return data, uart, hashes


def compare_traces(work, kernel, plain, runs):
    import ram_virt_memblock as trace
    results = {}
    for mode in ('edge', 'slot'):
        data, uart, hashes = capture(work, kernel, mode, plain, verbose=True)
        stats = trace.compare(data, uart, mode, len(plain), runs[mode])
        results[mode] = dict(shutdown='guest-reset', sha256=hashes, **stats)
    changes = {k: v - results['edge']['page_totals_kib'][k]
               for k, v in results['slot']['page_totals_kib'].items()}
    require(changes.pop('early_page_tables') == 72 and not any(changes.values()),
            'Early page-table delta differs from the observed cost')
    require(results['edge']['small_and_shared_kib'] == results['slot']['small_and_shared_kib'],
            'Small reservations differ')
    return dict(**results, extra_table_pages=18, extra_table_kib=72)


def main(kernel, with_trace):
    import ram_page_accounting as pa
    from linux_ram_accounting import edge_accounting, slot_accounting
    require(ROOT in OUT.resolve().parents, 'Use the project build directory')
    OUT.mkdir(parents=True, exist_ok=True)
    runs = {}
    summary = dict(scope='Synthetic QEMU guests only. Metadata, no physical RAM content. '
                         'Observer archive differs from the phone measurements.',
                   qemu=subprocess.check_output([virt.QEMU, '--version'], text=True).splitlines()[0],
                   page_bytes=4096, runs=[])
    with tempfile.TemporaryDirectory(dir=OUT) as tmp:
        work = Path(tmp)
        plain, padded = build_archive(work)
        for mode, name, payload in [('edge', 'edge', plain), ('slot', 'slot', plain),
                                    ('slot', 'padded', padded)]:
            data, uart, hashes = capture(work, kernel, mode, payload)
            stats, areas = pa.inspect(data, uart, mode, len(payload))
            ref = virt.reference(mode)[0]
            expected = (slot_accounting if mode == 'slot' else edge_accounting)(ref)
            require(stats['linux']['memtotal_kib'] == expected['memtotal_kib'] + (4 if name == 'padded' else 0)
                    and stats['linux']['present_kib'] == expected['present_kib']
                    and stats['efi']['general_kib'] == expected['efi_total_kib'], 'Reference mismatch')
            runs[name] = stats, areas
            summary['runs'].append(dict(profile=name.upper(), shutdown='guest-reset',
                                        initrd_bytes=len(payload), sha256=hashes, **stats))
        summary['controls'] = pa.pair(runs['edge'], runs['slot'], runs['padded'])
        if with_trace:
            summary['trace'] = compare_traces(work, kernel, plain, runs)
    return summary


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path, help='pinned Linux arm64 Image')
    parser.add_argument('--trace', action='store_true', help='also compare two instrumented FD builds')
    args = parser.parse_args()
    print(json.dumps(main(args.image, args.trace), indent=2))
