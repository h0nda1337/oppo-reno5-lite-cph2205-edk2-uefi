/* SPDX-License-Identifier: BSD-2-Clause */
/* AAVMF test fixture, installed only in the disposable QEMU ESP. */
#include <Library/OppoMemoryPlanLib.h>

STATIC_ASSERT (TEST_RESERVE_MIB > 0 && TEST_RESERVE_MIB * SIZE_1MB <= OPPO_SSMR_SIZE,
               "Reservation must fit within the SSMR interval");

EFI_STATUS EFIAPI ReserveMain (EFI_HANDLE Image, EFI_SYSTEM_TABLE *System)
{
  EFI_PHYSICAL_ADDRESS Base = OPPO_SSMR_BASE;
  (VOID)Image;
  return System->BootServices->AllocatePages (AllocateAddress, EfiReservedMemoryType,
           EFI_SIZE_TO_PAGES (TEST_RESERVE_MIB * SIZE_1MB), &Base);
}
