/* SPDX-License-Identifier: BSD-2-Clause */
/* Unit tests of the metadata and counter checks. No guest, hardware or memory load. */
#include "qemu-hardware/linux-bank.c"
#include <assert.h>
#include <stdlib.h>

void fill_words(void *first, void *end, uint64_t mask)
{
    (void)first; (void)end; (void)mask;
    abort();
}

uintptr_t check_words(void *first, void *end, uint64_t mask)
{
    (void)first; (void)end; (void)mask;
    abort();
}

static void geometry(void)
{
    memset(&inventory, 0, sizeof inventory);
    EFI_MEMORY_DESCRIPTOR d = {.Type = 7, .PhysicalStart = UINT64_C(0xfffff000), .NumberOfPages = 2};
    assert(!add_descriptor(&d));
    assert(add_descriptor(&d));
    d.PhysicalStart = UINT64_C(0x1bffff000);
    assert(add_descriptor(&d));
    d.NumberOfPages = 1;
    assert(!add_descriptor(&d));
    d.PhysicalStart = UINT64_C(0x40000001);
    assert(add_descriptor(&d));
    d.PhysicalStart = UINT64_C(0x3ffff000);
    assert(add_descriptor(&d));
    d.PhysicalStart = UINT64_C(0x40000000);
    d.NumberOfPages = 0;
    assert(add_descriptor(&d));
    d.NumberOfPages = UINT64_MAX;
    assert(add_descriptor(&d));
    d.NumberOfPages = 1;
    for (unsigned i = 8; i <= 10; i += 2) {
        d.Type = i;
        assert(add_descriptor(&d));
    }
    d.Type = 0;
    assert(!add_descriptor(&d));
    assert(page_state(0, 0, 0));
    assert(!page_state(0, RESERVED_MASK, 0));
    assert(!page_state(3, BIT64(KPF_NOPAGE), 0));
    assert(page_state(3, BIT64(KPF_OFFLINE), 0));
    assert(page_state(3, 0, 0));
    assert(page_state(PAGE_COUNT, 0, 0));
    assert(!page_state(SPLIT - 1, 0, 0));
    assert(!page_state(SPLIT, 0, 0));
    assert(!page_state(PAGE_COUNT - 1, 0, 0));
    assert(page_state(SPLIT, RESERVED_MASK, 1));
    assert(!page_owner(0, BIT64(55), 0));
    uint64_t entry = MAP_LIVE | (FIRST_PFN + SPLIT);
    assert(page_owner(0, entry, 0));
    assert(page_owner(0, MAP_LIVE | FIRST_PFN, 1));
    assert(page_owner(0, MAP_LIVE | (FIRST_PFN - 1), 1));
    assert(page_owner(0, MAP_LIVE | (FIRST_PFN + PAGE_COUNT), 1));
    assert(page_owner(SAMPLE_PAGES, entry, 1));
    assert(page_owner(0, entry, 3));
    for (unsigned b = 61; b <= 63; ++b)
        assert(page_owner(0, entry ^ BIT64(b), 1));
    assert(page_owner(0, entry ^ BIT64(56), 1));
    assert(!page_owner(0, entry, 1));
    assert(page_owner(1, entry, 1));
    assert(!page_owner(1, entry - 1, 1));
    assert(page_owner(0, entry - 1, 2));
    assert(!page_owner(0, entry, 2) && !page_owner(1, entry - 1, 2));
    assert(!page_state(SPLIT, ANON_MASK, 2));
    assert(page_state(SPLIT, ANON_MASK ^ BIT64(KPF_ANON), 1));
    assert(page_state(SPLIT, ANON_MASK | BIT64(KPF_THP), 1));
    assert(page_state(SPLIT, ANON_MASK | BIT64(KPF_COMPOUND_HEAD), 1));
    assert(page_state(SPLIT, ANON_MASK | BIT64(KPF_COMPOUND_TAIL), 1));
    struct bank_stats s;
    totals(&s);
    assert(s.low.managed == 4 && s.low.used == 4 && s.high.managed == 8 && s.high.used == 4);
    memset(inventory.pages, DESCRIBED | GENERAL | AVAILABLE | OWNED, PAGE_COUNT);
    totals(&s);
    assert(s.low.used == 3145728 && s.high.used == 3145728);
    assert(s.slot.used == 36864 && s.rank.used == 262144 && s.gap.used == 98304);
    assert(s.tails.used == 317440 && s.edges.used == 16148);
    assert(sweep(&s, 0) == 730900 && sweep(&s, 1) == 730900);
}

/* This fabricated ordering tests the supplementary accounting only.
 * The independent AUDIT map checker validates real addresses first. */
