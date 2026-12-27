/** Original bounded MT6779 display observer; register contracts only were researched.
  SPDX-License-Identifier: BSD-2-Clause
**/
#include "DisplayProbe.h"
#include <OppoNativeProfile.h>

STATIC BOOLEAN Match (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Path, CONST CHAR8 *Name,
                      CONST VOID *Expected, UINT32 Size)
{
  CONST VOID *Value;
  UINT32 Bytes;
  if (OppoFdtProperty (View, Path, Name, &Value, &Bytes) != EFI_SUCCESS || Bytes != Size)
    return FALSE;
  for (UINT32 I = 0; I < Size; I++)
    if (((CONST UINT8 *)Value)[I] != ((CONST UINT8 *)Expected)[I]) return FALSE;
  return TRUE;
}

STATIC BOOLEAN Binding (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Path,
                        CONST CHAR8 *Compatible, UINT32 CompatibleBytes, UINT32 Base)
{
  CONST VOID *Status;
  UINT32 Bytes;
  UINT8 Reg[16] = {0};
  for (UINT32 I = 0; I < 4; I++) Reg[4 + I] = (UINT8)(Base >> (24 - 8*I));
  Reg[14] = 0x10; /* Exactly one 4 KiB resource with 64-bit address/size cells. */
  if (!Match (View, Path, "compatible", Compatible, CompatibleBytes) ||
      !Match (View, Path, "reg", Reg, sizeof (Reg))) return FALSE;
  EFI_STATUS Result = OppoFdtProperty (View, Path, "status", &Status, &Bytes);
  if (Result == EFI_NOT_FOUND) return TRUE;
  return Result == EFI_SUCCESS &&
    (Match (View, Path, "status", "okay", 5) || Match (View, Path, "status", "ok", 3));
}

