#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Boot the ARM64 EFI app on AAVMF and read its post-exit ramfb pixels via QMP."""
import argparse
import json
from pathlib import Path
import re
import shutil
import socket
import subprocess
import tempfile
import time

def screen_lines(screen, glyphs, line_count=7):
    # QMP screendump writes an 8-bit binary PPM by default.
    with screen.open('rb') as source:
        if source.readline().strip() != b'P6':
            return []
        width, height = map(int, source.readline().split())
        if source.readline().strip() != b'255':
            return []
        pixels = source.read()
    scale = min(4, width // (32 * 6), height // 128)
    if not scale or len(pixels) != width * height * 3:
        return []

    def white(x, y):
        start = (y * width + x) * 3
        return pixels[start:start + 3] == bytes((255, 255, 255))

    def read_line(y):
        text = []
        for column in range(min(32, (width // scale - 2) // 6)):
            x = (2 + 6 * column) * scale
            rows = tuple(sum(1 << (4 - bit) for bit in range(5)
                             if white(x + bit * scale, y + row * scale))
                         for row in range(7))
            text.append(glyphs.get(rows, '?'))
        return ''.join(text).rstrip()

    top = min(height // 4, height - (119 if line_count > 10 else 99) * scale)
    # A single-line failure still has the short report's position.
    short_top = min(height // 4, height - 99 * scale)
    if short_top != top:
        first = read_line(short_top)
        if first.startswith('FAIL ') or first == 'EFI HANDOFF FAILED':
            return [first]
    return [read_line(top + 10 * line * scale) for line in range(line_count)]


def qmp_reply(stream):
    while packet := stream.readline():
        reply = json.loads(packet)
        if 'event' not in reply:
            return reply
    raise RuntimeError('QEMU closed the monitor')


def qmp_command(stream, command, **params):
    stream.write(json.dumps(dict(execute=command, arguments=params)).encode() + b'\n')
    return qmp_reply(stream)


def read_guest_report(command, work, complete, boot_timeout, line_count=7):
    font = (Path(__file__).resolve().parents[1] /
            'OppoReno5LitePkg/Include/Library/OppoGlyphs.h').read_text()
    glyphs = {tuple(map(int, rows.split(','))): char
              for char, rows in re.findall(r"\{'(.)',\{([\d,]+)\}\}", font)}
    with subprocess.Popen(command) as guest:
        try:
            deadline = time.monotonic() + boot_timeout
            with socket.socket(socket.AF_UNIX) as sock:
                sock.settimeout(20)
                while not (work / 'qmp').is_socket():
                    if guest.poll() is not None or time.monotonic() >= deadline:
                        raise RuntimeError('QEMU monitor unavailable')
                    time.sleep(0.2)
                sock.connect(str(work / 'qmp'))
                with sock.makefile('rwb', buffering=0) as stream:
                    qmp_reply(stream)
                    qmp_command(stream, 'qmp_capabilities')
                    shot = work / 'screen.ppm'
                    while time.monotonic() < deadline:
                        if 'return' in qmp_command(stream, 'screendump', filename=str(shot)):
                            lines = screen_lines(shot, glyphs, line_count)
                            if lines:
                                if lines[0].startswith('FAIL ') or lines[0] == 'EFI HANDOFF FAILED':
                                    raise ValueError(lines)
                                if complete(lines):
                                    break
                        time.sleep(1)
                    else:
                        raise RuntimeError('No complete RAM report on the emulated display')
                    sock.settimeout(85)
                    while packet := stream.readline():
                        event = json.loads(packet)
                        if event.get('event') == 'SHUTDOWN':
                            if event.get('data', {}).get('reason') != 'guest-reset':
                                raise RuntimeError(f'Unexpected guest shutdown: {event}')
                            break
                    else:
                        raise RuntimeError('QEMU exited without a guest reset event')
            if guest.wait(timeout=10) != 0:
                raise RuntimeError('Unexpected QEMU exit')
            return lines
        finally:
            if guest.poll() is None:
                guest.kill()


def measure(app, memory, code, variables):
    with tempfile.TemporaryDirectory(prefix='efi-ram-') as tmp:
        root = Path(tmp)
        esp = root / 'esp'
        loader = esp / 'EFI/BOOT/BOOTAA64.EFI'
        loader.parent.mkdir(parents=True)
        shutil.copyfile(app, loader)
        shutil.copyfile(variables, root / 'vars.fd')
        command = ['qemu-system-aarch64', '-machine', 'virt,gic-version=3', '-accel', 'tcg',
                   '-cpu', 'cortex-a76', '-smp', '2', '-m', str(memory),
                   '-drive', f'if=pflash,format=raw,readonly=on,file={code}',
                   '-drive', f'if=pflash,format=raw,file={root}/vars.fd',
                   '-drive', f'if=none,id=esp,format=vvfat,readonly=on,file=fat:{esp}',
                   '-device', 'virtio-blk-pci,drive=esp,bootindex=1', '-device', 'ramfb',
                   '-nic', 'none', '-display', 'none', '-no-reboot', '-monitor', 'none',
                   '-serial', f'file:{root}/serial', '-qmp', f'unix:{root}/qmp,server=on,wait=off']
        lines = read_guest_report(command, root, lambda items: (
            items[0] == 'EFI HANDOFF ACCEPTED' and re.fullmatch(r'TOTAL KIB \d+', items[-1])), 120)
        labels = ['LOW', 'HIGH', 'CONVENTIONAL', 'BOOT SERVICES', 'LOADER', 'TOTAL']
        counts = {}
        for label, line in zip(labels, lines[1:], strict=True):
            match = re.fullmatch(label + r' KIB (\d+)', line)
            if not match:
                raise ValueError(f'Unreadable counter: {line!r}')
            counts[label] = int(match[1])
        low, high, conventional, boot, loader, total = (counts[key] for key in labels)
        if (low + high != total or conventional + boot + loader != total or
                min(low, high, conventional, boot, loader) <= 0 or
                not (memory - 512) * 1024 <= total <= memory * 1024):
            raise ValueError(f'Unexpected totals at {memory} MiB: {counts}')
        return counts


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('--memory-mib', type=int, default=6144)
    parser.add_argument('--code', type=Path, default=Path('/usr/share/AAVMF/AAVMF_CODE.fd'))
    parser.add_argument('--vars', type=Path, default=Path('/usr/share/AAVMF/AAVMF_VARS.fd'))
    args = parser.parse_args()
    print(json.dumps(measure(args.app, args.memory_mib, args.code, args.vars), sort_keys=True))
