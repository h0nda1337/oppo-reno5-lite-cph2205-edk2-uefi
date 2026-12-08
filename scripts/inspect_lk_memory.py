#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare the captured CPH2205 LK v2 memory layout with Linux iomem, offline."""
import argparse
import json
import re
import struct
from pathlib import Path

from inspect_platform import parse_fdt, reg_ranges
from inspect_runtime import reservations


def interval(base, size):
    if size <= 0 or base < 0 or base + size > 1 << 64:
        raise ValueError("Invalid physical interval")
    return base, base + size


def disjoint(ranges):
    result = sorted(ranges)
    if any(end > start for (_, end), (start, _) in zip(result, result[1:])):
        raise ValueError("Overlapping intervals within one LK list")
    return result


def intersect(first, second):
    return [(max(a, c), min(b, d)) for a, b in first for c, d in second
            if max(a, c) < min(b, d)]


def subtract(ranges, blocked):
    for c, d in blocked:
        kept = []
        for a, b in ranges:
            if a < c:
                kept.append((a, min(c, b)))
            if b > d:
                kept.append((max(a, d), b))
        ranges = kept
    return ranges


def lk_layout(props):
    # Little-endian LK ABI. The surrounding FDT reg property is big-endian.
    ranks_blob = props["orig_dram_info"]
    blocks_blob = props["mblock_info"]
    if len(ranks_blob) != 72 or len(blocks_blob) != 22552:
        raise ValueError("Unknown LK layout")
    rank_count, = struct.unpack_from("<I", ranks_blob)
    count, = struct.unpack_from("<I", blocks_blob)
    magic, version, owners = struct.unpack_from("<III", blocks_blob, 3080)
    if not (1 <= rank_count <= 4 and 1 <= count <= 128 and owners <= 128
            and (magic, version) == (0x99999999, 2)):
        raise ValueError("Unsupported LK version or table counts")
    ranks = [interval(*struct.unpack_from("<QQ", ranks_blob, 8 + 16*i)) for i in range(rank_count)]
    disjoint(ranks)
    free = []
    for i in range(count):
        base, size, rank = struct.unpack_from("<QQI", blocks_blob, 8 + 24*i)
        a, b = interval(base, size)
        if rank >= rank_count or not (ranks[rank][0] <= a < b <= ranks[rank][1]):
            raise ValueError("LK free block outside its rank")
        free.append((a, b))
    reserved = [interval(*struct.unpack_from("<QQ", blocks_blob, 3096 + 152*i))
                for i in range(owners)]
    disjoint(free)
    disjoint(reserved)
    if intersect(free, reserved) or subtract(reserved, ranks):
        raise ValueError("Conflicting LK ownership")
    return ranks, free, reserved


def iomem_entries(text):
    for line in text.splitlines():
        match = re.fullmatch(r"(\s*)([0-9a-fA-F]+)-([0-9a-fA-F]+) : (.+)", line)
        if not match:
            if line.strip():
                raise ValueError("Malformed iomem")
            continue
        indent, start, last, name = match.groups()
        base, end = int(start, 16), int(last, 16) + 1
        yield bool(indent), name, interval(base, end - base)


def linux_ram(text):
    usable, exclusions = [], []
    for indent, name, r in iomem_entries(text):
        if not indent and name == "System RAM":
            usable.append(r)
        else:
            exclusions.append(r)
    if not usable:
        raise ValueError("No top-level System RAM in capture")
    return subtract(disjoint(usable), exclusions)


def historical_ssmr(log, props, iomem, ranks):
    """Cross-check a named kernel allocation without importing unrelated log data."""
    pattern = re.compile(r"\bmemory-ssmr:\s+resource base=(0x[\da-fA-F]+), size=(0x[\da-fA-F]+)\s*$")
    values = set()
    for line in log.splitlines():
        match = pattern.search(line)
        if match:
            values.add(interval(*(int(n, 16) for n in match.groups())))
    if len(values) != 1:
        raise ValueError("Missing or ambiguous historical SSMR allocation")
    start, end = values.pop()
    size, alignment = props.get("size", b""), props.get("alignment", b"")
    if len(size) != 8 or len(alignment) != 8:
        raise ValueError("Missing SSMR size or alignment")
    align = int.from_bytes(alignment, "big")
    if (end - start != int.from_bytes(size, "big") or not align or align & (align - 1)
            or start % align or subtract([(start, end)], ranks)):
        raise ValueError("Historical SSMR range disagrees with FDT")
    entries = list(iomem_entries(iomem))
    banks = [r for child, name, r in entries if not child and name == "System RAM"]
    reserved = [r for child, name, r in entries if child and name == "reserved"]
    if subtract([(start, end)], banks) or subtract([(start, end)], reserved):
        raise ValueError("Historical SSMR lacks reserved RAM coverage in the iomem capture")
    return {"base": hex(start), "end_exclusive": hex(end), "size_bytes": end - start,
            "source": "historical kernel allocation matched to captured reserved RAM"}


