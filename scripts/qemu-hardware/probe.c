/* SPDX-License-Identifier: BSD-2-Clause */
/* QEMU virt only. Semihosting reports results even after ExitBootServices. */
#include <Uefi.h>
#include <OppoRamPageLab.h>
#include <Protocol/UsbIo.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DiskIo.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/DevicePath.h>
#include <Protocol/SimplePointer.h>
#include <IndustryStandard/ArmStdSmc.h>
#include <Guid/HobList.h>

#include "CpuStart.h"
#include "RamExclusions.h"
static EFI_BOOT_SERVICES *Boot;
static EFI_RUNTIME_SERVICES *Runtime;
static EFI_GUID UsbGuid = EFI_USB_IO_PROTOCOL_GUID;
static EFI_GUID LoadedGuid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID BlockGuid = EFI_BLOCK_IO_PROTOCOL_GUID;
static EFI_GUID DiskGuid = EFI_DISK_IO_PROTOCOL_GUID;
static EFI_GUID PathGuid = EFI_DEVICE_PATH_PROTOCOL_GUID;
static EFI_GUID PointerGuid = EFI_SIMPLE_POINTER_PROTOCOL_GUID;
static UINT64 MapStorage[8192];

static VOID HostCall (UINTN Op, CONST VOID *Arg)
{
  register UINTN X0 asm ("x0") = Op;
  register CONST VOID *X1 asm ("x1") = Arg;
  asm volatile ("hlt #0xf000" : "+r"(X0) : "r"(X1) : "memory");
}

VOID Report (CONST CHAR8 *Message)
{
  HostCall (4, Message);
}

VOID Fail (CONST CHAR8 *Message)
{
  CONST UINT64 Reason[] = {0x20026, 1};
  Report (Message);
  HostCall (0x20, Reason);
  for (;;) {}
}

static VOID ReportKib (UINT64 Bytes)
{
  CHAR8 Digits[24];
  CHAR8 *Cursor = Digits + sizeof (Digits) - 1;
  UINT64 Kib = Bytes / 1024;
  *Cursor = 0;
  do {
    *--Cursor = (CHAR8)('0' + Kib % 10);
    Kib /= 10;
  } while (Kib);
  Report (Cursor);
}

// AAVMF has a different SEC. Hold a real 96 MiB EFI allocation, then append
// the corresponding named HOB to a private copy of its resource list. The
// firmware's configuration table and original HOB list are never modified.
EFI_GUID gOppoRamSweepPlanGuid = {0x7e6a1bbd,0x09bd,0x4c38,{0x8a,0x46,0xb3,0x29,0x55,0xc1,0xd4,0x19}};
static VOID CheckHighSweep (EFI_SYSTEM_TABLE *Table, CONST OPPO_ADDITIONAL_MEMORY_PLAN *Tails)
{
  static EFI_CONFIGURATION_TABLE Entries[128];
  static EFI_SYSTEM_TABLE Shadow;
  static UINT64 Copy[8192];
  EFI_GUID Guid = HOB_LIST_GUID;
  UINTN HobIndex = MAX_UINTN;
  if (Table->NumberOfTableEntries > ARRAY_SIZE (Entries)) Fail ("FAIL configuration table count\n");
  Boot->CopyMem (&Shadow, Table, sizeof (Shadow));
  Boot->CopyMem (Entries, Table->ConfigurationTable, Table->NumberOfTableEntries * sizeof (*Entries));
  Shadow.ConfigurationTable = Entries;
  for (UINTN I = 0; I < Table->NumberOfTableEntries; I++) {
    UINTN J = 0;
    while (J < sizeof (Guid) && ((UINT8 *)&Entries[I].VendorGuid)[J] == ((UINT8 *)&Guid)[J]) J++;
    if (J == sizeof (Guid)) HobIndex = I;
  }
  if (HobIndex == MAX_UINTN) Fail ("FAIL missing guest HOB list\n");
  EFI_HOB_HANDOFF_INFO_TABLE *List = Entries[HobIndex].VendorTable;
  // DXE can move the list without rebasing the original PHIT addresses.
  // Bound the walk by the current EFI descriptor, not by the old end address.
  UINTN Bytes = 0, MapBytes = sizeof (MapStorage), Stride, Key, Limit = 0;
  UINT32 Version;
  if (!List || EFI_ERROR (Boot->GetMemoryMap (&MapBytes, (VOID *)MapStorage, &Key, &Stride, &Version)) ||
      Stride < sizeof (EFI_MEMORY_DESCRIPTOR) || MapBytes % Stride || Version != EFI_MEMORY_DESCRIPTOR_VERSION)
    Fail ("FAIL guest HOB map\n");
  for (UINTN Offset = 0; Offset < MapBytes; Offset += Stride) {
    EFI_MEMORY_DESCRIPTOR *D = (VOID *)((UINT8 *)MapStorage + Offset);
    if (D->NumberOfPages > (MAX_UINT64 - D->PhysicalStart) / EFI_PAGE_SIZE) Fail ("FAIL guest HOB overflow\n");
    UINT64 EndAddress = D->PhysicalStart + EFI_PAGES_TO_SIZE (D->NumberOfPages);
    if (D->PhysicalStart <= (UINTN)List && (UINTN)List < EndAddress)
      Limit = MIN (EndAddress - (UINTN)List, sizeof (Copy) -
                   (3 + OPPO_RAM_PREFIX_COUNT) * sizeof (EFI_HOB_MEMORY_ALLOCATION) - sizeof (EFI_HOB_GENERIC_HEADER));
  }
  for (;;) {
    if (Limit - Bytes < sizeof (EFI_HOB_GENERIC_HEADER)) Fail ("FAIL guest HOB size\n");
    EFI_HOB_GENERIC_HEADER *Header = (VOID *)((UINT8 *)List + Bytes);
    if (Header->HobLength < sizeof (*Header) || Header->HobLength % 8 || Header->HobLength > Limit - Bytes)
      Fail ("FAIL guest HOB bounds\n");
    if (Header->HobType == EFI_HOB_TYPE_END_OF_HOB_LIST) break;
    Bytes += Header->HobLength;
  }
  Boot->CopyMem (Copy, List, Bytes);
  Entries[HobIndex].VendorTable = Copy;
  EFI_HOB_MEMORY_ALLOCATION *Hold = (VOID *)((UINT8 *)Copy + Bytes);
#ifdef OPPO_QEMU_RANK_SWEEP
  EFI_HOB_MEMORY_ALLOCATION *Rank = Hold++;
  UINT64 ExtraLow = OPPO_RANK_WINDOW_SIZE;
#else
  UINT64 ExtraLow = 0;
#endif
  Hold->Header.HobType = EFI_HOB_TYPE_MEMORY_ALLOCATION;
  Hold->Header.HobLength = sizeof (*Hold);
  Hold->AllocDescriptor.Name = gOppoRamSweepPlanGuid;
  Hold->AllocDescriptor.MemoryBaseAddress = OPPO_HIGH_GAP_BASE;
  Hold->AllocDescriptor.MemoryLength = OPPO_HIGH_GAP_SIZE;
  Hold->AllocDescriptor.MemoryType = EfiLoaderData;
#ifdef OPPO_QEMU_RANK_SWEEP
  Boot->CopyMem (Rank, Hold, sizeof (*Hold));
  Rank->AllocDescriptor.MemoryBaseAddress = OPPO_RANK_WINDOW_BASE;
  Rank->AllocDescriptor.MemoryLength = OPPO_RANK_WINDOW_SIZE;
  EFI_PHYSICAL_ADDRESS LowBase = OPPO_RANK_WINDOW_BASE;
  UINTN LowPages = EFI_SIZE_TO_PAGES (OPPO_RANK_WINDOW_SIZE);
  if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, LowPages, &LowBase)) ||
      LowBase != OPPO_RANK_WINDOW_BASE) Fail ("FAIL virtual rank allocation\n");
  volatile UINT64 *LowFirst = (VOID *)(UINTN)LowBase;
  volatile UINT64 *LowLast = (VOID *)(UINTN)(OPPO_RANK_WINDOW_END - sizeof (UINT64));
  *LowFirst = 789;
  *LowLast = 987;
