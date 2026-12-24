#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# No device I/O. Optionally pass --trace /path/to/local/slot-uart.txt
set -euo pipefail
cd "$(dirname "$0")/.."
edk2="$EDK2_HEADERS"
driver=OppoReno5LitePkg/Drivers/OppoBdsDxe
mkdir -p .build
out=$(mktemp -d "$PWD/.build/ram-audit.XXXXXXXX")
cleanup() {
    rm -f -- "$out"/{ram-audit-fixture,types-layout}.inc "$out"/{host,arm64}-{native,virtual,linux}
    rmdir -- "$out"
}
trap cleanup EXIT
flags=(-std=c11 -Wall -Wextra -Werror -fshort-wchar -I"$edk2/MdePkg/Include"
       -IOppoReno5LitePkg/Include -I"$driver" -I"$out" -DOPPO_LINUX_SLOT_LAB
       -DOPPO_LINUX_EDGE_LAB -DOPPO_LINUX_RANK_LAB -DOPPO_LINUX_HIGH_LAB -DOPPO_LINUX_AUDIT_LAB)
python3 -B scripts/ram_audit_fixture.py "$@" > "$out/ram-audit-fixture.inc"
python3 -B scripts/linux_map_types.py --emit-layout > "$out/types-layout.inc"
run_pair() {
    local label="$1"
    shift
    gcc "${flags[@]}" -I"$edk2/MdePkg/Include/X64" -g -O1 -fsanitize=address,undefined \
        -fno-omit-frame-pointer "$@" -o "$out/host-$label"
    UBSAN_OPTIONS=halt_on_error=1 "$out/host-$label"
    aarch64-linux-gnu-gcc "${flags[@]}" -I"$edk2/MdePkg/Include/AArch64" -O2 -mstrict-align \
        -static "$@" -o "$out/arm64-$label"
    qemu-aarch64 "$out/arm64-$label"
}
run_pair native "$driver/RamAudit.c" scripts/test_ram_audit.c
run_pair virtual -DOPPO_VIRT_REPLAY "$driver/RamAudit.c" scripts/test_ram_audit.c
run_pair linux -std=gnu11 -DHAVE_RAM_ACCOUNTING -DHAVE_RANK_REPORT -DHAVE_EDGE_REPORT \
    -DHAVE_SLOT_REPORT -DHAVE_TYPES_REPORT -DHAVE_AUDIT_REPORT scripts/test_linux_audit.c \
    scripts/qemu-hardware/linux-{map-types,audit,boot-counts}.c \
    OppoReno5LitePkg/Library/OppoMemoryPlanLib/OsMemoryMap.c
