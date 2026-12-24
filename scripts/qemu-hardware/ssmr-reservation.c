/* SPDX-License-Identifier: BSD-2-Clause */
/* AAVMF test fixture, installed only in the disposable QEMU ESP. */
#include <Library/OppoMemoryPlanLib.h>

#ifndef TEST_PREFIX_MIB
#define TEST_PREFIX_MIB 0
#endif
#ifndef TEST_HIGH_GAP
#define TEST_HIGH_GAP 0
#endif
#ifndef TEST_RANK_EDGES
#define TEST_RANK_EDGES 0
#endif
#ifndef TEST_RANK_PREFIXES
#define TEST_RANK_PREFIXES 0
#endif
#ifndef TEST_RANK
#define TEST_RANK 0
#endif
#ifndef TEST_KERNEL_SLOT
#define TEST_KERNEL_SLOT 0
#endif
#if TEST_KERNEL_SLOT
STATIC_ASSERT (TEST_KERNEL_SLOT == 1 && TEST_RANK_EDGES == 1, "Slot test requires both rank edges");
#endif
#if TEST_RANK_EDGES
STATIC_ASSERT (TEST_RANK_EDGES == 1 && TEST_RANK == 1 && TEST_RANK_PREFIXES == 0,
               "Edge controls require the isolated rank setup");
#endif
#if TEST_RANK_PREFIXES
STATIC_ASSERT (TEST_RANK == 1, "The guarded profile requires the rank setup");
#endif
#if TEST_RANK
STATIC_ASSERT (TEST_RANK == 1 && TEST_HIGH_GAP == 1, "The rank test keeps the high gap exposed");
#endif
#if TEST_HIGH_GAP
STATIC_ASSERT (TEST_HIGH_GAP == 1 && TEST_PREFIX_MIB == 1,
               "High gap tests require the low block model");
#endif
#if TEST_PREFIX_MIB
STATIC_ASSERT (TEST_PREFIX_MIB == 1 && TEST_RESERVE_MIB == 400 && TEST_FENCE_CANDIDATES == 1 &&
               TEST_SPLIT_BAND == 1 && TEST_RESERVE_FIRST_TAIL == 0,
               "Prefix tests require high SSMR, split-band controls and no reserved first tail");
#endif

STATIC_ASSERT ((TEST_RESERVE_MIB > 0 || TEST_RESERVE_FIRST_TAIL) &&
               TEST_RESERVE_MIB * SIZE_1MB <= OPPO_SSMR_SIZE,
               "Reservation must fit within the SSMR interval");

#if TEST_SPLIT_BAND
#include <Protocol/ShellParameters.h>

STATIC_ASSERT (TEST_RESERVE_MIB == 400 && TEST_FENCE_CANDIDATES && !TEST_RESERVE_FIRST_TAIL,
               "Use the same high reservation and original tail fences in all controls");

// Check the prefix experiment independently of allocation order. AAVMF
// may split or coalesce entries across the edges of the checked area.
typedef struct {
  UINT64 Covered;
  UINT64 Usable;
  UINT64 HighReserved;
} PREFIX_TOTALS;

#if TEST_HIGH_GAP || defined (TEST_HIGH_CHECKS)
// At every step the first Keep bytes must be conventional WB and the rest
// withheld up to the unchanged SSMR boundary. Validate placement, not just
// the aggregate size. Adjacent mapped descriptors can be coalesced.
STATIC BOOLEAN CheckWindow (CONST EFI_MEMORY_DESCRIPTOR *D, UINT64 Limit, UINT64 Keep, UINT64 *Covered,
                            UINT64 Base, UINT64 Boundary)
{
  if (Keep > Boundary - Base || (Keep & EFI_PAGE_MASK)) return FALSE;
  UINT64 Start = MAX (D->PhysicalStart, Base);
  UINT64 End = MIN (Limit, Boundary);
  if (End <= Start) return TRUE;
  UINT64 Cut = Base + Keep;
  if (Start < Cut) {
    if (End > Cut || D->Type != EfiConventionalMemory || !(D->Attribute & EFI_MEMORY_WB) ||
        (D->Attribute & (EFI_MEMORY_RUNTIME | EFI_MEMORY_SP | EFI_MEMORY_NV))) return FALSE;
  } else if (D->Type != EfiReservedMemoryType || (D->Attribute & EFI_MEMORY_RUNTIME)) return FALSE;
  *Covered += End - Start;
  return TRUE;
}

