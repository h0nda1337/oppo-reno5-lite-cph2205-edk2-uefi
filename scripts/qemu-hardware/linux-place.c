/* SPDX-License-Identifier: BSD-2-Clause */
/* Compare EFI metadata with two synthetic references. Never dereference a
 * physical address. Only Linux's own procfs files supply page information. */
#include "linux-place.h"
#include <fcntl.h>
#include <linux/kernel-page-flags.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define RAM_BASE 0x40000000ULL
#define RAM_LIMIT 0x1c0000000ULL
#define SPLIT 0x100000000ULL
#define IMAGE 0x2500000ULL
#define CODE_END 0x1d30000ULL
#define DATA_START 0x2040000ULL
#define ALIGNMENT 0x10000ULL
#define BATCH 2048
#define BIT64(x) (1ULL << (x))
/* Internal RESERVED flag on the pinned Debian 6.12.117 build, as in BANK. */
#define PFN_MASK (BIT64(32) | BIT64(KPF_NOPAGE) | BIT64(KPF_OFFLINE))

typedef unsigned long long addr_t;
struct place_region {
    unsigned type;
    addr_t start, limit, attr;
};
#include "place-reference.inc"

struct placement {
    struct place_region rows[169];
    unsigned count, first, last, ordered, mask, different, checksum;
    addr_t pe, aligned, copy, kernel, map_address;
};
#ifdef HAVE_MATCH_REPORT
#include "linux-match.h"
#endif
struct totals {
    unsigned low, high, held[10], gap, pe, init;
#ifdef HAVE_MATCH_REPORT
    struct match_ledger ledger;
#endif
};

/* PID 1 parses one map, then reads the Linux files. */
static struct placement snapshot;
_Static_assert(sizeof(off_t) == 8 && sizeof(addr_t) == 8, "64-bit offsets required");
_Static_assert((RAM_LIMIT - RAM_BASE) % (4096 * BATCH) == 0, "whole batches only");

static int equal(const struct place_region *a, const struct place_region *b)
{
    return a->type == b->type && a->start == b->start &&
           a->limit == b->limit && a->attr == b->attr;
}

static int contains(const struct place_region *rows, unsigned count, const struct place_region *r)
{
    for (unsigned i = 0; i < count; ++i)
        if (equal(rows + i, r))
            return 1;
    return 0;
}

/* CRC-32 of the reconstructed physical descriptors. Unknown virtual fields
 * and padding are encoded as zero. This is a transcription check only. */
static unsigned checksum(const struct placement *p)
{
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0; i < p->count; ++i) {
        const struct place_region *d = p->rows + i;
        addr_t words[] = {d->type, d->start, 0, (d->limit - d->start) >> 12, d->attr, 0};
        for (unsigned w = 0; w < ARRAY_SIZE(words); ++w) {
            addr_t v = words[w];
            for (unsigned j = 0; j < 8; ++j, v >>= 8) {
                crc ^= (uint8_t)v;
                for (unsigned k = 0; k < 8; ++k)
                    crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0);
            }
        }
    }
    return ~crc;
}

static void compare(struct placement *p)
{
#ifdef HAVE_MATCH_REPORT
    const struct place_region *ref = ref_match;
    unsigned size = ARRAY_SIZE(ref_match);
#else
    const struct place_region *ref = p->copy ? ref_last : ref_first;
    unsigned size = p->copy ? ARRAY_SIZE(ref_last) : ARRAY_SIZE(ref_first);
#endif
    for (unsigned i = 0; i < p->count; ++i) {
        const struct place_region *r = p->rows + i;
#ifdef HAVE_MATCH_REPORT
        int first = contains(ref, size, r);
        int last = first;
#else
        int first = contains(ref_first, ARRAY_SIZE(ref_first), r);
        int last = contains(ref_last, ARRAY_SIZE(ref_last), r);
#endif
        p->first += first;
        p->last += last;
        if (i < size && equal(ref + i, r))
            ++p->ordered;
        if (!(p->copy ? last : first)) {
            p->mask |= 1u << r->type;
            if (!p->different)
                p->different = i + 1;
        }
    }
    for (unsigned i = 0; i < size; ++i)
        if (!contains(p->rows, p->count, ref + i))
            p->mask |= 1u << ref[i].type;
    p->checksum = checksum(p);
}

