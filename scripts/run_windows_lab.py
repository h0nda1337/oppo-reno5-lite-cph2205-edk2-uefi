#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise the read-only desktop disk in QEMU using synthetic data only.

Run on a filesystem with sparse files. The fake data partition has only a
test boot sector and a known pattern. It cannot run Windows or install an OS.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from inspect_native_firmware import require_native_lab
import pack_windows_sd as disk
from ram_virt_checks import require
import run_sd_stream as stream
import run_winpe_lab as pe

ROOT = Path(__file__).resolve().parents[1]
SECTORS = 60456960
START = 'W46 START WINDOWS 11 ARM64 IN 12 SECONDS'
MEDIA_FAILURES = ('missing-part', 'missing-index', 'bad-prefix', 'bad-index', 'bad-page')
CASES = ('ok', 'one-bit', 'alt', 'no-hs', 'rx-guard', 'rx-sample', 'rx-data', 'rx-crc', 'rx-stop',
         *MEDIA_FAILURES)


def command(*args, timeout=90):
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL, timeout=timeout)


def card(work, parts):
    """Create a new sparse FAT32 file, with the partition offset used by this fixture."""
    image = work / 'linux.fat'
    with image.open('xb') as out:
        out.truncate(SECTORS * 512)
        out.seek(446)
        out.write(struct.pack('<B3sB3sII', 0, bytes(3), 12, b'\xfe\xff\xff', 2048, SECTORS - 2048))
        out.seek(510)
        out.write(b'\x55\xaa')
    part = str(image) + '@@1048576'
    command('mkfs.fat', '--invariant', '--offset=2048', '-h', '2048', '-s', '64', '-F', '32', image)
    command('mmd', '-i', part, '::/EFI', '::/EFI/OPPO', '::/EFI/OPPO/W11LAB46')
    for path in sorted(parts.glob('*.BIN')):
        require(path.is_file() and not path.is_symlink(), 'Packed input must be a regular file')
        command('mcopy', '-i', part, path, '::/EFI/OPPO/W11LAB46/', timeout=360)
    return image


def synthetic_table(raw):
    """New sparse test file. Keep both GPT headers and all GUIDs deterministic."""
    sectors = 138412032
    entries = bytearray(16384)
    for i, (kind, first, last) in enumerate((
            (disk.ESP_GUID, 2048, 526335),
            (disk.MSR_GUID, 526336, 559103),
            (disk.BASIC_GUID, 559104, 138409983))):
        struct.pack_into('<16s16sQQ', entries, 128 * i, kind.bytes_le, bytes([i + 1]) * 16, first, last)
    with raw.open('xb') as out:
        out.truncate(sectors * 512)
        out.seek(446)
        out.write(struct.pack('<B3sB3sII', 0, bytes(3), 238, b'\xff\xff\xff', 1, sectors - 1))
        out.seek(510)
        out.write(b'\x55\xaa')
        for current, other, pos in ((1, sectors - 1, 2), (sectors - 1, 1, sectors - 33)):
            header = bytearray(struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 65536, 92, 0, 0,
                                           current, other, 34, sectors - 34, b'Test fixture 046',
                                           pos, 128, 128, disk.checksum(entries)))
            struct.pack_into('<I', header, 16, disk.checksum(header))
            out.seek(current * 512)
            out.write(header)
            out.seek(pos * 512)
            out.write(entries)


