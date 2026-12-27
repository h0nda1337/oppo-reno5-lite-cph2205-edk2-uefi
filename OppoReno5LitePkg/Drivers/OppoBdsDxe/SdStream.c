/* SPDX-License-Identifier: BSD-2-Clause */
/* QD1 read measurements for the isolated, read-only MSDC1 build. */
#if defined (OPPO_SD_STREAM_LAB) && !defined (OPPO_WINPE_LAB)
#include <Uefi.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/OppoSdStatus.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/TimerLib.h>

#ifdef OPPO_SD_PACE_LAB
#ifdef OPPO_SD_BURST_LAB
#define SD_TEST_NAME "SD BURST"
#else
#define SD_TEST_NAME "SD PACE"
#endif
#define SD_TEST_RUNS 6U
#else
#define SD_TEST_RUNS 4U
#ifdef OPPO_SD_RATE_LAB
#define SD_TEST_NAME "SD RATE"
#else
#define SD_TEST_NAME "SD STREAM"
#endif
#endif
#ifdef OPPO_SD_RATE_LAB
#define SD_RESET_FROM_STAGE 1U
#else
#define SD_RESET_FROM_STAGE 3U
#endif
#define SD_RANDOM_READS 512U
#define SD_SEQ_READS    256U
#define SD_STEP_BYTES   65536U
#define SD_RANDOM_BASE  (80U << 20)
#ifdef OPPO_SD_BURST_LAB
#define SD_REQUEST_MAX  (1U << 20)
#define SD_PASSES       5U
#define SD_KINDS        4U
#define SD_LAP_BUDGET   165U
#else
#define SD_REQUEST_MAX  SD_STEP_BYTES
#endif

typedef struct {
  UINT64 Hash, ReadTicks, WallTicks;
  UINT32 KiBps, WithHash, P50, P95, P99, Max;
  UINT32 Sectors, Calls;
#ifdef OPPO_SD_PACE_LAB
  UINT32 FileUs;
#ifdef OPPO_SD_BURST_LAB
  UINT64 WaitTicks, PayloadTicks, StopTicks, FileTicks;
#endif
#endif
} SD_MEASURE;

typedef struct {
  UINT32 Offset[SD_RANDOM_READS];
  UINT64 Sample[SD_RANDOM_READS];
#ifdef OPPO_SD_BURST_LAB
  UINT64 Begin;
  UINT64 Pool[SD_KINDS][SD_PASSES * SD_RANDOM_READS];
#endif
  UINT8 Bytes[SD_REQUEST_MAX];
} SD_WORK;

STATIC UINT32 StreamNext (UINT32 *State)
{
  UINT32 X = *State;
  X ^= X << 13;
  X ^= X >> 17;
  X ^= X << 5;
  return *State = X;
}

STATIC VOID StreamOffsets (UINT32 *Offsets)
{
  // Keep positions and order identical to scripts/sd_coloros_read.c.
  UINT32 State = 0x22056779U;
  for (UINT32 I = 0; I < SD_RANDOM_READS; I++)
    Offsets[I] = SD_RANDOM_BASE + I * (256U << 10) + (StreamNext (&State) % 64U) * 4096U;
  for (UINT32 I = SD_RANDOM_READS - 1; I > 0; I--) {
    UINT32 J = StreamNext (&State) % (I + 1);
    UINT32 Temp = Offsets[I];
    Offsets[I] = Offsets[J];
    Offsets[J] = Temp;
  }
}

STATIC UINT32 StreamLatency (SD_WORK *Work, UINT32 Count, UINT32 Percent, UINT64 Hz)
{
  UINT32 Index = (Count * Percent + 99) / 100 - 1;
  return (UINT32)((Work->Sample[Index] * 1000000 + Hz / 2) / Hz);
}

