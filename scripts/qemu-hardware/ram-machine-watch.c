// SPDX-License-Identifier: BSD-2-Clause
// Host only. Observe the pinned native AUDIT v2 FD in a single-threaded ARM guest.
// No breakpoints, memory edits, probes of a real device or writes through guest pointers.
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
#include "ram-table-capture.h"
#include "ram-pattern-capture.h"

#define FD_ENTRY UINT64_C(0x40080000)
#define DT_ADDR UINT64_C(0x57300000)
#define AUDIT 0x5914
#define GCD_RETURN 0x5bb4
#define PAR_RETURN 0x5fbc

enum { X0, X1, X2, X3, X6, X24, LR, SP, MIDR, MPIDR, HZ, EXTRA };
static const char *extra_names[EXTRA] = {
    "x0", "x1", "x2", "x3", "x6", "x24", "x30", "sp", "VPIDR_EL2", "VMPIDR_EL2", "CNTFRQ_EL0"
};
static struct qemu_plugin_register *extra[EXTRA];
static FILE *log_file;
static uint64_t module, resume, system_table, next_gcd, next_at, run_at;
static unsigned boots, last_attr, bad, gcd_count, pass;
static const unsigned returns[] = {0x9904, 0xa130, 0xa2d4, 0x8b80, 0x8ef8};

static void identify(qemu_plugin_id_t id, unsigned cpu)
{
    if (cpu) return;
    registers(id, cpu);
    GArray *regs = qemu_plugin_get_registers();
    for (unsigned i = 0; i < regs->len; i++) {
        qemu_plugin_reg_descriptor d = g_array_index(regs, qemu_plugin_reg_descriptor, i);
        for (unsigned r = 0; r < EXTRA; r++) {
            if (strcmp(d.name, extra_names[r])) continue;
            if (extra[r]) bad++;
            extra[r] = d.handle;
        }
    }
    g_array_free(regs, TRUE);
    for (unsigned r = 0; r < EXTRA; r++) {
        if (!extra[r]) {
            fprintf(log_file, "missing %s\n", extra_names[r]);
            bad++;
        }
    }
    fflush(log_file);
}

static uint64_t read_reg(struct qemu_plugin_register *handle)
{
    uint64_t v = 0;
    g_byte_array_set_size(tmp, 0);
    int len = handle ? qemu_plugin_read_register(handle, tmp) : 0;
    if ((len != 4 && len != 8) || tmp->len != (unsigned)len) {
        bad++;
        return 0;
    }
    memcpy(&v, tmp->data, len);
    return v;
}

static uint64_t arg(unsigned n)
{
    return read_reg(extra[n]);
}

static bool copy_ram(uint64_t pa, void *ptr, size_t bytes)
{
    if (!bytes || bytes > (8u << 20) || pa < FIRST || pa > LIMIT - bytes ||
        pread(fd, ptr, bytes, pa - FIRST) != (ssize_t)bytes) {
        bad++;
        return false;
    }
    return true;
}

static uint64_t word(uint64_t pa)
{
    uint64_t v = 0;
    copy_ram(pa, &v, sizeof(v));
    return v;
}

static void digest_span(const char *label, uint64_t pa, unsigned bytes)
{
    uint8_t *buf = g_malloc(bytes);
    if (copy_ram(pa, buf, bytes)) {
        char *hash = g_compute_checksum_for_data(G_CHECKSUM_SHA256, buf, bytes);
        fprintf(log_file, "hash %s %s\n", label, hash);
        g_free(hash);
    }
    g_free(buf);
}

static void block(const char *label, uint64_t pa, unsigned bytes)
{
    if (!bytes || bytes > 65536) {
        bad++;
        return;
    }
    uint8_t *buf = g_malloc(bytes);
    if (copy_ram(pa, buf, bytes)) {
        fprintf(log_file, "%s %"PRIx64" ", label, pa);
        for (unsigned i = 0; i < bytes; i++) fprintf(log_file, "%02x", buf[i]);
        fputc('\n', log_file);
    }
    g_free(buf);
}

static void entry_state(void)
{
    unsigned el = (read_reg(handles[CPSR]) >> 2) & 3;
    fprintf(log_file, "boot %u %"PRIx64" %"PRIx64" %"PRIu64" %"PRIx64, el,
            arg(MIDR), arg(MPIDR), arg(HZ), read_reg(handles[el == 1 ? SCTLR1 : SCTLR2]));
    for (unsigned r = X0; r <= X3; r++) fprintf(log_file, " %"PRIx64, arg(r));
    fputc('\n', log_file);
    digest_span("firmware", FD_ENTRY, 8u << 20);
    digest_span("dt", DT_ADDR, 241386);
    boots++;
    fflush(log_file);
}

