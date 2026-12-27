/* SPDX-License-Identifier: BSD-2-Clause */
/* Original PIO implementation from the MSDC register contract and SD protocol.
 * Only this controller's register offsets are accepted by the injected backend.
 * The board must supply a verified 26 MHz source, pads and 3 V SD rails.
 * The DMA receive experiment has its own build flag. There is no card write,
 * erase, tuning or signaling voltage switch.
 */
#include <Library/OppoMsdcLib.h>

#define CFG       0x00
#define IOCON     0x04
#define PS        0x08
#define INT       0x0c
#define INTEN     0x10
#define FIFO      0x14
#define RXDATA    0x1c
#define SDC_CFG   0x30
#define CMD       0x34
#define ARG       0x38
#define STS       0x3c
#define RESP0     0x40
#define BLK_NUM   0x50
#define CFG_RST   (1U << 2)
#define CFG_STABLE (1U << 7)
#define CMD_READY (1U << 8)
#define CMD_TIMEOUT (1U << 9)
#define CMD_CRC   (1U << 10)
#define DATA_DONE OPPO_SD_DATA_DONE
#define DATA_TIMEOUT OPPO_SD_DATA_TIMEOUT
#define DATA_CRC  OPPO_SD_DATA_CRC
#define CMD_EVENTS (CMD_READY | CMD_TIMEOUT | CMD_CRC)
#define DATA_EVENTS OPPO_SD_DATA_EVENTS
#define FIFO_CLEAR (1U << 31)
#define R1_ERRORS 0xfff98008U

STATIC UINT32 Rd (OPPO_MSDC *C, UINT32 Offset)
{ return C->Io.Read32 (C->Io.Context, Offset); }
STATIC VOID Wr (OPPO_MSDC *C, UINT32 Offset, UINT32 Value)
{ C->Io.Write32 (C->Io.Context, Offset, Value); }
STATIC VOID Delay (OPPO_MSDC *C, UINT32 Us)
{ C->Io.DelayUs (C->Io.Context, Us); }

STATIC EFI_STATUS WaitBits (OPPO_MSDC *C, UINT32 Offset, UINT32 Mask,
                           UINT32 Expected, UINT32 LimitUs)
{
  for (UINT32 Time = 0; Time < LimitUs; Time += 10) {
    if ((Rd (C, Offset) & Mask) == Expected) return EFI_SUCCESS;
    Delay (C, 10);
  }
  return EFI_TIMEOUT;
}

STATIC EFI_STATUS EmptyFifo (OPPO_MSDC *C)
{
  Wr (C, FIFO, FIFO_CLEAR);
  return WaitBits (C, FIFO, FIFO_CLEAR, 0, 10000);
}

STATIC EFI_STATUS Clock (OPPO_MSDC *C, UINT32 Divisor)
{
  // Legacy SDR: zero divides input by2; nonzero divides by4*divisor.
  // Rates below use the startup 26 MHz source. Labs with a different
  // parent replace ClockHz after validating both controller and mux.
  UINT32 Value = Rd (C, CFG);
  Value &= ~((0x7fffU << 8) | CFG_RST);
  Value |= (Divisor << 8) | 0x0bU; // SD mode, continuous clock, PIO.
  Wr (C, CFG, Value);
  EFI_STATUS Status = WaitBits (C, CFG, CFG_STABLE, CFG_STABLE, 100000);
  if (!EFI_ERROR (Status) && (Rd (C, CFG) & (0x7fffU << 8)) != Divisor << 8)
    Status = EFI_DEVICE_ERROR;
  C->ClockHz = EFI_ERROR (Status) ? 0 : Divisor == 0 ? 13000000 : 26000000 / (4 * Divisor);
  return Status;
}

STATIC EFI_STATUS SendCommand (OPPO_MSDC *C, UINT32 Opcode, UINT32 Argument,
                              UINT32 ResponseType, UINT32 DataBytes, UINT32 Response[4])
{
  UINT32 Busy = (Opcode == 0 || Opcode == 13) ? 2 : 3;
  UINT32 Type = Opcode == 18 ? 2U : 1U;
  UINT32 Stop = Opcode == 12 ? (1U << 14) : 0U;
  EFI_STATUS Status = WaitBits (C, STS, Busy, 0, 100000);
  if (EFI_ERROR (Status)) return Status;
  C->LastCommand = Opcode;
  Wr (C, INT, CMD_EVENTS);
  Wr (C, ARG, Argument);
#ifdef OPPO_SD_STREAM_LAB
  if (Opcode == 18) C->Counts.Multiple++;
  else if (Opcode == 17) C->Counts.Single++;
#endif
  Wr (C, CMD, Opcode | (ResponseType << 7) | Stop |
      (DataBytes ? (Type << 11) | (DataBytes << 16) : 0));
  UINT32 Step = 10;
#ifdef OPPO_SD_PACE_LAB
  // At 48 MHz x4 the FIFO can fill in about 5 us. Poll promptly for
  // responses while using either accelerated clock, with the same timeout.
  if (C->Stream && C->ClockHz > 13000000) Step = 1;
#endif
  for (UINT32 Time = 0; Time < 100000; Time += Step) {
    UINT32 Events = Rd (C, INT) & CMD_EVENTS;
    C->LastInterrupt = Events;
    if (Events) {
      Wr (C, INT, Events);
      if (Events & CMD_TIMEOUT) return EFI_TIMEOUT;
      if (Events & CMD_CRC) return EFI_CRC_ERROR;
      if (ResponseType == 2) {
        for (UINT32 I = 0; I < 4; I++) Response[I] = Rd (C, RESP0 + (3 - I) * 4);
      } else if (ResponseType != 0) Response[0] = Rd (C, RESP0);
      if (ResponseType == 7)
        return WaitBits (C, PS, 1U << 16, 1U << 16, 500000);
      return EFI_SUCCESS;
    }
    Delay (C, Step);
  }
  return EFI_TIMEOUT;
}

