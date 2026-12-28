/* SPDX-License-Identifier: BSD-2-Clause */
/* Original SD-only discovery. Never searches internal storage or changes files. */
#include <Uefi.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/DevicePath.h>
#include <Protocol/LoadedImage.h>
#include <OppoLinuxRamBoot.h>
#include <OppoRamPageLab.h>
#ifdef OPPO_LINUX_AUDIT_LAB
#include "RamAudit.h"
#endif
#include <Protocol/OppoSdStatus.h>
#include <Guid/EventGroup.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/DevicePathLib.h>
#include <Library/PcdLib.h>
#include <Library/OppoDebugLog.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>

STATIC BOOLEAN IsOurSd (EFI_HANDLE Handle)
{
  EFI_DEVICE_PATH_PROTOCOL *Path;
  if (gBS->HandleProtocol (Handle, &gEfiDevicePathProtocolGuid, (VOID **)&Path) != EFI_SUCCESS)
    return FALSE;
  // The SD vendor node must be the root; no arbitrary device-path traversal.
  return Path != NULL && Path->Type == HARDWARE_DEVICE_PATH && Path->SubType == HW_VENDOR_DP &&
    DevicePathNodeLength (Path) == sizeof (VENDOR_DEVICE_PATH) &&
    CompareGuid (&((VENDOR_DEVICE_PATH *)Path)->Guid, &gOppoSdDeviceGuid);
}

STATIC UINT32 Le (CONST UINT8 *P, UINTN Size)
{
  UINT32 Value = 0;
  for (UINTN I = 0; I < Size; I++) Value |= (UINT32)P[I] << (8 * I);
  return Value;
}

STATIC VOID EFIAPI BootPhaseNotify (EFI_EVENT Event, VOID *Context)
{ (VOID)Event; (VOID)Context; }

STATIC EFI_STATUS SignalBootPhase (EFI_GUID *Group)
{
  EFI_EVENT Event;
  EFI_STATUS Status, Cleanup;
  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, BootPhaseNotify,
                              NULL, Group, &Event);
  if (EFI_ERROR (Status)) return Status;
  Status = gBS->SignalEvent (Event);
  Cleanup = gBS->CloseEvent (Event);
  return EFI_ERROR (Status) ? Status : Cleanup;
}

STATIC VOID SnapshotMemory (OPPO_BOOT_FLOW *Flow)
{
  UINTN Bytes = 0, Key, Step = 0;
  UINT32 Version;
  EFI_MEMORY_DESCRIPTOR *Map;
  Flow->ConventionalBytes = 0;
  Flow->MapStatus = gBS->GetMemoryMap (&Bytes, NULL, &Key, &Step, &Version);
  if (Flow->MapStatus != EFI_BUFFER_TOO_SMALL) {
    if (!EFI_ERROR (Flow->MapStatus)) Flow->MapStatus = EFI_BAD_BUFFER_SIZE;
    return;
  }
  if (Step < sizeof (*Map) || Step > 65536 / 8 || Bytes == 0 || Bytes > 65536 - Step * 8) {
    Flow->MapStatus = EFI_BAD_BUFFER_SIZE; return;
  }
  UINTN Capacity = Bytes + Step * 8;
  Map = AllocatePool (Capacity);
  if (Map == NULL) {Flow->MapStatus = EFI_OUT_OF_RESOURCES; return;}
  Bytes = Capacity;
  Flow->MapStatus = gBS->GetMemoryMap (&Bytes, Map, &Key, &Step, &Version);
  if (!EFI_ERROR (Flow->MapStatus)) {
    if (Version != EFI_MEMORY_DESCRIPTOR_VERSION || Step < sizeof (*Map) ||
        Bytes > Capacity || Bytes == 0 || Bytes % Step != 0) Flow->MapStatus = EFI_BAD_BUFFER_SIZE;
    else for (UINTN Offset = 0; Offset < Bytes; Offset += Step) {
      EFI_MEMORY_DESCRIPTOR Item;
      CopyMem (&Item, (UINT8 *)Map + Offset, sizeof (Item));
      if (Item.Type != EfiConventionalMemory) continue;
      if (Item.NumberOfPages > (MAX_UINT64 - Flow->ConventionalBytes) / EFI_PAGE_SIZE) {
        Flow->MapStatus = EFI_BAD_BUFFER_SIZE; break;
      }
      Flow->ConventionalBytes += Item.NumberOfPages * EFI_PAGE_SIZE;
    }
  }
  if (FeaturePcdGet (PcdNativeLinuxTailLab) && Flow->MapStatus == EFI_SUCCESS) {
#ifdef OPPO_LINUX_HIGH_LAB
    Flow->MapStatus = OppoCheckPinnedLinuxMap (Map, Bytes, Step, Version, TRUE);
#else
    Flow->MapStatus = OppoCheckLinuxTailMap (Map, Bytes, Step, Version);
#endif
  }
  if (EFI_ERROR (Flow->MapStatus)) Flow->ConventionalBytes = 0;
  FreePool (Map);
  // The EFI stub must obtain its own final key for ExitBootServices.
}