STATIC BOOLEAN CheckHighGap (CONST EFI_MEMORY_DESCRIPTOR *D, UINT64 Limit, UINT64 Keep, UINT64 *Covered)
{
  return CheckWindow (D, Limit, Keep, Covered, OPPO_HIGH_GAP_BASE, OPPO_SSMR_BASE);
}
#endif

#if TEST_RANK_EDGES
// AAVMF rounds EfiReservedMemoryType to 64 KiB. EfiUnusableMemory keeps
// the excluded pages exact, including the isolated last page of rank 1.
typedef struct {
  UINT64 Start;
  UINT64 End;
  UINTN ReleaseMode;
  UINT64 Covered;
} EDGE_WINDOW;

STATIC BOOLEAN CheckEdge (CONST EFI_MEMORY_DESCRIPTOR *D, UINT64 Limit, UINTN Mode, EDGE_WINDOW *Edge)
{
  UINT64 Start = MAX (D->PhysicalStart, Edge->Start);
  UINT64 End = MIN (Limit, Edge->End);
  if (Start >= End) return TRUE;
  if (D->Attribute & (EFI_MEMORY_RUNTIME | EFI_MEMORY_SP | EFI_MEMORY_NV)) return FALSE;
  if (Mode >= Edge->ReleaseMode) {
    if (D->Type != EfiConventionalMemory || !(D->Attribute & EFI_MEMORY_WB) ||
        (D->Attribute & (EFI_MEMORY_WP | EFI_MEMORY_RP | EFI_MEMORY_RO))) return FALSE;
  } else if (D->Type != EfiUnusableMemory) return FALSE;
  Edge->Covered += End - Start;
  return TRUE;
}
#endif

STATIC BOOLEAN CheckPrefixes (CONST EFI_MEMORY_DESCRIPTOR *D, UINT64 Limit, UINTN Extended, PREFIX_TOTALS *Totals)
{
  UINT64 Cursor = MAX (D->PhysicalStart, 0xa0000000ULL);
  UINT64 End = MIN (Limit, 0xbf600000ULL);
  BOOLEAN Reserved = D->Type == EfiReservedMemoryType && !(D->Attribute & EFI_MEMORY_RUNTIME);
  if (D->PhysicalStart < OPPO_SSMR_BASE + OPPO_SSMR_SIZE && Limit > OPPO_SSMR_BASE) {
    if (!Reserved) return FALSE;
    Totals->HighReserved += MIN (Limit, OPPO_SSMR_BASE + OPPO_SSMR_SIZE) - MAX (D->PhysicalStart, OPPO_SSMR_BASE);
  }
  while (Cursor < End) {
    UINT64 Block = Cursor & ~(SIZE_16MB - 1ULL);
    UINT64 First = Block + ((Block - 0xa0000000ULL) / SIZE_16MB < Extended ? SIZE_64KB : 6 * SIZE_1MB);
    UINT64 Next = MIN (End, Cursor < First ? First : Block + SIZE_16MB);
    if (Cursor < First) {
      if (!Reserved) return FALSE;
    } else {
      if (D->Type != EfiConventionalMemory || !(D->Attribute & EFI_MEMORY_WB) ||
          (D->Attribute & (EFI_MEMORY_RUNTIME | EFI_MEMORY_SP | EFI_MEMORY_NV))) return FALSE;
      Totals->Usable += Next - Cursor;
    }
    Totals->Covered += Next - Cursor;
    Cursor = Next;
  }
  return TRUE;
}

