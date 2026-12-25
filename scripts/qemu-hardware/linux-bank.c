/* SPDX-License-Identifier: BSD-2-Clause */
/* A single PID 1 run. Page numbers index metadata only. The only test
 * buffer is an ordinary private anonymous mapping allocated by Linux. */
#include "linux-bank.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/kernel-page-flags.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define FIRST_PFN (0x40000000u >> 12)
#define PAGE_COUNT (6u * 262144u)
#define SPLIT (PAGE_COUNT / 2)
#define SAMPLE_PAGES (3584u * 256u)
#define BATCH 2048u
#define BIT64(n) (UINT64_C(1) << (n))
/* Linux 6.12 internal bit from include/linux/kernel-page-flags.h.
 * The media builder pins the exact kernel. Check the result against both
 * MemTotal and the sum of zone managed pages before accepting it. */
#define RESERVED_MASK BIT64(32)
#define PFN_MASK (RESERVED_MASK | BIT64(KPF_NOPAGE) | BIT64(KPF_OFFLINE))
#define ANON_MASK (BIT64(KPF_ANON) | BIT64(KPF_MMAP))
#define TEST_MASK (ANON_MASK | BIT64(KPF_THP) | BIT64(KPF_COMPOUND_HEAD) | BIT64(KPF_COMPOUND_TAIL))
#define MAP_PFN (BIT64(55) - 1)
#define MAP_LIVE (BIT64(63) | BIT64(56))
#define MAP_MASK (BIT64(63) | BIT64(62) | BIT64(61) | BIT64(56))
#define MIN_FREE_KIB (SAMPLE_PAGES * 4 + 256 * 1024)
#define AREA_BYTES ((size_t)SAMPLE_PAGES << 12)
/* Match the two-instruction TCG observer. This is a process virtual address,
 * never a physical target. Refuse an occupied address or a relocated result. */
#define LOAD_VA (UINT64_C(64) << 30)
#define PATTERN UINT64_C(0xa55af00f3cc3c33c)

_Static_assert(sizeof(off_t) == 8 && sizeof(uintptr_t) == 8, "64-bit offsets required");
_Static_assert(PAGE_COUNT % BATCH == 0 && SAMPLE_PAGES % BATCH == 0, "Complete batches only");

enum page_mark { DESCRIBED = 1, GENERAL = 2, AVAILABLE = 4, OWNED = 8 };
struct pair { unsigned managed, used; };
struct bank_stats {
    struct pair low, high, tails, rank, slot, gap, edges;
};
struct inventory {
    unsigned char pages[PAGE_COUNT];
    unsigned counts[10], kib[10];
    unsigned ready;
};

static struct inventory inventory;
static uint32_t assigned[SAMPLE_PAGES];
static uint64_t batch[BATCH];
extern void fill_words(void *first, void *end, uint64_t pattern);
extern uintptr_t check_words(void *first, void *end, uint64_t pattern);

static int add_descriptor(const EFI_MEMORY_DESCRIPTOR *d)
{
    unsigned type = d->Type;
    uint64_t start = d->PhysicalStart >> 12;
    if (type >= 10 || type == 8 || (d->PhysicalStart & 4095) ||
        start < FIRST_PFN || start >= FIRST_PFN + PAGE_COUNT || !d->NumberOfPages ||
        d->NumberOfPages > FIRST_PFN + PAGE_COUNT - start || inventory.counts[type] >= 255)
        return -1;
    unsigned general = (type >= 1 && type <= 4) || type == 7;
    for (unsigned i = 0; i < d->NumberOfPages; ++i) {
        unsigned char *entry = &inventory.pages[start - FIRST_PFN + i];
        if (*entry)
            return -1;
        *entry = DESCRIBED | (general ? GENERAL : 0);
    }
    ++inventory.counts[type];
    inventory.kib[type] += d->NumberOfPages * 4;
    return 0;
}

