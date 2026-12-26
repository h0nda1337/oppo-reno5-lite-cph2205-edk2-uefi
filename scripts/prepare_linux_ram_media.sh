#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Build the two files for the Linux diagnostic on the host.
set -euo pipefail
cd "$(dirname "$0")/.."
kernel=$(realpath "${1:?Pass an uncompressed ARM64 Linux EFI-stub Image}")
edk2=$(realpath "${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}")
case "${NATIVE_LINUX_TAIL_LAB:-0}" in
    0) profile=RAMLAB ;;
    1) profile=TAILS ;;
    *) echo "NATIVE_LINUX_TAIL_LAB must be 0 or 1" >&2; exit 2 ;;
esac
accounting=()
case "${NATIVE_LINUX_HIGH_LAB:-0}:$profile:${NATIVE_LINUX_RAM_ACCOUNTING:-0}" in
    0:*) ;;
    1:TAILS:1) profile=HIGH ;;
    *) echo "High RAM measurement requires TAILS and Linux accounting" >&2; exit 2 ;;
esac
case "${NATIVE_LINUX_RAM_ACCOUNTING:-0}:$profile" in
    0:*) ;;
    1:TAILS|1:HIGH) accounting=(-DHAVE_RAM_ACCOUNTING scripts/qemu-hardware/linux-{zones,boot-counts}.c) ;;
    *) echo "Linux RAM accounting requires the TAILS profile and a 0 or 1 switch" >&2; exit 2 ;;
esac
case "${NATIVE_LINUX_RANK_LAB:-0}:$profile" in
    0:*) ;;
    1:HIGH) profile=RANK; accounting+=(-DHAVE_RANK_REPORT) ;;
    *) echo "Rank RAM measurement requires the high profile" >&2; exit 2 ;;
esac
case "${NATIVE_LINUX_PREFIX_LAB:-0}:$profile" in
    0:*) ;;
    1:RANK) profile=PREFIX; accounting+=(-DHAVE_PREFIX_REPORT) ;;
    *) echo "Prefix measurement requires the rank profile" >&2; exit 2 ;;
esac
case "${NATIVE_LINUX_EDGE_LAB:-0}:$profile" in
    0:*) ;;
    1:RANK) profile=EDGE; accounting+=(-DHAVE_EDGE_REPORT) ;;
    *) echo "Edge measurement requires the rank profile without the prefix lab" >&2; exit 2 ;;
esac
case "${NATIVE_LINUX_SLOT_LAB:-0}:$profile" in
    0:*) ;;
    1:EDGE) profile=SLOT; accounting+=(-DHAVE_SLOT_REPORT) ;;
    *) echo "Slot measurement requires the EDGE profile" >&2; exit 2 ;;
esac
case "${NATIVE_LINUX_TYPES_LAB:-0}:$profile" in
    0:*) ;;
    1:SLOT) accounting+=(-DHAVE_TYPES_REPORT scripts/qemu-hardware/linux-map-types.c) ;;
    *) echo "Type measurement requires the SLOT profile" >&2; exit 2 ;;
esac
case "${NATIVE_LINUX_AUDIT_LAB:-0}:$profile:${NATIVE_LINUX_TYPES_LAB:-0}" in
    0:*) ;;
    1:SLOT:1) profile=AUDIT; accounting+=(-DHAVE_AUDIT_REPORT scripts/qemu-hardware/linux-audit.c) ;;
    *) echo "Audit requires the SLOT and TYPES checks" >&2; exit 2 ;;
esac
case "${NATIVE_LINUX_BANK_LAB:-0}:$profile" in
    0:*) ;;
    1:AUDIT)
        # PFN accounting relies on the exact kernel's internal reserved flag.
        [[ $(sha256sum < "$kernel" | cut -d' ' -f1) == 0c57da85c644612106cba32d3528151c73b752ad72eb0f20b898f677406e5e65 ]] ||
            { echo "BANK needs the reviewed ARM64 Linux 6.12.117 image" >&2; exit 2; }
        accounting+=(-DHAVE_BANK_REPORT -fno-pie -no-pie scripts/qemu-hardware/linux-bank.c) ;;
    *) echo "BANK requires AUDIT v2" >&2; exit 2 ;;
esac
case "${NATIVE_LINUX_PLACE_LAB:-0}:$profile:${NATIVE_LINUX_BANK_LAB:-0}" in
    0:*) ;;
    1:AUDIT:0)
        [[ $(sha256sum < "$kernel" | cut -d' ' -f1) == 0c57da85c644612106cba32d3528151c73b752ad72eb0f20b898f677406e5e65 ]] ||
            { echo "PLACE needs the reviewed ARM64 Linux 6.12.117 image" >&2; exit 2; }
        accounting+=(-DHAVE_PLACE_REPORT scripts/qemu-hardware/linux-place.c) ;;
    *) echo "PLACE requires AUDIT v2 without BANK" >&2; exit 2 ;;
