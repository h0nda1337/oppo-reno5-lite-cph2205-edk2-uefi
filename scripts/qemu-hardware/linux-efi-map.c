/* SPDX-License-Identifier: BSD-2-Clause */
/* Read the map printed by Linux/arm64 with efi=debug. Only metadata is used. */
#include <Library/OppoMemoryPlanLib.h>
#include <OppoRamPageLab.h>
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/klog.h>
#include "linux-efi-map.h"
#ifdef HAVE_TYPES_REPORT
#include "linux-map-types.h"
#ifdef HAVE_BANK_REPORT
#include "linux-bank.h"
#elif defined(HAVE_PLACE_REPORT)
#include "linux-place.h"
#endif
#endif
#include "linux-cma-geometry.h"

static char *trim(char *text)
{
    while (isspace((unsigned char)*text))
        ++text;
    char *end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1]))
        --end;
    *end = 0;
    return text;
}

static int hex_value(const char *text, unsigned long long *value)
{
    if (strncmp(text, "0x", 2) || !isxdigit((unsigned char)text[2]))
        return -1;
    char *end;
    errno = 0;
    *value = strtoull(text, &end, 16);
    return errno || *end ? -1 : 0;
}

static int descriptor(char *line, EFI_MEMORY_DESCRIPTOR *out)
{
    unsigned long long base, last;
    int used = 0;
    if (sscanf(line, "0x%16llx-0x%16llx [%n", &base, &last, &used) != 2 ||
        !used || base > last || last == MAX_UINT64 || (base & 4095) || ((last + 1) & 4095))
        return -1;
    char *fields = line + used;
    char *closing = strchr(fields, ']');
    if (!closing || closing[1] || !strchr(fields, '|'))
        return -1;
    *closing = 0;
    char *type = trim(strsep(&fields, "|"));
    static const char *const names[] = {
        "Reserved", "Loader Code", "Loader Data", "Boot Code", "Boot Data",
        "Runtime Code", "Runtime Data", "Conventional", "Unusable", "ACPI Reclaim",
        "ACPI Mem NVS", "MMIO", "MMIO Port", "PAL Code", "Persistent", "Unaccepted"
    };
    unsigned int index = 0;
    while (index < ARRAY_SIZE(names) && strcmp(names[index], type))
        ++index;
    if (index == ARRAY_SIZE(names))
        return -1;

    out->Type = index;
    out->PhysicalStart = base;
    out->NumberOfPages = (last - base + 1) >> 12;
    if (!strncmp(fields, "attr=", 5)) {
        unsigned long long bits;
        if (hex_value(fields + 5, &bits))
            return -1;
        out->Attribute = bits;
    } else {
        /* Reconstruct all flags printed by efi=debug. Blanks are inactive. */
        static const struct { const char *name; UINT64 bit; } flags[] = {
            {"WB", EFI_MEMORY_WB}, {"SP", EFI_MEMORY_SP}, {"NV", EFI_MEMORY_NV},
            {"RUN", EFI_MEMORY_RUNTIME}, {"", 0}, {"MR", EFI_MEMORY_MORE_RELIABLE},
            {"CC", EFI_MEMORY_CPU_CRYPTO}, {"XP", EFI_MEMORY_XP}, {"RP", EFI_MEMORY_RP},
            {"WP", EFI_MEMORY_WP}, {"RO", EFI_MEMORY_RO}, {"UCE", EFI_MEMORY_UCE},
            {"WT", EFI_MEMORY_WT}, {"WC", EFI_MEMORY_WC}, {"UC", EFI_MEMORY_UC}
        };
        char *field;
        while ((field = strsep(&fields, "|")) != NULL) {
            field = trim(field);
            size_t index = 0;
            while (index < ARRAY_SIZE(flags) && strcmp(field, flags[index].name))
                ++index;
            if (index == ARRAY_SIZE(flags))
                return -1;
            out->Attribute |= flags[index].bit;
        }
    }
    return 0;
}