STATIC EFI_STATUS Command (OPPO_MSDC *C, UINT32 Opcode, UINT32 Argument,
                          UINT32 ResponseType, BOOLEAN Data, UINT32 Response[4])
{ return SendCommand (C, Opcode, Argument, ResponseType, Data ? 512U : 0U, Response); }

STATIC EFI_STATUS ReadData (OPPO_MSDC *C, UINT8 *Destination, UINT32 Bytes)
{
  UINT32 Copied = 0;
  BOOLEAN Done = FALSE;
#ifdef OPPO_SD_BURST_LAB
  if (C->Stream && C->Drain) {
    C->LastInterrupt = 0;
    EFI_STATUS Status = C->Drain (C, Destination, Bytes);
    if (C->LastInterrupt & DATA_EVENTS) Wr (C, INT, C->LastInterrupt & DATA_EVENTS);
    return Status;
  }
#endif
  for (UINT32 Poll = 0; Poll < 100000; Poll++) {
    UINT32 Events = Rd (C, INT) & DATA_EVENTS;
    C->LastInterrupt = Events;
    if (Events & (DATA_TIMEOUT | DATA_CRC)) {
      Wr (C, INT, Events);
      return Events & DATA_CRC ? EFI_CRC_ERROR : EFI_TIMEOUT;
    }
    if (Events & DATA_DONE) Done = TRUE;
    UINT32 Available = Rd (C, FIFO) & 0xff;
#ifdef OPPO_SD_STREAM_LAB
    BOOLEAN Progress = Available >= 4;
    if (C->Stream) {
      if (Available > 128 || Available > Bytes - Copied) return EFI_DEVICE_ERROR;
#ifdef OPPO_SD_BURST_LAB
      if (Progress && !Copied && C->Ticks) C->FirstWord = C->Ticks ();
#endif
      if (Progress) C->Counts.FifoDrains++;
      else if (Copied != Bytes) C->Counts.FifoEmpty++;
    }
#endif
    while (Available >= 4 && Copied < Bytes) {
      UINT32 Value = Rd (C, RXDATA);
      for (UINT32 I = 0; I < 4; I++) Destination[Copied + I] = (UINT8)(Value >> (I * 8));
      Copied += 4; Available -= 4;
    }
    if (Copied == Bytes && Done) {
      // Include errors reported with completion or the last FIFO drain.
      Events = Rd (C, INT) & DATA_EVENTS; C->LastInterrupt = Events;
      Wr (C, INT, DATA_EVENTS);
      if (Events & DATA_CRC) return EFI_CRC_ERROR;
      if (Events & DATA_TIMEOUT) return EFI_TIMEOUT;
      return EFI_SUCCESS;
    }
#ifdef OPPO_SD_STREAM_LAB
    if (C->Stream) {
      // A 128-byte FIFO holds under 20 us of payload at 13 MHz x4.
      // Recheck promptly after progress. Even a stalled FIFO has a hard poll cap.
#ifdef OPPO_SD_PACE_LAB
      if (!Progress) Delay (C, C->ClockHz > 13000000 ? 1 : 2);
#else
      if (!Progress) Delay (C, 2);
#endif
      continue;
    }
#endif
    Delay (C, 10);
  }
  return EFI_TIMEOUT;
}

STATIC EFI_STATUS R1 (OPPO_MSDC *C, UINT32 Opcode, UINT32 Argument, UINT32 Type)
{
  UINT32 Response[4];
  EFI_STATUS Status = Command (C, Opcode, Argument, Type, FALSE, Response);
  if (!EFI_ERROR (Status) && (Response[0] & R1_ERRORS)) return EFI_DEVICE_ERROR;
  return Status;
}

