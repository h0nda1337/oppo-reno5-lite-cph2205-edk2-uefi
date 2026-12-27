/** @file
  Disposable QEMU virt model of low memory. No physical admission policy.
  SPDX-License-Identifier: BSD-2-Clause
**/
#if !defined (OPPO_VIRT_REPLAY) || !defined (OPPO_LINUX_SLOT_LAB) || defined (OPPO_LINUX_AUDIT_LAB)
#error This model requires the guarded synthetic SLOT machine
#endif
#include <Library/OppoMemoryPlanLib.h>

// The model has no hardware clients of these pages. A real LK free
// record does not settle the dynamic SSPM, ADSP or SSMR requests.
#define VIRT_LOW_FIRST  0x57380000ULL
#define VIRT_LOW_END    0x76520000ULL
#define VIRT_LOW_COUNT  31U

STATIC EFI_STATUS EFIAPI VirtLowRecord (OPPO_MEMORY_RANGE R, VOID *Context)
{
  if (R.Base == VIRT_LOW_FIRST && R.Length == VIRT_LOW_END - VIRT_LOW_FIRST)
    ++*(UINTN *)Context;
  return EFI_SUCCESS;
}

// Append virtual system RAM after the ordinary SLOT planner has succeeded.
// V1 adds whole cells. V2 splits 18 cells. V3 splits 29 and uses all 101 plan entries.
// No version takes a user-supplied base address or byte length.
STATIC EFI_STATUS VirtLowWindows (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff, CONST OPPO_EARLY_MEMORY_PLAN *Early,
  OPPO_ADDITIONAL_MEMORY_PLAN *Plan
  )
{
  CONST VOID *Data;
  UINT32 Bytes;
  OPPO_LK_MEMORY_INVENTORY Inventory;
  UINTN Matches = 0;
  if (OppoFdtProperty (View, "/chosen", "oppo-lab,virt-low-windows", &Data, &Bytes) != EFI_SUCCESS ||
      Bytes != 6) return EFI_ACCESS_DENIED;
  CONST UINT8 *Tag = Data;
  UINTN First = Tag[4], Count = Tag[5];
  if (Tag[0] != 'Q' || Tag[1] != 'V' || Tag[2] != 'L') return EFI_ACCESS_DENIED;
#ifdef OPPO_VIRT_LOW_GUARD
#ifdef OPPO_VIRT_PLAN_LIMIT
  STATIC_ASSERT (OPPO_MAX_ADDITIONAL_RANGES == 43 + 2 * 29, "Unexpected plan capacity");
  if (Tag[3] != 3 || First != 1 || Count != 29) return EFI_ACCESS_DENIED;
#else
  if (Tag[3] != 2 || First != 9 || Count != 18) return EFI_ACCESS_DENIED;
#endif
  if (Plan->Count != 43 || Plan->TotalBytes != 4148980ULL * 1024 ||
      2 * Count > ARRAY_SIZE (Plan->Free) - Plan->Count) return EFI_ACCESS_DENIED;
#else
  if (Tag[3] != 1 ||
      (Count == 0 && First != 0) || First + Count > VIRT_LOW_COUNT ||
      (Count != 0 && Count != 17 && Count != 18 && Count != VIRT_LOW_COUNT) ||
      Plan->Count > ARRAY_SIZE (Plan->Free) - Count ||
      Plan->TotalBytes > MAX_UINT64 - Count * 10 * SIZE_1MB) return EFI_ACCESS_DENIED;
#endif
  EFI_STATUS Status = OppoVisitLkFreePages (View, Handoff, Early, VirtLowRecord, &Matches, &Inventory);
  if (Status != EFI_SUCCESS || Matches != 1 || Inventory.FreeCount != 14 || Inventory.OwnerCount != 23)
    return EFI_ACCESS_DENIED;
  for (UINTN I = 0; I < Plan->Count; I++) {
    OPPO_MEMORY_RANGE R = Plan->Free[I];
    if (!R.Length || R.Base > MAX_UINT64 - R.Length ||
        (R.Base < VIRT_LOW_END && VIRT_LOW_FIRST < R.Base + R.Length))
      return EFI_ACCESS_DENIED;
  }
  for (UINTN I = First; I < First + Count; I++) {
#ifdef OPPO_VIRT_LOW_GUARD
    UINT64 Base = 0x57600000ULL + I * SIZE_16MB;
    Plan->Free[Plan->Count++] = (OPPO_MEMORY_RANGE){Base, 5 * SIZE_1MB};
    Plan->Free[Plan->Count++] = (OPPO_MEMORY_RANGE){
      Base + 5 * SIZE_1MB + EFI_PAGE_SIZE, 5 * SIZE_1MB - EFI_PAGE_SIZE
    };
    Plan->TotalBytes += 10 * SIZE_1MB - EFI_PAGE_SIZE;
#else
    OPPO_MEMORY_RANGE R = {0x57600000ULL + I * SIZE_16MB, 10 * SIZE_1MB};
    Plan->Free[Plan->Count++] = R;
    Plan->TotalBytes += R.Length;
#endif
  }
  return EFI_SUCCESS;
}