#ifdef OPPO_WINPE_LAB
#include "SdWinPe.h"
#ifdef OPPO_WINDOWS_LAB
#include "SdWindows.h"
#endif
#endif

STATIC CONST CHAR16 *BootFileName (VOID)
{
#ifdef OPPO_WINDOWS_LAB
  return L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi";
#elif defined (OPPO_WINPE_LAB)
  return L"\\EFI\\BOOT\\BOOTAA64.EFI";
#else
  if (FeaturePcdGet (PcdNativeLinuxTailLab)) return OPPO_LINUX_TAIL_PATH;
  return FeaturePcdGet (PcdNativeLinuxRamLab) ? OPPO_LINUX_RAM_PATH : L"\\EFI\\BOOT\\BOOTAA64.EFI";
#endif
}

STATIC VOID BootFromSd (EFI_HANDLE Parent, EFI_HANDLE Medium)
{
  EFI_DEVICE_PATH_PROTOCOL *Path;
  EFI_HANDLE Child = NULL;
  EFI_STATUS Status;
  OPPO_BOOT_FLOW Flow = {OPPO_BOOT_BEFORE_LOAD, EFI_NOT_STARTED, EFI_NOT_STARTED, EFI_NOT_STARTED, 0};
  if (Parent == NULL) {
    DEBUG ((DEBUG_ERROR, "SD EFI boot missing parent image handle\n")); return;
  }
  Path = FileDevicePath (Medium, BootFileName ());
  if (Path == NULL) {
    DEBUG ((DEBUG_ERROR, "SD EFI boot device path allocation failed\n")); return;
  }
  // BDS has connected the firmware controllers. Complete the DXE phase before
  // loading an external application; SecurityStub otherwise defers it. Keep
  // LoadImage and all registered security handlers in the normal loading path.
  Status = SignalBootPhase (&gEfiEndOfDxeEventGroupGuid);
  DEBUG ((DEBUG_INFO, "SD EFI EndOfDxe: %r\n", Status));
  if (!EFI_ERROR (Status)) {
    Status = SignalBootPhase (&gEfiEventReadyToBootGuid);
    DEBUG ((DEBUG_INFO, "SD EFI ReadyToBoot: %r\n", Status));
  }
  if (EFI_ERROR (Status)) {FreePool (Path); return;}
  SnapshotMemory (&Flow);
  OppoDebugRecordBootFlow (&Flow);
  if (FeaturePcdGet (PcdNativeLinuxTailLab) && Flow.MapStatus != EFI_SUCCESS) {
    // Loading the EFI image may allocate pages from this very map.
    DEBUG ((DEBUG_ERROR, "LINUX TAIL EFI MAP REJECTED BEFORE LOADIMAGE %r\n", Flow.MapStatus));
    FreePool (Path);
    return;
  }
  // Let the firmware load from the SD filesystem so its security policy and
  // the loaded image's device/path identity remain effective. No memory blob.
#ifdef OPPO_LINUX_AUDIT_LAB
  UINT64 At;
  EFI_LOADED_IMAGE_PROTOCOL *AuditImage = NULL;
  STATIC CHAR16 AuditCommand[640];
  if (OppoAuditStage (gST, 4, &At)) { FreePool (Path); return; }
#endif
  Status = gBS->LoadImage (FALSE, Parent, Path, NULL, 0, &Child);
  FreePool (Path);
  Flow.Stage = OPPO_BOOT_LOAD_RETURNED; Flow.LoadStatus = Status;
  OppoDebugRecordBootFlow (&Flow);
  DEBUG ((DEBUG_INFO, "SD EFI LoadImage returned: %r\n", Status));
  if (EFI_ERROR (Status)) {
    // This particular status can leave a loaded image that must not be started.
    if (Status == EFI_SECURITY_VIOLATION && Child != NULL) {
      EFI_STATUS Cleanup = gBS->UnloadImage (Child);
      DEBUG ((DEBUG_INFO, "SD EFI rejected image cleanup: %r\n", Cleanup));
    }
    return;
  }
  if (Child == NULL) {
    DEBUG ((DEBUG_ERROR, "SD EFI loader returned no image handle\n")); return;
  }
#ifdef OPPO_WINPE_LAB
  EFI_LOADED_IMAGE_PROTOCOL *WinPe = NULL;
  Status = gBS->HandleProtocol (Child, &gEfiLoadedImageProtocolGuid, (VOID **)&WinPe);
  if (Status != EFI_SUCCESS || !WinPe || WinPe->DeviceHandle != Medium) {
    DEBUG ((DEBUG_ERROR, OPPO_W_TAG " WRONG LOADER DEVICE\n"));
    gBS->UnloadImage (Child);
    return;
  }
  OPPO_SD_STATUS *Sd = NULL;
  Status = gBS->LocateProtocol (&gOppoSdStatusProtocolGuid, NULL, (VOID **)&Sd);
#ifdef OPPO_WINDOWS_LAB
  if (mDesktop.Disk.Fault || mDesktop.Disk.Closed || Medium != mDesktop.Esp)
    Status = EFI_DEVICE_ERROR;
#endif
  if (Status != EFI_SUCCESS || !Sd || !WinPeRxHealthy (Sd)) {
    DEBUG ((DEBUG_ERROR, OPPO_W_TAG " LOST SD PROFILE DURING LOADIMAGE\n"));
    gBS->UnloadImage (Child);
    return;
  }
#endif
  DEBUG ((DEBUG_INFO, "SD EFI StartImage attempt from verified ARM64 prefix\n"));
  if (FeaturePcdGet (PcdNativeLinuxRamLab)) {
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_SD_LINUX_MEMTOTAL_V1";
    STATIC CHAR16 Options[] = OPPO_LINUX_RAM_OPTIONS;
    STATIC CHAR16 TailOptions[] = OPPO_LINUX_TAIL_OPTIONS;
    EFI_LOADED_IMAGE_PROTOCOL *Loaded = NULL;
    Status = gBS->HandleProtocol (Child, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded);
    if (EFI_ERROR (Status) || Loaded == NULL || Loaded->DeviceHandle != Medium || Identity[0] != 'O') {
      DEBUG ((DEBUG_ERROR, "SD Linux image device or load options unavailable: %r\n", Status));
      gBS->UnloadImage (Child);
      return;
    }
#ifdef OPPO_LINUX_AUDIT_LAB
    AuditImage = Loaded;
#endif
    Loaded->LoadOptions = FeaturePcdGet (PcdNativeLinuxTailLab) ? TailOptions : Options;
    Loaded->LoadOptionsSize = FeaturePcdGet (PcdNativeLinuxTailLab) ? sizeof (TailOptions) : sizeof (Options);
  }
  SnapshotMemory (&Flow);
  if (FeaturePcdGet (PcdNativeLinuxTailLab) && Flow.MapStatus != EFI_SUCCESS) {
    DEBUG ((DEBUG_ERROR, "LINUX TAIL EFI MAP REJECTED %r\n", Flow.MapStatus));
    gBS->UnloadImage (Child);
    return;
  }
#ifdef OPPO_LINUX_HIGH_LAB
  if (FeaturePcdGet (PcdNativeLinuxTailLab)) {
    CONST CHAR8 *Failure = OppoReleaseRamHigh (gST, &Flow.ConventionalBytes);
    if (Failure) {
      DEBUG ((DEBUG_ERROR, "LINUX HIGH RELEASE REJECTED %a\n", Failure));
      gBS->UnloadImage (Child);
      return;
    }
#ifdef OPPO_WINPE_LAB
#ifdef OPPO_WINDOWS_LAB
#ifdef OPPO_WINDOWS_TOUCH_LAB
    VOID OppoTouchSummary (VOID);
    OppoTouchSummary ();
#endif
    DEBUG ((DEBUG_INFO, OPPO_W_TAG " START WINDOWS 11 ARM64 IN 12 SECONDS\n"));
#else
    DEBUG ((DEBUG_INFO, "PE43 START BOOTAA64 IN 12 SECONDS\n"));
#endif
    for (UINTN Sec = 0; Sec < 12; ++Sec) gBS->Stall (1000000);
#else
    DEBUG ((DEBUG_INFO, "LINUX HIGH RELEASED %Lu KiB AFTER LOADIMAGE\n", OPPO_HIGH_GAP_SIZE / 1024));
#endif
  }
#endif
#ifdef OPPO_LINUX_AUDIT_LAB
  if (!AuditImage || OppoAuditStage (gST, 5, &At) ||
      !OppoAuditReceipt (AuditCommand, sizeof (AuditCommand), AuditImage->LoadOptions)) {
    DEBUG ((DEBUG_ERROR, "RAM AUDIT INCOMPLETE BEFORE STARTIMAGE\n"));
    gBS->UnloadImage (Child);
    return;
  }
  UINT32 Length = 0;
  while (AuditCommand[Length]) ++Length;
  AuditImage->LoadOptions = AuditCommand;
  AuditImage->LoadOptionsSize = (Length + 1) * sizeof (CHAR16);
#endif
  Flow.Stage = OPPO_BOOT_START_ACTIVE;
  OppoDebugRecordBootFlow (&Flow);
  Status = gBS->StartImage (Child, NULL, NULL);
  Flow.Stage = OPPO_BOOT_START_RETURNED; Flow.StartStatus = Status;
  OppoDebugRecordBootFlow (&Flow);
  // UEFI applications are unloaded when they return. Do not unload twice.
  DEBUG ((DEBUG_INFO, "SD EFI StartImage returned: %r\n", Status));
}

