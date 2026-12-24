/** @file
  Independent, fail-closed comparison with the reviewed SLOT layout.
  No allocation, mapping, cache maintenance or loads through candidate addresses.
  SPDX-License-Identifier: BSD-2-Clause
**/
#ifdef OPPO_LINUX_AUDIT_LAB
#include "RamAudit.h"
#include <Guid/MemoryAllocationHob.h>
#include <Library/BaseMemoryLib.h>
#include <OppoRamPageLab.h>

#define FIRST_PA      0x40000000ULL
#define END_PA        0x1c0000000ULL
#define HIGH_PA       0x100000000ULL
#define COVERED_BYTES ((4222948ULL + 137420 + 409600) * 1024)

typedef enum { Hole, System, Fixed, LogBuffer, Display, Ssmr } KIND;
typedef struct { UINT64 End; KIND Kind; } PART;

// Exclusive upper bounds for the six GiB. The two transport objects are
// deliberately pinned to their SLOT addresses and page-rounded lengths.
// A changed handoff needs review even if its total size has not changed.
STATIC CONST PART mLayout[] = {
  {0x40080000, Hole}, {0x42c80000, System}, {0x43000000, Hole}, {0x47000000, System},
  {0x47c80000, Hole}, {0x47d80000, Fixed}, {0x48a00000, Hole}, {0x48c00000, Fixed},
  {0x51c00000, Hole}, {0x51c01000, System}, {0x57300000, Hole}, {0x5733b000, System},
  {0x76520000, Hole}, {0x78800000, Display}, {0x7e010000, Fixed}, {0x7f800000, Hole},
  {0x7fa00000, Fixed}, {0x7fa41000, LogBuffer}, {0x7fac0000, System}, {0x7fbc0000, Fixed},
  {0x7fc00000, LogBuffer}, {0x80000000, Fixed}, {0xa0000000, Hole},
  // 31 low tails are handled in PartAt. The last partial block follows.
  {0xbf600000, Hole}, {0xbff00000, System}, {0xbff40000, Fixed}, {0xbff70000, System},
  {0xbfff0000, Fixed}, {0xbffff000, System}, {0xc0000000, Fixed},
  {0x1a6000000ULL, System}, {0x1bf000000ULL, Ssmr}, {0x1bffff000ULL, System}, {END_PA, Fixed}
};

STATIC CONST OPPO_MEMORY_RANGE mNamed[] = {
  OPPO_SLOT_RANGE, {OPPO_RANK_WINDOW_BASE, OPPO_RANK_WINDOW_SIZE},
  OPPO_EDGE_LOW_RANGE, {OPPO_HIGH_GAP_BASE, OPPO_HIGH_GAP_SIZE}, OPPO_EDGE_HIGH_RANGE
};

STATIC PART PartAt (UINT64 Address)
{
  if (Address >= 0xa0000000ULL && Address < 0xbf000000ULL) {
    UINT64 Base = Address & ~0xffffffULL;
    if (Address < Base + 0x600000) return (PART){Base + 0x600000, Hole};
    return (PART){Base + SIZE_16MB, System};
  }
  for (UINTN I = 0; I < ARRAY_SIZE (mLayout); ++I)
    if (Address < mLayout[I].End) return mLayout[I];
  return (PART){END_PA, Hole};
}

STATIC BOOLEAN ValidSpan (UINT64 Base, UINT64 Size)
{
  return Base >= FIRST_PA && Base < END_PA && Size && Size <= END_PA - Base &&
         !((Base | Size) & EFI_PAGE_MASK);
}

STATIC BOOLEAN Region (UINT64 Base, UINT64 Size, KIND Expected)
{
  if (!ValidSpan (Base, Size)) return FALSE;
  for (UINT64 P = Base; P < Base + Size; ) {
    PART R = PartAt (P);
    KIND K = (R.Kind == LogBuffer || R.Kind == Display) ? Fixed : R.Kind;
    if (K != Expected) return FALSE;
    P = R.End;
  }
  return TRUE;
}

