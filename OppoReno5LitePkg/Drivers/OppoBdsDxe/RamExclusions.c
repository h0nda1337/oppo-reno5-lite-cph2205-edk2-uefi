/** @file
  Cross-check CPH2205 exclusions without accessing any of their contents.
  SPDX-License-Identifier: BSD-2-Clause
**/
#include "RamExclusions.h"

typedef struct {
  UINT64 Base;
  UINT64 Length;
  EFI_GCD_MEMORY_TYPE Type;
} EXCLUSION;

#ifdef OPPO_LINUX_PREFIX_LAB
#include <OppoRamPageLab.h>
#define ADD_FENCE(I) {OPPO_RAM_BLOCK_BASE (I), SIZE_64KB, EfiGcdMemoryTypeNonExistent},
#endif
STATIC CONST EXCLUSION mExcluded[] = {
#ifdef OPPO_LINUX_SLOT_LAB
  {OPPO_SLOT_GUARD1_BASE, OPPO_SLOT_GUARD1_END - OPPO_SLOT_GUARD1_BASE, EfiGcdMemoryTypeNonExistent},
  {OPPO_SLOT_GUARD2_BASE, OPPO_SLOT_GUARD2_END - OPPO_SLOT_GUARD2_BASE, EfiGcdMemoryTypeNonExistent},
#endif
#ifdef OPPO_LINUX_EDGE_LAB
  {OPPO_DRAMC_RK1_BASE, EFI_PAGE_SIZE, EfiGcdMemoryTypeReserved},
#endif
#ifdef OPPO_LINUX_PREFIX_LAB
  OPPO_RAM_PREFIX_LIST (ADD_FENCE)
  {0xbe000000, 6 * SIZE_1MB, EfiGcdMemoryTypeNonExistent},
  {0xbf000000, 6 * SIZE_1MB, EfiGcdMemoryTypeNonExistent},
#endif
  {OPPO_SSPM_FIXED_BASE, OPPO_SSPM_FIXED_SIZE, EfiGcdMemoryTypeReserved},
  {OPPO_SSPM_BAND_BASE, OPPO_SSPM_BAND_SIZE, EfiGcdMemoryTypeNonExistent},
  {OPPO_SSMR_BASE, OPPO_SSMR_SIZE, EfiGcdMemoryTypeReserved}
};

STATIC BOOLEAN ExcludedFromHobs (CONST EFI_HOB_GENERIC_HEADER *Header, UINT64 Limit, UINT64 *Last)
{
  BOOLEAN Seen[ARRAY_SIZE (mExcluded)] = {FALSE};
  UINT64 Cursor = (UINTN)Header;
  if (!Header || Cursor % 8 || Cursor >= Limit || Limit - Cursor < sizeof (EFI_HOB_HANDOFF_INFO_TABLE) ||
      Header->HobType != EFI_HOB_TYPE_HANDOFF || Header->HobLength != sizeof (EFI_HOB_HANDOFF_INFO_TABLE))
    return FALSE;
  for (;;) {
    if (Limit - Cursor < sizeof (*Header)) return FALSE;
    Header = (CONST VOID *)(UINTN)Cursor;
    UINTN Size = Header->HobLength;
    if (Size < sizeof (*Header) || Size % 8 || Size > Limit - Cursor) return FALSE;
    if (Header->HobType == EFI_HOB_TYPE_END_OF_HOB_LIST) {
      if (Size != sizeof (*Header)) return FALSE;
      for (UINTN I = 0; I < ARRAY_SIZE (mExcluded); I++) {
        if (mExcluded[I].Type == EfiGcdMemoryTypeReserved && !Seen[I]) {
          *Last = mExcluded[I].Base;
          return FALSE;
        }
      }
      return TRUE;
    }
    UINT64 Base, Length;
    BOOLEAN Reserved = FALSE;
    if (Header->HobType == EFI_HOB_TYPE_RESOURCE_DESCRIPTOR) {
      CONST EFI_HOB_RESOURCE_DESCRIPTOR *R = (CONST VOID *)Header;
      if (Size < sizeof (*R)) return FALSE;
      Base = R->PhysicalStart;
      Length = R->ResourceLength;
      Reserved = R->ResourceType == EFI_RESOURCE_MEMORY_RESERVED;
    } else if (Header->HobType == EFI_HOB_TYPE_MEMORY_ALLOCATION) {
      CONST EFI_HOB_MEMORY_ALLOCATION *A = (CONST VOID *)Header;
      if (Size < sizeof (*A)) return FALSE;
      Base = A->AllocDescriptor.MemoryBaseAddress;
      Length = A->AllocDescriptor.MemoryLength;
    } else {
      Cursor += Size;
      continue;
    }
    if (Length > MAX_UINT64 - Base) return FALSE;
    for (UINTN I = 0; I < ARRAY_SIZE (mExcluded); I++) {
      CONST EXCLUSION *R = &mExcluded[I];
      if (!Length || Base >= R->Base + R->Length || Base + Length <= R->Base) continue;
      *Last = MAX (Base, R->Base);
      // SEC emits exactly one matching HOB per reservation. The low
      // band is omitted. All overlapping allocations are forbidden.
      if (!Reserved || Seen[I] || R->Type != EfiGcdMemoryTypeReserved ||
          Base != R->Base || Length != R->Length) return FALSE;
      Seen[I] = TRUE;
    }
    Cursor += Size;
  }
}

CONST CHAR8 *OppoCheckRamExclusions (
  CONST EFI_HOB_GENERIC_HEADER *Hobs, UINT64 HobLimit, EFI_DXE_SERVICES *Dxe,
  UINT64 (*ReadPar)(UINT64 Page), UINT64 *LastAddress
  )
{
  if (!Dxe || !Dxe->GetMemorySpaceDescriptor || !ReadPar || !LastAddress) return "missing exclusion services";
  *LastAddress = 0;
  if (!ExcludedFromHobs (Hobs, HobLimit, LastAddress)) return "excluded HOB";
  for (UINTN I = 0; I < ARRAY_SIZE (mExcluded); I++) {
    CONST EXCLUSION *R = &mExcluded[I];
    for (UINT64 Cursor = R->Base; Cursor < R->Base + R->Length; ) {
      EFI_GCD_MEMORY_SPACE_DESCRIPTOR D;
      *LastAddress = Cursor;
      if (Dxe->GetMemorySpaceDescriptor (Cursor, &D) != EFI_SUCCESS || D.GcdMemoryType != R->Type ||
          (D.Attributes & EFI_MEMORY_RUNTIME) || D.BaseAddress > Cursor || D.Length > MAX_UINT64 - D.BaseAddress ||
          D.BaseAddress + D.Length <= Cursor) return "excluded GCD";
      Cursor = D.BaseAddress + D.Length;
    }
  }
  for (UINTN I = 0; I < ARRAY_SIZE (mExcluded); I++) {
    CONST EXCLUSION *R = &mExcluded[I];
    for (UINT64 Page = R->Base; Page < R->Base + R->Length; Page += EFI_PAGE_SIZE) {
      *LastAddress = Page;
      if (!OppoTranslationAbsent (ReadPar (Page))) return "excluded MMU";
    }
  }
  *LastAddress = 0;
  return NULL;
}
