/* SPDX-License-Identifier: BSD-2-Clause */
/* AAVMF guest check. Write only pages owned by this EFI application. */
#include <PiDxe.h>
#include <Pi/PiHob.h>
#include <Guid/DxeServices.h>
#include <Guid/HobList.h>

VOID Fail (CONST CHAR8 *Message);
VOID Report (CONST CHAR8 *Message);

STATIC UINT64 mStorage[8192];
STATIC UINTN mBytes, mStride;
STATIC CONST EFI_GUID mDxeGuid = DXE_SERVICES_TABLE_GUID;
STATIC CONST EFI_GUID mHobGuid = HOB_LIST_GUID;

STATIC VOID RefreshMap (EFI_BOOT_SERVICES *Boot)
{
  UINTN Key;
  UINT32 Version;
  mBytes = sizeof (mStorage);
  if (EFI_ERROR (Boot->GetMemoryMap (&mBytes, (VOID *)mStorage, &Key, &mStride, &Version)) ||
      Version != EFI_MEMORY_DESCRIPTOR_VERSION || mStride < sizeof (EFI_MEMORY_DESCRIPTOR) ||
      mStride % 8 || mBytes > sizeof (mStorage) || mBytes % mStride)
    Fail ("FAIL memory map format\n");
}

STATIC CONST EFI_MEMORY_DESCRIPTOR *Descriptor (UINTN Offset)
{
  return (CONST VOID *)((CONST UINT8 *)mStorage + Offset);
}

STATIC UINT64 MapEnd (CONST EFI_MEMORY_DESCRIPTOR *D)
{
  if (!D->NumberOfPages || (D->PhysicalStart & EFI_PAGE_MASK) ||
      D->NumberOfPages > (MAX_UINT64 - D->PhysicalStart) / EFI_PAGE_SIZE)
    Fail ("FAIL UEFI descriptor bounds\n");
  return D->PhysicalStart + EFI_PAGES_TO_SIZE (D->NumberOfPages);
}

