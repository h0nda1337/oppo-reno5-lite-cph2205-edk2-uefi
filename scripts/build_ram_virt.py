#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build a QEMU-only native EDK2 overlay. Never produces an Android image."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

from ram_virt_guards import Guard, install

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / '.build' / 'ram-virt'
PACKAGE = 'OppoReno5LitePkg'
FEATURES = ('SD_BOOT', 'SD_POWER', 'SD_FAST_READ', 'EXTRA_MEMORY', 'OS_RAM', 'SD_ACPI_BOOT',
            'LINUX_RAM', 'LINUX_TAIL', 'LINUX_HIGH', 'LINUX_RANK', 'LINUX_EDGE')


def replace(path, old, new, count=1):
    src = path.read_text()
    if src.count(old) != count:
        raise ValueError(f'Review virtual overlay against changed {path.name}: {old!r}')
    path.write_text(src.replace(old, new))


def overlay(work, mode, *, traced=False, low_windows=False):
    """All substitutions are in a fresh copy. Keep the normal FD and build tree isolated."""
    pkg = work / PACKAGE
    shutil.copytree(ROOT / PACKAGE, pkg)
    build = work / 'scripts/build_native_firmware.sh'
    build.parent.mkdir()
    shutil.copyfile(ROOT / 'scripts' / build.name, build)
    dsc = pkg / 'OppoNative.dsc'
    suffix = low_windows.name.title() if isinstance(low_windows, Guard) else ('Low' if low_windows else '')
    target = '.build/OppoRamVirt' + mode.title() + suffix
    replace(dsc, '.build/OppoNative', target)
    replace(build, '.build/OppoNative', target, 2)
    replace(dsc, 'PcdGicDistributorBase|0x0c000000', 'PcdGicDistributorBase|0x08000000')
    replace(dsc, 'PcdGicRedistributorsBase|0x0c040000', 'PcdGicRedistributorsBase|0x080a0000')
    replace(dsc, '-DOPPO_LINUX_EDGE_LAB', '-DOPPO_LINUX_EDGE_LAB -DOPPO_VIRT_REPLAY', 4)
    replace(pkg / 'OppoNative.fdf', '  INF OppoReno5LitePkg/Drivers/OppoSdDxe/OppoSdDxe.inf\n', '')

    # The QEMU loader alone supplies the x1 marker. Reject ordinary LK entry before
    # touching the virtual UART, peripherals, stack or handoff. Not authentication.
    replace(pkg / 'Sec/AArch64/Entry.S', 'OppoSecEntry:\n', '''OppoSecEntry:
    mov     x9, #0x5156
    cmp     x1, x9
    b.ne    OppoSecPark
    mov     x1, xzr
''')
    sec = pkg / 'Sec/NativeMain.c'
    replace(sec, '{OPPO_NATIVE_GICD_BASE, 0x40000}', '{0x08000000, 0x10000}')
    replace(sec, '{OPPO_NATIVE_GICR_BASE, 0x200000}', '{0x080a0000, 0x200000}')
    replace(sec, '{OPPO_NATIVE_WDT_BASE, 0x1000}', '{0x09000000, 0x1000}')
    replace(sec, 'volatile UINT32 *Mode = (volatile UINT32 *)(UINTN)OPPO_NATIVE_WDT_BASE;',
            'UINT32 WdtFixture = 1;\n  volatile UINT32 *Mode = &WdtFixture;')
    replace(sec, 'if (FeaturePcdGet (PcdNativeSdBootLab)) {\n    OPPO_DISPLAY_CLEAN_RESULT',
            'if (FALSE) {\n    OPPO_DISPLAY_CLEAN_RESULT')
    replace(sec, 'if (FeaturePcdGet (PcdNativeSdReadLab) && State->SdProfile) {', 'if (FALSE) {')

    # Match virt's GICv3, consecutive Aff0 IDs and active-high timer interrupts.
    acpi = pkg / 'Library/OppoAcpiLib/OppoAcpiLib.c'
    replace(acpi, '0x0c000000ULL', '0x08000000ULL')
    replace(acpi, '0x0c040000ULL', '0x080a0000ULL')
    replace(acpi, '~0x700ULL', '~0x7ULL')
    replace(acpi, 'M >> 8', 'M', 2)
    replace(acpi, 'TimerFlags = BIT1;', 'TimerFlags = 0;', 4)

    bds = pkg / 'Drivers/OppoBdsDxe/OppoBdsDxe.c'
    shutil.copyfile(ROOT / 'scripts/qemu-hardware/RamVirt.h', bds.with_name('RamVirt.h'))
    replace(bds, 'STATIC EFI_HANDLE mImage;', '#include "RamVirt.h"\nSTATIC EFI_HANDLE mImage;')
    if mode == 'audit':
        # Sample EFI alongside the receipt. StartDeadline and console setup
        # can allocate pages between BDS entry and the actual sweep.
        replace(bds, '  StartDeadline ();', '  VirtUart ("QEMU VIRT BDS\\n");\n  StartDeadline ();')
        first = '    if (!Error) Error = OppoAuditStage (gST, 1, &Sweep.LastAddress);'
        replace(bds, first, '    VirtDump (1);\n' + first)
    else:
        replace(bds, '  StartDeadline ();', '  VirtUart ("QEMU VIRT BDS\\n");\n  VirtDump (1);\n  StartDeadline ();')
    sweep = '    BOOLEAN ContinueToLinux = LinuxTails && Error == NULL;'
    replace(bds, sweep, r'''    CHAR8 Line[120];
    AsciiSPrint (Line, sizeof Line, "SWEEP %a %Lu %Lu %Lu %Lu\n", Error ? Error : "PASS", PlannedKiB,
                 Sweep.VerifiedLowBytes / 1024, Sweep.VerifiedHighBytes / 1024, Sweep.OccupiedBytes / 1024);
    VirtUart (Line);
    VirtDump (2);
''' + sweep)
    replace(bds, r'''    EFI_STATUS Platform = FeaturePcdGet (PcdNativeSdAcpiBootLab) ? OppoAcpiPrepareForOs () : EFI_SUCCESS;
#ifdef OPPO_LINUX_AUDIT_LAB
    UINT64 At;
    if (Platform == EFI_SUCCESS && OppoAuditStage (gST, 3, &At)) Platform = EFI_ABORTED;
#endif
    DEBUG ((DEBUG_INFO, "BDS SD PLATFORM GATE=%r\n", Platform));
    if (Platform == EFI_SUCCESS) OppoSdReadLab (mImage);''', '    VirtRun (mImage);')

    # Reuse BootFromSd, including the native pre/post-LoadImage map guards and pin release.
    sd = bds.with_name('SdRead.c')
    boot = 'STATIC VOID BootFromSd (EFI_HANDLE Parent, EFI_HANDLE Medium)'
    replace(sd, boot, 'VOID VirtDump (UINTN StageNo);\n' + boot)
    for stage, call in ((4, 'LoadImage'), (5, 'StartImage')):
        prefix = f'  Status = gBS->{call} ('
        replace(sd, prefix, f'  VirtDump ({stage});\n' + prefix)
    with sd.open('a') as target_file:
        target_file.write('\nVOID VirtBootFromFat (EFI_HANDLE Parent, EFI_HANDLE Medium)\n{\n'
                          '  BootFromSd (Parent, Medium);\n}\n')
    if traced:
        options = pkg / 'Include/OppoLinuxRamBoot.h'
        replace(options, 'acpi=force efi=debug maxcpus=1',
                'acpi=force efi=debug memblock=debug earlycon=pl011,0x09000000 keep_bootcon '
                'ignore_loglevel maxcpus=1', 9)
    return build


