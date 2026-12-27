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
                                 UINTN Stride, UINT32 Version, BOOLEAN High, BOOLEAN Pinned, BOOLEAN Rank,
                                 BOOLEAN Prefix)
{
  OPPO_OS_MEMORY_TOTALS Totals;
  EFI_STATUS Status = OppoCountOsMemory (Map, Bytes, Stride, Version, &Totals);
  if (Status != EFI_SUCCESS) return Status;
  UINT64 Reserved = 0, Fixed = 0, Verified = 0, HighBytes = 0, RankBytes = 0, PrefixBytes = 0;
  // The full map is already proven disjoint, including reserved descriptors.
  // With the prefix extension require a complete, unmapped 64 KiB gap at
  // each alignment boundary and the full two historical 6 MiB exclusions.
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
    if (Prefix) {
      for (UINTN J = 0; J < 32; J++) {
        UINT64 Base = OPPO_RAM_BLOCK_BASE (J);
        UINT64 Fence = Base + (J < OPPO_RAM_PREFIX_COUNT ? SIZE_64KB : 6 * SIZE_1MB);
        if (Start < Fence && End > Base) return EFI_ACCESS_DENIED;
        if (J >= OPPO_RAM_PREFIX_COUNT || Start >= Fence + OPPO_RAM_PREFIX_BYTES || End <= Fence) continue;
        if (D->Type != (UINT32)(Pinned ? EfiLoaderData : EfiConventionalMemory) ||
            (D->Attribute & (EFI_MEMORY_RP | EFI_MEMORY_RO | EFI_MEMORY_WP)) ||
            OppoCountOsMemory (D, Stride, Stride, Version, &Totals) != EFI_SUCCESS || !Totals.LowBytes)
          return EFI_ACCESS_DENIED;
        PrefixBytes += MIN (End, Fence + OPPO_RAM_PREFIX_BYTES) - MAX (Start, Fence);
      }
    }
    if (ReservedOnly) continue;
    for (UINTN J = 0; J < OPPO_RAM_TAIL_COUNT; J++) {
      OPPO_MEMORY_RANGE Tail = OppoRamTail (J);
      UINT64 Limit = Tail.Base + Tail.Length;
      if (Start >= Limit || End <= Limit - SIZE_16MB) continue;
      if (End <= Tail.Base && Prefix) continue;
      if (Start < Tail.Base && !Prefix) return EFI_ACCESS_DENIED;
      if (OppoCountOsMemory (D, Stride, Stride, Version, &Totals) != EFI_SUCCESS ||
          Totals.LowBytes + Totals.HighBytes == 0) return EFI_ACCESS_DENIED;
      Verified += MIN (End, Limit) - MAX (Start, Tail.Base);
    }
  }
  return Fixed == OPPO_SSPM_FIXED_SIZE && Reserved == OPPO_SSMR_SIZE &&
         HighBytes == (High ? OPPO_HIGH_GAP_SIZE : 0) &&
         RankBytes == (Rank ? OPPO_RANK_WINDOW_SIZE : 0) &&
         PrefixBytes == (Prefix ? OPPO_RAM_PREFIX_COUNT * OPPO_RAM_PREFIX_BYTES : 0) &&
         Verified == OPPO_RAM_TAIL_COUNT * OPPO_RAM_TAIL_BYTES ?
         EFI_SUCCESS : EFI_ACCESS_DENIED;
}

EFI_STATUS EFIAPI OppoCheckLinuxTailMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                        UINTN Stride, UINT32 Version)
{
  return CheckLinuxMap (Map, Bytes, Stride, Version, FALSE, FALSE, FALSE, FALSE);
}

EFI_STATUS EFIAPI OppoCheckLinuxHighMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                        UINTN Stride, UINT32 Version, BOOLEAN Pinned)
{
  return CheckLinuxMap (Map, Bytes, Stride, Version, TRUE, Pinned, FALSE, FALSE);
}

EFI_STATUS EFIAPI OppoCheckLinuxRankMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                        UINTN Stride, UINT32 Version, BOOLEAN Pinned)
{
  return CheckLinuxMap (Map, Bytes, Stride, Version, TRUE, Pinned, TRUE, FALSE);
}

