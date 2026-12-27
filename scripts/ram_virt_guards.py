# SPDX-License-Identifier: BSD-2-Clause
"""Three isolated virtual SLOT builds with identical holes and different pin lifetimes."""
from enum import Enum
from pathlib import Path
import shutil


class Guard(Enum):
    OPEN = 'guard-open'
    NEW = 'guard-new'
    ALL = 'guard-all'


# The FDT selects the same middle 18 cells in each variant. The pin list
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
    replace(sec, marker, '#define OPPO_VIRT_LOW_GUARD\n' + marker)
    if profile == Guard.OPEN:
        return
    if profile not in (Guard.NEW, Guard.ALL):
        raise ValueError('Invalid virtual sweep profile')

    held = low_ranges(profile)
    if profile == Guard.ALL:
        # Match the existing OppoRamTail() list. Check it again at run time.
        held += [(a + (6 << 20), a + (16 << 20)) for a in range(0xa0000000, 0xbf000000, 16 << 20)]
    pins = '\n'.join(f'    {{0x{a:x}ULL, 0x{b-a:x}ULL}},' for a, b in held)
    lab = bds / 'RamPageLab.c'
    for file in sec, lab:
        replace(file, 'OPPO_SLOT_RANGE,', 'OPPO_SLOT_RANGE,\n' + pins)
    replace(bds / 'OppoBdsDxe.c', 'OPPO_EDGE_LOW_SIZE + OPPO_SLOT_SIZE;',
            'OPPO_EDGE_LOW_SIZE + OPPO_SLOT_SIZE + 18 * (10 * SIZE_1MB - EFI_PAGE_SIZE);')
    if profile == Guard.ALL:
        header = 'RamVirtPins.h'
        shutil.copyfile(Path(__file__).resolve().parent / 'qemu-hardware' / header, bds / header)
        marker = 'STATIC EFI_SYSTEM_TABLE *mVerifiedHighOwner;'
        replace(lab, marker, '#include "RamVirtPins.h"\n' + marker)
        replace(lab, 'VerifyRam (St, Plan, SweepTails, &gOppoRamSweepPlanGuid, Result)',
                'VirtVerifyPinnedRam (St, Plan, Result)')
