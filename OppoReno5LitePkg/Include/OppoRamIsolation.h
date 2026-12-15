/** @file
  Read-only observations for the CPH2205 recovery prefix experiment.
  Offsets and masks follow OPPO's published MT6779 power domain definitions.
  A snapshot cannot, by itself, establish permanent device ownership.
  SPDX-License-Identifier: BSD-2-Clause
**/
#ifndef OPPO_RAM_ISOLATION_H
#define OPPO_RAM_ISOLATION_H
#include <Uefi.h>
#include <Library/IoLib.h>

#define OPPO_RAM_INFRA_BASE  0x10001000U
#define OPPO_RAM_SPM_BASE    0x10006000U

typedef struct {
  UINT32 Power;
  UINT32 Power2;
  UINT32 Modem;
  UINT32 Conn;
  UINT32 Enabled;
  UINT32 Ack;
  UINT32 Enabled2;
  UINT32 Ack2;
} OPPO_RAM_ISOLATION;

// Do not follow an address supplied by firmware. The FDT, LK memory map
// and recovery boot mode are validated before reading these fixed offsets.
STATIC inline VOID OppoReadRamIsolation (OPPO_RAM_ISOLATION *S)
{
  S->Power    = MmioRead32 (OPPO_RAM_SPM_BASE + 0x160);
  S->Power2   = MmioRead32 (OPPO_RAM_SPM_BASE + 0x164);
  S->Modem    = MmioRead32 (OPPO_RAM_SPM_BASE + 0x318);
  S->Conn     = MmioRead32 (OPPO_RAM_SPM_BASE + 0x320);
  S->Enabled  = MmioRead32 (OPPO_RAM_INFRA_BASE + 0x220);
  S->Ack      = MmioRead32 (OPPO_RAM_INFRA_BASE + 0x228);
  S->Enabled2 = MmioRead32 (OPPO_RAM_INFRA_BASE + 0x250);
  S->Ack2     = MmioRead32 (OPPO_RAM_INFRA_BASE + 0x258);
}

STATIC inline BOOLEAN OppoRamIsolated (CONST OPPO_RAM_ISOLATION *S)
{
  // Require the display to remain on and both MD1 and CONN to be off.
  // Check the requests as well as all corresponding bus acknowledgements.
  CONST UINT32 PowerMask = BIT0 | BIT1 | BIT3;
  CONST UINT32 Bus = BIT7 | BIT3 | BIT4 | BIT13 | BIT18 | BIT14;
  CONST UINT32 Bus2 = BIT6 | BIT10;
  return (S->Power & PowerMask) == BIT3 && (S->Power2 & PowerMask) == BIT3 &&
         !(S->Modem & BIT2) && !(S->Conn & (BIT2 | BIT3)) &&
         S->Enabled != MAX_UINT32 && S->Ack != MAX_UINT32 &&
         S->Enabled2 != MAX_UINT32 && S->Ack2 != MAX_UINT32 &&
         (S->Enabled & S->Ack & Bus) == Bus &&
         (S->Enabled2 & S->Ack2 & Bus2) == Bus2;
}

STATIC inline BOOLEAN OppoConfirmRamIsolation (OPPO_RAM_ISOLATION *Last)
{
  OPPO_RAM_ISOLATION First;
  if (Last == NULL) return FALSE;
  OppoReadRamIsolation (&First);
  *Last = First;
  if (!OppoRamIsolated (&First)) return FALSE;
  for (UINTN I = 1; I < 3; I++) {
    OppoReadRamIsolation (Last);
    if (Last->Power != First.Power || Last->Power2 != First.Power2 ||
        Last->Modem != First.Modem || Last->Conn != First.Conn ||
        Last->Enabled != First.Enabled || Last->Ack != First.Ack ||
        Last->Enabled2 != First.Enabled2 || Last->Ack2 != First.Ack2) return FALSE;
  }
  return TRUE;
}

#endif