static int add(struct placement *p, const EFI_MEMORY_DESCRIPTOR *d)
{
    addr_t start = d->PhysicalStart;
    if (p->count >= ARRAY_SIZE(p->rows) || d->Type > 9 || d->Type == 8 ||
        start < RAM_BASE || start >= RAM_LIMIT || (start & 4095) ||
        !d->NumberOfPages || d->NumberOfPages > (RAM_LIMIT - start) / 4096)
        return -1;
    addr_t length = d->NumberOfPages << 12, end = start + length;
    for (unsigned i = 0; i < p->count; ++i)
        if (p->rows[i].start < end && p->rows[i].limit > start)
            return -1;
    if (d->Type == EfiLoaderCode) {
        if (d->Attribute != 9 || start < SPLIT)
            return -1;
        if (length == IMAGE + ALIGNMENT && !p->pe) {
            p->pe = start;
            p->aligned = (start + ALIGNMENT - 1) & ~(ALIGNMENT - 1);
        } else if (length == IMAGE && !(start % (2u << 20)) && !p->copy) {
            p->copy = start;
        } else {
            return -1;
        }
    }
    p->rows[p->count++] = (struct place_region){d->Type, start, end, d->Attribute};
    return 0;
}

int prepare_linux_place(const EFI_MEMORY_DESCRIPTOR *map, UINTN count, UINT64 address,
                        const struct linux_efi_kib *kib)
{
    struct placement p = {0};
    snapshot.count = 0;
    if (!map || !kib || count < 85 || count > ARRAY_SIZE(p.rows) ||
        count != kib->types.descriptors || kib->types.flags || kib->audit.map_kib != 8 ||
        kib->low != 1486824 || kib->high != 2734000 || kib->ssmr_reserved != 409600 ||
        kib->sspm_fixed != 1024 || kib->sspm_band || kib->prefix_efi || kib->split_efi ||
        kib->dramc_type || kib->slot != 36864 || kib->high_gap != 98304 ||
        kib->rank_held || kib->high_held || kib->candidate_reachable ||
        kib->high_count || kib->high_other || (address & 4095) != 64)
        return -1;
    for (UINTN i = 0; i < count; ++i) {
        if (add(&p, map + i))
            return -1;
        const struct place_region *r = &p.rows[i];
        if (r->type == EfiACPIReclaimMemory && r->start <= address &&
            address < r->limit && count * 48 <= r->limit - address)
            p.map_address = address;
    }
    if (!p.map_address || !p.pe || !!(p.aligned % (2u << 20)) != !!p.copy)
        return -1;
    p.kernel = p.copy ? p.copy : p.aligned;
    compare(&p);
    snapshot = p;
    return 0;
}

/* Check the kernel bounds via the independent "Kernel code" and
 * "Kernel data" resources. The end printed by iomem is inclusive. */
static int iomem(FILE *f, addr_t kernel)
{
    char line[512], label[32];
    unsigned seen = 0;
    while (fgets(line, sizeof line, f)) {
        if (!strchr(line, '\n'))
            return -1;
        if (!strstr(line, " : Kernel "))
            continue;
        addr_t start, last;
        int used = 0;
        if (sscanf(line, " %16llx-%16llx : Kernel %31[a-z]%n", &start, &last, label, &used) != 3 ||
            used <= 0 || strcmp(line + used, "\n"))
            return -1;
        if (!strcmp(label, "code") && !(seen & 1) &&
            start == kernel && last == kernel + CODE_END - 1)
            seen |= 1;
        else if (!strcmp(label, "data") && !(seen & 2) &&
                 start == kernel + DATA_START && last == kernel + IMAGE - 1)
            seen |= 2;
        else
            return -1;
    }
    return ferror(f) || seen != 3 ? -1 : 0;
}

