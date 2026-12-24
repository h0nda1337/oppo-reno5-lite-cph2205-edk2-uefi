/* SPDX-License-Identifier: BSD-2-Clause */
/* Linux PID 1 for a private anonymous allocation on the synthetic QEMU board. */
#include "virt-report.h"
#include <inttypes.h>
#include <errno.h>

#ifndef __aarch64__
#error Only the AArch64 guest can run this experiment
#endif
#define KIB UINT64_C(1024)
#define MIB (1024 * KIB)
#define HINT (64 * 1024 * MIB)
#define MASK UINT64_C(0xa55af00f3cc3c33c)
#define MAX_BYTES (3584 * MIB)
static unsigned char resident[MAX_BYTES / STEP];
extern void fill_words(void *, void *, uint64_t);
extern uintptr_t check_words(void *, void *, uint64_t);

#ifdef OPPO_VIRT_PFNS
#include "virt-load-pfns.h"
#else
#define report_pfns(out, pass) 0
#endif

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

static int exercise(FILE *out)
{
    struct counters s;
    const size_t bytes = MAX_BYTES;
    memset(resident, 0xff, sizeof resident);
    if (usage(out, "BEFORE", &s) || s.total < 4000000 || s.total > 4050000 ||
        s.swap || s.cma != 65536 || s.free < (bytes + 256 * MIB) / KIB)
        return 1;
    unsigned char *base = mmap((void *)(uintptr_t)HINT, bytes, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (base == MAP_FAILED)
        return 2;
    int error = 3;
    if ((uintptr_t)base != HINT || residency(out, base, bytes, 0) || report_pfns(out, 0))
        goto cleanup;
    /* No user pages are requested from a particular physical range. */
    if (madvise(base, bytes, MADV_NOHUGEPAGE) && errno != EINVAL)
        goto cleanup;
    for (unsigned pass = 1; pass <= 2; ++pass) {
        uint64_t mask = pass == 1 ? MASK : ~MASK;
        fill_words(base, base + bytes, mask);
        if (check_words(base, base + bytes, mask)) {
            error = 4;
            goto cleanup;
        }
        fprintf(out, "PASS %u %zu\n", pass, bytes / 8);
        if (residency(out, base, bytes, pass) || report_pfns(out, pass) ||
            usage(out, pass == 1 ? "FILLED" : "VERIFIED", &s)) {
            error = 5;
            goto cleanup;
        }
    }
    error = 0;
cleanup:
    if (munmap(base, bytes))
        return 6;
    if (error)
        return error;
    if (mincore(base, bytes, resident) != -1 || errno != ENOMEM)
        return 7;
    if (report_pfns(out, 3) || usage(out, "RELEASED", &s))
        return 8;
    for (unsigned i = 1; i <= 10; ++i) {
        char label[16];
        snprintf(label, sizeof label, "AFTER%u", i);
        if (sleep(1) || usage(out, label, &s))
            return 9;
    }
    return 0;
}

int main(void)
{
    if (getpid() != 1)
        return 1;
    if (mount("proc", "/proc", "proc", FLAGS, NULL) ||
        mount("sysfs", "/sys", "sysfs", FLAGS, NULL) ||
        mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID | MS_NOEXEC, NULL) ||
        !virtual_board())
        goto stop;
#ifdef OPPO_VIRT_PFNS
    if (mount("debugfs", "/sys/kernel/debug", "debugfs", FLAGS, NULL))
        goto stop;
    /* Account for the larger report buffer before the first free count. */
    memset(output, 1, sizeof output);
#endif
    FILE *out = fmemopen(output, sizeof output, "w");
    if (!out)
        goto stop;
#ifdef OPPO_VIRT_PFNS
    if (page_info(out)) {
        fclose(out);
        goto stop;
    }
    fputs("END 0\n", out);
#endif
    fprintf(out, "LOAD %"PRIu64"\n", MAX_BYTES / KIB);
    int error = exercise(out);
    fprintf(out, "END %d\n", error);
    long len = ftell(out);
    int bad = ferror(out);
    if (!fclose(out) && !bad && len > 0 && (unsigned long)len < sizeof output &&
        !send_report((uint32_t)len))
        sleep(10);
stop:
    reboot(RB_AUTOBOOT);
    for (;;)
        pause();
}
