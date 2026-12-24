#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Boot the removable-media files via the AAVMF Shell, read Linux fb0 and check reset."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from test_ram_handoff_qemu import read_guest_report
from linux_ram_accounting import accounting, edge_accounting, prefix_accounting, rank_accounting, slot_accounting

ROOT = Path(__file__).resolve().parents[1]
SPLIT_KIB = {'withheld': 0, 'pilot': 143304, 'full': 322372}
PREFIX_KIB = {'control': 0, 'expanded': 182400, 'combined': 182400 + 322372}
RANK_KIB = {'rank-withheld': 0, 'rank-half': 131072, 'rank-full': 262144}
SLOT_KIB = {'slot-withheld': 0, 'slot-code': 24576, 'slot-full': 36864}
EDGES_KIB = {'edges-withheld': 0, 'edges-high': 16108, 'edges-both': 16148}
GUARDED_KIB = {'guard-control': 0, 'guard-half': 91200, 'guard-full': 182400}
HIGH_KIB = {'high-withheld': 0, 'high-half': 49152, 'high-full': 98304}


def build_reservation_fixture(work, size_mib, executable, fence_candidates=False, reserve_first_tail=False,
                              split_band=False, prefixes=False, high_gap=False, rank=False, cma_loader=False, guarded=False,
                              edges=False, slot=False):
    headers = Path(os.environ.get('EDK2_HEADERS', ROOT / 'third_party/edk2')) / 'MdePkg/Include'
    obj = work / 'reserve.obj'
    subprocess.run(['clang', '--target=aarch64-w64-windows-gnu', '-std=gnu11', '-ffreestanding',
                    '-fno-stack-protector', '-mgeneral-regs-only', '-fshort-wchar', '-O2',
                    '-Wall', '-Wextra', '-Werror', f'-DTEST_RESERVE_MIB={size_mib}',
                    f'-DTEST_FENCE_CANDIDATES={int(fence_candidates)}',
                    f'-DTEST_RESERVE_FIRST_TAIL={int(reserve_first_tail)}',
                    f'-DTEST_SPLIT_BAND={int(split_band)}', f'-DTEST_PREFIX_MIB={int(prefixes)}',
                    f'-DTEST_HIGH_GAP={int(high_gap or rank)}', f'-DTEST_RANK={int(rank)}',
                    f'-DTEST_RANK_EDGES={int(edges or slot)}', f'-DTEST_KERNEL_SLOT={int(slot)}',
                    f'-DTEST_CMA_LOADER={int(cma_loader)}', f'-DTEST_RANK_PREFIXES={int(guarded)}',
                    '-I', str(headers), '-I', str(headers / 'AArch64'),
                    '-I', str(ROOT / 'OppoReno5LitePkg/Include'), '-c',
                    str(ROOT / 'scripts/qemu-hardware/ssmr-reservation.c'), '-o', str(obj)], check=True)
    subprocess.run(['lld-link', '/machine:arm64', '/entry:ReserveMain', '/subsystem:efi_application',
                    '/nodefaultlib', '/timestamp:0', f'/out:{executable}', str(obj)], check=True)


