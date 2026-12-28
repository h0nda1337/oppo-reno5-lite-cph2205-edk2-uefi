/** @file
  Check two simultaneous EFI-owned pages against the live firmware view.
  SPDX-License-Identifier: BSD-2-Clause
**/
#include <PiDxe.h>
#include <Pi/PiHob.h>
#include <Guid/DxeServices.h>
#include <Guid/HobList.h>
#include <Protocol/Cpu.h>
#include <OppoRamPageLab.h>
#include "RamExclusions.h"
#ifdef OPPO_WINPE_LAB
#include <Library/DebugLib.h>
#endif
#ifdef OPPO_LINUX_AUDIT_LAB
#include "RamAudit.h"
#include <Library/DebugLib.h>
#include <Library/PrintLib.h>
#endif
#ifdef OPPO_LINUX_PREFIX_LAB
#include <OppoRamIsolation.h>
#endif

STATIC UINT64 mStorage[8192];
STATIC UINTN mBytes, mStride;
STATIC CONST EFI_GUID mDxeGuid = DXE_SERVICES_TABLE_GUID;
STATIC CONST EFI_GUID mHobGuid = HOB_LIST_GUID;
STATIC EFI_GUID mCpuGuid = EFI_CPU_ARCH_PROTOCOL_GUID;

STATIC CONST EFI_MEMORY_DESCRIPTOR *Descriptor (UINTN Offset)
{
  return (CONST VOID *)((CONST UINT8 *)mStorage + Offset);
}

STATIC BOOLEAN RefreshMap (EFI_BOOT_SERVICES *Boot, UINT64 *Conventional)
{
  UINTN Key;
  UINT32 Version;
  UINT64 Total = 0;
  mBytes = sizeof (mStorage);
  if (EFI_ERROR (Boot->GetMemoryMap (&mBytes, (VOID *)mStorage, &Key, &mStride, &Version)) ||
      Version != EFI_MEMORY_DESCRIPTOR_VERSION || mStride < sizeof (EFI_MEMORY_DESCRIPTOR) ||
      mStride % 8 || mBytes > sizeof (mStorage) || mBytes % mStride) return FALSE;
  for (UINTN I = 0; I < mBytes; I += mStride) {
    CONST EFI_MEMORY_DESCRIPTOR *D = Descriptor (I);
    if (!D->NumberOfPages || (D->PhysicalStart & EFI_PAGE_MASK) ||
        D->NumberOfPages > (MAX_UINT64 - D->PhysicalStart) / EFI_PAGE_SIZE) return FALSE;
    if (D->Type == EfiConventionalMemory) {
      UINT64 Length = EFI_PAGES_TO_SIZE (D->NumberOfPages);
      if (Length > MAX_UINT64 - Total) return FALSE;
      Total += Length;
    }
  }
  if (Conventional != NULL) *Conventional = Total;
  return TRUE;
}

STATIC UINT64 MapEnd (CONST EFI_MEMORY_DESCRIPTOR *D)
{
  return D->PhysicalStart + EFI_PAGES_TO_SIZE (D->NumberOfPages);
}

STATIC CONST EFI_MEMORY_DESCRIPTOR *FindAddress (UINT64 Address)
{
  CONST EFI_MEMORY_DESCRIPTOR *Found = NULL;
  for (UINTN I = 0; I < mBytes; I += mStride) {
    CONST EFI_MEMORY_DESCRIPTOR *D = Descriptor (I);
    if (Address >= D->PhysicalStart && Address < MapEnd (D)) {
      if (Found != NULL) return NULL;
      Found = D;
    }
  }
  return Found;
}

STATIC VOID *ConfigTable (EFI_SYSTEM_TABLE *St, CONST EFI_GUID *Guid)
{
  for (UINTN I = 0; I < St->NumberOfTableEntries; I++) {
    EFI_CONFIGURATION_TABLE *Entry = &St->ConfigurationTable[I];
    CONST UINT8 *A = (CONST UINT8 *)&Entry->VendorGuid, *B = (CONST UINT8 *)Guid;
    UINTN N = 0;
    while (N < sizeof (*Guid) && A[N] == B[N]) N++;
    if (N == sizeof (*Guid)) return Entry->VendorTable;
  }
  return NULL;
}

#ifdef OPPO_LINUX_AUDIT_LAB
STATIC OPPO_AUDIT_STATE mAudit;

CONST CHAR8 *OppoAuditStage (EFI_SYSTEM_TABLE *St, UINT32 Stage, UINT64 *At)
{
  CONST EFI_HOB_GENERIC_HEADER *Hobs = ConfigTable (St, &mHobGuid);
  EFI_DXE_SERVICES *Dxe = ConfigTable (St, &mDxeGuid);
  CONST CHAR8 *Failure = "audit input";
  *At = 0;
  if (Hobs && RefreshMap (St->BootServices, NULL)) {
    CONST EFI_MEMORY_DESCRIPTOR *Owner = FindAddress ((UINTN)Hobs);
    if (Owner && Owner->Type == EfiBootServicesData) {
      OPPO_AUDIT_INPUT In = {
        (CONST VOID *)mStorage, mBytes, mStride, Hobs, MapEnd (Owner), Dxe, OppoRamReadPar
      };
      Failure = OppoAuditSnapshot (&mAudit, Stage, &In, At);
      if (!Failure && !OppoAuditIdentity (St, &mAudit)) Failure = "audit firmware identity";
    }
  }
  if (Failure) {
    mAudit.Stage = MAX_UINT32;
    DEBUG ((DEBUG_ERROR, "RAM AUDIT %u STOP %a AT %Lx\n", Stage, Failure, *At));
  }
  return Failure;
}

