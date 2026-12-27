#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run the synthetic native RAM profile in QEMU. No phone, raw disks or network."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import tempfile
import time

from build_ram_virt import OUT, ROOT, check_virtual_entry
import inspect_lk_memory as lk
from ram_virt_guards import Guard
from ram_virt_fixture import make_handoff
from test_ram_handoff_qemu import qmp_command, qmp_reply

QEMU = 'qemu-system-aarch64'
MACHINE = 'virt,virtualization=on,gic-version=3'
ARGS = ['-cpu', 'cortex-a76,cntfrq=13000000', '-accel', 'tcg', '-smp', '8', '-m', '6144',
        '-display', 'none', '-monitor', 'none', '-no-reboot', '-nic', 'none']
STRIDE = 4352
FRAME = 0x76520000 + STRIDE * 600
PIXELS = STRIDE * 480
# The branch is from 0x40070004 to 0x40080000. This three-instruction fixture
# runs in TCG only and is never incorporated in the FD or a phone image.
LOADER = ['-device', 'loader,file=handoff.dtb,addr=0x57300000,force-raw=on',
          '-device', 'loader,file=linux.fat,addr=0x110000000,force-raw=on',
          '-device', 'loader,addr=0x4006fffc,data=0xd28a2ac1,data-len=4',  # mov x1, #0x5156
          '-device', 'loader,addr=0x40070000,data=0x14003fffd2aae600,data-len=8',  # x0 = FDT, b entry
          '-device', 'loader,addr=0x4006fffc,cpu-num=0']


def digest(data):
    return hashlib.sha256(data).hexdigest()


def check_machine(nodes):
    """Verify QEMU's generated DT, distinct from the synthetic LK input."""
    expected = {
        '/memory@40000000': {'reg': struct.pack('>QQ', 0x40000000, 6 << 30)},
        '/intc@8000000': {'compatible': b'arm,gic-v3\0',
                          'reg': struct.pack('>4Q', 0x08000000, 0x10000, 0x080a0000, 0xf60000)},
        '/pl011@9000000': {'reg': struct.pack('>QQ', 0x09000000, 0x1000)},
        '/timer': {'interrupts': struct.pack('>15I', 1, 13, 4, 1, 14, 4, 1, 11, 4, 1, 10, 4, 1, 12, 4)},
        '/psci': {'method': b'smc\0'},
    }
    for cpu in range(8):
        expected[f'/cpus/cpu@{cpu}'] = {'reg': struct.pack('>I', cpu), 'enable-method': b'psci\0',
                                       'compatible': b'arm,cortex-a76\0'}
    for path, attrs in expected.items():
        if any(nodes.get(path, {}).get(k) != value for k, value in attrs.items()):
            raise ValueError(f'Unexpected virtual machine resources at {path}')
    if (sum(n.startswith('/cpus/cpu@') for n in nodes) != 8 or
            sum(n.startswith('/memory@') for n in nodes) != 1):
        raise ValueError('Unexpected virtual CPU or memory nodes')


def make_disk(work, media, mode):
    """Only two regular files, inside a new raw FAT image in the project build directory."""
    folder = 'EFI/OPPO/' + mode.upper()
    disk = work / 'linux.fat'
    with disk.open('xb') as raw:
        raw.truncate(64 << 20)
    subprocess.run(['mformat', '-i', str(disk), '-v', 'QEMURAM', '-N', '20261224', '::'], check=True)
    subprocess.run(['mmd', '-i', str(disk), '::/EFI', '::/EFI/OPPO', '::/' + folder], check=True)
    stamps = {}
    for name in ('LINUX.EFI', 'INITRD.GZ'):
        source = (media / folder / name).resolve(strict=True)
        if not source.is_file() or not 0 < source.stat().st_size < 64 << 20:
            raise ValueError(f'Invalid {name}')
        dest = '::/' + folder + '/' + name
        subprocess.run(['mcopy', '-i', str(disk), str(source), dest], check=True)
        data = subprocess.check_output(['mtype', '-i', str(disk), dest])
        if data != source.read_bytes():
            raise ValueError(f'FAT readback mismatch for {name}')
        stamps[name] = digest(data)
    return stamps


def decode_pixels(pixels, glyphs):
    if len(pixels) != PIXELS:
        raise ValueError('Short virtual framebuffer capture')

    def white(x, y):
        offset = y*STRIDE + x*4
        return pixels[offset:offset+3] == b'\xff\xff\xff'

    def line(n):
        result = ''
        for column in range(32):
            rows = tuple(sum(1 << (4-b) for b in range(5)
                             if white((2+6*column+b)*4, (10*n+r)*4)) for r in range(7))
            result += glyphs.get(rows, '?')
        return result.rstrip()

    return [line(i) for i in range(12)]


