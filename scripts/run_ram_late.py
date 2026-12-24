#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Temporary QEMU-only overlay to test the late pin check. No deployment or device access."""
import argparse
import json
import os
import struct
from pathlib import Path
import subprocess
import sys
import tempfile

import build_ram_virt as build
import run_ram_virt as v
import ram_virt_checks as maps
from ram_virt_checks import require
import ram_watch_checks as observer
import run_ram_watch as watch

LATE = Path(__file__).resolve().parent / 'qemu-hardware/RamVirtLate.h'


def build_temporary(work):
    """Only modify a disposable build tree. Retain the virtual entry guard."""
    target = work / 'build'
    target.mkdir()
    script = build.overlay(target, 'audit')
    pkg = target / build.PACKAGE
    build.replace(pkg / 'OppoNative.dsc', '.build/OppoRamVirtAudit', '.build/OppoRamVirtLate')
    build.replace(script, '.build/OppoRamVirtAudit', '.build/OppoRamVirtLate', 2)
    folder = pkg / 'Drivers/OppoBdsDxe'
    virt = folder / 'RamVirt.h'
    virt.write_text(virt.read_text() + '\n' + LATE.read_text())
    sd = folder / 'SdRead.c'
    decl = 'VOID VirtDump (UINTN StageNo);'
    build.replace(sd, decl, decl + '\nVOID VirtLateStore (VOID);\nVOID VirtLateReject (CONST CHAR8 *, EFI_STATUS);')
    release = '    CONST CHAR8 *Failure = OppoReleaseRamHigh (gST, &Flow.ConventionalBytes);'
    build.replace(sd, release, '    VirtLateStore ();\n' + release)
    failure = '      DEBUG ((DEBUG_ERROR, "LINUX HIGH RELEASE REJECTED %a\\n", Failure));\n'
    build.replace(sd, failure + '      gBS->UnloadImage (Child);',
                  failure + '      VirtLateReject (Failure, gBS->UnloadImage (Child));')
    env = {k: val for k, val in os.environ.items() if not k.startswith('NATIVE_') or k.endswith('_JOBS')}
    env.update({f'NATIVE_{key}_LAB': '1' for key in (*build.FEATURES, 'LINUX_SLOT', 'LINUX_AUDIT')})
    env['EDK2_SOURCE'] = str(Path(env['EDK2_SOURCE']).resolve(strict=True))
    subprocess.run(['bash', str(script)], cwd=target, env=env, stdout=sys.stderr, check=True)
    raw = (target / '.build/native/sd-linux-audit-lab/OPPONATIVE.fd').read_bytes()
    v.check_virtual_entry(raw)
    (work / 'virtual.fd').write_bytes(raw)
    return v.digest(raw)


def reject(raw, uart, case):
    at, correct = observer.check_late(raw, case)
    events, stages = maps.decode(uart)
    require(events == ['QEMU VIRT BDS', 1, 'SWEEP PASS 730900 616488 114412 0', 2,
                       'ACPI Success', 3, 'VIRTUAL FAT READY', 4, f'LATE {case} {at:X}',
                       'REJECT pin changed UNLOAD Success', 5, 'BOOT RETURNED Aborted'],
            'Wrong virtual rejection or cleanup sequence')
    shape = maps.Geometry('slot')
    maps.verify_spaces(stages[2], shape)
    for index, rows in stages.items():
        # In a rejected boot the last snapshot is after UnloadImage. Expect
        # the pre-load pin state, with no remaining Linux code allocation.
        maps.check_efi(rows, min(index, 4), shape, stages[1])
    for stage in (4, 5):
        maps.same(maps.select(stages[stage], 'E', ids=[9]),
                  maps.select(stages[3], 'E', ids=[9]), 'ACPI lifetime')
    return dict(address=hex(at), correct_pin_words_before_fault=correct, still_held_kib=maps.b.KIB(shape.pins))


def select(work, case):
    # Only the final four bytes of an in-memory FAT fixture loaded by QEMU.
    # These bytes are unused by both approved files.
    require(0 <= case <= 10, 'Unknown test selector')
    disk = work / 'linux.fat'
    require(disk.is_file() and not disk.is_symlink() and disk.stat().st_size == 64 << 20,
            'Invalid temporary FAT')
    with disk.open('r+b') as f:
        f.seek(-4, 2)
        previous, = struct.unpack('<I', f.read(4))
        require(previous == (0 if not case else 0x51560000 + case - 1), 'Unexpected FAT tail or case order')
        f.seek(-4, 2)
        f.write(struct.pack('<I', 0x51560000 + case))


def verify_files(work, hashes):
    for name in ('LINUX.EFI', 'INITRD.GZ'):
        data = subprocess.check_output(['mtype', '-i', 'linux.fat', '::/EFI/OPPO/AUDIT/' + name],
                                       cwd=work, timeout=30)
        require(v.digest(data) == hashes[name], 'Test selector changed a virtual boot file')


def run(work, media, header):
    ref, version, args, original, hashes = watch.setup(work, media, header)
    hashes['qemu_only_fd'] = build_temporary(work)
    select(work, 0)
    verify_files(work, hashes)
    control, screen, uart = watch.boot(work, args, original, 0, True)
    linux, trace = watch.audit.cross_check(screen, uart)
    require(linux == ref['linux'] and trace == ref['trace'] and screen == ref['screen'],
            'Late-write control differs from original AUDIT')
    rejected = []
    for case in range(1, 11):
        select(work, case)
        raw, _, uart = watch.observe(work, args, original, 0, False, timeout=180)
        rejected.append(reject(raw, uart, case))
    verify_files(work, hashes)
    return dict(scope='Synthetic QEMU AUDIT only. A single virtual CPU store after LoadImage. No DMA or device.',
                qemu=version, inputs=hashes, observer_source_sha256=v.digest(watch.SOURCE.read_bytes()),
                normal_memtotal_kib=linux['memtotal_kib'], normal_pin_words=control['final_pin_words'],
                rejected=rejected, successful_unloads=len(rejected), linux_starts_after_change=0,
                guest_resets=1 + len(rejected))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    parser.add_argument('header', type=Path)
    args = parser.parse_args()
    require(v.ROOT in v.OUT.resolve().parents, 'Virtual build outside project')
    with tempfile.TemporaryDirectory(dir=v.OUT) as tmp:
        print(json.dumps(run(Path(tmp), args.media, args.header), indent=2))


if __name__ == '__main__':
    main()
