/* SPDX-License-Identifier: BSD-2-Clause */
// The Windows profiles share the same read-only SD gate, but open
// different files. All subsequent firmware reads retain this profile.
#include "WindowsTag.h"
#ifdef OPPO_WINDOWS_LAB
#define OPPO_W_KIND   "GPT"
#if defined (OPPO_WINDOWS_TOUCH_LAB)
#define OPPO_W_PREFIX L"\\EFI\\OPPO\\W11LAB48\\PART00.BIN"
#elif defined (OPPO_WINDOWS_PORT_LAB)
#define OPPO_W_PREFIX L"\\EFI\\OPPO\\W11LAB47\\PART00.BIN"
#else
#define OPPO_W_PREFIX L"\\EFI\\OPPO\\W11LAB46\\PART00.BIN"
#endif
#else
#define OPPO_W_KIND   "WIM"
#define OPPO_W_PREFIX L"\\sources\\boot.wim"
#endif
STATIC BOOLEAN WinPeRxHealthy (CONST OPPO_SD_STATUS *Sd)
{
  CONST OPPO_SD_COUNTS *N = &Sd->Counts;
  return Sd->Streaming && Sd->Burst && Sd->FastSamplesVerified && Sd->BusWidth == 4 &&
         Sd->Rate.Pending && Sd->Rate.Verified && Sd->Rate.Source == 4 &&
         Sd->Rate.ParentHz == 192000000 && Sd->Rate.ActiveHz == 24000000 &&
         Sd->Rate.Switch == EFI_SUCCESS && Sd->Rate.Selected == 1 &&
         Sd->Rate.HighVerified && Sd->Rate.HighHz == 48000000 && Sd->ClockHz == 48000000 &&
         N->RxVerified && !N->RxHeld && N->RxStep == 7 &&
         N->RxDone == N->RxStarted && N->RxGuards == N->RxDone &&
         !N->FailedCommand && !N->FailedInterrupt && N->StopStatus == EFI_SUCCESS &&
         N->Multiple == N->Stops && N->StatusChecks >= N->Multiple;
}

