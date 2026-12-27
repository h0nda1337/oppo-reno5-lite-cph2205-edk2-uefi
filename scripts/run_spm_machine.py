#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Boot an unmodified CPH2205 SPM diagnostic against a strict synthetic register model."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time

from inspect_native_firmware import require_entry_probe
import inspect_spm_screen as panel
from ram_virt_checks import require
import run_ram_machine as vm
from run_ram_machine import build, tables, virt

TOP = 700
HEIGHT = 600
NEGATIVE = ['LK SPM BINDINGS REJECTED', 'NO SPM SAMPLES', 'RESET IN 60 SECONDS']
CASES = (('steady', 1), ('pulse', 2), ('bad', 1), ('reject', 2))


def read_panel(pixels, glyphs):
    require(len(pixels) == HEIGHT * virt.STRIDE, 'Short virtual status panel')
    def cell(line, column):
        def bit(y, x):
            off = (line * 50 + y * 5 + 2) * virt.STRIDE + (column * 30 + x * 5 + 2) * 4
            return pixels[off:off+3] == b'\xff\xff\xff'
        glyph = tuple(sum(1 << (4-x) for x in range(5) if bit(y, x)) for y in range(7))
        return glyphs.get(glyph, '?')
    return [''.join(cell(y, x) for x in range(36)).rstrip() for y in range(12)]


def observe(stream, local, case):
    path = local / 'pixels'
    glyphs = vm.font()
    require('return' in virt.qmp_command(stream, 'cont'), 'Cannot start guest')
    # Do not request a frame while the guest is sampling at 128 Hz.
    time.sleep(5)
    deadline = time.monotonic() + 45
    while time.monotonic() < deadline:
        time.sleep(1)
        result = virt.qmp_command(stream, 'pmemsave', val=vm.BASE + virt.STRIDE * TOP,
                                  size=virt.STRIDE * HEIGHT, filename=str(path))
        require('return' in result, 'Missing virtual display')
        lines = read_panel(path.read_bytes(), glyphs)
        if case == 'reject' and lines[:3] == NEGATIVE:
            return lines[:3]
        if lines[-1] == NEGATIVE[-1]:
            return lines
    raise RuntimeError(f'Incomplete {case} panel {lines!r}')


def check(case, lines, log):
    require(case in {c for c, _ in CASES}, 'Unknown fixture')
    count = 0 if case == 'reject' else 3341
    require(log.splitlines() == [f'SPM-MODEL {count} 3'], 'Unexpected guest event or transaction count')
    if not count:
        require(lines == NEGATIVE, 'Expected the rejection screen')
        return dict(status_reads=0, binding_rejected=True)
    sample = panel.report(lines)
    require(sample['late_samples'] == 0, 'Incomplete timing control')
    counts = list(sample['nonzero_samples'].values())
    expected = {'steady': ([257, 0, 257, 0, 0, 0, 0, 0, 0], 0, 0),
                'pulse': ([255, 2, 255, 128, 128, 128, 128, 128, 128], 256, 0),
                'bad': ([257, 0, 257, 0, 0, 1, 1, 0, 0], 2, 1)}
    require((counts, sample['changed_steps'], sample['invalid_samples']) == expected[case],
            'Disagreement with injected signals')
    masks = [(0x80000840, 0x80000840), (0, 0), (0, 0), (0, 0), (0, 0)]
    if case == 'pulse':
        masks = [(0x800008c0, 0x80000000), (0x80004, 0), (0x808, 0), (0x80000, 0), (0x1000000, 0)]
    elif case == 'bad':
        masks[2] = (0xfff, 0)
    require(sample['masks'] == {k: dict(any=f'0x{u:08x}', all=f'0x{a:08x}')
                                for k, (u, a) in zip(panel.MASKS, masks, strict=True)},
            'Unexpected masked status')
    fault = '0x10' if case == 'pulse' else '0x00'
    require(sample['isolation'] == dict(fault_any=fault, fault_all='0x00', changed_words=fault),
            'Unexpected isolation counter')
    return dict(status_reads=count, binding_rejected=False, late_samples=sample['late_samples'],
                changed_steps=sample['changed_steps'],
                invalid_samples=sample['invalid_samples'], counts=sample['nonzero_samples'],
                masks=sample['masks'], fault_any=fault, added_kib=sample['mapped_or_tested_kib'])


