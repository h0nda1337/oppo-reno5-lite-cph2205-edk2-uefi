#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
cd "$(dirname "$0")/.."
out=.build/linux-zones
mkdir -p "$out"
flags=(-std=c11 -Wall -Wextra -Werror)
sources=(scripts/qemu-hardware/linux-zones.c scripts/test_linux_zones.c)
gcc "${flags[@]}" -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
  "${sources[@]}" -o "$out/host"
"$out/host"
aarch64-linux-gnu-gcc "${flags[@]}" -O2 -mstrict-align -static \
  "${sources[@]}" -o "$out/arm64"
qemu-aarch64 "$out/arm64"

# Optional cross-check of the running build host, independent of the synthetic tests.
if [[ "${1:-}" == --host ]]; then
  result=$("$out/host" --host)
  reference=$(awk '$1=="present" {p+=$2} $1=="managed" {m+=$2} END {print 4*p, 4*m}' /proc/zoneinfo)
  [[ "$result" == "$reference" ]]
  printf 'Host zoneinfo agrees with awk (KiB): %s\n' "$result"
fi
