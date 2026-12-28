#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Add a separate W11LAB47 directory next to a verified, unmodified W11LAB46.

Read ordinary files only. A missing row inherits its parent. An explicitly
stored zero page clears old bytes. Always store the complete 16 MiB pilot
so firmware can compare PIO and DMA using the new disk before boot.
"""
import argparse
from contextlib import ExitStack, contextmanager
import hashlib
import json
import os
from pathlib import Path
import struct

import pack_windows_sd as sd
from pack_windows_sd import (PAGE, PAGES, PER_PART, PILOT, ENTRY, HEADER, ZERO,
                             checksum, regular, require, read_at)

MAGIC = b'W11SD047'
PREFIX = struct.Struct('<8s9I')
INDEX_SIZE = HEADER.size + PAGES * ENTRY.size
MAX = PER_PART * sd.MAX_PARTS


def read_index(directory):
    require(directory.is_dir() and not directory.is_symlink(), 'Expected a local directory')
    with regular(directory / 'INDEX.BIN') as f:
        result = f.read(INDEX_SIZE + 1)
    require(len(result) == INDEX_SIZE, 'Index size')
    return result


def encode(base, stored, table):
    total, rows = sd.load_index(base)
    require(PILOT <= stored <= MAX - total and len(table) == len(rows), 'Combined disk budget')
    first = PREFIX.pack(MAGIC, 2, sd.SECTOR, PAGE, PAGES, PER_PART, stored,
                        checksum(table), total, checksum(rows))
    return first + struct.pack('<I16x', checksum(first)) + table


def decode(base, update):
    parent, old = sd.load_index(base)
    require(len(update) == INDEX_SIZE, 'Update index size')
    magic, version, sector, page, count, part, stored, crc, total, previous = PREFIX.unpack_from(update)
    require((magic, version, total, previous) == (MAGIC, 2, parent, checksum(old)) and
            stored <= MAX - total and not any(update[48:64]), 'Wrong parent or update')
    require(checksum(update[:44]) == struct.unpack_from('<I', update, 44)[0], 'Update header CRC')
    # Share v1 geometry, ordering, prefix, hole, row count and CRC checks.
    normalized = HEADER.pack(sd.MAGIC, 1, sector, page, count, part, stored, crc)
    return sd.load_index(normalized + update[64:])


def files(count):
    return {f'PART{i // PER_PART:02}.BIN': min(PER_PART, count - i) * PAGE
            for i in range(0, count, PER_PART)}


@contextmanager
def reader(directory, count):
    names = files(count)
    require({p.name for p in directory.iterdir()} == set(names) | {'INDEX.BIN'}, 'Unexpected files')
    with ExitStack() as stack:
        parts = []
        for name, length in names.items():
            handle = stack.enter_context(regular(directory / name))
            require(os.fstat(handle.fileno()).st_size == length, 'Part length')
            parts.append(handle)

        def page(row):
            ordinal, crc = row
            if not ordinal:
                return ZERO
            require(0 < ordinal <= count, 'Page number')
            i, relative = divmod(ordinal - 1, PER_PART)
            data = read_at(parts[i], relative * PAGE, PAGE)
            require(checksum(data) == crc, 'Bad page CRC')
            return data

        yield page


def write_pages(base, directory, pages, budget):
    """Write sorted pairs of (logical page number, complete new contents)."""
    parent, _ = sd.load_index(base)
    require(not directory.exists() and not directory.is_symlink(), 'Use a new directory')
    directory.mkdir()
    table = bytearray(PAGES * ENTRY.size)
    previous = -1
    used = 0
    handle = None
    try:
        for i, data in pages:
            require(used < min(budget, MAX - parent), 'Update exceeds available space')
            require(previous < i < PAGES and (used >= PILOT or i == used) and
                    len(data) == PAGE, 'Unordered pages, invalid size or missing pilot')
            if used % PER_PART == 0:
                if handle:
                    handle.close()
                handle = (directory / f'PART{used // PER_PART:02}.BIN').open('xb', buffering=1 << 20)
            handle.write(data)
            used += 1
            previous = i
            ENTRY.pack_into(table, i * ENTRY.size, used, checksum(data))
    finally:
        if handle:
            handle.close()
    blob = encode(base, used, table)
    decode(base, blob)
    with (directory / 'INDEX.BIN').open('xb') as f:
        f.write(blob)
    return used


def receipt(parent, target):
    base, patch = read_index(parent), read_index(target)
    count, rows = decode(base, patch)
    hashes = {}
    with reader(target, count) as page:
        for row in ENTRY.iter_unpack(rows):
            if row[0]:
                page(row)
    for name, length in {'INDEX.BIN': INDEX_SIZE, **files(count)}.items():
        digest = hashlib.sha256()
        with regular(target / name) as f:
            while data := f.read(1 << 20):
                digest.update(data)
            require(f.tell() == length, 'Length changed while hashing')
        hashes[name] = dict(bytes=length, sha256=digest.hexdigest())
    require(hashlib.sha256(patch).hexdigest() == hashes['INDEX.BIN']['sha256'], 'Index changed')
    return dict(schema=2, base_index_sha256=hashlib.sha256(base).hexdigest(),
                update_pages=count, update_bytes=INDEX_SIZE + count * PAGE, files=hashes)


def scan(f, parent, base, updated=None):
    total, old = sd.load_index(base)
    # Visit the union. A new hole above a previously stored page is a change.
    live = iter(sd.allocated(f))
    here = next(live, None)
    with ExitStack() as stack:
        inherited = stack.enter_context(reader(parent, total))
        if updated is not None:
            count, rows = decode(base, read_index(updated))
            current = stack.enter_context(reader(updated, count))
        for i, row in enumerate(ENTRY.iter_unpack(old)):
            present = here == i
            if present:
                here = next(live, None)
            new = ENTRY.unpack_from(rows, i * ENTRY.size) if updated is not None else (0, 0)
            if not (present or row[0] or new[0]):
                continue
            original = inherited(row)
            data = read_at(f, i * PAGE, PAGE) if present else ZERO
            if updated is None:
                if i < PILOT or data != original:
                    yield i, data
            else:
                actual = current(new) if new[0] else original
                require(data == actual, f'Composed image differs at page {i}')
    require(here is None, 'Unconsumed input extent')


def pack(source, parent, target, limit):
    base = read_index(parent)
    with regular(source) as f, regular(parent / 'PART00.BIN') as original:
        before = os.fstat(f.fileno())
        sd.layout(f)
        require(read_at(f, 0, 34 * 512) == read_at(original, 0, 34 * 512), 'Changed partition table')
        require(not target.resolve().is_relative_to(parent.resolve()), 'Keep parent untouched')
        write_pages(base, target, scan(f, parent, base), limit)
        for _ in scan(f, parent, base, target):
            raise ValueError('Unexpected verify output')
        after = os.fstat(f.fileno())
        require((before.st_mtime_ns, before.st_size) == (after.st_mtime_ns, after.st_size)
                and base == read_index(parent), 'Input changed while packing')
    return receipt(parent, target)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='New raw GPT file or trusted update receipt with --check')
    parser.add_argument('parent', type=Path, help='Verified W11LAB46 directory')
    parser.add_argument('target', type=Path, help='New W11LAB47 directory or copy to check')
    parser.add_argument('--max-mib', type=int, default=12 * 1024)
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    if args.check:
        with regular(args.source) as src:
            require(os.fstat(src.fileno()).st_size <= 65536, 'Oversized receipt')
            expected = json.loads(src.read(65537))
        require(receipt(args.parent, args.target) == expected, 'Update does not match receipt')
        print('Verified update and parent index. Verify the parent parts against their own receipt.')
    else:
        print(json.dumps(pack(args.source, args.parent, args.target, sd.budget_pages(args.max_mib)), indent=2))
