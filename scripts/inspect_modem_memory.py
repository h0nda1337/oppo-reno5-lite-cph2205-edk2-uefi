#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare the two historical mode-0 CCCI traces with recovery. No phone access."""
import argparse
import json
from pathlib import Path
import re
import struct

import inspect_lk_memory as lk
import inspect_ram_budget as b
import inspect_sspm_service as svc
import linux_map_types as types


# AP physical addresses, end exclusive. The last return lies outside MD1.
MD1 = (0xac000000, 0xbb800000)
RETURNED = [(0xb2e80000, 0xb9800000), (0xae020000, 0xaf000000),
            (0xaf430000, 0xaf800000), (0xb2d10000, 0xb2e00000), (0xbb800000, 0xbc000000)]
SMEM = [(0x8e000000, 0x8e900000), (0x8c000000, 0x8db00000)]
CCB = (0x8c500000, 0x8db00000)
TAGS = (0xbff60000, 0xbff70000)
TAG_BYTES, TAG_COUNT = 0xb38, 22
CACHE = [(22, 0, 0x400000), (24, 0x400000, 0x60000), (26, 0x460000, 0xa0000),
         (1, 0x500000, 0x1600000), (28, 0x1b00000, 0)]
UTIL = '[ccci0/util]'
DRIVER = '[ccci1/md]'
FREE = 'Freeing modem memory: '
CONFIG = {'MTK_CCCI_DEVICES': 'y', 'MTK_MD1_SUPPORT': '12', 'MTK_MD3_SUPPORT': '0',
          'MTK_ECCCI_DRIVER': 'y', 'MTK_AMMS': 'y'}
WORK = re.compile(r'(\([0-7]\)\[\d+:kworker/[0-7]:\d+\])(.*)')
MAP = re.compile(r'ioremap_wc: \(([0-9a-f]+) ([0-9a-f]{16}) ([0-9]+)\)')
FOOTPRINT = re.compile(r'lk info\.lk_info_|md_num:|md1 lk_load_img_err|md1 MemStart:|retrieve number|'
                       r'curr tags:retrieve|AP view\(|Freeing modem memory:|free_reserved_memory result|'
                       r'no image enabled|unmap && free reserved tag|ccci_util get ccb:|csmem_region\[|'
                       r'AP  <--> MD1 SMEM|ccci_util_fo_init|free_in_kernel|smem cachable offset')


def width(span):
    return span[1] - span[0]


def only(lines, text):
    indexes = [i for i, line in enumerate(lines) if text in line]
    if len(indexes) != 1:
        raise ValueError('Missing or duplicate event')
    return indexes[0]


def timestamp(line):
    match = svc.TIME.fullmatch(line)
    if not match:
        raise ValueError('Missing timestamp')
    return int(match[1]) * 1000000 + int(match[2]), match[3]


def header(rows, normal):
    base, length, count = (TAGS[0], TAG_BYTES, TAG_COUNT) if normal else (0, 0, 0)
    if (rows[0] != 'ccci_util_fo_init 0.' or rows[2] != 'FO:opt_md1_support -> 00000001' or
            rows[3:6] != [f'lk info.lk_info_base_addr: 0x{base:X}',
                          f'lk info.lk_info_size:      0x{length:x}',
                          f'lk info.lk_info_tag_num:   0x{count:x}']):
        raise ValueError('Unexpected CCCI header')


def matches_mapping(row, region):
    """Transient kernel virtual addresses are used only to compare two rows."""
    m = MAP.fullmatch(row)
    if not m or int(m[1], 16) != region[0] or int(m[3]) != width(region) or not int(m[2], 16):
        raise ValueError('Unexpected mapping extent')
    return m[2]


