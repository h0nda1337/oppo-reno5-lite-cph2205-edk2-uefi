// SPDX-License-Identifier: BSD-2-Clause
// Observe CPU data callbacks following the fifth virtual EFI map. The guest
// image, virtual UART and vendor reporting loop are pinned by the runner.
#include <stdio.h>
#include <string.h>
#include <qemu-plugin.h>

#define FIRST UINT64_C(0x40000000)
#define LIMIT UINT64_C(0x1c0000000)
#define PAGES ((LIMIT - FIRST) / 4096)
#define UART UINT64_C(0x09000000)
#define OFFSET UINT64_C(0x1da1f5c)

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

static uint8_t page[PAGES];
static unsigned maps, errors, null_reads, units;
static bool old, vendor_load;
static uint64_t first_pa, first_va;
static const char name[] = "CPH2205 EDK2 Project";

static void mark(uint32_t ch)
{
    static unsigned pos;
    static const char end[] = "END\n";
    if (ch == '\n') {
        if (pos == 3) maps++;
        pos = 0;
    } else if (pos < 3 && (unsigned)end[pos] == ch) {
        pos++;
    } else {
        pos = 4;
    }
}

static void vendor(qemu_plugin_meminfo_t info, uint64_t pa, uint64_t va)
{
    if (qemu_plugin_mem_size_shift(info) != 1 || qemu_plugin_mem_is_store(info) ||
        units >= (old ? 1 : sizeof name) || (va >> 48) != 0xffff) {
        errors++;
        return;
    }
    if (!units) {
        first_pa = pa;
        first_va = va;
    }
    qemu_plugin_mem_value v = qemu_plugin_mem_get_value(info);
    if (pa != first_pa + units * 2 || va != first_va + units * 2 ||
        v.type != QEMU_PLUGIN_MEM_VALUE_U16 || v.data.u16 != (old ? 0 : (unsigned)name[units]))
        errors++;
    units++;
}

static void access_ram(unsigned cpu, qemu_plugin_meminfo_t info, uint64_t va, void *which)
{
    bool store = qemu_plugin_mem_is_store(info);
    if (maps < 5) {
        if (store && va == UART) {
            qemu_plugin_mem_value v = qemu_plugin_mem_get_value(info);
            if (v.type != QEMU_PLUGIN_MEM_VALUE_U32) errors++;
            else mark(v.data.u32);
        }
        return;
    }
    struct qemu_plugin_hwaddr *h = qemu_plugin_get_hwaddr(info, va);
    if (!h || cpu != 0) {
        errors++;
        return;
    }
    uint64_t pa = qemu_plugin_hwaddr_phys_addr(h);
    if (which == &vendor_load) vendor(info, pa, va);
    if (!pa) {
        if (!old || which != &vendor_load || store) errors++;
        null_reads++;
        return;
    }
    if (qemu_plugin_hwaddr_is_io(h)) return;
    unsigned shift = qemu_plugin_mem_size_shift(info);
    if (shift > 4 || pa < FIRST || pa >= LIMIT || (1u << shift) > LIMIT - pa) {
        errors++;
        return;
    }
    unsigned mask = store ? 2 : 1;
    unsigned a = (pa - FIRST) >> 12, b = (pa - FIRST + (1u << shift) - 1) >> 12;
    page[a] |= mask;
    page[b] |= mask;
}

static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    (void)id;
    size_t count = qemu_plugin_tb_n_insns(tb);
    for (size_t i = 0; i < count; i++) {
        struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, i);
        uint64_t pc = qemu_plugin_insn_vaddr(insn);
        uint32_t op;
        // Require the actual halfword load at this image offset. A kernel
        // relocated by a whole 2 MiB still has the same low address bits.
        bool match = pc >> 48 == 0xffff && ((pc - OFFSET) & 0x1fffff) == 0 &&
                     qemu_plugin_insn_data(insn, &op, sizeof op) == sizeof op && op == 0x78627801;
        qemu_plugin_register_vcpu_mem_cb(insn, access_ram, QEMU_PLUGIN_CB_NO_REGS,
                                        QEMU_PLUGIN_MEM_RW, match ? &vendor_load : NULL);
    }
}

static void finish(qemu_plugin_id_t id, void *data)
{
    (void)id;
    (void)data;
    FILE *out = fopen("post.tsv", "wx");
    if (!out) return;
    fprintf(out, "post %u %u %u %u %"PRIx64"\n", maps, errors, null_reads, units, first_pa);
    for (unsigned i = 0, j; i < PAGES; i = j) {
        for (j = i + 1; j < PAGES && page[i] == page[j]; j++) {}
        fprintf(out, "%x %x %u\n", i, j, (unsigned)page[i]);
    }
    fputs("end\n", out);
    fclose(out);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info,
                                          int argc, char **argv)
{
    if (!info->system_emulation || strcmp(info->target_name, "aarch64") ||
        info->version.cur != QEMU_PLUGIN_VERSION || info->system.smp_vcpus != 8 ||
        argc != 1) return -1;
    old = !strcmp(argv[0], "fixture=prior");
    if (!old && strcmp(argv[0], "fixture=vendor")) return -1;
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate);
    qemu_plugin_register_atexit_cb(id, finish, NULL);
    return 0;
}
