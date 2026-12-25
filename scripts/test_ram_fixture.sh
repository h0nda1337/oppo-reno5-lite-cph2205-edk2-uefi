#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
: "${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
mkdir -p .build/ram-fixture
gcc -std=c11 -Wall -Wextra -Werror -fshort-wchar -DNO_MSABI_VA_FUNCS -O1 -g \
  -fsanitize=address,undefined -fno-omit-frame-pointer -Iscripts/qemu-hardware/native-ram \
  -I"$EDK2_HEADERS/MdePkg/Include" -I"$EDK2_HEADERS/MdePkg/Include/X64" -IOppoReno5LitePkg/Include \
  OppoReno5LitePkg/Library/OppoMsdcLib/OppoMsdcLib.c \
  OppoReno5LitePkg/Library/OppoSdPowerLib/OppoSdPowerLib.c \
  scripts/test_ram_fixture.c -o .build/ram-fixture/test_ram_fixture
.build/ram-fixture/test_ram_fixture
