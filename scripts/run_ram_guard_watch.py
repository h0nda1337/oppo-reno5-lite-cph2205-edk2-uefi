#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Observe CPU load/store callbacks over the split SLOT replay. QEMU TCG only."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from build_ram_virt import replace
from inspect_coloros_zones import EVIDENCE, load
import ram_watch_checks as checks
from ram_virt_checks import require
from ram_virt_guards import Guard
import run_ram_low_guards as lab
import run_ram_pages as observer
import run_ram_virt as virt
import run_ram_watch as watch

RECORD = EVIDENCE / 'ram-guard-watch-2026-12-26.json'


def plugin(work, header, *, limit=False):
    """Keep the archived AUDIT observer intact. Specialize its private copy for this larger sweep."""
    files = {}
    for name in ('ram-watch.c', 'ram-pattern-capture.h', 'ram-guard-post.h'):
        dst = work / name
        shutil.copyfile(watch.SOURCE.with_name(name), dst)
        files[name] = virt.digest(dst.read_bytes())
    source = work / 'ram-watch.c'
    kib = 1027744 if limit else 915148
    replace(work / 'ram-pattern-capture.h', '730900u * 1024u', f'{kib}u * 1024u')
    if limit:
        replace(work / 'ram-guard-post.h', 'GAP0 UINT64_C(0x60b00000)', 'GAP0 UINT64_C(0x58b00000)')
        replace(work / 'ram-guard-post.h', '#define N_GAPS 18', '#define N_GAPS 29')
    replace(source, 'fixture=audit', 'fixture=guard')
    replace(source, '#include "ram-pattern-capture.h"',
            '#include "ram-pattern-capture.h"\n#include "ram-guard-post.h"')
    replace(source, 'if (done) return;\n    if (cpu) other++;',
            'if (done) { late_access(cpu, info, va); return; }\n    if (cpu) other++;')
    replace(source, '    if (done) return;\n', '')
    replace(source, 'atexit_cb(id, write_patterns,', 'atexit_cb(id, finish_guard,')
    watch.plugin(work, header, source)
    return files


def observe(guest, local):
    return virt.wait_payload(guest, local, observer.ADDRESS, observer.SIZE, observer.decode_frame,
                             timeout=480, observe_map=lab.read_capacity)


def observations(work):
    early = checks.check((work / 'watch.tsv').read_text().splitlines(), True, guarded=True)
    late = (work / 'guard.tsv').read_text().splitlines()
    return dict(sweep=early, **check_gaps(late))


def check_gaps(lines, *, limit=False):
    count = 29 if limit else 18
    require(len(lines) == 2 and lines[0] == f'before {count} {2 * count}', 'Missing holes or neighbor counts')
    require(re.fullmatch(r'after [1-9][0-9]{0,11} [1-9][0-9]{0,11} 65535 0 0', lines[1]),
            'Late coverage, report marker or access to a missing page')
    return dict(untouched_pages=count, adjacent_pages=2 * count, final_marker_bytes=16,
                late_reads_observed=True, late_writes_observed=True,
                late_hole_reads=0, late_hole_writes=0)


def verify(result, record):
    sweep = result['sweep']
    require(result['inputs'] == record['inputs']['all'] and result['plugin_header'] == watch.HEADER and
            result['same_counts_as_uninstrumented'] is True and result['guest_reset'] is True and
            result['linux_memtotal_kib'] == record['split']['memtotal_kib'], 'Different guest or inputs')
    for name in ('ram-watch.c', 'ram-pattern-capture.h', 'ram-guard-post.h'):
        require(result['sources'][name] == virt.digest(watch.SOURCE.with_name(name).read_bytes()),
                'Unexpected observer source')
    require(sweep['total_pages'] == 1572864 and sweep['sweep_pages'] * 4 == sweep['pins_kib']
            == record['split']['verified_kib'] and sweep['tails_kib'] == 0 and
            sweep['final_pin_words'] == sweep['paired_words'] == sweep['sweep_pages'] * 512 and
            sweep['absent_kib'] == 1848032 and sweep['display_writes_kib'] == 10200 and
            0 < sweep['disk_reads_kib'] <= 65536 and
            all(sweep[k] == 0 for k in ('disk_writes_kib', 'absent_accesses', 'log_accesses', 'ramdisk_accesses')),
            'Bad sweep totals')
    require(result['untouched_pages'] == record['split']['excluded_pages'] == 18 and
            result['adjacent_pages'] == 36 and result['final_marker_bytes'] == 16 and
            result['late_reads_observed'] is True and result['late_writes_observed'] is True and
            result['late_hole_reads'] == result['late_hole_writes'] == 0, 'Bad hole coverage')


def run(work, kernel, header, comparison=lab.RECORD):
    version = subprocess.check_output([virt.QEMU, '--version'], text=True).splitlines()[0]
    require(version.startswith('QEMU emulator version 10.0.13 '), 'Expected QEMU 10.0.13')
    sources = plugin(work, header)
    payload = observer.build_archive(work)[1]
    expected = observer.stage_media(work, kernel, 'slot', payload)
    (data, capacity), uart, hashes = virt.boot_guest(work, 'slot', expected, observe,
                                                   low_windows=Guard.ALL, guard_watch=work)
    split, _ = lab.analyze(data, uart, len(payload), Guard.ALL, capacity)
    lab.check_boot(split, True)
    record = load(comparison)
    lab.verify(record, published=comparison == lab.RECORD)
    require(split == record['split'] and hashes == record['inputs']['all'], 'Different replay')
    result = observations(work)
    output = dict(scope='Guarded QEMU virt SLOT. TCG CPU data callbacks only. No DMA or phone evidence.',
                  qemu=version, sources=sources, inputs=hashes, plugin_header=watch.HEADER,
                  same_counts_as_uninstrumented=True, guest_reset=True,
                  linux_memtotal_kib=split['memtotal_kib'], **result)
    verify(output, record)
    return output


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path, nargs='?')
    parser.add_argument('header', type=Path, nargs='?', help='QEMU 10.0.13 include/qemu/qemu-plugin.h')
    parser.add_argument('--comparison', type=Path, help='Uninstrumented report for the same local builds')
    parser.add_argument('--verify', action='store_true', help='Check the published counters offline')
    args = parser.parse_args()
    if args.verify:
        if args.kernel or args.header or args.comparison:
            parser.error('Supply only --verify for the offline check')
        record = load(lab.RECORD)
        lab.verify(record)
        result = load(RECORD)
        verify(result, record)
        print(json.dumps(result['sweep'], indent=2))
    else:
        if not (args.kernel and args.header):
            parser.error('Supply a kernel and a plugin header')
        require(virt.ROOT in virt.OUT.resolve().parents, 'Outside project build tree')
        with tempfile.TemporaryDirectory(dir=virt.OUT, prefix='guard-watch-') as tmp:
            print(json.dumps(run(Path(tmp), args.kernel, args.header, args.comparison or lab.RECORD), indent=2))
