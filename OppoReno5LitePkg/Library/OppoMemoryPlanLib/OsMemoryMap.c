/** @file
  Count general-purpose volatile RAM handed to an OS loader by an EFI map.
  SPDX-License-Identifier: BSD-2-Clause
**/
#include <Library/OppoMemoryPlanLib.h>

EFI_STATUS EFIAPI OppoCountOsMemory (
  CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes, UINTN Stride, UINT32 Version,
  OPPO_OS_MEMORY_TOTALS *Totals
  )
{
  OPPO_OS_MEMORY_TOTALS Result = {0};
  CONST UINT8 *Data = (CONST UINT8 *)Map;
  if (Map == NULL || Totals == NULL || ((UINTN)Map & 7) || Bytes == 0 ||
      Stride < sizeof (*Map) || (Stride & 7) || Bytes % Stride) return EFI_INVALID_PARAMETER;
  if (Version != EFI_MEMORY_DESCRIPTOR_VERSION) return EFI_UNSUPPORTED;
  for (UINTN I = 0; I < Bytes; I += Stride) {
    CONST EFI_MEMORY_DESCRIPTOR *D = (CONST VOID *)(Data + I);
    UINT64 Start = D->PhysicalStart;
    if ((Start & EFI_PAGE_MASK) || D->NumberOfPages == 0 ||
        D->NumberOfPages > (MAX_UINT64 - Start) / EFI_PAGE_SIZE) return EFI_COMPROMISED_DATA;
    UINT64 Length = EFI_PAGES_TO_SIZE (D->NumberOfPages);
    UINT64 End = Start + Length;
    for (UINTN J = 0; J < I; J += Stride) {
      CONST EFI_MEMORY_DESCRIPTOR *Other = (CONST VOID *)(Data + J);
      if (Other->PhysicalStart < End && Start < Other->PhysicalStart + EFI_PAGES_TO_SIZE (Other->NumberOfPages))
        return EFI_COMPROMISED_DATA;
    }

    if (!(D->Attribute & EFI_MEMORY_WB) || (D->Attribute & (EFI_MEMORY_RUNTIME | EFI_MEMORY_SP | EFI_MEMORY_NV)))
      continue;
    switch (D->Type) {
      case EfiConventionalMemory: Result.ConventionalBytes += Length; break;
      case EfiBootServicesCode:
      case EfiBootServicesData: Result.BootServicesBytes += Length; break;
      case EfiLoaderCode:
      case EfiLoaderData: Result.LoaderBytes += Length; break;
      default: continue;
    }
    CONST UINT64 Boundary = 0x100000000ULL;
    if (Start < Boundary) Result.LowBytes += MIN (End, Boundary) - Start;
    if (End > Boundary) Result.HighBytes += End - MAX (Start, Boundary);
  }
  *Totals = Result;
  return EFI_SUCCESS;
}
