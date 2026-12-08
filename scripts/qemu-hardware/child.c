/* SPDX-License-Identifier: BSD-2-Clause */
#include <Uefi.h>
EFI_STATUS EFIAPI ChildMain (EFI_HANDLE Image, EFI_SYSTEM_TABLE *Table)
{
  return Image && Table && Table->Hdr.Signature == EFI_SYSTEM_TABLE_SIGNATURE ? EFI_SUCCESS : EFI_ABORTED;
}