def check_virtual_entry(raw):
    """Confirm both header branches lead to our x1 check and mismatch parks at WFE."""
    if len(raw) != 8 << 20:
        raise ValueError('Unexpected virtual FD size')
    at = 0
    for _ in range(2):
        branch, = struct.unpack_from('<I', raw, at)
        if branch >> 25 != 0b0001010:
            raise ValueError('Expected a forward branch into the fixture')
        at += 4 * (branch & 0x1ffffff)
        if at + 16 > len(raw):
            raise ValueError('Virtual entry is outside the FD')
    marker, compare, reject, clear = struct.unpack_from('<4I', raw, at)
    parked = at + 8 + 4 * ((reject >> 5) & 0x7ffff)
    if ((marker, compare, clear) != (0xd28a2ac9, 0xeb09003f, 0xaa1f03e1) or
            (reject & 0xff80001f) != 0x54000001 or parked < at + 16 or parked + 8 > len(raw) or
            struct.unpack_from('<2I', raw, parked) != (0xd503205f, 0x17ffffff)):
        raise ValueError('Missing virtual-only SEC entry guard')


def low_window_overlay(work):
    """Extra low ranges are available only in the disposable x1-guarded QEMU build."""
    sec = work / PACKAGE / 'Sec/NativeMain.c'
    shutil.copyfile(ROOT / 'scripts/qemu-hardware/RamVirtLow.h', sec.with_name('RamVirtLow.h'))
    marker = '#include <Library/OppoMemoryPlanLib.h>'
    replace(sec, marker, marker + '\n#include "RamVirtLow.h"')
    handoff = '(CONST UINT8 *)(UINTN)OPPO_NATIVE_FD_BASE, 64, &State.Extra, &mLinuxTails);'
    replace(sec, handoff, handoff + '''
        if (Status == EFI_SUCCESS)
          Status = VirtLowWindows (&View, &State.Handoff, &State.Plan, &State.Extra);''')


