#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# W48 storage and FT3518 resources, with and without a recognized panel.
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
common=(-std=c11 -Wall -Wextra -Werror -fshort-wchar -no-pie -O1 -g
  -fsanitize=address,undefined -fno-omit-frame-pointer -DOPPO_WINDOWS_PORT_LAB -DOPPO_WINDOWS_TOUCH_LAB
  -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/X64" -IOppoReno5LitePkg/Include)
src=OppoReno5LitePkg/Library
work=.build/acpi-sd48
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
for item in generated-dsdt touch-ready; do
  acpiexec -b 'evaluate \_SB.SD48._HID; evaluate \_SB.SD48._UID; evaluate \_SB.SD48._CCA; evaluate \_SB.SD48._STA; evaluate \_SB.SD48._CRS; evaluate \_SB.TP48._HID; evaluate \_SB.TP48._UID; evaluate \_SB.TP48._CCA; evaluate \_SB.TP48._STA; evaluate \_SB.TP48._CRS' \
    ".build/acpi/$item.aml" > "$item.txt" 2>&1
done
python3 -B - <<'PY'
import re
from pathlib import Path
s = Path('.build/acpi/generated-dsdt.dsl').read_text()
assert sorted(re.findall(r'Device \((\w+)\)', s)) == [f'CP0{i}' for i in range(8)] + ['SD48','TP48']
assert s.count('ACPI0007') == 8 and s.count('OELB0148') == s.count('OELB0048') == 1
assert s.count('Memory32Fixed') == 2
assert not any(x in s for x in ('OperationRegion', 'Method (', 'Interrupt (', 'DMA (', 'Processor ('))
for name, status in [('generated-dsdt', 0), ('touch-ready', 15)]:
    e = Path(name+'.txt').read_text()
    for hid in ('OELB0148', 'OELB0048'):
        assert f'[String] Length 08 = "{hid}"' in e
    assert [int(x, 16) for x in re.findall(r'\[Integer\] = ([0-9A-F]{16})', e)] == [0, 0, 15, 0, 0, status]
    assert '86 09 00 01 00 00 24 11 00 00 01 00 79 00' in e
    assert '86 09 00 01 00 70 00 11 00 10 00 00 79 00' in e
    assert '0 Regions,    0 Methods' in e and 'No outstanding allocations' in e
print('ACPI host tests passed with external disk, I2C0 and conditional touch visibility')
PY