def test(work, program, case, el):
    # WSL cannot bind QMP sockets on a Windows volume. Keep only the socket
    # in its Linux temporary directory and keep all artifacts in the workspace.
    with tempfile.TemporaryDirectory(prefix='spm-') as sockets:
        return boot(work, program, case, el, Path(sockets))


def boot(work, program, case, el, sockets):
    local = work / case
    local.mkdir()
    for name in ('native.fd', 'board-lk.dtb', 'el1.bin'):
        shutil.copyfile(work / name, local / name)
    if case == 'reject':
        path = local / 'board-lk.dtb'
        raw = path.read_bytes()
        require(raw.count(b'mediatek,spm\0') == 1, 'Expected just one SPM node')
        path.write_bytes(raw.replace(b'mediatek,spm\0', b'mediatek,spx\0'))
    cmd = [program, '-machine', vm.MACHINE, *vm.OPTIONS, '-kernel', 'native.fd', *vm.entry(el), '-S',
           '-d', 'guest_errors,unimp', '-qmp', f'unix:{sockets}/qmp,server=on,wait=off']
    env = vm.environment('ok') | dict(OPPO_SPM_MODEL=case)
    with (local / 'log').open('xb') as log, subprocess.Popen(
            cmd, cwd=local, stderr=log, stdout=log, env=env) as guest:
        try:
            with socket.socket(socket.AF_UNIX) as sock, vm.connect(guest, sockets, sock) as stream:
                cpus = virt.qmp_command(stream, 'query-cpus-fast')['return']
                require(len(cpus) == 8 and all(c['target'] == 'aarch64' for c in cpus), 'Wrong machine')
                lines = observe(stream, local, case)
                reset = vm.await_reset(stream, sock)
            require(guest.wait(timeout=30) == 0, 'Unexpected guest exit')
        finally:
            if guest.poll() is None:
                guest.kill()
    return dict(entry_el=el, exit=reset, **check(case, lines, (local / 'log').read_text()))


def run(work, program, native, jobs):
    version = subprocess.check_output([program, '--version'], text=True, timeout=20).splitlines()[0]
    require(version.split()[:4] == ['QEMU', 'emulator', 'version', '10.0.13'], 'Unexpected QEMU')
    private = work / 'native.fd'
    shutil.copyfile(native, private)
    fd = require_entry_probe(private.read_bytes(), 'spm')['fd_sha256']
    vm.board_tree(work)
    tables.build_entry(work)
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        results = {name: pool.submit(test, work, program, name, el) for name, el in CASES}
        cases = {name: job.result() for name, job in results.items()}
    return dict(scope='QEMU only. Scripted MT6779 indicators, no physical state or DMA model.',
                inputs=dict(native_fd=fd, synthetic_tree=vm.checks.DT, entry_el1=tables.ENTRY_SHA,
                            qemu_source=build.PIN, register_model=build.sha(build.TEMPLATE / 'oppo-spm.inc')),
                cases=cases)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('program', type=Path)
    parser.add_argument('firmware', type=Path)
    parser.add_argument('--jobs', choices=(1, 2, 4), type=int, default=1)
    args = parser.parse_args()
    require(virt.ROOT in virt.OUT.resolve().parents, 'Outside project')
    virt.OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=virt.OUT, prefix='spm-') as tmp:
        print(json.dumps(run(Path(tmp), args.program.resolve(), args.firmware, args.jobs), indent=2))
