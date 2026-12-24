# SPDX-License-Identifier: BSD-2-Clause
"""Decode 12 framebuffer lines. The CLI checks a transcribed CPH2205 control on stdin."""
import argparse
import json
import re
import sys

PATTERNS = (
    ('LINUX RAM ACCOUNTING KIB', ()),
    (r'EFI LOW (\d+) HIGH (\d+)', ('efi_low', 'efi_high')),
    (r'EFI TOTAL (\d+)', ('efi_total',)),
    (r'MEMTOTAL (\d+) CMA (\d+)', ('memtotal', 'cma')),
    (r'TAIL (\d+) REACH (\d+)', ('tail_efi', 'cma_reach_union')),
    (r'SSMR (\d+) SWIOTLB (\d+)', ('ssmr_reserved', 'swiotlb')),
    (r'SSPM FIXED (\d+) BAND (\d+)', ('sspm_fixed', 'sspm_band')),
    (r'PREFIX (\d+) SPLIT (\d+)', ('prefix_efi', 'split_efi')),
    (r'PRESENT (\d+)', ('present',)),
    (r'BOOT RESERVED (\d+)', ('boot_reserved',)),
    (r'FREED INITRD (\d+) INIT (\d+)', ('initrd_freed', 'init_freed')),
    ('RESET IN 60 SECONDS', ()),
)


def accounting(lines):
    """Report the signed residual even if the known releases do not explain it."""
    data = {}
    for (pattern, labels), line in zip(PATTERNS, lines, strict=True):
        if labels == ('efi_total',) and ' GAP ' in line:
            pattern, labels = r'EFI TOTAL (\d+) GAP (\d+)', ('efi_total', 'high_gap')
        if labels == ('present',) and 'high_gap' in data:
            pattern, labels = r'PRESENT (\d+) HELD (\d+)', ('present', 'high_held')
        match = re.fullmatch(pattern, line, re.ASCII)
        if not match:
            raise ValueError(f'Unexpected Linux accounting row: {line!r}')
        for name, value in zip(labels, match.groups(), strict=True):
            data[name] = int(value)
    present, total, efi = data['present'], data['memtotal'], data['efi_total']
    reserved, pool = data['boot_reserved'], data['swiotlb']
    freed = data['initrd_freed'] + data['init_freed']
    if (any(value % 4 or value > present for value in data.values()) or
            data.get('high_gap', 0) + data.get('high_held', 0) > 98304 or
            data.get('high_gap', 0) > data['efi_high'] or
            data['efi_low'] + data['efi_high'] != efi or not 0 < data['cma'] <= total <= efi or
            not 0 < pool <= reserved - freed or not min(data['initrd_freed'], data['init_freed']) or
            reserved + data['cma'] >= present or data['sspm_fixed'] > 1024 or data['sspm_band'] > 524288 or
            data['split_efi'] > min(322372, data['sspm_band']) or data['prefix_efi'] > 182400 or
            data['tail_efi'] > 317440 or data['cma_reach_union'] > 317440 or
            data['tail_efi'] + data['prefix_efi'] + data['split_efi'] > data['efi_low']):
        raise ValueError(f'Inconsistent Linux accounting counters: {data}')
    # Boot "reserved" excludes CMA. Do not add CMA again or treat the pool
    # and kernel sections as reservations separate from the reported total.
    data.update(present_minus_efi=present - efi, efi_minus_memtotal=efi - total,
                residual=total - (present - reserved + freed))
    return {name + '_kib': value for name, value in data.items()}


