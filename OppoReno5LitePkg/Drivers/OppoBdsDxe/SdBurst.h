/* SPDX-License-Identifier: BSD-2-Clause */
/* Read-only, single-queue controls. The firmware never stores a reference
 * digest for the card. Compare each run with its peers, then check the
 * photographed digests independently against the ColorOS measurements. */
#ifndef OPPO_SD_BURST_H
#define OPPO_SD_BURST_H
typedef struct {
  UINT64 Hash, Rate[SD_PASSES], Wall[SD_PASSES];
  UINT64 Wait, Payload, Stop, File;
  UINT64 Median, MedianWall, P50, P95, P99, Max;
  UINT32 Passes, Requests, Sectors;
} SD_SERIES;

STATIC UINT64 MiddleRate (CONST UINT64 *Source)
{
  UINT64 Sorted[SD_PASSES];
  for (UINT32 I = 0; I < SD_PASSES; I++) {
    UINT32 J = I;
    while (J && Sorted[J - 1] > Source[I]) {
      Sorted[J] = Sorted[J - 1];
      J--;
    }
    Sorted[J] = Source[I];
  }
  return Sorted[SD_PASSES / 2];
}

STATIC UINT64 QuantileNs (CONST UINT64 *Sorted, UINT32 Count, UINT32 Percent, UINT64 Hz)
{
  UINT64 Ticks = Sorted[(Count * Percent + 99) / 100 - 1];
  return (Ticks / Hz) * 1000000000 + ((Ticks % Hz) * 1000000000 + Hz / 2) / Hz;
}

STATIC VOID Summarize (SD_SERIES *S, UINT64 *Pool, UINT64 Hz)
{
  // Sort the pooled raw ticks once, outside all measured intervals.
  for (UINT32 I = 1; I < S->Requests; I++) {
    UINT32 J = I;
    UINT64 T = Pool[I];
    while (J && Pool[J - 1] > T) {
      Pool[J] = Pool[J - 1];
      J--;
    }
    Pool[J] = T;
  }
  S->Median = MiddleRate (S->Rate);
  S->MedianWall = MiddleRate (S->Wall);
  S->P50 = QuantileNs (Pool, S->Requests, 50, Hz);
  S->P95 = QuantileNs (Pool, S->Requests, 95, Hz);
  S->P99 = QuantileNs (Pool, S->Requests, 99, Hz);
  S->Max = QuantileNs (Pool, S->Requests, 100, Hz);
}

