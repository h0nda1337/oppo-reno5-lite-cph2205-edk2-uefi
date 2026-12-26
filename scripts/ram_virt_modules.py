# SPDX-License-Identifier: BSD-2-Clause
"""Build modules and a deterministic newc archive for diskless ARM64 guests."""
import gzip
import re
import shutil
import subprocess

import ram_virt_direct as d
from ram_virt_checks import require
from recovery_image import Entry, pack_newc


def modules(work, headers, sources):
    require(sources and all(re.fullmatch(r'[a-z][a-z_0-9]*', name) and
                            d.SOURCE.parent in path.resolve().parents for name, path in sources.items()),
            'Unexpected guest sources')
    mod = work / 'modules'
    mod.mkdir()
    for name, path in sources.items():
        shutil.copyfile(path / (name + '.c'), mod / (name + '.c'))
    (mod / 'Kbuild').write_text('obj-m += ' + ' '.join(name + '.o' for name in sources) + '\n')
    subprocess.run(['make', '-s', '-j2', '-C', headers.resolve(), 'ARCH=arm64',
                    'CROSS_COMPILE=aarch64-linux-gnu-', 'M=' + str(mod.resolve()),
                    'KCFLAGS=-ffile-prefix-map=' + str(mod.resolve()) + '=virt-module', 'modules'],
                   stdout=subprocess.DEVNULL, check=True, timeout=240)
    files = {}
    for name in sources:
        data = (mod / (name + '.ko')).read_bytes()
        require(data[:6] == b'\x7fELF\x02\x01' and data[16:20] == b'\x01\x00\xb7\x00' and
                b'vermagic=6.12.117+deb13-arm64 ' in data, 'Unexpected guest module target')
        require(bytes(str(mod.resolve()), 'utf8') not in data, 'Non-reproducible local build path')
        files[name + '.ko'] = data
    return files


def pack(work, guests):
    require(guests and all(re.fullmatch(r'[a-z][a-z_0-9]*\.ko', name) for name in guests),
            'Unexpected guest file names')
    files = {'init': (work / 'init').read_bytes(), **guests}
    entries = []
    for i, name in enumerate([*files, 'proc', 'sys', 'dev'], 1):
        mode = 0o040755 if name not in files else 0o100755 if name == 'init' else 0o100644
        attrs = (i, mode, 0, 0, 2 if name not in files else 1, 0, 0, 0, 0, 0, 0, 0, 0)
        entries.append(Entry(name, attrs, files.get(name, b'')))
    raw = pack_newc(entries)
    data = subprocess.check_output(['gzip', '-n'], input=raw)
    require(gzip.decompress(data) == raw, 'Corrupt virtual archive')
    rd = work / 'initrd'
    rd.write_bytes(data)
    return rd, {name: d.v.digest(blob) for name, blob in files.items()}
