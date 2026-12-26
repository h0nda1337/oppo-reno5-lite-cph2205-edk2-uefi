/* SPDX-License-Identifier: BSD-2-Clause */
/* Read Linux's own bookkeeping on the pinned ARM64 lab kernel only.
 * The EFI table and debugfs are separate observations. Never map RAM. */
#ifndef OPPO_LINUX_MATCH_H
#define OPPO_LINUX_MATCH_H

#include <sys/mount.h>

/* Entries in each debugfs file use inclusive byte ends. A reserved span
 * need not be page aligned. Several byte spans can share a single PFN. */
struct region_cursor {
    FILE *file;
    addr_t start, limit;
    unsigned index;
    int nomap, done;
};

struct match_ledger {
    struct region_cursor memory, reserved;
    addr_t cma, sw, rd_tail;
    unsigned normal, nomap, outside, absent, rounded, managed_cma, sw_held, acpi, partial;
};

static int region_at(struct region_cursor *c, addr_t addr, int memory)
{
    while (!c->done && c->limit <= addr) {
        char line[128], name[12];
        unsigned index;
        addr_t start, last;
        int used = 0;
        if (!fgets(line, sizeof line, c->file)) {
            if (ferror(c->file) || !c->index)
                return -1;
            c->done = 1;
            break;
        }
        if (sscanf(line, " %6u: 0x%16llx..0x%16llx 0 %11[A-Z]%n",
                   &index, &start, &last, name, &used) != 4 || !used || strcmp(line + used, "\n") ||
            index != c->index || start < RAM_BASE || start < c->limit ||
            start > last || last >= RAM_LIMIT || (memory && ((start | (last + 1)) & 4095)))
            return -1;
        if (strcmp(name, "NONE") && (!memory || strcmp(name, "NOMAP")))
            return -1;
        ++c->index;
        c->nomap = !strcmp(name, "NOMAP");
        c->start = start;
        c->limit = last + 1;
    }
    if (c->done || c->start >= addr + 4096)
        return 0;
    return c->nomap ? 2 : 1;
}

static int match_start(struct match_ledger *m, const struct linux_boot_kib *b)
{
    m->cma = b->cma_base;
    m->sw = b->swiotlb_base;
    if ((m->cma | m->sw) % 4096 || b->cma != 65536 || b->swiotlb != 65536 ||
        m->cma < RAM_BASE || m->sw < RAM_BASE || m->cma > SPLIT - (64u << 20) ||
        m->sw > SPLIT - (64u << 20) ||
        (m->cma < m->sw + (64u << 20) && m->sw < m->cma + (64u << 20)) ||
        !b->initrd_freed || b->initrd_freed > 384 || b->initrd_freed % 4)
        return -1;
    m->rd_tail = (2u << 20) + b->initrd_freed * 1024;
    return 0;
}

static int match_page(struct match_ledger *m, addr_t addr, uint64_t flags, const struct place_region *r)
{
    int memory = region_at(&m->memory, addr, 1);
    int reserved = region_at(&m->reserved, addr, 0);
    unsigned type = r ? r->type : 0;
    int expected = !r || (!type && !r->attr) ? 0 :
                   (!type || type == EfiRuntimeServicesCode || type == EfiRuntimeServicesData) ? 2 : 1;
    int cma = addr >= m->cma && addr - m->cma < (64u << 20);
    int sw = addr >= m->sw && addr - m->sw < (64u << 20);
    uint64_t state = flags & PFN_MASK;
    int held = state == BIT64(32);
    if (memory != expected || reserved < 0)
        return -1;
    if (memory != 1) {
        if (reserved || cma || sw)
            return -1;
        if (memory == 2 && held)
            m->nomap += 4;
        else if (!memory && held)
            m->outside += 4;
        else if (!memory && state == BIT64(KPF_NOPAGE))
            m->absent += 4;
        else
            return -1;
        return 0;
    }
    if ((!held && state) || cma != (reserved && !held))
        return -1;
    m->normal += 4;
    m->rounded += reserved * 4;
    m->managed_cma += cma * 4;
    if (type == EfiACPIReclaimMemory) {
        if (!held || !reserved || sw)
            return -1;
        m->acpi += 4;
    }
    if (sw) {
        if (!held || !reserved)
            return -1;
        m->sw_held += 4;
    }
    if (held && !reserved) {
        // In the native trace the FDT and the initrd occupy one LoaderData
        // range. Test this offset, do not infer the initrd size from it.
        if (type != EfiLoaderData || addr - r->start != m->rd_tail || m->partial)
            return -1;
        m->partial = 4;
    }
    return 0;
}

static int match_end(struct match_ledger *m)
{
    /* Consume any trailing byte spans in the very last page as well. */
    return region_at(&m->memory, RAM_LIMIT, 1) || region_at(&m->reserved, RAM_LIMIT, 0) ||
           m->normal + m->nomap + m->outside + m->absent != (RAM_LIMIT - RAM_BASE) / 1024 ||
           m->managed_cma != 65536 || m->sw_held != 65536 || m->acpi != 12;
}

#endif
