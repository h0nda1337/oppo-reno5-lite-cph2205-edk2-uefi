/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef LINUX_BOOT_COUNTS_H
#define LINUX_BOOT_COUNTS_H

#include <stddef.h>

struct linux_boot_kib {
    unsigned long long present, reserved, cma, initrd_freed, init_freed, swiotlb;
#ifdef HAVE_MATCH_REPORT
    unsigned long long cma_base, swiotlb_base;
#endif
};

/* Parse a complete, unmodified klogctl snapshot before decoding its EFI map.
   Return zero on success, or -1 without modifying out. */
int parse_linux_boot_kib(const char *log, size_t length, struct linux_boot_kib *out);

#endif