// Append the receipt to the fixed, compiled-in options only after all five
// checkpoints. The Linux observer can then display it after ExitBootServices.
BOOLEAN OppoAuditReceipt (CHAR16 *Buffer, UINTN Bytes, CONST CHAR16 *Options)
{
  if (mAudit.Stage != 5 || mAudit.Pages != 2U * 1572864U || !Options || Bytes < 1280) return FALSE;
  UINTN Count = UnicodeSPrint (Buffer, Bytes, L"%s %u %u %u %u %u %u %u ", Options,
                               mAudit.Resources, mAudit.Allocations, mAudit.GcdRanges,
                               mAudit.Pages, mAudit.BeforeKiB, mAudit.FinalKiB, (UINT32)(mAudit.Acpi >> 12));
  if (!Count || Count + 11 * mAudit.RuntimeCount >= Bytes / sizeof (CHAR16)) return FALSE;
  // One compact token. Each runtime record is two five-digit hex fields
  // (base and length in 64 KiB units) followed by a single EFI type digit.
  for (UINTN I = 0; I < mAudit.RuntimeCount; ++I) {
    UINT64 Fields[] = {mAudit.Runtime[I].Base >> 16, mAudit.Runtime[I].Size >> 16};
    for (UINTN J = 0; J < ARRAY_SIZE (Fields); ++J)
      for (UINTN K = 5; K; --K)
        Buffer[Count++] = L"0123456789ABCDEF"[(Fields[J] >> ((K - 1) * 4)) & 15];
    Buffer[Count++] = (CHAR16)(L'0' + mAudit.Runtime[I].Type);
  }
  Buffer[Count] = 0;
  return TRUE;
}
#endif

STATIC BOOLEAN CheckHobs (CONST EFI_HOB_GENERIC_HEADER *Header, UINT64 Limit, UINT64 Page, UINT64 Length,
                          CONST EFI_GUID *AllocationName)
{
  UINTN Resources = 0;
  BOOLEAN Pinned = FALSE;
  UINT64 Cursor = (UINTN)Header;
  if (Cursor % 8 || Cursor >= Limit || Limit - Cursor < sizeof (EFI_HOB_HANDOFF_INFO_TABLE) ||
      Header->HobType != EFI_HOB_TYPE_HANDOFF || Header->HobLength != sizeof (EFI_HOB_HANDOFF_INFO_TABLE))
    return FALSE;
  for (;;) {
    if (Limit - Cursor < sizeof (*Header)) return FALSE;
    Header = (CONST VOID *)(UINTN)Cursor;
    UINTN Size = Header->HobLength;
    if (Size < sizeof (*Header) || Size % 8 || Size > Limit - Cursor) return FALSE;
    if (Header->HobType == EFI_HOB_TYPE_END_OF_HOB_LIST)
      return Size == sizeof (*Header) && Resources == 1 && Pinned == (AllocationName != NULL);
    if (Header->HobType == EFI_HOB_TYPE_RESOURCE_DESCRIPTOR) {
      CONST EFI_HOB_RESOURCE_DESCRIPTOR *R = (CONST VOID *)Header;
      if (Size < sizeof (*R) || R->ResourceLength > MAX_UINT64 - R->PhysicalStart) return FALSE;
      UINT64 End = R->PhysicalStart + R->ResourceLength;
      if (R->PhysicalStart < Page + Length && Page < End) {
        if (Page < R->PhysicalStart || Page + Length > End ||
            R->ResourceType != EFI_RESOURCE_SYSTEM_MEMORY ||
            !(R->ResourceAttribute & EFI_RESOURCE_ATTRIBUTE_WRITE_BACK_CACHEABLE)) return FALSE;
        Resources++;
      }
    } else if (Header->HobType == EFI_HOB_TYPE_MEMORY_ALLOCATION) {
      CONST EFI_HOB_MEMORY_ALLOCATION *Hob = (CONST VOID *)Header;
      if (Size < sizeof (*Hob)) return FALSE;
      CONST EFI_HOB_MEMORY_ALLOCATION_HEADER *A = &Hob->AllocDescriptor;
      if (A->MemoryLength > MAX_UINT64 - A->MemoryBaseAddress) return FALSE;
      if (A->MemoryLength && A->MemoryBaseAddress < Page + Length &&
          Page < A->MemoryBaseAddress + A->MemoryLength) {
        if (!AllocationName) {
          if (A->MemoryType != EfiConventionalMemory) return FALSE;
        } else {
          if (Pinned || Size != sizeof (*Hob) || A->MemoryType != EfiLoaderData ||
              A->MemoryBaseAddress != Page || A->MemoryLength != Length) return FALSE;
          for (UINTN I = 0; I < sizeof (*AllocationName); I++)
            if (((CONST UINT8 *)&A->Name)[I] != ((CONST UINT8 *)AllocationName)[I]) return FALSE;
          Pinned = TRUE;
        }
      }
    }
    Cursor += Size;
  }
}

