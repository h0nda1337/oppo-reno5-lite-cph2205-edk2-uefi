#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
mkdir -p .build/sd-benchmark
gcc -std=c11 -Wall -Wextra -Werror -fshort-wchar -DNO_MSABI_VA_FUNCS -O1 -g \
  -fsanitize=address,undefined -fno-omit-frame-pointer -ffunction-sections -fdata-sections \
  -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/X64" -IOppoReno5LitePkg/Include \
  scripts/test_sd_benchmark.c -Wl,--gc-sections -o .build/sd-benchmark/test-sd-benchmark
.build/sd-benchmark/test-sd-benchmark
for profile in stream rate pace burst; do
  flags=()
  if [[ $profile == rate || $profile == pace || $profile == burst ]]; then flags+=(-DOPPO_SD_RATE_LAB); fi
  if [[ $profile == pace || $profile == burst ]]; then flags+=(-DOPPO_SD_PACE_LAB); fi
  if [[ $profile == burst ]]; then flags+=(-DOPPO_SD_BURST_LAB); fi
  echo "Testing SD $profile"
  gcc "${flags[@]}" -std=c11 -Wall -Wextra -Werror -fshort-wchar -DNO_MSABI_VA_FUNCS -O1 -g \
    -fsanitize=address,undefined -fno-omit-frame-pointer -ffunction-sections -fdata-sections \
    -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/X64" -IOppoReno5LitePkg/Include \
    scripts/test_sd_stream.c -Wl,--gc-sections -o .build/sd-benchmark/test-sd-$profile
  .build/sd-benchmark/test-sd-$profile
done