STATIC CONST EFI_MEMORY_DESCRIPTOR *Entry (CONST OPPO_AUDIT_INPUT *In, UINTN Offset)
{
  return (CONST VOID *)((CONST UINT8 *)In->Map + Offset);
}

// Called only after CheckMap verifies disjoint, non-wrapping descriptors.
STATIC BOOLEAN Typed (CONST OPPO_AUDIT_INPUT *In, UINT64 Base, UINT64 Size, UINT32 Type)
{
  UINT64 Covered = 0;
  for (UINTN I = 0; I < In->Bytes; I += In->Stride) {
    CONST EFI_MEMORY_DESCRIPTOR *D = Entry (In, I);
    if (D->Type != Type) continue;
    UINT64 Begin = MAX (Base, D->PhysicalStart);
    UINT64 End = MIN (Base + Size, D->PhysicalStart + EFI_PAGES_TO_SIZE (D->NumberOfPages));
    if (End > Begin) Covered += End - Begin;
  }
  return Covered == Size;
}

STATIC CONST CHAR8 *CheckMap (OPPO_AUDIT_STATE *S, CONST OPPO_AUDIT_INPUT *In, UINT32 Stage, UINT64 *At)
{
  if (!In->Map || ((UINTN)In->Map & 7) || In->Stride < sizeof (EFI_MEMORY_DESCRIPTOR) ||
      In->Stride % 8 || In->Bytes > SIZE_64KB || In->Bytes % In->Stride) return "EFI stride";
  UINT64 Total = 0, Data = 0, Free = 0, ExpectedData = 0;
  UINTN Rt = 0;
  UINT32 RuntimeMask = 0;
  BOOLEAN Image = FALSE, Acpi = FALSE;
  for (UINTN I = 0; I < In->Bytes; I += In->Stride) {
    CONST EFI_MEMORY_DESCRIPTOR *D = Entry (In, I);
    UINT64 Base = *At = D->PhysicalStart;
    if (D->NumberOfPages > (END_PA - FIRST_PA) / EFI_PAGE_SIZE) return "EFI length";
    UINT64 Size = EFI_PAGES_TO_SIZE (D->NumberOfPages);
    if (!ValidSpan (Base, Size) || D->VirtualStart) return "EFI range";
    for (UINTN J = 0; J < I; J += In->Stride) {
      CONST EFI_MEMORY_DESCRIPTOR *A = Entry (In, J);
      if (A->PhysicalStart < Base + Size && Base < A->PhysicalStart + EFI_PAGES_TO_SIZE (A->NumberOfPages))
        return "EFI overlap";
    }
    Total += Size;
    if (D->Type == EfiReservedMemoryType) {
      if ((D->Attribute != 9 && D->Attribute != 0) || !Region (Base, Size, D->Attribute ? Fixed : Ssmr))
        return "EFI reservation";
      continue;
    }
    BOOLEAN Run = D->Type == EfiRuntimeServicesCode || D->Type == EfiRuntimeServicesData;
    if (D->Attribute != (9 | (Run ? EFI_MEMORY_RUNTIME : 0)) || !Region (Base, Size, System))
      return "EFI system";
    if (Run) {
      if (Base < HIGH_PA || ((Base | Size) & (SIZE_64KB - 1)) || Rt >= ARRAY_SIZE (S->Runtime))
        return "EFI runtime";
      if (Stage == 1) {
        S->Runtime[Rt].Base = Base;
        S->Runtime[Rt].Size = Size;
        S->Runtime[Rt].Type = D->Type;
      } else {
        UINTN J = 0;
        while (J < S->RuntimeCount && S->Runtime[J].Base != Base) ++J;
        if (J == S->RuntimeCount || S->Runtime[J].Size != Size || S->Runtime[J].Type != D->Type)
          return "EFI runtime changed";
      }
      RuntimeMask |= D->Type == EfiRuntimeServicesCode ? 1U : 2U;
      ++Rt;
    } else if (D->Type == EfiACPIReclaimMemory) {
      if (Stage < 3 || Base < HIGH_PA || Size != EFI_PAGE_SIZE || Acpi ||
          (Stage > 3 && S->Acpi != Base)) return "EFI ACPI page";
      S->Acpi = Base;
      Acpi = TRUE;
    } else if (D->Type == EfiConventionalMemory) Free += Size;
    else if (D->Type == EfiLoaderData) Data += Size;
    else if (D->Type == EfiLoaderCode) Image = TRUE;
    else if (D->Type != EfiBootServicesCode && D->Type != EfiBootServicesData) return "EFI type";
  }
  if (Total != COVERED_BYTES || RuntimeMask != 3 || (Stage > 1 && Rt != S->RuntimeCount) ||
      Acpi != (Stage >= 3) || Image != (Stage == 5)) return "EFI totals";
  S->RuntimeCount = Rt;
  for (UINTN I = 0; I < ARRAY_SIZE (mNamed); ++I) {
    *At = mNamed[I].Base;
    if (!Typed (In, *At, mNamed[I].Length, Stage == 5 ? EfiConventionalMemory : EfiLoaderData))
      return "EFI pins";
    if (Stage < 5) ExpectedData += mNamed[I].Length;
  }
#ifdef OPPO_VIRT_REPLAY
  // The read-only virtual FAT backend owns exactly one additional allocation.
  if (Stage >= 4) {
    if (!Typed (In, 0x110000000ULL, SIZE_64MB, EfiLoaderData)) return "virtual FAT";
    ExpectedData += SIZE_64MB;
  }
#endif
  if (ExpectedData != Data) return "extra loader data";
  if (Stage == 1) S->BeforeKiB = (UINT32)(Free / 1024);
  if (Stage == 5) S->FinalKiB = (UINT32)(Free / 1024);
  return NULL;
}

