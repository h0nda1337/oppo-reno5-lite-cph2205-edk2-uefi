#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Offline cross-check of CPH2205 recovery LK, FDT and historical Linux geometry."""
import argparse
import json
import re
import struct
from pathlib import Path

import inspect_lk_memory as lk
from inspect_platform import check_recovery_tags, parse_recovery_fdt


LOGO = (0x7E800000, 0x7F800000)
SCP = (0x8F000000, 0x8F380000)
KERNEL = 0x40080000
ADSP_NODE = "/soc/adsp@10600000"
SCP_NODE = "/soc/scp@10500000"
ADSP_REQUEST = "reserve-memory-adsp_share"
SCP_REQUEST = "reserve-memory-scp_share"
CONSUMERS = {
    ADSP_NODE: (b"mediatek,audio_dsp", 0x10600000, 0x10000),
    SCP_NODE: (b"mediatek,scp", 0x10500000, 0x80000),
}


def check_fdt(nodes):
    """Disabled devices and live dynamic no-map requests are separate facts."""
    check_recovery_tags(nodes)
    for path in ("/soc", "/reserved-memory"):
        bus = nodes.get(path, {})
        if ("status" in bus or bus.get("ranges") != b"" or
                any(bus.get(k) != struct.pack(">I", 2) for k in ("#size-cells", "#address-cells"))):
            raise ValueError("Unexpected bus geometry or status")
    markers = {}
    for path, (compatible, base, size) in CONSUMERS.items():
        device = nodes.get(path, {})
        if (device.get("compatible") != compatible + b"\0"
                or device.get("status") != b"disabled"
                or device.get("reg", b"")[:16] != struct.pack(">QQ", base, size)):
            raise ValueError("Missing disabled DSP consumer or changed register window")
        markers[compatible] = path
    for name, size, align, span in ((ADSP_REQUEST, 0x1000000, 0x10000, 0x40000000),
                                    (SCP_REQUEST, 0x380000, 0x1000000, 0x50000000)):
        path = "/reserved-memory/" + name
        compatible = b"mediatek," + name.encode("ascii")
        if nodes.get(path) != {
                "compatible": compatible + b"\0", "no-map": b"",
                "size": struct.pack(">Q", size), "alignment": struct.pack(">Q", align),
                "alloc-ranges": struct.pack(">QQ", 0x40000000, span)}:
            raise ValueError("Changed dynamic DSP request")
        markers[compatible] = path
    if (nodes[SCP_NODE].get("core_1") != b"enable\0"
            or nodes[SCP_NODE].get("scp_mem_key") != b"mediatek,reserve-memory-scp_share\0"):
        raise ValueError("Changed SCP binding")
    for path, props in nodes.items():
        if (path.rsplit("/", 1)[-1].split("@")[0] in ("adsp", "scp") and path not in CONSUMERS):
            raise ValueError("Unexpected DSP node alias")
        if "scp_mem_key" in props and path != SCP_NODE:
            raise ValueError("Ambiguous SCP key")
        for compatible in props.get("compatible", b"").split(b"\0"):
            if compatible in markers and markers[compatible] != path:
                raise ValueError("Duplicate DSP compatible")
        if path.startswith("/soc/") and path.count("/") == 2:
            registers = props.get("reg", b"")
            if len(registers) % 16:
                raise ValueError("Invalid register tuple")
            for base, size in struct.iter_unpack(">QQ", registers):
                if base + size > 1 << 64:
                    raise ValueError("Invalid register interval")
                for target, (_, address, length) in CONSUMERS.items():
                    if path != target and base < address + length and base + size > address:
                        raise ValueError("Overlapping DSP register alias")


