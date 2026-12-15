#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Two overlapping lifetimes in an isolated QEMU guest with a synthetic CMA consumer."""
import argparse
import concurrent.futures
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

from inspect_platform import parse_fdt
from test_linux_ram_screen import build_reservation_fixture

MIB = 1 << 20
START = 0x1a6000000
SIZE = 400 * MIB
END = START + SIZE
BALANCE = (256 + 80) * 1024
CASES = ('control', 'blocked', 'loader', 'reverse', 'abort', 'wrong', 'missing')
DEVICE = '/cma-binding-probe'
MACHINE = 'virt,gic-version=3,acpi=off'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def cpu_args(memory, cpus):
    return ['-cpu', 'cortex-a76', '-smp', str(cpus), '-m', f'{memory}M',
            '-accel', 'tcg', '-display', 'none', '-nic', 'none', '-monitor', 'none']


def check_tree(tree, name):
    if name not in CASES:
        raise ValueError('Unknown synthetic test')
    if tree['/'].get('compatible') != b'linux,dummy-virt\0':
        raise ValueError('Expected a QEMU virt device tree')
    handles = {}
    for key, address, size in (('high', START, SIZE), ('low', 0xa0000000, 16 * MIB)):
        props = tree['/reserved-memory/' + key + '-pool']
        token = props['phandle']
        if (len(token) != 4 or not 0 < int.from_bytes(token, 'big') < 0xffffffff or token in handles.values() or
                props != {'phandle': token, 'compatible': b'shared-dma-pool\0', 'reusable': b'',
                          'size': struct.pack('>Q', size), 'alignment': struct.pack('>Q', 16 * MIB),
                          'alloc-ranges': struct.pack('>QQ', address, size)}):
            raise ValueError('Invalid virtual pool')
        handles[key] = token
    for path, props in tree.items():
        if path != DEVICE and 'memory-region' in props:
            raise ValueError('Unexpected memory consumer')
        for tag in ('phandle', 'linux,phandle'):
            for key, token in handles.items():
                if props.get(tag) == token and path != '/reserved-memory/' + key + '-pool':
                    raise ValueError('Ambiguous virtual pool handle')
    device = {'compatible': b'oppo-lab,qemu-cma-consumer\0', 'oppo-lab,virtual-cycle': b''}
    if name != 'missing':
        device['memory-region'] = handles['low' if name == 'wrong' else 'high']
    if name in ('reverse', 'abort'):
        device['oppo-lab,' + name] = b''
    if tree[DEVICE] != device:
        raise ValueError('Wrong synthetic device scenario')


def prepare(kernel, fixture, memory, cpus):
    work = Path(tempfile.mkdtemp(prefix='guest.', dir=fixture))
    print(f'Guest files in {work}', flush=True)
    subprocess.run(['qemu-system-aarch64', '-machine', f'{MACHINE},dumpdtb={work / "base.dtb"}',
                    *cpu_args(memory, cpus), '-nodefaults'], check=True)
    subprocess.run(['fdtoverlay', '-i', work / 'base.dtb', '-o', work / 'pool.dtb',
                    fixture / 'pools.dtbo'], check=True)
    for loader in (False, True):
        build_reservation_fixture(work, 400, work / ('HOLD.EFI' if loader else 'BLOCK.EFI'), cma_loader=loader)
    for name in CASES:
        esp = work / name
        esp.mkdir()
        for file, source in (('LINUX.EFI', kernel), ('INITRD.GZ', fixture / 'initrd.gz'),
                             ('CASE.DTB', work / 'pool.dtb'), ('BLOCK.EFI', work / 'BLOCK.EFI'),
                             ('HOLD.EFI', work / 'HOLD.EFI')):
            shutil.copyfile(source, esp / file)
        tree = esp / 'CASE.DTB'
        subprocess.run(['fdtput', tree, DEVICE, 'oppo-lab,virtual-cycle'], check=True)
        if name in ('abort', 'reverse'):
            subprocess.run(['fdtput', tree, DEVICE, 'oppo-lab,' + name], check=True)
        if name == 'wrong':
            handle = subprocess.check_output(['fdtget', '-t', 'x', tree, '/reserved-memory/low-pool',
                                              'phandle'], text=True).strip()
            subprocess.run(['fdtput', '-t', 'x', tree, DEVICE, 'memory-region', handle], check=True)
        if name == 'missing':
            subprocess.run(['fdtput', '-d', tree, DEVICE, 'memory-region'], check=True)
        check_tree(parse_fdt(tree.read_bytes()), name)
        commands = [] if name == 'control' else [r'fs0:\BLOCK.EFI' if name == 'blocked' else r'fs0:\HOLD.EFI']
        commands += [r'fs0:\LINUX.EFI console=ttyAMA0 acpi=off nokaslr panic=-1 efi=debug '
                     r'dtb=\CASE.DTB initrd=\INITRD.GZ rdinit=/init', 'reset -s']
        (esp / 'startup.nsh').write_bytes(('\r\n'.join(commands) + '\r\n').encode('ascii'))
    return work


