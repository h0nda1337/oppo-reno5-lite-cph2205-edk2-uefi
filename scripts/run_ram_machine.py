#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise the exact native AUDIT v2 firmware with single-threaded TCG and local fixtures."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import tempfile
import time

import build_ram_machine as build
import linux_map_types as types
import linux_ram_audit as audit
import ram_machine_checks as checks
import ram_machine_media as media
import ram_virt_fixture as fixture
from ram_virt_checks import require
import run_ram_tables as tables
import run_ram_virt as virt
import run_ram_watch as watch

OPTIONS = ['-cpu', 'cortex-a55,cntfrq=13000000', '-accel', 'tcg,thread=single', '-smp', '8',
           '-m', '6144', '-nodefaults', '-display', 'none', '-monitor', 'none', '-no-reboot',
           '-nic', 'none', '-serial', 'none']
MACHINE = 'virt,virtualization=on,gic-version=3,its=off'
LOADER = ['-device', 'loader,file=board-lk.dtb,addr=0x57300000,force-raw=on',
          '-device', 'loader,addr=0x4006fffc,data=0xaa1f03e1,data-len=4',
          '-device', 'loader,addr=0x40070000,data=0x14003fffd2aae600,data-len=8']
BASE = 0x76520000
SOURCE = watch.SOURCE.with_name('ram-machine-watch.c')
EXIT_SOURCE = SOURCE.with_name('ram-exit-watch.c')
BASE_DT = '6b541d2ec82fb2288fa1bf60fc4f30d6eb8bc566968404105f518f8238f89b86'


def entry(el):
    require(el in (1, 2), 'Select EL1 or EL2')
    if el == 1:
        return [*LOADER, '-device', 'loader,file=el1.bin,addr=0x40060000,force-raw=on',
                '-device', 'loader,addr=0x40060000,cpu-num=0']
    return [*LOADER, '-device', 'loader,addr=0x4006fffc,cpu-num=0']


def font():
    source = (virt.ROOT / 'OppoReno5LitePkg/Include/Library/OppoGlyphs.h').read_text()
    return {tuple(map(int, rows.split(','))): char for char, rows in re.findall(r"\{'(.)',\{([\d,]+)\}\}", source)}


def log_text(data, glyphs):
    """Decode the 2x5x7 red/white SEC and DXE debug console, not ConOut."""
    require(len(data) == virt.STRIDE * 2080, 'Truncated firmware console')
    # In either color the red channel is 255. Sample the top left of each square.
    result = []
    for row in range(130):
        start = row * 16 * virt.STRIDE
        if data.find(b'\xff', start, start + 16 * virt.STRIDE) == -1:
            continue
        letters = []
        for x in range(0, 1080 * 4, 48):
            dots = []
            for line in range(7):
                i = start + x + line * 2 * virt.STRIDE + 2
                p = data[i:i+40:8]
                dots.append(sum(1 << (4-b) for b in range(5) if p[b] == 255))
            letters.append(glyphs.get(tuple(dots), '?'))
        text = ''.join(letters).rstrip()
        if text:
            result.append(text)
    return result


def connect(guest, local, sock):
    sock.settimeout(25)
    path = local / 'qmp'
    deadline = time.monotonic() + 40
    while not path.is_socket():
        if guest.poll() is not None or time.monotonic() >= deadline:
            raise RuntimeError('Missing QMP channel')
        time.sleep(0.1)
    sock.connect(str(path))
    stream = sock.makefile('rwb', buffering=0)
    require('QMP' in virt.qmp_reply(stream) and 'return' in virt.qmp_command(stream, 'qmp_capabilities'),
            'QMP initialization failed')
    return stream


def capture(stream, local):
    frame = local / 'fb'
    raw = virt.qmp_command(stream, 'pmemsave', val=BASE + virt.STRIDE * 320,
                           size=virt.STRIDE * 2080, filename=str(frame))
    require('return' in raw, 'QMP virtual screen unavailable')
    return frame.read_bytes()


def await_reset(stream, sock, timeout=105):
    sock.settimeout(timeout)
    while packet := stream.readline():
        event = json.loads(packet)
        if event.get('event') == 'SHUTDOWN':
            require(event['data']['reason'] == 'guest-reset', 'Unexpected QEMU shutdown')
            return event['data']['reason']
    raise RuntimeError('Missing reset')


