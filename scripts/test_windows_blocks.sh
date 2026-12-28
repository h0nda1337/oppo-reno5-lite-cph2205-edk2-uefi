#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Offline only. All FAT images and both GPTs are disposable sparse files.
set -euo pipefail
cd "$(dirname -- "$0")/.."
out=.build/windows-blocks
mkdir -p "$out"
src=scripts/windows-port
flags=(-std=gnu11 -O1 -g -no-pie -Wall -Wextra -Werror -fsanitize=address,undefined
       -fno-sanitize-recover=all -fno-omit-frame-pointer -IOppoReno5LitePkg/Drivers/OppoBdsDxe)
gcc "${flags[@]}" -DOPPO_TEST_READ_BUDGET -o "$out/parent" "$src/test_port.c"
flags+=(-DOPPO_WINDOWS_TOUCH_LAB)
gcc "${flags[@]}" -DOPPO_TEST_READ_BUDGET -o "$out/blocks" "$src/test_port.c"
gcc "${flags[@]}" -DOPPO_OFFLINE_PREP -o "$out/prep" "$src/test_port.c"
gcc -std=gnu11 -Wall -Wextra -Werror -O2 -IOppoReno5LitePkg/Drivers/OppoBdsDxe \
    -DOPPO_WINDOWS_TOUCH_LAB -o "$out/compare" "$src/compare.c"
python3 -B - <<'PY'
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, 'scripts')
import pack_windows_blocks as blocks
import run_windows_lab as lab

exe = Path('.build/windows-blocks')


def reject(action):
    try:
        action()
    except (ValueError, FileExistsError):
        return
    raise ValueError('Invalid directory or table accepted')


def denied(card, disk):
    run = subprocess.run([exe / 'compare', card, disk], capture_output=True, timeout=40)
    if run.returncode != 1 or b'failed at byte 0,' not in run.stderr:
        raise ValueError('Did not reject the table before serving the GPT')


with tempfile.TemporaryDirectory(prefix='w48-check-') as tmp:
    root = Path(tmp)
    total = lab.synthetic(root, True)
    parent, child = root / 'pieces', root / 'update'
    card, disk = root / 'linux.fat', root / 'test.raw'
    subprocess.run([exe / 'parent', card, disk], check=True, timeout=240)
    lab.touch_directory(card)
    denied(card, disk)
    check = lambda: blocks.build(parent, child, True)
    reject(check)
    receipt = blocks.build(parent, child, False)
    if check() != receipt:
        raise ValueError('Table not reproducible')
    reject(lambda: blocks.build(parent, child, False))
    reject(lambda: blocks.build(child, child, True))
    data = child / blocks.NAME
    good = data.read_bytes()
    if len(good) != 64 * total:
        raise ValueError('Table size mismatch')
    fat = str(card) + '@@1048576'
    # The update replaces the parent's GPT page but inherits its NTFS
    # header. Corrupt the *last* check in each live set of sixteen.
    base_rows = blocks.sd.load_index(blocks.patch.read_index(parent))[1]
    ntfs = blocks.sd.ENTRY.unpack_from(base_rows, 8 * (559104 // 128))[0] - 1
    gpt = total - receipt['update_pages']

    def broken(row):
        offset = 64 * row + 63
        return good[:offset] + bytes([good[offset] ^ 128]) + good[offset+1:]

    for bad in (broken(gpt), broken(ntfs), good[:-4], good + b'1234'):
        data.write_bytes(bad)
        reject(check)
        lab.command('mcopy', '-o', '-i', fat, data, '::/EFI/OPPO/W11LAB48/')
        denied(card, disk)
    data.write_bytes(good)
    extra = child / 'spare.bin'
    extra.write_bytes(b'123')
    reject(check)
    extra.unlink()
    target = child / 'PART00.BIN'
    original = target.read_bytes()
    target.write_bytes(original[:-1] + bytes([original[-1] ^ 255]))
    reject(check)
    target.write_bytes(original)
    if check() != receipt:
        raise ValueError('Temporary directory did not recover')
    lab.command('mcopy', '-o', '-i', fat, data, '::/EFI/OPPO/W11LAB48/')
    subprocess.run([exe / 'blocks', card, disk], check=True, timeout=360)
    subprocess.run([exe / 'compare', card, disk], check=True, timeout=600,
                   stdout=subprocess.DEVNULL)
    for spc in (8, 16, 32, 64, 128):
        folder = root / f'cluster-{spc}'
        folder.mkdir()
        alt = lab.card(folder, parent, child, first_lba=8192, cluster_sectors=spc, part_type=11)
        lab.touch_directory(alt, 8192)
        subprocess.run([exe / 'prep', alt, disk], check=True, timeout=240,
                       stdout=subprocess.DEVNULL)
    print('Verified 66 GiB, five cluster sizes, missing and damaged tables, and input rejection')
PY
