// SPDX-License-Identifier: BSD-2-Clause
// Host-side TCG observer for the pinned AUDIT v2 FD. No guest memory reads
// or writes. Observe register values at instructions in the original images.
#include <qemu-plugin.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

#define GIC UINT64_C(0x19fe50000)
#define CONVERT UINT64_C(0x46fbd7c8)
enum { ARG0, ARG1, ARG2, ARG3, LR, PC, N };
static const char *const names[N] = {"x0", "x1", "x2", "x3", "x30", "pc"};
static struct qemu_plugin_register *r[N];
static GByteArray *bytes;
static FILE *out;
static bool pending, closed;
static unsigned errors;

static void init(qemu_plugin_id_t id, unsigned cpu)
{
    (void)id;
    if (cpu) return;
    GArray *list = qemu_plugin_get_registers();
    for (unsigned i = 0; i < list->len; i++) {
        qemu_plugin_reg_descriptor d = g_array_index(list, qemu_plugin_reg_descriptor, i);
        for (unsigned j = 0; j < N; j++) {
            if (strcmp(names[j], d.name)) continue;
            if (r[j]) errors++;
            r[j] = d.handle;
        }
    }
    g_array_free(list, TRUE);
    for (unsigned j = 0; j < N; j++) if (!r[j]) errors++;
}

static uint64_t reg(unsigned n)
{
    g_byte_array_set_size(bytes, 0);
    if (!r[n] || qemu_plugin_read_register(r[n], bytes) != 8 || bytes->len != 8) {
        errors++;
        return 0;
    }
    uint64_t v;
    memcpy(&v, bytes->data, 8);
    return v;
}

static void point(unsigned cpu, void *data)
{
    uint64_t pc = (uintptr_t)data;
    if (closed || errors || (pc == CONVERT && !pending)) return;
    if ((pc == GIC + 0x1290 && reg(LR) != GIC + 0x2464) ||
        (pc == GIC + 0x1dfc && reg(LR) != GIC + 0x2674)) return;
    if (cpu || pc != reg(PC)) {
        errors++;
        return;
    }
    if (pc == CONVERT) {
        fprintf(out, "convert %"PRIx64" %"PRIu64" %"PRIu64" %"PRIu64"\n",
                reg(ARG0), reg(ARG1), reg(ARG2), reg(ARG3));
    } else if (pc == GIC + 0x1290) {
        fprintf(out, "read %"PRIx64"\n", reg(ARG0));
    } else if (pc == GIC + 0x2464) {
        fprintf(out, "typer %08"PRIx64"\n", reg(ARG0));
    } else if (pc == GIC + 0x1dfc) {
        fprintf(out, "request %"PRIu64"\n", reg(ARG0));
        pending = true;
    } else if (pc == GIC + 0x2674) {
        fprintf(out, "pointer %"PRIx64"\n", reg(ARG0));
        pending = false;
        closed = true;
    }
}

static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    (void)id;
    uint64_t pc = qemu_plugin_tb_vaddr(tb);
    if (closed) return;
    uint32_t expected, opcode;
    switch (pc) {
    case GIC + 0x1290: expected = 0xb9400000; break; // MmioRead32
    case GIC + 0x2464: expected = 0x12001003; break; // ITLinesNumber
    case GIC + 0x1dfc: expected = 0xa9bd7bfd; break; // AllocateZeroPool
    case GIC + 0x2674: expected = 0xf900ca80; break; // Store its return value
    case CONVERT:      expected = 0xa9b67bfd; break; // CoreConvertPagesEx
    default: return;
    }
    struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, 0);
    if (qemu_plugin_insn_data(insn, &opcode, sizeof(opcode)) != sizeof(opcode) || opcode != expected) {
        errors++;
        return;
    }
    qemu_plugin_register_vcpu_tb_exec_cb(tb, point, QEMU_PLUGIN_CB_R_REGS, (void *)(uintptr_t)pc);
}

static void finish(qemu_plugin_id_t id, void *data)
{
    (void)id;
    (void)data;
    fprintf(out, "end %u %u %u\n", closed, pending, errors);
    fclose(out);
    g_byte_array_free(bytes, TRUE);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv)
{
    if (!info->system_emulation || strcmp(info->target_name, "aarch64") || info->version.cur != QEMU_PLUGIN_VERSION ||
        info->system.smp_vcpus != 8 || argc != 1 || strcmp(argv[0], "fixture=intids") ||
        G_BYTE_ORDER != G_LITTLE_ENDIAN) return -1;
    out = fopen("intids.tsv", "wx");
    if (!out) return -1;
    bytes = g_byte_array_new();
    qemu_plugin_register_vcpu_init_cb(id, init);
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate);
    qemu_plugin_register_atexit_cb(id, finish, NULL);
    return 0;
}
