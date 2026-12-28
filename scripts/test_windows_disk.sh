#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# No phone or host block device. Generate all inputs in a disposable directory.
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
bds=OppoReno5LitePkg/Drivers/OppoBdsDxe
work="$(mktemp -d)"
trap 'rm -rf -- "$work"' EXIT
gcc -DOPPO_WINDOWS_LAB -std=c11 -Wall -Wextra -Werror -fshort-wchar -O1 -g \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/X64" -I"$bds" \
  "$bds/WindowsDisk.c" scripts/test_windows_disk.c -lz -o "$work/test"
if [[ $# == 0 ]]; then
  PYTHONPATH="$root/scripts" python3 -B - "$work" <<'PY'
import sys
from pathlib import Path
import run_windows_lab
run_windows_lab.synthetic(Path(sys.argv[1]))
PY
  set -- "$work/linux.fat" "$work/test.raw" "$work/pieces/INDEX.BIN" --all
fi
"$work/test" "$@"