def check_machine(nodes):
    """Inspect the virtual wiring, independently of the synthetic LK data."""
    bindings = {
        '/memory@40000000': {'reg': struct.pack('>QQ', 0x40000000, 6 << 30)},
        '/intc@c000000': {'compatible': b'arm,gic-v3\0',
                          'reg': struct.pack('>4Q', 0x0c000000, 0x40000, 0x0c040000, 0x200000)},
        '/timer': {'interrupts': struct.pack('>15I', 1, 13, 4, 1, 14, 4, 1, 11, 4, 1, 10, 4, 1, 12, 4)},
        '/psci': {'method': b'smc\0'},
    }
    for n in range(8):
        mpidr = n << 8
        bindings[f'/cpus/cpu@{n}'] = {'reg': struct.pack('>I', mpidr),
                                       'enable-method': b'psci\0', 'compatible': b'arm,cortex-a55\0'}
    for path, fields in bindings.items():
        require(all(nodes.get(path, {}).get(k) == v for k, v in fields.items()),
                f'Unexpected virtual machine resource at {path}')
    require(sum(n.startswith('/cpus/cpu@') for n in nodes) == 8 and
            sum(n.startswith('/memory@') for n in nodes) == 1, 'Unexpected CPU or memory nodes')


def board_tree(work):
    """Extend the previous LK fixture with the native CPU, interrupt and display bindings."""
    require(virt.digest(fixture.make_handoff(work)) == BASE_DT, 'Unexpected base memory layout')
    with (work / 'handoff.dts').open('a') as stream:
        stream.write((build.TEMPLATE / 'board.dtsi').read_text())
    subprocess.run(['dtc', '-Wno-unique_unit_address', '-Wno-unit_address_vs_reg',
                    '-Wno-unit_address_format', '-Wno-status_is_string', '-Wno-simple_bus_reg',
                    '-S', str(fixture.FDT_BYTES), '-I', 'dts', '-O', 'dtb', 'handoff.dts',
                    '-o', 'board-lk.dtb'], cwd=work, check=True, timeout=30)
    raw = (work / 'board-lk.dtb').read_bytes()
    require(len(raw) == 241386 and virt.digest(raw) == checks.DT and
            types.check_layout(raw)['fdt_rounded_kib'] == 236, 'Unexpected synthetic LK tree')


def environment(scenario):
    env = dict(os.environ)
    env.pop('RAM_LAB_FAULT', None)
    if scenario in media.MEDIA_FAULTS:
        env['RAM_LAB_FAULT'] = scenario
    elif scenario not in ('ok', 'el2'):
        raise ValueError('Unknown RAM fixture')
    return env


def prepare(work, program, native, root, header, *, archive=audit.ARCHIVE):
    version = subprocess.check_output([program, '--version'], timeout=30, text=True).splitlines()[0]
    require(version.split()[:4] == ['QEMU', 'emulator', 'version', '10.0.13'], 'Build QEMU 10.0.13 first')
    build.verified(native, checks.FD)
    shutil.copyfile(native, work / 'native.fd')
    build.verified(work / 'native.fd', checks.FD)
    board_tree(work)
    tables.build_entry(work)
    watch.plugin(work, header, source=EXIT_SOURCE)
    (work / 'observer.so').rename(work / 'exit.so')
    watch.plugin(work, header, source=SOURCE)
    expected = dict(virt.reference('slot')[1], **{'INITRD.GZ': archive})
    require(virt.make_disk(work, root, 'audit') == expected, 'Wrong Linux or initrd version')
    sectors = media.layout((work / 'linux.fat').read_bytes(), expected)
    # Read QEMU's independent view of the board, before loading the guest FDT.
    subprocess.run([program, '-machine', MACHINE + ',dumpdtb=virt.dtb', *OPTIONS],
                   cwd=work, env=environment('ok'), check=True, timeout=40, capture_output=True)
    check_machine(virt.lk.parse_fdt((work / 'virt.dtb').read_bytes()))
    code = [build.TEMPLATE / name for name in (*build.FILES, 'board.dtsi')]
    code += [SOURCE, EXIT_SOURCE, SOURCE.with_name('ram-pattern-capture.h'), SOURCE.with_name('ram-table-capture.h')]
    hashes = dict(expected, qemu_source=build.PIN, native_fd=checks.FD, synthetic_fdt=checks.DT,
                  entry_el1=tables.ENTRY_SHA, plugin_header=watch.HEADER, fixture={p.name: build.sha(p) for p in code})
    return version, hashes, sectors


