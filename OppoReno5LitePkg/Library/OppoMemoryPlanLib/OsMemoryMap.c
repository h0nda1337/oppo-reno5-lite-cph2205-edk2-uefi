/** @file
  Count general-purpose volatile RAM handed to an OS loader by an EFI map.
  SPDX-License-Identifier: BSD-2-Clause
**/
#include <OppoRamPageLab.h>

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

STATIC EFI_STATUS CheckLinuxMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                 UINTN Stride, UINT32 Version, BOOLEAN High, BOOLEAN Pinned, BOOLEAN Rank)
{
  OPPO_OS_MEMORY_TOTALS Totals;
  EFI_STATUS Status = OppoCountOsMemory (Map, Bytes, Stride, Version, &Totals);
  if (Status != EFI_SUCCESS) return Status;
  UINT64 Reserved = 0, Fixed = 0, Verified = 0, HighBytes = 0, RankBytes = 0;
  // The full map is already proven disjoint, including reserved descriptors.
  // Every 16 MiB aligned placement touching a tail must cover its 6 MiB
  // prefix. Accept only holes or explicitly reserved descriptors there.
  for (UINTN I = 0; I < Bytes; I += Stride) {
    CONST EFI_MEMORY_DESCRIPTOR *D = (CONST VOID *)((CONST UINT8 *)Map + I);
    UINT64 Start = D->PhysicalStart, End = Start + EFI_PAGES_TO_SIZE (D->NumberOfPages);
    // This profile never publishes any descriptor inside the low band.
    // Even an unexpected reserved descriptor indicates a different layout.
    if (Start < OPPO_SSPM_BAND_BASE + OPPO_SSPM_BAND_SIZE && End > OPPO_SSPM_BAND_BASE)
      return EFI_ACCESS_DENIED;
    if (Start < OPPO_RANK_WINDOW_END && End > OPPO_RANK_WINDOW_BASE) {
      if (!Rank || D->Type != (UINT32)(Pinned ? EfiLoaderData : EfiConventionalMemory) ||
          (D->Attribute & (EFI_MEMORY_RP | EFI_MEMORY_RO | EFI_MEMORY_WP)) ||
          OppoCountOsMemory (D, Stride, Stride, Version, &Totals) != EFI_SUCCESS || !Totals.LowBytes)
        return EFI_ACCESS_DENIED;
      RankBytes += MIN (End, OPPO_RANK_WINDOW_END) - MAX (Start, OPPO_RANK_WINDOW_BASE);
    }
    if (Start < OPPO_SSMR_BASE && End > OPPO_HIGH_GAP_BASE) {
      if (!High || (Pinned && D->Type != EfiLoaderData) ||
          (D->Attribute & (EFI_MEMORY_RP | EFI_MEMORY_RO | EFI_MEMORY_WP)) ||
          OppoCountOsMemory (D, Stride, Stride, Version, &Totals) != EFI_SUCCESS || !Totals.HighBytes)
        return EFI_ACCESS_DENIED;
      HighBytes += MIN (End, OPPO_SSMR_BASE) - MAX (Start, OPPO_HIGH_GAP_BASE);
    }
    BOOLEAN ReservedOnly = D->Type == EfiReservedMemoryType && !(D->Attribute & EFI_MEMORY_RUNTIME);
    if (Start < OPPO_SSPM_FIXED_BASE + OPPO_SSPM_FIXED_SIZE && End > OPPO_SSPM_FIXED_BASE) {
      if (!ReservedOnly) return EFI_ACCESS_DENIED;
      Fixed += MIN (End, OPPO_SSPM_FIXED_BASE + OPPO_SSPM_FIXED_SIZE) - MAX (Start, OPPO_SSPM_FIXED_BASE);
    }
    if (Start < OPPO_SSMR_BASE + OPPO_SSMR_SIZE && End > OPPO_SSMR_BASE) {
      if (!ReservedOnly) return EFI_ACCESS_DENIED;
      Reserved += MIN (End, OPPO_SSMR_BASE + OPPO_SSMR_SIZE) - MAX (Start, OPPO_SSMR_BASE);
    }
    if (ReservedOnly) continue;
    for (UINTN J = 0; J < OPPO_RAM_TAIL_COUNT; J++) {
      OPPO_MEMORY_RANGE Tail = OppoRamTail (J);
      UINT64 Limit = Tail.Base + Tail.Length;
      if (Start >= Limit || End <= Limit - SIZE_16MB) continue;
      if (Start < Tail.Base) return EFI_ACCESS_DENIED;
      if (OppoCountOsMemory (D, Stride, Stride, Version, &Totals) != EFI_SUCCESS ||
          Totals.LowBytes + Totals.HighBytes == 0) return EFI_ACCESS_DENIED;
      Verified += MIN (End, Limit) - Start;
    }
  }
  return Fixed == OPPO_SSPM_FIXED_SIZE && Reserved == OPPO_SSMR_SIZE &&
         HighBytes == (High ? OPPO_HIGH_GAP_SIZE : 0) &&
         RankBytes == (Rank ? OPPO_RANK_WINDOW_SIZE : 0) &&
         Verified == OPPO_RAM_TAIL_COUNT * OPPO_RAM_TAIL_BYTES ?
         EFI_SUCCESS : EFI_ACCESS_DENIED;
}

EFI_STATUS EFIAPI OppoCheckLinuxTailMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                        UINTN Stride, UINT32 Version)
{
  return CheckLinuxMap (Map, Bytes, Stride, Version, FALSE, FALSE, FALSE);
}

EFI_STATUS EFIAPI OppoCheckLinuxHighMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                        UINTN Stride, UINT32 Version, BOOLEAN Pinned)
{
  return CheckLinuxMap (Map, Bytes, Stride, Version, TRUE, Pinned, FALSE);
}

EFI_STATUS EFIAPI OppoCheckLinuxRankMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                        UINTN Stride, UINT32 Version, BOOLEAN Pinned)
{
  return CheckLinuxMap (Map, Bytes, Stride, Version, TRUE, Pinned, TRUE);
}
