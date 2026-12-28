/** @file
  Original laboratory BDS: connect the native console and start the FV Shell.
  No disk boot or persistent boot-variable policy. First lab runs time out.
  SPDX-License-Identifier: BSD-2-Clause
**/
#include <Uefi.h>
#include <OppoRamPageLab.h>
#ifdef OPPO_LINUX_GRAIN_LAB
#include <OppoGrainLab.h>
#endif
#ifdef OPPO_LINUX_AUDIT_LAB
#include "RamAudit.h"
#endif
#include <Pi/PiHob.h>
#include <Library/HobLib.h>
#include <Library/PrintLib.h>
#include <Pi/PiFirmwareFile.h>
#include <Protocol/Bds.h>
#include "WindowsTag.h"
#include <Protocol/FirmwareVolume2.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimpleTextOut.h>
#include <Protocol/HiiDatabase.h>
#include <Protocol/HiiFont.h>
#include <Protocol/HiiString.h>
#include <Library/DebugLib.h>
#include <Library/TimerLib.h>
#include <Library/ArmLib.h>
#include <Library/PcdLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

STATIC EFI_HANDLE mImage;
VOID OppoSdReadLab (EFI_HANDLE Parent);
VOID OppoAcpiProbeLab (VOID);
EFI_STATUS OppoAcpiPrepareForOs (VOID);
STATIC UINT32 DeadlineSeconds (VOID)
#if defined (OPPO_SD_BURST_LAB) && !defined (OPPO_WINPE_LAB)
{ return 210U; }
#else
{ return FeaturePcdGet (PcdNativeRamSweepLab) ? 300U : FeaturePcdGet (PcdNativeExtraMemoryLab) ? 1800U : 90U; }
#endif

#define OPPO_VENDOR_UNITS 100U
#define OPPO_VENDOR_BYTES (OPPO_VENDOR_UNITS * sizeof (CHAR16))
#ifdef OPPO_LINUX_AUDIT_LAB
STATIC CHAR16 *mPublishedVendor;
#endif

STATIC EFI_STATUS RefreshSystemCrc (VOID)
{
  UINT32 Crc;
  if (gST == NULL || gST->Hdr.Signature != EFI_SYSTEM_TABLE_SIGNATURE ||
      gST->Hdr.HeaderSize != sizeof (*gST) || gBS == NULL || gBS->CalculateCrc32 == NULL)
    return EFI_COMPROMISED_DATA;
  gST->Hdr.CRC32 = 0;
  EFI_STATUS Status = gBS->CalculateCrc32 (gST, sizeof (*gST), &Crc);
  if (Status == EFI_SUCCESS) gST->Hdr.CRC32 = Crc;
  return Status;
}

STATIC EFI_STATUS PublishFirmwareIdentity (VOID)
{
  // This BDS replaces the platform BDS that normally supplies these fields.
  // Linux maps 100 UTF-16 units when reporting the vendor. Keep that whole
  // window owned at runtime, including the terminator and zero padding.
  CHAR16 Name[OPPO_VENDOR_UNITS] = {0};
  CONST VOID *Source = PcdGetPtr (PcdFirmwareVendor);
  UINTN Bytes = PcdGetSize (PcdFirmwareVendor);
  UINT32 Revision = PcdGet32 (PcdFirmwareRevision);
  if (gST == NULL || gST->Hdr.Signature != EFI_SYSTEM_TABLE_SIGNATURE ||
      gST->Hdr.HeaderSize != sizeof (*gST) || gST->FirmwareVendor != NULL ||
      gST->FirmwareRevision != 0 || Revision == 0 || Source == NULL ||
      Bytes < 2 * sizeof (CHAR16) || Bytes > sizeof (Name) || Bytes % sizeof (CHAR16))
    return EFI_COMPROMISED_DATA;
  CopyMem (Name, Source, Bytes);
  if (!Name[0] || Name[Bytes / sizeof (CHAR16) - 1]) return EFI_COMPROMISED_DATA;
  CHAR16 *Vendor = AllocateRuntimeCopyPool (sizeof (Name), Name);
  if (Vendor == NULL) return EFI_OUT_OF_RESOURCES;
  UINT32 Prior = gST->Hdr.CRC32;
  gST->FirmwareVendor = Vendor;
  gST->FirmwareRevision = Revision;
  EFI_STATUS Status = RefreshSystemCrc ();
  if (Status != EFI_SUCCESS) {
    gST->FirmwareVendor = NULL;
    gST->FirmwareRevision = 0;
    gST->Hdr.CRC32 = Prior;
    FreePool (Vendor);
  }
#ifdef OPPO_LINUX_AUDIT_LAB
  else mPublishedVendor = Vendor;
#endif
  return Status;
}

