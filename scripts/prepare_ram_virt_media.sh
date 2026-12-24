#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Recreate only the two guest files from each pinned revision. Local git only.
set -euo pipefail
cd "$(dirname "$0")/.."
image=$(realpath "${1:?Pass the reviewed ARM64 Linux Image}")
export EDK2_HEADERS="$(realpath "${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 headers}")"
export PYTHONDONTWRITEBYTECODE=1
mkdir -p .build/ram-virt
dest=$(mktemp -d "$PWD/.build/ram-virt/media.XXXXXXXX")
for profile in edge slot types; do
    slot=1 types=0
    case "$profile" in
        edge)  commit=2cfb99e00592974a28a76c709392a32310746896; slot=0 ;;
        slot)  commit=79a791544329cc1c4e2eca115a91be2bc199781c ;;
        types) commit=cf9881216bb3571354e09f704027a7fad1b5d80f; types=1 ;;
    esac
    work="$dest/src-$profile"
    mkdir "$work"
    git archive "$commit" -- OppoReno5LitePkg/Include \
        OppoReno5LitePkg/Library/OppoMemoryPlanLib/OsMemoryMap.c \
        OppoReno5LitePkg/Library/OppoFrameBufferLib/OppoFrameBufferLib.c \
        scripts/prepare_linux_ram_media.sh scripts/qemu-hardware 'scripts/*.py' | tar -xf - -C "$work"
    media=$(NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_RAM_ACCOUNTING=1 NATIVE_LINUX_HIGH_LAB=1 \
        NATIVE_LINUX_RANK_LAB=1 NATIVE_LINUX_PREFIX_LAB=0 NATIVE_LINUX_EDGE_LAB=1 \
        NATIVE_LINUX_SLOT_LAB="$slot" NATIVE_LINUX_TYPES_LAB="$types" \
        bash "$work/scripts/prepare_linux_ram_media.sh" "$image")
    mkdir "$dest/$profile"
    cp -R -- "$media/EFI" "$dest/$profile/"
    python3 -B - "$dest/$profile" "$profile" <<'PY'
from pathlib import Path
import sys
sys.path.insert(0, 'scripts')
from run_ram_virt import digest, reference
root, profile = Path(sys.argv[1]), sys.argv[2]
files = {p.name: digest(p.read_bytes()) for p in root.glob('EFI/OPPO/*/*') if p.is_file()}
if files != reference(profile)[1]:
    raise SystemExit(f'{profile}: reference kernel or guest archive differs, check inputs and toolchain')
PY
done
printf '%s\n' "$dest"
