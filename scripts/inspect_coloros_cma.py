#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Bound address-set overlap using CPH2205 ColorOS zones. Local filtered input only."""
import argparse
from datetime import datetime
import json
from pathlib import Path

import inspect_coloros_zones as zones
import inspect_lk_memory as lk
import inspect_ram_budget as b
import linux_map_types as types

EVIDENCE = zones.EVIDENCE
PUBLIC = EVIDENCE / 'coloros-cma-cph2205-2026-12-24.json'
SAMPLES = ('global_before', 'low', 'high', 'global_after')
PAGE = zones.PAGE_KIB


def snapshot(record, stable):
    """Do not treat the two /proc interfaces as one simultaneous snapshot."""
    if (record['normal'] is not True or record['usb_powered'] is not True or
            type(record['percent']) is not int or not 20 <= record['percent'] <= 100 or
            type(record['page_bytes']) is not int or record['page_bytes'] != PAGE * 1024):
        raise ValueError('Expected normal boot, valid battery and 4 KiB pages')

    def count(text):
        counts = zones.meminfo_counters(text)
        value = counts.pop('CmaFree')
        if counts != stable['meminfo_kib']:
            raise ValueError('Changed global memory counters')
        return value

    pages = zones.zone_counters(record['zoneinfo'])
    free = {name: pages[name].pop('nr_free_cma') * PAGE for name in zones.ZONES}
    if pages != stable['pages']:
        raise ValueError('Unexpected zone geometry')
    return dict(global_before=count(record['before']), low=free['DMA32'], high=free['Normal'],
                global_after=count(record['after']))


def capture(folder, stable):
    result = []
    last = None
    for i in (1, 2, 3):
        record = zones.load(folder / f'coloros-cma-{i:02d}.json')
        stamp = datetime.fromisoformat(record['time'])
        if stamp.tzinfo is None or (last is not None and stamp <= last):
            raise ValueError('Missing or unordered observation times')
        result.append(snapshot(record, stable))
        last = stamp
    return result


def overlap(region, span, present, managed):
    """Tight individual bounds for arbitrary sets with the reported cardinalities."""
    if (not 0 <= region <= span or not 0 <= managed <= present <= span or
            (region | span | present | managed) % PAGE):
        raise ValueError('Inconsistent region and zone size')
    return dict(region=region, present_min=max(0, region + present - span), present_max=min(region, present),
                managed_min=max(0, region + managed - span), managed_max=min(region, managed))


def geometry(report):
    """Project address sets, not their identities or permissions, across boots."""
    data = report['observations']['pages']
    low = zones.load(EVIDENCE / 'low-owners-2026-12-24.json')
    eight = b.spans(low['candidates'])
    band = [(0x80000000, 0xa0000000)]
    feature = zones.load(EVIDENCE / 'ssmr-features-2026-12-15.json')
    pool = b.spans([feature['observed_pool']])
    if (len(eight) != 8 or b.KIB(eight) != low['candidate_kib'] or b.KIB(eight) != 564800 or
            lk.subtract(eight, [(b.LOW[0], band[0][0])]) or pool != [b.rank.HIGH] or
            b.KIB(pool) != feature['shared_pool_kib'] or b.KIB(pool) != 409600):
        raise ValueError('Different historical region')
    types.geometry()
    if lk.intersect(types.SLOT + types.FIXED, eight + band + pool):
        raise ValueError('Overlap with plan or fixed reservations')

    def bound(name, ranges):
        z = data[name]
        lower = z['start_pfn'] * PAGE * 1024
        upper = lower + z['spanned'] * PAGE * 1024
        if lk.subtract(ranges, [(lower, upper)]) or lk.complete_pages(ranges) != lk.disjoint(ranges):
            raise ValueError('Region outside Android span, unaligned or duplicated')
        return overlap(b.KIB(ranges), z['spanned'] * PAGE, z['present'] * PAGE, z['managed'] * PAGE)

    remainder = lk.subtract([b.LOW], types.SLOT)
    result = dict(low_outside_slot_plan=bound('DMA32', remainder),
                  eight_lk_regions=bound('DMA32', eight),
                  largest_of_eight=bound('DMA32', [max(eight, key=lambda pair: pair[1] - pair[0])]),
                  sspm_band=bound('DMA32', band),
                  eight_and_band=bound('DMA32', eight + band),
                  high_ssmr_addresses=bound('Normal', pool))
    expected = report['conditional_ceiling_kib']['below_coloros_if_low_managed_unchanged']
    if result['high_ssmr_addresses']['managed_min'] != expected:
        raise ValueError('High address bound disagrees with zone arithmetic')
    return result


def derive(samples, report):
    if not isinstance(samples, list) or len(samples) != 3:
        raise ValueError('Expected three independent before-zone-after observations')
    total = report['observations']['meminfo_kib']['CmaTotal']
    for row in samples:
        zones.check_counts(row, SAMPLES)
        if any(n % PAGE or n > total for n in row.values()) or row['low'] + row['high'] > total:
            raise ValueError('Unaligned or excessive free count')
    return dict(scope='Filtered CPH2205 ColorOS F.72 reads. Geometry from matching zone counters. '
                      'Only zone starts and counters were collected, without probing individual pages.',
                cma_total_kib=total, free_kib=samples,
                low_positive_samples=sum(r['low'] > 0 for r in samples),
                high_positive_samples=sum(r['high'] > 0 for r in samples),
                global_changed_during_read=sum(r['global_before'] != r['global_after'] for r in samples),
                address_bounds_kib=geometry(report),
                limits='Separate address sets, not additive. No attribution of free pages to SSMR, '
                       'current DMA state, or permission to access a physical range.',
                added_kib=0)


def validate(record, report):
    calculated = derive(record['free_kib'], report)
    if json.dumps(record, sort_keys=True) != json.dumps(calculated, sort_keys=True):
        raise ValueError('Inconsistent CMA or interval report')
    return calculated


def main():
    p = argparse.ArgumentParser(description=__doc__)
    source = p.add_mutually_exclusive_group(required=True)
    source.add_argument('--samples', type=Path)
    source.add_argument('--verify', action='store_true')
    args = p.parse_args()
    try:
        report = zones.validate(zones.load(zones.PUBLIC))
        result = (validate(zones.load(PUBLIC), report) if args.verify else
                  derive(capture(args.samples, report['observations']), report))
    except (KeyError, TypeError, ValueError, OSError, IndexError) as e:
        p.exit(1, f'Invalid CMA or zone evidence ({type(e).__name__})\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