// The original controls select withheld, pilot or all 63 SSPM pieces.
// In prefix mode, 0 keeps 6 MiB, 1 narrows 30 guards, and 2 additionally
// enables all 63 pieces. Use the same EFI binary for each three-way test.
STATIC EFI_STATUS SplitBand (EFI_HANDLE Image, EFI_BOOT_SERVICES *Boot, BOOLEAN Prefixes)
{
  EFI_GUID Guid = EFI_SHELL_PARAMETERS_PROTOCOL_GUID;
  EFI_SHELL_PARAMETERS_PROTOCOL *Args = NULL;
  EFI_STATUS Status = Boot->HandleProtocol (Image, &Guid, (VOID **)&Args);
  if (EFI_ERROR (Status) || Args == NULL || Args->Argc != 2 || !Args->Argv ||
      !Args->Argv[1] || Args->Argv[1][0] < '0' || Args->Argv[1][0] > '2' || Args->Argv[1][1])
    return EFI_INVALID_PARAMETER;
  UINTN Mode = Args->Argv[1][0] - '0';
#if TEST_HIGH_GAP
#if TEST_RANK
#if TEST_RANK_PREFIXES
  UINTN Extended = Mode * 15;
  Mode = 2;
#endif
#if TEST_RANK_EDGES
  UINTN EdgeMode = Mode;
#if TEST_KERNEL_SLOT
  // Keep this fixture freestanding. A five-window stack initializer can
  // otherwise emit a call to the C runtime's memcpy on AArch64.
  STATIC
#endif
  EDGE_WINDOW Edges[] = {
#if TEST_KERNEL_SLOT
    // Release 24 MiB, then the remaining 12 MiB. The two rank edges
    // remain available throughout. Always exclude the DRAMC page.
    { 0x40880000ULL, 0x42080000ULL, 1, 0 },
    { 0x42080000ULL, 0x42c80000ULL, 2, 0 },
    { 0xffff6000ULL, 0x100000000ULL, 0, 0 },
    { 0x1bf044000ULL, 0x1bffff000ULL, 0, 0 },
#else
    { 0xffff6000ULL, 0x100000000ULL, 2, 0 },
    { 0x1bf044000ULL, 0x1bffff000ULL, 1, 0 },
#endif
    { 0x1bffff000ULL, 0x1c0000000ULL, 3, 0 }
  };
  for (UINTN I = 0; I < ARRAY_SIZE (Edges); ++I) {
    Edges[I].Covered = 0;
    if (EdgeMode >= Edges[I].ReleaseMode) continue;
    EFI_PHYSICAL_ADDRESS Base = Edges[I].Start;
    Status = Boot->AllocatePages (AllocateAddress, EfiUnusableMemory,
             EFI_SIZE_TO_PAGES (Edges[I].End - Base), &Base);
    if (EFI_ERROR (Status)) return Status;
    if (Base != Edges[I].Start) return EFI_COMPROMISED_DATA;
  }
  Mode = 2; // Keep the complete rank and high extension in all three boots.
#endif
  UINT64 RankKeep = Mode * (OPPO_RANK_WINDOW_SIZE / 2);
  UINT64 RankCovered = 0;
  if (Mode < 2) {
    EFI_PHYSICAL_ADDRESS Start = OPPO_RANK_WINDOW_BASE + RankKeep;
    Status = Boot->AllocatePages (AllocateAddress, EfiReservedMemoryType,
              EFI_SIZE_TO_PAGES (OPPO_RANK_WINDOW_END - Start), &Start);
    if (EFI_ERROR (Status)) return Status;
    if (Start != OPPO_RANK_WINDOW_BASE + RankKeep) return EFI_COMPROMISED_DATA;
  }
  Mode = 2;
#endif
  UINT64 Keep = Mode * 48ULL * SIZE_1MB;
  UINT64 GapCovered = 0;
  if (Mode < 2) {
    EFI_PHYSICAL_ADDRESS Start = OPPO_HIGH_GAP_BASE + Keep;
    Status = Boot->AllocatePages (AllocateAddress, EfiReservedMemoryType,
              EFI_SIZE_TO_PAGES (OPPO_SSMR_BASE - Start), &Start);
    if (EFI_ERROR (Status)) return Status;
    if (Start != OPPO_HIGH_GAP_BASE + Keep) return EFI_COMPROMISED_DATA;
  }
  Mode = 0; // Identical 31-tail baseline, no SSPM pieces, no extended prefixes.
#endif
#if !TEST_RANK_PREFIXES
  UINTN Extended = Prefixes && Mode != 0 ? 30 : 0;
#endif
  if (Prefixes && Mode == 1) Mode = 0;
  STATIC EFI_MEMORY_DESCRIPTOR Map[1024];
  UINTN Size = sizeof (Map), Key, Stride;
  UINT32 Version;

  // The guest models EFI ownership only. AAVMF has no physical SSPM.
  EFI_PHYSICAL_ADDRESS Fixed = OPPO_SSPM_FIXED_BASE;
  Status = Boot->AllocatePages (AllocateAddress, EfiReservedMemoryType,
           EFI_SIZE_TO_PAGES (OPPO_SSPM_FIXED_SIZE), &Fixed);
  if (EFI_ERROR (Status)) return Status;
  if (Fixed != OPPO_SSPM_FIXED_BASE) return EFI_COMPROMISED_DATA;

  for (UINTN Index = 0; Index < 32; ++Index) {
    BOOLEAN Included = Mode == 2 || (Mode == 1 && Index >= 17 && Index < 31);
    EFI_PHYSICAL_ADDRESS Block = 0x80000000ULL + Index * SIZE_16MB, Base = Block;
    Status = Boot->AllocatePages (AllocateAddress, EfiReservedMemoryType,
             EFI_SIZE_TO_PAGES (Included ? 6 * SIZE_1MB : SIZE_16MB), &Base);
    if (EFI_ERROR (Status)) return Status;
    if (!Included) continue;
    if (Index == 31) {
      Base = 0x9faf0000; // Historical shared SSPM exclusion.
      Status = Boot->AllocatePages (AllocateAddress, EfiReservedMemoryType,
               EFI_SIZE_TO_PAGES (0x510000), &Base);
    } else {
      // AAVMF rounds Reserved allocations up to 64 KiB. Unusable excludes
      // exactly one 4 KiB page from Linux and the general-purpose EFI total.
      Base = Block + 11 * SIZE_1MB;
      Status = Boot->AllocatePages (AllocateAddress, EfiUnusableMemory, 1, &Base);
    }
    if (EFI_ERROR (Status)) return Status;
  }

  if (Prefixes) {
    // Keep both possible historical Wi-Fi / connectivity placements intact.
    for (UINTN Index = 0; Index < 32; ++Index) {
      EFI_PHYSICAL_ADDRESS Block = 0xa0000000ULL + Index * SIZE_16MB, Base = Block;
      UINTN Bytes = Index < Extended ? SIZE_64KB : 6 * SIZE_1MB;
      Status = Boot->AllocatePages (AllocateAddress, EfiReservedMemoryType, EFI_SIZE_TO_PAGES (Bytes), &Base);
      if (EFI_ERROR (Status)) return Status;
      if (Base != Block) return EFI_COMPROMISED_DATA;
    }
  }

  Status = Boot->GetMemoryMap (&Size, Map, &Key, &Stride, &Version);
  if (EFI_ERROR (Status)) return Status;
  if (Stride < sizeof (*Map) || Stride % sizeof (UINT64) || Size % Stride ||
      Size > sizeof (Map) || Version != EFI_MEMORY_DESCRIPTOR_VERSION)
    return EFI_COMPROMISED_DATA;
  // Independent of the allocation loop, compare each byte of coverage
  // against the proposed pieces. Equal totals alone could hide a moved guard.
  UINTN First = Mode == 1 ? OPPO_SSPM_PILOT_FIRST : 0;
  UINTN Count = Mode == 2 ? OPPO_SSPM_PIECE_COUNT : Mode == 1 ? OPPO_SSPM_PILOT_COUNT : 0;
  UINTN Usable = 0, Covered = 0, FixedBytes = 0;
  PREFIX_TOTALS Totals = {0};
  for (UINTN Offset = 0; Offset < Size; Offset += Stride) {
    EFI_MEMORY_DESCRIPTOR *D = (VOID *)((UINT8 *)Map + Offset);
    if (!D->NumberOfPages || (D->PhysicalStart & EFI_PAGE_MASK) ||
        D->NumberOfPages > ((MAX_UINT64 - D->PhysicalStart) >> EFI_PAGE_SHIFT))
      return EFI_COMPROMISED_DATA;
    UINT64 Limit = D->PhysicalStart + EFI_PAGES_TO_SIZE (D->NumberOfPages);
    UINT64 Start = MAX (D->PhysicalStart, OPPO_SSPM_BAND_BASE);
    UINT64 End = MIN (Limit, OPPO_SSPM_BAND_BASE + OPPO_SSPM_BAND_SIZE);
    for (UINTN Other = 0; Other < Offset; Other += Stride) {
      EFI_MEMORY_DESCRIPTOR *Previous = (VOID *)((UINT8 *)Map + Other);
      if (Previous->PhysicalStart < Limit &&
          Previous->PhysicalStart + EFI_PAGES_TO_SIZE (Previous->NumberOfPages) > D->PhysicalStart)
        return EFI_COMPROMISED_DATA;
    }
    if (D->PhysicalStart < Fixed + OPPO_SSPM_FIXED_SIZE && Limit > Fixed) {
      if (D->Type != EfiReservedMemoryType || (D->Attribute & EFI_MEMORY_RUNTIME)) return EFI_COMPROMISED_DATA;
      FixedBytes += MIN (Limit, Fixed + OPPO_SSPM_FIXED_SIZE) - MAX (D->PhysicalStart, Fixed);
    }
    if (Prefixes && !CheckPrefixes (D, Limit, Extended, &Totals)) return EFI_COMPROMISED_DATA;
#if TEST_HIGH_GAP
    if (!CheckHighGap (D, Limit, Keep, &GapCovered)) return EFI_COMPROMISED_DATA;
#if TEST_RANK
#if TEST_RANK_EDGES
    for (UINTN I = 0; I < ARRAY_SIZE (Edges); ++I) {
      if (!CheckEdge (D, Limit, EdgeMode, &Edges[I])) return EFI_COMPROMISED_DATA;
    }
#endif
    if (!CheckWindow (D, Limit, RankKeep, &RankCovered, OPPO_RANK_WINDOW_BASE, OPPO_RANK_WINDOW_END))
      return EFI_COMPROMISED_DATA;
#endif
#endif
    if (Start >= End) continue;
    Covered += End - Start;
    UINT64 Expected = 0;
    for (UINTN I = 0; I < Count; I++) {
      OPPO_MEMORY_RANGE Piece = OppoSspmPiece (First + I);
      UINT64 Left = MAX (Start, Piece.Base), Right = MIN (End, Piece.Base + Piece.Length);
      if (Right > Left) Expected += Right - Left;
    }
    if (D->Type == EfiReservedMemoryType || D->Type == EfiUnusableMemory) {
      if (Expected || (D->Attribute & EFI_MEMORY_RUNTIME)) return EFI_COMPROMISED_DATA;
      continue;
    }
    if (D->Type != EfiConventionalMemory || !(D->Attribute & EFI_MEMORY_WB) ||
        (D->Attribute & (EFI_MEMORY_RUNTIME | EFI_MEMORY_SP | EFI_MEMORY_NV)) || Expected != End - Start)
      return EFI_COMPROMISED_DATA;
    Usable += End - Start;
  }
  UINTN ExpectedKiB = Mode == 2 ? 322372 : Mode == 1 ? 143304 : 0;
#if TEST_HIGH_GAP
  if (GapCovered != OPPO_HIGH_GAP_SIZE) return EFI_COMPROMISED_DATA;
#if TEST_RANK
  if (RankCovered != OPPO_RANK_WINDOW_SIZE) return EFI_COMPROMISED_DATA;
#if TEST_RANK_EDGES
  for (UINTN I = 0; I < ARRAY_SIZE (Edges); ++I) {
    if (Edges[I].Covered != Edges[I].End - Edges[I].Start) return EFI_COMPROMISED_DATA;
  }
#endif
#endif
#endif
  if (Prefixes && (Totals.Covered != 502 * SIZE_1MB || Totals.HighReserved != OPPO_SSMR_SIZE ||
                   Totals.Usable != (317440 + 6080 * Extended) * 1024ULL)) return EFI_COMPROMISED_DATA;
  return FixedBytes == OPPO_SSPM_FIXED_SIZE && Covered == OPPO_SSPM_BAND_SIZE &&
         Usable == ExpectedKiB * 1024 ? EFI_SUCCESS : EFI_COMPROMISED_DATA;
}
#endif

