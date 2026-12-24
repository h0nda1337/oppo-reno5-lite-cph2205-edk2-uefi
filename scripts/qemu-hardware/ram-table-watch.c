// SPDX-License-Identifier: BSD-2-Clause
// QEMU virt only. Observe BDS checkpoints without fetching via guest translations.
#define _POSIX_C_SOURCE 200809L
#include <qemu-plugin.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

#define FIRST UINT64_C(0x40000000)
#define LIMIT UINT64_C(0x1c0000000)
#define UART 0x09000000
#define PAGE 4096
#define MAX_TABLES 256
#define MARKS 10
#define PA_MASK UINT64_C(0xfffffffff000)

enum { PC, CPSR, SCTLR1, ROOT1, UPPER1, TCR1, MAIR1, HCR2, SCTLR2, ROOT2, TCR2, VTTBR2, MAIR2, MMFR, NREG };
static const char *names[NREG] = {
    "pc", "cpsr", "SCTLR", "TTBR0_EL1", "TTBR1_EL1", "TCR_EL1", "MAIR_EL1",
    "HCR_EL2", "SCTLR_EL2", "TTBR0_EL2", "TCR_EL2", "VTTBR_EL2", "MAIR_EL2", "ID_AA64MMFR0_EL1"
};
static struct qemu_plugin_register *handles[NREG];
static FILE *out;
static int fd;
static unsigned number, errors, count;
static uint64_t stores, table_stores;
static unsigned char tracked[(LIMIT - FIRST) / PAGE];
static uint64_t visited[MAX_TABLES];
static GByteArray *tmp;

static void registers(qemu_plugin_id_t id, unsigned cpu)
{
    (void)id;
    if (cpu) return;
    GArray *regs = qemu_plugin_get_registers();
    for (unsigned i = 0; i < regs->len; i++) {
        qemu_plugin_reg_descriptor desc = g_array_index(regs, qemu_plugin_reg_descriptor, i);
        for (unsigned r = 0; r < NREG; r++) {
            if (strcmp(desc.name, names[r])) continue;
            if (handles[r]) errors++;
            handles[r] = desc.handle;
        }
    }
    g_array_free(regs, TRUE);
    for (unsigned r = 0; r < NREG; r++) if (!handles[r]) errors++;
}

// The pinned A76 fixture has 4 KiB tables, 40 VA bits and a level 0 root.
// Copy raw descriptors. The host independently reconstructs levels, index
// widths and coverage from the active registers, and rejects surplus frames.
static void dump_table(uint64_t pa, unsigned level)
{
    uint64_t entries[512];
    if (pa < FIRST || pa > LIMIT - PAGE || (pa & (PAGE - 1)) || count >= MAX_TABLES) {
        errors++;
        return;
    }
    for (unsigned i = 0; i < count; i++) {
        if (visited[i] == pa) {
            errors++;
            return;
        }
    }
    visited[count++] = pa;
    tracked[(pa - FIRST) / PAGE] = 1;
    if (pread(fd, entries, PAGE, pa - FIRST) != PAGE) {
        errors++;
        return;
    }
    fprintf(out, "frame %u %016"PRIx64" ", level, pa);
    for (unsigned i = 0; i < 512; i++) fprintf(out, "%016"PRIx64, entries[i]);
    fputc('\n', out);
    if (level < 3) {
        unsigned last = level == 0 ? 2 : 512;
        for (unsigned i = 0; i < last; i++) {
            if ((entries[i] & 3) == 3) dump_table(entries[i] & PA_MASK, level + 1);
        }
    }
}