def returns(rows):
    if rows[14:19] != [
            'md_num:1', 'md1 lk_load_img_err_no: 0',
            f'md1 MemStart: 0x{MD1[0]:016x}, MemSize:0x{width(MD1):08X}',
            '------curr tags:retrieve_num----------', f'retrieve number is {len(RETURNED)}.']:
        raise ValueError('Missing enabled MD1 or retrieval count')
    # The weak implementation can also return 0. Require the independent
    # page-count message from the kernel for each successful operation.
    for i, (a, z) in enumerate(RETURNED):
        first = 19 + i * 5
        if rows[first:first + 5] != [
                f'------curr tags:retrieve{i}----------',
                f'AP view(0x{a:x} ~ 0x{z:x}), MD view(0x{a-MD1[0]:x} ~ 0x{z-MD1[0]:x})',
                '------curr tags:free_in_kernel----------',
                f'{FREE}{(z-a)//1024}K from phys {a:x}', 'free_reserved_memory result=0']:
            raise ValueError('Modem return inconsistent with AP/MD views')


def shared(rows):
    if rows[48] != f'ccci_util get ccb: data:{CCB[0]:x} data_size:{width(CCB)}':
        raise ValueError('Cacheable CCB extent changed')
    a, z = SMEM[0]
    if rows[65:69] != ['smem cachable offset 0xC000000',
                       f'AP  <--> MD1 SMEM(0x{z-a:08x}):{a:016x}~{z-1:016x}',
                       f'MD1 <--> MD3 SMEM(0x00000000):{a:016x}~{a-1:016x}',
                       f'AP  <--> MD3 SMEM(0x00000000):{a:016x}~{a-1:016x}']:
        raise ValueError('Unexpected MD1/MD3 sharing')
    for index, (ident, address, size) in enumerate(CACHE):
        if rows[75 + index] != f'csmem_region[{index}][{ident}]: data_offset:{address:x} data_size:{size}':
            raise ValueError('Modem cache table mismatch')
    if rows[80:82] != ['md3: both lk and kernel dis', 'using v3.']:
        raise ValueError('Inconsistent modem count')


def check_driver(lines, mode_index):
    events = [only(lines, UTIL + f'ioremap_wc: ({span[0]:x} ') for span in SMEM]
    events += [only(lines, DRIVER + k) for k in ('ccb totoal :', 'smem info:')]
    last, owner = timestamp(lines[mode_index])[0], None
    messages = []
    for i in events:
        tick, task = timestamp(lines[i])
        match = WORK.fullmatch(task)
        if (i <= mode_index or tick <= last or not match or
                (owner is not None and match[1] != owner)):
            raise ValueError('Ambiguous shared memory events')
        messages.append(match[2])
        last, owner, mode_index = tick, match[1], i
    parts = []
    for msg, span, md in zip(messages[:2], SMEM, (0x40000000, 0x4c000000), strict=True):
        pointer = matches_mapping(msg.removeprefix(UTIL), span)
        parts.append(f'({span[0]:x} {md:x} {pointer} {width(span)})')
    if messages[2:] != [DRIVER + f'ccb totoal :offset = 0x{CCB[0]-SMEM[1][0]:x}, size = 0x{width(CCB):x}',
                        DRIVER + 'smem info: ' + ' '.join(parts)]:
        raise ValueError('Shared memory mismatch at driver setup')
    return last


def android(lines):
    svc.service(lines, 0)
    start, mode = only(lines, UTIL + 'ccci_util_fo_init'), only(lines, svc.MODE)
    end = start + 85
    if (end > mode or any(FOOTPRINT.search(line) for i, line in enumerate(lines) if not start <= i < end)):
        raise ValueError('Mixed or incomplete modem boot')
    rows, times, cores = [], [], set()
    for i, line in enumerate(lines[start:end]):
        tick, task = timestamp(line)
        m = svc.TASK.fullmatch(task)
        if not m or (times and tick <= times[-1]):
            raise ValueError('Bad order or kernel context')
        msg = m[2]
        if 22 <= i <= 42 and (i - 22) % 5 == 0:
            if not msg.startswith(FREE):
                raise ValueError('Missing independent release message')
        elif not msg.startswith(UTIL):
            raise ValueError('Discontinuous CCCI trace')
        else:
            msg = msg[len(UTIL):]
        rows.append(msg)
        times.append(tick)
        cores.add(m[1])
    if (len(cores) != 1 or times[-1] >= timestamp(lines[mode])[0] or
            [i for i, row in enumerate(rows) if FOOTPRINT.search(row)] !=
            [0, 3, 4, 5, *range(14, 44), 48, 65, 66, *range(75, 80)]):
        raise ValueError('Unexpected or repeated modem event')
    header(rows, True)
    matches_mapping(rows[6], TAGS)
    returns(rows)
    shared(rows)
    worker_end = check_driver(lines, mode)
    return times[0], worker_end