#ifdef OPPO_LINUX_AUDIT_LAB
BOOLEAN OppoAuditIdentity (EFI_SYSTEM_TABLE *St, CONST OPPO_AUDIT_STATE *State)
{
  if (!St || St != gST || !State || State->RuntimeCount > ARRAY_SIZE (State->Runtime) ||
      St->Hdr.Signature != EFI_SYSTEM_TABLE_SIGNATURE || St->Hdr.HeaderSize != sizeof (*St) ||
      !mPublishedVendor || St->FirmwareVendor != mPublishedVendor ||
      St->FirmwareRevision != PcdGet32 (PcdFirmwareRevision)) return FALSE;

  // Trust only our own allocation. Check the complete Linux read window
  // against the validated runtime descriptors before dereferencing it.
  UINT64 Address = (UINTN)mPublishedVendor;
  BOOLEAN Covered = FALSE;
  for (UINTN I = 0; I < State->RuntimeCount; ++I) {
    UINT64 Base = State->Runtime[I].Base, Size = State->Runtime[I].Size;
    if (State->Runtime[I].Type == EfiRuntimeServicesData && Base <= Address &&
        Size <= MAX_UINT64 - Base && Size >= OPPO_VENDOR_BYTES &&
        Address - Base <= Size - OPPO_VENDOR_BYTES) Covered = TRUE;
  }
  UINTN Bytes = PcdGetSize (PcdFirmwareVendor);
  if (!Covered || Bytes > OPPO_VENDOR_BYTES ||
      CompareMem (mPublishedVendor, PcdGetPtr (PcdFirmwareVendor), Bytes)) return FALSE;
  for (UINTN I = Bytes; I < OPPO_VENDOR_BYTES; ++I)
    if (((CONST UINT8 *)mPublishedVendor)[I]) return FALSE;

  EFI_SYSTEM_TABLE Copy;
  CopyMem (&Copy, St, sizeof (Copy));
  Copy.Hdr.CRC32 = 0;
  UINT32 Crc;
  return gBS && gBS->CalculateCrc32 &&
         gBS->CalculateCrc32 (&Copy, sizeof (Copy), &Crc) == EFI_SUCCESS && St->Hdr.CRC32 == Crc;
}
#endif