// Request an address translation only. Never load from an excluded range.
UINT64 OppoRamReadPar (UINT64 Page)
{
  UINT64 Level, Par;
  __asm__ volatile ("mrs %0, CurrentEL" : "=r"(Level));
  if (Level == 4)
    __asm__ volatile ("at s1e1r, %1\n isb\n mrs %0, par_el1" : "=r"(Par) : "r"(Page) : "memory");
  else if (Level == 8)
    __asm__ volatile ("at s1e2r, %1\n isb\n mrs %0, par_el1" : "=r"(Par) : "r"(Page) : "memory");
  else
    return 0; // Not a translation fault.
  return Par;
}

CONST CHAR8 *OppoCheckLinuxRamExclusions (EFI_SYSTEM_TABLE *St, UINT64 *LastAddress)
{
  EFI_DXE_SERVICES *Dxe = ConfigTable (St, &mDxeGuid);
  CONST EFI_HOB_GENERIC_HEADER *Hobs = ConfigTable (St, &mHobGuid);
  if (!RefreshMap (St->BootServices, NULL)) return "pre-sweep map";
#ifdef OPPO_LINUX_HIGH_LAB
  if (OppoCheckPinnedLinuxMap ((CONST VOID *)mStorage, mBytes, mStride,
                             EFI_MEMORY_DESCRIPTOR_VERSION, TRUE) != EFI_SUCCESS) return "pre-sweep high map";
#else
  if (OppoCheckLinuxTailMap ((CONST VOID *)mStorage, mBytes, mStride,
                             EFI_MEMORY_DESCRIPTOR_VERSION) != EFI_SUCCESS) return "pre-sweep map";
#endif
  CONST EFI_MEMORY_DESCRIPTOR *Container = FindAddress ((UINTN)Hobs);
  if (!Hobs || !Container) return "missing HOB container";
  return OppoCheckRamExclusions (Hobs, MapEnd (Container), Dxe, OppoRamReadPar, LastAddress);
}

STATIC BOOLEAN CheckTranslation (UINT64 Page)
{
  UINT64 Level, Par;
  __asm__ volatile ("mrs %0, CurrentEL" : "=r"(Level));
  if (Level == 4) {
    __asm__ volatile ("at s1e1w, %0" :: "r"(Page) : "memory");
  } else if (Level == 8) {
    __asm__ volatile ("at s1e2w, %0" :: "r"(Page) : "memory");
  } else {
    return FALSE;
  }
  __asm__ volatile ("isb\n mrs %0, par_el1" : "=r"(Par) :: "memory");
  return !(Par & 1) && (Par & 0x000ffffffffff000ULL) == Page && (Par >> 56) == 0xff;
}

STATIC BOOLEAN ClaimPage (EFI_BOOT_SERVICES *Boot, UINT64 Base, EFI_PHYSICAL_ADDRESS *Owned)
{
  for (UINTN I = 0; I < mBytes; I += mStride) {
    CONST EFI_MEMORY_DESCRIPTOR *D = Descriptor (I);
    if (D->Type != EfiConventionalMemory || !(D->Attribute & EFI_MEMORY_WB)) continue;
    UINT64 End = MIN (MapEnd (D), Base + OPPO_RAM_LAB_BYTES);
    if (End <= MAX (D->PhysicalStart, Base)) continue;
    EFI_PHYSICAL_ADDRESS Page = End - EFI_PAGE_SIZE;
    EFI_PHYSICAL_ADDRESS Address = Page;
    if (!EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, 1, &Address))) {
      *Owned = Address;
      return Address == Page;
    }
  }
  return FALSE;
}

