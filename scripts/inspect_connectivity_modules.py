#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check CPH2205 early memory users from stock metadata only. Never load the modules."""
import argparse
from collections import Counter
import hashlib
import io
import json
from pathlib import Path
import struct
import subprocess

import inspect_connectivity_memory as conn
import inspect_lk_memory as lk
import inspect_second_rank as rank
import inspect_sparse_trace as trace
from inspect_sspm_layout import check_config

VENDOR_SHA256 = '808f2e909fcbd2346826d06f85be9400334a257d0fa469dddecd2d14c6e71f68'
ABI = '4.19.191+ SMP preempt mod_unload modversions aarch64'
INFRA = '/soc/clock-reset-controller@10001000'
POWER = '/soc/scpsys@10006000'
SPM = '/soc/spm@10006000'
CONN = '/soc/consys@18002000'
WIFI = '/soc/wifi@18000000'
INFRA_NAMES = (b'mediatek,common-infracfg_ao\0mediatek,infracfg_ao\0'
               b'mediatek,mt6779-infracfg_ao\0syscon\0simple-mfd\0')
HANDOFF = ('gConEmiPhyBase', 'gConEmiSize')
MODULES = ('wmt_drv', 'wmt_chrdev_wifi', 'wlan_drv_gen4m')
CALLS = {
    'wmt_drv': {('mtk_wmt_probe', 'of_parse_phandle'): 3,
                ('mtk_wmt_probe', 'of_reserved_mem_lookup'): 1},
    'wlan_drv_gen4m': {('mtk_axi_probe', 'of_reserved_mem_device_init_by_idx'): 1,
                       ('axiGetRsvMemSizeRsvedByKernel', 'of_parse_phandle'): 1},
}


def check_packages(order, dependencies, init):
    names = [k + '.ko' for k in MODULES]
    if [k.strip() for k in order.splitlines() if k.strip() in names] != names:
        raise ValueError('Different connectivity load order')
    paths = ['/vendor/lib/modules/' + k for k in names]
    edges = [r.strip().split() for r in dependencies.splitlines() if r.partition(':')[0] in paths]
    if sorted(edges) != sorted([[paths[0] + ':'], [paths[1] + ':', paths[0]],
                                 [paths[2] + ':', paths[1], paths[0]]]):
        raise ValueError('Different connectivity module dependencies')
    if [line.strip() for line in init.splitlines() if line.strip()][:2] != ['on boot', 'insmod ' + paths[0]]:
        raise ValueError('Missing WMT boot trigger')


def check_domains(nodes):
    def reg(addr):
        return struct.pack('>QQ', addr, 4096)
    spm, infra = reg(0x10006000), reg(0x10001000)
    power, bus, consys = nodes[POWER], nodes[INFRA], nodes[CONN]
    for provider in (POWER, INFRA):
        handle = nodes[provider]['phandle']
        if (len(handle) != 4 or handle in (bytes(4), b'\xff' * 4) or
                any(row.get('phandle') == handle or row.get('linux,phandle') == handle
                    for key, row in nodes.items() if key != provider) or
                nodes[provider].get('linux,phandle', handle) != handle):
            raise ValueError('Unexpected platform clock handle')
    one = struct.pack('>I', 1)
    if (power['compatible'] != b'mediatek,mt6779-scpsys\0' or
            nodes[SPM]['compatible'] != b'mediatek,spm\0' or nodes[SPM]['reg'] != spm or
            bus['reg'] != infra or bus['compatible'] != INFRA_NAMES or
            any(nodes[key].get('status') not in (None, b'ok\0', b'okay\0') for key in (POWER, SPM, INFRA)) or
            power['reg'][:32] != infra + spm or len(power['reg']) != 80 or
            consys['reg'][32:64] != infra + spm or len(consys['reg']) != 192 or
            power['#power-domain-cells'] != one or power['#clock-cells'] != one or bus['#clock-cells'] != one or
            consys['clock-names'] != b'conn\0ccif\0' or
            consys['clocks'] != power['phandle'] + struct.pack('>I', 2) + bus['phandle'] + struct.pack('>I', 102)):
        raise ValueError('Mismatched connectivity or power binding')


def check_profile(initial, runtime):
    rank.compare_nodes(initial, runtime)
    conn.validate_links(runtime)
    for tree in (initial, runtime):
        check_domains(tree)
    for key in (POWER, SPM, INFRA, WIFI):
        if initial[key] != runtime[key]:
            raise ValueError('Changed platform device')
    more = {'status', 'pinctrl-names', 'pinctrl-0', 'pinctrl-1', 'pinctrl-2', 'pinctrl-3'}
    if (set(runtime[CONN]) - set(initial[CONN]) != more or
            {k: v for k, v in runtime[CONN].items() if k not in more} != initial[CONN]):
        raise ValueError('Unexpected connectivity overlay')


