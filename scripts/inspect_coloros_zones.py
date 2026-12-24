#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Reconcile filtered CPH2205 zoneinfo with meminfo and two other boot modes.

Read files only. Never promote a PFN to usable RAM from per-zone counts.
"""
import argparse
from datetime import datetime
import json
from pathlib import Path
import re

import inspect_ram_budget as b
import linux_map_types as types


EVIDENCE = Path(__file__).resolve().parents[1] / 'evidence'
RECOVERY = EVIDENCE / 'linux-recovery-ram-cph2205-2026-12-15.json'
SLOT = EVIDENCE / 'linux-slot-cph2205-2026-12-24.txt'
PUBLIC = EVIDENCE / 'coloros-zones-cph2205-2026-12-24.json'
ZONES = {'DMA32': b.LOW, 'Normal': b.HIGH}
PAGE_KIB = 4
INSTALLED = b.KIB([b.DRAM])
DECIMAL = r'(0|[1-9][0-9]{0,8})'
ZONE_FIELDS = ['spanned', 'present', 'managed']
FULL_FIELDS = ZONE_FIELDS + ['start_pfn']
MEM_FIELDS = {'MemTotal', 'HardwareCorrupted', 'CmaTotal', 'CmaFree'}


def unique(pairs):
    obj = dict(pairs)
    if len(obj) != len(pairs):
        raise ValueError('Duplicate input field')
    return obj


def load(path):
    return json.loads(path.read_text(encoding='utf-8-sig'), object_pairs_hook=unique)


def zone_counters(text):
    """Parse filtered per-zone rows in pages, including the instantaneous free CMA count."""
    zones = {}
    current = None
    for line in text.splitlines():
        header = re.fullmatch(r'Node 0, zone\s+(DMA32|Normal|Movable)', line, re.ASCII)
        if header:
            current = header[1]
            if current in zones:
                raise ValueError('Repeated zone')
            zones[current] = {}
            continue
        row = re.fullmatch(r'\s+(spanned|present|managed|nr_free_cma|start_pfn:)\s+' + DECIMAL,
                           line, re.ASCII)
        if not row or current is None:
            raise ValueError('Unexpected zone row')
        key = row[1].rstrip(':')
        if key in zones[current]:
            raise ValueError('Repeated page counter')
        zones[current][key] = int(row[2])
    if set(zones) != set(ZONES) | {'Movable'}:
        raise ValueError('Unexpected zones')
    for name in ZONES:
        z = zones[name]
        if set(z) != set(FULL_FIELDS) | {'nr_free_cma'} or z['nr_free_cma'] > z['managed']:
            raise ValueError('Incomplete zone or invalid free count')
    return zones


def parse_zones(text):
    zones = zone_counters(text)
    for name in ZONES:
        del zones[name]['nr_free_cma']
    return zones


def meminfo_counters(text):
    counters = {}
    for line in text.splitlines():
        match = re.fullmatch(r'(MemTotal|HardwareCorrupted|CmaTotal|CmaFree|SwapTotal):\s+' +
                             DECIMAL + r' kB', line, re.ASCII)
        if not match or match[1] in counters:
            raise ValueError('Ambiguous meminfo line')
        counters[match[1]] = int(match[2])
    if not MEM_FIELDS <= counters.keys() or counters['CmaFree'] > counters['CmaTotal']:
        raise ValueError('Incomplete meminfo or invalid CMA')
    # Swap does not describe DRAM.
    return {k: counters[k] for k in sorted(MEM_FIELDS)}


def parse_meminfo(text):
    counters = meminfo_counters(text)
    del counters['CmaFree']
    return counters


def check_counts(d, fields):
    if (not isinstance(d, dict) or set(d) != set(fields) or
            any(type(v) is not int or not 0 <= v <= INSTALLED for v in d.values())):
        raise ValueError('Invalid aggregate counter set')


def observe(folder):
    """Keep only counters common to all three reads. The last also checked the mode and page size."""
    readings = []
    previous = None
    for index in range(1, 4):
        raw = load(folder / f'coloros-memory-{index:02d}.json')
        stamp = datetime.fromisoformat(raw['time'])
        if stamp.tzinfo is None or (previous and stamp <= previous):
            raise ValueError('Reads must be ordered and distinct')
        previous = stamp
        if not raw['battery'] or not all(
                type(s['percent']) in (int, float) and 20 <= s['percent'] <= 100 and s['usb_powered'] is True
                for s in raw['battery']):
            raise ValueError('Missing USB or battery check')
        if (index == 3 or {'normal', 'page_bytes'} & raw.keys()) and (
                raw.get('normal') is not True or type(raw.get('page_bytes')) is not int or
                raw['page_bytes'] != PAGE_KIB * 1024):
            raise ValueError('Missing or conflicting ColorOS mode or page size')
        readings.append(dict(meminfo_kib=parse_meminfo(raw['meminfo']), pages=parse_zones(raw['zoneinfo'])))
    if not all(reading == readings[0] for reading in readings):
        raise ValueError('Zone geometry or stable meminfo counters changed')
    return dict(reads=len(readings), page_bytes=PAGE_KIB * 1024, **readings[0])


def summary(present, managed):
    if not 0 < managed <= present <= INSTALLED or (present | managed) % PAGE_KIB:
        raise ValueError('Present/managed mismatch')
    return dict(outside_present_kib=INSTALLED - present, present_kib=present,
                present_not_managed_kib=present - managed, memtotal_kib=managed)


def coloros(samples):
    check_counts({k: v for k, v in samples.items() if k not in ('pages', 'meminfo_kib')},
                 ['reads', 'page_bytes'])
    mem, zones = samples['meminfo_kib'], samples['pages']
    check_counts(mem, MEM_FIELDS - {'CmaFree'})
    if (samples['reads'] != 3 or samples['page_bytes'] != 4096 or mem['HardwareCorrupted'] or
            not 409600 == mem['CmaTotal'] <= mem['MemTotal'] or set(zones) != set(ZONES) | {'Movable'}):
        raise ValueError('Unexpected CPH2205 profile')
    check_counts(zones['Movable'], ZONE_FIELDS)
    if any(zones['Movable'].values()):
        raise ValueError('Expected an empty Movable zone')
    result = {}
    for name, region in ZONES.items():
        z = zones[name]
        check_counts(z, FULL_FIELDS)
        span = b.KIB([region])
        beyond = span - z['spanned'] * PAGE_KIB
        if (z['start_pfn'] * samples['page_bytes'] != region[0] or
                beyond != (0 if name == 'DMA32' else PAGE_KIB) or
                not 0 < z['managed'] <= z['present'] <= z['spanned'] or
                (name == 'Normal' and z['spanned'] != z['present'])):
            raise ValueError('Zone bounds, holes or PFN counts disagree')
        result[name] = dict(installed=span, outside_span=beyond,
                            holes_in_span=(z['spanned'] - z['present']) * PAGE_KIB,
                            present=z['present'] * PAGE_KIB,
                            present_not_managed=(z['present'] - z['managed']) * PAGE_KIB,
                            managed=z['managed'] * PAGE_KIB)
    if sum(z['managed'] for z in result.values()) != mem['MemTotal']:
        raise ValueError('Managed page sum does not match MemTotal')
    return dict(zones_kib=result, **summary(sum(z['present'] for z in result.values()), mem['MemTotal']))


def recovery(capture=None):
    r = load(RECOVERY)
    boot = r['boot']
    if (boot['installed_kib'] != INSTALLED or boot['present_kib'] + boot['removed_kib'] != INSTALLED or
            boot['predicted_memtotal_kib'] != r['MemTotal'] or boot['residual_kib'] or
            boot['present_kib'] - boot['reserved_at_boot_kib'] + boot['init_section_kib'] +
            boot['initrd_whole_pages_kib'] != r['MemTotal'] or r['high']['last_fixed_page_kib'] != 4):
        raise ValueError('Bad recovery reference')
    low = boot['present_kib'] - (b.KIB([b.HIGH]) - 4)
    if capture is not None:
        src = b.rank.verified_inputs(capture)
        raw = src['runtime.dtb']
        types.check_layout(raw)
        io = src['iomem.txt'].decode('ascii')
        if b.trace.phone_report(raw, io, src['ram-trace.txt'].decode('ascii'),
                                src['meminfo.txt'].decode('ascii')) != r:
            raise ValueError('Different recovery trace')
        parents = b.lk.disjoint([s for nested, kind, s in b.lk.iomem_entries(io)
                                 if not nested and kind == 'System RAM'])
        if (b.KIB(b.lk.intersect(parents, [b.LOW])) != low or
                b.lk.subtract([b.HIGH], parents) != [(b.HIGH[1] - 4096, b.HIGH[1])]):
            raise ValueError('Unexpected high recovery exclusion')
    return dict(low_present_kib=low, high_present_kib=boot['present_kib'] - low,
                **summary(boot['present_kib'], r['MemTotal']))


def delta(higher, lower):
    more = higher['present_kib'] - lower['present_kib']
    retained = lower['present_not_managed_kib'] - higher['present_not_managed_kib']
    diff = higher['memtotal_kib'] - lower['memtotal_kib']
    if more + retained != diff:
        raise ValueError('Cross-boot residual')
    return dict(present_delta=more, fewer_present_not_managed=retained, memtotal_delta=diff)


def report(samples, capture=None):
    android = coloros(samples)
    low, high = (android['zones_kib'][k] for k in ZONES)
    stock = recovery(capture)
    screen = b.check_phone_slot(SLOT.read_text(encoding='ascii').splitlines())
    linux = summary(screen['present_kib'], screen['memtotal_kib'])
    newer = android['memtotal_kib']
    rec = delta(stock, android)
    rec.update(low_present_delta=stock['low_present_kib'] - low['present'],
               high_present_delta=stock['high_present_kib'] - high['present'])
    vs = delta(android, linux)
    vs.update(low_managed_minus_efi=low['managed'] - screen['efi_low_kib'],
              high_managed_minus_efi=high['managed'] - screen['efi_high_kib'],
              efi_minus_memtotal=screen['efi_total_kib'] - linux['memtotal_kib'])
    if (rec['low_present_delta'] + rec['high_present_delta'] != rec['present_delta'] or
            vs['low_managed_minus_efi'] + vs['high_managed_minus_efi'] +
            vs['efi_minus_memtotal'] != vs['memtotal_delta']):
        raise ValueError('Low/high comparison mismatch')
    # A bound, not a prediction. Grant every page other than the two
    # high exclusions, even pages Linux or the firmware would normally keep.
    high_bound = b.KIB([b.HIGH]) - b.KIB([b.rank.HIGH]) - PAGE_KIB
    if high_bound != types.HIGH or screen['ssmr_reserved_kib'] != b.KIB([b.rank.HIGH]):
        raise ValueError('Inconsistent upper bound')
    bound = high_bound + low['present']
    return dict(scope='CPH2205 ColorOS F.72. Three reads during one normal boot. Separate recovery and SLOT boots.',
                observations=samples, coloros=android, recovery=stock, slot=linux,
                project_reference_kib=b.TARGET, coloros_minus_reference_kib=newer - b.TARGET,
                reference_minus_slot_kib=b.TARGET - linux['memtotal_kib'],
                recovery_minus_coloros_kib=rec, coloros_minus_slot_kib=vs,
                conditional_ceiling_kib=dict(high_without_ssmr_and_final_page=high_bound,
                                              plus_coloros_low_present=bound,
                                              below_reference=b.TARGET - bound,
                                              below_coloros=newer - bound,
                                              below_coloros_if_low_managed_unchanged=newer - low['managed'] - high_bound),
                limits='Zone counts do not locate holes, CMA, modem or DMA buffers. No new pages admitted.',
                added_kib=0)


def validate(record):
    result = report(record['observations'])
    if json.dumps(record, sort_keys=True) != json.dumps(result, sort_keys=True):
        raise ValueError('Inconsistent public record')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--verify', action='store_true', help='Recompute from public aggregate counts')
    source.add_argument('--samples', type=Path, help='Private directory containing the three filtered observations')
    parser.add_argument('--recovery', type=Path, help='Private stock recovery trace to recheck both zones')
    args = parser.parse_args()
    if args.verify:
        if args.recovery:
            parser.error('Use --samples with --recovery')
        print(json.dumps(validate(load(PUBLIC)), indent=2))
    else:
        if not args.recovery:
            parser.error('--samples requires --recovery')
        print(json.dumps(report(observe(args.samples), args.recovery), indent=2))
