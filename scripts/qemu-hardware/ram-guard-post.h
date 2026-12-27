// SPDX-License-Identifier: BSD-2-Clause
// PC-only companion for the guard-all virtual SLOT replay. The main sweep
// observer ends at the last pre-StartImage checkpoint. Keep looking for
// CPU data transfers in the 18 missing pages until QEMU exits.
#define GAP0 UINT64_C(0x60b00000)
#define STRIDE UINT64_C(0x1000000)
#define N_GAPS 18
#define REPORT (UINT64_C(0x76520000) + 4352 * 1200)
static uint64_t late_reads, late_writes, late_gap[2];
static unsigned report_mask;

static int is_gap(uint64_t pa)
{
    uint64_t delta = pa - GAP0;
    return delta < N_GAPS * STRIDE && delta % STRIDE < 4096;
}

static void late_access(unsigned cpu, qemu_plugin_meminfo_t info, uint64_t va)
{
    if (cpu) other++;
    struct qemu_plugin_hwaddr *h = qemu_plugin_get_hwaddr(info, va);
    if (!h) { unknown++; return; }
    if (qemu_plugin_hwaddr_is_io(h)) return;
    uint64_t pa = qemu_plugin_hwaddr_phys_addr(h);
    unsigned shift = qemu_plugin_mem_size_shift(info);
    if (shift > 4 || pa < FIRST || pa >= LIMIT || (1u << shift) > LIMIT - pa) {
        unknown++;
        return;
    }
    unsigned bytes = 1u << shift;
    bool store = qemu_plugin_mem_is_store(info);
    if (store) late_writes++;
    else late_reads++;
    if (is_gap(pa) || is_gap(pa + bytes - 1)) late_gap[store]++;
    if (store && pa < REPORT + 16 && pa + bytes > REPORT) {
        for (unsigned i = 0; i < 16; ++i)
            if (pa <= REPORT + i && REPORT + i < pa + bytes) report_mask |= 1u << i;
    }
}

static void finish_guard(qemu_plugin_id_t id, void *data)
{
    unsigned neighbors = 0, untouched = 0;
    for (unsigned i = 0; i < N_GAPS; ++i) {
        uint64_t pos = GAP0 + i * STRIDE;
        Page *p = &page[(pos - FIRST) >> 12];
        if (!is_gap(pos) || !is_gap(pos + 4095) || is_gap(pos - 1) || is_gap(pos + 4096)) errors++;
        if (!p->visits) untouched++;
        if (p[-1].visits == 2560 && p[-1].step == 2560) neighbors++;
        if (p[1].visits == 2560 && p[1].step == 2560) neighbors++;
    }
    FILE *f = fopen("guard.tsv", "wx");
    if (!f) return;
    fprintf(f, "before %u %u\n", untouched, neighbors);
    fprintf(f, "after %"PRIu64" %"PRIu64" %u %"PRIu64" %"PRIu64"\n",
            late_reads, late_writes, report_mask, late_gap[0], late_gap[1]);
    fclose(f);
    write_patterns(id, data);
}
