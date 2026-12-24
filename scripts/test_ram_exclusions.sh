#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
cd "$(dirname "$0")/.."
out=.build/ram-exclusions
mkdir -p "$out"
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
driver=OppoReno5LitePkg/Drivers/OppoBdsDxe
base=(-std=c11 -Wall -Wextra -Werror -fshort-wchar -I"$edk2/MdePkg/Include"
       -IOppoReno5LitePkg/Include -I"$driver")
sources=("$driver/RamExclusions.c" scripts/test_ram_exclusions.c)
for profile in control prefix edge slot; do
flags=("${base[@]}")
if [ "$profile" = slot ]; then flags+=(-DOPPO_LINUX_SLOT_LAB -DOPPO_LINUX_EDGE_LAB); fi
if [ "$profile" = edge ]; then flags+=(-DOPPO_LINUX_EDGE_LAB); fi
if [ "$profile" = prefix ]; then flags+=(-DOPPO_LINUX_PREFIX_LAB); fi
gcc "${flags[@]}" -I"$edk2/MdePkg/Include/X64" -g -O1 -fsanitize=address,undefined \
  -fno-omit-frame-pointer "${sources[@]}" -o "$out/host-$profile"
"$out/host-$profile"
aarch64-linux-gnu-gcc "${flags[@]}" -I"$edk2/MdePkg/Include/AArch64" -O2 -mstrict-align \
  -static "${sources[@]}" -o "$out/arm64-$profile"
qemu-aarch64 "$out/arm64-$profile"
done
