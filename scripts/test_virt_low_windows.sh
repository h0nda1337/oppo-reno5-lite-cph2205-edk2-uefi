#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
cd "$(dirname "$0")/.."
out=.build/test-virt-low
mkdir -p "$out"
python3 -B - "$out" <<'PY'
from pathlib import Path
import sys
sys.path.insert(0, "scripts")
from ram_virt_fixture import make_handoff
from ram_virt_guards import Guard
for name, tag in (("default", None), ("matrix", (0, 0)), ("guarded", Guard.ALL), ("limit", Guard.LIMIT)):
    path = Path(sys.argv[1]) / name
    path.mkdir(exist_ok=True)
    make_handoff(path, low_windows=tag)
PY
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
inc="$edk2/MdePkg/Include"
libs=OppoReno5LitePkg/Library
flags=(-std=c11 -Wall -Wextra -Werror -fshort-wchar -DOPPO_LK_CONSUMER_INVENTORY -DOPPO_LINUX_SLOT_LAB -DOPPO_VIRT_REPLAY
       -I"$inc" -IOppoReno5LitePkg/Include)
sources=("$libs/OppoMemoryPlanLib/LkMemoryLab.c" "$libs/OppoMemoryPlanLib/LkInventory.c"
         "$libs/OppoMemoryPlanLib/OppoMemoryPlanLib.c" "$libs/OppoHandoffLib/OppoHandoffLib.c"
         "$libs/OppoFdtLib/OppoFdtLib.c" "$libs/OppoPlatformLib/OppoPlatformLib.c"
         scripts/test_virt_low_windows.c)
for variant in matrix guarded limit; do
  extra=()
  other=guarded
  last=limit
  if [[ $variant == guarded ]]; then
    extra=(-DOPPO_VIRT_LOW_GUARD)
    other=matrix
  elif [[ $variant == limit ]]; then
    extra=(-DOPPO_VIRT_LOW_GUARD -DOPPO_VIRT_PLAN_LIMIT)
    last=matrix
  fi
  args=("$out/default/handoff.dtb" "$out/$variant/handoff.dtb" "$out/$other/handoff.dtb" "$out/$last/handoff.dtb")
  gcc "${flags[@]}" "${extra[@]}" -I"$inc/X64" -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    "${sources[@]}" -o "$out/host"
  "$out/host" "${args[@]}"
  aarch64-linux-gnu-gcc "${flags[@]}" "${extra[@]}" -I"$inc/AArch64" -O2 -mstrict-align -static \
    "${sources[@]}" -o "$out/arm64"
  qemu-aarch64 "$out/arm64" "${args[@]}"
done
