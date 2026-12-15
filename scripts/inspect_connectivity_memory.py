#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check CPH2205 recovery Wi-Fi and consys reservations offline, without device access."""
import argparse
import json
from pathlib import Path
import struct

import inspect_lk_memory as lk
from inspect_platform import check_recovery_tags, parse_recovery_fdt


# Device path, compatible, reservation compatible, request size, inferred stock base.
CONSUMERS = {
    "wifi": ("/soc/wifi@18000000", b"mediatek,wifi\0", b"shared-dma-pool\0", 6 << 20, 0xbf000000),
    "consys": ("/soc/consys@18002000", b"mediatek,mt6779-consys\0",
               b"mediatek,consys-reserve-memory\0", 4 << 20, 0xbe000000),
}
BLOCK = 16 << 20
GUARD = 64 << 10
PREFIX = 6 << 20
WINDOW = (0x40000000, 0xc0000000)


def validate_links(nodes):
    check_recovery_tags(nodes)
    # Index both spellings, including disabled nodes. Never resolve a
    # reference by assuming that phandle numbers stay fixed between builds.
    owners, users = {}, {}
    for path, props in nodes.items():
        for field in ("phandle", "linux,phandle"):
            if field not in props:
                continue
            token = props[field]
            if (len(token) != 4 or int.from_bytes(token, "big") in (0, 0xffffffff) or
                    token != props.get("phandle", token) or owners.setdefault(token, path) != path):
                raise ValueError("Invalid or ambiguous phandle owner")
        if "memory-region" in props:
            refs = props["memory-region"]
            if not refs or len(refs) % 4:
                raise ValueError("Invalid memory-region cells")
            for i in range(0, len(refs), 4):
                users.setdefault(refs[i:i+4], []).append(path)
    if users.keys() - owners.keys():
        raise ValueError("Unresolved memory-region")

    enabled = (None, b"ok\0", b"okay\0")
    for path in ("/", "/soc", "/reserved-memory"):
        if (path not in nodes or nodes[path].get("status") not in enabled or
                (path != "/" and nodes[path].get("ranges") != b"") or
                any(nodes[path].get(k) != struct.pack(">I", 2) for k in ("#address-cells", "#size-cells"))):
            raise ValueError("Unexpected consumer or reservation parent")
    for key, (path, compatible, pool, _, _) in CONSUMERS.items():
        target = "/reserved-memory/" + key + "-reserve-memory"
        dev, region = nodes.get(path, {}), nodes.get(target, {})
        token = region.get("phandle")
        if (dev.get("compatible") != compatible or dev.get("status") not in enabled or
                region.get("compatible") != pool or region.get("status") not in enabled or
                owners.get(token) != target or dev.get("memory-region") != token or
                users.get(token) != [path] or
                any(other != path and compatible[:-1] in p.get("compatible", b"").split(b"\0")
                    for other, p in nodes.items())):
            raise ValueError("Missing or ambiguous " + key + " reservation link")


def compare(nodes, ranks, projection, replay):
    validate_links(nodes)
    if not projection or replay.get("matching_layouts") != 1:
        raise ValueError("Expected a recovery prefix projection and unique historical replay")
    requests = {req.name: req for req in lk.board_requests(nodes, ranks)}
    bases = range(0xa0000000, 0xc0000000, BLOCK)
    guards = [(b, b + GUARD) for b in bases[:30]]
    full = [(b, b + PREFIX) for b in bases[-2:]]
    tested = [(b + GUARD, b + BLOCK) for b in bases[:30]] + [(bases[30] + PREFIX, bases[31])]
    if (projection["guards"] != lk.describe(guards) or projection["historical_exclusions"] != lk.describe(full)
            or projection["ranges"] != lk.describe(tested)):
        raise ValueError("Unexpected prefix geometry")

    # Overestimate reach with all other DRAM available. Always count the
    # same prospective OS bytes, even when a guard is hypothetically lost.
    before = lk.subtract(lk.merge_ranges(ranks), full)
    after = lk.subtract(before, guards)
    result = {}
    for key, (path, _, _, size, base) in CONSUMERS.items():
        name = key + "-reserve-memory"
        req = requests[name]
        placements = [p for p in replay["placements"] if p["request"] == name]
        if (req != lk.DynamicRequest(name, size, BLOCK, WINDOW) or
                "alloc-range" in nodes["/reserved-memory/" + name] or len(placements) != 1 or
                placements[0]["base"] != hex(base) or placements[0]["end_exclusive"] != hex(base + size)):
            raise ValueError("Unexpected " + key + " allocation or reconstruction")

        def reach(memory):
            spans = lk.possible_allocations(memory, [req.window], req.size, req.alignment)
            return lk.intersect(tested, spans)

        expected = [(b + GUARD, b + size) for b in bases[:30]]
        original, guarded = reach(before), reach(after)
        if original != expected or guarded:
            raise ValueError("Unexpected " + key + " reach")
        for guard, affected in zip(guards, expected):
            if reach(after + [guard]) != [affected]:
                raise ValueError("Unexpected reach after a single guard loss")
        result[key] = dict(consumer=path, reservation="/reserved-memory/" + name,
                           inferred_historical_range=lk.describe([(base, base + size)])[0],
                           request_bytes=size, alignment_bytes=BLOCK,
                           before_overlap_bytes=sum(b-a for a, b in original), after_overlap_bytes=0,
                           single_guard_loss_overlap_bytes=size-GUARD, guards_checked=len(guards))
    return {"scope": "Offline union of possible placements per consumer, not additive. "
                     "Live ownership and autonomous DMA remain unknown.",
            "consumers": result}


def inspect(raw, iomem, ssmr_log):
    nodes = parse_recovery_fdt(raw)
    report = lk.inspect(raw, iomem, ssmr_log, analyze_dynamic=True, replay=True)
    projection = report["dynamic_coverage"].get("prefixes_conditional_on_device_ownership")
    return compare(nodes, lk.lk_layout(nodes["/memory"])[0], projection, report["linux_replay"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dtb", type=Path)
    parser.add_argument("iomem", type=Path)
    parser.add_argument("--ssmr-log", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = inspect(args.dtb.read_bytes(), args.iomem.read_text(encoding="utf-8-sig"),
                         args.ssmr_log.read_text(encoding="utf-8-sig"))
    except (ValueError, KeyError, OSError, struct.error, IndexError, OverflowError):
        parser.error("Cannot establish the recovery connectivity profile from these inputs")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
