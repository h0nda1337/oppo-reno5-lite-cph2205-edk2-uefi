/* SPDX-License-Identifier: BSD-2-Clause */
// Private to the desktop boot path in SdRead.c. Expose a separate, read-only
// GPT until ExitBootServices. No device, file or DMA callbacks after exit.
#include "WindowsDisk.h"

STATIC struct {
  W11_DISK                Disk;
  EFI_BLOCK_IO_MEDIA      Media;
  EFI_BLOCK_IO_PROTOCOL   Io;
  EFI_EVENT               Exit;
  EFI_HANDLE              Handle;
  EFI_HANDLE              Esp;
  struct {
    VENDOR_DEVICE_PATH       Node;
    EFI_DEVICE_PATH_PROTOCOL End;
  } Path;
} mDesktop;

STATIC EFI_GUID mDesktopGuid = {
  0x1c779bac, 0xd9fa, 0x478c, { 0x8c, 0xda, 0x05, 0x3e, 0x91, 0x85, 0x74, 0xd6 }
};

STATIC VOID EFIAPI DesktopExit (EFI_EVENT Event, VOID *Context)
{
  (VOID)Event;
  (VOID)Context;
  mDesktop.Disk.Closed = TRUE;
}

STATIC EFI_STATUS EFIAPI DesktopReset (EFI_BLOCK_IO_PROTOCOL *This, BOOLEAN Extended)
{
  (VOID)Extended;
  if (This != &mDesktop.Io) return EFI_INVALID_PARAMETER;
  return W11Read (&mDesktop.Disk, 0, 0, NULL);
}

STATIC EFI_STATUS EFIAPI DesktopRead (EFI_BLOCK_IO_PROTOCOL *This, UINT32 Media,
                                      EFI_LBA Lba, UINTN Bytes, VOID *Buffer)
{
  if (This != &mDesktop.Io) return EFI_INVALID_PARAMETER;
  if (Media != mDesktop.Media.MediaId) return EFI_MEDIA_CHANGED;
  return W11Read (&mDesktop.Disk, Lba, Bytes, Buffer);
}

STATIC EFI_STATUS EFIAPI DesktopWrite (EFI_BLOCK_IO_PROTOCOL *This, UINT32 Media,
                                       EFI_LBA Lba, UINTN Bytes, VOID *Buffer)
{
  (VOID)Media; (VOID)Lba; (VOID)Bytes; (VOID)Buffer;
  if (This != &mDesktop.Io) return EFI_INVALID_PARAMETER;
  ++mDesktop.Disk.Writes;
  return EFI_WRITE_PROTECTED;
}

STATIC EFI_STATUS EFIAPI DesktopFlush (EFI_BLOCK_IO_PROTOCOL *This)
{
  return DesktopReset (This, FALSE);
}

// Match only a direct GPT child on this virtual disk, never a physical
// fallback, the NTFS data volume or an unrelated filesystem handle.
STATIC BOOLEAN DesktopEsp (EFI_HANDLE Handle)
{
  EFI_DEVICE_PATH_PROTOCOL *Path = DevicePathFromHandle (Handle);
  if (!Path || DevicePathType (Path) != HARDWARE_DEVICE_PATH ||
      DevicePathSubType (Path) != HW_VENDOR_DP || DevicePathNodeLength (Path) != sizeof (VENDOR_DEVICE_PATH) ||
      !CompareGuid (&((VENDOR_DEVICE_PATH *)Path)->Guid, &mDesktopGuid)) return FALSE;
  Path = NextDevicePathNode (Path);
  if (DevicePathType (Path) != MEDIA_DEVICE_PATH || DevicePathSubType (Path) != MEDIA_HARDDRIVE_DP ||
      DevicePathNodeLength (Path) != sizeof (HARDDRIVE_DEVICE_PATH) ||
      !IsDevicePathEnd (NextDevicePathNode (Path))) return FALSE;
  HARDDRIVE_DEVICE_PATH *Hd = (HARDDRIVE_DEVICE_PATH *)Path;
  return Hd->MBRType == MBR_TYPE_EFI_PARTITION_TABLE_HEADER && Hd->SignatureType == SIGNATURE_TYPE_GUID &&
         Hd->PartitionNumber == 1 && Hd->PartitionStart == 2048 && Hd->PartitionSize == 524288;
}

STATIC EFI_STATUS DesktopIndex (EFI_FILE_PROTOCOL *Root, CHAR16 *Path, W11_INDEX **Index)
{
  EFI_FILE_PROTOCOL *File = NULL;
  EFI_STATUS Status = Root->Open (Root, &File, Path, EFI_FILE_MODE_READ, 0);
  if (Status != EFI_SUCCESS || !File) return EFI_NOT_FOUND;
  UINT64 Size = 0;
  UINTN Bytes = W11_INDEX_BYTES;
  Status = File->SetPosition (File, MAX_UINT64);
  if (Status == EFI_SUCCESS) Status = File->GetPosition (File, &Size);
  if (Status == EFI_SUCCESS && Size != W11_INDEX_BYTES) Status = EFI_BAD_BUFFER_SIZE;
  if (Status == EFI_SUCCESS) Status = File->SetPosition (File, 0);
  if (Status == EFI_SUCCESS) {
    *Index = AllocatePool (Bytes);
    Status = *Index ? File->Read (File, &Bytes, *Index) : EFI_OUT_OF_RESOURCES;
    if (Status == EFI_SUCCESS && Bytes != W11_INDEX_BYTES) Status = EFI_BAD_BUFFER_SIZE;
  }
  EFI_STATUS Closed = File->Close (File);
  return Status == EFI_SUCCESS ? Closed : Status;
}

