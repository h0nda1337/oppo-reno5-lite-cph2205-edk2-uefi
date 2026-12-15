#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Boot the removable-media files via the AAVMF Shell, read Linux fb0 and check reset."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from test_ram_handoff_qemu import read_guest_report

ROOT = Path(__file__).resolve().parents[1]


def build_reservation_fixture(work, size_mib, executable, fence_candidates=False, reserve_first_tail=False):
    headers = Path(os.environ.get('EDK2_HEADERS', ROOT / 'third_party/edk2')) / 'MdePkg/Include'
    obj = work / 'reserve.obj'
    subprocess.run(['clang', '--target=aarch64-w64-windows-gnu', '-std=gnu11', '-ffreestanding',
                    '-fno-stack-protector', '-mgeneral-regs-only', '-fshort-wchar', '-O2',
                    '-Wall', '-Wextra', '-Werror', f'-DTEST_RESERVE_MIB={size_mib}',
                    f'-DTEST_FENCE_CANDIDATES={int(fence_candidates)}',
                    f'-DTEST_RESERVE_FIRST_TAIL={int(reserve_first_tail)}',
                    '-I', str(headers), '-I', str(headers / 'AArch64'),
                    '-I', str(ROOT / 'OppoReno5LitePkg/Include'), '-c',
                    str(ROOT / 'scripts/qemu-hardware/ssmr-reservation.c'), '-o', str(obj)], check=True)
    subprocess.run(['lld-link', '/machine:arm64', '/entry:ReserveMain', '/subsystem:efi_application',
                    '/nodefaultlib', f'/out:{executable}', str(obj)], check=True)


def check_candidate_counts(memory, projection, fence_candidates, reserve_first_tail):
    # virt RAM starts at 1024 MiB. Only bytes past its end lack descriptors.
    ram_end_mib = 1024 + memory
    tail_ends_mib = range(0xa10, 0xbf1, 16)
    absent_mib = sum(min(10, max(0, end - ram_end_mib)) for end in tail_ends_mib)
    if 'tail_efi_kib' in projection:
        available = (31 * 10 - absent_mib - (10 if reserve_first_tail else 0)) * 1024
        # In smaller guests the firmware's own allocations near the end of
        # RAM can fall inside the candidates. At >= 3 GiB all 31 are clear.
        actual = projection['tail_efi_kib']
        if actual % 4 or not 0 <= actual <= available or (memory >= 3072 and actual != available):
            raise ValueError(f'Unexpected tail EFI memory (limit {available} KiB): {projection}')
    elif projection['candidate_absent_kib'] != absent_mib * 1024:
        raise ValueError(f'Expected {absent_mib} MiB without descriptors: {projection}')

    # Even after projecting a tail, its block needs the preceding 6 MiB.
    possible = sum(end - 10 <= ram_end_mib for end in tail_ends_mib)
    reached, remainder = divmod(projection['cma_reach_union_kib'], 10 * 1024)
    if remainder or reached > possible:
        raise ValueError(f'Reach exceeds the candidate geometry: {projection}')
    if fence_candidates or (reserve_first_tail and memory <= 1536 + 25 * 16):
        # The first reserved block rules out lower placements. In the small
        # guest, the remaining RAM ends before 25 further blocks are complete.
        expected = 0
    elif memory >= 3072:
        expected = 30 if reserve_first_tail else 31
    else:
        return  # AAVMF reservations near the end of RAM can split shorter runs.
    if reached != expected:
        raise ValueError(f'Expected {expected} reachable tails: {projection}')


