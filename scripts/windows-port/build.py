# SPDX-License-Identifier: BSD-2-Clause
"""Build only the original ARM64 lab miniport. No installation or signing."""
import argparse
from pathlib import Path
import subprocess
import struct


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
READER = ROOT / 'OppoReno5LitePkg/Drivers/OppoBdsDxe'
CFLAGS = """
/nologo /clang:-Wno-nonportable-include-path /clang:-Wno-pragma-pack /clang:-Wno-invalid-token-paste
--target=aarch64-pc-windows-msvc /TC /std:c17 /O2 /Zl /GS /W3 /Zp8 /kernel /guard:cf
/D_ARM64_=1 /DARM64=1 /DWINNT=1 /D_WIN32_WINNT=0x0A00 /DNTDDI_VERSION=0x0A000010
/D_KERNEL_MODE=1 /DNT_PROCESSOR_GROUPS=1 /DWIN32_LEAN_AND_MEAN=1
/DDEPRECATE_DDK_FUNCTIONS=1 /D_CRT_USE_BUILTIN_OFFSETOF=1
""".split()
LDFLAGS = """
/nologo /machine:arm64 /driver /base:0x1c0000000 /tsaware:no /subsystem:native,10.0
/osversion:10.0 /nodefaultlib /entry:GsDriverEntry /incremental:no /dynamicbase /nxcompat
/guard:cf /release /opt:ref /opt:icf /timestamp:0
""".split()


def build(kit, output, prep=False, sliced=False):
    out = output.resolve()
    include = kit.resolve(strict=True) / 'Include/10.0.26100.0'
    lib = kit.resolve() / 'Lib/10.0.26100.0/km/arm64'
    if out == ROOT or ROOT in out.parents or out.exists():
        raise ValueError('Choose a new private output folder outside the repository')
    if not (include / 'km/storport.h').is_file() or not (lib / 'storport.lib').is_file():
        raise ValueError('Expected the 26100 WDK, including the ARM64 libraries')
    pack = out / 'driver'
    out.mkdir()
    pack.mkdir()
    stem = 'oesd48' if sliced else 'oelab'
    obj = out / (stem + '.obj')
    binary = pack / (stem + '.sys')
    flags = ['/DOPPO_OFFLINE_PREP=1'] if prep else []
    if sliced:
        flags.append('/DOPPO_WINDOWS_TOUCH_LAB=1')
    subprocess.run(['clang-cl', *CFLAGS, *flags, f'/imsvc{include / "km"}',
                    f'/imsvc{include / "km/crt"}', f'/imsvc{include / "shared"}',
                    f'/I{HERE}', f'/I{READER}', '/c', HERE / 'oelab.c', f'/Fo{obj}'],
                   cwd=out, check=True)
    subprocess.run(['lld-link', *LDFLAGS, f'/out:{binary}', f'/map:{obj.with_suffix(".map")}',
                    obj, f'/libpath:{lib}', 'bufferoverflowfastfailk.lib',
                    'ntoskrnl.lib', 'storport.lib', 'hal.lib'], cwd=out, check=True)
    data = binary.read_bytes()
    pe, = struct.unpack_from('<I', data, 60)
    if data[pe:pe + 6] != b'PE\0\0\x64\xaa' or struct.unpack_from('<H', data, pe + 24 + 68)[0] != 1:
        raise ValueError('Expected an ARM64 native image')
    inf = stem + '.inf'
    (pack / inf).write_bytes((HERE / inf).read_text('ascii').replace('\n', '\r\n').encode('ascii'))
    print('Built unsigned ARM64 driver', binary, 'offline preparation records', prep)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kit', required=True, type=Path, help='Directory containing Include and Lib')
    parser.add_argument('--output', required=True, type=Path, help='New private directory')
    parser.add_argument('--offline-prep', action='store_true', help='Tagged RAM sectors for VM preparation')
    parser.add_argument('--sliced', action='store_true', help='Build the W48 4 KiB storage miniport')
    args = parser.parse_args()
    build(args.kit, args.output, args.offline_prep, args.sliced)
