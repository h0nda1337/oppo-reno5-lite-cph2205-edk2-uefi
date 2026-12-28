#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Linux host-only tests. TMPDIR must support large sparse files.
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"
dest=.build/windows-port
mkdir -p "$dest"
src=scripts/windows-port
flags=(-std=gnu11 -O1 -g -no-pie -Wall -Wextra -Werror -fsanitize=address,undefined
       -fno-sanitize-recover=all -fno-omit-frame-pointer -IOppoReno5LitePkg/Drivers/OppoBdsDxe)
gcc "${flags[@]}" -o "$dest/pio" "$src/test_pio.c"
"$dest/pio"
gcc "${flags[@]}" -o "$dest/storage" "$src/test_port.c"
gcc "${flags[@]}" -DOPPO_OFFLINE_PREP -o "$dest/preparation" "$src/test_port.c"
gcc -std=gnu11 -Wall -Wextra -Werror -O2 -IOppoReno5LitePkg/Drivers/OppoBdsDxe \
    -o "$dest/compare" "$src/compare.c"
python3 -B - <<'PY'
from pathlib import Path
import sys
import subprocess
import tempfile
sys.path.insert(0, 'scripts')
import run_windows_lab as lab
with tempfile.TemporaryDirectory(prefix='w47-port-') as temp:
    root = Path(temp)
    lab.synthetic(root, True)
    for exe in ('storage', 'preparation'):
        subprocess.run([Path('.build/windows-port') / exe, root / 'linux.fat', root / 'test.raw'],
                       check=True, timeout=240)
    comparator = Path('.build/windows-port/compare')
    fat, disk = root / 'linux.fat', root / 'test.raw'
    subprocess.run([comparator, fat, disk], check=True, timeout=600,
                   stdout=subprocess.DEVNULL)
    # FAT metadata comes from the card, not from a hard-coded 1 MiB partition start.
    for spc in (8, 16, 32, 64, 128):
        folder = root / f'cluster-{spc}'
        folder.mkdir()
        alternate = lab.card(folder, root / 'pieces', root / 'update', first_lba=8192,
                             cluster_sectors=spc, part_type=11)
        with alternate.open('rb') as source:
            source.seek(8192 * 512 + 13)
            if source.read(1) != bytes([spc]):
                raise SystemExit('Unexpected FAT cluster size')
        subprocess.run([Path('.build/windows-port/storage'), alternate, disk],
                       check=True, timeout=240, stdout=subprocess.DEVNULL)
    print('Validated 4, 8, 16, 32 and 64 KiB FAT32 clusters on a second partition layout')
    with fat.open('r+b') as output:
        first = output.read(512)
        invalid = ((510, b'\0\0'), (450, b'\x07'), (454, bytes(4)), (458, bytes(4)),
                   (458, bytes([255]) * 4), (462, first[446:462]))
        for offset, block in invalid:
            output.seek(0)
            output.write(first[:offset] + block + first[offset + len(block):])
            output.flush()
            rc = subprocess.run([comparator, fat, disk], capture_output=True, timeout=30)
            if rc.returncode != 1 or b'failed at byte 0,' not in rc.stderr:
                raise SystemExit('Damaged MBR was not rejected')
        output.seek(0)
        output.write(first)
    print('Rejected six incorrect or ambiguous partition tables')
    # Reject a different reference even if the card itself still passes CRC checks.
    with disk.open('r+b') as output:
        first = output.read(1)
        output.seek(0)
        output.write(bytes([first[0] ^ 1]))
    invalid = subprocess.run([comparator, fat, disk], capture_output=True, timeout=30)
    if invalid.returncode != 1 or b'failed at byte 0,' not in invalid.stderr:
        raise SystemExit('Changed reference accepted or unexpected comparator failure')
    alias = root / 'alias'
    alias.symlink_to(disk)
    for bad_card, bad_disk in ((fat, alias), (fat, fat), (disk, disk)):
        if subprocess.run([comparator, bad_card, bad_disk], capture_output=True,
                          timeout=10).returncode != 2:
            raise SystemExit('Input type or length not checked')
    print('Compared 66 GiB of synthetic storage and rejected four bad inputs')
PY