// DXE copies the HOB list. Bound the current copy by the enclosing
// BootServicesData descriptor, never by the PHIT's earlier absolute pointer.
static void hob_copy(uint64_t start, uint64_t length)
{
    uint64_t limit = 0;
    for (uint64_t i = 0; i < length; i += 48) {
        uint64_t record = module + 0xeaa8 + i;
        if ((uint32_t)word(record) != 4) continue;
        uint64_t base = word(record + 8), pages = word(record + 24);
        if (base < FIRST || base >= LIMIT || pages > (LIMIT - base) / PAGE) continue;
        if (base <= start && start < base + pages * PAGE) limit = base + pages * PAGE;
    }
    for (uint64_t offset = 0; limit && !(start & 7) && offset <= 65528 && start + offset + 8 <= limit;) {
        uint64_t header = word(start + offset);
        unsigned bytes = (header >> 16) & 0xffff;
        if (bytes < 8 || (bytes & 7) || bytes > limit - start - offset) break;
        offset += bytes;
        if ((header & 65535) == 65535 && bytes == 8) {
            block("hobs", start, offset);
            return;
        }
    }
    bad++;
}

static void report_hobs(uint64_t length)
{
    uint64_t count = word(system_table + 104);
    uint64_t table = word(system_table + 112);
    unsigned found = 0;
    for (unsigned i = 0; i < count && i < 64; i++) {
        uint64_t p = table + 24 * i;
        if (word(p) == UINT64_C(0x11d493d77739f24c) &&
            word(p + 8) == UINT64_C(0x4dc13f2790003a9a)) {
            hob_copy(word(p + 16), length);
            found++;
        }
    }
    if (found != 1 || count > 64) bad++;
}

static void report_stage(void)
{
    uint64_t len = word(module + 0xea98), stride = word(module + 0xeaa0);
    if (len > 65536 || !len || stride != 48 || len % stride || next_gcd != LIMIT ||
        next_at != ((stage == 1 || stage == 5) ? LIMIT : FIRST)) {
        bad++;
        return;
    }
    if (next_at == LIMIT) {
        fprintf(log_file, "at %"PRIx64" %"PRIx64" %u\n", run_at, next_at, last_attr);
        pass++;
    }
    block("state", module + 0xd258, 48);
    block("map", module + 0xeaa8, len);
    report_hobs(len);
    if (stage >= 3) block("acpi", word(module + 0xd258 + 32), PAGE);
    if (stage == 5) {
        block("system", system_table, 120);
        block("vendor", word(system_table + 24), 200);
    }
    fprintf(log_file, "end %u %u\n", stage, gcd_count);
    fflush(log_file);
}

static void gcd_result(void)
{
    uint64_t d[5];
    if (!resume || ++gcd_count > 4096 || arg(X0) || arg(X24) != next_gcd ||
        !copy_ram(arg(SP) + 216, d, sizeof(d)) || d[0] > next_gcd ||
        (next_gcd != FIRST && d[0] != next_gcd) || d[1] > UINT64_MAX - d[0] ||
        d[0] + d[1] <= next_gcd || ((d[0] | d[1]) & 4095)) {
        bad++;
        return;
    }
    uint64_t end = d[0] + d[1];
    if (end > LIMIT) end = LIMIT;
    fprintf(log_file, "gcd %"PRIx64" %"PRIx64" %u %"PRIx64" %"PRIx64"\n",
            next_gcd, end, (unsigned)d[4], d[2], d[3]);
    next_gcd = end;
}

static void par_result(void)
{
    uint64_t par = arg(X0), pa = arg(X6);
    unsigned attr = par & 1 ? 256 : par >> 56;
    unsigned fsc = (par >> 1) & 63;
    if (!resume || (stage != 1 && stage != 5) || next_at != pa || pa >= LIMIT ||
        (attr == 256 ? (fsc < 4 || fsc > 7 || (par & 0x300)) :
         ((par & UINT64_C(0x000ffffffffff000)) != pa))) {
        bad++;
        return;
    }
    if (pa > FIRST && attr != last_attr) {
        fprintf(log_file, "at %"PRIx64" %"PRIx64" %u\n", run_at, pa, last_attr);
        run_at = pa;
    }
    last_attr = attr;
    next_at += PAGE;
}

static bool candidate(uint64_t pc)
{
    unsigned offset = pc & 4095;
    if (pc == FD_ENTRY) return true;
    if (pc < FIRST + AUDIT || pc >= LIMIT) return false;
    if (offset == (AUDIT & 4095) || offset == (GCD_RETURN & 4095) ||
        offset == (PAR_RETURN & 4095)) return true;
    for (unsigned i = 0; i < 5; i++) if (offset == (returns[i] & 4095)) return true;
    return false;
}

