/** @file
  Original conservative plan for the first UEFI memory pool and protections.
  SPDX-License-Identifier: BSD-2-Clause
**/
#ifndef OPPO_MEMORY_PLAN_LIB_H
#define OPPO_MEMORY_PLAN_LIB_H

#include <Uefi.h>
#include <Library/OppoHandoffLib.h>

// High CMA interval reported by the CPH2205 stock SSMR driver.
#define OPPO_SSMR_BASE  0x1a6000000ULL
#define OPPO_SSMR_SIZE  0x19000000ULL
// Adjacent Linux sparse metadata. Only the high lab may test this range.
#define OPPO_HIGH_GAP_BASE  0x1a0000000ULL
#define OPPO_HIGH_GAP_SIZE  (OPPO_SSMR_BASE - OPPO_HIGH_GAP_BASE)

// First 256 MiB in rank 1. The SSMR request in the live handoff is
// larger than this historical hint. Only the rank lab may add the interval.
#define OPPO_RANK_WINDOW_BASE  0xc0000000ULL
#define OPPO_RANK_WINDOW_SIZE  0x10000000ULL
#define OPPO_RANK_WINDOW_END   (OPPO_RANK_WINDOW_BASE + OPPO_RANK_WINDOW_SIZE)

// Two disjoint ranges allocated by the stock recovery kernel after LK handoff.
// Do not round the upper one across the last no-map page of the second rank.
#define OPPO_EDGE_LOW_BASE    0xffff6000ULL
#define OPPO_EDGE_LOW_SIZE    0xa000ULL
#define OPPO_EDGE_HIGH_BASE   0x1bf044000ULL
#define OPPO_EDGE_HIGH_SIZE   0xfbb000ULL
#define OPPO_DRAMC_RK1_BASE   0x1bffff000ULL
#define OPPO_EDGE_LOW_RANGE   {OPPO_EDGE_LOW_BASE, OPPO_EDGE_LOW_SIZE}
#define OPPO_EDGE_HIGH_RANGE  {OPPO_EDGE_HIGH_BASE, OPPO_EDGE_HIGH_SIZE}

// Dedicated workspace inside the stock kernel's effective image footprint.
// The executable FD still occupies exactly the first 8 MiB.
#define OPPO_SLOT_BASE   0x40880000ULL
#define OPPO_SLOT_SIZE   0x02400000ULL
#define OPPO_SLOT_END    (OPPO_SLOT_BASE + OPPO_SLOT_SIZE)
#define OPPO_SLOT_RANGE  {OPPO_SLOT_BASE, OPPO_SLOT_SIZE}
#define OPPO_SLOT_GUARD1_BASE  OPPO_SLOT_END
#define OPPO_SLOT_GUARD1_END   0x43000000ULL
#define OPPO_SLOT_GUARD2_BASE  0x47000000ULL
#define OPPO_SLOT_GUARD2_END   0x47c80000ULL

// The fixed SSPM firmware is a no-map owner. The separate low band is
// deliberately absent from the CPH2205 Linux tails diagnostic.
#define OPPO_SSPM_FIXED_BASE  0x7fac0000ULL
#define OPPO_SSPM_FIXED_SIZE  SIZE_1MB
#define OPPO_SSPM_BAND_BASE   0x80000000ULL
#define OPPO_SSPM_BAND_SIZE   SIZE_512MB

typedef struct {
  OPPO_MEMORY_RANGE Image;
  OPPO_MEMORY_RANGE Pool;
  OPPO_MEMORY_RANGE Protected[OPPO_MAX_BOOT_RESERVATIONS + 1];
  EFI_MEMORY_TYPE ProtectedType[OPPO_MAX_BOOT_RESERVATIONS + 1];
  BOOLEAN ProtectedWriteBack[OPPO_MAX_BOOT_RESERVATIONS + 1];
  UINTN ProtectedCount;
  UINT32 DynamicReservationsDeferredToOs;
  UINT32 EmptyNodesIgnored;
} OPPO_EARLY_MEMORY_PLAN;

// Seven control ranges, 31 measured tails and up to 63 simulated pieces.
// This limit is independent of the fixed FDT reservation table.
#define OPPO_MAX_ADDITIONAL_RANGES  101U

