#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Synthetic ARM64 memory ownership exercise. No host modules are installed or loaded.
set -euo pipefail
cd "$(dirname "$0")/.."
kernel=$(realpath "${1:?Pass an ARM64 EFI-stub Image}")
headers=$(realpath "${2:?Pass its prepared kernel headers}")
src="$PWD/scripts/qemu-hardware"
observer="$PWD/scripts/linux-ram-observer"
mkdir -p .build/hardware
work=$(mktemp -d "$PWD/.build/hardware/cma-cycle.XXXXXXXX")
printf 'QEMU cycle in %s\n' "$work"
mkdir -p "$work/module" "$work/root"/{proc,sys,dev}
cp "$src/cma-consumer/lab_cma_cycle.c" "$observer/ram_owner_observer.c" "$work/module/"
printf 'obj-m += lab_cma_cycle.o ram_owner_observer.o\n' > "$work/module/Kbuild"
make -s -j2 -C "$headers" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$work/module" modules
cp "$work"/module/{lab_cma_cycle,ram_owner_observer}.ko "$work/root/"
flags=(-O2 -Wall -Wextra -Werror -static)
aarch64-linux-gnu-gcc "${flags[@]}" "$src/cma-consumer/cycle-init.c" -o "$work/root/init"
aarch64-linux-gnu-gcc "${flags[@]}" "$src/linux-memory-init.c" -o "$work/root/memory-init"
(cd "$work/root" && printf '%s\n' init memory-init lab_cma_cycle.ko ram_owner_observer.ko proc sys dev |
    cpio -o --quiet -H newc) | gzip -n > "$work/initrd.gz"
dtc -q -@ -I dts -O dtb "$src/cma-consumer/pools.dts" -o "$work/pools.dtbo"
python3 -B scripts/test_linux_cma_cycle.py "$kernel" "$work" "${@:3}"
