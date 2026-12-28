// SPDX-License-Identifier: BSD-2-Clause
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "TouchDescriptor.h"

static unsigned get(const FT_BYTE *p) { return p[0] | (p[1] << 8); }

typedef struct {
  FT_BYTE reg[256];
  int count, fail;
  unsigned addr[4], len[4];
} Fake;

static int readChip(void *ctx, FT_BYTE a, FT_BYTE *dst, unsigned count)
{
  Fake *f = ctx;
  unsigned k = f->count++;
  assert(k < 4 && count > 0 && a + count <= 256);
  f->addr[k] = a; f->len[k] = count;
  if (f->fail == f->count)
    return 0;
  memcpy(dst, f->reg + a, count);
  return 1;
}

static void point(FT_BYTE *p, unsigned id, unsigned action, unsigned x, unsigned y)
{
  p[0] = (FT_BYTE)((action << 6) | (x >> 10));
  p[1] = (FT_BYTE)(x >> 2);
  p[2] = (FT_BYTE)((id << 4) | (y >> 10));
  p[3] = (FT_BYTE)(y >> 2);
  p[4] = (FT_BYTE)(((x % 4) * 4 + (y % 4)) * 16 + 11);
  p[5] = 31;
}

static void testScan(void)
{
  Fake f = {0};
  FT_BYTE *p = f.reg + 1;
  FT_CONTACTS v;
  assert(FtIdentify(readChip, &f) == FtWrongId && f.count == 2);
  f.reg[0xa3] = 0x54; f.reg[0x9f] = 0x52;
  for (int e = 0; e <= 2; ++e) {
    f.count = 0; f.fail = e;
    assert(FtIdentify(readChip, &f) == (e ? FtTransportError : FtGood));
    assert(f.addr[0] == 0xa3 && f.addr[1] == 0x9f);
  }
  f.fail = 0; f.count = 0;
  assert(FtScan(readChip, &f, &v) == FtIdle && !v.mask && f.count == 1);
  memset(p, 255, FT_BYTES);
  f.count = 0;
  assert(FtScan(readChip, &f, &v) == FtWaiting && !v.mask);
  assert(f.count == 2 && f.addr[1] == 0x3e && f.len[1] == 1);
  p[1] = 0; f.count = 0;
  assert(FtScan(readChip, &f, &v) == FtIdle && !v.mask && f.count == 1);
  p[0] = 2; f.count = 0;
  assert(FtScan(readChip, &f, &v) == FtIdle && !v.mask && f.count == 2);
  p[1] = 1;
  point(p + 2, 8, 0, 4319, 9599);
  for (int fail = 1; fail <= 2; ++fail) {
    f.count = 0; f.fail = fail;
    assert(FtScan(readChip, &f, &v) == FtTransportError && !v.mask);
  }
  f.fail = 0; f.count = 0;
  assert(FtScan(readChip, &f, &v) == FtGood && v.mask == 256);
  assert(v.x[8] == 4319 && v.y[8] == 9599);
  assert(f.count == 2 && f.addr[0] == 1 && f.len[0] == 15 && f.addr[1] == 62);
  p[1] = 10;
  for (unsigned i = 0; i < 10; ++i)
    point(p + 2 + 6*i, 9-i, 2, 17*i, 403*i);
  f.count = 0;
  assert(FtScan(readChip, &f, &v) == FtGood && v.mask == 1023);
  assert(f.count == 2 && f.addr[1] == 16 && f.len[1] == 47);
  assert(v.x[0] == 153 && v.y[0] == 3627 && v.x[9] == 0);
  f.count = 0; f.fail = 2;
  assert(FtScan(readChip, &f, &v) == FtTransportError && !v.mask);
  for (unsigned n = 0; n < FT_BYTES; ++n)
    assert(FtDecode(p, n, &v) == FtBadFrame && !v.mask);
  p[1] = 9;
  assert(FtDecode(p, FT_BYTES, &v) == FtBadFrame);
  p[1] = 10;
  for (unsigned bad = 0; bad < 6; ++bad) {
    const unsigned invalid[6][4] = {{8,0,0,1}, {9,3,1,1}, {10,0,0,0},
                                    {9,0,4320,0}, {9,2,0,9600}, {9,1,0,0}};
    const unsigned *a = invalid[bad];
    point(p+2,a[0],a[1],a[2],a[3]);
    assert(FtDecode(p, FT_BYTES, &v) == FtBadFrame && !v.mask);
  }
  assert(FtDecode(NULL, 0, &v) == FtBadFrame && !v.mask);
}

// Suppress only short holes in a continuous drag. Explicit up, loss of
// transport and a reset indication must not pass through this delay.
static void testIdle(void)
{
  for (unsigned gap = 0; gap <= 4; ++gap) {
    for (unsigned slot = 0; slot < FT_POINTS; ++slot) {
      unsigned held = 0, lifts = 0, downs = 0;
      FT_CONTACTS active = {0}, next;
      FT_BYTE wire[FT_PREFIX], packet[FT_HID_BYTES];
      for (unsigned i = 0; i < 3 * (gap + 1) + 3; ++i) {
        int motion = i < 3 * (gap + 1) && i % (gap + 1) == 0;
        memset(wire,255,sizeof wire);
        wire[1] = (FT_BYTE)motion;
        if (motion)
          point(wire + 2, slot, active.mask ? 2 : 0, 4096, 8000-i);
        FT_RESULT r = FtDecode(wire, sizeof wire, &next);
        assert(r == (motion ? FtGood : FtIdle));
        if (FtDelayIdle(r, active.mask, &held))
          continue;
        unsigned count = FtReport(&active, &next, (FT_WORD)i, packet);
        if (count) {
          assert(count == 1 && packet[2] == slot);
          if (!active.mask) ++downs;
          if (!next.mask) ++lifts;
        }
        active = next;
      }
      assert(!active.mask && downs == (gap < 3 ? 1u : 3u) && lifts == downs);
      for (unsigned n = 0; n < 3; ++n) {
        memset(wire,255,sizeof wire);
        wire[1] = 0;
        point(wire + 2, slot, 1, 0, 0);
        assert(FtDecode(wire,sizeof wire,&next) == FtGood && !next.mask);
        held = n;
        assert(!FtDelayIdle(FtGood, 1u << slot, &held) && !held);
        held = n;
        assert(!FtDelayIdle(FtTransportError, 1u << slot, &held) && !held);
        held = n;
        assert(!FtDelayIdle(FtWaiting, 1u << slot, &held) && !held);
      }
    }
  }
}