static void snapshot(void)
{
    uint64_t values[NREG] = {0};
    fprintf(out, "snap %u\n", ++number);
    for (unsigned r = 0; r < NREG; r++) {
        g_byte_array_set_size(tmp, 0);
        int length = handles[r] ? qemu_plugin_read_register(handles[r], tmp) : 0;
        if (length != (r == CPSR ? 4 : 8) || tmp->len != (unsigned)length) {
            errors++;
            return;
        }
        memcpy(&values[r], tmp->data, length);
        fprintf(out, "%s %016"PRIx64"\n", names[r], values[r]);
    }
    unsigned el = (values[CPSR] >> 2) & 3;
    if (el != 1 && el != 2) {
        errors++;
        return;
    }
    count = 0;
    dump_table(values[el == 2 ? ROOT2 : ROOT1] & PA_MASK, 0);
    fprintf(out, "total %u\n", count);
}

static void mark(uint32_t byte)
{
    static char line[128];
    static unsigned used;
    if (byte == '\r') return;
    if (byte == '\n') {
        line[used] = 0;
        if (!strncmp(line, "BEGIN ", 6) || !strcmp(line, "END")) {
            char expected[32] = "END";
            if (!(number & 1)) snprintf(expected, sizeof expected, "BEGIN %u Success", number / 2 + 1);
            if (strcmp(line, expected)) errors++;
            snapshot();
        }
        used = 0;
    } else if (byte >= 32 && byte <= 126 && used < sizeof line - 1) {
        line[used++] = byte;
    } else {
        errors++;
    }
}

static void store(unsigned cpu, qemu_plugin_meminfo_t info, uint64_t va, void *data)
{
    (void)data;
    if (number == MARKS || (!number && va != UART)) return;
    struct qemu_plugin_hwaddr *hw = qemu_plugin_get_hwaddr(info, va);
    if (!hw || cpu) {
        errors++;
        return;
    }
    uint64_t pa = qemu_plugin_hwaddr_phys_addr(hw);
    if (qemu_plugin_hwaddr_is_io(hw)) {
        if (pa == UART) {
            qemu_plugin_mem_value v = qemu_plugin_mem_get_value(info);
            if (va != UART || v.type != QEMU_PLUGIN_MEM_VALUE_U32) errors++;
            else mark(v.data.u32);
        }
        return;
    }
    unsigned shift = qemu_plugin_mem_size_shift(info);
    if (pa < FIRST || pa >= LIMIT || shift > 4 || (1u << shift) > LIMIT - pa) {
        errors++;
        return;
    }
    stores++;
    if (tracked[(pa - FIRST) / PAGE] || tracked[(pa - FIRST + (1u << shift) - 1) / PAGE]) table_stores++;
}

static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    (void)id;
    if (number == MARKS) return;
    for (size_t i = 0; i < qemu_plugin_tb_n_insns(tb); i++) {
        qemu_plugin_register_vcpu_mem_cb(qemu_plugin_tb_get_insn(tb, i), store,
                                        QEMU_PLUGIN_CB_R_REGS, QEMU_PLUGIN_MEM_W, NULL);
    }
}

static void finish(qemu_plugin_id_t id, void *data)
{
    (void)id;
    (void)data;
    fprintf(out, "done %u %u %"PRIu64" %"PRIu64"\n", number, errors, stores, table_stores);
    fclose(out);
    close(fd);
    g_byte_array_free(tmp, TRUE);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv)
{
    if (!info->system_emulation || strcmp(info->target_name, "aarch64") || info->version.cur != QEMU_PLUGIN_VERSION ||
        info->system.smp_vcpus != 8 || argc != 1 || strcmp(argv[0], "fixture=tables") ||
        G_BYTE_ORDER != G_LITTLE_ENDIAN) return -1;
    fd = open("virt.ram", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    struct stat s;
    if (fd < 0 || fstat(fd, &s) || !S_ISREG(s.st_mode) || s.st_size != (off_t)(LIMIT - FIRST) ||
        s.st_uid != geteuid() || (s.st_mode & 077) || s.st_nlink != 1) return -1;
    out = fopen("maps.tsv", "wx");
    if (!out) return -1;
    tmp = g_byte_array_new();
    qemu_plugin_register_vcpu_init_cb(id, registers);
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate);
    qemu_plugin_register_atexit_cb(id, finish, NULL);
    return 0;
}
