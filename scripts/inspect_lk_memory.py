#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare the captured CPH2205 LK v2 memory layout with Linux iomem, offline."""
import argparse
import json
import re
import struct
from itertools import permutations
from pathlib import Path
from typing import NamedTuple

from inspect_platform import check_recovery_tags, parse_fdt, reg_ranges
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


def complete_pages(ranges):
    aligned = [((a + 4095) & ~4095, b & ~4095) for a, b in ranges]
    return sorted((a, b) for a, b in aligned if a < b)


def describe(ranges):
    return [{"base": hex(a), "end_exclusive": hex(b)} for a, b in ranges]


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


def merge_ranges(ranges):
    merged = []
    for start, end in sorted(ranges):
        if start >= end:
            raise ValueError("Empty or reversed memory interval")
        if merged and start <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(end, merged[-1][1]))
        else:
            merged.append((start, end))
    return merged


def possible_allocations(available, windows, size, alignment):
    """Union of bytes reachable by any aligned allocation, without selecting a base."""
    if size <= 0 or alignment <= 0 or alignment & (alignment - 1):
        raise ValueError("Invalid dynamic allocation geometry")
    result = []
    for low, high in intersect(merge_ranges(available), merge_ranges(windows)):
        first = (low + alignment - 1) & -alignment
        last = (high - size) & -alignment
        if first > last:
            continue
        if size >= alignment:
            result.append((first, last + size))
        else:
            result.extend((base, base + size) for base in range(first, last + 1, alignment))
    return merge_ranges(result)


CMA_NAME = "ssmr-reserved-cma_memory"
SSPM_NAME = "reserve-memory-sspm_share"


class DynamicRequest(NamedTuple):
    name: str
    size: int
    alignment: int
    window: tuple


def board_requests(nodes, ranks):
    if sorted(ranks) != [(0x40000000, 0xc0000000), (0xc0000000, 0x1c0000000)]:
        raise ValueError("Unexpected CPH2205 DRAM geometry")
    root = nodes["/reserved-memory"]
    enabled = (None, b"ok\0", b"okay\0")
    if (root.get("status") not in enabled or root.get("ranges") != b"" or
            any(root.get(key) != b"\x00\x00\x00\x02" for key in ("#address-cells", "#size-cells"))):
        raise ValueError("Unknown reserved-memory addressing")
    requests = []
    expected = {"reserve-memory-sspm_share", "consys-reserve-memory", "reserve-memory-adsp_share",
                "reserve-memory-scp_share", "wifi-reserve-memory", "ssmr-reserved-cma_memory"}
    for path, props in nodes.items():
        if not path.startswith("/reserved-memory/") or "size" not in props or "reg" in props:
            continue
        name = path.rsplit("/", 1)[1]
        if path.count("/") != 2 or name not in expected or props.get("status") not in enabled:
            raise ValueError("Unexpected dynamic memory profile")
        if any(len(props.get(key, b"")) != 8 for key in ("size", "alignment")):
            raise ValueError("Invalid size or alignment cells")
        size = int.from_bytes(props["size"], "big")
        alignment = int.from_bytes(props["alignment"], "big")
        if size == 0 or alignment == 0 or alignment & (alignment - 1):
            raise ValueError("Invalid dynamic allocation geometry")
        if name == CMA_NAME:
            if (props.get("compatible") != b"shared-dma-pool\0" or "alloc-ranges" in props or
                    props.get("reusable") != b"" or "no-map" in props or
                    size != 400 << 20 or alignment != 16 << 20):
                raise ValueError("Unexpected SSMR request")
            # The generic allocator ignores the singular alloc-range property.
            window = (0x40000000, 0x1c0000000)
        else:
            if props.get("no-map") != b"" or "reusable" in props or len(props.get("alloc-ranges", b"")) != 16:
                raise ValueError("Unexpected no-map allocation window")
            # Bound enumeration to this board's geometry even on damaged input.
            if alignment < 65536:
                raise ValueError("Unexpected no-map alignment")
            window = interval(*struct.unpack(">QQ", props["alloc-ranges"]))
        requests.append(DynamicRequest(name, size, alignment, window))
    if {r.name for r in requests} != expected:
        raise ValueError("Missing dynamic memory requests")
    return requests


def request_coverage(nodes, ranks, fixed):
    available = subtract(merge_ranges(ranks), fixed)
    coverage = {}
    for request in board_requests(nodes, ranks):
        spans = possible_allocations(available, [request.window], request.size, request.alignment)
        if not spans:
            raise ValueError("No possible allocation for " + request.name)
        coverage[request.name] = spans
    return coverage


