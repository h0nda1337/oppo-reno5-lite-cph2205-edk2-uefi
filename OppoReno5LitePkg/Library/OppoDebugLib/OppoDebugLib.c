/** @file
  Original display-only laboratory DebugLib and hand-drawn 5x7 glyphs.
  Shared cursor state lives in a reserved RAM page, never in a partition.
  SPDX-License-Identifier: BSD-2-Clause
**/
#include <Uefi.h>
#include <OppoNativeProfile.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/PrintLib.h>
#include <Library/OppoDebugLog.h>
#include <Library/OppoFrameBufferLib.h>
#include <Library/OppoBootLogLib.h>

#define LOG_SIGNATURE 0x31474c4fU
#define LOG_REVISION 4U
#define FLOW_SIGNATURE 0x31464c42U
#define RESET_REPORT_TOP 1792U
#define RESET_REPORT_HEIGHT 256U
#define FIRST_ROW 320U
#define CELL_WIDTH 12U
#define CELL_HEIGHT 16U
#define COLUMNS (OPPO_NATIVE_FB_WIDTH / CELL_WIDTH)
#define ROWS ((OPPO_NATIVE_FB_HEIGHT - FIRST_ROW) / CELL_HEIGHT)
#define FRAME_BYTES (OPPO_NATIVE_FB_STRIDE * OPPO_NATIVE_FB_HEIGHT)
#define LOG_LEVELS (DEBUG_INIT | DEBUG_WARN | DEBUG_LOAD | DEBUG_INFO | DEBUG_DISPATCH | DEBUG_ERROR)

typedef struct {
  UINT32 Signature;
  UINT32 Revision;
  UINT32 Busy;
  UINT32 Column;
  UINT32 Row;
  OPPO_FB_CONTEXT Frame;
  UINT32 FlowSignature;
  OPPO_BOOT_FLOW Flow;
  OPPO_SD_FLOW Sd;
  BOOLEAN DisplayStable, SdReport;
  UINT32 DisplayBytes;
  CHAR8 Display[160];
} LOG_STATE;
STATIC_ASSERT (sizeof (LOG_STATE) <= 4096, "Log state exceeds its reserved page");
#ifndef OPPO_LOG_BOOT_API_ONLY
STATIC BOOLEAN mReady;
#endif

#include <Library/OppoGlyphs.h>

STATIC LOG_STATE *State (VOID)
{
  LOG_STATE *S = (LOG_STATE *)(UINTN)OPPO_NATIVE_DEBUG_BASE;
  if (S->Signature != LOG_SIGNATURE || S->Revision != LOG_REVISION || S->Column >= COLUMNS ||
      S->Row >= ROWS || S->Frame.Pixels != (volatile UINT32 *)(UINTN)OPPO_NATIVE_FB_BASE ||
      S->Frame.MappedBytes != FRAME_BYTES || S->Frame.Layout.Width != OPPO_NATIVE_FB_WIDTH ||
      S->Frame.Layout.Height != OPPO_NATIVE_FB_HEIGHT ||
      S->Frame.Layout.StrideBytes != OPPO_NATIVE_FB_STRIDE ||
      S->Frame.Layout.RedShift != OPPO_NATIVE_FB_RED_SHIFT ||
      S->Frame.Layout.BlueShift != OPPO_NATIVE_FB_BLUE_SHIFT ||
      !S->Frame.Layout.OpaqueAlpha) return NULL;
  return S;
}

STATIC VOID Fill (LOG_STATE *S, EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color,
                  UINTN X, UINTN Y, UINTN Width, UINTN Height)
{
  OppoFbBlt (&S->Frame, &Color, sizeof (Color), EfiBltVideoFill,
             0, 0, X, Y, Width, Height, 0);
}

#ifndef OPPO_LOG_BOOT_API_ONLY
STATIC VOID NewLine (LOG_STATE *S)
{
  S->Column = 0;
  // If SEC could not verify the change, keep the photographed y=1200
  // band free of measurements. This does not edit the inherited surface.
  if (++S->Row == 54 && S->SdReport && !S->DisplayStable) S->Row = 60;
  if (S->Row == ROWS) {
    Fill (S, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL){0,0,0,0}, 0, FIRST_ROW,
          COLUMNS * CELL_WIDTH, ROWS * CELL_HEIGHT);
    S->Row = 0;
  }
}

