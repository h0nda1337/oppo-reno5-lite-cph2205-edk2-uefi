#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Reconstruct the F.72 recovery page inventory and compare separate PLACE and ColorOS boots."""
import argparse
from collections import Counter
import json
from pathlib import Path
import struct

import inspect_coloros_zones as zones
import inspect_kernel_slot as slot
import inspect_rank_edges as edge
from inspect_lk_buffers import RAMDISK
import inspect_lk_memory as lk
import inspect_ram_budget as budget
import inspect_sparse_trace as trace
import linux_ram_place as place
import ram_budget_shapes as shapes
from inspect_lk_memory import intersect, merge_ranges as union, subtract
from inspect_ram_budget import DRAM, KIB, LOW, HIGH
from ram_virt_checks import require

PUBLIC = zones.EVIDENCE / 'recovery-pages-2026-12-25.json'
PHONE = zones.EVIDENCE / 'linux-place-cph2205-2026-12-25.txt'
FDT = (0x57300000, 0x57380000)
PAGE = 4096
CUTS = dict(low=LOW, high=HIGH)


def tree_pages(raw, owner):
    """The FDT is already reserved before the kernel parses memblock=debug."""
    require(len(raw) >= 40 and struct.unpack_from('>II', raw) == (0xd00dfeed, len(raw))
            and owner == FDT and len(raw) <= owner[1] - owner[0], 'Unexpected FDT size or owner')
    return edge.outwards([(owner[0], owner[0] + len(raw))])


def replay(ops, boot, parents, children, tree):
    """Release bytes first. Count each page intersecting one or more live reservations once."""
    before = boot['boot_seq']
    image, disk = ops[8][1], ops[9][1]
    padded, = edge.outwards([disk])
    require(list(ops) == sorted(ops) and image == slot.IMAGE and
            disk == (RAMDISK[0], RAMDISK[0] + 333533) and
            [ops[k] for k in range(5, 10)] == [
                (op, span, 'arm64_memblock_init') for op, span in (
                    ('remove', padded), ('add', padded), ('reserve', padded),
                    ('reserve', image), ('reserve', disk))] and
            [v for seq, v in ops.items() if seq >= before] == [('free', disk, 'free_initrd_mem')]
            and ops.get(boot['initrd_free_seq']) == ('free', disk, 'free_initrd_mem'),
            'Unexpected image or initrd history')
    remove = [(a, z) for op, (a, z), who in ops.values()
              if op == 'remove' and who in (trace.FIXED, trace.DYNAMIC)]
    require(union(subtract([DRAM], lk.disjoint(remove))) == union(parents) and
            not subtract(tree, parents), 'Unexpected System RAM coverage')
    live = []
    for seq, (action, span, owner) in ops.items():
        if seq >= before:
            break
        if action == 'remove' and (owner in (trace.FIXED, trace.DYNAMIC)
                                   or (owner == 'arm64_memblock_init' and span[0] >= DRAM[1])):
            continue
        if seq in (5, 6):
            continue
        require(not subtract([span], parents) and not intersect([span], tree),
                'Activity outside present RAM or inside the tree')
        if action == 'reserve':
            require((seq == 9 and intersect([span], live) == [span]) or not intersect([span], live),
                    'Overlapping byte claims')
            live = union(live + [span])
        elif action == 'free':
            require(not subtract([span], live), 'Free without complete coverage')
            live = subtract(live, [span])
        else:
            raise ValueError('Unrecognized recovery operation')
    pages = edge.outwards(live)
    # Kernel data still covers two pages freed by paging_init. The resource tree
    # also has the early FDT, which the filtered trace does not contain.
    require(ops.get(263) == ('free', slot.PAGING, 'paging_init') and
            all(not (a | z) % PAGE for a, z in parents + children + tree) and
            not intersect(pages, [slot.PAGING]) and
            not subtract(pages, children) and
            subtract(union(lk.disjoint(children)), pages) == sorted([slot.PAGING] + tree),
            'The resource tree disagrees with the reservation replay')
    reserved = union(pages + tree)
    cma = [budget.rank.HIGH]
    initrd = lk.complete_pages([disk])
    freed = lk.disjoint([slot.INIT] + initrd)
    require(not subtract(cma + freed, reserved) and not intersect(cma, freed) and
            KIB(reserved) == boot['reserved_at_boot_kib'] + boot['cma_kib'] and
            KIB(cma) == boot['cma_kib'] and KIB([slot.INIT]) == boot['init_section_kib']
            and KIB(initrd) == boot['initrd_whole_pages_kib'], 'Wrong release or CMA totals')
    held = subtract(reserved, cma + freed)
    managed = subtract(parents, held)
    require(KIB(managed) == boot['predicted_memtotal_kib'] and boot['residual_kib'] == 0,
            'Replayed total differs from recovery')
    return live, dict(removed=union(remove), held=held, managed=union(managed))


