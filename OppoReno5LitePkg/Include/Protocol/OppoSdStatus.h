/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef OPPO_SD_STATUS_H
#define OPPO_SD_STATUS_H
#include <Uefi.h>
#include <Library/OppoSdPowerLib.h>
#ifdef OPPO_SD_STREAM_LAB
#include <Library/OppoMsdcLib.h>
#endif
// Public diagnostics contain controller state, never card identifiers.
typedef struct {
  EFI_STATUS Profile, Board, Initialize, Publish;
  UINT32 PadMode, GpioMisc, GpioMode16, GpioMode17, GpioMode1;
  UINT32 LastCommand, LastInterrupt;
  UINT64 Blocks;
  UINT32 InitialIocon, ActiveIocon, Config, Signal, PadTune0;
  UINT32 Cmd8Attempts;
  EFI_STATUS Cmd8FirstStatus;
  UINT32 IesBefore, IesAfter, SmtBefore, SmtAfter, PullDirection, PullR0, PullR1;
  EFI_STATUS PadRestoreStatus;
  EFI_STATUS PowerProfile;
  OPPO_SD_POWER Power;
  EFI_STATUS FastSetup;
  UINT32 BusWidth, ClockHz, MaximumClockHz;
  BOOLEAN FastSamplesVerified;
#ifdef OPPO_SD_STREAM_LAB
  OPPO_SD_COUNTS Counts;
  BOOLEAN Streaming;
  EFI_STATUS (EFIAPI *SelectStream)(BOOLEAN Enable);
#ifdef OPPO_SD_RATE_LAB
  OPPO_SD_RATE Rate;
  EFI_STATUS (EFIAPI *SelectRate)(VOID);
#ifdef OPPO_SD_PACE_LAB
  EFI_STATUS (EFIAPI *SelectHigh)(VOID);
#ifdef OPPO_SD_BURST_LAB
  EFI_STATUS (EFIAPI *SelectBurst)(VOID);
  BOOLEAN Burst;
#endif
#endif
#endif
#endif
} OPPO_SD_STATUS;
extern EFI_GUID gOppoSdStatusProtocolGuid;
extern EFI_GUID gOppoSdDeviceGuid;
#endif