STATIC VOID Character (LOG_STATE *S, CHAR8 C, EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color)
{
  if (C == '\r') { S->Column = 0; return; }
  if (C == '\n') { NewLine (S); return; }
  if (C == '\t') {
    for (UINTN I = 0; I < 4; I++) Character (S, ' ', Color);
    return;
  }
  CONST GLYPH *Glyph = FindGlyph (C);
  if (Glyph == NULL) return;
  UINTN X = S->Column * CELL_WIDTH, Y = FIRST_ROW + S->Row * CELL_HEIGHT;
  Fill (S, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL){0,0,0,0}, X, Y, CELL_WIDTH, CELL_HEIGHT);
  for (UINTN Row = 0; Row < 7; Row++)
    for (UINTN Bit = 0; Bit < 5; Bit++)
      if (Glyph->Rows[Row] & (1U << (4 - Bit))) Fill (S, Color, X + Bit * 2, Y + Row * 2, 2, 2);
  if (++S->Column == COLUMNS) NewLine (S);
}

STATIC VOID Write (LOG_STATE *S, CONST CHAR8 *Buffer, UINTN Bytes, UINTN Level)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color = (Level & DEBUG_ERROR) ?
    (EFI_GRAPHICS_OUTPUT_BLT_PIXEL){0,0,255,0} : (EFI_GRAPHICS_OUTPUT_BLT_PIXEL){255,255,255,0};
  for (UINTN I = 0; I < Bytes && I < 255; I++) Character (S, Buffer[I], Color);
  MemoryFence ();
}
#endif

#ifdef OPPO_LOG_BOOT_API_ONLY
STATIC VOID OpaqueCapture (LOG_STATE *S, UINT32 *Changed, UINT32 *Colored)
{
  *Changed = 0; *Colored = 0;
  // Diagnostic at the final pre-ExitBS reset only. Keep all RGB bits and row
  // padding unchanged; this is not a GOP mode or display-controller change.
  for (UINTN Y = 0; Y < OPPO_NATIVE_FB_HEIGHT; Y++)
    for (UINTN X = 0; X < OPPO_NATIVE_FB_WIDTH; X++) {
      volatile UINT32 *Pixel = S->Frame.Pixels + Y * (OPPO_NATIVE_FB_STRIDE / 4) + X;
      UINT32 Raw = *Pixel;
      if ((Raw >> 24) == 255) continue;
      (*Changed)++;
      if ((Raw & 0x00ffffffU) != 0) (*Colored)++;
      *Pixel = Raw | 0xff000000U;
    }
  MemoryFence ();
}

STATIC VOID LargeReport (LOG_STATE *S, CONST CHAR8 *Buffer, UINTN Bytes)
{
  UINTN Column = 0, Line = 0;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL White = {255,255,255,0};
  Fill (S, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL){0,0,0,0}, 0,
        RESET_REPORT_TOP, OPPO_NATIVE_FB_WIDTH, RESET_REPORT_HEIGHT);
  for (UINTN I = 0; I < Bytes && I < 384 && Line < 8; I++) {
    CHAR8 C = Buffer[I];
    if (C == '\r') continue;
    if (C == '\n') {Column = 0; Line++; continue;}
    if (Column >= OPPO_NATIVE_FB_WIDTH / 24) continue;
    CONST GLYPH *Glyph = FindGlyph (C);
    if (Glyph != NULL) for (UINTN Row = 0; Row < 7; Row++)
      for (UINTN Bit = 0; Bit < 5; Bit++) if (Glyph->Rows[Row] & (1U << (4 - Bit)))
        Fill (S, White, Column * 24 + Bit * 4,
              RESET_REPORT_TOP + Line * 32 + Row * 4, 4, 4);
    Column++;
  }
  MemoryFence ();
}

