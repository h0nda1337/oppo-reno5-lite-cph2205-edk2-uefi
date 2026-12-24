# SPDX-License-Identifier: BSD-2-Clause
"""Validate movement, pairwise ownership and process data inside one synthetic QEMU guest."""
from array import array
import re

from inspect_lk_memory import disjoint, intersect, merge_ranges as union, subtract
from inspect_ram_budget import KIB, LOW, MIB
import ram_budget_checks as budget
from ram_budget_shapes import HIGH_POOL, LOW_POOL, scenarios
import ram_load_checks as load
import ram_page_accounting as pages
import ram_pfn_checks as pfn
from ram_virt_checks import require
from test_linux_cma_cycle import BOUND, buffers

CASES = ('whole', 'split', 'reverse', 'abort', 'missing')
PASSES = ((), (0, 1), (2, 3, 4), (5,), (6,), (7,), ())
MARKER = re.compile(r'^(?:BORROW|RETURN|WORDS|SNAP|DONE) .+$', re.M)


def operations():
    seq = []
    for i, rounds in enumerate(PASSES):
        if i in (2, 3, 4, 5):
            seq.append(('BORROW ' if i % 2 == 0 else 'RETURN ') + str(i // 2))
        seq.extend(f'WORDS {n} {load.WORDS}' for n in rounds)
        seq += [f'SNAP {i}', f'DONE {i}']
    return seq


def trace_passes(text):
    require(text.endswith('end\n') and text.count('end\n') == 1, 'Incomplete TCG observation')
    groups = text[:-4].split('pass ')
    require(len(groups) == 9 and groups[0] == 'trace 8 0 0\n', 'Missing TCG pass')
    result = []
    for i, body in enumerate(groups[1:]):
        name, _, rows = body.partition('\n')
        require(name == str(i) and rows and rows.endswith('\n'), 'Invalid TCG pass index')
        result.append(rows[:-1])
    return result


def lifetime(mode, index, incoming, outgoing):
    """Reconcile driver events, independent driver binding and reverse-order devres cleanup."""
    require(mode in CASES and index in (1, 2), 'Unknown cycle')
    missing = mode == 'missing'
    abort = mode == 'abort' and index == 1
    whole = mode == 'whole' or index == 2
    order = [80, 256] if mode == 'reverse' else [256, 80]
    sizes = [] if missing else [400] if whole else [256] if abort else order
    received = buffers(incoming, 'BORROW')
    active = bool(received) and not abort
    require([size for addr, size in received] == [n * MIB for n in sizes] and
            buffers(incoming, 'RETURN') == (received if abort else []) and
            buffers(outgoing, 'RETURN') == (received[::-1] if active else []),
            'Mismatched CMA borrow, abort or return')
    if missing:
        markers = ['REJECT pool']
    elif abort:
        markers = ['BORROW', 'ABORT after-first', 'RETURN']
    elif whole:
        markers = ['BORROW', 'REACQUIRED pages=102400']
    else:
        markers = ['BORROW', 'BORROW', 'VERIFIED pages=86016']
    events = r'CYCLE (BORROW|RETURN|(?:REJECT|ABORT|VERIFIED|REACQUIRED) [^\s]+)'
    returned = len(received) if active else 0
    require(re.findall(events, incoming) == markers and incoming.count('CYCLE ') == len(markers) and
            re.findall(events, outgoing) == ['RETURN'] * returned and outgoing.count('CYCLE ') == returned,
            'Unrecognized CMA lifetime')
    bound = [(int(a, 16), int(a, 16) + int(n, 16)) for a, n in re.findall(BOUND, incoming)]
    require(bound == ([HIGH_POOL] if active else []) and
            incoming.count('RAM OWNER NO DRIVER') == int(not active) and
            incoming.count('RAM OWNER ') == 1 and 'RAM OWNER ' not in outgoing and
            incoming.index('RAM OWNER ') > incoming.rindex('CYCLE '), 'Unexpected pool owner')
    return [(a, a + n) for a, n in received]


def pool_counts(lines):
    require(len(lines) == 3 and lines[0] == 'FILE /proc/virt_cma_pages', 'Missing pool metadata')
    out = {}
    for i, name in enumerate(('low', 'high')):
        line = lines[i + 1]
        require(re.fullmatch(f'AREA {i}' + r'(?: (?:0|[1-9][0-9]{0,5})){4}', line),
                'Malformed allocator sample')
        counts = map(int, line.split()[2:])
        out[name] = dict(zip(('buddy', 'pcp', 'mapped', 'referenced'), counts, strict=True))
    return out


def verify_pools(state, live_kib):
    """Demand exact allocator accounting for the fixed 6.12 guest. No tolerance for missing frames."""
    low, high = state['pools']['low'], state['pools']['high']
    for name, total in (('low', 16384), ('high', 102400)):
        area = state['pools'][name]
        require(set(area) == {'buddy', 'pcp', 'mapped', 'referenced'} and
                all(type(n) is int and n >= 0 for n in area.values()) and sum(area.values()) == total and
                state[name + '_pool_pages'] == area['mapped'], 'Incorrect pool ownership')
    require(4 * (low['buddy'] + high['buddy']) == state['free_cma_kib'] and
            4 * (low['pcp'] + high['pcp']) <= state['free_pcp_kib'], 'Inconsistent free CMA counters')
    require(high['referenced'] * 4 == live_kib and low['referenced'] == 768, 'Unexpected pool references')
    return state['free_cma_kib'] + 4 * (low['pcp'] + high['pcp'])


def decode_snapshot(text, index, traces, baseline, total):
    """Compare maximal runs verbatim before expanding a single mapping per snapshot."""
    live = 0 < index < 6
    phase = 1 if live else 3 if index else 0
    expected = f'MINCORE {phase} {load.PAGES if live else 0}' if index < 6 else 'UNMAPPED'
    first = expected + f'\nMAP{phase}\n'
    middle = f'CHECKED {load.PAGES}\nFLAGS{phase}\n'
    last = f'ENDMAP{phase}\n'
    require(text.startswith(first) and text.count(middle) == text.count(last) == 1, 'Bad mapping frame')
    rows, rest = text[len(first):].split(middle)
    flags, tail = rest.split(last)
    private = pfn.flags(flags.splitlines(), baseline)
    order = array('I')
    runs = []
    if live:
        for n in PASSES[index]:
            require(rows == traces[n] + '\n', f'Process pagemap differs from TCG pass {n}')
        runs = pfn.ordered(rows.splitlines())
        for a, end in runs:
            order.extend(range(a // pages.PAGE, end // pages.PAGE))
    else:
        require(not rows, 'Unexpected pages before use or after unmapping')
    used = union(runs)
    require(not subtract(used, private), 'Missing exclusive anonymous pages')
    metadata = tail.splitlines()
    pools = pool_counts(metadata[:3])
    lines = metadata[3:]
    require(len(lines) == 2 and re.fullmatch(r'VMSTAT(?: (?:0|[1-9]\d{0,8})){4}', lines[1]),
            'Invalid VM counters')
    usage = load.counters(lines[0], 'COUNTS', total, expected_cma=475136)
    require(usage['anonymous'] >= load.KIB if live else usage['anonymous'] < 8192,
            'Unexpected anonymous memory during test')
    moved, failed, alloc, rejected = map(int, lines[1].split()[1:])
    require(not failed and not rejected, 'Migration or CMA allocation failure')
    result = dict(physical_runs=len(runs), high_pool_pages=KIB(intersect(used, [HIGH_POOL])) // 4,
                  low_pool_pages=KIB(intersect(used, [LOW_POOL])) // 4,
                  migrated=moved, allocations=alloc, free_cma_kib=usage['free_cma'],
                  free_pcp_kib=usage['per_cpu'], free_lists_kib=usage['buddy'] + usage['per_cpu'],
                  anonymous_kib=usage['anonymous'], pools=pools)
    return order, result


def relocation(first, second, requested):
    """Each displacement must start in an observed buffer. Verify all other virtual indices."""
    require(len(first) == len(second) == load.PAGES, 'Incomplete process mapping')
    owned = disjoint([(a >> 12, z >> 12) for a, z in requested])
    moved = below = 0
    for a, b in zip(first, second, strict=True):
        if a == b:
            continue
        require(any(x <= a < y for x, y in owned), 'Unexpected movement outside requested range')
        moved += 1
        below += b < LOW[1] >> 12
    # Check all destinations, including unchanged pages, against every live range.
    for a, z in owned:
        require(not any(a <= x < z for x in second), 'User mapping inside the requested buffer')
    return moved, below


def verify_cycle(mode, i, states, areas):
    index = i * 2
    start, during, returned = states[index-1:index+2]
    before, snapshot, after = (row[1] for row in (start, during, returned))
    abort = mode == 'abort' and i == 1
    live = 0 if abort else KIB(areas)
    verify_pools(snapshot, live)
    verify_pools(after, 0)
    changed, low = relocation(start[0], during[0], areas)
    require(during[0] == returned[0], 'Unexpected remap on unload')
    require(after['migrated'] == snapshot['migrated'] == before['migrated'] + changed and
            after['allocations'] == snapshot['allocations'] == before['allocations'] + len(areas),
            'VM event counters disagree with observed pages')
    require(before['high_pool_pages'] - changed == snapshot['high_pool_pages'] ==
            after['high_pool_pages'], 'Unexpected high CMA occupancy')
    require(snapshot['free_cma_kib'] <= 475136 - live and
            abs(before['free_lists_kib'] - snapshot['free_lists_kib'] - live) <= 256 and
            abs(before['free_lists_kib'] - after['free_lists_kib']) <= 256,
            'CMA lifetime imbalance')
    return dict(borrowed_mib=[(z - a) // MIB for a, z in areas], rolled_back=abort,
                bound=bool(live), migrated_pages=changed, to_low_pages=low,
                to_high_pages=changed - low, overlapping_live_pages=0)


def analyze(mode, serial, trace, length, digest):
    require(serial.count('MIGRATION\n') == serial.count('END 0\n') == serial.count('END ') == 1,
            'Invalid test envelope')
    header, rest = serial.split('MIGRATION\n')
    body, footer = rest.split('END 0\n')
    shape = scenarios()['slot_separate']
    base = budget.analyze(header + 'END 0\n' + footer, shape, length, digest)
    baseline = pages.page_runs(header.split('\nPFN\n')[-1])
    require(MARKER.findall(body) == operations(), 'Unexpected operation order')
    traces = trace_passes(trace)
    states = []
    for i in range(7):
        part = body.split(f'SNAP {i}\n', 1)[1].split(f'DONE {i}\n', 1)[0]
        states.append(decode_snapshot(part, i, traces, baseline, base['memtotal_kib']))
    checks = [item[1] for item in states]
    require(checks[1]['high_pool_pages'] and not checks[0]['migrated'] and not checks[1]['migrated'],
            'No anonymous pressure in the high area or premature migration')
    cycles, events = [], 0
    for i, (loaded, released) in enumerate(((2, 5), (6, 7)), 1):
        first = body.split(f'BORROW {i}\n', 1)[1].split(f'WORDS {loaded} ', 1)[0]
        second = body.split(f'RETURN {i}\n', 1)[1].split(f'WORDS {released} ', 1)[0]
        areas = lifetime(mode, i, first, second)
        events += first.count('CYCLE ') + second.count('CYCLE ')
        cycles.append(verify_cycle(mode, i, states, areas))
    require(body.count('CYCLE ') == events and body.count('RAM OWNER ') == 2, 'Unexpected event outside driver window')
    moved = 0 if mode == 'missing' else checks[1]['high_pool_pages']
    residual = checks[0]['free_lists_kib'] - checks[-1]['free_lists_kib']
    verify_pools(checks[1], 0)
    require(checks[5]['migrated'] == checks[6]['migrated'] == moved and
            checks[0]['allocations'] == checks[1]['allocations'] and
            checks[5]['allocations'] == checks[6]['allocations'] and
            verify_pools(checks[0], 0) == verify_pools(checks[6], 0) == 472064 and
            abs(residual) <= 256,
            'Unbalanced final state or lost migrations')
    return dict(mode=mode, budget=base, cycles=cycles, snapshots=checks, residual_kib=residual,
                private_pages=load.PAGES, verified_tcg_word_accesses=8 * load.WORDS,
                unmapped_after=True, reset=True)