def wait_report(guest, local, profile):
    font = (ROOT / 'OppoReno5LitePkg/Include/Library/OppoGlyphs.h').read_text()
    glyphs = {tuple(map(int, rows.split(','))): char for char, rows in re.findall(r"\{'(.)',\{([\d,]+)\}\}", font)}

    def decode(data):
        lines = decode_pixels(data, glyphs)
        if lines[0].startswith('FAIL '):
            raise ValueError(lines[0])
        if lines[-1] == 'RESET IN 60 SECONDS' and '?' not in ''.join(lines):
            if not lines[0].startswith(f'LINUX {profile.upper()} KIB '):
                raise ValueError('Wrong Linux diagnostic')
            return lines
        return None

    return wait_payload(guest, local, FRAME, PIXELS, decode)


def wait_payload(guest, local, address, size, decode, *, timeout=180, uart_stop=None, observe_map=None):
    """Read the virtual display, optional map metadata and require a real guest reset."""
    path, raw, uart = local / 'qmp', local / 'pixels', local / 'serial'
    if not (0x76520000 <= address < address + size <= 0x76520000 + STRIDE * 2400):
        raise ValueError('Outside simulated display')
    deadline = time.monotonic() + timeout
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(12)
        while not path.is_socket():
            if guest.poll() is not None or time.monotonic() >= deadline:
                raise RuntimeError('QMP missing')
            time.sleep(0.1)
        sock.connect(str(path))
        with sock.makefile('rwb', buffering=0) as s:
            if 'QMP' not in qmp_reply(s) or 'return' not in qmp_command(s, 'qmp_capabilities'):
                raise RuntimeError('QMP initialization failed')
            while time.monotonic() < deadline:
                if guest.poll() is not None:
                    raise RuntimeError('Guest exited before Linux reported')
                log = uart.read_text() if uart.exists() else ''
                if 'BOOT RETURNED ' in log or 'FAIL ' in log:
                    raise RuntimeError('Virtual EFI replay stopped')
                if uart_stop is not None and uart_stop in log.splitlines():
                    decoded = None  # Observation of an expected refusal, still require a guest reset.
                    break
                if 'BEGIN 5 Success' in log:
                    result = qmp_command(s, 'pmemsave', val=address, size=size, filename=str(raw))
                    if 'return' not in result:
                        raise RuntimeError('Virtual framebuffer capture failed')
                    decoded = decode(raw.read_bytes())
                    if decoded is not None:
                        if observe_map is not None:
                            decoded = observe_map(s, local, decoded)
                        break
                time.sleep(1)
            else:
                raise RuntimeError('Timeout waiting for Linux counters')
            # Do not accept a process timeout, monitor quit or host stop as a guest reset.
            sock.settimeout(150 if uart_stop else 85)
            while packet := s.readline():
                event = json.loads(packet)
                if event.get('event') == 'SHUTDOWN':
                    if event['data'].get('reason') != 'guest-reset':
                        raise RuntimeError('Unexpected shutdown')
                    return decoded
            raise RuntimeError('Missing guest reset')


def capture(media, profile):
    mode = 'slot' if profile == 'types' else profile
    return boot_guest(media, mode, reference(profile)[1], lambda g, buf: wait_report(g, buf, profile))


def boot_guest(media, mode, expected, reader, *, verbose=False, low_windows=None,
               guard_watch=None, load_watch=None):
    """Use the approved kernel for this mode and the exact archive of this experiment."""
    if mode not in ('slot', 'edge', 'audit') or ROOT not in OUT.resolve().parents:
        raise ValueError('Invalid QEMU build or profile')
    if expected['LINUX.EFI'] != reference(mode)[1]['LINUX.EFI']:
        raise ValueError('Unexpected Linux kernel')
    directory = OUT / 'traced' if verbose else OUT
    if low_windows is not None:
        if mode != 'slot' or verbose:
            raise ValueError('Low windows require plain virtual SLOT')
        directory = OUT / (low_windows.value if isinstance(low_windows, Guard) else 'low-windows')
    if ROOT not in directory.resolve().parents:
        raise ValueError('Virtual FD outside build tree')
    image = directory / f'{mode}-qemu-only.fd'
    with tempfile.TemporaryDirectory(dir=OUT) as tmp, tempfile.TemporaryDirectory(dir='/tmp') as buffers:
        work, local = Path(tmp), Path(buffers)
        subprocess.run([QEMU, '-machine', MACHINE + ',dumpdtb=virt.dtb', *ARGS],
                       check=True, cwd=work, timeout=30)
        check_machine(lk.parse_fdt((work / 'virt.dtb').read_bytes()))
        fdt = make_handoff(work, low_windows=low_windows)
        hashes = make_disk(work, media, mode)
        if hashes != expected:
            raise ValueError('Use the matching published kernel and initrd builds for this replay')
        hashes['synthetic_fdt'] = digest(fdt)
        firmware = image.read_bytes()
        check_virtual_entry(firmware)
        hashes['qemu_only_fd'] = digest(firmware)
        (work / 'virtual.fd').write_bytes(firmware)
        cmd = [QEMU, '-machine', MACHINE, *ARGS, '-kernel', 'virtual.fd', *LOADER,
               '-serial', f'file:{local}/serial', '-qmp', f'unix:{local}/qmp,server=on,wait=off']
        observe = guard_watch is not None or load_watch is not None
        if observe:
            if load_watch is not None:
                if guard_watch is not None or low_windows != Guard.LIMIT or load_watch.resolve() != media.resolve():
                    raise ValueError('The 4 GiB observer requires the dedicated plan-limit replay')
                fixture, outputs = 'load', ('load.tsv', 'order.tsv', 'watch.tsv', 'guard.tsv')
                shutil.copyfile(media / 'guard.so', work / 'guard.so')
                cmd.extend(['-plugin', './guard.so,fixture=guard,probe=0'])
            else:
                if low_windows != Guard.ALL or guard_watch.resolve() != media.resolve():
                    raise ValueError('The guard observer requires its own full-pin replay')
                fixture, outputs = 'guard,probe=0', ('watch.tsv', 'guard.tsv')
            shutil.copyfile(media / 'observer.so', work / 'observer.so')
            cmd[cmd.index('-accel') + 1] = 'tcg,thread=single'
            cmd.extend(['-plugin', './observer.so,fixture=' + fixture])
        with subprocess.Popen(cmd, cwd=work) as guest:
            try:
                lines = reader(guest, local)
                if guest.wait(timeout=10) != 0:
                    raise RuntimeError('Nonzero QEMU exit')
            finally:
                if guest.poll() is None:
                    guest.kill()
        if observe:
            for name in outputs:
                with (media / name).open('xb') as save:
                    save.write((work / name).read_bytes())
        return lines, (local / 'serial').read_text().splitlines(), hashes


