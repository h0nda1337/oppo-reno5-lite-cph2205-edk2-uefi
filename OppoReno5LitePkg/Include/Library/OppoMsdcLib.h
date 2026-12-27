/* SPDX-License-Identifier: BSD-2-Clause */
/* Original synchronous SD reader. Board clocks, pads and rails are separate. */
#ifndef OPPO_MSDC_LIB_H
#define OPPO_MSDC_LIB_H
#include <Uefi.h>

#define OPPO_SD_DATA_DONE    (1U << 12)
#define OPPO_SD_DATA_TIMEOUT (1U << 14)
#define OPPO_SD_DATA_CRC     (1U << 15)
#define OPPO_SD_DATA_EVENTS  (OPPO_SD_DATA_DONE | OPPO_SD_DATA_TIMEOUT | OPPO_SD_DATA_CRC)
typedef struct OPPO_MSDC OPPO_MSDC;
#ifdef OPPO_SD_STREAM_LAB
#define OPPO_SD_BATCH_BLOCKS 128U
#ifdef OPPO_SD_BURST_LAB
#define OPPO_SD_LONG_BLOCKS 1024U
#ifdef OPPO_SD_DMA_LAB
// One page on each side of a single, dedicated 512 KiB staging buffer.
#define OPPO_SD_RX_PAGES (2U + OPPO_SD_LONG_BLOCKS / 8U)
#endif
// The grouped receiver reads INT/FIFO/RXDATA only. The caller owns W1C.
typedef EFI_STATUS (*OPPO_SD_DRAIN)(OPPO_MSDC *Card, UINT8 *Destination, UINT32 Bytes);
typedef UINT64 (EFIAPI *OPPO_SD_TICKS)(VOID);
#endif
typedef struct {
  UINT32 Single, Multiple, Stops, StatusChecks, Sectors;
  UINT32 FifoDrains, FifoEmpty;
#ifdef OPPO_SD_PACE_LAB
  UINT64 IoTicks;
#ifdef OPPO_SD_BURST_LAB
  UINT64 ToFirst, Payload, Finish;
  UINT32 GroupedWords, LongReads, Largest;
#ifdef OPPO_SD_DMA_LAB
  UINT32 RxStarted, RxDone, RxGuards, RxBlocks, RxStep, RxEvents;
  UINT64 RxWaitTicks, RxCopyTicks;
  BOOLEAN RxVerified, RxHeld;
#endif
#endif
#endif
  UINT32 FailedCommand, FailedInterrupt;
  EFI_STATUS StopStatus;
} OPPO_SD_COUNTS;
#endif
typedef struct {
  VOID *Context;
  UINT32 (*Read32)(VOID *Context, UINT32 Offset);
  VOID (*Write32)(VOID *Context, UINT32 Offset, UINT32 Value);
  VOID (*DelayUs)(VOID *Context, UINT32 Microseconds);
} OPPO_MSDC_IO;
#ifdef OPPO_SD_RATE_LAB
typedef struct {
  UINT32 Control, Rate, Power;
} OPPO_SD_PLL;

typedef struct {
  OPPO_SD_PLL Msdc, Main;
  UINT32 Original, Source, ParentHz, ActiveHz;
  BOOLEAN Pending, Verified;
  EFI_STATUS Restore, Query;
  UINT8 Functions, Selection, Version, Busy;
#ifdef OPPO_SD_PACE_LAB
  EFI_STATUS Switch;
  UINT32 HighHz;
  UINT8 Selected;
  BOOLEAN HighVerified;
#endif
} OPPO_SD_RATE;
#endif
struct OPPO_MSDC {
  OPPO_MSDC_IO Io;
  UINT64 Blocks;
  // Opaque identity retained only in RAM to distinguish media across Reset.
  // Never copied into the public status protocol or diagnostic output.
  UINT32 Identity[4];
  UINT32 Rca;
  UINT32 LastCommand, LastInterrupt;
  UINT32 InitialIocon, Cmd8Attempts;
  EFI_STATUS Cmd8FirstStatus;
  UINT32 BusWidth, ClockHz, MaximumClockHz;
  BOOLEAN FastSamplesVerified;
  BOOLEAN Ready, BlockAddressed;
#ifdef OPPO_SD_STREAM_LAB
  BOOLEAN Stream;
  OPPO_SD_COUNTS Counts;
#ifdef OPPO_SD_RATE_LAB
  BOOLEAN CanQuery;
#ifdef OPPO_SD_BURST_LAB
  OPPO_SD_DRAIN Drain;
  OPPO_SD_TICKS Ticks;
  UINT64 FirstWord;
#ifdef OPPO_SD_DMA_LAB
  UINT8 *RxAllocation;
#endif
#endif
#endif
#endif
};
EFI_STATUS OppoMsdcInitialize (OPPO_MSDC *Card, CONST OPPO_MSDC_IO *Io);
EFI_STATUS OppoMsdcRead (OPPO_MSDC *Card, UINT64 Lba, UINTN Blocks, VOID *Buffer);
/* Opt-in default-speed SDR: SCR/ACMD6 negotiation, 4 bits at 13 MHz from the
 * validated 26 MHz source, then compare four sectors with one-bit samples.
 * No DMA, media writes, high-speed switch or voltage change. Errors after a
 * protocol transaction invalidate the card until full reinitialization. */
EFI_STATUS OppoMsdcEnableFastRead (OPPO_MSDC *Card);
#ifdef OPPO_SD_STREAM_LAB
// Compare the first four sectors against CMD17 before serving batched reads.
EFI_STATUS OppoMsdcEnableStream (OPPO_MSDC *Card);
#ifdef OPPO_SD_RATE_LAB
// Only the MSDC1 multiplexer changes. The PLL interface is read-only.
EFI_STATUS OppoSdChooseParent (CONST OPPO_MSDC_IO *Top, OPPO_SD_RATE *Rate);
EFI_STATUS OppoSdRestoreParent (CONST OPPO_MSDC_IO *Top, OPPO_SD_RATE *Rate);
#ifdef OPPO_SD_PACE_LAB
#ifdef OPPO_SD_BURST_LAB
#ifdef OPPO_SD_DMA_LAB
#ifdef OPPO_WINPE_LAB
BOOLEAN OppoMsdcRxStopped (OPPO_MSDC *Card);
#endif
EFI_STATUS OppoMsdcEnableRx (OPPO_MSDC *Card, CONST OPPO_MSDC_IO *Top,
                             CONST OPPO_SD_RATE *Rate, UINT8 *Allocation);
#endif
EFI_STATUS OppoMsdcBurst (OPPO_MSDC *Card, CONST OPPO_MSDC_IO *Top,
                          CONST OPPO_SD_RATE *Rate, OPPO_SD_DRAIN Drain);
#endif
BOOLEAN OppoSdStableParent (CONST OPPO_MSDC_IO *Top, CONST OPPO_SD_RATE *Rate);
EFI_STATUS OppoMsdcHighSpeed (OPPO_MSDC *Card, CONST OPPO_MSDC_IO *Top, OPPO_SD_RATE *Rate);
#endif
EFI_STATUS OppoMsdcDefaultSpeed (OPPO_MSDC *Card, CONST OPPO_MSDC_IO *Top, OPPO_SD_RATE *Rate);
#endif
#endif
#endif
