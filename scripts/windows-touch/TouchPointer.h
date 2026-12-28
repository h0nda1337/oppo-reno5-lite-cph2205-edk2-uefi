// SPDX-License-Identifier: BSD-2-Clause
#ifndef CPH2205_TOUCH_POINTER_H
#define CPH2205_TOUCH_POINTER_H
#ifndef OETP_POINTER
#error Select the single-contact pointer profile explicitly
#endif
#include "TouchWire.h"

// Generic Desktop, mouse, absolute pointer. Button 1, two coordinates
// and one relative wheel. This profile advertises no digitizer collection.
#define FT_POINT_BYTES 7u
static const FT_BYTE FtDescriptor[] = {
  0x05,1, 0x09,2, 0xa1,1, 0x85,FT_HID_INPUT, 0x09,1, 0xa1,0,
  0x05,9, 0x19,1, 0x29,1, 0x15,0, 0x25,1, 0x75,1, 0x95,1, 0x81,2,
  0x75,7, 0x81,3,
  0x05,1, 0x09,0x30, 0x09,0x31, 0x15,0, 0x26,0xff,0x7f,
  0x75,16, 0x95,2, 0x81,2,
  0x09,0x38, 0x15,0x81, 0x25,0x7f, 0x75,8, 0x95,1, 0x81,6, 0xc0, 0xc0
};

typedef struct {
  unsigned long long start;
  unsigned mask, x, y, firstX, firstY, anchorY;
  unsigned ready, candidate, held, repeated;
} FT_POINTER;

typedef int (*FT_SEND)(void *, FT_BYTE *, unsigned);

static unsigned FtDistance(unsigned a, unsigned b)
{
  return a >= b ? a - b : b - a;
}

static int FtPoint(FT_POINTER *p, FT_SEND send, void *ctx, FT_BYTE button, FT_BYTE wheel)
{
  FT_BYTE data[FT_POINT_BYTES] = {FT_HID_INPUT, button};
  FtLe(data + 2, (FT_WORD)((32767u * p->x + (FT_WIDTH-1)/2) / (FT_WIDTH-1)));
  FtLe(data + 4, (FT_WORD)((32767u * p->y + (FT_HEIGHT-1)/2) / (FT_HEIGHT-1)));
  data[6] = wheel;
  if (!send(ctx, data, FT_POINT_BYTES)) {
    p->ready = p->candidate = p->mask = 0;
    return 0;
  }
  p->held = button;
  return 1;
}

// A cancelled stroke cannot become a tap. Keep the coordinates to retry
// a failed button-up. Ignore further fingers until the panel is clear.
static int FtPointCancel(FT_POINTER *p, FT_SEND send, void *ctx)
{
  p->ready = p->candidate = p->mask = 0;
  return !p->held || FtPoint(p, send, ctx, 0, 0);
}

// Called only after validation, including the short idle grace period.
// "now" is interrupt time in 100 ns units. All distances are quarter pixels.
static int FtPointScan(FT_POINTER *p, FT_SEND send, void *ctx, const FT_CONTACTS *v,
                       FT_RESULT result, unsigned long long now)
{
  unsigned bits = v->mask;
  if (p->held || (result != FtIdle && result != FtGood && result != FtWaiting))
    return FtPointCancel(p, send, ctx);
  if (!bits) {
    int had = p->mask != 0;
    unsigned long long age = now - p->start;
    // A timeout, short blank or FF sequence is never a positive lift.
    int tap = had && p->candidate && p->repeated &&
              age >= 250000 && age <= 7500000 &&
              result == FtGood && v->lifted == p->mask;
    p->ready = 1;
    p->mask = p->candidate = 0;
    if (tap && !FtPoint(p, send, ctx, 1, 0))
      return 0;
    return !had || FtPoint(p, send, ctx, 0, 0);
  }
  if (!p->ready)
    return 1;
  if (result != FtGood || (bits & (bits-1)) || bits >= (1u << FT_POINTS) ||
      v->lifted || (p->mask && (p->mask != bits || v->down)))
    return FtPointCancel(p, send, ctx);

  unsigned id = 0;
  while (!(bits & (1u << id))) ++id;
  unsigned x = v->x[id], y = v->y[id];
  if (x >= FT_WIDTH || y >= FT_HEIGHT)
    return FtPointCancel(p, send, ctx);
  p->x = x;
  p->y = y;
  FT_BYTE wheel = 0;
  if (!p->mask) {
    p->mask = bits;
    p->start = now;
    p->candidate = v->down == bits;
    p->repeated = 0;
    p->firstX = x;
    p->firstY = p->anchorY = y;
  } else {
    p->repeated = 1;
    // Moving back to the origin of a drag must never generate a click.
    if (FtDistance(x, p->firstX) > 72 || FtDistance(y, p->firstY) > 72)
      p->candidate = 0;
    if (FtDistance(y, p->anchorY) >= 400) {
      wheel = y < p->anchorY ? 255 : 1;
      p->anchorY = y;
    }
  }
  return FtPoint(p, send, ctx, 0, wheel);
}
#endif