def low_cma_only_ranges(outside_low_requests, cma_coverage, first_rank, excluded):
    """Pages that only CMA could reach, excluding its observed and declared areas."""
    low = intersect(outside_low_requests, [first_rank])
    only_cma = intersect(cma_coverage, subtract(low, excluded))
    return complete_pages(merge_ranges(only_cma))


def ssmr_consumer_matches(nodes):
    path = "/reserved-memory/" + CMA_NAME
    props = nodes.get(path, {})
    handle = props.get("phandle", b"")
    consumer = nodes.get("/ssmr", {})
    enabled = (None, b"ok\0", b"okay\0")
    if (len(handle) != 4 or int.from_bytes(handle, "big") in (0, 0xffffffff)
            or props.get("linux,phandle", handle) != handle
            or nodes.get("/reserved-memory", {}).get("status") not in enabled
            or props.get("status") not in enabled or consumer.get("status") not in enabled
            or props.get("compatible") != b"shared-dma-pool\0" or props.get("reusable") != b"" or "no-map" in props
            or consumer.get("memory-region") != handle or consumer.get("compatible") != b"mediatek,trusted_mem\0"):
        return False
    return not any(other != path and handle in (node.get("phandle"), node.get("linux,phandle"))
                   for other, node in nodes.items())


def sspm_firmware_matches(nodes, owners):
    """The running coprocessor's fixed LK allocation is separate from sspm_share."""
    region = (0x7fac0000, 0x7fbc0000)
    blocks = nodes["/memory"]["mblock_info"]
    found = []
    for i, span in enumerate(owners):
        offset = 3096 + 152 * i
        if blocks[offset+20:offset+148].partition(b"\0")[0] == b"SSPM-reserved":
            found.append((span, struct.unpack_from("<I", blocks, offset+16)[0]))
    fixed = [props for path, props in nodes.items()
             if re.fullmatch(r"/reserved-memory/mblock-[1-9]\d*-SSPM-reserved", path)]
    if len(fixed) != 1 or found != [(region, 0)]:
        return False
    props = fixed[0]
    return (props.get("status") in (None, b"okay\0", b"ok\0") and
            props.get("compatible") == b"mediatek,SSPM-reserved\0" and
            props.get("reg") == struct.pack(">QQ", region[0], region[1] - region[0]) and
            props.get("no-map") == b"" and "reusable" not in props)


def split_tail_projection(nodes, ranks, fixed, candidates, named_cma, lk_free, coverage):
    """Prospective OS placement only. This cannot establish live SSPM ownership."""
    band = (0x80000000, 0xa0000000)
    sspm = (0x9faf0000, band[1])
    requests = board_requests(nodes, ranks)
    props = nodes["/reserved-memory/" + SSPM_NAME]
    # The stock resource map leaves holes for SCP and SSPM, whereas LK had
    # the whole band available before Linux placed those no-map requests.
    if (named_cma != (0x1a6000000, 0x1bf000000) or
            nodes["/reserved-memory/" + CMA_NAME].get("alloc-range") != struct.pack(">QQ", 0xc0000000, 0x10000000) or
            DynamicRequest(SSPM_NAME, 0x510000, 0x10000, (0x40000000, band[1])) not in requests or
            props.get("compatible") != b"mediatek,reserve-memory-sspm_share\0" or "alloc-range" in props or
            subtract([band, named_cma], lk_free) or intersect([band, named_cma], fixed) or
            merge_ranges(intersect(candidates, [band])) != [(band[0], 0x8f000000), (0x8f380000, sspm[0])]):
        return None

    # Only listed pages inside the band would be offered. Overestimate RAM
    # outside it by allowing all other DRAM except permanent no-map and SSMR.
    outside = subtract(merge_ranges(ranks), [*fixed, named_cma, band])
    tails = [(a, min(a + 0xa00000, sspm[0])) for a in range(0x80600000, sspm[0], 0x1000000)]
    if subtract(tails, candidates):
        return None

    def project(whole):
        # A 4 KiB gap halves each 10 MiB run. The final short piece already
        # ends at the historical SSPM exclusion and needs no further split.
        guards = [(a + 0x500000, a + 0x501000) for a, b in whole if b-a == 0xa00000]
        pieces = subtract(whole, guards)

        def overlap(available=None):
            counts = {}
            for req in requests:
                reachable = (coverage[req.name] if available is None else
                             possible_allocations(outside + available, [req.window], req.size, req.alignment))
                counts[req.name] = sum(b-a for a, b in intersect(pieces, reachable))
            return counts

        return {"bytes": sum(b-a for a, b in pieces), "ranges": describe(pieces), "guards": describe(guards),
                "before_overlap_bytes": overlap(), "without_guards_overlap_bytes": overlap(whole),
                "after_overlap_bytes": overlap(pieces)}

    full, pilot = project(tails), project(tails[17:31])
    for group in (full, pilot):
        before = group["before_overlap_bytes"]
        if (any(group["after_overlap_bytes"].values()) or
                {k: v for k, v in before.items() if v} != {SSPM_NAME: group["bytes"], CMA_NAME: group["bytes"]}):
            return None
    return {"scope": "offline only, conditional on live SSPM ownership and withholding all unlisted pages in band",
            "band": describe([band])[0], "historical_sspm_exclusion": describe([sspm])[0],
            "full": full, "pilot": pilot}