typedef struct {
  OPPO_MEMORY_RANGE Free[OPPO_MAX_ADDITIONAL_RANGES];
  UINTN Count;
  UINT64 TotalBytes;
} OPPO_ADDITIONAL_MEMORY_PLAN;

/**
  Plan a bounded pool, firmware image and page-rounded fixed exclusions. No HOBs,
  allocations, page-table changes or hardware accesses are made. Only the image
  and chosen pool are candidates for initial UEFI-owned RAM; this is not a map of
  all DRAM. Dynamic DT reservations remain deferred to the OS per DTSpec 3.5.4.
  Nonempty unresolved nodes and overlapping rounded exclusions are rejected.
  ReserveStaticForOs retains fixed reservations in the UEFI map when the OS
  does not receive the platform DT. It does not change firmware mappings.
  Failure leaves Plan unchanged.
**/
EFI_STATUS EFIAPI OppoPlanEarlyMemory (
  IN CONST OPPO_BOOT_HANDOFF *Handoff, IN OPPO_MEMORY_RANGE Image,
  IN OPPO_MEMORY_RANGE Pool, IN BOOLEAN ReserveStaticForOs,
  OUT OPPO_EARLY_MEMORY_PLAN *Plan
  );

/** Plan additional RAM within one bounded, page-aligned window (16 MiB..2 GiB).
    Revalidates the early plan, requires declared RAM, excludes every rounded
    fixed reservation, image and initial pool, and rejects ambiguous RAM banks.
    Dynamic OS reservations are not allocated here. No physical access occurs;
    failure leaves Additional unchanged. */
EFI_STATUS EFIAPI OppoPlanAdditionalMemory (
  IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN OPPO_MEMORY_RANGE Image, IN OPPO_MEMORY_RANGE Pool,
  IN OPPO_MEMORY_RANGE Window, OUT OPPO_ADDITIONAL_MEMORY_PLAN *Additional
  );

typedef struct {
  OPPO_MEMORY_RANGE Ranks[4];
  UINT32 RankCount;
  UINT32 FreeCount;
  UINT32 OwnerCount;
  UINT32 RankWindowCount; // Exact free LK records, before page-rounded exclusions.
  UINT32 LogoBufferCount;
  OPPO_MEMORY_RANGE LogoBuffer;
  UINT32 SspmOwnerCount;
  UINT32 SspmOwnerMapped;
  OPPO_MEMORY_RANGE SspmFirmware;
  UINT64 InstalledBytes;
  UINT64 HighBytesAfterFixed;
  OPPO_MEMORY_RANGE LargestHighExtent;
} OPPO_LK_MEMORY_INVENTORY;

/** Inspect the CPH2205 LK v2 tables from the same immutable FDT used to build
    Handoff and Early. Count whole high pages after fixed exclusions. Dynamic
    reservations still need placement, so these counts do not confer ownership.
    No access to the described pages. Failure leaves Inventory unchanged. */
EFI_STATUS EFIAPI OppoInspectLkMemory (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_LK_MEMORY_INVENTORY *Inventory
  );

/** Visit full pages of validated LK free records after fixed exclusions, in LK
    order. Dynamic requests are still outstanding. The visitor must not access
    the pages. A visitor error stops the walk and leaves Inventory unchanged. */
typedef EFI_STATUS (EFIAPI *OPPO_LK_PAGE_VISITOR)(
  IN OPPO_MEMORY_RANGE Range, IN OUT VOID *Context
  );

EFI_STATUS EFIAPI OppoVisitLkFreePages (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, IN OPPO_LK_PAGE_VISITOR Visitor OPTIONAL,
  IN OUT VOID *Context OPTIONAL, OUT OPPO_LK_MEMORY_INVENTORY *Inventory
  );

/** Compute candidates for an isolated CPH2205 diagnostic. Intersect live
    whole free pages with reviewed board windows outside dynamic reservations.
    No HOBs, mappings or reads/writes of candidate pages. Outputs are committed
    only on success. View, Handoff and Early must describe the same boot. */
EFI_STATUS EFIAPI OppoPlanLkDiagnosticMemory (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_ADDITIONAL_MEMORY_PLAN *Plan
  );

