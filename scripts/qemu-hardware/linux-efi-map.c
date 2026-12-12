/* SPDX-License-Identifier: BSD-2-Clause */
/* Read the map printed by Linux/arm64 with efi=debug. Only metadata is used. */
#include <Library/OppoMemoryPlanLib.h>
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/klog.h>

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
        /* Reconstruct just the flags used by OppoCountOsMemory. The kernel
           emits one field per flag, including blanks for flags which are off. */
        static const struct { const char *name; UINT64 bit; } flags[] = {
            {"WB", EFI_MEMORY_WB}, {"SP", EFI_MEMORY_SP}, {"NV", EFI_MEMORY_NV},
            {"RUN", EFI_MEMORY_RUNTIME}, {"", 0}, {"MR", 0}, {"CC", 0}, {"XP", 0},
            {"RP", 0}, {"WP", 0}, {"RO", 0}, {"UCE", 0}, {"WT", 0}, {"WC", 0}, {"UC", 0}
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

static int count_map(char *log, size_t length, OPPO_OS_MEMORY_TOTALS *totals,
                     unsigned long long *reserved_kib)
{
    unsigned long long size = 0, stride = 0, version = 0;
    size_t count = 0, expected = 0;
    EFI_MEMORY_DESCRIPTOR *map = NULL;
    int status = -1;
    char *lines = NULL;
    for (char *line = strtok_r(log, "\n", &lines); line; line = strtok_r(NULL, "\n", &lines)) {
        char *prefix = strstr(line, "efi: ");
        if (!prefix)
            continue;
        char *msg = trim(prefix + 5);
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
            if (!strcmp(key, "MemMap Size")) dest = &size;
            if (!strcmp(key, "MemMap Desc. Size")) dest = &stride;
            if (!strcmp(key, "MemMap Desc. Version")) dest = &version;
            if (dest && (*dest || hex_value(trim(value), dest) || !*dest))
                goto done;
        }
    }
    if (map && count == expected &&
        OppoCountOsMemory(map, count * sizeof(*map), sizeof(*map), version, totals) == EFI_SUCCESS) {
        // The validated descriptors are page-aligned, bounded and disjoint.
        UINT64 reserved = 0;
        for (size_t i = 0; i < count; ++i) {
            if (map[i].Type != EfiReservedMemoryType)
                continue;
            UINT64 end = map[i].PhysicalStart + EFI_PAGES_TO_SIZE(map[i].NumberOfPages);
            UINT64 start = MAX(map[i].PhysicalStart, OPPO_SSMR_BASE);
            end = MIN(end, OPPO_SSMR_BASE + OPPO_SSMR_SIZE);
            if (end > start)
                reserved += end - start;
        }
        *reserved_kib = reserved >> 10;
        status = 0;
    }
done:
    free(map);
    return status;
}

int read_linux_efi_kib(unsigned long long *low, unsigned long long *high,
                       unsigned long long *reserved_kib)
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
        OPPO_OS_MEMORY_TOTALS totals;
        log[length] = 0;
        status = count_map(log, length, &totals, reserved_kib);
        if (!status) {
            *low = totals.LowBytes >> 10;
            *high = totals.HighBytes >> 10;
        }
    }
    free(log);
    return status;
}
