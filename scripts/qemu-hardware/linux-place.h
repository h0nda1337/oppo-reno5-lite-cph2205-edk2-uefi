/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef OPPO_LINUX_PLACE_H
#define OPPO_LINUX_PLACE_H

#if !defined(HAVE_AUDIT_REPORT) || !defined(HAVE_TYPES_REPORT) || defined(HAVE_BANK_REPORT)
#error "PLACE needs AUDIT v2 without the BANK load"
#endif
#include "linux-map-types.h"
#include <stddef.h>

/* Capture only the physical fields printed by the kernel after validating the AUDIT receipt. */
int prepare_linux_place(const EFI_MEMORY_DESCRIPTOR *map, UINTN count, UINT64 map_address,
                        const struct linux_efi_kib *kib);
int report_linux_place(char *report, size_t length, const struct linux_efi_kib *kib,
                       unsigned long long total);
#endif
