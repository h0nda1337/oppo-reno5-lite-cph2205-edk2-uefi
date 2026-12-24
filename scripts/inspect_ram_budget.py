#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Partition a CPH2205 recovery snapshot, then compare the separate RANK, EDGE and SLOT boots."""
import argparse
import json
from pathlib import Path
import struct

import inspect_lk_memory as lk
import inspect_second_rank as rank
import inspect_sparse_trace as trace
from linux_ram_accounting import check_phone_edge, check_phone_rank, check_phone_slot

TARGET = 5746096
MIB = 1 << 20
DRAM = (0x40000000, 0x1c0000000)
LOW = (DRAM[0], 1 << 32)
HIGH = (LOW[1], DRAM[1])
ALTERNATE = (0xbe400000, 0xbe600000)
CONTROL = [(0x7fa41000, 0x7fac0000), (0xbf600000, 0xbff00000),
           (0xbff40000, 0xbff70000), (0xbfff0000, 0xbffff000),
           (0xd0000000, 0xffff6000), (0x100000000, 0x1a0000000),
           (0x1bf000000, 0x1bf044000)]
TAILS = [(base + 6 * MIB, base + 16 * MIB) for base in range(0xa0000000, 0xbf000000, 16 * MIB)]
EXTRA = CONTROL + TAILS + [(0x1a0000000, 0x1a6000000), rank.LOW]
INITIAL = [(0x40080000, 0x40880000), (0x43000000, 0x47000000)]
SLOT = (0x40880000, 0x42c80000)
BOUNDARIES = [(0xffff6000, 1 << 32), (0x1bf044000, 0x1bffff000)]
KIB = trace.kib


def spans(rows):
    return [(int(r['base'], 16), int(r['end_exclusive'], 16)) for r in rows]


def partition(groups, expected):
    """Require exact disjoint coverage. Never round away a hole or overlap."""
    pages = lk.disjoint([span for group in groups.values() for span in group])
    if (lk.complete_pages(pages) != pages or lk.merge_ranges(pages) != lk.merge_ranges(expected)):
        raise ValueError('Invalid partition of the CPH2205 address space')
    return {name: KIB(intervals) for name, intervals in groups.items()}


def ceilings(buckets):
    """Even the loosest bound treats the no-map pages and high CMA as unavailable."""
    installed = KIB([DRAM])
    remaining = installed
    bounds = {}
    for name in ('fixed_no_map', 'ssmr', 'fixed_mapped', 'other_requests', 'alternate'):
        remaining -= buckets[name]
        if name == 'fixed_no_map':
            continue
        bounds[name] = dict(ceiling_kib=remaining, shortfall_kib=TARGET - remaining)
    return bounds


