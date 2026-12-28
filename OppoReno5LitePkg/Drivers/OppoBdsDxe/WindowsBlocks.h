// SPDX-License-Identifier: BSD-2-Clause
// Only the Windows 48 miniport consumes CRC4K.BIN. UEFI still verifies a whole
// 64 KiB row. One table entry covers sixteen consecutive 4 KiB slices. The
// proof table is ordered by packed ordinal (all of 46, then all of 48).
#ifndef OPPO_WINDOWS_BLOCKS_H
#define OPPO_WINDOWS_BLOCKS_H

// Advance a CRC-32/ISO-HDLC state by 4096 zero bytes. With the reflected
// polynomial, CRC(A || B) = advance(CRC(A)) XOR CRC(B) for a 4 KiB suffix B.
// This checks a set of partial CRCs against the existing full-page CRC.
// Like the parent format this detects errors, it does not authenticate data.
STATIC VOID InitAdvance (W11_DISK *D)
{
  for (UINT32 Byte = 0; Byte < 4; ++Byte) {
    UINT32 *Row = D->Advance[Byte];
    Row[0] = 0;
    for (UINT32 Bit = 1; Bit < 256; Bit <<= 1) {
      UINT32 R = Bit << (8U * Byte);
      for (UINT32 I = 0; I < W11_UNIT * 8U; ++I)
        R = (R >> 1) ^ ((0U - (R & 1U)) & 0xedb88320U);
      for (UINT32 I = 0; I < Bit; ++I) Row[I | Bit] = Row[I] ^ R;
    }
  }
}

STATIC UINT32 WholePageCrc (CONST W11_DISK *D, CONST UINT32 *Checks)
{
  UINT32 R = Checks[0];
  for (UINT32 I = 1; I < W11_UNITS; ++I)
    R = D->Advance[0][R & 255U] ^ D->Advance[1][(R >> 8) & 255U] ^
        D->Advance[2][(R >> 16) & 255U] ^ D->Advance[3][R >> 24] ^ Checks[I];
  return R;
}

STATIC EFI_STATUS ReadChecks (W11_DISK *D, UINT32 Parent, UINT32 Total)
{
  UINT32 Folder, Head;
  if (Total < 512U || Total > W11_MAX_PARTS * W11_PART) return EFI_COMPROMISED_DATA;
  UINT32 Left = Total * W11_UNITS * sizeof (UINT32);
  EFI_STATUS S = FindEntry (D, Parent, W11_UPDATE_FAT, 0, &Folder);
  if (S != EFI_SUCCESS) return S;
  S = FindEntry (D, Folder, "CRC4K   BIN", Left, &Head);
  if (S != EFI_SUCCESS) return S;
  D->Checks = AllocatePool (Left);
  if (!D->Checks) return EFI_OUT_OF_RESOURCES;
  UINT8 *Out = (UINT8 *)D->Checks;
  while (Left) {
    if (!ValidCluster (D, Head)) return EFI_COMPROMISED_DATA;
    UINT32 Next = D->Fat[Head];
    // Share the visited set with both packed data chains.
    if (Next & 0x80000000U) return EFI_COMPROMISED_DATA;
    D->Fat[Head] |= 0x80000000U;
    UINT32 N = D->Spc * 512U;
    if (N > Left) N = Left;
    S = CardRead (D, StartLba (D, Head), (N + 511U) / 512U, D->Directory);
    if (S != EFI_SUCCESS) return S;
    CopyMem (Out, D->Directory, N);
    Out += N;
    Left -= N;
    Head = Next;
  }
  if (Head < 0x0ffffff8U || Head > 0x0fffffffU) return EFI_COMPROMISED_DATA;
  InitAdvance (D);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS LoadSlice (W11_DISK *D, W11_ROW Row, UINT32 Part, UINT32 Slot, UINT32 Tag)
{
  D->Tags[Slot] = 0;
  ++D->Misses;
  if (!D->Checks || !Row.Ordinal || Row.Ordinal > D->Index->Stored || Part >= W11_UNITS)
    return EFI_COMPROMISED_DATA;
  UINT32 *C = D->Checks + (Row.Ordinal - 1U) * W11_UNITS;
  if (WholePageCrc (D, C) != Row.Crc) return EFI_CRC_ERROR;
  // Supported clusters are powers of two from 4 to 64 KiB, so a 4 KiB
  // slice is always contained in one cluster, including fragmented cards.
  UINT32 Logical = (Row.Ordinal - 1U) * W11_SECTORS + Part * (W11_UNIT / 512U);
  UINT32 Lba = D->Lbas[Logical / D->Spc] + (Logical % D->Spc);
  UINT8 *Data = D->Cache + W11_UNIT * Slot;
  EFI_STATUS S = CardRead (D, Lba, W11_UNIT / 512U, Data);
  if (S != EFI_SUCCESS) return S;
  UINT32 Actual;
  if (D->Crc (Data, W11_UNIT, &Actual) != EFI_SUCCESS || Actual != C[Part])
    return EFI_CRC_ERROR;
  D->Tags[Slot] = Tag;
  return EFI_SUCCESS;
}
#endif
