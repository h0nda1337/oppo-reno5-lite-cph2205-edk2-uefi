#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Local files only. Reuse the reviewed PID 1 container layout, padded to 64 KiB.
set -euo pipefail
[[ $# == 2 ]] || { echo "Usage: $0 IMAGE EMPTY_MEDIA_DIRECTORY" >&2; exit 2; }
kernel=$(realpath -- "$1")
out=$(realpath -- "$2")
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
edk2=$(realpath -- "${EDK2_HEADERS:?Set EDK2_HEADERS to the reviewed EDK2 source}")
[[ -d "$out" && -z "$(ls -A "$out")" && -f "$kernel" ]]
digest=d55ff2639b77eeb05e52d9ec63f6da4ca9ee54f0fbe68fd2569d29c06080509e
[[ $(sha256sum "$kernel" | cut -d' ' -f1) == "$digest" ]] || { echo "Unexpected GRAIN Image" >&2; exit 1; }
cd "$root"
target="$out/EFI/OPPO/GRAIN"
mkdir -p "$target"
src=scripts/qemu-hardware
lib=OppoReno5LitePkg/Library
aarch64-linux-gnu-gcc -std=gnu11 -O2 -Wall -Wextra -Werror -static -fshort-wchar \
    -Wl,-z,max-page-size=65536 -DOPPO_LINUX_GRAIN_LAB -DOPPO_LINUX_SLOT_LAB \
    -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/AArch64" -IOppoReno5LitePkg/Include \
    "$src/linux-grain.c" "$src/linux-memory-screen.c" "$lib/OppoMemoryPlanLib/OsMemoryMap.c" \
    "$lib/OppoFrameBufferLib/OppoFrameBufferLib.c" -o "$out/init"
PYTHONPATH="$root/scripts" python3 -B - "$out/init" "$target/INITRD.GZ" <<'PY'
import gzip
from pathlib import Path
import sys

from run_ram_pages import pack_init

plain = pack_init(Path(sys.argv[1]))[0]
padded = plain.ljust((len(plain) + 65535) // 65536 * 65536, b'\0')
if len(padded) > 2 << 20 or gzip.decompress(padded) != gzip.decompress(plain):
    raise ValueError('Invalid GRAIN archive')
Path(sys.argv[2]).write_bytes(padded)
PY
cp "$kernel" "$target/LINUX.EFI"
sha256sum "$target/LINUX.EFI" "$target/INITRD.GZ"
