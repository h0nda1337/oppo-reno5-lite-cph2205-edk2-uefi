#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build host test inputs from independent geometry or a QEMU UART trace."""
import argparse
from pathlib import Path

import ram_virt_checks as rv
from test_ram_virt import model


def tables(rows, synthetic):
    """Expand the minimal model's WB capabilities to the native GCD partition."""
    for kind, number, (a, b), attr in rows:
        if kind != 'G' or not synthetic or not attr & 8:
            yield kind, number, (a, b), attr
            continue
        mapped = rv.FRAMEBUFFER + rv.LOGS
        if number == 2:
            yield kind, number, (a, b), 0x8000000000026009
        else:
            for part in rv.lk.subtract([(a, b)], mapped):
                yield kind, number, part, 0x8700000000000009
            for start, end in mapped:
                if a <= start < end <= b:
                    yield kind, number, (start, end), 0x8700000000026009


def final_map(entries):
    """Model the EFI stub allocation. Pad with legal descriptor splits."""
    base = 0x1bfff9000
    out = []
    for kind, n, (a, b), attr in entries:
        if a <= base and base + 8192 <= b and n == 7:
            if a < base:
                out.append((kind, n, (a, base), attr))
            out.append((kind, 9, (base, base + 8192), 9))
            if base + 8192 < b:
                out.append((kind, n, (base + 8192, b), attr))
        else:
            out.append((kind, n, (a, b), attr))
    while len(out) < 102:
        for i, (kind, n, (a, b), attr) in enumerate(out):
            if n == 7 and b - a >= 8192:
                out[i:i+1] = [(kind, n, (a, a+4096), attr), (kind, n, (a+4096, b), attr)]
                break
        else:
            raise ValueError('No space for sample descriptor splits')
    if not 4096 < len(out) * 48 + 64 <= 8192:
        raise ValueError('Unexpected merged map length')
    return out


def emit(lines, synthetic):
    report = rv.check_trace(lines, 'slot')
    _, stages = rv.decode(lines)
    print('static const struct row rows[] = {')
    for stage, entries in stages.items():
        for k, n, (a, b), attr in sorted(tables(entries, synthetic), key=lambda e: (e[0], e[2])):
            # Keep the ordinary profile free of the virtual disk. The same
            # fixture also exercises the separately compiled replay path.
            if k == 'E' and n == 2 and (a, b) == rv.DISK:
                print('#ifndef OPPO_VIRT_REPLAY')
                print(f"    {{'E',{stage},7,0x{a:x}ULL,0x{b:x}ULL,9}},")
                print('#else')
            print(f"    {{'{k}',{stage},{n},0x{a:x}ULL,0x{b:x}ULL,0x{attr:x}ULL}},")
            if k == 'E' and n == 2 and (a, b) == rv.DISK:
                print('#endif')
    print('};')
    final = final_map(stages[5])
    names = ('Reserved', 'Loader Code', 'Loader Data', 'Boot Code', 'Boot Data', 'Runtime Code',
             'Runtime Data', 'Conventional', 'Unusable', 'ACPI Reclaim')
    rt = ''.join(f'{a >> 16:05X}{(b-a) >> 16:05X}{n}' for _, n, (a, b), _ in final if n in (5, 6))
    rsdp, = rv.select(stages[5], 'E', ids=[9])
    print(f'#define TEST_TOKEN "{rt}"')
    print(f'#define TEST_RSDP "{rsdp[0] >> 12}"')
    print(f'#define TEST_BEFORE {report["maps"]["pre_sweep"]["conventional_kib"]}')
    print('static const char final_log[] =')
    log = ['MemMap Address : 0x00000001bfff9040', f'MemMap Size : 0x{len(final)*48:x}',
           'MemMap Desc. Size : 0x30', 'MemMap Desc. Version : 0x1', 'Processing EFI memory map:']
    for _, n, (a, b), attr in final:
        flags = {9: 'WB|UC', 0: ' ', rv.RUN | 9: 'RUN|WB|UC'}[attr]
        log.append(f'0x{a:016x}-0x{b-1:016x} [{names[n]}|{flags}]')
    log.append(f'ACPI 2.0=0x{rsdp[0]:x} MEMATTR=0x0')
    for line in log:
        print(f'    "efi: {line}\\n"')
    print(';')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--trace', type=Path, help='Optional local five-step SLOT replay from QEMU')
    args = parser.parse_args()
    emit(args.trace.read_text().splitlines() if args.trace else model('slot'), not args.trace)