STATIC EFI_STATUS SnapshotDisplay (CONST OPPO_FDT_VIEW *View, OPPO_DISPLAY_READ32 Read,
                                   VOID *Context, OPPO_DISPLAY_SNAPSHOT *Output, BOOLEAN Handoff)
{
  STATIC CONST UINT8 Two[] = {0,0,0,2};
  STATIC CONST CHAR8 *Paths[] = {"/soc/disp_ovl0@14008000", "/soc/disp_ovl0_2l@14009000",
                               "/soc/disp_ovl1_2l@1400a000"};
  STATIC CONST CHAR8 *Compatible[] = {"mediatek,mt6779-disp_ovl0", "mediatek,mt6779-disp_ovl0_2l",
                                    "mediatek,mt6779-disp_ovl1_2l"};
  STATIC CONST UINT32 CompatibleBytes[] = {sizeof ("mediatek,mt6779-disp_ovl0"),
      sizeof ("mediatek,mt6779-disp_ovl0_2l"), sizeof ("mediatek,mt6779-disp_ovl1_2l")};
  STATIC CONST CHAR8 MmsysCompatible[] = "mediatek,mt6779-mmsys\0syscon";
  OPPO_DISPLAY_SNAPSHOT Candidate = {0};
  if (Output == NULL) return EFI_INVALID_PARAMETER;
  *Output = Candidate;
  if (View == NULL || Read == NULL) return EFI_INVALID_PARAMETER;
  if (!Match (View, "/", "compatible", "mediatek,MT6779", sizeof ("mediatek,MT6779")) ||
      !Match (View, "/soc", "#address-cells", Two, 4) ||
      !Match (View, "/soc", "#size-cells", Two, 4) ||
      !Match (View, "/soc", "ranges", "", 0) ||
      !Binding (View, "/soc/clock-controller@14000000", MmsysCompatible,
                sizeof (MmsysCompatible), 0x14000000))
    return EFI_UNSUPPORTED;
  for (UINT32 B = 0; B < 3; B++)
    if (!Binding (View, Paths[B], Compatible[B], CompatibleBytes[B], 0x14008000U + B*0x1000U))
      return EFI_UNSUPPORTED;
  if (Read (Context, 0x14000100, &Candidate.ClockGate) != EFI_SUCCESS) return EFI_DEVICE_ERROR;
  if (Handoff && (Candidate.ClockGate & 0x00700000U) != 0x00400000U) return EFI_UNSUPPORTED;
  for (UINT32 B = 0; B < 3; B++) {
    OPPO_DISPLAY_BANK *Bank = &Candidate.Banks[B];
    Bank->Base = 0x14008000U + B*0x1000U;
    Bank->ClockOff = (Candidate.ClockGate >> (20 + B)) & 1U;
    if (Bank->ClockOff) continue;
    UINT32 GlobalOffsets[] = {0x00c, 0x02c, 0x324, 0x024, 0x020};
    UINT32 *Values[] = {&Bank->Enable, &Bank->Sources, &Bank->Extended, &Bank->DataPath, &Bank->Roi};
    for (UINT32 I = 0; I < ARRAY_SIZE (GlobalOffsets); I++)
      if (Read (Context, Bank->Base + GlobalOffsets[I], Values[I]) != EFI_SUCCESS) return EFI_DEVICE_ERROR;
    // A handoff never needs register reads from an unexpected layer.
    if (Handoff && (Bank->Extended != 0 ||
        (B == 0 ? (Bank->Sources != 0x12 && Bank->Sources != 0x10) : Bank->Sources != 1)))
      return EFI_UNSUPPORTED;
    if ((Bank->Enable & 1U) == 0) continue;
    for (UINT32 L = 0; L < 7; L++) {
      OPPO_DISPLAY_LAYER *Layer = &Bank->Layers[L];
      BOOLEAN Extended = L >= 4;
      UINT32 Index = Extended ? L - 4 : L;
      if ((!Extended && Index >= (B == 0 ? 4U : 2U)) ||
          (((Extended ? Bank->Extended : Bank->Sources) >> Index) & 1U) == 0) continue;
      Layer->Enabled = 1;
      UINT32 Control = (Extended ? 0x330U : 0x030U) + Index*0x20U;
      UINT32 Address = Extended ? 0xfb0U + Index*4U : 0xf40U + Index*0x20U;
      UINT32 Offsets[] = {Control, Address, Control + 8, Control + 12, Control + 20};
      UINT32 *Fields[] = {&Layer->Control, &Layer->Address, &Layer->Size, &Layer->Offset, &Layer->Pitch};
      for (UINT32 I = 0; I < ARRAY_SIZE (Offsets); I++)
        if (Read (Context, Bank->Base + Offsets[I], Fields[I]) != EFI_SUCCESS) return EFI_DEVICE_ERROR;
    }
  }
  *Output = Candidate;
  return EFI_SUCCESS;
}

EFI_STATUS OppoDisplayReadSnapshot (CONST OPPO_FDT_VIEW *View, OPPO_DISPLAY_READ32 Read,
                                    VOID *Context, OPPO_DISPLAY_SNAPSHOT *Output)
{
  return SnapshotDisplay (View, Read, Context, Output, FALSE);
}

