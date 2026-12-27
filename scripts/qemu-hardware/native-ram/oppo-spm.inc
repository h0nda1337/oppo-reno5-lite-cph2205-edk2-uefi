/* SPDX-License-Identifier: GPL-2.0-or-later */
/* SEC-only synthetic register model. No SD, rails or external image. */
static MemoryRegion oppo_spm_regs;
static unsigned spm_steps, spm_wdt;
static enum { MODEL_STEADY, MODEL_PULSE, MODEL_BAD, MODEL_REJECT } spm_case;

static void spm_report(void)
{
    fprintf(stderr, "SPM-MODEL %u %u\n", spm_steps, spm_wdt);
}

static uint64_t spm_read(void *opaque, hwaddr reg, unsigned n)
{
    static const unsigned seq[] = {
        0x6160, 0x6164, 0x6318, 0x6320, 0x1220, 0x1228, 0x1250, 0x1258,
        0x6110, 0x6114, 0x6118, 0x611c, 0x6120
    };
    static const uint32_t steady[] = {
        0x4308, 0x4308, 2, 18, 0x46098, 0x46098, 0x440, 0x440,
        0x80000840, 0x40000000, 0x40000, 0x100, 0x80
    };
    unsigned i = spm_steps % ARRAY_SIZE(seq);
    unsigned k = spm_steps / ARRAY_SIZE(seq);
    uint32_t v = steady[i];

    if (reg == 0x7000 && n == 4 && (spm_wdt == 0 || spm_wdt == 2)) {
        return ++spm_wdt == 1 ? 1 : 0;
    }
    if (spm_wdt != 3 || n != 4 || reg != seq[i] || k >= 257 || spm_case == MODEL_REJECT) {
        error_report("Unexpected SPM fixture read");
        exit(2);
    }
    ++spm_steps;
    if (spm_case == MODEL_PULSE) {
        if (k == 128 && i == 4) {
            v ^= 0x80;
        }
        if ((k == 0 || k == 256) && i == 8) {
            v ^= 0x8c0;
        }
        if (k & 1) {
            static const uint32_t extra[] = { 0, 0x80004, 0x808, 0x80000, 0x1000000 };
            if (i >= 8) {
                v |= extra[i - 8];
            }
        }
    } else if (spm_case == MODEL_BAD && k == 64 && i == 10) {
        return UINT32_MAX;
    }
    return v;
}

static void spm_write(void *opaque, hwaddr reg, uint64_t v, unsigned n)
{
    /* Only the existing SEC watchdog sequence is accepted. */
    if (n != 4 || reg != 0x7000 || v != 0x22000000 || spm_wdt != 1) {
        error_report("Unexpected write in the SPM fixture");
        exit(2);
    }
    ++spm_wdt;
}

static const MemoryRegionOps spm_ops = {
    .read = spm_read,
    .write = spm_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8, .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 8, .unaligned = true },
};

static void oppo_ram_init(MachineState *machine, MemoryRegion *sysmem)
{
    const char *scenario = getenv("OPPO_SPM_MODEL");
    if (!scenario || machine->smp.cpus != 8 || machine->ram_size != (6ULL << 30)) {
        error_report("Expected an SPM test name, eight CPUs and six GiB");
        exit(2);
    }
    if (!strcmp(scenario, "steady")) {
        spm_case = MODEL_STEADY;
    } else if (!strcmp(scenario, "pulse")) {
        spm_case = MODEL_PULSE;
    } else if (!strcmp(scenario, "bad")) {
        spm_case = MODEL_BAD;
    } else if (!strcmp(scenario, "reject")) {
        spm_case = MODEL_REJECT;
    } else {
        error_report("Unknown SPM fixture");
        exit(2);
    }
    atexit(spm_report);
    memory_region_init_io(&oppo_spm_regs, OBJECT(machine), &spm_ops, NULL,
                          "oppo-spm-model", 0x10000000);
    memory_region_add_subregion(sysmem, 0x10000000, &oppo_spm_regs);
}
