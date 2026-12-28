// SPDX-License-Identifier: BSD-2-Clause
// Verify the single-finger path on original FT3518 frames, including the
// independent board model. No Windows APIs and no attached devices.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define FIXTURE_TOUCH_ARMED(n) ((n) < 2)
#include "touch-controller.h"
#define OETP_POINTER 1
#include "TouchPointer.h"

typedef struct {
  unsigned calls, reject, wheelUp, wheelDown, presses, releases, sent;
  unsigned x, y;
} RECORDER;

static unsigned value(const FT_BYTE *p)
{
  return p[0] + 256u * p[1];
}

static int capture(void *ctx, FT_BYTE *data, unsigned n)
{
  RECORDER *r = ctx;
  assert(n == 7 && data[0] == 1 && data[1] < 2);
  assert(data[6] == 0 || data[6] == 255 || data[6] == 1);
  assert(value(data+2) < 32768 && value(data+4) < 32768);
  if (++r->calls == r->reject) return 0;
  if (data[1]) {
    assert(r->presses == r->releases && !data[6]);
    ++r->presses;
  } else if (r->presses > r->releases) {
    assert(!data[6] && r->x == value(data+2) && r->y == value(data+4));
    ++r->releases;
  }
  r->wheelUp += data[6] == 1;
  r->wheelDown += data[6] == 255;
  r->x = value(data+2);
  r->y = value(data+4);
  ++r->sent;
  return 1;
}

static void finger(FT_CONTACTS *v, unsigned id, unsigned action, unsigned x, unsigned y)
{
  FT_BYTE raw[FT_PREFIX];
  memset(raw, 255, sizeof raw);
  raw[0] = 0;
  raw[1] = action != 1;
  raw[2] = (FT_BYTE)((action << 6) | (x >> 10));
  raw[3] = (FT_BYTE)(x >> 2);
  raw[4] = (FT_BYTE)((id << 4) | (y >> 10));
  raw[5] = (FT_BYTE)(y >> 2);
  raw[6] = (FT_BYTE)(((x % 4) * 4 + (y % 4)) * 16 + 3);
  raw[7] = 16;
  assert(FtDecode(raw,sizeof raw,v) == FtGood);
  assert(v->mask == (action == 1 ? 0 : (1u << id)));
  assert(v->down == (action == 0 ? (1u << id) : 0));
  assert(v->lifted == (action == 1 ? (1u << id) : 0));
}

static int fromPanel(void *ctx, FT_BYTE reg, FT_BYTE *dst, unsigned n)
{
  FixtureTouch *s = ctx;
  if (reg == 0xa3 || reg == 0x9f) {
    assert(n == 1);
    dst[0] = reg == 0xa3 ? 0x54 : 0x52;
    return 1;
  }
  if (reg == 1) fixture_touch_scan(s);
  assert(reg + n <= sizeof s->frame);
  memcpy(dst,s->frame+reg,n);
  return 1;
}

static void strokes(void)
{
  FixtureTouch chip = {0};
  FT_POINTER p = {0};
  RECORDER r = {0};
  FT_CONTACTS frame;
  FT_WAIT wait = {0};
  unsigned pending = 0, markers = 0, checks = 0, last = 0;
  fixture_touch_init(&chip);
  uint32_t value = 0;
  assert(fixture_touch_board(&chip, false, 0x10001090, 4, &value) && (value & 0x800));
  assert(!fixture_touch_bus(&chip, false, 0x30, 2, &value));
  value = 0x800;
  assert(fixture_touch_board(&chip, true, 0x10001084, 4, &value));
  assert(fixture_touch_bus(&chip, false, 0x30, 2, &value) && value == 0x8000);
  chip.gesture = true;
  for (unsigned i = 0; i < 90; ++i) {
    unsigned long long now = i * 160000ULL;
    FT_RESULT result = FtSample(fromPanel, &chip, &frame, now, &wait);
    assert(result == FtGood || result == FtIdle);
    markers += wait.waiting;
    checks += wait.checked;
    if (wait.waiting) p.candidate = 0;
    if (FtDelayIdle(result, last, &pending)) continue;
    assert(FtPointScan(&p,capture,&r,&frame,wait.waiting ? FtWaiting : result,now));
    if (frame.mask) {
      assert(r.x * 1080 / 32768 == 440);
      unsigned y = chip.motion <= 25 ? 1652 - 18 * (chip.motion - 1)
                                     : 1220 + 18 * (chip.motion - 26);
      assert(r.y * 2400 / 32768 == y);
    }
    last = frame.mask;
  }
  assert(markers == 3 && checks == 2 && chip.motion == 50 && chip.strokes == 2);
  assert(!last && !p.mask && !p.held);
  assert(r.wheelUp == 4 && r.wheelDown == 4 && r.sent == 52 && !r.presses);
}

