/** @file
  Original OPPO SEC startup using generic EDK2 core services.
  Experimental: build/inspection only until a physical session validates it.
  SPDX-License-Identifier: BSD-2-Clause
**/
#include <PiPei.h>
#include <Pi/PiBootMode.h>
#include <IndustryStandard/ArmStdSmc.h>
#include <Guid/OppoBootInfo.h>
#include <Guid/OppoAcpiHandoff.h>
#include <OppoSecEntry.h>
#include <OppoNativeProfile.h>
#include <OppoRamPageLab.h>
#include <Library/ArmLib.h>
#include <Library/ArmMmuLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/PcdLib.h>
#include <Library/DebugLib.h>
#include <Library/OppoDebugLog.h>
#include <Library/HobLib.h>
#include <Library/PrePiLib.h>
#include <Library/PrePiHobListPointerLib.h>
#include <Library/OppoFdtLib.h>
#include <Library/OppoFrameBufferLib.h>
#include <Library/OppoMemoryPlanLib.h>
#ifdef OPPO_LINUX_GRAIN_LAB
#include <OppoGrainLab.h>
#endif
#if defined (OPPO_LINUX_PREFIX_LAB) || defined (OPPO_ISOLATION_PROBE)
#include <OppoRamIsolation.h>
#endif
#ifdef OPPO_ISOLATION_PROBE
#include <Library/OppoGlyphs.h>
#endif
#include <Library/PrintLib.h>
#ifdef OPPO_SPM_PROBE
#include <OppoSpmObservation.h>
#endif
#include <Library/OppoHandoffLib.h>
#include "DisplayProbe.h"

VOID EFIAPI ProcessLibraryConstructorList (VOID);

typedef struct {
  CONST OPPO_SEC_ENTRY_CONTEXT *Entry;
  OPPO_BOOT_HANDOFF Handoff;
  OPPO_EARLY_MEMORY_PLAN Plan;
  OPPO_ADDITIONAL_MEMORY_PLAN Extra;
  UINT32 PsciVersion;
  UINT32 FdtBytes;
  BOOLEAN SdProfile;
  BOOLEAN SdPowerProfile;
#ifdef OPPO_WINDOWS_TOUCH_LAB
  BOOLEAN TouchProfile;
#endif
  BOOLEAN SdVoltageProfile;
} BOOT_STATE;

STATIC BOOLEAN mResetReady;
// Keep the separate verification subset out of SEC's 16 KiB entry stack.
STATIC OPPO_ADDITIONAL_MEMORY_PLAN mLinuxTails;
STATIC BOOLEAN mMarkerReady;
STATIC OPPO_FB_CONTEXT mMarker;

STATIC UINT64 BigNumber (CONST UINT8 *P, UINTN Bytes)
{
  UINT64 Value = 0;
  for (UINTN I = 0; I < Bytes; I++) Value = (Value << 8) | P[I];
  return Value;
}

STATIC VOID Stage (UINTN Number, EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color)
{
  if (mMarkerReady)
    OppoFbBlt (&mMarker, &Color, sizeof (Color), EfiBltVideoFill,
               0, 0, 0, 160 + Number * 32, OPPO_NATIVE_FB_WIDTH, 24, 0);
}

STATIC VOID Stop (VOID)
{
  Stage (3, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL){0, 0, 255, 0});
  if (mResetReady) ArmCallSmc0 (ARM_SMC_ID_PSCI_SYSTEM_RESET, NULL, NULL, NULL);
  CpuDeadLoop ();
}

STATIC VOID ObserveAndReset (CONST OPPO_SEC_ENTRY_CONTEXT *Entry)
{
  if (Entry->CounterFrequency > 1000000000ULL) Stop ();
  UINT64 Start = ArmReadCntPct ();
#if defined (OPPO_LINUX_PREFIX_LAB) || defined (OPPO_ISOLATION_PROBE)
  UINT64 Ticks = Entry->CounterFrequency * 60;
#else
  UINT64 Ticks = Entry->CounterFrequency * 10;
#endif
  while (ArmReadCntPct () - Start < Ticks) CpuPause ();
  // This request is a test of PSCI, not a proven fallback for a CPU exception.
  ArmCallSmc0 (ARM_SMC_ID_PSCI_SYSTEM_RESET, NULL, NULL, NULL);
  Stop ();
  for (;;) CpuDeadLoop ();
}

#ifdef OPPO_LINUX_PREFIX_LAB
STATIC VOID RequirePrefixIsolation (CONST OPPO_SEC_ENTRY_CONTEXT *Entry)
{
  OPPO_RAM_ISOLATION S;
  BOOLEAN Isolated = OppoConfirmRamIsolation (&S);
  DEBUG ((DEBUG_INFO, "PREFIX ISOLATION %a PWR=%08x/%08x MD=%08x CONN=%08x\n",
          Isolated ? "PASS" : "FAIL", S.Power, S.Power2, S.Modem, S.Conn));
  DEBUG ((DEBUG_INFO, "PREFIX BUS ENABLE=%08x/%08x ACK=%08x/%08x\n",
          S.Enabled, S.Enabled2, S.Ack, S.Ack2));
  if (!Isolated) {
    DEBUG ((DEBUG_ERROR, "RAM PREFIX STOP BEFORE DXE. RESET IN 60 SECONDS\n"));
    ObserveAndReset (Entry);
  }
}
#endif

#ifdef OPPO_ISOLATION_PROBE
// 36 columns, 12 lines. Keep the full report above the inherited LK warning.
STATIC VOID IsolationReport (CONST CHAR8 *Text)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color = {0, 0, 0, 0};
  UINTN Column = 0, Line = 0;
#ifdef OPPO_SPM_PROBE
  CONST UINTN Top = 700;
#else
  CONST UINTN Top = 840;
#endif
  OppoFbBlt (&mMarker, &Color, sizeof (Color), EfiBltVideoFill, 0, 0, 0, Top, OPPO_NATIVE_FB_WIDTH, 600, 0);
  Color.Red = Color.Green = Color.Blue = 255;
  while (*Text && Line < 12) {
    CHAR8 C = *Text++;
    if (C == '\r') continue;
    if (C == '\n') { Column = 0; Line++; continue; }
    if (Column >= 36) continue;
    CONST GLYPH *Glyph = FindGlyph (C);
    if (Glyph) {
      for (UINTN Y = 0; Y < 7; Y++)
        for (UINTN X = 0; X < 5; X++)
          if (Glyph->Rows[Y] & (1U << (4 - X)))
            OppoFbBlt (&mMarker, &Color, sizeof (Color), EfiBltVideoFill, 0, 0,
                       Column * 30 + X * 5, Top + Line * 50 + Y * 5, 5, 5, 0);
    }
    Column++;
  }
  MemoryFence ();
}