def prefix_projection(nodes, ranks, fixed, candidates, named_cma, lk_free, control):
    """Model future aligned requests only. LK cannot establish device inactivity."""
    # Match the recovery modem tags used by the native tail diagnostic.
    try:
        check_recovery_tags(nodes)
    except ValueError:
        return None

    block, prefix, guard = 16 << 20, 6 << 20, 64 << 10
    bases = range(0xa0000000, 0xc0000000, block)
    tails = [(base + prefix, base + block) for base in bases[:31]]
    # Preserve both possible orders of the 4 MiB connectivity and 6 MiB
    # Wi-Fi placements at 0xbe000000 and 0xbf000000, including the 2 MiB
    # which were ordinary RAM in the captured order.
    historical = [(base, base + prefix) for base in bases[-2:]]
    area = (bases[0], historical[-1][1])
    if (named_cma != (0x1a6000000, 0x1bf000000) or
            nodes["/reserved-memory/" + CMA_NAME].get("alloc-range") != struct.pack(">QQ", 0xc0000000, 0x10000000) or
            control != tails or subtract([area, named_cma], lk_free) or intersect([area, named_cma], fixed) or
            merge_ranges(intersect(candidates, [area])) != [(0xa0000000, 0xbe000000), (0xbe400000, 0xbf000000)]):
        return None

    requests = {req.name: req for req in board_requests(nodes, ranks)}
    wifi = "wifi-reserve-memory"
    for name, size, alignment, end in (
            (SSPM_NAME, 0x510000, guard, 0xa0000000),
            ("reserve-memory-adsp_share", block, guard, 0x80000000),
            ("reserve-memory-scp_share", 0x380000, block, 0x90000000),
            ("consys-reserve-memory", 4 << 20, block, 0xc0000000),
            (wifi, prefix, block, 0xc0000000)):
        node = nodes["/reserved-memory/" + name]
        compatible = "shared-dma-pool" if name == wifi else "mediatek," + name
        if (requests[name] != DynamicRequest(name, size, alignment, (0x40000000, end)) or
                node.get("compatible") != compatible.encode() + b"\0" or "alloc-range" in node):
            return None

    guards = [(base, base + guard) for base in bases[:30]]
    additions = [(end, base + prefix) for base, end in guards]
    expanded = merge_ranges(tails + additions)
    # Deliberately allow every byte outside the guards and the two full
    # prefixes, even the fixed holes and SSMR, to overestimate reach.
    available = subtract(merge_ranges(ranks), guards + historical)

    def reach(req, memory):
        return intersect(expanded, possible_allocations(memory, [req.window], req.size, req.alignment))

    overlaps = {name: sum(b-a for a, b in reach(req, available)) for name, req in requests.items()}
    if any(overlaps.values()):
        return None
    for withheld, addition in zip(guards, additions):
        if reach(requests[wifi], available + [withheld]) != [addition]:
            return None
    return {"scope": "offline only, conditional on live device ownership and all guards remaining unavailable",
            "control_bytes": sum(b-a for a, b in tails), "additional_bytes": sum(b-a for a, b in additions),
            "bytes": sum(b-a for a, b in expanded), "ranges": describe(expanded), "guards": describe(guards),
            "historical_exclusions": describe(historical), "after_overlap_bytes": overlaps,
            "individual_guards_restoring_wifi_reach": len(guards)}


