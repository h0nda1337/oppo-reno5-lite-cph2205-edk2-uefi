// SPDX-License-Identifier: BSD-2-Clause
// MT6779 I2C0 as described by the CPH2205 handoff. FT3518 only.
// This header is shared by the UEFI probe, KMDF polling driver and host tests.
#ifndef OPPO_FT_FIFO_H
#define OPPO_FT_FIFO_H

#define OPPO_TP_BASE 0x11007000u
#define OPPO_TP_LENGTH 0x1000u

typedef struct {
  void *context;
  unsigned (*read)(void *, unsigned);
  void (*write)(void *, unsigned, unsigned);
  void (*delay)(void *, unsigned);
} OPPO_FT_BUS;

// Open drain at the retained shared clock. Check legacy mode before each
// transfer. Neither producer writes the HS latch, interrupt enable or DMA.
static int OppoFtConfigured(const OPPO_FT_BUS *b)
{
  void *c = b->context;
  return !(b->read(c, 0x24) & 1u) && !b->read(c, 8) &&
         !(b->read(c, 0x30) & 0x81u) && !(b->read(c, 0x10) & 0x104u) &&
         b->read(c, 0x34) == 3 && b->read(c, 0x48) == 0x0404 &&
         b->read(c, 0x20) == 0x003f && b->read(c, 0x2c) == 0x003f &&
         b->read(c, 0x28) == 0x1801;
}

// One indexed transaction (a single index byte, repeated START, then RX).
// Index ranges and output lengths are fixed by the three report operations
// and the two ID registers. The target cannot be selected by a caller.
static int OppoFtRead(void *context, unsigned char reg, unsigned char *out, unsigned size)
{
  const OPPO_FT_BUS *b = (const OPPO_FT_BUS *)context;
  if (!b || !b->read || !b->write || !b->delay || !out)
    return 0;
  if (!((size == 1 && (reg == 0xa3 || reg == 0x9f || reg == 0x3e)) ||
        (reg == 1 && size == 15) || (reg == 0x10 && size == 47)))
    return 0;

  void *c = b->context;
  while (size) {
    unsigned n = size < 8 ? size : 8;
    unsigned event = 0;
    if (!OppoFtConfigured(b))
      return 0;
    b->write(c, 0x0c, 0x01ff);
    b->write(c, 0x38, 1);
    b->write(c, 0x10, 0x3a);
    b->write(c, 4, 0x70);
    b->write(c, 0x14, 1);
    b->write(c, 0x44, n);
    b->write(c, 0x18, 2);
    b->write(c, 0, reg);
    b->write(c, 0x24, 1);
    for (unsigned poll = 0; poll < 300; ++poll) {
      event = b->read(c, 0x0c) & 0x1ffu;
      if (event)
        break;
      b->delay(c, 10);
    }
    if (event != 1)
      return 0;
    b->write(c, 0x0c, 1);
    for (unsigned i = 0; i < n; ++i)
      *out++ = (unsigned char)b->read(c, 0);
    reg = (unsigned char)(reg + n);
    size -= n;
  }
  return 1;
}
#endif