EFI_STATUS OppoMsdcInitialize (OPPO_MSDC *C, CONST OPPO_MSDC_IO *Io)
{
  UINT32 Response[4], Csd[4];
  EFI_STATUS Status;
  BOOLEAN Version2;
  if (C == NULL || Io == NULL || Io->Read32 == NULL || Io->Write32 == NULL || Io->DelayUs == NULL)
    return EFI_INVALID_PARAMETER;
#ifdef OPPO_SD_STREAM_LAB
  C->Stream = FALSE;
  C->Counts = (OPPO_SD_COUNTS){.StopStatus = EFI_NOT_STARTED};
#ifdef OPPO_SD_BURST_LAB
  C->Drain = NULL;
  C->Ticks = NULL;
  C->FirstWord = 0;
#ifdef OPPO_SD_DMA_LAB
  C->RxAllocation = NULL;
#endif
#endif
#endif
  C->Io = *Io; C->Ready = FALSE; C->Blocks = 0; C->Rca = 0;
  C->LastCommand = MAX_UINT32; C->LastInterrupt = 0; C->BlockAddressed = FALSE;
  C->InitialIocon = C->Cmd8Attempts = 0; C->Cmd8FirstStatus = EFI_NOT_STARTED;
  C->BusWidth = 1; C->ClockHz = C->MaximumClockHz = 0; C->FastSamplesVerified = FALSE;
  Wr (C, INTEN, 0);
  Wr (C, CFG, Rd (C, CFG) | CFG_RST);
  Status = WaitBits (C, CFG, CFG_RST, 0, 100000);
  if (EFI_ERROR (Status)) return Status;
  Status = Clock (C, 17);
  if (EFI_ERROR (Status)) return Status;
  Status = EmptyFifo (C);
  if (EFI_ERROR (Status)) return Status;
  Wr (C, INT, 0xffffffffU);
  Wr (C, SDC_CFG, (Rd (C, SDC_CFG) & ~((3U << 16) | (1U << 20))) | (1U << 19) | (0xffU << 24));
  Wr (C, PS, Rd (C, PS) & ~1U); // Do not enable the controller's card-detect IRQ.
  C->InitialIocon = Rd (C, IOCON);
  // Legacy one-bit SDR uses a common rising data edge, no per-line sampling,
  // no DDR50/SDR104 clock selector and no separate data-delay selection.
  // Preserve unrelated and write-side fields. Controller reset does not promise
  // to discard all timing state left by an earlier software stage.
  UINT32 LegacyIocon = C->InitialIocon & ~0x00ff003fU;
  Wr (C, IOCON, LegacyIocon);
  Delay (C, 2000); // More than 74 initialization clocks at the selected rate.
  Status = Command (C, 0, 0, 0, FALSE, Response);
  if (EFI_ERROR (Status)) return Status;
  Status = Command (C, 8, 0x1aa, 1, FALSE, Response);
  C->Cmd8FirstStatus = Status; C->Cmd8Attempts = 1;
  if (Status == EFI_CRC_ERROR) {
    // A single bounded alternate response edge. Never accept a CRC-failed
    // response and never apply this fallback to media reads or their errors.
    Wr (C, IOCON, LegacyIocon | (1U << 1));
    Status = Command (C, 8, 0x1aa, 1, FALSE, Response);
    C->Cmd8Attempts = 2;
    // A CRC on either attempt is not evidence for the SD-v1 timeout fallback.
    if (Status != EFI_SUCCESS) return Status;
  }
  Version2 = Status == EFI_SUCCESS;
  if (Version2 && (Response[0] & 0xfff) != 0x1aa) return EFI_UNSUPPORTED;
  if (Status != EFI_SUCCESS && Status != EFI_TIMEOUT) return Status;
  for (UINT32 Attempt = 0; Attempt < 200; Attempt++) {
    Status = R1 (C, 55, 0, 1);
    if (EFI_ERROR (Status)) return Status;
    Status = Command (C, 41, 0x00ff8000U | (Version2 ? 1U << 30 : 0), 3, FALSE, Response);
    if (EFI_ERROR (Status)) return Status;
    if ((Response[0] & 0x00ff8000U) == 0) return EFI_UNSUPPORTED;
    if (Response[0] & (1U << 31)) break;
    if (Attempt == 199) return EFI_TIMEOUT;
    Delay (C, 10000);
  }
  C->BlockAddressed = Version2 && (Response[0] & (1U << 30)) != 0;
  Status = Command (C, 2, 0, 2, FALSE, Response);
  if (EFI_ERROR (Status)) return Status;
  // Compare only in volatile RAM; never log or publish the card identity.
  for (UINTN I = 0; I < ARRAY_SIZE (C->Identity); I++) C->Identity[I] = Response[I];
  Status = Command (C, 3, 0, 1, FALSE, Response);
  if (EFI_ERROR (Status)) return Status;
  if ((Response[0] & 0xe000) || (Response[0] >> 16) == 0) return EFI_DEVICE_ERROR;
  C->Rca = Response[0] & 0xffff0000U;
  Status = Command (C, 9, C->Rca, 2, FALSE, Csd);
  if (EFI_ERROR (Status)) return Status;
#ifdef OPPO_SD_RATE_LAB
  C->CanQuery = C->BlockAddressed && ((Csd[1] & (1U << 30)) != 0); // CCC class 10
#endif
  // TRAN_SPEED, CSD bits103:96. Reserved encodings never justify acceleration.
  STATIC CONST UINT32 Units[] = {100000, 1000000, 10000000, 100000000};
  STATIC CONST UINT8 Multipliers[] = {0,10,12,13,15,20,25,30,35,40,45,50,55,60,70,80};
  UINT32 Speed = Csd[0] & 255;
  if (!(Speed & 128) && (Speed & 7) < ARRAY_SIZE (Units))
    C->MaximumClockHz = (UINT32)((UINT64)Units[Speed & 7] * Multipliers[(Speed >> 3) & 15] / 10);
  if ((Csd[0] >> 30) == 1 && C->BlockAddressed) {
    UINT32 Size = ((Csd[1] & 0x3f) << 16) | (Csd[2] >> 16);
    C->Blocks = ((UINT64)Size + 1) * 1024;
  } else if ((Csd[0] >> 30) == 0 && !C->BlockAddressed) {
    UINT32 ReadBits = (Csd[1] >> 16) & 15;
    UINT32 Size = ((Csd[1] & 0x3ff) << 2) | (Csd[2] >> 30);
    UINT32 Mult = (Csd[2] >> 15) & 7;
    if (ReadBits < 9 || ReadBits > 11) return EFI_UNSUPPORTED;
    C->Blocks = ((UINT64)Size + 1) << (Mult + 2 + ReadBits - 9);
  } else return EFI_UNSUPPORTED;
  Status = R1 (C, 7, C->Rca, 7);
  if (EFI_ERROR (Status)) return Status;
  if (!C->BlockAddressed) {
    Status = R1 (C, 16, 512, 1);
    if (EFI_ERROR (Status)) return Status;
  }
  Status = Clock (C, 1);
  if (EFI_ERROR (Status)) return Status;
  C->Ready = TRUE;
  return EFI_SUCCESS;
}