STATIC CONST CHAR8 *CheckOwnedPair (EFI_SYSTEM_TABLE *St, CONST EFI_PHYSICAL_ADDRESS Pages[2])
{
  EFI_DXE_SERVICES *Dxe = ConfigTable (St, &mDxeGuid);
  CONST EFI_HOB_GENERIC_HEADER *Hobs = ConfigTable (St, &mHobGuid);
  EFI_CPU_ARCH_PROTOCOL *Cpu;
  if (!Dxe || !Hobs || EFI_ERROR (St->BootServices->LocateProtocol (&mCpuGuid, NULL, (VOID **)&Cpu)))
    return "missing DXE, HOB or CPU services";
  CONST EFI_MEMORY_DESCRIPTOR *Container = FindAddress ((UINTN)Hobs);
  if (Container == NULL) return "HOB list outside map";
  for (UINTN I = 0; I < 2; I++) {
    UINT64 Page = Pages[I];
    CONST EFI_MEMORY_DESCRIPTOR *D = FindAddress (Page);
    EFI_GCD_MEMORY_SPACE_DESCRIPTOR Gcd;
    if (!D || D->Type != EfiLoaderData || !(D->Attribute & EFI_MEMORY_WB)) return "claimed page type/cache";
    if (!CheckHobs (Hobs, MapEnd (Container), Page, EFI_PAGE_SIZE, NULL)) return "HOB resource/allocation";
    if (EFI_ERROR (Dxe->GetMemorySpaceDescriptor (Page, &Gcd)) ||
        Gcd.GcdMemoryType != EfiGcdMemoryTypeSystemMemory || Gcd.BaseAddress > Page ||
        Gcd.Length > MAX_UINT64 - Gcd.BaseAddress || Gcd.BaseAddress + Gcd.Length < Page + EFI_PAGE_SIZE ||
        !(Gcd.Capabilities & EFI_MEMORY_WB)) return "GCD type/cache";
    if (!CheckTranslation (Page)) return "MMU write translation/cache";
  }
  for (UINTN I = 0; I < 2; I++) {
    volatile UINT64 *Words = (VOID *)(UINTN)Pages[I];
    for (UINTN J = 0; J < EFI_PAGE_SIZE / sizeof (*Words); J++) Words[J] = Pages[I] ^ J;
    if (EFI_ERROR (Cpu->FlushDataCache (Cpu, Pages[I], EFI_PAGE_SIZE, EfiCpuFlushTypeWriteBackInvalidate)))
      return "cache writeback/invalidate";
  }
  for (UINTN I = 0; I < 2; I++) {
    volatile UINT64 *Words = (VOID *)(UINTN)Pages[I];
    for (UINTN J = 0; J < EFI_PAGE_SIZE / sizeof (*Words); J++)
      if (Words[J] != (Pages[I] ^ J)) return "pattern mismatch";
  }
  return NULL;
}

CONST CHAR8 *OppoVerifyRamPages (EFI_SYSTEM_TABLE *St, OPPO_RAM_PAGE_RESULT *Result)
{
  EFI_BOOT_SERVICES *Boot = St->BootServices;
  CONST UINT64 Bases[] = {OPPO_RAM_LAB_LOW, OPPO_RAM_LAB_HIGH};
  CONST CHAR8 *Failure = NULL;
  Result->Page[0] = Result->Page[1] = Result->ConventionalBytes = 0;
  for (UINTN I = 0; I < ARRAY_SIZE (Bases); I++) {
    if (!RefreshMap (Boot, I == 0 ? &Result->ConventionalBytes : NULL)) {
      Failure = "initial memory map";
      break;
    }
    if (!ClaimPage (Boot, Bases[I], &Result->Page[I])) {
      Failure = I == 0 ? "allocate low" : "allocate high";
      break;
    }
  }
  if (Failure == NULL) Failure = RefreshMap (Boot, NULL) ? CheckOwnedPair (St, Result->Page) : "claimed memory map";
  for (UINTN I = 0; I < ARRAY_SIZE (Bases); I++)
    if (Result->Page[I] && EFI_ERROR (Boot->FreePages (Result->Page[I], 1))) Failure = "free page";
  if (Failure != NULL) return Failure;
  if (!RefreshMap (Boot, NULL)) return "final memory map";
  for (UINTN I = 0; I < ARRAY_SIZE (Bases); I++) {
    CONST EFI_MEMORY_DESCRIPTOR *D = FindAddress (Result->Page[I]);
    if (!D || D->Type != EfiConventionalMemory || !(D->Attribute & EFI_MEMORY_WB)) return "released page type/cache";
  }
  return NULL;
}

// Keep the list outside the firmware stack. Each entry is a conventional
// descriptor clipped to one authorized SEC extent; gaps are never coalesced.
STATIC OPPO_MEMORY_RANGE mSweepRuns[256];
// Append all named SEC allocations after the allocated tail runs.
#if defined (OPPO_LINUX_PREFIX_LAB) || defined (OPPO_QEMU_PREFIX_SWEEP)
#define ADD_PIN(I) OPPO_RAM_PREFIX_RANGE (I),
#endif
STATIC CONST OPPO_MEMORY_RANGE mPins[] = {
#if defined (OPPO_LINUX_RANK_LAB) || defined (OPPO_QEMU_RANK_SWEEP)
  {OPPO_RANK_WINDOW_BASE, OPPO_RANK_WINDOW_SIZE},
#endif
  {OPPO_HIGH_GAP_BASE, OPPO_HIGH_GAP_SIZE},
#if defined (OPPO_LINUX_EDGE_LAB) || defined (OPPO_QEMU_EDGE_SWEEP)
  OPPO_EDGE_LOW_RANGE, OPPO_EDGE_HIGH_RANGE,
#if defined (OPPO_LINUX_SLOT_LAB) || defined (OPPO_QEMU_SLOT_SWEEP)
  OPPO_SLOT_RANGE,
#endif
#elif defined (OPPO_LINUX_PREFIX_LAB) || defined (OPPO_QEMU_PREFIX_SWEEP)
  OPPO_RAM_PREFIX_LIST (ADD_PIN)
#endif
};
#if defined (OPPO_LINUX_PREFIX_LAB) || defined (OPPO_QEMU_PREFIX_SWEEP)
STATIC_ASSERT (ARRAY_SIZE (mPins) == OPPO_RAM_PREFIX_COUNT + 2, "Incomplete prefix pins");
#endif

