/* SPDX-License-Identifier: BSD-2-Clause */
/* The MT6779 MSDC1 RX FIFO is a single 32-bit Device register. Only the
 * count just sampled by ReadData is eligible. Keep separate, ordered
 * volatile loads even when they feed an aligned pair of RAM stores. */
#ifndef OPPO_SD_FIFO_H
#define OPPO_SD_FIFO_H
#ifndef SD_FIFO_WORD
#define SD_FIFO_WORD() (*(CONST volatile UINT32 *)(UINTN)0x1124001cU)
#endif

STATIC VOID SdDrain (UINT8 *Destination, UINT32 Words)
{
  // Only the native GCC little-endian build uses this fast path. The
  // user buffer can legally have any alignment (Block I/O IoAlign = 1).
  typedef UINT32 RAM_WORD __attribute__((__may_alias__));
  MemoryFence ();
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
  MemoryFence ();
}
#endif
