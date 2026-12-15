#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Correlate adjacent Linux 4.19 sparse allocation records with a single boot's resource tree."""
import argparse
import json
from pathlib import Path
import re

import inspect_connectivity_memory as connectivity
import inspect_dsp_memory as dsp
import inspect_lk_memory as lk

MIB = 1 << 20
RAW = 'memblock_virt_alloc_try_nid_raw: '
NUMBER = r'0x[0-9a-fA-F]{1,16}'
REQUEST = re.compile(RAW + rf'(\d+) bytes align=({NUMBER}) nid=0 from={NUMBER} max_addr={NUMBER} '
                     r'(?:sparse_init(?:_nid)?|sparse_buffer_init)(?:\.\w+)*')
SPAN = re.compile(rf'memblock_(add|reserve|free|free_early|free_late|remove|mark_nomap): '
                  rf'\[({NUMBER})-({NUMBER})\] (\S+)')
POOL = re.compile(rf'Reserved memory: created CMA memory pool at ({NUMBER}), size 400 MiB')
BOOT = re.compile(r'Memory: (\d+)K/(\d+)K available \(\d+K kernel code, \d+K rwdata, '
                  r'\d+K rodata, (\d+)K init, \d+K bss, (\d+)K reserved, (\d+)K cma-reserved\)')
HASH = re.compile(rf'memblock_virt_alloc_try_nid_nopanic: 4194304 bytes align={NUMBER} '
                  rf'nid=-1 from={NUMBER} max_addr={NUMBER} alloc_large_system_hash(?:\.\w+)*')
DRAM = (0x40000000, 0x1c0000000)
HIGH = (1 << 32, DRAM[1] - 4096)
FIXED = 'early_init_dt_reserve_memory_arch'
DYNAMIC = 'early_init_dt_alloc_reserved_memory_arch'


def records(trace):
    """Accept the complete frame only. The collector verifies unfiltered sequence continuity."""
    lines = trace.splitlines()
    if (len(trace) > 1 << 20 or len(lines) < 3 or lines[0] != 'RAMTRACE 1' or
            not trace.endswith('\n') or any(not (32 <= ord(c) <= 126 or c == '\n') for c in trace)):
        raise ValueError('Missing or excessive RAM trace')
    footer = re.fullmatch(r'END 0 (\d{1,6}) (\d{1,6})', lines[-1])
    if not footer or int(footer[2]) != len(lines) - 2 or int(footer[1]) >= 131072:
        raise ValueError('Lost early messages or incomplete RAM trace')
    result = {}
    previous = -1
    for line in lines[1:-1]:
        row = re.fullmatch(r'(\d{1,6}) ([\x20-\x7e]{1,512})', line)
        if not row or not previous < int(row[1]) <= int(footer[1]):
            raise ValueError('Invalid trace record or sequence number')
        previous = int(row[1])
        result[previous] = row[2]
    return result


def operations(data):
    intervals = {}
    for seq, msg in data.items():
        if msg.startswith(('memblock_add:', 'memblock_reserve:', 'memblock_free', 'memblock_remove:',
                           'memblock_mark_nomap:')):
            span = SPAN.fullmatch(msg)
            if not span:
                raise ValueError('Unrecognized memory operation')
            start, end = int(span[2], 16), int(span[3], 16) + 1
            # Some 4.19 percpu users free an empty tail.
            if start == end and span[1] == 'free':
                continue
            # arm64_memblock_init removes everything above the address
            # limits with a length of U64_MAX. The logged last byte wraps
            # before memblock caps the length. Only accept high cutoffs.
            if (span[1] == 'remove' and span[4] == 'arm64_memblock_init' and
                    start >= 0x1c0000000 and end == start - 1):
                end = 1 << 64
            intervals[seq] = (span[1], lk.interval(start, end - start), span[4])
        if msg.startswith(('OF: reserved mem: failed to allocate', 'OF: reserved mem: OVERLAP')):
            raise ValueError('Reserved memory error during boot')
    return intervals


