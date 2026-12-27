/** @file
  Bounded SEC inventory of request indicators on the CPH2205. These
  counters never decide whether a memory range can be used.
  Register provenance and field meanings are in HARDWARE_VALIDATION.md.
  SPDX-License-Identifier: BSD-2-Clause
**/
#ifndef OPPO_SPM_OBSERVATION_H
#define OPPO_SPM_OBSERVATION_H
#include <OppoRamIsolation.h>

#define OPPO_SPM_HZ       128U
#define OPPO_SPM_SAMPLES  (2U * OPPO_SPM_HZ + 1U)

typedef struct {
  OPPO_RAM_ISOLATION First;
  UINT32 Any[5];
  UINT32 All[5];
  UINT32 Last[5];
  UINT32 Samples;
  UINT32 Invalid;
  UINT32 Changes;
  UINT32 FaultAny;
  UINT32 FaultAll;
  UINT32 IsolationChanges;
  UINT32 Clock;
  UINT32 Apsrc;
  UINT32 State;
  UINT32 Wake;
  UINT32 Mailbox;
  UINT32 Dsp;
  UINT32 Scp;
  UINT32 Conn;
  UINT32 Modem;
} OPPO_SPM_OBSERVATION;

// Call only after validating the recovery tags, LK inventory and SPM/infra
// bindings. Never use an address or mask obtained from the handoff.
STATIC inline VOID OppoSampleSpm (OPPO_SPM_OBSERVATION *O)
{
  STATIC CONST UINT32 Masks[] = {
    BIT4 | BIT6 | BIT7 | BIT11 | BIT13 | BIT14 | BIT15 | BIT18 | BIT22 | BIT24 | BIT31,
    0x000FFFFFU, 0x00000FFFU, 0x000F0000U, BIT24
  };
  OPPO_RAM_ISOLATION S;
  UINT32 V[5];
  BOOLEAN Changed = FALSE, Invalid = FALSE;
  UINT32 Seen = 0;
  if (O == NULL || O->Samples >= OPPO_SPM_SAMPLES) return;
  OppoReadRamIsolation (&S);
  V[0] = MmioRead32 (OPPO_RAM_SPM_BASE + 0x110); // PCM_REG13_DATA
  V[1] = MmioRead32 (OPPO_RAM_SPM_BASE + 0x114); // SRC_REQ_STA_0
  V[2] = MmioRead32 (OPPO_RAM_SPM_BASE + 0x118); // SRC_REQ_STA_1
  V[3] = MmioRead32 (OPPO_RAM_SPM_BASE + 0x11C); // SRC_REQ_STA_2
  V[4] = MmioRead32 (OPPO_RAM_SPM_BASE + 0x120); // SRC_REQ_STA_3
  UINT32 Faults = OppoRamIsolationFaults (&S);
  if (!O->Samples) {
    O->First = S;
    O->FaultAll = Faults;
  }
  O->FaultAny |= Faults;
  O->FaultAll &= Faults;
  O->IsolationChanges |= OppoRamIsolationChanges (&O->First, &S);

  for (UINTN I = 0; I < 5; ++I) {
    if (V[I] == MAX_UINT32) Invalid = TRUE;
    Seen |= V[I];
    V[I] &= Masks[I];
    if (O->Samples && V[I] != O->Last[I]) Changed = TRUE;
    O->Last[I] = V[I];
    O->Any[I] |= V[I];
    O->All[I] = O->Samples ? O->All[I] & V[I] : V[I];
  }
  O->Invalid += Invalid || !Seen;
  O->Changes += Changed;
  O->Clock   += (V[0] & BIT6) != 0;
  O->Apsrc   += (V[0] & BIT7) != 0;
  O->State   += (V[0] & BIT11) != 0;
  O->Wake    += V[3] != 0;
  O->Mailbox += V[4] != 0; // status indicator only, no mailbox contents
  O->Dsp     += (V[2] & 0xFC0U) != 0;
  O->Scp     += (V[2] & 0x03FU) != 0;
  O->Conn    += (V[1] & 0xFC000U) != 0;
  O->Modem   += (V[1] & 0x03FFFU) != 0;
  ++O->Samples;
}

#endif