int prepare_linux_banks(const EFI_MEMORY_DESCRIPTOR *map, UINTN count,
                        const struct linux_efi_kib *kib)
{
    memset(&inventory, 0, sizeof inventory);
    if (!map || !kib || count != kib->types.descriptors || count < 85 || count > 169)
        return -1;
    for (UINTN i = 0; i < count; ++i)
        if (add_descriptor(&map[i]))
            return -1;
    const unsigned *k = inventory.kib;
    const struct linux_map_types *t = &kib->types;
    for (unsigned i = 0; i < 10; ++i)
        if (i != 8 && !inventory.counts[i])
            return -1;
    if (t->fixed != 137420 || t->rt_code != 1152 || t->rt_data != 960 || t->acpi != 12 ||
        inventory.counts[5] + inventory.counts[6] != 9 || kib->audit.map_kib != 8 ||
        kib->rank_held || kib->high_held || kib->candidate_reachable || kib->high_count || kib->high_other)
        return -1;
    if (t->flags || k[0] != t->fixed + kib->ssmr_reserved || k[1] + k[2] != t->loader ||
        k[3] + k[4] != t->boot || k[5] != t->rt_code || k[6] != t->rt_data ||
        k[7] != t->conventional || k[9] != t->acpi || t->loader + t->boot + t->conventional != 4220824 ||
        kib->low != 1486824 || kib->high != 2734000 || kib->ssmr_reserved != 409600 ||
        kib->sspm_fixed != 1024 || kib->sspm_band || kib->prefix_efi || kib->split_efi ||
        kib->dramc_type || kib->slot != 36864 || kib->tail_efi != 317440 || kib->rank_efi != 262144 ||
        kib->high_gap != 98304 || kib->edge_low != 40 || kib->edge_high != 16100 || kib->edge_acpi != 8)
        return -1;
    inventory.ready = 1;
    return 0;
}

/* A sparse hole may be NOPAGE or have reserved struct pages.
 * Only accept usable PFNs covered by general-purpose WB descriptors. */
static int page_state(unsigned index, uint64_t flags, unsigned live)
{
    if (index >= PAGE_COUNT || live > 2)
        return -1;
    unsigned char *mark = &inventory.pages[index];
    uint64_t kind = flags & PFN_MASK;
    if (kind && kind != RESERVED_MASK && kind != BIT64(KPF_NOPAGE))
        return -1;
    if (!kind && !(*mark & GENERAL))
        return -1;
    if (!live) {
        if (!kind)
            *mark |= AVAILABLE;
    } else if (!!(*mark & AVAILABLE) != !kind ||
               ((*mark & OWNED) && (flags & TEST_MASK) != ANON_MASK)) {
        return -1;
    }
    return 0;
}

static int scan_flags(int fd, unsigned live)
{
    for (unsigned at = 0; at < PAGE_COUNT; at += BATCH) {
        off_t pos = (off_t)(FIRST_PFN + at) * 8;
        if (pread(fd, batch, sizeof batch, pos) != (ssize_t)sizeof batch)
            return -1;
        for (unsigned i = 0; i < BATCH; ++i)
            if (page_state(at + i, batch[i], live))
                return -1;
    }
    return 0;
}

static void add_span(struct pair *sum, uint64_t base, uint64_t size)
{
    unsigned first = (base >> 12) - FIRST_PFN;
    unsigned end = first + (size >> 12);
    for (unsigned i = first; i < end; ++i) {
        unsigned mark = inventory.pages[i];
        if (mark & AVAILABLE)
            sum->managed += 4;
        if (mark & OWNED)
            sum->used += 4;
    }
}

static void totals(struct bank_stats *s)
{
    memset(s, 0, sizeof *s);
    add_span(&s->low, UINT64_C(0x40000000), UINT64_C(0xc0000000));
    add_span(&s->high, UINT64_C(0x100000000), UINT64_C(0xc0000000));
    add_span(&s->slot, OPPO_SLOT_BASE, OPPO_SLOT_SIZE);
    add_span(&s->rank, OPPO_RANK_WINDOW_BASE, OPPO_RANK_WINDOW_SIZE);
    add_span(&s->gap, OPPO_HIGH_GAP_BASE, OPPO_HIGH_GAP_SIZE);
    add_span(&s->edges, OPPO_EDGE_LOW_BASE, OPPO_EDGE_LOW_SIZE);
    add_span(&s->edges, OPPO_EDGE_HIGH_BASE, OPPO_EDGE_HIGH_SIZE);
    for (unsigned i = 0; i < OPPO_RAM_TAIL_COUNT; ++i) {
        OPPO_MEMORY_RANGE r = OppoRamTail(i);
        add_span(&s->tails, r.Base, r.Length);
    }
}

static unsigned sweep(const struct bank_stats *s, int used)
{
    const struct pair *areas[] = {&s->tails, &s->slot, &s->rank, &s->gap, &s->edges};
    unsigned sum = 0;
    for (unsigned i = 0; i < 5; ++i)
        sum += used ? areas[i]->used : areas[i]->managed;
    return sum;
}

static int page_owner(unsigned i, uint64_t entry, unsigned pass)
{
    if (i >= SAMPLE_PAGES || pass > 2)
        return -1;
    uint64_t pfn = entry & MAP_PFN;
    if (!pass)
        return (entry & (MAP_MASK | MAP_PFN)) ? -1 : 0;
    if ((entry & MAP_MASK) != MAP_LIVE || pfn < FIRST_PFN || pfn >= FIRST_PFN + PAGE_COUNT)
        return -1;
    unsigned index = (unsigned)pfn - FIRST_PFN;
    unsigned char *mark = &inventory.pages[index];
    if (!(*mark & AVAILABLE))
        return -1;
    if (pass == 1) {
        if (*mark & OWNED)
            return -1;
        *mark |= OWNED;
        assigned[i] = index;
    } else if (!(*mark & OWNED) || assigned[i] != index) {
        return -1;
    }
    return 0;
}