def inspect(trace, iomem):
    data = records(trace)
    matches, intervals, pools = [], operations(data), []
    for seq, msg in data.items():
        if msg.startswith(RAW + str(96 * MIB) + ' '):
            request = REQUEST.fullmatch(msg)
            if not request or int(request[2], 16) != 4096:
                raise ValueError('Unexpected sparse allocation caller or alignment')
            matches.append(seq)
        pool = POOL.fullmatch(msg)
        if pool:
            pools.append((seq, lk.interval(int(pool[1], 16), 400 * MIB)))
    if len(matches) != 1 or len(pools) != 1:
        raise ValueError('Need one named 96 MiB request and one 400 MiB CMA pool')
    request_seq, (pool_seq, cma) = matches[0], pools[0]
    reservation = intervals.get(request_seq + 1)
    if (not reservation or reservation[0] != 'reserve' or
            not re.fullmatch(r'memblock_virt_alloc_(?:internal|try_nid_raw)(?:\.\w+)*', reservation[2])):
        raise ValueError('No consecutive memblock reservation for the sparse request')
    block = reservation[1]
    if (block[1] - block[0] != 96 * MIB or block[0] % (2 * MIB) or block[0] < 1 << 32 or
            block[1] != cma[0] or cma[0] % (16 * MIB) or cma[1] > 0x1c0000000 or pool_seq >= request_seq):
        raise ValueError('Changed sparse or CMA geometry')
    cma_claims = [seq for seq, (op, span, _) in intervals.items()
                  if op == 'reserve' and span == cma and seq < pool_seq]
    if len(cma_claims) != 1:
        raise ValueError('Missing or ambiguous CMA reservation')
    envelope = (block[0], cma[1])
    for seq, (_, span, _) in intervals.items():
        if seq not in (request_seq + 1, cma_claims[0]) and lk.intersect([span], [envelope]):
            raise ValueError('Conflicting operation in the measured interval')
    entries = list(lk.iomem_entries(iomem))
    parents = lk.disjoint([span for nested, kind, span in entries if not nested and kind == 'System RAM'])
    children = [(nested, kind, span) for nested, kind, span in entries
                if (nested or kind != 'System RAM') and lk.intersect([span], [envelope])]
    # The resource tree may merge a further allocation into the same child.
    # Attribute only the two exact traced intervals.
    if (len(children) != 1 or children[0][:2] != (True, 'reserved') or
            lk.subtract([envelope], [children[0][2]]) or
            not any(a <= children[0][2][0] < children[0][2][1] <= b for a, b in parents)):
        raise ValueError('Resource tree disagrees with the two traced allocations')
    return dict(sparse=lk.describe([block])[0], cma=lk.describe([cma])[0],
                sparse_kib=96 * 1024, cma_kib=400 * 1024, admitted_kib=0,
                request_seq=request_seq, reservation_seq=request_seq + 1,
                resource_extra_kib=(children[0][2][1] - children[0][2][0] - 496 * MIB) // 1024)


def mem_totals(meminfo):
    values = {}
    for name in ('MemTotal', 'CmaTotal'):
        fields = [line for line in meminfo.splitlines() if line.startswith(name + ':')]
        match = re.fullmatch(name + r':\s+([0-9]{1,7}) kB', fields[0]) if len(fields) == 1 else None
        if not match:
            raise ValueError('Invalid memory counter ' + name)
        values[name] = int(match[1])
    if not 409600 == values['CmaTotal'] <= values['MemTotal'] < 6 * 1024 * 1024:
        raise ValueError('Unexpected memory or CMA total')
    return values


def match_placements(data, placements):
    """Use half-open ranges and require an exact kernel operation for each request."""
    ops = operations(data)
    result = {}
    expected = {lk.CMA_NAME, lk.SSPM_NAME, dsp.ADSP_REQUEST, dsp.SCP_REQUEST,
                'consys-reserve-memory', 'wifi-reserve-memory'}
    if len(placements) != len(expected) or {row['request'] for row in placements} != expected:
        raise ValueError('Incomplete or ambiguous placement set')
    for row in placements:
        name = row['request']
        pair = tuple(int(row[k], 16) for k in ('base', 'end_exclusive'))
        required = 'reserve' if name == lk.CMA_NAME else 'remove'
        hits = [(seq, op, span, caller) for seq, (op, span, caller) in ops.items()
                if lk.intersect([span], [pair])]
        if len(hits) != 1 or hits[0][1:] != (required, pair, DYNAMIC):
            raise ValueError('Missing, conflicting or unexpected operation for ' + name)
        seq = hits[0][0]
        result[name] = dict(operation=required, sequence=seq, **lk.describe([pair])[0])
    if len({item['sequence'] for item in result.values()}) != len(result):
        raise ValueError('An operation was attributed to multiple requests')
    if {seq for seq, (_, _, who) in ops.items() if who == DYNAMIC} != {
            item['sequence'] for item in result.values()}:
        raise ValueError('Unknown dynamic operation')
    return result


def kib(spans):
    return sum(b - a for a, b in spans) // 1024


def boot_totals(data, entries, initrd, counters):
    """Reconcile the resource tree and the boot log with the later /proc counters."""
    rows = [(seq, BOOT.fullmatch(line)) for seq, line in data.items() if line.startswith('Memory:')]
    if len(rows) != 1 or not rows[0][1]:
        raise ValueError('Need exactly one complete boot accounting line')
    boot_seq, match = rows[0]
    available, present, init, reserved, cma = map(int, match.groups())
    parents = lk.disjoint([span for nested, kind, span in entries if not nested and kind == 'System RAM'])
    ops = operations(data)
    removed = lk.disjoint([span for op, span, who in ops.values() if op == 'remove' and who in (FIXED, DYNAMIC)])
    if (any(a < DRAM[0] or b > DRAM[1] or (a | b) & 4095 for a, b in parents + removed) or
            lk.merge_ranges(lk.subtract([DRAM], removed)) != lk.merge_ranges(parents) or
            kib(parents) != present or available + reserved + cma != present or cma != counters['CmaTotal']):
        raise ValueError('System RAM, DT removals, CMA or boot counters disagree')
    a, b = initrd
    if a % 4096 or b <= a or lk.subtract([initrd], parents):
        raise ValueError('Unexpected initrd interval')
    aligned = (a, (b + 4095) & ~4095)
    init_ops = [(seq, op, span, who) for seq, (op, span, who) in ops.items()
                if lk.intersect([span], [aligned])]
    if ([item[1:] for item in init_ops] != [
            ('remove', aligned, 'arm64_memblock_init'), ('add', aligned, 'arm64_memblock_init'),
            ('reserve', aligned, 'arm64_memblock_init'), ('reserve', initrd, 'arm64_memblock_init'),
            ('free', initrd, 'free_initrd_mem')] or not init_ops[-2][0] < boot_seq < init_ops[-1][0]):
        raise ValueError('Initrd setup or release missing or ambiguous')
    # Only count whole pages. The log describes the init section, not a
    # second measurement of its release. Test the prediction against MemTotal.
    initrd_kib = kib(lk.complete_pages([initrd]))
    predicted = present - reserved + init + initrd_kib
    if not init or not initrd_kib or predicted != counters['MemTotal']:
        raise ValueError('Unexplained difference between boot log and MemTotal')
    return dict(installed_kib=kib([DRAM]), removed_kib=kib(removed), present_kib=present,
                available_at_boot_kib=available, reserved_at_boot_kib=reserved, cma_kib=cma,
                init_section_kib=init, initrd_whole_pages_kib=initrd_kib, boot_seq=boot_seq,
                initrd_free_seq=init_ops[-1][0], predicted_memtotal_kib=predicted,
                residual_kib=counters['MemTotal'] - predicted)


def high_reservations(data, entries):
    """Replay byte allocations before rounding the remaining unions to pages."""
    ops = operations(data)
    active = []
    for op, span, _ in ops.values():
        if not lk.intersect([span], [HIGH]):
            continue
        if lk.subtract([span], [HIGH]):
            raise ValueError('Operation crosses high RAM boundary')
        if op == 'reserve' and not lk.intersect(active, [span]):
            active.append(span)
        elif op == 'free' and not lk.subtract([span], active):
            active = lk.subtract(active, [span])
        else:
            raise ValueError('Unexplained or overlapping high memory operation')
    live = lk.merge_ranges([(a & ~4095, (b + 4095) & ~4095) for a, b in active])
    resources = []
    for nested, kind, span in entries:
        if not lk.intersect([span], [HIGH]) or (not nested and kind == 'System RAM'):
            continue
        if not nested or kind != 'reserved' or lk.subtract([span], [HIGH]):
            raise ValueError('Unknown resource in high RAM')
        resources.append(span)
    if live != lk.merge_ranges(lk.disjoint(resources)):
        raise ValueError('Live reservations disagree with high RAM resources')
    return live


def high_report(data, entries):
    live = high_reservations(data, entries)
    extra = (0x19fc00000, 0x1a0000000)
    ops = operations(data)
    last = (HIGH[1], DRAM[1])
    if [row for row in ops.values() if lk.intersect([row[1]], [last])] != [('remove', last, FIXED)]:
        raise ValueError('Missing or ambiguous fixed exclusion at the end of DRAM')
    requests = [seq for seq, line in data.items() if HASH.fullmatch(line) and
                ops.get(seq + 1) == ('reserve', extra, 'memblock_virt_alloc_internal')]
    if (len(requests) != 1 or len(live) != 2 or live[0] != (extra[0], 0x1bf000000) or
            live[1][1] != HIGH[1] or live[1][0] <= live[0][1]):
        raise ValueError('Unexpected high reservation geometry or missing adjacent hash request')
    return dict(reserved_page_unions=lk.describe(live), reserved_kib=kib(live),
                hash_request_seq=requests[0], adjacent_hash_kib=kib([extra]),
                above_ssmr_reserved_kib=kib(live[1:]), last_fixed_page_kib=4)


def recovery_profile(raw, iomem, trace, meminfo, *, require_placements=False):
    """Validate the observed SSMR consumer without identifying any adjacent pages."""
    nodes = lk.parse_fdt(raw)
    lk.check_recovery_tags(nodes)
    args = nodes['/chosen']['bootargs'].rstrip(b'\0').split()
    for name, value in ((b'memblock', b'debug'), (b'log_buf_len', b'4M')):
        if [s for s in args if s.split(b'=')[0] == name] != [name + b'=' + value]:
            raise ValueError('Trace arguments missing or ambiguous')
    data = records(trace)
    messages = '\n'.join(data.values())
    stock = lk.inspect(raw, iomem, messages, analyze_dynamic=True, replay=True)
    ssmr = stock['historical_ssmr']
    sequences = [seq for seq, msg in data.items() if msg.startswith('memory-ssmr: resource base=')]
    if (stock['installed_bytes'] != 6 << 30 or not stock['sspm_fixed_owner_matches'] or
            stock['linux_replay']['matching_layouts'] != 1 or not ssmr['stock_consumer_attachment_observed'] or
            len(sequences) != 1 or data.get(sequences[0] + 1) !=
            'trusted_mem ssmr: assigned reserved memory node ' + lk.CMA_NAME or
            (ssmr['base'], ssmr['end_exclusive']) != ('0x1a6000000', '0x1bf000000')):
        raise ValueError('Capture does not match the CPH2205 reservation profile')
    report = mem_totals(meminfo)
    report['admitted_kib'] = 0
    report['selected_records'] = len(data)
    report['ssmr'] = {key: ssmr[key] for key in ('base', 'end_exclusive')}
    report['ssmr_attachment_seq'] = sequences[0] + 1
    replay = stock['linux_replay']
    connectivity.validate_links(nodes)
    dsp.check_fdt(nodes)
    dsp.check_replay(replay)
    report['matching_layouts'] = replay['matching_layouts']
    # Report actual memblock operations separately from the reconstructed
    # placements. A missing driver message never proves device inactivity.
    if require_placements:
        report['placement_observations'] = match_placements(data, replay['placements'])
    if '[SCP] scp_reserve_memory_ioremap is called,' in messages:
        report['scp_mapping'] = lk.corroborate_scp(messages.encode('ascii'), replay)
    report['scope'] = 'Recovery profile only; no attribution outside SSMR'
    return report


def phone_report(raw, iomem, trace, meminfo):
    """Require direct evidence for the two adjacent allocations in one boot."""
    allocation = inspect(trace, iomem)
    report = recovery_profile(raw, iomem, trace, meminfo, require_placements=True)
    if allocation['sparse']['base'] != '0x1a0000000' or allocation['cma'] != report['ssmr']:
        raise ValueError('Allocation addresses disagree with the CPH2205 profile')
    if any(p['sequence'] >= allocation['request_seq'] for p in report['placement_observations'].values()):
        raise ValueError('Dynamic request occurred after sparse initialization started')
    nodes = lk.parse_fdt(raw)
    data = records(trace)
    entries = list(lk.iomem_entries(iomem))
    initrd = tuple(int.from_bytes(nodes['/chosen']['linux,initrd-' + key], 'big') for key in ('start', 'end'))
    report['boot'] = boot_totals(data, entries, initrd, report)
    report['high'] = high_report(data, entries)
    report['sparse_caller'] = data[allocation['request_seq']].split()[-1].split('.')[0]
    report['last_record_seq'] = int(trace.splitlines()[-1].split()[2])
    report.update(allocation)
    report['scope'] = 'Linux recovery allocation only. No pages admitted to EDK2.'
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path, help='Private recovery capture directory')
    parser.add_argument('--profile-only', action='store_true', help='Check SSMR only, omit sparse attribution')
    args = parser.parse_args()
    directory = args.capture
    analyze = recovery_profile if args.profile_only else phone_report
    print(json.dumps(analyze((directory / 'runtime.dtb').read_bytes(),
                             (directory / 'iomem.txt').read_text(),
                             (directory / 'ram-trace.txt').read_text(encoding='ascii'),
                             (directory / 'meminfo.txt').read_text(encoding='ascii')), indent=2))