#ifdef OPPO_SPM_PROBE
STATIC VOID ObserveSpm (CONST OPPO_SEC_ENTRY_CONTEXT *Entry, CONST OPPO_FDT_VIEW *View,
                        CONST BOOT_STATE *State)
{
  OPPO_LK_LOW_REVIEW Low;
  OPPO_SPM_OBSERVATION O = {0};
  STATIC CHAR8 Report[512];
  UINT32 Late = 0;
  UINT64 Frequency = Entry->CounterFrequency;
  if (Frequency < OPPO_SPM_HZ || Frequency > 1000000000ULL ||
      OppoReviewLkLow (View, &State->Handoff, &State->Plan, &Low) != EFI_SUCCESS ||
      Low.Low[6] != 509568ULL * 1024) {
    IsolationReport ("LK SPM BINDINGS REJECTED\nNO SPM SAMPLES\nRESET IN 60 SECONDS");
    return;
  }
  UINT64 Start = ArmReadCntPct ();
  for (UINTN I = 0; I < OPPO_SPM_SAMPLES; ++I) {
    UINT64 Target = Frequency * I / OPPO_SPM_HZ;
    while (ArmReadCntPct () - Start < Target) CpuPause ();
    OppoSampleSpm (&O);
    if (ArmReadCntPct () - Start >= Frequency * (I + 1) / OPPO_SPM_HZ) ++Late;
  }
  AsciiSPrint (Report, sizeof (Report),
    "LK SPM N %u HZ %u LATE %u\nR13 %08x %08x\nQ0  %08x %08x\n"
    "Q1  %08x %08x\nQ2  %08x %08x\nQ3  %08x %08x\n"
    "CLK %u APS %u STATE %u\nWAKE %u BOX %u CHG %u\n"
    "DSP %u SCP %u CONN %u MD %u\nISO %02x AND %02x CHG %02x BAD %u\n"
    "LOW KIB %Lu ADDED 0\nRESET IN 60 SECONDS",
    O.Samples, OPPO_SPM_HZ, Late, O.Any[0], O.All[0], O.Any[1], O.All[1],
    O.Any[2], O.All[2], O.Any[3], O.All[3], O.Any[4], O.All[4],
    O.Clock, O.Apsrc, O.State, O.Wake, O.Mailbox, O.Changes,
    O.Dsp, O.Scp, O.Conn, O.Modem, O.FaultAny, O.FaultAll, O.IsolationChanges,
    O.Invalid, Low.Low[6] / 1024);
  IsolationReport (Report);
}
#else
STATIC VOID ObserveIsolation (CONST OPPO_SEC_ENTRY_CONTEXT *Entry, CONST OPPO_FDT_VIEW *View,
                              CONST BOOT_STATE *State)
{
  OPPO_LK_LOW_REVIEW Low;
  OPPO_RAM_ISOLATION First, S;
  STATIC CHAR8 Report[512];
  UINT32 Faults, Changes = 0;
  EFI_STATUS Status = OppoReviewLkLow (View, &State->Handoff, &State->Plan, &Low);
  if (Status != EFI_SUCCESS || Entry->CounterFrequency > 1000000000ULL) {
    IsolationReport ("LK BINDINGS REJECTED\nNO MMIO READS\nRESET IN 60 SECONDS");
    return;
  }
  OppoReadRamIsolation (&First);
  Faults = OppoRamIsolationFaults (&First);
  UINT64 Start = ArmReadCntPct ();
  for (UINTN I = 1; I <= 4; I++) {
    while (ArmReadCntPct () - Start < (Entry->CounterFrequency * I) / 2) CpuPause ();
    OppoReadRamIsolation (&S);
    Changes |= OppoRamIsolationChanges (&First, &S);
    Faults |= OppoRamIsolationFaults (&S);
  }
  AsciiSPrint (Report, sizeof (Report),
    "LK READ ONLY 5 SAMPLES\nPWR %08x %08x\nMD  %08x CONN %08x\n"
    "EN  %08x %08x\nACK %08x %08x\nFAULT %02x CHANGE %02x LAST %02x\n"
    "LOW KIB %Lu %Lu %Lu %Lu\nLOW KIB %Lu %Lu %Lu %Lu\nEDGES KIB %Lu %Lu\n"
    "NO EXTRA RAM ACCESSED\nRESET IN 60 SECONDS",
    S.Power, S.Power2, S.Modem, S.Conn, S.Enabled, S.Enabled2, S.Ack, S.Ack2,
    Faults, Changes, OppoRamIsolationFaults (&S),
    Low.Low[0]/1024, Low.Low[1]/1024, Low.Low[2]/1024, Low.Low[3]/1024,
    Low.Low[4]/1024, Low.Low[5]/1024, Low.Low[6]/1024, Low.Low[7]/1024,
    Low.Edge[0]/1024, Low.Edge[1]/1024);
  IsolationReport (Report);
}
#endif
#endif

STATIC VOID EntryProbe (CONST OPPO_SEC_ENTRY_CONTEXT *Entry)
{
  // Each build retains only its selected marker. Packaging rejects other modes.
  if (FeaturePcdGet (PcdNativeLkMemoryProbe)) {
#ifdef OPPO_SPM_PROBE
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_SEC_LK_SPM_RO_60S_V1";
#elif defined (OPPO_ISOLATION_PROBE)
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_SEC_LK_ISOLATION_RO_60S_V1";
#else
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_SEC_LK_MEMORY_INVENTORY_V1";
#endif
    if (Identity[0] != 'O') Stop ();
  } else if (FeaturePcdGet (PcdNativeDisplayProbe)) {
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_SEC_DISPLAY_READ_ONLY_PROBE_V1";
    if (Identity[0] != 'O') Stop ();
  } else if (FeaturePcdGet (PcdNativeMmuProbe)) {
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_SEC_MMU_PROBE_ONLY_V1";
    if (Identity[0] != 'O') Stop ();
  } else {
    STATIC CONST volatile CHAR8 Identity[] = "OPPO_SEC_PROBE_ONLY_V1";
    if (Identity[0] != 'O') Stop ();
  }
  Stage (FeaturePcdGet (PcdNativeMmuProbe) ? 2 : 1,
         (EFI_GRAPHICS_OUTPUT_BLT_PIXEL){255, 255, 255, 0});
  ObserveAndReset (Entry);
}

STATIC BOOLEAN RegisterMatches (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Path,
                                UINT64 Base, UINT64 MinimumSize, UINTN Offset)
{
  CONST VOID *Value;
  UINT32 Bytes;
  if (OppoFdtProperty (View, Path, "reg", &Value, &Bytes) != EFI_SUCCESS ||
      Offset > Bytes || Bytes - Offset < 16) return FALSE;
  CONST UINT8 *Reg = (CONST UINT8 *)Value + Offset;
  return (BOOLEAN)(BigNumber (Reg, 8) == Base && BigNumber (Reg + 8, 8) >= MinimumSize);
}

