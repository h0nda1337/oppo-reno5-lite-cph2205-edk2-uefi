#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Migrate anonymous data out of a high CMA pool on diskless QEMU virt only."""
import argparse
from functools import partial
from io import StringIO
import json
from pathlib import Path
import gzip
import shutil
import struct
import subprocess
import tempfile

import ram_budget_shapes as model
import ram_migration_checks as checks
import ram_virt_direct as d
from ram_virt_checks import require
from recovery_image import Entry, pack_newc
import run_ram_load as load
import run_ram_watch as watch

DEVICE = '/cma-binding-probe'
LINK = struct.pack('>I', 0xa500)
MODULES = ('lab_cma_cycle', 'ram_owner_observer', 'lab_pool_pages')


def binding(shape, length, mode):
    """A private phandle binds only the virtual consumer. No board DT is read or written."""
    require(mode in checks.CASES and shape.name == 'slot_separate' and shape.policy == 'separate',
            'Only the dual-pool SLOT model is supported')
    props = d.properties(shape, length)
    props[d.POOL]['phandle'] = LINK
    node = {'compatible': b'oppo-lab,qemu-cma-consumer\0', 'oppo-lab,virtual-cycle': b''}
    if mode != 'missing':
        node['memory-region'] = LINK
    if mode in ('whole', 'abort', 'reverse'):
        node['oppo-lab,' + mode] = b''
    props[DEVICE] = node
    return props


def modules(work, headers):
    mod = work / 'modules'
    mod.mkdir()
    consumer = d.SOURCE / 'cma-consumer'
    observer = d.SOURCE.parent / 'linux-ram-observer'
    for name, path in zip(MODULES, (consumer, observer, consumer), strict=True):
        shutil.copyfile(path / (name + '.c'), mod / (name + '.c'))
    (mod / 'Kbuild').write_text('obj-m += lab_cma_cycle.o ram_owner_observer.o lab_pool_pages.o\n')
    subprocess.run(['make', '-s', '-j2', '-C', headers.resolve(), 'ARCH=arm64',
                    'CROSS_COMPILE=aarch64-linux-gnu-', 'M=' + str(mod.resolve()),
                    'KCFLAGS=-ffile-prefix-map=' + str(mod.resolve()) + '=virt-module', 'modules'],
                   stdout=subprocess.DEVNULL, check=True, timeout=240)
    files = {}
    for name in MODULES:
        data = (mod / (name + '.ko')).read_bytes()
        require(data[:6] == b'\x7fELF\x02\x01' and data[16:20] == b'\x01\x00\xb7\x00' and
                b'vermagic=6.12.117+deb13-arm64 ' in data, 'Unexpected guest module target')
        require(bytes(str(mod.resolve()), 'utf8') not in data, 'Non-reproducible local build path')
        files[name + '.ko'] = data
    return files


def archive(work, headers):
    load.build_word_test(work, d.SOURCE / 'virt-migrate.c')
    files = {'init': (work / 'init').read_bytes(), **modules(work, headers)}
    entries = []
    for i, name in enumerate([*files, 'proc', 'sys', 'dev'], 1):
        mode = 0o040755 if name not in files else 0o100755 if name == 'init' else 0o100644
        attrs = (i, mode, 0, 0, 2 if name not in files else 1, 0, 0, 0, 0, 0, 0, 0, 0)
        entries.append(Entry(name, attrs, files.get(name, b'')))
    raw = pack_newc(entries)
    data = subprocess.check_output(['gzip', '-n'], input=raw)
    require(gzip.decompress(data) == raw, 'Corrupt virtual archive')
    rd = work / 'initrd'
    rd.write_bytes(data)
    return rd, {name: d.v.digest(blob) for name, blob in files.items()}


def run(kernel, headers, header):
    require(d.v.ROOT in d.v.OUT.resolve().parents, 'Virtual build outside project')
    d.v.OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=d.v.OUT, prefix='migration-') as directory:
        work = Path(directory)
        inputs = d.base_inputs(work, kernel)
        board = d.lk.parse_fdt((work / 'base.dtb').read_bytes())
        require(all(node.get(key) != LINK for node in board.values() for key in ('phandle', 'linux,phandle')),
                'CMA test phandle already in use')
        rd, files = archive(work, headers)
        source = d.SOURCE / 'ram-migrate-watch.c'
        watch.plugin(work, header, source)
        shape = model.scenarios()['slot_separate']
        report = []
        length = rd.stat().st_size
        for mode in checks.CASES:
            with StringIO() as trace:
                serial, digest = d.boot(work, shape, rd, prepare=partial(binding, mode=mode),
                                        timeout=1200, migration_trace=trace)
                report.append(checks.analyze(mode, serial, trace.getvalue(), length, digest))
        return dict(scope='Synthetic DMA consumer and process in QEMU virt. No physical device.',
                    limits='CPU data only. No hardware DMA, radio, secure memory service or EFI handoff.',
                    **inputs, plugin_header_sha256=watch.HEADER, observer_sha256=d.v.digest(source.read_bytes()),
                    initrd_sha256=d.v.digest(rd.read_bytes()), initrd_bytes=length,
                    guest_files_sha256=files, tests=report)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path)
    parser.add_argument('headers', type=Path, help='Prepared Debian ARM64 guest kernel headers')
    parser.add_argument('header', type=Path, help='Pinned QEMU 10.0.13 qemu-plugin.h')
    args = parser.parse_args()
    print(json.dumps(run(args.kernel, args.headers, args.header), indent=2))
