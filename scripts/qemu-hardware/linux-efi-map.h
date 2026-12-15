/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef LINUX_EFI_MAP_H
#define LINUX_EFI_MAP_H

struct linux_efi_kib {
    unsigned long long low, high, ssmr_reserved;
    unsigned long long candidate_absent, candidate_reachable, tail_efi;
    unsigned long long sspm_fixed, sspm_band;
};

int read_linux_efi_kib(struct linux_efi_kib *report);

#endif