STATIC EFI_STATUS EFIAPI DisplayRead (VOID *Context, UINT64 Address, UINT32 *Value)
{
  (VOID)Context;
  if (Value == NULL || Address < 0x14000000 || Address > 0x1400affc || (Address & 3))
    return EFI_INVALID_PARAMETER;
  MemoryFence ();
  *Value = *(volatile UINT32 *)(UINTN)Address;
  MemoryFence ();
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI DisplayWrite (VOID *Context, UINT64 Address, UINT32 Value)
{
  (VOID)Context;
  // The EDK2 handoff may only disable the observed inherited layer, never replace
  // framebuffer addresses, pitch, formats, clocks, timing or lock state.
  if (Address != 0x1400802c || Value != 0x10) return EFI_INVALID_PARAMETER;
  MemoryFence ();
  *(volatile UINT32 *)(UINTN)Address = Value;
  MemoryFence ();
  return EFI_SUCCESS;
}

#ifdef OPPO_WINPE_OPAQUE
#ifndef OPPO_WINPE_LAB
#error Constant blending is restricted to the WinPE laboratory
#endif
STATIC EFI_STATUS EFIAPI DisplayBlendWrite (VOID *Context, UINT64 Address, UINT32 Value)
{
  (VOID)Context;
  if (Address != OPPO_GOP_PITCH_REG || Value != OPPO_GOP_PITCH_OPAQUE)
    return EFI_INVALID_PARAMETER;
  MemoryFence ();
  *(volatile UINT32 *)(UINTN)Address = Value;
  MemoryFence ();
  return EFI_SUCCESS;
}
#endif

STATIC EFI_STATUS EFIAPI DisplaySettle (VOID *Context, UINT32 Milliseconds)
{
  UINT64 Frequency = *(CONST UINT64 *)Context;
  UINT64 Ticks = (Frequency * Milliseconds + 999) / 1000;
  UINT64 Start = ArmReadCntPct ();
  // Before DXE timer services. Never spin forever on a stalled counter.
  for (UINT32 I = 0; I < 100000000U; ++I) {
    if (ArmReadCntPct () - Start >= Ticks) return EFI_SUCCESS;
    CpuPause ();
  }
  return EFI_TIMEOUT;
}

STATIC VOID TakeDisplay (CONST OPPO_FDT_VIEW *View, CONST OPPO_BOOT_HANDOFF *Handoff, UINT64 Frequency)
{
  STATIC CONST volatile CHAR8 Identity[] = "OPPO_SEC_DISPLAY_HANDOFF_V1";
  if (Identity[0] != 'O') return;
  OPPO_DISPLAY_CLEAN_RESULT Clean = {0};
  CHAR8 Message[160];
  EFI_STATUS Status = Frequency == 0 || Frequency > 1000000000ULL ? EFI_UNSUPPORTED :
    OppoDisplayHideInherited (View, Handoff, DisplayRead, DisplayWrite, DisplaySettle, &Frequency, &Clean);
  UINTN Bytes = AsciiSPrint (Message, sizeof (Message),
    "DISPLAY HANDOFF %r WRITE %u SRC %02x TO %02x STABLE %u\nGOP CTRL %08x PITCH %08x\n",
    Status, (UINT32)Clean.Attempted, Clean.Before, Clean.After, (UINT32)Clean.Stable,
    Clean.Control, Clean.Pitch);
#ifdef OPPO_WINPE_OPAQUE
  STATIC CONST volatile CHAR8 BlendIdentity[] = "OPPO_SEC_WINPE_OPAQUE_V1";
  OPPO_DISPLAY_BLEND_RESULT Blend = {0};
  EFI_STATUS BlendStatus = EFI_NOT_STARTED;
  if (Status == EFI_SUCCESS && BlendIdentity[0] == 'O')
    BlendStatus = OppoDisplayOpaque (View, Handoff, &Clean, DisplayRead, DisplayBlendWrite,
                                     DisplaySettle, &Frequency, &Blend);
  Bytes += AsciiSPrint (Message + Bytes, sizeof (Message) - Bytes,
    "GOP OPAQUE %r WRITE %u READ %08x STABLE %u\n",
    BlendStatus, (UINT32)Blend.Attempted, Blend.Readback, (UINT32)Blend.Stable);
#endif
  OppoDebugRecordDisplay (Message, Bytes, Clean.Stable);
}

STATIC VOID DisplayProfile (CONST OPPO_FDT_VIEW *View)
{
  OPPO_DISPLAY_SNAPSHOT Snapshot;
  EFI_STATUS Status = OppoDisplayReadSnapshot (View, DisplayRead, NULL, &Snapshot);
  DEBUG ((DEBUG_INFO, "DISPLAY READ ONLY PROFILE=%r CG=%08x\n", Status, Snapshot.ClockGate));
  if (EFI_ERROR (Status)) return;
  for (UINT32 B = 0; B < 3; B++) {
    OPPO_DISPLAY_BANK *Bank = &Snapshot.Banks[B];
    DEBUG ((DEBUG_INFO, "DISPLAY BANK%u BASE=%08x GATED=%u EN=%08x SRC=%08x EXT=%08x\n",
            B, Bank->Base, Bank->ClockOff, Bank->Enable, Bank->Sources, Bank->Extended));
    DEBUG ((DEBUG_INFO, "DISPLAY BANK%u PATH=%08x ROI=%08x\n", B, Bank->DataPath, Bank->Roi));
    for (UINT32 L = 0; L < ARRAY_SIZE (Bank->Layers); L++) {
      OPPO_DISPLAY_LAYER *Layer = &Bank->Layers[L];
      if (!Layer->Enabled) continue;
      DEBUG ((DEBUG_INFO, "DISPLAY B%u %a%u ADDR=%08x CON=%08x PITCH=%08x\n",
              B, L >= 4 ? "E" : "L", L >= 4 ? L-4 : L, Layer->Address, Layer->Control, Layer->Pitch));
      DEBUG ((DEBUG_INFO, "DISPLAY B%u SLOT%u SIZE=%08x OFFSET=%08x\n", B, L, Layer->Size, Layer->Offset));
    }
  }
  DEBUG ((DEBUG_INFO, "DISPLAY NO REGISTER WRITES; NO DXE SD OR WINDOWS\n"));
}

STATIC VOID MapRegion (ARM_MEMORY_REGION_DESCRIPTOR *Map, UINTN Capacity, UINTN *Count,
                       OPPO_MEMORY_RANGE R, ARM_MEMORY_REGION_ATTRIBUTES Attributes)
{
  if (Capacity == 0 || *Count >= Capacity - 1) Stop (); // Keep the zero terminator.
  Map[*Count].PhysicalBase = R.Base;
  Map[*Count].VirtualBase = R.Base;
  Map[*Count].Length = R.Length;
  Map[*Count].Attributes = Attributes;
  (*Count)++;
}

STATIC VOID EFIAPI ContinueBoot (VOID *Context, VOID *Unused)
{
  BOOT_STATE *State = Context;
  CONST OPPO_EARLY_MEMORY_PLAN *Plan = &State->Plan;
  UINT64 StackBase = Plan->Pool.Base + Plan->Pool.Length - OPPO_NATIVE_STACK_BYTES;
  EFI_HOB_HANDOFF_INFO_TABLE *Hobs;
  EFI_RESOURCE_ATTRIBUTE_TYPE Attributes = EFI_RESOURCE_ATTRIBUTE_PRESENT |
    EFI_RESOURCE_ATTRIBUTE_INITIALIZED | EFI_RESOURCE_ATTRIBUTE_TESTED |
    EFI_RESOURCE_ATTRIBUTE_WRITE_BACK_CACHEABLE | EFI_RESOURCE_ATTRIBUTE_UNCACHEABLE;
#if defined (OPPO_WINDOWS_TOUCH_LAB)
  ARM_MEMORY_REGION_DESCRIPTOR Map[ARRAY_SIZE (Plan->Protected) + ARRAY_SIZE (State->Extra.Free) + 15];
#elif defined (OPPO_LINUX_PREFIX_LAB) || defined (OPPO_SD_RATE_LAB)
  ARM_MEMORY_REGION_DESCRIPTOR Map[ARRAY_SIZE (Plan->Protected) + ARRAY_SIZE (State->Extra.Free) + 14];
#else
  ARM_MEMORY_REGION_DESCRIPTOR Map[ARRAY_SIZE (Plan->Protected) + ARRAY_SIZE (State->Extra.Free) + 13];
#endif
  UINTN MapCount = 0, Index;
  EFI_STATUS Status;
  OPPO_BOOT_INFO Info;
  (VOID)Unused;
  if (Plan->ProtectedCount > ARRAY_SIZE (Plan->Protected) || State->Extra.Count > ARRAY_SIZE (State->Extra.Free)) Stop ();
  Hobs = HobConstructor ((VOID *)(UINTN)Plan->Pool.Base, (UINTN)Plan->Pool.Length,
                         (VOID *)(UINTN)Plan->Pool.Base, (VOID *)(UINTN)OPPO_NATIVE_DEBUG_BASE);
  if (Hobs == NULL || PrePeiSetHobList (Hobs) != EFI_SUCCESS) Stop ();
  BuildResourceDescriptorHob (EFI_RESOURCE_SYSTEM_MEMORY, Attributes, Plan->Pool.Base, Plan->Pool.Length);
  if (FeaturePcdGet (PcdNativeOsRamLab) || FeaturePcdGet (PcdNativeRamTailLab)) {
    // The live LK plan verified the entire historical SSMR interval. Describe
    // the firmware exclusion to the OS without mapping or testing its pages.
    BuildResourceDescriptorHob (EFI_RESOURCE_MEMORY_RESERVED, 0, OPPO_SSMR_BASE, OPPO_SSMR_SIZE);
  }
  for (Index = 0; Index < State->Extra.Count; Index++) {
    OPPO_MEMORY_RANGE R = State->Extra.Free[Index];
    BuildResourceDescriptorHob (EFI_RESOURCE_SYSTEM_MEMORY, Attributes, R.Base, R.Length);
  }
#ifdef OPPO_LINUX_HIGH_LAB
  // Hold each extension in a distinct named HOB until the BDS sweep
  // and image load have completed. The resource bounds are unchanged.
  EFI_HOB_MEMORY_ALLOCATION *Hold = CreateHob (EFI_HOB_TYPE_MEMORY_ALLOCATION, sizeof (*Hold));
  if (!Hold) Stop ();
  ZeroMem (&Hold->AllocDescriptor, sizeof (Hold->AllocDescriptor));
  Hold->AllocDescriptor.Name = gOppoRamSweepPlanGuid;
  Hold->AllocDescriptor.MemoryBaseAddress = OPPO_HIGH_GAP_BASE;
  Hold->AllocDescriptor.MemoryLength = OPPO_HIGH_GAP_SIZE;
  Hold->AllocDescriptor.MemoryType = EfiLoaderData;
#ifdef OPPO_LINUX_RANK_LAB
  Hold = CreateHob (EFI_HOB_TYPE_MEMORY_ALLOCATION, sizeof (*Hold));
  if (!Hold) Stop ();
  ZeroMem (&Hold->AllocDescriptor, sizeof (Hold->AllocDescriptor));
  Hold->AllocDescriptor.Name = gOppoRamSweepPlanGuid;
  Hold->AllocDescriptor.MemoryBaseAddress = OPPO_RANK_WINDOW_BASE;
  Hold->AllocDescriptor.MemoryLength = OPPO_RANK_WINDOW_SIZE;
  Hold->AllocDescriptor.MemoryType = EfiLoaderData;
#if defined (OPPO_LINUX_EDGE_LAB) || defined (OPPO_LINUX_PREFIX_LAB)
#ifdef OPPO_LINUX_EDGE_LAB
  STATIC CONST OPPO_MEMORY_RANGE Edges[] = {
    OPPO_EDGE_LOW_RANGE, OPPO_EDGE_HIGH_RANGE,
#ifdef OPPO_LINUX_SLOT_LAB
    OPPO_SLOT_RANGE,
#endif
  };
  for (UINTN I = 0; I < ARRAY_SIZE (Edges); I++) {
    OPPO_MEMORY_RANGE Range = Edges[I];
#else
  for (UINTN I = 0; I < OPPO_RAM_PREFIX_COUNT; I++) {
    OPPO_MEMORY_RANGE Range = OppoRamPrefix (I);
#endif
    Hold = CreateHob (EFI_HOB_TYPE_MEMORY_ALLOCATION, sizeof (*Hold));
    if (!Hold) Stop ();
    ZeroMem (&Hold->AllocDescriptor, sizeof (Hold->AllocDescriptor));
    Hold->AllocDescriptor.Name = gOppoRamSweepPlanGuid;
    Hold->AllocDescriptor.MemoryBaseAddress = Range.Base;
    Hold->AllocDescriptor.MemoryLength = Range.Length;
    Hold->AllocDescriptor.MemoryType = EfiLoaderData;
  }
#endif
#endif
#endif
  for (Index = 0; Index < Plan->ProtectedCount; Index++) {
    OPPO_MEMORY_RANGE R = Plan->Protected[Index];
    EFI_MEMORY_TYPE Type = Plan->ProtectedType[Index];
#ifdef OPPO_LINUX_GRAIN_LAB
    // SEC still needs its original mappings. Do not expose the two partial
    // Linux pages as usable or extend either reservation into an LK gap.
    if (Type == EfiBootServicesData) {
      BuildResourceDescriptorHob (EFI_RESOURCE_MEMORY_RESERVED, 0, R.Base, R.Length);
      continue;
    }
#endif
    BuildResourceDescriptorHob (Type == EfiReservedMemoryType ? EFI_RESOURCE_MEMORY_RESERVED :
                                EFI_RESOURCE_SYSTEM_MEMORY, Attributes, R.Base, R.Length);
    if (Type != EfiReservedMemoryType) BuildMemoryAllocationHob (R.Base, R.Length, Type);
  }
  if (FeaturePcdGet (PcdNativeRamSweepLab) &&
      BuildGuidDataHob (&gOppoRamSweepPlanGuid, &State->Extra, sizeof (State->Extra)) == NULL) Stop ();
  if (FeaturePcdGet (PcdNativeLinuxTailLab) &&
      BuildGuidDataHob (&gOppoRamSweepPlanGuid, &mLinuxTails, sizeof (mLinuxTails)) == NULL) Stop ();
  BuildStackHob (StackBase, OPPO_NATIVE_STACK_BYTES);
  BuildMemoryAllocationHob (OPPO_NATIVE_DEBUG_BASE, 4096, EfiBootServicesData);
  BuildCpuHob ((UINT8)ArmGetPhysicalAddressBits (), 0);
  SetBootMode (BOOT_WITH_FULL_CONFIGURATION);
  BuildFvHob (OPPO_NATIVE_FV_BASE, OPPO_NATIVE_FV_BYTES);
  ProcessLibraryConstructorList ();
  ZeroMem (Map, sizeof (Map));
  MapRegion (Map, ARRAY_SIZE (Map), &MapCount, Plan->Image, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK);
  MapRegion (Map, ARRAY_SIZE (Map), &MapCount, Plan->Pool, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK);
  for (Index = 0; Index < State->Extra.Count; Index++)
    MapRegion (Map, ARRAY_SIZE (Map), &MapCount, State->Extra.Free[Index], ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK);
  for (Index = 0; Index < Plan->ProtectedCount; Index++)
    if (Plan->ProtectedWriteBack[Index])
      MapRegion (Map, ARRAY_SIZE (Map), &MapCount, Plan->Protected[Index], ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK);
  MapRegion (Map, ARRAY_SIZE (Map), &MapCount, State->Handoff.NativeFramebuffer, ARM_MEMORY_REGION_ATTRIBUTE_UNCACHED_UNBUFFERED);
  MapRegion (Map, ARRAY_SIZE (Map), &MapCount, (OPPO_MEMORY_RANGE){OPPO_NATIVE_GICD_BASE, 0x40000}, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE);
  MapRegion (Map, ARRAY_SIZE (Map), &MapCount, (OPPO_MEMORY_RANGE){OPPO_NATIVE_GICR_BASE, 0x200000}, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE);
  MapRegion (Map, ARRAY_SIZE (Map), &MapCount, (OPPO_MEMORY_RANGE){OPPO_NATIVE_WDT_BASE, 0x1000}, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE);
  if (FeaturePcdGet (PcdNativeSdReadLab) && State->SdProfile) {
    MapRegion (Map, ARRAY_SIZE (Map), &MapCount, (OPPO_MEMORY_RANGE){0x11240000, 0x10000}, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE);
    MapRegion (Map, ARRAY_SIZE (Map), &MapCount, (OPPO_MEMORY_RANGE){0x10000000, 0x1000}, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE);
    MapRegion (Map, ARRAY_SIZE (Map), &MapCount, (OPPO_MEMORY_RANGE){0x10001000, 0x1000}, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE);
#ifdef OPPO_SD_RATE_LAB
    MapRegion (Map, ARRAY_SIZE (Map), &MapCount, (OPPO_MEMORY_RANGE){0x1000c000, 0x1000}, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE);
#endif
#ifdef OPPO_LINUX_PREFIX_LAB
    MapRegion (Map, ARRAY_SIZE (Map), &MapCount, (OPPO_MEMORY_RANGE){OPPO_RAM_SPM_BASE, 0x1000}, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE);
#endif
    MapRegion (Map, ARRAY_SIZE (Map), &MapCount, (OPPO_MEMORY_RANGE){0x10005000, 0x1000}, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE);
    MapRegion (Map, ARRAY_SIZE (Map), &MapCount, (OPPO_MEMORY_RANGE){OPPO_NATIVE_SD_PAD_BASE, 0x1000}, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE);
#ifdef OPPO_WINDOWS_TOUCH_LAB
    if (State->TouchProfile)
      MapRegion (Map, ARRAY_SIZE (Map), &MapCount, (OPPO_MEMORY_RANGE){0x11007000, 0x1000}, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE);
#endif
    if (State->SdPowerProfile)
      MapRegion (Map, ARRAY_SIZE (Map), &MapCount, (OPPO_MEMORY_RANGE){0x11016000, 0x1000}, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE);
  }
  if (State->Entry->ExceptionLevel == 2) {
    ArmWriteHcr ((1ULL << 31) | (1ULL << 27));
    ArmWriteCntHctl (3);
  }
  Status = ArmConfigureMmu (Map, NULL, NULL);
  if (Status != EFI_SUCCESS) Stop ();
  ArmEnableInstructionCache (); ArmEnableDataCache ();
  if ((ArmReadSctlr () & 0x1005U) != 0x1005U) Stop ();
#ifdef OPPO_LINUX_PREFIX_LAB
  RequirePrefixIsolation (State->Entry);
#endif
  Stage (1, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL){255, 0, 0, 0});
  // Observe HOB construction, stack switch and MMU before attempting DXE.
  if (FeaturePcdGet (PcdNativeMmuProbe)) EntryProbe (State->Entry);
  ZeroMem (&Info, sizeof (Info));
  Info.Signature = OPPO_BOOT_INFO_SIGNATURE; Info.Revision = OPPO_BOOT_INFO_REVISION;
  Info.InitialEl = State->Entry->ExceptionLevel; Info.CounterFrequency = State->Entry->CounterFrequency;
  Info.FramebufferBase = State->Handoff.NativeFramebuffer.Base;
  Info.FramebufferBytes = State->Handoff.NativeFramebuffer.Length;
  Info.Width = OPPO_NATIVE_FB_WIDTH; Info.Height = OPPO_NATIVE_FB_HEIGHT; Info.Stride = OPPO_NATIVE_FB_STRIDE;
  Info.RedShift = OPPO_NATIVE_FB_RED_SHIFT;
  Info.BlueShift = OPPO_NATIVE_FB_BLUE_SHIFT; Info.OpaqueAlpha = TRUE;
  Info.InitialSctlr = State->Entry->Sctlr; Info.PsciVersion = State->PsciVersion;
  Info.Flags = OPPO_BOOT_MEMORY_READY | OPPO_BOOT_EXPECTED_DISPLAY_PROFILE | OPPO_BOOT_WATCHDOG_STOPPED;
  if (State->SdProfile) Info.Flags |= OPPO_BOOT_SD_PROFILE_VALIDATED |
    OPPO_BOOT_SD_PAD_BANK_VALIDATED | OPPO_BOOT_SD_RM_ROLE_VALIDATED;
  if (State->SdPowerProfile) Info.Flags |= OPPO_BOOT_SD_POWER_PROFILE_VALIDATED;
  if (State->SdVoltageProfile) Info.Flags |= OPPO_BOOT_SD_VOLTAGE_PROFILE_VALIDATED;
#ifdef OPPO_WINDOWS_TOUCH_LAB
  if (State->TouchProfile) Info.Flags |= OPPO_BOOT_TOUCH_PROFILE_VALIDATED;
#endif
  if (BuildGuidDataHob (&gOppoBootInfoHobGuid, &Info, sizeof (Info)) == NULL) Stop ();
  if (FeaturePcdGet (PcdNativeAcpiProfileLab) || FeaturePcdGet (PcdNativeSdAcpiBootLab)) {
    // OppoInspectHandoff/PlanEarlyMemory already reserve and map this FDT.
    OPPO_ACPI_HANDOFF H = {OPPO_ACPI_HANDOFF_SIGNATURE, OPPO_ACPI_HANDOFF_REVISION,
                          State->Entry->Fdt, State->FdtBytes, 0};
    if (BuildGuidDataHob (&gOppoAcpiHandoffHobGuid, &H, sizeof (H)) == NULL) Stop ();
  }
  Stage (2, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL){255, 255, 255, 0});
  LoadDxeCoreFromFv (NULL, 0);
  Stop ();
}

