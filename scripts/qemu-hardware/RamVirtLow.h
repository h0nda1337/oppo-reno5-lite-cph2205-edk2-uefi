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
// Keep the original pin list and sweep unchanged. Input selects a consecutive
// subset of fixed 10 MiB tails, never a base address or a byte length.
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
  if (Tag[0] != 'Q' || Tag[1] != 'V' || Tag[2] != 'L' || Tag[3] != 1 ||
      (Count == 0 && First != 0) || First + Count > VIRT_LOW_COUNT ||
      (Count != 0 && Count != 17 && Count != 18 && Count != VIRT_LOW_COUNT) ||
      Plan->Count > ARRAY_SIZE (Plan->Free) - Count ||
      Plan->TotalBytes > MAX_UINT64 - Count * 10 * SIZE_1MB) return EFI_ACCESS_DENIED;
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
    OPPO_MEMORY_RANGE R = {0x57600000ULL + I * SIZE_16MB, 10 * SIZE_1MB};
    Plan->Free[Plan->Count++] = R;
    Plan->TotalBytes += R.Length;
  }
  return EFI_SUCCESS;
}