#ifdef OPPO_SD_STREAM_LAB
STATIC EFI_STATUS EndRead (OPPO_MSDC *C)
{
  UINT32 Response[4];
  C->Counts.Stops++;
  EFI_STATUS Status = R1 (C, 12, 0, 7); // STOP_TRANSMISSION, R1b, DAT0 release.
  if (EFI_ERROR (Status)) return Status;
  for (UINT32 Try = 0; Try < 8; Try++) {
    C->Counts.StatusChecks++;
    Status = Command (C, 13, C->Rca, 1, FALSE, Response);
    if (EFI_ERROR (Status)) return Status;
    if (Response[0] & R1_ERRORS) return EFI_DEVICE_ERROR;
    if ((Response[0] & 0x1f00U) == 0x0900U) { // READY_FOR_DATA in TRAN.
      UINT32 Events = Rd (C, INT) & DATA_EVENTS;
      if (Events & DATA_CRC) return EFI_CRC_ERROR;
      if (Events & DATA_TIMEOUT) return EFI_TIMEOUT;
      if (Rd (C, FIFO) & 0xffU) return EFI_DEVICE_ERROR;
      return EFI_SUCCESS;
    }
    Delay (C, 100);
  }
  return EFI_TIMEOUT;
}

// Leave the first failure visible even if a best-effort stop also fails.
STATIC EFI_STATUS FinishBatch (OPPO_MSDC *C, EFI_STATUS Status)
{
  UINT32 DataInterrupt = C->LastInterrupt;
  C->Counts.StopStatus = EndRead (C);
  if (EFI_ERROR (Status)) {
    C->LastCommand = 18;
    C->LastInterrupt = DataInterrupt;
    return Status;
  }
  return C->Counts.StopStatus;
}
#endif

#ifdef OPPO_SD_DMA_LAB
#include "SdRxDma.h"
#endif