VOID EFIAPI OppoSecMain (IN CONST OPPO_SEC_ENTRY_CONTEXT *Entry)
{
  // Linked core routines may use SIMD even before the memory map exists.
  ArmEnableVFP ();
  BOOT_STATE State;
  OPPO_FDT_VIEW View;
  CONST VOID *Value;
  UINT32 Bytes;
  ARM_SMC_ARGS Args;
  UINT64 Fdt = Entry->Fdt;
  EFI_STATUS Status;
#ifdef OPPO_LINUX_HIGH_LAB
  if (!FeaturePcdGet (PcdNativeLinuxTailLab) || !FeaturePcdGet (PcdNativeExtraMemoryLab) ||
      !FeaturePcdGet (PcdNativeSdBootLab) || !FeaturePcdGet (PcdNativeSdReadLab)) Stop ();
#endif
#ifdef OPPO_WINPE_LAB
  STATIC CONST volatile CHAR8 WinPeIdentity[] = "OPPO_SEC_WINPE_GRAIN_RX_V1";
  if (WinPeIdentity[0] != 'O' || FeaturePcdGet (PcdNativeLinuxRamLab)) Stop ();
#else
  if (FeaturePcdGet (PcdNativeLinuxTailLab) && !FeaturePcdGet (PcdNativeLinuxRamLab)) Stop ();
#endif
  if (FeaturePcdGet (PcdNativeLinuxTailLab) &&
      (!FeaturePcdGet (PcdNativeOsRamLab) ||
       !FeaturePcdGet (PcdNativeSdAcpiBootLab) || FeaturePcdGet (PcdNativeRamPageLab) ||
       FeaturePcdGet (PcdNativeRamHandoffLab))) Stop ();
  if (FeaturePcdGet (PcdNativeRamHandoffLab) &&
      (!FeaturePcdGet (PcdNativeOsRamLab) || FeaturePcdGet (PcdNativeSdReadLab) ||
       FeaturePcdGet (PcdNativeSdBootLab) || FeaturePcdGet (PcdNativeExtraMemoryLab) ||
       FeaturePcdGet (PcdNativeRamPageLab) || FeaturePcdGet (PcdNativeAcpiProfileLab) ||
       FeaturePcdGet (PcdNativeEntryProbe) || FeaturePcdGet (PcdNativeDisplayProbe) ||
       FeaturePcdGet (PcdNativeLkMemoryProbe) || FeaturePcdGet (PcdNativeMmuProbe))) Stop ();
  if (FeaturePcdGet (PcdNativeOsRamLab) &&
      (ArmGetPhysicalAddressBits () < 33 ||
       (!FeaturePcdGet (PcdNativeRamHandoffLab) &&
        (!FeaturePcdGet (PcdNativeExtraMemoryLab) || !FeaturePcdGet (PcdNativeSdBootLab))))) Stop ();
  if (FeaturePcdGet (PcdNativeRamGapLab) && !FeaturePcdGet (PcdNativeRamSweepLab)) Stop ();
  if (FeaturePcdGet (PcdNativeRamTailLab) &&
      (!FeaturePcdGet (PcdNativeRamSweepLab) || FeaturePcdGet (PcdNativeRamGapLab) ||
       FeaturePcdGet (PcdNativeOsRamLab) || FeaturePcdGet (PcdNativeSdFastReadLab))) Stop ();
  if (FeaturePcdGet (PcdNativeRamSweepLab) && !FeaturePcdGet (PcdNativeRamPageLab)) Stop ();
  if (FeaturePcdGet (PcdNativeRamPageLab) &&
      (FeaturePcdGet (PcdNativeLkMemoryProbe) || FeaturePcdGet (PcdNativeDisplayProbe) ||
       FeaturePcdGet (PcdNativeEntryProbe) || FeaturePcdGet (PcdNativeMmuProbe) ||
       FeaturePcdGet (PcdNativeSdReadLab) || FeaturePcdGet (PcdNativeSdBootLab) ||
       FeaturePcdGet (PcdNativeExtraMemoryLab) || FeaturePcdGet (PcdNativeAcpiProfileLab) ||
       FeaturePcdGet (PcdNativeAcpiInstallLab) || FeaturePcdGet (PcdNativeCpuProfileLab) ||
       FeaturePcdGet (PcdNativeSdAcpiBootLab))) Stop ();
  if (FeaturePcdGet (PcdNativeLkMemoryProbe) && FeaturePcdGet (PcdNativeDisplayProbe)) Stop ();
  if ((FeaturePcdGet (PcdNativeDisplayProbe) || FeaturePcdGet (PcdNativeLkMemoryProbe)) &&
      (FeaturePcdGet (PcdNativeEntryProbe) || FeaturePcdGet (PcdNativeMmuProbe) ||
       FeaturePcdGet (PcdNativeSdReadLab) || FeaturePcdGet (PcdNativeSdBootLab) ||
       FeaturePcdGet (PcdNativeExtraMemoryLab) || FeaturePcdGet (PcdNativeSdFastReadLab) ||
       FeaturePcdGet (PcdNativeAcpiProfileLab) || FeaturePcdGet (PcdNativeAcpiInstallLab) ||
       FeaturePcdGet (PcdNativeCpuProfileLab) || FeaturePcdGet (PcdNativeSdAcpiBootLab))) Stop ();
  if (FeaturePcdGet (PcdNativeEntryProbe) && FeaturePcdGet (PcdNativeMmuProbe)) Stop ();
  if (FeaturePcdGet (PcdNativeSdAcpiBootLab) &&
      (!FeaturePcdGet (PcdNativeSdReadLab) || !FeaturePcdGet (PcdNativeSdBootLab) ||
       !FeaturePcdGet (PcdNativeSdFastReadLab) || !FeaturePcdGet (PcdNativeExtraMemoryLab) ||
       FeaturePcdGet (PcdNativeAcpiProfileLab) || FeaturePcdGet (PcdNativeAcpiInstallLab) ||
       FeaturePcdGet (PcdNativeCpuProfileLab) || FeaturePcdGet (PcdNativeEntryProbe) ||
       FeaturePcdGet (PcdNativeMmuProbe))) Stop ();
  if (FeaturePcdGet (PcdNativeAcpiInstallLab) && !FeaturePcdGet (PcdNativeAcpiProfileLab)) Stop ();
  if (FeaturePcdGet (PcdNativeCpuProfileLab) &&
      (!FeaturePcdGet (PcdNativeAcpiProfileLab) || FeaturePcdGet (PcdNativeAcpiInstallLab))) Stop ();
  if (FeaturePcdGet (PcdNativeAcpiProfileLab) &&
      (FeaturePcdGet (PcdNativeEntryProbe) || FeaturePcdGet (PcdNativeMmuProbe) ||
       FeaturePcdGet (PcdNativeSdReadLab) || FeaturePcdGet (PcdNativeSdBootLab) ||
       FeaturePcdGet (PcdNativeExtraMemoryLab))) Stop ();
  if ((Entry->ExceptionLevel != 1 && Entry->ExceptionLevel != 2) || Entry->CounterFrequency == 0 ||
      Fdt < OPPO_NATIVE_DRAM_BASE || Fdt > OPPO_NATIVE_DRAM_END - 40 || (Fdt & 7)) Stop ();
  UINT64 Total = BigNumber ((CONST UINT8 *)(UINTN)Fdt + 4, 4);
  if (Total > 2 * 1024 * 1024 || Total > OPPO_NATIVE_DRAM_END - Fdt ||
      !OppoFdtOpen ((CONST VOID *)(UINTN)Fdt, (UINTN)Total, &View)) Stop ();
  State.FdtBytes = (UINT32)Total;
  if (OppoFdtProperty (&View, "/", "compatible", &Value, &Bytes) != EFI_SUCCESS ||
      Bytes != sizeof ("mediatek,MT6779") || CompareMem (Value, "mediatek,MT6779", Bytes)) Stop ();
  // Validate the declared PSCI binding before making the first SMC call.
  if (OppoFdtProperty (&View, "/psci", "compatible", &Value, &Bytes) != EFI_SUCCESS ||
      Bytes != sizeof ("arm,psci-1.0") ||
      (CompareMem (Value, "arm,psci-1.0", Bytes) && CompareMem (Value, "arm,psci-0.2", Bytes))) Stop ();
  if (OppoFdtProperty (&View, "/psci", "method", &Value, &Bytes) != EFI_SUCCESS ||
      Bytes != 4 || CompareMem (Value, "smc", 4)) Stop ();
  ZeroMem (&Args, sizeof (Args)); Args.Arg0 = ARM_SMC_ID_PSCI_VERSION; ArmCallSmc (&Args);
  State.PsciVersion = (UINT32)Args.Arg0;
  if ((State.PsciVersion & 0x80000000U) || State.PsciVersion < 2) Stop ();
  mResetReady = TRUE;
  State.SdProfile = FALSE;
  State.SdPowerProfile = FALSE;
#ifdef OPPO_WINDOWS_TOUCH_LAB
  State.TouchProfile = FALSE;
#endif
  State.SdVoltageProfile = FALSE;
  ZeroMem (&State.Extra, sizeof (State.Extra));
  // No storage MMIO is mapped unless this boot's FDT matches the board profile.
  if (FeaturePcdGet (PcdNativeSdReadLab)) {
    State.SdProfile = OppoSdProfileMatches (&View);
    State.SdPowerProfile = State.SdProfile && OppoSdPowerProfileMatches (&View);
    State.SdVoltageProfile = State.SdPowerProfile && OppoSdPowerEnableProfileMatches (&View);
#ifdef OPPO_WINDOWS_TOUCH_LAB
    State.TouchProfile = State.SdVoltageProfile && OppoTouchProfileMatches (&View);
#endif
  }
  if (!RegisterMatches (&View, "/soc/toprgu@10007000", OPPO_NATIVE_WDT_BASE, 0x1000, 0) ||
      !RegisterMatches (&View, "/soc/interrupt-controller@0c000000", OPPO_NATIVE_GICD_BASE, 0x40000, 0) ||
      !RegisterMatches (&View, "/soc/interrupt-controller@0c000000", OPPO_NATIVE_GICR_BASE, 0x200000, 16)) Stop ();
  // MT6779 mode key and enable bit, checked against the public OPPO reference.
  volatile UINT32 *Mode = (volatile UINT32 *)(UINTN)OPPO_NATIVE_WDT_BASE;
  *Mode = ((*Mode & 0x00ffffffU) & ~1U) | 0x22000000U;
  MemoryFence ();
  if (*Mode & 1U) Stop ();
  State.Entry = Entry;
  Status = OppoInspectHandoff ((CONST VOID *)(UINTN)Fdt, (UINTN)Total, Fdt, &State.Handoff);
  if (Status != EFI_SUCCESS) Stop ();
  Status = OppoPlanEarlyMemory (&State.Handoff,
    (OPPO_MEMORY_RANGE){OPPO_NATIVE_FD_BASE, OPPO_NATIVE_FD_BYTES},
    (OPPO_MEMORY_RANGE){OPPO_NATIVE_POOL_BASE, OPPO_NATIVE_POOL_BYTES},
    FeaturePcdGet (PcdNativeSdAcpiBootLab) || FeaturePcdGet (PcdNativeRamPageLab) ||
    FeaturePcdGet (PcdNativeOsRamLab), &State.Plan);
  if (Status != EFI_SUCCESS || !State.Handoff.NativePanelFound ||
      !State.Handoff.NativeFramebufferCoveredByReservation ||
      State.Handoff.NativeFramebuffer.Base != OPPO_NATIVE_FB_BASE) Stop ();
  if (FeaturePcdGet (PcdNativeExtraMemoryLab) || FeaturePcdGet (PcdNativeRamHandoffLab)) {
    if (!FeaturePcdGet (PcdNativeRamHandoffLab) &&
        (!FeaturePcdGet (PcdNativeSdBootLab) || !State.SdProfile)) Stop ();
    if (FeaturePcdGet (PcdNativeOsRamLab)) {
      STATIC CONST volatile CHAR8 Identity[] = "OPPO_SEC_OS_LK_RAM_V1";
      if (Identity[0] != 'O') Stop ();
      if (FeaturePcdGet (PcdNativeLinuxTailLab)) {
        STATIC CONST volatile CHAR8 TailIdentity[] = "OPPO_SEC_LINUX_TAILS_V2";
        if (TailIdentity[0] != 'O') Stop ();
#if defined (OPPO_LINUX_SLOT_LAB)
        STATIC CONST volatile CHAR8 SlotIdentity[] = "OPPO_SEC_LINUX_SLOT_PIN_V1";
        if (SlotIdentity[0] != 'O') Stop ();
#ifdef OPPO_LINUX_GRAIN_LAB
        STATIC CONST volatile CHAR8 GrainIdentity[] = "OPPO_SEC_LINUX_GRAIN_V1";
        if (GrainIdentity[0] != 'O' || !OppoGrainBootData (&State.Handoff, &State.Plan)) Stop ();
#endif
        Status = OppoPlanLkLinuxSlotMemory (&View, &State.Handoff, &State.Plan,
                   (CONST UINT8 *)(UINTN)OPPO_NATIVE_FD_BASE, 64, &State.Extra, &mLinuxTails);
#elif defined (OPPO_LINUX_EDGE_LAB)
        STATIC CONST volatile CHAR8 EdgeIdentity[] = "OPPO_SEC_LINUX_EDGE_PIN_V1";
        if (EdgeIdentity[0] != 'O') Stop ();
        Status = OppoPlanLkLinuxEdgeMemory (&View, &State.Handoff, &State.Plan, &State.Extra, &mLinuxTails);
#elif defined (OPPO_LINUX_PREFIX_LAB)
        STATIC CONST volatile CHAR8 PrefixIdentity[] = "OPPO_SEC_LINUX_PREFIX_PIN_V1";
        if (PrefixIdentity[0] != 'O') Stop ();
        Status = OppoPlanLkLinuxPrefixMemory (&View, &State.Handoff, &State.Plan, &State.Extra, &mLinuxTails);
#elif defined (OPPO_LINUX_RANK_LAB)
        STATIC CONST volatile CHAR8 RankIdentity[] = "OPPO_SEC_LINUX_RANK_PIN_V1";
        if (RankIdentity[0] != 'O') Stop ();
        Status = OppoPlanLkLinuxRankMemory (&View, &State.Handoff, &State.Plan, &State.Extra, &mLinuxTails);
#elif defined (OPPO_LINUX_HIGH_LAB)
        STATIC CONST volatile CHAR8 HighIdentity[] = "OPPO_SEC_LINUX_HIGH_PIN_V1";
        if (HighIdentity[0] != 'O') Stop ();
        Status = OppoPlanLkLinuxHighMemory (&View, &State.Handoff, &State.Plan, &State.Extra, &mLinuxTails);
#else
        Status = OppoPlanLkLinuxTailMemory (&View, &State.Handoff, &State.Plan, &State.Extra, &mLinuxTails);
#endif
      } else {
        Status = OppoPlanLkOsMemory (&View, &State.Handoff, &State.Plan, &State.Extra);
      }
    } else {
      Status = OppoPlanAdditionalMemory (&State.Handoff, State.Plan.Image, State.Plan.Pool,
        (OPPO_MEMORY_RANGE){OPPO_NATIVE_EXTRA_BASE, OPPO_NATIVE_EXTRA_BYTES}, &State.Extra);
    }
    if (Status != EFI_SUCCESS) Stop ();
  }
  OPPO_FB_LAYOUT Layout = {OPPO_NATIVE_FB_WIDTH, OPPO_NATIVE_FB_HEIGHT, OPPO_NATIVE_FB_STRIDE,
                           OPPO_NATIVE_FB_RED_SHIFT, OPPO_NATIVE_FB_BLUE_SHIFT, TRUE};
  if (!OppoFbInitialize (&mMarker, (VOID *)(UINTN)State.Handoff.NativeFramebuffer.Base,
                         (UINTN)State.Handoff.NativeFramebuffer.Length, &Layout)) Stop ();
  mMarkerReady = TRUE;
  Stage (0, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL){0, 255, 0, 0});
  if (!OppoDebugStart ()) Stop ();
