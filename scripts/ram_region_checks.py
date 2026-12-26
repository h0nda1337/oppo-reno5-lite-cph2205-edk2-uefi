# SPDX-License-Identifier: BSD-2-Clause
"""Intersect MATCH page classes observed in TCG with an independent F.72 reconstruction."""
import argparse
from hashlib import sha256
import json
import re
import struct

import inspect_recovery_pages as recovery
import ram_page_accounting as pages
import run_ram_regions as runner
from inspect_lk_memory import intersect, merge_ranges as union, subtract
from inspect_ram_budget import DRAM, LOW, HIGH, KIB, partition
from run_ram_match import build, check, match, require, ranges, compare

PUBLIC = runner.SOURCE.with_name('ram-regions-2026-12-25.json')
PFNS = (DRAM[1] - DRAM[0]) // match.PAGE
NAMES = ('288-16', '288-27', '512-16-short', '512-16')
SIGNS = ('M', 'R', 'X')


def signature(classes):
    """Hash (first byte, exclusive end, class) in physical order. Coalesce each class."""
    partition(classes, [DRAM])
    spans = sorted((x, y, k) for k, parts in classes.items() for x, y in union(parts))
    return sha256(b''.join(struct.pack('<QQc', x, y, k.encode('ascii')) for x, y, k in spans)).hexdigest()


def reservation_digest(pairs):
    """Retain exact byte boundaries even when several objects share a page."""
    return sha256(b''.join(struct.pack('<QQ', x, y) for x, y in pairs)).hexdigest()


def parse(log):
    """Require both sequential cursors plus the run-length encoding of every masked PFN flag."""
    lines = log.splitlines()
    require(lines and len(lines) <= 8192, 'No cursor log or excessive output')
    memory = {'N': [], 'Y': []}
    flags = {k: [] for k in SIGNS}
    last = {'M': DRAM[0], 'R': DRAM[0]}
    count = {'M': 0, 'R': 0}
    changes, reserved = [], []
    for line in lines[:-1]:
        pfn = re.fullmatch(r'P ([a-f0-9]{9}) ([MRX])', line)
        if pfn:
            at, token = int(pfn[1], 16), pfn[2]
            require(0 == at % match.PAGE and at < DRAM[1] and
                    (not changes and at == DRAM[0] or changes and changes[-1][0] < at and changes[-1][1] != token),
                    'Bad flag run')
            changes.append((at, token))
            continue
        row = re.fullmatch(r'([MR]) (0|[1-9][0-9]{0,3}) ([a-f0-9]{9}) ([a-f0-9]{9}) ([NY])', line)
        require(row, 'Malformed cursor')
        key, n, start, end, flag = row.groups()
        a, z = int(start, 16), int(end, 16)
        require(int(n) == count[key] and last[key] <= a < z <= DRAM[1], 'Bad cursor position')
        if key == 'M':
            require(not (a | z) % match.PAGE, 'Partial memory page')
            memory[flag].append((a, z))
        else:
            require(flag == 'N', 'Unknown reservation flag')
            reserved.append((a, z))
        count[key] += 1
        last[key] = z
    require(changes and all(count.values()) and lines[-1] == f"end {count['R']} {count['M']} {PFNS} 0",
            'Missing rows or incomplete scan')
    for (x, key), (y, _) in zip(changes, changes[1:] + [(DRAM[1], None)], strict=True):
        flags[key].append((x, y))
    memory['O'] = subtract([DRAM], memory['N'] + memory['Y'])
    return dict(memory_entries=count['M'], memory_sha256=signature(memory),
                flag_runs=len(changes), flags_sha256=signature(flags),
                reservations_sha256=reservation_digest(reserved),
                reservations=[[hex(x), hex(y)] for x, y in reserved])