# Only accept complete, ordered LK messages. Profile lines alone do not show
# whether a firmware was loaded. The skip messages and disabled status matter.
MODE = re.compile(r"set_boot_info_to_rpmb: secureboot_state:[0-9]+ lock_state:[0-9]+ boot_mode:([0-9]+)")
TICK = re.compile(r"\[([0-9]{1,10})\] (.*)")
PROFILE = r"\[PROFILE\] ::: lvl\([12]\) load "
EVENTS = {
    "logo": r"mblock_reserve-R start: 0x7e800000, sz: 0x1000000 map:0 name:logo_db_addr_pa",
    "image": r"\[PROFILE\] ::: lvl\(1\) load recovery image takes [0-9]+ ms",
    "disable_scp": r"DISABLE SCP",
    "scp_profile": PROFILE + r"scp takes 0 ms",
    "skip_modem": r"\[ccci\] recovery mode, no need load modem",
    "modem_profile": PROFILE + r"modem image takes [01] ms",
    "skip_adsp": r"\[adsp\] recovery mode, no need to load adsp",
    "adsp_profile": PROFILE + r"adsp takes 0 ms",
    "scp_disabled": r"\[SCP\] set core status=disabled",
    "adsp_disabled": r"\[adsp\] set status=disabled",
    "release": r"mblock_create mblock start: 0x7e800000 size: 0x1000000 name: logo_db_addr_pa",
    "sanity": r"mblock_sanity_check:PASS",
    "handoff": r"booting linux @ 0x[0-9a-f]+, ramdisk @ 0x[0-9a-f]+ \([0-9]+\)",
    "aborted": r"panic \(caller 0x[0-9a-f]+\): decompress kernel image fail!!!",
}
PREFIX = ["logo", "mode2", "image", "disable_scp", "scp_profile", "skip_modem",
          "modem_profile", "skip_adsp", "adsp_profile"]
COMPLETE = PREFIX + ["scp_disabled", "adsp_disabled", "release", "sanity", "handoff"]
RELEVANT = re.compile(
    r"set_boot_info_to_rpmb\s*:.*(?:secureboot_state|boot_mode)|(?:ENABLE|DISABLE)\s+(?:SCP|ADSP)"
    r"|\[\s*(?:adsp|scp)\s*\]|\[\s*ccci\s*\]\s*(?:recovery|normal)"
    r"|\[\s*PROFILE\s*\].*load\s+(?:adsp|scp|recovery\s+image|modem\s+image)"
    r"|mblock_sanity_check|booting\s+linux|panic\s+\(caller|mblock_(?:reserve|create).*logo_db_addr_pa",
    re.IGNORECASE)
# Other LK messages can report a conflicting load in either word order. Broaden
# detection only. Never normalize an event before matching the exact allowlist.
TARGET = re.compile(r"\b(?:adsp|scp|ccci|modem|md1)\b", re.IGNORECASE)
ACTION = re.compile(r"\b(?:(?:load|boot|start)(?:ed|ing)?|(?:enabl|disabl)(?:e|ed|ing)|status)\b",
                    re.IGNORECASE)


def sequences(log):
    current = []
    for line in log.splitlines():
        line = line.strip()
        if line == "[PMIC]Preloader Start" or re.fullmatch(r"\[[0-9]+\] welcome to lk", line):
            if current:
                yield current
            current = []
        current.append(line)
    if current:
        yield current


def check_runs(log, buffers, ramdisk):
    if buffers.get("logo_db_addr_pa") != LOGO:
        raise ValueError("Wrong LK logo interval")
    complete = aborted = 0
    for lines in sequences(log):
        events = []
        ticks = []
        for line in lines:
            match = TICK.fullmatch(line)
            if not match:
                if (re.match(r"^\[\s*[0-9]+\s*\]", line) or RELEVANT.match(line)
                        or RELEVANT.match(re.sub(r"^\[[^]]*\]\s*", "", line))):
                    raise ValueError("Unframed LK event")
                continue
            message = match[2]
            if not events or events[-1] not in ("handoff", "aborted"):
                ticks.append(int(match[1]))
            if not RELEVANT.match(message.lstrip()):
                words = message.replace("_", " ")
                if TARGET.search(words) and ACTION.search(words):
                    events.append("other_load")
                continue
            mode = MODE.fullmatch(message)
            if mode:
                events.append("mode" + mode[1])
            else:
                events.append(next((key for key, pattern in EVENTS.items()
                                    if re.fullmatch(pattern, message)), "unexpected"))
        # Fastboot (mode 99) loads the modem to query the radio version.
        # Never discard that evidence if any recovery marker is also present.
        if (all(event in ("logo", "mode99", "other_load") for event in events)
                and ("other_load" not in events or "mode99" in events)):
            continue
        if (lines[0] != "[0] welcome to lk" or any(a > b for a, b in zip(ticks, ticks[1:]))):
            raise ValueError("Unframed or non-monotonic LK run")
        if events == PREFIX + ["aborted"]:
            aborted += 1
        elif events == COMPLETE and lk.check_lk_release_log("\n".join(lines), buffers, KERNEL, ramdisk) == 1:
            complete += 1
        else:
            raise ValueError("Incomplete or contradictory recovery sequence")
    if not complete or lk.check_lk_release_log(log, buffers, KERNEL, ramdisk) != complete:
        raise ValueError("No complete recovery sequence or unmatched release")
    return {"complete_recovery_sequences": complete, "aborted_before_handoff": aborted}


