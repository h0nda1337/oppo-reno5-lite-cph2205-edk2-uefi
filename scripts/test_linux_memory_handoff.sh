#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Measure Linux MemTotal after booting a local ARM64 EFI-stub Image through AAVMF.
set -euo pipefail
cd "$(dirname "$0")/.."
kernel=$(realpath "${1:?Pass the path to an uncompressed ARM64 EFI-stub Image}")
firmware=$(realpath "${AAVMF_CODE:-/usr/share/AAVMF/AAVMF_CODE.fd}")
mkdir -p .build/hardware
work=$(mktemp -d "$PWD/.build/hardware/linux-handoff.XXXXXXXX")
mkdir -p "$work/root/proc" "$work/root/sys" "$work/root/dev"
aarch64-linux-gnu-gcc -O2 -Wall -Wextra -Werror -static -o "$work/root/init" scripts/qemu-hardware/linux-memory-init.c
cd "$work"
printf 'Guest serial logs: %s\n' "$work"
(cd root && printf '%s\n' init proc sys dev | cpio -o --quiet -H newc) | gzip -n > initrd.gz

machine=virt,gic-version=3,acpi=off
args=(-cpu cortex-a76 -smp 2 -m 6144M -accel tcg -nodefaults -display none -nic none -monitor none)
qemu-system-aarch64 -machine "$machine,dumpdtb=generated.dtb" "${args[@]}"
# QEMU pads its dump. Pack it before handing it back for the EFI stub to extend.
dtc -q -I dtb -O dtb -o baseline.dtb generated.dtb
for policy in baseline reserved reusable; do
    if [[ "$policy" != baseline ]]; then
        cp baseline.dtb "$policy.dtb"
        parent=/reserved-memory
        node="$parent/test-pool@140000000"
        fdtput -p -c "$policy.dtb" "$node"
        fdtput -t x "$policy.dtb" "$parent" '#address-cells' 2
        fdtput -t x "$policy.dtb" "$parent" '#size-cells' 2
        fdtput "$policy.dtb" "$parent" ranges
        # Keep the synthetic pool clear of the firmware and EFI stub allocations.
        fdtput -t x "$policy.dtb" "$node" reg 1 40000000 0 19000000
        if [[ "$policy" == reserved ]]; then
            fdtput "$policy.dtb" "$node" no-map
        else
            fdtput -t s "$policy.dtb" "$node" compatible shared-dma-pool
            fdtput "$policy.dtb" "$node" reusable
        fi
    fi
    timeout 180 qemu-system-aarch64 -machine "$machine" "${args[@]}" -no-reboot \
        -bios "$firmware" -dtb "$policy.dtb" -kernel "$kernel" -initrd initrd.gz \
        -append 'console=ttyAMA0 rdinit=/init acpi=off nokaslr panic=-1' -serial "file:$policy.log"
    grep -F 'PASS Linux ARM64 EFI memory' "$policy.log" >/dev/null
    grep -F 'OS MEMORY kernel=' "$policy.log"
done
python3 - <<'PY'
from pathlib import Path
import re

def counters(policy):
    text = Path(policy + ".log").read_text(errors="replace")
    if ("EFI stub: Exiting boot services..." not in text or
            not re.search(r"efi: EFI v[0-9.]+ by [^\n]*EDK II", text)):
        raise ValueError(f"{policy}: Linux did not identify EDK II")
    if "failed to reserve memory for node 'test-pool@" in text:
        raise ValueError(f"{policy}: Linux could not reserve the test pool")
    matches = re.findall(r"OS MEMORY kernel=[^\s]+ arch=aarch64 page=4096 policy=(\w+) total_kib=(\d+) cma_kib=(\d+)", text)
    if len(matches) != 1 or matches[0][0] != policy:
        raise ValueError(f"{policy}: unexpected device tree or memory report")
    return tuple(map(int, matches[0][1:]))

baseline, reserved, reusable = [counters(p) for p in ("baseline", "reserved", "reusable")]
pool_kib = 400 * 1024
if reusable[1] - baseline[1] != pool_kib or reserved[1] != baseline[1]:
    raise ValueError("CMA does not match the 400 MiB pool")
# Page tables and kernel metadata can differ between maps. Require both
# comparisons to recover the size of the pool to within one percent.
for comparison, total in (("baseline", baseline[0]), ("reusable", reusable[0])):
    gain = total - reserved[0]
    if abs(gain - pool_kib) > pool_kib // 100:
        raise ValueError(f"{comparison}: MemTotal differs from reserved by {gain} KiB")
print("PASS Linux MemTotal and CMA compared after three EFI boots")
PY