static void taps(void)
{
  static const unsigned times[] = {249999, 250000, 600000, 7500000, 7500001};
  FT_CONTACTS empty = {0};
  for (unsigned id = 0; id < FT_POINTS; ++id)
    for (unsigned i = 0; i < sizeof times / sizeof *times; ++i)
      for (unsigned d = 0; d < 2; ++d) {
        FT_POINTER p = {0};
        RECORDER r = {0};
        FT_CONTACTS v;
        finger(&v,id,0,0,0);
        assert(FtPointScan(&p,capture,&r,&v,FtGood,2000) && !r.calls);
        assert(FtPointScan(&p,capture,&r,&empty,FtIdle,5000));
        assert(FtPointScan(&p,capture,&r,&v,FtGood,6000));
        assert(!r.x && !r.y);
        finger(&v,id,2,72+d,72);
        assert(FtPointScan(&p,capture,&r,&v,FtGood,206000));
        finger(&v,id,1,4319,9599);
        assert(FtPointScan(&p,capture,&r,&v,FtGood,6000+times[i]));
        unsigned tap = !d && i >= 1 && i <= 3;
        assert(r.presses == tap && r.releases == tap && !p.held);
        assert(r.calls == 3 + tap && !r.wheelDown && !r.wheelUp);
        assert(r.x < 600 && r.y < 300);
      }
}

static void cancel(void)
{
  FT_CONTACTS empty = {0};
  for (unsigned reason = 0; reason < 17; ++reason) {
    FT_POINTER p = {0};
    RECORDER r = {0};
    FT_CONTACTS v;
    assert(FtPointScan(&p,capture,&r,&empty,FtIdle,0));
    finger(&v,5,reason == 9 ? 2 : 0,4319,9599);
    assert(FtPointScan(&p,capture,&r,&v,FtGood,1));
    assert(r.x == 32767 && r.y == 32767);
    finger(&v,5,2,4319,9599);
    if (reason != 10)
      assert(FtPointScan(&p,capture,&r,&v,FtGood,160001));
    FT_RESULT result = FtGood;
    switch (reason) {
      case 0: result = FtIdle; v = empty; break;
      case 1: result = FtWaiting; v = empty; break;
      case 2: result = FtTransportError; v = empty; break;
      case 3: result = FtBadFrame; v = empty; break;
      case 4: result = FtWrongId; v = empty; break;
      case 5: finger(&v,4,1,4319,9599); break;
      case 6: v.mask |= 1; break;
      case 7: finger(&v,3,2,2000,1000); break;
      case 8: finger(&v,5,2,2000,9599); break;
      case 9: case 10: finger(&v,5,1,0,0); break;
      case 11: v.mask = 1024; break;
      case 12: v.lifted = 2; break;
      case 13: v.down = v.mask; break;
      case 14: ++v.x[5]; break;
      case 15: ++v.y[5]; break;
      case 16: p.candidate = 0; break;
    }
    assert(FtPointScan(&p,capture,&r,&v,result,321001));
    finger(&v,5,1,0,0);
    assert(FtPointScan(&p,capture,&r,&v,FtGood,481001));
    assert(FtPointScan(&p,capture,&r,&empty,FtIdle,641001));
    assert(!r.presses && !r.releases && !r.wheelDown && !r.wheelUp && !p.held);
  }
}

static void failures(void)
{
  for (unsigned fail = 1; fail <= 4; ++fail) {
    FT_POINTER p = {0};
    RECORDER r = {.reject = fail};
    FT_CONTACTS v = {0};
    assert(FtPointScan(&p,capture,&r,&v,FtIdle,0));
    for (unsigned k = 0; k < 3; ++k) {
      finger(&v,0,k == 0 ? 0 : (k == 1 ? 2 : 1),250,320);
      if (!FtPointScan(&p,capture,&r,&v,FtGood,k*320000))
        break;
    }
    assert(r.calls == fail && !p.ready && !p.mask);
    assert(p.held == (fail == 4));
    assert(FtPointCancel(&p,capture,&r));
    assert(!p.held && r.presses == (fail == 4) && r.presses == r.releases);
    assert(FtPointCancel(&p,capture,&r) && r.calls == fail + (fail == 4));
  }
}

int main(int argc, char **argv)
{
  if (argc == 2 && !strcmp(argv[1],"--descriptor"))
    return fwrite(FtDescriptor,sizeof FtDescriptor,1,stdout) != 1;
  assert(argc == 1);
  strokes();
  taps();
  cancel();
  failures();
  puts("FT3518 pointer: opposite scrolls, 100 tap boundaries, 17 cancellations and failed report retries passed");
  return 0;
}