static void expected_totals(void)
{
    EFI_MEMORY_DESCRIPTOR map[97] = {0};
    const unsigned n[10] = {10, 1, 2, 12, 18, 4, 5, 43, 0, 2};
    const unsigned sizes[10] = {547020, 37952, 2436, 8996, 7156, 1152, 960, 4164284, 0, 12};
    struct linux_efi_kib k = {
        .types = {.descriptors = 97, .fixed = 137420, .loader = 40388, .boot = 16152,
                  .rt_code = 1152, .rt_data = 960, .acpi = 12, .conventional = 4164284},
        .audit = {.map_kib = 8}, .low = 1486824, .high = 2734000, .ssmr_reserved = 409600,
        .sspm_fixed = 1024, .slot = 36864, .tail_efi = 317440, .rank_efi = 262144,
        .high_gap = 98304, .edge_low = 40, .edge_high = 16100, .edge_acpi = 8
    };
    unsigned current = 0;
    uint64_t base = UINT64_C(0x40000000);
    for (unsigned t = 0; t < 10; ++t) {
        for (unsigned i = 0; i < n[t]; ++i) {
            unsigned pages = i == 0 ? sizes[t] / 4 - (n[t] - 1) : 1;
            map[current++] = (EFI_MEMORY_DESCRIPTOR){.Type = t, .PhysicalStart = base,
                                                    .NumberOfPages = pages};
            base += pages * UINT64_C(4096);
        }
    }
    assert(current == 97 && !prepare_linux_banks(map, 97, &k) && inventory.ready);
    assert(prepare_linux_banks(map, 96, &k) && !inventory.ready);
    k.prefix_efi = 4;
    assert(prepare_linux_banks(map, 97, &k));
    k.prefix_efi = 0;
    k.types.flags = BAD_PLAN_WB;
    assert(prepare_linux_banks(map, 97, &k));
    k.types.flags = 0;
    map[42].PhysicalStart = map[1].PhysicalStart;
    assert(prepare_linux_banks(map, 97, &k));
}

static FILE *input(const char *text)
{
    FILE *f = fmemopen((void *)text, strlen(text), "r");
    assert(f);
    return f;
}

static int memory(const char *extra)
{
    char raw[384];
    snprintf(raw, sizeof raw,
        "MemTotal: 4024252 kB\nMemFree: 3990156 kB\nAnonPages: 5224 kB\nCmaTotal: 65536 kB\n%s", extra);
    FILE *f = input(raw);
    struct sample s;
    int rc = read_memory(f, 4024252, &s);
    fclose(f);
    return rc;
}

static int lists(const char *zone, const char *buddy)
{
    FILE *z = input(zone), *b = input(buddy);
    struct sample s;
    int rc = read_lists(z, b, 4024252, &s);
    if (!rc) assert(s.buddy == 4096 && s.pcp == 40);
    fclose(z);
    fclose(b);
    return rc;
}

static void counters(void)
{
    assert(!memory("SwapTotal: 0 kB\n"));
    assert(memory("SwapTotal: 4 kB\n"));
    assert(memory("SwapTotal: 0 MB\n"));
    assert(memory("SwapTotal: 0 kB\nMemTotal: 4024252 kB\n"));
    assert(memory("SwapTotal: 0 kB extra\n"));
    assert(memory(""));
    const char *z = "  cpu: 0\n  count: 10\n";
    const char *b = "Node 0, zone DMA 0 0 0 0 0 0 0 0 0 0 1\n";
    assert(!lists(z, b));
    assert(lists("  cpu: 1\n  count: 10\n", b));
    assert(lists("  cpu: 0\n", b));
    assert(lists("  count: 10\n", b));
    assert(lists(z, "Node 0, zone DMA 0 0 0\n"));
    assert(lists(z, "Node 0, zone DMA 0 0 0 0 0 0 0 0 0 0 1 1\n"));
    assert(lists(z, "Node 0, zone DMA 0 0 0 0 0 0 0 0 0 0 2000\n"));
    struct sample samples[3] = {{3990000, 6000, 3990000, 5224}, {300000, 18000, 300000, 3675240},
                                {3888000, 108000, 3888000, 5224}};
    assert(balanced(samples));
    samples[2].pcp -= 1028;
    assert(!balanced(samples));
    samples[2].pcp += 1028;
    samples[2].anon += 2048;
    assert(!balanced(samples));
    samples[2].anon -= 2048;
    samples[0].free = MIN_FREE_KIB - 4;
    assert(!balanced(samples));
}

int main(void)
{
    geometry();
    expected_totals();
    counters();
    puts("BANK metadata, boundaries, two-pass ownership and release checks passed on synthetic data");
    return 0;
}