def boot(work, code, memory, cpus, name):
    serial = work / f'{name}.log'
    print(f'QEMU {name}: {serial.name}', flush=True)
    subprocess.run(['qemu-system-aarch64', '-machine', MACHINE, *cpu_args(memory, cpus),
                    '-bios', code, '-no-reboot', '-serial', f'file:{serial}',
                    '-drive', f'if=none,id=esp,format=vvfat,readonly=on,file=fat:{work / name}',
                    '-device', 'virtio-blk-pci,drive=esp,bootindex=1'], check=True, timeout=360)


def pool_type(log):
    rows = re.findall(r'efi:\s+0x([0-9a-f]+)-0x([0-9a-f]+) \[([^|\]]+)\|([^\]]+)\]', log)
    coverage = []
    for first, last, kind, attributes in rows:
        left, right = int(first, 16), int(last, 16) + 1
        if right <= START or left >= END:
            continue
        flags = {field.strip() for field in attributes.split('|')} - {''}
        if left >= right or (left | right) & 4095 or flags != {'WB'}:
            raise ValueError('Malformed or unexpected EFI attributes for the pool')
        coverage.append((max(START, left), min(END, right), kind.strip()))
    current, types = START, set()
    for left, right, kind in sorted(coverage):
        if left != current:
            raise ValueError('Missing or overlapping EFI pool descriptors')
        current = right
        types.add(kind)
    if current != END or len(types) != 1:
        raise ValueError('Incomplete or mixed EFI coverage')
    return types.pop()


def counters(log):
    reports = re.findall(r'OS MEMORY kernel=(\S+) arch=aarch64 page=4096 policy=baseline '
                         r'total_kib=(\d+) cma_kib=(\d+)', log)
    if len(reports) != 1:
        raise ValueError('Missing or ambiguous guest memory counter')
    version, total, cma = reports[0]
    return version, int(total), int(cma)


def buffers(section, operation):
    rows = re.findall(r'CYCLE ' + operation + r' bytes=(\d+) dma=(0x[0-9a-f]+)\b', section)
    result = [(int(address, 16), int(size)) for size, address in rows]
    for index, (base, size) in enumerate(result):
        if (base & 4095 or not START <= base <= END - size or
                any(b < base + size and base < b + s for b, s in result[:index])):
            raise ValueError('Overlapping or misplaced DMA buffer')
    return result


STEP = re.compile(r'CYCLE STEP (\d+) (\S+) total=(\d+) cma=(\d+) free=(\d+)')
BOUND = r'RAM OWNER BOUND base=(0x[0-9a-f]+) size=(0x[0-9a-f]+) driver=lab-cma-cycle\b'


