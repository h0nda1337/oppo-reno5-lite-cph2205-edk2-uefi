/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef LINUX_MAP_TYPES_H
#define LINUX_MAP_TYPES_H

#if !defined(HAVE_SLOT_REPORT) || !defined(HAVE_RAM_ACCOUNTING)
#error "The TYPES screen requires the SLOT accounting profile"
#endif

#include <OppoRamPageLab.h>
#include "linux-efi-map.h"

/* Call only after validating the complete map and computing SLOT controls. */
int count_linux_types(const EFI_MEMORY_DESCRIPTOR *map, UINTN count, const OPPO_OS_MEMORY_TOTALS *totals,
                      struct linux_efi_kib *report);

#ifdef HAVE_AUDIT_REPORT
int compare_linux_audit(const EFI_MEMORY_DESCRIPTOR *map, UINTN count, UINT64 rsdp,
                        UINT64 address, UINT64 size, struct linux_efi_kib *result);
#endif

enum {
    BAD_PLAN_WB = 1, BAD_FIXED = 2, BAD_SSMR = 4, BAD_BUFFER = 8,
    UNLISTED_RAM = 16, OFF_BOARD = 32, BAD_CONTROL = 64, BAD_TYPE = 128
};

#endif
