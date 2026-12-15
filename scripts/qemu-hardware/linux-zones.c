/* SPDX-License-Identifier: BSD-2-Clause */
/* Read Linux 6.12 zone counters without assuming contiguous physical RAM. */
#define _POSIX_C_SOURCE 200809L
#include "linux-zones.h"
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define SEPARATORS " \t\r\n"
#define PAGE_KIB 4

static int decimal(const char *text, unsigned long long *value)
{
    if (!text || *text < '0' || *text > '9')
        return -1;
    char *end;
    errno = 0;
    *value = strtoull(text, &end, 10);
    return errno || *end ? -1 : 0;
}

static int header(char *rest, int *node, unsigned *seen)
{
    static const char *const names[] = {"DMA", "DMA32", "Normal", "HighMem", "Movable", "Device"};
    char *id = strtok_r(NULL, SEPARATORS, &rest);
    char *zone = strtok_r(NULL, SEPARATORS, &rest);
    char *name = strtok_r(NULL, SEPARATORS, &rest);
    if (!id || id[strlen(id) - 1] != ',' || !zone || strcmp(zone, "zone") ||
        !name || strtok_r(NULL, SEPARATORS, &rest))
        return -1;
    id[strlen(id) - 1] = 0;
    unsigned long long number;
    if (decimal(id, &number) || number > INT_MAX || (int)number < *node)
        return -1;
    // Linux emits nodes in order, including empty zones in each node.
    if (*node != (int)number) {
        *node = (int)number;
        *seen = 0;
    }
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        if (!strcmp(name, names[i]) && !(*seen & (1U << i))) {
            *seen |= 1U << i;
            return 0;
        }
    }
    return -1;
}

int read_linux_zones(FILE *source, struct linux_zone_kib *out)
{
    if (!source || !out)
        return -1;
    static const char *const keys[] = {"spanned", "present", "managed"};
    struct linux_zone_kib result = {0};
    int node = -1;
    unsigned seen = 0, next = 0;
    char *line = NULL;
    size_t capacity = 0;
    ssize_t length;
    unsigned long long pages[3];
    while ((length = getline(&line, &capacity, source)) >= 0) {
        if (!length || line[length - 1] != '\n' || memchr(line, 0, length))
            goto fail;
        char *rest;
        char *field = strtok_r(line, SEPARATORS, &rest);
        if (!field)
            continue;
        if (!strcmp(field, "Node")) {
            if ((node >= 0 && next != 3) || header(rest, &node, &seen))
                goto fail;
            next = 0;
            continue;
        }
        if (node < 0)
            goto fail;
        // Other statistics (free pages, CMA, per-CPU counts) are not additive.
        unsigned i = 0;
        while (i < 3 && strcmp(field, keys[i]))
            ++i;
        if (i == 3)
            continue;
        if (i != next || decimal(strtok_r(NULL, SEPARATORS, &rest), &pages[i]) ||
            strtok_r(NULL, SEPARATORS, &rest))
            goto fail;
        if (++next == 3) {
            if (pages[2] > pages[1] || pages[1] > pages[0] ||
                pages[1] > (ULLONG_MAX - result.present) / PAGE_KIB)
                goto fail;
            result.present += pages[1] * PAGE_KIB;
            result.managed += pages[2] * PAGE_KIB;
        }
    }
    if (ferror(source) || !feof(source) || next != 3)
        goto fail;
    free(line);
    *out = result;
    return 0;
fail:
    free(line);
    return -1;
}
