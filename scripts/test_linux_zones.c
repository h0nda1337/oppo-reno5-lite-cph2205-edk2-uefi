/* SPDX-License-Identifier: BSD-2-Clause */
#define _GNU_SOURCE
#include "qemu-hardware/linux-zones.h"
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <string.h>
#include <unistd.h>

#define ZONE "Node 0, zone    DMA32\n"
#define COUNTS "  spanned  10\n  present  8\n  managed  6\n"
#define LARGE "  spanned 4611686018427387903\n  present 4611686018427387903\n  managed 4611686018427387902\n"

static void parse(const char *text, size_t size, int ok, unsigned long long present, unsigned long long managed)
{
    struct linux_zone_kib result = {11, 23};
    FILE *source = fmemopen((void *)text, size, "r");
    assert(source);
    assert(read_linux_zones(source, &result) == (ok ? 0 : -1));
    assert(result.present == present && result.managed == managed);
    assert(!fclose(source));
}

#define ACCEPT(text, p, m) parse(text, sizeof(text) - 1, 1, p, m)
#define REJECT(text) parse(text, sizeof(text) - 1, 0, 11, 23)

// Inject an I/O failure immediately after the last required line.
static ssize_t broken_read(void *cookie, char *buffer, size_t len)
{
    size_t *offset = cookie;
    size_t left = sizeof(ZONE COUNTS) - 1 - *offset;
    if (!left) {
        errno = EIO;
        return -1;
    }
    size_t n = len < left ? len : left;
    memcpy(buffer, ZONE COUNTS + *offset, n);
    *offset += n;
    return n;
}

static void test_errors(void)
{
    size_t offset = 0;
    FILE *source = fopencookie(&offset, "r", (cookie_io_functions_t){.read = broken_read});
    struct linux_zone_kib result = {11, 23};
    assert(source);
    assert(read_linux_zones(NULL, &result) == -1);
    assert(read_linux_zones(source, NULL) == -1);
    assert(read_linux_zones(source, &result) == -1 && ferror(source));
    assert(result.present == 11 && result.managed == 23);
    assert(!fclose(source));
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--host")) {
        FILE *source = fopen("/proc/zoneinfo", "r");
        struct linux_zone_kib result;
        assert(source && sysconf(_SC_PAGESIZE) == 4096);
        assert(!read_linux_zones(source, &result));
        assert(!fclose(source));
        printf("%llu %llu\n", result.present, result.managed);
        return 0;
    }
    assert(argc == 1);
    ACCEPT(ZONE COUNTS, 32, 24);
    ACCEPT("Node 0, zone      DMA\n  per-node stats\n      nr_kernel_stack 776\n"
           "  pages free     72\n        boost    0\n        spanned  128\n"
           "        present  98\n        managed  84\n        cma  64\n"
           "        protection: (0, 0, 0)\n  pagesets\n    cpu: 0\n    count: 7\n"
           ZONE COUNTS
           "Node 0, zone   Normal\n\tspanned 300\n\tpresent 280\n\tmanaged 280\n"
           "Node 0, zone  Movable\n  spanned 0\n  present 0\n  managed 0\n"
           "Node 0, zone   Device\n  spanned 1000\n  present 0\n  managed 0\n"
           "Node 17,\tzone  DMA32  \n\tspanned\t120 \n present  90\n managed  40\n"
           "Node 17, zone Normal\n" COUNTS, 484 * 4, 416 * 4);
    ACCEPT(ZONE "spanned 0\npresent 0\nmanaged 0\n", 0, 0);
    ACCEPT(ZONE LARGE, ULLONG_MAX - 3, ULLONG_MAX - 7);
    REJECT("");
    REJECT(COUNTS);
    REJECT(ZONE);
    REJECT(ZONE "spanned 100\npresent 99\n");
    REJECT(ZONE "present 9\nmanaged 1\n");
    REJECT(ZONE "spanned 4\nmanaged 1\n");
    REJECT(ZONE "spanned 5\npresent 5\nmanaged 4");
    REJECT(ZONE "spanned 4\npresent 2\nmanaged 4\n");
    REJECT(ZONE "spanned 4\npresent 5\nmanaged 4\n");
    REJECT(ZONE "spanned 4\npresent 4\npresent 4\nmanaged 2\n");
    REJECT(ZONE COUNTS "managed 3\n");
    REJECT(ZONE COUNTS ZONE COUNTS);
    REJECT(ZONE COUNTS "Node 0, zone Normal\n" COUNTS ZONE COUNTS);
    REJECT(ZONE COUNTS "Node 1, zone Normal\n" COUNTS ZONE COUNTS);
    REJECT(ZONE COUNTS "Node 1, zone Normal\n");
    REJECT(ZONE "spanned 5\npresent 5\nNode 1, zone Normal\n" COUNTS);
    REJECT("Node -1, zone Normal\n" COUNTS);
    REJECT("Node 0 zone Normal\n" COUNTS);
    REJECT("Node 2147483648, zone Normal\n" COUNTS);
    REJECT("Node 0, zone\n" COUNTS);
    REJECT("Node 0, zone Other\n" COUNTS);
    REJECT("Node 0, zone Normal garbage\n" COUNTS);
    REJECT(ZONE "spanned 9\npresent 8\nmanaged -1\n");
    REJECT(ZONE "spanned 9\npresent 8\nmanaged +1\n");
    REJECT(ZONE "spanned 9\npresent 8\nmanaged 7\0\n");
    REJECT(ZONE "spanned 9\npresent 8\nmanaged 7 KiB\n");
    REJECT(ZONE "spanned 9\npresent 8\nmanaged 7b\n");
    REJECT(ZONE "spanned 18446744073709551616\npresent 2\nmanaged 1\n");
    REJECT(ZONE "spanned 4611686018427387904\npresent 4611686018427387904\nmanaged 1\n");
    REJECT(ZONE LARGE "Node 1, zone DMA32\n" COUNTS);
    test_errors();
    puts("Linux zoneinfo: multi-node totals, empty zones, malformed counts, overflow and read failures checked.");
    return 0;
}