def rank_accounting(lines):
    """Decode the rank lab. Preserve missing coverage separately from classified EFI types."""
    if len(lines) != 12 or any(len(row) > 30 for row in lines):
        raise ValueError('Expected twelve rank rows of at most thirty columns')

    def row(index, pattern):
        match = re.fullmatch(pattern, lines[index], re.ASCII)
        if not match:
            raise ValueError(f'Unexpected rank row: {lines[index]!r}')
        return match.groups()

    other, count = map(int, row(0, r'LINUX RANK KIB X (\d+) N (\d+)'))
    fixed, band, prefix, split = row(6, r'F (\d+) B (\d+) P (\d+) S (\d+)')
    rank, held = map(int, row(7, r'RANK (\d+) HOLD (\d+)'))
    reserved, initrd, init = row(9, r'BOOT (\d+) RD (\d+) INIT (\d+)')
    kind, flags = row(10, r'TYPE (\d+) ATTR ([0-9A-F]{16})')
    kind, flags = int(kind), int(flags, 16)
    row(2, r'EFI TOTAL \d+ GAP \d+')
    normal = ['LINUX RAM ACCOUNTING KIB', *lines[1:6], f'SSPM FIXED {fixed} BAND {band}',
              f'PREFIX {prefix} SPLIT {split}', lines[8], f'BOOT RESERVED {reserved}',
              f'FREED INITRD {initrd} INIT {init}', lines[11]]
    data = accounting(normal)
    absent = 98304 - data['high_gap_kib'] - data['high_held_kib'] - other
    # Mixed descriptors are flagged as 255. Otherwise their common EFI
    # type and full printed attributes must match the negative filters.
    if (absent < 0 or other % 4 or bool(count) != bool(other) or count > other // 4 or
            (not count and (kind or flags)) or (kind > 15 and not (kind == 255 and count >= 2)) or
            (count and kind == 0 and not flags >> 63) or
            (kind in (1, 2, 3, 4, 7) and flags & 8 and not flags & ((1 << 63) | 0x48000)) or
            rank % 4 or held % 4 or rank + held > 262144 or
            rank + data['tail_efi_kib'] + data['prefix_efi_kib'] + data['split_efi_kib'] > data['efi_low_kib']):
        raise ValueError('Inconsistent interval, descriptor type, attributes or coverage in rank report')
    data.update(high_other_kib=other, high_other_count=count, high_other_type=kind,
                high_other_attributes=f'0x{flags:016x}', high_absent_kib=absent,
                rank_efi_kib=rank, rank_held_kib=held, rank_unclassified_kib=262144 - rank - held)
    return data


def edge_accounting(lines):
    """Check two independent edge lengths, the DRAMC page type and ACPI reclaim."""
    if len(lines) != 12 or any(len(row) > 30 for row in lines):
        raise ValueError('Expected twelve edge rows of at most thirty columns')
    tail = re.fullmatch(r'(TAIL \d+ REACH \d+) D (\d+)', lines[4], re.ASCII)
    fixed = re.fullmatch(r'(F \d+ B \d+ P \d+ S \d+) A (\d+)', lines[6], re.ASCII)
    rank = re.fullmatch(r'(RANK \d+ HOLD \d+) L (\d+)', lines[7], re.ASCII)
    present = re.fullmatch(r'(PRESENT \d+ HELD \d+) H (\d+)', lines[8], re.ASCII)
    if not tail or not fixed or not rank or not present or not lines[0].startswith('LINUX EDGE KIB '):
        raise ValueError('Missing edge identity, counts or final page type')
    normalized = list(lines)
    normalized[0] = lines[0].replace('LINUX EDGE KIB ', 'LINUX RANK KIB ', 1)
    normalized[4] = tail[1]
    normalized[6:9] = fixed[1], rank[1], present[1]
    data = rank_accounting(normalized)
    dramc, acpi, low, high = map(int, (tail[2], fixed[2], rank[2], present[2]))
    low_seen = sum(data[k + '_kib'] for k in ('rank_efi', 'tail_efi', 'prefix_efi', 'split_efi'))
    if (dramc not in (0, 8) or low % 4 or high % 4 or acpi % 4 or low > 40 or high + acpi > 16108 or
            low + low_seen > data['efi_low_kib'] or high + data['high_gap_kib'] > data['efi_high_kib']):
        raise ValueError('Inconsistent edge coverage or unsafe final page')
    return dict(data, edge_low_kib=low, edge_high_kib=high, edge_acpi_kib=acpi, dramc_type=dramc)


def slot_accounting(lines):
    """Track only general-purpose memory in the dedicated image workspace."""
    if len(lines) != 12 or len(lines[0]) > 30:
        raise ValueError('Expected a twelve-row slot screen')
    match = re.fullmatch(r'LINUX SLOT KIB X (\d+) N (\d+) K (\d+)', lines[0], re.ASCII)
    if not match:
        raise ValueError('Missing kernel slot counter')
    data = edge_accounting([f'LINUX EDGE KIB X {match[1]} N {match[2]}', *lines[1:]])
    slot = int(match[3])
    counted = sum(data[key + '_kib'] for key in ('tail_efi', 'rank_efi', 'edge_low', 'prefix_efi', 'split_efi'))
    if slot % 4 or slot > 36864 or counted + slot > data['efi_low_kib']:
        raise ValueError('Inconsistent kernel slot contribution')
    return dict(data, slot_kib=slot)


def check_phone_edge(lines):
    """Require both edges and a physically reserved DRAMC page in the final EFI map."""
    return _check_board_edges(edge_accounting(lines), 0)


def check_phone_slot(lines):
    """Require the exact kernel workspace on top of the measured EDGE profile."""
    data = slot_accounting(lines)
    if data['slot_kib'] != 36864:
        raise ValueError('Incomplete CPH2205 kernel slot')
    return _check_board_edges(data, data['slot_kib'])


