/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef OPPO_UFS_READ_LIB_H
#define OPPO_UFS_READ_LIB_H

#include <Uefi.h>
#include <Protocol/BlockIo.h>

// Exclusive, synchronous legacy UFSHCI transport. The owner supplies a
// coherent, page-aligned 12 KiB common buffer and serializes all calls.
// DMA memory must stay mapped until Stop succeeds, including on timeout.
typedef struct {
  VOID *Context;
  EFI_STATUS (*Read32)(VOID *, UINT32, UINT32 *);
  EFI_STATUS (*Write32)(VOID *, UINT32, UINT32);
  VOID (*DelayUs)(UINTN);
  UINT8 *Common;
  EFI_PHYSICAL_ADDRESS Bus;
  BOOLEAN Owned;
  BOOLEAN Ready;
  UINT8 Tag;
} OPPO_UFS_HOST;

typedef struct {
  EFI_BLOCK_IO_PROTOCOL Block;
  EFI_BLOCK_IO_MEDIA Media;
  OPPO_UFS_HOST *Host;
  UINT8 Lun;
} OPPO_UFS_LU;

EFI_STATUS OppoUfsStart (OPPO_UFS_HOST *Host);
EFI_STATUS OppoUfsStop (OPPO_UFS_HOST *Host);
// Issue REPORT LUNS to the report well-known LU. Publish the general LU mask
// only after validating the full list; boot and RPMB LUs are never opened.
EFI_STATUS OppoUfsListLus (OPPO_UFS_HOST *Host, UINT8 *Mask);
// Only general-purpose LUs 0..7. Never addresses the boot or RPMB well-known LU.
EFI_STATUS OppoUfsOpenLu (OPPO_UFS_HOST *Host, UINT8 Lun, OPPO_UFS_LU *Unit);

#endif
