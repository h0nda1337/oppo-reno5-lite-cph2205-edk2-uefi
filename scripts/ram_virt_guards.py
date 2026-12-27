# SPDX-License-Identifier: BSD-2-Clause
"""Virtual SLOT builds with split cells and explicit pin lifetimes."""
from enum import Enum
from pathlib import Path
import shutil


class Guard(Enum):
    OPEN = 'guard-open'
    NEW = 'guard-new'
    ALL = 'guard-all'
    LIMIT = 'guard-limit'


# The FDT selects the middle 18 cells for v2 or 29 for v3. The pin list
# is compiled into both SEC and BDS, never read from user-selected addresses.
MIDDLE = (9, 18)
PAGE = 4096
HALF = 5 << 20


def separate(cells):
    return [part for a, b in cells for part in ((a, a + HALF), (a + HALF + PAGE, b))]


def install(work, package, profile, replace):
    from ram_virt_fixture import low_ranges
    pkg = work / package
    sec = pkg / 'Sec/NativeMain.c'
    bds = pkg / 'Drivers/OppoBdsDxe'
    marker = '#include "RamVirtLow.h"'
    extra = '#define OPPO_VIRT_PLAN_LIMIT\n' if profile == Guard.LIMIT else ''
    replace(sec, marker, extra + '#define OPPO_VIRT_LOW_GUARD\n' + marker)
    if profile == Guard.OPEN:
        return
    if profile not in (Guard.NEW, Guard.ALL, Guard.LIMIT):
        raise ValueError('Invalid virtual sweep profile')

    held = low_ranges(profile)
    if profile in (Guard.ALL, Guard.LIMIT):
        # Match the existing OppoRamTail() list. Check it again at run time.
        held += [(a + (6 << 20), a + (16 << 20)) for a in range(0xa0000000, 0xbf000000, 16 << 20)]
    pins = '\n'.join(f'    {{0x{a:x}ULL, 0x{b-a:x}ULL}},' for a, b in held)
    lab = bds / 'RamPageLab.c'
    for file in sec, lab:
        replace(file, 'OPPO_SLOT_RANGE,', 'OPPO_SLOT_RANGE,\n' + pins)
    count = 29 if profile == Guard.LIMIT else 18
    replace(bds / 'OppoBdsDxe.c', 'OPPO_EDGE_LOW_SIZE + OPPO_SLOT_SIZE;',
            f'OPPO_EDGE_LOW_SIZE + OPPO_SLOT_SIZE + {count} * (10 * SIZE_1MB - EFI_PAGE_SIZE);')
    if profile in (Guard.ALL, Guard.LIMIT):
        header = 'RamVirtPins.h'
        shutil.copyfile(Path(__file__).resolve().parent / 'qemu-hardware' / header, bds / header)
        marker = 'STATIC EFI_SYSTEM_TABLE *mVerifiedHighOwner;'
        replace(lab, marker, extra + '#include "RamVirtPins.h"\n' + marker)
        replace(lab, 'VerifyRam (St, Plan, SweepTails, &gOppoRamSweepPlanGuid, Result)',
                'VirtVerifyPinnedRam (St, Plan, Result)')
