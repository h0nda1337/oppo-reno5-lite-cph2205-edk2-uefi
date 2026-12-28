#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Generate or check the lab 48 per-block read checks for an offline update."""
import argparse
import hashlib
import json
import struct
from pathlib import Path

import pack_windows_sd as sd
import pack_windows_update as patch

NAME = 'CRC4K.BIN'
STEP = 4096
SLICE = struct.Struct('<16I')


def part_table(path, count, rows, include_checks=False):
    """Read in packed order. Verify each original row before splitting it."""
    names = patch.files(count)
    allowed = set(names) | {'INDEX.BIN'}
    if include_checks:
        allowed.add(NAME)
    sd.require({p.name for p in path.iterdir()} == allowed, 'Unexpected or missing file')
    checks = bytearray(count * SLICE.size)
    info = {}
    used = (x for x in sd.ENTRY.iter_unpack(rows) if x[0])
    pos = 0
    for name, size in names.items():
        digest = hashlib.sha256()
        with sd.regular(path / name) as src:
            for _ in range(size // sd.PAGE):
                data = src.read(sd.PAGE)
                sd.require(len(data) == sd.PAGE, 'Short page')
                sd.require(next(used, None) == (pos + 1, sd.checksum(data)), 'Page mismatch')
                digest.update(data)
                view = memoryview(data)
                crc = [sd.checksum(view[i:i+STEP]) for i in range(0, sd.PAGE, STEP)]
                SLICE.pack_into(checks, pos * SLICE.size, *crc)
                pos += 1
            sd.require(src.read(1) == b'', 'Oversized part')
        info[name] = dict(bytes=size, sha256=digest.hexdigest())
    sd.require(pos == count and next(used, None) is None, 'Page count')
    return checks, info


def digest(buf):
    return dict(bytes=len(buf), sha256=hashlib.sha256(buf).hexdigest())


def build(parent, child, verify):
    sd.require(parent.resolve() != child.resolve(), 'Use separate lab directories')
    base, update = patch.read_index(parent), patch.read_index(child)
    total, prior = sd.load_index(base)
    count, edits = patch.decode(base, update)
    result = child / NAME
    sd.require(verify or not result.exists(), 'Refusing to replace an existing block table')
    checks, _ = part_table(parent, total, prior)
    more, files = part_table(child, count, edits, verify)
    checks.extend(more)
    sd.require(base == patch.read_index(parent) and update == patch.read_index(child),
               'Index changed during packaging')
    if not verify:
        with result.open('xb') as out:
            sd.require(out.write(checks) == len(checks), 'Short write')
    with sd.regular(result) as f:
        sd.require(f.read(len(checks) + 1) == checks, 'Wrong block table')
    files['INDEX.BIN'] = digest(update)
    files[NAME] = digest(checks)
    return dict(schema=3, base_index_sha256=digest(base)['sha256'], update_pages=count,
                update_bytes=sum(f['bytes'] for f in files.values()), files=files)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('parent', type=Path, help='Offline W11LAB46')
    parser.add_argument('child', type=Path, help='Offline W11LAB48 packed with pack_windows_update.py')
    parser.add_argument('--check', action='store_true', help='Only compare against CRC4K.BIN')
    args = parser.parse_args()
    print(json.dumps(build(args.parent, args.child, args.check), indent=2))


if __name__ == '__main__':
    main()
