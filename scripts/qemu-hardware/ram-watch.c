// SPDX-License-Identifier: BSD-2-Clause
// Host-only QEMU 10.0.13 observer for the single-threaded synthetic AUDIT replay.
// No guest modification. Never output guest data, PCs or UART text.
#include <stdio.h>
#include <string.h>
#include <qemu-plugin.h>

#define FIRST UINT64_C(0x40000000)
#define LIMIT UINT64_C(0x1c0000000)
#define PAGES ((LIMIT - FIRST) / 4096)
#define WORDS (730900u * 1024u / 8u)

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

typedef struct {
    uint16_t step, visits;
    uint8_t read, write, later, error;
} Page;

static Page page[PAGES];
static unsigned stage, ended, bds;
static uint64_t transfers[5], errors, other, unknown, alias, mmio;
static bool done, reached;
static uint64_t probe;

static void uart(uint32_t value)
{
    static char line[40];
    static unsigned pos;
    if (value == '\n') {
        line[pos] = 0;
        if (!strcmp(line, "QEMU VIRT BDS")) {
            if (stage || bds) errors++;
            bds++;
        } else if (!strncmp(line, "BEGIN ", 6)) {
            char expected[] = "BEGIN 1 Success\r";
            expected[6] += stage;
            if (stage >= 5 || stage != ended || bds != 1 || strcmp(line, expected)) {
                errors++;
            } else {
                stage++;
            }
        } else if (!strcmp(line, "END")) {
            if (ended + 1 != stage) errors++;
            else ended++;
            done = ended == 5;
        }
        pos = 0;
    } else if (pos < sizeof line - 1) {
        line[pos++] = value;
    }
}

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

static void access_ram(unsigned cpu, qemu_plugin_meminfo_t info, uint64_t va, void *opaque)
{
    (void)opaque;
    if (done) return;
    if (cpu) other++;
    struct qemu_plugin_hwaddr *h = qemu_plugin_get_hwaddr(info, va);
    if (!h) {
        unknown++;
        return;
    }
    uint64_t pa = qemu_plugin_hwaddr_phys_addr(h);
    bool store = qemu_plugin_mem_is_store(info);
    if (qemu_plugin_hwaddr_is_io(h)) {
        mmio++;
        if (pa == 0x09000000 && store) {
            qemu_plugin_mem_value v = qemu_plugin_mem_get_value(info);
            if (v.type != QEMU_PLUGIN_MEM_VALUE_U32) errors++;
            else uart(v.data.u32);
        }
        return;
    }
    if (pa != va) alias++;
    unsigned shift = qemu_plugin_mem_size_shift(info);
    if (shift > 4 || pa < FIRST || pa >= LIMIT || (1u << shift) > LIMIT - pa) {
        unknown++;
        return;
    }
    unsigned bytes = 1u << shift;
    if (stage == 0 && !store && pa <= probe && probe < pa + bytes) reached = true;
    observe(&page[(pa - FIRST) >> 12], pa, info, bytes, store);
    if ((pa & 4095) + bytes > 4096) {
        // Ambiguous split transfers are not eligible for pattern credit.
        observe(&page[((pa - FIRST) >> 12) + 1], (pa | 4095) + 1, info, 0, store);
    }
}

static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    (void)id;
    if (done) return;
    size_t count = qemu_plugin_tb_n_insns(tb);
    for (size_t i = 0; i < count; i++)
        qemu_plugin_register_vcpu_mem_cb(qemu_plugin_tb_get_insn(tb, i), access_ram,
                                        QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, NULL);
}

static void finish(qemu_plugin_id_t id, void *data)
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

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info,
                                          int argc, char **argv)
{
    if (!info->system_emulation || strcmp(info->target_name, "aarch64") ||
        info->version.cur != QEMU_PLUGIN_VERSION || info->system.smp_vcpus != 8 ||
        argc != 2 || strcmp(argv[0], "fixture=audit") || strncmp(argv[1], "probe=", 6)) return -1;
    const char *offset = argv[1] + 6;
    size_t digits = strlen(offset);
    if (!digits || digits > 6 || strspn(offset, "0123456789") != digits) return -1;
    for (size_t i = 0; i < digits; i++) probe = probe * 10 + offset[i] - '0';
    if (probe >= 241386) return -1;
    probe += UINT64_C(0x57300000);
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate);
    qemu_plugin_register_atexit_cb(id, finish, NULL);
    return 0;
}
