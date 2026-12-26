/* SPDX-License-Identifier: BSD-2-Clause */
/* Host-only fixtures. No access to /proc or the framebuffer. */
#include "qemu-hardware/linux-place.c"
#include <assert.h>

static struct linux_efi_kib model(unsigned n)
{
    return (struct linux_efi_kib){
        .low = 1486824, .high = 2734000, .ssmr_reserved = 409600,
        .sspm_fixed = 1024, .slot = 36864, .high_gap = 98304,
        .audit = {.map_kib = 8, .before = 3791316, .final = 4166720},
        .types = {.descriptors = n},
        .boot = {.swiotlb = 65536, .init_freed = 3136}
    };
}

static void verify(const struct place_region *rows, unsigned count, addr_t pointer,
                   unsigned crc, addr_t kernel)
{
    EFI_MEMORY_DESCRIPTOR map[169] = {0};
    struct linux_efi_kib kib = model(count);
    for (unsigned i = 0; i < count; ++i) {
        map[i].PhysicalStart = rows[i].start;
        map[i].NumberOfPages = (rows[i].limit - rows[i].start) >> 12;
        map[i].Type = rows[i].type;
        map[i].Attribute = rows[i].attr;
    }
    assert(!prepare_linux_place(map, count, pointer, &kib));
    assert(snapshot.checksum == crc && !snapshot.different && !snapshot.mask);
    assert(snapshot.count == count && snapshot.ordered == count);
    assert(snapshot.first == (count == 97 ? 97 : 88) && snapshot.last == (count == 101 ? 101 : 88));
    assert(snapshot.kernel == kernel && snapshot.map_address == pointer);
    assert(snapshot.aligned == (count == 97 ? 0x19ae00000ULL : 0x19adf0000ULL));
    assert(snapshot.copy == (count == 97 ? 0 : kernel));
    assert(prepare_linux_place(NULL, count, pointer, &kib) && !snapshot.count);
    assert(prepare_linux_place(map, count, pointer + 1, &kib));
    assert(prepare_linux_place(map, count, pointer + 4096, &kib));
    assert(prepare_linux_place(map, count-1, pointer, &kib));
    kib.prefix_efi = 4;
    assert(prepare_linux_place(map, count, pointer, &kib));
    kib.prefix_efi = 0;
    EFI_MEMORY_DESCRIPTOR save = map[0];
    map[0] = map[1];
    assert(prepare_linux_place(map, count, pointer, &kib));
    map[0] = save;
    map[0].NumberOfPages = UINT64_MAX;
    assert(prepare_linux_place(map, count, pointer, &kib));
    map[0] = save;
    map[0].NumberOfPages--;
    assert(!prepare_linux_place(map, count, pointer, &kib));
    assert(snapshot.different == 1 && snapshot.ordered == count-1 && snapshot.mask == (1u << save.Type));
    assert(snapshot.checksum != crc);
    map[0] = map[1];
    map[1] = save;
    assert(!prepare_linux_place(map, count, pointer, &kib));
    assert(!snapshot.different && !snapshot.mask && snapshot.ordered == count-2 && snapshot.checksum != crc);
    for (unsigned i = 0; i < count; ++i)
        if (map[i].Type == EfiLoaderCode) {
            map[i].NumberOfPages--;
            assert(prepare_linux_place(map, count, pointer, &kib));
            map[i].NumberOfPages++;
        }
}

static int read_iomem(const char *text)
{
    FILE *f = fmemopen((void *)text, strlen(text), "r");
    assert(f);
    int rc = iomem(f, 0x1a3a00000ULL);
    fclose(f);
    return rc;
}

static void flags(void)
{
    struct totals t = {0};
    struct placement p = {.kernel = 0x1a3a00000ULL, .pe = 0x19adef000ULL};
    assert(!page(&t, &p, RAM_BASE, BIT64(KPF_NOPAGE), 0));
    assert(!page(&t, &p, RAM_BASE, BIT64(32), 9));
    assert(page(&t, &p, RAM_BASE, 0, 5));
    assert(page(&t, &p, RAM_BASE, BIT64(KPF_NOPAGE), 7));
    assert(page(&t, &p, RAM_BASE, BIT64(KPF_OFFLINE), 7));
    assert(!page(&t, &p, SPLIT - 4096, 0, 7));
    assert(!page(&t, &p, SPLIT, 0, 7));
    assert(!page(&t, &p, p.pe, 0, 1));
    assert(page(&t, &p, p.kernel, 0, 1));
    assert(page(&t, &p, p.kernel + CODE_END, BIT64(32), 1));
    assert(!page(&t, &p, p.kernel, BIT64(32), 1));
    assert(!page(&t, &p, p.kernel + CODE_END, 0, 1));
    assert(!page(&t, &p, p.kernel + DATA_START, BIT64(32), 1));
    assert(t.low == 4 && t.high == 12 && t.pe == 4 && t.gap == 4 && t.init == 4 && t.held[1] == 8);
    assert(scan(-1, &p, &t));
}

int main(void)
{
    verify(ref_first, ARRAY_SIZE(ref_first), 0x1bfffc040ULL, 0x170e826c, 0x19ae00000ULL);
    verify(ref_last, ARRAY_SIZE(ref_last), 0x1bfffa040ULL, 0x6c84cd82, 0x1a3a00000ULL);
    const char *code = "  1a3a00000-1a572ffff : Kernel code\n";
    const char *data = "  1a5a40000-1a5efffff : Kernel data\n";
    char both[512];
    snprintf(both, sizeof both, "40000000-40080000 : System RAM\n%s%s", code, data);
    assert(!read_iomem(both));
    assert(read_iomem(code) && read_iomem(data));
    snprintf(both, sizeof both, "%s%s%s", code, data, code);
    assert(read_iomem(both));
    snprintf(both, sizeof both, "%s%s", code, data);
    both[4] = '9';
    assert(read_iomem(both));
    flags();
    puts("PLACE metadata checks passed");
}