def log_footprint(data, ops, live):
    """Marginal pages for the recorded layout, never a prediction of another boot."""
    request, = [i for i, line in data.items() if line.endswith(' setup_log_buf')]
    action, span, owner = ops[request + 1]
    require(action == 'reserve' and owner == edge.VIRTUAL and
            edge.virtual_request(data[request], span, False) == 'setup_log_buf'
            and span[1] - span[0] == 4 << 20 and not subtract([span], live)
            and not subtract([span], [HIGH]), 'Missing live log allocation')
    pages = edge.outwards([span])
    others = edge.outwards(subtract(live, [span]))
    private = subtract(pages, others)
    require(private == lk.complete_pages([span]), 'Changed log boundary sharing')
    return dict(request_seq=request, allocation_seq=request+1, bytes=span[1]-span[0],
                touched_kib=KIB(pages), shared_kib=KIB(intersect(pages, others)),
                exclusive_kib=KIB(private))


def observe(capture):
    items = budget.rank.verified_inputs(capture)
    raw = items['runtime.dtb']
    mem, log, info = (items[name+'.txt'].decode('ascii') for name in ('iomem', 'ram-trace', 'meminfo'))
    recovery = trace.phone_report(raw, mem, log, info)
    require(recovery == zones.load(zones.RECOVERY), 'Needs the archived F.72 trace')
    nodes = lk.parse_fdt(raw)
    _, free, owners = lk.lk_layout(nodes['/memory'])
    tree = tree_pages(raw, lk.final_lk_owners(nodes, owners)['dtb_kernel_addr_mb'])
    resources = list(lk.iomem_entries(mem))
    parents = lk.disjoint([p for nested, name, p in resources if not nested and name == 'System RAM'])
    children = [p for nested, name, p in resources if nested and name in
                ('Kernel code', 'Kernel data', 'reserved') and intersect([p], [DRAM])]
    require(len(children) == 16, 'Unexpected kernel resource count')
    slot.check_owner(nodes)
    slot.check_resources(mem)
    data = trace.records(log)
    claims = recovery['placement_observations']
    ops = edge.cross_check(nodes, free, owners, data, budget.spans(claims.values()))
    slot.check_trace(ops, claims, recovery['boot']['init_section_kib'])
    for cut in budget.BOUNDARIES:
        edge.replay(cut, data, ops, resources)
    live, groups = replay(ops, recovery['boot'], parents, children, tree)
    return dict(operations=dict(sorted(Counter(op for op, _, _ in ops.values()).items())),
                tree_bytes=len(raw), tree_kib=KIB(tree), resource_only_kib=KIB(tree + [slot.PAGING]),
                log=log_footprint(data, ops, live), held=lk.describe(groups['held']),
                removed=lk.describe(groups['removed']))


def inventory(sample):
    """Recover the page partition from the public intervals and known F.72 boundaries."""
    stock = zones.load(zones.RECOVERY)
    boot = stock['boot']
    require(sample['operations'] == dict(add=1, free=5, remove=22, reserve=259)
            and sample['tree_bytes'] == 241386 and sample['tree_kib'] == 236
            and sample['resource_only_kib'] == sample['tree_kib'] + KIB([slot.PAGING]),
            'Unrecognized resource deltas')
    log = sample['log']
    require(log['request_seq'] == 373 and log['allocation_seq'] == log['request_seq'] + 1
            and log['bytes'] == 4 << 20 and log['shared_kib'] == 8
            and log['touched_kib'] == log['bytes']//1024 + 4
            and log['exclusive_kib'] + log['shared_kib'] == log['touched_kib'],
            'Inconsistent diagnostic log footprint')
    groups = shapes.groups()
    fixed_mapped = [(0x7fa00000, 0x7fa41000), (0x7fbc0000, 0x7fc00000)]
    fixed_out = subtract(groups['fixed'], fixed_mapped)
    claims = stock['placement_observations']
    dynamic = budget.spans(r for r in claims.values() if r['operation'] == 'remove')
    removed = union(lk.disjoint(fixed_out + dynamic))
    fdt = [(FDT[0], FDT[0] + sample['tree_kib']*1024)]
    disk = zones.load(zones.EVIDENCE / 'lk-buffers-2026-12-24.json')
    extent = [(RAMDISK[0], RAMDISK[0] + disk['initrd_bytes'][1])]
    rd = subtract(edge.outwards(extent), lk.complete_pages(extent))
    require(KIB(edge.outwards(extent)) == disk['trace']['covered_kib'] and
            KIB(lk.complete_pages(extent)) == boot['initrd_whole_pages_kib'] and
            disk['trace']['payload_free_seq'] == boot['initrd_free_seq'] and
            rd == [(0x51c51000, 0x51c52000)], 'Changed initrd release')
    high = subtract(budget.spans(stock['high']['reserved_page_unions']), [budget.rank.HIGH])
    require(high[-1] == budget.BOUNDARIES[1] and
            KIB(high) == stock['high']['reserved_kib'] - stock['CmaTotal'], 'Wrong edge coverage')
    held = union(lk.disjoint(subtract([slot.IMAGE], [slot.PAGING, slot.INIT]) + rd + fdt +
                             fixed_mapped + [budget.BOUNDARIES[0]] + high))
    require(lk.describe(held) == sample['held'] and lk.describe(removed) == sample['removed'],
            'Recovery intervals changed')
    managed = subtract([DRAM], held + removed)
    classes = dict(removed=removed, held=held, managed=managed)
    sizes = budget.partition(classes, [DRAM])
    require(sizes == dict(removed=boot['removed_kib'], held=boot['reserved_at_boot_kib'] -
                          boot['initrd_whole_pages_kib'] - boot['init_section_kib'], managed=stock['MemTotal'])
            and not subtract([budget.rank.HIGH], managed), 'Stock accounting mismatch')
    return classes, groups