STATIC EFI_STATUS WinPePrefix (EFI_FILE_PROTOCOL *File, OPPO_SD_STATUS *Sd, UINT8 *Buffer,
                               BOOLEAN Dma, UINT64 *Fingerprint, UINT64 *Elapsed)
{
  CONST UINT8 *Header = Buffer + SIZE_1MB;
  EFI_STATUS Status = File->SetPosition (File, 0);
  if (Status != EFI_SUCCESS) return Status;
  UINT64 Ticks = 0, Hash = 14695981039346656037ULL;
  for (UINTN Part = 0; Part < 16; ++Part) {
    UINTN Bytes = SIZE_1MB;
    UINT64 Begin = GetPerformanceCounter ();
    Status = File->Read (File, &Bytes, Buffer);
    Ticks += GetPerformanceCounter () - Begin;
    if (Status != EFI_SUCCESS) return Status;
    if (Bytes != SIZE_1MB || (!Part && CompareMem (Buffer, Header, SIZE_4KB)))
      return EFI_COMPROMISED_DATA;
    if (Dma && !WinPeRxHealthy (Sd)) return EFI_DEVICE_ERROR;
    for (UINTN I = 0; I < Bytes; ++I) Hash = (Hash ^ Buffer[I]) * 1099511628211ULL;
  }
  *Fingerprint = Hash;
  *Elapsed = Ticks;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS WinPeCheckWim (EFI_FILE_PROTOCOL *File, OPPO_SD_STATUS *Sd, UINT8 *Buffer)
{
  UINT64 First, Last, Ticks, Hash, Reference;
  UINT64 Hz = GetPerformanceCounterProperties (&First, &Last);
  if (First != 0 || Last != MAX_UINT64 || Hz == 0 || Hz > 1000000000)
    return EFI_UNSUPPORTED;

  // Read a reference header over CMD17 before the clock or I/O path changes.
  UINT8 *Header = Buffer + SIZE_1MB;
  UINTN Bytes = SIZE_4KB;
  EFI_STATUS Status = File->Read (File, &Bytes, Header);
  if (Status != EFI_SUCCESS) return Status;
#ifdef OPPO_WINDOWS_LAB
  if (Bytes != SIZE_4KB || Header[450] != 0xee || Header[510] != 0x55 ||
      Header[511] != 0xaa || CompareMem (Header + 512, "EFI PART", 8))
    return EFI_COMPROMISED_DATA;
#else
  if (Bytes != SIZE_4KB || CompareMem (Header, "MSWIM\0\0\0", 8)) return EFI_COMPROMISED_DATA;
#endif
  Status = Sd->SelectStream (TRUE);
  if (Status == EFI_SUCCESS) Status = Sd->SelectRate ();
  // Compare the complete prefix with an independent default-speed PIO
  // pass. FAT still owns the handle. Never start the loader on disagreement.
  if (Status == EFI_SUCCESS && (Sd->ClockHz != 24000000 || !Sd->Rate.Verified))
    Status = EFI_UNSUPPORTED;
  if (Status == EFI_SUCCESS) Status = WinPePrefix (File, Sd, Buffer, FALSE, &Reference, &Ticks);
  if (Status == EFI_SUCCESS) Status = Sd->SelectHigh ();
  if (Status == EFI_SUCCESS) Status = Sd->SelectBurst ();
  DEBUG ((DEBUG_INFO, OPPO_W_TAG " SD HZ %u WIDTH %u HIGH %u PILOT %u SETUP %r\n",
          Sd->ClockHz, Sd->BusWidth, (UINT32)Sd->Rate.HighVerified, (UINT32)Sd->Counts.RxVerified, Status));
  if (Status != EFI_SUCCESS) return Status;
  if (!WinPeRxHealthy (Sd) || Sd->Counts.RxStarted != 1 || Sd->Counts.RxBlocks != 4)
    return EFI_DEVICE_ERROR;

  // Only the 16 x 1 MiB accelerated file reads are timed for the report.
  Status = WinPePrefix (File, Sd, Buffer, TRUE, &Hash, &Ticks);
  if (Status != EFI_SUCCESS) return Status;
  if (Hash != Reference) {
    DEBUG ((DEBUG_ERROR, OPPO_W_TAG " " OPPO_W_KIND " MISMATCH PIO %016Lx DMA %016Lx\n", Reference, Hash));
    return EFI_COMPROMISED_DATA;
  }
  if (!Ticks || Sd->Counts.RxStarted <= 1 || Sd->Counts.RxBlocks <= 4)
    return EFI_DEVICE_ERROR;
  DEBUG ((DEBUG_INFO, OPPO_W_TAG " " OPPO_W_KIND " KIBPS %Lu FNV %016Lx DMA %u DONE %u GUARD %u\n",
          (16384ULL * Hz) / Ticks, Hash, Sd->Counts.RxStarted, Sd->Counts.RxDone, Sd->Counts.RxGuards));
  return EFI_SUCCESS;
}

STATIC EFI_STATUS OppoSdWinPe (EFI_FILE_PROTOCOL *Root, OPPO_SD_STATUS *Sd)
{
  if (Sd->Initialize != EFI_SUCCESS || Sd->Publish != EFI_SUCCESS || Sd->FastSetup != EFI_SUCCESS ||
      !Sd->FastSamplesVerified || Sd->BusWidth != 4 || Sd->ClockHz != 13000000 ||
      Sd->Streaming || !Sd->SelectStream || !Sd->SelectRate || !Sd->SelectHigh || !Sd->SelectBurst)
    return EFI_UNSUPPORTED;
  EFI_FILE_PROTOCOL *File = NULL;
  EFI_STATUS Status = Root->Open (Root, &File, OPPO_W_PREFIX, EFI_FILE_MODE_READ, 0);
  if (Status != EFI_SUCCESS) return Status;
  UINT8 *Buffer = AllocatePool (SIZE_1MB + SIZE_4KB);
  Status = Buffer ? WinPeCheckWim (File, Sd, Buffer) : EFI_OUT_OF_RESOURCES;
  if (Buffer) FreePool (Buffer);
  EFI_STATUS Close = File->Close (File);
  return Status == EFI_SUCCESS ? Close : Status;
}
