#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run the small unpatched Linux 4.19.191 ARM64 reference kernel on virt."""
import argparse
import gzip
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

from recovery_image import Entry, pack_newc
from inspect_sparse_trace import inspect, records

ROOT = Path(__file__).resolve().parents[1]


def prepare(work):
    binary = work / 'init'
    subprocess.run(['aarch64-linux-gnu-gcc', '-Wall', '-Wextra', '-Werror', '-static', '-Os',
                    '-o', binary, ROOT / 'scripts/qemu-hardware/sparse-trace-init.c',
                    ROOT / 'scripts/ram_trace.c'], check=True)
    entries = []
    for i, name in enumerate(('dev', 'proc', 'sys', 'dev/console', 'init'), 1):
        data = binary.read_bytes() if name == 'init' else b''
        mode = 0o100755 if data else 0o020600 if name == 'dev/console' else 0o040755
        major, minor = (5, 1) if name == 'dev/console' else (0, 0)
        fields = (i, mode, 0, 0, 1, 0, len(data), 0, 0, major, minor, len(name)+1, 0)
        entries.append(Entry(name, fields, data))
    initrd = work / 'initrd.gz'
    initrd.write_bytes(gzip.compress(pack_newc(entries), mtime=0))
    return initrd


def run(work, kernel, initrd, mode):
    base, overlay, dtb = (work / path for path in ('base.dtb', 'test.dtbo', 'virt.dtb'))
    common = ['qemu-system-aarch64', '-nodefaults', '-display', 'none', '-nic', 'none',
              '-no-reboot', '-accel', 'tcg', '-cpu', 'cortex-a57', '-smp', '8', '-m', '6144', '-machine']
    machine = 'virt,gic-version=3'
    subprocess.run([*common, machine + ',dumpdtb=' + str(base)], check=True, timeout=30)
    source = (ROOT / 'scripts/qemu-hardware/sparse-guest.dts').read_text()
    if mode == 'shifted':
        source = source.replace('1bffff000', '1befff000').replace('0xbffff000 0 0x1000', '0xbefff000 0 0x1001000')
    subprocess.run(['dtc', '-Wno-avoid_unnecessary_addr_size', '-I', 'dts', '-O', 'dtb', '-o', overlay, '-'],
                   input=source, text=True, check=True)
    subprocess.run(['fdtoverlay', '-i', base, '-o', dtb, overlay], check=True)
    options = 'console=ttyAMA0 rdinit=/init ro panic=1 cma=0 swiotlb=noforce'
    if mode != 'silent':
        options += ' memblock=debug'
        if mode != 'default-log':
            options += ' log_buf_len=4M'
    result = subprocess.run([*common, machine, '-serial', 'stdio', '-kernel', kernel,
                             '-dtb', dtb, '-initrd', initrd, '-append', options],
                            capture_output=True, timeout=120, check=True)
    text = result.stdout.decode(errors='replace').replace('\r', '')
    (work / (mode + '.txt')).write_text(text)
    if text.count('SPARSE GUEST BEGIN\n') != 1 or text.count('SPARSE GUEST PASS\n') != 1:
        raise ValueError(f'Guest did not report success: {result.stderr[-300:]!r}\n{text[-600:]}')
    trace, rest = text.split('SPARSE GUEST BEGIN\n')[1].split('GUEST ONLINE\n')
    cpus, rest = rest.split('GUEST IOMEM\n')
    iomem, rest = rest.split('GUEST MEMORY\n')
    if cpus.strip() != '0-7':
        raise ValueError('Expected eight online virtual CPUs')
    return trace, iomem, rest.split('SPARSE GUEST PASS\n')[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path)
    parser.add_argument('--mode', choices=('reference', 'shifted', 'silent', 'default-log'), default='reference')
    args = parser.parse_args()
    base = ROOT / '.build'
    base.mkdir(exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix='sparse-guest-', dir=base))
    print('Local guest output:', work, flush=True)
    initrd = prepare(work)
    for path in (args.kernel, initrd):
        print(path.name, hashlib.sha256(path.read_bytes()).hexdigest())
    trace, iomem, meminfo = run(work, args.kernel, initrd, args.mode)
    mem = {line.split(':')[0]: int(line.split()[1]) for line in meminfo.splitlines()
           if line.startswith(('MemTotal:', 'CmaTotal:'))}
    if mem['CmaTotal'] != 409600 or not 0 < mem['MemTotal'] < 6144 * 1024:
        raise ValueError(mem)
    count = len(records(trace))
    if args.mode == 'silent':
        try:
            inspect(trace, iomem)
        except ValueError as error:
            if not str(error).startswith('Need one named'):
                raise
            report = dict(no_attribution=True)
        else:
            raise ValueError('Attributed a buffer without a debug trace')
    else:
        report = inspect(trace, iomem)
        base = 0x19f000000 if args.mode == 'shifted' else 0x1a0000000
        if int(report['sparse']['base'], 16) != base:
            raise ValueError(report)
    print(json.dumps(dict(mode=args.mode, records=count, **mem, **report)))


if __name__ == '__main__':
    main()
