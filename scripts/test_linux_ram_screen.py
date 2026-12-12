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
        if (lines[0] != 'LINUX RAM MEASURED' or lines[3:6] !=
                ['PAGE BYTES 4096', 'ONLINE CPUS 1', 'BOOT EFI ACPI']):
            raise ValueError(lines)
        total = int(re.fullmatch(r'MEMTOTAL KIB (\d+)', lines[1])[1])
        cma = int(re.fullmatch(r'CMA KIB (\d+)', lines[2])[1])
        if not (0 <= cma <= total and (memory - 512) * 1024 <= total < memory * 1024):
            raise ValueError(lines)
        return dict(guest_mib=memory, memtotal_kib=total, cma_kib=cma)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    parser.add_argument('--memory-mib', type=int, default=4096)
    parser.add_argument('--code', type=Path, default=Path('/usr/share/AAVMF/AAVMF_CODE.fd'))
    args = parser.parse_args()
    print(json.dumps(measure(args.media, args.memory_mib, args.code)))
