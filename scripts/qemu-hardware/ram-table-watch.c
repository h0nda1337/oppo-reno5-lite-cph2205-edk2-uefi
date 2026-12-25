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
#include "ram-table-capture.h"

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
            if (strcmp(line, expected)) table_errors++;
            snapshot();
        }
        used = 0;
    } else if (byte >= 32 && byte <= 126 && used < sizeof line - 1) {
        line[used++] = byte;
    } else {
        table_errors++;
    }
}

static void store(unsigned cpu, qemu_plugin_meminfo_t info, uint64_t va, void *data)
{
    (void)data;
    if (number == MARKS || (!number && va != UART)) return;
    struct qemu_plugin_hwaddr *hw = qemu_plugin_get_hwaddr(info, va);
    if (!hw || cpu) {
        table_errors++;
        return;
    }
    uint64_t pa = qemu_plugin_hwaddr_phys_addr(hw);
    if (qemu_plugin_hwaddr_is_io(hw)) {
        if (pa == UART) {
            qemu_plugin_mem_value v = qemu_plugin_mem_get_value(info);
            if (va != UART || v.type != QEMU_PLUGIN_MEM_VALUE_U32) table_errors++;
            else mark(v.data.u32);
        }
        return;
    }
    unsigned shift = qemu_plugin_mem_size_shift(info);
    if (pa < FIRST || pa >= LIMIT || shift > 4 || (1u << shift) > LIMIT - pa) {
        table_errors++;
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
    fprintf(out, "done %u %u %"PRIu64" %"PRIu64"\n", number, table_errors, stores, table_stores);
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
