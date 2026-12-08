/* SPDX-License-Identifier: BSD-2-Clause */
#include "CpuStart.h"
#include <Library/OppoAcpiLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/PcdLib.h>
EFI_STATUS OppoCpuCheckForOs (CONST OPPO_ACPI_PROFILE *);
UINT64 EFIAPI OppoCpuMidrValue (VOID);

static VOID Delay (UINTN Us) { gBS->Stall (Us); }

VOID OppoRunCpuStartLab (CONST OPPO_ACPI_PROFILE *Profile)
{
  STATIC CONST volatile CHAR8 Identity[] = "OPPO_CPU_PSCI_START_OFF_NO_OS_LAB_V1";
  if (Identity[0] != 'O' || !FeaturePcdGet (PcdNativeCpuStartLab) || !FeaturePcdGet (PcdNativeCpuProfileLab) ||
      !FeaturePcdGet (PcdNativeAcpiProfileLab) || FeaturePcdGet (PcdNativeSdBootLab) ||
      FeaturePcdGet (PcdNativeAcpiInstallLab)) return;
  EFI_STATUS S = OppoCpuCheckForOs (Profile);
  EFI_PHYSICAL_ADDRESS Page = 0;
  if (!EFI_ERROR (S)) S = gBS->AllocatePages (AllocateAnyPages, EfiBootServicesData, 1, &Page);
  for (UINTN I = 0; I < OPPO_ACPI_CPU_COUNT && !EFI_ERROR (S); I++) {
    UINT64 Aff = Profile->Cpu[I].Mpidr;
    UINT64 Midr = OppoCpuMidrValue ();
    if (I) {
      OPPO_CPU_MAILBOX *Box = (VOID *)(UINTN)Page;
      S = OppoStartAndStopCpu (Aff, Box, Delay);
      Midr = EFI_ERROR (S) ? 0 : Box->Midr;
    }
    if (!EFI_ERROR (S) && ((Midr >> 24) != 0x41 ||
        ((Midr >> 4) & 0xfff) != (Aff >= 0x600 ? 0xd0aU : 0xd05U)))
      S = EFI_COMPROMISED_DATA;
    DEBUG ((DEBUG_INFO, "CPU LAB AFF=%Lx MIDR=%Lx RESULT=%r\n", Aff, Midr, S));
  }
  // On timeout an AP may still hold this address. Retain the page until reset.
  if (!EFI_ERROR (S)) gBS->FreePages (Page, 1);
  DEBUG ((DEBUG_INFO, "CPU START/OFF LAB=%r\n", S));
}
