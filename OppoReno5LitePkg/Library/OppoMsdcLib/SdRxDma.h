/* SPDX-License-Identifier: BSD-2-Clause */
/* Original CPH2205 receive-only lab. Single segment, no descriptors, no
 * address supplied by an EFI client. See docs/MICROSD.md for the MT6779
 * register sources. Included only by the diagnostic library variant. */
#ifndef OPPO_SD_RX_DMA_H
#define OPPO_SD_RX_DMA_H
#include <OppoNativeProfile.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>

#define RX_HIGH       0x8c
#define RX_BASE       0x90
#define RX_CTRL       0x98
#define RX_STATUS     0x9c
#define RX_BYTES      0xa8
#define RX_ACTIVE     BIT0
#define RX_START      BIT0
#define RX_STOP       BIT1
#define RX_PIO        BIT3
#define RX_CTRL_FIELDS 0x7f00U
#define RX_BASIC_64   (BIT10 | (6U << 12))
#define RX_FAILURE    (BIT17 | BIT18 | BIT19 | BIT23)
#define RX_EVENTS     (DATA_EVENTS | RX_FAILURE | BIT6 | BIT13)
#define RX_ERRORS     (RX_FAILURE | DATA_TIMEOUT | DATA_CRC)
#define RX_GUARD      EFI_PAGE_SIZE

STATIC BOOLEAN RxWindow (CONST UINT8 *Allocation)
{
  UINTN Base = (UINTN)Allocation;
  return !(Base & EFI_PAGE_MASK) && Base >= OPPO_NATIVE_POOL_BASE &&
         Base <= OPPO_NATIVE_DEBUG_BASE - EFI_PAGES_TO_SIZE (OPPO_SD_RX_PAGES);
}

STATIC BOOLEAN RxOutput (CONST UINT8 *Area, CONST VOID *Destination, UINTN Bytes)
{
  UINTN Out = (UINTN)Destination;
  return RxWindow (Area) && Out && Out <= MAX_UINTN - Bytes &&
         (Out + Bytes <= (UINTN)Area ||
          Out >= (UINTN)Area + EFI_PAGES_TO_SIZE (OPPO_SD_RX_PAGES));
}

STATIC BOOLEAN RxIdle (OPPO_MSDC *C)
{
  return !(Rd (C, RX_STATUS) & RX_ACTIVE) && !(Rd (C, RX_CTRL) & 7U);
}

#ifdef OPPO_WINPE_LAB
// No outstanding transaction or programmed DMA command can be handed off
// with EfiBootServicesData. Read-only, synchronous, independent of timers.
BOOLEAN OppoMsdcRxStopped (OPPO_MSDC *C)
{
  return C && C->Io.Read32 && !C->Counts.RxHeld && RxIdle (C) &&
         (Rd (C, CFG) & RX_PIO) && !Rd (C, INTEN);
}
#endif

// READY is read-only. Reject unknown control bits instead of clearing
// them, and never repeat a request bit obtained from a register read.
STATIC BOOLEAN RxProgrammed (OPPO_MSDC *C, CONST UINT8 *Data, UINT32 Bytes)
{
  return (Rd (C, CFG) & 0x7fff8fU) == 0x183U && !(Rd (C, RX_HIGH) & 15) &&
         (Rd (C, RX_CTRL) & ~BIT3) == RX_BASIC_64 &&
         Rd (C, RX_BASE) == (UINT32)(UINTN)Data && Rd (C, RX_BYTES) == Bytes &&
         !Rd (C, INTEN);
}

// Keep the entire allocation owned until reset, even after a successful
// transfer. Never recycle it or issue new SD commands if stop is uncertain.
STATIC EFI_STATUS HoldRx (OPPO_MSDC *C)
{
  C->Counts.RxHeld = TRUE;
  C->Stream = C->Ready = FALSE;
  return EFI_DEVICE_ERROR;
}

