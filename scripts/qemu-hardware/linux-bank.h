/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef OPPO_LINUX_BANK_H
#define OPPO_LINUX_BANK_H

#if !defined(HAVE_AUDIT_REPORT) || !defined(HAVE_TYPES_REPORT)
#error "BANK requires the validated AUDIT v2 handoff"
#endif

#include "linux-map-types.h"
#include <stddef.h>

/* Consume the already checked, disjoint EFI descriptors before they are freed. */
int prepare_linux_banks(const EFI_MEMORY_DESCRIPTOR *map, UINTN count,
                        const struct linux_efi_kib *kib);
/* PID 1 with 4 KiB pages, one CPU and the matching kernel build only. */
int report_linux_banks(char *report, size_t size, const struct linux_efi_kib *kib,
                       unsigned long long total);

#endif
