/** @file
  Board memory policy for an isolated CPH2205 RAM diagnostic.
  SPDX-License-Identifier: BSD-2-Clause
**/
#include <OppoRamPageLab.h>
#include <OppoRamIsolation.h>

// Both windows had uninterrupted usable pages in the captured Linux map.
// Each byte must also pass the live LK, FDT and SEC exclusions. Keep the
// entire low dynamic allocation area and the historical high reserved area out.
STATIC CONST OPPO_MEMORY_RANGE mWindows[] = {
  {OPPO_RAM_LAB_LOW, OPPO_RAM_LAB_LOW_LIMIT - OPPO_RAM_LAB_LOW},
  {OPPO_RAM_LAB_HIGH, OPPO_RAM_LAB_HIGH_LIMIT - OPPO_RAM_LAB_HIGH}
};
STATIC CONST OPPO_MEMORY_RANGE mSsmr = {OPPO_SSMR_BASE, OPPO_SSMR_SIZE};

typedef enum { DiagnosticWindows, DiagnosticGaps, OsWindowsAndGaps } PLAN_MODE;

typedef struct {
  OPPO_ADDITIONAL_MEMORY_PLAN Plan;
  UINT64 SsmrFree;
  UINT64 Bytes[ARRAY_SIZE (mWindows)];
  PLAN_MODE Mode;
  CONST OPPO_BOOT_HANDOFF *Handoff;
} LAB_PLAN;

STATIC BOOLEAN Property (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Path, CONST CHAR8 *Name,
                         UINT32 Size, CONST VOID **Data)
{
  UINT32 Actual;
  return OppoFdtProperty (View, Path, Name, Data, &Actual) == EFI_SUCCESS && Actual == Size;
}

STATIC BOOLEAN Absent (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Path, CONST CHAR8 *Name)
{
  UINT32 Bytes;
  CONST VOID *Data;
  return OppoFdtProperty (View, Path, Name, &Data, &Bytes) == EFI_NOT_FOUND;
}

STATIC BOOLEAN TextIs (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Path, CONST CHAR8 *Name,
                       CONST CHAR8 *Text)
{
  CONST VOID *Data;
  UINT32 Len = 0;
  while (Text[Len] != 0) Len++;
  if (!Property (View, Path, Name, Len + 1, &Data)) return FALSE;
  for (UINT32 I = 0; I <= Len; I++)
    if (((CONST CHAR8 *)Data)[I] != Text[I]) return FALSE;
  return TRUE;
}

STATIC UINT64 Number (CONST UINT8 *Data, UINT32 Bytes)
{
  UINT64 N = 0;
  for (UINT32 I = 0; I < Bytes; I++) N = (N << 8) | Data[I];
  return N;
}

STATIC BOOLEAN ValueIs (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Path, CONST CHAR8 *Name,
                        UINT32 Size, UINT64 Expected)
{
  CONST VOID *Data;
  return Property (View, Path, Name, Size, &Data) && Number (Data, Size) == Expected;
}

STATIC BOOLEAN WindowIs (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Path, CONST CHAR8 *Name,
                         UINT64 Base, UINT64 Length)
{
  CONST VOID *Data;
  return Property (View, Path, Name, 16, &Data) && Number (Data, 8) == Base &&
         Number ((CONST UINT8 *)Data + 8, 8) == Length;
}

STATIC BOOLEAN NodeEnabled (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Path)
{
  return Absent (View, Path, "status") || TextIs (View, Path, "status", "okay") ||
         TextIs (View, Path, "status", "ok");
}

STATIC BOOLEAN ActiveRequest (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Path)
{
  return NodeEnabled (View, Path) && Absent (View, Path, "reg");
}

// LK skips loading the modem in the captured recovery boot. In other
// modes the modem and its LK arguments can overlap tails and low gaps.
// These are little-endian LK tags, not big-endian FDT cells.
STATIC BOOLEAN RecoveryModemProfile (CONST OPPO_FDT_VIEW *View)
{
  STATIC CONST UINT8 Boot[] = {3,0,0,0, 2,8,0,0x41, 2,0,0,0, 2,0,0,0};
  STATIC CONST UINT8 Md[] = {3,0,0,0, 6,8,0,0x41, 0,0,0,0};
  STATIC CONST CHAR8 *CONST Paths[] = {"/chosen", "/mddriver"};
  CONST VOID *Data;
  UINT32 Count;
  if (OppoFdtPropertyCount (View, "/chosen@0", &Count) != EFI_NOT_FOUND ||
      !Property (View, "/chosen", "atag,boot", sizeof (Boot), &Data)) return FALSE;
  for (UINTN I = 0; I < sizeof (Boot); I++)
    if (((CONST UINT8 *)Data)[I] != Boot[I]) return FALSE;
  if (!Property (View, "/chosen", "atag,mdinfo", sizeof (Md), &Data)) return FALSE;
  for (UINTN I = 0; I < sizeof (Md); I++)
    if (((CONST UINT8 *)Data)[I] != Md[I]) return FALSE;
  for (UINTN I = 0; I < ARRAY_SIZE (Paths); I++) {
    if (!Absent (View, Paths[I], "ccci,modem_info") ||
        !Property (View, Paths[I], "ccci,modem_info_v2", 48, &Data)) return FALSE;
    for (UINTN Byte = 0; Byte < 48; Byte++)
      if (((CONST UINT8 *)Data)[Byte] != 0) return FALSE;
  }
  return TRUE;
}

typedef struct {
  CONST CHAR8 *Path;
  UINT64 Size, Alignment, WindowLength;
} DYNAMIC_REQUEST;

STATIC CONST DYNAMIC_REQUEST mLowRequests[] = {
    {"/reserved-memory/reserve-memory-sspm_share", 0x510000, 0x10000, 0x60000000},
    {"/reserved-memory/consys-reserve-memory",     0x400000, 0x1000000, 0x80000000},
    {"/reserved-memory/reserve-memory-adsp_share", 0x1000000, 0x10000, 0x40000000},
    {"/reserved-memory/reserve-memory-scp_share",  0x380000, 0x1000000, 0x50000000},
    {"/reserved-memory/wifi-reserve-memory",       0x600000, 0x1000000, 0x80000000}
};