typedef enum {
  SweepWindows, SweepGaps, SweepTails,
#ifdef OPPO_QEMU_SSPM_SWEEP
  SweepSspm,
#endif
} SWEEP_MODE;

STATIC BOOLEAN InSweepWindow (OPPO_MEMORY_RANGE R, SWEEP_MODE Mode, UINTN Index)
{
  if (!R.Length || ((R.Base | R.Length) & EFI_PAGE_MASK) || R.Length > MAX_UINT64 - R.Base) return FALSE;
  if (Mode == SweepTails) {
    OPPO_MEMORY_RANGE Expected = OppoRamTail (Index);
    return R.Base == Expected.Base && R.Length == Expected.Length;
  }
#ifdef OPPO_QEMU_SSPM_SWEEP
  if (Mode == SweepSspm) {
    OPPO_MEMORY_RANGE Expected = OppoSspmPiece (Index);
    return R.Base == Expected.Base && R.Length == Expected.Length;
  }
#endif
  if (Mode == SweepGaps) {
    for (UINTN I = 0; I < ARRAY_SIZE (mOppoRamGapWindows); I++) {
      OPPO_MEMORY_RANGE Window = mOppoRamGapWindows[I];
      if (R.Base >= Window.Base && R.Base + R.Length <= Window.Base + Window.Length) return TRUE;
    }
    return FALSE;
  }
  return (R.Base >= OPPO_RAM_LAB_LOW && R.Base + R.Length <= OPPO_RAM_LAB_LOW_LIMIT) ||
         (R.Base >= OPPO_RAM_LAB_HIGH && R.Base + R.Length <= OPPO_RAM_LAB_HIGH_LIMIT);
}

STATIC BOOLEAN DisjointMap (VOID)
{
  for (UINTN I = 0; I < mBytes; I += mStride) {
    CONST EFI_MEMORY_DESCRIPTOR *A = Descriptor (I);
    for (UINTN J = 0; J < I; J += mStride) {
      CONST EFI_MEMORY_DESCRIPTOR *B = Descriptor (J);
      if (A->PhysicalStart < MapEnd (B) && B->PhysicalStart < MapEnd (A)) return FALSE;
    }
  }
  return TRUE;
}

STATIC CONST CHAR8 *CollectSweepRuns (CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan, SWEEP_MODE Mode,
                                     OPPO_RAM_SWEEP_RESULT *Result, UINTN *Count)
{
  UINT64 PrevEnd = 0, Total = 0, FreeBytes[2] = {0, 0};
  if (!Plan->Count || Plan->Count > ARRAY_SIZE (Plan->Free)) return "plan count";
  if (Mode == SweepTails && Plan->Count != OPPO_RAM_TAIL_COUNT) return "tail count";
#ifdef OPPO_QEMU_SSPM_SWEEP
  if (Mode == SweepSspm && Plan->Count != OPPO_SSPM_PIECE_COUNT) return "piece count";
#endif
  for (UINTN I = 0; I < Plan->Count; I++) {
    OPPO_MEMORY_RANGE R = Plan->Free[I];
    if (!InSweepWindow (R, Mode, I) || R.Base < PrevEnd) return "plan bounds";
    PrevEnd = R.Base + R.Length;
    Total += R.Length;
    for (UINT64 Cursor = R.Base; Cursor < PrevEnd;) {
      Result->LastAddress = Cursor;
      CONST EFI_MEMORY_DESCRIPTOR *D = FindAddress (Cursor);
      if (D == NULL) return "unaccounted SEC range";
      UINT64 End = MIN (MapEnd (D), PrevEnd);
      UINT64 Length = End - Cursor;
      if (D->Type == EfiConventionalMemory) {
        if (!(D->Attribute & EFI_MEMORY_WB) || *Count == ARRAY_SIZE (mSweepRuns)) return "conventional range/cache";
        mSweepRuns[(*Count)++] = (OPPO_MEMORY_RANGE){Cursor, Length};
        FreeBytes[Cursor >= OPPO_RAM_LAB_HIGH] += Length;
      } else {
        Result->OccupiedBytes += Length;
      }
      Cursor = End;
    }
  }
  if (Total != Plan->TotalBytes || *Count == 0 || (Mode == SweepWindows && (!FreeBytes[0] || !FreeBytes[1])) ||
      Total != Result->OccupiedBytes + FreeBytes[0] + FreeBytes[1]) return "plan accounting";
  return NULL;
}

STATIC BOOLEAN TypeCovers (OPPO_MEMORY_RANGE R, EFI_MEMORY_TYPE Type)
{
  UINT64 End = R.Base + R.Length;
  for (UINT64 Cursor = R.Base; Cursor < End;) {
    CONST EFI_MEMORY_DESCRIPTOR *D = FindAddress (Cursor);
    if (!D || D->Type != (UINT32)Type || !(D->Attribute & EFI_MEMORY_WB)) return FALSE;
    Cursor = MIN (MapEnd (D), End);
  }
  return TRUE;
}