def reference(profile):
    """Get the measured display and public media checksums, never a hardware dump."""
    mode = 'edge' if profile == 'edge' else 'slot'
    evidence = ROOT / 'evidence'
    board = json.loads((evidence / f'linux-{mode}-cph2205-2026-12-24.json').read_text())
    expected = board['media_sha256']
    if profile == 'types':
        typed = json.loads((evidence / 'linux-types-qemu-2026-12-24.json').read_text())
        expected = {name: value['sha256'] for name, value in typed['inputs'].items() if name in expected}
    return (evidence / board['transcription']).read_text().splitlines(), expected


def evaluate(profile, screen, uart, hashes):
    from ram_virt_checks import check_trace, compare_linux
    mode = 'edge' if profile == 'edge' else 'slot'
    physical, expected = reference(profile)
    if {key: hashes[key] for key in ('LINUX.EFI', 'INITRD.GZ')} != expected:
        raise ValueError('Media differ from reference')
    trace = check_trace(uart, mode)
    result = compare_linux(trace, screen, profile, physical)
    names = ('efi_low_kib', 'efi_high_kib', 'efi_total_kib', 'present_kib', 'memtotal_kib',
             'boot_reserved_kib', 'initrd_freed_kib', 'init_freed_kib', 'residual_kib')
    comparison = 'TYPES counters in common with SLOT' if profile == 'types' else 'all 12 rows of ' + mode.upper()
    return dict(profile=profile.upper(), matched=comparison, sha256=hashes, **trace, linux_screen=screen,
                linux={k: result[k] for k in names}, shutdown='guest-reset')


def report(runs, qemu):
    summary = dict(scope='QEMU virt only. Synthetic LK handoff and FAT. Native EDK2 RAM path. '
                         'No phone run, hardware isolation result or new memory authorization.',
                   qemu=qemu, machine=MACHINE, ram_mib=6144, virtual_cpus=8, linux_maxcpus=1,
                   runs=runs)
    by_mode = {run['profile']: run for run in runs}
    if 'SLOT' in by_mode and 'EDGE' in by_mode:
        summary['slot_minus_edge_kib'] = {key[:-4]: value - by_mode['EDGE']['linux'][key]
                                         for key, value in by_mode['SLOT']['linux'].items()}
    if 'SLOT' in by_mode and 'TYPES' in by_mode:
        if by_mode['SLOT']['linux'] != by_mode['TYPES']['linux']:
            raise ValueError('TYPES changes Linux totals')
        for key in ('LINUX.EFI', 'synthetic_fdt', 'qemu_only_fd'):
            if by_mode['SLOT']['sha256'][key] != by_mode['TYPES']['sha256'][key]:
                raise ValueError('SLOT/TYPES inputs differ beyond initrd')
    return summary


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    profiles = ('edge', 'slot', 'types')
    for name in profiles:
        parser.add_argument('--' + name, type=Path, metavar='MEDIA', help='root from prepare_linux_ram_media.sh')
    args = vars(parser.parse_args())
    if not any(args.values()):
        parser.error('select --edge, --slot and/or --types')
    version = subprocess.check_output([QEMU, '--version'], text=True).splitlines()[0]
    results = [evaluate(name, *capture(args[name], name)) for name in profiles if args[name]]
    print(json.dumps(report(results, version), indent=2))