def outward(extents, size):
    return union([(x // size * size, -(-y // size) * size) for x, y in extents])


def recover(observed, panel, rows):
    """Rebuild each managed, held and missing run independently of the TCG flag stream."""
    normal = union([span for _, k, span, _ in rows if k not in (0, 5, 6)])
    nomap = union([span for _, k, span, attr in rows if k in (5, 6) or k == 0 and attr])
    outside = subtract([DRAM], normal + nomap)
    require(observed['memory_entries'] == len(normal + nomap) and
            observed['memory_sha256'] == signature({'N': normal, 'Y': nomap, 'O': outside}) and
            KIB(normal) == panel['normal_kib'] and KIB(nomap) == panel['nomap_kib'], 'EFI and memory disagree')
    reservations = [(int(x, 16), int(y, 16)) for x, y in observed['reservations']]
    require(reservations and all(DRAM[0] <= a < z <= DRAM[1] for a, z in reservations) and
            observed['reservations_sha256'] == reservation_digest(reservations) and
            observed['reservations'] == [[hex(x), hex(y)] for x, y in reservations] and
            all(left[1] <= right[0] for left, right in zip(reservations, reservations[1:])) and
            not subtract(reservations, normal), 'Unexpected placement or order of byte claims')
    rounded = pages.round_out(reservations)
    cma, sw = (int(panel[k], 16) for k in ('cma_base', 'swiotlb_base'))
    pool = [(cma, cma + (64 << 20))]
    dma = [(sw, sw + (64 << 20))]
    acpi = [span for _, k, span, _ in rows if k == 9]
    require(KIB(rounded) == panel['rounded_reservations_kib'] and
            not subtract(pool + dma + acpi, rounded) and KIB(acpi) == panel['acpi_held_kib'],
            'Missing ACPI, CMA or SWIOTLB')
    loader = [r for _, k, r, _ in rows if k == 2 and r[1]-r[0] == 2432 * 1024]
    require(len(loader) == 1, 'Expected a shared tree and initrd descriptor')
    tail = []
    if panel['held_outside_reservations_kib']:
        a = loader[0][0] + (2 << 20) + panel['initrd_freed_kib'] * 1024
        tail = [(a, a + match.PAGE)]
        require(not subtract(tail, normal) and not intersect(tail, rounded), 'Bad final page')
    held = union(subtract(rounded, pool) + tail)
    managed = subtract(normal, held)
    present = union(normal + nomap)
    section = outward(present, 2 << 20)
    fringe = subtract(section, present)
    nopage = subtract([DRAM], section)
    classes = dict(managed=managed, held=held, nomap=nomap, fringe=fringe, nopage=nopage)
    totals = partition(classes, [DRAM])
    flags = dict(M=managed, R=union(held + nomap + fringe), X=nopage)
    require(totals['managed'] == panel['memtotal_kib'] and KIB(intersect([LOW], managed)) == panel['low_kib']
            and KIB(intersect([HIGH], managed)) == panel['high_kib'] and
            totals['fringe'] == panel['reserved_outside_present_kib'] and totals['nopage'] == panel['nopage_kib']
            and not subtract(pool, managed) and not subtract(dma + acpi, held), 'Unbalanced page classes')
    require(signature(flags) == observed['flags_sha256'] and
            sum(map(len, flags.values())) == observed['flag_runs'], 'Mismatch with flags of the synthetic guest')
    return classes


def cross(earlier, later, window):
    """Compare physical addresses across independent boots, with both sets of margins."""
    a = {k: intersect(v, [window]) for k, v in earlier.items()}
    b = {k: intersect(v, [window]) for k, v in later.items()}
    left, right = partition(a, [window]), partition(b, [window])
    cells = {row: partition({k: intersect(area, spans) for k, spans in b.items()}, area)
             for row, area in a.items()}
    require(all(sum(row[k] for row in cells.values()) == size for k, size in right.items()) and
            all(sum(cells[k].values()) == size for k, size in left.items()), 'Different matrix margins')
    return cells


def change(first, second):
    a, b = first['managed'], second['managed']
    lost, gained = subtract(a, b), subtract(b, a)
    require(KIB(a) - KIB(lost) == KIB(b) - KIB(gained) == KIB(intersect(a, b)), 'Invalid difference')
    return dict(shared_kib=KIB(intersect(a, b)), only_first_kib=KIB(lost), only_second_kib=KIB(gained),
                net_second_kib=KIB(gained) - KIB(lost))


def reconstruction(observations):
    require(set(observations) == set(NAMES), 'Expected four MATCH samples')
    records = json.loads(runner.SOURCE.read_text())
    profiles = json.loads(match.REFERENCE.read_text())
    control = json.loads(ranges.RECORD.read_text())[check.REFERENCE]['observer']['physical_ranges']
    result = {}
    for name in NAMES:
        sample = records['cases'][name]
        before = profiles['cases'][sample['profile']]
        require(name.removesuffix('-short') == sample['profile'] and
                sample['size'] == match.SIZE - int(name.endswith('-short')) and
                sample['plain_match'] and sample['shutdown'] == 'guest-reset' and
                all(before['handoff'][k] == sample[k] for k in ('physical_map_sha256', 'accepted_map_sha256')),
                'Wrong MATCH comparison')
        _, rows = check.recover(before, control)
        panel = match.accounting(sample['screen'])
        compare(panel, before, rows, sample['size'])
        result[name] = recover(observations[name], panel, rows)
        rsdp = int(before['rsdp'], 16)
        require([hex(rsdp), hex(rsdp + match.PAGE)] in observations[name]['reservations']
                and ('E', 9, (rsdp, rsdp + match.PAGE), 9) in rows, 'Wrong ACPI pointer page')
    return result


def report(observations):
    classes = reconstruction(observations)
    sample = json.loads(recovery.PUBLIC.read_text())
    earlier, _ = recovery.inventory(recovery.validate(sample)['observations'])
    full, short = classes['512-16'], classes['512-16-short']
    require(observations['512-16']['reservations'] == observations['512-16-short']['reservations'] and
            not subtract(short['managed'], full['managed']) and
            subtract(full['managed'], short['managed']) == [(0x1bffe5000, 0x1bffe6000)],
            'One-byte control changed the wrong pages')
    require(all(current[k] == full[k] for current in classes.values() for k in ('fringe', 'nopage')),
            'Extent of the sparse holes changed')
    layout = {side: cross(earlier, full, bounds) for side, bounds in recovery.CUTS.items()}
    comparison = change(earlier, full)
    require(not intersect(earlier['removed'], full['managed']) and
            comparison['net_second_kib'] == 4024256 - 5956240, 'Recovery differential')
    # Bound the change of managed pages to the two RSDP destinations.
    prev = classes['288-27']
    require(subtract(prev['managed'], full['managed']) == [(0x19fd07000, 0x19fd08000)] and
            subtract(full['managed'], prev['managed']) == [(0x19fc03000, 0x19fc04000)],
            'Difference extends beyond RSDP')
    claims = {sum(int(b, 16) - int(a, 16) for a, b in entry['reservations']) for entry in observations.values()}
    require(len(claims) == 1, 'Different byte totals')
    claim_bytes = claims.pop()
    overlap = {name: change(c, full) for name, c in classes.items() if name != '512-16'}
    bounds = recovery.lk.describe(full['fringe'])
    return dict(scope='Four native QEMU boots of MATCH, compared with a separate archived F.72 recovery boot.',
                limits='Synthetic flags and cursors, rounded recovery model. Address overlap does not identify '
                       'a current hardware owner or establish permission to use a page.',
                recovery=recovery.PUBLIC.name, virtual=runner.SOURCE.name, observer_sha256=build.sha(runner.PLUGIN),
                guest_resets=len(classes), pfns_per_boot=PFNS, observations=observations,
                reserved_bytes=claim_bytes, outward_rounding_bytes=(KIB(full['held']) + 65536)*1024 - claim_bytes,
                full_kib=partition(full, [DRAM]), reserved_outside_present=bounds, recovery_to_full_kib=layout,
                recovery_to_full=comparison, other_to_full=overlap, added_kib=0)


def validate(record):
    computed = report(record['observations'])
    require(json.dumps(computed, sort_keys=True) == json.dumps(record, sort_keys=True), 'Changed region ledger')
    return computed


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--verify', required=True, action='store_true')
    parser.parse_args()
    try:
        print(json.dumps(validate(json.loads(PUBLIC.read_text())), indent=2))
    except (OSError, KeyError, TypeError, ValueError):
        parser.exit(1, 'Invalid region ledger or cross-boot comparison\n')
