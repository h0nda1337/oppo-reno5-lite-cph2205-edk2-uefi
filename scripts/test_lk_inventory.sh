#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
cd "$(dirname "$0")/.."
out=.build/lk-inventory
mkdir -p "$out"
python3 - "$out" <<'PY'
from pathlib import Path
import sys
sys.path.insert(0, "scripts")
from test_lk_memory import fixture
from ram_virt_fixture import make_handoff
full = Path(sys.argv[1]) / 'virtual'
full.mkdir(exist_ok=True)
make_handoff(full)
for name, data in fixture().items():
    (Path(sys.argv[1]) / name).write_bytes(data)
PY
cp -- scripts/qemu-hardware/lk-synthetic.dts "$out/synthetic.dts"
# LK writes the two disabled DSP statuses as eight raw bytes without a NUL.
dtc -Wno-unique_unit_address -Wno-unit_address_vs_reg -Wno-status_is_string -I dts -O dtb "$out/synthetic.dts" -o "$out/synthetic.dtb"
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
flags=(-std=c11 -Wall -Wextra -Werror -fshort-wchar -DOPPO_HOST_SSPM_PROJECTION -DOPPO_LK_CONSUMER_INVENTORY
       -DOPPO_LINUX_SLOT_LAB
  -I"$edk2/MdePkg/Include" -IOppoReno5LitePkg/Include)
libs=OppoReno5LitePkg/Library
sources=("$libs/OppoMemoryPlanLib/LkMemoryLab.c" "$libs/OppoMemoryPlanLib/LkInventory.c" "$libs/OppoMemoryPlanLib/OppoMemoryPlanLib.c"
  "$libs/OppoHandoffLib/OppoHandoffLib.c" "$libs/OppoFdtLib/OppoFdtLib.c"
  "$libs/OppoPlatformLib/OppoPlatformLib.c" scripts/test_lk_inventory.c)
gcc "${flags[@]}" -I"$edk2/MdePkg/Include/X64" -g -O1 -fsanitize=address,undefined \
  -fno-omit-frame-pointer "${sources[@]}" -o "$out/host"
"$out/host" "$out/synthetic.dtb" "$out/virtual/handoff.dtb" "$@"
gcc "${flags[@]}" -I"$edk2/MdePkg/Include/X64" -DNO_MSABI_VA_FUNCS -g -O1 -fsanitize=address,undefined \
  -fno-omit-frame-pointer scripts/test_split_band_map.c -o "$out/split-band"
"$out/split-band"
gcc "${flags[@]}" -I"$edk2/MdePkg/Include/X64" -DNO_MSABI_VA_FUNCS -g -O1 -fsanitize=address,undefined \
  -fno-omit-frame-pointer scripts/test_edge_map.c -o "$out/edges"
"$out/edges"
gcc "${flags[@]}" -I"$edk2/MdePkg/Include/X64" -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
  scripts/test_linux_efi_map.c "$libs/OppoMemoryPlanLib/OsMemoryMap.c" -o "$out/linux-efi-map"
"$out/linux-efi-map"
gcc "${flags[@]}" -I"$edk2/MdePkg/Include/X64" -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
  -DHAVE_PREFIX_REPORT scripts/test_linux_efi_map.c "$libs/OppoMemoryPlanLib/OsMemoryMap.c" -o "$out/linux-prefix-map"
"$out/linux-prefix-map"
gcc "${flags[@]}" -I"$edk2/MdePkg/Include/X64" -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
  -DHAVE_EDGE_REPORT scripts/test_linux_efi_map.c "$libs/OppoMemoryPlanLib/OsMemoryMap.c" -o "$out/linux-edge-map"
"$out/linux-edge-map"
gcc "${flags[@]}" -I"$edk2/MdePkg/Include/X64" -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
  -DHAVE_SLOT_REPORT -DHAVE_EDGE_REPORT scripts/test_linux_efi_map.c "$libs/OppoMemoryPlanLib/OsMemoryMap.c" -o "$out/linux-slot-map"
"$out/linux-slot-map"
python3 -B scripts/linux_map_types.py --emit-layout > "$out/types-layout.inc"
types=(-D_GNU_SOURCE -DHAVE_EDGE_REPORT -DHAVE_SLOT_REPORT -DHAVE_TYPES_REPORT -DHAVE_RAM_ACCOUNTING
       -I"$out" scripts/test_linux_map_types.c scripts/qemu-hardware/linux-map-types.c
       scripts/qemu-hardware/linux-boot-counts.c "$libs/OppoMemoryPlanLib/OsMemoryMap.c")
gcc "${flags[@]}" -I"$edk2/MdePkg/Include/X64" -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
  "${types[@]}" -o "$out/linux-types"
"$out/linux-types"
aarch64-linux-gnu-gcc "${flags[@]}" -I"$edk2/MdePkg/Include/AArch64" -O2 -mstrict-align -static \
  "${types[@]}" -o "$out/arm64-types"
qemu-aarch64 "$out/arm64-types"
aarch64-linux-gnu-gcc "${flags[@]}" -I"$edk2/MdePkg/Include/AArch64" -O2 -mstrict-align \
  -static "${sources[@]}" -o "$out/arm64"
qemu-aarch64 "$out/arm64" "$out/synthetic.dtb" "$out/virtual/handoff.dtb" "$@"
