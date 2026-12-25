#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
: "${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
mkdir -p .build/ram-bank
gcc -std=gnu11 -Wall -Wextra -Werror -fshort-wchar -DNO_MSABI_VA_FUNCS -O1 -g \
  -fsanitize=address,undefined -fno-omit-frame-pointer -DHAVE_RAM_ACCOUNTING -DHAVE_RANK_REPORT \
  -DHAVE_EDGE_REPORT -DHAVE_SLOT_REPORT -DHAVE_TYPES_REPORT -DHAVE_AUDIT_REPORT -DHAVE_BANK_REPORT \
  -I"$EDK2_HEADERS/MdePkg/Include" -I"$EDK2_HEADERS/MdePkg/Include/X64" -IOppoReno5LitePkg/Include \
  scripts/test_linux_bank.c -o .build/ram-bank/test_linux_bank
.build/ram-bank/test_linux_bank
