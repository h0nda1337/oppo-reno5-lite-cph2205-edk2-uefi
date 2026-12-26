/* SPDX-License-Identifier: BSD-2-Clause */
/* File-backed, synthetic fixtures. No device, physical memory or live procfs. */
#include "qemu-hardware/linux-place.c"
#include <assert.h>

#define CMA "cma: Reserved 64 MiB at 0x00000000fc000000 on node -1\n"
#define LOG "software IO TLB: mapped [mem 0x00000000f8000000-0x00000000fc000000] (64MB)\n" \
            "Memory: 3955240K/4360368K available (15744K kernel code, 3822K rwdata, " \
            "13988K rodata, 3136K init, 938K bss, 339592K reserved, 65536K cma-reserved)\n" \
            "Freeing initrd memory: 344K\nFreeing unused kernel memory: 3136K\n"

static FILE *fixture(const char *data)
{
    FILE *f = fmemopen((void *)data, strlen(data), "r");
    assert(f);
    return f;
}

static void cursors(void)
{
    const char *ranges = "   0: 0x40000001..0x40000005    0 NONE\n"
                         "   1: 0x40000007..0x40001000    0 NONE\n"
                         "   2: 0x1bfffffff..0x1bfffffff    0 NONE\n";
    struct region_cursor r = {.file = fixture(ranges)};
    assert(region_at(&r, RAM_BASE, 0) == 1);
    assert(region_at(&r, RAM_BASE + 4096, 0) == 1);
    assert(region_at(&r, RAM_BASE + 8192, 0) == 0);
    assert(region_at(&r, RAM_LIMIT - 4096, 0) == 1);
    assert(!region_at(&r, RAM_LIMIT, 0) && r.done && r.index == 3);
    rewind(r.file);
    r.index = r.done = r.limit = 0;
    assert(region_at(&r, RAM_BASE, 1) < 0);
    fclose(r.file);
    const char *bad[] = {
        "1: 0x40000000..0x40000fff 0 NONE\n", "0: 0x40000000..0x40000fff 1 NONE\n",
        "0: 0x40000000..0x40000fff 0 NONE", "0: 0x40000000..0x40000fff 0 NONE!\n",
        "0: 0x40000000..0x40000fff 0 NOMAP\n", "0: 0x40000000..0x40000fff 0 BAD\n",
        "0: 0x40000000..0x3fffffff 0 NONE\n", "0: 0x3fffffff..0x40000000 0 NONE\n",
        "0: 0x40000000..0x1c0000000 0 NONE\n", "0: 0x40000000..0xffffffffffffffff 0 NONE\n",
        "0: 0x40000000..0x40000016 0 NONE\n1: 0x40000016..0x40000017 0 NONE\n"
    };
    for (unsigned i = 0; i < ARRAY_SIZE(bad); ++i) {
        struct region_cursor t = {.file = fixture(bad[i])};
        assert(region_at(&t, RAM_LIMIT, 0) < 0);
        fclose(t.file);
    }
}

static void flags(void)
{
    struct linux_boot_kib b;
    struct match_ledger m = {0};
    assert(parse_linux_boot_kib(LOG, strlen(LOG), &b));
    assert(parse_linux_boot_kib(CMA CMA LOG, strlen(CMA CMA LOG), &b));
    assert(!parse_linux_boot_kib(CMA LOG, strlen(CMA LOG), &b));
    assert(!match_start(&m, &b));
    assert(m.sw == 0xf8000000 && m.cma == 0xfc000000 && m.rd_tail == 0x256000);
    struct linux_boot_kib invalid = b;
    invalid.cma_base -= 4096;
    assert(match_start(&m, &invalid));
    invalid.swiotlb_base = 0x100000000ULL;
    assert(match_start(&m, &invalid));
    assert(!match_start(&m, &b));
    m.memory.file = fixture("0: 0x40000000..0x40000fff 0 NOMAP\n"
                            "1: 0xf8000000..0x100ffffff 0 NONE\n");
    m.reserved.file = fixture("0: 0xf8000000..0xffffffff 0 NONE\n");
    struct place_region fixed = {0, RAM_BASE, RAM_BASE + 4096, 9};
    struct place_region normal = {7, m.sw, SPLIT, 9};
    struct place_region data = {2, SPLIT, SPLIT + 0x260000, 9};
    assert(match_page(&m, RAM_BASE, BIT64(KPF_NOPAGE), &fixed));
    assert(!match_page(&m, RAM_BASE, BIT64(32), &fixed));
    assert(!match_page(&m, RAM_BASE + 4096, BIT64(KPF_NOPAGE), NULL));
    assert(!match_page(&m, RAM_BASE + 8192, BIT64(32), NULL));
    assert(match_page(&m, RAM_BASE + 12288, 0, NULL));
    assert(match_page(&m, m.sw, 0, &normal));
    assert(!match_page(&m, m.sw, BIT64(32), &normal));
    assert(match_page(&m, m.cma, BIT64(32), &normal));
    assert(!match_page(&m, m.cma, 0, &normal));
    assert(match_page(&m, SPLIT, BIT64(32), &data));
    assert(!match_page(&m, SPLIT + m.rd_tail, BIT64(32), &data));
    assert(match_page(&m, SPLIT + m.rd_tail, BIT64(32), &data));
    assert(m.sw_held == 4 && m.managed_cma == 4 && m.nomap == 4 && m.outside == 4 &&
           m.absent == 4 && m.partial == 4);
    assert(match_end(&m)); /* incomplete PFN coverage */
    fclose(m.memory.file);
    fclose(m.reserved.file);
}

static void compare_reference(void)
{
    struct placement p = {.count = ARRAY_SIZE(ref_match), .copy = 0x1a3a00000ULL};
    assert(p.count == 101);
    memcpy(p.rows, ref_match, sizeof ref_match);
    compare(&p);
    assert(p.first == 101 && p.ordered == 101 && p.checksum == 0xe37cbaa8 && !p.mask && !p.different);
    p = (struct placement){.count = ARRAY_SIZE(ref_match)};
    memcpy(p.rows, ref_match, sizeof ref_match);
    p.rows[52].limit += 8192;
    p.rows[53].start += 8192;
    compare(&p);
    assert(p.first == 99 && p.ordered == 99 && p.different == 53 && p.mask == 0x18);
}

int main(void)
{
    cursors();
    flags();
    compare_reference();
    puts("MATCH memblock and PFN checks passed");
}