def dynamic_coverage(nodes, ranks, fixed, candidates, named_cma=None, *, lk_free=None):
    """Board-specific upper bound. Only permanent fixed ranges constrain placement."""
    coverage = request_coverage(nodes, ranks, fixed)
    cma = coverage[CMA_NAME]
    occupied = [span for name, ranges in coverage.items() if name != CMA_NAME for span in ranges]
    outside_low = subtract(candidates, merge_ranges(occupied))
    outside_all = subtract(outside_low, cma)
    report = {"outside_five_no_map_bytes": sum(b-a for a, b in outside_low),
              "outside_all_six_bytes": sum(b-a for a, b in outside_all),
              "outside_all_six_ranges": describe(outside_all)}
    if named_cma is not None:
        props = nodes["/reserved-memory/" + CMA_NAME]
        if (not ssmr_consumer_matches(nodes) or
                len(props.get("alloc-range", b"")) != 16 or subtract([named_cma], cma)):
            raise ValueError("Cannot match the SSMR observation to the board profile")
        declared = interval(*struct.unpack(">QQ", props["alloc-range"]))
        spans = low_cma_only_ranges(outside_low, cma, min(ranks), [named_cma, declared])
        report["first_rank_conditional_on_ssmr"] = {
            "bytes": sum(b-a for a, b in spans),
            "ranges": describe(spans)}
        if lk_free is not None:
            projection = split_tail_projection(nodes, ranks, fixed, candidates, named_cma, lk_free, coverage)
            if projection is not None:
                report["split_tails_conditional_on_sspm"] = projection
            prefixes = prefix_projection(nodes, ranks, fixed, candidates, named_cma, lk_free, spans)
            if prefixes is not None:
                report["prefixes_conditional_on_device_ownership"] = prefixes
    return report


def historical_ssmr(log, props, iomem, ranks, *, nodes=None):
    """Cross-check a named kernel allocation without importing unrelated log data."""
    pattern = re.compile(r"\bmemory-ssmr:\s+resource base=(0x[\da-fA-F]+), size=(0x[\da-fA-F]+)\s*$")
    values = set()
    lines = log.splitlines()
    resource_lines = []
    for index, line in enumerate(lines):
        match = pattern.search(line)
        if match:
            values.add(interval(*(int(n, 16) for n in match.groups())))
            resource_lines.append(index)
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
    report = {"base": hex(start), "end_exclusive": hex(end), "size_bytes": end - start,
              "source": "historical kernel allocation matched to captured reserved RAM"}
    if nodes is not None:
        # Accept bare messages or the stock kernel timestamp, CPU and task prefix.
        prefix = r"^\s*(?:\[\s*\d+\.\d+\]\s*)?(?:\(\d+\))?(?:\[\d+:[^\]\r\n]+\])?\s*"
        resource = re.compile(prefix + pattern.pattern)
        attached = re.compile(prefix + r"trusted_mem ssmr: assigned reserved memory node " + re.escape(CMA_NAME) + r"\s*$")
        report["stock_consumer_attachment_observed"] = ssmr_consumer_matches(nodes) and all(
            resource.match(lines[i]) and i + 1 < len(lines) and attached.match(lines[i + 1])
            for i in resource_lines)
    return report


def descending_layout(available, requests):
    """Place each request at its highest aligned fit, retaining earlier allocations."""
    layout = {}
    for req in requests:
        for start, end in reversed(intersect(available, [req.window])):
            base = (end - req.size) & -req.alignment
            if base >= start:
                layout[req.name] = (base, base + req.size)
                available = subtract(available, [layout[req.name]])
                break
        else:
            return None
    return tuple(sorted(layout.items()))


def corroborate_scp(log, replay):
    """Require the named stock driver's physical base and size to match the unique replay."""
    prefix = rb"\[SCP\] scp_reserve_memory_ioremap is called, "
    records = re.findall(prefix + rb"(0x[\da-fA-F]+), (0x[\da-fA-F]+)(?!\w)", log)
    observed = {interval(int(base, 16), int(size, 16)) for base, size in records}
    placements = [entry for entry in replay.get("placements", []) if entry["request"] == "reserve-memory-scp_share"]
    if replay["matching_layouts"] != 1 or len(placements) != 1 or len(observed) != 1:
        raise ValueError("Missing or ambiguous SCP mapping or reconstructed layout")
    entry = placements[0]
    if observed.pop() != (int(entry["base"], 16), int(entry["end_exclusive"], 16)):
        raise ValueError("Stock SCP mapping disagrees with reconstructed placement")
    return {"base": entry["base"], "end_exclusive": entry["end_exclusive"]}


def replay_layouts(available, requests, holes, cma_ram, named_cma=None):
    """Compare complete allocations with held-out observations of holes and CMA."""
    layouts = set()
    attempts = completed = 0
    for order in permutations(requests):
        attempts += 1
        layout = descending_layout(available, order)
        if layout is not None:
            completed += 1
            layouts.add(layout)
    matches = []
    for layout in sorted(layouts):
        cma = dict(layout)[CMA_NAME]
        removed = merge_ranges([span for name, span in layout if name != CMA_NAME])
        if (removed == holes and not subtract([cma], cma_ram)
                and (named_cma is None or cma == named_cma)):
            matches.append(layout)
    return {"orders": attempts, "complete_orders": completed, "distinct_layouts": len(layouts),
            "matching_layouts": len(matches)}, matches, layouts


