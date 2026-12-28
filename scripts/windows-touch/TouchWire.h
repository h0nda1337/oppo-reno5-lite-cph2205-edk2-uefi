// SPDX-License-Identifier: BSD-2-Clause
// CPH2205, FocalTech FT3518. See docs/WINDOWS11-TOUCH.md for hardware sources.
// No platform headers, mutable static state or compiler-dependent bitfields.
#ifndef CPH2205_TOUCH_WIRE_H
#define CPH2205_TOUCH_WIRE_H

#define FT_POINTS 10u
#define FT_PREFIX 15u
#define FT_BYTES 62u
#define FT_WIDTH 4320u
#define FT_HEIGHT 9600u
#define FT_ADDRESS 0x38u
#define FT_HID_INPUT 1u
#define FT_HID_MAXIMUM 2u
#define FT_HID_BYTES 64u

typedef unsigned char FT_BYTE;
typedef unsigned short FT_WORD;
typedef struct {
  FT_WORD mask;
  FT_WORD x[FT_POINTS], y[FT_POINTS];
#ifdef OETP_POINTER
  FT_WORD down, lifted;
#endif
} FT_CONTACTS;

// An indexed read, never a register write. Functions may not retain buffer pointers.
typedef int (*FT_READ)(void *device, FT_BYTE reg, FT_BYTE *bytes, unsigned count);
typedef enum {
  FtGood,
  FtWaiting,
  FtBadFrame,
  FtTransportError,
  FtWrongId,
  FtIdle
} FT_RESULT;

static FT_RESULT FtIdentify(FT_READ read, void *device)
{
  FT_BYTE high, low;
  if (!read(device, 0xa3, &high, 1) || !read(device, 0x9f, &low, 1))
    return FtTransportError;
  return (high == 0x54 && low == 0x52) ? FtGood : FtWrongId;
}

static int FtAll(const FT_BYTE *p, unsigned count, FT_BYTE byte)
{
  while (count)
    if (p[--count] != byte)
      return 0;
  return 1;
}

// Clear the result on invalid input. No partially checked contacts reach HID.
static FT_RESULT FtDecode(const FT_BYTE *p, unsigned bytes, FT_CONTACTS *out)
{
  FT_CONTACTS frame = {0};
  unsigned found = 0, live = 0;
  *out = frame;
  if (!p || (bytes != FT_PREFIX && bytes != FT_BYTES))
    return FtBadFrame;
  if (p[0] == 255 && p[2] == 255) {
    if (!p[1])
      return FtIdle;
    if (p[1] == 255)
      return FtWaiting;
  }
  if (p[1] > FT_POINTS)
    return FtBadFrame;
  if (!p[1] && ((!p[0] && FtAll(p + 2, 13, 0)) ||
                (p[0] != 255 && FtAll(p + 2, 13, 255))))
    return FtIdle;
  if ((p[14] == 255) != (bytes == FT_PREFIX))
    return FtBadFrame;

  for (unsigned pos = 2; pos + 6 <= bytes; pos += 6) {
    unsigned id = p[pos + 2] >> 4;
    unsigned action = p[pos] >> 6;
    if (id == 15)
      break;
    if (id >= FT_POINTS || (found & (1u << id)) || action == 3)
      return FtBadFrame;
    found |= 1u << id;
#ifdef OETP_POINTER
    if (action == 0) frame.down |= (FT_WORD)(1u << id);
    if (action == 1) frame.lifted |= (FT_WORD)(1u << id);
#endif
    if (action == 1)
      continue;
    // Integer pixels occupy twelve bits per axis. Two more bits in byte 4
    // give quarter pixels. Its low nibble is unrelated to either coordinate.
    unsigned x = (p[pos] & 15u) * 1024u + 4u * p[pos+1] + (p[pos+4] >> 6);
    unsigned y = (p[pos+2] & 15u) * 1024u + 4u * p[pos+3] + ((p[pos+4] >> 4) & 3u);
    if (x >= FT_WIDTH || y >= FT_HEIGHT)
      return FtBadFrame;
    frame.x[id] = (FT_WORD)x;
    frame.y[id] = (FT_WORD)y;
    frame.mask |= (FT_WORD)(1u << id);
    ++live;
  }
  // Split FIFO reads can straddle two scans. Reject inconsistent counts.
  if (!found || live != p[1])
    return FtBadFrame;
  *out = frame;
  return FtGood;
}

