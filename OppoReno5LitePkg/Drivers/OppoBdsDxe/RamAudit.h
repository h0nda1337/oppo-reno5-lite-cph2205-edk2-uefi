/** @file
  Read-only checks for the SLOT memory model on both sides of the sweep.
  SPDX-License-Identifier: BSD-2-Clause
**/
#ifndef OPPO_RAM_AUDIT_H
#define OPPO_RAM_AUDIT_H

#ifdef OPPO_LINUX_AUDIT_LAB
#ifndef OPPO_LINUX_SLOT_LAB
#error This check requires the full Linux SLOT profile
#endif
#include "RamExclusions.h"

typedef struct {
  CONST EFI_MEMORY_DESCRIPTOR *Map;
  UINTN Bytes, Stride;
  CONST EFI_HOB_GENERIC_HEADER *Hobs;
  UINT64 HobLimit;
  EFI_DXE_SERVICES *Dxe;
  UINT64 (*ReadPar)(UINT64 Address);
} OPPO_AUDIT_INPUT;

typedef struct {
  UINT32 Stage, Resources, Allocations, GcdRanges, Pages;
  UINT32 BeforeKiB, FinalKiB;
  UINT64 Acpi;
  UINTN RuntimeCount;
  struct {
    UINT64 Base, Size;
    UINT32 Type;
  } Runtime[32];
} OPPO_AUDIT_STATE;

CONST CHAR8 *OppoAuditSnapshot (
  OPPO_AUDIT_STATE *State, UINT32 Stage, CONST OPPO_AUDIT_INPUT *Input, UINT64 *At
  );

BOOLEAN OppoAuditIdentity (EFI_SYSTEM_TABLE *St, CONST OPPO_AUDIT_STATE *State);
CONST CHAR8 *OppoAuditStage (EFI_SYSTEM_TABLE *St, UINT32 Stage, UINT64 *At);
BOOLEAN OppoAuditReceipt (CHAR16 *Buffer, UINTN Bytes, CONST CHAR16 *Options);
#endif
#endif