def account_candidates(ranks, exclusions, candidates):
    """Charge each byte once in the specified order, including overlapping reservations."""
    remaining = merge_ranges(ranks)
    counts = {}
    for name, spans in exclusions:
        counts[name] = sum(b - a for a, b in intersect(remaining, merge_ranges(spans)))
        remaining = subtract(remaining, spans)
    candidates = merge_ranges(candidates)
    if subtract(candidates, remaining):
        raise ValueError("Candidate outside the accounted remainder")
    counts["other_boot_or_linux_exclusions"] = sum(b - a for a, b in subtract(remaining, candidates))
    counts["candidate"] = sum(b - a for a, b in candidates)
    return counts


def replay_linux(nodes, ranks, free, owners, fixed, fixed_no_map, boot_data, iomem, named_cma, candidates):
    entries = list(iomem_entries(iomem))
    kernel = {}
    for label in ("Kernel code", "Kernel data"):
        segments = [span for child, name, span in entries if child and name == label]
        if len(segments) != 1:
            raise ValueError("Expected one " + label + " resource in iomem")
        kernel[label] = segments[0]
    image = (kernel["Kernel code"][0], kernel["Kernel data"][1])
    ram = [span for child, name, span in entries if not child and name == "System RAM"]
    if kernel["Kernel code"][1] > kernel["Kernel data"][0] or subtract([image], ram):
        raise ValueError("Invalid kernel image envelope in iomem")
    # These are inputs to the replay. Linux can reuse LK-owned boot buffers.
    available = subtract(merge_ranges(ranks), [*fixed, *boot_data, image])
    # Compare independently with the resulting resource tree. A top-level
    # 'reserved' resource is present, unlike a hole left by memblock_remove.
    top = [span for child, name, span in entries if not child]
    holes = merge_ranges(subtract(merge_ranges(ranks), [*top, *fixed_no_map]))
    cma_ram = intersect(ram, [span for child, name, span in entries if child and name == "reserved"])
    report, matches, layouts = replay_layouts(available, board_requests(nodes, ranks), holes, cma_ram, named_cma)
    report["scope"] = "historical Linux top-down reconstruction"
    report["named_ssmr_cross_check"] = named_cma is not None
    if len(matches) == 1:
        if report["complete_orders"] == report["orders"]:
            possible = merge_ranges([span for layout in layouts for _, span in layout])
            remaining = subtract(candidates, possible)
            layout = dict(matches[0])
            report["rank_accounting_bytes"] = account_candidates(ranks, [
                ("fixed_no_map", fixed_no_map), ("other_active_fixed", fixed),
                ("reconstructed_cma", [layout[CMA_NAME]]),
                ("other_linux_requests", [span for name, span in layout.items() if name != CMA_NAME]),
                ("alternate_placements", possible), ("lk_owners", owners),
                ("outside_lk_free", subtract(ranks, free)),
            ], remaining)
            report["candidate_low_bytes_outside_layouts"] = sum(min(b, 1 << 32) - a for a, b in remaining if a < 1 << 32)
            report["candidate_high_bytes_outside_layouts"] = sum(b - max(a, 1 << 32) for a, b in remaining if b > 1 << 32)
        report["placements"] = []
        for name, span in matches[0]:
            free_bytes = sum(b - a for a, b in intersect([span], free))
            owner_bytes = sum(b - a for a, b in intersect([span], owners))
            report["placements"].append({"request": name, "base": hex(span[0]),
                                         "end_exclusive": hex(span[1]),
                                         "lk_free_bytes": free_bytes, "lk_owner_bytes": owner_bytes})
    return report


# These seven temporary buffers are the only releases reviewed for this board.
BOOT_BUFFERS = frozenset(('kernel_addr_mb', 'ramdisk_addr_mb', 'dtb_kernel_addr_mb',
                          'scratch_addr_mb', 'lk_addr_mb', 'logo_db_addr_pa', 'pl-bootarg'))


