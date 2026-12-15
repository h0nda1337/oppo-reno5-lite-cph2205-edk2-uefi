/** @file Shared framebuffer layout for the EFI and Linux RAM measurements.
  The caller supplies a validated, writable RGBX/BGRX surface of at least
  192 x 128 pixels. Reports use up to twelve lines of thirty characters.
  SPDX-License-Identifier: BSD-2-Clause
**/
#ifndef OPPO_RAM_REPORT_H
#define OPPO_RAM_REPORT_H

#include <Library/OppoFrameBufferLib.h>
#include <Library/OppoGlyphs.h>

STATIC VOID OppoDrawRamReport (OPPO_FB_CONTEXT *Screen, CONST CHAR8 *Text)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Black = {0, 0, 0, 0}, White = {255, 255, 255, 0};
  UINTN Scale = MIN (4U, MIN (Screen->Layout.Width / (32 * 6), Screen->Layout.Height / 128));
  UINTN Lines = 1;
  for (CONST CHAR8 *Cursor = Text; *Cursor != 0; Cursor++)
    if (*Cursor == '\n') Lines++;
  UINTN Height = (Lines > 10 ? 120 : 100) * Scale;
  UINTN Left = 2 * Scale, X = Left, Y = MIN (Screen->Layout.Height / 4, Screen->Layout.Height - Height + Scale);
  OppoFbBlt (Screen, &Black, sizeof (Black), EfiBltVideoFill, 0, 0, 0, Y - Scale,
             Screen->Layout.Width, Height, 0);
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
}

#endif
