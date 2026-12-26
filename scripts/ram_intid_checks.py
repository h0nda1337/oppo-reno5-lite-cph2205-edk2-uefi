# SPDX-License-Identifier: BSD-2-Clause
"""Check the two RAM factors without using the phone checksum to generate a map."""
from collections import Counter
from hashlib import sha256
import json
import re
import struct
import zlib

import linux_ram_place as place
import ram_order_ranges as ranges
import ram_table_checks as tables
from ram_exit_efi import PAGE, select, within
from ram_virt_checks import require

PHONE = ranges.RECORD.with_name('linux-place-cph2205-2026-12-25.txt')
GIC = ranges.RECORD.with_name('acpi-gic-profile-lab-28-validation.json')
REFERENCE = 'last'


def ids(typer):
    """Standard IDs only. Neither fixture nor lab 28 uses extended SPIs."""
    require(0 <= typer <= 0xffffffff and not typer & (1 << 8) and (typer & 31) != 31,
            'Extended or capped interrupt range outside the two profiles')
    return 32 * ((typer & 31) + 1)


def profiles():
    measured = json.loads(GIC.read_text())
    typer = int(measured['screen']['gicd_typer'], 16)
    require(measured['experiment'] == 'native-acpi-gic-profile-28' and
            typer == 0x0079040f and ids(typer) == 512, 'Check the independent lab 28 reading')
    return 288, ids(typer)


def allocation(log, count, rows):
    match = re.fullmatch(
        r'read c000004\ntyper ([0-9a-f]{8})\nrequest ([1-9]\d{3})\n'
        r'convert ([0-9a-f]{9}) ([12]) 1 4\npointer ([0-9a-f]{9})\nend 1 0 0\n', log)
    require(match, 'Incomplete or ambiguous GIC allocation trace')
    kind, n, base, pages, ptr = match.groups()
    n, base, pages, ptr = int(n), int(base, 16), int(pages), int(ptr, 16)
    record = dict(typer='0x' + kind, intids=count, table_bytes=n, pool_base=hex(base),
                  handler_pointer=hex(ptr), pages=pages)
    check_allocation(record, rows)
    return record


def check_allocation(record, rows):
    count, n, pages = (record[key] for key in ('intids', 'table_bytes', 'pages'))
    base, ptr = (int(record[key], 16) for key in ('pool_base', 'handler_pointer'))
    typer = int(record['typer'], 16)
    require(ids(typer) == count and count in (288, 512) and n == 8 * count,
            'GIC read and AArch64 handler table disagree')
    require(base % PAGE == 0 and ptr == base + 24 and
            (pages - 1) * PAGE < ptr - base + n <= pages * PAGE, 'Unexpected GIC allocation')
    within(rows, 3, 0x19fe50000, 5 * PAGE)
    within(rows, 4, base, pages * PAGE)


def difference(rows, ref):
    """Keep unchanged rows implicit, preserving order and both byte-level digests."""
    require(len(rows) in (96, 101) and len(ref) == 101, 'Unexpected EFI geometry')
    return {str(i): line for i, line in enumerate(rows, 1) if line != ref[i-1]}


def recover(case, ref):
    """Validate canonical changed rows against the actual QEMU binary trace digests."""
    patch = case['changed_rows']
    count = case['handoff']['descriptors'][-1]
    require(count in (96, 101), 'Unexpected final map size')
    rows = [patch.get(str(i), line) for i, line in enumerate(ref[:count], 1)]
    require(difference(rows, ref) == patch, 'Invalid map delta')
    decoded = ranges.read(dict(physical_ranges=rows, exit_boot_services=case['handoff']))
    return rows, decoded