VOID EFIAPI OppoBootLogReset (EFI_RESET_TYPE Type, EFI_STATUS Status)
{
  LOG_STATE *S = State ();
  CHAR8 Buffer[384];
  UINT32 Changed = 0, Colored = 0;
  OPPO_BOOT_FLOW Flow = {0, EFI_NOT_STARTED, EFI_NOT_STARTED, EFI_NOT_STARTED, 0};
  OPPO_SD_FLOW Sd = {0};
  if (S == NULL || S->Busy) return;
  if (S->FlowSignature == FLOW_SIGNATURE) {Flow = S->Flow; Sd = S->Sd;}
  S->Busy = 1; MemoryFence ();
  if (Flow.Stage == OPPO_BOOT_START_ACTIVE) OpaqueCapture (S, &Changed, &Colored);
  UINTN Bytes = AsciiSPrint (Buffer, sizeof (Buffer),
    "OPPO RESET CAPTURE\nTYPE=%u REQUEST=%a\nEFI STATUS=%016Lx\nSTAGE=%u LOAD=%016Lx\nRETURN=%016Lx\nMAP=%016Lx FREE=%LuM\nSD READ=%LuM ERR=%016Lx\nSD RESET=%u FAIL=%u CHANGE=%u\n",
    (UINT32)Type, Type == EfiResetShutdown ? "POWER OFF" : "RESET", (UINT64)Status,
    Flow.Stage, (UINT64)Flow.LoadStatus, (UINT64)Flow.StartStatus,
    (UINT64)Flow.MapStatus, Flow.ConventionalBytes / (1024 * 1024),
    Sd.ReadBytes / (1024 * 1024), (UINT64)Sd.FirstReadError,
    Sd.Resets, Sd.FailedResets, Sd.MediaChanges);
  LargeReport (S, Buffer, Bytes);
  S->Busy = 0; MemoryFence ();
}
#else
BOOLEAN EFIAPI OppoDebugStart (VOID)
{
  LOG_STATE *S = (LOG_STATE *)(UINTN)OPPO_NATIVE_DEBUG_BASE;
  OPPO_FB_LAYOUT Layout = {OPPO_NATIVE_FB_WIDTH, OPPO_NATIVE_FB_HEIGHT, OPPO_NATIVE_FB_STRIDE,
    OPPO_NATIVE_FB_RED_SHIFT, OPPO_NATIVE_FB_BLUE_SHIFT, TRUE};
  ZeroMem (S, 4096);
  if (!OppoFbInitialize (&S->Frame, (VOID *)(UINTN)OPPO_NATIVE_FB_BASE, FRAME_BYTES, &Layout)) return FALSE;
  S->Revision = LOG_REVISION;
  Fill (S, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL){0,0,0,0}, 0, FIRST_ROW,
        COLUMNS * CELL_WIDTH, ROWS * CELL_HEIGHT);
  MemoryFence (); S->Signature = LOG_SIGNATURE; MemoryFence ();
  mReady = TRUE;
  Write (S, "OPPO ORIGINAL SEC/DXE DISPLAY LOG\n", 34, DEBUG_INFO);
  return TRUE;
}

RETURN_STATUS EFIAPI OppoDebugConstructor (VOID)
{
  // SEC explicitly starts the log after validation. The core binds that same
  // reserved page from its constructor; early SEC debug calls stay disabled.
  mReady = (BOOLEAN)(State () != NULL);
  return RETURN_SUCCESS;
}

STATIC LOG_STATE *ReadyState (VOID)
{
#ifdef OPPO_LOG_EARLY_CORE
  // This variant is linked only into the core, after SEC validated and reserved
  // the page. Its early memory assertions precede library constructors.
  if (!mReady) mReady = (BOOLEAN)(State () != NULL);
#endif
  return mReady ? State () : NULL;
}

VOID EFIAPI OppoDebugRecordDisplay (CONST CHAR8 *Message, UINTN Bytes, BOOLEAN Stable)
{
  LOG_STATE *S = ReadyState ();
  if (S == NULL || S->Busy || Message == NULL || !Bytes || Bytes > sizeof (S->Display)) return;
  S->Busy = 1; MemoryFence ();
  for (UINTN I = 0; I < Bytes; ++I) S->Display[I] = Message[I];
  S->DisplayBytes = (UINT32)Bytes;
  S->DisplayStable = Stable;
  Write (S, S->Display, Bytes, DEBUG_INFO);
  S->Busy = 0; MemoryFence ();
}

BOOLEAN EFIAPI OppoDebugRestart (VOID)
{
  LOG_STATE *S = ReadyState ();
  if (S == NULL || S->Busy || S->DisplayBytes > sizeof (S->Display)) return FALSE;
  S->Busy = 1; MemoryFence ();
  Fill (S, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL){0,0,0,0}, 0, FIRST_ROW,
        COLUMNS * CELL_WIDTH, ROWS * CELL_HEIGHT);
  S->Column = S->Row = 0;
  S->SdReport = TRUE;
  Write (S, "OPPO ORIGINAL SEC/DXE DISPLAY LOG\n", 34, DEBUG_INFO);
  Write (S, S->Display, S->DisplayBytes, DEBUG_INFO);
  S->Busy = 0; MemoryFence ();
  return TRUE;
}

VOID EFIAPI OppoDebugRecordBootFlow (CONST OPPO_BOOT_FLOW *Flow)
{
  LOG_STATE *S = ReadyState ();
  if (S == NULL || S->Busy || Flow == NULL) return;
  S->Busy = 1; MemoryFence ();
  if (Flow->Stage == OPPO_BOOT_START_ACTIVE &&
      (S->FlowSignature != FLOW_SIGNATURE || S->Flow.Stage != OPPO_BOOT_START_ACTIVE))
    ZeroMem (&S->Sd, sizeof (S->Sd));
  S->Flow = *Flow; MemoryFence ();
  S->FlowSignature = FLOW_SIGNATURE; MemoryFence ();
  S->Busy = 0; MemoryFence ();
}

STATIC UINT64 SaturatingAdd (UINT64 A, UINT64 B)
{ return B > MAX_UINT64 - A ? MAX_UINT64 : A + B; }