def inspect(raw, iomem, ssmr_log=None):
    nodes = parse_fdt(raw)
    if nodes["/"]["compatible"] != b"mediatek,MT6779\0":
        raise ValueError("Unexpected platform")
    ranks, free, owners = lk_layout(nodes["/memory"])
    def reg(path):
        return [interval(int(r["address"], 16), int(r["size"], 16)) for r in reg_ranges(nodes, path)]
    banks = disjoint(reg("/memory"))
    if subtract(ranks, banks) or subtract(banks, ranks):
        raise ValueError("LK ranks disagree with FDT memory")
    protected = []
    dynamic = []
    for path, props in nodes.items():
        if not path.startswith("/reserved-memory/"):
            continue
        fixed = reg(path)
        if fixed:
            protected.extend(fixed)
        elif "size" in props and "reg" not in props:
            if len(props["size"]) not in (4, 8) or not int.from_bytes(props["size"], "big"):
                raise ValueError("Malformed dynamic reservation")
            dynamic.append(path.rsplit("/", 1)[1])
        elif props or path != "/reserved-memory/zone-movable-cma-memory":
            raise ValueError("Unresolved reserved-memory child")
    for r in reservations(raw):
        protected.append(interval(int(r["address"], 16), int(r["size"], 16)))
    for key in ("tee_reserved_mem", "lca_reserved_mem"):
        addr, size = struct.unpack("<QQ", nodes["/memory"][key])
        if size:
            protected.append(interval(addr, size))
    image = interval(0x40080000, 0x800000)
    pool = interval(0x43000000, 0x4000000)
    chosen = nodes["/chosen"]
    bounds = [chosen[k] for k in ("linux,initrd-start", "linux,initrd-end")]
    if any(len(value) not in (4, 8) for value in bounds):
        raise ValueError("Malformed initrd bounds")
    start, end = (int.from_bytes(value, "big") for value in bounds)
    ramdisk = interval(start, end - start)
    # LK records the runtime FDT buffer as a named reservation. Require
    # sufficient space in that reservation before accepting this capture.
    block = nodes["/memory"]["mblock_info"]
    dt = [r for i, r in enumerate(owners)
          if block[3116+152*i:3224+152*i].partition(b"\0")[0] == b"dtb_kernel_addr_mb"]
    if len(dt) != 1 or dt[0][1] - dt[0][0] < len(raw) or subtract([ramdisk], owners):
        raise ValueError("Unaccounted boot data")
    protected.extend((image, pool, ramdisk))
    # Exclude the whole LK-owned image/FDT/ramdisk areas, even when Linux
    # subsequently frees them. Keep only full pages supported by all sources.
    candidates = subtract(intersect(free, linux_ram(iomem)), protected + owners)
    aligned = [((a + 4095) & ~4095, b & ~4095) for a, b in candidates]
    pages = sorted((a, b) for a, b in aligned if a < b)
    def describe(ranges):
        return [{"base": hex(a), "end_exclusive": hex(b)} for a, b in ranges]
    report = {"scope": "offline candidates; no allocation or MMU change", "ranks": describe(ranks),
            "installed_bytes": sum(b-a for a,b in ranks), "lk_free_blocks": len(free),
            "lk_owners": len(owners), "dynamic_requests": dynamic,
            "candidate_ranges": describe(pages), "candidate_bytes": sum(b-a for a,b in pages),
            "candidate_bytes_above_4g": sum(max(0, b-max(a, 1 << 32)) for a,b in pages)}
    if ssmr_log is not None:
        report["historical_ssmr"] = historical_ssmr(
            ssmr_log, nodes["/reserved-memory/ssmr-reserved-cma_memory"], iomem, ranks)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dtb", type=Path)
    parser.add_argument("iomem", type=Path)
    parser.add_argument("--ssmr-log", type=Path, help="Private boot log with the named SSMR resource")
    args = parser.parse_args()
    log = args.ssmr_log.read_text(errors="replace") if args.ssmr_log else None
    print(json.dumps(inspect(args.dtb.read_bytes(), args.iomem.read_text(), log), indent=2))


if __name__ == "__main__":
    main()
