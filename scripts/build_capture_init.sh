#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
profile=diagnostic
extra=()
if [[ $# == 1 && $1 == --trace-memory ]]; then
    profile=diagnostic-memory
    extra=(-DOPPO_MEMORY_TRACE scripts/ram_trace.c)
elif [[ $# != 0 ]]; then
    echo "usage: $0 [--trace-memory]" >&2
    exit 2
fi
out=".build/$profile"
mkdir -p "$out"
aarch64-linux-gnu-gcc -std=c11 -Wall -Wextra -Werror -O2 -static \
  scripts/capture_init.c "${extra[@]}" -o "$out/capture-init"
aarch64-linux-gnu-readelf -h "$out/capture-init" > "$out/init-elf.txt"
if aarch64-linux-gnu-readelf -l "$out/capture-init" | grep -q INTERP; then
  printf '%s\n' 'Unexpected dynamic linker dependency' >&2
  exit 1
fi
set +e
qemu-aarch64 "$out/capture-init" > "$out/pid-guard.txt" 2>&1
status=$?
set -e
if [[ "$status" != 2 ]]; then
  printf '%s\n' 'Non-PID-1 execution guard failed' >&2
  exit 1
fi
cat "$out/pid-guard.txt"
printf '%s\n' 'Linux diagnostic init built; QEMU user-mode PID guard passed. No device operation.'
