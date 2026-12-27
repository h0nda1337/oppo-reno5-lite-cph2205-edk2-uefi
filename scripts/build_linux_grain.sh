#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Build a diskless diagnostic Image from an unpacked, clean Linux 6.12.117 tree.
set -euo pipefail
[[ $# == 2 ]] || { echo "Usage: $0 LINUX_SOURCE EMPTY_OUTPUT" >&2; exit 2; }
src=$(realpath -- "$1")
out=$(realpath -- "$2")
[[ -d "$out" && -z "$(ls -A "$out")" && -f "$src/Makefile" && -x "$src/scripts/config" ]]
export ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
export KBUILD_BUILD_USER=oppo-lab KBUILD_BUILD_HOST=ram KBUILD_BUILD_VERSION=1
export KBUILD_BUILD_TIMESTAMP='2026-12-26 12:00:00 +0000' LC_ALL=C
build=(make -s -C "$src" O="$out")
[[ $("${build[@]}" kernelversion) == 6.12.117 ]]
"${build[@]}" tinyconfig
cfg=("$src/scripts/config" --file "$out/.config")
# The ACPI interpreter needs the PCI config-space handler even with no root bridge.
# Keep the core. This kernel has no block layer, storage or networking drivers.
for key in ARM64_4K_PAGES ARM64_16K_PAGES ARM64_VA_BITS_{36,39,47,48,52} \
           ARM64_PA_BITS_52 ZONE_DMA ZONE_DMA32 RANDOMIZE_BASE KASAN MODULES \
           SWAP SUSPEND HIBERNATION BLOCK VIRTUALIZATION NET USB_SUPPORT MMC SCSI \
           DRM SYSFB_SIMPLEFB FRAMEBUFFER_CONSOLE FB_MODE_HELPERS CMA DMA_CMA \
           NUMA TRANSPARENT_HUGEPAGE KALLSYMS DEBUG_KERNEL FTRACE PERF_EVENTS \
           SLUB_DEBUG COMPAT KERNEL_GZIP IKCONFIG RUST WERROR HID_SUPPORT \
           CPU_IDLE CPU_FREQ SERIAL_AMBA_PL011 ACPI_AC ACPI_BATTERY ACPI_FAN \
           ACPI_THERMAL PCI_QUIRKS PCCARD HOTPLUG_PCI PCI_ENDPOINT PCI_IOV \
           PCI_PASID PCIEASPM PCIEPORTBUS CMDLINE_FORCE; do
  "${cfg[@]}" --disable "$key"
done
for key in EXPERT MULTIUSER PRINTK BUG ARM64_64K_PAGES ARM64_VA_BITS_42 \
           ARM64_PA_BITS_48 EFI ACPI PCI BLK_DEV_INITRD RD_GZIP BINFMT_ELF \
           PROC_FS PROC_SYSCTL SYSFS SYSCTL PROC_PAGE_MONITOR TMPFS SHMEM \
           DEVTMPFS TTY FB FB_DEVICE FB_EFI CC_OPTIMIZE_FOR_SIZE; do
  "${cfg[@]}" --enable "$key"
done
"${cfg[@]}" --set-val NR_CPUS 8 --set-val LOG_BUF_SHIFT 17 --set-str CMDLINE ''
"${build[@]}" olddefconfig
for key in ARM64_64K_PAGES ARM64_VA_BITS_42 EFI_STUB ACPI PCI ARM_PSCI_FW \
           BLK_DEV_INITRD RD_GZIP PROC_PAGE_MONITOR DEVTMPFS FB_DEVICE FB_EFI \
           SWIOTLB CC_OPTIMIZE_FOR_SIZE; do
  grep -qx "CONFIG_$key=y" "$out/.config" || { echo "Expected $key" >&2; exit 1; }
done
grep -qx 'CONFIG_NR_CPUS=8' "$out/.config"
grep -qx 'CONFIG_CMDLINE=""' "$out/.config"
if grep -E '^CONFIG_(ARM64_(4|16)K_PAGES|MODULES|BLOCK|MMC|NET|SWAP|CMA|DMA_CMA|ZONE_DMA|ZONE_DMA32|USB_SUPPORT|SERIAL_AMBA_PL011|CMDLINE_FORCE)=' "$out/.config"; then
  echo 'Unexpected driver or memory configuration' >&2
  exit 1
fi
"${build[@]}" -j"${JOBS:-5}" Image
sha256sum "$out/arch/arm64/boot/Image" "$out/.config"
