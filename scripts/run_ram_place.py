#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Cross-check PLACE from the framebuffer and from TCG at both kernel placements."""
import argparse
from functools import partial
import json
from pathlib import Path
import tempfile

import linux_ram_place as place
import run_ram_order as order
from run_ram_machine import build, checks, media, require, virt


def compare(counters, control, proof):
    expected = control['linux']
    original = control['observer']['exit_boot_services']
    require(proof == original | {'matched_archive_bytes': place.SIZE}, 'EFI handoff changed')
    require(counters['exact_physical_fields'] and counters['same_order'] and
            counters['addresses']['code'] == proof['kernel_base'] and
            int(counters['addresses']['aligned'], 16) + 0x1db7610 == int(proof['stub_pc'], 16) and
            int(counters['addresses']['code'], 16) + 0x1d240f0 == int(proof['linux_pc'], 16) and
            (counters['loader_images'] - 1) * 37888 == proof['kernel_copy_kib'],
            'Linux resources disagree with observed placement')
    for field in ('before_kib', 'final_kib', 'memtotal_kib', 'descriptors', 'swiotlb_kib'):
        require(counters[field] == expected[field], 'Unexpected change in ' + field)


def trace(checkpoints, maps, transaction, exit_trace, level, counters, header, *, keep_ranges, control):
    # PLACE has a different panel. Recheck the entire reference receipt against
    # this boot's independently observed HOB, GCD, MMU and DXE stages.
    proof, _, rows = checks.observe(checkpoints, maps, transaction, exit_trace, level, control['linux'],
                                     header, place.ARCHIVE, place.SIZE)
    require(not keep_ranges and checks.describe(rows) == control['observer']['physical_ranges'],
            'Map differs from the compiled reference')
    compare(counters, control, proof['exit_boot_services'])
    return proof


def run(program, native, root, header):
    require(virt.ROOT in virt.OUT.resolve().parents, 'Build outside project')
    virt.OUT.mkdir(parents=True, exist_ok=True)
    ref = json.loads(place.ranges.RECORD.read_text())
    cases = {}
    with tempfile.TemporaryDirectory(dir=virt.OUT, prefix='placement-') as folder:
        work = Path(folder).resolve()
        version, hashes, sectors = order.machine.prepare(work, program, native, root, header, archive=place.ARCHIVE)
        require(hashes == ref['sha256'] | {'INITRD.GZ': place.ARCHIVE} and version == ref['qemu'] and
                (root / 'EFI/OPPO/AUDIT/INITRD.GZ').stat().st_size == place.SIZE, 'Changed PLACE inputs')
        files = {key: hashes[key] for key in media.NAMES}
        images = order.images(work, files, sectors)
        sectors['metadata'].add(order.ROOT//512+1)
        for name, image in zip(place.ranges.BASES, images, strict=True):
            order.install(work, image, files)
            boot = partial(order.machine.boot, work, program, sectors, 'ok', shifted=name == 'last',
                           panel_check=place.accounting, trace_check=partial(trace, control=ref[name]))
            plain = boot()
            measured = boot(observe=True)
            observer = measured.pop('observer')
            require(measured == plain and measured['linux']['reference'] == name, 'Observer or placement drift')
            handoff = observer['exit_boot_services']
            cases[name] = dict(**measured, handoff=handoff, matched_tcg_ranges=len(ref[name]['observer']['physical_ranges']))
    order.check_media(cases['first']['media'], cases['last']['media'])
    delta = {name: cases['last']['linux']['held_by_type_kib'][name] - value
             for name, value in cases['first']['linux']['held_by_type_kib'].items()}
    require(not sum(delta.values()), 'Total retention changed')
    return dict(scope='Four TCG boots of PLACE with AUDIT v2 and the two synthetic FAT16 directory orders.',
                limits='Linux metadata and TCG observations. No physical hardware or new memory.',
                control=place.ranges.RECORD.name, qemu=version, sha256=hashes, guest_resets=4,
                matched_without_observer=True, last_minus_first_held_kib=delta, cases=cases)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for param in ('program', 'fd', 'root', 'header'):
        parser.add_argument(param, type=Path)
    args = parser.parse_args()
    print(json.dumps(run(args.program.resolve(), args.fd, args.root.resolve(), args.header), indent=2))
