#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare four synthetic FAT layouts on the same read-only virtual SD controller."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

import run_ram_machine as machine
from ram_virt_checks import require
from run_ram_machine import build, media, virt

FOLDER = 'EFI/OPPO/AUDIT'
PROFILES = ((16, 0), (16, 2048), (32, 0), (32, 2048))
CONTROL = virt.ROOT / 'evidence/ram-machine-2026-12-25.json'


def make_image(work, root, expected, bits, first):
    require((bits, first) in PROFILES, 'Unknown test case')
    disk = work / 'linux.fat'
    with disk.open('xb') as f:
        f.truncate(media.VOLUME)
        if first:
            f.write(media.mbr(first, bits))
    spec = str(disk) + (f'@@{512 * first}' if first else '')
    total = media.VOLUME // 512 - first
    flags = ['-F', '-c', '1'] if bits == 32 else []

    def command(name, *args):
        subprocess.run([name, '-i', spec, *args], check=True, timeout=60)

    command('mformat', '-v', 'QEMURAM', '-N', '20261224', '-T', str(total), '-H', str(first), *flags, '::')
    command('mmd', '::/EFI', '::/EFI/OPPO', '::/' + FOLDER)
    for name in media.NAMES:
        src = root / FOLDER / name
        build.verified(src, expected[name])
        command('mcopy', str(src), '::/' + FOLDER + '/' + name)
    return media.layout(disk.read_bytes(), expected, first, bits)


def group(baseline, boots):
    pairs = [(case['fat'], case['lba']) for case in boots]
    require(tuple(pairs) == PROFILES, 'Missing or duplicate SD profile')
    ref = baseline['accepted']
    for case in boots:
        require(case['shutdown'] == 'guest-reset' and case['screen'] == ref['screen'] and
                case['linux'] == ref['linux'] and case['el'] == 1 and case['case'] == 'ok',
                'Layout changed a Linux measurement')
        stats = case['media']
        require(stats['RAILS'] == ref['media']['RAILS'] and
                stats['volume']['required'] == stats['volume']['observed'], 'Bad PIO or rail profile')
    require(boots[0]['media'] == ref['media'], 'Unpartitioned FAT16 changed')
    return [dict(fat=c['fat'], first_lba=c['lba'], shutdown=c['shutdown'], **c['media']) for c in boots]


def run(program, native, root, header):
    baseline = json.loads(CONTROL.read_text())
    require(virt.ROOT in virt.OUT.resolve().parents, 'Build outside project')
    virt.OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=virt.OUT, prefix='ram-layout-') as d:
        work = Path(d).resolve()
        version, hashes, sectors = machine.prepare(work, program, native, root, header)
        require(version == baseline['qemu'] and hashes == baseline['sha256'], 'Changed control inputs')
        results = []
        for bits, first in PROFILES:
            if first or bits == 32:
                (work / 'linux.fat').unlink()
                sectors = make_image(work, root, hashes, bits, first)
            results.append(dict(fat=bits, lba=first, **machine.boot(work, program, sectors, 'ok')))
        return dict(scope='TCG only. Four freshly constructed 64 MiB images. No physical card or timing data.',
                    control=CONTROL.name, sha256=hashes, qemu=version, el=1, guest_resets=len(results),
                    boots=group(baseline, results), identical_screen=results[0]['screen'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('program', 'fd', 'root', 'header'):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    print(json.dumps(run(args.program.resolve(), args.fd, args.root.resolve(), args.header), indent=2))
