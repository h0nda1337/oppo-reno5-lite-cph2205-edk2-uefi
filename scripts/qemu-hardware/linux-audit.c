/* SPDX-License-Identifier: BSD-2-Clause */
/* Linux-side comparison with a five-stage BDS receipt. Addresses are
   numbers from the command line and kernel log only. No physical reads. */
#include "linux-map-types.h"
#include <string.h>

static int number(const char *s, size_t n, unsigned int radix, unsigned int *out)
{
    if (!n || n > 8)
        return -1;
    unsigned int value = 0;
    for (size_t i = 0; i < n; ++i) {
        unsigned int digit;
        if (s[i] >= '0' && s[i] <= '9') digit = s[i] - '0';
        else if (s[i] >= 'A' && s[i] <= 'F') digit = s[i] - 'A' + 10;
        else if (s[i] >= 'a' && s[i] <= 'f') digit = s[i] - 'a' + 10;
        else return -1;
        if (digit >= radix) return -1;
        value = value * radix + digit;
    }
    *out = value;
    return 0;
}

int parse_linux_audit(int argc, char **argv, struct linux_audit *receipt)
{
    if (argc != 10 || strcmp(argv[1], "ram-audit")) return -1;
    struct linux_audit r = {0};
    unsigned int acpi;
    unsigned int *fields[] = {&r.resources, &r.allocations, &r.gcd, &r.probes, &r.before, &r.final, &acpi};
    for (size_t i = 0; i < ARRAY_SIZE(fields); ++i) {
        const char *s = argv[i + 2];
        if (number(s, strlen(s), 10, fields[i]) || !*fields[i]) return -1;
    }
    if (r.resources > 96 || r.allocations > 112 || r.gcd > 4096 || r.probes != 3145728 ||
        (r.before | r.final) % 4 || r.before > 4222948 - 413460 || r.final > 4222948 ||
        acpi < 0x100000 || acpi >= 0x1c0000) return -1;
    r.rsdp = (UINT64)acpi << 12;
    // One token contains the exact sequence of runtime code and data
    // descriptors in 64 KiB units. The order of the kernel log is immaterial.
    const char *token = argv[9];
    size_t len = strlen(token);
    if (!len || len % 11 || len / 11 > ARRAY_SIZE(r.runtime)) return -1;
    unsigned int seen = 0;
    for (; len; token += 11, len -= 11) {
        unsigned int base, size, type;
        if (number(token, 5, 16, &base) || number(token + 5, 5, 16, &size) ||
            number(token + 10, 1, 10, &type) || (type != 5 && type != 6) ||
            base < 0x10000 || !size || base + size > 0x1c000) return -1;
        UINT64 start = (UINT64)base << 16, end = (UINT64)(base + size) << 16;
        if (start <= r.rsdp && r.rsdp < end) return -1;
        for (unsigned int i = 0; i < r.count; ++i)
            if (r.runtime[i].base < end && start < r.runtime[i].base + r.runtime[i].bytes) return -1;
        r.runtime[r.count].base = start;
        r.runtime[r.count].bytes = end - start;
        r.runtime[r.count++].type = type;
        seen |= 1U << type;
    }
    if (seen != ((1U << 5) | (1U << 6))) return -1;
    *receipt = r;
    return 0;
}

/* Input descriptors have already passed the disjointness, bounds and SLOT
   partition checks. Accept either splitting or merging compatible records. */
static int contains(const EFI_MEMORY_DESCRIPTOR *map, UINTN count, UINT64 base,
                    UINT64 bytes, UINT32 type)
{
    UINT64 matched = 0;
    for (UINTN i = 0; i < count; ++i) {
        if (map[i].Type != type) continue;
        UINT64 lo = MAX(map[i].PhysicalStart, base);
        UINT64 hi = MIN(map[i].PhysicalStart + EFI_PAGES_TO_SIZE(map[i].NumberOfPages), base + bytes);
        if (lo < hi) matched += hi - lo;
    }
    return matched == bytes;
}

int compare_linux_audit(const EFI_MEMORY_DESCRIPTOR *map, UINTN count, UINT64 rsdp,
                        UINT64 address, UINT64 size, struct linux_efi_kib *result)
{
    struct linux_audit *r = &result->audit;
    const struct linux_map_types *t = &result->types;
    if (t->flags || t->extra_low || t->extra_high || t->missing || t->loss_low ||
        t->reserved || t->nvs || t->other || t->dtb != 236 || t->ramdisk != 4 ||
        t->fixed != 137420 || t->wb != 4360368 || rsdp != r->rsdp ||
        size != count * 48 || !size || size > 65536 || address < OPPO_EDGE_HIGH_BASE ||
        address >= OPPO_DRAMC_RK1_BASE || size > OPPO_DRAMC_RK1_BASE - address) return -1;
    UINT64 base = address & ~4095ULL, end = (address + size + 4095) & ~4095ULL;
    if (end - base != 8192 || (base <= rsdp && rsdp < end) ||
        !contains(map, count, rsdp, 4096, EfiACPIReclaimMemory) ||
        !contains(map, count, base, end - base, EfiACPIReclaimMemory) ||
        t->acpi != 12 || result->edge_acpi != 8) return -1;
    UINT64 rt = 0;
    for (UINTN i = 0; i < r->count; ++i) {
        if (!contains(map, count, r->runtime[i].base, r->runtime[i].bytes, r->runtime[i].type)) return -1;
        rt += r->runtime[i].bytes >> 10;
    }
    if (rt != t->rt_code + t->rt_data || t->loss_high != rt + t->acpi) return -1;
    for (UINTN i = 0; i < count; ++i) {
        const EFI_MEMORY_DESCRIPTOR *d = map + i;
        int runtime = d->Type == EfiRuntimeServicesCode || d->Type == EfiRuntimeServicesData;
        UINT64 expected = d->PhysicalStart >= OPPO_SSMR_BASE &&
                          d->PhysicalStart < OPPO_SSMR_BASE + OPPO_SSMR_SIZE ? 0 : 9;
        if (runtime) expected |= EFI_MEMORY_RUNTIME;
        if (d->Attribute != expected || d->PhysicalStart < 0x40000000ULL ||
            d->PhysicalStart + EFI_PAGES_TO_SIZE(d->NumberOfPages) > 0x1c0000000ULL) return -1;
    }
    r->map_kib = (end - base) >> 10;
    return 0;
}
