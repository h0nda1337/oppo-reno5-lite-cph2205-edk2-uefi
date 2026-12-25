// SPDX-License-Identifier: BSD-2-Clause
// Shared page observations in the two synthetic RAM environments.
#ifndef RAM_PATTERN_CAPTURE_H
#define RAM_PATTERN_CAPTURE_H

#define PAGES ((LIMIT - FIRST) / 4096)
#define WORDS (730900u * 1024u / 8u)

typedef struct {
    uint16_t step, visits;
    uint8_t read, write, later, error;
} Page;

static Page page[PAGES];
static unsigned stage, ended, bds;
static uint64_t transfers[5], errors, other, unknown, alias, mmio;
static bool done, reached;
static uint64_t probe;

static void observe(Page *p, uint64_t pa, qemu_plugin_meminfo_t info,
                    unsigned bytes, bool store)
{
    unsigned pass = p->step / 512;
    if (p->visits != UINT16_MAX) p->visits++;
    if (store) p->write |= 1u << stage;
    else p->read |= 1u << stage;
    if (pass >= 4 && store) p->later |= 1u << stage;
    if (pass > 4 || p->error) return;
    // Two complete write/read pairs in the sweep, then pin reads in stage 4.
    if (pass < 4 && stage != 1) return;
    if (pass == 4 && (stage != 4 || store)) return;
    if (!p->step && (!store || (pa & 4095))) return;
    uint64_t salt = pass < 2 ? UINT64_C(0xa55aa55aa55aa55a) : UINT64_C(0x5aa55aa55aa55aa5);
    uint64_t expected = (pa + (pa << 32)) ^ salt;
    if (store != (pass == 0 || pass == 2) || bytes != 8 ||
        (pa & 4095) != 8u * (p->step % 512)) {
        if (p->step && (pass < 4 || p->step > 2048)) p->error = 1;
        return;
    }
    qemu_plugin_mem_value v = qemu_plugin_mem_get_value(info);
    if (v.type != QEMU_PLUGIN_MEM_VALUE_U64 || v.data.u64 != expected) {
        if (p->step && (pass < 4 || p->step > 2048)) p->error = 2;
        return;
    }
    if (pass && transfers[pass - 1] != WORDS) errors++;
    transfers[pass]++;
    p->step++;
}

static void write_patterns(qemu_plugin_id_t id, void *data)
{
    (void)id;
    (void)data;
    FILE *out = fopen("watch.tsv", "wx");
    if (!out) return;
    fprintf(out, "stages %u %u %u %u\n", bds, stage, ended, (unsigned)reached);
    // Compare the event count as well as the values. One additional load or
    // store in a swept page is a failure, including before its first pattern.
    for (unsigned i = 0; i < PAGES; i++) {
        if (page[i].step && page[i].visits != page[i].step) errors++;
        page[i].visits = 0;
    }
    fprintf(out, "status %"PRIu64" %"PRIu64" %"PRIu64" %"PRIu64" %"PRIu64"\n",
            errors, other, unknown, alias, mmio);
    fprintf(out, "words");
    for (unsigned i = 0; i < 5; i++) fprintf(out, " %"PRIu64, transfers[i]);
    fputc('\n', out);
    for (unsigned start = 0, end; start < PAGES; start = end) {
        Page *p = &page[start];
        for (end = start + 1; end < PAGES && !memcmp(p, &page[end], sizeof *p); end++) {}
        fprintf(out, "%x %x %u %u %u %u %u\n", start, end, p->read, p->write,
                p->step, p->later, p->error);
    }
    fputs("end\n", out);
    fclose(out);
}

#endif
