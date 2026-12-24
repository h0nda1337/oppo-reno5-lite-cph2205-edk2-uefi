/* SPDX-License-Identifier: BSD-2-Clause */
/* Exercise the guest's actual log parser without a kernel log or device. */
#define _GNU_SOURCE
#include "qemu-hardware/linux-efi-map.c"
#include <assert.h>

static int parse(const char *entries, struct linux_efi_kib *report)
{
    char log[1024];
    unsigned int bytes = 0;
    for (const char *p = entries; *p; ++p)
        if (*p == '\n')
            bytes += 48;
    int length = snprintf(log, sizeof(log),
                          "efi: MemMap Size: 0x%x\nefi: MemMap Desc. Size: 0x30\n"
                          "efi: MemMap Desc. Version: 0x1\nefi: Processing EFI memory map:\n%s",
                          bytes, entries);
    assert(length > 0 && (size_t)length < sizeof(log));
    return count_map(log, length, report);
}

int main(void)
{
    struct linux_efi_kib map;
#if defined(HAVE_SLOT_REPORT)
    const char *end = "efi: 0x1bffff000-0x1bfffffff [Reserved|UC]\n";
    char lines[640];
    struct linux_efi_kib before;
    memset(&map, 0x4c, sizeof map);
    before = map;
    const char *bad[] = {"", "efi: 0x40881000-0x42c7ffff [Conventional|WB]\n",
        "efi: 0x40880000-0x42c7efff [Conventional|WB]\n",
        "efi: 0x40880000-0x42c7ffff [Unusable|WB]\n",
        "efi: 0x40880000-0x42c7ffff [ACPI Reclaim|WB|UC]\n",
        "efi: 0x40880000-0x42c7ffff [Conventional|RUN|WB]\n",
        "efi: 0x40880000-0x42c7ffff [Reserved|WB]\n",
        "efi: 0x40880000-0x42c7ffff [Boot Data|WB|SP]\n",
        "efi: 0x40880000-0x42c80fff [Conventional|WB]\n",
        "efi: 0x40880000-0x42c7ffff [Conventional|WB]\nefi: 0x47000000-0x47000fff [Reserved|WB]\n",
        "efi: 0x40880000-0x42c7ffff [Conventional|WB]\nefi: 0x47c7f000-0x47c7ffff [Unusable|WB]\n",
        "efi: 0x40880000-0x4207ffff [Boot Data|WB]\nefi: 0x42081000-0x42c7ffff [Conventional|WB]\n"};
    for (size_t i = 0; i < ARRAY_SIZE(bad); ++i) {
        snprintf(lines, sizeof lines, "%s%s", bad[i], end);
        assert(parse(lines, &map) < 0 && !memcmp(&map, &before, sizeof map));
    }
    snprintf(lines, sizeof lines, "efi: 0x4087f000-0x4207ffff [Boot Data|WB]\n"
                                 "efi: 0x42080000-0x42c7ffff [Conventional|WB]\n%s", end);
    assert(!parse(lines, &map) && !map.dramc_type && map.slot == 36864);
    assert(!parse("efi: 0x40880000-0x4207ffff [Conventional|WB]\n"
                  "efi: 0x42080000-0x42c7ffff [Unusable|WB]\n"
                  "efi: 0x1bffff000-0x1bfffffff [Unusable|WB]\n", &map));
    assert(map.dramc_type == 8 && map.slot == 24576);
    puts("Linux EFI slot coverage, holes, attribute filters, physical and virtual DRAMC classes passed.");
#elif defined(HAVE_EDGE_REPORT)
    const char *layout =
        "efi: 0xffff5000-0xffffefff [Conventional|WB]\n"
        "efi: 0xfffff000-0x100000fff [Boot Data|WB]\n"
        "efi: 0x1bf044000-0x1bfffcfff [Conventional|WB]\n"
        "efi: 0x1bfffd000-0x1bfffefff [ACPI Reclaim|WB|UC]\n";
    char lines[700];
    const char *bad[] = {"Conventional|WB", "Loader Data|WB", "Reserved|RUN|WB",
                         "Unusable|SP", "ACPI Reclaim|WB", "Reserved|NV"};
    memset(&map, 0x33, sizeof map);
    struct linux_efi_kib before = map;
    assert(parse(layout, &map) < 0);
    for (size_t i = 0; i < ARRAY_SIZE(bad); ++i) {
        snprintf(lines, sizeof lines, "%sefi: 0x1bffff000-0x1bfffffff [%s]\n", layout, bad[i]);
        assert(parse(lines, &map) < 0 && !memcmp(&map, &before, sizeof map));
    }
    snprintf(lines, sizeof lines, "%sefi: 0x1bffff000-0x1bfffffff [Reserved|UC]\n", layout);
    assert(!parse(lines, &map) && map.dramc_type == 0 && map.edge_low == 40 &&
           map.edge_high == 16100 && map.edge_acpi == 8 && !map.high_other);
    assert(!parse("efi: 0xffff6000-0xffffffff [Unusable|WB]\n"
                  "efi: 0x1bf044000-0x1bfffffff [Unusable|WB]\n", &map));
    assert(map.dramc_type == 8 && !map.edge_low && !map.edge_high && !map.edge_acpi);
    assert(!parse("efi: 0x1bf044000-0x1bfffefff [ACPI Reclaim|WB|UC|RUN]\n"
                  "efi: 0x1bffff000-0x1bfffffff [Reserved|UC]\n", &map));
    assert(!map.edge_high && !map.edge_acpi);
    puts("Linux EFI edge map validated, including a split at 4 GiB, ACPI and the final reserved page.");
#elif defined(HAVE_PREFIX_REPORT)
    const char *bad[] = {"Conventional|WB", "Loader Data|WB", "Reserved|RUN|WB",
                         "MMIO|UC", "ACPI Reclaim|WB", "Boot Data|WB"};
    for (unsigned int i = 0; i < 32; i++) {
        unsigned int base = 0xa0000000u + i * 0x1000000u;
        unsigned int size = i < 30 ? 0x10000 : 0x600000;
        char entry[160];
        snprintf(entry, sizeof(entry), "efi: 0x%x-0x%x [Reserved|WB]\n", base, base + size - 1);
        assert(!parse(entry, &map) && map.fence_coverage == size / 1024);
        for (size_t j = 0; j < sizeof(bad) / sizeof(bad[0]); j++) {
            unsigned int pages[] = {base, base + size / 2, base + size - 0x1000};
            for (size_t k = 0; k < 3; k++) {
                unsigned int page = pages[k];
                snprintf(entry, sizeof(entry), "efi: 0x%x-0x%x [%s]\n", page, page + 4095, bad[j]);
                assert(parse(entry, &map) < 0);
            }
        }
        if (i < 30) {
            snprintf(entry, sizeof(entry), "efi: 0x%x-0x%x [Conventional|WB]\n",
                     base + size, base + 0xffffff);
            assert(!parse(entry, &map) && !map.fence_coverage);
            assert(map.prefix_efi == 6080 && map.tail_efi == 10240);
        }
    }
    assert(!parse("efi: 0x80000000-0xa000ffff [Reserved|WB]\n"
                  "efi: 0xbe000000-0xbe5fffff [Reserved|UC]\n"
                  "efi: 0xbf000000-0xbf5fffff [Reserved|WB]\n", &map));
    assert(map.fence_coverage == 12352 && map.sspm_band == 524288);
    puts("Linux EFI map: 32 fences, 576 forbidden descriptors, contiguous tails.");
#else
    // Board geometry. Split and extend beyond both edges of the fixed
    // reservation. Leave the band empty with descriptors on either side.
    assert(!parse("efi: 0x7fb40000-0x7fbc0fff [Reserved|UC]\n"
                  "efi: 0x7fabf000-0x7fb3ffff [Reserved|WB]\n"
                  "efi: 0x7ffff000-0x7fffffff [Boot Data|WB]\n"
                  "efi: 0xa0000000-0xa00fffff [MMIO|UC]\n", &map));
    assert(map.sspm_fixed == 1024 && map.sspm_band == 0 && map.low == 4);

    // One fixed page has the wrong type. One reserved page leaks into the band.
    assert(!parse("efi: 0x7fac0000-0x7fbbefff [Reserved|WB]\n"
                  "efi: 0x7fbbf000-0x7fbbffff [Conventional|WB]\n"
                  "efi: 0x7ffff000-0x80000fff [Reserved|UC]\n", &map));
    assert(map.sspm_fixed == 1020 && map.sspm_band == 4 && map.low == 4);

    // A missing fixed reservation is distinct from a descriptor-free band.
    assert(!parse("efi: 0x9ffff000-0xa0000fff [MMIO|UC]\n"
                  "efi: 0x80000000-0x80000fff [Runtime Code|RUN|WB]\n", &map));
    assert(map.sspm_fixed == 0 && map.sspm_band == 8 && map.low == 0);

    // virt always has descriptors covering the band, including withheld pages.
    assert(!parse("efi: 0x40000000-0xbfffffff [Conventional|WB]\n", &map));
    assert(map.sspm_fixed == 0 && map.sspm_band == 524288);
    assert(map.prefix_efi == 182400 && map.split_efi == 322372 && map.tail_efi == 317440);
    assert(!parse("efi: 0x80aff000-0x80b01fff [Conventional|WB]\n"
                  "efi: 0xa000f000-0xa0010fff [Boot Data|WB]\n"
                  "efi: 0xbe000000-0xbe5fffff [Loader Data|WB]\n"
                  "efi: 0xbf000000-0xbf5fffff [Boot Data|WB]\n"
                  "efi: 0xa0011000-0xa05fffff [Reserved|WB]\n", &map));
    assert(map.split_efi == 8 && map.prefix_efi == 4 && map.tail_efi == 0);
    assert(!parse("efi: 0x7fac0000-0x7fbbffff [Reserved|WB]\n"
                  "efi: 0x80000000-0x8fffffff [Reserved|WB]\n"
                  "efi: 0x90000000-0x9fffffff [Conventional|WB]\n", &map));
    assert(map.sspm_fixed == 1024 && map.sspm_band == 524288 && map.low == 262144);

    // Reserved type alone must not hide an active runtime mapping.
    assert(!parse("efi: 0x7fac0000-0x7fbbffff [Reserved|RUN|WB]\n"
                  "efi: 0x1a6000000-0x1beffffff [Reserved|attr=0x8000000000000000]\n", &map));
    assert(map.sspm_fixed == 0 && map.ssmr_reserved == 0);

    // Clip a coalesced range at both boundaries, keeping SSMR separate.
    assert(!parse("efi: 0x19ffff000-0x1beffffff [Reserved|WB]\n", &map));
    assert(!map.high_gap && map.high_held == 98304 && map.ssmr_reserved == 409600);
    assert(!parse("efi: 0x19ffff000-0x1a2ffffff [Conventional|WB]\n"
                  "efi: 0x1a3000000-0x1beffffff [Reserved|WB]\n", &map));
    assert(map.high_gap == 49152 && map.high_held == 49152 && map.high == 49156);
    assert(!parse("efi: 0x1a0000000-0x1a0000fff [Reserved|RUN|WB]\n"
                  "efi: 0x1a0001000-0x1a0001fff [MMIO|UC]\n"
                  "efi: 0x1a0003000-0x1a5ffffff [Boot Data|WB]\n", &map));
    assert(map.high_gap == 98304 - 12 && !map.high_held);

    assert(map.high_other == 8 && map.high_count == 2 && map.high_type == 255);
    assert(map.high_flags == (EFI_MEMORY_RUNTIME | EFI_MEMORY_WB | EFI_MEMORY_UC));
    assert(!parse("efi: 0x1a0000000-0x1a5ffdfff [Conventional|WB]\n"
                  "efi: 0x1a5ffe000-0x1a5ffffff [Runtime Data|RUN|XP|WB|WC|WT|UC]\n"
                  "efi: 0xbffff000-0xc7ffffff [Conventional|WB]\n"
                  "efi: 0xc8000000-0xd0000fff [Reserved|WB]\n", &map));
    assert(map.high_gap == 98296 && !map.high_held && map.high_other == 8);
    assert(map.high_type == EfiRuntimeServicesData && map.high_count == 1);
    assert(map.high_flags == (EFI_MEMORY_RUNTIME | EFI_MEMORY_XP | 15));
    assert(map.rank_efi == 131072 && map.rank_held == 131072);
    assert(!parse("efi: 0xc0000000-0xcfffffff [Boot Data|WB]\n"
                  "efi: 0x1a0000000-0x1a0000fff [ACPI Reclaim|attr=0x0000000000000008]\n"
                  "efi: 0x1a0001000-0x1a0001fff [ACPI Reclaim|WB]\n", &map));
    assert(map.high_type == EfiACPIReclaimMemory && map.high_count == 2 && map.high_other == 8);
    assert(map.high_flags == EFI_MEMORY_WB && !map.high_held && !map.high_gap);
    assert(map.rank_efi == 262144 && map.rank_held == 0);
    assert(!parse("efi: 0xb8000000-0xd0001fff [Conventional|RUN|WB]\n", &map));
    assert(!map.rank_efi && !map.rank_held && !map.high_other && !map.high_count);

#endif
    // Never accept overlapping entries that would double-count coverage.
    assert(parse("efi: 0x7fac0000-0x7fb3ffff [Reserved|WB]\n"
                 "efi: 0x7fac0000-0x7fb3ffff [Reserved|WB]\n", &map) < 0);
    puts("Linux EFI map: fixed SSPM coverage and band descriptors checked.");
    return 0;
}
