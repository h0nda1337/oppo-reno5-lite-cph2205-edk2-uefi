/** @file
  QEMU virt only. Added to an isolated BDS translation unit by build_ram_virt.py.
  Observe boot memory without allocating from the map under observation.
  SPDX-License-Identifier: BSD-2-Clause
**/
#if !defined (OPPO_LINUX_EDGE_LAB) || !defined (OPPO_VIRT_REPLAY)
#error This code is only for the disposable virtual RAM replay
#endif
#include <PiDxe.h>
#include <Guid/DxeServices.h>
#include <Guid/MemoryAllocationHob.h>
#include <Library/BaseMemoryLib.h>
#include <Library/OppoAcpiInstallLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/SimpleFileSystem.h>

UINT64 OppoRamReadPar (UINT64 Page);
VOID VirtDump (UINTN StageNo);

STATIC VOID VirtUart (CONST CHAR8 *S)
{
  while (*S) *(volatile UINT32 *)(UINTN)0x09000000 = (UINT8)*S++;
}

STATIC VOID VirtRecord (CHAR8 Label, UINT32 Type, UINT64 Start, UINT64 Length, UINT64 Attributes)
{
  CHAR8 Text[112];
  AsciiSPrint (Text, sizeof Text, "%c %u %Lx %Lx %Lx\n", Label, Type, Start, Length, Attributes);
  VirtUart (Text);
}

STATIC VOID VirtSpaces (VOID)
{
  CONST UINT64 First = 0x40000000ULL, Last = 0x1c0000000ULL;
  EFI_GUID DxeGuid = DXE_SERVICES_TABLE_GUID;
  EFI_DXE_SERVICES *Dxe = NULL;
  for (UINTN I = 0; I < gST->NumberOfTableEntries; ++I) {
    EFI_CONFIGURATION_TABLE *Table = &gST->ConfigurationTable[I];
    if (CompareGuid (&Table->VendorGuid, &DxeGuid)) Dxe = Table->VendorTable;
  }
  if (Dxe == NULL) { VirtUart ("FAIL NO DXE\n"); return; }
  EFI_GUID Module = EFI_HOB_MEMORY_ALLOC_MODULE_GUID;
  EFI_PEI_HOB_POINTERS Hob;
  Hob.Raw = GetHobList ();
  for (UINTN I = 0; I < 4096 && !END_OF_HOB_LIST (Hob); ++I) {
    if (Hob.Header->HobType == EFI_HOB_TYPE_RESOURCE_DESCRIPTOR) {
      EFI_HOB_RESOURCE_DESCRIPTOR *R = Hob.ResourceDescriptor;
      VirtRecord ('H', R->ResourceType, R->PhysicalStart, R->ResourceLength, R->ResourceAttribute);
    } else if (Hob.Header->HobType == EFI_HOB_TYPE_MEMORY_ALLOCATION) {
      EFI_HOB_MEMORY_ALLOCATION_HEADER *A = &Hob.MemoryAllocation->AllocDescriptor;
      BOOLEAN IsModule = CompareGuid (&A->Name, &Module);
      if (IsModule && Hob.Header->HobLength != sizeof (EFI_HOB_MEMORY_ALLOCATION_MODULE)) {
        VirtUart ("FAIL MODULE HOB\n");
        return;
      }
      VirtRecord ('A', A->MemoryType, A->MemoryBaseAddress, A->MemoryLength, IsModule);
    }
    Hob.Raw = GET_NEXT_HOB (Hob);
  }
  if (!END_OF_HOB_LIST (Hob)) { VirtUart ("FAIL HOB LIMIT\n"); return; }
  for (UINT64 Cursor = First; Cursor < Last; ) {
    EFI_GCD_MEMORY_SPACE_DESCRIPTOR D;
    if (EFI_ERROR (Dxe->GetMemorySpaceDescriptor (Cursor, &D)) || D.BaseAddress > Cursor ||
        D.Length > MAX_UINT64 - D.BaseAddress || D.BaseAddress + D.Length <= Cursor) {
      VirtUart ("FAIL GCD\n");
      return;
    }
    UINT64 Next = MIN (D.BaseAddress + D.Length, Last);
    VirtRecord ('G', D.GcdMemoryType, Cursor, Next - Cursor, D.Capabilities);
    Cursor = Next;
  }
  // Query translations only, never load from the address. Emit maximal
  // runs with the same attribute byte. 256 denotes a translation fault.
  UINT64 Base = First;
  UINT32 Prev = 0;
  for (UINT64 Page = First; Page < Last; Page += EFI_PAGE_SIZE) {
    UINT64 Par = OppoRamReadPar (Page);
    UINT32 Kind = (UINT32)(Par >> 56);
    if (Par & 1) {
      UINT32 Reason = (UINT32)((Par >> 1) & 63);
      if (Reason < 4 || Reason > 7) { VirtUart ("FAIL AT STATUS\n"); return; }
      Kind = 256;
    } else if ((Par & 0x000ffffffffff000ULL) != Page) {
      VirtUart ("FAIL IDENTITY\n");
      return;
    }
    if (Page != First && Kind != Prev) {
      VirtRecord ('M', Prev, Base, Page - Base, 0);
      Base = Page;
    }
    Prev = Kind;
  }
  VirtRecord ('M', Prev, Base, Last - Base, 0);
}