STATIC EFI_STATUS MeasureFile (EFI_FILE_PROTOCOL *Root, OPPO_SD_STATUS *Sd, SD_WORK *Work,
                               UINT32 Kind, UINT64 Hz, SD_MEASURE *Out)
{
  BOOLEAN Random = Kind == 1;
  UINT32 Count = Random ? SD_RANDOM_READS : SD_SEQ_READS;
  UINT32 Size = Random ? 4096 : SD_STEP_BYTES;
#ifdef OPPO_SD_BURST_LAB
  if (Kind >= SD_KINDS) return EFI_INVALID_PARAMETER;
  if (Kind >= 2) {
    Count = Kind == 2 ? 64U : 256U;
    Size = SD_REQUEST_MAX;
  }
#endif
  UINT64 KiB = (UINT64)Size * Count / 1024;
  EFI_FILE_PROTOCOL *File = NULL;
  EFI_STATUS Status = Root->Open (Root, &File, L"\\sources\\boot.wim", EFI_FILE_MODE_READ, 0);
  if (Status != EFI_SUCCESS) return Status;
  if (!File || !File->Close) return EFI_DEVICE_ERROR;
  if (!File->Read || (Random && !File->SetPosition)) {
    File->Close (File);
    return EFI_UNSUPPORTED;
  }
#ifdef OPPO_SD_BURST_LAB
  if (Kind == 2) {
    Status = File->SetPosition ? File->SetPosition (File, 208U << 20) : EFI_UNSUPPORTED;
    if (Status != EFI_SUCCESS) {
      File->Close (File);
      return Status;
    }
  }
  OPPO_SD_COUNTS StartPhase = Sd->Counts;
  BOOLEAN Grouped = Sd->Burst;
#endif
  UINT32 Previous = Sd->Counts.Sectors;
#ifdef OPPO_SD_PACE_LAB
  UINT64 PreviousIo = Sd->Counts.IoTicks;
#endif
  BOOLEAN Streaming = Sd->Streaming;
  *Out = (SD_MEASURE){.Hash = 14695981039346656037ULL};
  UINT64 Start = GetPerformanceCounter ();
  for (UINT32 I = 0; I < Count; I++) {
#ifdef OPPO_SD_BURST_LAB
    if (GetPerformanceCounter () - Work->Begin >= Hz * SD_LAP_BUDGET) {
      Status = EFI_TIMEOUT;
      break;
    }
    if (Grouped != Sd->Burst) {
      Status = EFI_DEVICE_ERROR;
      break;
    }
#endif
    UINTN Bytes = Size;
    UINT64 At = GetPerformanceCounter ();
    if (Random) Status = File->SetPosition (File, Work->Offset[I]);
    if (Status == EFI_SUCCESS) Status = File->Read (File, &Bytes, Work->Bytes);
    UINT64 Elapsed = GetPerformanceCounter () - At;
    if (Status != EFI_SUCCESS) break;
    if (Bytes != Size) { Status = EFI_BAD_BUFFER_SIZE; break; }
    if (!Elapsed || Elapsed > Hz * 90 || Streaming != Sd->Streaming) {
      Status = EFI_DEVICE_ERROR;
      break;
    }
    Work->Sample[I] = Elapsed;
    Out->ReadTicks += Elapsed;
    Out->Calls++;
    for (UINTN J = 0; J < Bytes; J++)
      Out->Hash = (Out->Hash ^ Work->Bytes[J]) * 1099511628211ULL;
  }
  Out->WallTicks = GetPerformanceCounter () - Start;
  if (Sd->Counts.Sectors >= Previous) Out->Sectors = Sd->Counts.Sectors - Previous;
  EFI_STATUS Closed = File->Close (File);
  if (Status != EFI_SUCCESS) return Status;
  if (Closed != EFI_SUCCESS) return Closed;
  if (Out->ReadTicks > Out->WallTicks || Out->WallTicks > Hz * 90 ||
      Out->Sectors < KiB * 2) return EFI_NOT_READY;
#ifdef OPPO_SD_PACE_LAB
  // Include seeking and all work outside OppoMsdcRead except the hash.
  // The handle is already open. Compare elapsed ticks only within one run.
  UINT64 Io = Sd->Counts.IoTicks - PreviousIo;
  if (!Io || Io > Out->ReadTicks) return EFI_DEVICE_ERROR;
  Out->FileUs = (UINT32)(((Out->ReadTicks - Io) * 1000000 + Count * Hz / 2) / (Count * Hz));
#endif
#ifdef OPPO_SD_BURST_LAB
  if (Grouped != Sd->Burst) return EFI_DEVICE_ERROR;
  Out->WaitTicks = Sd->Counts.ToFirst - StartPhase.ToFirst;
  Out->PayloadTicks = Sd->Counts.Payload - StartPhase.Payload;
  Out->StopTicks = Sd->Counts.Finish - StartPhase.Finish;
  Out->FileTicks = Out->ReadTicks - Io;
  if (Out->WaitTicks > Io || Out->PayloadTicks > Io - Out->WaitTicks ||
      Out->StopTicks > Io - Out->WaitTicks - Out->PayloadTicks ||
      (Grouped && Sd->Counts.GroupedWords - StartPhase.GroupedWords != (UINT64)Out->Sectors * 128))
    return EFI_COMPROMISED_DATA;
#endif
  // Sort only after taking both timings. Nearest rank, rounded microseconds.
  for (UINT32 I = 1; I < Count; I++) {
    UINT64 V = Work->Sample[I];
    UINT32 J = I;
    while (J > 0 && Work->Sample[J - 1] > V) {
      Work->Sample[J] = Work->Sample[J - 1];
      J--;
    }
    Work->Sample[J] = V;
  }
  Out->P50 = StreamLatency (Work, Count, 50, Hz);
  Out->P95 = StreamLatency (Work, Count, 95, Hz);
  Out->P99 = StreamLatency (Work, Count, 99, Hz);
  Out->Max = StreamLatency (Work, Count, 100, Hz);
  Out->KiBps = (UINT32)(KiB * Hz / Out->ReadTicks);
  Out->WithHash = (UINT32)(KiB * Hz / Out->WallTicks);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS StreamRun (EFI_FILE_PROTOCOL *Root, OPPO_SD_STATUS *Sd, SD_MEASURE Result[SD_TEST_RUNS],
                             OPPO_SD_COUNTS *Counts, UINT64 *Hz, UINT32 *Stage)
{
  UINT64 First, Last;
  *Stage = 0;
  if (!Root || !Root->Open || !Sd || !Sd->SelectStream || !Sd->FastSamplesVerified ||
      Sd->Streaming || Sd->BusWidth != 4 || Sd->ClockHz != 13000000 ||
      Sd->FastSetup != EFI_SUCCESS || Sd->Publish != EFI_SUCCESS)
    return EFI_UNSUPPORTED;
#ifdef OPPO_SD_RATE_LAB
  STATIC CONST volatile CHAR8 Mode[] = "OPPO_BDS_RATE_V1";
  if (Mode[0] != 'O' || !Sd->SelectRate) return EFI_UNSUPPORTED;
#endif
#ifdef OPPO_SD_PACE_LAB
  STATIC CONST volatile CHAR8 Pace[] = "OPPO_BDS_PACE_V1";
  if (Pace[0] != 'O' || !Sd->SelectHigh) return EFI_UNSUPPORTED;
#endif
  *Hz = GetPerformanceCounterProperties (&First, &Last);
  if (First != 0 || Last != MAX_UINT64 || !*Hz || *Hz > 1000000000)
    return EFI_UNSUPPORTED;
  SD_WORK *Work = AllocatePool (sizeof (*Work));
  if (!Work) return EFI_OUT_OF_RESOURCES;
#ifdef OPPO_SD_BURST_LAB
  Work->Begin = GetPerformanceCounter ();
#endif
  StreamOffsets (Work->Offset);
  EFI_STATUS Status = EFI_NOT_STARTED;
  for (UINT32 I = 0; I < SD_TEST_RUNS; I++) {
#ifdef OPPO_SD_RATE_LAB
    if (I == 0) {
      *Stage = 1;
      Status = Sd->SelectStream (TRUE);
      if (Status != EFI_SUCCESS) break;
      if (!Sd->Streaming) { Status = EFI_DEVICE_ERROR; break; }
    }
#endif
    if (I == 2) {
      *Stage = 3;
#ifdef OPPO_SD_RATE_LAB
      Status = Sd->SelectRate ();
      if (Status == EFI_SUCCESS && (!Sd->Rate.Verified || !Sd->Rate.Pending ||
#ifdef OPPO_SD_PACE_LAB
          (Sd->ClockHz != 25000000 && Sd->ClockHz != 22750000 && Sd->ClockHz != 24000000) ||
#else
          (Sd->ClockHz != 25000000 && Sd->ClockHz != 22750000) ||
#endif
          Sd->ClockHz != Sd->Rate.ActiveHz)) Status = EFI_DEVICE_ERROR;
#else
      Status = Sd->SelectStream (TRUE);
#endif
      if (Status != EFI_SUCCESS) break;
      if (!Sd->Streaming) { Status = EFI_DEVICE_ERROR; break; }
    }
#ifdef OPPO_SD_PACE_LAB
    if (I == 4) {
      *Stage = 6;
      Status = Sd->SelectHigh ();
      if (Status != EFI_SUCCESS) break;
      if (!Sd->Streaming || !Sd->Rate.Pending || !Sd->Rate.HighVerified ||
          Sd->Rate.Switch != EFI_SUCCESS || Sd->Rate.Selected != 1 ||
          Sd->ClockHz != Sd->Rate.HighHz || Sd->ClockHz != Sd->Rate.ActiveHz * 2U ||
          (Sd->ClockHz != 50000000 && Sd->ClockHz != 48000000 && Sd->ClockHz != 45500000)) {
        Status = EFI_DEVICE_ERROR;
        break;
      }
    }
#endif
    *Stage = I + 1 + I / 2;
    UINT32 Multiple = Sd->Counts.Multiple;
    Status = MeasureFile (Root, Sd, Work, (BOOLEAN)(I & 1), *Hz, &Result[I]);
    if (Status != EFI_SUCCESS) break;
    BOOLEAN Batch = I >= 2;
#ifdef OPPO_SD_RATE_LAB
    Batch = TRUE;
#endif
    if ((I >= 2 && Result[I].Hash != Result[I - 2].Hash) ||
        (Batch && (!Sd->Streaming || Sd->Counts.Multiple <= Multiple ||
                   Sd->Counts.Multiple != Sd->Counts.Stops ||
                   Sd->Counts.StatusChecks < Sd->Counts.Multiple || Sd->Counts.StopStatus != EFI_SUCCESS))) {
      Status = EFI_COMPROMISED_DATA;
      break;
    }
  }
  *Counts = Sd->Counts;
  FreePool (Work);
  return Status;
}

#ifdef OPPO_SD_BURST_LAB
#include "SdBurst.h"
#endif

VOID OppoSdStreamLab (EFI_FILE_PROTOCOL *Root, OPPO_SD_STATUS *Sd)
{
  SD_MEASURE Result[SD_TEST_RUNS] = {0};
  OPPO_SD_COUNTS Counts = {0};
  UINT32 Stage;
  UINT64 Hz = 0;
  DEBUG ((DEBUG_INFO, SD_TEST_NAME " READING WIM. WAIT FOR RESULT\n"));
#ifdef OPPO_SD_BURST_LAB
  SD_SERIES Series[SD_KINDS] = {0};
  UINT64 Begin = GetPerformanceCounter ();
#endif
  EFI_STATUS Status = StreamRun (Root, Sd, Result, &Counts, &Hz, &Stage);
#ifdef OPPO_SD_BURST_LAB
  if (Status == EFI_SUCCESS) {
    Status = BurstRun (Root, Sd, Result, Series, Hz, Begin, &Stage);
    Counts = Sd->Counts;
  }
#endif
  EFI_STATUS Fallback = Stage >= SD_RESET_FROM_STAGE ? Sd->SelectStream (FALSE) : EFI_NOT_STARTED;
  if (Status == EFI_SUCCESS && (Fallback != EFI_SUCCESS || Sd->Streaming ||
#ifdef OPPO_SD_BURST_LAB
      Sd->Burst ||
#endif
      !Sd->FastSamplesVerified || Sd->ClockHz != 13000000 || Sd->BusWidth != 4))
    Status = EFI_DEVICE_ERROR;
#ifdef OPPO_SD_RATE_LAB
  OPPO_SD_RATE Missing = {.Query = EFI_NOT_STARTED, .Restore = EFI_NOT_STARTED};
#ifdef OPPO_SD_PACE_LAB
  Missing.Switch = EFI_NOT_STARTED;
#endif
  CONST OPPO_SD_RATE *Rate = Sd ? &Sd->Rate : &Missing;
  if (Status == EFI_SUCCESS && (Rate->Pending || Rate->Restore != EFI_SUCCESS))
    Status = EFI_DEVICE_ERROR;
#endif
  DEBUG ((DEBUG_INFO, SD_TEST_NAME " %r STAGE %u BACK %r HZ %Lu\n", Status, Stage, Fallback, Hz));
#ifdef OPPO_SD_RATE_LAB
  DEBUG ((DEBUG_INFO, "MUX %u INPUT %u SD %u VERIFY %u RESTORE %r\n",
          Rate->Source, Rate->ParentHz, Rate->ActiveHz, Rate->Verified, Rate->Restore));
  DEBUG ((DEBUG_INFO, "MSDC %08x %08x %08x MAIN %08x %08x %08x\n",
          Rate->Msdc.Control, Rate->Msdc.Rate, Rate->Msdc.Power,
          Rate->Main.Control, Rate->Main.Rate, Rate->Main.Power));
  DEBUG ((DEBUG_INFO, "QUERY %r MODES %02x SEL %u VER %u BUSY %02x\n",
          Rate->Query, Rate->Functions, Rate->Selection, Rate->Version, Rate->Busy));
#ifdef OPPO_SD_PACE_LAB
  DEBUG ((DEBUG_INFO, "HIGH %r SEL %u HZ %u VERIFY %u\n",
          Rate->Switch, Rate->Selected, Rate->HighHz, Rate->HighVerified));
#endif
#endif
  DEBUG ((DEBUG_INFO, "KIBPS WITHFNV US P50 P95 P99 MAX SECTORS CALLS\n"));
  for (UINT32 I = 0; I < SD_TEST_RUNS; I++) {
    SD_MEASURE *R = &Result[I];
#ifdef OPPO_SD_RATE_LAB
    UINT32 Label = I < 2 ? 13000 : Rate->ActiveHz / 1000; // kHz
#ifdef OPPO_SD_PACE_LAB
    if (I >= 4) Label = Rate->HighHz / 1000;
#endif
#else
    UINT32 Label = I < 2 ? 17U : 18U;
#endif
    DEBUG ((DEBUG_INFO, "%a%u %u %u %u %u %u %u %u %u\n", (I & 1) ? "R" : "S",
            Label, R->KiBps, R->WithHash, R->P50, R->P95, R->P99, R->Max,
            R->Sectors, R->Calls));
  }
#ifdef OPPO_SD_PACE_LAB
  DEBUG ((DEBUG_INFO, "FILE US %u %u %u %u %u %u\n", Result[0].FileUs, Result[1].FileUs,
          Result[2].FileUs, Result[3].FileUs, Result[4].FileUs, Result[5].FileUs));
  DEBUG ((DEBUG_INFO, "FNV S %016Lx %016Lx %016Lx\n", Result[0].Hash, Result[2].Hash, Result[4].Hash));
  DEBUG ((DEBUG_INFO, "FNV R %016Lx %016Lx %016Lx\n", Result[1].Hash, Result[3].Hash, Result[5].Hash));
#else
  DEBUG ((DEBUG_INFO, "FNV S %016Lx %016Lx\n", Result[0].Hash, Result[2].Hash));
  DEBUG ((DEBUG_INFO, "FNV R %016Lx %016Lx\n", Result[1].Hash, Result[3].Hash));
#endif
#ifdef OPPO_SD_BURST_LAB
  BurstReport (Series, Result, &Counts, Hz);
#endif
  DEBUG ((DEBUG_INFO, "CMD17 %u CMD18 %u STOP %u CHECK %u\n",
          Counts.Single, Counts.Multiple, Counts.Stops, Counts.StatusChecks));
  DEBUG ((DEBUG_INFO, "FIFO %u EMPTY %u END %r\n",
          Counts.FifoDrains, Counts.FifoEmpty, Counts.StopStatus));
  DEBUG ((DEBUG_INFO, "FAULT CMD %u INT %08x\n", Counts.FailedCommand, Counts.FailedInterrupt));
  DEBUG ((DEBUG_INFO, SD_TEST_NAME " END\n"));
}
#endif