EFI_STATUS OppoMsdcRead (OPPO_MSDC *C, UINT64 Lba, UINTN Blocks, VOID *Buffer)
{
  UINT8 *Destination = Buffer;
  UINT32 Response[4];
  EFI_STATUS Status;
  if (C == NULL || !C->Ready) return EFI_NOT_READY;
  if (Blocks == 0) return EFI_SUCCESS;
  if (Buffer == NULL || Blocks > MAX_UINTN / 512 || Lba >= C->Blocks || Blocks > C->Blocks - Lba)
    return EFI_INVALID_PARAMETER;
  if (Lba + Blocks - 1 > (C->BlockAddressed ? MAX_UINT32 : MAX_UINT32 / 512))
    return EFI_INVALID_PARAMETER;
#ifdef OPPO_SD_DMA_LAB
  // Check the entire request before copying its first chunk, including
  // short PIO reads and the final remainder of a split request.
  if (C->RxAllocation && !RxOutput (C->RxAllocation, Buffer, Blocks * 512U))
    return EFI_INVALID_PARAMETER;
#endif
  for (UINTN Block = 0; Block < Blocks;) {
    UINT64 Sector = Lba + Block;
    UINT32 Count = 1;
#ifdef OPPO_SD_STREAM_LAB
    UINT32 Maximum = OPPO_SD_BATCH_BLOCKS;
#ifdef OPPO_SD_BURST_LAB
    if (C->Drain) Maximum = OPPO_SD_LONG_BLOCKS;
    UINT64 Start = C->Ticks ? C->Ticks () : 0;
#endif
    if (C->Stream) Count = (UINT32)MIN (Blocks - Block, Maximum);
#endif
#ifdef OPPO_SD_DMA_LAB
    // Keep 4 KiB random reads and small FAT requests on grouped PIO.
    if (C->RxAllocation && (!C->Counts.RxVerified || Count >= OPPO_SD_BATCH_BLOCKS)) {
      Status = RxBatch (C, (UINT32)Sector, Count, Destination, Start);
      if (EFI_ERROR (Status)) goto Failed;
      goto Completed;
    }
#endif
    Status = EmptyFifo (C);
    if (EFI_ERROR (Status)) goto Failed;
    Wr (C, INT, DATA_EVENTS);
    Wr (C, BLK_NUM, Count);
    UINT32 Opcode = Count > 1 ? 18 : 17;
    Status = Command (C, Opcode, (UINT32)(C->BlockAddressed ? Sector : Sector * 512), 1, TRUE, Response);
    if (!EFI_ERROR (Status)) {
      if (Response[0] & R1_ERRORS) Status = EFI_DEVICE_ERROR;
      else Status = ReadData (C, Destination, Count * 512);
    }
#ifdef OPPO_SD_STREAM_LAB
#ifdef OPPO_SD_BURST_LAB
    UINT64 End = C->Ticks ? C->Ticks () : 0;
#endif
    if (Opcode == 18 && C->LastCommand == 18) Status = FinishBatch (C, Status);
#endif
    if (EFI_ERROR (Status)) goto Failed;
#ifdef OPPO_SD_STREAM_LAB
#ifdef OPPO_SD_BURST_LAB
    if (C->Ticks) {
      C->Counts.ToFirst += C->FirstWord - Start;
      C->Counts.Payload += End - C->FirstWord;
      C->Counts.Finish += C->Ticks () - End;
    }
#ifdef OPPO_SD_DMA_LAB
Completed:
#endif
    if (Count > C->Counts.Largest) C->Counts.Largest = Count;
    if (Count > OPPO_SD_BATCH_BLOCKS) C->Counts.LongReads++;
#endif
    C->Counts.Sectors += Count;
#endif
    Destination += Count * 512;
    Block += Count;
  }
  return EFI_SUCCESS;
Failed:
#ifdef OPPO_SD_STREAM_LAB
  C->Counts.FailedCommand = C->LastCommand;
  C->Counts.FailedInterrupt = C->LastInterrupt;
  C->Stream = FALSE;
#endif
  // Require explicit reinitialization after an uncertain transfer/card state.
  C->Ready = FALSE;
  return Status;
}

STATIC EFI_STATUS AppPrefix (OPPO_MSDC *C)
{
  UINT32 Response[4];
  EFI_STATUS Status = Command (C, 55, C->Rca, 1, FALSE, Response);
  if (!EFI_ERROR (Status) && ((Response[0] & R1_ERRORS) || !(Response[0] & (1U << 5))))
    return EFI_DEVICE_ERROR;
  return Status;
}

