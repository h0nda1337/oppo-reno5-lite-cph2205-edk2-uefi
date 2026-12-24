#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
mkdir -p .build/bds
for profile in tails high rank prefix edge slot audit; do
  flags=()
  if [ "$profile" != tails ]; then flags+=(-DOPPO_LINUX_HIGH_LAB); fi
  if [[ "$profile" = rank || "$profile" = prefix || "$profile" = edge || "$profile" = slot || "$profile" = audit ]]; then flags+=(-DOPPO_LINUX_RANK_LAB); fi
  if [ "$profile" = audit ]; then flags+=(-DOPPO_LINUX_AUDIT_LAB); fi
  if [[ "$profile" = slot || "$profile" = audit ]]; then flags+=(-DOPPO_LINUX_SLOT_LAB -DOPPO_LINUX_EDGE_LAB); fi
  if [ "$profile" = edge ]; then flags+=(-DOPPO_LINUX_EDGE_LAB); fi
  if [ "$profile" = prefix ]; then flags+=(-DOPPO_LINUX_PREFIX_LAB); fi
  gcc "${flags[@]}" -std=c11 -Wall -Wextra -Werror -fshort-wchar -DNO_MSABI_VA_FUNCS -O1 -g \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -IOppoReno5LitePkg/Include -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/X64" \
  scripts/test_bds.c -o ".build/bds/test-bds-$profile"
  ".build/bds/test-bds-$profile"
done
