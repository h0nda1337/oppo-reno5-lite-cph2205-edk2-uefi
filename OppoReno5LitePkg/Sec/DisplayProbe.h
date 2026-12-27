/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef OPPO_DISPLAY_PROBE_H
#define OPPO_DISPLAY_PROBE_H
#include <Library/OppoHandoffLib.h>

typedef EFI_STATUS (EFIAPI *OPPO_DISPLAY_READ32)(VOID *Context, UINT64 Address, UINT32 *Value);
typedef EFI_STATUS (EFIAPI *OPPO_DISPLAY_WRITE32)(VOID *Context, UINT64 Address, UINT32 Value);
typedef struct { UINT32 Enabled, Control, Address, Size, Offset, Pitch; } OPPO_DISPLAY_LAYER;
typedef struct {
  UINT32 Base, ClockOff, Enable, Sources, Extended, DataPath, Roi;
  OPPO_DISPLAY_LAYER Layers[7]; /* Four physical slots followed by three extended slots. */
} OPPO_DISPLAY_BANK;
typedef struct { UINT32 ClockGate; OPPO_DISPLAY_BANK Banks[3]; } OPPO_DISPLAY_SNAPSHOT;

/* No register writes. All live FDT bindings must validate before the first read.
 * Gated banks and disabled layers are skipped. No buffer addresses are dereferenced. */
EFI_STATUS OppoDisplayReadSnapshot (CONST OPPO_FDT_VIEW *View, OPPO_DISPLAY_READ32 Read,
                                    VOID *Context, OPPO_DISPLAY_SNAPSHOT *Output);

typedef EFI_STATUS (EFIAPI *OPPO_DISPLAY_SETTLE)(VOID *Context, UINT32 Milliseconds);
typedef struct {
  BOOLEAN Attempted, Stable;
  UINT32 Before, After, Control, Pitch;
} OPPO_DISPLAY_CLEAN_RESULT;
/* After LK, before DXE. Validate the reservation, bindings and both active
 * surfaces twice. Only OVL0 SRC_CON bit1 can change. Check LC and the GOP
 * again after 40 ms. A changed profile never triggers a second write. */
EFI_STATUS OppoDisplayHideInherited (CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
                                     OPPO_DISPLAY_READ32 Read, OPPO_DISPLAY_WRITE32 Write,
                                     OPPO_DISPLAY_SETTLE Settle, VOID *Context,
                                     OPPO_DISPLAY_CLEAN_RESULT *Result);

#ifdef OPPO_WINPE_OPAQUE
// OVL0_2L L0_PITCH. Preserve stride, format, routing and all other flags.
#define OPPO_GOP_PITCH_REG     0x14009044U
#define OPPO_GOP_PITCH_LK      0x21ff1100U
#define OPPO_GOP_PITCH_OPAQUE  (OPPO_GOP_PITCH_LK | (1U << 28))
typedef struct {
  BOOLEAN Attempted, Stable;
  UINT32 Readback;
} OPPO_DISPLAY_BLEND_RESULT;

EFI_STATUS OppoDisplayOpaque (CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
                              CONST OPPO_DISPLAY_CLEAN_RESULT *Clean, OPPO_DISPLAY_READ32 Read,
                              OPPO_DISPLAY_WRITE32 Write, OPPO_DISPLAY_SETTLE Settle, VOID *Context,
                              OPPO_DISPLAY_BLEND_RESULT *Result);
#endif
#endif
