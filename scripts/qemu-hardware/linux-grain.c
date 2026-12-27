/* SPDX-License-Identifier: BSD-2-Clause */
/* Diskless GRAIN PID 1. Count pages via kernel interfaces, never through a
 * physical mapping. The framebuffer is the only device used for output. */
#define _GNU_SOURCE
#include <OppoRamPageLab.h>
#include <inttypes.h>
#include <linux/kernel-page-flags.h>
#include <sys/klog.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/utsname.h>
#include <unistd.h>
#include "linux-efi-record.h"

#ifndef OPPO_LINUX_GRAIN_LAB
#error GRAIN requires its own 64 KiB map validator
#endif
#define FIRST UINT64_C(0x40000000)
#define BOUNDARY UINT64_C(0x100000000)
#define STEP UINT64_C(65536)
#define COUNT (6U << 14)
#define MAX_DESC 256
#define PAGES_RESERVED (UINT64_C(1) << 32)
#define FLAGS (MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC)
#define KIB 1024
int show_linux_ram(const char *text);

struct measure {
    unsigned count, efi_low, efi_high, rt, acpi;
    unsigned early, present, boot, rd, init, swiotlb, cma;
    unsigned total, free, low, high, reserved, nopage, tails, slot, bad;
    uint32_t map_sig, page_sig;
    unsigned long long address;
};

/* FNV-1a for transcription and cross-boot comparisons only. */
static uint32_t fold(uint32_t s, uint64_t v, unsigned bytes)
{
    while (bytes--) {
        s = (s ^ (v & 255)) * UINT32_C(16777619);
        v >>= 8;
    }
    return s;
}

static int compare(const void *x, const void *y)
{
    uint64_t a = ((const EFI_MEMORY_DESCRIPTOR *)x)->PhysicalStart;
    uint64_t b = ((const EFI_MEMORY_DESCRIPTOR *)y)->PhysicalStart;
    return (a > b) - (a < b);
}

/* The final EFI key is unavailable from Linux. Check size, types, ownership,
 * endpoints and the actual bit coverage of every 64 KiB page instead. */
static int inspect_map(EFI_MEMORY_DESCRIPTOR *map, unsigned count,
                       uint16_t *usable, struct measure *m)
{
    OPPO_OS_MEMORY_TOTALS all;
    size_t bytes = count * sizeof(*map);
    if (OppoValidateGrainMap(map, bytes, sizeof(*map), 1) != EFI_SUCCESS ||
        OppoCountOsMemory(map, bytes, sizeof(*map), 1, &all) != EFI_SUCCESS)
        return -1;
    m->count = count;
    m->efi_low = all.LowBytes / KIB;
    m->efi_high = all.HighBytes / KIB;
    m->map_sig = UINT32_C(2166136261);
    qsort(map, count, sizeof(*map), compare);
    for (unsigned i = 0; i < count; ++i) {
        EFI_MEMORY_DESCRIPTOR *d = map + i;
        m->map_sig = fold(m->map_sig, d->Type, 4);
        m->map_sig = fold(m->map_sig, d->PhysicalStart, 8);
        m->map_sig = fold(m->map_sig, d->NumberOfPages, 8);
        m->map_sig = fold(m->map_sig, d->Attribute, 8);
        if (d->Type == EfiReservedMemoryType)
            continue;
        if (d->Attribute & EFI_MEMORY_RUNTIME) {
            m->rt += 4 * d->NumberOfPages;
            continue;
        }
        if (d->Type == EfiACPIReclaimMemory) {
            m->acpi += 4 * d->NumberOfPages;
            continue;
        }
        for (uint64_t n = 0; n < d->NumberOfPages; ++n) {
            uint64_t offset = d->PhysicalStart - FIRST + n * EFI_PAGE_SIZE;
            if (offset / STEP >= COUNT)
                return -1;
            usable[offset / STEP] |= 1u << ((offset / EFI_PAGE_SIZE) % 16);
        }
    }
    return m->rt == 2112 && m->acpi >= 12 &&
           m->efi_low + m->efi_high + m->rt + m->acpi == 4222708 ? 0 : -1;
}