#endif
  EFI_HOB_MEMORY_ALLOCATION *Next = Hold + 1;
  UINT64 ExpectedHigh = OPPO_HIGH_GAP_SIZE;
#ifdef OPPO_QEMU_EDGE_SWEEP
  // Independent constants make an off-by-one in the native header visible.
  STATIC CONST OPPO_MEMORY_RANGE Edges[] = {
    {0xffff6000, 40 * 1024}, {0x1bf044000ULL, 16108 * 1024},
#ifdef OPPO_QEMU_SLOT_SWEEP
    {0x40880000, 36 * SIZE_1MB},
#endif
  };
#ifdef OPPO_QEMU_SLOT_SWEEP
  ExtraLow += 36 * SIZE_1MB;
#endif
  EFI_HOB_MEMORY_ALLOCATION *Edge = Next;
  EFI_PHYSICAL_ADDRESS Guard = 0x1bffff000ULL;
  if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiUnusableMemory, 1, &Guard)) ||
      Guard != 0x1bffff000ULL) Fail ("FAIL virtual final page\n");
  for (UINTN I = 0; I < ARRAY_SIZE (Edges); ++I, ++Next) {
    EFI_PHYSICAL_ADDRESS A = Edges[I].Base;
    Boot->CopyMem (Next, Hold, sizeof (*Hold));
    Next->AllocDescriptor.MemoryBaseAddress = A;
    Next->AllocDescriptor.MemoryLength = Edges[I].Length;
    if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, EFI_SIZE_TO_PAGES (Edges[I].Length), &A)) ||
        A != Edges[I].Base) Fail ("FAIL virtual edge allocation\n");
    *(volatile UINT64 *)(UINTN)A = 751 + I;
    *(volatile UINT64 *)(UINTN)(A + Edges[I].Length - sizeof (UINT64)) = 495 + I;
  }
  ExtraLow += 40 * 1024;
  ExpectedHigh += 16108 * 1024;
#endif
#ifdef OPPO_QEMU_PREFIX_SWEEP
  EFI_HOB_MEMORY_ALLOCATION *Prefixes = Next;
  for (UINTN I = 0; I < 30; I++, Next++) {
    EFI_PHYSICAL_ADDRESS Address = 0xa0010000ULL + I * SIZE_16MB;
    Boot->CopyMem (Next, Hold, sizeof (*Hold));
    Next->AllocDescriptor.MemoryBaseAddress = Address;
    Next->AllocDescriptor.MemoryLength = 6080 * 1024;
    if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, 1520, &Address)) ||
        Address != Next->AllocDescriptor.MemoryBaseAddress) Fail ("FAIL virtual prefix allocation\n");
    *(volatile UINT64 *)(UINTN)Address = 711 + I;
    *(volatile UINT64 *)(UINTN)(Address + 6080 * 1024 - sizeof (UINT64)) = 310 + I;
  }
  ExtraLow += 182400 * 1024;
#endif
  EFI_HOB_GENERIC_HEADER *End = (VOID *)Next;
  End->HobType = EFI_HOB_TYPE_END_OF_HOB_LIST;
  End->HobLength = sizeof (*End);
  ((EFI_HOB_HANDOFF_INFO_TABLE *)Copy)->EfiEndOfHobList = (UINTN)End;
  EFI_PHYSICAL_ADDRESS Base = OPPO_HIGH_GAP_BASE;
  UINTN Pages = EFI_SIZE_TO_PAGES (OPPO_HIGH_GAP_SIZE);
  OPPO_RAM_SWEEP_RESULT Sweep;
  if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, Pages, &Base)) ||
      Base != OPPO_HIGH_GAP_BASE) Fail ("FAIL virtual high allocation\n");
  volatile UINT64 *First = (VOID *)(UINTN)Base;
  volatile UINT64 *Last = (VOID *)(UINTN)(OPPO_SSMR_BASE - sizeof (UINT64));
  *First = 123;
  *Last = 456;
  if (!OppoVerifyRamHigh (Table, Tails, &Sweep)) Fail ("FAIL unnamed high allocation accepted\n");
  Hold->AllocDescriptor.Name.Data1 ^= 1;
  if (!OppoVerifyRamHigh (&Shadow, Tails, &Sweep)) Fail ("FAIL wrong high owner accepted\n");
  Hold->AllocDescriptor.Name.Data1 ^= 1;
  Hold->AllocDescriptor.MemoryLength -= EFI_PAGE_SIZE;
  if (!OppoVerifyRamHigh (&Shadow, Tails, &Sweep)) Fail ("FAIL short high pin accepted\n");
  Hold->AllocDescriptor.MemoryLength += EFI_PAGE_SIZE;
  Boot->CopyMem (Next, Hold, sizeof (*Hold));
  EFI_HOB_GENERIC_HEADER *After = (VOID *)(Next + 1);
  After->HobType = EFI_HOB_TYPE_END_OF_HOB_LIST;
  After->HobLength = sizeof (*After);
  ((EFI_HOB_HANDOFF_INFO_TABLE *)Copy)->EfiEndOfHobList = (UINTN)After;
  if (!OppoVerifyRamHigh (&Shadow, Tails, &Sweep)) Fail ("FAIL duplicate high pin accepted\n");
  End->HobType = EFI_HOB_TYPE_END_OF_HOB_LIST;
  End->HobLength = sizeof (*End);
  ((EFI_HOB_HANDOFF_INFO_TABLE *)Copy)->EfiEndOfHobList = (UINTN)End;
