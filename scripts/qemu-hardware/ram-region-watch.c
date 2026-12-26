// SPDX-License-Identifier: BSD-2-Clause
// Host-side TCG observer for the pinned MATCH initrd. No guest memory reads
// or writes. Observe register values at instructions in the test process.
#include <qemu-plugin.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

// MATCH init's region_at(), after parsing and validating a debugfs row.
// Both paths converge on a store of the half-open bounds. W22 selects
// the input cursor and W2 carries the value of its NOMAP flag.
#define STORE UINT64_C(0x40303c)
enum { LIMIT, BASE, NOMAP, X22, N };
static const char *const names[N] = {"x0", "x1", "x2", "x22"};
static struct qemu_plugin_register *r[N];
static GByteArray *bytes;
static FILE *out;
static unsigned samples[2];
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

static void row(unsigned cpu, void *data)
{
    (void)data;
    if (cpu || errors) { errors++; return; }
    uint64_t source = reg(X22), start = reg(BASE), end = reg(LIMIT), flag = reg(NOMAP);
    if (source > 1 || flag > source || start < UINT64_C(0x40000000) ||
        start >= end || end > UINT64_C(0x1c0000000) || samples[source] >= 2048) {
        errors++;
        return;
    }
    fprintf(out, "%c %u %09" PRIx64 " %09" PRIx64 " %c\n",
            source ? 'M' : 'R', samples[source]++, start, end, flag ? 'Y' : 'N');
}

// At both calls to region_at(memory) in the static MATCH scan loop,
// X1 holds the PFN's physical address and X22 the three masked flags.
#define RANGE_CALL UINT64_C(0x403354)
#define GAP_CALL    UINT64_C(0x403420)
#define FIRST        UINT64_C(0x40000000)
#define END          UINT64_C(0x1c0000000)
static uint64_t next = FIRST;
static char previous;

static void page(unsigned cpu, void *data)
{
    (void)data;
    if (cpu || errors) { errors++; return; }
    uint64_t address = reg(BASE), flags = reg(X22);
    char code = flags == 0 ? 'M' : flags == (UINT64_C(1) << 32) ? 'R' :
                flags == (UINT64_C(1) << 20) ? 'X' : 0;
    if (address != next || next >= END || !code) {
        errors++;
        return;
    }
    if (code != previous) fprintf(out, "P %09" PRIx64 " %c\n", address, code);
    previous = code;
    next += 4096;
}

static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    (void)id;
    uint64_t pc = qemu_plugin_tb_vaddr(tb);
    if (pc < STORE - 64 || pc > GAP_CALL) return;
    for (size_t i = 0; i < qemu_plugin_tb_n_insns(tb); i++) {
        struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, i);
        uint64_t addr = qemu_plugin_insn_vaddr(insn);
        uint32_t word, expected;
        switch (addr) {
        case STORE:        expected = 0xa9008261; break;
        case RANGE_CALL: expected = 0x97fffee3; break;
        case GAP_CALL:    expected = 0x97fffeb0; break;
        default: continue;
        }
        if (qemu_plugin_insn_data(insn, &word, sizeof word) != sizeof word || word != expected) {
            errors++;
            return;
        }
        qemu_plugin_register_vcpu_insn_exec_cb(insn, addr == STORE ? row : page, QEMU_PLUGIN_CB_R_REGS, NULL);
    }
}

static void finish(qemu_plugin_id_t id, void *data)
{
    (void)id;
    (void)data;
    if (next != END) errors++;
    fprintf(out, "end %u %u %" PRIu64 " %u\n", samples[0], samples[1], (next - FIRST) / 4096, errors);
    fclose(out);
    g_byte_array_free(bytes, TRUE);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv)
{
    if (!info->system_emulation || strcmp(info->target_name, "aarch64") || info->version.cur != QEMU_PLUGIN_VERSION ||
        info->system.smp_vcpus != 8 || argc != 1 || strcmp(argv[0], "fixture=regions") ||
        G_BYTE_ORDER != G_LITTLE_ENDIAN) return -1;
    out = fopen("regions.tsv", "wx");
    if (!out) return -1;
    bytes = g_byte_array_new();
    qemu_plugin_register_vcpu_init_cb(id, init);
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate);
    qemu_plugin_register_atexit_cb(id, finish, NULL);
    return 0;
}