def read_console(stream, local, scenario, panel_check, *, profile='audit'):
    glyphs = font()
    deadline = time.monotonic() + 600
    sweep = False
    ready = None
    require('return' in virt.qmp_command(stream, 'cont'), 'Cannot start VM')
    while time.monotonic() < deadline:
        pixels = capture(stream, local)
        start = 280 * virt.STRIDE
        panel = virt.decode_pixels(pixels[start:start+virt.PIXELS], glyphs)
        if panel[0].startswith('FAIL '):
            raise ValueError(panel[0])
        if panel[-1] == 'RESET IN 60 SECONDS' and '?' not in ''.join(panel):
            require(scenario == 'ok' and sweep and ready is not None, 'Unexpected Linux handoff')
            media.check_screen(ready, scenario, profile=profile)
            panel_check(panel)
            return panel, ready
        rows = log_text(pixels, glyphs)
        if all(line in rows for line in media.boot_rows(media.BASE[:2], profile)):
            sweep = True
        if media.READY in rows and ready is None:
            require(scenario == 'ok', 'Negative case reached ReadyToBoot')
            ready = rows
        if media.RESET in rows:
            require(scenario != 'ok' and sweep and ready is None, 'Premature firmware reset')
            media.check_screen(rows, scenario, profile=profile)
            return None, rows
        time.sleep(0.45)
    raise RuntimeError('Missing terminal screen')


def launch(program, local, scenario, observer, *, panel_check=audit.accounting, load_plugin=None, shifted=False,
           intid_plugin=None, region_plugin=None, grain_plugin=None, profile='audit', read_map=None):
    machine = MACHINE
    extra = []
    if observer:
        require(scenario == 'ok', 'Expected a complete trace')
        with (local / 'virt.ram').open('xb') as ram:
            os.fchmod(ram.fileno(), 0o600)
            ram.truncate(tables.RAM)
        machine += ',memory-backend=ram'
        extra = ['-object', 'memory-backend-file,id=ram,size=6144M,mem-path=virt.ram,share=on',
                 '-plugin', str(observer) + ',fixture=native',
                 '-plugin', str(observer.with_name('exit.so')) + (',fixture=shifted' if shifted else ',fixture=native')]
    if load_plugin is not None:
        require(observer and scenario == 'ok', 'A load observer requires the full native trace')
        extra += ['-plugin', str(load_plugin) + ',fixture=load']
    if intid_plugin is not None:
        require(observer and scenario == 'ok', 'An allocation observer requires the full native trace')
        extra += ['-plugin', str(intid_plugin) + ',fixture=intids']
    if region_plugin is not None:
        require(not observer and scenario == 'ok', 'Observe MATCH separately from the firmware')
        extra += ['-plugin', str(region_plugin) + ',fixture=regions']
    if grain_plugin is not None:
        require(not extra and scenario == 'ok' and profile == 'grain', 'Use a separate GRAIN observer')
        extra += ['-plugin', str(grain_plugin) + ',fixture=grain']
    level = 2 if scenario == 'el2' else 1
    cmd = [program, '-machine', machine, *OPTIONS, '-kernel', 'native.fd', *entry(level), '-S',
           '-d', 'guest_errors,unimp', '-qmp', f'unix:{local}/qmp,server=on,wait=off', *extra]
    with (local / 'summary').open('xb') as log, subprocess.Popen(
            cmd, cwd=local, stderr=log, stdout=log, env=environment(scenario)) as guest:
        try:
            with socket.socket(socket.AF_UNIX) as sock, connect(guest, local, sock) as stream:
                cpu = virt.qmp_command(stream, 'query-cpus-fast')['return']
                require(len(cpu) == 8 and all(c['target'] == 'aarch64' for c in cpu), 'Wrong guest')
                panel, debug = read_console(stream, local, scenario, panel_check, profile=profile)
                if read_map is not None:
                    require(profile == 'grain' and panel, 'Need a complete GRAIN report')
                    read_map(stream, local, panel)
                reset = await_reset(stream, sock)
            require(guest.wait(timeout=30) == 0, 'Unexpected QEMU exit status')
        finally:
            if guest.poll() is None:
                guest.kill()
    return panel, debug, reset