STATIC BOOLEAN LabIdentityValid (VOID)
{
#ifdef OPPO_WINPE_LAB
#ifdef OPPO_WINDOWS_LAB
  STATIC CONST volatile CHAR8 WindowsDiskIdentity[] = "OPPO_BDS_WINDOWS_DISK_V1";
  if (WindowsDiskIdentity[0] != 'O') return FALSE;
#ifdef OPPO_WINDOWS_PORT_LAB
  STATIC CONST volatile CHAR8 PortIdentity[] = "OPPO_BDS_WINDOWS_PORT_V1";
  if (PortIdentity[0] != 'O') return FALSE;
#ifdef OPPO_WINDOWS_TOUCH_LAB
  STATIC CONST volatile CHAR8 TouchIdentity[] = "OPPO_BDS_WINDOWS_TOUCH_V1";
  if (TouchIdentity[0] != 'O') return FALSE;
#endif
#endif
#endif
  STATIC CONST volatile CHAR8 WinPeIdentity[] = "OPPO_BDS_WINPE_GRAIN_RX_V1";
  if (WinPeIdentity[0] != 'O' || FeaturePcdGet (PcdNativeLinuxRamLab) ||
      !FeaturePcdGet (PcdNativeSdReadLab) || !FeaturePcdGet (PcdNativeSdBootLab) ||
      !FeaturePcdGet (PcdNativeSdFastReadLab) || !FeaturePcdGet (PcdNativeExtraMemoryLab) ||
      !FeaturePcdGet (PcdNativeSdAcpiBootLab) || !FeaturePcdGet (PcdNativeLinuxTailLab))
    return FALSE;
#elif defined (OPPO_SD_STREAM_LAB)
  STATIC CONST volatile CHAR8 StreamIdentity[] = "OPPO_BDS_SD_STREAM_V1";
  if (StreamIdentity[0] != 'O' || !FeaturePcdGet (PcdNativeSdReadLab) ||
      !FeaturePcdGet (PcdNativeSdFastReadLab) || FeaturePcdGet (PcdNativeSdBootLab) ||
      FeaturePcdGet (PcdNativeExtraMemoryLab) || FeaturePcdGet (PcdNativeRamPageLab) ||
      FeaturePcdGet (PcdNativeLinuxRamLab) || FeaturePcdGet (PcdNativeAcpiProfileLab))
    return FALSE;
#endif
#ifdef OPPO_LINUX_GRAIN_LAB
  STATIC CONST volatile CHAR8 GrainIdentity[] = "OPPO_BDS_LINUX_GRAIN_V1";
  UINT64 Mmfr0;
  __asm__ volatile ("mrs %0, id_aa64mmfr0_el1" : "=r" (Mmfr0));
  if (GrainIdentity[0] != 'O' || !OppoGrainCpu (Mmfr0)) return FALSE;
#endif
#ifdef OPPO_LINUX_AUDIT_LAB
  STATIC CONST volatile CHAR8 AuditIdentity[] = "OPPO_BDS_LINUX_AUDIT_V2";
  if (AuditIdentity[0] != 'O' || !FeaturePcdGet (PcdNativeLinuxTailLab)) return FALSE;
#endif
#if defined (OPPO_LINUX_SLOT_LAB)
  STATIC CONST volatile CHAR8 SlotIdentity[] = "OPPO_BDS_LINUX_SLOT_PIN_V1";
  if (SlotIdentity[0] != 'O' || !FeaturePcdGet (PcdNativeLinuxTailLab)) return FALSE;
#elif defined (OPPO_LINUX_EDGE_LAB)
  STATIC CONST volatile CHAR8 EdgeIdentity[] = "OPPO_BDS_LINUX_EDGE_PIN_V1";
  if (EdgeIdentity[0] != 'O' || !FeaturePcdGet (PcdNativeLinuxTailLab)) return FALSE;
#elif defined (OPPO_LINUX_PREFIX_LAB)
  STATIC CONST volatile CHAR8 PrefixIdentity[] = "OPPO_BDS_LINUX_PREFIX_PIN_V1";
  if (PrefixIdentity[0] != 'O' || !FeaturePcdGet (PcdNativeLinuxTailLab)) return FALSE;
#elif defined (OPPO_LINUX_RANK_LAB)
  STATIC CONST volatile CHAR8 RankIdentity[] = "OPPO_BDS_LINUX_RANK_PIN_V1";
  if (RankIdentity[0] != 'O' || !FeaturePcdGet (PcdNativeLinuxTailLab)) return FALSE;
#elif defined (OPPO_LINUX_HIGH_LAB)
  STATIC CONST volatile CHAR8 HighIdentity[] = "OPPO_BDS_LINUX_HIGH_PIN_V2";
  if (HighIdentity[0] != 'O' || !FeaturePcdGet (PcdNativeLinuxTailLab)) return FALSE;
#endif
  if (FeaturePcdGet (PcdNativeLinuxTailLab)) {
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_BDS_LINUX_TAILS_V2";
    if (Identity[0] != 'O' ||
#ifndef OPPO_WINPE_LAB
        !FeaturePcdGet (PcdNativeLinuxRamLab) ||
#endif
        !FeaturePcdGet (PcdNativeSdAcpiBootLab) || FeaturePcdGet (PcdNativeRamHandoffLab) ||
        FeaturePcdGet (PcdNativeRamPageLab) || FeaturePcdGet (PcdNativeRamSweepLab) ||
        FeaturePcdGet (PcdNativeRamGapLab) || FeaturePcdGet (PcdNativeRamTailLab) ||
        FeaturePcdGet (PcdNativeCpuStartLab)) return FALSE;
  }
  if (FeaturePcdGet (PcdNativeRamTailLab) &&
      (!FeaturePcdGet (PcdNativeRamPageLab) || !FeaturePcdGet (PcdNativeRamSweepLab) ||
       FeaturePcdGet (PcdNativeRamGapLab) || FeaturePcdGet (PcdNativeRamHandoffLab) ||
       FeaturePcdGet (PcdNativeCpuStartLab) || FeaturePcdGet (PcdNativeLinuxRamLab) ||
       FeaturePcdGet (PcdNativeSdFastReadLab))) return FALSE;
  if (FeaturePcdGet (PcdNativeRamHandoffLab)) {
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_BDS_EFI_RAM_HANDOFF_90S_V1";
    return Identity[0] == 'O' && !FeaturePcdGet (PcdNativeSdReadLab) &&
           !FeaturePcdGet (PcdNativeSdBootLab) && !FeaturePcdGet (PcdNativeExtraMemoryLab) &&
           !FeaturePcdGet (PcdNativeAcpiProfileLab) && !FeaturePcdGet (PcdNativeRamPageLab);
  }
  if (FeaturePcdGet (PcdNativeRamPageLab)) {
    if (FeaturePcdGet (PcdNativeSdReadLab) || FeaturePcdGet (PcdNativeSdBootLab) ||
        FeaturePcdGet (PcdNativeExtraMemoryLab) || FeaturePcdGet (PcdNativeAcpiProfileLab) ||
        FeaturePcdGet (PcdNativeCpuProfileLab) || FeaturePcdGet (PcdNativeAcpiInstallLab) ||
        FeaturePcdGet (PcdNativeSdAcpiBootLab)) return FALSE;
  }
  if (FeaturePcdGet (PcdNativeSdAcpiBootLab) &&
      (!FeaturePcdGet (PcdNativeSdReadLab) || !FeaturePcdGet (PcdNativeSdBootLab) ||
       !FeaturePcdGet (PcdNativeSdFastReadLab) || !FeaturePcdGet (PcdNativeExtraMemoryLab) ||
       FeaturePcdGet (PcdNativeAcpiProfileLab) || FeaturePcdGet (PcdNativeAcpiInstallLab) ||
       FeaturePcdGet (PcdNativeCpuProfileLab))) return FALSE;
  if (FeaturePcdGet (PcdNativeAcpiInstallLab) && !FeaturePcdGet (PcdNativeAcpiProfileLab)) return FALSE;
  if (FeaturePcdGet (PcdNativeCpuProfileLab) &&
      (!FeaturePcdGet (PcdNativeAcpiProfileLab) || FeaturePcdGet (PcdNativeAcpiInstallLab))) return FALSE;
  if (FeaturePcdGet (PcdNativeAcpiProfileLab) &&
      (FeaturePcdGet (PcdNativeSdReadLab) || FeaturePcdGet (PcdNativeSdBootLab) ||
       FeaturePcdGet (PcdNativeSdFastReadLab) || FeaturePcdGet (PcdNativeExtraMemoryLab))) return FALSE;
  if (FeaturePcdGet (PcdNativeExtraMemoryLab)) {
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_NATIVE_DXE_SHELL_LAB_1800S_V1";
    return (BOOLEAN)(Identity[0] == 'O');
  } else if (FeaturePcdGet (PcdNativeRamTailLab)) {
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_BDS_RAM_TAILS_300S_V1";
    return Identity[0] == 'O';
  } else if (FeaturePcdGet (PcdNativeRamGapLab)) {
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_BDS_RAM_GAPS_300S_V1";
    return FeaturePcdGet (PcdNativeRamPageLab) && FeaturePcdGet (PcdNativeRamSweepLab) && Identity[0] == 'O';
  } else if (FeaturePcdGet (PcdNativeRamSweepLab)) {
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_BDS_RAM_SWEEP_300S_V1";
    return FeaturePcdGet (PcdNativeRamPageLab) && Identity[0] == 'O';
  } else {
#if defined (OPPO_SD_BURST_LAB) && !defined (OPPO_WINPE_LAB)
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_BDS_SD_BURST_210S_V1";
#else
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_NATIVE_DXE_SHELL_LAB_90S_V1";
#endif
    return (BOOLEAN)(Identity[0] == 'O');
  }
}
STATIC EFI_GUID mRamFile = {0x0bc9ff81, 0x016b, 0x41be, {0x98, 0x4a, 0xfe, 0x88, 0xa0, 0x01, 0x8d, 0x14}};
STATIC EFI_GUID mShellFile = {0x7c04a583, 0x9e3e, 0x4f1c, {0xad, 0x65, 0xe0, 0x52, 0x68, 0xd0, 0xb4, 0xd1}};
STATIC BOOLEAN mCounterDeadlineReady;
STATIC UINT64 mCounterStart, mCounterTicks;
STATIC EFI_STATUS mEventStatus, mTimerStatus;