static FT_RESULT FtScan(FT_READ read, void *device, FT_CONTACTS *out)
{
  FT_BYTE data[FT_BYTES], end;
  FT_CONTACTS none = {0};
  unsigned n = FT_PREFIX;
  *out = none;
  if (!read(device, 1, data, FT_PREFIX))
    return FtTransportError;
  if (data[0] == 255 && data[2] == 255 && data[1] == 0)
    return FtIdle;
  if (data[14] == 255 || FtAll(data, 3, 255)) {
    // The final register acknowledges a short report, even during FF waits.
    if (!read(device, 0x3e, &end, 1))
      return FtTransportError;
  } else if (!FtAll(data, FT_PREFIX, 0)) {
    if (!read(device, 0x10, data + FT_PREFIX, FT_BYTES - FT_PREFIX))
      return FtTransportError;
    n = FT_BYTES;
  }
  return FtDecode(data, n, out);
}

// A marker can follow a valid drag. Recheck the chip on the first
// marker of each burst and every two seconds thereafter. A successful
// ID is evidence of a live bus, not an explicit contact-up report.
typedef struct {
  unsigned long long deadline;  // monotonic Windows interrupt time (100 ns)
  unsigned waiting, checked;
} FT_WAIT;

static FT_RESULT FtSample(FT_READ read, void *dev, FT_CONTACTS *next,
                          unsigned long long now, FT_WAIT *wait)
{
  FT_RESULT result = FtScan(read, dev, next);
  wait->waiting = result == FtWaiting;
  wait->checked = 0;
  if (!wait->waiting) {
    wait->deadline = 0;
    return result;
  }
  if (now >= wait->deadline) {
    wait->checked = 1;
    wait->deadline = 0;
    result = FtIdentify(read, dev);
    if (result != FtGood)
      return result;
    wait->deadline = now + 20000000ULL;
  }
  return FtIdle;
}

// The device can return a blank poll between contact frames. Do not
// synthesize another position or a tap for a one- or two-poll hole.
// An explicit release is a valid contact report (FtGood), never FtIdle.
static int FtDelayIdle(FT_RESULT r, unsigned active, unsigned *pending)
{
  if (r == FtIdle && active && *pending < 2) {
    ++*pending;
    return 1;
  }
  *pending = 0;
  return 0;
}

static void FtLe(FT_BYTE *p, FT_WORD value)
{
  p[0] = (FT_BYTE)value;
  p[1] = (FT_BYTE)(value >> 8);
}

#ifndef OETP_POINTER
// One parallel Windows touch report. Released tips retain their last known
// position and are counted exactly once. Commit "now" only after submission.
static unsigned FtReport(const FT_CONTACTS *old, const FT_CONTACTS *now, FT_WORD ticks,
                         FT_BYTE packet[FT_HID_BYTES])
{
  unsigned count = 0;
  for (unsigned i = 0; i < FT_HID_BYTES; ++i)
    packet[i] = 0;
  packet[0] = FT_HID_INPUT;
  for (unsigned id = 0; id < FT_POINTS; ++id) {
    unsigned bit = 1u << id;
    if (!((old->mask | now->mask) & bit))
      continue;
    const FT_CONTACTS *source = (now->mask & bit) ? now : old;
    FT_BYTE *p = packet + 1 + count * 6;
    p[0] = (now->mask & bit) ? 1 : 0;
    p[1] = (FT_BYTE)id;
    FtLe(p + 2, source->x[id]);
    FtLe(p + 4, source->y[id]);
    ++count;
  }
  FtLe(packet + 61, ticks);
  packet[63] = (FT_BYTE)count;
  return count;
}

static int FtMaximum(FT_BYTE id, FT_BYTE *dst, unsigned size)
{
  if (id != FT_HID_MAXIMUM || !dst || size != 2)
    return 0;
  dst[0] = id;
  dst[1] = FT_POINTS;
  return 1;
}
#endif

#endif
