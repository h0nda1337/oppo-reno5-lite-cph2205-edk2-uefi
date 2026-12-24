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

// Bit positions match the eight source words in the order read above.
// Retain the original all-or-nothing policy for every access decision.
STATIC inline UINT32 OppoRamIsolationFaults (CONST OPPO_RAM_ISOLATION *S)
{
  // Require the display to remain on and both MD1 and CONN to be off.
  // Check the requests as well as all corresponding bus acknowledgements.
  CONST UINT32 PowerMask = BIT0 | BIT1 | BIT3;
  CONST UINT32 Bus = BIT7 | BIT3 | BIT4 | BIT13 | BIT18 | BIT14;
  CONST UINT32 Bus2 = BIT6 | BIT10;
  UINT32 Faults = 0;
  if ((S->Power & PowerMask) != BIT3) Faults |= BIT0;
  if ((S->Power2 & PowerMask) != BIT3) Faults |= BIT1;
  if (S->Modem & BIT2) Faults |= BIT2;
  if (S->Conn & (BIT2 | BIT3)) Faults |= BIT3;
  if (S->Enabled == MAX_UINT32 || (S->Enabled & Bus) != Bus) Faults |= BIT4;
  if (S->Ack == MAX_UINT32 || (S->Ack & Bus) != Bus) Faults |= BIT5;
  if (S->Enabled2 == MAX_UINT32 || (S->Enabled2 & Bus2) != Bus2) Faults |= BIT6;
  if (S->Ack2 == MAX_UINT32 || (S->Ack2 & Bus2) != Bus2) Faults |= BIT7;
  return Faults;
}

STATIC inline BOOLEAN OppoRamIsolated (CONST OPPO_RAM_ISOLATION *S)
{
  return OppoRamIsolationFaults (S) == 0;
}

STATIC inline UINT32 OppoRamIsolationChanges (CONST OPPO_RAM_ISOLATION *A, CONST OPPO_RAM_ISOLATION *B)
{
  return (A->Power != B->Power ? BIT0 : 0) | (A->Power2 != B->Power2 ? BIT1 : 0) |
         (A->Modem != B->Modem ? BIT2 : 0) | (A->Conn != B->Conn ? BIT3 : 0) |
         (A->Enabled != B->Enabled ? BIT4 : 0) | (A->Ack != B->Ack ? BIT5 : 0) |
         (A->Enabled2 != B->Enabled2 ? BIT6 : 0) | (A->Ack2 != B->Ack2 ? BIT7 : 0);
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
    if (OppoRamIsolationChanges (&First, Last)) return FALSE;
  }
  return TRUE;
}

#endif