def empty_recovery(lines):
    svc.service(lines, 2)
    indexes = [i for i, line in enumerate(lines) if UTIL in line]
    if (len(indexes) != 11 or indexes != list(range(indexes[0], indexes[0] + 11)) or
            any((FOOTPRINT.search(row) and i not in indexes) or DRIVER + 'smem info:' in row
                for i, row in enumerate(lines))):
        raise ValueError('Missing or conflicting recovery evidence')
    rows = []
    for i in indexes:
        task = svc.TASK.fullmatch(lines[i])
        if not task or not task[2].startswith(UTIL):
            raise ValueError('Unexpected recovery CCCI task')
        rows.append(task[2][len(UTIL):])
    header(rows, False)
    if rows[6:] != ['no image enabled', 'using v3.', 'ccci attr cnt 11',
                    'ioremap_wc: (0 0000000000000000 0)', 'md sib mem info: (0x0 0x0           (null) 0)']:
        raise ValueError('Inconsistent recovery modem state')


def reconcile():
    """Project the historical intervals on SLOT and the withheld low ranges."""
    prefixes = [(p + 0x10000, p + 0x600000) for p in range(0xa0000000, 0xbe000000, 0x1000000)]
    guards = [(a - 0x10000, a) for a, _ in prefixes]
    groups = dict(slot_tails=b.TAILS, slot_other=lk.subtract(types.SLOT, b.TAILS),
                  radio_prefixes=prefixes, radio_guards=guards, low_band=[(0x80000000, 0xa0000000)])
    destinations = lk.disjoint([s for ranges in groups.values() for s in ranges])
    cache = [(SMEM[1][0] + off, SMEM[1][0] + off + size) for _, off, size in CACHE if size]
    if (lk.merge_ranges(lk.disjoint(cache)) != [SMEM[1]] or cache[-1] != CCB or
            CACHE[-1][1:] != (width(SMEM[1]), 0) or not 0 < TAG_BYTES <= width(TAGS) or
            b.KIB(prefixes) != 182400 or b.KIB(guards) != 1920):
        raise ValueError('Inconsistent CCCI or projection geometry')
    released = lk.disjoint(RETURNED)
    inside = lk.intersect(released, [MD1])
    outside = lk.subtract(released, [MD1])
    if (outside != [RETURNED[-1]] or outside[0][0] != MD1[1] or
            outside[0][1] - MD1[0] != 256 * b.MIB):
        raise ValueError('Unexpected release beyond declared MD1')
    groups_in = dict(md1_returned=inside, md1_without_logged_return=lk.subtract([MD1], released),
                     adjacent_returned=outside, shared=SMEM, tag_mapping=[TAGS])
    occupied = lk.disjoint([s for ranges in groups_in.values() for s in ranges])
    if (any(a >= z or (a | z) % 4096 for a, z in occupied) or lk.subtract(occupied, destinations) or
            lk.intersect(types.FIXED, occupied) or lk.intersect([b.rank.HIGH], occupied)):
        raise ValueError('Unclassified historical range')
    overlays = {}
    for name, src in groups_in.items():
        parts = {dest: b.KIB(lk.intersect(src, spans)) for dest, spans in groups.items()}
        if sum(parts.values()) != b.KIB(src):
            raise ValueError('Projection did not conserve memory')
        overlays[name] = dict(total=b.KIB(src), **parts)
    if sum(overlays[key]['total'] for key in ('md1_returned', 'md1_without_logged_return')) != b.KIB([MD1]):
        raise ValueError('MD1 accounting error')
    return dict(declared_md1_kib=b.KIB([MD1]), return_sizes_kib=[b.KIB([s]) for s in RETURNED],
                all_returns_kib=b.KIB(released), in_md1_kib=b.KIB(inside), outside_md1_kib=b.KIB(outside),
                shared_kib=[b.KIB([s]) for s in SMEM], cached_partitions_kib=[s // 1024 for _, _, s in CACHE],
                ccb_within_cached_kib=b.KIB([CCB]), tag_bytes=TAG_BYTES, tag_count=TAG_COUNT,
                tag_mapping_kib=b.KIB([TAGS]), projection_kib=overlays,
                slot_kib_under_md1_or_tag_before_returns=b.KIB(lk.intersect([MD1, TAGS], types.SLOT)),
                slot_kib_under_md1_without_logged_return=overlays['md1_without_logged_return']['slot_tails'] +
                overlays['md1_without_logged_return']['slot_other'])


def audit(backups, capture, compact, recovery_log, android_logs):
    # Reuse the prior checks for LK mode, complete handoff, FDT and distinct Android starts.
    svc.audit(backups, capture, compact, recovery_log, android_logs)
    _, kernel = b.rank.factory_inputs(*[(backups / name).read_bytes()
                                        for name in ('recovery.bin', 'boot.bin', 'lk.bin', 'lk2.bin')])
    svc.layout.check_config(kernel, CONFIG)
    markers = (b'AP view(0x', b'free_reserved_memory result=', FREE.encode(), b'lk info.lk_info_base_addr:',
               b'csmem_region[', b'no image enabled', b'ccci_util get ccb:', b'smem cachable offset')
    if any(kernel.count(m) != 1 for m in markers):
        raise ValueError('Unexpected modem kernel markers')
    raw = b.rank.verified_inputs(capture)['runtime.dtb']
    types.check_layout(raw)
    lk.check_recovery_tags(lk.parse_fdt(raw))
    lk.check_recovery_tags(svc.dsp.parse_recovery_fdt((compact / 'runtime.dtb').read_bytes()))
    blocks = [block for block in svc.dsp.sequences(recovery_log.read_text(encoding='utf-8-sig'))
              if any(svc.SELECT.search(row) for row in block)]
    if len(blocks) != 1:
        raise ValueError('Mixed recovery segments')
    empty_recovery(blocks[0])
    samples = [android(p.read_bytes().decode('ascii', 'replace').splitlines()) for p in android_logs]
    if len(samples) != 2 or samples[0][0] == samples[1][0] or samples[0][1] == samples[1][1]:
        raise ValueError('Need two distinct modem sequences')
    return dict(scope='Two historical failed Android starts, one recovery log and two recovery FDTs. '
                      'A projection across boots, not live modem ownership or proof of DMA isolation.',
                kernel_config=CONFIG, checked_kernel_markers=len(markers),
                recovery=dict(mode=2, empty_headers=2, lk_skipped_modem=True, no_image_enabled=True),
                android=dict(mode=0, matching_sequences=len(samples), release_pairs_per_start=len(RETURNED),
                             driver_shared_check=True, **reconcile()),
                added_kib=0)


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    for key in ('backups', 'capture', 'compact', 'recovery_log'):
        cli.add_argument(key, type=Path)
    cli.add_argument('android_logs', nargs=2, type=Path)
    try:
        print(json.dumps(audit(**vars(cli.parse_args())), indent=2))
    except (OSError, KeyError, IndexError, ValueError, struct.error):
        cli.exit(1, 'Incomplete or inconsistent historical modem evidence\n')