def check_panel(case, control):
    """Compare what the guest printed with independently observed physical fields."""
    values = place.accounting(case['screen'])
    reference = control[REFERENCE]['observer']['physical_ranges']
    encoded, rows = recover(case, reference)
    check_allocation(case['allocation'], rows)
    controls = {key: ranges.read(control[key]['observer']) for key in ranges.BASES}
    expected = controls[values['reference']]
    unmatched = [i for i, r in enumerate(rows, 1) if r not in expected]
    diff = None
    if unmatched:
        i = unmatched[0]
        _, kind, (lo, hi), _ = rows[i-1]
        diff = dict(index=i, type=kind, start=hex(lo), end=hex(hi))
    kinds = sorted({r[1] for r in set(rows) ^ set(expected)})
    packed = b''.join(map(ranges.decode, encoded))
    require(values['matched'] == [len(set(rows) & set(controls[k])) for k in ranges.BASES] and
            values['same_position'] == sum(x == y for x, y in zip(rows, expected)) and
            values['different_types'] == kinds and values['first_difference'] == diff and
            values['reconstructed_crc32'] == f'{zlib.crc32(packed):08x}', 'Linux and TCG maps differ')
    images = sorted(select(rows, 'E', ids=[1]))
    require(len(images) == values['loader_images'], 'Image count changed')
    pe = images[0]
    aligned = (pe[0] + 65535) & -65536
    copy = images[1][0] if len(images) == 2 else 0
    code = copy or aligned
    acpi, efi = sorted(select(rows, 'E', ids=[9]))
    handoff, stages = case['handoff'], case['stages']
    require(pe[1] - pe[0] == place.PE and (not copy or images[1][1] - copy == place.IMAGE) and
            int(handoff['stub_pc'], 16) == aligned + 0x1db7610 and
            acpi == (int(case['rsdp'], 16), int(case['rsdp'], 16) + PAGE) and
            efi[1] == efi[0] + 2*PAGE and handoff['kernel_base'] == hex(code) and
            int(handoff['linux_pc'], 16) == code + 0x1d240f0 and
            values['addresses'] == dict(pe=hex(pe[0]), aligned=hex(aligned), code=hex(code),
                                        data=hex(code+0x2040000), copy=hex(copy),
                                        address=hex(efi[0]+64)), 'Incorrect placement')
    totals = {str(k): sum((hi-lo)//1024 for _, kind, (lo, hi), _ in rows if kind == k)
              for k in place.KINDS}
    require(totals == handoff['final_by_type_kib'] and
            handoff['successful_map_bytes'] == [48 * n for n in handoff['descriptors'][1:]] and
            handoff['conventional_kib'][-1] == totals['7'] and
            handoff['kernel_copy_kib'] == (place.IMAGE//1024 if copy else 0) and
            handoff['after_primary']['writes_to_observed_objects'] == 0, 'Bad map or copy accounting')
    require(values['descriptors'] == handoff['descriptors'][-1] == len(rows) and
            values['before_kib'] == stages['pre_sweep'] == stages['post_sweep'] and
            values['final_kib'] == stages['pre_start'] == handoff['conventional_kib'][0] and
            handoff['exit_status'] == 0 and handoff['last_key_matched'] and handoff['stable_through_primary'] and
            handoff['after_primary']['descriptors_read'] == len(rows) and
            handoff['matched_archive_bytes'] == place.SIZE, 'Bad handoff or screen')
    return values


def compare_leaves(before, after, source_rows, target_rows):
    """Check all translation intervals, not just totals or the permissions of the BDS code."""
    def fingerprint(leaves, fmt, size):
        return sha256(b''.join(struct.pack(fmt, *r[:size]) for r in leaves)).hexdigest()

    changed = []
    for left, right in zip(before, after, strict=True):
        require(left[:3] == right[:3], 'Translation extent or memory attribute changed')
        if left != right:
            lo, hi, attr = left[:3]
            require(attr == tables.WB and hi-lo == PAGE, 'Unexpected leaf change')
            changed.append((lo, hi))
    require(Counter((hi-lo, attr, rw, xn) for lo, hi, attr, rw, xn in before) ==
            Counter((hi-lo, attr, rw, xn) for lo, hi, attr, rw, xn in after),
            'Changed permission totals')
    drivers = select(source_rows, 'E', ids=[3]) + select(target_rows, 'E', ids=[3])
    spans = tables.rv.lk.merge_ranges(changed)
    require(len(changed) == 20 and not tables.rv.lk.subtract(spans, tables.rv.lk.merge_ranges(drivers)),
            'Unexplained permissions outside boot services code')
    return dict(leaves=len(before), layout_sha256=fingerprint(before, '<QQB', 3),
                baseline_sha256=fingerprint(before, '<QQBBB', 5), expanded_sha256=fingerprint(after, '<QQBBB', 5),
                changed_pages=len(changed), spans=[(hex(lo), hex(hi)) for lo, hi in spans])


def reconcile(cases, reference):
    """Change one input at a time. Only compare with the phone after each VM is checked."""
    baseline, target = profiles()
    require(set(cases) == {f'{n}-{pos}' for n in (baseline, target) for pos in (16, 27)},
            'Missing factorial control')
    summaries = {}
    for name, case in cases.items():
        n, pos = map(int, name.split('-'))
        values = check_panel(case, reference)
        mmu = reference[REFERENCE]['observer']['mmu']
        digest = case['mmu']['normalized_leaves_sha256']
        require(all(case['mmu'][k] == mmu[k] for k in ('snapshots', 'cpu_table_stores')) and
                re.fullmatch('[a-f0-9]{64}', digest) and
                (digest == mmu['normalized_leaves_sha256']) == (n == baseline), 'Translation table drift')
        s = case['stages']
        require(case['allocation']['intids'] == n and case['files_before_efi'] == pos and
                s['post_acpi'] == s['pre_sweep'] - 4 and s['pre_start'] - s['pre_load'] == 375508 and
                case['shutdown'] == 'guest-reset' and case['plain_match'], 'Inconsistent boot')
        summaries[name] = values
    require(not cases['288-27']['changed_rows'] and
            all(summaries[k]['memtotal_kib'] == 4024252 and
                summaries[k]['held_kib'] == 196572
                for k in summaries), 'Baseline or retention drift')
    for count in (baseline, target):
        a, b = (cases[f'{count}-{i}'] for i in (16, 27))
        require(a['allocation'] == b['allocation'] and a['rsdp'] == b['rsdp'] and
                a['mmu'] == b['mmu'] and a['stages']['pre_sweep'] == b['stages']['pre_sweep'] and
                a['stages']['pre_load'] - b['stages']['pre_load'] == 4, 'Directory control failed')
    for pos in (16, 27):
        a, b = (cases[f'{n}-{pos}'] for n in (baseline, target))
        require([a['allocation']['pages'], b['allocation']['pages']] == [1, 2] and
                a['rsdp'] != b['rsdp'] and
                all(a['stages'][key] - b['stages'][key] == 4 for key in a['stages']),
                'Controller control failed')
    actual = PHONE.read_text().splitlines()
    require([k for k, case in cases.items() if case['screen'] == actual] == ['512-16'] and
            summaries['512-16'] == json.loads(PHONE.with_suffix('.json').read_text())['counters'],
            'Could not isolate the CPH2205 panel')
    return dict(panel_reproduced='512-16', panel_lines=len(actual), memtotal_kib=summaries['512-16']['memtotal_kib'],
                gic_before_delta_kib=-4, later_directory_final_delta_kib=-4)
