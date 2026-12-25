// SPDX-License-Identifier: BSD-2-Clause
// Shared, read-only table capture via the QEMU lab's private RAM file.
#ifndef RAM_TABLE_CAPTURE_H
#define RAM_TABLE_CAPTURE_H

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
static unsigned number, table_errors, count;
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
            if (handles[r]) table_errors++;
            handles[r] = desc.handle;
        }
    }
    g_array_free(regs, TRUE);
    for (unsigned r = 0; r < NREG; r++) if (!handles[r]) table_errors++;
}

// The pinned fixtures have 4 KiB tables, 40 VA bits and a level 0 root.
// Copy raw descriptors. The host independently reconstructs levels, index
// widths and coverage from the active registers, and rejects surplus frames.
static void dump_table(uint64_t pa, unsigned level)
{
    uint64_t entries[512];
    if (pa < FIRST || pa > LIMIT - PAGE || (pa & (PAGE - 1)) || count >= MAX_TABLES) {
        table_errors++;
        return;
    }
    for (unsigned i = 0; i < count; i++) {
        if (visited[i] == pa) {
            table_errors++;
            return;
        }
    }
    visited[count++] = pa;
    tracked[(pa - FIRST) / PAGE] = 1;
    if (pread(fd, entries, PAGE, pa - FIRST) != PAGE) {
        table_errors++;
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
            table_errors++;
            return;
        }
        memcpy(&values[r], tmp->data, length);
        fprintf(out, "%s %016"PRIx64"\n", names[r], values[r]);
    }
    unsigned el = (values[CPSR] >> 2) & 3;
    if (el != 1 && el != 2) {
        table_errors++;
        return;
    }
    count = 0;
    dump_table(values[el == 2 ? ROOT2 : ROOT1] & PA_MASK, 0);
    fprintf(out, "total %u\n", count);
}

#endif
