/* SPDX-License-Identifier: BSD-2-Clause */
/* PCI and DMA binding for the QEMU UFS model only. */
#include <Library/OppoUfsReadLib.h>
#include <Library/BaseMemoryLib.h>
#include <Protocol/PciIo.h>
#include <Protocol/DiskIo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/DevicePath.h>

extern VOID Fail (CONST CHAR8 *);
extern VOID Report (CONST CHAR8 *);
static EFI_BOOT_SERVICES *Boot;
static EFI_GUID PciGuid = EFI_PCI_IO_PROTOCOL_GUID;
static EFI_GUID BlockGuid = EFI_BLOCK_IO_PROTOCOL_GUID;
static EFI_GUID DiskGuid = EFI_DISK_IO_PROTOCOL_GUID;
static EFI_GUID FsGuid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
static EFI_GUID PathGuid = EFI_DEVICE_PATH_PROTOCOL_GUID;
static OPPO_UFS_HOST Host;
static OPPO_UFS_LU Units[2];
static UINT8 Sector[4096];

VOID *EFIAPI ZeroMem (VOID *Dst, UINTN N)
{
  Boot->SetMem (Dst, N, 0);
  return Dst;
}
VOID *EFIAPI CopyMem (VOID *Dst, CONST VOID *Src, UINTN N)
{
  Boot->CopyMem (Dst, (VOID *)Src, N);
  return Dst;
}
VOID EFIAPI MemoryFence (VOID) { asm volatile ("dsb sy" ::: "memory"); }
static EFI_STATUS ReadReg (VOID *Context, UINT32 Offset, UINT32 *Value)
{
  EFI_PCI_IO_PROTOCOL *P = Context;
  return P->Mem.Read (P, EfiPciIoWidthUint32, 0, Offset, 1, Value);
}
static EFI_STATUS WriteReg (VOID *Context, UINT32 Offset, UINT32 Value)
{
  EFI_PCI_IO_PROTOCOL *P = Context;
  return P->Mem.Write (P, EfiPciIoWidthUint32, 0, Offset, 1, &Value);
}
static VOID Delay (UINTN Us) { Boot->Stall (Us); }

static EFI_DEVICE_PATH_PROTOCOL *AppendPath (EFI_DEVICE_PATH_PROTOCOL *Parent,
                                              CONST VOID *Node, UINTN NodeBytes)
{
  EFI_DEVICE_PATH_PROTOCOL *End = Parent;
  UINTN Prefix = 0;
  while (End->Type != END_DEVICE_PATH_TYPE) {
    UINTN Size = End->Length[0] + (End->Length[1] << 8);
    if (Size < 4 || Prefix + Size > 1024) Fail ("FAIL parent device path\n");
    Prefix += Size;
    End = (VOID *)((UINT8 *)Parent + Prefix);
  }
  UINT8 *Result;
  if (EFI_ERROR (Boot->AllocatePool (EfiBootServicesData, Prefix + NodeBytes + 4, (VOID **)&Result)))
    Fail ("FAIL allocate path\n");
  CopyMem (Result, Parent, Prefix);
  CopyMem (Result + Prefix, Node, NodeBytes);
  CopyMem (Result + Prefix + NodeBytes, End, 4);
  return (VOID *)Result;
}

static VOID CheckFile (EFI_HANDLE Image)
{
  EFI_HANDLE *Handles;
  UINTN N;
  if (EFI_ERROR (Boot->LocateHandleBuffer (ByProtocol, &FsGuid, NULL, &N, &Handles)))
    Fail ("FAIL filesystem handles\n");
  BOOLEAN Started = FALSE;
  for (UINTN I = 0; I < N; I++) {
    EFI_DEVICE_PATH_PROTOCOL *Path;
    if (EFI_ERROR (Boot->HandleProtocol (Handles[I], &PathGuid, (VOID **)&Path))) continue;
    EFI_DEVICE_PATH_PROTOCOL *Node = Path;
    BOOLEAN Ufs = FALSE, Gpt = FALSE;
    for (UINTN J = 0; J < 64 && Node->Type != END_DEVICE_PATH_TYPE; J++) {
      UINTN Size = Node->Length[0] + (Node->Length[1] << 8);
      if (Size < 4) Fail ("FAIL child path length\n");
      if (Node->Type == MESSAGING_DEVICE_PATH && Node->SubType == MSG_UFS_DP) Ufs = TRUE;
      if (Node->Type == MEDIA_DEVICE_PATH && Node->SubType == MEDIA_HARDDRIVE_DP &&
          Size == sizeof (HARDDRIVE_DEVICE_PATH))
        Gpt = ((HARDDRIVE_DEVICE_PATH *)Node)->MBRType == MBR_TYPE_EFI_PARTITION_TABLE_HEADER;
      Node = (VOID *)((UINT8 *)Node + Size);
    }
    if (!Ufs || !Gpt) continue;
    struct { EFI_DEVICE_PATH_PROTOCOL Header; CHAR16 Name[10]; } File =
      {{MEDIA_DEVICE_PATH, MEDIA_FILEPATH_DP, {24, 0}}, L"\\TEST.EFI"};
    EFI_DEVICE_PATH_PROTOCOL *Full = AppendPath (Path, &File, sizeof (File));
    EFI_HANDLE Child;
    if (EFI_ERROR (Boot->LoadImage (FALSE, Image, Full, NULL, 0, &Child)) ||
        EFI_ERROR (Boot->StartImage (Child, NULL, NULL))) Fail ("FAIL UFS child EFI\n");
    Boot->FreePool (Full);
    Started = TRUE;
  }
  Boot->FreePool (Handles);
  if (!Started) Fail ("FAIL UFS GPT FAT filesystem\n");
}

