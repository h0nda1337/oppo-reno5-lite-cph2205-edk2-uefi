/* SPDX-License-Identifier: BSD-2-Clause */
/* Original MT6779 read-only PLL check and reversible MSDC1 mux selection.
 * Offsets are relative to TOPCKGEN. Never change a PLL, divider upstream
 * of this mux, gate, unrelated selector or supply.
 */
#ifdef OPPO_SD_RATE_LAB
#include <Library/OppoMsdcLib.h>
#define MUX      0x80
#define MUX_SET  0x84
#define MUX_CLR  0x88
#define UPDATE   0x04
#define MSDC_PLL 0xc260
#define MAIN_PLL 0xc230

STATIC OPPO_SD_PLL Observe (CONST OPPO_MSDC_IO *Io, UINT32 Base)
{
  OPPO_SD_PLL P;
  P.Control = Io->Read32 (Io->Context, Base);
  P.Rate = Io->Read32 (Io->Context, Base + 4);
  P.Power = Io->Read32 (Io->Context, Base + 12);
  return P;
}

// Both clock generators use a 26 MHz reference and a 22-bit word with
// 14 fractional bits. Only accept the two rounding choices around nominal.
STATIC BOOLEAN Running (OPPO_SD_PLL P, UINT32 Expected, UINT32 Enables)
{
  UINT32 Post = (P.Rate >> 24) & 7U;
  UINT32 Word = P.Rate & 0x3fffffU;
  if (Post > 4 || (P.Power & 3U) != 1U || (P.Control & Enables) != Enables)
    return FALSE;
  UINT64 Scaled = (UINT64)Expected << (14 + Post);
  return Word == Scaled / 26000000U || Word == (Scaled + 25999999U) / 26000000U;
}

STATIC BOOLEAN Same (OPPO_SD_PLL A, OPPO_SD_PLL B)
{
  return A.Control == B.Control && A.Rate == B.Rate && A.Power == B.Power;
}

STATIC EFI_STATUS Latch (CONST OPPO_MSDC_IO *Io, OPPO_SD_RATE *R, UINT32 Parent)
{
  // Set from selector zero or clear only the bit set by this lab. Bit 7
  // and all neighbouring muxes must remain unchanged on both readbacks.
  Io->Write32 (Io->Context, Parent ? MUX_SET : MUX_CLR, R->Source);
  Io->Write32 (Io->Context, UPDATE, 1U << 24);
  for (UINT32 I = 0; I < 2; I++) {
    Io->DelayUs (Io->Context, 100);
    if (Io->Read32 (Io->Context, MUX) != (R->Original | Parent)) return EFI_DEVICE_ERROR;
  }
  return EFI_SUCCESS;
}

STATIC BOOLEAN Valid (CONST OPPO_MSDC_IO *Io)
{
  return Io && Io->Read32 && Io->Write32 && Io->DelayUs;
}

EFI_STATUS OppoSdChooseParent (CONST OPPO_MSDC_IO *Top, OPPO_SD_RATE *R)
{
  if (!Valid (Top) || !R || R->Pending) return EFI_INVALID_PARAMETER;
  R->Original = Top->Read32 (Top->Context, MUX);
  if (R->Original & 0x87U) return EFI_UNSUPPORTED;
  R->Msdc = Observe (Top, MSDC_PLL);
  R->Main = Observe (Top, MAIN_PLL);
  Top->DelayUs (Top->Context, 100);
  if (Running (R->Msdc, 400000000, 1U) && Same (R->Msdc, Observe (Top, MSDC_PLL))) {
    R->Source = 4; R->ParentHz = 200000000; // msdcpll_d2
#ifdef OPPO_SD_PACE_LAB
  } else if (R->Msdc.Control == 0x181U && R->Msdc.Power == 0x80000001U &&
             R->Msdc.Rate == 0x031d89d8U && Running (R->Msdc, 384000000, 1U) &&
             Same (R->Msdc, Observe (Top, MSDC_PLL))) {
    R->Source = 4; R->ParentHz = 192000000; // CPH2205 RATE observation, msdcpll_d2
#endif
  } else if (Running (R->Main, 1092000000, (1U << 24) | 1U) &&
             Same (R->Main, Observe (Top, MAIN_PLL))) {
    R->Source = 2; R->ParentHz = 182000000; // mainpll_d3_d2
  } else {
    return EFI_UNSUPPORTED;
  }
  if (Top->Read32 (Top->Context, MUX) != R->Original) return EFI_DEVICE_ERROR;
  R->Pending = TRUE; // Even a failed readback requires an explicit rollback.
  EFI_STATUS Status = Latch (Top, R, R->Source);
  if (EFI_ERROR (Status)) return Status;
  if (R->Source == 4 ? !Same (R->Msdc, Observe (Top, MSDC_PLL)) :
                       !Same (R->Main, Observe (Top, MAIN_PLL))) return EFI_DEVICE_ERROR;
  return EFI_SUCCESS;
}

#ifdef OPPO_SD_PACE_LAB
BOOLEAN OppoSdStableParent (CONST OPPO_MSDC_IO *Top, CONST OPPO_SD_RATE *R)
{
  if (!Valid (Top) || !R || !R->Pending || (R->Original & 0x87U) ||
      Top->Read32 (Top->Context, MUX) != (R->Original | R->Source)) return FALSE;
  if (R->Source == 2 && R->ParentHz == 182000000)
    return Running (R->Main, 1092000000, (1U << 24) | 1U) && Same (R->Main, Observe (Top, MAIN_PLL));
  if (R->Source != 4 || (R->ParentHz != 192000000 && R->ParentHz != 200000000)) return FALSE;
  return Running (R->Msdc, R->ParentHz * 2, 1U) && Same (R->Msdc, Observe (Top, MSDC_PLL));
}
#endif

EFI_STATUS OppoSdRestoreParent (CONST OPPO_MSDC_IO *Top, OPPO_SD_RATE *R)
{
  if (!Valid (Top) || !R) return EFI_INVALID_PARAMETER;
  if (!R->Pending) return EFI_SUCCESS;
  if ((R->Source != 2 && R->Source != 4) || (R->Original & 0x87U))
    return EFI_INVALID_PARAMETER;
  R->Restore = Latch (Top, R, 0);
  if (!EFI_ERROR (R->Restore)) R->Pending = FALSE;
  return R->Restore;
}
#endif