#ifdef OPPO_QEMU_RANK_SWEEP
  Rank->AllocDescriptor.Name.Data1 ^= 1;
  if (!OppoVerifyRamHigh (&Shadow, Tails, &Sweep)) Fail ("FAIL wrong rank owner accepted\n");
  Rank->AllocDescriptor.Name.Data1 ^= 1;
  Rank->AllocDescriptor.MemoryLength -= EFI_PAGE_SIZE;
  if (!OppoVerifyRamHigh (&Shadow, Tails, &Sweep)) Fail ("FAIL short rank pin accepted\n");
  Rank->AllocDescriptor.MemoryLength += EFI_PAGE_SIZE;
  if (*LowFirst != 789 || *LowLast != 987) Fail ("FAIL writes before rank ownership\n");
#endif
#ifdef OPPO_QEMU_PREFIX_SWEEP
  Prefixes[0].AllocDescriptor.Name.Data1 ^= 1;
  if (!OppoVerifyRamHigh (&Shadow, Tails, &Sweep)) Fail ("FAIL wrong prefix owner accepted\n");
  Prefixes[0].AllocDescriptor.Name.Data1 ^= 1;
  Prefixes[29].AllocDescriptor.MemoryLength -= EFI_PAGE_SIZE;
  if (!OppoVerifyRamHigh (&Shadow, Tails, &Sweep)) Fail ("FAIL short prefix pin accepted\n");
  Prefixes[29].AllocDescriptor.MemoryLength += EFI_PAGE_SIZE;
  for (UINTN I = 0; I < 30; I++) {
    UINT64 Address = 0xa0010000ULL + I * SIZE_16MB;
    if (*(volatile UINT64 *)(UINTN)Address != 711 + I ||
        *(volatile UINT64 *)(UINTN)(Address + 6080 * 1024 - sizeof (UINT64)) != 310 + I)
      Fail ("FAIL writes before prefix ownership\n");
  }
#endif
#ifdef OPPO_QEMU_EDGE_SWEEP
  for (UINTN I = 0; I < ARRAY_SIZE (Edges); ++I) {
    Edge[I].AllocDescriptor.Name.Data1 ^= 1;
    if (!OppoVerifyRamHigh (&Shadow, Tails, &Sweep)) Fail ("FAIL wrong edge owner accepted\n");
    Edge[I].AllocDescriptor.Name.Data1 ^= 1;
    Edge[I].AllocDescriptor.MemoryLength -= EFI_PAGE_SIZE;
    if (!OppoVerifyRamHigh (&Shadow, Tails, &Sweep)) Fail ("FAIL short edge pin accepted\n");
    Edge[I].AllocDescriptor.MemoryLength += 2 * EFI_PAGE_SIZE;
    if (!OppoVerifyRamHigh (&Shadow, Tails, &Sweep)) Fail ("FAIL long edge pin accepted\n");
    Edge[I].AllocDescriptor.MemoryLength -= EFI_PAGE_SIZE;
    UINT64 A = Edges[I].Base;
    if (*(volatile UINT64 *)(UINTN)A != 751 + I ||
        *(volatile UINT64 *)(UINTN)(A + Edges[I].Length - sizeof (UINT64)) != 495 + I)
      Fail ("FAIL writes before edge ownership\n");
  }
#endif
  if (*First != 123 || *Last != 456) Fail ("FAIL writes before high ownership\n");
  CONST CHAR8 *Failure = OppoVerifyRamHigh (&Shadow, Tails, &Sweep);
  if (Failure) { Report ("FAIL high test: "); Fail (Failure); }
  if (Sweep.VerifiedHighBytes != ExpectedHigh || Sweep.VerifiedLowBytes != Tails->TotalBytes + ExtraLow ||
      Sweep.OccupiedBytes) Fail ("FAIL high sweep accounting\n");
  UINT64 Conventional = 0;
  if (!OppoReleaseRamHigh (Table, &Conventional) || !OppoVerifyRamHigh (&Shadow, Tails, &Sweep))
    Fail ("FAIL high release context or repeated sweep\n");
  // Replay the exact last page observed in the CPH2205 ACPI conflict.
  // A fresh one-page allocation with the same upper limit must go lower.
  EFI_PHYSICAL_ADDRESS Target = OPPO_SSMR_BASE - EFI_PAGE_SIZE;
  if (!EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiACPIReclaimMemory, 1, &Target)))
    Fail ("FAIL ACPI entered held high extent\n");
#ifdef OPPO_QEMU_RANK_SWEEP
  Target = OPPO_RANK_WINDOW_END - EFI_PAGE_SIZE;
  if (!EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiACPIReclaimMemory, 1, &Target)))
    Fail ("FAIL ACPI entered held rank extent\n");
#endif
#ifdef OPPO_QEMU_PREFIX_SWEEP
  for (UINTN I = 0; I < 30; I++) {
    Target = 0xa0600000ULL + I * SIZE_16MB - EFI_PAGE_SIZE;
    if (!EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiACPIReclaimMemory, 1, &Target)))
      Fail ("FAIL ACPI entered held prefix extent\n");
  }
#endif
#ifdef OPPO_QEMU_EDGE_SWEEP
  for (UINTN I = 0; I < ARRAY_SIZE (Edges); ++I) {
    Target = Edges[I].Base + Edges[I].Length - EFI_PAGE_SIZE;
    if (!EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiACPIReclaimMemory, 1, &Target)))
      Fail ("FAIL ACPI entered held edge\n");
  }
