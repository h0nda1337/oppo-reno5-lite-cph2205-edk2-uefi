#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Boot the removable-media files via the AAVMF Shell, read Linux fb0 and check reset."""
import argparse
import json
from pathlib import Path
import re
import shutil
import tempfile

from test_ram_handoff_qemu import read_guest_report

ROOT = Path(__file__).resolve().parents[1]


def measure(media, memory, firmware):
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
        (esp / 'startup.nsh').write_bytes((command + '\r\n').encode('ascii'))
        args = ['qemu-system-aarch64', '-machine', 'virt,gic-version=3,acpi=on',
                '-accel', 'tcg', '-cpu', 'cortex-a76', '-smp', '2', '-m', str(memory),
                '-bios', str(firmware), '-device', 'ramfb', '-display', 'none', '-nic', 'none',
                '-no-reboot', '-monitor', 'none', '-serial', f'file:{work}/serial.log',
                '-drive', f'if=none,id=esp,format=vvfat,readonly=on,file=fat:{esp}',
                '-device', 'virtio-blk-pci,drive=esp,bootindex=1',
                '-qmp', f'unix:{work}/qmp,server=on,wait=off']
        try:
            lines = read_guest_report(args, work, lambda items: items[-1] == 'RESET IN 60 SECONDS', 280)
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
        # The virt board starts RAM at 1 GiB and straddles the 4 GiB boundary.
        low_limit = min(memory, 3072) * 1024
        high_limit = max(memory - 3072, 0) * 1024
        if (low + high != efi or not 0 <= low_limit - low < 32 * 1024 or
                not 0 <= high_limit - high < 32 * 1024 or
                not (0 <= cma <= total and (memory - 512) * 1024 <= total <= efi)):
            raise ValueError(lines)
        return dict(guest_mib=memory, efi_low_kib=low, efi_high_kib=high,
                    efi_total_kib=efi, memtotal_kib=total, cma_kib=cma)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    parser.add_argument('--memory-mib', type=int, default=4096)
    parser.add_argument('--code', type=Path, default=Path('/usr/share/AAVMF/AAVMF_CODE.fd'))
    args = parser.parse_args()
    print(json.dumps(measure(args.media, args.memory_mib, args.code)))
