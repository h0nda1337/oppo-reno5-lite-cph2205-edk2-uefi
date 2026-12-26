// SPDX-License-Identifier: BSD-2-Clause
// Snapshot the UEFI memory-map handoff on the fixed diskless virtual AUDIT boot.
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
// Checked independently against the EFI LoaderCode allocation, PE alignment,
// entry RVA and arm64 Image branch in the pinned guest image.
// This fixture has three known PE placements. A separate comparison of
// the original EFI allocation and the actual Image branch checks each PC.
static int native_fd, shifted;
#define STUB (shifted ? UINT64_C(0x19cba7610) : \
              native_fd ? UINT64_C(0x19cbb7610) : UINT64_C(0x19cbc7610))
#define PRIMARY ((native_fd && !shifted) ? UINT64_C(0x19cb240f0) : UINT64_C(0x1a57240f0))
#define DXE_BASE (native_fd ? UINT64_C(0x46faf000) : UINT64_C(0x46fb2000))
#define DXE_END (DXE_BASE + 0x27000)
#define CONFIG_MAX 64
#define TABLE_MAX 16384

static FILE *out;
static int fd;
static unsigned errors;
static GByteArray *tmp;
enum { X0, X1, X2, X3, X4, LR, CPSR, PC, SCTLR1, SCTLR2, NREG };
static const char *names[NREG] = {"x0", "x1", "x2", "x3", "x4", "x30", "cpsr", "pc", "SCTLR", "SCTLR_EL2"};
static struct qemu_plugin_register *handles[NREG];
static uint64_t system_table, get_map, exit_boot, return_pc, service, args[5];
static uint64_t map, map_bytes;
static unsigned calls, entered, exited, kernel;
// In the reuse fixture also observe every translated block from the start,
// gating the actual RAM sampling on entry to the kernel. The separate word
// observer checks the addresses and values of the workload itself.
static int reuse;
#define PFNS ((LIMIT - FIRST) >> 12)
static uint8_t access_mask[PFNS];
static uint64_t events[2], devices[2];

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

static uint64_t reg(unsigned index)
{
    unsigned bytes = index == CPSR ? 4 : 8;
    uint64_t v = 0;
    g_byte_array_set_size(tmp, 0);
    if (!handles[index] || qemu_plugin_read_register(handles[index], tmp) != (int)bytes || tmp->len != bytes)
        errors++;
    else
        memcpy(&v, tmp->data, bytes);
    return v;
}

static int read_ram(void *buf, uint64_t pa, size_t size)
{
    if (size && size <= TABLE_MAX && pa >= FIRST && pa <= LIMIT - size &&
        pread(fd, buf, size, pa - FIRST) == (ssize_t)size) return 1;
    errors++;
    return 0;
}

static uint64_t value(uint64_t pa, unsigned size)
{
    uint64_t data = 0;
    return read_ram(&data, pa, size) ? data : 0;
}

static void block(const char *name, uint64_t pa, uint64_t bytes)
{
    uint8_t data[TABLE_MAX];
    if (!read_ram(data, pa, bytes)) return;
    fprintf(out, "block %s %"PRIx64" %"PRIu64" ", name, pa, bytes);
    for (uint64_t i = 0; i < bytes; i++) fprintf(out, "%02x", data[i]);
    fputc('\n', out);
}

static void archive(uint64_t entry)
{
    uint64_t pa = value(entry, 8), size = value(entry + 8, 8);
    if (!size || size > (1 << 20)) {
        errors++;
        return;
    }
    GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
    uint8_t data[4096];
    for (uint64_t offset = 0; offset < size; offset += sizeof data) {
        size_t bytes = MIN(size - offset, sizeof data);
        if (!read_ram(data, pa + offset, bytes)) break;
        g_checksum_update(sum, data, bytes);
    }
    fprintf(out, "archive %"PRIx64" %"PRIx64" %"PRIu64" %s\n",
            entry, pa, size, g_checksum_get_string(sum));
    g_checksum_free(sum);
}

// What did the CPU actually read after reaching the arm64 primary entry?
// For each byte, bit 0 is a load, bit 1 a store and bit 2 a load before any store.
struct region {
    const char *name;
    uint64_t pa, size;
    uint8_t bytes[TABLE_MAX];
};
static struct region ranges[] = {{.name="map"}, {.name="mat"}, {.name="st"}};