def check_replay(replay):
    expected = {"orders": 720, "complete_orders": 720, "distinct_layouts": 2, "matching_layouts": 1}
    placements = replay.get("placements", [])
    requests = {ADSP_REQUEST, SCP_REQUEST, lk.CMA_NAME, lk.SSPM_NAME,
                "wifi-reserve-memory", "consys-reserve-memory"}
    if (any(replay.get(k) != v for k, v in expected.items()) or len(placements) != 6
            or {row["request"] for row in placements} != requests):
        raise ValueError("Incomplete or ambiguous Linux replay")
    for request, (base, end), owner in ((ADSP_REQUEST, LOGO, True), (SCP_REQUEST, SCP, False)):
        row = {"request": request, "base": hex(base), "end_exclusive": hex(end),
               "lk_free_bytes": 0 if owner else end - base,
               "lk_owner_bytes": end - base if owner else 0}
        if row not in placements:
            raise ValueError("Linux placement or LK class changed")
        expected[request] = row
    return expected


def inspect(raw, iomem, log, scp_log=None):
    nodes = parse_recovery_fdt(raw)
    check_fdt(nodes)
    _, _, owners = lk.lk_layout(nodes["/memory"])
    buffers = lk.final_lk_owners(nodes, owners)
    # The reserve event says map:0. Unlike retained owners, released buffers
    # have no final no-map property to compare against the early v2 record.
    offset = 3096 + 152 * owners.index(LOGO) + 16
    if struct.unpack_from("<I", nodes["/memory"]["mblock_info"], offset) != (0,):
        raise ValueError("Early logo mapping disagrees with LK")
    ramdisk = tuple(int.from_bytes(nodes["/chosen"]["linux,initrd-" + key], "big")
                    for key in ("start", "end"))
    runs = check_runs(log, buffers, ramdisk)
    report = lk.inspect(raw, iomem, replay=True, release_log=log, scp_log=scp_log)
    if report["lk_releases"]["matching_log_sequences"] != runs["complete_recovery_sequences"]:
        raise ValueError("Different release counts")
    return {
        "lk": {"boot_mode": 2, **runs, "logo_returned_before_handoff": True,
               "disable_scp": True, "skip_modem": True, "skip_adsp": True},
        "recovery_fdt": {"adsp_disabled": True, "scp_disabled": True,
                         "both_dynamic_no_map_requests_present": True},
        "linux_replay": check_replay(report["linux_replay"]),
        "historical_scp_corroborated": "historical_scp" in report,
        "scope": "Cross-capture geometry only. Sequences may repeat. No proof of idle cores, DMA "
                 "isolation, same-boot Linux placement or permission to reuse these ranges.",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dtb", type=Path)
    parser.add_argument("iomem", type=Path)
    parser.add_argument("lk_log", type=Path)
    parser.add_argument("--scp-log", type=Path)
    args = parser.parse_args()
    try:
        report = inspect(args.dtb.read_bytes(), args.iomem.read_text(encoding="utf-8-sig"),
                         args.lk_log.read_text(encoding="utf-8-sig"),
                         args.scp_log.read_bytes() if args.scp_log else None)
    except (OSError, ValueError, KeyError, IndexError, struct.error, OverflowError):
        # Private paths, boot logs, and values from untrusted nodes must stay local.
        parser.exit(1, "DSP cross-check failed: missing, malformed or inconsistent evidence\n")
    print(json.dumps(report, indent=2, sort_keys=True))


if __name__ == "__main__":
    main()