def check_steps(log, name, total, cma):
    steps = list(STEP.finditer(log))
    if ([(m[1], m[2]) for m in steps] != [(str(i), label) for i in (1, 2, 3)
                                           for label in ('before', 'loaded', 'after')] or
            any((int(m[3]), int(m[4])) != (total, cma) for m in steps)):
        raise ValueError('Unexpected cycle counters or snapshot order')
    runs = []
    events = 9
    for index in (0, 3, 6):
        whole = index == 6
        aborted = name == 'abort' and not whole
        rejected = name in ('wrong', 'missing', 'blocked')
        active = not (aborted or rejected)
        order = [80, 256] if name == 'reverse' else [256, 80]
        expected = [] if rejected else [400] if whole else [256] if aborted else order
        before, during, after = steps[index:index + 3]
        incoming = log[before.end():during.start()]
        outgoing = log[during.end():after.start()]
        entries = buffers(incoming, 'BORROW')
        events += 2 * len(expected) + 1
        if ([size for _, size in entries] != [n * MIB for n in expected] or
                buffers(incoming, 'RETURN') != (entries if aborted else []) or
                buffers(outgoing, 'RETURN') != (entries[::-1] if active else [])):
            raise ValueError('Unexpected DMA borrow, rollback or return')
        if aborted:
            markers = ['BORROW', 'ABORT after-first', 'RETURN']
        elif rejected:
            markers = ['REJECT pool']
        elif whole:
            markers = ['BORROW', 'REACQUIRED pages=102400']
        else:
            markers = ['BORROW', 'BORROW', 'VERIFIED pages=86016']
        pattern = r'CYCLE (BORROW|RETURN|(?:REJECT|ABORT|VERIFIED|REACQUIRED) [^\s]+)'
        if (re.findall(pattern, incoming) != markers or
                re.findall(pattern, outgoing) != (['RETURN'] * len(expected) if active else [])):
            raise ValueError('Unexpected allocation lifetime or page count')
        bound = [(int(a, 16), int(b, 16)) for a, b in re.findall(BOUND, incoming)]
        if (bound != ([(START, SIZE)] if active else []) or
                incoming.count('RAM OWNER NO DRIVER') != int(not active) or
                incoming.find('RAM OWNER ') <= incoming.rfind('CYCLE ')):
            raise ValueError('Wrong observation of device ownership')
        free = [int(step[5]) for step in (before, during, after)]
        held = sum(expected) * 1024 if active else 0
        # CmaFree is global. It need not immediately return to its first value.
        # Round three must actually reacquire the entire exact 400 MiB pool.
        if (any(v % 4 or v > cma for v in free) or free[1] > cma - held or
                (active and free[1] >= min(free[0], free[2]))):
            raise ValueError(f'Unexpected CMA usage {free} in {name}')
        runs.append(dict(free_kib=free, dma=[hex(a) for a, _ in entries]))
    if log.count('CYCLE ') != events or log.count('RAM OWNER ') != 3:
        raise ValueError('Ambiguous cycle events or observer reports')
    return runs