static void observe(unsigned cpu, qemu_plugin_meminfo_t info, uint64_t va, void *data)
{
    (void)data;
    if (!kernel || errors) return;
    struct qemu_plugin_hwaddr *hw = qemu_plugin_get_hwaddr(info, va);
    if (!hw || cpu) {
        errors++;
        return;
    }
    bool store = qemu_plugin_mem_is_store(info);
    if (qemu_plugin_hwaddr_is_io(hw)) {
        if (reuse) {
            uint64_t pa = qemu_plugin_hwaddr_phys_addr(hw);
            if (pa >= FIRST && pa < LIMIT) errors++;
            devices[store]++;
        }
        return;
    }
    unsigned shift = qemu_plugin_mem_size_shift(info);
    if (shift > 4) {
        errors++;
        return;
    }
    uint64_t pa = qemu_plugin_hwaddr_phys_addr(hw);
    uint64_t end = pa + (1u << shift);
    if (reuse) {
        if (pa < FIRST || pa >= LIMIT || end > LIMIT) {
            errors++;
            return;
        }
        events[store]++;
        // Inclusive first and last page of an access of at most 16 bytes.
        uint8_t bit = 1u << store;
        access_mask[(pa - FIRST) >> 12] |= bit;
        access_mask[(end - FIRST - 1) >> 12] |= bit;
    }
    for (unsigned i = 0; i < G_N_ELEMENTS(ranges); i++) {
        struct region *r = &ranges[i];
        if (pa >= r->pa + r->size || end <= r->pa) continue;
        for (uint64_t p = MAX(pa, r->pa); p < MIN(end, r->pa + r->size); p++) {
            uint8_t *v = &r->bytes[p - r->pa];
            *v |= store ? 2 : (*v & 2) ? 1 : 5;
        }
    }
}

static void tables(void)
{
    uint64_t rs = value(system_table + 88, 8), bs = value(system_table + 96, 8);
    uint64_t count = value(system_table + 104, 8), config = value(system_table + 112, 8);
    if (!count || count > CONFIG_MAX) {
        errors++;
        return;
    }
    block("st", system_table, 120);
    block("rs", rs, 136);
    if (bs) block("bs", bs, 376);
    block("cfg", config, count * 24);
    for (uint64_t i = 0; i < count; i++) {
        uint64_t at = config + 24 * i;
        uint64_t prefix = value(at, 4), ptr = value(at + 16, 8);
        // The host checks the full GUIDs and links. Only the aggregate archive
        // digest leaves the callback. Never read beyond the pinned guest RAM.
        if (prefix == 0xdcfa911d) {
            uint64_t n = value(ptr + 4, 4), size = value(ptr + 8, 4);
            if (n && n <= 256 && size == 48) {
                ranges[1].pa = ptr;
                ranges[1].size = 16 + n * size;
                block("mat", ptr, ranges[1].size);
            }
            else errors++;
        }
        if (prefix == 0x5568e427) archive(ptr);
    }
}

static void map_block(void)
{
    if (map < FIRST + 40 || map_bytes > TABLE_MAX - 40 || !map_bytes) errors++;
    else block("map", map - 40, map_bytes + 40);
}

static void result(void)
{
    uint64_t status = reg(X0);
    fprintf(out, "result %"PRIx64" %"PRIx64"\n", return_pc, status);
    if (service == get_map) {
        uint64_t bytes = value(args[0], 8);
        fprintf(out, "output %"PRIu64" %"PRIu64" %"PRIu64" %"PRIu64"\n",
                bytes, status ? 0 : value(args[2], 8), value(args[3], 8), value(args[4], 4));
        if (!status) {
            map = args[1];
            map_bytes = bytes;
            map_block();
        }
    } else {
        if (status || exited) errors++;
        exited = 1;
        tables();
        map_block();
    }
    return_pc = 0;
}