STATIC BOOLEAN GcdCovers (EFI_DXE_SERVICES *Dxe, OPPO_MEMORY_RANGE R)
{
  UINT64 End = R.Base + R.Length;
  for (UINT64 Cursor = R.Base; Cursor < End;) {
    EFI_GCD_MEMORY_SPACE_DESCRIPTOR D;
    if (EFI_ERROR (Dxe->GetMemorySpaceDescriptor (Cursor, &D)) || D.GcdMemoryType != EfiGcdMemoryTypeSystemMemory ||
        !(D.Capabilities & EFI_MEMORY_WB) || D.BaseAddress > Cursor || D.Length > MAX_UINT64 - D.BaseAddress ||
        D.BaseAddress + D.Length <= Cursor) return FALSE;
    Cursor = MIN (D.BaseAddress + D.Length, End);
  }
  return TRUE;
}

STATIC CONST CHAR8 *VerifySweepMappings (EFI_SYSTEM_TABLE *St, UINTN Count, CONST EFI_GUID *HighOwner,
                                         OPPO_RAM_SWEEP_RESULT *Result)
{
  EFI_DXE_SERVICES *Dxe = ConfigTable (St, &mDxeGuid);
  CONST EFI_HOB_GENERIC_HEADER *Hobs = ConfigTable (St, &mHobGuid);
  CONST EFI_MEMORY_DESCRIPTOR *Container = FindAddress ((UINTN)Hobs);
  if (!Dxe || !Hobs || !Container) return "missing DXE or HOB list";
  if (HighOwner && Count < ARRAY_SIZE (mPins)) return "missing named pins";
  for (UINTN I = 0; I < Count; I++) {
    OPPO_MEMORY_RANGE R = mSweepRuns[I];
    Result->LastAddress = R.Base;
    if (!TypeCovers (R, EfiLoaderData)) return "claimed range type/cache";
    CONST EFI_GUID *Owner = NULL;
    if (HighOwner && Count - I <= ARRAY_SIZE (mPins)) {
      OPPO_MEMORY_RANGE Pin = mPins[ARRAY_SIZE (mPins) - (Count - I)];
      if (R.Base != Pin.Base || R.Length != Pin.Length) return "unexpected pinned bounds";
      Owner = HighOwner;
    }
    if (!CheckHobs (Hobs, MapEnd (Container), R.Base, R.Length, Owner)) return "range HOB";
    if (!GcdCovers (Dxe, R)) return "range GCD";
    for (UINT64 Page = R.Base; Page < R.Base + R.Length; Page += EFI_PAGE_SIZE) {
      if (!CheckTranslation (Page)) { Result->LastAddress = Page; return "range MMU"; }
    }
  }
  return NULL;
}

STATIC UINT64 SweepPattern (UINT64 Address, UINT64 Salt)
{
  return (Address * 0x100000001ULL) ^ Salt;
}

STATIC CONST CHAR8 *SweepPatterns (EFI_CPU_ARCH_PROTOCOL *Cpu, UINTN Count, OPPO_RAM_SWEEP_RESULT *Result)
{
  // Keep every run owned until both passes finish so aliasing between runs
  // also destroys the expected address-dependent pattern.
  CONST UINT64 Salts[] = {0xa55aa55aa55aa55aULL, 0x5aa55aa55aa55aa5ULL};
#ifdef OPPO_LINUX_PREFIX_LAB
  OPPO_RAM_ISOLATION S;
#endif
  for (UINTN Pass = 0; Pass < ARRAY_SIZE (Salts); Pass++) {
    for (UINTN I = 0; I < Count; I++) {
      OPPO_MEMORY_RANGE R = mSweepRuns[I];
      Result->LastAddress = R.Base;
#ifdef OPPO_LINUX_PREFIX_LAB
      if (!OppoConfirmRamIsolation (&S)) return "domain state changed";
#endif
      volatile UINT64 *Words = (VOID *)(UINTN)R.Base;
      for (UINTN J = 0; J < R.Length / sizeof (*Words); J++)
        Words[J] = SweepPattern (R.Base + J * sizeof (*Words), Salts[Pass]);
      if (EFI_ERROR (Cpu->FlushDataCache (Cpu, R.Base, R.Length, EfiCpuFlushTypeWriteBackInvalidate)))
        return "range cache writeback";
    }
    for (UINTN I = 0; I < Count; I++) {
      OPPO_MEMORY_RANGE R = mSweepRuns[I];
#ifdef OPPO_LINUX_PREFIX_LAB
      if (!OppoConfirmRamIsolation (&S)) return "domain state changed";
#endif
      volatile UINT64 *Words = (VOID *)(UINTN)R.Base;
      for (UINTN J = 0; J < R.Length / sizeof (*Words); J++) {
        UINT64 Address = R.Base + J * sizeof (*Words);
        if (Words[J] != SweepPattern (Address, Salts[Pass])) {
          Result->LastAddress = Address;
          return "range pattern";
        }
      }
      if (Pass + 1 == ARRAY_SIZE (Salts)) {
        if (R.Base >= OPPO_RAM_LAB_HIGH) Result->VerifiedHighBytes += R.Length;
        else Result->VerifiedLowBytes += R.Length;
      }
    }
  }
  return NULL;
}