def observe_links(module, blob):
    from elftools.elf.elffile import ELFFile
    elf = ELFFile(io.BytesIO(blob))
    tags = elf.get_section_by_name('.modinfo').data().decode('ascii').split('\0')
    wifi = module == MODULES[2]
    expected = 'wmt_drv,wmt_chrdev_wifi' if wifi else ''
    symbol = b'mediatek,wifi\0' if wifi else b'mediatek,mt6779-consys\0'
    if (elf.elfclass != 64 or not elf.little_endian or elf['e_type'] != 'ET_REL' or
            elf['e_machine'] != 'EM_AARCH64' or blob.count(b'memory-region\0') != 1 or symbol not in blob or
            any([tag for tag in tags if tag.startswith(k + '=')] != [k + '=' + v]
                for k, v in (('name', module), ('depends', expected), ('vermagic', ABI)))):
        raise ValueError('Wrong platform module metadata')
    table = elf.get_section_by_name('.symtab')
    functions = {}
    exports = {}
    for s in table.iter_symbols():
        if s.name in HANDOFF:
            if s.name in exports or s['st_info'].bind != 'STB_GLOBAL' or (
                    (s['st_shndx'] != 'SHN_UNDEF') if wifi else
                    (s['st_info'].type != 'STT_OBJECT' or s['st_size'] != 8 or s['st_shndx'] == 'SHN_UNDEF')):
                raise ValueError('Unexpected WMT/WLAN binding')
            exports[s.name] = True
        if s['st_info'].type == 'STT_FUNC' and any(s.name == f for f, _ in CALLS[module]):
            if s.name in functions or not s['st_size']:
                raise ValueError('Ambiguous module probe')
            functions[s.name] = (s['st_shndx'], s['st_value'], s['st_size'])
    if set(exports) != set(HANDOFF):
        raise ValueError('Missing connectivity base or size')
    targets = {t for pairs in CALLS.values() for _, t in pairs}
    calls, linked = Counter(), set()
    for section in elf.iter_sections():
        if section['sh_type'] != 'SHT_RELA':
            continue
        target = section['sh_info']
        symbols = elf.get_section(section['sh_link'])
        for rel in section.iter_relocations():
            kind = rel['r_info_type']
            if kind != 283 and (wifi or kind not in (275, 286)):
                continue
            s = symbols.get_symbol(rel['r_info_sym'])
            if s.name not in targets and s.name not in HANDOFF:
                continue
            for name, (idx, start, size) in functions.items():
                if idx != target or not start <= rel['r_offset'] < start + size:
                    continue
                if s.name in targets:
                    if kind != 283 or rel['r_addend'] or s['st_shndx'] != 'SHN_UNDEF':
                        raise ValueError('Unexpected external call metadata')
                    calls[name, s.name] += 1
                elif not wifi:
                    linked.add(s.name)
    if calls != CALLS[module] or (not wifi and linked != set(HANDOFF)):
        raise ValueError('Reserved-memory call sites differ')
    return [{'caller': f, 'api': api, 'references': n} for (f, api), n in sorted(calls.items())]


def check_prefixes(raw, data):
    nodes = lk.parse_fdt(raw)
    trace_log = data['ram-trace.txt'].decode('ascii')
    iomem = data['iomem.txt'].decode('ascii')
    observed = trace.phone_report(raw, iomem, trace_log, data['meminfo.txt'].decode('ascii'))
    records = trace.records(trace_log)
    stock = lk.inspect(raw, iomem, '\n'.join(records.values()), analyze_dynamic=True, replay=True)
    profile = stock['dynamic_coverage']['prefixes_conditional_on_device_ownership']
    ranks, free, _ = lk.lk_layout(nodes['/memory'])
    conn.compare(nodes, ranks, profile, stock['linux_replay'])
    windows = [(b + conn.GUARD, b + conn.PREFIX) for b in range(0xa0000000, 0xbe000000, conn.BLOCK)]
    candidates = [(int(r['base'], 16), int(r['end_exclusive'], 16)) for r in stock['candidate_ranges']]
    used = [(int(r['base'], 16), int(r['end_exclusive'], 16))
            for r in observed['placement_observations'].values()]
    if (len(windows) != 30 or trace.kib(windows) != 182400 or lk.subtract(windows, free) or
            lk.subtract(windows, candidates) or lk.intersect(windows, used) or
            any(action != 'add' and lk.intersect(windows, [span])
                for action, span, _ in trace.operations(records).values())):
        raise ValueError('Coverage or ownership discrepancy in low prefixes')
    return trace.kib(windows)


def audit(backups, capture, vendor, tool):
    with vendor.open('rb') as stream:
        if hashlib.file_digest(stream, 'sha256').hexdigest() != VENDOR_SHA256:
            raise ValueError('Expected original F.72 vendor image')
    def read(path):
        return subprocess.check_output([tool, '--cat', '--path=/' + path, vendor], timeout=45)
    init = read('etc/init/init.wmt_drv.rc')
    check_packages(read('lib/modules/modules.load').decode('ascii'),
                   read('lib/modules/modules.dep').decode('ascii'), init.decode('ascii'))
    initial, kernel = rank.factory_inputs(*[(backups / name).read_bytes()
                                           for name in ('recovery.bin', 'boot.bin', 'lk.bin', 'lk2.bin')])
    check_config(kernel, dict(MTK_PLATFORM='"mt6779"', MODULES='y', MODVERSIONS='y',
                              OF_RESERVED_MEM='y', MTK_COMBO_CHIP_CONSYS_6779='y'))
    if kernel.count(b'Linux version 4.19.191+ ') != 1:
        raise ValueError('Unexpected kernel release')
    data = rank.verified_inputs(capture)
    raw = data['runtime.dtb']
    check_profile(initial, lk.parse_fdt(raw))
    references = {m: observe_links(m, read(f'lib/modules/{m}.ko')) for m in CALLS}
    return dict(scope='Offline Android F.72 configuration, ELF references and independent recovery trace.',
                kernel='4.19.191+', load_order=MODULES, memory_calls=references, shared_symbols=HANDOFF,
                conn_clock_index=2, ccif_clock_index=102, power_windows_match=True,
                candidate_kib=check_prefixes(raw, data), autonomous_access_measured=False, added_kib=0)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('backups', type=Path)
    parser.add_argument('capture', type=Path)
    parser.add_argument('vendor', type=Path)
    parser.add_argument('--erofs', default='dump.erofs')
    args = parser.parse_args()
    print(json.dumps(audit(args.backups, args.capture, args.vendor, args.erofs), indent=2))
