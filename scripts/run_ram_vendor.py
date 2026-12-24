#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Observe Linux reading FirmwareVendor on pinned virtual AUDIT builds only."""
import argparse
import json
from pathlib import Path
import re
import tempfile

import ram_virt_checks as maps
from ram_virt_checks import require, same
from ram_watch_checks import FIRST, TOTAL, PAGE, FRAME, FRAMEBUFFER, DISK, FDT, LOGS, RAMDISK
import inspect_lk_memory as lk
import inspect_ram_budget as b
import run_ram_virt as v
import run_ram_watch as watch

SOURCE = Path(__file__).resolve().parent / 'qemu-hardware/ram-linux-watch.c'
PRIOR = v.ROOT / 'evidence/linux-ram-audit-2026-12-24.json'
VENDOR = 'CPH2205 EDK2 Project'
WINDOW_BYTES = 200
PINS = ('slot', 'rank', 'gap', 'edge_low', 'edge_high')


def partition(lines):
    """Reconstruct each direction without double counting a page."""
    require(3 <= len(lines) <= 65536 and lines[-1] == 'end', 'Missing or excessive post-boot coverage')
    reads, writes, cursor = [], [], 0
    for row in lines[1:-1]:
        require(re.fullmatch(r'[0-9a-f]{1,6} [0-9a-f]{1,6} [0-3]', row), 'Malformed coverage')
        start, end, flag = (int(word, 16) for word in row.split())
        require(cursor == start < end <= TOTAL, 'Bad DRAM partition')
        for mask, dest in ((1, reads), (2, writes)):
            if mask & flag:
                dest.append((FIRST + start * PAGE, FIRST + end * PAGE))
        cursor = end
    require(cursor == TOTAL, 'Truncated DRAM partition')
    return lk.merge_ranges(reads), lk.merge_ranges(writes)


def verify_vendor(header, prior, stages, reads):
    fields = re.fullmatch(r'post 5 0 ([01]) ([1-9][0-9]?) ([0-9a-f]{1,16})', header)
    require(fields, 'Missing five markers or invalid Linux data callback')
    nulls, units, address = int(fields[1]), int(fields[2]), int(fields[3], 16)
    if prior:
        require((nulls, units, address) == (1, 1, 0), 'Legacy control did not reproduce the null read')
    else:
        require(not nulls and units == len(VENDOR) + 1 and address and not address % 2,
                'Invalid vendor pointer or UTF-16 lengths')
        for index in range(1, 6):
            runtime = maps.select(stages[index], 'E', ids=[6], mask=1 << 63)
            require(any(lo <= address and address + WINDOW_BYTES <= hi for lo, hi in runtime),
                    'Vendor window not contained in runtime data')
        require(not lk.subtract([(address, address + 2 * units)], reads), 'Unobserved vendor string')
    return dict(address=hex(address), observed_halfwords=units, data_events_at_pa_zero=nulls,
                expected_name=None if prior else VENDOR, verified_runtime_window_bytes=0 if prior else WINDOW_BYTES)


def verify(lines, stages, prior=False):
    reads, writes = partition(lines)
    shape = maps.Geometry('slot')
    require(not lk.subtract(reads, shape.system) and not lk.subtract(writes, shape.system + [FRAME]),
            'Data outside expected memory')
    require(not lk.intersect(reads + writes, LOGS + [RAMDISK, FDT]), 'Access to logs or LK handoff')
    frame = same(lk.intersect(writes, FRAMEBUFFER), [FRAME], 'virtual display')
    media = b.KIB(lk.intersect(reads, [DISK]))
    require(media and not lk.intersect(writes, [DISK]), 'Missing or modified virtual medium')

    def distribution(spans):
        result = {name: b.KIB(lk.intersect(spans, [pin])) for name, pin in zip(PINS, shape.pins, strict=True)}
        require(result['gap'] and result['edge_high'], 'Missing high RAM activity')
        return dict(all_dram=b.KIB(spans), released_intervals=result, tail=b.KIB(lk.intersect(spans, b.TAILS)))

    return dict(vendor=verify_vendor(lines[0], prior, stages, reads),
                read_pages_kib=distribution(reads), written_pages_kib=distribution(writes),
                virtual_fat_read_pages_kib=media, visible_framebuffer_written_kib=frame)


def run(work, media, header, prior):
    ref, version, args, original, hashes = watch.setup(work, media, header, source=SOURCE)
    controls = []
    for name in (('prior', 'vendor') if prior else ('vendor',)):
        legacy = name == 'prior'
        expected = json.loads(PRIOR.read_text()) if legacy else ref
        raw = (prior if legacy else v.OUT / 'audit-qemu-only.fd').read_bytes()
        v.check_virtual_entry(raw)
        inputs = dict(hashes, qemu_only_fd=v.digest(raw))
        require(inputs == expected['sha256'], 'Unexpected firmware or mismatched media')
        (work / 'virtual.fd').write_bytes(raw)
        lines, screen, uart = watch.observe(work, args, original, 0, True, post=name)
        linux, trace = watch.audit.cross_check(screen, uart)
        require(screen == expected['screen'] and linux == expected['linux'] and trace == expected['trace'],
                'Changed accounting in virtual Linux')
        _, stages = maps.decode(uart)
        controls.append(dict(profile=name, inputs=inputs, memtotal_kib=linux['memtotal_kib'],
                             **verify(lines, stages, prior=legacy)))
    require(len({case['memtotal_kib'] for case in controls}) == 1, 'Vendor fix changed MemTotal')
    return dict(scope='QEMU only. CPU data callbacks from END of EFI snapshot 5 to guest reset.',
                limits='Page footprints vary. Excludes instruction fetch, implicit walks, unreported helpers, '
                       'DMA and physical devices.',
                qemu=version, plugin_header_sha256=watch.HEADER, observer_source_sha256=v.digest(SOURCE.read_bytes()),
                boots=controls)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    parser.add_argument('header', type=Path)
    parser.add_argument('--prior', type=Path, help='Optional original QEMU-only AUDIT v1 control')
    args = parser.parse_args()
    require(v.ROOT in v.OUT.resolve().parents, 'Virtual build outside project')
    with tempfile.TemporaryDirectory(dir=v.OUT) as tmp:
        print(json.dumps(run(Path(tmp), args.media, args.header, args.prior), indent=2))


if __name__ == '__main__':
    main()