def check_candidate_counts(memory, projection, fence_candidates, reserve_first_tail):
    # virt RAM starts at 1024 MiB. Only bytes past its end lack descriptors.
    ram_end_mib = 1024 + memory
    tail_ends_mib = range(0xa10, 0xbf1, 16)
    absent_mib = sum(min(10, max(0, end - ram_end_mib)) for end in tail_ends_mib)
    if 'tail_efi_kib' in projection:
        available = (31 * 10 - absent_mib - (10 if reserve_first_tail else 0)) * 1024
        # In smaller guests the firmware's own allocations near the end of
        # RAM can fall inside the candidates. At >= 3 GiB all 31 are clear.
        actual = projection['tail_efi_kib']
        if actual % 4 or not 0 <= actual <= available or (memory >= 3072 and actual != available):
            raise ValueError(f'Unexpected tail EFI memory (limit {available} KiB): {projection}')
    elif projection['candidate_absent_kib'] != absent_mib * 1024:
        raise ValueError(f'Expected {absent_mib} MiB without descriptors: {projection}')

    # Even after projecting a tail, its block needs the preceding 6 MiB.
    possible = sum(end - 10 <= ram_end_mib for end in tail_ends_mib)
    reached, remainder = divmod(projection['cma_reach_union_kib'], 10 * 1024)
    if remainder or reached > possible:
        raise ValueError(f'Reach exceeds the candidate geometry: {projection}')
    if fence_candidates or (reserve_first_tail and memory <= 1536 + 25 * 16):
        # The first reserved block rules out lower placements. In the small
        # guest, the remaining RAM ends before 25 further blocks are complete.
        expected = 0
    elif memory >= 3072:
        expected = 30 if reserve_first_tail else 31
    else:
        return  # AAVMF reservations near the end of RAM can split shorter runs.
    if reached != expected:
        raise ValueError(f'Expected {expected} reachable tails: {projection}')


