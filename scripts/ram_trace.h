/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef OPPO_RAM_TRACE_H
#define OPPO_RAM_TRACE_H

#include <stdio.h>
#define RAM_TRACE_MAX  (1024 * 1024)

/* Read-only, non-blocking, bounded collection. No global log clear. */
int collect_ram_trace(FILE *out);
#endif