def _check_board_edges(data, slot):
    expected = dict(ssmr_reserved_kib=409600, sspm_fixed_kib=1024, sspm_band_kib=0, tail_efi_kib=317440,
                    cma_reach_union_kib=0, prefix_efi_kib=0, split_efi_kib=0, rank_efi_kib=262144,
                    rank_held_kib=0, high_absent_kib=0, high_held_kib=0, cma_kib=65536, swiotlb_kib=65536,
                    edge_low_kib=40, dramc_type=0, residual_kib=0, efi_low_kib=1449920 + 40 + slot,
                    efi_high_kib=2717892 + 16108, present_kib=4307356 + 16148 + slot)
    if (any(data[k] != v for k, v in expected.items()) or
            data['edge_high_kib'] + data['edge_acpi_kib'] != 16108 or
            data['high_other_kib'] + data['edge_acpi_kib'] != 8 or
            (data['high_other_kib'] and (data['high_other_type'] != 9 or data['high_other_count'] != 1 or
                                          data['high_other_attributes'] != '0x0000000000000009'))):
        raise ValueError(f'Unexpected CPH2205 edge map: {data}')
    data['android_gap_kib'] = 5746096 - data['memtotal_kib']
    if slot:
        data['delta_edge_control_kib'] = data['memtotal_kib'] - 3987460
        data['delta_efi_low_kib'] = data['efi_low_kib'] - 1449960
        data['delta_efi_high_kib'] = data['efi_high_kib'] - 2734000
        if not 0 < data['delta_edge_control_kib'] <= slot:
            raise ValueError('Unexpected gain over edge control')
    else:
        data['delta_rank_control_kib'] = data['memtotal_kib'] - 3971340
        data['delta_efi_low_kib'] = data['efi_low_kib'] - 1449920
        data['delta_efi_high_kib'] = data['efi_high_kib'] - 2717892
        if not 0 < data['delta_rank_control_kib'] <= 16148:
            raise ValueError('Unexpected gain over rank control')
    return data


def prefix_accounting(lines):
    """Keep rank accounting and count all EFI descriptors inside the mandatory gaps."""
    if len(lines) != 12 or any(len(line) > 30 for line in lines):
        raise ValueError('Expected twelve prefix rows of at most thirty columns')
    match = re.fullmatch(r'(RANK \d+ HOLD \d+) G (\d+)', lines[7], re.ASCII)
    if not match or not lines[0].startswith('LINUX PREFIX KIB '):
        raise ValueError('Missing prefix identity or fence count')
    coverage = int(match[2])
    if coverage > 14208 or coverage % 4:
        raise ValueError('Unexpected fence descriptor coverage')
    normalized = list(lines)
    normalized[0] = lines[0].replace('LINUX PREFIX KIB ', 'LINUX RANK KIB ', 1)
    normalized[7] = match[1]
    return dict(rank_accounting(normalized), fence_coverage_kib=coverage)


def check_phone_prefix(lines):
    """Require a complete extension relative to the physical rank run."""
    data = prefix_accounting(lines)
    expected = dict(ssmr_reserved_kib=409600, sspm_fixed_kib=1024, sspm_band_kib=0, tail_efi_kib=317440,
                    cma_reach_union_kib=0, prefix_efi_kib=182400, split_efi_kib=0, rank_efi_kib=262144,
                    rank_held_kib=0, high_absent_kib=0, high_held_kib=0, cma_kib=65536, swiotlb_kib=65536,
                    fence_coverage_kib=0, residual_kib=0, efi_low_kib=1449920 + 182400,
                    efi_high_kib=2717892, present_kib=4307356 + 182400)
    if (any(data[k] != v for k, v in expected.items()) or
            data['high_gap_kib'] not in (98304, 98296) or
            (data['high_other_kib'] and (data['high_other_type'] != 9 or data['high_other_count'] != 1 or
                                          data['high_other_attributes'] != '0x0000000000000009'))):
        raise ValueError(f'Unexpected CPH2205 prefix map: {data}')
    data['delta_rank_control_kib'] = data['memtotal_kib'] - 3971340
    data['delta_efi_low_kib'] = data['efi_low_kib'] - 1449920
    data['delta_efi_high_kib'] = data['efi_high_kib'] - 2717892
    data['android_gap_kib'] = 5746096 - data['memtotal_kib']
    if not 0 < data['delta_rank_control_kib'] <= 182400:
        raise ValueError('Unexpected gain over rank control')
    return data


