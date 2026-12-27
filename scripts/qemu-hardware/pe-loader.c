/* SPDX-License-Identifier: BSD-2-Clause */
/* Disposable QEMU application. Exercise filesystem reads after StartImage
 * and the final SD shutdown at ExitBootServices without any Windows code. */
#include <Uefi.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/OppoSdStatus.h>

STATIC EFI_GUID LoadedGuid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
STATIC EFI_GUID FileGuid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
STATIC EFI_GUID SdGuid = {0x086991fb, 0x7c98, 0x4a86, {0x9f, 0x39, 0xcd, 0x9c, 0xf7, 0x5a, 0xcf, 0x35}};
STATIC UINT8 Tail[393 * 512];
STATIC EFI_MEMORY_DESCRIPTOR Map[4096];

EFI_STATUS EFIAPI FixtureMain (EFI_HANDLE Image, EFI_SYSTEM_TABLE *St)
{
  EFI_BOOT_SERVICES *Boot = St->BootServices;
  EFI_LOADED_IMAGE_PROTOCOL *App = NULL;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
  EFI_FILE_PROTOCOL *Root = NULL, *File = NULL;
  OPPO_SD_STATUS *Sd = NULL;
  if (Boot->HandleProtocol (Image, &LoadedGuid, (VOID **)&App) || !App || App->LoadOptionsSize ||
      Boot->HandleProtocol (App->DeviceHandle, &FileGuid, (VOID **)&Fs) || !Fs ||
      Boot->LocateProtocol (&SdGuid, NULL, (VOID **)&Sd) || !Sd || Sd->Publish ||
      !Sd->Burst || !Sd->Counts.RxVerified || Sd->ClockHz != 48000000)
    return EFI_UNSUPPORTED;

  UINT32 Before = Sd->Counts.RxDone;
  UINTN Bytes = sizeof (Tail);
  if (Fs->OpenVolume (Fs, &Root) || Root->Open (Root, &File, L"\\sources\\boot.wim", EFI_FILE_MODE_READ, 0) ||
      File->SetPosition (File, SIZE_16MB) || File->Read (File, &Bytes, Tail) ||
      File->Close (File) || Root->Close (Root) || Bytes != sizeof (Tail) ||
      Sd->Counts.RxDone <= Before || Sd->Counts.RxDone != Sd->Counts.RxGuards || Sd->Counts.RxHeld)
    return EFI_DEVICE_ERROR;
  for (UINTN I = 0; I < Bytes; ++I)
    if (Tail[I] != (UINT8)(I * 11 + 43)) return EFI_COMPROMISED_DATA;

  UINTN Key, Stride;
  UINT32 Version;
  Bytes = sizeof (Map);
  if (Boot->GetMemoryMap (&Bytes, Map, &Key, &Stride, &Version) ||
      Boot->ExitBootServices (Image, Key)) return EFI_ABORTED;
  // The disposable OS owns reclaimed pages now. Check the event's result
  // before reusing any page. Never invoke a boot service after exit.
  if (Sd->Publish == EFI_NOT_READY) St->RuntimeServices->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
  for (;;) __asm__ volatile ("wfe");
}
