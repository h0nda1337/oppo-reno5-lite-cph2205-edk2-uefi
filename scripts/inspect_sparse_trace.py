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


def phone_report(raw, iomem, trace, meminfo):
    """Additional same-boot checks for the minimal CPH2205 recovery readout."""
    report = inspect(trace, iomem)
    nodes = lk.parse_fdt(raw)
    lk.check_recovery_tags(nodes)
    args = nodes['/chosen']['bootargs'].rstrip(b'\0').split()
    for name, value in ((b'memblock', b'debug'), (b'log_buf_len', b'4M')):
        if [s for s in args if s.split(b'=')[0] == name] != [name+b'='+value]:
            raise ValueError('Trace arguments missing or ambiguous')
    data = records(trace)
    messages = '\n'.join(data.values())
    stock = lk.inspect(raw, iomem, messages, analyze_dynamic=True, replay=True)
    ssmr = stock['historical_ssmr']
    sequences = [seq for seq, msg in data.items() if msg.startswith('memory-ssmr: resource base=')]
    if (stock['linux_replay']['matching_layouts'] != 1 or not ssmr['stock_consumer_attachment_observed'] or
            len(sequences) != 1 or data.get(sequences[0] + 1) !=
            'trusted_mem ssmr: assigned reserved memory node ' + lk.CMA_NAME or
            report['sparse']['base'] != '0x1a0000000' or
            any(ssmr[k] != report['cma'][k] for k in ('base', 'end_exclusive'))):
        raise ValueError('Capture does not match the CPH2205 reservation profile')
    report.update(mem_totals(meminfo))
    report['ssmr_attachment_seq'] = sequences[0] + 1
    replay = stock['linux_replay']
    connectivity.validate_links(nodes)
    dsp.check_fdt(nodes)
    dsp.check_replay(replay)
    report['matching_layouts'] = replay['matching_layouts']
    # Report actual memblock operations separately from the reconstructed
    # placements. A missing driver message never proves device inactivity.
    spans = operations(data)
    report['placement_observations'] = {}
    for item in replay['placements']:
        pair = tuple(int(item[k], 16) for k in ('base', 'end_exclusive'))
        report['placement_observations'][item['request']] = [
            dict(operation=op, sequence=seq) for seq, (op, span, _) in spans.items() if span == pair]
    if '[SCP] scp_reserve_memory_ioremap is called,' in messages:
        report['scp_mapping'] = lk.corroborate_scp(messages.encode('ascii'), replay)
    report['scope'] = 'Linux recovery allocation only; no permission to use these pages'
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path, help='Private recovery capture directory')
    directory = parser.parse_args().capture
    print(json.dumps(phone_report((directory / 'runtime.dtb').read_bytes(),
                                  (directory / 'iomem.txt').read_text(),
                                  (directory / 'ram-trace.txt').read_text(encoding='ascii'),
                                  (directory / 'meminfo.txt').read_text(encoding='ascii')), indent=2))
