/* SPDX-License-Identifier: BSD-2-Clause */
/* The MT6779 MSDC1 RX FIFO is a single 32-bit Device register. Only the
 * count just sampled by SdDrain is eligible. Keep separate, ordered
 * volatile loads even when they feed an aligned pair of RAM stores. */
#ifndef OPPO_SD_FIFO_H
#define OPPO_SD_FIFO_H
#ifndef SD_FIFO_REG
#define SD_FIFO_REG(Offset) (*(CONST volatile UINT32 *)(UINTN)(0x11240000U + (Offset)))
#endif
#define SD_FIFO_WORD() SD_FIFO_REG (0x1c)

STATIC inline VOID SdCopyWords (UINT8 *Destination, UINT32 Words)
{
  // Only the native GCC little-endian build uses this fast path. The
  // user buffer can legally have any alignment (Block I/O IoAlign = 1).
  typedef UINT32 RAM_WORD __attribute__((__may_alias__));
  if (!((UINTN)Destination & 3U)) {
    RAM_WORD *Out = (RAM_WORD *)Destination;
    while (Words >= 8) {
      UINT32 A = SD_FIFO_WORD ();
      UINT32 B = SD_FIFO_WORD ();
      UINT32 C = SD_FIFO_WORD ();
      UINT32 D = SD_FIFO_WORD ();
      UINT32 E = SD_FIFO_WORD ();
      UINT32 F = SD_FIFO_WORD ();
      UINT32 G = SD_FIFO_WORD ();
      UINT32 H = SD_FIFO_WORD ();
      Out[0] = A; Out[1] = B; Out[2] = C; Out[3] = D;
      Out[4] = E; Out[5] = F; Out[6] = G; Out[7] = H;
      Out += 8;
      Words -= 8;
    }
    while (Words) {
      *Out++ = SD_FIFO_WORD ();
      Words--;
    }
  } else {
    while (Words) {
      UINT32 Value = SD_FIFO_WORD ();
      for (UINT32 I = 0; I < 4; I++) *Destination++ = (UINT8)(Value >> (I * 8));
      Words--;
    }
  }
}

// PIO with one fence pair for a whole receive. The only MMIO in the loop
// consists of volatile 32-bit reads within the same MSDC1 Device-nGnRnE
// mapping. The caller acknowledges data events after the closing fence.
// Keep the scalar path for the reference sample and the control runs.
STATIC EFI_STATUS SdDrain (OPPO_MSDC *Card, UINT8 *Destination, UINT32 Bytes)
{
  UINT32 Copied = 0, Groups = 0, Empty = 0, Stalls = 0, Events = 0;
  BOOLEAN Done = FALSE;
  EFI_STATUS Status = EFI_TIMEOUT;
  if (!Bytes || (Bytes & 3) || Bytes > OPPO_SD_LONG_BLOCKS * 512U) return EFI_BAD_BUFFER_SIZE;
  MemoryFence ();
  // Each iteration either consumes a word or spends one unit of the
  // separate no-progress budget. Never wait for a complete FIFO.
  while (Stalls < 100000) {
    Events = SD_FIFO_REG (0x0c) & OPPO_SD_DATA_EVENTS;
    if (Events & (OPPO_SD_DATA_TIMEOUT | OPPO_SD_DATA_CRC)) break;
    if (Events & OPPO_SD_DATA_DONE) Done = TRUE;
    UINT32 Available = SD_FIFO_REG (0x14) & 0xffU;
    if (Available > 128 || Available > Bytes - Copied) {
      Status = EFI_DEVICE_ERROR;
      break;
    }
    if (Available >= 4) {
      if (Copied == 0 && Card->Ticks) Card->FirstWord = Card->Ticks ();
      UINT32 Words = Available >> 2;
      SdCopyWords (Destination + Copied, Words);
      ++Groups;
      Copied += Words * 4;
    } else {
      if (Copied < Bytes) ++Empty;
      if (Copied != Bytes || !Done) {
        ++Stalls;
        Card->Io.DelayUs (Card->Io.Context, 1);
        continue;
      }
    }
    if (Copied == Bytes && Done) {
      Events = SD_FIFO_REG (0x0c) & OPPO_SD_DATA_EVENTS;
      Status = EFI_SUCCESS;
      break;
    }
  }
  MemoryFence ();
  Card->Counts.FifoDrains += Groups;
  Card->Counts.FifoEmpty += Empty;
  Card->Counts.GroupedWords += Copied / 4;
  Card->LastInterrupt = Events;
  if (Events & OPPO_SD_DATA_CRC) return EFI_CRC_ERROR;
  if (Events & OPPO_SD_DATA_TIMEOUT) return EFI_TIMEOUT;
  return Status;
}
#endif