def build_firmware(mode, *, traced=False, low_windows=False):
    if mode not in ('edge', 'slot', 'audit'):
        raise ValueError('Unknown RAM profile')
    if low_windows and (traced or mode != 'slot'):
        raise ValueError('Low windows require plain virtual SLOT')
    directory = OUT / 'traced' if traced else OUT
    if low_windows:
        directory = OUT / (low_windows.value if isinstance(low_windows, Guard) else 'low-windows')
    directory.mkdir(parents=True, exist_ok=True)
    if ROOT not in directory.resolve().parents:
        raise ValueError('Keep the virtual build under the project .build directory')
    env = {k: v for k, v in os.environ.items() if not k.startswith('NATIVE_') or k.endswith('_JOBS')}
    env.update({f'NATIVE_{flag}_LAB': '1' for flag in FEATURES})
    env['NATIVE_LINUX_SLOT_LAB'] = str(int(mode in ('slot', 'audit')))
    env['NATIVE_LINUX_AUDIT_LAB'] = str(int(mode == 'audit'))
    env['EDK2_SOURCE'] = str(Path(env['EDK2_SOURCE']).resolve(strict=True))
    with tempfile.TemporaryDirectory(dir=directory, prefix=mode + '-') as temp:
        work = Path(temp)
        build = overlay(work, mode, traced=traced, low_windows=low_windows)
        if low_windows:
            low_window_overlay(work)
            if isinstance(low_windows, Guard):
                install(work, PACKAGE, low_windows, replace)
        subprocess.run(['bash', str(build)], cwd=work, env=env, check=True)
        folder = work / f'.build/native/sd-linux-{mode}-lab'
        image = folder / 'OPPONATIVE.fd'
        check_virtual_entry(image.read_bytes())
        dest = directory / f'{mode}-qemu-only.fd'
        image.replace(dest)
        (folder / 'build.log').replace(directory / f'{mode}-build.log')
        print(f'QEMU only. Never deploy. {dest.name} sha256={hashlib.sha256(dest.read_bytes()).hexdigest()}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('profile', choices=('edge', 'slot', 'audit'))
    parser.add_argument('--trace', action='store_true', help='separate QEMU memblock trace via PL011')
    layouts = parser.add_mutually_exclusive_group()
    layouts.add_argument('--low-windows', action='store_true', help='separate QEMU-only low memory study')
    layouts.add_argument('--low-guards', action='store_true', help='build three virtual pin controls')
    layouts.add_argument('--plan-limit', action='store_true', help='virtual SLOT with all 101 plan entries')
    args = parser.parse_args()
    if args.plan_limit:
        build_firmware(args.profile, traced=args.trace, low_windows=Guard.LIMIT)
    elif args.low_guards:
        for guard in (Guard.OPEN, Guard.NEW, Guard.ALL):
            build_firmware(args.profile, traced=args.trace, low_windows=guard)
    else:
        build_firmware(args.profile, traced=args.trace, low_windows=args.low_windows)