VOID CheckUfs (EFI_HANDLE Image, EFI_BOOT_SERVICES *Services)
{
  Boot = Services;
  EFI_HANDLE *Handles, Controller = NULL;
  EFI_PCI_IO_PROTOCOL *P = NULL;
  UINTN N;
  if (EFI_ERROR (Boot->LocateHandleBuffer (ByProtocol, &PciGuid, NULL, &N, &Handles)))
    Fail ("FAIL PCI enumeration\n");
  for (UINTN I = 0; I < N; I++) {
    UINT32 Class;
    if (!EFI_ERROR (Boot->HandleProtocol (Handles[I], &PciGuid, (VOID **)&P)) &&
        !EFI_ERROR (P->Pci.Read (P, EfiPciIoWidthUint32, 8, 1, &Class)) &&
        (Class >> 16) == 0x0109) { Controller = Handles[I]; break; }
  }
  Boot->FreePool (Handles);
  if (!Controller) Fail ("FAIL UFS controller missing\n");
  EFI_DEVICE_PATH_PROTOCOL *Parent;
  if (EFI_ERROR (Boot->HandleProtocol (Controller, &PathGuid, (VOID **)&Parent)) ||
      EFI_ERROR (P->Attributes (P, EfiPciIoAttributeOperationEnable,
                   EFI_PCI_IO_ATTRIBUTE_MEMORY | EFI_PCI_IO_ATTRIBUTE_BUS_MASTER, NULL)))
    Fail ("FAIL PCI enable\n");
  Host.Context = P; Host.Read32 = ReadReg; Host.Write32 = WriteReg; Host.DelayUs = Delay;
  VOID *Mapping;
  UINTN Bytes = 3 * EFI_PAGE_SIZE;
  if (EFI_ERROR (P->AllocateBuffer (P, AllocateAnyPages, EfiBootServicesData, 3, (VOID **)&Host.Common, 0)) ||
      EFI_ERROR (P->Map (P, EfiPciIoOperationBusMasterCommonBuffer, Host.Common, &Bytes, &Host.Bus, &Mapping)) ||
      Bytes != 3 * EFI_PAGE_SIZE) Fail ("FAIL PCI DMA mapping\n");
  if (EFI_ERROR (OppoUfsStart (&Host))) Fail ("FAIL UFS link or queue setup\n");
  UINT8 Mask;
  if (EFI_ERROR (OppoUfsListLus (&Host, &Mask)) || Mask != 3) Fail ("FAIL UFS REPORT LUNS\n");
  for (UINT8 I = 0; I < ARRAY_SIZE (Units); I++) {
    EFI_STATUS S = OppoUfsOpenLu (&Host, I, &Units[I]);
    if (EFI_ERROR (S)) {
      CHAR8 Hex[3] = {0};
      CONST CHAR8 Digits[] = "0123456789abcdef";
      Report ("UFS response ");
      for (UINTN J = 0; J < 52; J++) {
        UINT8 Byte = Host.Common[4096 + 128 + J];
        Hex[0] = Digits[Byte >> 4]; Hex[1] = Digits[Byte & 15]; Report (Hex);
      }
      Fail ("\nFAIL UFS LU capacity\n");
    }
    OPPO_UFS_LU *U = &Units[I];
    UFS_DEVICE_PATH Node = {{MESSAGING_DEVICE_PATH, MSG_UFS_DP, {sizeof (Node), 0}}, 0, I};
    EFI_DEVICE_PATH_PROTOCOL *Path = AppendPath (Parent, &Node, sizeof (Node));
    EFI_HANDLE Handle = NULL;
    if (EFI_ERROR (Boot->InstallMultipleProtocolInterfaces (&Handle, &BlockGuid, &U->Block,
                                                            &PathGuid, Path, NULL)) ||
        EFI_ERROR (Boot->ConnectController (Handle, NULL, NULL, TRUE))) Fail ("FAIL bind UFS DiskIo\n");
    EFI_DISK_IO_PROTOCOL *Disk;
    if (EFI_ERROR (Boot->HandleProtocol (Handle, &DiskGuid, (VOID **)&Disk)) ||
        EFI_ERROR (Disk->ReadDisk (Disk, 1, 0, 512, Sector)) ||
        Disk->WriteDisk (Disk, 1, 0, 512, Sector) != EFI_WRITE_PROTECTED)
      Fail ("FAIL read-only UFS DiskIo\n");
    if ((I == 0 && (Sector[510] != 0x55 || Sector[511] != 0xaa)) ||
        (I == 1 && Sector[0] != 0xa5)) Fail ("FAIL LU identity\n");
  }
  CheckFile (Image);
  if (EFI_ERROR (OppoUfsStop (&Host)) || EFI_ERROR (P->Unmap (P, Mapping)) ||
      EFI_ERROR (P->FreeBuffer (P, 3, Host.Common))) Fail ("FAIL stop/unmap UFS\n");
  Report ("PASS UFS two LUs, read-only BlockIo/DiskIo, EFI child from GPT FAT\n");
}
