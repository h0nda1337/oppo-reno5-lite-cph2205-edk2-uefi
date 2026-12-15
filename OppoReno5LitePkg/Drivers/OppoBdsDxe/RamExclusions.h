/** @file
  ARM64 Linux diagnostic exclusion checks.
  SPDX-License-Identifier: BSD-2-Clause
**/
#ifndef OPPO_RAM_EXCLUSIONS_H
#define OPPO_RAM_EXCLUSIONS_H

#include <PiDxe.h>
#include <Pi/PiHob.h>
#include <Library/OppoMemoryPlanLib.h>

// An inaccessible mapped page, address-size fault or stage-two fault is
// not evidence of a hole. Accept stage-one translation faults at L0..L3.
STATIC inline BOOLEAN OppoTranslationAbsent (UINT64 Par)
{
  UINT64 Fault = (Par >> 1) & 0x3f;
  return (Par & 1) && !(Par & (BIT8 | BIT9)) && Fault >= 4 && Fault <= 7;
}

UINT64 OppoRamReadPar (UINT64 Page);

CONST CHAR8 *OppoCheckRamExclusions (
  CONST EFI_HOB_GENERIC_HEADER *Hobs, UINT64 HobLimit, EFI_DXE_SERVICES *Dxe,
  UINT64 (*ReadPar)(UINT64 Page), UINT64 *LastAddress
  );

#endif
