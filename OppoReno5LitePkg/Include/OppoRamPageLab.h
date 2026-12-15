/** @file
  Isolated CPH2205 and AAVMF RAM page diagnostic.
  SPDX-License-Identifier: BSD-2-Clause
**/
#ifndef OPPO_RAM_PAGE_LAB_H
#define OPPO_RAM_PAGE_LAB_H

#include <Uefi.h>
#include <Library/OppoMemoryPlanLib.h>

#define OPPO_RAM_LAB_LOW    0xd0000000ULL
#define OPPO_RAM_LAB_HIGH   0x100000000ULL
#define OPPO_RAM_LAB_LOW_LIMIT   0xffff6000ULL
#define OPPO_RAM_LAB_HIGH_LIMIT  0x1a0000000ULL
#define OPPO_RAM_LAB_BYTES  0x01000000ULL

// The first 6 MiB of every 16 MiB block remain outside this isolated test.
#define OPPO_RAM_TAIL_COUNT  31U
#define OPPO_RAM_TAIL_BYTES  (10ULL * SIZE_1MB)

STATIC inline OPPO_MEMORY_RANGE OppoRamTail (UINTN Index)
{
  return (OPPO_MEMORY_RANGE){0xa0600000ULL + Index * SIZE_16MB, OPPO_RAM_TAIL_BYTES};
}

typedef struct {
  EFI_PHYSICAL_ADDRESS Page[2];
  UINT64 ConventionalBytes;
} OPPO_RAM_PAGE_RESULT;

/** Test one EFI-owned page in each laboratory window. Return a diagnostic
    string on failure, or NULL after verification of both releases. */
CONST CHAR8 *OppoVerifyRamPages (EFI_SYSTEM_TABLE *System, OPPO_RAM_PAGE_RESULT *Result);

// Historical Linux candidates outside every possible placement of the six
// requests. SEC must independently prove the exclusions on every boot.
STATIC CONST OPPO_MEMORY_RANGE mOppoRamGapWindows[] = {
  {0x7fa41000, 0x7f000}, {0xbf600000, 0x900000}, {0xbff40000, 0x30000},
  {0xbfff0000, 0xf000}, {0x1bf000000ULL, 0x44000}
};

extern EFI_GUID gOppoRamSweepPlanGuid;

typedef struct {
  UINT64 ConventionalBytes;
  UINT64 OccupiedBytes;
  UINT64 VerifiedLowBytes;
  UINT64 VerifiedHighBytes;
  UINT64 LastAddress;
} OPPO_RAM_SWEEP_RESULT;

/** Claim the conventional spans of this live SEC plan, verify two complete
    writeback/readback passes, then release them and check their map types. */
CONST CHAR8 *OppoVerifyRamPlan (EFI_SYSTEM_TABLE *System, CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
                               OPPO_RAM_SWEEP_RESULT *Result);

/** Test only eligible conventional pages in the independently checked gaps. */
CONST CHAR8 *OppoVerifyRamGaps (EFI_SYSTEM_TABLE *System, CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
                               OPPO_RAM_SWEEP_RESULT *Result);

/** Check excluded HOBs, GCD, EFI descriptors and stage-one translations
    before claiming any pages for the Linux diagnostic. */
CONST CHAR8 *OppoCheckLinuxRamExclusions (EFI_SYSTEM_TABLE *System, UINT64 *LastAddress);

/** Require the complete, ordered set of 31 low tails from this boot's SEC. */
CONST CHAR8 *OppoVerifyRamTails (EFI_SYSTEM_TABLE *System, CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
                                OPPO_RAM_SWEEP_RESULT *Result);

#if defined (OPPO_LINUX_HIGH_LAB) || defined (OPPO_QEMU_HIGH_SWEEP)
/** Test the 31 tails and named SEC allocations together. Retain the
    pinned extents across ACPI publication and loading the EFI image. */
CONST CHAR8 *OppoVerifyRamHigh (EFI_SYSTEM_TABLE *System, CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
                               OPPO_RAM_SWEEP_RESULT *Result);

/** Release the verified extents exactly once after LoadImage. Recheck HOB,
    GCD, page permissions and conventional coverage before StartImage. */
CONST CHAR8 *OppoReleaseRamHigh (EFI_SYSTEM_TABLE *System, UINT64 *ConventionalBytes);
#endif

#ifdef OPPO_QEMU_SSPM_SWEEP
// Only built by scripts/test_qemu_hardware.sh, never by native firmware.
CONST CHAR8 *OppoVerifySspmProjection (EFI_SYSTEM_TABLE *System, CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
                                      OPPO_RAM_SWEEP_RESULT *Result);
#endif

/** Require fixed SSPM and high SSMR reservations, an absent low SSPM band,
    31 usable tails and their fences before loading and starting Linux.
    Never consumes a map key. */
EFI_STATUS EFIAPI OppoCheckLinuxTailMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                        UINTN Stride, UINT32 Version);

/** Same reservations and tails, plus complete volatile high RAM.
    Through LoadImage the entire extent must remain SEC loader data. */
EFI_STATUS EFIAPI OppoCheckLinuxHighMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                        UINTN Stride, UINT32 Version, BOOLEAN Pinned);

/** Preserve all high-lab gates and require the complete rank extension.
    Both SEC allocations must remain loader data until released. */
EFI_STATUS EFIAPI OppoCheckLinuxRankMap (CONST EFI_MEMORY_DESCRIPTOR *Map, UINTN Bytes,
                                        UINTN Stride, UINT32 Version, BOOLEAN Pinned);

#ifdef OPPO_LINUX_RANK_LAB
#define OppoCheckPinnedLinuxMap  OppoCheckLinuxRankMap
#else
#define OppoCheckPinnedLinuxMap  OppoCheckLinuxHighMap
#endif

#endif