typedef struct {
  UINT64 CandidateLowBytes;
  UINT64 CandidateHighBytes;
  UINT64 FreeTailBytes;
  UINT32 CompleteTailMask; // Bit I denotes complete LK coverage after fixed exclusions.
  UINT32 CompleteFreeClaims;
  BOOLEAN LogoMatchesAdsp;
} OPPO_LK_RESERVATION_REVIEW;

typedef struct {
  UINT64 FreeBandBytes;
  UINT64 PilotBytes;
  UINT64 FullBytes;
} OPPO_LK_SSPM_REVIEW;

#ifdef OPPO_LK_CONSUMER_INVENTORY
typedef struct {
  UINT64 BandBytes;       // Entire LK coverage, including tails and exclusions.
  UINT64 PrefixBytes;     // Prospective additions only. No ownership inferred.
  UINT64 GuardBytes;
  UINT64 HistoricalBytes; // Union of both Wi-Fi/consys placement orders.
  UINT64 ScpBytes;        // Separate historical range below this band.
  UINT64 HighGapBytes;    // LK free coverage before Linux sparse initialization.
  UINT64 SsmrBytes;       // Remains excluded regardless of LK coverage.
  UINT64 RankWindowBytes; // After all exclusions, used only for the rank lab.
  UINT32 RankWindowCount;
} OPPO_LK_CONSUMER_REVIEW;

#define OPPO_LOW_WINDOW_COUNT  8U
typedef struct {
  UINT64 Low[OPPO_LOW_WINDOW_COUNT];
  UINT64 Edge[2];
} OPPO_LK_LOW_REVIEW;

/** Match the board, consumers and power bindings before read-only sampling.
    Per-window byte counts never grant access to the corresponding pages. */
EFI_STATUS EFIAPI OppoReviewLkLow (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_LK_LOW_REVIEW *Review
  );

/** Inventory only. Match recovery device properties and LK free pages.
    Success does not imply device inactivity or authorize memory use. */
EFI_STATUS EFIAPI OppoReviewLkConsumers (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_LK_CONSUMER_REVIEW *Review
  );

/** Extend only the measured Linux tails control with the exact high window.
    The additional extent must be pinned by SEC until the DXE integrity test.
    Failure leaves both outputs unchanged. */
EFI_STATUS EFIAPI OppoPlanLkLinuxHighMemory (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
  OUT OPPO_ADDITIONAL_MEMORY_PLAN *Tails
  );

/** Add the exact first 256 MiB of rank 1 only after verifying ownership,
    the high plan and the unique SSMR consumer. Both extensions must be
    pinned in separate HOBs before the general-purpose allocator runs. */
EFI_STATUS EFIAPI OppoPlanLkLinuxRankMemory (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
  OUT OPPO_ADDITIONAL_MEMORY_PLAN *Tails
  );
/** Add only the LK-free rank edges, keeping the final DRAMC page reserved.
    Both added resources require individual named SEC allocations. */
EFI_STATUS EFIAPI OppoPlanLkLinuxEdgeMemory (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
  OUT OPPO_ADDITIONAL_MEMORY_PLAN *Tails
  );

#ifdef OPPO_LINUX_SLOT_LAB
/** Pin the zero-fill workspace of a smaller replacement Image. The caller
    supplies the 64-byte header at the native entry address. Do not touch
    any extra page before validation. Failure leaves both plans unchanged. */
EFI_STATUS EFIAPI OppoPlanLkLinuxSlotMemory (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, IN CONST UINT8 *Header, IN UINTN HeaderBytes,
  OUT OPPO_ADDITIONAL_MEMORY_PLAN *Plan, OUT OPPO_ADDITIONAL_MEMORY_PLAN *Tails
  );
#endif

/** Require the rank profile and corroborated power-domain and device
    bindings. Callers must still observe isolation before building HOBs. */
EFI_STATUS EFIAPI OppoPlanLkLinuxPrefixMemory (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
  OUT OPPO_ADDITIONAL_MEMORY_PLAN *Tails
  );
#endif

#define OPPO_SSPM_PIECE_COUNT  63U
#define OPPO_SSPM_PILOT_FIRST  34U
#define OPPO_SSPM_PILOT_COUNT  28U