VOID VirtDump (UINTN StageNo)
{
  STATIC UINT64 Map[4096];
  UINTN Length = sizeof Map, Key, Stride;
  UINT32 Version;
  CHAR8 Text[80];
  EFI_STATUS Rc = gBS->GetMemoryMap (&Length, (VOID *)Map, &Key, &Stride, &Version);
  AsciiSPrint (Text, sizeof Text, "BEGIN %u %r\n", (UINT32)StageNo, Rc);
  VirtUart (Text);
  if (EFI_ERROR (Rc) || Version != EFI_MEMORY_DESCRIPTOR_VERSION ||
      Stride < sizeof (EFI_MEMORY_DESCRIPTOR) || Length > sizeof Map || (Length % Stride)) {
    VirtUart ("FAIL EFI MAP\n");
    return;
  }
  for (UINTN I = 0; I < Length; I += Stride) {
    EFI_MEMORY_DESCRIPTOR *D = (VOID *)((UINT8 *)Map + I);
    VirtRecord ('E', D->Type, D->PhysicalStart, D->NumberOfPages, D->Attribute);
  }
  if (StageNo == 2) VirtSpaces ();
  VirtUart ("END\n");
}

STATIC EFI_STATUS ArmVirtAcpi (VOID)
{
  OPPO_ACPI_PROFILE P = {0};
  OPPO_ACPI_INSTALL_REPORT R;
  for (UINTN I = 0; I < 8; ++I) {
    P.Cpu[I].Mpidr = I;
    P.Cpu[I].RedistributorBase = 0x080a0000 + I * 0x20000;
  }
  return OppoInstallAcpi (&P, &R);
}

// This synthetic medium exists only in TCG. The firmware receives an ordinary
// read-only FAT filesystem. No host disk or physical storage controller is used.

#define VDISK_BASE  0x110000000ULL
#define VDISK_BYTES SIZE_64MB
#define VDISK_SECTORS (VDISK_BYTES / 512)
STATIC EFI_BLOCK_IO_MEDIA mVirtMedia = {
  .MediaId = 1, .MediaPresent = TRUE, .ReadOnly = TRUE, .BlockSize = 512,
  .IoAlign = 1, .LastBlock = VDISK_SECTORS - 1
};