STATIC BOOLEAN DynamicProfile (CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
                               BOOLEAN ReviewOwnership)
{
  CONST CHAR8 *Parent = "/reserved-memory";
  CONST CHAR8 *Cma = "/reserved-memory/ssmr-reserved-cma_memory";
  CONST VOID *Data;
  if (Handoff->DynamicReservationCount != ARRAY_SIZE (mLowRequests) + 1 ||
      Handoff->UnresolvedReservationCount != 0 || !Handoff->FdtPhysicalAddressRecorded ||
      !NodeEnabled (View, Parent) || !NodeEnabled (View, "/ssmr") ||
      !ValueIs (View, Parent, "#address-cells", 4, 2) ||
      !ValueIs (View, Parent, "#size-cells", 4, 2) || !Property (View, Parent, "ranges", 0, &Data))
    return FALSE;
  for (UINTN I = 0; I < ARRAY_SIZE (mLowRequests); I++) {
    CONST CHAR8 *Path = mLowRequests[I].Path;
    if (!ActiveRequest (View, Path) || !Property (View, Path, "no-map", 0, &Data) ||
        !ValueIs (View, Path, "size", 8, mLowRequests[I].Size) ||
        !ValueIs (View, Path, "alignment", 8, mLowRequests[I].Alignment) ||
        !WindowIs (View, Path, "alloc-ranges", 0x40000000, mLowRequests[I].WindowLength) ||
        !Absent (View, Path, "alloc-range") || (ReviewOwnership && !Absent (View, Path, "reusable")))
      return FALSE;
  }
  // The generic allocator reads the plural property. Require the exact
  // historical hint and keep the observed high 400 MiB exclusion in all labs.
  if (!ActiveRequest (View, Cma) || !TextIs (View, Cma, "compatible", "shared-dma-pool") ||
      !Property (View, Cma, "reusable", 0, &Data) || !Absent (View, Cma, "alloc-ranges") ||
      !WindowIs (View, Cma, "alloc-range", OPPO_RANK_WINDOW_BASE, OPPO_RANK_WINDOW_SIZE) ||
      !ValueIs (View, Cma, "size", 8, mSsmr.Length) || !ValueIs (View, Cma, "alignment", 8, 0x1000000) ||
      !TextIs (View, "/ssmr", "compatible", "mediatek,trusted_mem") ||
      !Property (View, Cma, "phandle", 4, &Data)) return FALSE;
  UINT64 Handle = Number (Data, 4);
  if (Handle == 0 || Handle == MAX_UINT32 || !ValueIs (View, "/ssmr", "memory-region", 4, Handle))
    return FALSE;
  return !ReviewOwnership || (Absent (View, Cma, "no-map") &&
         (Absent (View, Cma, "linux,phandle") || ValueIs (View, Cma, "linux,phandle", 4, Handle)) &&
         OppoFdtUniquePhandle (View, (UINT32)Handle));
}

STATIC OPPO_MEMORY_RANGE Intersection (OPPO_MEMORY_RANGE A, OPPO_MEMORY_RANGE B)
{
  UINT64 Start = MAX (A.Base, B.Base), End = MIN (A.Base + A.Length, B.Base + B.Length);
  return (OPPO_MEMORY_RANGE){Start, End > Start ? End - Start : 0};
}

// Enumerate every aligned start which could overlap the entire candidate.
// Only immutable no-map FDT ranges are barriers. Treat the two DRAM ranks as
// contiguous, and allow CMA to start anywhere in them. Linux can reclaim LK
// owners, so an LK owner alone cannot rule out a historical allocation here.
STATIC BOOLEAN CouldOccupy (OPPO_MEMORY_RANGE R, UINT64 Size, UINT64 Alignment, UINT64 Limit,
                            CONST OPPO_BOOT_HANDOFF *Handoff)
{
  UINT64 First = MAX (0x40000000ULL, R.Base >= Size ? R.Base - Size + 1 : 0);
  UINT64 End = MIN (R.Base + R.Length - 1, Limit - Size);
  for (UINT64 Base = ALIGN_VALUE (First, Alignment); Base <= End; Base += Alignment) {
    BOOLEAN Blocked = FALSE;
    for (UINTN I = 0; I < Handoff->ReservedCount; I++) {
      OPPO_MEMORY_RANGE Fixed = Handoff->Reserved[I];
      if (Handoff->ReservedFlags[I] == OPPO_RESERVATION_NO_MAP &&
          Base < Fixed.Base + Fixed.Length && Fixed.Base < Base + Size) {
        Blocked = TRUE;
        break;
      }
    }
    if (!Blocked) return TRUE;
  }
  return FALSE;
}

STATIC BOOLEAN LowRequestsClear (OPPO_MEMORY_RANGE R, CONST OPPO_BOOT_HANDOFF *Handoff)
{
  for (UINTN I = 0; I < ARRAY_SIZE (mLowRequests); I++) {
    CONST DYNAMIC_REQUEST *Request = &mLowRequests[I];
    if (CouldOccupy (R, Request->Size, Request->Alignment, 0x40000000ULL + Request->WindowLength, Handoff))
      return FALSE;
  }
  return TRUE;
}

STATIC BOOLEAN GapIsClear (OPPO_MEMORY_RANGE R, CONST OPPO_BOOT_HANDOFF *Handoff)
{
  return LowRequestsClear (R, Handoff) && !CouldOccupy (R, mSsmr.Length, 0x1000000, 0x1c0000000ULL, Handoff);
}

STATIC BOOLEAN BoardRanksMatch (CONST OPPO_LK_MEMORY_INVENTORY *Inventory)
{
  return Inventory->RankCount == 2 && Inventory->Ranks[0].Base == 0x40000000 &&
         Inventory->Ranks[0].Length == 0x80000000 && Inventory->Ranks[1].Base == 0xc0000000 &&
         Inventory->Ranks[1].Length == 0x100000000ULL;
}

// Read-only comparison with the System RAM intervals of the captured Linux
// resource tree. Keep the union of both top-down Wi-Fi/connectivity layouts
// out. Adjacent intervals at 0xd0000000 can be counted together.
STATIC CONST struct { UINT64 Start, End; } mLinuxCandidates[] = {
  {0x40000000, 0x40080000}, {0x47d80000, 0x47dd0000}, {0x47fd0000, 0x48000000},
  {0x48400000, 0x48a00000}, {0x50c00000, 0x51c00000}, {0x55c00000, 0x57300000},
  {0x57380000, 0x76520000}, {0x7e010000, 0x7e800000}, {0x7fa41000, 0x7fac0000},
  {0x80000000, 0x8f000000}, {0x8f380000, 0x9faf0000}, {0xa0000000, 0xbe000000},
  {0xbe600000, 0xbf000000}, {0xbf600000, 0xbff00000}, {0xbff40000, 0xbff70000},
  {0xbfff0000, 0xbffff000}, {0xc0000000, 0xffff6000},
  {0x100000000ULL, 0x1a0000000ULL}, {0x1bf000000ULL, 0x1bf044000ULL}
};

STATIC CONST OPPO_MEMORY_RANGE mLinuxFreeClaims[] = {
  {0xbe000000, 0x400000}, {0xbf000000, 0x600000}, {0x8f000000, 0x380000},
  {0x9faf0000, 0x510000}, {OPPO_SSMR_BASE, OPPO_SSMR_SIZE}
};

typedef struct {
  OPPO_LK_RESERVATION_REVIEW Review;
  UINT64 ClaimBytes[ARRAY_SIZE (mLinuxFreeClaims)];
  UINT64 TailBytes[OPPO_RAM_TAIL_COUNT];
} RESERVATION_COMPARISON;

STATIC_ASSERT (OPPO_RAM_TAIL_COUNT < 32, "CompleteTailMask must fit a UINT32");

