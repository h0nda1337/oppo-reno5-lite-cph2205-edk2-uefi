// SPDX-License-Identifier: BSD-2-Clause
// Exercise both consumers against the independently implemented MMIO fixture.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define FIXTURE_TOUCH_ARMED(n) ((n) < 2)
#include "touch-controller.h"
#include "TouchBoot.h"
#include "TouchWire.h"

typedef struct {
  FixtureTouch s;
  unsigned usec, writes, data, bad_clock, stall;
} Host;

static unsigned hostRead(void *context, unsigned offset)
{
  Host *h = context;
  uint32_t value = 0;
  assert(fixture_touch_bus(&h->s, false, offset, offset ? 2 : 1, &value));
  return value;
}

static void hostWrite(void *context, unsigned offset, unsigned value)
{
  Host *h = context;
  if (offset == 0) ++h->data;
  assert(fixture_touch_bus(&h->s, true, offset, offset ? 2 : 1, &value));
  if (offset == 0x24 && h->stall) h->s.ctr[0x24/4] = 1;
  ++h->writes;
}

static unsigned hostRegister(void *context, unsigned address)
{
  Host *h = context;
  if (address == 0x100000b0) return h->bad_clock ? 0x03030382 : 0x03030302;
  uint32_t v = 0;
  assert(fixture_touch_board(&h->s, false, address, 4, &v));
  return v;
}

static void hostBoardWrite(void *context, unsigned address, unsigned value)
{
  Host *h = context;
  assert(fixture_touch_board(&h->s, true, address, 4, &value));
  ++h->writes;
}

static void waitUs(void *context, unsigned us)
{
  Host *h = context;
  h->usec += us;
  if (us == 1000 || us == 10000 || us == 200000) {
    assert(h->s.direction[1] & FT_RESET);
    assert(!!(h->s.data[1] & FT_RESET) == (us == 200000));
    if (us != 1000) assert(h->s.direction[0] & h->s.data[0] & FT_ENABLE);
  } else assert(us == 10);
}

static void verifyScans(FT_BOARD *io, Host *h)
{
  FT_CONTACTS old = {0}, next;
  FT_BYTE b[FT_HID_BYTES];
  FT_WAIT wait = {0};
  unsigned markers = 0, checks = 0;
  unsigned held = 0, ups = 0, down = 0, written = h->writes;
  assert(FtIdentify(OppoFtRead, &io->Bus) == FtGood);
  assert(h->s.ids == 4);
  assert(!OppoFtRead(&io->Bus, 0xa3, b, 2));
  assert(!OppoFtRead(&io->Bus, 0x09, b, 7));
  assert(!OppoFtRead(&io->Bus, 0x10, b, 48));
  assert(!OppoFtRead(&io->Bus, 0x7f, b, 1));
  assert(!OppoFtRead(&io->Bus, 0x01, b, 16));
  assert(!OppoFtRead(&io->Bus, 0x01, NULL, 15));
  assert(h->writes - written == 2 * 10);
  h->s.gesture = true;
  for (unsigned i = 0; i < 80; ++i) {
    FT_RESULT r = FtSample(OppoFtRead, &io->Bus, &next, i * 160000ULL, &wait);
    markers += wait.waiting;
    checks += wait.checked;
    assert(r == FtGood || r == FtIdle);
    if (FtDelayIdle(r, old.mask, &held)) continue;
    unsigned n = FtReport(&old, &next, (unsigned short)i, b);
    assert(n <= 1 && b[63] == n && b[0] == 1);
    if (n && b[1]) {
      unsigned x = b[3] + 256u*b[4], y = b[5] + 256u*b[6];
      assert(x == 440 * 4);
      assert(y == (down < 25 ? 1652 - 18 * down : 1220 + 18 * (down - 25)) * 4);
      ++down;
    } else if (n) {
      assert(old.mask && !next.mask);
      ++ups;
    }
    old = next;
  }
  assert(markers == 3 && checks == 2 && h->s.ids == 8);
  assert(down == 50 && ups == 2 && h->s.motion == 50 && h->s.strokes == 2);
  assert(FtMaximum(2, b, 2) && b[0] == 2 && b[1] == 10);
  h->s.nack = true;
  assert(FtScan(OppoFtRead, &io->Bus, &next) == FtTransportError && !next.mask);
  h->s.nack = false;
}

int main(void)
{
  unsigned cases = 0;
  for (unsigned j = 0; j < 64; ++j) {
    for (unsigned failure = 0; failure < 14; ++failure) {
      Host h = {0};
      fixture_touch_init(&h.s);
      FT_BOARD io = {{&h,hostRead,hostWrite,waitUs},hostRegister,hostBoardWrite};
      FT_HANDOFF p;
      if (j & 1) h.s.direction[0] |= FT_ENABLE;
      if (j & 2) h.s.direction[1] |= FT_RESET;
      if (j & 4) h.s.data[0] |= FT_ENABLE;
      if (j & 8) h.s.data[1] |= FT_RESET;
      if (j & 16) h.s.mux |= 0x11000;
      if (j & 32) h.s.gate = 0;
      switch (failure) {
        case 1: h.bad_clock = 1; break;
        case 2: h.s.locked = true; break;
        case 3: h.s.ctr[0x24/4] = 1; break;
        case 4: h.s.ctr[0x30/4] = 0x8001; break;
        case 5: h.s.ctr[8/4] = 1; break;
        case 6: h.s.ctr[0x10/4] = 4; break;
        case 7: h.s.ignore_divider = true; break;
        case 8: h.s.nack = true; break;
        case 9: h.s.timeout = true; break;
        case 10: h.s.bad_id = true; break;
        case 11: h.s.gate = 0x800; h.s.no_gate = true; break;
        case 12: h.s.ctr[3] = 1; break;
        case 13: h.s.timeout = true; h.stall = 1; break;
      }
      FixtureTouch saved = h.s;
      int ok = FtProbe(&io,&p);
      ++cases;
      if (failure == 13) {
        assert(ok == -1 && !p.Recovered && h.usec >= 214000);
        continue;
      }
      if (!failure) {
        assert(ok == 1 && p.Stage == 9 && p.High == 0x54 && p.Low == 0x52);
        assert(h.usec == 211000u + (saved.gate ? 10u : 0u));
        verifyScans(&io,&h);
        assert(FtRestore(&io,&p));
      } else {
        assert(!ok && p.Stage < 9);
        if (failure == 1 || failure == 2) assert(!h.writes);
        if (failure != 8 && failure != 9 && failure != 10) assert(!h.data);
        if (failure == 9) assert(h.usec == 214000u + (saved.gate ? 10u : 0u));
      }
      assert(p.Recovered && !p.Changed);
      assert(!memcmp(&saved.ctr, &h.s.ctr, sizeof(saved.ctr)));
      assert(!memcmp(&saved.direction, &h.s.direction, sizeof(saved.direction)));
      assert(!memcmp(&saved.data, &h.s.data, sizeof(saved.data)));
      assert(saved.mux == h.s.mux && saved.gate == h.s.gate);
      assert(h.s.started == h.data && h.s.count == 0 && h.s.sent == 0);
    }
  }
  printf("FT3518, %u board cases, rollback, two opposite strokes with FF gaps and bounded errors passed\n", cases);
}
