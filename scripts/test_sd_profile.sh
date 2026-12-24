#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
mkdir -p .build/msdc
{ printf '%s\n' '/dts-v1/;'; cat scripts/qemu-hardware/sd-profile.dtsi; } > .build/msdc/profile.dts
dtc -I dts -O dtb .build/msdc/profile.dts -o .build/msdc/profile.dtb
gcc -std=c11 -Wall -Wextra -Werror -fshort-wchar -O1 -g \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/X64" -IOppoReno5LitePkg/Include \
  OppoReno5LitePkg/Library/OppoHandoffLib/SdProfile.c \
  OppoReno5LitePkg/Library/OppoFdtLib/OppoFdtLib.c \
  scripts/test_sd_profile.c -o .build/msdc/test-sd-profile
.build/msdc/test-sd-profile .build/msdc/profile.dtb "$@"