def final_lk_owners(nodes, owners):
    """Correlate the early v2 owner table with the later mblock-N nodes in the FDT."""
    block = nodes['/memory']['mblock_info']
    early = {}
    for index, span in enumerate(owners):
        offset = 3096 + 152 * index
        name, nul, _ = block[offset+20:offset+148].partition(b'\0')
        if not nul or not re.fullmatch(rb'[A-Za-z0-9_-]+', name):
            raise ValueError('Unknown LK owner name layout')
        name = name.decode('ascii')
        mapped, = struct.unpack_from('<I', block, offset+16)
        if mapped not in (0, 1) or name in early:
            raise ValueError('Ambiguous LK owner')
        early[name] = span, mapped
    final = set()
    indices = set()
    for path, props in nodes.items():
        if not path.startswith('/reserved-memory/mblock-'):
            continue
        match = re.fullmatch(r'/reserved-memory/mblock-([1-9]\d*)-([A-Za-z0-9_-]+)', path)
        if not match or match[2] not in early:
            raise ValueError('Unknown final LK reservation')
        index, name = int(match[1]), match[2]
        (start, end), mapped = early[name]
        if (name in final or index in indices or props.get('status') not in (None, b'ok\0', b'okay\0')
                or props.get('reg') != struct.pack('>QQ', start, end-start)
                or props.get('no-map') != (None if mapped else b'') or 'reusable' in props):
            raise ValueError('Final LK reservation differs from its early owner')
        final.add(name)
        indices.add(index)
    if not final or indices != set(range(1, len(final)+1)) or set(early) - final != BOOT_BUFFERS:
        raise ValueError('Incomplete final LK reservation set')
    return {name: early[name][0] for name in sorted(BOOT_BUFFERS)}


def check_lk_release_log(log, buffers, kernel_base, ramdisk):
    """Require a continuous return sequence, sanity check and matching final handoff."""
    lines = log.splitlines()
    release = re.compile(r'\[(\d+)\]\s+mblock_create mblock start: (0x[\da-fA-F]+) '
                         r'size: (0x[\da-fA-F]+) name: ([\w-]+)\s*$')
    handoff = re.compile(r'\[(\d+)\]\s+booting linux @ (0x[\da-fA-F]+), '
                         r'ramdisk @ (0x[\da-fA-F]+) \((\d+)\)\s*$')
    copies = 0
    for index, line in enumerate(lines):
        if 'mblock_sanity_check:' not in line:
            continue
        ok = re.match(r'^\s*\[(\d+)\]\s+mblock_sanity_check:PASS\s*$', line)
        if not ok or index < len(buffers):
            raise ValueError('Incomplete LK release checkpoint')
        start = index - len(buffers)
        if start > 0 and 'mblock_create mblock start:' in lines[start-1]:
            raise ValueError('Unexpected additional LK release')
        observed = {}
        last_tick = -1
        for entry in lines[start:index]:
            m = release.fullmatch(entry.strip())
            if not m or int(m[1]) < last_tick or m[4] in observed:
                raise ValueError('Incomplete or duplicated LK release')
            observed[m[4]] = interval(int(m[2], 16), int(m[3], 16))
            last_tick = int(m[1])
        if observed != buffers or last_tick > int(ok[1]):
            raise ValueError('LK releases differ from the FDT')
        # Match a handoff in the same timestamped run. Stop at other LK boots
        # or allocator events instead of borrowing a later handoff.
        last_tick = int(ok[1])
        matched = False
        for entry in lines[index+1:index+33]:
            tick = re.match(r'^\s*\[(\d+)\]', entry)
            if (not tick or int(tick[1]) < last_tick or
                    'mblock_create' in entry or 'mblock_sanity_check:' in entry):
                break
            last_tick = int(tick[1])
            m = handoff.fullmatch(entry.strip())
            if m:
                if (int(m[2], 16) != kernel_base or
                        interval(int(m[3], 16), int(m[4])) != ramdisk):
                    raise ValueError('LK handoff differs from the captured boot arguments')
                matched = True
                break
        if not matched:
            raise ValueError('Missing matching final LK handoff')
        copies += 1
    if not copies:
        raise ValueError('No LK release checkpoint')
    return copies


def released_buffer_report(nodes, owners, ranks, protected, fixed_no_map, iomem, log, image, ramdisk):
    buffers = final_lk_owners(nodes, owners)
    if (buffers['kernel_addr_mb'][0] != image[0] or subtract([image], [buffers['kernel_addr_mb']])
            or subtract([ramdisk], [buffers['ramdisk_addr_mb']])):
        raise ValueError('Boot payload outside its LK buffer')
    copies = check_lk_release_log(log, buffers, image[0], ramdisk)
    # LK returned the whole FDT slot, but the payload is still using the tree.
    unusable = [*protected, buffers['dtb_kernel_addr_mb']]
    ordinary = subtract(linux_ram(iomem), unusable)
    reachable = request_coverage(nodes, ranks, fixed_no_map)
    rows = {}
    for name, span in buffers.items():
        pages = complete_pages(intersect([span], ordinary))
        blockers = [key for key, spans in reachable.items() if intersect(pages, spans)]
        clear = complete_pages(subtract(pages, merge_ranges(s for key in blockers for s in reachable[key])))
        rows[name] = dict(buffer_bytes=span[1]-span[0], ordinary_bytes=sum(b-a for a, b in pages),
                          outside_dynamic_bytes=sum(b-a for a, b in clear), possible_requests=blockers)
    return dict(scope='historical LK releases; no OS memory added', matching_log_sequences=copies,
                retained_owners=len(owners)-len(buffers), buffers=rows)