def measure(media, memory, firmware, reserve_mib=None, fence_candidates=False, reserve_first_tail=False,
            tails=False, split_band=None, *, high_media=False, edge_media=False, types_media=False, smp=2):
    if smp not in (2, 8):
        raise ValueError('Use a 2 or 8 CPU guest')
    guarded = split_band in GUARDED_KIB
    edges = split_band in EDGES_KIB
    slot = split_band in SLOT_KIB
    rank = guarded or edges or slot or split_band in RANK_KIB
    high_gap = split_band in HIGH_KIB
    if types_media and (not slot or memory not in (6400, 7168)):
        raise ValueError('TYPES needs the SLOT fixture with 6400 or 7168 MiB')
    if edge_media and not edges:
        raise ValueError('Dedicated EDGE media require the boundary comparison')
    if high_media and not high_gap:
        raise ValueError('Dedicated HIGH media require the high interval comparison')
    prefixes = rank or high_gap or split_band in PREFIX_KIB
    layouts = (SLOT_KIB if slot else EDGES_KIB if edges else GUARDED_KIB if guarded else
               RANK_KIB if rank else HIGH_KIB if high_gap else
               PREFIX_KIB if prefixes else SPLIT_KIB)
    if split_band is not None and memory < 6144:
        raise ValueError('Split band needs at least 6144 MiB for the high SSMR reservation and firmware')
    if split_band is not None and (split_band not in layouts or not tails or reserve_mib != 400 or
                                   not fence_candidates or reserve_first_tail):
        raise ValueError('Split band requires --tails --reserve-ssmr-mib 400 --fence-candidates only')
    if reserve_mib is not None and not 0 <= reserve_mib <= 400:
        raise ValueError('SSMR fixture size must be between 0 and 400 MiB')
    if fence_candidates and not reserve_mib:
        raise ValueError('Select a positive high reservation for the fenced fixture')
    if reserve_first_tail and memory < 1552:
        raise ValueError('The first candidate tail must fit in the guest RAM')
    header = (ROOT / 'OppoReno5LitePkg/Include/OppoLinuxRamBoot.h').read_text()

    def setting(name):
        return json.loads(re.search(r'^#define ' + name + r' L(".*")$', header, re.M)[1])

    with tempfile.TemporaryDirectory(prefix='linux-ram-') as tmp:
        work = Path(tmp)
        esp = work / 'esp'
        folder = Path('EFI/OPPO') / ('SLOT' if slot else 'EDGE' if edge_media else 'PREFIX' if guarded else
                                    'RANK' if rank else 'HIGH' if high_media else
                                    'TAILS' if tails else 'RAMLAB')
        dest = esp / folder
        dest.mkdir(parents=True)
        for filename in ('LINUX.EFI', 'INITRD.GZ'):
            shutil.copyfile(media / folder / filename, dest / filename)
        profile = ('OPPO_LINUX_SLOT' if slot else 'OPPO_LINUX_EDGE' if edge_media else
                   'OPPO_LINUX_PREFIX' if guarded else 'OPPO_LINUX_RANK' if rank else
                   'OPPO_LINUX_HIGH' if high_media else
                   'OPPO_LINUX_TAIL' if tails else 'OPPO_LINUX_RAM')
        command = 'fs0:' + setting(profile + '_PATH') + ' ' + setting(profile + '_OPTIONS')
        comparison = {}
        if reserve_mib or reserve_first_tail:
            fixture = esp / 'RESERVE.EFI'
            build_reservation_fixture(work, reserve_mib or 0, fixture, fence_candidates, reserve_first_tail,
                                      split_band is not None, prefixes, high_gap, rank, guarded=guarded, edges=edges, slot=slot)
            option = ''
            if split_band is not None:
                option = ' ' + str(tuple(layouts).index(split_band))
                comparison['inputs'] = {
                    label: {'bytes': path.stat().st_size, 'sha256': hashlib.sha256(path.read_bytes()).hexdigest()}
                    for label, path in [('LINUX.EFI', dest / 'LINUX.EFI'), ('INITRD.GZ', dest / 'INITRD.GZ'),
                                        ('RESERVE.EFI', fixture), ('AAVMF', firmware)]}
            command = ('fs0:\\RESERVE.EFI' + option + '\r\nif %lasterror% eq 0 then\r\n' +
                       command + '\r\nendif\r\nreset -s')
        (esp / 'startup.nsh').write_bytes((command + '\r\n').encode('ascii'))
        args = ['qemu-system-aarch64', '-machine', 'virt,gic-version=3,acpi=on',
                '-accel', 'tcg', '-cpu', 'cortex-a76', '-smp', str(smp), '-m', str(memory),
                '-bios', str(firmware), '-device', 'ramfb', '-display', 'none', '-nic', 'none',
                '-no-reboot', '-monitor', 'none', '-serial', f'file:{work}/serial.log',
                '-drive', f'if=none,id=esp,format=vvfat,readonly=on,file=fat:{esp}',
                '-device', 'virtio-blk-pci,drive=esp,bootindex=1',
                '-qmp', f'unix:{work}/qmp,server=on,wait=off']
        try:
            lines = read_guest_report(args, work, lambda items: 'RESET IN 60 SECONDS' in items[6:],
                                      280, line_count=12 if tails else 10)
        except Exception:
            serial = work / 'serial.log'
            if serial.exists():
                print(serial.read_text(errors='replace')[-1200:])
            raise
        if types_media:
            from linux_map_types import accounting as type_accounting
            counters = type_accounting(lines)
            check_types_layout(memory, split_band, counters)
            return dict(guest_mib=memory, **counters, **comparison)
        if prefixes:
            counters = (slot_accounting(lines) if slot else edge_accounting(lines) if edge_media else
                        prefix_accounting(lines) if guarded else
                        rank_accounting(lines) if rank else accounting(lines))
            check_candidate_counts(memory, counters, fence_candidates, reserve_first_tail)
            if guarded:
                check_guarded_layout(memory, split_band, counters)
            elif slot:
                check_slot_layout(memory, split_band, counters)
            elif edges:
                check_edge_layout(memory, split_band, counters, edge_media)
            elif rank:
                check_rank_layout(memory, split_band, counters)
            elif high_gap:
                check_high_layout(memory, split_band, counters)
            else:
                check_prefix_layout(memory, split_band, counters)
            return dict(guest_mib=memory, **counters, **comparison)
        if lines[0] != ('LINUX TAILS MEASURED' if tails else 'LINUX EFI RAM MEASURED'):
            raise ValueError(lines)
        counts = {}
        for label, line in zip(('EFI LOW', 'EFI HIGH', 'EFI TOTAL', 'MEMTOTAL', 'CMA'), lines[1:6], strict=True):
            match = re.fullmatch(label + r' KIB (\d+)', line)
            if not match:
                raise ValueError(lines)
            counts[label] = int(match[1])
        low, high, efi = counts['EFI LOW'], counts['EFI HIGH'], counts['EFI TOTAL']
        total, cma = counts['MEMTOTAL'], counts['CMA']
        # Older media ended on row seven and did not measure reserved coverage.
        reserved_kib = None
        if lines[6] != 'RESET IN 60 SECONDS':
            match = re.fullmatch(r'SSMR RESERVED KIB (\d+)', lines[6])
            if not match:
                raise ValueError(lines)
            reserved_kib = int(match[1])
        if reserve_mib is not None and reserved_kib != reserve_mib * 1024:
            raise ValueError(lines)
        projection = {}
        if tails or lines[7].startswith('GAPS ') or fence_candidates or reserve_first_tail:
            counter = ('tail_efi_kib', 'TAIL EFI', 7) if tails else ('candidate_absent_kib', 'GAPS ABSENT', 7)
            counters = [counter, ('cma_reach_union_kib', 'CMA REACH UNION', 8)]
            if tails:
                counters.extend([('sspm_fixed_kib', 'SSPM FIXED', 9), ('sspm_band_kib', 'SSPM BAND', 10)])
            for key, label, row in counters:
                match = re.fullmatch(label + r' KIB (\d+)', lines[row])
                if not match:
                    raise ValueError(lines)
                projection[key] = int(match[1])
            if lines[11 if tails else 9] != 'RESET IN 60 SECONDS':
                raise ValueError(lines)
            check_candidate_counts(memory, projection, fence_candidates, reserve_first_tail)
            if tails and (reserved_kib is None or projection['tail_efi_kib'] > low):
                raise ValueError(lines)
            # virt RAM starts at 1 GiB. Reserving a piece of the 2..2.5 GiB
            # band changes its type but leaves its descriptor present.
            if tails and (projection['sspm_fixed_kib'] != (1024 if split_band is not None else 0) or
                          projection['sspm_band_kib'] != min(512, max(0, memory - 1024)) * 1024):
                raise ValueError(f'Unexpected SSPM coverage in virt guest: {projection}')
        # The virt board starts RAM at 1 GiB and straddles the 4 GiB boundary.
        withheld = ((512 + 1) * 1024 - SPLIT_KIB[split_band]) if split_band is not None else 0
        low_limit = (min(memory, 3072) - (10 if reserve_first_tail else 0)) * 1024 - withheld
        high_limit = (max(memory - 3072, 0) - (reserve_mib or 0)) * 1024
        if (low + high != efi or not 0 <= low_limit - low < 32 * 1024 or
                not 0 <= high_limit - high < 32 * 1024 or
                not (0 <= cma <= total and (memory - (reserve_mib or 0) - 512) * 1024 - withheld <= total <= efi)):
            raise ValueError(lines)
        return dict(guest_mib=memory, efi_low_kib=low, efi_high_kib=high,
                    efi_total_kib=efi, memtotal_kib=total, cma_kib=cma, ssmr_reserved_kib=reserved_kib,
                    **projection, **comparison)


