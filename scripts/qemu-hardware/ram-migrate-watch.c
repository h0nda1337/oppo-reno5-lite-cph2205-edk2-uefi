// SPDX-License-Identifier: BSD-2-Clause
// Observe the two labeled instructions of the simulated process only. Each
// pass has its own bijection because the kernel can move pages between passes.
#include <stdio.h>
#include <string.h>
#include <qemu-plugin.h>
#include "load-markers.h"

#define FIRST (UINT64_C(1) << 30)
#define LIMIT (UINT64_C(7) << 30)
#define HINT (UINT64_C(64) << 30)
#define SIZE (UINT64_C(3584) << 20)
#define PAGES (SIZE >> 12)
#define PATTERN UINT64_C(0xa55af00f3cc3c33c)
#define PASSES 8U

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
static uint32_t pfns[PASSES][PAGES];
static uint8_t seen[(LIMIT - FIRST) >> 12];
static unsigned pass, error;
static uint64_t offset;

static void observe(unsigned cpu, qemu_plugin_meminfo_t info, uint64_t va, void *unused)
{
    (void)unused;
    if (error) return;
    if (cpu || pass >= PASSES || va != HINT + offset || qemu_plugin_mem_size_shift(info) != 3 ||
        qemu_plugin_mem_is_store(info) != (pass == 0 || pass == 3)) {
        error = 1;
        return;
    }
    qemu_plugin_mem_value data = qemu_plugin_mem_get_value(info);
    uint64_t pattern = pass < 3 ? PATTERN : ~PATTERN;
    if (data.type != QEMU_PLUGIN_MEM_VALUE_U64 || data.data.u64 != (va ^ pattern)) {
        error = 2;
        return;
    }
    struct qemu_plugin_hwaddr *h = qemu_plugin_get_hwaddr(info, va);
    if (!h || qemu_plugin_hwaddr_is_io(h)) {
        error = 3;
        return;
    }
    uint64_t pa = qemu_plugin_hwaddr_phys_addr(h);
    if (pa < FIRST || pa >= LIMIT || ((va ^ pa) & 4095)) {
        error = 4;
        return;
    }
    unsigned i = offset >> 12, pfn = pa >> 12;
    if (!(offset & 4095)) {
        unsigned slot = pfn - (FIRST >> 12);
        if (seen[slot] & (1u << pass)) {
            error = 5;
            return;
        }
        seen[slot] |= 1u << pass;
        pfns[pass][i] = pfn;
    }
    if (pfns[pass][i] != pfn) {
        error = 6;
        return;
    }
    offset += 8;
    if (offset == SIZE) {
        offset = 0;
        ++pass;
    }
}

static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    (void)id;
    size_t count = qemu_plugin_tb_n_insns(tb);
    for (size_t i = 0; i < count; ++i) {
        struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, i);
        uint64_t pc = qemu_plugin_insn_vaddr(insn);
        uint32_t opcode;
        if ((pc == STORE_PC || pc == READ_PC) &&
            qemu_plugin_insn_data(insn, &opcode, sizeof opcode) == sizeof opcode &&
            opcode == (pc == STORE_PC ? 0xf8008403u : 0xf8408404u))
            qemu_plugin_register_vcpu_mem_cb(insn, observe, QEMU_PLUGIN_CB_NO_REGS,
                                             QEMU_PLUGIN_MEM_RW, NULL);
    }
}

static void finish(qemu_plugin_id_t id, void *opaque)
{
    (void)id;
    (void)opaque;
    FILE *out = fopen("migrate.tsv", "wx");
    if (!out) return;
    fprintf(out, "trace %u %"PRIu64" %u\n", pass, offset, error);
    for (unsigned k = 0; k < pass; ++k) {
        fprintf(out, "pass %u\n", k);
        for (unsigned i = 0, j; i < PAGES; i = j) {
            for (j = i + 1; j < PAGES && pfns[k][j] == pfns[k][i] + j - i; ++j) {}
            fprintf(out, "%x %x\n", pfns[k][i], j - i);
        }
    }
    fputs("end\n", out);
    fclose(out);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info,
                                          int argc, char **argv)
{
    if (!info->system_emulation || strcmp(info->target_name, "aarch64") ||
        info->version.cur != QEMU_PLUGIN_VERSION || info->system.smp_vcpus != 8 ||
        argc != 1 || strcmp(argv[0], "fixture=migrate")) return -1;
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate);
    qemu_plugin_register_atexit_cb(id, finish, NULL);
    return 0;
}
