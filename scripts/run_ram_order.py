#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Move only a FAT16 root entry and compare the native EFI loader's Linux placement in TCG."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

import ram_order_ranges as ranges
import run_ram_banks as banks
import run_ram_machine as machine
from run_ram_machine import audit, build, checks, media, require, virt

ROOT = 511 * 512
END = ROOT + 32 * 512
FILES = 27
AUDIT = 'linux-audit-cph2205-2026-12-25.json'
BANK = 'linux-banks-cph2205-2026-12-25.json'


def directory(volume):
    """Only the empty tail of the known mformat root can receive zero-length test entries."""
    label, efi = volume[ROOT:ROOT+32], volume[ROOT+32:ROOT+64]
    require(len(volume) == media.VOLUME and label[:12] == b'QEMURAM    \x08' and
            efi[:12] == b'EFI        \x10' and efi[20:22] == bytes(2) and
            efi[26:] == b'\x02'+bytes(5) and not any(volume[ROOT+64:END]), 'Unexpected test root')
    empty = b''.join(f'BOX{i:04d} TXT'.encode('ascii') + b'\x20' + efi[12:26] + bytes(6)
                     for i in range(FILES))
    return efi, empty


def ordered(volume, last):
    efi, empty = directory(volume)
    block = empty + efi if last else efi + empty
    start = ROOT + 32
    return volume[:start] + block + volume[start+len(block):]


