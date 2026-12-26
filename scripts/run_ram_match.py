#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare MATCH with PLACE in native TCG, changing only an initramfs size field in one pair."""
import argparse
from functools import partial
import gzip
import json
from pathlib import Path
import struct
import tempfile

import linux_ram_match as match
import run_ram_intids as ids
from run_ram_intids import build, order, check, media, ranges, require, virt, watch

NAMES = (('288-16', False), ('288-27', False), ('512-16', True), ('512-16', False))
RAMDISK = 'INITRD.GZ'


def shortened(disk, payload, files, sectors):
    """Change the length in the synthetic directory. Leave both FATs and all data bytes alone."""
    size = len(payload)
    require(320*1024 < size <= match.LIMIT and not size % match.PAGE and payload[-1] == 0 and
            gzip.decompress(payload) == gzip.decompress(payload[:-1]) and
            virt.digest(payload) == files[RAMDISK], 'Not a padded MATCH archive')
    root = max(sectors['metadata']) * 512
    pos, = (i for i in range(root, root+1024, 32) if disk[i:i+12] == b'INITRD  GZ \x20')
    at = pos + 28
    require(struct.unpack_from('<I', disk, at) == (size,), 'Unexpected file length')
    shorter = disk[:at] + struct.pack('<I', size-1) + disk[at+4:]
    digests = files | {RAMDISK: virt.digest(payload[:-1])}
    require(ids.changed_sectors(shorter, disk) == [pos//512] and
            media.layout(shorter, digests) == sectors, 'Short control changed disk layout')
    return shorter, digests, at


def compare_rows(values, rows, ref):
    """Independent EFI rows from TCG vs Linux's on-screen comparison."""
    diff = None
    for i, row in enumerate(rows, 1):
        if row not in ref:
            _, kind, (lo, hi), _ = row
            diff = dict(index=i, type=kind, start=hex(lo), end=hex(hi))
            break
    require(values['matching'] == len(set(rows) & set(ref)) and
            values['same_position'] == sum(a == b for a, b in zip(rows, ref)) and
            values['different_types'] == sorted({r[1] for r in set(rows) ^ set(ref)}) and
            values['first_difference'] == diff and values['exact_in_order'] == (rows == ref),
            'Independent map comparison disagrees with MATCH')


def compare(values, before, rows, size):
    """Both programs consume the same map. Exact input archive lengths differ."""
    old = check.place.accounting(before['screen'])
    for field in ('descriptors', 'loader_images', 'before_kib', 'final_kib', 'reconstructed_crc32',
                  'low_kib', 'swiotlb_kib'):
        require(values[field] == old[field], 'Changed relative to PLACE: ' + field)
    compare_rows(values, rows, match.reference())
    partial_kib = 4 if size % match.PAGE else 0
    released = size//match.PAGE * 4
    require(values['held_outside_reservations_kib'] == partial_kib and
            values['initrd_freed_kib'] == released and
            values['high_kib'] - old['high_kib'] == 4 - partial_kib, 'Unexpected partial-page accounting')


def pair(shorter, padded):
    a, b = (match.accounting(x['screen']) for x in (shorter, padded))
    require(shorter['size'] + 1 == padded['size'] and padded['size'] % match.PAGE == 0 and
            a['held_outside_reservations_kib'] == 4 and a['exact_in_order'] and
            shorter['profile'] == padded['profile'] == match.PROFILE, 'Invalid padding comparison')
    gain = dict(memtotal_kib=4, high_kib=4, initrd_freed_kib=4, held_outside_reservations_kib=-4,
                efi_minus_memtotal_kib=-4)
    require(b == a | {k: a[k] + v for k, v in gain.items()}, 'Another field changed with one zero byte')
    return gain


def replay(work, program, sectors, name, before, control, size, archive):
    n = int(name.split('-')[0])
    trace = partial(ids.trace, control=control, count=n, archive=archive, size=size)
    boot = partial(order.machine.boot, work, program, sectors, 'ok', panel_check=match.accounting,
                   keep_ranges=True, trace_check=trace)
    plain = boot()
    measured = boot(observe=True, shifted=plain['linux']['loader_images'] == 2,
                    intid_plugin=work/'intids'/'observer.so')
    observer = measured.pop('observer')
    require(measured == plain and plain['shutdown'] == 'guest-reset', 'Observer effect or missing reset')
    proof = observer['exit_boot_services']
    stages = {key: stage['conventional_kib'] for key, stage in observer['trace']['maps'].items()}
    require(proof == before['handoff'] | {'matched_archive_bytes': size} and
            observer['allocation'] == before['allocation'] and stages == before['stages'] and
            observer['trace']['acpi']['rsdp'] == before['rsdp'] and
            all(observer['mmu'][k] == v for k, v in before['mmu'].items()), 'Handoff changed')
    rows = ranges.read(observer)
    compare(plain['linux'], before, rows, size)
    case = dict(profile=name, size=size, archive_sha256=archive, screen=plain['screen'],
                plain_match=True, shutdown=plain['shutdown'], physical_map_sha256=proof['physical_map_sha256'],
                accepted_map_sha256=proof['accepted_map_sha256'])
    return case, plain['media']


def run(standard, expanded, native, root, header):
    require(virt.ROOT in virt.OUT.resolve().parents, 'Build outside project')
    virt.OUT.mkdir(parents=True, exist_ok=True)
    record = json.loads(match.REFERENCE.read_text())
    control = json.loads(ranges.RECORD.read_text())
    payload = (root/'EFI'/'OPPO'/'AUDIT'/RAMDISK).read_bytes()
    require(virt.digest(payload) == match.ARCHIVE and len(payload) == match.SIZE, 'Unreviewed MATCH payload')
    cases = {}
    stats = None
    for program, count in zip((standard, expanded), check.profiles(), strict=True):
        with tempfile.TemporaryDirectory(dir=virt.OUT, prefix='match-') as folder:
            work = Path(folder).resolve()
            version, hashes, sectors = order.machine.prepare(work, program, native, root, header, archive=match.ARCHIVE)
            hashes['intid_observer'] = build.sha(ids.PLUGIN)
            require(hashes == record['sha256'] | {RAMDISK: match.ARCHIVE} and
                    version == record['qemu'], 'Machine, kernel or firmware change')
            (work/'intids').mkdir()
            watch.plugin(work/'intids', header, source=ids.PLUGIN)
            files = {k: hashes[k] for k in media.NAMES}
            images = ids.directories(work, files, sectors)
            short, short_files, offset = shortened(images[16], payload, files, sectors)
            sectors['metadata'].add(512)
            for key, trim in NAMES:
                n, position = map(int, key.split('-'))
                if n != count:
                    continue
                disk, expected = (short, short_files) if trim else (images[position], files)
                order.install(work, disk, expected)
                case, io = replay(work, program, sectors, key, record['cases'][key], control,
                                  len(payload)-int(trim), expected[RAMDISK])
                if stats is None:
                    stats = io
                order.check_media(stats, io)
                cases[key + ('-short' if trim else '')] = case
    return dict(scope='Native TCG with the same AUDIT v2 FD. No phone, peripheral DMA or new RAM.',
                reference=match.REFERENCE.name, qemu=version, sha256=hashes, guest_resets=2*len(cases),
                directory_size_offset=offset, media={k: stats[k] for k in ('volume', 'MSDC', 'RAILS')},
                padded_minus_short=pair(cases['512-16-short'], cases['512-16']), cases=cases)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for param in ('standard', 'expanded', 'fd', 'root', 'header'):
        parser.add_argument(param, type=Path)
    args = parser.parse_args()
    print(json.dumps(run(args.standard.resolve(), args.expanded.resolve(), args.fd.resolve(),
                         args.root.resolve(), args.header.resolve()), indent=2))
