/* SPDX-License-Identifier: BSD-2-Clause */
#include "qemu-hardware/linux-boot-counts.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define POOL "software IO TLB: mapped [mem 0x00000000f8000000-0x00000000fc000000] (64MB)\n"
#define MEMORY "Memory: 3931504K/4194304K available (15744K kernel code, 3822K rwdata, " \
               "13988K rodata, 3136K init, 938K bss, 193556K reserved, 65536K cma-reserved)\n"
#define INITRD "Freeing initrd memory: 320K\n"
#define INIT "Freeing unused kernel memory: 3136K\n"
#define SAMPLE POOL MEMORY INITRD INIT

static void check(const char *log, size_t length)
{
    struct linux_boot_kib r;
    assert(!parse_linux_boot_kib(log, length, &r));
    assert(r.present == 4194304 && r.reserved == 193556 && r.cma == 65536);
    assert(r.swiotlb == 65536 && r.initrd_freed == 320 && r.init_freed == 3136);
    assert(r.present - r.reserved + r.initrd_freed + r.init_freed == 4004204);
}

static void reject(const char *log, size_t length)
{
    struct linux_boot_kib r;
    unsigned char before[sizeof(r)];
    memset(&r, 0xa5, sizeof(r));
    memcpy(before, &r, sizeof(r));
    assert(parse_linux_boot_kib(log, length, &r) < 0 && !memcmp(before, &r, sizeof(r)));
}

static void replace(const char *key, const char *value)
{
    char data[1024];
    static const char source[] = SAMPLE;
    const char *p = strstr(source, key);
    assert(p);
    int n = snprintf(data, sizeof(data), "%.*s%s%s", (int)(p - source), source, value, p + strlen(key));
    assert(n > 0 && (size_t)n < sizeof(data));
    reject(data, n);
}

static void captured(const char *path)
{
    FILE *f = fopen(path, "rb");
    assert(f && !fseek(f, 0, SEEK_END));
    long length = ftell(f);
    assert(length > 0 && length < 1024 * 1024 && !fseek(f, 0, SEEK_SET));
    char *data = malloc(length);
    assert(data && fread(data, 1, length, f) == (size_t)length && !fclose(f));
    check(data, length);
    free(data);
    puts("ACPI QEMU 4 GiB boot log: 4004204 KiB after the two releases.");
}

int main(int argc, char **argv)
{
    static const char klog[] =
        "<6>[    0.000000] software IO TLB: area num 2.\n"
        "<6>[    0.000000] " POOL
        "<6>[    0.102311] " MEMORY
        "<5>other: " INITRD
        "<6>[   73.627862] " INITRD
        "<6>[   82.150144] " INIT;
    check(klog, sizeof(klog) - 1);
    check(SAMPLE, sizeof(SAMPLE) - 1);
    struct linux_boot_kib r;
    const char reduced[] = "<6>software IO TLB: mapped [mem 0x100000000-0x102000000] (32MB)\r\n"
                           MEMORY INITRD INIT;
    assert(!parse_linux_boot_kib(reduced, sizeof(reduced) - 1, &r) && r.swiotlb == 32768);
    assert(parse_linux_boot_kib(klog, sizeof(klog) - 1, NULL) < 0);
    reject(NULL, 1);
    reject(klog, (size_t)-1);
    reject(klog, sizeof(klog)); // NUL is not part of a klogctl record.
    for (size_t n = 0; n < sizeof(klog) - 1; ++n)
        reject(klog, n);
    const char *extra[] = {SAMPLE MEMORY, SAMPLE INIT, SAMPLE INITRD, SAMPLE POOL,
                           MEMORY POOL INITRD INIT, POOL MEMORY INIT INITRD,
                           POOL INITRD INIT, MEMORY INITRD INIT, POOL MEMORY INIT};
    for (unsigned i = 0; i < sizeof(extra) / sizeof(*extra); ++i)
        reject(extra[i], strlen(extra[i]));
    replace("64MB", "63MB");
    replace("fc000000", "f8000000");
    replace("fc000000", "f7000000");
    replace("fc000000", "fc000001");
    replace("f8000000", "f8000001");
    replace("00000000fc000000", "10000000000000000");
    replace("Memory:", "junk Memory:");
    replace("3931504K", "4000000K");
    replace("4194304K", "18446744073709551616K");
    replace("4194304K", "18446744073709551612K");
    replace("4194304K", "-4194304K");
    replace("4194304K", "4194305K");
    replace("193556K", "4194304K");
    replace("193556K", "65536K");
    replace("65536K cma", "4194304K cma");
    replace("3822K", "3822M");
    replace("13988K", "18446744073709551615K");
    replace("3136K init", "3132K init");
    replace("320K", "0K");
    replace("320K", "320K extra");
    replace("320K", "+320K");
    replace("320K", "321K");
    replace("320K", "18446744073709551612K");
    replace("320K", "125000K");
    assert(argc == 1 || argc == 2);
    if (argc == 2)
        captured(argv[1]);
    puts("Linux boot counters: prefixes, bounds, order, losses, duplicate rows and SWIOTLB checked.");
    return 0;
}
