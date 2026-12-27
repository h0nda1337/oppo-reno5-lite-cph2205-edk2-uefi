/* SPDX-License-Identifier: BSD-2-Clause */
/* QEMU 10.0.13, single TCG thread, native board fixture. Record a two-bit
 * data-access mask per 4 KiB DRAM page. No guest values or code addresses. */
#include <qemu-plugin.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
#define FIRST UINT64_C(0x40000000)
#define END UINT64_C(0x1c0000000)
static uint8_t pages[(END - FIRST) / 4096];
static uint64_t reads, writes, mmio, split, invalid;
static FILE *out;

static void access_data(unsigned cpu, qemu_plugin_meminfo_t info, uint64_t va, void *user)
{
    (void)user;
    struct qemu_plugin_hwaddr *h = qemu_plugin_get_hwaddr(info, va);
    if (!h || cpu != 0) {
        ++invalid;
        return;
    }
    uint64_t pa = qemu_plugin_hwaddr_phys_addr(h);
    if (qemu_plugin_hwaddr_is_io(h)) {
        if (pa >= FIRST && pa < END) ++invalid;
        else ++mmio;
        return;
    }
    unsigned shift = qemu_plugin_mem_size_shift(info);
    if (shift > 12 || pa < FIRST || pa >= END) {
        ++invalid;
        return;
    }
    unsigned width = 1u << shift;
    bool store = qemu_plugin_mem_is_store(info);
    uint8_t mark = store ? 2 : 1;
    pages[(pa - FIRST) >> 12] |= mark;
    /* A split access can have non-contiguous backing. Query both physical
     * pages within this callback, while QEMU has both translations. */
    if ((pa & 4095) + width > 4096) {
        uint64_t end = va + width - 1;
        h = qemu_plugin_get_hwaddr(info, end);
        if (end < va || !h || qemu_plugin_hwaddr_is_io(h)) {
            ++invalid;
            return;
        }
        uint64_t last = qemu_plugin_hwaddr_phys_addr(h);
        if (last < FIRST || last >= END || ((end ^ last) & 4095)) {
            ++invalid;
            return;
        }
        pages[(last - FIRST) >> 12] |= mark;
        ++split;
    }
    if (store) ++writes;
    else ++reads;
}

static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    (void)id;
    for (size_t i = 0; i < qemu_plugin_tb_n_insns(tb); ++i)
        qemu_plugin_register_vcpu_mem_cb(qemu_plugin_tb_get_insn(tb, i), access_data,
                                        QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, NULL);
}

static void finish(qemu_plugin_id_t id, void *user)
{
    (void)id;
    (void)user;
    fprintf(out, "GRAIN %"PRIu64" %"PRIu64" %"PRIu64" %"PRIu64" %"PRIu64"\n",
            reads, writes, mmio, split, invalid);
    for (size_t i = 0; i < sizeof pages; ++i)
        if (!i || pages[i] != pages[i - 1])
            fprintf(out, "%zx %u\n", i, pages[i]);
    fputs("END\n", out);
    fclose(out);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info,
                                          int argc, char **argv)
{
    if (!info->system_emulation || strcmp(info->target_name, "aarch64") ||
        info->version.cur != QEMU_PLUGIN_VERSION || info->system.smp_vcpus != 8 ||
        argc != 1 || strcmp(argv[0], "fixture=grain")) return -1;
    out = fopen("grain.tsv", "wx");
    if (!out) return -1;
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate);
    qemu_plugin_register_atexit_cb(id, finish, NULL);
    return 0;
}
