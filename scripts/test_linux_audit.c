/* SPDX-License-Identifier: BSD-2-Clause */
#define _GNU_SOURCE
#include "qemu-hardware/linux-efi-map.c"
#include <assert.h>

struct row { char kind; UINT32 stage, type; UINT64 base, end, attr; };
#include "ram-audit-fixture.inc"

static int changed(const char *needle, const char *replacement, struct linux_efi_kib *r)
{
    char log[sizeof final_log];
    memcpy(log, final_log, sizeof log);
    char *pos = strstr(log, needle);
    assert(pos && strlen(needle) == strlen(replacement));
    memcpy(pos, replacement, strlen(replacement));
    return count_map(log, strlen(log), r);
}

int main(void)
{
    struct linux_efi_kib r = {0};
    char *args[] = {"init", "ram-audit", "64", "34", "171", "3145728", "3791336", "4000000",
                    TEST_RSDP, TEST_TOKEN};
    assert(ARRAY_SIZE(rows) > 20 && ARRAY_SIZE(args) == 10);
    assert(parse_linux_audit(9, args, &r.audit));
    for (size_t i = 1; i < ARRAY_SIZE(args); ++i) {
        char *saved = args[i];
        const char *bad[] = {"", "0", "-1", "4294967297", " 1", "1A"};
        for (size_t j = 0; j < ARRAY_SIZE(bad); ++j) {
            args[i] = (char *)bad[j];
            assert(parse_linux_audit(10, args, &r.audit));
        }
        args[i] = saved;
    }
    const char *bad_tokens[] = {
        "10000000005",              // zero length
        "10000000015",              // missing runtime data
        "1000000001510000000016",   // overlapping types
        "0fff000001510000000016",   // low
        "1bfff00002510000000016",   // beyond DRAM
        "1000000001510001000017"    // conventional
    };
    for (size_t i = 0; i < ARRAY_SIZE(bad_tokens); ++i) {
        args[9] = (char *)bad_tokens[i];
        assert(parse_linux_audit(10, args, &r.audit));
    }
    args[9] = TEST_TOKEN;
    assert(!parse_linux_audit(10, args, &r.audit));
    assert(!changed("MemMap", "MemMap", &r));
    assert(!r.types.flags && r.types.wb == 4360368 && r.audit.map_kib == 8);
    assert(changed("0x00000001bfff9040", "0x00000001bfff8040", &r));
    assert(changed("0x00000001bfff9040", "0x00000001bffff040", &r));
    assert(changed("0x00000001bfff9040", "0xffffffffffffffff", &r));
    assert(changed("ACPI 2.0=", "ACPI 1.0=", &r));
    assert(changed("Runtime Data", "Runtime Code", &r));
    assert(changed("ACPI Reclaim", "Conventional", &r));
    assert(changed("WB|UC", "WB|  ", &r));
    assert(changed("MemMap Address", "MemMap Unknown", &r));
    assert(changed("MemMap Desc. Size : 0x30", "MemMap Desc. Size : 0x38", &r));
    r.audit.rsdp += 4096;
    assert(changed("MemMap", "MemMap", &r));
    r.audit.rsdp -= 4096;
    r.audit.runtime[0].base += 65536;
    assert(changed("MemMap", "MemMap", &r));
    puts("Linux receipt, runtime, RSDP and memory map allocation checks passed");
    return 0;
}