def check_phone_rank(lines):
    """Compare an actual rank run with the separate measured high control."""
    data = rank_accounting(lines)
    expected = dict(ssmr_reserved_kib=409600, sspm_fixed_kib=1024, sspm_band_kib=0, tail_efi_kib=317440,
                    cma_reach_union_kib=0, prefix_efi_kib=0, split_efi_kib=0, rank_efi_kib=262144,
                    rank_held_kib=0, high_absent_kib=0, high_held_kib=0, cma_kib=65536, swiotlb_kib=65536)
    if (any(data[k] != v for k, v in expected.items()) or
            data['efi_low_kib'] != 1187776 + 262144 or data['efi_high_kib'] != 2717892 or
            data['present_kib'] != 4045212 + 262144 or data['high_gap_kib'] not in (98304, 98296)):
        raise ValueError(f'Unexpected CPH2205 rank map: {data}')
    data['delta_high_control_kib'] = data['memtotal_kib'] - 3713804
    data['delta_efi_low_kib'] = data['efi_low_kib'] - 1187776
    data['delta_efi_high_kib'] = data['efi_high_kib'] - 2717892
    data['android_gap_kib'] = 5746096 - data['memtotal_kib']
    return data


def check_phone_control(lines, *, high=False, observe_high=False):
    """Check one explicit CPH2205 profile. This cannot establish the origin of a report."""
    if high and observe_high:
        raise ValueError('Select one high profile')
    data = accounting(lines)
    # Observation only. Do not silently weaken the complete coverage test:
    # the Linux EFI stub can make allocations after the last BDS map check.
    if observe_high:
        if (not 0 < data.get('high_gap_kib', 0) <= 98304 or
                data['efi_high_kib'] != 2619588 + 98304 or data['efi_low_kib'] != 1187776 or
                data['present_kib'] != 3946908 + 98304):
            raise ValueError(f'Unexpected high observation totals: {data}')
    expected = dict(ssmr_reserved_kib=409600, sspm_fixed_kib=1024, sspm_band_kib=0,
                    tail_efi_kib=317440, cma_reach_union_kib=0, prefix_efi_kib=0, split_efi_kib=0)
    # Each side of 4 GiB contains at most 3 GiB on this board. The fixed
    # reservation and absent band are below it and SSMR is above it.
    if (any(data[k] != v for k, v in expected.items()) or
            (not observe_high and data.get('high_gap_kib', 0) != (98304 if high else 0)) or
            data.get('high_held_kib', 0) or
            not 0 < data['efi_high_kib'] <= (3072 - 400) * 1024 or
            data['efi_low_kib'] > (3072 - 512 - 1) * 1024 or data['present_kib'] > 6144 * 1024):
        raise ValueError(f'Unexpected CPH2205 control map: {data}')
    if (high or observe_high) and (
            not 2619588 < data['efi_high_kib'] <= 2621712 + 98304 or
            data['cma_kib'] != 65536 or data['swiotlb_kib'] != 65536):
        raise ValueError(f'Unexpected high lab coverage or allocation profile: {data}')
    if high or observe_high:
        data['high_unclassified_kib'] = 98304 - data['high_gap_kib'] - data['high_held_kib']
        data['delta_boot_reserved_kib'] = data['boot_reserved_kib'] - 332632
    data['delta_previous_tails_kib'] = data['memtotal_kib'] - 3617740
    data['delta_efi_high_kib'] = data['efi_high_kib'] - 2619588
    data['delta_efi_low_kib'] = data['efi_low_kib'] - 1187776
    data['android_gap_kib'] = 5746096 - data['memtotal_kib']
    return data


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--high', action='store_true', help='require the entire 96 MiB high extension')
    mode.add_argument('--observe-high', action='store_true',
                      help='compare measured high totals and report unclassified coverage without certifying it')
    mode.add_argument('--slot', action='store_true', help='check the kernel workspace against the edge lab')
    mode.add_argument('--edge', action='store_true', help='check the two LK edges against the rank lab')
    mode.add_argument('--prefix', action='store_true', help='check 30 guarded intervals against the rank lab')
    mode.add_argument('--rank', action='store_true', help='check the full second-rank window against the high lab')
    args = parser.parse_args()
    try:
        lines = sys.stdin.read().splitlines()
        counters = (check_phone_slot(lines) if args.slot else check_phone_edge(lines) if args.edge else
                    check_phone_prefix(lines) if args.prefix else
                    check_phone_rank(lines) if args.rank else
                    check_phone_control(lines, high=args.high, observe_high=args.observe_high))
    except ValueError as exc:
        raise SystemExit(str(exc)) from exc
    print(json.dumps(counters, indent=2))
    if counters['residual_kib']:
        raise SystemExit('Unexplained memory difference. Review the original boot log.')
