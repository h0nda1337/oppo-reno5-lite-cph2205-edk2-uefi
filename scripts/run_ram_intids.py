#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Isolate GIC handler storage and FAT directory order in the native RAM fixture."""
import argparse
from functools import partial
import json
from pathlib import Path
import tempfile

import ram_intid_checks as check
import run_ram_order as order
from run_ram_machine import build, checks, media, require, virt, watch
from ram_intid_checks import place, ranges

PLUGIN = watch.SOURCE.with_name('ram-intid-watch.c')


def directories(work, files, sectors):
    first, last = order.images(work, files, sectors)
    start = order.ROOT + 32
    end = start + 17 * 32
    # Keep all 27 zero-length files. Both choices put EFI in the second
    # directory sector, so even the first root sector remains identical.
    middle = first[:start] + first[start+32:end] + first[start:start+32] + first[end:]
    require(media.layout(middle, files) == sectors and
            changed_sectors(middle, last) == [512], 'Unexpected FAT directory delta')
    return {16: middle, 27: last}


def changed_sectors(a, b):
    require(len(a) == len(b) == media.VOLUME, 'Wrong disk size')
    return [i//512 for i in range(0, len(a), 512) if a[i:i+512] != b[i:i+512]]


def trace(checkpoints, maps, transaction, exit_trace, level, counters, header, *,
          keep_ranges, control, intids, count, archive=place.ARCHIVE, size=place.SIZE, translations=None):
    # Require the same HOB, translation budget, runtime and payload
    # invariants as ORDER. Source variable KiB counts from this boot.
    ref = control[check.REFERENCE]
    fields = ('before_kib', 'final_kib', 'memtotal_kib', 'descriptors', 'swiotlb_kib')
    ledger = ref['linux'] | {k: counters[k] for k in fields}
    observation, _, rows = checks.observe(checkpoints, maps, transaction, exit_trace, level,
                                          ledger, header, archive, size)
    require(keep_ranges, 'Physical intervals required')
    observation['physical_ranges'] = checks.describe(rows)
    observation['allocation'] = check.allocation(intids, count, rows)
    if translations is not None:
        snapshots, _ = check.tables.records(maps)
        leaves, _ = check.tables.walk(*snapshots[0], level)
        prior, _ = translations.setdefault(count, (leaves, rows))
        require(prior == leaves, 'FAT order changed translations')
    return observation


def replay(work, program, count, pos, sectors, control, translations):
    boot = partial(order.machine.boot, work, program, sectors, 'ok',
                   panel_check=place.accounting, keep_ranges=True,
                   trace_check=partial(trace, control=control, count=count, translations=translations))
    plain = boot()
    measured = boot(observe=True, intid_plugin=work/'intids'/'observer.so',
                    shifted=plain['linux']['loader_images'] == 2)
    observer = measured.pop('observer')
    require(measured == plain, 'Observer effect')
    stages = {k: row['conventional_kib'] for k, row in observer['trace']['maps'].items()}
    delta = check.difference(observer['physical_ranges'], control[check.REFERENCE]['observer']['physical_ranges'])
    tables = observer['mmu']
    mmu = {k: tables[k] for k in ('snapshots', 'cpu_table_stores', 'normalized_leaves_sha256')}
    result = dict(files_before_efi=pos, plain_match=True, shutdown=plain['shutdown'],
                  screen=plain['screen'], allocation=observer['allocation'], stages=stages, mmu=mmu,
                  rsdp=observer['trace']['acpi']['rsdp'], changed_rows=delta,
                  handoff=observer['exit_boot_services'])
    require(check.check_panel(result, control) == plain['linux'], 'Inconsistent replay')
    return result, plain['media']


def run(standard, expanded, native, root, header):
    require(virt.ROOT in virt.OUT.resolve().parents, 'Build outside project')
    virt.OUT.mkdir(parents=True, exist_ok=True)
    control = json.loads(ranges.RECORD.read_text())
    files = json.loads(check.PHONE.with_suffix('.json').read_text())['media_sha256']
    cases = {}
    translations = {}
    stats = None
    for program, count in zip((standard, expanded), check.profiles(), strict=True):
        with tempfile.TemporaryDirectory(dir=virt.OUT, prefix='gic-ram-') as folder:
            work = Path(folder).resolve()
            version, hashes, sectors = order.machine.prepare(work, program, native, root, header, archive=place.ARCHIVE)
            require(hashes == control['sha256'] | {'INITRD.GZ': place.ARCHIVE} and version == control['qemu']
                    and all(files[k] == hashes[k] for k in media.NAMES), 'Wrong reference inputs')
            (work/'intids').mkdir()
            watch.plugin(work/'intids', header, source=PLUGIN)
            options = directories(work, files, sectors)
            sectors['metadata'].add(512)
            for pos, image in options.items():
                order.install(work, image, files)
                case, io = replay(work, program, count, pos, sectors, control, translations)
                if stats is None:
                    stats = io
                order.check_media(io, stats)
                cases[f'{count}-{pos}'] = case
    (baseline, old_rows), (expanded_leaves, new_rows) = (translations[k] for k in check.profiles())
    mmu = check.compare_leaves(baseline, expanded_leaves, old_rows, new_rows)
    require(mmu['baseline_sha256'] == cases['288-16']['mmu']['normalized_leaves_sha256'] and
            mmu['expanded_sha256'] == cases['512-16']['mmu']['normalized_leaves_sha256'],
            'Unexpected translation fingerprints')
    return dict(scope='Eight native TCG boots of PLACE. One synthetic FAT sector and two standard GIC ID counts.',
                limits='Simulated ranges only. Panel equality does not identify the physical directory or every range.',
                control=ranges.RECORD.name, base=check.REFERENCE, panel=check.PHONE.name, gic=check.GIC.name,
                qemu=version, sha256=dict(hashes, intid_observer=build.sha(PLUGIN)), guest_resets=2*len(cases),
                changed_sectors=[512], media={k: stats[k] for k in ('MSDC', 'volume', 'RAILS')},
                mmu=mmu, comparison=check.reconcile(cases, control), cases=cases)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for param in ('standard', 'expanded', 'fd', 'root', 'header'):
        parser.add_argument(param, type=Path)
    args = parser.parse_args()
    print(json.dumps(run(args.standard.resolve(), args.expanded.resolve(), args.fd.resolve(),
                         args.root.resolve(), args.header.resolve()), indent=2))
