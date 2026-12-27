#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Exercise both walks with the exact FileSpace.c from the pinned dependency.
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
export EDK2_HEADERS="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
mkdir -p .build/sd-benchmark
work="$(mktemp -d "$root/.build/sd-benchmark/seek.XXXXXXXX")"
export PYTHONPATH="$root/scripts"
python3 -B - "$work" <<'PY'
from pathlib import Path
import os
import sys
import stage_sd_seek as seek
import stage_sd_fat as fat

base = fat.sources(Path(os.environ['EDK2_HEADERS']))
for name, files in [('base', base), ('indexed', seek.indexed(base))]:
    target = Path(sys.argv[1]) / name
    target.mkdir()
    for file, data in files.items():
        (target / file).write_bytes(data)
PY
cd "$work"
for mode in base indexed; do
  flags=()
  if [[ $mode == indexed ]]; then flags+=(-DINDEX_TEST); fi
  gcc -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-but-set-variable -DNO_MSABI_VA_FUNCS -DMDEPKG_NDEBUG -fshort-wchar -O2 -g \
    -I"$EDK2_HEADERS/MdePkg/Include" -I"$EDK2_HEADERS/MdePkg/Include/X64" -I"$mode" -ffunction-sections -fdata-sections \
    -fsanitize=address,undefined -fno-omit-frame-pointer "${flags[@]}" "$mode/FileSpace.c" "$root/scripts/test_sd_seek.c" -Wl,--gc-sections -o "$mode/check"
  echo "$mode"
  "$mode/check"
done
