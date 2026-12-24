/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef LINUX_EFI_MAP_H
#define LINUX_EFI_MAP_H
#ifdef HAVE_RAM_ACCOUNTING
#include "linux-boot-counts.h"
#define LINUX_BOOT_LOG_ERROR (-2)
#endif

struct linux_efi_kib {
    unsigned long long low, high, ssmr_reserved;
    unsigned long long candidate_absent, candidate_reachable, tail_efi;
    unsigned long long sspm_fixed, sspm_band;
    unsigned long long prefix_efi, split_efi;
    unsigned long long high_gap, high_held;
    unsigned long long rank_efi, rank_held;
#ifdef HAVE_PREFIX_REPORT
    unsigned long long fence_coverage;
#endif
#ifdef HAVE_EDGE_REPORT
    unsigned long long edge_low, edge_high, edge_acpi;
    unsigned int dramc_type;
#ifdef HAVE_SLOT_REPORT
    unsigned long long slot;
#endif
#endif
    unsigned long long high_other, high_flags;
    unsigned int high_type, high_count;
#ifdef HAVE_RAM_ACCOUNTING
    struct linux_boot_kib boot;
#endif
};

int read_linux_efi_kib(struct linux_efi_kib *report);

#endif
