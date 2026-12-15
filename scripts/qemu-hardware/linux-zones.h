/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef LINUX_ZONES_H
#define LINUX_ZONES_H

#include <stdio.h>

struct linux_zone_kib {
    unsigned long long present, managed;
};

/* The caller checks for 4 KiB pages, opens /proc/zoneinfo and closes it.
   Return zero on success, otherwise -1 without changing the output. */
int read_linux_zones(FILE *source, struct linux_zone_kib *out);

#endif