static int by_address(const void *left, const void *right)
{
    const struct place_region *a = left, *b = right;
    return (a->start > b->start) - (a->start < b->start);
}

static int page(struct totals *t, const struct placement *p, addr_t addr, uint64_t flags, unsigned type)
{
    unsigned general = (type >= 1 && type <= 4) || type == 7;
    uint64_t kind = flags & PFN_MASK;
    if (kind && kind != BIT64(32) && kind != BIT64(KPF_NOPAGE))
        return -1;
    if (!general)
        return kind ? 0 : -1;
    if (kind == BIT64(KPF_NOPAGE))
        return -1;
    if (addr >= p->kernel && addr < p->kernel + IMAGE) {
        int init = addr >= p->kernel + CODE_END && addr < p->kernel + DATA_START;
        if (type != EfiLoaderCode || init != !kind)
            return -1;
        if (init)
            t->init += 4;
    }
    if (kind) {
        t->held[type] += 4;
    } else {
        if (addr < SPLIT)
            t->low += 4;
        else
            t->high += 4;
        if (addr >= 0x1a0000000ULL && addr < 0x1a6000000ULL)
            t->gap += 4;
        if (addr >= p->pe && addr < p->pe + IMAGE + ALIGNMENT)
            t->pe += 4;
    }
    return 0;
}

/* Read 8-byte flags for all 1,572,864 PFNs, including metadata for holes.
 * Only the five general EFI types can contribute to managed memory. */
static int scan(int fd, const struct placement *p, struct totals *t)
{
    struct place_region sorted[ARRAY_SIZE(p->rows)];
    uint64_t batch[BATCH];
    memcpy(sorted, p->rows, p->count * sizeof(*sorted));
    qsort(sorted, p->count, sizeof(*sorted), by_address);
    unsigned j = 0;
    for (addr_t at = RAM_BASE; at < RAM_LIMIT; at += BATCH * 4096ULL) {
        if (pread(fd, batch, sizeof batch, (off_t)((at >> 12) * 8)) != (ssize_t)sizeof batch)
            return -1;
        for (unsigned i = 0; i < BATCH; ++i) {
            addr_t addr = at + i * 4096ULL;
            while (j < p->count && addr >= sorted[j].limit)
                ++j;
            unsigned type = j < p->count && sorted[j].start <= addr ? sorted[j].type : 0;
            if (page(t, p, addr, batch[i], type))
                return -1;
#ifdef HAVE_MATCH_REPORT
            const struct place_region *r = j < p->count && sorted[j].start <= addr ? &sorted[j] : NULL;
            if (match_page(&t->ledger, addr, batch[i], r))
                return -1;
#endif
        }
    }
    return 0;
}

