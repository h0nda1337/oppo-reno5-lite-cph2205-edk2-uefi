/* SPDX-License-Identifier: BSD-2-Clause */
/* Host and AArch64 unit tests. Only synthetic EFI rows and synthetic PFNs. */
#define GRAIN_TEST
#include "qemu-hardware/linux-grain.c"
#include <OppoGrainLab.h>
#include <assert.h>

static void handoff(void)
{
    OPPO_BOOT_HANDOFF h = {0};
    OPPO_EARLY_MEMORY_PLAN p = {0};
    for (uint64_t g = 0; g < 16; g++) {
        assert(OppoGrainCpu((g << 24) | UINT64_C(0xfffffffff0ffffff)) == (g <= 7));
    }
    h.ReservedCount = 3;
    p.ProtectedCount = 4;
    p.ProtectedType[3] = EfiBootServicesCode;
    h.Reserved[0] = (OPPO_MEMORY_RANGE){0x51c00000, 127};
    h.Reserved[1] = (OPPO_MEMORY_RANGE){0x57300000, 241386};
    for (int i = 0; i < 2; i++) {
        h.ReservedFlags[i] = OPPO_RESERVATION_BOOT_DATA;
        p.Protected[i] = h.Reserved[i];
        p.Protected[i].Length = (h.Reserved[i].Length + 4095) & ~4095ULL;
        p.ProtectedWriteBack[i] = TRUE;
        p.ProtectedType[i] = EfiBootServicesData;
    }
    assert(OppoGrainBootData(&h, &p));
    assert(!OppoGrainBootData(NULL, &p) && !OppoGrainBootData(&h, NULL));
    for (int i = 0; i < 2; ++i) {
        OPPO_BOOT_HANDOFF wrong = h;
        OPPO_EARLY_MEMORY_PLAN moved = p;
        wrong.Reserved[i].Length = p.Protected[i].Length - EFI_PAGE_SIZE;
        assert(!OppoGrainBootData(&wrong, &p));
        wrong.Reserved[i].Length += EFI_PAGE_SIZE + 1;
        assert(!OppoGrainBootData(&wrong, &p));
        moved.Protected[i].Length = (p.Protected[i].Length + STEP - 1) & ~(STEP - 1);
        assert(!OppoGrainBootData(&h, &moved));
        moved = p;
        moved.ProtectedWriteBack[i] = FALSE;
        assert(!OppoGrainBootData(&h, &moved));
    }
    p.Protected[0] = p.Protected[1];
    h.Reserved[0] = h.Reserved[1];
    assert(!OppoGrainBootData(&h, &p));
}

static EFI_MEMORY_DESCRIPTOR map[] = {
#include "grain-test.inc"
};
static uint16_t usable[COUNT];

static void check_map(void)
{
    EFI_MEMORY_DESCRIPTOR saved[ARRAY_SIZE(map)];
    memcpy(saved, map, sizeof map);
    assert(OppoValidateGrainMap(map, sizeof map, sizeof *map, 1) == EFI_SUCCESS);
    assert(OppoValidateGrainMap(map, sizeof map - 1, sizeof *map, 1) != EFI_SUCCESS);
    assert(OppoValidateGrainMap(map, sizeof map, sizeof *map, 2) != EFI_SUCCESS);
    for (unsigned i = 0; i < ARRAY_SIZE(map); ++i) {
        map[i].Attribute ^= EFI_MEMORY_WB;
        assert(OppoValidateGrainMap(map, sizeof map, sizeof *map, 1) != EFI_SUCCESS);
        map[i] = saved[i];
        map[i].NumberOfPages--;
        assert(OppoValidateGrainMap(map, sizeof map, sizeof *map, 1) != EFI_SUCCESS);
        map[i] = saved[i];
        if (map[i].Type == EfiReservedMemoryType && !map[i].Attribute) {
            map[i].Type = EfiBootServicesData;
            map[i].Attribute = 9;
            assert(OppoValidateGrainMap(map, sizeof map, sizeof *map, 1) != EFI_SUCCESS);
        } else if (map[i].Type == EfiConventionalMemory) {
            map[i].PhysicalStart = 0x80000000;
            assert(OppoValidateGrainMap(map, sizeof map, sizeof *map, 1) != EFI_SUCCESS);
        }
        map[i] = saved[i];
    }
    // Before the stub's ACPI allocation all payload ranges are conventional.
    for (unsigned i = 0; i < ARRAY_SIZE(map); ++i)
        if (map[i].Type == EfiACPIReclaimMemory) map[i].Type = EfiConventionalMemory;
    assert(!OppoCheckLinuxGrainMap(map, sizeof map, sizeof *map, 1, FALSE));
    assert(OppoCheckLinuxGrainMap(map, sizeof map, sizeof *map, 1, TRUE) != EFI_SUCCESS);
    memcpy(map, saved, sizeof map);
}

