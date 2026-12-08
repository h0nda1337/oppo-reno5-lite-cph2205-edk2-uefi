/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef OPPO_CPU_START_H
#define OPPO_CPU_START_H
#include <Uefi.h>

typedef struct {
  UINT64 Affinity, Midr, Frequency, Delta, Challenge, Reply;
} OPPO_CPU_MAILBOX;

// Caller supplies one exclusively owned, identity-mapped page and a PSCI SMC
// target distinct from the boot CPU. Do not reuse it after a timeout.
EFI_STATUS OppoStartAndStopCpu (UINT64 Affinity, OPPO_CPU_MAILBOX *Box, VOID (*Delay)(UINTN));
#endif