static int owners(int fd, uintptr_t start, unsigned pass)
{
    for (unsigned at = 0; at < SAMPLE_PAGES; at += BATCH) {
        off_t pos = (off_t)((start >> 12) + at) * 8;
        if (pread(fd, batch, sizeof batch, pos) != (ssize_t)sizeof batch)
            return -1;
        for (unsigned i = 0; i < BATCH; ++i)
            if (page_owner(at + i, batch[i], pass))
                return -1;
    }
    return 0;
}

struct sample { unsigned free, pcp, buddy, anon; };

/* Linux 6.12 shows the buddy lists and the CPU-local lists separately.
 * Read all three views, permitting small differences between proc snapshots. */
static int read_memory(FILE *info, unsigned total, struct sample *sample)
{
    const char *names[] = {"MemTotal:", "MemFree:", "SwapTotal:", "AnonPages:", "CmaTotal:"};
    unsigned value[5] = {0}, seen = 0;
    char line[256], key[48], units[8], tail;
    unsigned long long number;
    while (fgets(line, sizeof line, info)) {
        if (sscanf(line, "%47s", key) != 1)
            continue;
        for (unsigned i = 0; i < 5; ++i) {
            if (strcmp(key, names[i]))
                continue;
            if ((seen & (1u << i)) || sscanf(line, "%*s %llu %7s %c", &number, units, &tail) != 2 ||
                strcmp(units, "kB") || number > total || (number & 3))
                return -1;
            value[i] = (unsigned)number;
            seen |= 1u << i;
        }
    }
    if (ferror(info) || seen != 31 || value[0] != total || !value[1] || value[2] ||
        value[4] != 65536 || value[1] + value[3] > total)
        return -1;
    sample->free = value[1];
    sample->anon = value[3];
    return 0;
}

static int read_lists(FILE *zones, FILE *buddy, unsigned total, struct sample *sample)
{
    unsigned cpus = 0, lists = 0, zones_seen = 0;
    unsigned long long local = 0, blocks = 0, n;
    char line[384], extra;
    while (fgets(line, sizeof line, zones)) {
        if (sscanf(line, " cpu: %llu", &n) == 1) {
            if (n || cpus != lists)
                return -1;
            ++cpus;
        } else if (sscanf(line, " count: %llu", &n) == 1) {
            if (cpus != lists + 1 || n > PAGE_COUNT || (local += n) > PAGE_COUNT)
                return -1;
            ++lists;
        }
    }
    if (ferror(zones) || !cpus || cpus != lists)
        return -1;
    while (fgets(line, sizeof line, buddy)) {
        int pos = 0;
        if (sscanf(line, "Node 0, zone %*s %n", &pos) != 0 || !pos)
            return -1;
        char *start = line + pos;
        for (unsigned order = 0; order <= 10; ++order) {
            if (sscanf(start, "%llu %n", &n, &pos) != 1 ||
                n > (PAGE_COUNT >> order) || (blocks += n << order) > PAGE_COUNT)
                return -1;
            start += pos;
        }
        if (sscanf(start, " %c", &extra) == 1)
            return -1;
        ++zones_seen;
    }
    if (ferror(buddy) || zones_seen != lists || (local + blocks) * 4 > total)
        return -1;
    sample->pcp = local * 4;
    sample->buddy = blocks * 4;
    return 0;
}

static int nearby(unsigned a, unsigned b, unsigned limit)
{
    return (a > b ? a - b : b - a) <= limit;
}

static int sample_free(struct sample *s, unsigned total)
{
    FILE *info = fopen("/proc/meminfo", "r");
    FILE *zones = fopen("/proc/zoneinfo", "r");
    FILE *buddy = fopen("/proc/buddyinfo", "r");
    int bad = !info || !zones || !buddy || read_memory(info, total, s) ||
              read_lists(zones, buddy, total, s) || !nearby(s->free, s->buddy, 1024);
    if (info && fclose(info)) bad = 1;
    if (zones && fclose(zones)) bad = 1;
    if (buddy && fclose(buddy)) bad = 1;
    return bad ? -1 : 0;
}

static int balanced(const struct sample s[3])
{
    unsigned free0 = s[0].buddy + s[0].pcp;
    unsigned free1 = s[1].buddy + s[1].pcp;
    unsigned free2 = s[2].buddy + s[2].pcp;
    return s[0].free >= MIN_FREE_KIB && s[1].free >= 128 * 1024 &&
           nearby(s[1].anon, s[0].anon + SAMPLE_PAGES * 4, 1024) &&
           nearby(s[2].anon, s[0].anon, 1024) && nearby(free0, free2, 1024) &&
           free0 >= free1 + SAMPLE_PAGES * 4 && free0 <= free1 + SAMPLE_PAGES * 4 + 16384;
}