def check_prefix_layout(memory, mode, counters, *, high_withheld=0, low_withheld=0):
    guarded = mode in GUARDED_KIB
    gain = GUARDED_KIB[mode] if guarded else PREFIX_KIB[mode]
    # All 32 prefixes start withheld. The last two stay withheld in every guest.
    expected = dict(ssmr_reserved_kib=409600, sspm_fixed_kib=1024, sspm_band_kib=524288,
                    tail_efi_kib=317440, cma_reach_union_kib=0,
                    prefix_efi_kib=gain if guarded else (0 if mode == 'control' else 182400),
                    split_efi_kib=322372 if mode == 'combined' else 0)
    low_bound = (3072 - 512 - 1 - 32 * 6) * 1024 + gain - low_withheld
    high_bound = (memory - 3072 - 400) * 1024 - high_withheld
    if (any(counters[k] != v for k, v in expected.items()) or
            not 0 <= low_bound - counters['efi_low_kib'] < 32 * 1024 or
            not 0 <= high_bound - counters['efi_high_kib'] < 32 * 1024 or
            counters['present_kib'] != memory * 1024 or counters['residual_kib'] != 0):
        raise ValueError(f'Unexpected map or unexplained accounting in {mode}: {counters}')


def check_high_layout(memory, mode, counters):
    gain = HIGH_KIB[mode]
    # The low map stays at the prefix control. Account for the high
    # exclusion when comparing against the theoretical upper bound.
    withheld = 98304 - gain
    if (counters.get('high_gap_kib') != gain or counters.get('high_held_kib') != withheld or
            counters['efi_low_kib'] + counters['efi_high_kib'] != counters['efi_total_kib']):
        raise ValueError(f'Unexpected high interval in {mode}: {counters}')
    check_prefix_layout(memory, 'control', counters, high_withheld=withheld)


