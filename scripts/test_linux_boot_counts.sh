#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Optional input: a historical QEMU 4 GiB ACPI serial capture for this kernel.
set -euo pipefail
cd "$(dirname "$0")/.."
out=.build/linux-boot-counts
mkdir -p "$out"
flags=(-std=c11 -O1 -Wall -Wextra -Werror)
sources=(scripts/test_linux_boot_counts.c scripts/qemu-hardware/linux-boot-counts.c)
gcc "${flags[@]}" -g -fsanitize=address,undefined -fno-omit-frame-pointer \
  "${sources[@]}" -o "$out/host"
"$out/host" "$@"
aarch64-linux-gnu-gcc "${flags[@]}" -static -mstrict-align "${sources[@]}" -o "$out/arm64"
qemu-aarch64 "$out/arm64" "$@"