// A marker always consumes LAST. An ID mismatch or transfer error
// ends the gesture immediately, even inside the two-poll grace period.
static void testMarkers(void)
{
  Fake f = {0};
  FT_WAIT wait = {0};
  FT_CONTACTS next = {0};
  memset(f.reg + 1, 255, 62);
  f.reg[0xa3] = 0x54;
  f.reg[0x9f] = 0x52;
  for (int i = 0; i < 4; ++i) {
    f.count = 0;
    assert(FtSample(readChip,&f,&next,1ULL + i * 10000000ULL,&wait) == FtIdle);
    assert(wait.waiting && !next.mask);
    assert(wait.checked == !(i % 2) && f.count == (wait.checked ? 4 : 2));
    assert(f.addr[0] == 1 && f.addr[1] == 0x3e);
    if (wait.checked)
      assert(f.addr[2] == 0xa3 && f.addr[3] == 0x9f);
  }
  f.count = 0;
  f.reg[2] = 0;
  assert(FtSample(readChip,&f,&next,31000000,&wait) == FtIdle);
  assert(!wait.waiting && !wait.checked && !wait.deadline);
  f.reg[2] = 255;
  f.reg[0x9f] = 0x53;
  f.count = 0;
  assert(FtSample(readChip,&f,&next,32000000,&wait) == FtWrongId);
  assert(wait.checked && !wait.deadline && !next.mask);
  f.reg[0x9f] = 0x52;
  for (int i = 1; i <= 4; ++i) {
    next.mask = 1;
    f.count = 0;
    f.fail = i;
    assert(FtSample(readChip,&f,&next,33000000,&wait) == FtTransportError);
    assert(f.count == i && !wait.deadline && !next.mask);
  }
}

static void testContacts(void)
{
  FT_CONTACTS a = {0}, b = {0};
  FT_BYTE pkt[64], wire[15];
  assert(!FtReport(&a,&b,0,pkt));
  assert(!FtMaximum(0,pkt,2) && !FtMaximum(2,NULL,2));
  assert(!FtMaximum(2,pkt,1) && !FtMaximum(2,pkt,3));
  assert(FtMaximum(2,pkt,2) && pkt[0] == 2 && pkt[1] == 10);
  memset(wire,255,sizeof wire);
  wire[0] = 0; wire[1] = 1;
  for (unsigned i = 0; i < FT_HEIGHT; ++i) {
    unsigned id = i % 10;
    point(wire+2, id, 2, i%FT_WIDTH, i);
    assert(FtDecode(wire,sizeof wire,&b) == FtGood);
    assert(FtReport(&a,&b,65535,pkt) == 1);
    assert(pkt[0] == 1 && pkt[1] == 1 && pkt[2] == id);
    assert(get(pkt+3) == i%FT_WIDTH && get(pkt+5) == i);
    assert(get(pkt+61) == 65535 && pkt[63] == 1);
    assert(FtReport(&b,&a,0,pkt) == 1 && !pkt[1] && pkt[2] == id);
    assert(get(pkt+3) == i%FT_WIDTH && get(pkt+5) == i && !get(pkt+61));
  }
  for (unsigned i = 0; i < FT_POINTS; i++) {
    a.x[i] = (FT_WORD)(50+i); a.y[i] = 80;
    b.x[i] = (FT_WORD)(100+i); b.y[i] = 200;
  }
  for (a.mask = 0; a.mask < 1024; ++a.mask)
    for (b.mask = 0; b.mask < 1024; ++b.mask) {
      unsigned n = FtReport(&a,&b,42,pkt);
      assert(n <= 10 && pkt[63] == n && get(pkt+61) == 42);
      unsigned seen = 0;
      for (unsigned k = 0; k < n; ++k) {
        FT_BYTE *r = pkt + 1 + 6*k;
        assert(r[1] < FT_POINTS);
        unsigned bit = 1u << r[1];
        assert(!(seen & bit));
        seen |= bit;
        assert(r[0] == !!(b.mask & bit));
        assert(get(r+2) == (r[0] ? b.x[r[1]] : a.x[r[1]]));
        assert(get(r+4) == (r[0] ? 200 : 80));
      }
      assert(seen == (unsigned)(a.mask|b.mask));
      assert(FtAll(pkt+1+n*6,60-n*6,0));
    }
}

int main(int argc, char **argv)
{
  if (argc == 2 && !strcmp(argv[1], "--descriptor"))
    return fwrite(FtDescriptor,sizeof FtDescriptor,1,stdout) != 1;
  assert(argc == 1 && sizeof(FT_BYTE) == 1 && sizeof(FT_WORD) == 2);
  testScan();
  testIdle();
  testMarkers();
  testContacts();
  puts("FT3518: identification, short/long/idle reads, 50 drags with gaps, FF burst rechecks, rejected frames, lift coordinates, 1048576 mask transitions OK");
  return 0;
}