def vmemmap_geometry(config, layout, ranks, available, iomem, ssmr):
    """Test a 4.19 arm64 sparse_init hypothesis without admitting any RAM."""
    required = ('CONFIG_ARM64=y', 'CONFIG_64BIT=y', 'CONFIG_ARM64_4K_PAGES=y',
                'CONFIG_PGTABLE_LEVELS=3', 'CONFIG_SPARSEMEM=y', 'CONFIG_SPARSEMEM_VMEMMAP=y',
                '# CONFIG_NUMA is not set')
    lines = config.splitlines()
    for line in required:
        key = line.removeprefix('# ').split('=')[0].split()[0]
        if [s for s in lines if s.startswith((key + '=', '# ' + key + ' '))] != [line]:
            raise ValueError('Expected single-node arm64 reference configuration: ' + key)
    expected = dict(page_struct_bytes=64, page_align_bytes=16, page_bytes=4096, section_shift=30, pmd_shift=21)
    if (ranks != [(0x40000000, 0xc0000000), (0xc0000000, 0x1c0000000)] or
            ssmr != (0x1a6000000, 0x1bf000000) or layout != expected):
        raise ValueError('Changed DRAM, SSMR or reference struct page geometry')
    entries = list(iomem_entries(iomem))
    ram = disjoint([r for child, name, r in entries if not child and name == 'System RAM'])
    if subtract(ram, ranks):
        raise ValueError('Unexpected System RAM outside the two ranks')
    # The reference uses 1 GiB sections with 4 KiB pages, aligned to a
    # 2 MiB PMD. Multiple top-level fragments can share one section.
    shift = layout['section_shift']
    sections = {i for a, b in ram for i in range(a >> shift, ((b - 1) >> shift) + 1)}
    if sections != set(range(1, 7)):
        raise ValueError('Changed sparse section population')
    pmd = 1 << layout['pmd_shift']
    pages = (1 << shift) // layout['page_bytes']
    section_map = (pages * layout['page_struct_bytes'] + pmd - 1) & -pmd
    size = len(sections) * section_map
    # Deliberately do not feed the unnamed child into the allocator.
    # Only the confirmed SSMR allocation is taken out of the high window.
    window = (1 << 32, ranks[-1][1])
    free = merge_ranges(intersect(available, ram))
    request = DynamicRequest('vmemmap', size, layout['page_bytes'], window)
    plan = descending_layout(subtract(free, [ssmr]), [request])
    if not plan:
        raise ValueError('No contiguous high buffer')
    predicted = dict(plan)['vmemmap']
    envelope = (predicted[0], ssmr[1])
    observed = [(child, name, r) for child, name, r in entries
                if (child or name != 'System RAM') and intersect([r], [envelope])]
    if (predicted[1] != ssmr[0] or subtract([envelope], free) or
            observed != [(True, 'reserved', envelope)]):
        raise ValueError('LK, predicted buffer and Linux child do not agree')
    return dict(scope='geometry only; ownership unresolved', sections=len(sections),
                section_map_bytes=section_map, reference_layout=layout,
                predicted=describe([predicted])[0], predicted_kib=size >> 10,
                adjacent_ssmr_kib=(ssmr[1] - ssmr[0]) >> 10, admitted_kib=0)