static void point(unsigned cpu, void *data)
{
    uint64_t pc = (uintptr_t)data;
    if (done || bad) return;
    if (cpu || pc != read_reg(handles[PC])) {
        bad++;
        return;
    }
    if (pc == FD_ENTRY) {
        entry_state();
        return;
    }
    if (!module && (pc & 4095) == (AUDIT & 4095) &&
        word(pc) == UINT64_C(0x910003fda9ab7bfd) && word(pc + 8) == UINT64_C(0xaa0203f5a9025bf5)) {
        module = pc - AUDIT;
        if (boots != 1 || module > LIMIT - 0x20000) {
            bad++;
            return;
        }
        bds++;
        system_table = arg(X0);
        fprintf(log_file, "module %"PRIx64" %"PRIx64"\n", module, system_table);
        digest_span("code", module + 0x1000, 0xa000);
    }
    if (!module) return;
    if (pc == module + AUDIT) {
        if (resume || stage != ended || stage >= 5 || arg(X0) != system_table || arg(X1) != stage + 1) {
            bad++;
            return;
        }
        resume = arg(LR);
        if (resume != module + returns[stage]) {
            bad++;
            return;
        }
        stage++;
        next_at = next_gcd = run_at = FIRST;
        gcd_count = 0;
        fprintf(log_file, "start %u %"PRIx64"\n", stage, resume);
        snapshot();
    } else if (pc == module + GCD_RETURN) {
        gcd_result();
    } else if (pc == module + PAR_RETURN) {
        par_result();
    } else if (pc == resume) {
        if (arg(X0) || stage != ended + 1) {
            bad++;
            return;
        }
        snapshot();
        report_stage();
        resume = 0;
        ended++;
        done = ended == 5;
    }
}

static void access_data(unsigned cpu, qemu_plugin_meminfo_t info, uint64_t va, void *data)
{
    (void)data;
    if (done) return;
    if (cpu) other++;
    struct qemu_plugin_hwaddr *h = qemu_plugin_get_hwaddr(info, va);
    if (!h) {
        unknown++;
        return;
    }
    uint64_t pa = qemu_plugin_hwaddr_phys_addr(h);
    bool store = qemu_plugin_mem_is_store(info);
    if (pa != va) alias++;
    if (qemu_plugin_hwaddr_is_io(h)) {
        mmio++;
        return;
    }
    unsigned shift = qemu_plugin_mem_size_shift(info);
    if (shift > 4 || pa < FIRST || pa >= LIMIT || (1u << shift) > LIMIT - pa) {
        unknown++;
        return;
    }
    unsigned bytes = 1u << shift;
    if (!stage && !store && pa <= probe && probe < pa + bytes) reached = true;
    if (number && store) {
        stores++;
        if (tracked[(pa - FIRST) / PAGE] || tracked[(pa - FIRST + bytes - 1) / PAGE]) table_stores++;
    }
    observe(&page[(pa - FIRST) >> 12], pa, info, bytes, store);
    if ((pa & 4095) + bytes > 4096)
        observe(&page[((pa - FIRST) >> 12) + 1], (pa | 4095) + 1, info, 0, store);
}

static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    (void)id;
    if (done) return;
    uint64_t pc = qemu_plugin_tb_vaddr(tb);
    if (candidate(pc))
        qemu_plugin_register_vcpu_tb_exec_cb(tb, point, QEMU_PLUGIN_CB_R_REGS, (void *)(uintptr_t)pc);
    for (size_t i = 0; i < qemu_plugin_tb_n_insns(tb); i++)
        qemu_plugin_register_vcpu_mem_cb(qemu_plugin_tb_get_insn(tb, i), access_data,
                                        QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, NULL);
}

static void finish(qemu_plugin_id_t id, void *data)
{
    write_patterns(id, data);
    fprintf(log_file, "done %u %u %u %u %u\n", boots, stage, ended, pass, bad);
    fprintf(out, "done %u %u %"PRIu64" %"PRIu64"\n", number, table_errors, stores, table_stores);
    fclose(log_file);
    fclose(out);
    close(fd);
    g_byte_array_free(tmp, TRUE);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv)
{
    if (!info->system_emulation || strcmp(info->target_name, "aarch64") || info->version.cur != QEMU_PLUGIN_VERSION ||
        info->system.smp_vcpus != 8 || argc != 1 || strcmp(argv[0], "fixture=native") ||
        G_BYTE_ORDER != G_LITTLE_ENDIAN) return -1;
    fd = open("virt.ram", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    struct stat s;
    if (fd < 0 || fstat(fd, &s) || !S_ISREG(s.st_mode) || s.st_size != (off_t)(LIMIT - FIRST) ||
        s.st_uid != geteuid() || (s.st_mode & 077) || s.st_nlink != 1) return -1;
    out = fopen("maps.tsv", "wx");
    log_file = fopen("checkpoints.tsv", "wx");
    if (!out || !log_file) return -1;
    probe = DT_ADDR + 4;
    tmp = g_byte_array_new();
    qemu_plugin_register_vcpu_init_cb(id, identify);
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate);
    qemu_plugin_register_atexit_cb(id, finish, NULL);
    return 0;
}
