#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
mkdir -p .build/msdc
for profile in tails high; do
  flags=()
  if [ "$profile" = high ]; then flags+=(-DOPPO_LINUX_HIGH_LAB); fi
  gcc "${flags[@]}" -std=c11 -Wall -Wextra -Werror -fshort-wchar -DNO_MSABI_VA_FUNCS -O1 -g \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/X64" -IOppoReno5LitePkg/Include \
  scripts/test_sd_read.c OppoReno5LitePkg/Library/OppoMemoryPlanLib/OsMemoryMap.c \
  -o ".build/msdc/test-sd-read-$profile"
  ".build/msdc/test-sd-read-$profile"
done
