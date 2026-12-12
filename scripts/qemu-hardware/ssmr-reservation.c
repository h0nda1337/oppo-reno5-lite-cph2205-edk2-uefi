/* SPDX-License-Identifier: BSD-2-Clause */
/* AAVMF test fixture, installed only in the disposable QEMU ESP. */
#include <Library/OppoMemoryPlanLib.h>

STATIC_ASSERT (TEST_RESERVE_MIB > 0 && TEST_RESERVE_MIB * SIZE_1MB <= OPPO_SSMR_SIZE,
               "Reservation must fit within the SSMR interval");

EFI_STATUS EFIAPI ReserveMain (EFI_HANDLE Image, EFI_SYSTEM_TABLE *System)
{
  EFI_PHYSICAL_ADDRESS Base = OPPO_SSMR_BASE;
  (VOID)Image;
  EFI_STATUS Status = System->BootServices->AllocatePages (AllocateAddress, EfiReservedMemoryType,
           EFI_SIZE_TO_PAGES (TEST_RESERVE_MIB * SIZE_1MB), &Base);
#if TEST_FENCE_CANDIDATES
  for (UINT64 Block = 0xa0000000; !EFI_ERROR (Status) && Block < 0xbf000000; Block += SIZE_16MB) {
    Base = Block;
    Status = System->BootServices->AllocatePages (AllocateAddress, EfiReservedMemoryType, 1, &Base);
  }
#endif
  return Status;
}