typedef struct {
  INT32 InitialMode, SelectedMode;
  UINTN Columns, Rows;
  EFI_STATUS SetStatus, ClearStatus;
} OPPO_TEXT_SETUP;

// Activate a mode even when the driver advertises a preferred index: SetMode
// also allocates the graphics console's rendering buffer on its first use.
STATIC EFI_STATUS ConfigureTextOutput (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *Out,
                                      OPPO_TEXT_SETUP *Setup)
{
  UINTN Index, Columns, Rows, BestArea = 0;
  EFI_STATUS Status;
  Setup->InitialMode = Setup->SelectedMode = -1;
  Setup->Columns = Setup->Rows = 0;
  Setup->SetStatus = Setup->ClearStatus = EFI_NOT_STARTED;
  if (Out == NULL || Out->Mode == NULL || Out->QueryMode == NULL ||
      Out->SetMode == NULL || Out->ClearScreen == NULL || Out->OutputString == NULL)
    return EFI_UNSUPPORTED;
  Setup->InitialMode = Out->Mode->Mode;
  // Bound enumeration and multiplication for a malformed protocol instance.
  if (Out->Mode->MaxMode <= 0 || Out->Mode->MaxMode > 128) return EFI_UNSUPPORTED;
  for (Index = 0; Index < (UINTN)Out->Mode->MaxMode; Index++) {
    Status = Out->QueryMode (Out, Index, &Columns, &Rows);
    if (EFI_ERROR (Status) || Columns == 0 || Rows == 0 || Columns > 512 || Rows > 512)
      continue;
    if (Columns * Rows > BestArea) {
      BestArea = Columns * Rows;
      Setup->SelectedMode = (INT32)Index;
      Setup->Columns = Columns; Setup->Rows = Rows;
    }
  }
  if (Setup->SelectedMode < 0) return EFI_UNSUPPORTED;
  Setup->SetStatus = Out->SetMode (Out, (UINTN)Setup->SelectedMode);
  if (EFI_ERROR (Setup->SetStatus)) return Setup->SetStatus;
  if (Out->Mode->Mode != Setup->SelectedMode) return EFI_DEVICE_ERROR;
  Setup->ClearStatus = Out->ClearScreen (Out);
  return Setup->ClearStatus;
}

STATIC VOID EFIAPI Timeout (EFI_EVENT Event, VOID *Context)
{
  (VOID)Event; (VOID)Context;
  DEBUG ((DEBUG_INFO, "BDS timer callback: reset requested\n"));
  gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
}

