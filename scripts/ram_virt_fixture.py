# SPDX-License-Identifier: BSD-2-Clause
"""Synthetic LK memory handoff for QEMU only. Contains no dumps, device IDs or bootargs."""
from pathlib import Path
import struct
import subprocess

import inspect_lk_memory as lk
from ram_virt_guards import Guard, MIDDLE, separate
import linux_map_types as types

TEMPLATE = Path(__file__).resolve().parent / 'qemu-hardware/lk-synthetic.dts'
# Split the nine public F.72 fixed unions into 16 resources, only two log
# ranges mapped WB. The other names are deliberately generic where allowed.
FIXED = (
    ('dramc-rk0', 0xbffff000, 0x1000),
    ('dramc-rk1', 0x1bffff000, 0x1000),
    ('fixed3', 0x7fc00000, 0x400000),
    ('log4', 0x7fa00000, 0x41000),
    ('fixed5', 0x7e000000, 0x10000),
    ('log6', 0x7fbc0000, 0x40000),
    ('fixed7', 0x48a00000, 0x200000),
    ('fixed8', 0xbff70000, 0x80000),
    ('fixed9', 0xbff00000, 0x40000),
    ('fixed10', 0x7f800000, 0x200000),
    ('SSPM-reserved', 0x7fac0000, 0x100000),
    ('fixed12', 0x78800000, 0x5800000),
    ('fixed13', 0x47c80000, 0x10000),
    ('fixed14', 0x47c90000, 0xe0000),
    ('fixed15', 0x47d70000, 0x10000),
    ('framebuffer', 0x76520000, 0x22e0000),
)
TEMP = (
    ('pl-bootarg', 0x47dd0000, 0x200000),
    ('lk_addr_mb', 0x48000000, 0x400000),
    ('scratch_addr_mb', 0x48c00000, 0x8000000),
    ('ramdisk_addr_mb', 0x51c00000, 0x4000000),
    ('dtb_kernel_addr_mb', 0x57300000, 0x80000),
    ('kernel_addr_mb', 0x40080000, 0x7c00000),  # Row 21 in the owner mutation tests.
    ('logo_db_addr_pa', 0x7e800000, 0x1000000),
)
MAPPED = {'log4', 'log6', 'pl-bootarg', 'dtb_kernel_addr_mb'}
# Preserve the 256 MiB subrange as a distinct free block of rank 1.
SEGMENTS = [(0x40000000, 0xc0000000), (0xc0000000, 0xd0000000), (0xd0000000, 0x1c0000000)]
FDT_BYTES = 241386


def handoff_sources():
    owners = FIXED + TEMP
    blocks = bytearray(22552)
    ranks = bytearray(72)
    struct.pack_into('<I4xQQQQ', ranks, 0, 2, 0x40000000, 0x80000000, 0xc0000000, 0x100000000)
    spans = lk.disjoint([(base, base + size) for _, base, size in owners])
    free = lk.subtract(SEGMENTS, spans)
    if len(free) != 14 or len(owners) != 23:
        raise ValueError('Unexpected synthetic LK geometry')
    struct.pack_into('<I', blocks, 0, len(free))
    for i, (start, end) in enumerate(free):
        struct.pack_into('<QQI', blocks, 8 + 24*i, start, end-start, int(start >= 0xc0000000))
    struct.pack_into('<III', blocks, 3080, 0x99999999, 2, len(owners))
    nodes = []
    for i, (name, base, size) in enumerate(owners):
        struct.pack_into('<QQI128s', blocks, 3096 + 152*i, base, size, name in MAPPED, name.encode('ascii'))
        if i < len(FIXED):
            flags = '' if name in MAPPED else 'no-map; '
            if name == 'SSPM-reserved':
                flags += 'compatible = "mediatek,SSPM-reserved"; '
            nodes.append(f'  mblock-{i+1}-{name} {{ {flags}reg = /bits/ 64 <{base:#x} {size:#x}>; }};')
    return bytes(ranks), bytes(blocks), '\n'.join(nodes)


# These are inputs to the native profile checks, never peripheral models. The
# QEMU-only firmware has no MSDC driver and does not access these MMIO addresses.
EXTEND = '''
&{/memory} {
  tee_reserved_mem = [00 00 f0 bf 00 00 00 00 00 00 04 00 00 00 00 00];
};
&{/chosen} {
  atag,videolfb = [00 00 52 76 00 00 00 00 01 00 00 00 00 00 00 00 00 00 2e 02];
  linux,initrd-start = <0x51c00000>;
  linux,initrd-end = <0x51c0002e>;
};
&{/soc} {
  toprgu@10007000 { reg = <0 0x10007000 0 0x1000>; };
  interrupt-controller@0c000000 { reg = <0 0x0c000000 0 0x40000>, <0 0x0c040000 0 0x200000>; };
};
&{/ssmr} { /delete-property/ status; };
&{/reserved-memory/ssmr-reserved-cma_memory} {
  /delete-property/ test-flag;
  /delete-property/ linux,phandle;
};
&{/reserved-memory} {
  /delete-node/ barrier-a;
  /delete-node/ mblock-11-SSPM-reserved;
  /delete-node/ rank0-end;
  /delete-node/ mblock-2-dramc-rk1;
'''


def low_ranges(window):
    """Select synthetic tails, optionally splitting 18 or 29 cells with page holes."""
    if window == Guard.LIMIT:
        return separate(low_ranges((0, 31))[1:-1])
    if isinstance(window, Guard):
        return separate(low_ranges(MIDDLE))
    if not isinstance(window, tuple) or len(window) != 2 or not all(type(i) is int for i in window):
        raise ValueError('Invalid virtual range selector')
    first, count = window
    if count not in (0, 17, 18, 31) or not 0 <= first <= 31 - count or (not count and first):
        raise ValueError('Outside the virtual low memory matrix')
    return [(end - (10 << 20), end) for end in range(0x58000000 + (first << 24),
                                                    0x58000000 + ((first + count) << 24), 1 << 24)]


def make_handoff(work, *, low_windows=None):
    ranks, blocks, nodes = handoff_sources()
    (work / 'orig_dram_info').write_bytes(ranks)
    (work / 'mblock_info').write_bytes(blocks)
    # Define SD supply links first. The LK template supplies the full infra clock names.
    sd = TEMPLATE.with_name('sd-profile.dtsi').read_text()
    source = TEMPLATE.read_text().replace('/dts-v1/;', '/dts-v1/;\n' + sd, 1)
    source += EXTEND + nodes + '\n};\n'
    if low_windows is not None:
        low_ranges(low_windows)
        if low_windows == Guard.LIMIT:
            version, first, count = 3, 1, 29
        elif isinstance(low_windows, Guard):
            version, first, count = 2, *MIDDLE
        else:
            version, first, count = 1, *low_windows
        tag = f'51 56 4c {version:02x} {first:02x} {count:02x}'
        source += f'&{{/chosen}} {{ oppo-lab,virt-low-windows = [{tag}]; }};\n'
    (work / 'handoff.dts').write_text(source)
    subprocess.run(['dtc', '-Wno-unique_unit_address', '-Wno-unit_address_vs_reg',
                    '-Wno-unit_address_format', '-Wno-status_is_string',
                    '-S', str(FDT_BYTES), '-I', 'dts', '-O', 'dtb', 'handoff.dts', '-o', 'handoff.dtb'],
                   check=True, cwd=work)
    raw = (work / 'handoff.dtb').read_bytes()
    if len(raw) != FDT_BYTES or types.check_layout(raw)['fdt_rounded_kib'] != 236:
        raise ValueError('Synthetic FDT coverage changed')
    return raw