def check_rank_layout(memory, mode, counters):
    withheld = 262144 - RANK_KIB[mode]
    expected = dict(rank_efi_kib=RANK_KIB[mode], rank_held_kib=withheld, high_gap_kib=98304,
                    high_held_kib=0, high_other_kib=0, high_absent_kib=0, rank_unclassified_kib=0)
    if any(counters.get(k) != v for k, v in expected.items()):
        raise ValueError(f'Unexpected rank layout in {mode}: {counters}')
    check_prefix_layout(memory, 'control', counters, low_withheld=withheld)


def check_types_layout(memory, mode, counters):
    # virt extends beyond 6 GiB. Its extra WB pages and simulated SSMR are
    # intentional. Never let its final Unusable page pass as the real DRAMC.
    gain = SLOT_KIB[mode]
    withheld = 36864 - gain
    expected = dict(dramc_type=8, fixed_wb_kib=1024, ssmr_reserved_kib=409600,
                    dtb_boot_kib=0, ramdisk_boot_kib=0, edge_acpi_kib=0,
                    missing_kib=0, slot_kib=gain, loss_low_kib=withheld, loss_high_kib=0,
                    other_kib=withheld, wb_kib=memory * 1024, present_kib=memory * 1024,
                    flags=0x7e | (0x80 if withheld else 0))
    low_bound = (3072 - 512 - 1 - 32 * 6) * 1024 - withheld
    high_bound = (memory - 3072 - 400) * 1024 - 4
    if (any(counters[k] != v for k, v in expected.items()) or
            not 0 <= low_bound - counters['efi_low_kib'] < 32 * 1024 or
            not 0 <= high_bound - counters['efi_high_kib'] < 32 * 1024):
        raise ValueError(f'Unexpected TYPES fixture in {mode}: {counters}')


def check_slot_layout(memory, mode, counters):
    gain = SLOT_KIB[mode]
    if counters.get('slot_kib') != gain:
        raise ValueError(f'Inconsistent kernel slot coverage in {mode}')
    check_edge_layout(memory, 'edges-both', counters, True, withheld_slot=36864 - gain)


def check_edge_layout(memory, mode, counters, edge_media=False, *, withheld_slot=0):
    # The permanent final 4 KiB are withheld in every virtual boot.
    gain = EDGES_KIB[mode]
    expected = dict(rank_efi_kib=262144, rank_held_kib=0, rank_unclassified_kib=0,
                    high_gap_kib=98304, high_held_kib=0, high_other_kib=0, high_absent_kib=0)
    if edge_media:
        expected.update(edge_low_kib=max(0, gain - 16108), edge_high_kib=min(16108, gain),
                        edge_acpi_kib=0, dramc_type=8)
    if (any(counters.get(k) != v for k, v in expected.items()) or
            counters['efi_low_kib'] + counters['efi_high_kib'] != counters['efi_total_kib']):
        raise ValueError(f'Unexpected rank coverage in {mode}: {counters}')
    check_prefix_layout(memory, 'control', counters, low_withheld=withheld_slot + 40 - max(0, gain - 16108),
                        high_withheld=16112 - min(16108, gain))


