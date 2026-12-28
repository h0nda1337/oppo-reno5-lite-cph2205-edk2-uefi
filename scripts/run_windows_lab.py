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
import pack_windows_update as patch
from ram_virt_checks import require
import run_sd_stream as stream
import run_winpe_lab as pe

ROOT = Path(__file__).resolve().parents[1]
SECTORS = 60456960
START = 'W46 START WINDOWS 11 ARM64 IN 12 SECONDS'
MEDIA_FAILURES = ('missing-part', 'missing-index', 'bad-prefix', 'bad-index', 'bad-page')
PAIR_FAILURES = ('missing-base-index', 'missing-base-part', 'bad-base-index', 'wrong-base', 'bad-base-page')
CASES = ('ok', 'one-bit', 'alt', 'no-hs', 'rx-guard', 'rx-sample', 'rx-data', 'rx-crc', 'rx-stop',
         *MEDIA_FAILURES)


# Stage, observed chip ID, number of attempted indexed transactions.
TOUCH_FAULTS = {'wrong-id': (8, '5453', 2), 'busy': (3, '0000', 0), 'mux': (1, '0000', 0),
                'nack': (6, '0000', 1), 'timeout': (6, '0000', 1)}


def command(*args, timeout=90):
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL, timeout=timeout)


def card(work, parts, update=None, *, first_lba=2048, cluster_sectors=64, part_type=12):
    """Make a synthetic FAT32 image. Never take a device path or change an existing file."""
    require(first_lba in (2048, 8192) and cluster_sectors in (8, 16, 32, 64, 128)
            and part_type in (11, 12), 'Unknown test geometry')
    image = work / 'linux.fat'
    with image.open('xb') as out:
        out.truncate(SECTORS * 512)
        out.seek(446)
        out.write(struct.pack('<B3sB3sII', 0, bytes(3), part_type, b'\xfe\xff\xff',
                              first_lba, SECTORS - first_lba))
        out.seek(510)
        out.write(b'\x55\xaa')
    part = str(image) + '@@' + str(first_lba * 512)
    command('mkfs.fat', '--invariant', f'--offset={first_lba}', '-h', str(first_lba),
            '-s', str(cluster_sectors), '-F', '32', image)
    command('mmd', '-i', part, '::/EFI', '::/EFI/OPPO')
    for folder, name in ((parts, 'W11LAB46'), (update, 'W11LAB47')):
        if folder is None:
            continue
        prefix = '::/EFI/OPPO/' + name
        command('mmd', '-i', part, prefix)
        for path in sorted(folder.glob('*.BIN')):
            require(path.is_file() and not path.is_symlink(), 'Packed input must be a regular file')
            command('mcopy', '-i', part, path, prefix + '/', timeout=360)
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


def synthetic(work, paired=False):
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
    if not paired:
        manifest = disk.pack(raw, parts)
        card(work, parts)
        return manifest['packed_pages']
    # Break part of the first pattern in the parent, create one old page
    # to clear and leave the high pattern intact. The loader checks both.
    pos = (559104 + 128) * 512
    with raw.open('r+b') as f:
        pattern = disk.read_at(f, pos, disk.PAGE)
        f.seek(pos)
        f.write(disk.ZERO)
        f.seek(3 << 30)
        f.write(b'old page')
    manifest = disk.pack(raw, parts)
    with raw.open('r+b') as f:
        f.seek(pos)
        f.write(pattern)
        f.seek(3 << 30)
        f.write(disk.ZERO)
    update = work / 'update'
    new = patch.pack(raw, parts, update, disk.budget_pages(128))
    card(work, parts, update)
    return manifest['packed_pages'] + new['update_pages']


def touch_tree(work):
    """Use the checked clock fixture and an additional, synthetic touch node."""
    stream.rate_tree(work)
    machine = stream.machine
    with (work / 'handoff.dts').open('a') as f:
        f.write((machine.build.TEMPLATE.parent / 'touch-48.dts.inc').read_text())
    command('dtc', '-q', '-S', str(machine.fixture.FDT_BYTES), '-I', 'dts', '-O', 'dtb',
            work / 'handoff.dts', '-o', work / 'board-lk.dtb')
    data = (work / 'board-lk.dtb').read_bytes()
    require(machine.virt.digest(data) == 'b60442265fd9c88baa280abfce4ddfa43cf4aa5a294c58613a9c0edff6786382'
            and len(data) == machine.fixture.FDT_BYTES and
            machine.types.check_layout(data)['fdt_rounded_kib'] == 236, 'Invalid touch lab tree')


