/* SPDX-License-Identifier: BSD-2-Clause */
#include "CpuStart.h"
#include <IndustryStandard/ArmStdSmc.h>

extern UINTN OppoLabSmc (UINTN Function, UINTN Arg1, UINTN Arg2, UINTN Arg3);
extern VOID OppoSecondaryEntry (VOID);
EFI_STATUS OppoStartAndStopCpu (UINT64 Affinity, OPPO_CPU_MAILBOX *Box, VOID (*Delay)(UINTN))
{
  UINT64 BootAffinity, Frequency, Ctr;
  __asm__ volatile ("mrs %0, mpidr_el1" : "=r"(BootAffinity));
  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(Frequency));
  __asm__ volatile ("mrs %0, ctr_el0" : "=r"(Ctr));
  if (!Box || ((UINTN)Box & 4095) || !Delay || !Frequency ||
      (Affinity & ~0xff00ffffffULL) || Affinity == (BootAffinity & 0xff00ffffffULL))
    return EFI_INVALID_PARAMETER;
  // The assembly publishes one mailbox cache line. A55, A75 and the emulated
  // A76 have a 64-byte data line. Isolate the page from unrelated firmware data.
  if (((Ctr >> 16) & 15) != 4) return EFI_UNSUPPORTED;
  if (OppoLabSmc (ARM_SMC_ID_PSCI_AFFINITY_INFO_AARCH64, Affinity, 0, 0) != 1)
    return EFI_NOT_READY;
  Box->Challenge = 0x12340000 + Affinity;
  Box->Reply = 0;
  __asm__ volatile ("dc cvac, %0\n dsb sy" :: "r"(Box) : "memory");
  if (OppoLabSmc (ARM_SMC_ID_PSCI_CPU_ON_AARCH64, Affinity, (UINTN)OppoSecondaryEntry, (UINTN)Box))
    return EFI_DEVICE_ERROR;
  for (UINTN Poll = 0; Poll < 2000; Poll++) {
    __asm__ volatile ("dc ivac, %0\n dsb sy" :: "r"(Box) : "memory");
    if (Box->Reply == ~Box->Challenge &&
        OppoLabSmc (ARM_SMC_ID_PSCI_AFFINITY_INFO_AARCH64, Affinity, 0, 0) == 1)
      return ((Box->Affinity & 0xff00ffffffULL) == Affinity && Box->Frequency == Frequency &&
              Box->Delta && Box->Midr) ? EFI_SUCCESS : EFI_COMPROMISED_DATA;
    Delay (1000);
  }
  return EFI_TIMEOUT;
}
