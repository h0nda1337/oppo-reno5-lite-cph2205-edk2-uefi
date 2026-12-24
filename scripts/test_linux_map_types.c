/* SPDX-License-Identifier: BSD-2-Clause */
/* Synthetic printk records only. Exercise the full production Linux parser
   and split/join behavior, never read from any of the tested addresses. */
#include "qemu-hardware/linux-efi-map.c"
#include <assert.h>

struct line {
    unsigned long long base, end;
    const char *type;
};
static struct line rows[512];
static unsigned int used;

static void add(unsigned long long base, unsigned long long end, const char *type)
{
    assert(base < end && used < ARRAY_SIZE(rows));
    rows[used++] = (struct line){base, end, type};
}

static unsigned int find(unsigned long long base)
{
    for (unsigned int i = 0; i < used; ++i)
        if (rows[i].base == base) return i;
    abort();
}

static void fixture(void)
{
    used = 0;
    add(0x40080000, 0x40880000, "Boot Code|WB");
    add(0x40880000, 0x42c80000, "Conventional|WB");
    add(0x43000000, 0x47000000, "Conventional|WB");
    add(0x47c80000, 0x47d80000, "Reserved|WB|UC");
    add(0x48a00000, 0x48c00000, "Reserved|WB");
    add(0x51c00000, 0x51c01000, "Boot Data|WB");
    add(0x57300000, 0x5733b000, "Boot Data|WB|UC");
    add(0x76520000, 0x7e010000, "Reserved|WB");
    add(0x7f800000, 0x7fa41000, "Reserved|WB");
    add(0x7fa41000, 0x7fac0000, "Conventional|WB");
    add(0x7fac0000, 0x80000000, "Reserved|WB");
    for (unsigned int i = 0; i < 31; ++i)
        add(0xa0600000ULL + i * SIZE_16MB, 0xa1000000ULL + i * SIZE_16MB, "Loader Data|WB");
    add(0xbf600000, 0xbff00000, "Conventional|WB");
    add(0xbff00000, 0xbff40000, "Reserved|WB");
    add(0xbff40000, 0xbff70000, "Conventional|WB");
    add(0xbff70000, 0xbfff0000, "Reserved|WB");
    add(0xbfff0000, 0xbffff000, "Conventional|WB");
    add(0xbffff000, 0xc0000000, "Reserved|WB");
    // Include both banks in one record. Exercise all non-general classes
    // using different artificial lengths, unrelated to the observed delta.
    add(0xc0000000, 0x110000000, "Conventional|WB");
    add(0x110000000, 0x110080000, "Runtime Code|WB|RUN");
    add(0x110080000, 0x110180000, "Runtime Data|WB|RUN");
    add(0x110180000, 0x110181000, "ACPI Mem NVS|WB");
    add(0x110181000, 0x110189000, "Reserved|WB");
    add(0x110189000, 0x1a6000000, "Conventional|WB");
    add(0x1a6000000, 0x1bf000000, "Reserved|UC");
    add(0x1bf000000, 0x1bfffd000, "Conventional|WB");
    add(0x1bfffd000, 0x1bffff000, "ACPI Reclaim|WB|UC");
    add(0x1bffff000, 0x1c0000000, "Reserved|WB");
    add(0x10000000, 0x10001000, "MMIO|UC|RUN");
}

static int parse(struct linux_efi_kib *out)
{
    char text[65536];
    int n = snprintf(text, sizeof(text), "efi: MemMap Size: 0x%x\nefi: MemMap Desc. Size: 0x30\n"
                     "efi: MemMap Desc. Version: 0x1\nefi: Processing EFI memory map:\n", used * 48);
    assert(n > 0);
    for (unsigned int i = used; i > 0; --i) {
        const struct line *r = &rows[i-1];
        int count = snprintf(text + n, sizeof(text) - n, "efi: 0x%llx-0x%llx [%s]\n",
                             r->base, r->end - 1, r->type);
        assert(count > 0 && (size_t)count < sizeof(text) - n);
        n += count;
    }
    return count_map(text, n, out);
}