#endif
  Target = OPPO_SSMR_BASE - 1;
  if (Boot->AllocatePages (AllocateMaxAddress, EfiACPIReclaimMemory, 1, &Target) != EFI_SUCCESS ||
      Target > OPPO_HIGH_GAP_BASE - EFI_PAGE_SIZE) Fail ("FAIL ACPI placement\n");
  volatile UINT64 *AcpiWord = (VOID *)(UINTN)Target;
  *AcpiWord = 0xfeed010203040506ULL;
  // A changed allocation HOB must block FreePages and invalidate the proof.
  Hold->AllocDescriptor.Name.Data1 ^= 1;
  if (!OppoReleaseRamHigh (&Shadow, &Conventional)) Fail ("FAIL changed high owner on release\n");
  Hold->AllocDescriptor.Name.Data1 ^= 1;
  if (!OppoReleaseRamHigh (&Shadow, &Conventional)) Fail ("FAIL stale high proof\n");
  Failure = OppoVerifyRamHigh (&Shadow, Tails, &Sweep);
  if (Failure) { Report ("FAIL high recheck: "); Fail (Failure); }
#ifdef OPPO_QEMU_RANK_SWEEP
  // Emulate a write during image loading. A rejected release cannot be
  // retried even if the changed word is put back by the test.
  *LowLast ^= 1;
  Failure = OppoReleaseRamHigh (&Shadow, &Conventional);
  if (!Failure || Conventional) Fail ("FAIL changed rank word accepted\n");
  *LowLast ^= 1;
  if (!OppoReleaseRamHigh (&Shadow, &Conventional)) Fail ("FAIL stale rank proof\n");
  Failure = OppoVerifyRamHigh (&Shadow, Tails, &Sweep);
  if (Failure) { Report ("FAIL rank recheck: "); Fail (Failure); }
#endif
#ifdef OPPO_QEMU_EDGE_SWEEP
  for (UINTN I = 0; I < ARRAY_SIZE (Edges); ++I) {
    volatile UINT64 *Word = (VOID *)(UINTN)(Edges[I].Base + Edges[I].Length - sizeof (UINT64));
    *Word ^= 1;
    Failure = OppoReleaseRamHigh (&Shadow, &Conventional);
    if (!Failure || Conventional) Fail ("FAIL changed edge word accepted\n");
    *Word ^= 1;
    if (!OppoReleaseRamHigh (&Shadow, &Conventional)) Fail ("FAIL stale edge proof\n");
    Failure = OppoVerifyRamHigh (&Shadow, Tails, &Sweep);
    if (Failure) { Report ("FAIL edge recheck: "); Fail (Failure); }
  }
#endif
#ifdef OPPO_QEMU_PREFIX_SWEEP
  volatile UINT64 *PrefixLast = (VOID *)(UINTN)(0xbd600000ULL - sizeof (UINT64));
  *PrefixLast ^= 1;
  Failure = OppoReleaseRamHigh (&Shadow, &Conventional);
  if (!Failure || Conventional) Fail ("FAIL changed prefix word accepted\n");
  *PrefixLast ^= 1;
  if (!OppoReleaseRamHigh (&Shadow, &Conventional)) Fail ("FAIL stale prefix proof\n");
  Failure = OppoVerifyRamHigh (&Shadow, Tails, &Sweep);
  if (Failure) { Report ("FAIL prefix recheck: "); Fail (Failure); }
#endif
  Failure = OppoReleaseRamHigh (&Shadow, &Conventional);
  if (Failure) { Report ("FAIL late high release: "); Fail (Failure); }
  if (!Conventional || !OppoReleaseRamHigh (&Shadow, &Conventional) ||
      *AcpiWord != 0xfeed010203040506ULL || EFI_ERROR (Boot->FreePages (Target, 1)) ||
      EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, Pages, &Base)) ||
      Base != OPPO_HIGH_GAP_BASE || EFI_ERROR (Boot->FreePages (Base, Pages)))
    Fail ("FAIL high coverage or reallocation\n");
#ifdef OPPO_QEMU_RANK_SWEEP
  if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, LowPages, &LowBase)) ||
      LowBase != OPPO_RANK_WINDOW_BASE || EFI_ERROR (Boot->FreePages (LowBase, LowPages)))
    Fail ("FAIL rank reallocation\n");
#if defined (OPPO_QEMU_EDGE_SWEEP)
  for (UINTN I = 0; I < ARRAY_SIZE (Edges); ++I) {
    EFI_PHYSICAL_ADDRESS A = Edges[I].Base;
    UINTN N = EFI_SIZE_TO_PAGES (Edges[I].Length);
    if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, N, &A)) ||
        A != Edges[I].Base || EFI_ERROR (Boot->FreePages (A, N))) Fail ("FAIL edge reallocation\n");
  }
  EFI_PHYSICAL_ADDRESS Check = Guard;
  if (!EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, 1, &Check)) ||
      EFI_ERROR (Boot->FreePages (Guard, 1))) Fail ("FAIL virtual final page lost\n");
#ifdef OPPO_QEMU_SLOT_SWEEP
  Report ("PASS slot pins: 616488 low + 114412 high KiB, five pins and reallocation\n");
#else
  Report ("PASS edge pins: 579624 low + 114412 high KiB, four pins and reallocation\n");
#endif
  Report ("PASS edge faults: owner, size, ACPI, held word, stale proof and final page rejected\n");
#elif defined (OPPO_QEMU_PREFIX_SWEEP)
  for (UINTN I = 0; I < 30; I++) {
    EFI_PHYSICAL_ADDRESS Address = 0xa0010000ULL + I * SIZE_16MB;
    if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, 1520, &Address)) ||
        Address != 0xa0010000ULL + I * SIZE_16MB || EFI_ERROR (Boot->FreePages (Address, 1520)))
      Fail ("FAIL prefix reallocation\n");
  }
  Report ("PASS prefix pins: 761984 low + 98304 high KiB, 32 pins and reallocation\n");
  Report ("PASS prefix faults: owner, size, ACPI, held word and stale proof rejected\n");
#else
  Report ("PASS rank pin: 579584 low + 98304 high KiB, dual pin and reallocation\n");
#endif
  Report ("PASS rank faults: owner, size, ACPI, held word and stale proof rejected\n");
#else
  Report ("PASS high pin: 4 invalid HOBs rejected, 317440 low + 98304 high KiB, two patterns and reallocation\n");