STATIC EFI_STATUS RxBatch (OPPO_MSDC *C, UINT32 Sector, UINT32 Blocks, UINT8 *Destination,
                           UINT64 Begin)
{
  OPPO_SD_COUNTS *N = &C->Counts;
  UINT8 *Area = C->RxAllocation;
  UINT32 Response[4];
  N->RxStep = 1;
  if (!C->Ticks || !C->Drain || !C->Ready || !C->Stream || !C->BlockAddressed ||
      C->BusWidth != 4 || C->ClockHz != 48000000 || N->RxHeld || !RxWindow (Area) ||
      (N->RxVerified ? (Blocks < OPPO_SD_BATCH_BLOCKS || Blocks > OPPO_SD_LONG_BLOCKS) :
                        (Blocks != 4 || Sector || N->RxStarted))) return EFI_UNSUPPORTED;

  UINT32 Bytes = Blocks * 512U;
  UINT8 *Data = Area + RX_GUARD;
  if (!RxOutput (Area, Destination, Bytes)) return EFI_INVALID_PARAMETER;
  if (!RxIdle (C)) return HoldRx (C);
  UINT32 Pio = Rd (C, CFG), Ctrl = Rd (C, RX_CTRL) & ~BIT3;
  UINT32 Base = Rd (C, RX_BASE), Length = Rd (C, RX_BYTES);
  if ((Ctrl & ~RX_CTRL_FIELDS) || (Pio & 0x7fff8fU) != 0x18bU || (Rd (C, RX_HIGH) & 15) ||
      Rd (C, INTEN) != 0 || (Rd (C, STS) & 3U)) return EFI_UNSUPPORTED;
  EFI_STATUS Status = EmptyFifo (C);
  if (EFI_ERROR (Status)) return Status;
  UINT64 Start = 0;
  UINT64 Guard = 0xad36b7f1dc21e955ULL ^ N->RxStarted;
  SetMem64 (Area, RX_GUARD, Guard);
  SetMem64 (Data + Bytes, RX_GUARD, ~Guard);
  if (!N->RxVerified) SetMem (Data, Bytes, 0xa5);
  WriteBackInvalidateDataCacheRange (Area, Bytes + 2 * RX_GUARD);
  MemoryFence ();

  // A 32-bit destination inside the 64 MiB UEFI pool. The upper four
  // address bits must already be zero. Never write that register.
  N->RxStep = 2;
  Wr (C, INT, RX_EVENTS);
  Wr (C, BLK_NUM, Blocks);
  Wr (C, CFG, Pio & ~RX_PIO);
  Wr (C, RX_BASE, (UINT32)(UINTN)Data);
  Wr (C, RX_BYTES, Bytes);
  Wr (C, RX_CTRL, RX_BASIC_64);
  BOOLEAN Issued = FALSE;
  Status = EFI_DEVICE_ERROR;
  if (!RxIdle (C)) return HoldRx (C);
  // Validate the count before CMD18. Once issued, the controller owns
  // this counter. The independent transfer length must stay unchanged.
  if (!RxProgrammed (C, Data, Bytes) || Rd (C, BLK_NUM) != Blocks ||
      (Rd (C, INT) & RX_EVENTS)) goto Restore;

  N->RxStep = 3;
  Status = Command (C, 18, Sector, 1, TRUE, Response);
  Issued = C->LastCommand == 18;
  if (EFI_ERROR (Status)) goto Restore;
  if (Response[0] & R1_ERRORS) { Status = EFI_DEVICE_ERROR; goto Restore; }
  N->RxStep = 4;
  // Recheck the destination and mode immediately before the only start.
  if (!RxIdle (C)) return HoldRx (C);
  // A completion before START cannot attest to a new DMA transfer.
  BOOLEAN Armed = RxProgrammed (C, Data, Bytes);
  N->RxEvents = Rd (C, INT) & RX_EVENTS;
  if (!Armed || N->RxEvents) {
    C->LastInterrupt = N->RxEvents;
    Status = EFI_DEVICE_ERROR;
    goto Restore;
  }
  Start = C->Ticks ();
  N->ToFirst += Start - Begin;
  ++N->RxStarted;
  Wr (C, RX_CTRL, RX_BASIC_64 | RX_START);
  Status = EFI_TIMEOUT;
  UINT32 Events = 0;
  for (UINT32 I = 0; I < 100000; ++I) {
    Events = Rd (C, INT) & RX_EVENTS;
    if (Events & RX_ERRORS) break;
    if (Events & DATA_DONE) { Status = EFI_SUCCESS; break; }
    Delay (C, 2);
  }

  N->RxStep = 5;
  N->RxEvents = C->LastInterrupt = Events;
  Wr (C, RX_CTRL, RX_BASIC_64 | RX_STOP);
  if (EFI_ERROR (WaitBits (C, RX_STATUS, RX_ACTIVE, 0, 10000)) || !RxIdle (C))
    return HoldRx (C);
  Events |= Rd (C, INT) & RX_EVENTS;
  N->RxEvents = C->LastInterrupt = Events;
  if (Events & RX_FAILURE) Status = EFI_DEVICE_ERROR;
  else if (Events & DATA_CRC) Status = EFI_CRC_ERROR;
  else if (Events & DATA_TIMEOUT) Status = EFI_TIMEOUT;
  // A timeout may itself leave data in FIFO. Preserve the first error.
  else if (!EFI_ERROR (Status) && (Rd (C, FIFO) & 0xffU)) Status = EFI_DEVICE_ERROR;
  N->RxWaitTicks += C->Ticks () - Start;
Restore:
  if (!RxIdle (C)) return HoldRx (C);
  UINT32 Late = Rd (C, INT) & RX_EVENTS;
  if (Late & RX_ERRORS) {
    N->RxEvents = C->LastInterrupt = Late;
    Status = (Late & RX_FAILURE) ? EFI_DEVICE_ERROR :
             (Late & DATA_CRC) ? EFI_CRC_ERROR : EFI_TIMEOUT;
  }
  Wr (C, INT, Late);
  Wr (C, RX_CTRL, Ctrl);
  Wr (C, RX_BASE, Base);
  Wr (C, RX_BYTES, Length);
  Wr (C, CFG, Pio);
  if (!RxIdle (C) || Rd (C, RX_BASE) != Base || Rd (C, RX_BYTES) != Length ||
      (Rd (C, RX_CTRL) & ~BIT3) != Ctrl || (Rd (C, RX_HIGH) & 15) ||
      (Rd (C, CFG) & 0x7fff8fU) != 0x18bU) return HoldRx (C);
  UINT64 Stopping = C->Ticks ();
  if (Issued) Status = FinishBatch (C, Status);
  if (EFI_ERROR (Status)) return Status;
  if (!RxIdle (C)) return HoldRx (C);
  Late = Rd (C, INT) & RX_ERRORS;
  if (Late) {
    N->RxEvents = C->LastInterrupt = Late;
    return EFI_DEVICE_ERROR;
  }
  ++N->RxDone;
  N->RxStep = 6;
  UINT64 Copying = C->Ticks ();
  N->Finish += Copying - Stopping;
  MemoryFence ();
  InvalidateDataCacheRange (Area, Bytes + 2 * RX_GUARD);
  MemoryFence ();
  for (UINTN I = 0; I < RX_GUARD; I += sizeof (UINT64)) {
    if (*(UINT64 *)(Area + I) != Guard || *(UINT64 *)(Data + Bytes + I) != ~Guard)
      return EFI_COMPROMISED_DATA;
  }
  ++N->RxGuards;
  CopyMem (Destination, Data, Bytes);
  UINT64 End = C->Ticks ();
  N->RxCopyTicks += End - Copying;
  N->Payload += (Stopping - Start) + (End - Copying);
  N->RxBlocks += Blocks;
  N->GroupedWords += Bytes / 4;
  N->RxStep = 7;
  return EFI_SUCCESS;
}
#endif
