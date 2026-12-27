#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Boot the unmodified read-only SD firmware in a private synthetic CPH2205."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import tempfile
import time

from inspect_native_firmware import require_native_lab
import run_ram_machine as machine
from ram_virt_checks import require

IMAGE = 384 << 20
CASES = ('ok', 'stream-crc', 'bad-sample', 'stop-crc', 'one-bit')
END = 'SD STREAM END'


def positions():
    state = 0x22056779

    def step():
        nonlocal state
        state ^= (state << 13) & 0xffffffff
        state ^= state >> 17
        state ^= (state << 5) & 0xffffffff
        return state

    pages = [80 * 256 + i * 64 + step() % 64 for i in range(512)]
    for i in range(511, 0, -1):
        j = step() % (i + 1)
        pages[i], pages[j] = pages[j], pages[i]
    return pages


def page(number):
    return struct.pack('<Q', number) * 512


def digest(pages):
    value = 0xcbf29ce484222325
    for number in pages:
        for byte in page(number):
            value = ((value ^ byte) * 0x100000001b3) & 0xffffffffffffffff
    return f'{value:016X}'


def disk(work):
    # Deliberately incomplete PE header, no executable code or OS content.
    prefix = bytearray(4096)
    prefix[:2] = b'MZ'
    struct.pack_into('<I', prefix, 60, 64)
    struct.pack_into('<IH', prefix, 64, 0x4550, 0xaa64)
    struct.pack_into('<H', prefix, 88, 0x20b)
    struct.pack_into('<H', prefix, 156, 10)
    (work / 'boot.bin').write_bytes(prefix)
    with (work / 'payload').open('xb') as f:
        for n in range(272 * 256):
            f.write(page(n))
    image = work / 'linux.fat'
    with image.open('xb') as f:
        f.truncate(IMAGE)
        f.seek(446)
        f.write(struct.pack('<B3sB3sII', 0, bytes(3), 12, b'\xfe\xff\xff',
                            2048, IMAGE // 512 - 2048))
        f.seek(510)
        f.write(b'\x55\xaa')
    part = str(image) + '@@1048576'
    for cmd in (['mkfs.fat', '--invariant', '--offset=2048', '-h', '2048', '-s', '4', '-F', '32', image],
                ['mmd', '-i', part, '::/EFI', '::/EFI/BOOT', '::/sources'],
                ['mcopy', '-i', part, 'boot.bin', '::/EFI/BOOT/BOOTAA64.EFI'],
                ['mcopy', '-i', part, 'payload', '::/sources/boot.wim']):
        subprocess.run(cmd, cwd=work, check=True, stdout=subprocess.PIPE, timeout=70)


def boot(program, work, case):
    env = machine.environment('ok')
    if case != 'ok':
        env['RAM_LAB_FAULT'] = case
    glyphs = machine.font()
    with tempfile.TemporaryDirectory(dir=work) as name:
        here = Path(name)
        for f in ('linux.fat', 'board-lk.dtb', 'native.fd', 'el1.bin'):
            os.link(work / f, here / f)
        cmd = [program, '-machine', machine.MACHINE, *machine.OPTIONS, '-kernel', 'native.fd',
               *machine.entry(1), '-S', '-d', 'guest_errors,unimp', '-qmp',
               f'unix:{here}/qmp,server=on,wait=off']
        rows = []
        with (here / 'summary').open('xb') as log, subprocess.Popen(
                cmd, cwd=here, env=env, stdout=log, stderr=log) as guest:
            try:
                with socket.socket(socket.AF_UNIX) as sock, machine.connect(guest, here, sock) as stream:
                    qmp = machine.virt.qmp_command
                    cpus = qmp(stream, 'query-cpus-fast')['return']
                    require(len(cpus) == 8 and all(c['target'] == 'aarch64' for c in cpus), 'Wrong CPU')
                    require('return' in qmp(stream, 'cont'), 'Start failed')
                    deadline = time.monotonic() + 110
                    while time.monotonic() < deadline:
                        rows = machine.log_text(machine.capture(stream, here), glyphs)
                        if END in rows or any('BDS IRQ=' in r for r in rows):
                            break
                        time.sleep(.45)
                    reason = machine.await_reset(stream, sock)
                require(guest.wait(timeout=30) == 0, 'Guest failed')
            except Exception:
                print(rows[-10:], (here / 'summary').read_text()[:420], flush=True)
                raise
            finally:
                if guest.poll() is None:
                    guest.kill()
        log = (here / 'summary').read_text()
        return rows, reason, log


def check(rows, reason, log, case, expected, small):
    require(reason == 'guest-reset', 'Missing guest reset')
    require(not any('STARTIMAGE' in r or 'READYTOBOOT' in r for r in rows), 'Unexpected OS launch')
    report = {}
    columns = dict(machine.media.COLUMNS, STREAM='batches stops checks largest pending')
    coverage = None
    for line in log.splitlines():
        if line == machine.media.TYPER2:
            continue
        if line.startswith('RX-VOLUME '):
            bitmap = bytes.fromhex(line[10:])
            require(coverage is None and len(bitmap) == IMAGE // 4096, 'Invalid sector bitmap')
            coverage = sum(x.bit_count() for x in bitmap)
            continue
        tag, *values = line.split()
        name = tag[3:]
        require(tag.startswith('RX-') and name in columns and name not in report and
                all(re.fullmatch(r'0|[1-9]\d{0,9}', x) for x in values), 'Unknown QEMU event')
        report[name] = dict(zip(columns[name].split(), map(int, values), strict=True))
    require(report.keys() == columns.keys() and coverage is not None, 'Incomplete report')
    s = report['STREAM']
    require(not s['pending'] and s['batches'] == s['stops'] and s['largest'] <= 128,
            'Unterminated or oversized transfer')
    if case == 'one-bit':
        require(not s['batches'] and not s['checks'] and END not in rows and
                report['MSDC']['width'] == 1 and report['MSDC']['last'] == 51 and
                not report['MSDC']['wide'] and (not small or all(
                    r in rows for r in machine.media.CLOSED[case])), 'Unexpected single-bit result')
    else:
        require(END in rows and any(r.startswith('SD FAST=SUCCESS WIDTH=4 CLOCK=13000000 ') for r in rows),
                'Missing verified legacy profile or report')
        if case == 'ok':
            require('SD STREAM SUCCESS STAGE 5 BACK SUCCESS HZ 13000000' in rows and
                    'FAULT CMD 0 INT 00000000' in rows, 'Stream did not complete')
            report['reads'] = {}
            for kind, value in zip('SR', expected, strict=True):
                require(f'FNV {kind} {value} {value}' in rows, f'Unexpected {kind} data')
                for op in (17, 18):
                    matches = [r.split()[1:] for r in rows if r.startswith(f'{kind}{op} ')]
                    require(len(matches) == 1 and len(matches[0]) == 8, 'Invalid measurement')
                    rate, wall, p50, p95, p99, maximum, sectors, calls = map(int, matches[0])
                    require(rate >= wall > 0 and 0 < p50 <= p95 <= p99 <= maximum and
                            calls == (256 if kind == 'S' else 512) and
                            sectors >= (32768 if kind == 'S' else 4096), 'Timing or coverage mismatch')
                    report['reads'][f'{kind}{op}'] = dict(calls=calls, sectors=sectors)
                    if small and kind == 'R':
                        # Data plus, at most, another 2 MiB for FAT lookups.
                        require(sectors <= 8192, 'Excessive 4 KiB read amplification')
            require(s['checks'] == s['batches'] >= 769 and s['largest'] == 128 and
                    coverage >= 32768 + 4096 and report['MSDC']['words'] >= 2 * 36864 * 128,
                    'Expected both patterns via CMD17 and CMD18')
            require(f"CMD18 {s['batches']} STOP {s['stops']} CHECK {s['checks']}" in ' '.join(rows),
                    'Host/guest command count mismatch')
        else:
            need = {'bad-sample': ('COMPROMISED DATA', 3, 1, 1),
                    'stop-crc': ('CRC ERROR', 3, 1, 0),
                    'stream-crc': ('CRC ERROR', 4, 2, 2)}
            error, stage, batches, checks = need[case]
            require(f'SD STREAM {error} STAGE {stage} BACK SUCCESS HZ 13000000' in rows and
                    s['batches'] == batches and s['checks'] == checks, 'Wrong failure or recovery')
    return dict(case=case, reset=reason, distinct_sectors=coverage, **report)


def run(program, native, cases, jobs=1):
    firmware = native.read_bytes()
    report = require_native_lab(firmware)
    require(report['sd_stream_read_only_lab'], 'Expected the isolated stream variant')
    small = report['sd_stream_small_fat']
    version = subprocess.check_output([program, '--version'], text=True).splitlines()[0]
    require(version.split()[:4] == ['QEMU', 'emulator', 'version', '10.0.13'], 'Unexpected QEMU version')
    with tempfile.TemporaryDirectory(prefix='sd-test-') as tmp:
        work = Path(tmp)
        require(shutil.disk_usage(work).free > 800 << 20, 'Insufficient space for synthetic FAT')
        (work / 'native.fd').write_bytes(firmware)
        machine.build.verified(work / 'native.fd', report['fd_sha256'])
        machine.board_tree(work)
        machine.tables.build_entry(work)
        disk(work)
        expected = [digest(range(4096)), digest(positions())]

        def one(case):
            rows, reason, log = boot(program, work, case)
            return check(rows, reason, log, case, expected, small)

        with ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(one, cases))
        return dict(version=version, fd_sha256=report['fd_sha256'], small_fat=small,
                    expected_fnv=expected, runs=results)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('qemu', type=Path)
    p.add_argument('fd', type=Path)
    p.add_argument('--case', action='append', choices=CASES)
    p.add_argument('--jobs', type=int, default=1, choices=range(1, 6))
    args = p.parse_args()
    print(json.dumps(run(args.qemu.resolve(), args.fd.resolve(), args.case or CASES, args.jobs), indent=2))