EFI_STATUS EFIAPI OppoCheckLinuxEdgeMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                        UINTN Stride, UINT32 Version, BOOLEAN Pinned)
{
  // The rank check rejects malformed and overlapping entries before this walk.
  EFI_STATUS Status = OppoCheckLinuxRankMap (Map, Bytes, Stride, Version, Pinned);
  if (Status != EFI_SUCCESS) return Status;
  STATIC CONST OPPO_MEMORY_RANGE Bounds[] = {
    OPPO_EDGE_LOW_RANGE, OPPO_EDGE_HIGH_RANGE, {OPPO_DRAMC_RK1_BASE, EFI_PAGE_SIZE}
  };
  UINT64 Covered[ARRAY_SIZE (Bounds)] = {0};
  for (UINTN I = 0; I < Bytes; I += Stride) {
    CONST EFI_MEMORY_DESCRIPTOR *D = (CONST VOID *)((CONST UINT8 *)Map + I);
    UINT64 Start = D->PhysicalStart, End = Start + EFI_PAGES_TO_SIZE (D->NumberOfPages);
    for (UINTN J = 0; J < ARRAY_SIZE (Bounds); J++) {
      UINT64 A = MAX (Start, Bounds[J].Base);
      UINT64 B = MIN (End, Bounds[J].Base + Bounds[J].Length);
      if (A >= B) continue;
      if (D->Attribute & (EFI_MEMORY_RUNTIME | EFI_MEMORY_SP | EFI_MEMORY_NV)) return EFI_ACCESS_DENIED;
      if (Bounds[J].Base == OPPO_DRAMC_RK1_BASE) {
        if (D->Type != EfiReservedMemoryType) return EFI_ACCESS_DENIED;
      } else if (D->Type != (UINT32)(Pinned ? EfiLoaderData : EfiConventionalMemory) ||
                 !(D->Attribute & EFI_MEMORY_WB) ||
                 (D->Attribute & (EFI_MEMORY_WP | EFI_MEMORY_RP | EFI_MEMORY_RO))) return EFI_ACCESS_DENIED;
      Covered[J] += B - A;
    }
  }
  for (UINTN I = 0; I < ARRAY_SIZE (Bounds); I++)
    if (Covered[I] != Bounds[I].Length) return EFI_ACCESS_DENIED;
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI OppoCheckLinuxSlotMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                        UINTN Stride, UINT32 Version, BOOLEAN Pinned)
{
  EFI_STATUS Status = OppoCheckLinuxEdgeMap (Map, Bytes, Stride, Version, Pinned);
  if (Status != EFI_SUCCESS) return Status;
  UINT64 Covered = 0;
  for (UINTN I = 0; I < Bytes; I += Stride) {
    CONST EFI_MEMORY_DESCRIPTOR *D = (CONST VOID *)((CONST UINT8 *)Map + I);
    UINT64 Start = D->PhysicalStart, End = Start + EFI_PAGES_TO_SIZE (D->NumberOfPages);
    if ((Start < OPPO_SLOT_GUARD1_END && End > OPPO_SLOT_GUARD1_BASE) ||
        (Start < OPPO_SLOT_GUARD2_END && End > OPPO_SLOT_GUARD2_BASE)) return EFI_ACCESS_DENIED;
    if (Start >= OPPO_SLOT_END || End <= OPPO_SLOT_BASE) continue;
    if (D->Type != (UINT32)(Pinned ? EfiLoaderData : EfiConventionalMemory) ||
        !(D->Attribute & EFI_MEMORY_WB) || (D->Attribute & (EFI_MEMORY_RUNTIME | EFI_MEMORY_SP |
         EFI_MEMORY_NV | EFI_MEMORY_WP | EFI_MEMORY_RP | EFI_MEMORY_RO))) return EFI_ACCESS_DENIED;
    Covered += MIN (End, OPPO_SLOT_END) - MAX (Start, OPPO_SLOT_BASE);
  }
  return Covered == OPPO_SLOT_SIZE ? EFI_SUCCESS : EFI_ACCESS_DENIED;
}

EFI_STATUS EFIAPI OppoCheckLinuxPrefixMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                           UINTN Stride, UINT32 Version, BOOLEAN Pinned)
{
  return CheckLinuxMap (Map, Bytes, Stride, Version, TRUE, Pinned, TRUE, TRUE);
}

#ifdef OPPO_LINUX_GRAIN_LAB
#include <OppoGrainLab.h>

// Reviewed SLOT system memory minus the old LK inputs. Only the 31 known
// tails may be used in the low band. Ranges are half-open, in bytes.
typedef struct { UINT64 Start; UINT64 End; } GRAIN_RANGE;

STATIC BOOLEAN GrainWithin (CONST GRAIN_RANGE *List, UINTN Count, UINT64 Start, UINT64 End)
{
  for (UINTN I = 0; I < Count; I++)
    if (List[I].Start <= Start && End <= List[I].End) return TRUE;
  return FALSE;
}

