/* SPDX-License-Identifier: BSD-2-Clause */
/* Synthetic AArch64 PID 1 allocation, free-list checks and labeled test loops. */
#ifndef OPPO_VIRT_LOAD_STATE_H
#define OPPO_VIRT_LOAD_STATE_H
#include <errno.h>
#include <inttypes.h>
#include "virt-report.h"

#define KIB UINT64_C(1024)
#define MIB (1024 * KIB)
#define HINT (64 * 1024 * MIB)
#define MASK UINT64_C(0xa55af00f3cc3c33c)
#define MAX_BYTES (3584 * MIB)
static unsigned char resident[MAX_BYTES / STEP];
extern void fill_words(void *, void *, uint64_t);
extern uintptr_t check_words(void *, void *, uint64_t);

struct counters {
    uint64_t total, free, available, anon, tables, swap, cma, idle;
};

/* Independent views of free pages. Read them close together, never
 * assuming that procfs provides a single atomic multi-file snapshot. */
static int freelists(FILE *out)
{
    char line[320];
    FILE *f = fopen("/proc/zoneinfo", "r");
    if (!f)
        return -1;
    unsigned sets = 0, online = 0;
    uint64_t pages = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned value;
        if (sscanf(line, " cpu: %u", &value) == 1) {
            if (value)
                goto bad;
            ++online;
        } else if (sscanf(line, " count: %u", &value) == 1) {
            pages += value;
            ++sets;
        }
    }
    if (ferror(f) || !sets || sets != online)
        goto bad;
    if (fclose(f))
        return -1;
    f = fopen("/proc/buddyinfo", "r");
    if (!f)
        return -1;
    unsigned zones = 0;
    uint64_t buddies = 0;
    while (fgets(line, sizeof line, f)) {
        int pos = 0;
        char zone[32];
        if (sscanf(line, "Node 0, zone %31s %n", zone, &pos) != 1 || !pos)
            goto bad;
        char *next = line + pos;
        unsigned order = 0;
        while (*next) {
            char *end;
            unsigned long count = strtoul(next, &end, 10);
            if (next == end || order > 20 || count > (1u << 21))
                goto bad;
            buddies += (uint64_t)count << order;
            ++order;
            next = end + strspn(end, " \n\t");
        }
        if (order != 11)
            goto bad;
        ++zones;
    }
    if (ferror(f) || zones != sets)
        goto bad;
    if (fclose(f))
        return -1;
    fprintf(out, " %"PRIu64" %"PRIu64, pages * 4, buddies * 4);
    return 0;
bad:
    fclose(f);
    return -1;
}

static int usage(FILE *out, const char *stage, struct counters *s)
{
    const char *names[] = {"MemTotal:", "MemFree:", "MemAvailable:", "AnonPages:",
                           "PageTables:", "SwapTotal:", "CmaTotal:", "CmaFree:"};
    uint64_t *values[] = {&s->total, &s->free, &s->available, &s->anon, &s->tables, &s->swap, &s->cma, &s->idle};
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f)
        return -1;
    unsigned seen = 0;
    char line[200], key[64], unit[16];
    uint64_t value;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "%63s %"SCNu64" %15s", key, &value, unit) != 3)
            continue;
        for (unsigned i = 0; i < 8; ++i) {
            if (!strcmp(key, names[i])) {
                if ((seen & (1U << i)) || strcmp(unit, "kB")) {
                    fclose(f);
                    return -1;
                }
                seen |= 1U << i;
                *values[i] = value;
            }
        }
    }
    int fail = ferror(f) || seen != 255;
    if (fclose(f) || fail)
        return -1;
    fprintf(out, "%s", stage);
    for (unsigned i = 0; i < 8; ++i)
        fprintf(out, " %"PRIu64, *values[i]);
    if (freelists(out)) return -1;
    fputc('\n', out);
    return 0;
}

static int residency(FILE *out, unsigned char *base, size_t size, unsigned pass)
{
    if (mincore(base, size, resident))
        return -1;
    size_t count = 0;
    for (size_t i = 0; i < size / STEP; ++i)
        count += resident[i] & 1;
    fprintf(out, "MINCORE %u %zu\n", pass, count);
    return count == (pass ? size / STEP : 0) ? 0 : -1;
}

#endif