typedef struct {
  UINT64 Base, End;
  BOOLEAN Module;
} SPAN;

STATIC CONST CHAR8 *CheckHobs (OPPO_AUDIT_STATE *S, CONST OPPO_AUDIT_INPUT *In, UINT32 Stage, UINT64 *At)
{
  CONST EFI_GUID ModuleGuid = EFI_HOB_MEMORY_ALLOC_MODULE_GUID;
  SPAN Resources[96], Allocations[112];
  UINT32 Nr = 0, Na = 0, Alias = 0, Modules = 0, Transport = 0, Pins = 0;
  UINT64 Total = 0, P = (UINTN)In->Hobs;
  // DXE copies the HOB list. Do not chase an original PHIT pointer into
  // reclaimed pages. Bound the copy by the current EFI container.
  if (!P || P % 8 || P >= In->HobLimit || In->HobLimit - P < sizeof (EFI_HOB_HANDOFF_INFO_TABLE) ||
      In->Hobs->HobType != EFI_HOB_TYPE_HANDOFF || In->Hobs->HobLength != sizeof (EFI_HOB_HANDOFF_INFO_TABLE))
    return "HOB handoff";
  for (UINTN Count = 0; Count < 4096; ++Count) {
    CONST EFI_HOB_GENERIC_HEADER *H = (CONST VOID *)(UINTN)P;
    if (In->HobLimit - P < sizeof (*H) || H->HobLength < sizeof (*H) ||
        H->HobLength % 8 || H->HobLength > In->HobLimit - P ||
        (Count && H->HobType == EFI_HOB_TYPE_HANDOFF)) return "HOB bounds";
    P += H->HobLength;
    if (H->HobType == EFI_HOB_TYPE_END_OF_HOB_LIST) {
      if (H->HobLength != sizeof (*H) || Total != COVERED_BYTES || Modules != 1 || Alias != 1 ||
          Transport != 7 || Pins != (1U << ARRAY_SIZE (mNamed)) - 1 ||
          (Stage > 1 && (S->Resources != Nr || S->Allocations != Na))) return "HOB coverage";
      S->Resources = Nr;
      S->Allocations = Na;
      return NULL;
    }
    if (H->HobType == EFI_HOB_TYPE_RESOURCE_DESCRIPTOR) {
      CONST EFI_HOB_RESOURCE_DESCRIPTOR *R = (CONST VOID *)H;
      if (H->HobLength != sizeof (*R) || Nr >= ARRAY_SIZE (Resources)) return "resource header";
      UINT64 Base = *At = R->PhysicalStart, Size = R->ResourceLength;
      BOOLEAN Ram = R->ResourceType == EFI_RESOURCE_SYSTEM_MEMORY;
      if ((!Ram && R->ResourceType != EFI_RESOURCE_MEMORY_RESERVED) ||
          (R->ResourceAttribute != 0x2407 && (Ram || R->ResourceAttribute != 0)) ||
          !Region (Base, Size, Ram ? System : R->ResourceAttribute ? Fixed : Ssmr))
        return "HOB resource type";
      for (UINTN I = 0; I < Nr; ++I)
        if (Resources[I].Base < Base + Size && Base < Resources[I].End) return "resource overlap";
      Total += Size;
      Resources[Nr++] = (SPAN){Base, Base + Size, FALSE};
    } else if (H->HobType == EFI_HOB_TYPE_MEMORY_ALLOCATION) {
      CONST EFI_HOB_MEMORY_ALLOCATION *Hob = (CONST VOID *)H;
      if (H->HobLength < sizeof (*Hob) || Na >= ARRAY_SIZE (Allocations)) return "allocation header";
      CONST EFI_HOB_MEMORY_ALLOCATION_HEADER *A = &Hob->AllocDescriptor;
      UINT64 Base = *At = A->MemoryBaseAddress, Size = A->MemoryLength;
      UINT32 Type = A->MemoryType;
      BOOLEAN Module = CompareGuid (&A->Name, &ModuleGuid);
      BOOLEAN Named = CompareGuid (&A->Name, &gOppoRamSweepPlanGuid);
      if (H->HobLength != (Module ? sizeof (EFI_HOB_MEMORY_ALLOCATION_MODULE) : sizeof (*Hob)) ||
          !Region (Base, Size, System) || Named != (Type == EfiLoaderData) ||
          (Type != EfiLoaderData && Type != EfiBootServicesCode && Type != EfiBootServicesData))
        return "HOB allocation type";
      if (Module) {
        CONST EFI_HOB_MEMORY_ALLOCATION_MODULE *M = (CONST VOID *)H;
        if (Type != EfiBootServicesCode || M->EntryPoint < Base || M->EntryPoint >= Base + Size)
          return "DXE module";
        ++Modules;
      }
      if (Named) {
        UINTN I = 0;
        while (I < ARRAY_SIZE (mNamed) && mNamed[I].Base != Base) ++I;
        if (I == ARRAY_SIZE (mNamed) || Size != mNamed[I].Length) return "named HOB";
        Pins |= 1U << I;
      } else if (Base == 0x40080000 && Size == SIZE_8MB && Type == EfiBootServicesCode) Transport |= 1;
      else if (Base == 0x51c00000 && Size == EFI_PAGE_SIZE && Type == EfiBootServicesData) Transport |= 2;
      else if (Base == 0x57300000 && Size == 0x3b000 && Type == EfiBootServicesData) Transport |= 4;
      else if (Base < 0x43000000 || Base + Size > 0x47000000) return "extra HOB allocation";
      // The allocation HOB is historical after the named release.
      if (!Typed (In, Base, Size, Named && Stage == 5 ? EfiConventionalMemory : Type))
        return "HOB versus EFI";
      for (UINTN I = 0; I < Na; ++I) {
        SPAN A0 = Allocations[I];
        if (A0.Base >= Base + Size || Base >= A0.End) continue;
        // One pair of descriptors names the same DXE core code allocation.
        if (A0.Base != Base || A0.End != Base + Size || Module == A0.Module ||
            Type != EfiBootServicesCode) return "allocation overlap";
        ++Alias;
      }
      Allocations[Na++] = (SPAN){Base, Base + Size, Module};
    }
  }
  return "HOB count";
}