#endif
  Report ("PASS high release: ACPI page excluded, changed HOB and stale proof rejected, one release\n");
}

// Sentinels use fixed offsets independent of the firmware geometry helper.
static VOID CheckSspmProjection (EFI_SYSTEM_TABLE *Table)
{
  EFI_BOOT_SERVICES *Boot = Table->BootServices;
  STATIC OPPO_ADDITIONAL_MEMORY_PLAN Pieces;
  OPPO_RAM_SWEEP_RESULT Sweep;
  for (UINTN I = 0; I < OPPO_SSPM_PIECE_COUNT; I++) {
    Pieces.Free[Pieces.Count++] = OppoSspmPiece (I);
    Pieces.TotalBytes += Pieces.Free[I].Length;
  }
  if (Pieces.Count != 63 || Pieces.TotalBytes != 322372ULL * 1024 ||
      !OppoVerifyRamPlan (Table, &Pieces, &Sweep) || !OppoVerifyRamGaps (Table, &Pieces, &Sweep) ||
      !OppoVerifyRamTails (Table, &Pieces, &Sweep))
    Fail ("FAIL SSPM simulation bounds or isolation\n");

  EFI_PHYSICAL_ADDRESS Pages[34];
  for (UINTN I = 0; I < 31; I++) Pages[I] = 0x80b00000ULL + I * 0x1000000;
  Pages[31] = 0x805ff000; // Excluded prefix.
  Pages[32] = 0x9faf0000; // Historical shared memory.
  Pages[33] = 0x80601000; // Occupied inside the first piece.
  for (UINTN I = 0; I < ARRAY_SIZE (Pages); I++) {
    EFI_PHYSICAL_ADDRESS Address = Pages[I];
    if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, 1, &Address)) || Address != Pages[I])
      Fail ("FAIL SSPM simulation sentinel setup\n");
    volatile UINT64 *Words = (volatile UINT64 *)(UINTN)Address;
    for (UINTN J = 0; J < EFI_PAGE_SIZE / sizeof (*Words); J++) Words[J] = Address + J;
  }
  Pieces.Free[1].Base -= EFI_PAGE_SIZE;
  if (!OppoVerifySspmProjection (Table, &Pieces, &Sweep)) Fail ("FAIL SSPM accepted missing guard\n");
  Pieces.Free[1].Base += EFI_PAGE_SIZE;
  Pieces.Count--;
  Pieces.TotalBytes -= Pieces.Free[Pieces.Count].Length;
  if (!OppoVerifySspmProjection (Table, &Pieces, &Sweep)) Fail ("FAIL SSPM accepted missing piece\n");
  Pieces.TotalBytes += Pieces.Free[Pieces.Count].Length;
  Pieces.Count++;

  CONST CHAR8 *Error = OppoVerifySspmProjection (Table, &Pieces, &Sweep);
  if (Error) { Report ("FAIL SSPM simulation: "); Fail (Error); }
  if (Sweep.VerifiedLowBytes != Pieces.TotalBytes - EFI_PAGE_SIZE || Sweep.VerifiedHighBytes ||
      Sweep.OccupiedBytes != EFI_PAGE_SIZE) Fail ("FAIL SSPM simulation accounting\n");
  for (UINTN I = 0; I < ARRAY_SIZE (Pages); I++) {
    volatile UINT64 *Words = (volatile UINT64 *)(UINTN)Pages[I];
    for (UINTN J = 0; J < EFI_PAGE_SIZE / sizeof (*Words); J++)
      if (Words[J] != Pages[I] + J) Fail ("FAIL SSPM simulation sentinel changed\n");
    if (EFI_ERROR (Boot->FreePages (Pages[I], 1))) Fail ("FAIL SSPM simulation sentinel release\n");
  }
  Report ("PASS simulated SSPM: 63 spans, two patterns, 34 sentinels preserved, releases. KiB: ");
  ReportKib (Sweep.VerifiedLowBytes); Report ("\n");
}

static VOID ExpectedGapCoverage (UINT64 *Low, UINT64 *High)
{
  UINTN Bytes = sizeof (MapStorage), Key, Stride;
  UINT32 Version;
  if (EFI_ERROR (Boot->GetMemoryMap (&Bytes, (VOID *)MapStorage, &Key, &Stride, &Version)) ||
      Stride < sizeof (EFI_MEMORY_DESCRIPTOR)) Fail ("FAIL independent gap map\n");
  *Low = *High = 0;
  for (UINTN I = 0; I < ARRAY_SIZE (mOppoRamGapWindows); I++) {
    OPPO_MEMORY_RANGE R = mOppoRamGapWindows[I];
    for (UINTN J = 0; J < Bytes; J += Stride) {
      EFI_MEMORY_DESCRIPTOR *D = (VOID *)((UINT8 *)MapStorage + J);
      if (D->Type != EfiConventionalMemory) continue;
      UINT64 Start = MAX (D->PhysicalStart, R.Base);
      UINT64 End = MIN (D->PhysicalStart + EFI_PAGES_TO_SIZE (D->NumberOfPages), R.Base + R.Length);
      if (Start < End) {
        if (Start < OPPO_RAM_LAB_HIGH) *Low += End - Start;
        else *High += End - Start;
      }
    }
  }
}

static volatile BOOLEAN MouseMoved;

static EFI_STATUS EFIAPI MouseReport (VOID *Data, UINTN Length, VOID *Context, UINT32 Result)
{
  (VOID)Context;
  if (!Result && Data && Length >= 3 && ((UINT8 *)Data)[1]) MouseMoved = TRUE;
  return EFI_SUCCESS;
}