// Arithmetic only. Leave the first 6 MiB of each block out and split
// the next 10 MiB so a 0x510000 request cannot fit on either side.
STATIC inline OPPO_MEMORY_RANGE OppoSspmPiece (UINTN Index)
{
  if (Index >= OPPO_SSPM_PIECE_COUNT) return (OPPO_MEMORY_RANGE){0, 0};
  UINT64 Base = 0x80600000ULL + (Index / 2) * SIZE_16MB;
  if (Index == OPPO_SSPM_PIECE_COUNT - 1)
    return (OPPO_MEMORY_RANGE){Base, 0x9faf0000ULL - Base};
  if (Index & 1)
    return (OPPO_MEMORY_RANGE){Base + 0x500000 + EFI_PAGE_SIZE, 0x500000 - EFI_PAGE_SIZE};
  return (OPPO_MEMORY_RANGE){Base, 0x500000};
}

#ifdef OPPO_HOST_SSPM_PROJECTION
/** Simulation only. Model a sorted union with the exact measured Linux
    control. No ownership is implied. Failure leaves Projection unchanged. */
EFI_STATUS EFIAPI OppoProjectSspmMemory (
  IN CONST OPPO_ADDITIONAL_MEMORY_PLAN *Control, IN BOOLEAN Pilot,
  OUT OPPO_ADDITIONAL_MEMORY_PLAN *Projection
  );
#endif

/** Read-only recovery inventory. Count proposals inside the SSPM allocation
    window, never turn them into RAM descriptors or touch their contents. */
EFI_STATUS EFIAPI OppoReviewLkSspm (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_LK_SSPM_REVIEW *Review
  );

/** Compare the current LK handoff with the historical Linux placements.
    Returns aggregate evidence only. Does not allocate, reserve or map RAM. */
EFI_STATUS EFIAPI OppoReviewLkReservations (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_LK_RESERVATION_REVIEW *Review
  );

/** Restrict the diagnostic to reviewed candidate gaps that no dynamic request
    could occupy, even if CMA moved. Intersect with current LK free pages. */
EFI_STATUS EFIAPI OppoPlanLkGapMemory (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_ADDITIONAL_MEMORY_PLAN *Plan
  );

/** Isolated pre-OS diagnostic only. Require complete current LK coverage of
    all 31 first-rank tails and the five historical free claims, the ADSP/logo
    match and clearance from every low dynamic request. The OS allocator must
    not run in this profile. Failure leaves Plan unchanged. */
EFI_STATUS EFIAPI OppoPlanLkTailMemory (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_ADDITIONAL_MEMORY_PLAN *Plan
  );

/** Additional RAM for an EFI payload: intersect both diagnostic windows and the
    reviewed gaps with this boot's free pages. Keep the CMA and movable requests
    out under the same conditions as the two separate diagnostic plans. */
EFI_STATUS EFIAPI OppoPlanLkOsMemory (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_ADDITIONAL_MEMORY_PLAN *Plan
  );

/** Guarded Linux diagnostic only. Require the exact seven reviewed OS ranges,
    static OS protections, the current SSPM inventory with its no-map owner
    and all 31 independently checked tails in this boot.
    Return the sorted union in Plan and the tails alone in Tails. The caller
    must still check the final EFI map for SSMR and movable CMA exclusions.
    Outputs must not overlap. Failure leaves both unchanged. */
EFI_STATUS EFIAPI OppoPlanLkLinuxTailMemory (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
  OUT OPPO_ADDITIONAL_MEMORY_PLAN *Tails
  );

typedef struct {
  UINT64 ConventionalBytes;
  UINT64 BootServicesBytes;
  UINT64 LoaderBytes;
  UINT64 LowBytes;
  UINT64 HighBytes;
} OPPO_OS_MEMORY_TOTALS;

/** Count WB-capable general-purpose volatile RAM in the supplied EFI map.
    The OS loader owns the three classes after ExitBootServices succeeds.
    Loader allocations can still be in use. This does not measure OS MemTotal.
    The map may have padded descriptors in any order. On failure Totals is unchanged. */
EFI_STATUS EFIAPI OppoCountOsMemory (
  IN CONST EFI_MEMORY_DESCRIPTOR *Map, IN UINTN Bytes, IN UINTN Stride, IN UINT32 Version,
  OUT OPPO_OS_MEMORY_TOTALS *Totals
  );

#endif
