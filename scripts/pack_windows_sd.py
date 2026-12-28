#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Pack an offline GPT *file* into verified, sparse FAT32 pieces for the boot lab.

Use only with a locally prepared, unmounted disk image. No block devices,
drive selection, firmware writes or changes to the input file.
"""
import argparse
import binascii
import errno
import hashlib
import json
import os
from pathlib import Path
import stat
import struct
import uuid

SECTOR = 512
PAGE = 65536
PAGES = (66 << 30) // PAGE
SIZE = PAGE * PAGES
PER_PART = (1 << 30) // PAGE
MAX_PARTS = 28
PILOT = (16 << 20) // PAGE
MAGIC = b'W11SD046'
HEADER = struct.Struct('<8s7I28x')
ENTRY = struct.Struct('<II')
ZERO = bytes(PAGE)
ESP_GUID = uuid.UUID('c12a7328-f81f-11d2-ba4b-00a0c93ec93b')
MSR_GUID = uuid.UUID('e3c9e316-0b5c-4db8-817d-f92df00215ae')
BASIC_GUID = uuid.UUID('ebd0a0a2-b9e5-4433-87c0-68b6b72699c7')
LAYOUT = ((ESP_GUID, 2048, 526335), (MSR_GUID, 526336, 559103),
          (BASIC_GUID, 559104, SIZE // SECTOR - 2049))


def require(ok, message):
    if not ok:
        raise ValueError(message)


def checksum(data):
    return binascii.crc32(data) & 0xffffffff


def regular(path):
    require(not path.is_symlink() and path.is_file(), 'Expected a regular file')
    stream = path.open('rb')
    if not stat.S_ISREG(os.fstat(stream.fileno()).st_mode):
        stream.close()
        raise ValueError('Not a regular file')
    return stream


def read_at(f, offset, length):
    f.seek(offset)
    data = f.read(length)
    require(len(data) == length, 'Short input')
    return data


def layout(f):
    require(os.fstat(f.fileno()).st_size == SIZE, 'Expected a 66 GiB logical GPT')
    mbr = read_at(f, 0, SECTOR)
    require(mbr[450] == 0xee and mbr[510:] == b'\x55\xaa', 'Missing protective MBR')
    end = SIZE // SECTOR - 1
    copies = []
    for current, other, pos in ((1, end, 2), (end, 1, end - 32)):
        head = read_at(f, SECTOR * current, 92)
        sig, version, length, crc, reserved, lba, back, first, last, guid, table, count, step, digest = \
            struct.unpack('<8sIIIIQQQQ16sQIII', head)
        require((sig, version, length, reserved, lba, back, first, last, table, count, step) ==
                (b'EFI PART', 65536, 92, 0, current, other, 34, end - 33, pos, 128, 128), 'GPT shape')
        require(crc == checksum(head[:16] + bytes(4) + head[20:]), 'GPT header CRC')
        entries = read_at(f, table * SECTOR, count * step)
        require(checksum(entries) == digest, 'GPT entry CRC')
        copies.append((guid, entries))
    require(copies[0] == copies[1], 'Inconsistent GPT copies')
    guids = {bytes(16), guid}
    require(len(guids) == 2 and not any(entries[384:]), 'Unexpected GPT entries')
    for i, (kind, start, stop) in enumerate(LAYOUT):
        actual, unique, a, b = struct.unpack_from('<16s16sQQ', entries, 128 * i)
        require((actual, a, b) == (kind.bytes_le, start, stop) and unique not in guids, 'GPT partition')
        guids.add(unique)
    for sector, off, magic in ((2048, 82, b'FAT32   '), (559104, 3, b'NTFS    ')):
        bpb = read_at(f, sector * SECTOR, SECTOR)
        require(bpb[off:off+8] == magic and bpb[11:13] == b'\x00\x02' and
                bpb[510:] == b'\x55\xaa', 'Unexpected filesystem')
    return str(uuid.UUID(bytes_le=guid))


def allocated(f):
    """Always include the pilot verbatim. Skip only host holes and zero pages."""
    yield from range(PILOT)
    seq = PILOT
    while seq < PAGES:
        try:
            first = f.seek(seq * PAGE, os.SEEK_DATA)
            last = f.seek(first, os.SEEK_HOLE)
        except (AttributeError, OSError) as exc:
            if isinstance(exc, OSError):
                if exc.errno == errno.ENXIO:
                    break
                if exc.errno not in (errno.EINVAL, errno.ENOTSUP):
                    raise
            yield from range(seq, PAGES)
            break
        require(seq * PAGE <= first < last <= SIZE, 'Invalid sparse extent')
        seq = (last + PAGE - 1) // PAGE
        yield from range(first // PAGE, seq)


def build(f, destination, limit):
    index = bytearray(PAGES * ENTRY.size)
    stored = 0
    part = None
    try:
        for number in allocated(f):
            data = read_at(f, number * PAGE, PAGE)
            if number >= PILOT and data == ZERO:
                continue
            require(stored < min(limit, MAX_PARTS * PER_PART), 'Storage budget exceeded')
            if stored % PER_PART == 0:
                if part:
                    part.close()
                part = (destination / f'PART{stored // PER_PART:02}.BIN').open('xb', buffering=1 << 20)
            part.write(data)
            stored += 1
            ENTRY.pack_into(index, number * ENTRY.size, stored, checksum(data))
    finally:
        if part:
            part.close()
    with (destination / 'INDEX.BIN').open('xb') as out:
        out.write(HEADER.pack(MAGIC, 1, SECTOR, PAGE, PAGES, PER_PART, stored, checksum(index)))
        out.write(index)
    return stored


def load_index(blob):
    require(len(blob) == HEADER.size + PAGES * ENTRY.size, 'Index length')
    magic, version, sector, page, count, part, total, digest = HEADER.unpack_from(blob)
    require((magic, version, sector, page, count, part) == (MAGIC, 1, SECTOR, PAGE, PAGES, PER_PART) and
            PILOT <= total <= PER_PART * MAX_PARTS and not any(blob[36:HEADER.size]), 'Index header')
    rows = memoryview(blob)[HEADER.size:]
    require(checksum(rows) == digest, 'Index CRC')
    expected = 0
    for i, (position, crc) in enumerate(ENTRY.iter_unpack(rows)):
        if position:
            expected += 1
            require(position == expected and position <= total, 'Noncanonical mapping')
        else:
            require(i >= PILOT and not crc, 'Invalid hole')
    require(total == expected, 'Index count')
    return total, rows


def verify(f, directory):
    with regular(directory / 'INDEX.BIN') as index:
        blob = index.read(HEADER.size + PAGES * ENTRY.size + 1)
    count, rows = load_index(blob)
    files = {f'PART{i:02}.BIN' for i in range((count + PER_PART - 1) // PER_PART)}
    require({p.name for p in directory.iterdir()} == files | {'INDEX.BIN'}, 'Unexpected file set')
    result = {'INDEX.BIN': {'bytes': len(blob), 'sha256': hashlib.sha256(blob).hexdigest()}}
    stored = 0
    handle = None
    try:
        for i in allocated(f):
            pos, crc = ENTRY.unpack_from(rows, i * ENTRY.size)
            original = read_at(f, i * PAGE, PAGE)
            if not pos:
                require(original == ZERO, 'Missing nonzero data')
                continue
            if stored % PER_PART == 0:
                name = f'PART{stored // PER_PART:02}.BIN'
                handle = regular(directory / name)
                digest = hashlib.sha256()
            data = handle.read(PAGE)
            stored += 1
            require(stored == pos and data == original and checksum(data) == crc, 'Page mismatch')
            digest.update(data)
            if stored % PER_PART == 0 or stored == count:
                require(handle.read(1) == b'', 'Trailing data')
                result[name] = {'bytes': handle.tell(), 'sha256': digest.hexdigest()}
                handle.close()
        require(stored == count, 'Missing pages')
    finally:
        if handle:
            handle.close()
    return result


def check_copy(manifest, directory):
    """Recheck a retained copy against the trusted PC receipt without the raw image."""
    require(not directory.is_symlink() and directory.is_dir(), 'Expected a local directory')
    with regular(manifest) as source:
        require(os.fstat(source.fileno()).st_size <= 65536, 'Oversized receipt')
        expected = json.loads(source.read(65537))
    with regular(directory / 'INDEX.BIN') as index:
        blob = index.read(HEADER.size + PAGES * ENTRY.size + 1)
    count, _ = load_index(blob)
    sizes = {'INDEX.BIN': len(blob)}
    for page in range(0, count, PER_PART):
        sizes[f'PART{page // PER_PART:02}.BIN'] = min(PER_PART, count - page) * PAGE
    require({p.name for p in directory.iterdir()} == set(sizes), 'Unexpected file set')
    # Derive every path from the validated geometry, never from the receipt.
    files = {}
    for name, size in sizes.items():
        with regular(directory / name) as f:
            require(os.fstat(f.fileno()).st_size == size, 'Unexpected size of ' + name)
            if name == 'PART00.BIN':
                guid = str(uuid.UUID(bytes_le=read_at(f, SECTOR + 56, 16)))
                f.seek(0)
            digest = hashlib.sha256()
            while data := f.read(1 << 20):
                digest.update(data)
            require(f.tell() == size, 'Length changed while reading ' + name)
            files[name] = dict(bytes=size, sha256=digest.hexdigest())
            require(isinstance(expected, dict) and isinstance(expected.get('files'), dict) and
                    expected['files'].get(name) == files[name], 'Receipt mismatch for ' + name)
    actual = dict(schema=1, disk=guid, logical_bytes=SIZE, page_bytes=PAGE, packed_pages=count,
                  packed_bytes=sum(sizes.values()), files=files)
    require(actual == expected, 'Unexpected disk receipt')
    return actual


def budget_pages(mib):
    """Maximum payload pages including the fixed index in the file budget."""
    remaining = mib * (1 << 20) - HEADER.size - PAGES * ENTRY.size
    require(remaining >= PILOT * PAGE, 'Need room for the index and 16 MiB prefix')
    return min(remaining // PAGE, MAX_PARTS * PER_PART)


def pack(source, target, limit=PER_PART * MAX_PARTS):
    require(not target.is_symlink() and not target.exists(), 'Use a new private directory')
    with regular(source) as f:
        guid = layout(f)
        initial = os.fstat(f.fileno())
        target.mkdir()
        n = build(f, target, limit)
        manifest = verify(f, target)
        final = os.fstat(f.fileno())
        require((initial.st_size, initial.st_mtime_ns) == (final.st_size, final.st_mtime_ns),
                'Source changed while reading')
    return dict(schema=1, disk=guid, logical_bytes=SIZE, page_bytes=PAGE, packed_pages=n,
                packed_bytes=sum(row['bytes'] for row in manifest.values()), files=manifest)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='Raw disk image or trusted JSON receipt for --check')
    parser.add_argument('target', type=Path, help='New output directory or existing copy for --check')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--check', action='store_true', help='Verify an existing copy without writing files')
    mode.add_argument('--max-mib', type=int, default=28 * 1024,
                      help='Total file bytes in MiB, including INDEX.BIN, excluding filesystem overhead')
    args = parser.parse_args()
    if args.check:
        result = check_copy(args.source, args.target)
        print(f"Verified {len(result['files'])} files, {result['packed_bytes']} bytes")
    else:
        print(json.dumps(pack(args.source, args.target, budget_pages(args.max_mib)), indent=2))