STATIC CONST CHAR8 *VerifyRam (EFI_SYSTEM_TABLE *St, CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
                               SWEEP_MODE Mode, CONST EFI_GUID *HighOwner, OPPO_RAM_SWEEP_RESULT *Result)
{
  EFI_BOOT_SERVICES *Boot = St->BootServices;
  EFI_CPU_ARCH_PROTOCOL *Cpu;
  UINTN Count = 0, Owned = 0;
  *Result = (OPPO_RAM_SWEEP_RESULT){0};
  if (!Plan || EFI_ERROR (Boot->LocateProtocol (&mCpuGuid, NULL, (VOID **)&Cpu))) return "missing plan/CPU";
  if (!RefreshMap (Boot, &Result->ConventionalBytes) || !DisjointMap ()) return "initial map";
  CONST CHAR8 *Failure = CollectSweepRuns (Plan, Mode, Result, &Count);
  if (Failure != NULL) return Failure;
  if (HighOwner) {
    if (Mode != SweepTails || Result->OccupiedBytes || Count > ARRAY_SIZE (mSweepRuns) - ARRAY_SIZE (mPins))
      return "high sweep coverage";
    // Never pass a named SEC allocation to AllocatePages or to the tail
    // unwind path, including after any failed mapping or integrity check.
    for (UINTN I = 0; I < ARRAY_SIZE (mPins); I++) mSweepRuns[Count + I] = mPins[I];
  }
  // Take high addresses first, leaving lower ranges available to DXE until needed.
  while (Owned < Count) {
    OPPO_MEMORY_RANGE R = mSweepRuns[Count - 1 - Owned];
    EFI_PHYSICAL_ADDRESS Address = R.Base;
    Result->LastAddress = Address;
    if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, EFI_SIZE_TO_PAGES (R.Length), &Address))) {
      Failure = "claim range";
      break;
    }
    if (Address != R.Base) {
      Failure = EFI_ERROR (Boot->FreePages (Address, EFI_SIZE_TO_PAGES (R.Length))) ? "free unexpected range" : "claim address";
      break;
    }
    Owned++;
  }
  if (!Failure) {
    UINTN Runs = Count + (HighOwner ? ARRAY_SIZE (mPins) : 0);
    Failure = RefreshMap (Boot, NULL) && DisjointMap () ?
              VerifySweepMappings (St, Runs, HighOwner, Result) : "claimed map";
    if (!Failure) Failure = SweepPatterns (Cpu, Runs, Result);
  }
  for (UINTN I = Count - Owned; I < Count; I++) {
    OPPO_MEMORY_RANGE R = mSweepRuns[I];
    if (EFI_ERROR (Boot->FreePages (R.Base, EFI_SIZE_TO_PAGES (R.Length)))) {
      Failure = "free range";
      Result->LastAddress = R.Base;
    }
  }
  // Release only the tails here. Keep the SEC pins out of the allocator
  // through ACPI installation and the EFI image load.
  if (!RefreshMap (Boot, NULL) || !DisjointMap ()) return "released map";
  if (!Failure && HighOwner) {
    UINT64 Low = Plan->TotalBytes, High = 0;
    for (UINTN I = 0; I < ARRAY_SIZE (mPins); I++) {
      Result->LastAddress = mPins[I].Base;
      if (!TypeCovers (mPins[I], EfiLoaderData)) return "pin incomplete";
      if (mPins[I].Base < OPPO_RAM_LAB_HIGH) Low += mPins[I].Length;
      else High += mPins[I].Length;
    }
    if (Result->VerifiedHighBytes != High || Result->VerifiedLowBytes != Low)
      return "high incomplete";
  }
  for (UINTN I = Count - Owned; I < Count; I++) {
    if (!TypeCovers (mSweepRuns[I], EfiConventionalMemory)) {
      Result->LastAddress = mSweepRuns[I].Base;
      return "released range type/cache";
    }
  }
  return Failure;
}

CONST CHAR8 *OppoVerifyRamPlan (EFI_SYSTEM_TABLE *St, CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
                               OPPO_RAM_SWEEP_RESULT *Result)
{
  return VerifyRam (St, Plan, SweepWindows, NULL, Result);
}

CONST CHAR8 *OppoVerifyRamGaps (EFI_SYSTEM_TABLE *St, CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
                               OPPO_RAM_SWEEP_RESULT *Result)
{
  return VerifyRam (St, Plan, SweepGaps, NULL, Result);
}

CONST CHAR8 *OppoVerifyRamTails (EFI_SYSTEM_TABLE *St, CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
                                OPPO_RAM_SWEEP_RESULT *Result)
{
  return VerifyRam (St, Plan, SweepTails, NULL, Result);
}

#if defined (OPPO_LINUX_HIGH_LAB) || defined (OPPO_QEMU_HIGH_SWEEP)
STATIC EFI_SYSTEM_TABLE *mVerifiedHighOwner;

CONST CHAR8 *OppoVerifyRamHigh (EFI_SYSTEM_TABLE *St, CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
                               OPPO_RAM_SWEEP_RESULT *Result)
{
  if (mVerifiedHighOwner) return "high already held";
  CONST CHAR8 *Failure = VerifyRam (St, Plan, SweepTails, &gOppoRamSweepPlanGuid, Result);
  if (!Failure) mVerifiedHighOwner = St;
  return Failure;
}

