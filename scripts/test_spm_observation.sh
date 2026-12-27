#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
cd "$(dirname "$0")/.."
edk2="${EDK2_HEADERS:?Select EDK2 headers}"
inc="$edk2/MdePkg/Include"
out=.build/spm-observation
mkdir -p "$out"
flags=(-Werror -Wall -Wextra -std=c11 -fshort-wchar -DNO_MSABI_VA_FUNCS -O1
       -IOppoReno5LitePkg/Include -I"$inc" scripts/test_spm_observation.c)
gcc "${flags[@]}" -I"$inc/X64" -no-pie -fsanitize=address,undefined -fno-omit-frame-pointer -o "$out/host"
"$out/host"
aarch64-linux-gnu-gcc "${flags[@]}" -I"$inc/AArch64" -static -o "$out/arm64"
qemu-aarch64 "$out/arm64"
