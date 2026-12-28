#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
w=.build/windows-touch
mkdir -p "$w"
src=scripts/windows-touch
flags=(-std=c11 -O2 -Wall -Wextra -Werror -pedantic -no-pie -fno-omit-frame-pointer
       -fsanitize=address,undefined -fno-sanitize-recover=all -IOppoReno5LitePkg/Include
       -IOppoReno5LitePkg/Drivers/OppoBdsDxe -Iscripts/qemu-hardware/native-ram)
gcc "${flags[@]}" "$src/test_touch.c" -o "$w/contact"
gcc "${flags[@]}" "$src/test_pointer.c" -o "$w/pointer"
gcc "${flags[@]}" "$src/test_probe.c" -o "$w/probe"
"$w/contact"
"$w/contact" --descriptor > "$w/hid.bin"
"$w/pointer"
"$w/pointer" --descriptor > "$w/pointer.bin"
python3 -B "$src/test_descriptor.py" "$w/hid.bin" "$w/pointer.bin"
"$w/probe"