// Both layouts were measured on CPH2205. The low half of L_PITCH is the
// stride. Require the entire primary control and pitch to stay unchanged
// throughout the handoff, including the bits we do not interpret.
STATIC BOOLEAN KnownComposition (CONST OPPO_DISPLAY_SNAPSHOT *S, UINT32 Sources)
{
  CONST OPPO_DISPLAY_BANK *Overlay = &S->Banks[0], *Gop = &S->Banks[1];
  CONST OPPO_DISPLAY_LAYER *Inherited = &Overlay->Layers[1], *Main = &Gop->Layers[0];
  if (Overlay->ClockOff || Gop->ClockOff || S->Banks[2].ClockOff != 1 ||
      Overlay->Enable != 1 || Gop->Enable != 1 ||
      Overlay->Sources != Sources || Gop->Sources != 1 ||
      Overlay->Extended != 0 || Gop->Extended != 0 ||
      Overlay->DataPath != 0x07000001 || Gop->DataPath != 0x07000001 ||
      Overlay->Roi != 0x09600438 || Gop->Roi != 0x09600438 ||
      !Main->Enabled || Main->Address != OPPO_NATIVE_FB_BASE ||
      (Main->Control != 0x31ff && Main->Control != 0x21ff) ||
      (Main->Pitch & 0xffffU) != OPPO_NATIVE_FB_STRIDE ||
      Main->Size != 0x09600438 || Main->Offset != 0)
    return FALSE;
  if (Sources == 0x10) return !Inherited->Enabled;
  return Sources == 0x12 && Inherited->Enabled &&
         Inherited->Address == OPPO_NATIVE_FB_BASE + OPPO_NATIVE_FB_STRIDE * OPPO_NATIVE_FB_HEIGHT &&
         Inherited->Control == 0x21ff && Inherited->Pitch == 0x21ff10e0 &&
         Inherited->Size == 0x09600438 && Inherited->Offset == 0;
}

STATIC BOOLEAN Unchanged (CONST OPPO_DISPLAY_SNAPSHOT *S, CONST OPPO_DISPLAY_CLEAN_RESULT *Result,
                          UINT32 Sources)
{
  CONST OPPO_DISPLAY_LAYER *Main = &S->Banks[1].Layers[0];
  return KnownComposition (S, Sources) && Main->Control == Result->Control &&
         Main->Pitch == Result->Pitch;
}

STATIC BOOLEAN ReservedSurfaces (CONST OPPO_BOOT_HANDOFF *Handoff)
{
  // LK reserves both surfaces consecutively. Neither is mapped or sampled here.
  if (!Handoff->NativePanelFound || !Handoff->NativeFramebufferPresent ||
      !Handoff->NativeFramebufferCoveredByReservation ||
      Handoff->NativeFramebuffer.Base != OPPO_NATIVE_FB_BASE ||
      Handoff->NativeFramebuffer.Length < (OPPO_NATIVE_FB_STRIDE + OPPO_NATIVE_FB_WIDTH * 4U) * OPPO_NATIVE_FB_HEIGHT ||
      Handoff->NativeFramebuffer.Length > OPPO_NATIVE_DRAM_END - OPPO_NATIVE_FB_BASE)
    return FALSE;
  return TRUE;
}