STATIC CONST CHAR8 *CheckGcd (OPPO_AUDIT_STATE *S, CONST OPPO_AUDIT_INPUT *In, UINT32 Stage, UINT64 *At)
{
  UINT32 Ranges = 0;
  if (!In->Dxe || !In->Dxe->GetMemorySpaceDescriptor) return "missing GCD";
  for (UINT64 P = FIRST_PA; P < END_PA; ) {
    EFI_GCD_MEMORY_SPACE_DESCRIPTOR D;
    *At = P;
    if (++Ranges > 4096 || In->Dxe->GetMemorySpaceDescriptor (P, &D) != EFI_SUCCESS ||
        D.BaseAddress > P || (P > FIRST_PA && D.BaseAddress != P) ||
        D.Length > MAX_UINT64 - D.BaseAddress || D.BaseAddress + D.Length <= P ||
        ((D.BaseAddress | D.Length) & EFI_PAGE_MASK) || (D.Attributes & EFI_MEMORY_RUNTIME))
      return "GCD bounds";
    UINT64 End = MIN (END_PA, D.BaseAddress + D.Length);
    while (P < End) {
      PART R = PartAt (P);
      EFI_GCD_MEMORY_TYPE Type = R.Kind == Hole ? EfiGcdMemoryTypeNonExistent :
                                 R.Kind == System ? EfiGcdMemoryTypeSystemMemory : EfiGcdMemoryTypeReserved;
      UINT64 Expected = R.Kind == Hole ? 0 : R.Kind == Ssmr ? EFI_MEMORY_RUNTIME :
                        R.Kind == System ? 0x8000000000026009ULL :
                        R.Kind == Fixed ? 0x8700000000000009ULL : 0x8700000000026009ULL;
      *At = P;
      if (D.GcdMemoryType != Type || D.Capabilities != Expected ||
          ((R.Kind == Hole || R.Kind == Ssmr) && D.Attributes)) return "GCD region";
      P = MIN (End, R.End);
    }
  }
  if (Stage == 1) S->GcdRanges = Ranges;
  return NULL;
}