CONST CHAR8 *OppoReleaseRamHigh (EFI_SYSTEM_TABLE *St, UINT64 *ConventionalBytes)
{
  OPPO_RAM_SWEEP_RESULT Check = {0};
  if (!St || mVerifiedHighOwner != St || !ConventionalBytes) return "high not verified";
  // Consume the proof once, including on error. No retry from stale state.
  mVerifiedHighOwner = NULL;
  *ConventionalBytes = 0;
#ifdef OPPO_LINUX_PREFIX_LAB
  OPPO_RAM_ISOLATION S;
  if (!OppoConfirmRamIsolation (&S)) return "pre-release domain state";
#endif
  EFI_BOOT_SERVICES *Boot = St->BootServices;
  if (!RefreshMap (Boot, NULL) || !DisjointMap ()) return "high held map";
  for (UINTN I = 0; I < ARRAY_SIZE (mPins); I++) mSweepRuns[I] = mPins[I];
  CONST CHAR8 *Failure = VerifySweepMappings (St, ARRAY_SIZE (mPins), &gOppoRamSweepPlanGuid, &Check);
  if (Failure) return Failure;
#if defined (OPPO_LINUX_RANK_LAB) || defined (OPPO_QEMU_RANK_SWEEP)
  // A writer intervening during ACPI or SD activity invalidates the whole
  // proof. Check all pins before releasing any and never repair the data.
  EFI_CPU_ARCH_PROTOCOL *Cpu;
  if (EFI_ERROR (Boot->LocateProtocol (&mCpuGuid, NULL, (VOID **)&Cpu))) return "pin CPU";
  for (UINTN I = 0; I < ARRAY_SIZE (mPins); I++) {
    OPPO_MEMORY_RANGE R = mPins[I];
    if (EFI_ERROR (Cpu->FlushDataCache (Cpu, R.Base, R.Length, EfiCpuFlushTypeWriteBackInvalidate)))
      return "pin cache";
    volatile CONST UINT64 *Words = (CONST VOID *)(UINTN)R.Base;
    for (UINTN J = 0; J < R.Length / sizeof (*Words); J++)
      if (Words[J] != SweepPattern (R.Base + J * sizeof (*Words), 0x5aa55aa55aa55aa5ULL))
        return "pin changed";
  }
#endif
#ifdef OPPO_LINUX_PREFIX_LAB
  if (!OppoConfirmRamIsolation (&S)) return "post-check domain state";
#endif
#if defined (OPPO_LINUX_PREFIX_LAB) || defined (OPPO_LINUX_EDGE_LAB)
  UINT64 Last;
  Failure = OppoCheckLinuxRamExclusions (St, &Last);
  if (Failure) return Failure;
#endif
  UINT64 Total = 0;
  for (UINTN I = 0; I < ARRAY_SIZE (mPins); I++) {
    OPPO_MEMORY_RANGE R = mPins[I];
    if (Boot->FreePages (R.Base, EFI_SIZE_TO_PAGES (R.Length)) != EFI_SUCCESS)
      return "high release";
    if (!RefreshMap (Boot, &Total) || !DisjointMap ()) return "high released coverage";
    for (UINTN J = 0; J < ARRAY_SIZE (mPins); J++)
      if (!TypeCovers (mPins[J], J <= I ? EfiConventionalMemory : EfiLoaderData))
        return "high released coverage";
  }
#ifdef OPPO_LINUX_HIGH_LAB
  // Recheck all board-specific reservations without allocating from the
  // newly available range. The EFI stub will obtain its own final map key.
  if (OppoCheckPinnedLinuxMap ((CONST VOID *)mStorage, mBytes, mStride,
                             EFI_MEMORY_DESCRIPTOR_VERSION, FALSE) != EFI_SUCCESS)
    return "high released map";
#ifdef OPPO_WINPE_LAB
  OPPO_OS_MEMORY_TOTALS Os;
  if (OppoCountOsMemory ((CONST VOID *)mStorage, mBytes, mStride,
                         EFI_MEMORY_DESCRIPTOR_VERSION, &Os) != EFI_SUCCESS)
    return "WinPE EFI totals";
#ifdef OPPO_WINDOWS_LAB
  DEBUG ((DEBUG_INFO, "W46 EFI KIB %Lu LOW %Lu HIGH %Lu FREE %Lu\n",
#else
  DEBUG ((DEBUG_INFO, "PE43 EFI KIB %Lu LOW %Lu HIGH %Lu FREE %Lu\n",
#endif
    (Os.LowBytes + Os.HighBytes) / 1024, Os.LowBytes / 1024,
    Os.HighBytes / 1024, Os.ConventionalBytes / 1024));
#endif
#endif
#ifdef OPPO_LINUX_PREFIX_LAB
  if (!OppoConfirmRamIsolation (&S)) return "post-release domain state";
#endif
  *ConventionalBytes = Total;
  return NULL;
}
#endif

#ifdef OPPO_QEMU_SSPM_SWEEP
CONST CHAR8 *OppoVerifySspmProjection (EFI_SYSTEM_TABLE *St, CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
                                      OPPO_RAM_SWEEP_RESULT *Result)
{
  return VerifyRam (St, Plan, SweepSspm, NULL, Result);
}
#endif