EFI_STATUS OppoDisplayHideInherited (CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
                                     OPPO_DISPLAY_READ32 Read, OPPO_DISPLAY_WRITE32 Write,
                                     OPPO_DISPLAY_SETTLE Settle, VOID *Context,
                                     OPPO_DISPLAY_CLEAN_RESULT *Result)
{
  OPPO_DISPLAY_SNAPSHOT Snapshot;
  OPPO_DISPLAY_CLEAN_RESULT Empty = {0};
  UINT32 Current;
  if (Result == NULL) return EFI_INVALID_PARAMETER;
  *Result = Empty;
  if (View == NULL || Handoff == NULL || Read == NULL || Write == NULL || Settle == NULL)
    return EFI_INVALID_PARAMETER;
  if (!ReservedSurfaces (Handoff)) return EFI_UNSUPPORTED;

  EFI_STATUS Status = SnapshotDisplay (View, Read, Context, &Snapshot, TRUE);
  if (Status != EFI_SUCCESS) return Status;
  Result->Before = Snapshot.Banks[0].Sources;
  Result->Control = Snapshot.Banks[1].Layers[0].Control;
  Result->Pitch = Snapshot.Banks[1].Layers[0].Pitch;
  if (!KnownComposition (&Snapshot, Result->Before)) return EFI_UNSUPPORTED;
  Status = SnapshotDisplay (View, Read, Context, &Snapshot, TRUE);
  if (Status != EFI_SUCCESS) return Status;
  if (!Unchanged (&Snapshot, Result, Result->Before)) return EFI_ABORTED;

  if (Read (Context, 0x1400802c, &Current) != EFI_SUCCESS) return EFI_DEVICE_ERROR;
  if (Current != Result->Before) return EFI_ABORTED;
  if (Current == 0x12) {
    Result->Attempted = TRUE;
    Status = Write (Context, 0x1400802c, 0x10);
    if (Status != EFI_SUCCESS) return Status;
  }
  if (Read (Context, 0x1400802c, &Result->After) != EFI_SUCCESS || Result->After != 0x10)
    return EFI_DEVICE_ERROR;
  Status = Settle (Context, 40);
  if (Status != EFI_SUCCESS) return Status;
  Status = SnapshotDisplay (View, Read, Context, &Snapshot, TRUE);
  if (Status != EFI_SUCCESS) return Status;
  Result->Stable = Unchanged (&Snapshot, Result, 0x10);
  return Result->Stable ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

#ifdef OPPO_WINPE_OPAQUE
// GOP's fourth byte is reserved. Only this lab requests constant blending
// on the verified primary plane. Do not edit client pixels or other layers.
EFI_STATUS OppoDisplayOpaque (CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff,
                              CONST OPPO_DISPLAY_CLEAN_RESULT *Clean, OPPO_DISPLAY_READ32 Read,
                              OPPO_DISPLAY_WRITE32 Write, OPPO_DISPLAY_SETTLE Settle, VOID *Context,
                              OPPO_DISPLAY_BLEND_RESULT *Result)
{
  OPPO_DISPLAY_SNAPSHOT Snapshot;
  OPPO_DISPLAY_BLEND_RESULT Empty = {0};
  UINT32 Current;
  EFI_STATUS Status;
  if (Result == NULL) return EFI_INVALID_PARAMETER;
  *Result = Empty;
  if (View == NULL || Handoff == NULL || Clean == NULL || Read == NULL || Write == NULL || Settle == NULL)
    return EFI_INVALID_PARAMETER;
  if (!ReservedSurfaces (Handoff) || !Clean->Stable || Clean->After != 0x10 ||
      Clean->Before != (Clean->Attempted ? 0x12U : 0x10U) ||
      Clean->Pitch != OPPO_GOP_PITCH_LK)
    return EFI_UNSUPPORTED;

  // Reject a stale handoff and any change between full samples.
  for (UINT32 Pass = 0; Pass < 2; Pass++) {
    Status = SnapshotDisplay (View, Read, Context, &Snapshot, TRUE);
    if (Status != EFI_SUCCESS) return Status;
    if (!Unchanged (&Snapshot, Clean, 0x10)) return EFI_ABORTED;
  }
  if (Read (Context, OPPO_GOP_PITCH_REG, &Current) != EFI_SUCCESS) return EFI_DEVICE_ERROR;
  if (Current != OPPO_GOP_PITCH_LK) return EFI_ABORTED;

  Result->Attempted = TRUE;
  Status = Write (Context, OPPO_GOP_PITCH_REG, OPPO_GOP_PITCH_OPAQUE);
  if (Status != EFI_SUCCESS) return Status;
  if (Read (Context, OPPO_GOP_PITCH_REG, &Result->Readback) != EFI_SUCCESS ||
      Result->Readback != OPPO_GOP_PITCH_OPAQUE) return EFI_DEVICE_ERROR;

  // A lost or disputed write must never trigger a retry on an unknown plane.
  Status = Settle (Context, 40);
  if (Status != EFI_SUCCESS) return Status;
  Status = SnapshotDisplay (View, Read, Context, &Snapshot, TRUE);
  if (Status != EFI_SUCCESS) return Status;
  OPPO_DISPLAY_CLEAN_RESULT Expected = *Clean;
  Expected.Pitch = OPPO_GOP_PITCH_OPAQUE;
  Result->Stable = Unchanged (&Snapshot, &Expected, 0x10);
  return Result->Stable ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}
#endif
