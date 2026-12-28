# SPDX-License-Identifier: BSD-2-Clause
"""Build only the ARM64 KMDF + VHF touch source driver. No installation or signing."""
import argparse
from pathlib import Path
import subprocess
import struct


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
FIRMWARE = ROOT / 'OppoReno5LitePkg/Include'
CFLAGS = """
/nologo /clang:-Wno-nonportable-include-path /clang:-Wno-pragma-pack /clang:-Wno-invalid-token-paste
--target=aarch64-pc-windows-msvc /TC /std:c17 /O2 /Zl /GS /W3 /Zp8 /kernel /guard:cf
/D_ARM64_=1 /DARM64=1 /DWINNT=1 /D_WIN32_WINNT=0x0A00 /DNTDDI_VERSION=0x0A000010
/D_KERNEL_MODE=1 /DNT_PROCESSOR_GROUPS=1 /DWIN32_LEAN_AND_MEAN=1
/DDEPRECATE_DDK_FUNCTIONS=1 /D_CRT_USE_BUILTIN_OFFSETOF=1
""".split()
LDFLAGS = """
/nologo /machine:arm64 /driver /base:0x1c0000000 /tsaware:no /subsystem:native,10.0
/osversion:10.0 /nodefaultlib /entry:FxDriverEntry /incremental:no /dynamicbase /nxcompat
/guard:cf /release /opt:ref /opt:icf /timestamp:0
""".split()


def build(kit, output, pointer=False):
    out = output.resolve()
    root = kit.resolve(strict=True)
    include = root / 'Include/10.0.26100.0'
    lib = root / 'Lib/10.0.26100.0/km/arm64'
    kmdf = root / 'Include/wdf/kmdf/1.33'
    framework = root / 'Lib/wdf/kmdf/ARM64/1.33'
    if out == ROOT or ROOT in out.parents or out.exists():
        raise ValueError('Choose a new private output folder outside the repository')
    if not all(path.is_file() for path in (include / 'shared/vhf.h', kmdf / 'wdf.h',
                                           lib / 'vhfkm.lib', framework / 'wdfdriverentry.lib')):
        raise ValueError('Expected WDK 26100, ARM64 libraries and KMDF 1.33')
    pack = out / 'driver'
    out.mkdir()
    pack.mkdir()
    obj = out / 'oetp.obj'
    binary = pack / 'oetp.sys'
    mode = ['/DOETP_POINTER=1'] if pointer else []
    subprocess.run(['clang-cl', *CFLAGS, *mode, f'/imsvc{include / "km"}', f'/imsvc{include / "km/crt"}',
                    f'/imsvc{include / "shared"}', f'/imsvc{kmdf}', '/DKMDF_VERSION_MINOR=33',
                    '/DKMDF_VERSION_MAJOR=1', '/DKMDF_MINIMUM_VERSION_REQUIRED=33',
                    f'/I{HERE}', f'/I{FIRMWARE}', '/c', HERE / 'oetp.c', f'/Fo{obj}'],
                   cwd=out, check=True)
    subprocess.run(['lld-link', *LDFLAGS, f'/out:{binary}', f'/map:{out / "oetp.map"}',
                    obj, f'/libpath:{lib}', 'bufferoverflowfastfailk.lib', 'ntoskrnl.lib',
                    f'/libpath:{framework}', 'vhfkm.lib', 'wdfdriverentry.lib', 'wdfldr.lib',
                    'hal.lib', 'libcntpr.lib'], cwd=out, check=True)
    data = binary.read_bytes()
    pe, = struct.unpack_from('<I', data, 60)
    if data[pe:pe + 6] != b'PE\0\0\x64\xaa' or struct.unpack_from('<H', data, pe + 24 + 68)[0] != 1:
        raise ValueError('Expected an ARM64 native image')
    text = (HERE / 'oetp.inf').read_text('ascii')
    if pointer:
        text = text.replace('0.48.0.3', '0.48.0.7').replace(
            'FT3518 touchscreen (lab)', 'FT3518 single-contact pointer (lab)')
        if '0.48.0.7' not in text or 'single-contact pointer' not in text:
            raise ValueError('Unexpected touch package template')
    (pack / 'oetp.inf').write_bytes(text.replace('\n', '\r\n').encode('ascii'))
    print('Built unsigned touch driver', binary)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kit', required=True, type=Path, help='Directory containing Include and Lib')
    parser.add_argument('--output', required=True, type=Path, help='New private directory')
    parser.add_argument('--pointer', action='store_true',
                        help='Translate one FT3518 finger to an absolute mouse and wheel')
    args = parser.parse_args()
    build(args.kit, args.output, args.pointer)
