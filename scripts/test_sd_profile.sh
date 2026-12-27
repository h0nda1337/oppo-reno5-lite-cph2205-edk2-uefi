#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
mkdir -p .build/msdc
for profile in base rate dma; do
  flags=()
  file=.build/msdc/profile-$profile
  { printf '%s\n' '/dts-v1/;'; cat scripts/qemu-hardware/sd-profile.dtsi; } > "$file.dts"
  if [[ $profile != base ]]; then
    cat scripts/qemu-hardware/sd-rate.dtsi >> "$file.dts"
    flags+=(-DOPPO_SD_RATE_LAB)
  fi
  if [[ $profile == dma ]]; then
    flags+=(-DOPPO_SD_DMA_LAB)
    printf '%s\n' '/ { soc { ranges; }; };' >> "$file.dts"
  fi
  dtc -I dts -O dtb "$file.dts" -o "$file.dtb"
  gcc "${flags[@]}" -std=c11 -Wall -Wextra -Werror -fshort-wchar -O1 -g \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/X64" -IOppoReno5LitePkg/Include \
    OppoReno5LitePkg/Library/OppoHandoffLib/SdProfile.c \
    OppoReno5LitePkg/Library/OppoFdtLib/OppoFdtLib.c \
    scripts/test_sd_profile.c -o "$file-test"
  "$file-test" "$file.dtb" "$@"
  if [[ $profile == dma ]]; then
    for node in / /soc /soc/msdc@11240000; do
      for key in dma-ranges iommus iommu-map iommu-map-mask dma-coherent memory-region; do
        cp "$file.dtb" "$file-bad.dtb"
        fdtput "$file-bad.dtb" "$node" "$key"
        "$file-test" --deny "$file-bad.dtb"
      done
    done
    for node in / /soc; do
      for key in '#address-cells' '#size-cells'; do
        cp "$file.dtb" "$file-bad.dtb"
        fdtput -t i "$file-bad.dtb" "$node" "$key" 1
        "$file-test" --deny "$file-bad.dtb"
      done
    done
    cp "$file.dtb" "$file-bad.dtb"
    fdtput -t i "$file-bad.dtb" /soc ranges 0 0 0 1 0 4096
    "$file-test" --deny "$file-bad.dtb"
    fdtput -d "$file-bad.dtb" /soc ranges
    "$file-test" --deny "$file-bad.dtb"
    echo 'SD DMA profile rejected 24 changes to addressing, translation or memory attributes.'
  fi
done