static int exercise(int flags, int pagemap, unsigned long long total, struct sample samples[3])
{
    struct bank_stats initial;
    if (scan_flags(flags, 0))
        return 1;
    totals(&initial);
    if (initial.low.managed + initial.high.managed != total || !initial.low.managed ||
        !initial.high.managed || initial.low.used || initial.high.used)
        return 2;
    memset(assigned, 0xff, sizeof assigned);
    if (sample_free(&samples[0], total) || samples[0].free < MIN_FREE_KIB)
        return 3;
    unsigned char *base = mmap((void *)LOAD_VA, AREA_BYTES, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (base == MAP_FAILED)
        return 4;
    uintptr_t start = (uintptr_t)base;
    int result = 5;
    if (start != LOAD_VA || owners(pagemap, start, 0) ||
        (madvise(base, AREA_BYTES, MADV_NOHUGEPAGE) && errno != EINVAL))
        goto release;
    for (unsigned pass = 1; pass <= 2; ++pass) {
        uint64_t pattern = pass == 1 ? PATTERN : ~PATTERN;
        fill_words(base, base + AREA_BYTES, pattern);
        if (check_words(base, base + AREA_BYTES, pattern)) {
            result = 6;
            goto release;
        }
        if (owners(pagemap, start, pass)) {
            result = 7;
            goto release;
        }
        if (scan_flags(flags, pass)) {
            result = 8;
            goto release;
        }
    }
    result = sample_free(&samples[1], total) ? 9 : 0;
release:
    if (munmap(base, AREA_BYTES))
        return 10;
    if (result)
        return result;
    unsigned char resident;
    if (mincore((void *)start, 4096, &resident) != -1 || errno != ENOMEM || owners(pagemap, start, 0))
        return 11;
    if (sleep(1) || sample_free(&samples[2], total) || !balanced(samples))
        return 12;
    return 0;
}

static int format_result(char *report, size_t size, const struct linux_efi_kib *kib,
                         unsigned long long total, const struct bank_stats *s, const struct sample samples[3])
{
    const unsigned *n = inventory.counts, *k = inventory.kib;
    unsigned used = s->low.used + s->high.used;
    if (used != SAMPLE_PAGES * 4 || !s->low.used || !s->high.used ||
        s->low.managed + s->high.managed != total || !sweep(s, 1) ||
        sweep(s, 1) > sweep(s, 0) || sweep(s, 0) > 730900)
        return -1;
    return snprintf(report, size,
        "LINUX BANK KIB N %llu PASS 2\n"
        "M %llu L %u H %u\n"
        "TYPES %02X%02X%02X%02X%02X%02X%02X%02X%02X\n"
        "LD %u %u BS %u %u\n"
        "PCP %u %u %u\n"
        "U %u L %u H %u\n"
        "TAIL %u %u\n"
        "RANK %u %u\n"
        "SLOT %u %u F %u\n"
        "GAP %u %u E %u %u\n"
        "FREE %u %u %u\n"
        "RESET IN 60 SECONDS",
        kib->types.descriptors, total, s->low.managed, s->high.managed,
        n[0], n[1], n[2], n[3], n[4], n[5], n[6], n[7], n[9],
        k[1], k[2], k[3], k[4], samples[0].pcp, samples[1].pcp, samples[2].pcp,
        used, s->low.used, s->high.used, s->tails.managed, s->tails.used,
        s->rank.managed, s->rank.used, s->slot.managed, s->slot.used, k[7],
        s->gap.managed, s->gap.used, s->edges.managed, s->edges.used,
        samples[0].free, samples[1].free, samples[2].free);
}

int report_linux_banks(char *report, size_t size, const struct linux_efi_kib *kib,
                       unsigned long long total)
{
    if (!inventory.ready || total < MIN_FREE_KIB || total > 4220824 || kib->boot.cma != 65536 ||
        kib->boot.swiotlb != 65536 || kib->boot.present != 4360368 || getpid() != 1)
        return -1;
    inventory.ready = 0;
    int flags = open("/proc/kpageflags", O_RDONLY | O_CLOEXEC);
    int pagemap = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
    struct sample samples[3] = {0};
    int status = flags < 0 || pagemap < 0 ? 13 : exercise(flags, pagemap, total, samples);
    if (flags >= 0)
        close(flags);
    if (pagemap >= 0)
        close(pagemap);
    if (status)
        return snprintf(report, size, "FAIL BANK %d\nRESET IN 60 SECONDS", status);
    struct bank_stats s;
    totals(&s);
    return format_result(report, size, kib, total, &s, samples);
}