def touch_directory(image, first_lba=2048):
    require(first_lba in (2048, 8192), 'Unexpected partition start')
    command('mren', '-i', str(image) + '@@' + str(first_lba * 512), '::/EFI/OPPO/W11LAB47', '::/EFI/OPPO/W11LAB48')


def damaged_media(program, work, case, paired=False, touch=False):
    """Use a fresh card for each failure. Keep a plausible second boot path present."""
    with tempfile.TemporaryDirectory(dir=work) as name:
        here = Path(name)
        for item in ('board-lk.dtb', 'native.fd', 'el1.bin'):
            os.link(work / item, here / item)
        pieces = here / 'pieces'
        pieces.mkdir()
        damaged = 'update' if paired and 'base-' not in case else 'pieces'
        if case == 'wrong-base':
            damaged = 'update'
        mode = case.replace('-base-', '-')
        for src in (work / damaged).glob('*.BIN'):
            if (mode == 'missing-index' and src.name == 'INDEX.BIN' or
                    mode == 'missing-part' and src.name == 'PART00.BIN'):
                continue
            data = bytearray(src.read_bytes())
            if mode == 'bad-index' and src.name == 'INDEX.BIN':
                data[64] ^= 1
            if case == 'wrong-base' and src.name == 'INDEX.BIN':
                data[40] ^= 1
                struct.pack_into('<I', data, 44, disk.checksum(data[:44]))
            if case == 'bad-base-page' and src.name == 'PART00.BIN':
                _, rows = disk.load_index(patch.read_index(work / 'pieces'))
                ordinal, _ = disk.ENTRY.unpack_from(rows, (559104 // 128) * 8)
                require(0 < ordinal <= disk.PER_PART, 'Missing synthetic boot page')
                data[ordinal * disk.PAGE - 1] ^= 1
            if case == 'bad-prefix' and src.name == 'PART00.BIN':
                data[512] ^= 1
            if case == 'bad-page' and src.name == 'PART00.BIN':
                # Both pilot reads still agree. The index must reject this page.
                data[disk.PAGE - 1] ^= 1
            (pieces / src.name).write_bytes(data)
        base = pieces if damaged == 'pieces' else work / 'pieces'
        update = pieces if damaged == 'update' else work / 'update'
        image = card(here, base, update if paired else None)
        if touch:
            touch_directory(image)
        part = str(image) + '@@1048576'
        command('mmd', '-i', part, '::/EFI/BOOT', '::/sources')
        command('mcopy', '-i', part, work / 'boot.efi', '::/EFI/BOOT/BOOTAA64.EFI')
        command('mcopy', '-i', part, work / 'pieces/PART00.BIN', '::/sources/boot.wim')
        return stream.boot(program, here, 'ok', desktop=True, paired=paired, touch='ok' if touch else None)


def read_report(log, touch=False):
    """Check the optional delayed-card report without relaxing the standard parser."""
    rows = log.splitlines()
    delay = None
    if rows and rows[-1].startswith('SD-DELAY '):
        values = rows.pop().split()[1:]
        require(len(values) == 5 and all(x.isascii() and x.isdigit() and len(x) <= 20
                                         and str(int(x)) == x for x in values), 'Malformed SD timing')
        delay = dict(zip(('initial_dma', 'reads', 'long_waits', 'delay_us', 'empty_polls'),
                         map(int, values), strict=True))
    columns = dict(pe.OPAQUE_COLUMNS, CARD='sectors used')
    if touch:
        columns['FT3518'] = 'started ids scans motion strokes gate'
    report, used = stream.read_metrics('\n'.join(rows), columns)
    if delay is not None:
        count = delay['reads']
        # Every eight reads use 180, 220, ... 460 us. One read in 4096 has an extra pause.
        cycles, rest = divmod(count, 8)
        total = cycles * 2560 + rest * (180 + 20 * (rest - 1)) + 6000 * (count // 4096)
        require(count <= report['MSDC']['wide'] and delay['long_waits'] == count // 4096 and
                delay['delay_us'] == total and delay['empty_polls'] <= (1 << 64) - 1 and
                (33 <= delay['initial_dma'] == report['DMA']['starts'] if count else
                 not delay['initial_dma'] and not delay['empty_polls']), 'Inconsistent SD timing')
        report['DELAY'] = delay
    return report, used


def check(rows, reason, log, case, pages, paired=False, touch=False):
    report, used = read_report(log, touch)
    # The synthetic EFI payload never performs the post-UEFI reader handoff.
    require('DELAY' not in report or not any(report['DELAY'].values()),
            'Delayed reads were attributed to the firmware')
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
    label = 'W48 ' if touch else 'W47 ' if paired else 'W46 '
    other = tuple(x for x in ('W46 ', 'W47 ', 'W48 ') if x != label)
    require(not any(line.startswith(other) for line in rows), 'Another boot profile was used')
    actual = [line for line in rows if line.startswith(label)]
    if touch:
        stats = report['FT3518']
        probe = [line for line in actual if line.startswith('W48 FT3518 ')]
        actual = [line for line in actual if line not in probe]
        # Only the successful handoff keeps I2C0 live. A stopped SD boot
        # must put back pins and clock even when the chip was identified.
        kept = case == 'ok'
        state, idx, reads = TOUCH_FAULTS.get(case, (9, '5452', 2))
        expected = f'W48 FT3518 STAGE {state} ID {idx} ACTIVE {int(kept)} RESTORED {int(not kept)}'
        require(probe and all(row == expected for row in probe), f'Unexpected probe {probe}')
        require(stats['started'] == reads and not stats['scans'] and not stats['motion'] and
                not stats['strokes'] and stats['ids'] == (0 if state < 8 else 2) and
                stats['gate'] == (2048 if case != 'ok' else 0), f'Unexpected I2C0 history {stats}')
    messages = ['W46 ' + line[len(label):] for line in actual]
    if case == 'ok' or case in TOUCH_FAULTS:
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
        elif case in MEDIA_FAILURES + PAIR_FAILURES:
            rejection = 'NOT FOUND' if case.startswith('missing-') else 'CRC ERROR'
            if case in ('bad-prefix', 'wrong-base'):
                rejection = 'COMPROMISED DATA'
            end = ['W46 VIRTUAL ESP ' + rejection, stop]
            if case in ('missing-part', 'bad-prefix'):
                require(not dma['starts'] and
                        messages == [f'W46 READ GATE={rejection} CMD 0 INT 00000000', *end],
                        f'Unexpected prefix failure: {messages}')
            else:
                mapping = 'SUCCESS' if case in ('bad-page', 'bad-base-page') else rejection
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
    return dict(case=case, reset=reason, messages=actual, **report)


def run(program, native, cases, jobs):
    version = subprocess.check_output([program, '--version'], text=True).splitlines()[0]
    require(version.split()[:4] == ['QEMU', 'emulator', 'version', '10.0.13'], 'Unexpected QEMU')
    report = require_native_lab(native.read_bytes())
    require(report['sd_windows_lab'] and report['sd_winpe_opaque_lab'], 'Expected the desktop firmware')
    paired = report['sd_windows_port_lab']
    touch = report['sd_windows_touch_lab']
    available = CASES + PAIR_FAILURES if paired else CASES
    if touch:
        available += tuple(TOUCH_FAULTS)
    if cases is None:
        cases = available
    require(cases and set(cases) <= set(available) and len(cases) == len(set(cases)), 'Unexpected test list')
    with tempfile.TemporaryDirectory(prefix='desktop-') as tmp:
        work = Path(tmp)
        (work / 'native.fd').write_bytes(native.read_bytes())
        stream.machine.build.verified(work / 'native.fd', report['fd_sha256'])
        (touch_tree if touch else stream.rate_tree)(work)
        stream.machine.tables.build_entry(work)
        pages = synthetic(work, paired)
        if touch:
            touch_directory(work / 'linux.fat')

        def one(case):
            if case in MEDIA_FAILURES + PAIR_FAILURES:
                rows, reason, log = damaged_media(program, work, case, paired, touch)
            else:
                sd_case = 'ok' if case in TOUCH_FAULTS else case
                mode = case if case in TOUCH_FAULTS else 'ok' if touch else None
                rows, reason, log = stream.boot(program, work, sd_case, desktop=True, paired=paired, touch=mode)
            return check(rows, reason, log, case, pages, paired, touch)

        with ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(one, cases))
    return dict(version=version, fd_sha256=report['fd_sha256'], cases=results)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('program', type=Path)
    parser.add_argument('native', type=Path)
    parser.add_argument('--cases', nargs='+', choices=CASES + PAIR_FAILURES + tuple(TOUCH_FAULTS))
    parser.add_argument('--jobs', type=int, choices=range(1, 5), default=1)
    args = parser.parse_args()
    print(json.dumps(run(args.program.resolve(), args.native, args.cases, args.jobs), indent=2))