def profile(nodes, report, inventory, free, owners):
    """Use the actual removals plus the alternative ordering of the two radio allocations."""
    fixed = {'fixed_no_map': [], 'fixed_mapped': []}
    buffers = lk.final_lk_owners(nodes, owners)
    for key, props in nodes.items():
        if not key.startswith('/reserved-memory/') or 'reg' not in props:
            continue
        if (not key.startswith('/reserved-memory/mblock-') or len(props['reg']) != 16 or
                props.get('status') not in (None, b'okay\0', b'ok\0')):
            raise ValueError('Unexpected fixed owner')
        fixed['fixed_no_map' if 'no-map' in props else 'fixed_mapped'].append(
            lk.interval(*struct.unpack('>QQ', props['reg'])))
    claims = report['placement_observations']
    ssmr = spans([claims[lk.CMA_NAME]])
    other = spans(row for name, row in claims.items() if name != lk.CMA_NAME)
    pre = inventory['dynamic_coverage']['prefixes_conditional_on_device_ownership']
    radio = spans([claims['wifi-reserve-memory'], claims['consys-reserve-memory']])
    if (ssmr != [rank.HIGH] or lk.subtract(spans(pre['historical_exclusions']), radio) != [ALTERNATE] or
            lk.subtract(radio, spans(pre['historical_exclusions'])) or
            lk.subtract(EXTRA, free) or lk.subtract(INITIAL, [buffers['kernel_addr_mb']])):
        raise ValueError('Wrong dynamic profile or LK coverage for the rank lab')
    reserved = dict(**fixed, ssmr=ssmr, other_requests=other, alternate=[ALTERNATE])
    outside = lk.subtract([DRAM], [r for group in reserved.values() for r in group])
    counts = partition(dict(**reserved, remaining=outside), [DRAM])
    accounting = inventory['linux_replay']['rank_accounting_bytes']
    pairs = dict(fixed_no_map='fixed_no_map', fixed_mapped='other_active_fixed',
                 ssmr='reconstructed_cma', other_requests='other_linux_requests',
                 alternate='alternate_placements')
    if (any(1024 * counts[k] != accounting[v] for k, v in pairs.items()) or
            report['boot']['removed_kib'] != counts['fixed_no_map'] + counts['other_requests'] or
            report['CmaTotal'] != counts['ssmr'] or report['boot']['residual_kib'] != 0):
        raise ValueError('Reservation totals disagree with Linux replay or boot counters')

    # These two boots used different kernels. Exclude every page already in
    # the pinned rank profile by physical address before counting other rows.
    candidates = lk.subtract(spans(inventory['candidate_ranges']), [ALTERNATE])
    if KIB(candidates) * 1024 != accounting['candidate']:
        raise ValueError('Alternate layout is not accounted for')
    pending = lk.subtract(candidates, EXTRA)
    guards = spans(pre['guards'])
    prefixes = lk.subtract(spans(pre['ranges']), TAILS)
    candidate_groups = dict(below_2g=lk.intersect(pending, [(DRAM[0], 0x80000000)]),
                            sspm_band=lk.intersect(pending, [(0x80000000, 0xa0000000)]),
                            radio_prefixes=prefixes, radio_guards=guards)
    counts2 = partition(candidate_groups, pending)
    if (len(guards) != 30 or KIB(prefixes) * 1024 != pre['additional_bytes'] or
            len(EXTRA) != 40 or KIB(EXTRA) != 4095968 or
            KIB(lk.subtract(EXTRA, candidates)) != report['high']['adjacent_hash_kib'] + 98304):
        raise ValueError('Invalid prefix or rank-control reconstruction')
    # Count all temporary slots, even ones still holding the FDT and
    # ramdisk. Their occupancy in the EFI run is treated separately.
    temp = lk.subtract(lk.intersect(outside, buffers.values()), INITIAL)
    layers = partition(dict(native_extra=EXTRA, native_image_pool=INITIAL,
                            historical_candidates=pending, temporary_slots=temp,
                            kernel_boundaries=BOUNDARIES), outside)
    return counts, counts2, layers


def reconcile(areas, screen, *, edges=False, workspace=False):
    included = EXTRA + INITIAL
    boundaries = areas['kernel_boundaries']
    if edges:
        if (boundaries != KIB(BOUNDARIES) or screen.get('edge_low_kib') != KIB(BOUNDARIES[:1]) or
                screen.get('edge_high_kib', 0) + screen.get('edge_acpi_kib', 0) != KIB(BOUNDARIES[1:]) or
                screen.get('dramc_type') != 0):
            raise ValueError('Both rank edges and a reserved final page are required')
        # Match the full physical geometry. The stub may put ACPI reclaim
        # pages in either high interval. Count their cost only in high_gap.
        included += BOUNDARIES
        boundaries = 0
    credit = 0
    if workspace:
        credit = KIB([SLOT])
        if not edges or screen.get('slot_kib') != credit or lk.intersect(included, [SLOT]):
            raise ValueError('Missing, partial or overlapping kernel workspace')
        included.append(SLOT)
    low = KIB(lk.intersect(included, [LOW]))
    high = KIB(lk.intersect(included, [HIGH]))
    # The screen gives totals, not addresses of the low boot data.
    low_excess = screen['efi_low_kib'] - low
    high_gap = high - screen['efi_high_kib']
    if (not 0 <= low_excess <= areas['temporary_slots'] - credit or high_gap < 0 or
            screen['residual_kib'] or screen['efi_total_kib'] != low + high + low_excess - high_gap):
        raise ValueError('Rank transcription disagrees with the pinned geometry')
    terms = dict(policy_minimum=TARGET - sum(areas.values()),
                 historical_candidates=areas['historical_candidates'],
                 kernel_boundaries=boundaries,
                 temporary_slots_less_net_low_excess=areas['temporary_slots'] - credit - low_excess,
                 net_high_difference=high_gap, efi_to_linux=screen['efi_minus_memtotal_kib'])
    if sum(terms.values()) != screen['android_gap_kib'] or TARGET - screen['memtotal_kib'] != sum(terms.values()):
        raise ValueError('Cannot reconcile Android gap')
    return dict(efi_low_above_template_kib=low_excess, efi_high_below_template_kib=high_gap,
                efi_general_kib=screen['efi_total_kib'], memtotal_kib=screen['memtotal_kib'],
                android_gap_kib=sum(terms.values()), gap_terms_kib=terms)