STATIC EFI_STATUS Collect (SD_SERIES *S, UINT64 *Pool, CONST SD_MEASURE *M,
                           CONST SD_WORK *Work, UINT32 Kind, UINT64 Hz)
{
  UINT32 N = S->Passes;
  UINT32 Calls = Kind == 0 ? SD_SEQ_READS : Kind == 1 ? SD_RANDOM_READS : Kind == 2 ? 64 : 256;
  UINT64 KiB = (UINT64)Calls * (Kind == 0 ? 64U : Kind == 1 ? 4U : 1024U);
  if (N >= SD_PASSES || Kind >= SD_KINDS || M->Calls != Calls || S->Requests != N * Calls ||
      Calls > SD_RANDOM_READS || M->Sectors < KiB * 2 || M->Sectors > KiB * 2 + 4096 ||
      !M->ReadTicks || M->WallTicks < M->ReadTicks || !M->PayloadTicks ||
      (N && S->Hash != M->Hash)) return EFI_COMPROMISED_DATA;
  S->Hash = M->Hash;
  for (UINT32 I = 0; I < Calls; I++) Pool[S->Requests++] = Work->Sample[I];
  // Milli-KiB/s to compare a median with the direct-read reference.
  S->Rate[N] = (KiB * Hz * 1000 + M->ReadTicks / 2) / M->ReadTicks;
  S->Wall[N] = (KiB * Hz * 1000 + M->WallTicks / 2) / M->WallTicks;
  S->Sectors += M->Sectors;
  S->Wait += M->WaitTicks;
  S->Payload += M->PayloadTicks;
  S->Stop += M->StopTicks;
  S->File += M->FileTicks;
  S->Passes++;
  if (S->Passes == SD_PASSES) Summarize (S, Pool, Hz);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS BurstRun (EFI_FILE_PROTOCOL *Root, OPPO_SD_STATUS *Sd, CONST SD_MEASURE *Control,
                            SD_SERIES *Series, UINT64 Hz, UINT64 Begin, UINT32 *Stage)
{
  STATIC CONST volatile CHAR8 Marker[] = "OPPO_BURST_QD1_V1";
#ifdef OPPO_SD_DMA_LAB
  STATIC CONST volatile CHAR8 DmaId[] = "OPPO_RX_QD1_V1";
  if (DmaId[0] != 'O') return EFI_UNSUPPORTED;
#endif
  *Stage = 9;
  if (Marker[0] != 'O' || !Sd->SelectBurst || Sd->Burst || !Sd->Streaming ||
      !Sd->Rate.HighVerified || !Sd->Rate.Pending || Sd->ClockHz != Sd->Rate.HighHz ||
      !Hz || Hz > 1000000000) return EFI_UNSUPPORTED;
  SD_WORK *Work = AllocatePool (sizeof (*Work));
  if (!Work) return EFI_OUT_OF_RESOURCES;
  Work->Begin = Begin;
  StreamOffsets (Work->Offset);
  EFI_STATUS Status = Sd->SelectBurst ();
  if (Status != EFI_SUCCESS) goto Out;
  if (!Sd->Burst || !Sd->Streaming || !Sd->Counts.GroupedWords
#ifdef OPPO_SD_DMA_LAB
      || !Sd->Counts.RxVerified || Sd->Counts.RxBlocks != 4
#endif
      ) {
    Status = EFI_DEVICE_ERROR;
    goto Out;
  }
  // Match the 20 direct ColorOS passes. S/R/W interleaved, then L.
  for (UINT32 I = 0; I < SD_KINDS * SD_PASSES; I++) {
    UINT32 Kind = I < 3 * SD_PASSES ? I % 3 : 3;
    SD_MEASURE M;
    *Stage = 10 + I;
    UINT32 Old = Sd->Counts.Multiple;
    UINT32 Long = Sd->Counts.LongReads;
#ifdef OPPO_SD_DMA_LAB
    UINT32 Rx = Sd->Counts.RxBlocks;
#endif
    Status = MeasureFile (Root, Sd, Work, Kind, Hz, &M);
    if (Status != EFI_SUCCESS) break;
#ifdef OPPO_SD_DMA_LAB
    // A missing DMA transfer must never be counted as a fast pass.
    if (!Sd->Counts.RxVerified || Sd->Counts.RxHeld ||
        Sd->Counts.RxStarted != Sd->Counts.RxDone || Sd->Counts.RxDone != Sd->Counts.RxGuards ||
        Sd->Counts.RxBlocks - Rx != (Kind == 1 ? 0U : (Kind == 0 ? 32768U :
                                   (Kind == 2 ? 131072U : 524288U)))) {
      Status = EFI_COMPROMISED_DATA;
      break;
    }
#endif
    if (!Sd->Burst || !Sd->Streaming || !Sd->Rate.Pending || !Sd->Rate.HighVerified ||
        Sd->ClockHz != Sd->Rate.HighHz || Sd->BusWidth != 4 ||
        Sd->Counts.Multiple <= Old || Sd->Counts.Stops != Sd->Counts.Multiple ||
        Sd->Counts.StatusChecks < Sd->Counts.Stops || Sd->Counts.StopStatus != EFI_SUCCESS ||
        Sd->Counts.Largest > OPPO_SD_LONG_BLOCKS || Sd->Counts.FailedCommand ||
        Sd->Counts.FailedInterrupt || (Kind < 2 && (Control[Kind].Hash != M.Hash ||
        Sd->Counts.LongReads != Long))) {
      Status = EFI_COMPROMISED_DATA;
      break;
    }
    Status = Collect (&Series[Kind], Work->Pool[Kind], &M, Work, Kind, Hz);
    if (Status != EFI_SUCCESS) break;
    if (Kind >= 2)
      DEBUG ((DEBUG_INFO, "BURST %a PASS %u OF 5\n", Kind == 2 ? "WINDOW" : "LONG", Series[Kind].Passes));
  }
  if (Status == EFI_SUCCESS) *Stage = 30;
Out:
  FreePool (Work);
  return Status;
}

STATIC UINT64 MeanUs (UINT64 Ticks, UINT64 Hz, UINT32 Count)
{
  UINT64 Divisor = Hz * Count;
  return Divisor ? (Ticks * 1000000 + Divisor / 2) / Divisor : 0;
}

STATIC VOID BurstReport (CONST SD_SERIES *Series, CONST SD_MEASURE *Control,
                         CONST OPPO_SD_COUNTS *Counts, UINT64 Hz)
{
  STATIC CONST CHAR8 *CONST Name[] = {"S", "R", "W", "L"};
  DEBUG ((DEBUG_INFO, "FIVE PASSES KIBPS X1000 WITHFNV NS P50 P95 P99 MAX SECTORS CALLS\n"));
  for (UINT32 I = 0; I < SD_KINDS; I++) {
    CONST SD_SERIES *S = &Series[I];
    DEBUG ((DEBUG_INFO, "%a%u %Lu %Lu %Lu %Lu %Lu %Lu %u %u\n", Name[I], S->Passes,
            S->Median, S->MedianWall, S->P50, S->P95, S->P99, S->Max, S->Sectors, S->Requests));
  }
  for (UINT32 I = 0; I < SD_KINDS; I++) {
    CONST SD_SERIES *S = &Series[I];
    DEBUG ((DEBUG_INFO, "RUN %a %Lu %Lu %Lu %Lu %Lu FNV %016Lx\n", Name[I],
            S->Rate[0], S->Rate[1], S->Rate[2], S->Rate[3], S->Rate[4], S->Hash));
  }
  DEBUG ((DEBUG_INFO, "MEAN US FIRST DATA STOP FILE PER REQUEST\n"));
  for (UINT32 I = 0; I < 2; I++) {
    CONST SD_MEASURE *C = &Control[I + 4];
    CONST SD_SERIES *S = &Series[I];
    DEBUG ((DEBUG_INFO, "%a CTRL %Lu %Lu %Lu %u GROUP %Lu %Lu %Lu %Lu\n", Name[I],
            MeanUs (C->WaitTicks, Hz, C->Calls), MeanUs (C->PayloadTicks, Hz, C->Calls),
            MeanUs (C->StopTicks, Hz, C->Calls), C->FileUs, MeanUs (S->Wait, Hz, S->Requests),
            MeanUs (S->Payload, Hz, S->Requests), MeanUs (S->Stop, Hz, S->Requests),
            MeanUs (S->File, Hz, S->Requests)));
  }
  for (UINT32 I = 2; I < SD_KINDS; I++) {
    CONST SD_SERIES *S = &Series[I];
    DEBUG ((DEBUG_INFO, "%a GROUP %Lu %Lu %Lu %Lu\n", Name[I],
            MeanUs (S->Wait, Hz, S->Requests), MeanUs (S->Payload, Hz, S->Requests),
            MeanUs (S->Stop, Hz, S->Requests), MeanUs (S->File, Hz, S->Requests)));
  }
#ifdef OPPO_SD_DMA_LAB
  DEBUG ((DEBUG_INFO, "DMA PILOT %u STEP %u HOLD %u EVENT %08x SECTORS %u\n",
          Counts->RxVerified, Counts->RxStep, Counts->RxHeld, Counts->RxEvents, Counts->RxBlocks));
  DEBUG ((DEBUG_INFO, "DMA START %u DONE %u GUARD %u WAIT US %Lu COPY US %Lu\n",
          Counts->RxStarted, Counts->RxDone, Counts->RxGuards,
          MeanUs (Counts->RxWaitTicks, Hz, Counts->RxDone), MeanUs (Counts->RxCopyTicks, Hz, Counts->RxDone)));
#endif
  DEBUG ((DEBUG_INFO, "GROUP WORDS %u LONG %u LARGEST %u\n",
          Counts->GroupedWords, Counts->LongReads, Counts->Largest));
}
#endif