EFI_STATUS OppoMsdcEnableFastRead (OPPO_MSDC *C)
{
  UINT8 Baseline[4][512], Compared[512], Scr[8];
  UINT32 Response[4];
  EFI_STATUS Status;
  if (C == NULL || !C->Ready) return EFI_NOT_READY;
  if (C->FastSamplesVerified) return EFI_ALREADY_STARTED;
  if (C->BusWidth != 1 || C->ClockHz != 6500000 || C->MaximumClockHz < 13000000 || C->Blocks < 4)
    return EFI_UNSUPPORTED;
  UINT64 Sectors[] = {0, 1, C->Blocks / 2, C->Blocks - 1};
  for (UINTN I = 0; I < ARRAY_SIZE (Sectors); I++) {
    Status = OppoMsdcRead (C, Sectors[I], 1, Baseline[I]);
    if (EFI_ERROR (Status)) goto Failed;
  }
  Status = AppPrefix (C);
  if (EFI_ERROR (Status)) goto Failed;
  Status = EmptyFifo (C);
  if (EFI_ERROR (Status)) goto Failed;
  Wr (C, INT, DATA_EVENTS); Wr (C, BLK_NUM, 1);
  Status = SendCommand (C, 51, 0, 1, 8, Response);
  if (EFI_ERROR (Status)) goto Failed;
  if (Response[0] & R1_ERRORS) {Status = EFI_DEVICE_ERROR; goto Failed;}
  Status = ReadData (C, Scr, sizeof (Scr));
  if (EFI_ERROR (Status)) goto Failed;
#ifdef OPPO_SD_RATE_LAB
  C->CanQuery = C->CanQuery && (Scr[0] & 15U) >= 1U;
#endif
  if ((Scr[0] >> 4) != 0 || (Scr[1] & 5) != 5) {Status = EFI_UNSUPPORTED; goto Failed;}
  Status = AppPrefix (C);
  if (EFI_ERROR (Status)) goto Failed;
  Status = R1 (C, 6, 2, 1); // ACMD6: volatile bus-width selection, not a storage write.
  if (EFI_ERROR (Status)) goto Failed;
  UINT32 Config = (Rd (C, SDC_CFG) & ~(3U << 16)) | (1U << 16);
  Wr (C, SDC_CFG, Config);
  if (Rd (C, SDC_CFG) != Config) {Status = EFI_DEVICE_ERROR; goto Failed;}
  C->BusWidth = 4;
  Status = Clock (C, 0);
  if (EFI_ERROR (Status)) goto Failed;
  for (UINTN I = 0; I < ARRAY_SIZE (Sectors); I++) {
    Status = OppoMsdcRead (C, Sectors[I], 1, Compared);
    if (EFI_ERROR (Status)) goto Failed;
    for (UINTN B = 0; B < sizeof (Compared); B++)
      if (Compared[B] != Baseline[I][B]) {Status = EFI_COMPROMISED_DATA; goto Failed;}
  }
  C->FastSamplesVerified = TRUE;
  return EFI_SUCCESS;
Failed:
  C->Ready = FALSE;
  return Status;
}

#ifdef OPPO_SD_STREAM_LAB
EFI_STATUS OppoMsdcEnableStream (OPPO_MSDC *C)
{
  UINT8 Single[2048], Multi[2048];
  if (C == NULL || !C->Ready) return EFI_NOT_READY;
  if (C->Stream) return EFI_ALREADY_STARTED;
  if (!C->FastSamplesVerified || C->ClockHz != 13000000 || C->BusWidth != 4 ||
      C->Blocks < 4) return EFI_UNSUPPORTED;
  EFI_STATUS Status = OppoMsdcRead (C, 0, 4, Single);
  if (EFI_ERROR (Status)) return Status;
  C->Stream = TRUE;
  Status = OppoMsdcRead (C, 0, 4, Multi);
  if (EFI_ERROR (Status)) return Status;
  for (UINTN I = 0; I < sizeof (Single); I++)
    if (Single[I] != Multi[I]) {
      C->Stream = C->Ready = FALSE;
      return EFI_COMPROMISED_DATA;
    }
  return EFI_SUCCESS;
}
#endif

