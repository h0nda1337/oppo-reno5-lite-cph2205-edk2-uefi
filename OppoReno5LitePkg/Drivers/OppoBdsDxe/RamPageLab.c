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

STATIC BOOLEAN CheckHobs (CONST EFI_HOB_GENERIC_HEADER *Header, UINT64 Limit, UINT64 Page)
{
  UINTN Resources = 0;
  UINT64 Cursor = (UINTN)Header;
  if (Cursor % 8 || Cursor >= Limit || Limit - Cursor < sizeof (EFI_HOB_HANDOFF_INFO_TABLE) ||
      Header->HobType != EFI_HOB_TYPE_HANDOFF || Header->HobLength != sizeof (EFI_HOB_HANDOFF_INFO_TABLE))
    return FALSE;
  for (;;) {
    if (Limit - Cursor < sizeof (*Header)) return FALSE;
    Header = (CONST VOID *)(UINTN)Cursor;
    UINTN Size = Header->HobLength;
    if (Size < sizeof (*Header) || Size % 8 || Size > Limit - Cursor) return FALSE;
    if (Header->HobType == EFI_HOB_TYPE_END_OF_HOB_LIST) return Size == sizeof (*Header) && Resources == 1;
    if (Header->HobType == EFI_HOB_TYPE_RESOURCE_DESCRIPTOR) {
      CONST EFI_HOB_RESOURCE_DESCRIPTOR *R = (CONST VOID *)Header;
      if (Size < sizeof (*R) || R->ResourceLength > MAX_UINT64 - R->PhysicalStart) return FALSE;
      UINT64 End = R->PhysicalStart + R->ResourceLength;
      if (R->PhysicalStart < Page + EFI_PAGE_SIZE && Page < End) {
        if (Page < R->PhysicalStart || Page + EFI_PAGE_SIZE > End ||
            R->ResourceType != EFI_RESOURCE_SYSTEM_MEMORY ||
            !(R->ResourceAttribute & EFI_RESOURCE_ATTRIBUTE_WRITE_BACK_CACHEABLE)) return FALSE;
        Resources++;
      }
    } else if (Header->HobType == EFI_HOB_TYPE_MEMORY_ALLOCATION) {
      CONST EFI_HOB_MEMORY_ALLOCATION *Hob = (CONST VOID *)Header;
      if (Size < sizeof (*Hob)) return FALSE;
      CONST EFI_HOB_MEMORY_ALLOCATION_HEADER *A = &Hob->AllocDescriptor;
      if (A->MemoryLength > MAX_UINT64 - A->MemoryBaseAddress ||
          (A->MemoryLength && A->MemoryBaseAddress < Page + EFI_PAGE_SIZE &&
           Page < A->MemoryBaseAddress + A->MemoryLength && A->MemoryType != EfiConventionalMemory))
        return FALSE;
    }
    Cursor += Size;
  }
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
    if (!CheckHobs (Hobs, MapEnd (Container), Page)) return "HOB resource/allocation";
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
