#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
mkdir -p .build/msdc
for variant in single stream rate pace burst; do
  flags=()
  if [[ $variant != single ]]; then flags=(-DOPPO_SD_STREAM_LAB); fi
  if [[ $variant == rate || $variant == pace || $variant == burst ]]; then flags+=(-DOPPO_SD_RATE_LAB); fi
  if [[ $variant == pace || $variant == burst ]]; then flags+=(-DOPPO_SD_PACE_LAB); fi
  if [[ $variant == burst ]]; then flags+=(-DOPPO_SD_BURST_LAB); fi
  gcc "${flags[@]}" -std=c11 -Wall -Wextra -Werror -fshort-wchar -DNO_MSABI_VA_FUNCS -O1 -g \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/X64" -IOppoReno5LitePkg/Include \
    OppoReno5LitePkg/Library/OppoMsdcLib/OppoMsdcLib.c \
    OppoReno5LitePkg/Library/OppoMsdcLib/SdClock.c scripts/test_msdc.c \
    -o .build/msdc/test-msdc-"$variant"
  .build/msdc/test-msdc-"$variant"
done
