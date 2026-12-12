#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Run only on a diskless QEMU virt guest with a matching ARM64 kernel and Kbuild tree.
set -euo pipefail
cd "$(dirname "$0")/.."
kernel=$(realpath "${1:?Pass an ARM64 EFI-stub Image}")
headers=$(realpath "${2:?Pass its prepared ARM64 kernel headers}")
firmware=$(realpath "${AAVMF_CODE:-/usr/share/AAVMF/AAVMF_CODE.fd}")
src="$PWD/scripts/qemu-hardware"
root="$PWD"
if [[ $# -gt 3 || ($# -eq 3 && $3 != --efi-reservation) ]]; then
    echo "Usage: $0 Image kernel-headers [--efi-reservation]" >&2
    exit 2
fi
map_flags=()
if [[ ${3:-} == --efi-reservation ]]; then
    edk2=$(realpath "${EDK2_HEADERS:-third_party/edk2}")
    map_flags=(-DMEASURE_EFI_RESERVATION -std=gnu11 -fshort-wchar
               -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/AArch64"
               -I"$root/OppoReno5LitePkg/Include" "$src/linux-efi-map.c"
               "$root/OppoReno5LitePkg/Library/OppoMemoryPlanLib/OsMemoryMap.c")
fi
mkdir -p .build/hardware
work=$(mktemp -d "$PWD/.build/hardware/cma-consumer.XXXXXXXX")
printf 'QEMU test results in %s\n' "$work"
mkdir -p "$work/module" "$work/root"/{proc,sys,dev}
observer="$PWD/scripts/linux-ram-observer"
cp "$src/cma-consumer/lab_cma_consumer.c" "$observer/ram_owner_observer.c" "$work/module/"
cat "$src/cma-consumer/Kbuild" "$observer/Kbuild" > "$work/module/Kbuild"
cd "$work"
make -s -j2 -C "$headers" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$work/module" modules
cp module/{lab_cma_consumer,ram_owner_observer}.ko root/
aarch64-linux-gnu-gcc -O2 -Wall -Wextra -Werror -static "${map_flags[@]}" "$src/cma-consumer/load-test.c" -o root/init
aarch64-linux-gnu-gcc -O2 -Wall -Wextra -Werror -static "$src/linux-memory-init.c" -o root/memory-init
(cd root && printf '%s\n' init memory-init lab_cma_consumer.ko ram_owner_observer.ko proc sys dev | cpio -o --quiet -H newc) | gzip -n > initrd.gz

machine=virt,gic-version=3,acpi=off
args=(-cpu cortex-a76 -smp 2 -m 7168M -accel tcg -nodefaults -display none -nic none -monitor none)
qemu-system-aarch64 -machine "$machine,dumpdtb=base.dtb" "${args[@]}"
dtc -q -@ -I dts -O dtb "$src/cma-consumer/pools.dts" -o pools.dtbo
fdtoverlay -i base.dtb -o high.dtb pools.dtbo
cp high.dtb low.dtb
cp high.dtb unbound.dtb
device=/cma-binding-probe
fdtput -t x low.dtb "$device" memory-region "$(fdtget -t x low.dtb /reserved-memory/low-pool phandle)"
fdtput -d unbound.dtb "$device" memory-region
for policy in high low unbound declared; do
    tree=$policy
    init_args=
    if [[ $policy == declared ]]; then
        tree=high
        init_args=' -- observer-only'
    fi
    timeout 180 qemu-system-aarch64 -machine "$machine" "${args[@]}" -no-reboot \
        -bios "$firmware" -dtb "$tree.dtb" -kernel "$kernel" -initrd initrd.gz \
        -append "console=ttyAMA0 rdinit=/init acpi=off nokaslr panic=-1$init_args" -serial "file:$policy.log"
    grep -E 'LAB CMA |RAM OWNER |OS MEMORY kernel=|FAIL ' "$policy.log"
done

python3 - <<'PY'
from pathlib import Path
import re

cma = []
expected_pools = {"high-pool": (0x1a6000000, 400 << 20), "low-pool": (0xa0000000, 16 << 20)}
for policy in ("high", "low", "unbound", "declared"):
    expected = expected_pools.get(policy + "-pool")
    log = Path(policy + ".log").read_text(errors="replace")
    if ("EFI stub: Exiting boot services..." not in log or "PASS Linux ARM64 EFI memory" not in log or
            re.search(r"FAIL |failed to reserve memory for node|Kernel panic|Bad page state|BUG:", log, re.I)):
        raise SystemExit(f"{policy}: guest did not complete cleanly")
    reports = re.findall(r"OS MEMORY kernel=\S+ arch=aarch64 page=4096 policy=baseline total_kib=\d+ cma_kib=(\d+)", log)
    if len(reports) != 1:
        raise SystemExit(f"{policy}: missing or ambiguous Linux counters")
    cma.append(int(reports[0]))
    pools = re.findall(r"OF: reserved mem: 0x([0-9a-f]+)\.\.0x([0-9a-f]+) \(\d+ KiB\) map reusable (high-pool|low-pool)\b", log)
    actual = {name: (int(lo, 16), int(hi, 16) + 1 - int(lo, 16)) for lo, hi, name in pools}
    if len(pools) != len(expected_pools) or actual != expected_pools:
        raise SystemExit(f"{policy}: Linux did not instantiate both expected pools")
    allocations = re.findall(r"LAB CMA ALLOCATED base=(0x[0-9a-f]+) size=(0x[0-9a-f]+) dma=(0x[0-9a-f]+) bytes=(\d+)", log)
    if log.count("LAB CMA UNBOUND") != int(policy == "unbound") or len(allocations) != int(expected is not None):
        raise SystemExit(f"{policy}: unexpected device binding")
    bound = re.findall(r"RAM OWNER BOUND base=(0x[0-9a-f]+) size=(0x[0-9a-f]+) driver=lab-cma-consumer\b", log)
    if (len(bound) != int(expected is not None) or log.count("RAM OWNER NO MATCH") != int(policy == "unbound")
            or log.count("RAM OWNER NO DRIVER") != int(policy == "declared")):
        raise SystemExit(f"{policy}: inconsistent observation of bound device")
    if bound and tuple(int(value, 16) for value in bound[0]) != expected:
        raise SystemExit(f"{policy}: observer reported the wrong device pool")
    if allocations:
        base, size, dma, count = (int(value, 0) for value in allocations[0])
        if (base, size) != expected or count != 65536 or not base <= dma <= base + size - count:
            raise SystemExit(f"{policy}: allocation outside the expected pool")
if len(set(cma)) != 1 or cma[0] < (400 + 16) * 1024:
    raise SystemExit(f"CMA pools were not comparable across boots: {cma}")
print(f"PASS distinguished high, low, missing link and missing driver with the same CmaTotal ({cma[0]} KiB)")
PY

if [[ ${3:-} == --efi-reservation ]]; then
    EDK2_HEADERS="$edk2" python3 "$root/scripts/test_linux_efi_cma.py" "$kernel" "$work" --code "$firmware"
fi
