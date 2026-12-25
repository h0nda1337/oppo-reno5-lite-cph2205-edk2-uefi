/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Private QEMU/Linux fixture compiled into a disposable virt machine. */
#include "ram-devices.h"

static RamFixture oppo_fixture;
static MemoryRegion oppo_registers;

static void oppo_report(void)
{
    RamFixture *m = &oppo_fixture;
    const FixturePower *p = &m->power;
    const FixtureSd *s = &m->sd;

    fprintf(stderr, "RX-MMIO %u %u %u %u %u %u\n", m->reads, m->writes,
            m->wdt_off, m->plane_changed, m->pads, m->clocks);
    fprintf(stderr, "RX-RAILS %u %u %u %u %u %u %u %u %u %u\n", p->transfers,
            p->updates, fixture_i2c_restored(p), fixture_vmch(p), fixture_vmc(p),
            p->ldo[5], p->ldo[9], p->ldo[11], p->ldo[12], p->ldo[15]);
    fprintf(stderr, "RX-MSDC %u %u %u %u %u %u %u %u %u %u\n", s->commands,
            s->slow, s->fast, s->finished, s->high, s->words, s->width, s->cfg,
            s->last, s->crc_fault);
    static const char hex[] = "0123456789abcdef";
    char *bitmap = g_malloc(sizeof(s->covered) * 2 + 1);
    for (unsigned i = 0; i < sizeof(s->covered); i++) {
        bitmap[2 * i] = hex[s->covered[i] >> 4];
        bitmap[2 * i + 1] = hex[s->covered[i] & 15];
    }
    bitmap[2 * sizeof(s->covered)] = 0;
    fprintf(stderr, "RX-VOLUME %s\n", bitmap);
    g_free(bitmap);
    g_free((void *)s->image);
}

static uint64_t oppo_read(void *opaque, hwaddr addr, unsigned n)
{
    uint32_t v = 0;
    if (!fixture_access(opaque, false, addr + 0x10000000, n, &v)) {
        error_report("Unexpected RAM fixture read @0x%08x (%u bytes)",
                     0x10000000u + (unsigned)addr, n);
        exit(2);
    }
    return v;
}

static void oppo_write(void *opaque, hwaddr addr, uint64_t value, unsigned n)
{
    uint32_t v = value;
    if (!fixture_access(opaque, true, addr + 0x10000000, n, &v)) {
        error_report("Unexpected RAM fixture write @0x%08x (%u bytes, 0x%x)",
                     0x10000000u + (unsigned)addr, n, v);
        exit(2);
    }
}

static const MemoryRegionOps oppo_ops = {
    .read = oppo_read,
    .write = oppo_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8, .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 8, .unaligned = true },
};

static void oppo_ram_init(MachineState *machine, MemoryRegion *sysmem)
{
    uint8_t *data;
    struct stat st;
    int fd;
    const char *fault = getenv("RAM_LAB_FAULT");
    RamFixture *m = &oppo_fixture;
    size_t done = 0;

    if (machine->smp.cpus != 8 || machine->ram_size != (6ULL << 30)) {
        error_report("Synthetic RAM lab requires 8 CPUs and 6 GiB");
        exit(2);
    }
    if (lstat("linux.fat", &st) || !S_ISREG(st.st_mode) || st.st_size != SD_IMAGE_BYTES) {
        error_report("Expected a 64 MiB regular file named linux.fat");
        exit(2);
    }
    fd = open("linux.fat", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size != SD_IMAGE_BYTES) {
        error_report("Could not open regular image");
        exit(2);
    }
    data = g_malloc(SD_IMAGE_BYTES);
    while (done < SD_IMAGE_BYTES) {
        ssize_t count = read(fd, data + done, SD_IMAGE_BYTES - done);
        if (count <= 0) {
            error_report("Incomplete synthetic volume");
            exit(2);
        }
        done += count;
    }
    close(fd);
    fixture_setup(m, data);
    if (fault) {
        if (!strcmp(fault, "no-card-power")) {
            m->power.no_power_good = true;
        } else if (!strcmp(fault, "ldo-crc")) {
            m->power.corrupt_crc = true;
        } else if (!strcmp(fault, "pinmux")) {
            m->bad_pinmux = true;
        } else if (!strcmp(fault, "one-bit")) {
            m->sd.slow_only = true;
        } else if (!strcmp(fault, "data-crc")) {
            m->sd.inject_data_crc = true;
        } else {
            error_report("Unrecognized RAM fixture fault");
            exit(2);
        }
    }
    atexit(oppo_report);
    memory_region_init_io(&oppo_registers, OBJECT(machine), &oppo_ops, m,
                          "ram-lab-registers", 0x10000000);
    memory_region_add_subregion(sysmem, 0x10000000, &oppo_registers);
}