STATIC EFI_STATUS WindowsAttach (EFI_HANDLE CardHandle, EFI_FILE_PROTOCOL *Root, EFI_HANDLE *Target)
{
  EFI_BLOCK_IO_PROTOCOL *Card = NULL;
  W11_INDEX *Index = NULL;
  UINT8 Sector[512];
  *Target = NULL;
  if (mDesktop.Handle) return EFI_ALREADY_STARTED;
  EFI_STATUS Status = gBS->HandleProtocol (CardHandle, &gEfiBlockIoProtocolGuid, (VOID **)&Card);
  if (Status != EFI_SUCCESS || !Card || !Card->Media || !Card->Media->LogicalPartition)
    return EFI_UNSUPPORTED;
  Status = DesktopIndex (Root, L"\\EFI\\OPPO\\W11LAB46\\INDEX.BIN", &Index);
#ifdef OPPO_WINDOWS_PORT_LAB
  W11_INDEX *Base = Index;
  Index = NULL;
  if (Status == EFI_SUCCESS)
#ifdef OPPO_WINDOWS_TOUCH_LAB
    Status = DesktopIndex (Root, L"\\EFI\\OPPO\\W11LAB48\\INDEX.BIN", &Index);
#else
    Status = DesktopIndex (Root, L"\\EFI\\OPPO\\W11LAB47\\INDEX.BIN", &Index);
#endif
  if (Status == EFI_SUCCESS)
    Status = W11PreparePair (&mDesktop.Disk, Card, Base, Index, gBS->CalculateCrc32);
  if (Base) FreePool (Base);
#else
  if (Status == EFI_SUCCESS)
    Status = W11Prepare (&mDesktop.Disk, Card, Index, gBS->CalculateCrc32);
#endif
  DEBUG ((DEBUG_INFO, OPPO_W_TAG " SD FILE MAP %r\n", Status));
  if (Status == EFI_SUCCESS) Status = W11Read (&mDesktop.Disk, 1, 512, Sector);
  if (Status == EFI_SUCCESS && CompareMem (Sector, "EFI PART", 8)) Status = EFI_COMPROMISED_DATA;
  if (Status == EFI_SUCCESS) Status = W11Read (&mDesktop.Disk, W11_FIRST_NTFS, 512, Sector);
  if (Status == EFI_SUCCESS && CompareMem (Sector + 3, "NTFS    ", 8)) Status = EFI_COMPROMISED_DATA;
  if (Status == EFI_SUCCESS) Status = W11Read (&mDesktop.Disk, W11_PAGES * W11_SECTORS - 1, 512, Sector);
  if (Status == EFI_SUCCESS && CompareMem (Sector, "EFI PART", 8)) Status = EFI_COMPROMISED_DATA;
  if (Status == EFI_SUCCESS)
    Status = gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_NOTIFY, DesktopExit, NULL, &mDesktop.Exit);
  if (Status == EFI_SUCCESS) {
    mDesktop.Path.Node.Header.Type = HARDWARE_DEVICE_PATH;
    mDesktop.Path.Node.Header.SubType = HW_VENDOR_DP;
    SetDevicePathNodeLength (&mDesktop.Path.Node.Header, sizeof (VENDOR_DEVICE_PATH));
    mDesktop.Path.Node.Guid = mDesktopGuid;
    SetDevicePathEndNode (&mDesktop.Path.End);
    mDesktop.Media.MediaId = 1;
    mDesktop.Media.MediaPresent = TRUE;
    mDesktop.Media.ReadOnly = TRUE;
    mDesktop.Media.BlockSize = 512;
    mDesktop.Media.IoAlign = 1;
    mDesktop.Media.LastBlock = W11_PAGES * W11_SECTORS - 1;
    mDesktop.Io.Revision = EFI_BLOCK_IO_PROTOCOL_REVISION;
    mDesktop.Io.Media = &mDesktop.Media;
    mDesktop.Io.Reset = DesktopReset;
    mDesktop.Io.ReadBlocks = DesktopRead;
    mDesktop.Io.WriteBlocks = DesktopWrite;
    mDesktop.Io.FlushBlocks = DesktopFlush;
    Status = gBS->InstallMultipleProtocolInterfaces (&mDesktop.Handle,
                 &gEfiDevicePathProtocolGuid, &mDesktop.Path, &gEfiBlockIoProtocolGuid, &mDesktop.Io, NULL);
  }
  if (Status != EFI_SUCCESS) {
    if (mDesktop.Exit) gBS->CloseEvent (mDesktop.Exit);
    W11Free (&mDesktop.Disk);
    if (Index) FreePool (Index);
    return Status;
  }
  // Once published, the backing data must remain live for every consumer.
  Status = gBS->ConnectController (mDesktop.Handle, NULL, NULL, TRUE);
  DEBUG ((DEBUG_INFO, OPPO_W_TAG " GPT NTFS RO %r PAGES %u\n", Status, Index->Stored));
  if (Status != EFI_SUCCESS || mDesktop.Disk.Fault) return EFI_DEVICE_ERROR;
  EFI_HANDLE *Handles = NULL;
  UINTN Count = 0;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (Status != EFI_SUCCESS) return Status;
  for (UINTN I = 0; I < Count; ++I) {
    if (DesktopEsp (Handles[I])) {
      if (mDesktop.Esp) { Status = EFI_COMPROMISED_DATA; break; }
      mDesktop.Esp = Handles[I];
    }
  }
  FreePool (Handles);
  if (Status != EFI_SUCCESS || !mDesktop.Esp) return EFI_NOT_FOUND;
  *Target = mDesktop.Esp;
  return EFI_SUCCESS;
}