STATIC VOID StartDeadline (VOID)
{
  UINT64 First, Last;
  UINT64 Frequency = GetPerformanceCounterProperties (&First, &Last);
  EFI_EVENT Event;
  EFI_STATUS Status;
  mCounterDeadlineReady = FALSE;
  mTimerStatus = EFI_NOT_STARTED;
  // The validated ARM counter counts upward. Do not guess for another source.
  if (First == 0 && Last == MAX_UINT64 && Frequency != 0 && Frequency <= 1000000000ULL) {
    mCounterStart = GetPerformanceCounter ();
    mCounterTicks = Frequency * DeadlineSeconds ();
    mCounterDeadlineReady = TRUE;
  }
  DEBUG ((DEBUG_INFO, "BDS IRQ enabled=%u; counter=%Lu Hz; fallback=%u\n",
          (UINT32)ArmGetInterruptState (), Frequency, (UINT32)mCounterDeadlineReady));
  Status = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, Timeout, NULL, &Event);
  mEventStatus = Status;
  DEBUG ((DEBUG_INFO, "BDS CreateEvent: %r\n", Status));
  if (!EFI_ERROR (Status)) {
    Status = gBS->SetTimer (Event, TimerRelative, (UINT64)DeadlineSeconds () * 10000000);
    mTimerStatus = Status;
    DEBUG ((DEBUG_INFO, "BDS SetTimer: %r\n", Status));
    if (EFI_ERROR (Status)) gBS->CloseEvent (Event);
  }
}

STATIC VOID CheckDeadline (VOID)
{
  // This also works without event delivery after control returns to BDS.
  // It cannot rescue a blocked driver or a Shell that never returns.
  if (mCounterDeadlineReady && GetPerformanceCounter () - mCounterStart >= mCounterTicks) {
    DEBUG ((DEBUG_INFO, "BDS polled counter deadline: reset requested\n"));
    gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
  }
}

STATIC EFI_STATUS ProbeProtocol (EFI_GUID *Guid, CONST CHAR8 *Name)
{
  VOID *Interface;
  EFI_STATUS Status = gBS->LocateProtocol (Guid, NULL, &Interface);
  DEBUG ((DEBUG_INFO, "BDS %a: %r\n", Name, Status));
  return Status;
}

