/* SPDX-License-Identifier: BSD-2-Clause */
/* Intersect already validated, disjoint EFI log descriptors with the SLOT
   geometry. This diagnostic never dereferences physical addresses. */
#include "linux-map-types.h"

enum region { PLAN_LOW, PLAN_HIGH, FIXED, SSMR, DTB, RAMDISK };
static const struct interval {
    UINT64 start, end;
    enum region kind;
} regions[] = {
#include "types-layout.inc"
};

struct prefix {
    UINT64 bytes, extent;
};

static void loss(struct linux_map_types *t, const EFI_MEMORY_DESCRIPTOR *d, UINT64 kib)
{
    int runtime = d->Type == EfiRuntimeServicesCode || d->Type == EfiRuntimeServicesData;
    if (runtime != !!(d->Attribute & EFI_MEMORY_RUNTIME) ||
        (d->Attribute & (EFI_MEMORY_NV | EFI_MEMORY_SP)))
        t->flags |= BAD_TYPE;
    switch (d->Type) {
    case EfiRuntimeServicesCode: t->rt_code += kib; break;
    case EfiRuntimeServicesData: t->rt_data += kib; break;
    case EfiACPIReclaimMemory: t->acpi += kib; break;
    case EfiACPIMemoryNVS: t->nvs += kib; break;
    case EfiReservedMemoryType: t->reserved += kib; break;
    default: t->other += kib; t->flags |= BAD_TYPE; break;
    }
}

/* The caller validated the entire map with OppoCountOsMemory, including
   overflow and overlaps. A descriptor can cross several region boundaries.
   In each disjoint region coverage never exceeds the region's length. */
int count_linux_types(const EFI_MEMORY_DESCRIPTOR *map, UINTN count, const OPPO_OS_MEMORY_TOTALS *totals,
                      struct linux_efi_kib *report)
{
    const UINT64 boundary = 0x100000000ULL;
    const UINT64 first = 0x40000000ULL, last = 0x1c0000000ULL;
    struct linux_map_types t = {
        .descriptors = count, .conventional = totals->ConventionalBytes >> 10,
        .boot = totals->BootServicesBytes >> 10, .loader = totals->LoaderBytes >> 10
    };
    struct prefix fdt = {0}, rd = {0};
    UINT64 fixed = 0, ssmr = 0, usable_low = 0, usable_high = 0;
    for (UINTN j = 0; j < ARRAY_SIZE(regions); ++j) {
        const struct interval *r = &regions[j];
        UINT64 kib = (r->end - r->start) >> 10;
        if (r->kind == PLAN_LOW) t.loss_low += kib;
        if (r->kind == PLAN_HIGH) t.loss_high += kib;
        if (r->kind == FIXED) fixed += kib;
        if (r->kind == SSMR) ssmr += kib;
    }
    t.missing = t.loss_low + t.loss_high;
    for (UINTN i = 0; i < count; ++i) {
        const EFI_MEMORY_DESCRIPTOR *d = &map[i];
        UINT64 start = d->PhysicalStart, end = start + EFI_PAGES_TO_SIZE(d->NumberOfPages);
        OPPO_OS_MEMORY_TOTALS entry;
        if (OppoCountOsMemory(d, sizeof(*d), sizeof(*d), EFI_MEMORY_DESCRIPTOR_VERSION, &entry) != EFI_SUCCESS)
            return -1;
        int general = entry.LowBytes || entry.HighBytes;
        int wb = !!(d->Attribute & EFI_MEMORY_WB);
        int held = d->Type == EfiReservedMemoryType &&
                   !(d->Attribute & (EFI_MEMORY_RUNTIME | EFI_MEMORY_SP | EFI_MEMORY_NV));
        if (wb) t.wb += (end - start) >> 10;
        if ((start < first || end > last) &&
            (wb || (d->Type != EfiMemoryMappedIO && d->Type != EfiMemoryMappedIOPortSpace)))
            t.flags |= OFF_BOARD;
        UINT64 inside = start < last && end > first ? MIN(end, last) - MAX(start, first) : 0;
        for (UINTN j = 0; j < ARRAY_SIZE(regions); ++j) {
            const struct interval *r = &regions[j];
            UINT64 lo = MAX(start, r->start), hi = MIN(end, r->end);
            if (lo >= hi) continue;
            inside -= hi - lo;
            UINT64 kib = (hi - lo) >> 10;
            switch (r->kind) {
            case PLAN_LOW:
            case PLAN_HIGH:
                t.missing -= kib;
                if (!wb) t.flags |= BAD_PLAN_WB;
                if (!general) {
                    loss(&t, d, kib);
                } else if (hi <= boundary) {
                    t.loss_low -= kib;
                    usable_low += kib;
                } else {
                    t.loss_high -= kib;
                    usable_high += kib;
                }
                break;
            case FIXED:
                if (held && wb) t.fixed += kib;
                break;
            case SSMR:
                if (!held || wb || (d->Attribute & (EFI_MEMORY_WT | EFI_MEMORY_WC)))
                    t.flags |= BAD_SSMR;
                break;
            case DTB:
            case RAMDISK: {
                struct prefix *p = r->kind == DTB ? &fdt : &rd;
                if (general && d->Type == EfiBootServicesData) {
                    p->bytes += hi - lo;
                    p->extent = MAX(p->extent, hi - r->start);
                } else {
                    t.flags |= BAD_BUFFER;
                }
                break;
            }
            }
        }
        if (inside) t.flags |= UNLISTED_RAM;
    }
    if (t.fixed != fixed) t.flags |= BAD_FIXED;
    if (report->ssmr_reserved != ssmr) t.flags |= BAD_SSMR;
    // With disjoint input, sum == end - base proves an unbroken prefix,
    // including when the log order is reversed. Never count a sparse match.
    if (!fdt.bytes || fdt.bytes != fdt.extent || !rd.bytes || rd.bytes != rd.extent)
        t.flags |= BAD_BUFFER;
    t.dtb = fdt.bytes == fdt.extent ? fdt.bytes >> 10 : 0;
    t.ramdisk = rd.bytes == rd.extent ? rd.bytes >> 10 : 0;
    if (usable_low + t.dtb + t.ramdisk > report->low || usable_high > report->high)
        return -1;
    t.extra_low = report->low - usable_low - t.dtb - t.ramdisk;
    t.extra_high = report->high - usable_high;
    if (t.missing || report->slot != OPPO_SLOT_SIZE / 1024 || report->dramc_type ||
        report->rank_efi != 262144 || report->rank_held || report->tail_efi != 317440 ||
        report->high_gap != 98304 || report->high_held || report->high_other ||
        report->sspm_fixed != 1024 || report->sspm_band || report->prefix_efi || report->split_efi ||
        report->candidate_reachable || report->edge_low != 40 ||
        report->edge_high + report->edge_acpi != 16108)
        t.flags |= BAD_CONTROL;
    report->types = t;
    return 0;
}