def verify_pair(first, last):
    limit = ROOT + (2+FILES)*32
    require(len(first) == len(last) == media.VOLUME and first[:ROOT+32] == last[:ROOT+32] and
            first[limit:] == last[limit:] and not any(first[limit:END]),
            'Changes outside the test entries')
    require(first[ROOT:ROOT+12] == b'QEMURAM    \x08' and
            first[ROOT+32:ROOT+64] == last[limit-32:limit] and
            first[ROOT+64:limit] == last[ROOT+32:limit-32] and
            first[ROOT+32:ROOT+44] == b'EFI        \x10' and first[ROOT+52:ROOT+54] == bytes(2) and
            first[ROOT+58:ROOT+64] == b'\x02' + bytes(5), 'Not a rotation')
    for index in range(FILES):
        pos = ROOT + 64 + index*32
        require(first[pos:pos+12] == f'BOX{index:04d} TXT'.encode('ascii') + b'\x20' and
                first[pos+20:pos+22] == bytes(2) and first[pos+26:pos+32] == bytes(6),
                'Unexpected test file')
    return [n for n in range(ROOT//512, END//512) if first[n*512:(n+1)*512] != last[n*512:(n+1)*512]]


def images(work, files, sectors):
    volume = (work/'linux.fat').read_bytes()
    pair = [ordered(volume, last) for last in (False, True)]
    require(verify_pair(*pair) == [511, 512], 'Unexpected changed sectors')
    for disk in pair:
        require(media.layout(disk, files) == sectors, 'Changed file locations')
    return pair


def install(work, data, files):
    disk = work/'linux.fat'
    disk.write_bytes(data)
    for name, digest in files.items():
        value = subprocess.check_output(['mtype', '-i', str(disk), '::/EFI/OPPO/AUDIT/'+name], timeout=60)
        require(virt.digest(value) == digest, 'Independent FAT readback failed')


def check_media(a, b):
    for key in ('MSDC', 'volume', 'RAILS'):
        require(a[key] == b[key], 'Different device counters ' + key)
    require(a['volume']['required'] == a['volume']['observed'], 'Unobserved sectors')


def compare(first, last, phone, phone_bank):
    """Independent physical counters only. The observations on the phone have no address trace."""
    stable = ('pre_sweep', 'post_sweep', 'post_acpi')
    stages = [r['observer']['trace']['maps'] for r in (first, last)]
    require(all(stages[0][k] == stages[1][k] for k in stable), 'Changed early allocation')
    delta = {k: v['conventional_kib'] - stages[0][k]['conventional_kib'] for k, v in stages[1].items()}
    require(delta['pre_load'] == delta['pre_start'] == -8, 'Check allocation before LoadImage')
    check_media(first['media'], last['media'])
    for r in (first, last):
        require(r['linux'] == audit.accounting(r['screen']) and r['shutdown'] == 'guest-reset',
                'Stale Linux reading or unexpected reset')
    a, b = (r['observer']['exit_boot_services'] for r in (first, last))
    require(a['kernel_copy_kib'] == 0 and b['kernel_copy_kib'] == 37888 and
            a['pe_allocation_kib'] == b['pe_allocation_kib'] == 37952 and
            int(a['stub_pc'], 16) - int(b['stub_pc'], 16) == 65536 and
            a['descriptors'] == [93, 94, 97] and b['descriptors'] == [94, 95, 101],
            'Unexpected change of image placement or descriptor count')
    for report, proof in ((first, a), (last, b)):
        linux = report['linux']
        ranges.read(report['observer'])
        require(proof['conventional_kib'][0] == linux['final_kib'] and
                proof['descriptors'][-1] == linux['descriptors'] and
                sum(proof['final_by_type_kib'][str(i)] for i in (1, 2, 3, 4, 7)) == linux['efi_total_kib'] and
                proof['last_key_matched'] and proof['exit_status'] == 0 and proof['stable_through_primary'],
                'Handoff mismatch')
        costs = sum(proof[k] for k in ('kernel_copy_kib', 'data_gain_kib', 'map_gain_kib', 'boot_data_gain_kib'))
        require(proof['conventional_kib'][0] - proof['conventional_kib'][-1] == costs,
                'Unbalanced conventional memory')
    require(first['linux']['memtotal_kib'] == last['linux']['memtotal_kib'] and
            a['kernel_base'] == '0x19ae00000' and b['kernel_base'] == '0x1a3a00000' and
            a['accepted_map_sha256'] != b['accepted_map_sha256'], 'Unexpected kernel destination')
    by_type = {k: v - a['final_by_type_kib'][k] for k, v in b['final_by_type_kib'].items()}
    require({k: v for k, v in by_type.items() if v} == {'1': 37888, '4': 16, '7': -37904},
            'Wrong EFI totals')
    require(phone.keys() == last['linux'].keys(), 'Missing physical AUDIT field')
    difference = {k: v-last['linux'][k] for k, v in phone.items() if last['linux'][k] != v}
    require(difference == {'before_kib': -4} and phone_bank['descriptors'] == b['descriptors'][-1] and
            all(b['final_by_type_kib'][k] == v for k, v in phone_bank['general_by_type_kib'].items()),
            'Physical comparison changed')
    return dict(last_minus_first_conventional_kib=delta, last_minus_first_by_type_kib=by_type,
                physical_audit_minus_last=difference)


def boot_pair(work, program, files, sectors):
    pair = images(work, files, sectors)
    sectors['metadata'].add(ROOT//512+1)
    cases = []
    for last, data in enumerate(pair):
        install(work, data, files)
        trace = machine.boot(work, program, sectors, 'ok', observe=True, shifted=bool(last), keep_ranges=True)
        plain = machine.boot(work, program, sectors, 'ok')
        require(plain == {k: v for k, v in trace.items() if k != 'observer'}, 'Observer effect')
        cases.append(trace)
    return cases


def run(program, native, root, bank, header):
    require(virt.ROOT in virt.OUT.resolve().parents, 'Build outside project')
    virt.OUT.mkdir(parents=True, exist_ok=True)
    phone, phone_bank = (json.loads(banks.CONTROL.with_name(name).read_text()) for name in (AUDIT, BANK))
    with tempfile.TemporaryDirectory(dir=virt.OUT, prefix='order-audit-') as folder:
        work = Path(folder).resolve()
        version, hashes, sectors = machine.prepare(work, program, native, root, header)
        require(hashes['native_fd'] == phone['fd_sha256'] and
                all(hashes[k] == v for k, v in phone['media_sha256'].items()), 'Unexpected AUDIT payload')
        a, b = boot_pair(work, program, phone['media_sha256'], sectors)
        comparison = compare(a, b, phone['counters'], phone_bank['counters'])
    with tempfile.TemporaryDirectory(dir=virt.OUT, prefix='order-bank-') as folder:
        work = Path(folder).resolve()
        other, digests, sectors = machine.prepare(work, program, native, bank, header, archive=banks.bank.ARCHIVE)
        require(hashes | {'INITRD.GZ': banks.bank.ARCHIVE} == digests and version == other and
                digests['native_fd'] == phone_bank['fd_sha256'] and
                all(digests[k] == v for k, v in phone_bank['media_sha256'].items()), 'Unexpected BANK payload')
        symbols = banks.instrument(work, bank, header)
        files = phone_bank['media_sha256']
        install(work, images(work, files, sectors)[1], files)
        sectors['metadata'].add(ROOT//512+1)
        trace = banks.replay(work, program, sectors, b, True, shifted=True)
        plain = banks.replay(work, program, sectors, b, False)
        check_media(trace['media'], plain['media'])
        for row in (trace, plain):
            for key in ('memtotal_kib', 'descriptors', 'by_type', 'general_by_type_kib', 'managed_kib'):
                require(row['counters'][key] == phone_bank['counters'][key], 'Different BANK ' + key)
        return dict(scope='Six TCG boots on synthetic FAT16, two entry orders. Native AUDIT v2 firmware.',
                    limits='No physical addresses measured on the phone. No physical directory listing or DMA.',
                    qemu=version, sha256=hashes, guest_resets=6, changed_sectors=[511, 512],
                    empty_files=FILES, audit_matched_unobserved=True, first=a, last=b,
                    physical_audit=AUDIT, physical_bank=BANK, comparison=comparison,
                    bank=dict(archive_sha256=banks.bank.ARCHIVE, symbols=symbols,
                              observer_sha256=build.sha(banks.SOURCE), last=[trace, plain]))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for option in ('program', 'fd', 'audit', 'bank', 'header'):
        p.add_argument(option, type=Path)
    args = p.parse_args()
    print(json.dumps(run(args.program, args.fd, args.audit, args.bank, args.header), indent=2))
