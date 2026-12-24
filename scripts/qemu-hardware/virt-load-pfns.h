/* SPDX-License-Identifier: BSD-2-Clause
 * Additional metadata for the QEMU-only allocation test. This PID 1 reads
 * its own mappings and page flags, never the contents of a PFN by address.
 */
#ifndef OPPO_VIRT_LOAD_PFNS_H
#define OPPO_VIRT_LOAD_PFNS_H
#include "virt-page-info.h"

#define PFN_BATCH 2048u
#define PFN_BASE (UINT64_C(0x40000000) / STEP)
#define PFN_LIMIT (UINT64_C(0x1c0000000) / STEP)
#define ADDRESS_BITS ((UINT64_C(1) << 55) - 1)
#define PRESENCE_MASK (UINT64_C(7) << 61)
#define EXCLUSIVE (UINT64_C(1) << 56)
#define PRESENT (UINT64_C(1) << 63)
#define BIT64(n) (UINT64_C(1) << (n))
#define PAGE_FLAGS (BIT64(RESERVED_BIT) | BIT64(KPF_NOPAGE) | BIT64(KPF_OFFLINE) | \
                    BIT64(KPF_MMAP) | BIT64(KPF_ANON) | BIT64(KPF_THP) | \
                    BIT64(KPF_COMPOUND_HEAD) | BIT64(KPF_COMPOUND_TAIL))

static int pfn_entries(FILE *out, int fd, unsigned pass)
{
    const int live = pass == 1 || pass == 2;
    const uint64_t entries = MAX_BYTES / STEP;
    uint64_t map[PFN_BATCH], first = 0, run = 0;
    _Static_assert((MAX_BYTES / STEP) % PFN_BATCH == 0, "Incomplete pagemap batch");
    fprintf(out, "MAP%u\n", pass);
    for (uint64_t start = 0; start < entries; start += PFN_BATCH) {
        off_t at = (off_t)((HINT / STEP + start) * sizeof(*map));
        if (pread(fd, map, sizeof map, at) != (ssize_t)sizeof map)
            return -1;
        for (unsigned i = 0; i < PFN_BATCH; ++i) {
            uint64_t flags = map[i] & (PRESENCE_MASK | EXCLUSIVE);
            uint64_t pfn = map[i] & ADDRESS_BITS;
            if (!live) {
                if (flags || pfn)
                    return -1;
                continue;
            }
            if (flags != (PRESENT | EXCLUSIVE) || pfn < PFN_BASE || pfn >= PFN_LIMIT)
                return -1;
            if (!run || first + run != pfn) {
                if (run)
                    fprintf(out, "%"PRIx64" %"PRIx64"\n", first, run);
                first = pfn;
                run = 0;
            }
            ++run;
        }
        if (ferror(out))
            return -1;
    }
    if (run)
        fprintf(out, "%"PRIx64" %"PRIx64"\n", first, run);
    fprintf(out, "CHECKED %"PRIu64"\n", entries);
    return ferror(out) ? -1 : 0;
}

static int pfn_flags(FILE *out, int fd, unsigned pass)
{
    uint64_t buffer[PFN_BATCH], first = PFN_BASE, previous = 0;
    _Static_assert((PFN_LIMIT - PFN_BASE) % PFN_BATCH == 0, "Incomplete flag batch");
    fprintf(out, "FLAGS%u\n", pass);
    for (uint64_t start = PFN_BASE; start < PFN_LIMIT; start += PFN_BATCH) {
        if (pread(fd, buffer, sizeof buffer, (off_t)(start * sizeof(*buffer))) != (ssize_t)sizeof buffer)
            return -1;
        for (unsigned i = 0; i < PFN_BATCH; ++i) {
            uint64_t current = buffer[i] & PAGE_FLAGS;
            uint64_t index = start + i;
            if (index == PFN_BASE || previous != current) {
                if (first < index)
                    fprintf(out, "%"PRIx64" %"PRIx64"\n", index, previous);
                first = index;
                previous = current;
            }
        }
        if (ferror(out))
            return -1;
    }
    fprintf(out, "%"PRIx64" %"PRIx64"\n", (uint64_t)PFN_LIMIT, previous);
    return ferror(out) ? -1 : 0;
}

static int report_pfns(FILE *out, unsigned pass)
{
    int map = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
    int flags = open("/proc/kpageflags", O_RDONLY | O_CLOEXEC);
    int bad = map < 0 || flags < 0 || pfn_entries(out, map, pass) || pfn_flags(out, flags, pass);
    if (map >= 0)
        close(map);
    if (flags >= 0)
        close(flags);
    fprintf(out, "ENDMAP%u\n", pass);
    return bad || ferror(out);
}

#endif