STATIC VOID EFIAPI Entry (EFI_BDS_ARCH_PROTOCOL *This)
{
  EFI_HANDLE *Handles, Application;
  EFI_GUID *ApplicationFile = FeaturePcdGet (PcdNativeRamHandoffLab) ? &mRamFile : &mShellFile;
  UINTN Count, Index;
  EFI_STATUS Status;
  EFI_STATUS ConsoleStatus = EFI_NOT_FOUND, HiiDatabase, HiiFont, HiiString;
  OPPO_TEXT_SETUP Text = {-1, -1, 0, 0, EFI_NOT_STARTED, EFI_NOT_STARTED};
  (VOID)This;
  if (!LabIdentityValid () || PublishFirmwareIdentity () != EFI_SUCCESS) {
    gRT->ResetSystem (EfiResetCold, EFI_COMPROMISED_DATA, 0, NULL);
    for (;;) gBS->Stall (100000);
  }
  DEBUG ((DEBUG_INFO, "BDS entered\n"));
  StartDeadline ();
  // A visible stage marker if connecting the console stalls before text.
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;
  if (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop) == EFI_SUCCESS &&
      Gop->Mode != NULL && Gop->Mode->Info != NULL &&
      Gop->Mode->Info->HorizontalResolution >= 1080 &&
      Gop->Mode->Info->VerticalResolution >= 280) {
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL Yellow = {0, 255, 255, 0};
    Gop->Blt (Gop, &Yellow, EfiBltVideoFill, 0, 0, 0, 256, 1080, 24, 0);
  }
  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  if (gBS->LocateHandleBuffer (AllHandles, NULL, NULL, &Count, &Handles) == EFI_SUCCESS) {
    DEBUG ((DEBUG_INFO, "BDS connect %u handles\n", (UINT32)Count));
    for (Index = 0; Index < Count; Index++) {
      CheckDeadline ();
      Status = gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
      DEBUG ((DEBUG_INFO, "BDS connect %u: %r\n", (UINT32)Index, Status));
    }
    FreePool (Handles);
  }
  if (gBS->LocateHandleBuffer (ByProtocol, &gEfiGraphicsOutputProtocolGuid, NULL, &Count, &Handles) == EFI_SUCCESS) {
    for (Index = 0; Index < Count; Index++) {
      EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *Out;
      gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
      if (gBS->HandleProtocol (Handles[Index], &gEfiSimpleTextOutProtocolGuid, (VOID **)&Out) == EFI_SUCCESS) {
        ConsoleStatus = ConfigureTextOutput (Out, &Text);
        DEBUG ((DEBUG_INFO, "BDS text setup: %r; SetMode: %r; ClearScreen: %r\n",
                ConsoleStatus, Text.SetStatus, Text.ClearStatus));
        if (EFI_ERROR (ConsoleStatus)) continue;
        gST->ConsoleOutHandle = Handles[Index]; gST->ConOut = Out;
        gST->StandardErrorHandle = Handles[Index]; gST->StdErr = Out;
        Out->OutputString (Out, L"OPPO CPH2205 - experimental native EDK2\r\n");
#if defined (OPPO_SD_BURST_LAB) && !defined (OPPO_WINPE_LAB)
        Out->OutputString (Out, L"SD read lab. Reset requested after 210 seconds.\r\n\r\n");
#else
        Out->OutputString (Out, FeaturePcdGet (PcdNativeRamSweepLab) ?
          L"RAM sweep running. Maximum time from BDS start: 300 seconds.\r\n\r\n" : FeaturePcdGet (PcdNativeExtraMemoryLab) ?
          L"SD memory lab: reset requested after 1800 seconds.\r\n\r\n" :
          L"Laboratory timer: reset requested after 90 seconds.\r\n\r\n");
#endif
        break;
      }
    }
    FreePool (Handles);
  }
  DEBUG ((DEBUG_INFO, "BDS console pointers: input=%u output=%u\n",
          (UINT32)(gST->ConIn != NULL), (UINT32)(gST->ConOut != NULL)));
  HiiDatabase = ProbeProtocol (&gEfiHiiDatabaseProtocolGuid, "HII database");
  HiiFont = ProbeProtocol (&gEfiHiiFontProtocolGuid, "HII font");
  HiiString = ProbeProtocol (&gEfiHiiStringProtocolGuid, "HII string");
  if (RefreshSystemCrc () != EFI_SUCCESS) {
    gRT->ResetSystem (EfiResetCold, EFI_COMPROMISED_DATA, 0, NULL);
    for (;;) gBS->Stall (100000);
  }
  if (FeaturePcdGet (PcdNativeRamSweepLab) || FeaturePcdGet (PcdNativeLinuxTailLab)) {
    VOID *Hob = GetFirstGuidHob (&gOppoRamSweepPlanGuid);
    CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan = NULL;
    if (Hob != NULL && GET_GUID_HOB_DATA_SIZE (Hob) == sizeof (*Plan) &&
        GetNextGuidHob (&gOppoRamSweepPlanGuid, GET_NEXT_HOB (Hob)) == NULL)
      Plan = GET_GUID_HOB_DATA (Hob);
    OPPO_RAM_SWEEP_RESULT Sweep = {0};
#ifndef OPPO_LINUX_HIGH_LAB
    BOOLEAN GapsOnly = FeaturePcdGet (PcdNativeRamGapLab);
#endif
#if defined (OPPO_LINUX_SLOT_LAB)
    CONST UINT64 Rank = OPPO_RANK_WINDOW_SIZE + OPPO_EDGE_LOW_SIZE + OPPO_SLOT_SIZE;
#elif defined (OPPO_LINUX_EDGE_LAB)
    CONST UINT64 Rank = OPPO_RANK_WINDOW_SIZE + OPPO_EDGE_LOW_SIZE;
#elif defined (OPPO_LINUX_PREFIX_LAB)
    CONST UINT64 Rank = OPPO_RANK_WINDOW_SIZE + OPPO_RAM_PREFIX_COUNT * OPPO_RAM_PREFIX_BYTES;
#elif defined (OPPO_LINUX_RANK_LAB)
    CONST UINT64 Rank = OPPO_RANK_WINDOW_SIZE;
#else
    CONST UINT64 Rank = 0;
#endif
    BOOLEAN LinuxTails = FeaturePcdGet (PcdNativeLinuxTailLab);
    BOOLEAN TailsOnly = LinuxTails || FeaturePcdGet (PcdNativeRamTailLab);
    CONST CHAR8 *Error = LinuxTails ? OppoCheckLinuxRamExclusions (gST, &Sweep.LastAddress) : NULL;
#ifdef OPPO_LINUX_HIGH_LAB
#ifdef OPPO_LINUX_EDGE_LAB
    CONST UINT64 High = OPPO_HIGH_GAP_SIZE + OPPO_EDGE_HIGH_SIZE;
#ifdef OPPO_LINUX_SLOT_LAB
#ifdef OPPO_LINUX_AUDIT_LAB
    CONST CHAR8 *Label = "RAM AUDIT";
    if (!Error) Error = OppoAuditStage (gST, 1, &Sweep.LastAddress);
#else
#ifdef OPPO_LINUX_GRAIN_LAB
    CONST CHAR8 *Label = "RAM GRAIN";
#else
    CONST CHAR8 *Label = "RAM SLOT";
#endif
#endif
#else
    CONST CHAR8 *Label = "RAM EDGE";
#endif
#else
    CONST UINT64 High = OPPO_HIGH_GAP_SIZE;
#ifdef OPPO_LINUX_PREFIX_LAB
    CONST CHAR8 *Label = "RAM PREFIX";
#else
    CONST CHAR8 *Label = Rank ? "RAM RANK" : "RAM HIGH";
#endif
#endif
    if (!Error) Error = OppoVerifyRamHigh (gST, Plan, &Sweep);
#else
    CONST UINT64 High = 0;
    if (!Error)
      Error = TailsOnly ? OppoVerifyRamTails (gST, Plan, &Sweep) :
              GapsOnly ? OppoVerifyRamGaps (gST, Plan, &Sweep) : OppoVerifyRamPlan (gST, Plan, &Sweep);
    CONST CHAR8 *Label = TailsOnly ? "RAM TAILS" : GapsOnly ? "RAM GAPS" : "RAM SWEEP";
#endif
    // The OS may use the entire extension. A partial sweep is insufficient.
    if (LinuxTails && !Error &&
        (!Plan || Plan->TotalBytes != OPPO_RAM_TAIL_COUNT * OPPO_RAM_TAIL_BYTES ||
         Sweep.VerifiedLowBytes != Plan->TotalBytes + Rank || Sweep.VerifiedHighBytes != High || Sweep.OccupiedBytes))
      Error = "incomplete coverage";
#ifdef OPPO_LINUX_AUDIT_LAB
    if (!Error) Error = OppoAuditStage (gST, 2, &Sweep.LastAddress);
#endif
    UINT64 PlannedKiB = Plan ? (Plan->TotalBytes + Rank + High) / 1024 : 0;
    CHAR16 Summary[320];
    UnicodeSPrint (Summary, sizeof (Summary),
      L"\r\n\r\n\r\n\r\n\r\n\r\n%a %a\r\nPlan KiB: %Lu\r\nVerified low KiB: %Lu\r\nVerified high KiB: %Lu\r\nOccupied KiB: %Lu\r\nUEFI conventional KiB before: %Lu\r\n",
      Label, Error ? Error : "PASS", PlannedKiB, Sweep.VerifiedLowBytes / 1024,
      Sweep.VerifiedHighBytes / 1024, Sweep.OccupiedBytes / 1024, Sweep.ConventionalBytes / 1024);
    DEBUG ((DEBUG_INFO, "%a %a LOW=%Lu HIGH=%Lu KiB\n", Label, Error ? Error : "PASS",
            Sweep.VerifiedLowBytes / 1024, Sweep.VerifiedHighBytes / 1024));
    if (TailsOnly) DEBUG ((DEBUG_INFO, "%a %a PLAN=%Lu LOW=%Lu OCCUPIED=%Lu KiB\n",
                          Label, Error ? "FAIL" : "PASS", PlannedKiB,
                          Sweep.VerifiedLowBytes / 1024, Sweep.OccupiedBytes / 1024));
    if (Error) DEBUG ((DEBUG_ERROR, "RAM SWEEP ADDRESS=%Lx\n", Sweep.LastAddress));
    if (!EFI_ERROR (ConsoleStatus)) gST->ConOut->OutputString (gST->ConOut, Summary);
    BOOLEAN ContinueToOs = LinuxTails && Error == NULL;
    for (UINTN I = 0; I < (ContinueToOs ? 50U : 600U); I++) {
      CheckDeadline ();
      gBS->Stall (100000);
    }
    if (!ContinueToOs) {
      Timeout (NULL, NULL);
      for (;;) CheckDeadline ();
    }
  }
  if (FeaturePcdGet (PcdNativeRamPageLab)) {
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_BDS_LK_TWO_PAGES_V1";
    if (Identity[0] != 'O') { Timeout (NULL, NULL); return; }
    OPPO_RAM_PAGE_RESULT Result;
    CONST CHAR8 *Failure = OppoVerifyRamPages (gST, &Result);
    DEBUG ((DEBUG_INFO, "RAM PAGES LOW=%Lx HIGH=%Lx\n", Result.Page[0], Result.Page[1]));
    DEBUG ((DEBUG_INFO, "RAM CONVENTIONAL BEFORE=%Lx BYTES\n", Result.ConventionalBytes));
    DEBUG ((DEBUG_INFO, "RAM PAGE RESULT=%a\n", Failure == NULL ? "PASS" : Failure));
    if (!EFI_ERROR (ConsoleStatus))
      gST->ConOut->OutputString (gST->ConOut, Failure == NULL ?
        L"RAM page test passed. Both pages released.\r\n" : L"RAM page test stopped. See diagnostic.\r\n");
    for (;;) {
      CheckDeadline ();
      gBS->Stall (100000);
    }
  }
  if (FeaturePcdGet (PcdNativeAcpiProfileLab) && !EFI_ERROR (ConsoleStatus)) OppoAcpiProbeLab ();
  if (FeaturePcdGet (PcdNativeSdReadLab) && !EFI_ERROR (ConsoleStatus)) {
    EFI_STATUS Platform = FeaturePcdGet (PcdNativeSdAcpiBootLab) ? OppoAcpiPrepareForOs () : EFI_SUCCESS;
#ifdef OPPO_LINUX_AUDIT_LAB
    UINT64 At;
    if (Platform == EFI_SUCCESS && OppoAuditStage (gST, 3, &At)) Platform = EFI_ABORTED;
#endif
    DEBUG ((DEBUG_INFO, "BDS SD PLATFORM GATE=%r\n", Platform));
    if (Platform == EFI_SUCCESS) OppoSdReadLab (mImage);
  }