#if defined (OPPO_SD_STREAM_LAB) && !defined (OPPO_WINPE_LAB)
VOID OppoSdStreamLab (EFI_FILE_PROTOCOL *Root, OPPO_SD_STATUS *Sd);
#elif !defined (OPPO_WINPE_LAB)
typedef struct {
  UINT64 Bytes, Hash, ElapsedTicks, CounterHz, KiBPerSecond;
} OPPO_SD_BENCHMARK;

STATIC EFI_STATUS BenchmarkSd (EFI_FILE_PROTOCOL *Root, OPPO_SD_BENCHMARK *Result)
{
  EFI_FILE_PROTOCOL *File = NULL;
  UINT64 First, Last, Start;
  UINT8 *Buffer;
  EFI_STATUS Status, Closed;
  if (Root == NULL || Result == NULL || Root->Open == NULL) return EFI_INVALID_PARAMETER;
  ZeroMem (Result, sizeof (*Result));
  Result->CounterHz = GetPerformanceCounterProperties (&First, &Last);
  if (First != 0 || Last != MAX_UINT64 || !Result->CounterHz || Result->CounterHz > 1000000000)
    return EFI_UNSUPPORTED;
  Status = Root->Open (Root, &File, L"\\sources\\boot.wim", EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) return Status;
  if (File == NULL) return EFI_DEVICE_ERROR;
  Buffer = AllocatePool (65536);
  if (Buffer == NULL) {File->Close (File); return EFI_OUT_OF_RESOURCES;}
  Result->Hash = 14695981039346656037ULL;
  Start = GetPerformanceCounter ();
  for (UINTN Calls = 0; Calls < 1024 && Result->Bytes < 16 * 1024 * 1024; Calls++) {
    UINTN Bytes = 65536;
    if (Bytes > 16 * 1024 * 1024 - Result->Bytes) Bytes = (UINTN)(16 * 1024 * 1024 - Result->Bytes);
    UINTN Requested = Bytes;
    Status = File->Read (File, &Bytes, Buffer);
    if (EFI_ERROR (Status)) break;
    if (Bytes == 0 || Bytes > Requested) {Status = EFI_BAD_BUFFER_SIZE; break;}
    for (UINTN I = 0; I < Bytes; I++) Result->Hash = (Result->Hash ^ Buffer[I]) * 1099511628211ULL;
    Result->Bytes += Bytes;
  }
  Result->ElapsedTicks = GetPerformanceCounter () - Start;
  FreePool (Buffer);
  Closed = File->Close (File);
  if (EFI_ERROR (Status)) return Status;
  if (EFI_ERROR (Closed)) return Closed;
  if (Result->Bytes != 16 * 1024 * 1024 || Result->ElapsedTicks == 0) return EFI_NOT_READY;
  // Measures filesystem reads plus the original FNV-1a fingerprint, not raw
  // wire bandwidth. The bounded byte count/frequency cannot overflow uint64.
  Result->KiBPerSecond = (Result->Bytes / 1024) * Result->CounterHz / Result->ElapsedTicks;
  return EFI_SUCCESS;
}

