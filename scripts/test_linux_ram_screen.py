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


def build_reservation_fixture(work, size_mib, executable, fence_candidates=False):
    headers = Path(os.environ.get('EDK2_HEADERS', ROOT / 'third_party/edk2')) / 'MdePkg/Include'
    obj = work / 'reserve.obj'
    subprocess.run(['clang', '--target=aarch64-w64-windows-gnu', '-std=gnu11', '-ffreestanding',
                    '-fno-stack-protector', '-mgeneral-regs-only', '-fshort-wchar', '-O2',
                    '-Wall', '-Wextra', '-Werror', f'-DTEST_RESERVE_MIB={size_mib}',
                    f'-DTEST_FENCE_CANDIDATES={int(fence_candidates)}',
                    '-I', str(headers), '-I', str(headers / 'AArch64'),
                    '-I', str(ROOT / 'OppoReno5LitePkg/Include'), '-c',
                    str(ROOT / 'scripts/qemu-hardware/ssmr-reservation.c'), '-o', str(obj)], check=True)
    subprocess.run(['lld-link', '/machine:arm64', '/entry:ReserveMain', '/subsystem:efi_application',
                    '/nodefaultlib', f'/out:{executable}', str(obj)], check=True)


def measure(media, memory, firmware, reserve_mib=None, fence_candidates=False):
    if reserve_mib is not None and not 0 <= reserve_mib <= 400:
        raise ValueError('SSMR fixture size must be between 0 and 400 MiB')
    if fence_candidates and not reserve_mib:
        raise ValueError('Select a positive high reservation for the fenced fixture')
    header = (ROOT / 'OppoReno5LitePkg/Include/OppoLinuxRamBoot.h').read_text()

    def setting(name):
        return json.loads(re.search(r'^#define ' + name + r' L(".*")$', header, re.M)[1])

    with tempfile.TemporaryDirectory(prefix='linux-ram-') as tmp:
        work = Path(tmp)
        esp = work / 'esp'
        dest = esp / 'EFI/OPPO/RAMLAB'
        dest.mkdir(parents=True)
        for filename in ('LINUX.EFI', 'INITRD.GZ'):
            shutil.copyfile(media / 'EFI/OPPO/RAMLAB' / filename, dest / filename)
        command = 'fs0:' + setting('OPPO_LINUX_RAM_PATH') + ' ' + setting('OPPO_LINUX_RAM_OPTIONS')
        if reserve_mib:
            build_reservation_fixture(work, reserve_mib, esp / 'RESERVE.EFI', fence_candidates)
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
        if lines[0] != 'LINUX EFI RAM MEASURED':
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
        if lines[7].startswith('GAPS ') or fence_candidates:
            for key, label, row in [('candidate_absent_kib', 'GAPS ABSENT', 7),
                                    ('cma_reach_union_kib', 'CMA REACH UNION', 8)]:
                match = re.fullmatch(label + r' KIB (\d+)', lines[row])
                if not match:
                    raise ValueError(lines)
                projection[key] = int(match[1])
            if lines[9] != 'RESET IN 60 SECONDS':
                raise ValueError(lines)
            if memory >= 3072 and (projection['candidate_absent_kib'] != 0 or
                    projection['cma_reach_union_kib'] != (0 if fence_candidates else 317440)):
                raise ValueError(lines)
        # The virt board starts RAM at 1 GiB and straddles the 4 GiB boundary.
        low_limit = min(memory, 3072) * 1024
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
    parser.add_argument('--memory-mib', type=int, default=4096)
    parser.add_argument('--reserve-ssmr-mib', type=int, help='model 0..400 MiB of EFI reserved memory')
    parser.add_argument('--fence-candidates', action='store_true',
                        help='reserve one EFI page before each proposed 10 MiB interval in QEMU')
    parser.add_argument('--code', type=Path, default=Path('/usr/share/AAVMF/AAVMF_CODE.fd'))
    args = parser.parse_args()
    print(json.dumps(measure(args.media, args.memory_mib, args.code, args.reserve_ssmr_mib, args.fence_candidates)))
