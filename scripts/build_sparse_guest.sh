#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Build the independent diskless ARM64 reference guest in an unpacked source tree.
set -euo pipefail
if (( $# != 2 )); then
  echo "usage: $0 /path/to/linux-4.19.191 /path/to/empty-build-directory" >&2
  exit 2
fi
src=$(realpath "$1")
out=$(realpath "$2")
[[ -f "$src/Makefile" && -d "$out" && -z "$(ls -A "$out")" ]] || exit 2
export ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
build=(make -C "$src" O="$out" HOSTCFLAGS=-fcommon)
[[ $(make -s -C "$src" kernelversion) == 4.19.191 ]] || exit 2
"${build[@]}" tinyconfig
config=("$src/scripts/config" --file "$out/.config")
for option in EXPERT PRINTK BUG KALLSYMS KALLSYMS_ALL MULTIUSER SMP ARM64_4K_PAGES ARM64_VA_BITS_39 \
              ARM64_PA_BITS_48 ARCH_VIRT SPARSEMEM_MANUAL SPARSEMEM_VMEMMAP CGROUPS MEMCG SLUB \
              BLK_DEV_INITRD RD_GZIP BINFMT_ELF PROC_FS SYSFS SYSCTL TMPFS SHMEM DEVTMPFS \
              TTY SERIAL_AMBA_PL011 SERIAL_AMBA_PL011_CONSOLE ARM_GIC_V3 ARM_PSCI_FW \
              CMA DMA_CMA OF_RESERVED_MEM; do
  "${config[@]}" --enable "$option"
done
"${config[@]}" --disable SLOB --disable SLAB --disable SLUB_DEBUG --disable NUMA \
  --disable ARM64_VA_BITS_48 --disable FLATMEM_MANUAL --set-val NR_CPUS 64 --set-val LOG_BUF_SHIFT 19
"${build[@]}" olddefconfig
for option in PRINTK KALLSYMS SMP ARM64_4K_PAGES ARM64_VA_BITS_39 SPARSEMEM_VMEMMAP MEMCG SLUB \
              BLK_DEV_INITRD RD_GZIP BINFMT_ELF PROC_FS SYSFS TMPFS DEVTMPFS \
              SERIAL_AMBA_PL011_CONSOLE ARM_GIC_V3 CMA DMA_CMA OF_RESERVED_MEM; do
  grep -qx "CONFIG_$option=y" "$out/.config" || { echo "Missing $option" >&2; exit 1; }
done
"${build[@]}" -j"${JOBS:-8}" Image