static int boot_log(char *log, uint16_t *usable, struct measure *m)
{
    EFI_MEMORY_DESCRIPTOR map[MAX_DESC] = {0};
    unsigned long long size = 0, stride = 0, version = 0;
    unsigned count = 0, expected = 0;
    char *save = NULL;
    for (char *line = strtok_r(log, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *p = strstr(line, "efi: ");
        if (p) {
            p = trim(p + 5);
            if (!strcmp(p, "Processing EFI memory map:")) {
                if (expected || stride != 48 || version != 1 || !size ||
                    size % stride || size / stride > MAX_DESC)
                    return -1;
                expected = size / stride;
            } else if (!strncmp(p, "0x", 2)) {
                if (count >= expected || descriptor(p, map + count))
                    return -1;
                ++count;
            } else if (!strncmp(p, "MemMap ", 7)) {
                char *colon = strchr(p, ':');
                if (expected || !colon)
                    return -1;
                *colon++ = 0;
                const char *key = trim(p);
                unsigned long long *dest = NULL;
                if (!strcmp(key, "MemMap Address")) dest = &m->address;
                if (!strcmp(key, "MemMap Size")) dest = &size;
                if (!strcmp(key, "MemMap Desc. Size")) dest = &stride;
                if (!strcmp(key, "MemMap Desc. Version")) dest = &version;
                if (dest && (*dest || hex_value(trim(colon), dest) || !*dest))
                    return -1;
            }
        }
        if ((p = strstr(line, "Memory: ")) && isdigit((unsigned char)p[8])) {
            if (m->present || sscanf(p, "Memory: %uK/%uK available (%*[^)]", &m->early, &m->present) != 2)
                return -1;
            char *end = strstr(p, "K reserved, ");
            if (!end) return -1;
            while (end > p && isdigit((unsigned char)end[-1])) --end;
            if (sscanf(end, "%uK reserved, %uK cma-reserved)", &m->boot, &m->cma) != 2)
                return -1;
        }
        if ((p = strstr(line, "software IO TLB: mapped "))) {
            char *at = strrchr(p, '(');
            unsigned mb;
            if (!at || m->swiotlb || sscanf(at, "(%uMB)", &mb) != 1 || mb != 8)
                return -1;
            m->swiotlb = mb * 1024;
        }
        if ((p = strstr(line, "Freeing initrd memory: ")) &&
            (m->rd || sscanf(p, "Freeing initrd memory: %uK", &m->rd) != 1)) return -1;
        if ((p = strstr(line, "Freeing unused kernel memory: ")) &&
            (m->init || sscanf(p, "Freeing unused kernel memory: %uK", &m->init) != 1)) return -1;
    }
    if (!count || count != expected || m->address < BOUNDARY ||
        m->address > FIRST + STEP * COUNT - size || m->address % EFI_PAGE_SIZE != 64 ||
        !m->early || m->present != 4360128 ||
        !m->boot || m->boot >= m->present || m->early > m->present - m->boot ||
        m->cma || m->swiotlb != 8192 || !m->rd || m->rd > 2048 ||
        !m->init || m->init > 4096 || ((m->rd | m->init | m->boot) % 64))
        return -1;
    return inspect_map(map, count, usable, m);
}

/* Count all 98,304 granules, including holes. Only a fully usable set of
 * sixteen EFI pages may correspond to a Linux managed page. */
static int page_data(FILE *flags, const uint16_t *usable, struct measure *m)
{
    uint64_t values[512];
    m->page_sig = UINT32_C(2166136261);
    if (fseeko(flags, FIRST / STEP * sizeof(uint64_t), SEEK_SET))
        return -1;
    for (unsigned i = 0; i < COUNT; i += ARRAY_SIZE(values)) {
        if (fread(values, sizeof(*values), ARRAY_SIZE(values), flags) != ARRAY_SIZE(values))
            return -1;
        for (unsigned j = 0; j < ARRAY_SIZE(values); ++j) {
            uint64_t address = FIRST + STEP * (i + j);
            uint64_t f = values[j];
            unsigned cls = (f & PAGES_RESERVED ? 1u : 0u) |
                           (f & (UINT64_C(1) << KPF_NOPAGE) ? 2u : 0u);
            if (cls == 3 || (f & (UINT64_C(1) << KPF_OFFLINE)))
                return -1;
            m->page_sig = fold(m->page_sig, cls, 1);
            if (cls == 1) m->reserved += 64;
            else if (cls == 2) m->nopage += 64;
            else {
                if (usable[i + j] != UINT16_MAX) m->bad++;
                if (address < BOUNDARY) m->low += 64;
                else m->high += 64;
                if (address >= OPPO_SLOT_BASE && address < OPPO_SLOT_END)
                    m->slot += 64;
                if (address >= OPPO_RAM_BLOCK_BASE(0) && address < OPPO_RAM_BLOCK_BASE(OPPO_RAM_TAIL_COUNT) &&
                    (address % SIZE_16MB) >= SIZE_16MB - OPPO_RAM_TAIL_BYTES)
                    m->tails += 64;
            }
        }
    }
    return ferror(flags) ? -1 : 0;
}

static int counts(FILE *mem, FILE *zone, struct measure *m)
{
    char row[256];
    unsigned present = 0, managed = 0;
    while (fgets(row, sizeof row, mem)) {
        unsigned value;
        if (sscanf(row, "MemTotal: %u kB", &value) == 1) {
            if (m->total || !value) return -1;
            m->total = value;
        } else if (sscanf(row, "MemFree: %u kB", &value) == 1) {
            if (m->free || !value) return -1;
            m->free = value;
        } else if (sscanf(row, "CmaTotal: %u kB", &value) == 1 && value) return -1;
    }
    while (fgets(row, sizeof row, zone)) {
        unsigned value;
        if (sscanf(row, " present %u", &value) == 1) {
            if (value > COUNT - present) return -1;
            present += value;
        } else if (sscanf(row, " managed %u", &value) == 1) {
            if (value > COUNT - managed) return -1;
            managed += value;
        }
    }
    return ferror(mem) || ferror(zone) || !m->free || m->free > m->total || m->free % 64 ||
           m->total != m->low + m->high || m->total != managed * 64 || m->present != present * 64 ||
           m->total != m->present - m->boot + m->rd + m->init || m->bad ||
           m->total + m->reserved + m->nopage != 6 * 1024 * 1024 ? -1 : 0;
}

static int format(char *out, size_t len, const struct measure *m)
{
    int n = snprintf(out, len,
        "LINUX GRAIN KIB N %u P 64\n"
        "EFI %u L %u H %u\n"
        "MEM %u L %u H %u\n"
        "PFN %u USE %u BAD %u\n"
        "RSV %u NONE %u\n"
        "PRESENT %u BOOT %u\n"
        "RT %u ACPI %u LK 240\n"
        "RD %u INIT %u SW %u\n"
        "CMA %u TAIL %u SLOT %u\n"
        "CPU 1 FREE %u M %09llX\n"
        "EFI %08"PRIX32" PFN %08"PRIX32"\n"
        "RESET IN 60 SECONDS",
        m->count, m->efi_low + m->efi_high, m->efi_low, m->efi_high,
        m->total, m->low, m->high, COUNT, m->total / 64, m->bad,
        m->reserved, m->nopage, m->present, m->boot, m->rt, m->acpi,
        m->rd, m->init, m->swiotlb, m->cma, m->tails, m->slot, m->free, m->address,
        m->map_sig, m->page_sig);
    return n < 0 || (size_t)n >= len ? -1 : 0;
}

#ifndef GRAIN_TEST
static int board(void)
{
    struct utsname kernel;
    if (uname(&kernel) || strcmp(kernel.machine, "aarch64") ||
        strcmp(kernel.release, "6.12.117") || sysconf(_SC_PAGESIZE) != STEP)
        return -1;
    FILE *cpus = fopen("/sys/devices/system/cpu/online", "r");
    char names[16];
    if (!cpus) return -1;
    int valid = fgets(names, sizeof names, cpus) && !strcmp(names, "0\n") &&
                fgetc(cpus) == EOF && !ferror(cpus);
    fclose(cpus);
    if (!valid) return -1;
    FILE *in = fopen("/sys/firmware/acpi/tables/APIC", "rb");
    if (!in) return -1;
    uint8_t t[4096];
    size_t n = fread(t, 1, sizeof t, in);
    valid = feof(in) && !ferror(in);
    fclose(in);
    if (!valid || n < 44 || memcmp(t, "APIC", 4) || memcmp(t + 10, "OPNATVCPH2205 ", 14))
        return -1;
    uint32_t length;
    memcpy(&length, t + 4, sizeof length);
    unsigned sum = 0, cpu = 0, dist = 0;
    for (size_t i = 0; i < n; ++i) sum += t[i];
    if (sum % 256 || length != n) return -1;
    for (size_t i = 44; i < n; i += t[i + 1]) {
        if (n - i < 2 || t[i + 1] < 2 || t[i + 1] > n - i) return -1;
        if (t[i] == 11) {
            ++cpu;
        } else if (t[i] == 12) {
            uint64_t base;
            if (t[i + 1] < 16) return -1;
            memcpy(&base, t + i + 8, sizeof base);
            if (base != 0x0c000000) return -1;
            ++dist;
        }
    }
    return cpu == 8 && dist == 1 ? 0 : -1;
}

static const char *measure(char *report, size_t size)
{
    static uint16_t usable[COUNT];
    struct measure m = {0};
    int capacity = klogctl(10, NULL, 0);
    if (capacity <= 0 || capacity > 1 << 20) return "LOG SIZE";
    char *log = malloc((size_t)capacity + 1);
    if (!log) return "LOG ALLOC";
    int n = klogctl(3, log, capacity);
    if (n <= 0) {
        free(log);
        return "LOG READ";
    }
    log[n] = 0;
    int bad = boot_log(log, usable, &m);
    free(log);
    if (bad) return "EFI OR LOG";
    FILE *flags = fopen("/proc/kpageflags", "rb");
    if (!flags) return "NO PFN";
    bad = page_data(flags, usable, &m);
    fclose(flags);
    if (bad) return "FLAGS";
    if (m.bad) return "PFN OUTSIDE EFI";
    FILE *mem = fopen("/proc/meminfo", "r"), *zone = fopen("/proc/zoneinfo", "r");
    bad = !mem || !zone || counts(mem, zone, &m);
    if (mem) fclose(mem);
    if (zone) fclose(zone);
    if (bad) return "COUNTS";
    return format(report, size, &m) ? "TEXT" : NULL;
}

int main(int argc, char **argv)
{
    if (getpid() != 1) return 1;
    char report[512];
    const char *err = "MOUNT";
    if (!mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID | MS_NOEXEC, NULL) &&
        !mount("proc", "/proc", "proc", FLAGS, NULL) &&
        !mount("sysfs", "/sys", "sysfs", FLAGS, NULL)) {
        if (argc != 2 || strcmp(argv[1], "ram-grain")) err = "PROFILE";
        else if (board()) err = "BOARD";
        else err = measure(report, sizeof report);
    }
    if (err) snprintf(report, sizeof report, "FAIL GRAIN %s\nRESET IN 60 SECONDS", err);
    if (!show_linux_ram(report))
        sleep(60);
    reboot(RB_AUTOBOOT);
    for (;;) pause();
}
#endif