#endif

VOID OppoSdReadLab (EFI_HANDLE Parent)
{
  OPPO_SD_STATUS *Sd;
  EFI_HANDLE *Handles;
  UINTN Count, Bytes, Pe;
  EFI_STATUS Status;
  BOOLEAN Found = FALSE;
#ifdef OPPO_SD_STREAM_LAB
  // SEC already validated and started this log. Give short failures and
  // successful measurements the same space instead of wrapping mid-report.
  if (!OppoDebugRestart ()) return;
#endif
  Status = gBS->LocateProtocol (&gOppoSdStatusProtocolGuid, NULL, (VOID **)&Sd);
  DEBUG ((DEBUG_INFO, "SD read-only lab; status protocol: %r\n", Status));
  if (EFI_ERROR (Status)) return;
  DEBUG ((DEBUG_INFO, "SD profile=%r board=%r init=%r publish=%r\n",
          Sd->Profile, Sd->Board, Sd->Initialize, Sd->Publish));
  DEBUG ((DEBUG_INFO, "SD pads=%u misc=%08x mode16=%08x mode17=%08x mode1=%08x\n",
          Sd->PadMode, Sd->GpioMisc, Sd->GpioMode16, Sd->GpioMode17, Sd->GpioMode1));
  DEBUG ((DEBUG_INFO, "SD sectors=%Lu last CMD=%u INT=%08x\n",
          Sd->Blocks, Sd->LastCommand, Sd->LastInterrupt));
  DEBUG ((DEBUG_INFO, "SD IOCON before=%08x active=%08x CFG=%08x PS=%08x\n",
          Sd->InitialIocon, Sd->ActiveIocon, Sd->Config, Sd->Signal));
  DEBUG ((DEBUG_INFO, "SD CMD8 first=%r attempts=%u PAD_TUNE0=%08x\n",
          Sd->Cmd8FirstStatus, Sd->Cmd8Attempts, Sd->PadTune0));
  DEBUG ((DEBUG_INFO, "SD IES before=%08x after=%08x SMT before=%08x after=%08x\n",
          Sd->IesBefore, Sd->IesAfter, Sd->SmtBefore, Sd->SmtAfter));
  DEBUG ((DEBUG_INFO, "SD pulls PUPD=%08x R0=%08x R1=%08x\n",
          Sd->PullDirection, Sd->PullR0, Sd->PullR1));
  DEBUG ((DEBUG_INFO, "SD pad rollback=%r\n", Sd->PadRestoreStatus));
  DEBUG ((DEBUG_INFO, "SD power profile=%r query=%r restore=%r valid=%02x\n",
    Sd->PowerProfile, Sd->Power.Status, Sd->Power.Restore, Sd->Power.Valid));
  DEBUG ((DEBUG_INFO, "SD I2C clock=%08x gate=%08x pins=%08x INT=%04x addr=%02x reg=%02x\n",
    Sd->Power.ClockSelect, Sd->Power.ClockGate, Sd->Power.Pinmux,
    Sd->Power.Interrupt, Sd->Power.LastAddress, Sd->Power.LastRegister));
  DEBUG ((DEBUG_INFO, "SD PMIC ID=%02x VMC=%02x/%02x/%02x VMCH=%02x/%02x/%02x\n",
    Sd->Power.ChipId, Sd->Power.VmcControl1, Sd->Power.VmcControl2, Sd->Power.VmcVoltage,
    Sd->Power.VmchControl1, Sd->Power.VmchControl2, Sd->Power.VmchVoltage));
  DEBUG ((DEBUG_INFO, "SD I2C restore reg=%08x expected=%04x observed=%04x\n",
    Sd->Power.RestoreRegister, Sd->Power.RestoreExpected, Sd->Power.RestoreObserved));
  DEBUG ((DEBUG_INFO, "SD power apply=%r rollback=%r failure reg=%02x\n",
    Sd->Power.Apply, Sd->Power.Rollback, Sd->Power.ApplyFailureRegister));
  DEBUG ((DEBUG_INFO, "SD active VMC=%02x/%02x VMCH=%02x/%02x\n",
    Sd->Power.ActiveVmcControl, Sd->Power.ActiveVmcVoltage,
    Sd->Power.ActiveVmchControl, Sd->Power.ActiveVmchVoltage));
  DEBUG ((DEBUG_INFO, "SD fast=%r width=%u clock=%u max=%u samples=%u\n",
    Sd->FastSetup, Sd->BusWidth, Sd->ClockHz, Sd->MaximumClockHz, (UINT32)Sd->FastSamplesVerified));
  if (EFI_ERROR (Sd->Publish)) return;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  DEBUG ((DEBUG_INFO, "SD filesystem discovery: %r\n", Status));
  if (EFI_ERROR (Status)) return;
  for (UINTN I = 0; I < Count; I++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;
    EFI_FILE_PROTOCOL *Root = NULL, *File = NULL;
    UINT8 *Header;
    BOOLEAN Verified = FALSE;
    if (!IsOurSd (Handles[I])) continue;
    Found = TRUE;
    Status = gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
    if (!EFI_ERROR (Status)) Status = Fs->OpenVolume (Fs, &Root);
    if (EFI_ERROR (Status)) { DEBUG ((DEBUG_INFO, "SD OpenVolume: %r\n", Status)); continue; }
    EFI_HANDLE Target = Handles[I];
#ifdef OPPO_WINDOWS_LAB
    Status = OppoSdWinPe (Root, Sd);
    DEBUG ((DEBUG_INFO, OPPO_W_TAG " READ GATE=%r CMD %u INT %08x\n",
            Status, Sd->Counts.FailedCommand, Sd->Counts.FailedInterrupt));
    if (Status == EFI_SUCCESS) Status = WindowsAttach (Handles[I], Root, &Target);
    Root->Close (Root);
    Root = NULL;
    if (Status == EFI_SUCCESS)
      Status = gBS->HandleProtocol (Target, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
    if (Status == EFI_SUCCESS) Status = Fs->OpenVolume (Fs, &Root);
    DEBUG ((DEBUG_INFO, OPPO_W_TAG " VIRTUAL ESP %r\n", Status));
    if (Status != EFI_SUCCESS || !Root) break;
#endif
    Status = Root->Open (Root, &File, (CHAR16 *)BootFileName (), EFI_FILE_MODE_READ, 0);
    DEBUG ((DEBUG_INFO, "SD open %s: %r\n", BootFileName (), Status));
    if (!EFI_ERROR (Status)) {
      Header = AllocatePool (4096);
      Bytes = 4096;
      Status = Header == NULL ? EFI_OUT_OF_RESOURCES : File->Read (File, &Bytes, Header);
      DEBUG ((DEBUG_INFO, "SD file prefix: %r bytes=%u\n", Status, (UINT32)Bytes));
      if (!EFI_ERROR (Status) && Bytes >= 64 && Header[0] == 'M' && Header[1] == 'Z') {
        Pe = Le (Header + 0x3c, 4);
        if (Pe <= Bytes && Bytes - Pe >= 94 && Le (Header + Pe, 4) == 0x4550 &&
            Le (Header + Pe + 4, 2) == 0xaa64 && Le (Header + Pe + 24, 2) == 0x20b &&
            Le (Header + Pe + 92, 2) == 10) {
          Verified = TRUE;
          DEBUG ((DEBUG_INFO, "SD ARM64 UEFI header verified from physical media\n"));
        }
        else DEBUG ((DEBUG_INFO, "SD file header unsupported or outside prefix\n"));
      }
      if (Header != NULL) FreePool (Header);
      File->Close (File);
    }
#ifndef OPPO_WINDOWS_LAB
    if (Verified && FeaturePcdGet (PcdNativeSdFastReadLab) && !FeaturePcdGet (PcdNativeLinuxRamLab)) {
#ifdef OPPO_WINPE_LAB
      Status = OppoSdWinPe (Root, Sd);
      DEBUG ((DEBUG_INFO, "PE43 READ GATE=%r CMD %u INT %08x\n",
              Status, Sd->Counts.FailedCommand, Sd->Counts.FailedInterrupt));
      if (Status != EFI_SUCCESS) Verified = FALSE;
#elif defined (OPPO_SD_STREAM_LAB)
      OppoSdStreamLab (Root, Sd);
      Root->Close (Root);
      break;
#else
      OPPO_SD_BENCHMARK Benchmark;
      Status = BenchmarkSd (Root, &Benchmark);
      DEBUG ((DEBUG_INFO, "SD benchmark=%r bytes=%Lu KiBps=%Lu\n", Status, Benchmark.Bytes, Benchmark.KiBPerSecond));
      DEBUG ((DEBUG_INFO, "SD benchmark FNV=%016Lx ticks=%Lu Hz=%Lu\n",
              Benchmark.Hash, Benchmark.ElapsedTicks, Benchmark.CounterHz));
      if (EFI_ERROR (Status)) Verified = FALSE;
#endif
    }
#endif
    Root->Close (Root);
    if (Verified && FeaturePcdGet (PcdNativeSdBootLab)) {
      BootFromSd (Parent, Target);
      break; // At most one boot attempt, from this driver's SD device only.
    }
  }
  FreePool (Handles);
  if (!Found) DEBUG ((DEBUG_INFO, "SD has no readable FAT filesystem handle\n"));
  if (!FeaturePcdGet (PcdNativeSdBootLab))
    DEBUG ((DEBUG_INFO, "SD read lab finished; Windows not launched in this variant\n"));
}