static void event(unsigned cpu, void *data)
{
    uint64_t pc = (uintptr_t)data;
    if (kernel || errors || (pc != STUB && pc != PRIMARY && pc != get_map && pc != exit_boot && pc != return_pc))
        return;
    if (cpu || !pc || pc != reg(PC)) {
        errors++;
        return;
    }
    uint64_t el = (reg(CPSR) >> 2) & 3;
    uint64_t ctl = reg(el == 2 ? SCTLR2 : SCTLR1);
    if (pc == STUB) {
        if (entered++) errors++;
        system_table = reg(X1);
        uint64_t bs = value(system_table + 96, 8);
        get_map = value(bs + 56, 8);
        exit_boot = value(bs + 232, 8);
        fprintf(out, "stub %"PRIx64" %"PRIu64" %"PRIx64" %"PRIx64" %"PRIx64"\n",
                pc, el, ctl, reg(X0), system_table);
        tables();
    } else if (pc == PRIMARY) {
        if (!exited || return_pc) errors++;
        uint64_t fdt = reg(X0);
        fprintf(out, "kernel %"PRIx64" %"PRIu64" %"PRIx64" %"PRIx64" %"PRIx64" %"PRIx64" %"PRIx64"\n",
                pc, el, ctl, fdt, reg(X1), reg(X2), reg(X3));
        tables();
        map_block();
        block("fdt", fdt, GUINT32_FROM_BE((uint32_t)value(fdt + 4, 4)));
        ranges[0].pa = map;
        ranges[0].size = map_bytes;
        ranges[2].pa = system_table;
        ranges[2].size = 120;
        if (map_bytes > TABLE_MAX || !ranges[1].size) errors++;
        kernel = 1;
    } else if (pc == return_pc) {
        result();
    } else {
        if (return_pc || exited || ++calls > 12) {
            errors++;
            return;
        }
        return_pc = reg(LR);
        service = pc;
        fprintf(out, "call %"PRIx64" %"PRIu64" %"PRIx64, pc, el, return_pc);
        unsigned n = pc == get_map ? 5 : 2;
        for (unsigned i = 0; i < n; i++) {
            args[i] = reg(i);
            fprintf(out, " %"PRIx64, args[i]);
        }
        fputc('\n', out);
        if (pc == exit_boot) {
            tables();
            map_block();
        } else {
            fprintf(out, "capacity %"PRIu64"\n", value(args[0], 8));
        }
    }
    fflush(out);
}

// Keep callbacks at possible function and return sites even on blocks
// translated before the UEFI application receives the service pointers.
static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    (void)id;
    uint64_t pc = qemu_plugin_tb_vaddr(tb);
    if (exited || reuse) {
        for (size_t i = 0; i < qemu_plugin_tb_n_insns(tb); i++) {
            qemu_plugin_register_vcpu_mem_cb(qemu_plugin_tb_get_insn(tb, i), observe,
                                            QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, NULL);
        }
    }
    if (!kernel && ((pc >= DXE_BASE && pc < DXE_END) ||
                    (pc >= 0x19adf0000 && pc < 0x19d310000) || pc == PRIMARY))
        qemu_plugin_register_vcpu_tb_exec_cb(tb, event, QEMU_PLUGIN_CB_R_REGS, (void *)(uintptr_t)pc);
}

static void finish(qemu_plugin_id_t id, void *data)
{
    (void)id;
    (void)data;
    for (unsigned i = 0; i < G_N_ELEMENTS(ranges); i++) {
        struct region *r = &ranges[i];
        fprintf(out, "usage %s ", r->name);
        for (size_t k = 0; k < r->size && k < TABLE_MAX; k++) fputc('0' + r->bytes[k], out);
        fputc('\n', out);
    }
    if (reuse) {
        FILE *log = fopen("access.tsv", "wx");
        if (log) {
            fprintf(log, "data %"PRIu64" %"PRIu64" %"PRIu64" %"PRIu64"\n",
                    events[0], events[1], devices[0], devices[1]);
            for (unsigned i = 0, j; i < PFNS; i = j) {
                for (j = i + 1; j < PFNS && access_mask[i] == access_mask[j]; j++) {}
                fprintf(log, "%x %u\n", j, (unsigned)access_mask[i]);
            }
            fputs("end\n", log);
            if (fclose(log)) errors++;
        } else errors++;
    }
    fprintf(out, "done %u %u %u %u %u\n", entered, calls, exited, kernel, errors);
    fclose(out);
    close(fd);
    g_byte_array_free(tmp, TRUE);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv)
{
    if (!info->system_emulation || strcmp(info->target_name, "aarch64") || info->version.cur != QEMU_PLUGIN_VERSION ||
        info->system.smp_vcpus != 8 || argc != 1 ||
        G_BYTE_ORDER != G_LITTLE_ENDIAN) return -1;
    shifted = !strcmp(argv[0], "fixture=shifted");
    native_fd = shifted || !strcmp(argv[0], "fixture=native");
    reuse = !strcmp(argv[0], "fixture=reuse");
    if (!native_fd && !reuse && strcmp(argv[0], "fixture=exit")) return -1;
    fd = open("virt.ram", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    struct stat s;
    if (fd < 0 || fstat(fd, &s) || !S_ISREG(s.st_mode) || s.st_size != (off_t)(LIMIT - FIRST) ||
        s.st_uid != geteuid() || (s.st_mode & 077) || s.st_nlink != 1) return -1;
    out = fopen((native_fd || reuse) ? "exit.tsv" : "maps.tsv", "wx");
    if (!out) return -1;
    tmp = g_byte_array_new();
    qemu_plugin_register_vcpu_init_cb(id, registers);
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate);
    qemu_plugin_register_atexit_cb(id, finish, NULL);
    return 0;
}
