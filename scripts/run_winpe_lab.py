#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Test PE43 and optional opaque GOP firmware and its final SD handoff with only synthetic data."""
from concurrent.futures import ThreadPoolExecutor
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile

from inspect_native_firmware import require_native_lab
from ram_virt_checks import require
import run_sd_stream as stream

ROOT = Path(__file__).resolve().parents[1]
CASES = ('ok', 'one-bit', 'alt', 'no-hs', 'burst-sample', 'rx-sample',
         'rx-guard', 'rx-data', 'rx-crc', 'rx-stop')
COLUMNS = dict(stream.machine.media.COLUMNS, STREAM='batches stops checks largest pending',
               BURST='long_reads long_blocks altered', PACE='switches raised hs_batches high_mode',
               RATE='queries latches peak mux high_batches', DMA=stream.rx.COLUMNS)


def compile_loader(work, name):
    require(name in ('pe-loader.c', 'windows-loader.c'), 'Unknown test application')
    headers = Path(os.environ.get('EDK2_HEADERS', ROOT / 'third_party/edk2')) / 'MdePkg/Include'
    obj = work / 'pe-loader.obj'
    boot = work / 'boot.efi'
    subprocess.run(['clang', '--target=aarch64-w64-windows-gnu', '-std=gnu11', '-ffreestanding',
                    '-fno-stack-protector', '-mgeneral-regs-only', '-fshort-wchar', '-O2',
                    '-Wall', '-Wextra', '-Werror', '-DOPPO_SD_STREAM_LAB', '-DOPPO_SD_RATE_LAB',
                    '-DOPPO_SD_PACE_LAB', '-DOPPO_SD_BURST_LAB', '-DOPPO_SD_DMA_LAB',
                    '-I', headers, '-I', headers / 'AArch64', '-I', ROOT / 'OppoReno5LitePkg/Include',
                    '-c', ROOT / 'scripts/qemu-hardware' / name, '-o', obj], check=True)
    subprocess.run(['lld-link', '/machine:arm64', '/entry:FixtureMain', '/subsystem:efi_application',
                    '/nodefaultlib', '/timestamp:0', f'/out:{boot}', obj], check=True)
    return boot


