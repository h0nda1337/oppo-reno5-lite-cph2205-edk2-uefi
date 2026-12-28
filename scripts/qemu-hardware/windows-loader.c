/* SPDX-License-Identifier: BSD-2-Clause */
/* QEMU-only fixture. Verify the selected system volume, a second partition,
 * reads across page boundaries and shutdown of the physical SD path. */
#include <Uefi.h>
#include <Protocol/BlockIo.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/OppoSdStatus.h>

STATIC EFI_GUID LoadedGuid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
STATIC EFI_GUID BlockGuid = EFI_BLOCK_IO_PROTOCOL_GUID;
STATIC EFI_GUID SdGuid = {0x086991fb, 0x7c98, 0x4a86, {0x9f, 0x39, 0xcd, 0x9c, 0xf7, 0x5a, 0xcf, 0x35}};
STATIC UINT8 Tail[393 * 512];
STATIC EFI_MEMORY_DESCRIPTOR Map[4096];

EFI_STATUS EFIAPI FixtureMain (EFI_HANDLE Image, EFI_SYSTEM_TABLE *St)
{
  EFI_BOOT_SERVICES *Boot = St->BootServices;
  EFI_LOADED_IMAGE_PROTOCOL *App = NULL;
  EFI_BLOCK_IO_PROTOCOL *Esp = NULL, *Ntfs = NULL, *Disk = NULL;
  OPPO_SD_STATUS *Sd = NULL;
  if (Boot->HandleProtocol (Image, &LoadedGuid, (VOID **)&App) || !App || App->LoadOptionsSize ||
      Boot->HandleProtocol (App->DeviceHandle, &BlockGuid, (VOID **)&Esp) || !Esp ||
      !Esp->Media->LogicalPartition || !Esp->Media->ReadOnly || Esp->Media->LastBlock != 524287 ||
      Boot->LocateProtocol (&SdGuid, NULL, (VOID **)&Sd) || !Sd || Sd->Publish ||
      !Sd->Burst || !Sd->Counts.RxVerified || Sd->ClockHz != 48000000)
    return EFI_UNSUPPORTED;

  EFI_HANDLE *Handles = NULL;
  UINTN Count = 0;
  if (Boot->LocateHandleBuffer (ByProtocol, &BlockGuid, NULL, &Count, &Handles)) return EFI_NOT_FOUND;
  for (UINTN I = 0; I < Count; ++I) {
    EFI_BLOCK_IO_PROTOCOL *Io;
    if (Boot->HandleProtocol (Handles[I], &BlockGuid, (VOID **)&Io) || !Io ||
        !Io->Media->ReadOnly || Io->Media->BlockSize != 512) return EFI_UNSUPPORTED;
    if (!Io->Media->LogicalPartition && Io->Media->LastBlock == 138412031) Disk = Io;
    if (Io->Media->LogicalPartition && Io->Media->LastBlock == 138409983 - 559104) Ntfs = Io;
  }
  Boot->FreePool (Handles);
  if (!Disk || !Ntfs || Disk->WriteBlocks (Disk, Disk->Media->MediaId, 0, 512, Tail) != EFI_WRITE_PROTECTED ||
      Disk->ReadBlocks (Disk, Disk->Media->MediaId, 138412031, 1024, Tail) != EFI_INVALID_PARAMETER)
    return EFI_UNSUPPORTED;
  UINT32 Before = Sd->Counts.RxDone;
  for (UINT32 Pass = 0; Pass < 2; ++Pass) {
    EFI_LBA Lba = 127 + (Pass == 0 ? 0 : 134217728 - 559104);
    if (Ntfs->ReadBlocks (Ntfs, Ntfs->Media->MediaId, Lba, sizeof (Tail), Tail))
      return EFI_DEVICE_ERROR;
    for (UINTN I = 0; I < sizeof (Tail); ++I)
      if (Tail[I] != (UINT8)(I * 11 + 46)) return EFI_COMPROMISED_DATA;
  }
  if (Sd->Counts.RxDone <= Before || Sd->Counts.RxDone != Sd->Counts.RxGuards || Sd->Counts.RxHeld)
    return EFI_DEVICE_ERROR;

  UINTN Key, Stride, Bytes = sizeof (Map);
  UINT32 Version;
  if (Boot->GetMemoryMap (&Bytes, Map, &Key, &Stride, &Version) ||
      Boot->ExitBootServices (Image, Key)) return EFI_ABORTED;
  if (Sd->Publish == EFI_NOT_READY) St->RuntimeServices->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
  for (;;) __asm__ volatile ("wfe");
}