EFI_STATUS EFIAPI ReserveMain (EFI_HANDLE Image, EFI_SYSTEM_TABLE *System)
{
  EFI_PHYSICAL_ADDRESS Base;
  EFI_STATUS Status = EFI_SUCCESS;
  (VOID)Image;
#if TEST_RESERVE_MIB > 0
  Base = OPPO_SSMR_BASE;
#if TEST_CMA_LOADER
  // QEMU-only: keep the synthetic pool out of the firmware allocator
  // until the guest's EFI stub exits boot services.
  STATIC_ASSERT (TEST_RESERVE_MIB == 400 && !TEST_FENCE_CANDIDATES &&
                 !TEST_SPLIT_BAND && !TEST_RESERVE_FIRST_TAIL,
                 "The CMA guest uses the full high area in isolation");
  Status = System->BootServices->AllocatePages (AllocateAddress, EfiLoaderData,
           EFI_SIZE_TO_PAGES (OPPO_SSMR_SIZE), &Base);
  if (!EFI_ERROR (Status) && Base != OPPO_SSMR_BASE) return EFI_COMPROMISED_DATA;
#else
  Status = System->BootServices->AllocatePages (AllocateAddress, EfiReservedMemoryType,
           EFI_SIZE_TO_PAGES (TEST_RESERVE_MIB * SIZE_1MB), &Base);
#endif
#endif
#if TEST_RESERVE_FIRST_TAIL
  if (!EFI_ERROR (Status)) {
    Base = 0xa0600000;
    Status = System->BootServices->AllocatePages (AllocateAddress, EfiReservedMemoryType,
             EFI_SIZE_TO_PAGES (10 * SIZE_1MB), &Base);
  }
#endif
#if TEST_FENCE_CANDIDATES && !TEST_PREFIX_MIB
  for (UINT64 Block = 0xa0000000; !EFI_ERROR (Status) && Block < 0xbf000000; Block += SIZE_16MB) {
    Base = Block;
    Status = System->BootServices->AllocatePages (AllocateAddress, EfiReservedMemoryType, 1, &Base);
  }
#endif
#if TEST_SPLIT_BAND
  if (!EFI_ERROR (Status)) Status = SplitBand (Image, System->BootServices, TEST_PREFIX_MIB);
#endif
  return Status;
}