static VOID CheckUsb (EFI_HANDLE Image)
{
  EFI_HANDLE *Handles;
  EFI_USB_IO_PROTOCOL *Usb;
  EFI_USB_INTERFACE_DESCRIPTOR Interface;
  UINTN Count, Seen = 0;
  EFI_USB_IO_PROTOCOL *Mouse = NULL;
  UINT8 Endpoint = 0;
  EFI_LOADED_IMAGE_PROTOCOL *Loaded;
  EFI_BLOCK_IO_PROTOCOL *Block;
  EFI_DISK_IO_PROTOCOL *Disk;
  EFI_DEVICE_PATH_PROTOCOL *Path;
  UINT8 Signature[2];
  BOOLEAN UsbPath = FALSE, Gpt = FALSE;
  if (EFI_ERROR (Boot->HandleProtocol (Image, &LoadedGuid, (VOID **)&Loaded)) ||
      EFI_ERROR (Boot->HandleProtocol (Loaded->DeviceHandle, &BlockGuid, (VOID **)&Block)) ||
      EFI_ERROR (Boot->HandleProtocol (Loaded->DeviceHandle, &DiskGuid, (VOID **)&Disk)) ||
      EFI_ERROR (Boot->HandleProtocol (Loaded->DeviceHandle, &PathGuid, (VOID **)&Path)))
    Fail ("FAIL boot media protocols\n");
  for (UINTN I = 0; I < 64 && Path->Type != END_DEVICE_PATH_TYPE; I++) {
    UINTN Size = Path->Length[0] + (Path->Length[1] << 8);
    if (Size < sizeof (*Path)) Fail ("FAIL device path length\n");
    if (Path->Type == MESSAGING_DEVICE_PATH && Path->SubType == MSG_USB_DP) UsbPath = TRUE;
    if (Path->Type == MEDIA_DEVICE_PATH && Path->SubType == MEDIA_HARDDRIVE_DP &&
        Size == sizeof (HARDDRIVE_DEVICE_PATH))
      Gpt = ((HARDDRIVE_DEVICE_PATH *)Path)->MBRType == MBR_TYPE_EFI_PARTITION_TABLE_HEADER;
    Path = (VOID *)((UINT8 *)Path + Size);
  }
  if (!Gpt || !UsbPath || !Block->Media->LogicalPartition ||
      EFI_ERROR (Disk->ReadDisk (Disk, Block->Media->MediaId, 510, 2, Signature)) ||
      Signature[0] != 0x55 || Signature[1] != 0xaa) Fail ("FAIL USB GPT FAT boot path\n");
  if (EFI_ERROR (Boot->LocateHandleBuffer (ByProtocol, &UsbGuid, NULL, &Count, &Handles)))
    Fail ("FAIL USB handles\n");
  for (UINTN I = 0; I < Count; I++) {
    if (EFI_ERROR (Boot->HandleProtocol (Handles[I], &UsbGuid, (VOID **)&Usb)) ||
        EFI_ERROR (Usb->UsbGetInterfaceDescriptor (Usb, &Interface))) Fail ("FAIL USB descriptor\n");
    if (Interface.InterfaceClass == 9) Seen |= 1;
    if (Interface.InterfaceClass == 8) Seen |= 2;
    if (Interface.InterfaceClass == 3 && Interface.InterfaceProtocol == 1) Seen |= 4;
    if (Interface.InterfaceClass == 3 && Interface.InterfaceProtocol == 2) {
      EFI_USB_ENDPOINT_DESCRIPTOR Ep;
      Seen |= 8;
      if (Interface.NumEndpoints == 1 && !EFI_ERROR (Usb->UsbGetEndpointDescriptor (Usb, 0, &Ep)) &&
          (Ep.EndpointAddress & 0x80) && (Ep.Attributes & 3) == 3) {
        Mouse = Usb;
        Endpoint = Ep.EndpointAddress;
      }
    }
  }
  Boot->FreePool (Handles);
  if (!Mouse) Fail ("FAIL mouse endpoint\n");
  // AAVMF builds differ in their packaged pointer drivers. Exercise the
  // interrupt endpoint through UsbIo when the endpoint is unclaimed.
  EFI_USB_ENDPOINT_DESCRIPTOR Ep;
  if (EFI_ERROR (Mouse->UsbGetEndpointDescriptor (Mouse, 0, &Ep))) Fail ("FAIL mouse endpoint\n");
  EFI_STATUS Async = Mouse->UsbAsyncInterruptTransfer (Mouse, Endpoint, TRUE, 10,
                                                       Ep.MaxPacketSize, MouseReport, NULL);
  Count = 0;
  Handles = NULL;
  Boot->LocateHandleBuffer (ByProtocol, &PointerGuid, NULL, &Count, &Handles);
  Report ("WAIT USB mouse\n");
  EFI_SIMPLE_POINTER_STATE State;
  BOOLEAN Motion = FALSE;
  for (UINTN Poll = 0; Poll < 10000 && !Motion && !MouseMoved; Poll++) {
    for (UINTN I = 0; I < Count; I++) {
      EFI_SIMPLE_POINTER_PROTOCOL *Pointer;
      if (!EFI_ERROR (Boot->HandleProtocol (Handles[I], &PointerGuid, (VOID **)&Pointer)) &&
          Pointer->GetState (Pointer, &State) == EFI_SUCCESS && State.RelativeMovementX) {
        Motion = TRUE;
        break;
      }
    }
    Boot->Stall (1000);
  }
  if (Handles) Boot->FreePool (Handles);
  if (!EFI_ERROR (Async)) Mouse->UsbAsyncInterruptTransfer (Mouse, Endpoint, FALSE, 0, 0, NULL, NULL);
  if (!Motion && !MouseMoved) Fail ("FAIL USB mouse input\n");
  Report ("PASS USB keyboard Shell command and relative pointer input\n");
  if (Seen != 15) Fail ("FAIL expected hub/storage/keyboard/mouse\n");
  Report ("PASS booted ARM64 EFI from USB GPT FAT, BlockIo/DiskIo read, four USB classes\n");
}

static VOID Delay (UINTN Us) { Boot->Stall (Us); }
static VOID CheckCpus (VOID)
{
  EFI_PHYSICAL_ADDRESS Addr = 0;
  if (EFI_ERROR (Boot->AllocatePages (AllocateAnyPages, EfiLoaderData, 1, &Addr)))
    Fail ("FAIL mailbox allocation\n");
  for (UINTN Cpu = 1; Cpu < 8; Cpu++)
    if (EFI_ERROR (OppoStartAndStopCpu (Cpu, (VOID *)(UINTN)Addr, Delay)))
      Fail ("FAIL secondary entry/mailbox/off\n");
  Boot->FreePages (Addr, 1);
  Report ("PASS seven CPU_ON64 entries, MPIDR/mailbox/timer and CPU_OFF verified\n");
}

