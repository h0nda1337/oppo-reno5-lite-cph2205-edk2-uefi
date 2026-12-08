/** @file
  Isolated CPH2205 and AAVMF RAM page diagnostic.
  SPDX-License-Identifier: BSD-2-Clause
**/
#ifndef OPPO_RAM_PAGE_LAB_H
#define OPPO_RAM_PAGE_LAB_H

#include <Uefi.h>

#define OPPO_RAM_LAB_LOW    0xd0000000ULL
#define OPPO_RAM_LAB_HIGH   0x100000000ULL
#define OPPO_RAM_LAB_BYTES  0x01000000ULL

typedef struct {
  EFI_PHYSICAL_ADDRESS Page[2];
  UINT64 ConventionalBytes;
} OPPO_RAM_PAGE_RESULT;

/** Test one EFI-owned page in each laboratory window. Return a diagnostic
    string on failure, or NULL after verification of both releases. */
CONST CHAR8 *OppoVerifyRamPages (EFI_SYSTEM_TABLE *System, OPPO_RAM_PAGE_RESULT *Result);

#endif