static int format_panel(char *report, size_t length, const struct placement *p, const struct totals *t,
                        const struct linux_efi_kib *kib, addr_t total)
{
    const unsigned *h = t->held;
    if (t->low + t->high != total || total + h[1] + h[2] + h[3] + h[4] + h[7] != kib->low + kib->high ||
        kib->boot.init_freed != t->init || t->init != (DATA_START - CODE_END) / 1024 ||
        t->pe + h[1] != (IMAGE + ALIGNMENT) / 1024 + (p->copy ? IMAGE / 1024 - t->init : 0))
        return -1;
    const struct place_region zero = {0};
    const struct place_region *d = p->different ? &p->rows[p->different - 1] : &zero;
#ifdef HAVE_MATCH_REPORT
    const struct match_ledger *m = &t->ledger;
    const struct linux_boot_kib *boot = &kib->boot;
    if (m->normal != kib->low + kib->high + m->acpi || m->nomap + m->normal != boot->present ||
        m->normal + m->managed_cma != total + m->rounded + m->partial ||
        boot->present + boot->init_freed + boot->initrd_freed != total + boot->reserved)
        return -1;
    return snprintf(report, length,
           "LINUX MATCH KIB N %u R %u\n"
           "EQ %u ORD %u CRC %08X\n"
           "DIFF %u T %u MASK %03X\n"
           "FROM %09llX TO %09llX\n"
           "PRE %u END %u\n"
           "MEM %llu L %u\n"
           "NORMAL %u NOMAP %u\n"
           "RSV %u CMA %u A %u\n"
           "C %08llX Z %08llX\n"
           "OUT %u ABSENT %u\n"
           "RD %llu MISS %u BOOT %llu\n"
           "RESET IN 60 SECONDS",
           p->count, 1u + !!p->copy, p->first, p->ordered, p->checksum,
           p->different, d->type, p->mask, d->start, d->limit, kib->audit.before, kib->audit.final,
           total, t->low, m->normal, m->nomap, m->rounded, m->managed_cma, m->acpi,
           m->cma, m->sw, m->outside, m->absent, boot->initrd_freed, m->partial, boot->reserved);
#else
    return snprintf(report, length,
           "LINUX PLACE KIB N %u R %u\n"
           "PE %09llX A %09llX\n"
           "K %09llX D %09llX\n"
           "COPY %09llX MAP %09llX\n"
           "EQ %u %u ORD %u MASK %03X\n"
           "PRE %u END %u\n"
           "MEM %llu L %u Z %llu\n"
           "H %u %u %u %u %u\n"
           "GAP %u PE %u INIT %u\n"
           "DIFF %u T %u CRC %08X\n"
           "FROM %09llX TO %09llX\n"
           "RESET IN 60 SECONDS",
           p->count, 1u + !!p->copy, p->pe, p->aligned, p->kernel, p->kernel + DATA_START,
           p->copy, p->map_address, p->first, p->last, p->ordered, p->mask, kib->audit.before,
           kib->audit.final, total, t->low, kib->boot.swiotlb, h[1], h[2], h[3], h[4], h[7],
           t->gap, t->pe, t->init, p->different, d->type, p->checksum, d->start, d->limit);
#endif
}

int report_linux_place(char *report, size_t length, const struct linux_efi_kib *kib, addr_t total)
{
    if (!snapshot.count)
        return -1;
    FILE *f = fopen("/proc/iomem", "r");
    if (!f)
        return -1;
    int bad = iomem(f, snapshot.kernel);
    fclose(f);
    if (bad)
        return snprintf(report, length, "FAIL PLACE IOMEM");
    int fd = open("/proc/kpageflags", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    struct totals t = {0};
#ifdef HAVE_MATCH_REPORT
    struct match_ledger *m = &t.ledger;
    int flags = MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC;
    if (mount("debugfs", "/sys/kernel/debug", "debugfs", flags, NULL)) {
        close(fd);
        return snprintf(report, length, "FAIL MATCH DEBUGFS");
    }
    m->memory.file = fopen("/sys/kernel/debug/memblock/memory", "r");
    m->reserved.file = fopen("/sys/kernel/debug/memblock/reserved", "r");
    bad = !m->memory.file || !m->reserved.file || match_start(m, &kib->boot) ||
          scan(fd, &snapshot, &t) || match_end(m);
    if (m->memory.file) fclose(m->memory.file);
    if (m->reserved.file) fclose(m->reserved.file);
    if (umount("/sys/kernel/debug"))
        bad = 1;
    close(fd);
    if (bad)
        return snprintf(report, length, "FAIL MATCH LEDGER");
#else
    bad = scan(fd, &snapshot, &t);
    close(fd);
    if (bad)
        return snprintf(report, length, "FAIL PLACE FLAGS");
#endif
    return format_panel(report, length, &snapshot, &t, kib, total);
}