def boot(work, program, sectors, scenario, observe=False, *, shifted=False, keep_ranges=False,
         panel_check=audit.accounting, trace_check=checks.analyze, intid_plugin=None, region_plugin=None):
    """Capture only aggregate results. Neither a guest dump nor a virtual disk survives."""
    with tempfile.TemporaryDirectory(dir='/dev/shm', prefix='native-ram-') as tmp:
        local = Path(tmp)
        minimum = (tables.RAM if observe else 0) + (128 << 20)
        require(shutil.disk_usage(local).free > minimum, 'Insufficient private tmpfs space')
        for name in ('linux.fat', 'board-lk.dtb', 'native.fd', 'el1.bin'):
            shutil.copyfile(work / name, local / name)
        plugin = work / 'observer.so' if observe else None
        panel, debug, reset = launch(program, local, scenario, plugin, shifted=shifted, panel_check=panel_check,
                                     intid_plugin=intid_plugin, region_plugin=region_plugin)
        metrics = media.validate((local / 'summary').read_text(), sectors, scenario)
        build.verified(local / 'linux.fat', build.sha(work / 'linux.fat'))
        result = dict(case=scenario, el=2 if scenario == 'el2' else 1, shutdown=reset, media=metrics)
        if not panel:
            return dict(**result, stopped=list(media.CLOSED[scenario]))
        result.update(screen=panel, linux=panel_check(panel))
        if region_plugin is not None:
            result['regions'] = (local / 'regions.tsv').read_text('ascii')
        if observe:
            reports = ((local / (name + '.tsv')).read_text() for name in ('checkpoints', 'maps', 'watch', 'exit'))
            with (work / 'linux.fat').open('rb') as disk:
                disk.seek(min(sectors['LINUX.EFI']) * 512)
                header = disk.read(4096)
            extra = {} if intid_plugin is None else {'intids': (local / 'intids.tsv').read_text()}
            proof = trace_check(*reports, 1, result['linux'], header, keep_ranges=keep_ranges, **extra)
            pointer = proof['trace']['acpi']['rsdp']
            require('OS ACPI INSTALLED=1 RSDP=' + pointer[2:].upper() + ' PAGES=1 BYTES=1528' in debug,
                    'ACPI readback mismatch')
            result['observer'] = proof
        return result


def compare(plain, observed):
    require(plain == {k: v for k, v in observed.items() if k != 'observer'},
            'Observer changed the Linux or SD results')
    baseline = audit.slot_accounting(virt.reference('slot')[0])
    previous = json.loads(watch.REF.read_text())['linux']
    result = plain['linux']
    delta = {k: result[k] - previous[k] for k in sorted(previous) if result[k] != previous[k]}
    require(result['memtotal_kib'] == baseline['memtotal_kib'] == previous['memtotal_kib'] and
            plain['linux']['descriptors'] == 97, 'Recheck native and previous virtual memory totals')
    return dict(vs_physical_slot_memtotal_kib=result['memtotal_kib'] - baseline['memtotal_kib'],
                vs_previous_virtual_audit=delta)


def run(program, native, root, header):
    require(virt.ROOT in virt.OUT.resolve().parents, 'Build outside project')
    virt.OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=virt.OUT, prefix='native-ram-') as directory:
        work = Path(directory).resolve()
        version, hashes, sectors = prepare(work, program, native, root, header)
        plain = boot(work, program, sectors, 'ok')
        observed = boot(work, program, sectors, 'ok', observe=True)
        comparison = compare(plain, observed)
        failures = [boot(work, program, sectors, case) for case in media.CLOSED]
        return dict(scope='TCG only, exact native AUDIT v2 FD with synthetic LK, GIC, PMIC and read-only SD.',
                    limits='No phone, physical timing, rails, DMA, storage or physical AUDIT measurements.',
                    qemu=version, cpu=OPTIONS[1], virtual_cpus=8, linux_maxcpus=1, ram_mib=6144,
                    sha256=hashes, linux_boots=2, matched_without_observer=True, accepted=observed,
                    rejected=failures, guest_resets=2 + len(failures), comparison=comparison)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('program', type=Path, help='Private QEMU built with build_ram_machine.py')
    parser.add_argument('fd', type=Path, help='Unchanged native sd-linux-audit-lab OPPONATIVE.fd')
    parser.add_argument('root', type=Path, help='Local media directory containing EFI/OPPO/AUDIT')
    parser.add_argument('header', type=Path, help='Pinned QEMU 10.0.13 qemu-plugin.h')
    args = parser.parse_args()
    print(json.dumps(run(args.program.resolve(), args.fd, args.root.resolve(), args.header), indent=2))