def synthetic(work):
    """Construct an independent 66 GiB GPT with two widely separated test patterns."""
    esp = work / 'esp.fat'
    with esp.open('xb') as out:
        out.truncate(256 << 20)
    command('mkfs.fat', '--invariant', '-F', '32', '-s', '2', '-h', '2048', esp)
    command('mmd', '-i', esp, '::/EFI', '::/EFI/Microsoft', '::/EFI/Microsoft/Boot')
    boot = pe.compile_loader(work, 'windows-loader.c')
    command('mcopy', '-i', esp, boot, '::/EFI/Microsoft/Boot/bootmgfw.efi')
    # No BOOTAA64, WIM or real NTFS volume is needed by the synthetic application.
    raw = work / 'test.raw'
    synthetic_table(raw)
    with raw.open('r+b') as out, esp.open('rb') as source:
        for number in range(esp.stat().st_size // disk.PAGE):
            data = disk.read_at(source, number * disk.PAGE, disk.PAGE)
            if data != disk.ZERO:
                out.seek((1 << 20) + number * disk.PAGE)
                out.write(data)
        out.seek(559104 * 512)
        out.write(b'\xebR\x90NTFS    \x00\x02' + bytes(497) + b'\x55\xaa')
        for lba in (559104 + 127, 134217728 + 127):
            out.seek(lba * 512)
            out.write(bytes((i * 11 + 46) & 255 for i in range(393 * 512)))
    parts = work / 'pieces'
    manifest = disk.pack(raw, parts)
    card(work, parts)
    return manifest['packed_pages']


def damaged_media(program, work, case):
    """Use a fresh card for each failure. Keep a plausible second boot path present."""
    with tempfile.TemporaryDirectory(dir=work) as name:
        here = Path(name)
        for item in ('board-lk.dtb', 'native.fd', 'el1.bin'):
            os.link(work / item, here / item)
        pieces = here / 'pieces'
        pieces.mkdir()
        for src in (work / 'pieces').glob('*.BIN'):
            if (case == 'missing-index' and src.name == 'INDEX.BIN' or
                    case == 'missing-part' and src.name == 'PART00.BIN'):
                continue
            data = bytearray(src.read_bytes())
            if case == 'bad-index' and src.name == 'INDEX.BIN':
                data[64] ^= 1
            if case == 'bad-prefix' and src.name == 'PART00.BIN':
                data[512] ^= 1
            if case == 'bad-page' and src.name == 'PART00.BIN':
                # Both pilot reads still agree. The index must reject this page.
                data[disk.PAGE - 1] ^= 1
            (pieces / src.name).write_bytes(data)
        image = card(here, pieces)
        part = str(image) + '@@1048576'
        command('mmd', '-i', part, '::/EFI/BOOT', '::/sources')
        command('mcopy', '-i', part, work / 'boot.efi', '::/EFI/BOOT/BOOTAA64.EFI')
        command('mcopy', '-i', part, work / 'pieces/PART00.BIN', '::/sources/boot.wim')
        return stream.boot(program, here, 'ok', desktop=True)


def check(rows, reason, log, case, pages):
    report, used = stream.read_metrics(log, dict(pe.OPAQUE_COLUMNS, CARD='sectors used'))
    require(report['CARD']['sectors'] == SECTORS and 0 < used <= SECTORS, 'Unexpected card geometry')
    require(reason == 'guest-reset' and report['MMIO']['wdt'] == 1 and
            report['RAILS']['restored'] == 1, 'Missing reset or bus cleanup')
    pe.validate_display(rows, report, case, True)
    dma = report['DMA']
    pending = int(case == 'rx-stop')
    transactions = report['STREAM']
    require(transactions['pending'] == pending and transactions['largest'] <= 1024 and
            transactions['batches'] == transactions['stops'] + pending == transactions['checks'] + pending,
            'Unexpected transfer length or stop')
    require(dma['starts'] == dma['stops'] == dma['restored'] + pending and
            dma['active'] == dma['programmed'] == pending, 'Unexpected DMA history')
    messages = [line for line in rows if line.startswith('W46 ')]
    if case == 'ok':
        require(dma['sample'] == 1 and dma['starts'] > 33 and report['MSDC']['crc'] == 0 and
                dma['blocks'] > 32772 and len(messages) == 8 and
                messages[0] == pe.SETUP.replace('PE43', 'W46') and messages[1].startswith('W46 GPT KIBPS ') and
                messages[2:6] == [pe.GATE.replace('PE43', 'W46'), 'W46 SD FILE MAP SUCCESS',
                                  f'W46 GPT NTFS RO SUCCESS PAGES {pages}', 'W46 VIRTUAL ESP SUCCESS'] and
                messages[6].startswith('W46 EFI KIB ') and messages[7] == START,
                f'Desktop fixture did not reach the loader: {messages}')
    else:
        stop = pe.STOP.replace('PE43', 'W46')
        require(not any('LOADIMAGE' in r or 'STARTIMAGE' in r for r in rows),
                'Firmware attempted to load a file after a failed check')
        if case == 'one-bit':
            require(messages == [stop] and not dma['starts'] and report['MSDC']['width'] == 1,
                    f'Missing one-bit rejection: {messages}')
        elif case in MEDIA_FAILURES:
            rejection = 'NOT FOUND' if case.startswith('missing-') else 'CRC ERROR'
            if case == 'bad-prefix':
                rejection = 'COMPROMISED DATA'
            end = ['W46 VIRTUAL ESP ' + rejection, stop]
            if case in ('missing-part', 'bad-prefix'):
                require(not dma['starts'] and
                        messages == [f'W46 READ GATE={rejection} CMD 0 INT 00000000', *end],
                        f'Unexpected prefix failure: {messages}')
            else:
                mapping = 'SUCCESS' if case == 'bad-page' else rejection
                require(len(messages) == 6 and messages[0] == pe.SETUP.replace('PE43', 'W46') and
                        messages[1].startswith('W46 GPT KIBPS ') and
                        messages[2:] == [pe.GATE.replace('PE43', 'W46'), 'W46 SD FILE MAP ' + mapping, *end],
                        f'Unexpected virtual disk failure: {messages}')
        else:
            # The ESP status propagates the earlier gate failure, including its EFI status.
            fault = pe.ERRORS[case]
            require(messages[-3:] == ['W46 READ GATE=' + fault,
                                     'W46 VIRTUAL ESP ' + fault.split(' CMD ')[0], stop] and
                    not any(' START ' in r or ' FILE MAP ' in r or ' GPT NTFS ' in r for r in messages),
                    f'Incorrect SD rejection: {messages}')
    return dict(case=case, reset=reason, messages=messages, **report)


def run(program, native, cases, jobs):
    version = subprocess.check_output([program, '--version'], text=True).splitlines()[0]
    require(version.split()[:4] == ['QEMU', 'emulator', 'version', '10.0.13'], 'Unexpected QEMU')
    report = require_native_lab(native.read_bytes())
    require(report['sd_windows_lab'] and report['sd_winpe_opaque_lab'], 'Expected the desktop firmware')
    require(cases and set(cases) <= set(CASES) and len(cases) == len(set(cases)), 'Unexpected test list')
    with tempfile.TemporaryDirectory(prefix='w46-') as tmp:
        work = Path(tmp)
        (work / 'native.fd').write_bytes(native.read_bytes())
        stream.machine.build.verified(work / 'native.fd', report['fd_sha256'])
        stream.rate_tree(work)
        stream.machine.tables.build_entry(work)
        pages = synthetic(work)

        def one(case):
            if case in MEDIA_FAILURES:
                rows, reason, log = damaged_media(program, work, case)
            else:
                rows, reason, log = stream.boot(program, work, case, desktop=True)
            return check(rows, reason, log, case, pages)

        with ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(one, cases))
    return dict(version=version, fd_sha256=report['fd_sha256'], cases=results)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('program', type=Path)
    parser.add_argument('native', type=Path)
    parser.add_argument('--cases', nargs='+', choices=CASES, default=CASES)
    parser.add_argument('--jobs', type=int, choices=range(1, 5), default=1)
    args = parser.parse_args()
    print(json.dumps(run(args.program.resolve(), args.native, args.cases, args.jobs), indent=2))
