// SPDX-License-Identifier: BSD-2-Clause
#ifdef OPPO_WINDOWS_TOUCH_LAB
#include <Uefi.h>
#include <Guid/OppoBootInfo.h>
#include <Library/HobLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/DebugLib.h>
#include "TouchBoot.h"

STATIC unsigned ReadController (VOID *C, unsigned Offset)
{
  (VOID)C;
  if (!Offset) return MmioRead8 (OPPO_TP_BASE);
  return MmioRead16 (OPPO_TP_BASE + Offset);
}

STATIC VOID WriteController (VOID *C, unsigned Offset, unsigned Value)
{
  (VOID)C;
  if (!Offset) MmioWrite8 (OPPO_TP_BASE, (UINT8)Value);
  else MmioWrite16 (OPPO_TP_BASE + Offset, (UINT16)Value);
}

STATIC VOID PauseUs (VOID *C, unsigned Us)
{
  (VOID)C;
  MicroSecondDelay (Us);
}

STATIC unsigned ReadBoard (VOID *C, unsigned Address)
{
  (VOID)C;
  return MmioRead32 (Address);
}

STATIC VOID WriteBoard (VOID *C, unsigned Address, unsigned Value)
{
  (VOID)C;
  MmioWrite32 (Address, Value);
}

STATIC CONST FT_BOARD mFtBoard = {
  {NULL, ReadController, WriteController, PauseUs}, ReadBoard, WriteBoard
};
STATIC FT_HANDOFF mFt;
STATIC BOOLEAN mAttempted;

VOID OppoTouchSummary (VOID)
{
  DEBUG ((DEBUG_INFO, "W48 FT3518 STAGE %u ID %02x%02x ACTIVE %u RESTORED %u\n",
          mFt.Stage, mFt.High, mFt.Low, mFt.Stage == 9 && mFt.Changed == 3, mFt.Recovered));
}

EFI_STATUS OppoTouchPrepare (BOOLEAN *Ready)
{
  CONST UINT32 Mask = OPPO_BOOT_SD_PROFILE_VALIDATED | OPPO_BOOT_SD_POWER_PROFILE_VALIDATED |
                      OPPO_BOOT_SD_VOLTAGE_PROFILE_VALIDATED | OPPO_BOOT_TOUCH_PROFILE_VALIDATED;
  VOID *Hob = GetFirstGuidHob (&gOppoBootInfoHobGuid);
  *Ready = FALSE;
  if (mAttempted) return EFI_ALREADY_STARTED;
  mAttempted = TRUE;
  if (!Hob || GET_GUID_HOB_DATA_SIZE (Hob) != sizeof (OPPO_BOOT_INFO)) return EFI_SUCCESS;
  CONST OPPO_BOOT_INFO *Info = GET_GUID_HOB_DATA (Hob);
  if (Info->Signature != OPPO_BOOT_INFO_SIGNATURE || Info->Revision != OPPO_BOOT_INFO_REVISION ||
      (Info->Flags & Mask) != Mask) return EFI_SUCCESS;
  INT32 Result = FtProbe (&mFtBoard, &mFt);
  OppoTouchSummary ();
  if (Result < 0) return EFI_DEVICE_ERROR;
  *Ready = (BOOLEAN)(Result == 1);
  return EFI_SUCCESS;
}

// No further calls once the boot services handoff has succeeded.
VOID OppoTouchAbort (VOID)
{
  if (mFt.Changed && !FtRestore (&mFtBoard, &mFt)) {
    DEBUG ((DEBUG_ERROR, "W48 FT3518 RESTORE FAILED\n"));
  }
  // The SD log replaced the initial probe on screen. Preserve the final
  // state beside the stop reason, including failed board restoration.
  if (mAttempted) OppoTouchSummary ();
}
#endif
