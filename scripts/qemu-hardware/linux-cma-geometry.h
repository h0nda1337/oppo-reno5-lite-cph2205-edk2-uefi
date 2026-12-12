/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef LINUX_CMA_GEOMETRY_H
#define LINUX_CMA_GEOMETRY_H

#include <Library/OppoMemoryPlanLib.h>
#include <stddef.h>
#include "linux-efi-map.h"

static UINT64 overlap(UINT64 start, UINT64 end, UINT64 other_start, UINT64 other_end)
{
    UINT64 lo = MAX(start, other_start), hi = MIN(end, other_end);
    return hi > lo ? hi - lo : 0;
}

/* Project only the missing pages of the 31 candidate tails into a copy of the
   map's geometry. A 400 MiB allocation aligned to 16 MiB needs 25 complete
   blocks. Count each tail once if ANY such interval can reach it. Allow every
   existing non-Reserved descriptor, even runtime and MMIO, to overestimate
   reach. The map has already passed bounds, alignment and disjointness checks. */
static void project_candidates(const EFI_MEMORY_DESCRIPTOR *map, size_t count,
                               struct linux_efi_kib *report)
{
    const UINT64 block = SIZE_16MB, first = 0xa0000000, limit = 0xbf000000;
    const UINT64 tail = 10 * SIZE_1MB, margin = OPPO_SSMR_SIZE - block;
    UINT64 run_bytes = 0, run_tails = 0;
    report->candidate_absent = report->candidate_reachable = 0;
    for (UINT64 base = first - margin; base < limit + margin; base += block) {
        UINT64 end = base + block, covered = 0;
        UINT64 absent = base >= first && base < limit ? tail : 0;
        for (size_t i = 0; i < count; ++i) {
            UINT64 lo = map[i].PhysicalStart, hi = lo + EFI_PAGES_TO_SIZE(map[i].NumberOfPages);
            if (map[i].Type != EfiReservedMemoryType)
                covered += overlap(base, end, lo, hi);
            if (base >= first && base < limit)
                absent -= overlap(end - tail, end, lo, hi);
        }
        report->candidate_absent += absent >> 10;
        if (covered + absent == block) {
            run_bytes += block;
            if (base >= first && base < limit)
                run_tails += tail;
        } else {
            if (run_bytes >= OPPO_SSMR_SIZE)
                report->candidate_reachable += run_tails >> 10;
            run_bytes = run_tails = 0;
        }
    }
    if (run_bytes >= OPPO_SSMR_SIZE)
        report->candidate_reachable += run_tails >> 10;
}

#endif