def check_guarded_layout(memory, mode, counters):
    expected = dict(rank_efi_kib=262144, rank_held_kib=0, high_gap_kib=98304, high_held_kib=0,
                    high_other_kib=0, high_absent_kib=0, rank_unclassified_kib=0, fence_coverage_kib=14208)
    if any(counters.get(k) != v for k, v in expected.items()):
        raise ValueError(f'Unexpected guarded layout in {mode}: {counters}')
    check_prefix_layout(memory, mode, counters)


def compare_layouts(layouts, *args, high_media=False, edge_media=False, types_media=False, smp=2):
    """Keep all inputs identical except for the EFI reservation fixture's mode."""
    options = {'high_media': True} if high_media else {}
    if edge_media:
        options['edge_media'] = True
    if types_media:
        options['types_media'] = True
    if smp != 2:
        options['smp'] = smp
    with ThreadPoolExecutor(max_workers=3) as pool:
        runs = dict(zip(layouts, pool.map(lambda mode: measure(*args, split_band=mode, **options), layouts), strict=True))
    baseline, middle, last = layouts
    control = runs[baseline]
    inputs = control['inputs']
    for mode, result in runs.items():
        if result.pop('inputs') != inputs:
            raise ValueError(f'Changed measurement inputs in {mode}')
        stable = ('cma_kib', 'ssmr_reserved_kib', 'tail_efi_kib', 'cma_reach_union_kib',
                  'sspm_fixed_kib', 'sspm_band_kib')
        if types_media:
            stable = ('cma_kib', 'ssmr_reserved_kib', 'fixed_wb_kib', 'wb_kib', 'extra_low_kib', 'extra_high_kib')
        if layouts in (PREFIX_KIB, HIGH_KIB, RANK_KIB, GUARDED_KIB, EDGES_KIB, SLOT_KIB):
            stable += ('initrd_freed_kib', 'init_freed_kib', 'swiotlb_kib')
        for key in stable:
            if result[key] != control[key]:
                raise ValueError(f'Changed control {key}: {runs}')
        for key in ('efi_low_kib', 'efi_high_kib', 'efi_total_kib', 'memtotal_kib'):
            if result[key] % 4:
                raise ValueError(f'Non-page-aligned {key} in {mode}')
            result['delta_' + key] = result[key] - control[key]
        # The high experiment requires exact high deltas and no low change.
        # The earlier low experiments allow a single page of high variation.
        low_delta, high_delta = result['delta_efi_low_kib'], result['delta_efi_high_kib']
        if layouts is EDGES_KIB:
            exact = low_delta == max(0, layouts[mode] - 16108) and high_delta == min(16108, layouts[mode])
        elif layouts is HIGH_KIB:
            exact = low_delta == 0 and high_delta == layouts[mode]
        elif layouts in (RANK_KIB, GUARDED_KIB, SLOT_KIB):
            exact = low_delta == layouts[mode] and high_delta == 0
        else:
            exact = low_delta == layouts[mode] and high_delta in (-4, 0, 4)
        if (not exact or result['delta_efi_total_kib'] != low_delta + high_delta or
                (mode != baseline and not 0 < result['delta_memtotal_kib'] <= layouts[mode])):
            raise ValueError(f'Unexpected {mode} memory delta: {runs}')
    if layouts is EDGES_KIB and runs[last]['memtotal_kib'] - runs[middle]['memtotal_kib'] > 40:
        raise ValueError('Low edge cannot account for more than ten pages')
    if layouts is SLOT_KIB and runs[last]['memtotal_kib'] - runs[middle]['memtotal_kib'] > 12288:
        raise ValueError('The second kernel area cannot contribute more than twelve MiB')
    if runs[last]['memtotal_kib'] <= runs[middle]['memtotal_kib']:
        raise ValueError(f'Last layout did not improve on the intermediate one: {runs}')
    return dict(inputs=inputs, runs=runs)