STATIC EFI_STATUS EFIAPI VirtReset (EFI_BLOCK_IO_PROTOCOL *This, BOOLEAN Extended)
{
  (VOID)This; (VOID)Extended;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI VirtRead (
  EFI_BLOCK_IO_PROTOCOL *This, UINT32 Id, EFI_LBA Lba, UINTN Length, VOID *Data
  )
{
  if (This == NULL || This->Media != &mVirtMedia || Id != 1) return EFI_MEDIA_CHANGED;
  if (Length % 512) return EFI_BAD_BUFFER_SIZE;
  if (Lba >= VDISK_SECTORS || Length / 512 > VDISK_SECTORS - Lba || Data == NULL)
    return EFI_INVALID_PARAMETER;
  if (Length != 0) CopyMem (Data, (CONST VOID *)(UINTN)(VDISK_BASE + 512 * Lba), Length);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI VirtWrite (
  EFI_BLOCK_IO_PROTOCOL *This, UINT32 Id, EFI_LBA Lba, UINTN Length, VOID *Data
  )
{
  (VOID)This; (VOID)Id; (VOID)Lba; (VOID)Length; (VOID)Data;
  return EFI_WRITE_PROTECTED;
}

STATIC EFI_STATUS EFIAPI VirtFlush (EFI_BLOCK_IO_PROTOCOL *This)
{
  (VOID)This;
  return EFI_SUCCESS;
}

STATIC EFI_BLOCK_IO_PROTOCOL mVirtIo = {
  EFI_BLOCK_IO_PROTOCOL_REVISION, &mVirtMedia, VirtReset, VirtRead, VirtWrite, VirtFlush
};
STATIC struct {
  VENDOR_DEVICE_PATH Vendor;
  EFI_DEVICE_PATH_PROTOCOL End;
} mVirtPath = {
  {{HARDWARE_DEVICE_PATH, HW_VENDOR_DP, {sizeof (VENDOR_DEVICE_PATH), 0}},
   {0x867e541e,0xba5d,0x45bc,{0x9a,0x0e,0x04,0x21,0x0b,0x03,0xae,0x59}}},
  {END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, {END_DEVICE_PATH_LENGTH,0}}
};

VOID VirtBootFromFat (EFI_HANDLE Parent, EFI_HANDLE Medium);

STATIC EFI_STATUS VirtMountAndBoot (EFI_HANDLE Parent)
{
  EFI_PHYSICAL_ADDRESS At = VDISK_BASE;
  EFI_GUID IoGuid = EFI_BLOCK_IO_PROTOCOL_GUID;
  EFI_HANDLE H = NULL;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
  EFI_STATUS S = gBS->AllocatePages (AllocateAddress, EfiLoaderData, EFI_SIZE_TO_PAGES (VDISK_BYTES), &At);
  if (EFI_ERROR (S)) return S;
  if (At != VDISK_BASE) return EFI_DEVICE_ERROR;
  S = gBS->InstallMultipleProtocolInterfaces (&H, &IoGuid, &mVirtIo, &gEfiDevicePathProtocolGuid, &mVirtPath, NULL);
  if (EFI_ERROR (S)) return S;
  S = gBS->ConnectController (H, NULL, NULL, TRUE);
  if (EFI_ERROR (S)) return S;
  S = gBS->HandleProtocol (H, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
  if (EFI_ERROR (S) || Fs == NULL) return EFI_NOT_FOUND;
  VirtUart ("VIRTUAL FAT READY\n");
  VirtBootFromFat (Parent, H);
  return EFI_ABORTED;
}

STATIC VOID VirtRun (EFI_HANDLE Parent)
{
  CHAR8 Text[80];
  EFI_STATUS Status = ArmVirtAcpi ();
#ifdef OPPO_LINUX_AUDIT_LAB
  UINT64 At;
  if (Status == EFI_SUCCESS && OppoAuditStage (gST, 3, &At)) Status = EFI_ABORTED;
#endif
  AsciiSPrint (Text, sizeof Text, "ACPI %r\n", Status);
  VirtUart (Text);
  VirtDump (3);
  if (Status == EFI_SUCCESS) {
    Status = VirtMountAndBoot (Parent);
    AsciiSPrint (Text, sizeof Text, "BOOT RETURNED %r\n", Status);
    VirtUart (Text);
  }
  gRT->ResetSystem (EfiResetCold, EFI_ABORTED, 0, NULL);
  for (;;) { }
}
