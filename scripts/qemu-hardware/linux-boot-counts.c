/* SPDX-License-Identifier: BSD-2-Clause */
/* Linux 6.12 ARM64, 4 KiB pages, initramfs and an active SWIOTLB pool. */
#include "linux-boot-counts.h"
#include <limits.h>
#include <string.h>

typedef unsigned long long kib_t;

struct line {
    const char *p, *end;
};

static int take(struct line *line, const char *token)
{
    size_t n = strlen(token);
    if ((size_t)(line->end - line->p) < n || memcmp(line->p, token, n))
        return 0;
    line->p += n;
    return 1;
}

static int number(struct line *line, unsigned base, kib_t *out)
{
    const char *start = line->p;
    kib_t value = 0;
    while (line->p < line->end) {
        char c = *line->p;
        unsigned digit;
        if ('0' <= c && c <= '9')
            digit = c - '0';
        else if (base == 16 && 'a' <= c && c <= 'f')
            digit = c - 'a' + 10;
        else if (base == 16 && 'A' <= c && c <= 'F')
            digit = c - 'A' + 10;
        else
            break;
        if (value > (ULLONG_MAX - digit) / base)
            return 0;
        value = value * base + digit;
        ++line->p;
    }
    if (line->p == start || line->p - start > (base == 16 ? 16 : 20))
        return 0;
    *out = value;
    return 1;
}

static void prefix(struct line *line)
{
    // The priority and timestamp are optional in a serial capture.
    struct line part = *line;
    kib_t priority, seconds;
    if (take(&part, "<") && (!number(&part, 10, &priority) || priority > 191 || !take(&part, ">")))
        return;
    if (take(&part, "[")) {
        while (take(&part, " ")) {}
        if (!number(&part, 10, &seconds) || !take(&part, "."))
            return;
        for (int i = 0; i < 6; ++i) {
            if (part.p == part.end || *part.p < '0' || *part.p > '9')
                return;
            ++part.p;
        }
        if (!take(&part, "] "))
            return;
    }
    *line = part;
}

static int memory(struct line *line, struct linux_boot_kib *result, kib_t *init)
{
    static const char *const suffix[] = {
        "K/", "K available (", "K kernel code, ", "K rwdata, ", "K rodata, ",
        "K init, ", "K bss, ", "K reserved, ", "K cma-reserved)"
    };
    kib_t fields[sizeof(suffix) / sizeof(*suffix)];
    for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); ++i)
        if (!number(line, 10, &fields[i]) || !take(line, suffix[i]))
            return -1;
    // The first field counts free pages at this instant, not MemTotal.
    result->present = fields[1];
    result->reserved = fields[7];
    result->cma = fields[8];
    *init = fields[5];
    if ((fields[0] | result->present | result->reserved | result->cma) % 4 ||
        result->present > ULLONG_MAX / 1024 || result->reserved >= result->present ||
        result->cma >= result->present - result->reserved ||
        fields[0] > result->present - result->reserved - result->cma)
        return -1;
    // Kernel section sizes are rounded down to KiB and already in reserved.
    for (unsigned i = 2; i <= 6; ++i)
        if (fields[i] > result->reserved)
            return -1;
    return 0;
}

static int pool(struct line *line, struct linux_boot_kib *result)
{
    kib_t start, end, mib;
    if (!take(line, " [mem 0x") || !number(line, 16, &start) ||
        !take(line, "-0x") || !number(line, 16, &end) ||
        !take(line, "] (") || !number(line, 10, &mib) || !take(line, "MB)") ||
        start >= end || (start | end) % 4096 || ((end - start) >> 20) != mib)
        return -1;
    // Linux prints the exclusive end here and truncates the size to MiB.
    result->swiotlb = (end - start) >> 10;
#ifdef HAVE_MATCH_REPORT
    result->swiotlb_base = start;
#endif
    return 0;
}

int parse_linux_boot_kib(const char *log, size_t length, struct linux_boot_kib *out)
{
    if (!log || !out || !length || length > INT_MAX || memchr(log, 0, length))
        return -1;
    struct linux_boot_kib result = {0};
    kib_t init = 0;
    unsigned next = 0;
    const char *limit = log + length;
    while (log < limit) {
        const char *nl = memchr(log, '\n', limit - log);
        if (!nl)
            return -1;
        struct line line = {log, nl};
        log = nl + 1;
        if (line.end != line.p && line.end[-1] == '\r')
            --line.end;
        prefix(&line);
#ifdef HAVE_MATCH_REPORT
        if (take(&line, "cma: Reserved ")) {
            // Only the single low CMA pool of this kernel is in scope.
            if (result.cma_base || !take(&line, "64 MiB at 0x") || !number(&line, 16, &result.cma_base) ||
                !result.cma_base || !(take(&line, " on node -1") || take(&line, " on node 0")) ||
                line.p != line.end)
                return -1;
            continue;
        }
#endif
        if (take(&line, "software IO TLB: mapped")) {
            if (next != 0 || pool(&line, &result))
                return -1;
        } else if (take(&line, "Memory: ")) {
            if (next != 1 || memory(&line, &result, &init))
                return -1;
        } else if (take(&line, "Freeing initrd memory: ")) {
            if (next != 2 || !number(&line, 10, &result.initrd_freed) || !take(&line, "K"))
                return -1;
        } else if (take(&line, "Freeing unused kernel memory: ")) {
            if (next != 3 || !number(&line, 10, &result.init_freed) || !take(&line, "K"))
                return -1;
        } else {
            continue;
        }
        if (line.p != line.end)
            return -1;
        ++next;
    }
    if (next != 4 || !result.initrd_freed || !result.init_freed ||
        (result.initrd_freed | result.init_freed) % 4 || result.init_freed != init ||
        result.swiotlb > result.reserved || result.init_freed > result.reserved - result.swiotlb ||
        result.initrd_freed > result.reserved - result.swiotlb - result.init_freed)
        return -1;
#ifdef HAVE_MATCH_REPORT
    if (result.cma != 65536 || result.swiotlb != 65536 || !result.cma_base || !result.swiotlb_base)
        return -1;
#endif
    *out = result;
    return 0;
}