def compare_edges(layers, control, observed):
    rank_result = reconcile(layers, control)
    edge_result = reconcile(layers, observed, edges=True)
    reclaimed = {key: value - edge_result['gap_terms_kib'][key]
                 for key, value in rank_result['gap_terms_kib'].items()}
    delta_efi = observed['efi_total_kib'] - control['efi_total_kib']
    delta_linux = observed['memtotal_kib'] - control['memtotal_kib']
    if (delta_efi != KIB(BOUNDARIES) or reclaimed['kernel_boundaries'] != delta_efi or
            sum(reclaimed.values()) != delta_linux or delta_linux != observed['delta_rank_control_kib'] or
            observed['present_kib'] - control['present_kib'] != delta_efi):
        raise ValueError('Inconsistent comparison with the recorded rank baseline')
    return dict(edge_comparison=edge_result, reduction_by_term_kib=reclaimed,
                added_efi_kib=delta_efi, added_linux_kib=delta_linux)


def compare_workspace(layers, control, observed):
    previous = reconcile(layers, control, edges=True)
    current = reconcile(layers, observed, edges=True, workspace=True)
    changes = {k: value - current['gap_terms_kib'][k] for k, value in previous['gap_terms_kib'].items()}
    delta = observed['memtotal_kib'] - control['memtotal_kib']
    if (observed['efi_low_kib'] - control['efi_low_kib'] != KIB([SLOT]) or
            observed['efi_high_kib'] != control['efi_high_kib'] or
            observed['present_kib'] - control['present_kib'] != KIB([SLOT]) or
            changes['temporary_slots_less_net_low_excess'] != KIB([SLOT]) or
            sum(changes.values()) != delta or observed['delta_edge_control_kib'] != delta):
        raise ValueError('Workspace comparison does not match the recorded EDGE boot')
    return dict(slot_comparison=current, reduction_from_edge_by_term_kib=changes,
                added_efi_from_edge_kib=KIB([SLOT]), added_linux_from_edge_kib=delta)


def audit(capture, edge_screen=None, slot_screen=None):
    if slot_screen is not None and edge_screen is None:
        raise ValueError('A SLOT comparison needs the EDGE control')
    source = rank.verified_inputs(capture)
    raw = source['runtime.dtb']
    nodes = lk.parse_fdt(raw)
    _, free, owners = lk.lk_layout(nodes['/memory'])
    iomem = source['iomem.txt'].decode('ascii')
    log = source['ram-trace.txt'].decode('ascii')
    recovery = trace.phone_report(raw, iomem, log, source['meminfo.txt'].decode('ascii'))
    inventory = lk.inspect(raw, iomem, '\n'.join(trace.records(log).values()), replay=True, analyze_dynamic=True)
    counts, pending, layers = profile(nodes, recovery, inventory, free, owners)
    record = Path(__file__).resolve().parents[1] / 'evidence/linux-rank-cph2205-2026-12-15.txt'
    screen = check_phone_rank(record.read_text(encoding='ascii').splitlines())
    result = dict(scope='Cross-boot accounting, not a live map. No new range authorized.',
                  installed_kib=KIB([DRAM]), android_target_kib=TARGET,
                  recovery_partition_kib=counts, cumulative_exclusions=ceilings(counts),
                  outside_exclusions_kib=layers, historical_candidates_kib=pending,
                  rank_comparison=reconcile(layers, screen), added_kib=0)
    if edge_screen is not None:
        observed = check_phone_edge(edge_screen.read_text(encoding='ascii').splitlines())
        result.update(compare_edges(layers, screen, observed))
        if slot_screen is not None:
            buffers = lk.final_lk_owners(nodes, owners)
            if (lk.subtract([SLOT], [buffers['kernel_addr_mb']]) or
                    lk.intersect([SLOT], spans(recovery['placement_observations'].values()))):
                raise ValueError('Workspace outside the historical temporary slots')
            workspace = check_phone_slot(slot_screen.read_text(encoding='ascii').splitlines())
            result.update(compare_workspace(layers, observed, workspace))
        del result['added_kib']
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('--edge-screen', type=Path, help='compare a physical EDGE transcription with RANK')
    parser.add_argument('--slot-screen', type=Path, help='compare a physical SLOT transcription with EDGE')
    args = parser.parse_args()
    print(json.dumps(audit(args.capture, args.edge_screen, args.slot_screen), indent=2))