#ifdef OPPO_WINPE_LAB
#ifdef OPPO_WINDOWS_TOUCH_LAB
  VOID OppoTouchAbort (VOID);
  OppoTouchAbort ();
#endif
  // No successful transfer of control. Leave a short photo window even
  // when the console, ACPI, memory or card gate stopped the boot early.
  DEBUG ((DEBUG_ERROR, OPPO_W_TAG " BOOT STOPPED RESET IN 60 SECONDS\n"));
  for (UINTN Sec = 0; Sec < 60; ++Sec) { CheckDeadline (); gBS->Stall (1000000); }
  Timeout (NULL, NULL);
  for (;;) CheckDeadline ();
#endif
  // Do not invoke Shell with an uninitialized graphical text console.
  Status = (FeaturePcdGet (PcdNativeSdReadLab) || FeaturePcdGet (PcdNativeAcpiProfileLab)) ? EFI_ABORTED : (EFI_ERROR (ConsoleStatus) && !FeaturePcdGet (PcdNativeRamHandoffLab)) ? ConsoleStatus :
    gBS->LocateHandleBuffer (ByProtocol, &gEfiFirmwareVolume2ProtocolGuid, NULL, &Count, &Handles);
  if (Status == EFI_SUCCESS) {
    for (Index = 0; Index < Count; Index++) {
      EFI_FIRMWARE_VOLUME2_PROTOCOL *Volume;
      VOID *Image = NULL;
      UINTN Bytes = 0;
      UINT32 Authentication;
      if (gBS->HandleProtocol (Handles[Index], &gEfiFirmwareVolume2ProtocolGuid, (VOID **)&Volume) != EFI_SUCCESS)
        continue;
      Status = Volume->ReadSection (Volume, ApplicationFile, EFI_SECTION_PE32, 0, &Image, &Bytes, &Authentication);
      if (Status != EFI_SUCCESS) continue;
      MEDIA_FW_VOL_FILEPATH_DEVICE_PATH File;
      EFI_DEVICE_PATH_PROTOCOL *Path;
      File.Header.Type = MEDIA_DEVICE_PATH; File.Header.SubType = MEDIA_PIWG_FW_FILE_DP;
      SetDevicePathNodeLength (&File.Header, sizeof (File)); File.FvFileName = *ApplicationFile;
      Path = AppendDevicePathNode (DevicePathFromHandle (Handles[Index]), &File.Header);
      Status = Path == NULL ? EFI_OUT_OF_RESOURCES : gBS->LoadImage (FALSE, mImage, Path, Image, Bytes, &Application);
      if (Path != NULL) FreePool (Path);
      FreePool (Image);
      if (Status == EFI_SUCCESS) {
        DEBUG ((DEBUG_INFO, "BDS starting FV application\n"));
        Status = gBS->StartImage (Application, NULL, NULL);
        // The generic DXE core unloads an application when StartImage returns.
        DEBUG ((DEBUG_INFO, "BDS FV StartImage returned: %r\n", Status));
      }
      break;
    }
    FreePool (Handles);
  }
  if (!EFI_ERROR (ConsoleStatus))
    gST->ConOut->OutputString (gST->ConOut, FeaturePcdGet (PcdNativeRamHandoffLab) ?
      L"EFI handoff diagnostic failed to take control.\r\n" : FeaturePcdGet (PcdNativeAcpiProfileLab) ?
      (FeaturePcdGet (PcdNativeCpuStartLab) ? L"CPU start/off lab finished; see results.\r\n" :
       FeaturePcdGet (PcdNativeCpuProfileLab) ? L"Read-only CPU profile lab complete.\r\n" :
       FeaturePcdGet (PcdNativeAcpiInstallLab) ? L"ACPI install lab complete.\r\n" :
       L"Read-only ACPI profile lab complete.\r\n") : FeaturePcdGet (PcdNativeSdReadLab) ?
      L"microSD read lab complete.\r\n" : L"Shell returned or could not start.\r\n");
  // Repeat the useful context after Shell, whose ClearScreen may erase it.
  DEBUG ((DEBUG_INFO, "BDS text initial=%d selected=%d size=%ux%u setup=%r\n",
          Text.InitialMode, Text.SelectedMode, (UINT32)Text.Columns, (UINT32)Text.Rows, ConsoleStatus));
  DEBUG ((DEBUG_INFO, "BDS SetMode=%r ClearScreen=%r; input=%u\n",
          Text.SetStatus, Text.ClearStatus, (UINT32)(gST->ConIn != NULL)));
  DEBUG ((DEBUG_INFO, "BDS HII database=%r font=%r string=%r\n", HiiDatabase, HiiFont, HiiString));
  DEBUG ((DEBUG_INFO, "BDS IRQ=%u event=%r timer=%r counter fallback=%u\n",
          (UINT32)ArmGetInterruptState (), mEventStatus, mTimerStatus, (UINT32)mCounterDeadlineReady));
#ifdef OPPO_LINUX_HIGH_LAB
  // A failed or returning diagnostic should not wait the entire 30-minute
  // transfer deadline. Leave the error visible for one minute.
  DEBUG ((DEBUG_INFO, "RAM HIGH RETURNED. RESET REQUEST IN 60 SECONDS\n"));
  for (UINTN I = 0; I < 600; I++) {
    CheckDeadline ();
    gBS->Stall (100000);
  }
  Timeout (NULL, NULL);
#endif
  for (;;) {
    CheckDeadline ();
    gBS->Stall (100000);
  }
}

STATIC EFI_BDS_ARCH_PROTOCOL mBds = {Entry};

EFI_STATUS EFIAPI OppoBdsEntry (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_HANDLE Handle = NULL;
  (VOID)SystemTable;
  mImage = ImageHandle;
  return gBS->InstallMultipleProtocolInterfaces (&Handle, &gEfiBdsArchProtocolGuid, &mBds, NULL);
}