#ifdef OPPO_SD_RATE_LAB
// CMD6 always returns 64 bytes. Leave groups 2-6 unchanged and query
// function 0 in group 1. Only PACE can select High Speed (function 1).
STATIC EFI_STATUS Functions (OPPO_MSDC *C, OPPO_SD_RATE *R, BOOLEAN High)
{
  UINT32 Argument = 0x00fffff0U;
#ifdef OPPO_SD_PACE_LAB
  if (High) Argument = 0x80fffff1U;
#else
  if (High) return EFI_UNSUPPORTED;
#endif
  UINT8 Data[64];
  UINT32 Response[4];
  EFI_STATUS Status = EmptyFifo (C);
  if (EFI_ERROR (Status)) return Status;
  Wr (C, INT, DATA_EVENTS);
  Wr (C, BLK_NUM, 1);
  Status = SendCommand (C, 6, Argument, 1, sizeof (Data), Response);
  if (EFI_ERROR (Status)) return Status;
  if (Response[0] & R1_ERRORS) return EFI_DEVICE_ERROR;
  Status = ReadData (C, Data, sizeof (Data));
  if (EFI_ERROR (Status)) return Status;
#ifdef OPPO_SD_PACE_LAB
  if (High) {
    R->Selected = Data[16] & 15U;
    if (Data[13] != R->Functions || Data[17] != R->Version) return EFI_COMPROMISED_DATA;
    if (R->Selected != 1 || (Data[17] == 1 && (Data[29] & 2U))) return EFI_UNSUPPORTED;
    return EFI_SUCCESS;
  }
#endif
  R->Functions = Data[13];
  R->Selection = Data[16] & 15U;
  R->Version = Data[17];
  R->Busy = Data[29];
  if (!(R->Functions & 1U) || R->Selection || R->Version > 1) return EFI_COMPROMISED_DATA;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS IdleForClock (OPPO_MSDC *C)
{
  EFI_STATUS Status = WaitBits (C, STS, 3, 0, 100000);
  if (EFI_ERROR (Status)) return Status;
  Status = WaitBits (C, PS, 1U << 16, 1U << 16, 100000);
  if (EFI_ERROR (Status)) return Status;
  if ((Rd (C, FIFO) & 0xffU) || (Rd (C, INT) & (DATA_CRC | DATA_TIMEOUT))) return EFI_DEVICE_ERROR;
  return EFI_SUCCESS;
}

EFI_STATUS OppoMsdcDefaultSpeed (OPPO_MSDC *C, CONST OPPO_MSDC_IO *Top, OPPO_SD_RATE *R)
{
  UINT8 Before[2048], After[2048];
  if (!C || !R || !Top || R->Pending) return EFI_INVALID_PARAMETER;
  if (!C->Ready || !C->Stream || C->ClockHz != 13000000 || !C->FastSamplesVerified ||
      C->BusWidth != 4 || C->MaximumClockHz < 25000000 || !C->BlockAddressed)
    return EFI_UNSUPPORTED;
  *R = (OPPO_SD_RATE){.Restore = EFI_NOT_STARTED, .Query = EFI_UNSUPPORTED};
#ifdef OPPO_SD_PACE_LAB
  R->Switch = EFI_NOT_STARTED;
#endif
  EFI_STATUS Status = OppoMsdcRead (C, 0, 4, Before);
  if (EFI_ERROR (Status)) return Status;
  if (C->CanQuery) {
    R->Query = Functions (C, R, FALSE);
    if (EFI_ERROR (R->Query)) { Status = R->Query; goto Failed; }
  }
  Status = IdleForClock (C);
  if (EFI_ERROR (Status)) goto Failed;
  // Program /8 *before* changing parent (3.25 MHz at 26 MHz). Never expose
  // the card to the incoming parent with the 13 MHz profile's /2 divisor.
  Status = Clock (C, 2);
  if (EFI_ERROR (Status)) goto Failed;
  Status = OppoSdChooseParent (Top, R);
  if (EFI_ERROR (Status)) goto Failed;
  Status = WaitBits (C, CFG, CFG_STABLE, CFG_STABLE, 100000);
  if (EFI_ERROR (Status)) goto Failed;
  if ((Rd (C, CFG) & 0x7fff8fU) != 0x28bU) {
    Status = EFI_DEVICE_ERROR;
    goto Failed;
  }
  C->ClockHz = R->ActiveHz = R->ParentHz / 8;
  Status = OppoMsdcRead (C, 0, 4, After);
  if (EFI_ERROR (Status)) goto Failed;
  for (UINTN I = 0; I < sizeof (After); I++)
    if (Before[I] != After[I]) { Status = EFI_COMPROMISED_DATA; goto Failed; }
  R->Verified = TRUE;
  return EFI_SUCCESS;
Failed:
  C->Counts.FailedCommand = C->LastCommand;
  C->Counts.FailedInterrupt = C->LastInterrupt;
  C->Stream = C->Ready = FALSE;
  return Status; // The caller always restores the parent before reinitializing.
}

#ifdef OPPO_SD_PACE_LAB
EFI_STATUS OppoMsdcHighSpeed (OPPO_MSDC *C, CONST OPPO_MSDC_IO *Top, OPPO_SD_RATE *R)
{
  UINT8 Before[2048], After[2048];
  if (!C || !R || !Top) return EFI_INVALID_PARAMETER;
  if (R->Switch != EFI_NOT_STARTED || R->HighVerified || R->HighHz) return EFI_ALREADY_STARTED;
  if (!C->Ready || !C->Stream || !C->FastSamplesVerified || !C->BlockAddressed ||
      !C->CanQuery || C->BusWidth != 4 || C->MaximumClockHz < 25000000 ||
      !R->Pending || !R->Verified || R->Query != EFI_SUCCESS || (R->Functions & 3U) != 3U ||
      R->Selection || R->Version > 1 || (R->Version == 1 && (R->Busy & 2U)) ||
      C->ClockHz != R->ActiveHz || R->ActiveHz != R->ParentHz / 8)
    return EFI_UNSUPPORTED;

  EFI_STATUS Status = EFI_DEVICE_ERROR;
  if (!OppoSdStableParent (Top, R) || (Rd (C, CFG) & 0x7fff8fU) != 0x28bU) goto Failed;
  Status = OppoMsdcRead (C, 0, 4, Before);
  if (EFI_ERROR (Status)) return Status;
  Status = IdleForClock (C);
  if (EFI_ERROR (Status)) goto Failed;
  R->Switch = Functions (C, R, TRUE);
  if (EFI_ERROR (R->Switch)) { Status = R->Switch; goto Failed; }
  // The card stays on the same supply. Leave continuous default-speed
  // clocks after the 64-byte response, then check the idle bus again.
  Delay (C, 100);
  Status = IdleForClock (C);
  if (EFI_ERROR (Status)) goto Failed;
  Status = EFI_DEVICE_ERROR;
  if (!OppoSdStableParent (Top, R) || (Rd (C, CFG) & 0x7fff8fU) != 0x28bU) goto Failed;
  Status = Clock (C, 1); // /4 in SDR mode. No change to the parent or I/O voltage.
  if (EFI_ERROR (Status)) goto Failed;
  Status = EFI_DEVICE_ERROR;
  if ((Rd (C, CFG) & 0x7fff8fU) != 0x18bU || !OppoSdStableParent (Top, R)) goto Failed;
  C->ClockHz = R->HighHz = R->ParentHz / 4;
  Status = OppoMsdcRead (C, 0, 4, After);
  if (EFI_ERROR (Status)) return Status;
  for (UINTN I = 0; I < sizeof (After); I++)
    if (Before[I] != After[I]) { Status = EFI_COMPROMISED_DATA; goto Failed; }
  R->HighVerified = TRUE;
  return EFI_SUCCESS;
Failed:
  C->Counts.FailedCommand = C->LastCommand;
  C->Counts.FailedInterrupt = C->LastInterrupt;
  C->Stream = C->Ready = FALSE;
  return Status;
}

#ifdef OPPO_SD_BURST_LAB
#ifdef OPPO_SD_DMA_LAB
// A 2 KiB pilot must match the grouped PIO sample before any larger RX.
// Restrict the experiment to the exact 48 MHz parent seen on this phone.
EFI_STATUS OppoMsdcEnableRx (OPPO_MSDC *C, CONST OPPO_MSDC_IO *Top,
                             CONST OPPO_SD_RATE *R, UINT8 *Allocation)
{
  UINT8 Before[2048], After[2048];
  if (!C || !Top || !R || !RxWindow (Allocation)) return EFI_INVALID_PARAMETER;
  if (!C->Ready || !C->Stream || !C->Drain || !C->Ticks || C->RxAllocation ||
      !C->BlockAddressed || !C->FastSamplesVerified || C->BusWidth != 4 ||
      !R->Pending || !R->Verified || !R->HighVerified || R->Switch != EFI_SUCCESS ||
      R->Selected != 1 || R->HighHz != 48000000 || C->ClockHz != R->HighHz ||
      R->Source != 4 || R->ParentHz != 192000000 || !OppoSdStableParent (Top, R))
    return EFI_UNSUPPORTED;
  if (!RxIdle (C)) return HoldRx (C);
  EFI_STATUS Status = OppoMsdcRead (C, 0, 4, Before);
  if (EFI_ERROR (Status)) return Status;
  Status = IdleForClock (C);
  if (EFI_ERROR (Status)) return Status;
  C->RxAllocation = Allocation;
  Status = OppoMsdcRead (C, 0, 4, After);
  if (EFI_ERROR (Status)) return Status;
  if (C->Counts.RxStarted != 1 || C->Counts.RxDone != 1 || C->Counts.RxGuards != 1 ||
      C->Counts.RxBlocks != 4 || CompareMem (Before, After, sizeof (After))) {
    C->Stream = C->Ready = FALSE;
    return EFI_COMPROMISED_DATA;
  }
  C->Counts.RxVerified = TRUE;
  return EFI_SUCCESS;
}
#endif

// No bus reconfiguration. Compare four blocks on the same verified clock
// before allowing the caller to use grouped FIFO reads for file data.
EFI_STATUS OppoMsdcBurst (OPPO_MSDC *C, CONST OPPO_MSDC_IO *Top,
                          CONST OPPO_SD_RATE *R, OPPO_SD_DRAIN Drain)
{
  UINT8 Before[2048], After[2048];
  if (!C || !Top || !R || !Drain) return EFI_INVALID_PARAMETER;
  if (C->Drain) return EFI_ALREADY_STARTED;
  if (!C->Ready || !C->Stream || !C->BlockAddressed || !C->FastSamplesVerified ||
      !R->Pending || !R->Verified || !R->HighVerified || R->Switch != EFI_SUCCESS ||
      R->Selected != 1 || C->BusWidth != 4 || C->ClockHz != R->HighHz ||
      C->ClockHz != R->ParentHz / 4 || !OppoSdStableParent (Top, R) ||
      (Rd (C, CFG) & 0x7fff8fU) != 0x18bU) return EFI_UNSUPPORTED;
  EFI_STATUS Status = OppoMsdcRead (C, 0, 4, Before);
  if (EFI_ERROR (Status)) return Status;
  Status = IdleForClock (C);
  if (EFI_ERROR (Status)) goto Failed;
  C->Drain = Drain;
  Status = OppoMsdcRead (C, 0, 4, After);
  if (EFI_ERROR (Status)) goto Failed;
  for (UINTN I = 0; I < sizeof (Before); I++) {
    if (Before[I] != After[I]) {
      Status = EFI_COMPROMISED_DATA;
      goto Failed;
    }
  }
  return EFI_SUCCESS;
Failed:
  C->Counts.FailedCommand = C->LastCommand;
  C->Counts.FailedInterrupt = C->LastInterrupt;
  C->Stream = C->Ready = FALSE;
  C->Drain = NULL;
  return Status;
}
#endif
#endif
#endif