static struct linux_map_types run(unsigned int flags)
{
    struct linux_efi_kib result;
    assert(!parse(&result));
    struct linux_map_types t = result.types;
    assert(t.flags == flags && t.descriptors == used);
    assert(t.conventional + t.boot + t.loader == result.low + result.high);
    assert(t.loss_low + t.loss_high == t.rt_code + t.rt_data + t.nvs + t.acpi + t.reserved + t.other + t.missing);
    assert(result.low + t.loss_low == 1486584 + t.dtb + t.ramdisk + t.extra_low);
    assert(result.high + t.loss_high == 2736124 + t.extra_high);
    return t;
}

int main(void)
{
    fixture();
    struct linux_map_types t = run(0);
    assert(t.fixed == 137420 && t.dtb == 236 && t.ramdisk == 4 && t.wb == 4360368);
    assert(t.loss_high == 1580 && !t.loss_low && !t.missing && !t.extra_low && !t.extra_high);
    assert(t.rt_code == 512 && t.rt_data == 1024 && t.nvs == 4 && t.reserved == 32 && t.acpi == 8 && !t.other);
    assert(t.boot == 8192 + 240 && t.loader == 317440);

    // Reorder the input and split pages across both sides of 4 GiB. Results
    // must stay identical apart from the number of descriptors.
    for (unsigned int i = 1; i <= 96; ++i) {
        struct line *r = &rows[find(0xc0000000)];
        unsigned long long at = 0x100000000ULL + (48LL - i) * 4096;
        add(at, r->end, r->type);
        r->end = at;
        struct linux_map_types x = run(0);
        assert(x.wb == t.wb && x.conventional == t.conventional && x.loss_high == t.loss_high);
    }
    rows[find(0x57300000)].end = 0x57311000;
    add(0x57311000, 0x5733b000, "Boot Data|WB");
    assert(run(0).dtb == 236);
    rows[find(0x57311000)].base += 4096;
    t = run(BAD_BUFFER);
    assert(!t.dtb && t.extra_low == 232);
    fixture();
    rows[find(0x51c00000)].type = "Loader Data|WB";
    assert(run(BAD_BUFFER).extra_low == 4);
    fixture();
    rows[find(0x43000000)].base += 4096;
    t = run(BAD_CONTROL);
    assert(t.loss_low == 4 && t.missing == 4 && !t.other);
    fixture();
    rows[find(0x43000000)].type = "Conventional|UC";
    assert(run(BAD_PLAN_WB | BAD_TYPE).other == 65536);
    fixture();
    rows[find(0x43000000)].type = "Loader Data|WB|NV";
    assert(run(BAD_TYPE).other == 65536);
    fixture();
    rows[find(0x110000000)].type = "Runtime Code|WB";
    assert(run(BAD_TYPE).rt_code == 512);
    fixture();
    rows[find(0x1a6000000)].type = "Reserved|WB";
    assert(run(BAD_SSMR).wb == 4360368 + 409600);
    fixture();
    rows[find(0x47c80000)].type = "Reserved|UC";
    assert(run(BAD_FIXED).fixed == 137420 - 1024);
    fixture();
    rows[find(0x47c80000)].type = "Conventional|WB";
    assert(run(BAD_FIXED).extra_low == 1024);
    fixture();
    add(0x1c0000000, 0x1c0001000, "Conventional|WB");
    assert(run(OFF_BOARD).extra_high == 4);
    fixture();
    add(0x4007f000, 0x40080000, "Reserved|UC");
    assert(!run(UNLISTED_RAM).extra_low);
    fixture();
    rows[find(0x40080000)].base -= 4096;
    assert(run(UNLISTED_RAM).extra_low == 4);
    struct linux_efi_kib out, old;
    memset(&out, 0x2a, sizeof(out));
    old = out;
    add(0x40080000, 0x40081000, "Reserved|WB");
    assert(parse(&out) && !memcmp(&out, &old, sizeof(out)));
    puts("Linux TYPES: disjoint SLOT regions, cache, runtime, holes and 96 descriptor splits passed.");
    return 0;
}
