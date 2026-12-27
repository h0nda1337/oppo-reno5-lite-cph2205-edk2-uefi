/* SPDX-License-Identifier: BSD-2-Clause */
/* Decode one Linux EFI debug record for the diskless diagnostics. */
#ifndef OPPO_LINUX_EFI_RECORD_H
#define OPPO_LINUX_EFI_RECORD_H
#include <Uefi.h>
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

#endif