def check(log, name):
    if (name not in CASES or log.count('EFI stub: Exiting boot services...') != 1 or
            log.count('PASS Linux ARM64 EFI memory') != 1 or
            re.search(r'FAIL |Kernel panic|Bad page state|BUG:|WARNING: CPU|Call trace:', log, re.I)):
        raise ValueError(f'Incomplete or unhealthy guest {name}')
    blocked = name == 'blocked'
    kind = pool_type(log)
    expected_kind = 'Reserved' if blocked else 'Conventional' if name == 'control' else 'Loader Data'
    failures = re.findall(r"OF: reserved mem: failed to allocate memory for node '([^']+)'", log)
    pools = re.findall(r'OF: reserved mem: 0x([0-9a-f]+)\.\.0x([0-9a-f]+) \((\d+) KiB\) map reusable high-pool\b', log)
    high = [(int(a, 16), int(b, 16) + 1, int(c)) for a, b, c in pools]
    version, total, cma = counters(log)
    if (kind != expected_kind or failures != (['high-pool'] if blocked else []) or
            high != ([] if blocked else [(START, END, SIZE // 1024)]) or
            cma != (80 if blocked else 480) * 1024 or total < cma or total % 4):
        raise ValueError(f'Wrong EFI or CMA profile in {name}')
    return dict(kernel=version, pool_efi_type=kind, total_kib=total, cma_kib=cma,
                rounds=check_steps(log, name, total, cma))


def collect(work, code, memory, cpus):
    for name in CASES:
        check_tree(parse_fdt((work / name / 'CASE.DTB').read_bytes()), name)
    runs = {name: check((work / (name + '.log')).read_text(errors='replace'), name) for name in CASES}
    shared = ('LINUX.EFI', 'INITRD.GZ', 'HOLD.EFI', 'BLOCK.EFI')
    hashes = {key: digest(work / 'control' / key) for key in shared}
    if (any(digest(work / name / key) != hashes[key] for name in CASES for key in shared) or
            len({report['kernel'] for report in runs.values()}) != 1 or
            len({digest(work / name / 'CASE.DTB') for name in ('control', 'loader', 'blocked')}) != 1):
        raise ValueError('Guest files differ unexpectedly')
    hashes['AAVMF'] = digest(code)
    delta = runs['loader']['total_kib'] - runs['blocked']['total_kib']
    if (not BALANCE <= delta <= SIZE // 1024 or
            any(abs(run['total_kib'] - runs['control']['total_kib']) > 4
                for name, run in runs.items() if name != 'blocked')):
        raise ValueError('Unexpected net difference in MemTotal')
    return dict(scope='AAVMF and QEMU only; no platform security service or device DMA.',
                memory_mib=memory, cpus=cpus, base=hex(START), size_kib=SIZE // 1024, hashes=hashes,
                loader_vs_blocked_kib=delta, runs=runs)


def summarize(*reports):
    """Retain comparable totals, configuration and observations, omitting host paths and serial logs."""
    if not reports:
        raise ValueError('Missing cycle report')
    first = reports[0]
    common = {k: first[k] for k in ('scope', 'hashes', 'base', 'size_kib')}
    kernel = first['runs']['control']['kernel']
    profiles = []
    for report in reports:
        if (any(report[k] != v for k, v in common.items()) or set(report['runs']) != set(CASES) or
                any(row['kernel'] != kernel for row in report['runs'].values()) or
                any((p['memory_mib'], p['cpus']) == (report['memory_mib'], report['cpus']) for p in profiles)):
            raise ValueError('Incompatible or duplicate virtual profile')
        cases = {}
        for name, row in report['runs'].items():
            cases[name] = dict(pool_efi_type=row['pool_efi_type'], total_kib=row['total_kib'],
                               cma_kib=row['cma_kib'], borrowed_by_round=[len(r['dma']) for r in row['rounds']],
                               reacquired_kib=SIZE // 1024 if row['rounds'][2]['dma'] == [hex(START)] else 0)
        profiles.append(dict(memory_mib=report['memory_mib'], cpus=report['cpus'],
                             loader_vs_blocked_kib=report['loader_vs_blocked_kib'],
                             loader_rounds=report['runs']['loader']['rounds'], cases=cases))
    return dict(**common, kernel=kernel, profiles=profiles)


def run(kernel, fixture, code, memory, cpus, jobs):
    work = prepare(kernel, fixture, memory, cpus)
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        futures = [pool.submit(boot, work, code, memory, cpus, name) for name in CASES]
        for future in futures:
            future.result()
    report = collect(work, code, memory, cpus)
    (work / 'results.json').write_text(json.dumps(report, indent=2) + '\n', encoding='ascii')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path)
    parser.add_argument('fixture', type=Path)
    parser.add_argument('--code', type=Path, default=Path('/usr/share/AAVMF/AAVMF_CODE.fd'))
    parser.add_argument('--memory-mib', type=int, choices=(6400, 7168), default=7168)
    parser.add_argument('--smp', type=int, choices=(2, 8), default=2)
    parser.add_argument('--jobs', type=int, choices=range(1, 5), default=2)
    args = parser.parse_args()
    run(args.kernel.resolve(), args.fixture.resolve(), args.code.resolve(), args.memory_mib, args.smp, args.jobs)