EFI_STATUS EFIAPI ProbeMain (EFI_HANDLE Image, EFI_SYSTEM_TABLE *Table)
{
  Boot = Table->BootServices;
  Runtime = Table->RuntimeServices;
  extern VOID CheckUfs (EFI_HANDLE, EFI_BOOT_SERVICES *);
  CheckUsb (Image);
  CheckUfs (Image, Boot);
  OPPO_RAM_PAGE_RESULT Ram;
  CONST CHAR8 *RamError = OppoVerifyRamPages (Table, &Ram);
  if (RamError != NULL) { Report ("FAIL RAM: "); Fail (RamError); }
  // Both guest RAM layouts end below 8 GiB. Neither probe reads the target.
  if ((OppoRamReadPar (Ram.Page[0]) & 1) || (OppoRamReadPar (Ram.Page[1]) & 1) ||
      !OppoTranslationAbsent (OppoRamReadPar (0x200000000ULL)))
    Fail ("FAIL guest address translation check\n");
  Report ("PASS stage-one translation: mapped RAM and unmapped guest address\n");
  Report ("PASS low and high RAM: HOB, GCD, UEFI map, WB translation, two patterns, release\n");
  STATIC OPPO_ADDITIONAL_MEMORY_PLAN Plan = {
    .Free = {{OPPO_RAM_LAB_LOW, 0x02000000}, {OPPO_RAM_LAB_HIGH, 0x01000000},
             {OPPO_RAM_LAB_HIGH + 0x01001000, 0x00fff000}},
    .Count = 3, .TotalBytes = 0x03fff000
  };
  EFI_PHYSICAL_ADDRESS Markers[] = {OPPO_RAM_LAB_LOW + EFI_PAGE_SIZE, OPPO_RAM_LAB_HIGH + 0x01000000};
  for (UINTN I = 0; I < ARRAY_SIZE (Markers); I++) {
    EFI_PHYSICAL_ADDRESS Address = Markers[I];
    if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, 1, &Address)) || Address != Markers[I])
      Fail ("FAIL setup RAM exclusion\n");
    *(volatile UINT64 *)(UINTN)Address = Address;
  }
  OPPO_RAM_SWEEP_RESULT Sweep;
  Plan.Free[1].Base = Plan.Free[0].Base;
  if (OppoVerifyRamPlan (Table, &Plan, &Sweep) == NULL)
    Fail ("FAIL RAM sweep accepted overlapping extents\n");
  Plan.Free[1].Base = OPPO_RAM_LAB_HIGH;
  Plan.TotalBytes += EFI_PAGE_SIZE;
  if (OppoVerifyRamPlan (Table, &Plan, &Sweep) == NULL)
    Fail ("FAIL RAM sweep accepted inconsistent byte count\n");
  Plan.TotalBytes -= EFI_PAGE_SIZE;
  UINT64 TailBase = Plan.Free[2].Base;
  Plan.Free[2].Base = OPPO_RAM_LAB_HIGH_LIMIT;
  if (OppoVerifyRamPlan (Table, &Plan, &Sweep) == NULL)
    Fail ("FAIL RAM sweep accepted range past board limit\n");
  Plan.Free[2].Base = TailBase;
  RamError = OppoVerifyRamPlan (Table, &Plan, &Sweep);
  if (RamError) { Report ("FAIL RAM sweep: "); Fail (RamError); }
  if (Sweep.VerifiedLowBytes != 0x01fff000 || Sweep.VerifiedHighBytes != 0x01fff000 ||
      Sweep.OccupiedBytes != EFI_PAGE_SIZE) Fail ("FAIL RAM sweep accounting\n");
  for (UINTN I = 0; I < ARRAY_SIZE (Markers); I++)
    if (*(volatile UINT64 *)(UINTN)Markers[I] != Markers[I] || EFI_ERROR (Boot->FreePages (Markers[I], 1)))
      Fail ("FAIL occupied page or hole changed\n");
  Report ("PASS RAM sweep: all words, both polarities, low/high, occupied page and hole preserved, releases\n");
  STATIC OPPO_ADDITIONAL_MEMORY_PLAN Gaps;
  for (UINTN I = 0; I < ARRAY_SIZE (mOppoRamGapWindows); I++) {
    Gaps.Free[Gaps.Count++] = mOppoRamGapWindows[I];
    Gaps.TotalBytes += mOppoRamGapWindows[I].Length;
  }
  if (!OppoVerifyRamGaps (Table, &Plan, &Sweep) || !OppoVerifyRamPlan (Table, &Gaps, &Sweep))
    Fail ("FAIL RAM profile accepted another profile's plan\n");
  EFI_PHYSICAL_ADDRESS Held = 0xbf600000;
  if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, 1, &Held)) || Held != 0xbf600000)
    Fail ("FAIL RAM gap sentinel setup\n");
  *(volatile UINT64 *)(UINTN)Held = 123456789;
  UINT64 ExpectedLow, ExpectedHigh;
  ExpectedGapCoverage (&ExpectedLow, &ExpectedHigh);
  RamError = OppoVerifyRamGaps (Table, &Gaps, &Sweep);
  if (RamError) { Report ("FAIL RAM gaps: "); Fail (RamError); }
  Report ("RAM gaps low/high/occupied KiB: "); ReportKib (Sweep.VerifiedLowBytes);
  Report ("/"); ReportKib (Sweep.VerifiedHighBytes); Report ("/"); ReportKib (Sweep.OccupiedBytes); Report ("\n");
  if (ExpectedLow == 0 || Sweep.VerifiedLowBytes != ExpectedLow || Sweep.VerifiedHighBytes != ExpectedHigh ||
      Sweep.OccupiedBytes != Gaps.TotalBytes - ExpectedLow - ExpectedHigh || Sweep.OccupiedBytes < EFI_PAGE_SIZE ||
      *(volatile UINT64 *)(UINTN)Held != 123456789 ||
      EFI_ERROR (Boot->FreePages (Held, 1))) Fail ("FAIL RAM gap coverage or sentinel\n");
  Report ("PASS RAM gaps: five spans, two patterns, occupied page preserved, releases\n");
  STATIC OPPO_ADDITIONAL_MEMORY_PLAN Tails;
  for (UINTN I = 0; I < OPPO_RAM_TAIL_COUNT; I++) {
    Tails.Free[Tails.Count++] = OppoRamTail (I);
    Tails.TotalBytes += OPPO_RAM_TAIL_BYTES;
  }
  if (Tails.Count != 31 || Tails.Free[0].Base != 0xa0600000 ||
      Tails.Free[30].Base + Tails.Free[30].Length != 0xbf000000 ||
      Tails.TotalBytes != 310 * SIZE_1MB || !OppoVerifyRamGaps (Table, &Tails, &Sweep) ||
      !OppoVerifyRamPlan (Table, &Tails, &Sweep) || !OppoVerifyRamTails (Table, &Gaps, &Sweep))
    Fail ("FAIL RAM tail profile\n");
  Tails.Count--;
  Tails.TotalBytes -= OPPO_RAM_TAIL_BYTES;
  if (!OppoVerifyRamTails (Table, &Tails, &Sweep)) Fail ("FAIL incomplete tails accepted\n");
  Tails.Count++;
  Tails.TotalBytes += OPPO_RAM_TAIL_BYTES;
  Tails.Free[16].Base -= EFI_PAGE_SIZE;
  if (!OppoVerifyRamTails (Table, &Tails, &Sweep)) Fail ("FAIL shifted tail accepted\n");
  Tails.Free[16].Base += EFI_PAGE_SIZE;
  EFI_PHYSICAL_ADDRESS Sentinels[] = {0xb05ff000, 0xb0601000};
  for (UINTN I = 0; I < ARRAY_SIZE (Sentinels); I++) {
    EFI_PHYSICAL_ADDRESS Address = Sentinels[I];
    if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, 1, &Address)) || Address != Sentinels[I])
      Fail ("FAIL RAM tail sentinel setup\n");
    *(volatile UINT64 *)(UINTN)Address = Address;
  }
  RamError = OppoVerifyRamTails (Table, &Tails, &Sweep);
  if (RamError) { Report ("FAIL RAM tails: "); Fail (RamError); }
  if (Sweep.VerifiedLowBytes != Tails.TotalBytes - EFI_PAGE_SIZE || Sweep.VerifiedHighBytes ||
      Sweep.OccupiedBytes != EFI_PAGE_SIZE) Fail ("FAIL RAM tail accounting\n");
  for (UINTN I = 0; I < ARRAY_SIZE (Sentinels); I++)
    if (*(volatile UINT64 *)(UINTN)Sentinels[I] != Sentinels[I] || EFI_ERROR (Boot->FreePages (Sentinels[I], 1)))
      Fail ("FAIL occupied page or tail margin changed\n");
  Report ("PASS RAM tails: 31 spans, two patterns, margin and occupied page preserved, releases. KiB: ");
  ReportKib (Sweep.VerifiedLowBytes); Report ("\n");
  CheckHighSweep (Table, &Tails);
  CheckSspmProjection (Table);
  CheckCpus ();
  EFI_EVENT Tick;
  UINTN EventIndex;
  if (EFI_ERROR (Boot->CreateEvent (EVT_TIMER, TPL_CALLBACK, NULL, NULL, &Tick)) ||
      EFI_ERROR (Boot->SetTimer (Tick, TimerRelative, 1000000)) ||
      EFI_ERROR (Boot->WaitForEvent (1, &Tick, &EventIndex)) || EventIndex != 0)
    Fail ("FAIL UEFI timer event\n");
  Boot->CloseEvent (Tick);
  Report ("PASS timer event on GICv3 machine\n");
  // Simulate a loader retaining one page of its data and reclaiming one of
  // its own boot-services allocations after the firmware exits.
  CONST EFI_PHYSICAL_ADDRESS Addresses[] = {OPPO_RAM_LAB_LOW, OPPO_RAM_LAB_HIGH};
  CONST EFI_MEMORY_TYPE Types[] = {EfiBootServicesData, EfiLoaderData};
  for (UINTN I = 0; I < ARRAY_SIZE (Addresses); I++) {
    EFI_PHYSICAL_ADDRESS Page = Addresses[I];
    if (EFI_ERROR (Boot->AllocatePages (AllocateAddress, Types[I], 1, &Page)) || Page != Addresses[I])
      Fail ("FAIL loader handoff page allocation\n");
    *(volatile UINT64 *)(UINTN)Page = Page;
  }
  EFI_TIME Time;
  for (UINTN Try = 0; Try < 2; Try++) {
    UINTN Bytes = sizeof (MapStorage), Key, Stride;
    UINT32 Version;
    if (EFI_ERROR (Boot->GetMemoryMap (&Bytes, (VOID *)MapStorage, &Key, &Stride, &Version)))
      Fail ("FAIL final GetMemoryMap\n");
    EFI_STATUS Status = Boot->ExitBootServices (Image, Key);
    if (Status == EFI_SUCCESS) {
      OPPO_OS_MEMORY_TOTALS Totals;
      if (EFI_ERROR (OppoCountOsMemory ((VOID *)MapStorage, Bytes, Stride, Version, &Totals)) ||
          Totals.LowBytes == 0 || Totals.HighBytes == 0 || Totals.LoaderBytes < EFI_PAGE_SIZE ||
          Totals.BootServicesBytes < EFI_PAGE_SIZE || Totals.ConventionalBytes == 0 ||
          Totals.LowBytes + Totals.HighBytes != Totals.ConventionalBytes + Totals.BootServicesBytes + Totals.LoaderBytes)
        Fail ("FAIL OS handoff map\n");
      for (UINTN I = 0; I < ARRAY_SIZE (Addresses); I++) {
        volatile UINT64 *Word = (VOID *)(UINTN)Addresses[I];
        if (*Word != Addresses[I]) Fail ("FAIL handoff page content\n");
        *Word = ~Addresses[I];
      }
      for (UINTN I = 0; I < ARRAY_SIZE (Addresses); I++) {
        if (*(volatile UINT64 *)(UINTN)Addresses[I] != ~Addresses[I]) Fail ("FAIL handoff page reuse\n");
      }
      Report ("OS handoff conventional/boot/loader KiB: "); ReportKib (Totals.ConventionalBytes);
      Report ("/"); ReportKib (Totals.BootServicesBytes); Report ("/"); ReportKib (Totals.LoaderBytes);
      Report ("\nOS handoff low/high KiB: "); ReportKib (Totals.LowBytes);
      Report ("/"); ReportKib (Totals.HighBytes); Report ("\n");
      if (EFI_ERROR (Runtime->GetTime (&Time, NULL))) Fail ("FAIL runtime GetTime\n");
      Report ("PASS ExitBootServices and physical-mode runtime GetTime\n");
      CONST UINT64 Reason[] = {0x20026, 0};
      HostCall (0x20, Reason);
      for (;;) {}
    }
    if (Status != EFI_INVALID_PARAMETER) break;
  }
  Fail ("FAIL ExitBootServices\n");
  return EFI_ABORTED;
}