STATIC BOOLEAN GrainSystem (UINT64 Start, UINT64 End)
{
  STATIC CONST GRAIN_RANGE Allowed[] = {
    {0x40080000, 0x42c80000}, {0x43000000, 0x47000000}, {0x7fa41000, 0x7fac0000},
    {0xbf600000, 0xbff00000}, {0xbff40000, 0xbff70000}, {0xbfff0000, 0xbffff000},
    {0xc0000000, 0x1a6000000ULL}, {0x1bf000000ULL, 0x1bffff000ULL}
  };
  if (GrainWithin (Allowed, ARRAY_SIZE (Allowed), Start, End)) return TRUE;
  for (UINTN I = 0; I < OPPO_RAM_TAIL_COUNT; I++) {
    OPPO_MEMORY_RANGE R = OppoRamTail (I);
    if (R.Base <= Start && End <= R.Base + R.Length) return TRUE;
  }
  return FALSE;
}

EFI_STATUS EFIAPI OppoValidateGrainMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                        UINTN Stride, UINT32 Version)
{
  STATIC CONST GRAIN_RANGE Fixed[] = {
    {0x47c80000, 0x47d80000}, {0x48a00000, 0x48c00000}, {0x76520000, 0x7e010000},
    {0x7f800000, 0x7fa41000}, {0x7fac0000, 0x80000000}, {0xbff00000, 0xbff40000},
    {0xbff70000, 0xbfff0000}, {0xbffff000, 0xc0000000}, {0x1bffff000ULL, 0x1c0000000ULL}
  };
  STATIC CONST GRAIN_RANGE Omitted[] = {
    {OPPO_GRAIN_RD_BASE, OPPO_GRAIN_RD_BASE + OPPO_GRAIN_RD_BYTES},
    {OPPO_GRAIN_DT_BASE, OPPO_GRAIN_DT_BASE + OPPO_GRAIN_DT_BYTES},
    {OPPO_SSMR_BASE, OPPO_SSMR_BASE + OPPO_SSMR_SIZE}
  };
  OPPO_OS_MEMORY_TOTALS Totals;
  EFI_STATUS Status = OppoCountOsMemory (Map, Bytes, Stride, Version, &Totals);
  if (Status != EFI_SUCCESS) return Status;
  // Disjoint descriptors + exact byte totals force complete coverage. Every
  // connected WB component must also end on a full 64 KiB Linux boundary.
  UINT64 System = 0, Reserved = 0, Hidden = 0;
  CONST UINT64 Wb = EFI_MEMORY_WB | EFI_MEMORY_UC;
  for (UINTN I = 0; I < Bytes; I += Stride) {
    CONST EFI_MEMORY_DESCRIPTOR *D = (CONST VOID *)((CONST UINT8 *)Map + I);
    UINT64 Start = D->PhysicalStart, Length = EFI_PAGES_TO_SIZE (D->NumberOfPages);
    UINT64 End = Start + Length;
    if (D->Type == EfiReservedMemoryType) {
      if (D->Attribute == 0 && GrainWithin (Omitted, ARRAY_SIZE (Omitted), Start, End)) Hidden += Length;
      else if (D->Attribute == Wb && GrainWithin (Fixed, ARRAY_SIZE (Fixed), Start, End)) Reserved += Length;
      else return EFI_ACCESS_DENIED;
    } else {
      BOOLEAN Runtime = D->Type == EfiRuntimeServicesCode || D->Type == EfiRuntimeServicesData;
      if ((D->Type > EfiConventionalMemory && D->Type != EfiACPIReclaimMemory) ||
          D->Attribute != (Runtime ? Wb | EFI_MEMORY_RUNTIME : Wb) ||
          (Runtime && ((Start | End) & (SIZE_64KB - 1))) ||
          !GrainSystem (Start, End)) return EFI_ACCESS_DENIED;
      System += Length;
    }
  }
  return System == 4222708ULL * 1024 && Reserved == 137420ULL * 1024 &&
         Hidden == OPPO_SSMR_SIZE + OPPO_GRAIN_RD_BYTES + OPPO_GRAIN_DT_BYTES ?
         EFI_SUCCESS : EFI_ACCESS_DENIED;
}

EFI_STATUS EFIAPI OppoCheckLinuxGrainMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                          UINTN Stride, UINT32 Version, BOOLEAN Pinned)
{
  EFI_STATUS Status = OppoCheckLinuxSlotMap (Map, Bytes, Stride, Version, Pinned);
  return Status == EFI_SUCCESS ? OppoValidateGrainMap (Map, Bytes, Stride, Version) : Status;
}
#endif