def fixture(work):
    boot = compile_loader(work, 'pe-loader.c')
    data = b'MSWIM\0\0\0' + bytes(range(256)) * 65536
    data = data[:16 << 20]
    value = 14695981039346656037
    for byte in data:
        value = ((value ^ byte) * 1099511628211) & 0xffffffffffffffff
    (work / 'payload').write_bytes(data + bytes((i * 11 + 43) & 255 for i in range(393 * 512)))
    image = work / 'linux.fat'
    with image.open('xb') as out:
        out.truncate(stream.IMAGE)
        out.seek(446)
        out.write(struct.pack('<B3sB3sII', 0, bytes(3), 12, b'\xfe\xff\xff', 2048, stream.IMAGE // 512 - 2048))
        out.seek(510)
        out.write(b'\x55\xaa')
    part = str(image) + '@@1048576'
    for cmd in (['mkfs.fat', '--invariant', '--offset=2048', '-h', '2048', '-s', '4', '-F', '32', image],
                ['mmd', '-i', part, '::/EFI', '::/EFI/BOOT', '::/sources'],
                ['mcopy', '-i', part, boot, '::/EFI/BOOT/BOOTAA64.EFI'],
                ['mcopy', '-i', part, 'payload', '::/sources/boot.wim']):
        subprocess.run(cmd, cwd=work, check=True, stdout=subprocess.PIPE, timeout=75)
    return f'{value:016X}'


# Expected first point of failure. The pilot rejects a damaged guard before
# any bulk transfer. A stuck engine must remain held until reset.
ERRORS = {
    'alt': 'UNSUPPORTED CMD 0 INT 00000000',
    'no-hs': 'UNSUPPORTED CMD 0 INT 00000000',
    'burst-sample': 'COMPROMISED DATA CMD 13 INT 00000100',
    'rx-guard': 'COMPROMISED DATA CMD 13 INT 00000100',
    'rx-sample': 'COMPROMISED DATA CMD 0 INT 00000000',
    'rx-data': 'COMPROMISED DATA CMD 0 INT 00000000',
    'rx-crc': 'CRC ERROR CMD 18 INT 0000B000',
    'rx-stop': 'DEVICE ERROR CMD 18 INT 00003000',
}
START = 'PE43 START BOOTAA64 IN 12 SECONDS'
STOP = 'PE43 BOOT STOPPED RESET IN 60 SECONDS'
SETUP = 'PE43 SD HZ 48000000 WIDTH 4 HIGH 1 PILOT 1 SETUP SUCCESS'
GATE = 'PE43 READ GATE=SUCCESS CMD 0 INT 00000000'


GOP_CASES = ('gop-alt', 'gop-drift', 'gop-lost', 'gop-revert')
OPAQUE_COLUMNS = dict(COLUMNS, BLEND='alternate reads writes constant')


def validate_display(rows, report, case, opaque):
    # Compare the guest's persistent SEC log against the fixture's bus history.
    alt = case == 'gop-alt'
    stream.check_display(rows, report['MMIO'], True, gop_control=0x21ff if opaque and not alt else 0x31ff)
    messages = [row for row in rows if row.startswith('GOP OPAQUE ')]
    if not opaque:
        require(not messages and 'BLEND' not in report, 'Unexpected constant blending')
        return
    drift, lost, revert = case == 'gop-drift', case == 'gop-lost', case == 'gop-revert'
    stable = not (drift or lost or revert)
    require(report.get('BLEND') == dict(alternate=int(alt), reads=5 if drift else 7 if lost else 8,
                                        writes=int(not drift), constant=int(stable)),
            'Incorrect GOP pitch access sequence')
    status = 'ABORTED' if drift else 'DEVICE ERROR' if lost or revert else 'SUCCESS'
    readback = '00000000' if drift else '21FF1100' if lost else '31FF1100'
    line = f'GOP OPAQUE {status} WRITE {int(not drift)} READ {readback} STABLE {int(stable)}'
    require(messages == [line] and rows.index(line) == rows.index('DISPLAY HANDOFF SUCCESS WRITE 1 SRC 12 TO 10 STABLE 1') + 2,
            'Missing or inconsistent constant blending result')


def validate(rows, reason, report, coverage, case, expected, *, opaque=False):
    require(case in (CASES + GOP_CASES if opaque else CASES) and reason == 'guest-reset',
            'Wrong case or missing guest reset')
    validate_display(rows, report, case, opaque)
    # An unconfirmed blend must leave the previous WinPE boot path accessible.
    if case in GOP_CASES:
        case = 'ok'
    require(report['MMIO']['wdt'] == 1 and report['RAILS']['restored'] == 1,
            'Missing reset or bus cleanup')
    require(report['MSDC']['crc'] == int(case == 'rx-crc'), 'Wrong CRC event')
    require(report['MSDC']['width'] == (1 if case == 'one-bit' else 4), 'Incorrect bus width')
    pending = int(case == 'rx-stop')
    transactions = report['STREAM']
    require(transactions['pending'] == pending and
            transactions['batches'] == transactions['stops'] + pending == transactions['checks'] + pending and
            transactions['largest'] <= 1024, 'Incomplete or oversized read')
    pilot = case == 'ok' or case.startswith('rx-')
    high = pilot or case == 'burst-sample'
    require(report['RATE']['peak'] == {'one-bit': 0, 'alt': 2}.get(case, 4) and
            report['PACE']['raised'] == report['PACE']['high_mode'] == int(high),
            'Wrong clock path')
    starts, blocks = {'ok': (34, 33164), 'rx-crc': (2, 1028), 'rx-data': (3, 2052)}.get(
        case, (1, 4) if pilot else (0, 0))
    require(report['DMA'] == dict(sample=int(pilot), starts=starts, stops=starts,
                                  restored=starts - pending, blocks=blocks, active=pending,
                                  programmed=pending), 'Unexpected DMA history')
    require(report['BURST'] == dict(long_reads=starts - int(pilot), long_blocks=blocks - 4 * int(pilot),
                                   altered=int(case in ('burst-sample', 'rx-sample', 'rx-guard', 'rx-data'))),
            'Wrong bulk read counts')
    messages = [row for row in rows if row.startswith('PE43 ')]
    loader = [row for row in rows if 'LOADIMAGE' in row or 'STARTIMAGE' in row]
    if case != 'ok':
        require(not loader and messages and messages[-1] == STOP, 'Started loader after a failed check')
        if case == 'one-bit':
            require(messages == [STOP] and any(r.startswith('SD FAST=UNSUPPORTED WIDTH=1 ') for r in rows),
                    'One-bit rejection missing')
            return
        if not high:
            hz = 22750000 if case == 'alt' else 24000000
            setup = f'PE43 SD HZ {hz} WIDTH 4 HIGH 0 PILOT 0 SETUP UNSUPPORTED'
        elif case in ('rx-crc', 'rx-data'):
            setup = SETUP
        else:
            status = 'DEVICE ERROR' if pending else 'COMPROMISED DATA'
            setup = f'PE43 SD HZ 48000000 WIDTH 4 HIGH 1 PILOT 0 SETUP {status}'
        require(messages == [setup, 'PE43 READ GATE=' + ERRORS[case], STOP],
                'Incorrect reason for stopping')
        return

    require(len(messages) == 5 and messages[0] == SETUP and messages[2] == GATE and messages[-1] == START,
            'Missing or ambiguous PE43 boot stages')
    require(re.fullmatch(r'[0-9A-F]{16}', expected) and re.fullmatch(
        rf'PE43 WIM KIBPS [1-9]\d* FNV {expected} DMA 33 DONE 33 GUARD 33', messages[1]),
        'Wrong WIM identity or DMA guards')
    require(loader == ['SD EFI LOADIMAGE RETURNED: SUCCESS',
                       'SD EFI STARTIMAGE ATTEMPT FROM VERIFIED ARM64 PREFIX'] and
            rows.index(GATE) < rows.index(loader[0]) < rows.index(loader[1]) < rows.index(messages[3]),
            'Unexpected loader sequence')
    sizes = re.fullmatch(r'PE43 EFI KIB (\d+) LOW (\d+) HIGH (\d+) FREE (\d+)', messages[3])
    require(sizes, 'Missing memory summary')
    total, low, high_kib, free = map(int, sizes.groups())
    require(total == low + high_kib and min(low, high_kib) > 0 and (4 << 20) < free <= total,
            'Incorrect synthetic EFI memory map')
    require(coverage >= 32768 + 393 and transactions['largest'] == 1024,
            'Missing post-StartImage reads')


def check(rows, reason, log, case, expected, *, opaque=False):
    report, coverage = stream.read_metrics(log, OPAQUE_COLUMNS if opaque else COLUMNS)
    validate(rows, reason, report, coverage, case, expected, opaque=opaque)
    return dict(case=case, reset=reason, sectors_covered=coverage, **report)


def run(program, native, cases=None, jobs=1):
    firmware = native.read_bytes()
    report = require_native_lab(firmware)
    require(report['sd_winpe_lab'] and not report['sd_windows_lab'] and
            report['display_handoff'] and report['sd_acpi_boot_lab'] and
            report['os_lk_ram_lab'] and not report['sd_stream_read_only_lab'], 'Expected a PE43 lab')
    opaque = report['sd_winpe_opaque_lab']
    allowed = CASES + GOP_CASES if opaque else CASES
    scenarios = allowed if cases is None else tuple(cases)
    require(scenarios and set(scenarios) <= set(allowed) and len(scenarios) == len(set(scenarios)),
            'Wrong test selection')
    version = subprocess.check_output([program, '--version'], text=True).splitlines()[0]
    require(version.split()[:4] == ['QEMU', 'emulator', 'version', '10.0.13'], 'Unexpected QEMU version')
    with tempfile.TemporaryDirectory(prefix='pe43-') as tmp:
        work = Path(tmp)
        (work / 'native.fd').write_bytes(firmware)
        stream.machine.build.verified(work / 'native.fd', report['fd_sha256'])
        stream.rate_tree(work)
        stream.machine.tables.build_entry(work)
        expected = fixture(work)

        def one(case):
            rows, reason, log = stream.boot(program, work, case, winpe=True)
            return check(rows, reason, log, case, expected, opaque=opaque)

        with ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(one, scenarios))
    return dict(version=version, fd_sha256=report['fd_sha256'], expected_fnv=expected,
                qemu_sha256=hashlib.sha256(program.read_bytes()).hexdigest(), runs=results)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('qemu', type=Path)
    parser.add_argument('fd', type=Path)
    parser.add_argument('--case', action='append', choices=CASES + GOP_CASES)
    parser.add_argument('--jobs', type=int, default=1, choices=range(1, 8))
    args = parser.parse_args()
    print(json.dumps(run(args.qemu.resolve(), args.fd.resolve(), args.case, args.jobs), indent=2))