#ifdef OPPO_LINUX_PREFIX_LAB
  // The entire validated plan is still private. No prefix has a HOB or a translation yet.
  RequirePrefixIsolation (Entry);
#endif
  DEBUG ((DEBUG_INFO, "SEC handoff validated; EL %u, counter %Lu\n",
          (UINT32)Entry->ExceptionLevel, Entry->CounterFrequency));
  if (FeaturePcdGet (PcdNativeRamPageLab)) {
    if (ArmGetPhysicalAddressBits () < 33) Stop ();
    Status = FeaturePcdGet (PcdNativeRamTailLab) ?
      OppoPlanLkTailMemory (&View, &State.Handoff, &State.Plan, &State.Extra) :
      FeaturePcdGet (PcdNativeRamGapLab) ?
      OppoPlanLkGapMemory (&View, &State.Handoff, &State.Plan, &State.Extra) :
      OppoPlanLkDiagnosticMemory (&View, &State.Handoff, &State.Plan, &State.Extra);
    DEBUG ((DEBUG_INFO, "RAM PAGE LAB PLAN=%r\n", Status));
    if (FeaturePcdGet (PcdNativeRamTailLab) && Status != EFI_SUCCESS) {
      DEBUG ((DEBUG_ERROR, "RAM TAILS REJECTED BEFORE MAPPING\n"));
      ObserveAndReset (Entry);
    }
    if (Status != EFI_SUCCESS) Stop ();
    if (FeaturePcdGet (PcdNativeRamTailLab)) {
      STATIC CONST volatile CHAR8 Identity[] = "OPPO_SEC_LK_TAILS_V1";
      if (Identity[0] != 'O') Stop ();
    } else if (FeaturePcdGet (PcdNativeRamGapLab)) {
      STATIC CONST volatile CHAR8 Identity[] = "OPPO_SEC_LK_DYNAMIC_GAPS_V1";
      if (Identity[0] != 'O') Stop ();
    } else if (FeaturePcdGet (PcdNativeRamSweepLab)) {
      STATIC CONST volatile CHAR8 Identity[] = "OPPO_SEC_LK_VERIFIED_EXTENTS_V1";
      if (Identity[0] != 'O') Stop ();
    } else {
      STATIC CONST volatile CHAR8 Identity[] = "OPPO_SEC_LK_TWO_WINDOWS_V1";
      CONST UINT64 Bases[] = {OPPO_RAM_LAB_LOW, OPPO_RAM_LAB_HIGH};
      if (Identity[0] != 'O') Stop ();
      for (UINTN I = 0; I < ARRAY_SIZE (Bases); I++)
        if (!OppoLoadRegionIsUsable (TRUE, Bases[I], OPPO_RAM_LAB_BYTES, State.Extra.Free,
                                     State.Extra.Count, NULL, 0)) Stop ();
      for (UINTN I = 0; I < ARRAY_SIZE (Bases); I++)
        State.Extra.Free[I] = (OPPO_MEMORY_RANGE){Bases[I], OPPO_RAM_LAB_BYTES};
      State.Extra.Count = ARRAY_SIZE (Bases);
      State.Extra.TotalBytes = OPPO_RAM_LAB_BYTES * ARRAY_SIZE (Bases);
    }
  }
  DEBUG ((DEBUG_INFO, "SEC extra RAM: %u ranges, %Lu MiB; initial pool unchanged\n",
          (UINT32)State.Extra.Count, State.Extra.TotalBytes / (1024 * 1024)));
  if (FeaturePcdGet (PcdNativeLkMemoryProbe)) {
    OPPO_LK_MEMORY_INVENTORY Ram;
    Status = OppoInspectLkMemory (&View, &State.Handoff, &State.Plan, &Ram);
    DEBUG ((DEBUG_INFO, "LK MEMORY INVENTORY=%r DYNAMIC=%u\n", Status, State.Handoff.DynamicReservationCount));
    if (Status == EFI_SUCCESS) {
      DEBUG ((DEBUG_INFO, "LK RANKS=%u INSTALLED=%Lx FREE BLOCKS=%u OWNERS=%u\n",
              Ram.RankCount, Ram.InstalledBytes, Ram.FreeCount, Ram.OwnerCount));
      for (UINTN I = 0; I < Ram.RankCount; I++)
        DEBUG ((DEBUG_INFO, "LK RANK %u BASE=%Lx SIZE=%Lx\n", (UINT32)I, Ram.Ranks[I].Base, Ram.Ranks[I].Length));
      DEBUG ((DEBUG_INFO, "LK HIGH AFTER FIXED=%Lx LARGEST BASE=%Lx SIZE=%Lx\n",
              Ram.HighBytesAfterFixed, Ram.LargestHighExtent.Base, Ram.LargestHighExtent.Length));
    }
    if (Status == EFI_SUCCESS) {
      Status = OppoPlanLkDiagnosticMemory (&View, &State.Handoff, &State.Plan, &State.Extra);
      DEBUG ((DEBUG_INFO, "LK DIAGNOSTIC PLAN=%r EXTENTS=%u BYTES=%Lx\n",
              Status, (UINT32)State.Extra.Count, State.Extra.TotalBytes));
    }
    OPPO_LK_RESERVATION_REVIEW Review;
    Status = OppoReviewLkReservations (&View, &State.Handoff, &State.Plan, &Review);
    DEBUG ((DEBUG_INFO, "LK LINUX COMPARISON=%r\n", Status));
    if (Status == EFI_SUCCESS) {
      DEBUG ((DEBUG_INFO, "LK CLAIMS FREE=%u/5 LOGO MATCHES ADSP=%u\n",
              Review.CompleteFreeClaims, (UINT32)Review.LogoMatchesAdsp));
      DEBUG ((DEBUG_INFO, "LK TAIL MASK=%x FREE=%Lu KiB\n", Review.CompleteTailMask, Review.FreeTailBytes / 1024));
      DEBUG ((DEBUG_INFO, "LK CANDIDATE LOW=%Lu HIGH=%Lu KiB\n",
              Review.CandidateLowBytes / 1024, Review.CandidateHighBytes / 1024));
    }
    OPPO_LK_SSPM_REVIEW Sspm;
    Status = OppoReviewLkSspm (&View, &State.Handoff, &State.Plan, &Sspm);
    DEBUG ((DEBUG_INFO, "LK SSPM PROFILE=%r\n", Status));
    if (Status == EFI_SUCCESS) {
      DEBUG ((DEBUG_INFO, "LK SSPM BAND=%Lu PILOT=%Lu FULL=%Lu KiB\n",
              Sspm.FreeBandBytes / 1024, Sspm.PilotBytes / 1024, Sspm.FullBytes / 1024));
    }
#ifdef OPPO_LK_CONSUMER_INVENTORY
    OPPO_LK_CONSUMER_REVIEW Consumers;
    Status = OppoReviewLkConsumers (&View, &State.Handoff, &State.Plan, &Consumers);
    DEBUG ((DEBUG_INFO, "LK CONSUMER PROFILE=%r\n", Status));
    if (Status == EFI_SUCCESS) {
      DEBUG ((DEBUG_INFO, "FDT SCP ADSP DISABLED, REQUESTS PRESENT. WIFI CONSYS LINKED\n"));
      DEBUG ((DEBUG_INFO, "LK BAND=%Lu PREFIX=%Lu GUARDS=%Lu KiB\n",
              Consumers.BandBytes / 1024, Consumers.PrefixBytes / 1024, Consumers.GuardBytes / 1024));
      DEBUG ((DEBUG_INFO, "LK HISTORICAL=%Lu SCP=%Lu KiB. DMA UNKNOWN\n",
              Consumers.HistoricalBytes / 1024, Consumers.ScpBytes / 1024));
      DEBUG ((DEBUG_INFO, "LK HIGH GAP=%Lu SSMR=%Lu KiB. BOTH EXCLUDED\n",
              Consumers.HighGapBytes / 1024, Consumers.SsmrBytes / 1024));
    }
#endif
#ifdef OPPO_SPM_PROBE
    ObserveSpm (Entry, &View, &State);
#else
#ifdef OPPO_ISOLATION_PROBE
    ObserveIsolation (Entry, &View, &State);
#endif
    DEBUG ((DEBUG_INFO, "LK END INVENTORY. NO HIGH PAGE MAPPED OR ACCESSED\n"));
#endif
    EntryProbe (Entry);
  }
  if (FeaturePcdGet (PcdNativeDisplayProbe)) {
    DisplayProfile (&View);
    EntryProbe (Entry);
  }
  if (FeaturePcdGet (PcdNativeEntryProbe)) EntryProbe (Entry);
  // Entry, LK and display probes stop above. Keep other dedicated probes
  // observational. Normal Shell and SD paths own the display after LK.
  if (!FeaturePcdGet (PcdNativeEntryProbe) && !FeaturePcdGet (PcdNativeDisplayProbe) &&
      !FeaturePcdGet (PcdNativeLkMemoryProbe) && !FeaturePcdGet (PcdNativeMmuProbe) &&
      !FeaturePcdGet (PcdNativeRamPageLab) &&
      !FeaturePcdGet (PcdNativeRamHandoffLab) && !FeaturePcdGet (PcdNativeAcpiProfileLab) &&
      !FeaturePcdGet (PcdNativeCpuStartLab))
    TakeDisplay (&View, &State.Handoff, Entry->CounterFrequency);
  SwitchStack (ContinueBoot, &State, NULL,
               (VOID *)(UINTN)(State.Plan.Pool.Base + State.Plan.Pool.Length));
  Stop ();
}