def measure(media, memory, firmware, reserve_mib=None, fence_candidates=False, reserve_first_tail=False,
            tails=False):
    if reserve_mib is not None and not 0 <= reserve_mib <= 400:
        raise ValueError('SSMR fixture size must be between 0 and 400 MiB')
    if fence_candidates and not reserve_mib:
        raise ValueError('Select a positive high reservation for the fenced fixture')
    if reserve_first_tail and memory < 1552:
        raise ValueError('The first candidate tail must fit in the guest RAM')
    header = (ROOT / 'OppoReno5LitePkg/Include/OppoLinuxRamBoot.h').read_text()

    def setting(name):
        return json.loads(re.search(r'^#define ' + name + r' L(".*")$', header, re.M)[1])

    with tempfile.TemporaryDirectory(prefix='linux-ram-') as tmp:
        work = Path(tmp)
        esp = work / 'esp'
        folder = Path('EFI/OPPO') / ('TAILS' if tails else 'RAMLAB')
        dest = esp / folder
        dest.mkdir(parents=True)
        for filename in ('LINUX.EFI', 'INITRD.GZ'):
            shutil.copyfile(media / folder / filename, dest / filename)
        profile = 'OPPO_LINUX_TAIL' if tails else 'OPPO_LINUX_RAM'
        command = 'fs0:' + setting(profile + '_PATH') + ' ' + setting(profile + '_OPTIONS')
        if reserve_mib or reserve_first_tail:
            build_reservation_fixture(work, reserve_mib or 0, esp / 'RESERVE.EFI', fence_candidates, reserve_first_tail)
            command = ('fs0:\\RESERVE.EFI\r\nif %lasterror% eq 0 then\r\n' +
                       command + '\r\nendif\r\nreset -s')
        (esp / 'startup.nsh').write_bytes((command + '\r\n').encode('ascii'))
        args = ['qemu-system-aarch64', '-machine', 'virt,gic-version=3,acpi=on',
                '-accel', 'tcg', '-cpu', 'cortex-a76', '-smp', '2', '-m', str(memory),
                '-bios', str(firmware), '-device', 'ramfb', '-display', 'none', '-nic', 'none',
                '-no-reboot', '-monitor', 'none', '-serial', f'file:{work}/serial.log',
                '-drive', f'if=none,id=esp,format=vvfat,readonly=on,file=fat:{esp}',
                '-device', 'virtio-blk-pci,drive=esp,bootindex=1',
                '-qmp', f'unix:{work}/qmp,server=on,wait=off']
        try:
            lines = read_guest_report(args, work, lambda items: 'RESET IN 60 SECONDS' in items[6:],
                                      280, line_count=10)
        except Exception:
            serial = work / 'serial.log'
            if serial.exists():
                print(serial.read_text(errors='replace')[-1200:])
            raise
        if lines[0] != ('LINUX TAILS MEASURED' if tails else 'LINUX EFI RAM MEASURED'):
            raise ValueError(lines)
        counts = {}
        for label, line in zip(('EFI LOW', 'EFI HIGH', 'EFI TOTAL', 'MEMTOTAL', 'CMA'), lines[1:6], strict=True):
            match = re.fullmatch(label + r' KIB (\d+)', line)
            if not match:
                raise ValueError(lines)
            counts[label] = int(match[1])
        low, high, efi = counts['EFI LOW'], counts['EFI HIGH'], counts['EFI TOTAL']
        total, cma = counts['MEMTOTAL'], counts['CMA']
        # Older media ended on row seven and did not measure reserved coverage.
        reserved_kib = None
        if lines[6] != 'RESET IN 60 SECONDS':
            match = re.fullmatch(r'SSMR RESERVED KIB (\d+)', lines[6])
            if not match:
                raise ValueError(lines)
            reserved_kib = int(match[1])
        if reserve_mib is not None and reserved_kib != reserve_mib * 1024:
            raise ValueError(lines)
        projection = {}
        if tails or lines[7].startswith('GAPS ') or fence_candidates or reserve_first_tail:
            counter = ('tail_efi_kib', 'TAIL EFI', 7) if tails else ('candidate_absent_kib', 'GAPS ABSENT', 7)
            for key, label, row in [counter, ('cma_reach_union_kib', 'CMA REACH UNION', 8)]:
                match = re.fullmatch(label + r' KIB (\d+)', lines[row])
                if not match:
                    raise ValueError(lines)
                projection[key] = int(match[1])
            if lines[9] != 'RESET IN 60 SECONDS':
                raise ValueError(lines)
            check_candidate_counts(memory, projection, fence_candidates, reserve_first_tail)
            if tails and (reserved_kib is None or projection['tail_efi_kib'] > low):
                raise ValueError(lines)
        # The virt board starts RAM at 1 GiB and straddles the 4 GiB boundary.
        low_limit = (min(memory, 3072) - (10 if reserve_first_tail else 0)) * 1024
        high_limit = (max(memory - 3072, 0) - (reserve_mib or 0)) * 1024
        if (low + high != efi or not 0 <= low_limit - low < 32 * 1024 or
                not 0 <= high_limit - high < 32 * 1024 or
                not (0 <= cma <= total and (memory - (reserve_mib or 0) - 512) * 1024 <= total <= efi)):
            raise ValueError(lines)
        return dict(guest_mib=memory, efi_low_kib=low, efi_high_kib=high,
                    efi_total_kib=efi, memtotal_kib=total, cma_kib=cma, ssmr_reserved_kib=reserved_kib,
                    **projection)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    parser.add_argument('--tails', action='store_true', help='boot the dedicated 31-tail Linux measurement')
    parser.add_argument('--memory-mib', type=int, default=4096)
    parser.add_argument('--reserve-ssmr-mib', type=int, help='model 0..400 MiB of EFI reserved memory')
    parser.add_argument('--fence-candidates', action='store_true',
                        help='reserve one EFI page before each proposed 10 MiB interval in QEMU')
    parser.add_argument('--reserve-first-tail', action='store_true',
                        help='reserve the first 10 MiB candidate itself in the disposable QEMU guest')
    parser.add_argument('--code', type=Path, default=Path('/usr/share/AAVMF/AAVMF_CODE.fd'))
    args = parser.parse_args()
    print(json.dumps(measure(args.media, args.memory_mib, args.code, args.reserve_ssmr_mib,
                             args.fence_candidates, args.reserve_first_tail, args.tails)))
