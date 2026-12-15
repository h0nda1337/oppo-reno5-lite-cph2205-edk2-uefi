#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Measure reference 4.19 arm64 header constants without building or running a kernel."""
import argparse
import json
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory


def autoconf(config):
    """Translate the enabled options of a saved .config for the header probe."""
    macros = {}
    for line in config.splitlines():
        if not line.startswith('CONFIG_'):
            continue
        match = re.fullmatch(r'(CONFIG_\w+)=(y|m|0x[0-9a-fA-F]+|-?\d+|"(?:[^"\\]|\\.)*")', line, re.ASCII)
        if not match:
            raise ValueError('Unexpected configuration syntax')
        name, value = match.groups()
        if name in macros:
            raise ValueError('Repeated option: ' + name)
        macros[name] = value
    if not re.fullmatch(r'[1-9]\d{0,4}', macros.get('CONFIG_HZ', '')):
        raise ValueError('Expected a positive CONFIG_HZ')
    lines = []
    for name, value in macros.items():
        if value == 'm':
            name += '_MODULE'
        if value in ('y', 'm'):
            value = '1'
        lines.append(f'#define {name} {value}\n')
    return ''.join(lines), macros['CONFIG_HZ']


def measure(tree, config, work):
    """Use Kbuild's generic include lists and bounds source, with private outputs."""
    arch = tree / 'arch/arm64/include'
    generated = work / 'include/generated'
    generated.mkdir(parents=True)
    headers = work / 'arch/arm64/include/generated'
    for subdir in ('asm', 'uapi/asm'):
        entries = (arch / subdir / 'Kbuild').read_text()
        dest = headers / subdir
        dest.mkdir(parents=True)
        for header in re.findall(r'^generic-y\s*\+=\s*([a-zA-Z0-9_-]+\.h)\s*$', entries, re.M):
            (dest / header).write_text(f'#include <asm-generic/{header}>\n')
    definitions, hz = autoconf(config)
    (generated / 'autoconf.h').write_text(definitions)
    timer = subprocess.check_output(['bc', '-q', tree / 'kernel/time/timeconst.bc'],
                                    input=hz + '\n', text=True)
    (generated / 'timeconst.h').write_text(timer)
    cc = ['clang', '--target=aarch64-linux-gnu', '-std=gnu89', '-nostdlibinc', '-ffreestanding',
          '-fno-pic', '-O2', '-D__KERNEL__', '-include', tree / 'include/linux/kconfig.h']
    for path in (arch, headers, tree / 'include', work / 'include', arch / 'uapi',
                 headers / 'uapi', tree / 'include/uapi', generated / 'uapi'):
        cc.extend(['-I', path])
    assembly = subprocess.check_output([*cc, '-S', tree / 'kernel/bounds.c', '-o', '-'], text=True)
    bounds = re.findall(r'"->(\w+) [#$]?(\d+) ', assembly)
    if not {'NR_PAGEFLAGS', 'MAX_NR_ZONES', 'SPINLOCK_SIZE'} <= {k for k, _ in bounds}:
        raise ValueError('Could not generate kernel bounds')
    (generated / 'bounds.h').write_text(''.join(f'#define {k} {v}\n' for k, v in bounds))

    # The lengths of these ELF symbols are compile-time constants. No target
    # executable is linked and nothing is installed on the device.
    fields = dict(page_struct_bytes='sizeof(struct page)', page_align_bytes='__alignof__(struct page)',
                  page_bytes='PAGE_SIZE', section_shift='SECTION_SIZE_BITS', pmd_shift='PMD_SHIFT')
    probe = '#include <linux/mm_types.h>\n#include <asm/sparsemem.h>\n#include <asm/pgtable-hwdef.h>\n'
    probe += ''.join(f'const unsigned char layout_{k}[{v}] = {{0}};\n' for k, v in fields.items())
    obj = work / 'layout.o'
    subprocess.run([*cc, '-c', '-x', 'c', '-', '-o', obj], input=probe, text=True, check=True)
    table = subprocess.check_output(['llvm-nm', '--print-size', '--defined-only', obj], text=True)
    sizes = {name: int(size, 16) for size, name in
             re.findall(r'^[0-9a-fA-F]+ ([0-9a-fA-F]+) R layout_(\w+)$', table, re.M)}
    if sizes.keys() != fields.keys():
        raise ValueError('Incomplete arm64 layout probe')
    return sizes


def reference_layout(tree, config):
    base = Path(__file__).resolve().parents[1] / '.build'
    base.mkdir(exist_ok=True)
    with TemporaryDirectory(prefix='arm64-layout-', dir=base) as tmp:
        return measure(tree.resolve(), config, Path(tmp))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('tree', type=Path, help='OPPO mt6779 4.19 source tree')
    parser.add_argument('config', type=Path, help='Private reference configuration')
    args = parser.parse_args()
    print(json.dumps(reference_layout(args.tree, args.config.read_text()), sort_keys=True))


if __name__ == '__main__':
    main()
