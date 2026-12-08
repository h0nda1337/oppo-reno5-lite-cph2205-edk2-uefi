#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
cd "$(dirname "$0")/.."
edk2="${EDK2_HEADERS:-third_party/edk2}"
out=".build/hardware"
mkdir -p "$out"
common=(-std=c11 -Wall -Wextra -Werror -fshort-wchar -DNO_MSABI_VA_FUNCS
  -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/X64" -IOppoReno5LitePkg/Include)
src=OppoReno5LitePkg/Library/OppoUfsReadLib/OppoUfsReadLib.c
gcc "${common[@]}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
  "$src" scripts/test_ufs_read.c -o "$out/test-ufs"
"$out/test-ufs"
gcc "${common[@]}" -O0 -fanalyzer -c "$src" -o "$out/ufs-analysis.o"