def inspect(raw, iomem, ssmr_log=None, *, analyze_dynamic=False, replay=False, release_log=None, scp_log=None,
            vmemmap_config=None, reference_layout=None):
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
    fixed_no_map = []
    active_fixed = []
    dynamic = []
    for path, props in nodes.items():
        if not path.startswith("/reserved-memory/"):
            continue
        fixed = reg(path)
        if fixed:
            protected.extend(fixed)
            if path.count("/") == 2 and props.get("status") in (None, b"okay\0", b"ok\0"):
                active_fixed.extend(fixed)
                if props.get("no-map") == b"" and "reusable" not in props:
                    fixed_no_map.extend(fixed)
        elif "size" in props and "reg" not in props:
            if len(props["size"]) not in (4, 8) or not int.from_bytes(props["size"], "big"):
                raise ValueError("Malformed dynamic reservation")
            dynamic.append(path.rsplit("/", 1)[1])
        elif props or path != "/reserved-memory/zone-movable-cma-memory":
            raise ValueError("Unresolved reserved-memory child")
    header_reserves = [interval(int(r["address"], 16), int(r["size"], 16)) for r in reservations(raw)]
    protected.extend(header_reserves)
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
    pages = complete_pages(candidates)
    report = {"scope": "offline candidates; no allocation or MMU change", "ranks": describe(ranks),
            "installed_bytes": sum(b-a for a,b in ranks), "lk_free_blocks": len(free),
            "lk_owners": len(owners), "dynamic_requests": dynamic,
            "candidate_ranges": describe(pages), "candidate_bytes": sum(b-a for a,b in pages),
            "candidate_bytes_above_4g": sum(max(0, b-max(a, 1 << 32)) for a,b in pages)}
    if release_log is not None:
        report['lk_releases'] = released_buffer_report(nodes, owners, ranks, protected, fixed_no_map,
                                                       iomem, release_log, image, ramdisk)
    named_cma = None
    if ssmr_log is not None:
        ssmr = historical_ssmr(
            ssmr_log, nodes["/reserved-memory/" + CMA_NAME], iomem, ranks, nodes=nodes)
        report["historical_ssmr"] = ssmr
        named_cma = (int(ssmr["base"], 16), int(ssmr["end_exclusive"], 16))
    if analyze_dynamic or vmemmap_config is not None:
        # An unmatched firmware reservation must suppress the new projection
        # without invalidating the original LK/SSMR inventory.
        matches = sspm_firmware_matches(nodes, owners)
        report["sspm_fixed_owner_matches"] = matches
        report["dynamic_coverage"] = dynamic_coverage(nodes, ranks, fixed_no_map, pages, named_cma,
                                                     lk_free=subtract(free, protected) if matches else None)
    if replay or scp_log is not None or vmemmap_config is not None:
        report["linux_replay"] = replay_linux(nodes, ranks, free, owners, active_fixed, fixed_no_map,
                                              [*header_reserves, dt[0], ramdisk], iomem, named_cma, pages)
        if scp_log is not None:
            report["historical_scp"] = corroborate_scp(scp_log, report["linux_replay"])
    if vmemmap_config is not None:
        check_recovery_tags(nodes)
        if (named_cma is None or not report["dynamic_coverage"].get("prefixes_conditional_on_device_ownership")
                or report["linux_replay"]["matching_layouts"] != 1):
            raise ValueError("Need matching recovery inventory, unique replay and named SSMR log")
        report["vmemmap_geometry"] = vmemmap_geometry(
            vmemmap_config, reference_layout, ranks, subtract(free, protected + owners), iomem, named_cma)
    elif reference_layout is not None:
        raise ValueError("Supply the reference configuration for the geometry check")
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dtb", type=Path)
    parser.add_argument("iomem", type=Path)
    parser.add_argument("--ssmr-log", type=Path, help="Private boot log with the named SSMR resource")
    parser.add_argument("--dynamic-coverage", action="store_true", help="Test every allowed placement of the six dynamic requests")
    parser.add_argument("--replay-linux", action="store_true",
                        help="Compare top-down allocation orders with the captured Linux resource tree")
    parser.add_argument("--lk-release-log", type=Path, help="Private LK log with the final mblock release sequence")
    parser.add_argument("--scp-log", type=Path, help="Check the reconstruction against the stock SCP mapping record")
    parser.add_argument("--vmemmap-config", type=Path, help="Check the historical 4.19 sparse memory geometry")
    parser.add_argument("--reference-tree", type=Path, help="Compile the layout probe against OPPO arm64 headers")
    args = parser.parse_args()
    if bool(args.reference_tree) != bool(args.vmemmap_config):
        parser.error("--reference-tree and --vmemmap-config must be supplied together")
    config = layout = None
    if args.reference_tree:
        from check_arm64_page_layout import reference_layout
        config = args.vmemmap_config.read_text()
        layout = reference_layout(args.reference_tree, config)
    releases = args.lk_release_log.read_text(errors="replace") if args.lk_release_log else None
    log = args.ssmr_log.read_text(errors="replace") if args.ssmr_log else None
    scp = args.scp_log.read_bytes() if args.scp_log else None
    print(json.dumps(inspect(args.dtb.read_bytes(), args.iomem.read_text(), log, scp_log=scp,
                             analyze_dynamic=args.dynamic_coverage, replay=args.replay_linux, release_log=releases,
                             vmemmap_config=config, reference_layout=layout), indent=2))


if __name__ == "__main__":
    main()