STATIC CONST CHAR8 *CheckTranslations (OPPO_AUDIT_STATE *S, CONST OPPO_AUDIT_INPUT *In, UINT64 *At)
{
  if (!In->ReadPar) return "missing AT";
  for (UINT64 P = FIRST_PA; P < END_PA; ) {
    PART R = PartAt (P);
    UINT64 Attribute = R.Kind == System || R.Kind == LogBuffer ? 0xff : R.Kind == Display ? 0x44 : 0;
    for (; P < R.End; P += EFI_PAGE_SIZE) {
      *At = P;
      UINT64 Par = In->ReadPar (P);
      if (Attribute == 0) {
        if (!OppoTranslationAbsent (Par)) return "MMU exclusion";
      } else if ((Par & 1) || (Par >> 56) != Attribute || (Par & 0x000ffffffffff000ULL) != P)
        return "MMU identity";
      ++S->Pages;
    }
  }
  return NULL;
}

CONST CHAR8 *OppoAuditSnapshot (
  OPPO_AUDIT_STATE *State, UINT32 Stage, CONST OPPO_AUDIT_INPUT *Input, UINT64 *At
  )
{
  if (!State) return "missing audit";
  UINT32 Previous = State->Stage;
  State->Stage = MAX_UINT32;  // One-way. An error cannot be skipped or retried.
  if (!At || !Input || !Stage || Stage > 5 || Previous != Stage - 1 ||
      State->RuntimeCount > ARRAY_SIZE (State->Runtime)) return "audit order";
  *At = 0;
  CONST CHAR8 *Fault = CheckMap (State, Input, Stage, At);
  if (!Fault) Fault = CheckHobs (State, Input, Stage, At);
  if (!Fault) Fault = CheckGcd (State, Input, Stage, At);
  if (!Fault && (Stage == 1 || Stage == 5)) Fault = CheckTranslations (State, Input, At);
  if (!Fault) {
    *At = 0;
    State->Stage = Stage;
  }
  return Fault;
}
#endif
