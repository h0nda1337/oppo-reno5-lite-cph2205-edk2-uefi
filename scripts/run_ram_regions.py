#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Observe the validated memblock cursors of the unmodified MATCH initrd under TCG."""
import argparse
import json
from pathlib import Path
import tempfile

import run_ram_match as lab
from run_ram_match import build, check, ids, match, media, order, require, virt, watch

PLUGIN = ids.PLUGIN.with_name('ram-region-watch.c')
SOURCE = match.REFERENCE.with_name('ram-match-2026-12-25.json')


def collect(standard, expanded, native, root, header):
    require(virt.ROOT in virt.OUT.resolve().parents, 'Build outside project')
    virt.OUT.mkdir(parents=True, exist_ok=True)
    control = json.loads(SOURCE.read_text())
    payload = (root/'EFI'/'OPPO'/'AUDIT'/lab.RAMDISK).read_bytes()
    require(len(payload) == match.SIZE and virt.digest(payload) == match.ARCHIVE, 'Wrong MATCH initrd')
    logs = {}
    for program, count in zip((standard, expanded), check.profiles(), strict=True):
        with tempfile.TemporaryDirectory(dir=virt.OUT, prefix='regions-') as folder:
            work = Path(folder).resolve()
            version, hashes, sectors = order.machine.prepare(work, program, native, root, header, archive=match.ARCHIVE)
            require(version == control['qemu'] and hashes | {'intid_observer': build.sha(ids.PLUGIN)} ==
                    control['sha256'], 'Changed MATCH fixture')
            (work/'regions').mkdir()
            watch.plugin(work/'regions', header, source=PLUGIN)
            files = {k: hashes[k] for k in media.NAMES}
            images = ids.directories(work, files, sectors)
            short, short_files, offset = lab.shortened(images[16], payload, files, sectors)
            require(offset == control['directory_size_offset'], 'Wrong synthetic directory')
            sectors['metadata'].add(512)
            for key, trim in lab.NAMES:
                n, position = map(int, key.split('-'))
                if n != count:
                    continue
                name = key + ('-short' if trim else '')
                reference = control['cases'][name]
                disk, expected = (short, short_files) if trim else (images[position], files)
                require(expected[lab.RAMDISK] == reference['archive_sha256'], 'Unexpected payload')
                order.install(work, disk, expected)
                boot = order.machine.boot(work, program, sectors, 'ok', panel_check=match.accounting,
                                          region_plugin=work/'regions'/'observer.so')
                require(boot['shutdown'] == 'guest-reset' and reference['plain_match'] and
                        boot['screen'] == reference['screen'], 'Observer effect on MATCH')
                require({k: boot['media'][k] for k in ('volume', 'MSDC', 'RAILS')} == control['media'],
                        'Media access changed')
                logs[name] = boot['regions']
    require(set(control['cases']) == set(logs), 'Missing cases')
    return logs


if __name__ == '__main__':
    from ram_region_checks import report, parse
    parser = argparse.ArgumentParser(description=__doc__)
    for param in ('standard', 'expanded', 'fd', 'root', 'header'):
        parser.add_argument(param, type=Path)
    args = parser.parse_args()
    data = collect(args.standard.resolve(), args.expanded.resolve(), args.fd.resolve(),
                   args.root.resolve(), args.header.resolve())
    print(json.dumps(report({key: parse(value) for key, value in data.items()}), indent=2))
