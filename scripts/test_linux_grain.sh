#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
cd "$(dirname "$0")/.."
inc="$EDK2_HEADERS/MdePkg/Include"
out=.build/grain-tests
mkdir -p "$out"
PYTHONPATH=scripts python3 -B - <<'PY' > "$out/grain-test.inc"
from ram_grain_checks import HIDDEN, types, lk, RUN
r = [(0, a, z, 0) for a, z in HIDDEN] + [(0, a, z, 9) for a, z in types.FIXED]
parts = [(5, 0x19f000000, 1152), (6, 0x19f200000, 960), (9, 0x19fd0e000, 4), (9, 0x1bfff9000, 8)]
r += [(n, a, a+k*1024, 9 | (RUN if n in (5, 6) else 0)) for n, a, k in parts]
remaining = lk.subtract(types.SLOT, [(a, z) for _, a, z, _ in r])
a, e = remaining[0]
for i in range(96 - len(r) - len(remaining)):
    r.append((7, a, a+4096, 9))
    a += 4096
remaining[0] = (a, e)
r += [(7, a, e, 9) for a, e in remaining]
assert len(r) == 96
for n, a, e, f in r:
    print(f'  {{{n}, 0x{a:x}ULL, 0, {(e-a)//4096}, 0x{f:x}ULL}},')
PY
flags=(-Werror -Wall -Wextra -std=gnu11 -fshort-wchar -DNO_MSABI_VA_FUNCS -O1
       -DOPPO_LINUX_GRAIN_LAB -DOPPO_LINUX_SLOT_LAB -I"$out" -IOppoReno5LitePkg/Include
       -I"$inc" scripts/test_linux_grain.c OppoReno5LitePkg/Library/OppoMemoryPlanLib/OsMemoryMap.c)
gcc "${flags[@]}" -I"$inc/X64" -fsanitize=address,undefined -fno-omit-frame-pointer -o "$out/host"
"$out/host" > "$out/host.txt"
aarch64-linux-gnu-gcc "${flags[@]}" -I"$inc/AArch64" -static -o "$out/arm64"
qemu-aarch64 "$out/arm64" > "$out/arm64.txt"
cmp "$out/host.txt" "$out/arm64.txt"
python3 -B scripts/linux_ram_grain.py "$out/arm64.txt"
