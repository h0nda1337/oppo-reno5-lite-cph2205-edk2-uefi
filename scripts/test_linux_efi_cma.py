#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare an EFI reservation with a device-bound dynamic CMA pool in QEMU."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from inspect_lk_memory import intersect
from test_linux_ram_screen import build_reservation_fixture


MIB = 1 << 20
HIGH = 0x1a6000000
FALLBACK = 0xa1000000
POOL = 400 * MIB


def check(log, reserved_mib, placement):
    def one(pattern):
        matches = re.findall(pattern, log)
        if len(matches) != 1:
            raise ValueError(f"Expected a single {pattern!r}, got {matches}")
        return matches[0]

    if ("EFI stub: Exiting boot services..." not in log or "PASS Linux ARM64 EFI memory" not in log or
            re.search(r"FAIL |Kernel panic|Bad page state|BUG:", log, re.I)):
        raise ValueError("Guest did not complete the measurement")
    reserved = int(one(r"EFI MAP RESERVED KIB (\d+)"))
    total, cma = map(int, one(r"policy=baseline total_kib=(\d+) cma_kib=(\d+)"))
    if reserved != reserved_mib * 1024 or not 0 < cma <= total:
        raise ValueError(f"Unexpected kernel counters: {reserved}, {total}, {cma}")

    bound = re.findall(r"RAM OWNER BOUND base=(0x[0-9a-f]+) size=(0x[0-9a-f]+) driver=lab-cma-consumer\b", log)
    allocations = re.findall(r"LAB CMA ALLOCATED base=(0x[0-9a-f]+) size=(0x[0-9a-f]+) dma=(0x[0-9a-f]+) bytes=(\d+)", log)
    failed = re.findall(r"OF: reserved mem: failed to allocate memory for node '([^']+)'", log)
    if not bound:
        if (placement != "unavailable" or allocations or failed != ["high-pool"] or
                log.count("RAM OWNER NO DRIVER") != 1 or "RAM OWNER NO MATCH" in log):
            raise ValueError("Missing expected CMA binding")
        return reserved, total, cma, None, None
    if (len(bound) != 1 or len(allocations) != 1 or failed or "RAM OWNER NO " in log or
            placement == "unavailable"):
        raise ValueError("Inconsistent result from the synthetic consumer")
    base, size = (int(value, 16) for value in bound[0])
    alloc_base, alloc_size, dma, count = (int(value, 0) for value in allocations[0])
    if (size != POOL or base % (16 * MIB) or (base, size) != (alloc_base, alloc_size) or
            count != 65536 or not base <= dma <= base + size - count):
        raise ValueError("Device allocation and observer disagree")
    if ((placement == "high" and base != HIGH) or
            (placement == "fallback" and base != FALLBACK) or
            (reserved and base < HIGH + POOL and HIGH < base + size)):
        raise ValueError(f"Unexpected placement at {base:#x}")
    # Intersection with the 31 low intervals identified in the CPH2205 captures.
    candidates = [(block + 6 * MIB, block + 16 * MIB)
                  for block in range(0xa0000000, 0xbf000000, 16 * MIB)]
    overlap = sum(b - a for a, b in intersect(candidates, [(base, base + size)]))
    return reserved, total, cma, base, overlap // 1024


def run(kernel, fixture, firmware):
    # fixture holds the diskless module test's DT, generated initrd and logs.
    work = Path(tempfile.mkdtemp(prefix="efi-cma.", dir=fixture))
    esp = work / "esp"
    esp.mkdir()
    shutil.copyfile(kernel, esp / "LINUX.EFI")
    shutil.copyfile(fixture / "initrd.gz", esp / "INITRD.GZ")
    build_reservation_fixture(work, 400, esp / "RESERVE.EFI")
    node = "/reserved-memory/high-pool"
    scenarios = [("control", 0, "high"), ("collision", 400, "unavailable"),
                 ("fallback", 400, "fallback"), ("unrestricted", 400, "anywhere")]
    totals = {}
    for name, reserve, placement in scenarios:
        tree = esp / "CASE.DTB"
        shutil.copyfile(fixture / "high.dtb", tree)
        if name == "fallback":
            cells = [HIGH >> 32, HIGH & 0xffffffff, 0, POOL, 0, FALLBACK, 0, POOL]
            subprocess.run(["fdtput", "-t", "x", tree, node, "alloc-ranges",
                            *(f"{cell:x}" for cell in cells)], check=True)
        if name == "unrestricted":
            subprocess.run(["fdtput", "-d", tree, node, "alloc-ranges"], check=True)
        commands = [r"fs0:\RESERVE.EFI"] if reserve else []
        commands += [r"fs0:\LINUX.EFI console=ttyAMA0 acpi=off nokaslr panic=-1 efi=debug "
                     r"dtb=\CASE.DTB initrd=\INITRD.GZ rdinit=/init -- measure-map", "reset -s"]
        (esp / "startup.nsh").write_bytes(("\r\n".join(commands) + "\r\n").encode("ascii"))
        serial = work / f"{name}.log"
        print(f"QEMU {name}: {serial}", flush=True)
        subprocess.run(["qemu-system-aarch64", "-machine", "virt,gic-version=3,acpi=off",
                        "-accel", "tcg", "-cpu", "cortex-a76", "-smp", "2", "-m", "7168M",
                        "-bios", firmware, "-display", "none", "-nic", "none", "-no-reboot",
                        "-monitor", "none", "-serial", f"file:{serial}",
                        "-drive", f"if=none,id=esp,format=vvfat,readonly=on,file=fat:{esp}",
                        "-device", "virtio-blk-pci,drive=esp,bootindex=1"], check=True, timeout=240)
        reserved, total, cma, base, overlap = check(serial.read_text(errors="replace"), reserve, placement)
        totals[name] = cma
        owner = "unbound" if base is None else f"{base:#x}"
        affected = "unknown" if overlap is None else f"{overlap} KiB"
        print(f"{name}: EFI reserved {reserved} KiB, MemTotal {total} KiB, CMA {cma} KiB, "
              f"owner {owner}, candidate overlap {affected}", flush=True)
    if not (totals["control"] == totals["fallback"] == totals["unrestricted"] ==
            totals["collision"] + POOL // 1024):
        raise ValueError(f"CMA totals disagree with the observed bindings: {totals}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("fixture", type=Path, help="Output directory of test_linux_cma_consumer.sh")
    parser.add_argument("--code", type=Path, default=Path("/usr/share/AAVMF/AAVMF_CODE.fd"))
    args = parser.parse_args()
    run(args.kernel.resolve(), args.fixture.resolve(), args.code)