STATIC LOG_STATE *SdTraceState (VOID)
{
  LOG_STATE *S = ReadyState ();
  return S != NULL && !S->Busy && S->FlowSignature == FLOW_SIGNATURE &&
    S->Flow.Stage == OPPO_BOOT_START_ACTIVE ? S : NULL;
}

VOID EFIAPI OppoDebugRecordSdRead (EFI_STATUS Status, UINTN Bytes)
{
  LOG_STATE *S = SdTraceState ();
  if (S == NULL) return;
  S->Busy = 1; MemoryFence ();
  S->Sd.ReadCalls = SaturatingAdd (S->Sd.ReadCalls, 1);
  if (!EFI_ERROR (Status)) S->Sd.ReadBytes = SaturatingAdd (S->Sd.ReadBytes, Bytes);
  else if (S->Sd.FirstReadError == EFI_SUCCESS) S->Sd.FirstReadError = Status;
  S->Busy = 0; MemoryFence ();
}

VOID EFIAPI OppoDebugRecordSdReset (EFI_STATUS Status, BOOLEAN MediaChanged)
{
  LOG_STATE *S = SdTraceState ();
  if (S == NULL) return;
  S->Busy = 1; MemoryFence ();
  if (S->Sd.Resets != MAX_UINT32) S->Sd.Resets++;
  if (EFI_ERROR (Status) && S->Sd.FailedResets != MAX_UINT32) S->Sd.FailedResets++;
  if (!EFI_ERROR (Status) && MediaChanged && S->Sd.MediaChanges != MAX_UINT32) S->Sd.MediaChanges++;
  S->Busy = 0; MemoryFence ();
}

VOID EFIAPI DebugVPrint (UINTN ErrorLevel, CONST CHAR8 *Format, VA_LIST Marker)
{
  CHAR8 Buffer[256];
  LOG_STATE *S = ReadyState ();
  if (S == NULL || S->Busy || Format == NULL || !(ErrorLevel & LOG_LEVELS)) return;
  S->Busy = 1; MemoryFence ();
  UINTN Bytes = AsciiVSPrint (Buffer, sizeof (Buffer), Format, Marker);
  Write (S, Buffer, Bytes, ErrorLevel);
  S->Busy = 0; MemoryFence ();
}

VOID EFIAPI DebugPrint (UINTN ErrorLevel, CONST CHAR8 *Format, ...)
{
  VA_LIST Marker;
  VA_START (Marker, Format); DebugVPrint (ErrorLevel, Format, Marker); VA_END (Marker);
}

VOID EFIAPI DebugBPrint (UINTN ErrorLevel, CONST CHAR8 *Format, BASE_LIST Marker)
{
  CHAR8 Buffer[256];
  LOG_STATE *S = ReadyState ();
  if (S == NULL || S->Busy || Format == NULL || !(ErrorLevel & LOG_LEVELS)) return;
  S->Busy = 1; MemoryFence ();
  UINTN Bytes = AsciiBSPrint (Buffer, sizeof (Buffer), Format, Marker);
  Write (S, Buffer, Bytes, ErrorLevel);
  S->Busy = 0; MemoryFence ();
}

VOID EFIAPI DebugAssert (CONST CHAR8 *FileName, UINTN LineNumber, CONST CHAR8 *Description)
{
  STATIC BOOLEAN Asserting;
  if (Asserting) return;
  Asserting = TRUE;
  // Do not put the host's full build path on the physical screen.
  CONST CHAR8 *Base = FileName == NULL ? "UNKNOWN" : FileName;
  if (FileName != NULL)
    for (UINTN I = 0; I < 1024 && FileName[I]; I++)
      if (FileName[I] == '/' || FileName[I] == '\\') Base = FileName + I + 1;
  DebugPrint (DEBUG_ERROR, "\nASSERT %a:%u %a\n", Base, (UINT32)LineNumber,
              Description == NULL ? "UNKNOWN" : Description);
  for (;;) CpuDeadLoop ();
}

VOID *EFIAPI DebugClearMemory (VOID *Buffer, UINTN Length)
{
  if (Buffer == NULL || Length > MAX_UINTN - (UINTN)Buffer) {
    DebugAssert ("OppoDebugLib.c", 0, "INVALID CLEAR RANGE");
    return NULL;
  }
  return SetMem (Buffer, Length, 0xaf);
}
BOOLEAN EFIAPI DebugAssertEnabled (VOID) { return TRUE; }
BOOLEAN EFIAPI DebugPrintEnabled (VOID) { return TRUE; }
BOOLEAN EFIAPI DebugCodeEnabled (VOID) { return TRUE; }
BOOLEAN EFIAPI DebugClearMemoryEnabled (VOID) { return FALSE; }
BOOLEAN EFIAPI DebugPrintLevelEnabled (UINTN Level) { return (BOOLEAN)((Level & LOG_LEVELS) != 0); }
#endif
