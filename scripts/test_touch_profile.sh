#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
w=.build/windows-touch
mkdir -p "$w"
gcc -DOPPO_WINDOWS_TOUCH_LAB -DOPPO_SD_RATE_LAB -DOPPO_SD_DMA_LAB \
  -std=c11 -Wall -Wextra -Werror -fshort-wchar -O1 -g -no-pie \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/X64" -IOppoReno5LitePkg/Include \
  OppoReno5LitePkg/Library/OppoHandoffLib/SdProfile.c \
  OppoReno5LitePkg/Library/OppoFdtLib/OppoFdtLib.c \
  scripts/windows-touch/test_profile.c -o "$w/profile"
{
  printf '%s\n' '/dts-v1/;'
  cat scripts/qemu-hardware/sd-{profile,rate}.dtsi
  printf '%s\n' '/ { soc { ranges; }; };'
} > "$w/base.dts"
dtc -I dts -O dtb "$w/base.dts" -o "$w/base.dtb"
"$w/profile" "$w/base.dtb" --deny
cat "$w/base.dts" scripts/qemu-hardware/touch-48.dts.inc > "$w/model.dts"
dtc -I dts -O dtb "$w/model.dts" -o "$w/model.dtb"
"$w/profile" "$w/model.dtb"
bus=/soc/i2c0@11007000
for flag in mediatek,use-open-drain; do
  cp "$w/model.dtb" "$w/bad.dtb"
  fdtput -d "$w/bad.dtb" "$bus" "$flag"
  "$w/profile" "$w/bad.dtb" --deny
done
for node in "$bus" "$bus/Focaltech@38"; do
  cp "$w/model.dtb" "$w/bad.dtb"
  fdtput -t s "$w/bad.dtb" "$node" status disabled
  "$w/profile" "$w/bad.dtb" --deny
done
cp "$w/model.dtb" "$w/bad.dtb"
fdtput "$w/bad.dtb" "$bus" mediatek,use-push-pull
"$w/profile" "$w/bad.dtb" --deny
for dtb in "$@"; do "$w/profile" "$dtb"; done