STATIC CONST EFI_MEMORY_DESCRIPTOR *FindAddress (UINT64 Address)
{
  CONST EFI_MEMORY_DESCRIPTOR *Found = NULL;
  for (UINTN I = 0; I < mBytes; I += mStride) {
    CONST EFI_MEMORY_DESCRIPTOR *D = Descriptor (I);
    if (Address >= D->PhysicalStart && Address < MapEnd (D)) {
      if (Found) Fail ("FAIL overlapping UEFI descriptors\n");
      Found = D;
    }
  }
  if (Found == NULL) Fail ("FAIL address absent from memory map\n");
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

STATIC VOID CheckHobs (CONST EFI_HOB_GENERIC_HEADER *Header, UINT64 Limit, UINT64 Page)
{
  UINTN SystemResources = 0;
  UINT64 Cursor = (UINTN)Header;
  if (Cursor % 8 || Limit - Cursor < sizeof (EFI_HOB_HANDOFF_INFO_TABLE) ||
      Header->HobType != EFI_HOB_TYPE_HANDOFF) Fail ("FAIL HOB handoff header\n");
  for (;;) {
    if (Limit - Cursor < sizeof (*Header)) Fail ("FAIL HOB list termination\n");
    Header = (CONST VOID *)(UINTN)Cursor;
    UINTN Size = Header->HobLength;
    if (Size < sizeof (*Header) || Size % 8 || Size > Limit - Cursor) Fail ("FAIL HOB length\n");
    if (Header->HobType == EFI_HOB_TYPE_END_OF_HOB_LIST) break;
    if (Header->HobType == EFI_HOB_TYPE_RESOURCE_DESCRIPTOR) {
      CONST EFI_HOB_RESOURCE_DESCRIPTOR *R = (CONST VOID *)Header;
      if (Size < sizeof (*R) || R->ResourceLength > MAX_UINT64 - R->PhysicalStart)
        Fail ("FAIL resource HOB range\n");
      UINT64 End = R->PhysicalStart + R->ResourceLength;
      if (R->PhysicalStart < Page + EFI_PAGE_SIZE && Page < End) {
        if (Page < R->PhysicalStart || Page + EFI_PAGE_SIZE > End ||
            R->ResourceType != EFI_RESOURCE_SYSTEM_MEMORY ||
            !(R->ResourceAttribute & EFI_RESOURCE_ATTRIBUTE_WRITE_BACK_CACHEABLE))
          Fail ("FAIL page not backed by a cacheable SystemMemory resource HOB\n");
        SystemResources++;
      }
    } else if (Header->HobType == EFI_HOB_TYPE_MEMORY_ALLOCATION) {
      CONST EFI_HOB_MEMORY_ALLOCATION *Hob = (CONST VOID *)Header;
      if (Size < sizeof (*Hob)) Fail ("FAIL allocation HOB length\n");
      CONST EFI_HOB_MEMORY_ALLOCATION_HEADER *A = &Hob->AllocDescriptor;
      if (A->MemoryLength > MAX_UINT64 - A->MemoryBaseAddress) Fail ("FAIL allocation HOB range\n");
      if (A->MemoryLength && A->MemoryBaseAddress < Page + EFI_PAGE_SIZE &&
          Page < A->MemoryBaseAddress + A->MemoryLength && A->MemoryType != EfiConventionalMemory)
        Fail ("FAIL conflicting allocation HOB\n");
    }
    Cursor += Size;
  }
  if (SystemResources != 1) Fail ("FAIL ambiguous or absent SystemMemory HOB\n");
}

STATIC VOID CheckGcd (EFI_DXE_SERVICES *Dxe, UINT64 Page)
{
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR Gcd;
  if (EFI_ERROR (Dxe->GetMemorySpaceDescriptor (Page, &Gcd)) ||
      Gcd.GcdMemoryType != EfiGcdMemoryTypeSystemMemory || Gcd.BaseAddress > Page ||
      Gcd.Length > MAX_UINT64 - Gcd.BaseAddress || Gcd.BaseAddress + Gcd.Length < Page + EFI_PAGE_SIZE ||
      !(Gcd.Capabilities & EFI_MEMORY_WB))
    Fail ("FAIL GCD system memory or WB capability\n");
}

STATIC VOID CheckTranslation (UINT64 Page)
{
  UINT64 Level, Par;
  asm volatile ("mrs %0, CurrentEL" : "=r"(Level));
  if (Level == 4) {
    asm volatile ("at s1e1w, %0" :: "r"(Page) : "memory");
  } else if (Level == 8) {
    asm volatile ("at s1e2w, %0" :: "r"(Page) : "memory");
  } else {
    Fail ("FAIL unexpected translation regime\n");
  }
  asm volatile ("isb\n mrs %0, par_el1" : "=r"(Par) :: "memory");
  // Check the PA and the normal inner/outer write-back attribute of this VM.
  if ((Par & 1) || (Par & 0x000ffffffffff000ULL) != Page || (Par >> 56) != 0xff)
    Fail ("FAIL writable identity translation or cache attribute\n");
}

STATIC UINT64 ClaimPage (EFI_BOOT_SERVICES *Boot, BOOLEAN High)
{
  CONST UINT64 Boundary = 0x100000000ULL;
  for (UINTN I = 0; I < mBytes; I += mStride) {
    CONST EFI_MEMORY_DESCRIPTOR *D = Descriptor (I);
    if (D->Type != EfiConventionalMemory || !(D->Attribute & EFI_MEMORY_WB)) continue;
    UINT64 End = MapEnd (D);
    if (!High) End = MIN (End, Boundary);
    if (End <= D->PhysicalStart) continue;
    UINT64 Page = End - EFI_PAGE_SIZE;
    if (High && Page < Boundary) continue;
    EFI_PHYSICAL_ADDRESS Address = Page;
    if (!EFI_ERROR (Boot->AllocatePages (AllocateAddress, EfiLoaderData, 1, &Address))) {
      if (Address != Page) Fail ("FAIL AllocateAddress changed target\n");
      return Page;
    }
  }
  Fail ("FAIL no conventional page in requested range\n");
  return 0;
}

VOID CheckRam (EFI_SYSTEM_TABLE *St)
{
  EFI_BOOT_SERVICES *Boot = St->BootServices;
  EFI_DXE_SERVICES *Dxe = ConfigTable (St, &mDxeGuid);
  CONST EFI_HOB_GENERIC_HEADER *Hobs = ConfigTable (St, &mHobGuid);
  if (!Dxe || !Hobs) Fail ("FAIL missing DXE services or HOB list\n");
  UINT64 Pages[2];
  for (UINTN I = 0; I < ARRAY_SIZE (Pages); I++) {
    RefreshMap (Boot);
    Pages[I] = ClaimPage (Boot, I == 1);
  }
  RefreshMap (Boot);
  UINT64 HobLimit = MapEnd (FindAddress ((UINTN)Hobs));
  for (UINTN I = 0; I < ARRAY_SIZE (Pages); I++) {
    UINT64 Page = Pages[I];
    CheckHobs (Hobs, HobLimit, Page);
    CheckGcd (Dxe, Page);
    CONST EFI_MEMORY_DESCRIPTOR *D = FindAddress (Page);
    if (D->Type != EfiLoaderData || !(D->Attribute & EFI_MEMORY_WB)) Fail ("FAIL claimed page type\n");
    CheckTranslation (Page);
    volatile UINT64 *Words = (VOID *)(UINTN)Page;
    for (UINTN J = 0; J < EFI_PAGE_SIZE / sizeof (*Words); J++) Words[J] = Page ^ J;
  }
  // Both pages hold different address-dependent patterns at the same time.
  for (UINTN I = 0; I < ARRAY_SIZE (Pages); I++) {
    volatile UINT64 *Words = (VOID *)(UINTN)Pages[I];
    for (UINTN J = 0; J < EFI_PAGE_SIZE / sizeof (*Words); J++)
      if (Words[J] != (Pages[I] ^ J)) Fail ("FAIL low/high RAM readback\n");
  }
  for (UINTN I = 0; I < ARRAY_SIZE (Pages); I++)
    if (EFI_ERROR (Boot->FreePages (Pages[I], 1))) Fail ("FAIL release test page\n");
  RefreshMap (Boot);
  for (UINTN I = 0; I < ARRAY_SIZE (Pages); I++)
    if (FindAddress (Pages[I])->Type != EfiConventionalMemory) Fail ("FAIL released page type\n");
  Report ("PASS low and high RAM: HOB, GCD, UEFI map, WB translation, two patterns, release\n");
}
