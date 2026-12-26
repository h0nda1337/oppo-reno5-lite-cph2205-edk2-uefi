#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
cd "$(dirname "$0")/.."
: "${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
mkdir -p .build/ram-place
python3 -B scripts/ram_order_ranges.py > .build/ram-place/place-reference.inc
gcc -std=gnu11 -Wall -Wextra -Werror -fshort-wchar -DNO_MSABI_VA_FUNCS -O1 -g \
  -fsanitize=address,undefined -fno-omit-frame-pointer -DHAVE_RAM_ACCOUNTING -DHAVE_RANK_REPORT \
  -DHAVE_EDGE_REPORT -DHAVE_SLOT_REPORT -DHAVE_TYPES_REPORT -DHAVE_AUDIT_REPORT -DHAVE_PLACE_REPORT \
  -I"$EDK2_HEADERS/MdePkg/Include" -I"$EDK2_HEADERS/MdePkg/Include/X64" -IOppoReno5LitePkg/Include \
  -I.build/ram-place scripts/test_linux_place.c -o .build/ram-place/test_linux_place
.build/ram-place/test_linux_place
