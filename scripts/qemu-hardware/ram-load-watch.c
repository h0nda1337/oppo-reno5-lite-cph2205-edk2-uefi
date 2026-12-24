// SPDX-License-Identifier: BSD-2-Clause
// QEMU user allocation observer. Only instrument the two labeled AArch64
// instructions in the runner's statically linked, non-PIE, synthetic PID 1.
#include <stdio.h>
#include <string.h>
#include <qemu-plugin.h>
#include "load-markers.h"

#define FIRST UINT64_C(0x40000000)
#define LIMIT UINT64_C(0x1c0000000)
#define PAGES ((LIMIT - FIRST) >> 12)
#define BYTES (UINT64_C(3584) << 20)
#define WORDS (BYTES >> 3)
#define HINT (UINT64_C(64) << 30)
#define MASK UINT64_C(0xa55af00f3cc3c33c)

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

static uint8_t visited[PAGES];
static uint32_t mapping[BYTES >> 12];
static unsigned pass, error;
static uint64_t word;

static void event(unsigned cpu, qemu_plugin_meminfo_t info, uint64_t va, void *unused)
{
    (void)unused;
    if (error) return;
    if (cpu || pass >= 4 || va != HINT + word * 8 || qemu_plugin_mem_size_shift(info) != 3 ||
        qemu_plugin_mem_is_store(info) != !(pass & 1)) {
        error = 1;
        return;
    }
    uint64_t mask = pass < 2 ? MASK : ~MASK;
    qemu_plugin_mem_value v = qemu_plugin_mem_get_value(info);
    if (v.type != QEMU_PLUGIN_MEM_VALUE_U64 || v.data.u64 != (va ^ mask)) {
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
    unsigned i = (va - HINT) >> 12, j = (pa - FIRST) >> 12;
    if (!(va & 4095)) {
        if (visited[j] != ((1u << pass) - 1)) {
            error = 5;
            return;
        }
        visited[j] |= 1u << pass;
        if (!pass) mapping[i] = j;
    }
    if (mapping[i] != j) {
        error = 6;
        return;
    }
    if (++word == WORDS) {
        ++pass;
        word = 0;
    }
}

static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    (void)id;
    size_t n = qemu_plugin_tb_n_insns(tb);
    for (size_t i = 0; i < n; ++i) {
        struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, i);
        uint64_t pc = qemu_plugin_insn_vaddr(insn);
        uint32_t op;
        if ((pc == STORE_PC || pc == READ_PC) &&
            qemu_plugin_insn_data(insn, &op, sizeof op) == sizeof op &&
            op == (pc == STORE_PC ? 0xf8008403u : 0xf8408404u))
            qemu_plugin_register_vcpu_mem_cb(insn, event, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, NULL);
    }
}

static void finish(qemu_plugin_id_t id, void *data)
{
    (void)id;
    (void)data;
    FILE *out = fopen("load.tsv", "wx");
#ifdef OPPO_VIRT_PFNS
    /* Private virtual-page order for the independent /proc/self/pagemap comparison. */
    FILE *order = fopen("order.tsv", "wx");
    if (!order) {
        error = 7;
    } else {
        for (unsigned i = 0, j; i < (BYTES >> 12); i = j) {
            for (j = i + 1; j < (BYTES >> 12) && mapping[j] == mapping[i] + j - i; ++j) {}
            fprintf(order, "%x %x\n", (unsigned)(FIRST >> 12) + mapping[i], j - i);
        }
        if (fclose(order)) error = 8;
    }
#endif
    if (!out) return;
    fprintf(out, "load %u %"PRIu64" %u\n", pass, word, error);
    for (unsigned i = 0, j; i < PAGES; i = j) {
        for (j = i + 1; j < PAGES && visited[i] == visited[j]; j++) {}
        fprintf(out, "%x %x %u\n", i, j, (unsigned)visited[i]);
    }
    fputs("end\n", out);
    fclose(out);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info,
                                          int argc, char **argv)
{
    if (!info->system_emulation || strcmp(info->target_name, "aarch64") ||
        info->version.cur != QEMU_PLUGIN_VERSION || info->system.smp_vcpus != 8 ||
        argc != 1 || strcmp(argv[0], "fixture=load")) return -1;
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate);
    qemu_plugin_register_atexit_cb(id, finish, NULL);
    return 0;
}
