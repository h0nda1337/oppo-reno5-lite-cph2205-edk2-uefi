// SPDX-License-Identifier: BSD-2-Clause
// No hardware access. Emulate one 512-byte receive and reject any other command.
#include "test_support.h"
enum CASE {
  Normal,
  ClockLost,
  WidthLost,
  IrqEnabled,
  DmaRequest,
  DmaActive,
  CardBusy,
  FifoStale,
  FifoResetStuck,
  CmdSilent,
  CmdTimeout,
  CmdCrc,
  BadResponse,
  Short,
  RxCrc,
  RxTimeout,
  LateCrc,
  Excess,
  CaseCount
};
static struct {
  ULONG regs[64], issued, arg, words, cleared, done, polls, waits, flags, reset, burst, writes;
  enum CASE fault;
} m;
// Gaps between FIFO drains and a transfer interrupt on either side of the
// last drain. All counters measure emulated polls, not time on the OPPO.
static struct {
  ULONG enabled, command, gap, offered, empty, partial, left, early, tail;
} flow;
static ULONG fifoBytes(void)
{
  assert(m.cleared && !flow.left);
  if (flow.early && m.words >= 96) {
    flow.left = 128 - m.words;
    return 4 * flow.left;
  }
  if (flow.gap) {
    --flow.gap;
    ++flow.empty;
    return 0;
  }
  if (m.words == 128)
    return 0;
  // Sometimes the low byte count does not yet represent a full word.
  ++flow.offered;
  ULONG bytes = min((m.words + 3 * flow.offered + m.burst) % 129U, (128U - m.words) * 4U);
  if (bytes % 4)
    ++flow.partial;
  flow.left = bytes / 4;
  flow.gap = flow.offered % 5;
  return bytes;
}
static ULONG value(ULONG lba, ULONG i) { return (lba * 0x1d47U) ^ ((i + 1) * 0x5006007U); }
static ULONG off(CONTROLLER *c, PULONG reg)
{
  assert(c->Regs == m.regs && reg >= m.regs && reg < m.regs + 64);
  return (ULONG)(reg - m.regs) * 4;
}
static ULONG StorPortReadRegisterUlong(CONTROLLER *c, PULONG reg)
{
  ++m.polls;
  assert(m.polls < 300000);
  switch (off(c, reg)) {
  case 0:
    return m.fault == ClockLost ? 0x183 : 0x18b;
  case 0x30:
    return m.fault == WidthLost ? 0 : 0x10000;
  case 0x10:
    return m.fault == IrqEnabled;
  case 0x98:
    return m.fault == DmaRequest ? 2 : 0;
  case 0x9c:
    return m.fault == DmaActive;
  case 0x3c:
    return m.fault == CardBusy;
  case 0x0c:
    if (!m.issued)
      return 0;
    if (!m.cleared) {
      if (flow.command) {
        --flow.command;
        return 0;
      }
      if (m.fault == CmdSilent)
        return 0;
      if (m.fault == CmdTimeout)
        return 0x200;
      if (m.fault == CmdCrc)
        return 0x500;
      return 0x100;
    }
    if (m.fault == RxCrc)
      return 0x8000;
    if (m.fault == RxTimeout)
      return 0x4000;
    if (flow.early && m.words >= 96)
      return 0x1000;
    if (m.words < 128)
      return 0;
    if (flow.tail) {
      --flow.tail;
      return 0;
    }
    if (m.done++ && m.fault == LateCrc)
      return 0x9000;
    return 0x1000;
  case 0x14:
    if (m.fault == FifoStale)
      return 1;
    if (m.fault == FifoResetStuck && m.reset)
      return 0x80000000;
    if (!m.issued)
      return 0;
    if (flow.enabled)
      return fifoBytes();
    if (m.fault == Excess)
      return 129;
    if (m.fault == Short && m.words >= 96)
      return 0;
    return min(m.burst, (128U - m.words) * 4U);
  case 0x40:
    return m.fault == BadResponse ? 0x80000000 : 0x900;
  case 0x1c:
    assert(m.issued == 1 && m.cleared && m.words < 128);
    if (flow.enabled) {
      assert(flow.left);
      --flow.left;
    }
    return value(m.arg, m.words++);
  default:
    assert(0);
    return 0;
  }
}
static void StorPortWriteRegisterUlong(CONTROLLER *c, PULONG reg, ULONG v)
{
  ++m.writes;
  switch (off(c, reg)) {
  case 0x0c:
    if (v == 0xd000 || v == 0x700)
      break;
    assert(m.issued && !(v & ~0x700U));
    m.cleared = 1;
    break;
  case 0x14:
    assert(!m.issued && v == 0x80000000U);
    m.reset = 1;
    break;
  case 0x50:
    assert(m.reset && v == 1);
    m.flags = 1;
    break;
  case 0x38:
    assert(m.flags && v < MAXSD);
    m.arg = v;
    m.flags = 2;
    break;
  case 0x34:
    assert(m.flags == 2 && v == 0x02000891 && !m.issued);
    m.issued++;
    break;
  default:
    assert(0);
  }
}
static void StorPortStallExecution(ULONG us)
{
  assert(us == 1);
  m.waits++;
}
#include "Pio.h"
static void exerciseGaps(void)
{
  const ULONG gaps[] = {0, 180, 460, 6460, 100000};
  UCHAR buf[514];
  unsigned passed = 0, timedOut = 0;
  for (ULONG i = 0; i < sizeof gaps / sizeof *gaps; ++i) {
    for (ULONG early = 0; early <= 1; ++early) {
      for (ULONG n = 0; n < 32; ++n) {
        CONTROLLER c = {.Regs = m.regs, .Recheck = 1};
        ULONG lba = (n * 160009U + i + early) % MAXSD;
        memset(&m, 0, sizeof m);
        memset(&flow, 0, sizeof flow);
        memset(buf, 0xa9, sizeof buf);
        m.burst = n;
        flow.enabled = 1;
        flow.gap = gaps[i];
        flow.command = n * 3;
        flow.early = early;
        flow.tail = early ? 0 : 11;
        BOOLEAN ok = readSector(&c, lba, buf + 1);
        assert(m.issued == 1 && m.cleared && !flow.command && !flow.left);
        assert(buf[0] == 0xa9 && buf[513] == 0xa9);
        if (gaps[i] == 100000) {
          assert(!ok && c.Halt && !m.words && flow.empty == 100000);
          for (ULONG j = 1; j <= 512; ++j)
            assert(buf[j] == 0xa9);
          ++timedOut;
          continue;
        }
        assert(ok && !c.Halt && m.words == 128 && !flow.tail);
        assert(flow.empty > gaps[i] && flow.partial && m.waits >= flow.empty + n * 3);
        for (ULONG j = 0; j < 128; ++j)
          assert(Dword(buf + 1 + 4 * j) == value(lba, j));
        ++passed;
      }
    }
  }
  printf("%u interrupted FIFO transfers passed, %u permanent stalls rejected\n", passed, timedOut);
}
int main(void)
{
  static UCHAR buf[514];
  UINT32 checksum;
  crcInit();
  assert(!crc("123456789", 9, &checksum) && checksum == 0xcbf43926U);
  for (ULONG fault = Normal; fault < CaseCount; fault++) {
    for (ULONG burst = 4; burst <= 128; burst += 4) {
      CONTROLLER ctrl = {.Regs = m.regs, .Recheck = 1};
      memset(&m, 0, sizeof m);
      m.fault = fault;
      m.burst = burst;
      memset(buf, 0xa9, sizeof buf);
      assert(!readSector(&ctrl, MAXSD, buf) && !m.polls);
      assert(!readSector(&ctrl, 0, NULL) && !m.polls);
      ctrl.Stopped = 1;
      assert(!readSector(&ctrl, 0, buf) && !m.polls);
      ctrl.Stopped = 0;
      BOOLEAN ok = readSector(&ctrl, MAXSD - 1, buf + 1);
      assert(buf[0] == 0xa9 && buf[513] == 0xa9 && m.waits <= 100000);
      if (fault == Normal) {
        assert(ok && !ctrl.Halt && m.issued == 1 && m.words == 128 && m.done == 2);
        for (ULONG i = 0; i < 128; i++)
          assert(Dword(buf + 1 + 4 * i) == value(MAXSD - 1, i));
      } else {
        assert(!ok && ctrl.Halt);
        if (fault <= FifoStale)
          assert(!m.writes);
        if (fault == FifoResetStuck)
          assert(!m.issued);
        ULONG before = m.polls;
        assert(!readSector(&ctrl, 0, buf) && m.polls == before);
      }
    }
  }
  // The bus can become busy even after the initial check.
  memset(&m, 0, sizeof m);
  m.fault = CardBusy;
  CONTROLLER stalled = {.Regs = m.regs};
  assert(!readSector(&stalled, 1, buf) && stalled.Halt && !m.writes && m.waits == 100000);
  printf(
      "CMD17 only, %u simulated combinations of FIFO sizes and controller states, busy timeout passed\n",
      32 * CaseCount);
  exerciseGaps();
  return 0;
}
