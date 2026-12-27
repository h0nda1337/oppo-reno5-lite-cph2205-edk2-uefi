/** @file
  CPH2205 GRAIN diagnostic. Keep the LK ramdisk and device tree private.
  SPDX-License-Identifier: BSD-2-Clause
**/
#ifndef OPPO_GRAIN_LAB_H
#define OPPO_GRAIN_LAB_H

#include <Library/OppoMemoryPlanLib.h>

#define OPPO_GRAIN_RD_BASE   0x51c00000ULL
#define OPPO_GRAIN_RD_BYTES  0x1000ULL
#define OPPO_GRAIN_DT_BASE   0x57300000ULL
#define OPPO_GRAIN_DT_BYTES  0x3b000ULL

// Same TGran64 test as the arm64 EFI stub in Linux 6.12.
STATIC inline BOOLEAN OppoGrainCpu (UINT64 Mmfr0)
{
  return ((Mmfr0 >> 24) & 15) <= 7;
}

// Validate both original handoff entries and their 4 KiB-rounded SEC ranges.
// Do not widen even the reservations. The gaps after each range stay absent.
STATIC inline BOOLEAN OppoGrainBootData (CONST OPPO_BOOT_HANDOFF *H, CONST OPPO_EARLY_MEMORY_PLAN *P)
{
  if (!H || !P || H->ReservedCount > ARRAY_SIZE (H->Reserved) ||
      P->ProtectedCount != H->ReservedCount + 1 ||
      P->ProtectedCount > ARRAY_SIZE (P->Protected) ||
      P->ProtectedType[H->ReservedCount] != EfiBootServicesCode) return FALSE;
  UINT32 Seen = 0;
  for (UINTN I = 0; I < H->ReservedCount; I++) {
    if ((H->ReservedFlags[I] & OPPO_RESERVATION_BOOT_DATA) == 0) {
      if (P->ProtectedType[I] != EfiReservedMemoryType) return FALSE;
      continue;
    }
    OPPO_MEMORY_RANGE R = P->Protected[I];
    if (H->ReservedFlags[I] != OPPO_RESERVATION_BOOT_DATA ||
        P->ProtectedType[I] != EfiBootServicesData || !P->ProtectedWriteBack[I] ||
        H->Reserved[I].Base != R.Base) return FALSE;
    UINT32 Id;
    if (R.Base == OPPO_GRAIN_RD_BASE && R.Length == OPPO_GRAIN_RD_BYTES) Id = BIT0;
    else if (R.Base == OPPO_GRAIN_DT_BASE && R.Length == OPPO_GRAIN_DT_BYTES) Id = BIT1;
    else return FALSE;
    if ((Seen & Id) || H->Reserved[I].Length > R.Length ||
        H->Reserved[I].Length <= R.Length - EFI_PAGE_SIZE) return FALSE;
    Seen |= Id;
  }
  return Seen == (BIT0 | BIT1);
}

#endif
