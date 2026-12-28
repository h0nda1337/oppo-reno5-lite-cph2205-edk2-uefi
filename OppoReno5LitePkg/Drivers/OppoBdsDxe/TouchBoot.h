// SPDX-License-Identifier: BSD-2-Clause
// Stock F.72 GPIO roles are required before calling this transaction.
// Only I2C0, its individual clock gate and the four specified pins take part.
// No change to the source clock, regulator programming or interrupt routing.
#ifndef OPPO_FT_BOOT_H
#define OPPO_FT_BOOT_H
#include <OppoFtFifo.h>

typedef struct {
  OPPO_FT_BUS Bus;
  unsigned (*Read32)(void *, unsigned);
  void (*Write32)(void *, unsigned, unsigned);
} FT_BOARD;

typedef struct {
  unsigned Gate, Mode, Direction[2], Output[2], Saved[12];
  unsigned Stage, High, Low, Changed, Recovered;
} FT_HANDOFF;

#define FT_GPIO     0x10005000u
#define FT_GATE     (1u << 11)
#define FT_SDA_SCL  0xff000u
#define FT_SDA_I2C  0x11000u
#define FT_ENABLE   (1u << 4)
#define FT_RESET    (1u << 26)

// No interrupt mask, HS control, DMA, or interrupt status in restored state.
// The two status registers are checked before any controller configuration.
static const unsigned char FtOffsets[] = {
  4, 0x10, 0x14, 0x18, 0x1c, 0x20, 0x28, 0x2c, 0x34, 0x44, 0x48, 0x4c
};

static int FtSetPin(const FT_BOARD *io, unsigned index, int data, unsigned level)
{
  unsigned mask = index ? FT_RESET : FT_ENABLE;
  unsigned addr = FT_GPIO + index * 0x10 + (data ? 0x100 : 0);
  void *ctx = io->Bus.context;
  unsigned expected = level ? mask : 0;
  if ((io->Read32(ctx, addr) & mask) != expected)
    io->Write32(ctx, addr + (level ? 4 : 8), mask);
  return (io->Read32(ctx, addr) & mask) == expected;
}

static int FtSetLines(const FT_BOARD *io, unsigned lines)
{
  void *ctx = io->Bus.context;
  unsigned before = io->Read32(ctx, FT_GPIO + 0x360);
  unsigned next = (before & ~FT_SDA_SCL) | (lines & FT_SDA_SCL);
  if (before != next) io->Write32(ctx, FT_GPIO + 0x360, next);
  return io->Read32(ctx, FT_GPIO + 0x360) == next;
}

static int FtRestore(const FT_BOARD *io, FT_HANDOFF *p)
{
  const OPPO_FT_BUS *b = &io->Bus;
  void *c = b->context;
  int ok = 1;
  if (p->Changed >= 2) {
    // Do not rewrite pins, controller state or gates while a transfer is live.
    if (b->read(c, 0x24) & 1u) return 0;
    if (p->Changed >= 3) {
      for (unsigned i = 0; i < 2; ++i) {
        if (!p->Direction[i]) ok &= FtSetPin(io, i, 0, 0);
        ok &= FtSetPin(io, i, 1, p->Output[i]);
        if (p->Direction[i]) ok &= FtSetPin(io, i, 0, 1);
      }
    }
    b->write(c, 0x0c, 0x01ff);
    b->write(c, 0x38, 1);
    for (unsigned i = 0; i < sizeof FtOffsets; ++i) {
      b->write(c, FtOffsets[i], p->Saved[i]);
      ok &= b->read(c, FtOffsets[i]) == p->Saved[i];
    }
    ok &= FtSetLines(io, p->Mode);
  }
  if (p->Changed && p->Gate) {
    io->Write32(c, 0x10001080, FT_GATE);
    ok &= !!(io->Read32(c, 0x10001090) & FT_GATE);
  }
  p->Recovered = (unsigned)ok;
  p->Changed = 0;
  return ok;
}

// On success the controller is handed to the OS in polling mode. On failure
// the caller must suppress ACPI enumeration. A failed rollback is a hard stop.
static int FtProbe(const FT_BOARD *io, FT_HANDOFF *p)
{
  const OPPO_FT_BUS *b = &io->Bus;
  void *c = b->context;
  unsigned char high = 0, low = 0;
  *p = (FT_HANDOFF){0};
  p->Stage = 1;
  if ((io->Read32(c, 0x100000b0) & 0x83) != 2 ||
      (io->Read32(c, FT_GPIO + 0x300) & 0xf0000) ||
      (io->Read32(c, FT_GPIO + 0x370) & 0xf00)) goto fail;
  p->Mode = io->Read32(c, FT_GPIO + 0x360) & FT_SDA_SCL;
  // Only GPIO and normal I2C0 function are admitted on the two bus pins.
  if (p->Mode != 0 && p->Mode != FT_SDA_I2C) goto fail;
  for (unsigned i = 0; i < 2; ++i) {
    unsigned mask = i ? FT_RESET : FT_ENABLE;
    p->Direction[i] = io->Read32(c, FT_GPIO + 0x10 * i) & mask;
    p->Output[i] = io->Read32(c, FT_GPIO + 0x100 + 0x10 * i) & mask;
  }
  p->Stage = 2;
  p->Gate = io->Read32(c, 0x10001090) & FT_GATE;
  if (p->Gate) {
    p->Changed = 1;
    io->Write32(c, 0x10001084, FT_GATE);
    b->delay(c, 10);
    if (io->Read32(c, 0x10001090) & FT_GATE) goto fail;
  }
  p->Stage = 3;
  if ((b->read(c, 0x24) & 1u) || b->read(c, 8) ||
      (b->read(c, 0x30) & 0x81u) || (b->read(c, 0x10) & 0x104u) ||
      (b->read(c, 0x0c) & 0x1ffu)) goto fail;
  for (unsigned i = 0; i < sizeof FtOffsets; ++i)
    p->Saved[i] = b->read(c, FtOffsets[i]);
  p->Changed = 2;
  p->Stage = 4;
  b->write(c, 0x48, 0x0404);
  b->write(c, 0x20, 0x003f);
  b->write(c, 0x2c, 0x003f);
  b->write(c, 0x34, 3);
  b->write(c, 0x28, 0x1801);
  b->write(c, 0x1c, 10);
  b->write(c, 0x4c, 0xffff);
  if (!OppoFtConfigured(b) || !FtSetLines(io, FT_SDA_I2C)) goto fail;
  p->Changed = 3;
  p->Stage = 5;
  if (!FtSetPin(io, 1, 1, 0) || !FtSetPin(io, 1, 0, 1)) goto fail;
  b->delay(c, 1000);
  if (!FtSetPin(io, 0, 1, 1) || !FtSetPin(io, 0, 0, 1)) goto fail;
  b->delay(c, 10000);
  if (!FtSetPin(io, 1, 1, 1)) goto fail;
  b->delay(c, 200000);
  p->Stage = 6;
  if (!OppoFtRead((void *)b, 0xa3, &high, 1)) goto fail;
  p->High = high;
  p->Stage = 7;
  if (!OppoFtRead((void *)b, 0x9f, &low, 1)) goto fail;
  p->Low = low;
  p->Stage = 8;
  if (high != 0x54 || low != 0x52 || !OppoFtConfigured(b)) goto fail;
  p->Stage = 9;
  return 1;
fail:
  return FtRestore(io, p) ? 0 : -1;
}
#endif