esac
case "${NATIVE_LINUX_MATCH_LAB:-0}:${NATIVE_LINUX_PLACE_LAB:-0}" in
    0:*) ;;
    1:1) accounting+=(-DHAVE_MATCH_REPORT) ;;
    *) echo "MATCH requires PLACE" >&2; exit 2 ;;
esac
mkdir -p .build/hardware
work=$(mktemp -d "$PWD/.build/hardware/linux-ram-media.XXXXXXXX")
media="$work/EFI/OPPO/$profile"
mkdir -p "$work/initrd"/{proc,sys,dev} "$media"
if [[ ${NATIVE_LINUX_MATCH_LAB:-0} == 1 ]]; then
    python3 -B scripts/linux_ram_match.py --emit > "$work/place-reference.inc"
elif [[ ${NATIVE_LINUX_PLACE_LAB:-0} == 1 ]]; then
    python3 -B scripts/ram_order_ranges.py > "$work/place-reference.inc"
fi
if [[ ${NATIVE_LINUX_BANK_LAB:-0} == 1 ]]; then
    # Use a stable assembler object name in the static ELF symbol table.
    aarch64-linux-gnu-gcc -c scripts/qemu-hardware/virt-load.S -o "$work/virt-load.o"
    accounting+=("$work/virt-load.o")
fi
python3 - "$kernel" <<'PY'
from pathlib import Path
import struct
import sys

with Path(sys.argv[1]).open('rb') as f:
    header = f.read(4096)
if header[:2] != b'MZ' or header[56:60] != b'ARM\x64':
    raise ValueError('Expected an ARM64 kernel Image with an EFI stub')
pe = struct.unpack_from('<I', header, 60)[0]
if (pe + 94 > len(header) or header[pe:pe+4] != b'PE\0\0' or
        struct.unpack_from('<H', header, pe+4)[0] != 0xaa64 or
        struct.unpack_from('<H', header, pe+24)[0] != 0x20b or
        struct.unpack_from('<H', header, pe+92)[0] != 10):
    raise ValueError('Expected an ARM64 PE32+ EFI application')
PY
if [[ ${NATIVE_LINUX_TYPES_LAB:-0} == 1 ]]; then
    python3 -B scripts/linux_map_types.py --emit-layout > "$work/types-layout.inc"
    accounting+=(-I"$work")
fi
aarch64-linux-gnu-gcc -std=gnu11 -O2 -Wall -Wextra -Werror -static -fshort-wchar \
    -DHAVE_FRAMEBUFFER_REPORT -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/AArch64" \
    -IOppoReno5LitePkg/Include scripts/qemu-hardware/linux-memory-{init,screen}.c "${accounting[@]}" \
    scripts/qemu-hardware/linux-efi-map.c OppoReno5LitePkg/Library/OppoMemoryPlanLib/OsMemoryMap.c \
    OppoReno5LitePkg/Library/OppoFrameBufferLib/OppoFrameBufferLib.c -o "$work/initrd/init"
if [[ $profile == RANK || $profile == PREFIX || $profile == EDGE || $profile == SLOT || $profile == AUDIT ]]; then
    # Keep host inode numbers, permissions and creation times out of the
    # comparison. Use the same bounded newc writer as the native transport.
    python3 -B - "$work/initrd/init" <<'PY' | gzip -n > "$media/INITRD.GZ"
from pathlib import Path
import sys
sys.path.insert(0, 'scripts')
from recovery_image import Entry, pack_newc, parse_newc

init = Path(sys.argv[1]).read_bytes()
items = [Entry(name, (ino, 0o040755 if ino > 1 else 0o100755, 0, 0, 2 if ino > 1 else 1,
                      0, 0, 0, 0, 0, 0, 0, 0), b'' if ino > 1 else init)
         for ino, name in enumerate(('init', 'proc', 'sys', 'dev'), 1)]
archive = pack_newc(items)
if [(item.name, item.data) for item in parse_newc(archive)] != [(item.name, item.data) for item in items]:
    raise ValueError('Inconsistent diagnostic ramdisk')
sys.stdout.buffer.write(archive)
PY
else
    (cd "$work/initrd" && printf '%s\n' init proc sys dev | cpio --quiet -o -H newc) \
        | gzip -n > "$media/INITRD.GZ"
fi
if [[ ${NATIVE_LINUX_MATCH_LAB:-0} == 1 ]]; then
    # The lab compares this archive with a PC-only control one byte shorter.
    python3 -B scripts/linux_ram_match.py --align "$media/INITRD.GZ"
fi
cp "$kernel" "$media/LINUX.EFI"
printf '%s\n' "$work"