def compare_split_band(*args):
    return compare_layouts(SPLIT_KIB, *args)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    parser.add_argument('--tails', action='store_true', help='boot the dedicated 31-tail Linux measurement')
    parser.add_argument('--smp', type=int, choices=(2, 8), default=2, help='guest CPUs advertised by QEMU')
    parser.add_argument('--high-media', action='store_true', help='use the dedicated HIGH path and kernel options')
    choices = parser.add_mutually_exclusive_group()
    choices.add_argument('--compare-split-band', action='store_true',
                        help='compare withholding the low 512 MiB band with 28 and 63 exposed pieces')
    choices.add_argument('--compare-prefixes', action='store_true',
                         help='use accounting media to compare 31 tails, extended tails and the combined map')
    choices.add_argument('--compare-guarded', action='store_true',
                         help='keep rank and high RAM and compare 0, 15 and 30 guarded prefixes')
    choices.add_argument('--compare-types', action='store_true',
                         help='check TYPES on all three SLOT controls, including the virtual-only memory')
    choices.add_argument('--compare-slot', action='store_true',
                         help='keep both edges and compare 0, 24 and 36 MiB of kernel workspace')
    choices.add_argument('--compare-edges', action='store_true',
                         help='keep rank and high RAM and compare the two recovery kernel boundaries')
    choices.add_argument('--compare-rank', action='store_true',
                         help='keep the high extension and compare 0, 128 and 256 MiB at the start of rank 1')
    choices.add_argument('--compare-high-gap', action='store_true',
                         help='keep 31 tails fixed and compare 0, 48 and 96 MiB immediately below SSMR')
    parser.add_argument('--memory-mib', type=int, default=4096)
    parser.add_argument('--reserve-ssmr-mib', type=int, help='model 0..400 MiB of EFI reserved memory')
    parser.add_argument('--fence-candidates', action='store_true',
                        help='reserve one EFI page before each proposed 10 MiB interval in QEMU')
    parser.add_argument('--reserve-first-tail', action='store_true',
                        help='reserve the first 10 MiB candidate itself in the disposable QEMU guest')
    parser.add_argument('--code', type=Path, default=Path('/usr/share/AAVMF/AAVMF_CODE.fd'))
    parser.add_argument('--edge-media', action='store_true', help='read both edges and the DRAMC type with EDGE media')
    args = parser.parse_args()
    if args.edge_media and not args.compare_edges:
        parser.error('--edge-media requires --compare-edges')
    options = (args.media, args.memory_mib, args.code, args.reserve_ssmr_mib,
               args.fence_candidates, args.reserve_first_tail, args.tails)
    if args.high_media and not args.compare_high_gap:
        parser.error('--high-media requires --compare-high-gap')
    if args.compare_guarded:
        results = compare_layouts(GUARDED_KIB, *options, smp=args.smp)
    elif args.compare_types:
        results = compare_layouts(SLOT_KIB, *options, types_media=True, smp=args.smp)
    elif args.compare_slot:
        results = compare_layouts(SLOT_KIB, *options, smp=args.smp)
    elif args.compare_edges:
        results = compare_layouts(EDGES_KIB, *options, smp=args.smp, edge_media=args.edge_media)
    elif args.compare_rank:
        results = compare_layouts(RANK_KIB, *options, smp=args.smp)
    elif args.compare_high_gap:
        results = compare_layouts(HIGH_KIB, *options, high_media=args.high_media, smp=args.smp)
    elif args.compare_prefixes:
        results = compare_layouts(PREFIX_KIB, *options, smp=args.smp)
    elif args.compare_split_band:
        results = compare_layouts(SPLIT_KIB, *options, smp=args.smp)
    else:
        results = measure(*options, smp=args.smp)
    print(json.dumps(results))
