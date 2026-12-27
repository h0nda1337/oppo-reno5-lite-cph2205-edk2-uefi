#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
mkdir -p .build/msdc
for profile in base rate; do
  flags=()
  file=.build/msdc/profile-$profile
  { printf '%s\n' '/dts-v1/;'; cat scripts/qemu-hardware/sd-profile.dtsi; } > "$file.dts"
  if [[ $profile == rate ]]; then
    cat scripts/qemu-hardware/sd-rate.dtsi >> "$file.dts"
    flags+=(-DOPPO_SD_RATE_LAB)
  fi
  dtc -I dts -O dtb "$file.dts" -o "$file.dtb"
  gcc "${flags[@]}" -std=c11 -Wall -Wextra -Werror -fshort-wchar -O1 -g \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/X64" -IOppoReno5LitePkg/Include \
    OppoReno5LitePkg/Library/OppoHandoffLib/SdProfile.c \
    OppoReno5LitePkg/Library/OppoFdtLib/OppoFdtLib.c \
    scripts/test_sd_profile.c -o "$file-test"
  "$file-test" "$file.dtb" "$@"
done
