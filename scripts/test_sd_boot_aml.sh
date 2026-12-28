#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# CPH2205 one external card, W47 only. The CPU-only build has its own tests.
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
common=(-std=c11 -Wall -Wextra -Werror -fshort-wchar -no-pie -O1 -g
  -fsanitize=address,undefined -fno-omit-frame-pointer -DOPPO_WINDOWS_PORT_LAB
  -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/X64" -IOppoReno5LitePkg/Include)
src=OppoReno5LitePkg/Library
work=.build/acpi-sd47
mkdir -p "$work/.build/acpi"
gcc "${common[@]}" "$src/OppoAcpiLib/OppoAcpiLib.c" scripts/test_acpi.c -o "$work/tables"
gcc "${common[@]}" "$src/OppoAcpiLib/OppoAcpiLib.c" "$src/OppoAcpiInstallLib/OppoAcpiInstallLib.c" \
  scripts/test_acpi_install.c -o "$work/installer"
cd "$work"
./tables
./installer
aml=.build/acpi/generated-dsdt.aml
iasl -ve -d "$aml"
iasl -ve -we -p roundtrip .build/acpi/generated-dsdt.dsl
acpiexec -b 'evaluate \_SB.SD47._HID; evaluate \_SB.SD47._UID; evaluate \_SB.SD47._CCA; evaluate \_SB.SD47._STA; evaluate \_SB.SD47._CRS' \
  "$aml" > acpiexec.txt 2>&1
python3 -B - <<'PY'
import re
from pathlib import Path
s = Path('.build/acpi/generated-dsdt.dsl').read_text()
assert sorted(re.findall(r'Device \((\w+)\)', s)) == [f'CP0{i}' for i in range(8)] + ['SD47']
assert s.count('ACPI0007') == 8 and s.count('OELB0047') == 1
assert s.count('Memory32Fixed') == 1
assert not any(x in s for x in ('OperationRegion', 'Method (', 'Interrupt (', 'DMA (', 'Processor ('))
e = Path('acpiexec.txt').read_text()
assert '[String] Length 08 = "OELB0047"' in e
assert [int(x, 16) for x in re.findall(r'\[Integer\] = ([0-9A-F]{16})', e)] == [0, 0, 15]
assert '86 09 00 01 00 00 24 11 00 00 01 00 79 00' in e
assert '0 Regions,    0 Methods' in e and 'No outstanding allocations' in e
print('W47 ACPI host tests passed with eight CPU objects and one fixed MSDC1 memory resource')
PY