static int count_map(char *log, size_t length, struct linux_efi_kib *report)
{
    unsigned long long size = 0, stride = 0, version = 0;
#ifdef HAVE_AUDIT_REPORT
    unsigned long long address = 0, rsdp = 0;
#endif
    size_t count = 0, expected = 0;
    EFI_MEMORY_DESCRIPTOR *map = NULL;
    int status = -1;
    char *lines = NULL;
    for (char *line = strtok_r(log, "\n", &lines); line; line = strtok_r(NULL, "\n", &lines)) {
        char *prefix = strstr(line, "efi: ");
        if (!prefix)
            continue;
        char *msg = trim(prefix + 5);
#ifdef HAVE_AUDIT_REPORT
        if (!strncmp(msg, "ACPI 2.0=", 9)) {
            char *first = msg + 9;
            first[strcspn(first, " \t")] = 0;
            if (rsdp || hex_value(first, &rsdp) || !rsdp) goto done;
            continue;
        }
#endif
        if (!strcmp(msg, "Processing EFI memory map:")) {
            if (map || version != 1 || stride < sizeof(*map) || (stride & 7) ||
                !size || size % stride || size / stride > length / 32)
                goto done;
            expected = size / stride;
            map = calloc(expected, sizeof(*map));
            if (!map)
                goto done;
        } else if (map && !strncmp(msg, "0x", 2)) {
            if (count >= expected || descriptor(msg, &map[count]))
                goto done;
            ++count;
        } else if (!map && !strncmp(msg, "MemMap ", 7)) {
            char *value = strchr(msg, ':');
            if (!value)
                goto done;
            *value++ = 0;
            char *key = trim(msg);
            unsigned long long *dest = NULL;
#ifdef HAVE_AUDIT_REPORT
            if (!strcmp(key, "MemMap Address")) dest = &address;
#endif
            if (!strcmp(key, "MemMap Size")) dest = &size;
            if (!strcmp(key, "MemMap Desc. Size")) dest = &stride;
            if (!strcmp(key, "MemMap Desc. Version")) dest = &version;
            if (dest && (*dest || hex_value(trim(value), dest) || !*dest))
                goto done;
        }
    }
    OPPO_OS_MEMORY_TOTALS totals;
    if (map && count == expected &&
        OppoCountOsMemory(map, count * sizeof(*map), sizeof(*map), version, &totals) == EFI_SUCCESS) {
        // The validated descriptors are page-aligned, bounded and disjoint.
        UINT64 reserved = 0, tail_bytes = 0, sspm_fixed = 0, sspm_band = 0;
        UINT64 prefix_bytes = 0, split_bytes = 0, gap = 0, held = 0;
#ifdef HAVE_PREFIX_REPORT
        UINT64 fences = 0;
#endif
#ifdef HAVE_EDGE_REPORT
        UINT64 edge_low = 0, edge_high = 0, edge_acpi = 0, dramc = 0;
        unsigned int dramc_type = 0;
#ifdef HAVE_SLOT_REPORT
        UINT64 slot = 0, withheld = 0, guards = 0;
#endif
#endif
        UINT64 rank = 0, rank_held = 0, other = 0, flags = 0;
        unsigned int type = 0, descriptors = 0;
        for (size_t i = 0; i < count; ++i) {
            UINT64 start = map[i].PhysicalStart;
            UINT64 end = start + EFI_PAGES_TO_SIZE(map[i].NumberOfPages);
            UINT64 high_part = overlap(start, end, OPPO_HIGH_GAP_BASE, OPPO_SSMR_BASE);
            UINT64 rank_part = overlap(start, end, OPPO_RANK_WINDOW_BASE, OPPO_RANK_WINDOW_END);
#ifdef HAVE_PREFIX_REPORT
            // Native gaps must be absent. AAVMF simulates them using non-runtime
            // reserved memory, so report coverage and reject any other type.
            for (UINTN j = 0; j < 32; ++j) {
                UINT64 b = 0xa0000000ULL + j * SIZE_16MB;
                UINT64 part = overlap(start, end, b, b + (j < 30 ? SIZE_64KB : 6 * SIZE_1MB));
                if (part && (map[i].Type != EfiReservedMemoryType || (map[i].Attribute & EFI_MEMORY_RUNTIME)))
                    goto done;
                fences += part;
            }
#endif
#ifdef HAVE_EDGE_REPORT
#ifdef HAVE_SLOT_REPORT
            guards += overlap(start, end, OPPO_SLOT_GUARD1_BASE, OPPO_SLOT_GUARD1_END);
            guards += overlap(start, end, OPPO_SLOT_GUARD2_BASE, OPPO_SLOT_GUARD2_END);
#endif
            // The physical board must retain the final page as Reserved.
            // AAVMF uses Unusable for exact 4 KiB granularity. Expose the
            // original type so the two reports cannot be interchanged.
            UINT64 last = overlap(start, end, OPPO_DRAMC_RK1_BASE, OPPO_DRAMC_RK1_BASE + EFI_PAGE_SIZE);
            if (last) {
                if ((map[i].Type != EfiReservedMemoryType && map[i].Type != EfiUnusableMemory) ||
                    (map[i].Attribute & (EFI_MEMORY_RUNTIME | EFI_MEMORY_SP | EFI_MEMORY_NV)))
                    goto done;
                dramc_type = map[i].Type;
                dramc += last;
            }
#endif
            // The band should have no descriptors at all on the board, even
            // Reserved or MMIO. Only non-runtime Reserved counts as withheld.
            sspm_band += overlap(start, end, OPPO_SSPM_BAND_BASE, OPPO_SSPM_BAND_BASE + OPPO_SSPM_BAND_SIZE);
            if (map[i].Type == EfiReservedMemoryType && !(map[i].Attribute & EFI_MEMORY_RUNTIME)) {
                reserved += overlap(start, end, OPPO_SSMR_BASE, OPPO_SSMR_BASE + OPPO_SSMR_SIZE);
                held += high_part;
                rank_held += rank_part;
                sspm_fixed += overlap(start, end, OPPO_SSPM_FIXED_BASE, OPPO_SSPM_FIXED_BASE + OPPO_SSPM_FIXED_SIZE);
                continue;
            }
            // Descriptor coverage alone includes runtime, MMIO and unusable
            // memory. Apply the handoff's exact type and attribute filters.
            OPPO_OS_MEMORY_TOTALS entry;
            if (OppoCountOsMemory(&map[i], sizeof(*map), sizeof(*map), version, &entry) != EFI_SUCCESS)
                goto done;
#ifdef HAVE_EDGE_REPORT
            UINT64 lo = overlap(start, end, OPPO_EDGE_LOW_BASE, OPPO_EDGE_LOW_BASE + OPPO_EDGE_LOW_SIZE);
            UINT64 hi = overlap(start, end, OPPO_EDGE_HIGH_BASE, OPPO_DRAMC_RK1_BASE);
#ifdef HAVE_SLOT_REPORT
            UINT64 sample = overlap(start, end, OPPO_SLOT_BASE, OPPO_SLOT_END);
            if (sample) {
                if (entry.LowBytes)
                    slot += sample;
                else if (map[i].Type == EfiUnusableMemory &&
                         !(map[i].Attribute & (EFI_MEMORY_RUNTIME | EFI_MEMORY_SP | EFI_MEMORY_NV)))
                    withheld += sample; // Only the negative AAVMF controls.
                else
                    goto done;
            }
#endif
            if (entry.LowBytes) edge_low += lo;
            if (entry.HighBytes) edge_high += hi;
            // Account for the EFI stub's ACPI reclaim pages if they migrate
            // to the new highest allocation. Preserve the separate GAP row.
            if (map[i].Type == EfiACPIReclaimMemory && map[i].Attribute == (EFI_MEMORY_UC | EFI_MEMORY_WB))
                edge_acpi += hi;
#endif
            if (entry.HighBytes) {
                gap += high_part;
            } else if (high_part) {
                // Represent a mixed set explicitly, never infer a type for an
                // absent page. Report the union of flags if it is heterogeneous.
                if (!descriptors)
                    type = map[i].Type;
                else if (type != map[i].Type || flags != map[i].Attribute)
                    type = 255;
                ++descriptors;
                flags |= map[i].Attribute;
                other += high_part;
            }
            if (!entry.LowBytes)
                continue;
            rank += rank_part;
            for (UINTN j = 0; j < OPPO_RAM_TAIL_COUNT; ++j) {
                OPPO_MEMORY_RANGE tail = OppoRamTail(j);
                tail_bytes += overlap(start, end, tail.Base, tail.Base + tail.Length);
                // The historical connectivity and Wi-Fi prefixes are never candidates.
                if (j < 30)
                    prefix_bytes += overlap(start, end, tail.Base - 6 * SIZE_1MB + SIZE_64KB, tail.Base);
            }
            for (UINTN j = 0; j < OPPO_SSPM_PIECE_COUNT; ++j) {
                OPPO_MEMORY_RANGE piece = OppoSspmPiece(j);
                split_bytes += overlap(start, end, piece.Base, piece.Base + piece.Length);
            }
        }
        struct linux_efi_kib result = {.low = totals.LowBytes >> 10, .high = totals.HighBytes >> 10,
                                       .ssmr_reserved = reserved >> 10, .tail_efi = tail_bytes >> 10,
                                       .prefix_efi = prefix_bytes >> 10, .split_efi = split_bytes >> 10,
                                       .high_gap = gap >> 10, .high_held = held >> 10,
                                       .rank_efi = rank >> 10, .rank_held = rank_held >> 10,
                                       .high_type = type, .high_count = descriptors,
                                       .high_flags = flags, .high_other = other >> 10,
                                       .sspm_fixed = sspm_fixed >> 10, .sspm_band = sspm_band >> 10};
#ifdef HAVE_PREFIX_REPORT
        result.fence_coverage = fences >> 10;
#endif
#ifdef HAVE_EDGE_REPORT
        if (dramc != EFI_PAGE_SIZE) goto done;
#ifdef HAVE_SLOT_REPORT
        if (slot + withheld != OPPO_SLOT_SIZE || (dramc_type == EfiReservedMemoryType && (withheld || guards)))
            goto done;
        result.slot = slot >> 10;
#endif
        result.dramc_type = dramc_type;
        result.edge_low = edge_low >> 10;
        result.edge_high = edge_high >> 10;
        result.edge_acpi = edge_acpi >> 10;
#endif
        project_candidates(map, count, &result);
#ifdef HAVE_TYPES_REPORT
        if (count_linux_types(map, count, &totals, &result))
            goto done;
#endif
#ifdef HAVE_AUDIT_REPORT
        result.audit = report->audit;
        if (stride != 48 || compare_linux_audit(map, count, rsdp, address, size, &result))
            goto done;
#ifdef HAVE_BANK_REPORT
        if (prepare_linux_banks(map, count, &result))
            goto done;
#elif defined(HAVE_PLACE_REPORT)
        if (prepare_linux_place(map, count, address, &result))
            goto done;
#endif
#endif
        *report = result;
        status = 0;
    }
done:
    free(map);
    return status;
}

int read_linux_efi_kib(struct linux_efi_kib *report)
{
    /* Commands 10 and 3 report the ring buffer size and take a non-consuming snapshot. */
    int capacity = klogctl(10, NULL, 0);
    if (capacity <= 0)
        return -1;
    char *log = malloc((size_t)capacity + 1);
    if (!log)
        return -1;
    int length = klogctl(3, log, capacity);
    int status = -1;
    if (length > 0) {
        log[length] = 0;
#ifdef HAVE_RAM_ACCOUNTING
        // count_map tokenizes the buffer. Read the immutable printk records first.
        struct linux_boot_kib boot;
        if (parse_linux_boot_kib(log, length, &boot)) {
            status = LINUX_BOOT_LOG_ERROR;
        } else if (!count_map(log, length, report)) {
            report->boot = boot;
            status = 0;
        }
#else
        status = count_map(log, length, report);
#endif
    }
    free(log);
    return status;
}