STATIC EFI_STATUS EFIAPI CountLinuxMatches (OPPO_MEMORY_RANGE R, VOID *Context)
{
  RESERVATION_COMPARISON *Match = Context;
  for (UINTN I = 0; I < ARRAY_SIZE (mLinuxFreeClaims); I++)
    Match->ClaimBytes[I] += Intersection (R, mLinuxFreeClaims[I]).Length;
  // The visitor only receives disjoint whole pages. Adjacent LK rows can
  // jointly cover a tail, but another tail's pages cannot make up a hole.
  for (UINTN I = 0; I < OPPO_RAM_TAIL_COUNT; I++)
    Match->TailBytes[I] += Intersection (R, OppoRamTail (I)).Length;
  for (UINTN I = 0; I < ARRAY_SIZE (mLinuxCandidates); I++) {
    UINT64 Start = mLinuxCandidates[I].Start;
    OPPO_MEMORY_RANGE Window = {Start, mLinuxCandidates[I].End - Start};
    UINT64 Bytes = Intersection (R, Window).Length;
    if (Start >= OPPO_RAM_LAB_HIGH) Match->Review.CandidateHighBytes += Bytes;
    else Match->Review.CandidateLowBytes += Bytes;
  }
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI OppoReviewLkReservations (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_LK_RESERVATION_REVIEW *Review
  )
{
  OPPO_LK_MEMORY_INVENTORY Inventory;
  RESERVATION_COMPARISON Match = {0};
  if (View == NULL || Handoff == NULL || Early == NULL || Review == NULL) return EFI_INVALID_PARAMETER;
  if (!DynamicProfile (View, Handoff, TRUE)) return EFI_UNSUPPORTED;
  EFI_STATUS Status = OppoVisitLkFreePages (View, Handoff, Early, CountLinuxMatches, &Match, &Inventory);
  if (Status != EFI_SUCCESS) return Status;
  if (!BoardRanksMatch (&Inventory)) return EFI_UNSUPPORTED;
  for (UINTN I = 0; I < ARRAY_SIZE (mLinuxFreeClaims); I++)
    if (Match.ClaimBytes[I] == mLinuxFreeClaims[I].Length) Match.Review.CompleteFreeClaims++;
  for (UINTN I = 0; I < OPPO_RAM_TAIL_COUNT; I++) {
    Match.Review.FreeTailBytes += Match.TailBytes[I];
    if (Match.TailBytes[I] == OPPO_RAM_TAIL_BYTES) Match.Review.CompleteTailMask |= 1U << I;
  }
  Match.Review.LogoMatchesAdsp = Inventory.LogoBufferCount == 1 &&
    Inventory.LogoBuffer.Base == 0x7e800000 && Inventory.LogoBuffer.Length == 0x1000000;
  *Review = Match.Review;
  return EFI_SUCCESS;
}

// Inventory only. No page in the SSPM allocation band is added to a plan.
STATIC EFI_STATUS EFIAPI CountSspmBand (OPPO_MEMORY_RANGE Range, VOID *Context)
{
  OPPO_LK_SSPM_REVIEW *Result = Context;
  OPPO_MEMORY_RANGE Band = {OPPO_SSPM_BAND_BASE, OPPO_SSPM_BAND_SIZE};
  OPPO_MEMORY_RANGE Part = Intersection (Range, Band);
  if (!Part.Length) return EFI_SUCCESS;
  Result->FreeBandBytes += Part.Length;
  for (UINTN I = 0; I < OPPO_SSPM_PIECE_COUNT; I++) {
    UINT64 Bytes = Intersection (Part, OppoSspmPiece (I)).Length;
    if (I >= OPPO_SSPM_PILOT_FIRST && I < OPPO_SSPM_PILOT_FIRST + OPPO_SSPM_PILOT_COUNT)
      Result->PilotBytes += Bytes;
    Result->FullBytes += Bytes;
  }
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI OppoReviewLkSspm (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_LK_SSPM_REVIEW *Review
  )
{
  CONST CHAR8 *Fixed = "/reserved-memory/mblock-11-SSPM-reserved";
  CONST CHAR8 *Shared = "/reserved-memory/reserve-memory-sspm_share";
  CONST VOID *Data;
  OPPO_LK_MEMORY_INVENTORY Inventory;
  OPPO_LK_SSPM_REVIEW Result = {0};
  if (!View || !Handoff || !Early || !Review) return EFI_INVALID_PARAMETER;
  if (!RecoveryModemProfile (View) || !DynamicProfile (View, Handoff, TRUE) ||
      !TextIs (View, Shared, "compatible", "mediatek,reserve-memory-sspm_share") ||
      !NodeEnabled (View, Fixed) || !TextIs (View, Fixed, "compatible", "mediatek,SSPM-reserved") ||
      !WindowIs (View, Fixed, "reg", OPPO_SSPM_FIXED_BASE, OPPO_SSPM_FIXED_SIZE) ||
      !Property (View, Fixed, "no-map", 0, &Data) || !Absent (View, Fixed, "reusable"))
    return EFI_ACCESS_DENIED;
  EFI_STATUS Status = OppoVisitLkFreePages (View, Handoff, Early, CountSspmBand, &Result, &Inventory);
  if (Status != EFI_SUCCESS) return Status;
  if (!BoardRanksMatch (&Inventory) || Inventory.SspmOwnerCount != 1 || Inventory.SspmOwnerMapped ||
      Inventory.SspmFirmware.Base != OPPO_SSPM_FIXED_BASE ||
      Inventory.SspmFirmware.Length != OPPO_SSPM_FIXED_SIZE ||
      Result.FreeBandBytes != OPPO_SSPM_BAND_SIZE || Result.PilotBytes != 143304ULL * 1024 ||
      Result.FullBytes != 322372ULL * 1024) return EFI_ACCESS_DENIED;
  *Review = Result;
  return EFI_SUCCESS;
}

// Exclude inventory-only helpers from the Linux control even during LTO.
#ifdef OPPO_LK_CONSUMER_INVENTORY
// The captured recovery FDT has an eight-byte status with no trailing NUL.
// Match the bytes exactly. The DSP requests remain active under reserved-memory.
STATIC BOOLEAN DisabledDsp (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Path,
                            CONST CHAR8 *Compatible, UINT64 Base, UINT64 Size)
{
  STATIC CONST CHAR8 Disabled[] = "disabled";
  CONST VOID *Data;
  UINT32 Bytes;
  if (!TextIs (View, Path, "compatible", Compatible) ||
      !Property (View, Path, "status", sizeof (Disabled) - 1, &Data)) return FALSE;
  for (UINTN I = 0; I < sizeof (Disabled) - 1; I++)
    if (((CONST CHAR8 *)Data)[I] != Disabled[I]) return FALSE;
  return OppoFdtProperty (View, Path, "reg", &Data, &Bytes) == EFI_SUCCESS &&
         Bytes >= 16 && Bytes % 16 == 0 && Number (Data, 8) == Base &&
         Number ((CONST UINT8 *)Data + 8, 8) == Size;
}

// Validate the expected reference and unique provider. This is not a scan
// for every potential DMA user of the physical address.
STATIC BOOLEAN ConsumerLink (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Path, CONST CHAR8 *Compatible,
                             CONST CHAR8 *Pool, CONST CHAR8 *PoolType)
{
  CONST VOID *Data;
  if (!NodeEnabled (View, Path) || !TextIs (View, Path, "compatible", Compatible) ||
      !TextIs (View, Pool, "compatible", PoolType) || !Property (View, Pool, "phandle", 4, &Data))
    return FALSE;
  UINT32 Handle = (UINT32)Number (Data, 4);
  return Handle && Handle != MAX_UINT32 && ValueIs (View, Path, "memory-region", 4, Handle) &&
         (Absent (View, Pool, "linux,phandle") || ValueIs (View, Pool, "linux,phandle", 4, Handle)) &&
         OppoFdtUniquePhandle (View, Handle);
}

STATIC EFI_STATUS EFIAPI CountConsumerPages (OPPO_MEMORY_RANGE R, VOID *Context)
{
  OPPO_LK_CONSUMER_REVIEW *Result = Context;
  Result->ScpBytes += Intersection (R, (OPPO_MEMORY_RANGE){0x8f000000, 0x380000}).Length;
  Result->RankWindowBytes += Intersection (R, (OPPO_MEMORY_RANGE){OPPO_RANK_WINDOW_BASE, OPPO_RANK_WINDOW_SIZE}).Length;
  Result->HighGapBytes += Intersection (R, (OPPO_MEMORY_RANGE){OPPO_HIGH_GAP_BASE, OPPO_HIGH_GAP_SIZE}).Length;
  Result->SsmrBytes += Intersection (R, (OPPO_MEMORY_RANGE){OPPO_SSMR_BASE, OPPO_SSMR_SIZE}).Length;
  OPPO_MEMORY_RANGE Part = Intersection (R, (OPPO_MEMORY_RANGE){0xa0000000, 0x1f600000});
  if (!Part.Length) return EFI_SUCCESS;
  Result->BandBytes += Part.Length;
  // Of 32 aligned starts, keep the final two 6 MiB prefixes out in full.
  for (UINTN I = 0; I < 32; I++) {
    UINT64 Base = 0xa0000000ULL + I * SIZE_16MB;
    if (I < 30) {
      OPPO_MEMORY_RANGE Guard = {Base, SIZE_64KB};
      OPPO_MEMORY_RANGE Prefix = {Base + SIZE_64KB, 6 * SIZE_1MB - SIZE_64KB};
      Result->GuardBytes += Intersection (Part, Guard).Length;
      Result->PrefixBytes += Intersection (Part, Prefix).Length;
    } else {
      OPPO_MEMORY_RANGE Excluded = {Base, 6 * SIZE_1MB};
      Result->HistoricalBytes += Intersection (Part, Excluded).Length;
    }
  }
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI OppoReviewLkConsumers (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_LK_CONSUMER_REVIEW *Review
  )
{
  CONST CHAR8 *Scp = "/soc/scp@10500000";
  CONST CHAR8 *ScpKey = "mediatek,reserve-memory-scp_share";
  CONST VOID *Data;
  OPPO_LK_MEMORY_INVENTORY Inventory;
  OPPO_LK_CONSUMER_REVIEW Result = {0};
  if (!View || !Handoff || !Early || !Review) return EFI_INVALID_PARAMETER;
  if (!RecoveryModemProfile (View) || !DynamicProfile (View, Handoff, TRUE) ||
      !NodeEnabled (View, "/") || !NodeEnabled (View, "/soc") ||
      !Property (View, "/soc", "ranges", 0, &Data) ||
      !ValueIs (View, "/soc", "#address-cells", 4, 2) || !ValueIs (View, "/soc", "#size-cells", 4, 2) ||
      !DisabledDsp (View, Scp, "mediatek,scp", 0x10500000, 0x80000) ||
      !DisabledDsp (View, "/soc/adsp@10600000", "mediatek,audio_dsp", 0x10600000, 0x10000) ||
      !TextIs (View, Scp, "core_1", "enable") || !TextIs (View, Scp, "scp_mem_key", ScpKey) ||
      !TextIs (View, "/reserved-memory/reserve-memory-scp_share", "compatible", ScpKey) ||
      !TextIs (View, "/reserved-memory/reserve-memory-adsp_share", "compatible", "mediatek,reserve-memory-adsp_share") ||
      !ConsumerLink (View, "/soc/wifi@18000000", "mediatek,wifi",
                     "/reserved-memory/wifi-reserve-memory", "shared-dma-pool") ||
      !ConsumerLink (View, "/soc/consys@18002000", "mediatek,mt6779-consys",
                     "/reserved-memory/consys-reserve-memory", "mediatek,consys-reserve-memory"))
    return EFI_ACCESS_DENIED;
  EFI_STATUS Status = OppoVisitLkFreePages (View, Handoff, Early, CountConsumerPages, &Result, &Inventory);
  if (Status != EFI_SUCCESS) return Status;
  if (!BoardRanksMatch (&Inventory) || Inventory.LogoBufferCount != 1 ||
      Inventory.LogoBuffer.Base != 0x7e800000 || Inventory.LogoBuffer.Length != SIZE_16MB ||
      Result.ScpBytes != 0x380000 || Result.BandBytes != 502ULL * SIZE_1MB ||
      Result.HighGapBytes != OPPO_HIGH_GAP_SIZE || Result.SsmrBytes != OPPO_SSMR_SIZE ||
      Result.GuardBytes != 30 * SIZE_64KB || Result.HistoricalBytes != 12 * SIZE_1MB ||
      Result.PrefixBytes != 182400ULL * 1024) return EFI_ACCESS_DENIED;
  Result.RankWindowCount = Inventory.RankWindowCount;
  *Review = Result;
  return EFI_SUCCESS;
}

#endif

STATIC EFI_STATUS CheckTailMemory (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, BOOLEAN ForLinux
  )
{
  OPPO_EARLY_MEMORY_PLAN Current;
  OPPO_LK_RESERVATION_REVIEW Review;
  if (View == NULL || Handoff == NULL || Early == NULL) return EFI_INVALID_PARAMETER;
  if (!RecoveryModemProfile (View)) return EFI_ACCESS_DENIED;
  // Recheck the fixed exclusions against this handoff before trusting Early.
  EFI_STATUS Status = OppoPlanEarlyMemory (Handoff, Early->Image, Early->Pool, ForLinux, &Current);
  if (Status != EFI_SUCCESS) return Status;
  if (Current.ProtectedCount != Early->ProtectedCount ||
      Current.DynamicReservationsDeferredToOs != Early->DynamicReservationsDeferredToOs)
    return EFI_COMPROMISED_DATA;
  for (UINTN I = 0; I < Current.ProtectedCount; I++) {
    if (Current.Protected[I].Base != Early->Protected[I].Base ||
        Current.Protected[I].Length != Early->Protected[I].Length) return EFI_COMPROMISED_DATA;
    if (ForLinux && (Current.ProtectedType[I] != Early->ProtectedType[I] ||
                     Current.ProtectedWriteBack[I] != Early->ProtectedWriteBack[I])) return EFI_ACCESS_DENIED;
  }
  Status = OppoReviewLkReservations (View, Handoff, Early, &Review);
  if (Status != EFI_SUCCESS) return Status;
  if (Review.CompleteFreeClaims != ARRAY_SIZE (mLinuxFreeClaims) || !Review.LogoMatchesAdsp ||
      Review.CompleteTailMask != (1U << OPPO_RAM_TAIL_COUNT) - 1U) return EFI_ACCESS_DENIED;

  // The five low requests are checked here. Excluding a movable 400 MiB
  // allocation under Linux additionally requires the final EFI map.
  for (UINTN I = 0; I < OPPO_RAM_TAIL_COUNT; I++)
    if (!LowRequestsClear (OppoRamTail (I), Handoff)) return EFI_ACCESS_DENIED;
  return EFI_SUCCESS;
}

STATIC VOID SetTailPlan (OPPO_ADDITIONAL_MEMORY_PLAN *Plan)
{
  STATIC_ASSERT (OPPO_RAM_TAIL_COUNT <= ARRAY_SIZE (Plan->Free), "Tail plan too large");
  *Plan = (OPPO_ADDITIONAL_MEMORY_PLAN){0};
  Plan->Count = OPPO_RAM_TAIL_COUNT;
  Plan->TotalBytes = OPPO_RAM_TAIL_COUNT * OPPO_RAM_TAIL_BYTES;
  for (UINTN I = 0; I < Plan->Count; I++) Plan->Free[I] = OppoRamTail (I);
}

EFI_STATUS EFIAPI OppoPlanLkTailMemory (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_ADDITIONAL_MEMORY_PLAN *Plan
  )
{
  if (Plan == NULL) return EFI_INVALID_PARAMETER;
  EFI_STATUS Status = CheckTailMemory (View, Handoff, Early, FALSE);
  if (Status != EFI_SUCCESS) return Status;
  SetTailPlan (Plan);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS CollectWindows (LAB_PLAN *Lab, OPPO_MEMORY_RANGE R, CONST OPPO_MEMORY_RANGE *Windows,
                                  UINTN Count, BOOLEAN CheckGap)
{
  OPPO_ADDITIONAL_MEMORY_PLAN *Plan = &Lab->Plan;
  for (UINTN I = 0; I < Count; I++) {
    OPPO_MEMORY_RANGE Part = Intersection (R, Windows[I]);
    if (Part.Length == 0) continue;
    if (CheckGap && !GapIsClear (Part, Lab->Handoff)) return EFI_ACCESS_DENIED;
    if (Plan->Count == ARRAY_SIZE (Plan->Free)) return EFI_OUT_OF_RESOURCES;
    UINTN Position = Plan->Count;
    while (Position > 0 && Plan->Free[Position - 1].Base > Part.Base) {
      Plan->Free[Position] = Plan->Free[Position - 1];
      Position--;
    }
    Plan->Free[Position] = Part;
    Plan->Count++;
    Plan->TotalBytes += Part.Length;
    // In the OS profile a small gap cannot stand in for a missing main window.
    if (!CheckGap || Lab->Mode == DiagnosticGaps) Lab->Bytes[Part.Base >= OPPO_RAM_LAB_HIGH] += Part.Length;
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI Collect (OPPO_MEMORY_RANGE R, VOID *Context)
{
  LAB_PLAN *Lab = Context;
  Lab->SsmrFree += Intersection (R, mSsmr).Length;
  if (Lab->Mode != DiagnosticGaps) {
    EFI_STATUS Status = CollectWindows (Lab, R, mWindows, ARRAY_SIZE (mWindows), FALSE);
    if (Status != EFI_SUCCESS) return Status;
  }
  if (Lab->Mode == DiagnosticWindows) return EFI_SUCCESS;
  return CollectWindows (Lab, R, mOppoRamGapWindows, ARRAY_SIZE (mOppoRamGapWindows), TRUE);
}

STATIC EFI_STATUS PlanMemory (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, PLAN_MODE Mode, OPPO_ADDITIONAL_MEMORY_PLAN *Plan
  )
{
  OPPO_LK_MEMORY_INVENTORY Inventory;
  LAB_PLAN Candidate = {0};
  if (View == NULL || Handoff == NULL || Early == NULL || Plan == NULL) return EFI_INVALID_PARAMETER;
  if (Mode != DiagnosticWindows && !RecoveryModemProfile (View)) return EFI_ACCESS_DENIED;
  if (!DynamicProfile (View, Handoff, FALSE)) return EFI_UNSUPPORTED;
  if (Handoff->ReservedCount > ARRAY_SIZE (Handoff->Reserved)) return EFI_COMPROMISED_DATA;
  for (UINTN I = 0; I < Handoff->ReservedCount; I++) {
    OPPO_MEMORY_RANGE R = Handoff->Reserved[I];
    if (R.Length == 0 || R.Length > MAX_UINT64 - R.Base) return EFI_COMPROMISED_DATA;
  }
  Candidate.Mode = Mode;
  Candidate.Handoff = Handoff;
  EFI_STATUS Status = OppoVisitLkFreePages (View, Handoff, Early, Collect, &Candidate, &Inventory);
  if (Status != EFI_SUCCESS) return Status;
  if (!BoardRanksMatch (&Inventory)) return EFI_UNSUPPORTED;
  if ((Mode != DiagnosticGaps && Candidate.SsmrFree != mSsmr.Length) || Candidate.Bytes[0] == 0 || Candidate.Bytes[1] == 0)
    return EFI_ACCESS_DENIED;
  *Plan = Candidate.Plan;
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI OppoPlanLkDiagnosticMemory (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_ADDITIONAL_MEMORY_PLAN *Plan
  )
{
  return PlanMemory (View, Handoff, Early, DiagnosticWindows, Plan);
}

EFI_STATUS EFIAPI OppoPlanLkGapMemory (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_ADDITIONAL_MEMORY_PLAN *Plan
  )
{
  return PlanMemory (View, Handoff, Early, DiagnosticGaps, Plan);
}

EFI_STATUS EFIAPI OppoPlanLkOsMemory (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_ADDITIONAL_MEMORY_PLAN *Plan
  )
{
  return PlanMemory (View, Handoff, Early, OsWindowsAndGaps, Plan);
}

// Pin the measured control even if the general OS policy later expands.
STATIC CONST OPPO_MEMORY_RANGE mLinuxControl[] = {
  {0x7fa41000, 0x7f000}, {0xbf600000, 0x900000}, {0xbff40000, 0x30000},
  {0xbfff0000, 0xf000}, {0xd0000000, 0x2fff6000}, {0x100000000ULL, 0xa0000000},
  {0x1bf000000ULL, 0x44000}
};

STATIC EFI_STATUS PlanLinuxMemory (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
  OPPO_ADDITIONAL_MEMORY_PLAN *Tails, BOOLEAN High, BOOLEAN Rank
  )
{
  OPPO_ADDITIONAL_MEMORY_PLAN Combined;
  UINTN A = (UINTN)Plan, B = (UINTN)Tails;
  if (Plan == NULL || Tails == NULL || (A > B ? A - B : B - A) < sizeof (*Plan))
    return EFI_INVALID_PARAMETER;
  EFI_STATUS Status = CheckTailMemory (View, Handoff, Early, TRUE);
  if (Status != EFI_SUCCESS) return Status;
  // The same boot must show the unmapped SSPM owner and the full free
  // band. Keep the latter out of both HOBs and translation tables.
  OPPO_LK_SSPM_REVIEW Sspm;
  Status = OppoReviewLkSspm (View, Handoff, Early, &Sspm);
  if (Status != EFI_SUCCESS) return Status;
  BOOLEAN FixedExcluded = FALSE;
  for (UINTN I = 0; I < Early->ProtectedCount; I++) {
    OPPO_MEMORY_RANGE R = Early->Protected[I];
    if (R.Base == OPPO_SSPM_FIXED_BASE && R.Length == OPPO_SSPM_FIXED_SIZE &&
        Early->ProtectedType[I] == EfiReservedMemoryType && !Early->ProtectedWriteBack[I])
      FixedExcluded = TRUE;
  }
  if (!FixedExcluded) return EFI_ACCESS_DENIED;
  Status = OppoPlanLkOsMemory (View, Handoff, Early, &Combined);
  if (Status != EFI_SUCCESS) return Status;
  if (Combined.Count != ARRAY_SIZE (mLinuxControl) || Combined.TotalBytes != 3418080ULL * 1024)
    return EFI_ACCESS_DENIED;
  for (UINTN I = 0; I < Combined.Count; I++)
    if (Combined.Free[I].Base != mLinuxControl[I].Base || Combined.Free[I].Length != mLinuxControl[I].Length)
      return EFI_ACCESS_DENIED;

  // All tails lie between control ranges 0 and 1. Expand in place to keep
  // just one full plan on the SEC stack, then check the ordered union.
  if (OPPO_RAM_TAIL_COUNT > ARRAY_SIZE (Combined.Free) - Combined.Count) return EFI_OUT_OF_RESOURCES;
  for (UINTN I = Combined.Count - 1; I > 0; I--) Combined.Free[I + OPPO_RAM_TAIL_COUNT] = Combined.Free[I];
  for (UINTN I = 0; I < OPPO_RAM_TAIL_COUNT; I++) Combined.Free[I + 1] = OppoRamTail (I);
  Combined.Count += OPPO_RAM_TAIL_COUNT;
  Combined.TotalBytes += OPPO_RAM_TAIL_COUNT * OPPO_RAM_TAIL_BYTES;
  UINT64 End = 0;
  for (UINTN I = 0; I < Combined.Count; I++) {
    OPPO_MEMORY_RANGE R = Combined.Free[I];
    if (R.Base < End || Intersection (R, mSsmr).Length != 0) return EFI_ACCESS_DENIED;
    End = R.Base + R.Length;
  }
  if (High) {
    // Keep a distinct resource and allocation HOB for the whole extension.
    // No change to the seven control extents, low tails or the SSMR boundary.
    STATIC_ASSERT (OPPO_HIGH_GAP_SIZE == 96ULL * SIZE_1MB, "Unexpected high window");
    STATIC_ASSERT (OPPO_HIGH_GAP_BASE == OPPO_RAM_LAB_HIGH_LIMIT, "Unexpected control end");
    if (Combined.Count != 38 || Combined.Count >= ARRAY_SIZE (Combined.Free) ||
        Combined.TotalBytes != 3735520ULL * 1024) return EFI_ACCESS_DENIED;
    UINTN Index = Combined.Count - 1;
    OPPO_MEMORY_RANGE Prev = Combined.Free[Index - 1];
    if (Prev.Base + Prev.Length != OPPO_HIGH_GAP_BASE ||
        Combined.Free[Index].Base != OPPO_SSMR_BASE + OPPO_SSMR_SIZE) return EFI_ACCESS_DENIED;
    Combined.Free[Index + 1] = Combined.Free[Index];
    Combined.Free[Index] = (OPPO_MEMORY_RANGE){OPPO_HIGH_GAP_BASE, OPPO_HIGH_GAP_SIZE};
    Combined.Count++;
    Combined.TotalBytes += OPPO_HIGH_GAP_SIZE;
  }
  if (Rank) {
    STATIC_ASSERT (OPPO_RANK_WINDOW_END == OPPO_RAM_LAB_LOW, "Unexpected rank boundary");
    STATIC_ASSERT (OPPO_SSMR_SIZE > OPPO_RANK_WINDOW_SIZE, "Review SSMR hint again");
    // Preserve exact HOB bounds even though the next control range is adjacent.
    UINTN Index = 4 + OPPO_RAM_TAIL_COUNT;
    if (!High || Combined.Count != 39 || Combined.Count >= ARRAY_SIZE (Combined.Free) ||
        Combined.TotalBytes != 3833824ULL * 1024 ||
        Combined.Free[Index - 1].Base + Combined.Free[Index - 1].Length > OPPO_RANK_WINDOW_BASE ||
        Combined.Free[Index].Base != OPPO_RANK_WINDOW_END) return EFI_ACCESS_DENIED;
    for (UINTN I = Combined.Count; I > Index; I--) Combined.Free[I] = Combined.Free[I - 1];
    Combined.Free[Index] = (OPPO_MEMORY_RANGE){OPPO_RANK_WINDOW_BASE, OPPO_RANK_WINDOW_SIZE};
    Combined.Count++;
    Combined.TotalBytes += OPPO_RANK_WINDOW_SIZE;
  }
  *Plan = Combined;
  SetTailPlan (Tails);
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI OppoPlanLkLinuxTailMemory (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
  OPPO_ADDITIONAL_MEMORY_PLAN *Tails
  )
{
  return PlanLinuxMemory (View, Handoff, Early, Plan, Tails, FALSE, FALSE);
}

#ifdef OPPO_LK_CONSUMER_INVENTORY
EFI_STATUS EFIAPI OppoPlanLkLinuxHighMemory (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
  OPPO_ADDITIONAL_MEMORY_PLAN *Tails
  )
{
  OPPO_LK_CONSUMER_REVIEW Review;
  if (!Plan || !Tails) return EFI_INVALID_PARAMETER;
  EFI_STATUS Status = OppoReviewLkConsumers (View, Handoff, Early, &Review);
  if (Status != EFI_SUCCESS) return Status;
  // Reuse the control plan's stack frame. Do not stage two further copies
  // of its 101-slot buffers on the 16 KiB SEC entry stack.
  return PlanLinuxMemory (View, Handoff, Early, Plan, Tails, TRUE, FALSE);
}

typedef struct {
  UINT32 Handle;
  UINT32 Hints;
  UINT32 References;
} RANK_LINKS;

STATIC BOOLEAN SameText (CONST CHAR8 *A, CONST CHAR8 *B)
{
  while (*A && *A == *B) { A++; B++; }
  return *A == *B;
}

STATIC EFI_STATUS EFIAPI CheckRankLinks (CONST CHAR8 *Path, CONST CHAR8 *Name,
                                         CONST UINT8 *Data, UINT32 Bytes, VOID *Context)
{
  RANK_LINKS *Links = Context;
  if (SameText (Name, "alloc-range") &&
      (!SameText (Path, "/reserved-memory/ssmr-reserved-cma_memory") || ++Links->Hints != 1))
    return EFI_ACCESS_DENIED;
  if (SameText (Name, "memory-region")) {
    if (Bytes % 4) return EFI_COMPROMISED_DATA;
    for (UINT32 I = 0; I < Bytes; I += 4) {
      if (Number (Data + I, 4) == Links->Handle &&
          (!SameText (Path, "/ssmr") || Bytes != 4 || ++Links->References != 1))
        return EFI_ACCESS_DENIED;
    }
  }
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI OppoPlanLkLinuxRankMemory (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
  OPPO_ADDITIONAL_MEMORY_PLAN *Tails
  )
{
  OPPO_LK_CONSUMER_REVIEW Review;
  CONST CHAR8 *Cma = "/reserved-memory/ssmr-reserved-cma_memory";
  CONST VOID *Handle;
  UINT32 Count;
  if (!Plan || !Tails) return EFI_INVALID_PARAMETER;
  EFI_STATUS Status = OppoReviewLkConsumers (View, Handoff, Early, &Review);
  if (Status != EFI_SUCCESS) return Status;
  // The only singular hint belongs to a reusable dynamic request. A live
  // 400 MiB request cannot fit the 256 MiB hint. This ACPI lab keeps its
  // entire high placement reserved and never hands the device DT to Linux.
  if (Review.RankWindowCount != 1 || Review.RankWindowBytes != OPPO_RANK_WINDOW_SIZE ||
      OppoFdtPropertyCount (View, Cma, &Count) != EFI_SUCCESS || Count != 6 ||
      OppoFdtPropertyCount (View, "/ssmr", &Count) != EFI_SUCCESS || Count != 2 ||
      !Property (View, Cma, "phandle", 4, &Handle))
    return EFI_ACCESS_DENIED;
  for (UINTN I = 0; I < ARRAY_SIZE (mLowRequests); I++)
    if (0x40000000ULL + mLowRequests[I].WindowLength > OPPO_RANK_WINDOW_BASE)
      return EFI_ACCESS_DENIED;
  RANK_LINKS Links = {(UINT32)Number (Handle, 4), 0, 0};
  if (OppoFdtVisitProperties (View, CheckRankLinks, &Links) != EFI_SUCCESS ||
      Links.Hints != 1 || Links.References != 1) return EFI_ACCESS_DENIED;
  return PlanLinuxMemory (View, Handoff, Early, Plan, Tails, TRUE, TRUE);
}

typedef struct {
  UINT32 Wifi;
  UINT32 Conn;
  UINT32 WifiUsers;
  UINT32 ConnUsers;
} PREFIX_LINKS;

STATIC EFI_STATUS EFIAPI CheckPrefixLinks (CONST CHAR8 *Path, CONST CHAR8 *Name,
                                           CONST UINT8 *Data, UINT32 Bytes, VOID *Context)
{
  PREFIX_LINKS *Links = Context;
  if (!SameText (Name, "memory-region")) return EFI_SUCCESS;
  if (!Bytes || Bytes % 4) return EFI_COMPROMISED_DATA;
  for (UINT32 I = 0; I < Bytes; I += 4) {
    UINT64 Handle = Number (Data + I, 4);
    if (!Handle || Handle == MAX_UINT32) return EFI_COMPROMISED_DATA;
    if (Handle == Links->Wifi &&
        (Bytes != 4 || !SameText (Path, "/soc/wifi@18000000") || ++Links->WifiUsers != 1))
      return EFI_ACCESS_DENIED;
    if (Handle == Links->Conn &&
        (Bytes != 4 || !SameText (Path, "/soc/consys@18002000") || ++Links->ConnUsers != 1))
      return EFI_ACCESS_DENIED;
  }
  return EFI_SUCCESS;
}

STATIC BOOLEAN TwoPowerWindows (CONST VOID *Raw)
{
  CONST UINT8 *Data = Raw;
  return Number (Data, 8) == OPPO_RAM_INFRA_BASE && Number (Data + 8, 8) == 4096 &&
         Number (Data + 16, 8) == OPPO_RAM_SPM_BASE && Number (Data + 24, 8) == 4096;
}

STATIC BOOLEAN ByteString (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Path, CONST CHAR8 *Name,
                           CONST CHAR8 *Expected, UINT32 Size)
{
  CONST VOID *Data;
  if (!Property (View, Path, Name, Size, &Data)) return FALSE;
  for (UINT32 I = 0; I < Size; I++)
    if (((CONST CHAR8 *)Data)[I] != Expected[I]) return FALSE;
  return TRUE;
}

STATIC BOOLEAN PrefixBindings (CONST OPPO_FDT_VIEW *View)
{
  CONST CHAR8 *Infra = "/soc/clock-reset-controller@10001000";
  CONST CHAR8 *Power = "/soc/scpsys@10006000";
  CONST CHAR8 *Spm = "/soc/spm@10006000";
  CONST CHAR8 *Conn = "/soc/consys@18002000";
  STATIC CONST CHAR8 InfraNames[] = "mediatek,common-infracfg_ao\0mediatek,infracfg_ao\0"
                                   "mediatek,mt6779-infracfg_ao\0syscon\0simple-mfd";
  STATIC CONST CHAR8 Clocks[] = "conn\0ccif";
  CONST VOID *Data, *Wifi, *Radio;
  if (!NodeEnabled (View, Power) || !NodeEnabled (View, Spm) || !NodeEnabled (View, Infra) ||
      !TextIs (View, Power, "compatible", "mediatek,mt6779-scpsys") ||
      !TextIs (View, Spm, "compatible", "mediatek,spm") ||
      !ByteString (View, Infra, "compatible", InfraNames, sizeof (InfraNames)) ||
      !WindowIs (View, Spm, "reg", OPPO_RAM_SPM_BASE, 4096) ||
      !WindowIs (View, Infra, "reg", OPPO_RAM_INFRA_BASE, 4096) ||
      !Property (View, Power, "reg", 80, &Data) || !TwoPowerWindows (Data) ||
      !Property (View, Conn, "reg", 192, &Data) || !TwoPowerWindows ((CONST UINT8 *)Data + 32) ||
      !ValueIs (View, Power, "#power-domain-cells", 4, 1) || !ValueIs (View, Power, "#clock-cells", 4, 1) ||
      !ValueIs (View, Infra, "#clock-cells", 4, 1) ||
      !ByteString (View, Conn, "clock-names", Clocks, sizeof (Clocks)) ||
      !Property (View, Conn, "clocks", 16, &Data)) return FALSE;
  UINT32 Scp = (UINT32)Number (Data, 4);
  UINT32 Bus = (UINT32)Number ((CONST UINT8 *)Data + 8, 4);
  if (!Scp || !Bus || Scp == MAX_UINT32 || Bus == MAX_UINT32 || Scp == Bus ||
      Number ((CONST UINT8 *)Data + 4, 4) != 2 || Number ((CONST UINT8 *)Data + 12, 4) != 102 ||
      !ValueIs (View, Power, "phandle", 4, Scp) || !ValueIs (View, Infra, "phandle", 4, Bus) ||
      !OppoFdtUniquePhandle (View, Scp) || !OppoFdtUniquePhandle (View, Bus) ||
      !Property (View, "/reserved-memory/wifi-reserve-memory", "phandle", 4, &Wifi) ||
      !Property (View, "/reserved-memory/consys-reserve-memory", "phandle", 4, &Radio)) return FALSE;
  PREFIX_LINKS Links = {(UINT32)Number (Wifi, 4), (UINT32)Number (Radio, 4), 0, 0};
  return OppoFdtVisitProperties (View, CheckPrefixLinks, &Links) == EFI_SUCCESS &&
         Links.WifiUsers == 1 && Links.ConnUsers == 1;
}

// Inventory only. The first eight rows of mLinuxCandidates are disjoint
// windows below 2 GiB. The final no-map dramc-rk1 page is never included.
STATIC EFI_STATUS EFIAPI CountLowWindows (OPPO_MEMORY_RANGE R, VOID *Context)
{
  OPPO_LK_LOW_REVIEW *Review = Context;
  for (UINTN I = 0; I < OPPO_LOW_WINDOW_COUNT; I++) {
    UINT64 Start = mLinuxCandidates[I].Start;
    OPPO_MEMORY_RANGE Window = {Start, mLinuxCandidates[I].End - Start};
    Review->Low[I] += Intersection (R, Window).Length;
  }
  Review->Edge[0] += Intersection (R, (OPPO_MEMORY_RANGE)OPPO_EDGE_LOW_RANGE).Length;
  Review->Edge[1] += Intersection (R, (OPPO_MEMORY_RANGE)OPPO_EDGE_HIGH_RANGE).Length;
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI OppoReviewLkLow (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_LK_LOW_REVIEW *Review
  )
{
  OPPO_LK_MEMORY_INVENTORY Inventory;
  OPPO_LK_CONSUMER_REVIEW Consumers;
  OPPO_LK_LOW_REVIEW Result = {0};
  if (!View || !Handoff || !Early || !Review) return EFI_INVALID_PARAMETER;
  EFI_STATUS Status = OppoReviewLkConsumers (View, Handoff, Early, &Consumers);
  if (Status != EFI_SUCCESS) return Status;
  if (!PrefixBindings (View)) return EFI_ACCESS_DENIED;
  Status = OppoVisitLkFreePages (View, Handoff, Early, CountLowWindows, &Result, &Inventory);
  if (Status != EFI_SUCCESS) return Status;
  *Review = Result;
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI OppoPlanLkLinuxEdgeMemory (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
  OPPO_ADDITIONAL_MEMORY_PLAN *Tails
  )
{
  STATIC CONST CHAR8 Last[] = "/reserved-memory/mblock-2-dramc-rk1";
  STATIC_ASSERT (OPPO_EDGE_LOW_BASE == OPPO_RAM_LAB_LOW_LIMIT &&
                 OPPO_EDGE_LOW_BASE + OPPO_EDGE_LOW_SIZE == OPPO_RAM_LAB_HIGH, "Low edge");
  STATIC_ASSERT (OPPO_EDGE_HIGH_BASE == OPPO_SSMR_BASE + OPPO_SSMR_SIZE + 0x44000 &&
                 OPPO_EDGE_HIGH_BASE + OPPO_EDGE_HIGH_SIZE == OPPO_DRAMC_RK1_BASE, "High edge");
  STATIC_ASSERT (OPPO_RAM_TAIL_COUNT + ARRAY_SIZE (mLinuxControl) + 5 <= OPPO_MAX_ADDITIONAL_RANGES,
                 "Edge plan and optional kernel workspace exceed capacity");
  if (!View || !Handoff || !Early || !Plan || !Tails || Plan == Tails) return EFI_INVALID_PARAMETER;
  CONST VOID *Data;
  if (Handoff->ReservedCount > ARRAY_SIZE (Handoff->Reserved)) return EFI_COMPROMISED_DATA;
  OPPO_LK_LOW_REVIEW Review;
  EFI_STATUS Status = OppoReviewLkLow (View, Handoff, Early, &Review);
  if (Status != EFI_SUCCESS) return Status;
  if (Review.Edge[0] != OPPO_EDGE_LOW_SIZE || Review.Edge[1] != OPPO_EDGE_HIGH_SIZE ||
      !NodeEnabled (View, Last) || !Property (View, Last, "no-map", 0, &Data) ||
      !Absent (View, Last, "reusable") || !WindowIs (View, Last, "reg", OPPO_DRAMC_RK1_BASE, EFI_PAGE_SIZE))
    return EFI_ACCESS_DENIED;
  // Require that the same page also made it into the parsed handoff. The
  // rank planner rebuilds and checks all protected types before returning.
  BOOLEAN Fixed = FALSE;
  for (UINTN I = 0; I < Handoff->ReservedCount; I++) {
    OPPO_MEMORY_RANGE R = Handoff->Reserved[I];
    if (R.Base == OPPO_DRAMC_RK1_BASE && R.Length == EFI_PAGE_SIZE &&
        Handoff->ReservedFlags[I] == OPPO_RESERVATION_NO_MAP) Fixed = TRUE;
  }
  if (!Fixed) return EFI_ACCESS_DENIED;
  Status = OppoPlanLkLinuxRankMemory (View, Handoff, Early, Plan, Tails);
  if (Status != EFI_SUCCESS) return Status;
  // Keep the original resource extents and both exact, separate pins.
  // The rank control ends in the high window, the gap and the 272 KiB
  // above SSMR. Insert the low edge immediately before those three.
  UINTN At = Plan->Count - 3;
  for (UINTN I = Plan->Count; I > At; I--) Plan->Free[I] = Plan->Free[I - 1];
  Plan->Free[At] = (OPPO_MEMORY_RANGE)OPPO_EDGE_LOW_RANGE;
  Plan->Free[Plan->Count + 1] = (OPPO_MEMORY_RANGE)OPPO_EDGE_HIGH_RANGE;
  Plan->Count += 2;
  Plan->TotalBytes += OPPO_EDGE_LOW_SIZE + OPPO_EDGE_HIGH_SIZE;
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI OppoPlanLkLinuxPrefixMemory (
  CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
  CONST OPPO_EARLY_MEMORY_PLAN *Early, OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
  OPPO_ADDITIONAL_MEMORY_PLAN *Tails
  )
{
  if (!View || !Handoff || !Early || !Plan || !Tails) return EFI_INVALID_PARAMETER;
  if (!PrefixBindings (View)) return EFI_ACCESS_DENIED;
  EFI_STATUS Status = OppoPlanLkLinuxRankMemory (View, Handoff, Early, Plan, Tails);
  if (Status != EFI_SUCCESS) return Status;
  // The rank planner already proves every byte of the extended band free
  // in this handoff. Do not merge the new allocations with adjacent tails.
  STATIC_ASSERT (OPPO_RAM_PREFIX_COUNT + 1 == OPPO_RAM_TAIL_COUNT, "Unexpected prefix count");
  STATIC_ASSERT (OPPO_RAM_PREFIX_COUNT + OPPO_RAM_TAIL_COUNT + ARRAY_SIZE (mLinuxControl) + 2
                 <= OPPO_MAX_ADDITIONAL_RANGES, "Prefix plan exceeds capacity");
  for (UINTN I = Plan->Count; I > 1; I--) {
    UINTN Index = I - 1;
    if (Index > OPPO_RAM_PREFIX_COUNT) Plan->Free[Index + OPPO_RAM_PREFIX_COUNT] = Plan->Free[Index];
    else {
      Plan->Free[2 * Index] = Plan->Free[Index];
      Plan->Free[2 * Index - 1] = OppoRamPrefix (Index - 1);
    }
  }
  Plan->Count += OPPO_RAM_PREFIX_COUNT;
  Plan->TotalBytes += OPPO_RAM_PREFIX_COUNT * OPPO_RAM_PREFIX_BYTES;
  return EFI_SUCCESS;
}
#endif

#ifdef OPPO_HOST_SSPM_PROJECTION
EFI_STATUS EFIAPI OppoProjectSspmMemory (
  CONST OPPO_ADDITIONAL_MEMORY_PLAN *Control, BOOLEAN Pilot,
  OPPO_ADDITIONAL_MEMORY_PLAN *Projection
  )
{
  STATIC_ASSERT (ARRAY_SIZE (mLinuxControl) + OPPO_RAM_TAIL_COUNT + OPPO_SSPM_PIECE_COUNT
                 <= OPPO_MAX_ADDITIONAL_RANGES, "Insufficient projection capacity");
  UINTN A = (UINTN)Control, B = (UINTN)Projection;
  if (!Control || !Projection || Pilot > TRUE || (A > B ? A - B : B - A) < sizeof (*Control))
    return EFI_INVALID_PARAMETER;
  if (Control->Count != ARRAY_SIZE (mLinuxControl) + OPPO_RAM_TAIL_COUNT ||
      Control->TotalBytes != 3735520ULL * 1024) return EFI_ACCESS_DENIED;
  for (UINTN I = 0; I < Control->Count; I++) {
    OPPO_MEMORY_RANGE Expected = I == 0 ? mLinuxControl[0] :
      I <= OPPO_RAM_TAIL_COUNT ? OppoRamTail (I - 1) : mLinuxControl[I - OPPO_RAM_TAIL_COUNT];
    if (Control->Free[I].Base != Expected.Base || Control->Free[I].Length != Expected.Length)
      return EFI_ACCESS_DENIED;
  }

  OPPO_ADDITIONAL_MEMORY_PLAN Combined = {0};
  UINTN First = Pilot ? OPPO_SSPM_PILOT_FIRST : 0;
  UINTN Count = Pilot ? OPPO_SSPM_PILOT_COUNT : OPPO_SSPM_PIECE_COUNT;
  UINT64 End = 0;
  for (UINTN I = 0; I < Control->Count + Count; I++) {
    OPPO_MEMORY_RANGE R = I == 0 ? Control->Free[0] :
      I <= Count ? OppoSspmPiece (First + I - 1) : Control->Free[I - Count];
    if (R.Base < End || !R.Length || ((R.Base | R.Length) & (EFI_PAGE_SIZE - 1)) ||
        R.Length > MAX_UINT64 - R.Base || Intersection (R, mSsmr).Length)
      return EFI_ACCESS_DENIED;
    End = R.Base + R.Length;
    Combined.Free[Combined.Count++] = R;
    Combined.TotalBytes += R.Length;
  }
  if (Combined.TotalBytes != (Pilot ? 3878824ULL : 4057892ULL) * 1024)
    return EFI_ACCESS_DENIED;
  *Projection = Combined;
  return EFI_SUCCESS;
}
#endif