static char *logs(void)
{
    static const char *const names[] = {"Reserved", "", "", "", "", "Runtime Code",
                                        "Runtime Data", "Conventional", "", "ACPI Reclaim"};
    char *p = NULL;
    size_t n = 0;
    FILE *f = open_memstream(&p, &n);
    assert(f);
    fprintf(f, "efi: MemMap Address: 0x1bfff9040\nefi: MemMap Size: 0x%zx\n"
            "efi: MemMap Desc. Size: 0x30\nefi: MemMap Desc. Version: 0x1\n"
            "efi: Processing EFI memory map:\n", ARRAY_SIZE(map)*48UL);
    for (unsigned i = 0; i < ARRAY_SIZE(map); ++i) {
        EFI_MEMORY_DESCRIPTOR d = map[i];
        fprintf(f, "efi: 0x%llx-0x%llx [%s|attr=0x%llx]\n",
                (unsigned long long)d.PhysicalStart,
                (unsigned long long)(d.PhysicalStart + d.NumberOfPages*4096 - 1),
                names[d.Type], (unsigned long long)d.Attribute);
    }
    fputs("software IO TLB: mapped test (8MB)\n"
          "Memory: 4100000K/4360128K available (synthetic, 161664K reserved, 0K cma-reserved)\n"
          "Freeing initrd memory: 384K\nFreeing unused kernel memory: 1088K\n", f);
    assert(!fclose(f) && n);
    return p;
}

static int counters(struct measure *m, int wrong)
{
    char a[] = "MemTotal: 4199936 kB\nMemFree: 4186240 kB\n";
    char b[] = " present 68127\n managed 65624\n";
    if (wrong) b[0] = 'x';
    FILE *mem = fmemopen(a, strlen(a), "r"), *zone = fmemopen(b, strlen(b), "r");
    assert(mem && zone);
    int result = counts(mem, zone, m);
    fclose(mem);
    fclose(zone);
    return result;
}

static void linux_report(void)
{
    char report[512];
    struct measure m = {0}, missing = {0};
    char *p = logs();
    assert(!boot_log(p, usable, &m));
    free(p);
    p = logs();
    *strstr(p, "Freeing initrd") = 0;
    assert(boot_log(p, usable, &missing));
    free(p);
    assert(m.rt == 2112 && m.acpi == 12 && m.efi_low + m.efi_high == 4220584);
    assert(usable[(OPPO_GRAIN_RD_BASE - FIRST)/STEP] == 0);
    assert(usable[(OPPO_GRAIN_DT_BASE - FIRST)/STEP + 3] == 0);

    FILE *file = tmpfile();
    assert(file && !fseeko(file, FIRST/STEP * 8, SEEK_SET));
    unsigned need[2] = {1486464/64, 2713472/64};
    unsigned none = 524288/64, partial = COUNT;
    for (unsigned i = 0; i < COUNT; ++i) {
        int high = FIRST+i*STEP >= BOUNDARY;
        uint64_t v = PAGES_RESERVED;
        if (usable[i] && usable[i] != UINT16_MAX) partial = i;
        if (usable[i] == UINT16_MAX && need[high]) {
            --need[high];
            v = 0;
        } else if (!usable[i] && none) {
            --none;
            v = UINT64_C(1) << KPF_NOPAGE;
        }
        assert(fwrite(&v, 8, 1, file) == 1);
    }
    assert(!need[0] && !need[1] && !none && partial < COUNT);
    assert(!page_data(file, usable, &m));
    struct measure wrong = m;
    assert(counters(&wrong, 1));
    assert(!counters(&m, 0));
    assert(!format(report, sizeof report, &m));
    assert(format(report, 16, &m));
    assert(!format(report, sizeof report, &m));
    puts(report);
    uint64_t v = 0;
    assert(!fseeko(file, (FIRST/STEP + partial) * 8, SEEK_SET));
    assert(fwrite(&v, 8, 1, file) == 1);
    struct measure altered = {0};
    assert(!page_data(file, usable, &altered) && altered.bad == 1);
    v = UINT64_C(1) << KPF_OFFLINE;
    assert(!fseeko(file, (FIRST/STEP + partial) * 8, SEEK_SET));
    assert(fwrite(&v, 8, 1, file) == 1 && page_data(file, usable, &altered));
    fclose(file);
}

int main(void)
{
    handoff();
    check_map();
    linux_report();
    return 0;
}