def breakdown(classes, groups):
    """Partition by physical address before comparing aggregates from different boots."""
    portions = {name: budget.partition({k: intersect(spans, areas) for k, areas in classes.items()}, spans)
                for name, spans in groups.items()}
    sizes = budget.partition(classes, [DRAM])
    budget.partition(groups, [DRAM])
    for key, amount in sizes.items():
        require(sum(bins[key] for bins in portions.values()) == amount, 'Inconsistent physical overlap')
    require(intersect(groups['removed'], classes['managed']) == [budget.ALTERNATE]
            and portions['fixed']['managed'] == 0, 'Unexpected recovery placement')
    return portions


def report(sample):
    classes, groups = inventory(sample)
    cross = breakdown(classes, groups)
    comparison = zones.validate(zones.load(zones.PUBLIC))
    android = comparison['coloros']['zones_kib']
    lab = place.accounting(PHONE.read_text().splitlines())
    require(lab == zones.load(PHONE.with_suffix('.json'))['counters'], 'Different PLACE transcription')
    sides = {}
    for side, interval in CUTS.items():
        a = android['DMA32' if side == 'low' else 'Normal']
        s = budget.partition({k: intersect(p, [interval]) for k, p in classes.items()}, [interval])
        p = lab[side + '_kib']
        on_map = KIB(intersect(intersect(classes['managed'], groups['system']), [interval]))
        lost = a['installed'] - s['removed'] - a['present']
        retained = a['present_not_managed'] - s['held']
        require(lost + retained == s['managed'] - a['managed'], 'Zone difference failed')
        sides[side] = dict(recovery=s, coloros_managed=a['managed'], place_managed=p,
                           recovery_minus_coloros_present=lost, coloros_minus_recovery_held=retained,
                           recovery_minus_coloros_managed=s['managed'] - a['managed'],
                           recovery_managed_inside_model=on_map, recovery_managed_outside_model=s['managed'] - on_map,
                           inside_model_minus_place=on_map - p)
    require(sum(x['recovery_managed_inside_model'] for x in sides.values()) == cross['system']['managed']
            and sum(x['recovery_minus_coloros_managed'] for x in sides.values()) ==
            comparison['recovery_minus_coloros_kib']['memtotal_delta'], 'Band totals do not reconcile')
    totals = {k: sum(side[k] for side in sides.values()) for k in (
        'recovery_managed_outside_model', 'inside_model_minus_place', 'recovery_minus_coloros_managed')}
    require(totals['recovery_managed_outside_model'] + totals['inside_model_minus_place'] ==
            comparison['recovery']['memtotal_kib'] - lab['memtotal_kib'], 'Delta against PLACE failed')
    return dict(scope='Host reconstruction of one archived F.72 recovery trace, separate ColorOS and PLACE boots.',
                limits='Rounded reservations and release accounting, not direct PFN reads. SLOT intervals are a model. '
                       'No DMA ownership, location of ColorOS holes or permission to release memory inferred.',
                reference=zones.RECOVERY.name, android=zones.PUBLIC.name, place=PHONE.name,
                observations=sample, recovery_by_group_kib=cross, by_address_kib=sides, deltas_kib=totals,
                added_kib=0)


def validate(record):
    result = report(record['observations'])
    require(json.dumps(result, sort_keys=True) == json.dumps(record, sort_keys=True), 'Changed page report')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    src = parser.add_mutually_exclusive_group(required=True)
    src.add_argument('--verify', action='store_true', help='Check public arithmetic only')
    src.add_argument('--capture', type=Path, help='Archived trace with verified original recovery inputs')
    args = parser.parse_args()
    print(json.dumps(validate(zones.load(PUBLIC)) if args.verify else report(observe(args.capture)), indent=2))
