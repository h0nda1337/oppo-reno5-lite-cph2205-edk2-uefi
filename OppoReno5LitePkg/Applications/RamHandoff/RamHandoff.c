/** @file Measure the EFI map accepted at ExitBootServices on AArch64.
  SPDX-License-Identifier: BSD-2-Clause
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/OppoFrameBufferLib.h>
#include <Library/OppoGlyphs.h>
#include <Library/OppoMemoryPlanLib.h>
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>

// Part of the loaded image. Its allocation is already present in the final map.
STATIC UINT64 mMap[128 * 1024 / sizeof (UINT64)];

STATIC EFI_STATUS OpenDisplay (EFI_BOOT_SERVICES *Boot, OPPO_FB_CONTEXT *Screen)
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;
  EFI_STATUS Status = Boot->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status)) return Status;
  if (Gop == NULL || Gop->Mode == NULL || Gop->Mode->Info == NULL ||
      Gop->Mode->SizeOfInfo < sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION)) return EFI_UNSUPPORTED;
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info = Gop->Mode->Info;
  if ((Info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor &&
       Info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor) ||
      Info->PixelsPerScanLine > MAX_UINT32 / 4 ||
      Info->HorizontalResolution < 192 || Info->VerticalResolution < 128) return EFI_UNSUPPORTED;
  UINT8 Red = Info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor ? 0 : 16;
  OPPO_FB_LAYOUT Layout = {Info->HorizontalResolution, Info->VerticalResolution,
                           Info->PixelsPerScanLine * 4, Red, (UINT8)(16 - Red), TRUE};
  return OppoFbInitialize (Screen, (VOID *)(UINTN)Gop->Mode->FrameBufferBase,
    Gop->Mode->FrameBufferSize, &Layout) ? EFI_SUCCESS : EFI_UNSUPPORTED;
}

STATIC VOID ShowReport (OPPO_FB_CONTEXT *Screen, CONST CHAR8 *Text)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Black = {0, 0, 0, 0}, White = {255, 255, 255, 0};
  UINTN Scale = MIN (4U, MIN (Screen->Layout.Width / (32 * 6), Screen->Layout.Height / 128));
  UINTN Left = 2 * Scale, X = Left, Y = Screen->Layout.Height / 4;
  OppoFbBlt (Screen, &Black, sizeof (Black), EfiBltVideoFill, 0, 0, 0, Y - Scale,
             Screen->Layout.Width, 70 * Scale, 0);
  for (; *Text != 0; Text++) {
    if (*Text == '\r') continue;
    if (*Text == '\n') {
      X = Left;
      Y += 10 * Scale;
      continue;
    }
    CONST GLYPH *Glyph = FindGlyph (*Text);
    for (UINTN Row = 0; Row < 7; Row++)
      for (UINTN Bit = 0; Bit < 5; Bit++)
        if (Glyph->Rows[Row] & (1U << (4 - Bit)))
          OppoFbBlt (Screen, &White, sizeof (White), EfiBltVideoFill, 0, 0,
                     X + Bit * Scale, Y + Row * Scale, Scale, Scale, 0);
    X += 6 * Scale;
  }
  MemoryFence ();
}

EFI_STATUS EFIAPI RamHandoffMain (EFI_HANDLE Image, EFI_SYSTEM_TABLE *System)
{
  EFI_BOOT_SERVICES *Boot = System->BootServices;
  EFI_RUNTIME_SERVICES *Runtime = System->RuntimeServices;
  OPPO_FB_CONTEXT Screen;
  CHAR8 Report[256];
  UINT64 First, Last, Frequency = GetPerformanceCounterProperties (&First, &Last);
  if (First != 0 || Last != MAX_UINT64 || Frequency == 0 || Frequency > MAX_UINT64 / 60)
    return EFI_UNSUPPORTED;
  EFI_STATUS Status = OpenDisplay (Boot, &Screen);
  if (EFI_ERROR (Status)) return Status;

  // With an invalidated key, request a fresh map and recompute every counter.
  // After the first exit attempt the only boot services used are GetMemoryMap
  // and ExitBootServices. The ARM system counter and saved framebuffer survive exit.
  for (UINTN Attempt = 0; Attempt < 4; Attempt++) {
    UINTN Bytes = sizeof (mMap), Key, Stride;
    UINT32 Version;
    OPPO_OS_MEMORY_TOTALS Totals;
    Status = Boot->GetMemoryMap (&Bytes, (EFI_MEMORY_DESCRIPTOR *)mMap, &Key, &Stride, &Version);
    if (EFI_ERROR (Status)) break;
    Status = OppoCountOsMemory ((EFI_MEMORY_DESCRIPTOR *)mMap, Bytes, Stride, Version, &Totals);
    if (EFI_ERROR (Status)) break;
    AsciiSPrint (Report, sizeof (Report),
      "EFI HANDOFF ACCEPTED\nLOW KIB %Lu\nHIGH KIB %Lu\nCONVENTIONAL KIB %Lu\n"
      "BOOT SERVICES KIB %Lu\nLOADER KIB %Lu\nTOTAL KIB %Lu",
      Totals.LowBytes / 1024, Totals.HighBytes / 1024, Totals.ConventionalBytes / 1024,
      Totals.BootServicesBytes / 1024, Totals.LoaderBytes / 1024,
      (Totals.LowBytes + Totals.HighBytes) / 1024);
    Status = Boot->ExitBootServices (Image, Key);
    if (Status != EFI_INVALID_PARAMETER) break;
  }

  if (EFI_ERROR (Status)) AsciiSPrint (Report, sizeof (Report), "EFI HANDOFF FAILED\nSTATUS %Lx", (UINT64)Status);
  ShowReport (&Screen, Report);
  UINT64 Start = GetPerformanceCounter ();
  while (GetPerformanceCounter () - Start < 60 * Frequency) CpuPause ();
  Runtime->ResetSystem (EfiResetCold, Status, 0, NULL);
  CpuDeadLoop ();
  return EFI_DEVICE_ERROR;
}
