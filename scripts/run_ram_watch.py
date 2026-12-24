#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Replay frozen AUDIT in QEMU TCG with a host memory observer. No hardware inputs."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import shlex
import socket
import subprocess
import tempfile
import time

import linux_ram_audit as audit
from ram_watch_checks import check, require, variants
import run_ram_virt as v

HEADER = 'ceca12f3ba448340b38223617b1c66d7b92e0e0d78687d1e108c42287542836e'
SOURCE = Path(__file__).resolve().parent / 'qemu-hardware/ram-watch.c'
REF = v.ROOT / 'evidence/linux-ram-audit-v2-2026-12-24.json'


def plugin(work, header, source=SOURCE):
    raw = header.read_bytes()
    require(v.digest(raw) == HEADER, 'Expected the upstream QEMU 10.0.13 plugin header')
    (work / 'qemu-plugin.h').write_bytes(raw)
    flags = shlex.split(subprocess.check_output(['pkg-config', '--cflags', 'glib-2.0'], text=True))
    subprocess.run(['gcc', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-fvisibility=hidden',
                    '-shared', '-fPIC', '-I.', *flags, str(source), '-o', 'observer.so'],
                   cwd=work, check=True, timeout=30)


def wait_rejection(guest, local, timeout=30):
    """Resume a paused QEMU with a monitor already connected. Require an actual reset."""
    path = local / 'qmp'
    deadline = time.monotonic() + timeout
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(timeout)
        while not path.is_socket():
            if guest.poll() is not None or time.monotonic() >= deadline:
                raise RuntimeError('QMP missing')
            time.sleep(0.05)
        sock.connect(str(path))
        with sock.makefile('rwb', buffering=0) as f:
            if 'QMP' not in v.qmp_reply(f) or 'return' not in v.qmp_command(f, 'qmp_capabilities'):
                raise RuntimeError('QMP initialization failed')
            f.write(b'{"execute":"cont"}\n')
            resumed = success = False
            while packet := f.readline():
                event = json.loads(packet)
                if 'return' in event:
                    success = True
                elif event.get('event') == 'RESUME':
                    resumed = True
                elif event.get('event') == 'SHUTDOWN':
                    require(resumed and success and event['data']['reason'] == 'guest-reset',
                            'Not a guest reset')
                    return
                if time.monotonic() >= deadline:
                    break
            raise RuntimeError('Missing early reset')


def observe(work, args, payload, probe, accepted, *, timeout=30, post=None):
    require(post is None or (post in ('prior', 'vendor') and accepted and not probe), 'Invalid observer mode')
    options = f'fixture={post}' if post else f'fixture=audit,probe={probe}'
    (work / 'handoff.dtb').write_bytes(payload)
    stats = work / ('post.tsv' if post else 'watch.tsv')
    require(not stats.exists(), 'Stale observation')
    with tempfile.TemporaryDirectory(dir='/tmp') as tmp:
        local = Path(tmp)
        cmd = [v.QEMU, '-machine', v.MACHINE, *args, '-kernel', 'virtual.fd', *v.LOADER,
               '-serial', f'file:{local}/serial', '-qmp', f'unix:{local}/qmp,server=on,wait=off',
               '-plugin', f'./observer.so,{options}']
        if not accepted:
            cmd.append('-S')
        with subprocess.Popen(cmd, cwd=work) as guest:
            try:
                if accepted:
                    screen = v.wait_report(guest, local, 'audit')
                else:
                    wait_rejection(guest, local, timeout)
                    screen = None
                require(guest.wait(timeout=10) == 0, 'Nonzero emulator exit')
            finally:
                if guest.poll() is None:
                    guest.kill()
        uart = (local / 'serial').read_text().splitlines()
        report = stats.read_text().splitlines()
        stats.unlink()
        return report, screen, uart


def boot(work, args, payload, probe, accepted):
    report, screen, uart = observe(work, args, payload, probe, accepted)
    require(accepted or not uart, 'Unexpected BDS output on invalid handoff')
    return check(report, accepted), screen, uart


def setup(work, media, header, *, source=SOURCE, test_archive=None):
    ref = json.loads(REF.read_text())
    version = subprocess.check_output([v.QEMU, '--version'], text=True).splitlines()[0]
    require(version.startswith('QEMU emulator version 10.0.13 '), 'Expected QEMU 10.0.13')
    plugin(work, header, source)
    args = list(v.ARGS)
    tcg = args.index('-accel') + 1
    require(args[tcg] == 'tcg', 'Expected TCG')
    args[tcg] = 'tcg,thread=single'
    subprocess.run([v.QEMU, '-machine', v.MACHINE + ',dumpdtb=virt.dtb', *args],
                   check=True, cwd=work, timeout=30)
    v.check_machine(v.lk.parse_fdt((work / 'virt.dtb').read_bytes()))
    original = v.make_handoff(work)
    fd = (v.OUT / 'audit-qemu-only.fd').read_bytes()
    v.check_virtual_entry(fd)
    hashes = dict(v.make_disk(work, media, 'audit'), synthetic_fdt=v.digest(original), qemu_only_fd=v.digest(fd))
    approved = ref['sha256'].copy()
    if test_archive is not None:
        require(source != SOURCE, 'The standard transaction control must use the original initrd')
        approved['INITRD.GZ'] = v.digest(test_archive)
    require(hashes == approved, 'Use the exact synthetic AUDIT build and media')
    (work / 'virtual.fd').write_bytes(fd)
    return ref, version, args, original, hashes


def run(work, media, header):
    ref, version, args, original, hashes = setup(work, media, header)
    valid, screen, uart = boot(work, args, original, 0, True)
    linux, trace = audit.cross_check(screen, uart)
    require(screen == ref['screen'] and linux == ref['linux'] and trace == ref['trace'],
            'The observer changed the published result')
    counts = Counter()
    inputs = hashlib.sha256()
    early = None
    for label, (probe, changed) in variants(original):
        observed, _, _ = boot(work, args, changed, probe, False)
        require(early is None or early == observed, 'Different SEC footprints')
        early = observed
        counts[label] += 1
        inputs.update(hashlib.sha256(changed).digest())
    require(counts == {'atag,boot': 16, 'atag,mdinfo': 12, 'ccci,modem_info_v2': 96,
                       'mode0': 1, 'ccci_fields': 3}, 'Incomplete negative matrix')
    return dict(scope='Synthetic AUDIT only. Data callbacks through the fifth EFI snapshot or early reset.',
                limits='Page footprints, not transferred bytes. Excludes instruction fetch, implicit hardware '
                       'walks, unreported helpers, DMA and the physical OPPO.',
                qemu=version, accelerator=args[args.index('-accel') + 1], inputs=hashes,
                plugin_header_sha256=HEADER, observer_source_sha256=v.digest(SOURCE.read_bytes()),
                accepted=dict(bds_stages=5, matches_audit=True, memtotal_kib=linux['memtotal_kib'], **valid),
                rejected=dict(cases=dict(counts), digest_of_ordered_sha256=inputs.hexdigest(),
                              first_changed_byte_read=sum(counts.values()), bds_entries=0, **early),
                guest_resets=sum(counts.values()) + 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path, help='Synthetic AUDIT media directory')
    parser.add_argument('header', type=Path, help='QEMU 10.0.13 qemu-plugin.h')
    args = parser.parse_args()
    require(v.ROOT in v.OUT.resolve().parents, 'Virtual build outside project')
    with tempfile.TemporaryDirectory(dir=v.OUT) as tmp:
        print(json.dumps(run(Path(tmp), args.media, args.header), indent=2))


if __name__ == '__main__':
    main()
