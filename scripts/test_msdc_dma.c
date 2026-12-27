/* SPDX-License-Identifier: BSD-2-Clause */
/* Exercise the production RX routine using a private anonymous mapping,
 * synthetic card data and a register model. No device or physical memory. */
#define _GNU_SOURCE
#include <Library/OppoMsdcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <OppoNativeProfile.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

enum Fault {
  Good, Busy, High, ExtraControl, IrqEnabled, BadAddress, BadSize, BadMode, BadCount,
  Stale, LateAddress, LateSize, LateHigh, LatePio, CmdCrc, CardError, Missing,
  Crc, Expired, Axi, BusLate, Stuck, StuckBase, Unread, StopCrc, DatBusy, LateCrc,
  Before, After, Different, FaultEnd
};

#define FULL (OPPO_SD_LONG_BLOCKS * 512U)
#define ARENA EFI_PAGES_TO_SIZE (OPPO_SD_RX_PAGES)
#define OLD_CTRL 0xa00U
#define OLD_CFG  0x0200019bU
#define OLD_BASE 0x48000000U
#define OLD_SIZE 0x1800U
typedef struct {
  UINT32 Cfg, Irq, Arg, Last, Sector, Blocks, Resp, Addr, Length, Control;
  UINT32 Preparations, Starts, Stops, Restores, Copies, Invalidates, Pio, Fences;
  UINTN Span;
  enum Fault Fault;
  BOOLEAN Pending, Active, Issued;
} RX_MODEL;
STATIC RX_MODEL M;
STATIC UINT64 Time;
STATIC UINT8 *Area;
STATIC UINT8 Output[2 * FULL + 2];
STATIC OPPO_MSDC C;
STATIC OPPO_SD_RATE Rate;

STATIC UINT64 EFIAPI Ticks (VOID) { return ++Time; }
STATIC VOID Delay (VOID *Ctx, UINT32 Us) { assert(Ctx == &M); Time += Us; }
VOID EFIAPI MemoryFence (VOID) { ++M.Fences; }
VOID *EFIAPI WriteBackInvalidateDataCacheRange (VOID *Addr, UINTN Size)
{
  assert(Addr == Area && Size <= ARENA && Size >= 2 * EFI_PAGE_SIZE + 2048);
  assert(!M.Active && !M.Pending && M.Preparations == M.Copies);
  M.Span = Size;
  ++M.Preparations;
  return Addr;
}
VOID *EFIAPI InvalidateDataCacheRange (VOID *Addr, UINTN Size)
{
  assert(Addr == Area && Size == M.Span && !M.Active && !M.Pending);
  assert(M.Cfg == OLD_CFG && M.Last == 13 && M.Stops == M.Invalidates + 1);
  ++M.Invalidates;
  return Addr;
}
VOID *EFIAPI SetMem64 (VOID *Dst, UINTN N, UINT64 V)
{
  assert(N == EFI_PAGE_SIZE && !((UINTN)Dst & 7));
  for (UINTN I = 0; I < N / 8; ++I) ((UINT64 *)Dst)[I] = V;
  return Dst;
}
VOID *EFIAPI SetMem (VOID *Dst, UINTN N, UINT8 V) { return memset(Dst, V, N); }
VOID *EFIAPI CopyMem (VOID *Dst, CONST VOID *Src, UINTN N)
{
  assert(Src == Area + EFI_PAGE_SIZE && N + 2 * EFI_PAGE_SIZE == M.Span);
  assert(M.Invalidates == M.Copies + 1 && M.Fences >= 3 * M.Invalidates);
  ++M.Copies;
  return memcpy(Dst, Src, N);
}
INTN EFIAPI CompareMem (CONST VOID *A, CONST VOID *B, UINTN N) { return memcmp(A, B, N); }

STATIC UINT32 Parent (VOID *Ctx, UINT32 Off)
{
  assert(Ctx == &M);
  switch (Off) {
    case 0x80: return 4;
    case 0xc260: return 0x181;
    case 0xc264: return 0x031d89d8;
    case 0xc26c: return 0x80000001;
    default: assert(0); return 0;
  }
}
STATIC VOID Forbidden (VOID *Ctx, UINT32 Off, UINT32 V)
{ (void)Ctx; (void)Off; (void)V; assert(0); }
STATIC CONST OPPO_MSDC_IO Top = {&M, Parent, Forbidden, Delay};

STATIC UINT8 Pattern (UINT32 Sector, UINT32 Index)
{ return (UINT8)((Sector + Index / 512) * 23 + Index * 5 + 1); }

STATIC EFI_STATUS Drain (OPPO_MSDC *Card, UINT8 *Dst, UINT32 Size)
{
  assert(Card == &C && M.Pending && M.Cfg == OLD_CFG && M.Last == 18);
  assert(Size == 512 * M.Blocks && Size < 65536);
  ++M.Pio;
  Card->FirstWord = Ticks();
  for (UINT32 I = 0; I < Size; ++I) Dst[I] = Pattern(M.Sector, I);
  Card->LastInterrupt = BIT12;
  return EFI_SUCCESS;
}

STATIC UINT32 Read (VOID *Ctx, UINT32 Off)
{
  assert(Ctx == &M);
  BOOLEAN Arm = M.Cfg != OLD_CFG && M.Control == 0x6400 && !M.Issued;
  switch (Off) {
    case 0: return M.Cfg | ((Arm && M.Pending && M.Fault == LatePio) ? BIT3 : 0);
    case 8: return (M.Fault == DatBusy && M.Last == 12 && M.Starts) ? 0 : BIT16;
    case 0x0c: return M.Irq;
    case 0x10: return M.Fault == IrqEnabled;
    case 0x14: return (M.Fault == Unread || M.Fault == Missing) && M.Stops ? 4 : 0;
    case 0x3c: return 0;
    case 0x40: return M.Resp;
    case 0x50: return M.Blocks + (Arm && M.Fault == BadCount);
    case 0x8c: return M.Fault == High || (Arm && M.Pending && M.Fault == LateHigh);
    case 0x90:
      if (Arm && (M.Fault == BadAddress || (M.Pending && M.Fault == LateAddress)))
        return M.Addr + EFI_PAGE_SIZE;
      return M.Addr;
    case 0x98:
      return M.Control | BIT3 | (M.Fault == ExtraControl ? BIT16 : 0) |
             (Arm && M.Fault == BadMode ? BIT8 : 0);
    case 0x9c: return M.Active || M.Fault == Busy;
    case 0xa8:
      if (Arm && (M.Fault == BadSize || (M.Pending && M.Fault == LateSize))) return M.Length + 4;
      return M.Length;
    default: assert(0); return 0;
  }
}

STATIC VOID Control (UINT32 V)
{
  assert(M.Cfg == (OLD_CFG & ~BIT3));
  if (V == 0x6401) {
    assert(!M.Active && M.Pending && !M.Issued && M.Last == 18 && M.Control == 0x6400);
    assert(M.Length == M.Blocks * 512 && M.Length <= FULL && M.Addr == (UINTN)Area + EFI_PAGE_SIZE);
    assert(M.Span == M.Length + 2 * EFI_PAGE_SIZE && M.Starts + 1 == M.Preparations);
    assert(M.Fences >= M.Preparations && M.Irq == 0);
    ++M.Starts;
    M.Issued = M.Active = TRUE;
    if (M.Fault == Missing) return;
    UINT8 *Data = Area + EFI_PAGE_SIZE;
    for (UINT32 I = 0; I < M.Length; ++I) Data[I] = Pattern(M.Sector, I);
    if (M.Fault == Before) Data[-1] ^= 1;
    if (M.Fault == After) Data[M.Length] ^= 1;
    if (M.Fault == Different) Data[M.Length - 1] ^= 1;
    M.Irq = BIT12 | BIT13;
    if (M.Fault == Crc) M.Irq |= BIT15;
    if (M.Fault == Expired) M.Irq |= BIT14;
    if (M.Fault == Axi) M.Irq |= BIT23;
  } else if (V == 0x6402) {
    assert(M.Active && M.Issued && M.Stops + 1 == M.Starts);
    ++M.Stops;
    if (M.Fault != Stuck) M.Active = FALSE;
  } else {
    assert(!M.Active && (V == 0x6400 || V == OLD_CTRL));
    M.Control = V;
  }
}

STATIC VOID Write (VOID *Ctx, UINT32 Off, UINT32 V)
{
  assert(Ctx == &M);
  switch (Off) {
    case 0:
      assert(!M.Active && (M.Cfg ^ V) == BIT3);
      M.Cfg = V;
      if (V == OLD_CFG) {
        ++M.Restores;
        M.Issued = FALSE;
      }
      break;
    case 0x0c: M.Irq &= ~V; break;
    case 0x14: assert(V == BIT31); break;
    case 0x34:
      assert(!M.Active);
      M.Last = V & 63;
      M.Resp = 0;
      M.Irq |= BIT8;
      if (M.Last == 18) {
        assert(V == (18 | BIT7 | BIT12 | (512U << 16)) && !M.Pending);
        M.Sector = M.Arg;
        M.Pending = TRUE;
        if (M.Cfg == OLD_CFG) break;
        if (M.Fault == Stale) M.Irq |= BIT12;
        if (M.Fault == CmdCrc) M.Irq |= BIT10;
        if (M.Fault == CardError) M.Resp |= BIT31;
      } else if (M.Last == 12) {
        assert(M.Pending && !M.Arg && M.Cfg == OLD_CFG && (V & BIT14));
        M.Pending = FALSE;
        if (M.Starts && M.Fault == StopCrc) M.Irq |= BIT10;
      } else {
        assert(M.Last == 13 && !M.Pending && M.Arg == C.Rca && M.Cfg == OLD_CFG);
        M.Resp = 0x900;
        if (M.Starts && M.Fault == LateCrc) M.Irq |= BIT15;
        if (M.Starts && M.Fault == BusLate) M.Irq |= BIT23;
      }
      break;
    case 0x38: M.Arg = V; break;
    case 0x50: assert(V >= 2 && V <= 1024); M.Blocks = V; break;
    case 0x90:
      assert(!M.Active && (V == (UINTN)Area + EFI_PAGE_SIZE || V == OLD_BASE));
      if (M.Fault != StuckBase || V != OLD_BASE) M.Addr = V;
      break;
    case 0x98: Control(V); break;
    case 0xa8: assert(!M.Active && (V == M.Blocks * 512 || V == OLD_SIZE)); M.Length = V; break;
    default: assert(0);
  }
}

STATIC VOID Prepare (enum Fault Fault)
{
  memset(Area, 0x59, ARENA);
  memset(Output, 0x93, sizeof Output);
  M = (RX_MODEL){.Cfg = OLD_CFG, .Control = OLD_CTRL, .Length = OLD_SIZE,
                 .Addr = OLD_BASE, .Fault = Fault};
  C = (OPPO_MSDC){.Io = {&M, Read, Write, Delay}, .Ticks = Ticks, .Drain = Drain,
                  .Ready = TRUE, .Stream = TRUE, .BlockAddressed = TRUE, .Rca = 0x12340000,
                  .Blocks = 65536, .FastSamplesVerified = TRUE, .ClockHz = 48000000, .BusWidth = 4};
  Rate = (OPPO_SD_RATE){.Msdc = {0x181, 0x031d89d8, 0x80000001}, .Source = 4,
                        .ParentHz = 192000000, .HighHz = 48000000, .Selected = 1,
                        .Verified = TRUE, .HighVerified = TRUE, .Pending = TRUE};
}

STATIC EFI_STATUS Pilot (VOID) { return OppoMsdcEnableRx(&C, &Top, &Rate, Area); }

int main (void)
{
  /* A hint only. Never replace an existing mapping. */
  Area = mmap((void *)0x43800000, ARENA, PROT_READ | PROT_WRITE,
              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  assert(Area != MAP_FAILED && (UINTN)Area >= OPPO_NATIVE_POOL_BASE &&
         (UINTN)Area <= OPPO_NATIVE_DEBUG_BASE - ARENA);
  Prepare(Good);
  assert(OppoMsdcEnableRx(&C, &Top, &Rate, Area + 1) == EFI_INVALID_PARAMETER);
  assert(OppoMsdcEnableRx(&C, &Top, &Rate, (VOID *)(OPPO_NATIVE_POOL_BASE - 4096)) == EFI_INVALID_PARAMETER);
  assert(OppoMsdcEnableRx(&C, &Top, &Rate, (VOID *)(OPPO_NATIVE_DEBUG_BASE - ARENA + 4096)) == EFI_INVALID_PARAMETER);
  ++Rate.Msdc.Rate;
  assert(Pilot() == EFI_UNSUPPORTED);
  --Rate.Msdc.Rate;
  Rate.HighHz = C.ClockHz = 50000000;
  assert(Pilot() == EFI_UNSUPPORTED);
  Rate.HighHz = C.ClockHz = 48000000;
  C.BlockAddressed = FALSE;
  assert(Pilot() == EFI_UNSUPPORTED && !M.Preparations && !M.Pio);
  C.BlockAddressed = TRUE;
  assert(Pilot() == EFI_SUCCESS && C.Counts.RxVerified && M.Pio == 1 && M.Starts == 1);
  assert(Pilot() == EFI_UNSUPPORTED);
  assert(OppoMsdcRead(&C, 7, 8, Output) == EFI_SUCCESS && M.Pio == 2 && M.Starts == 1);
  assert(OppoMsdcRead(&C, 3, 128, Output + 1) == EFI_SUCCESS && M.Starts == 2);
  for (UINT32 I = 0; I < 65536; ++I) assert(Output[I + 1] == Pattern(3, I));
  Output[0] = 0x93;
  assert(OppoMsdcRead(&C, 2048, 2048, Output + 1) == EFI_SUCCESS);
  for (UINT32 I = 0; I < 2 * FULL; ++I) assert(Output[I + 1] == Pattern(2048, I));
  assert(Output[0] == 0x93 && Output[2 * FULL + 1] == 0x93);
  assert(M.Starts == 4 && M.Stops == 4 && M.Copies == 4 && M.Invalidates == 4 && M.Restores == 4);
  assert(C.Counts.RxStarted == 4 && C.Counts.RxDone == 4 && C.Counts.RxGuards == 4);
  assert(C.Counts.RxBlocks == 2180 && C.Counts.LongReads == 2 && C.Counts.Largest == 1024);
  assert(C.Counts.RxWaitTicks && C.Counts.RxCopyTicks && C.Counts.RxStep == 7);
  assert(OppoMsdcRead(&C, 0, 128, Area + 12) == EFI_INVALID_PARAMETER && M.Starts == 4);
  assert(OppoMsdcRead(&C, 0, 8, Area) == EFI_INVALID_PARAMETER && M.Pio == 2);
  assert(OppoMsdcRead(&C, 0, 2048, (VOID *)((UINTN)Area - FULL)) == EFI_INVALID_PARAMETER);
  assert(OppoMsdcRead(&C, 0, 2048, (VOID *)(MAX_UINTN - FULL)) == EFI_INVALID_PARAMETER);
  assert(M.Starts == 4 && C.Ready);
  for (enum Fault F = Busy; F < FaultEnd; ++F) {
    Prepare(F);
    EFI_STATUS Status = Pilot();
    assert(EFI_ERROR(Status) && !C.Counts.RxVerified);
    assert(M.Starts == M.Stops && M.Starts <= 1);
    assert(!M.Copies || F == Different);
    if (F == Busy || F == Stuck || F == StuckBase) {
      assert(C.Counts.RxHeld && !C.Ready && !C.Stream);
      if (F == Stuck) assert(M.Active && !M.Restores && M.Last == 18);
    } else {
      assert(!M.Active && !M.Pending && M.Addr == OLD_BASE && M.Control == OLD_CTRL &&
             M.Length == OLD_SIZE && M.Cfg == OLD_CFG);
    }
    if (F < Missing) assert(M.Starts == 0);
    if (F == Missing || F == Expired || F == DatBusy) assert(Status == EFI_TIMEOUT);
    if (F == Crc || F == LateCrc || F == CmdCrc || F == StopCrc) assert(Status == EFI_CRC_ERROR);
    if (F == Before || F == After || F == Different) assert(Status == EFI_COMPROMISED_DATA);
  }
  for (enum Fault F = Missing; F < Different; ++F) {
    Prepare(Good);
    assert(Pilot() == EFI_SUCCESS);
    M.Fault = F;
    assert(EFI_ERROR(OppoMsdcRead(&C, 16, 1024, Output)));
    assert(M.Copies == 1 && !C.Ready && !C.Stream);
    for (UINT32 I = 0; I < FULL; ++I) assert(Output[I] == 0x93);
    assert(OppoMsdcRead(&C, 0, 8, Output) == EFI_NOT_READY);
  }
  assert(!munmap(Area, ARENA));
  printf("RX model passed pilot, unaligned output, split, 4 KiB PIO, %d pilot faults and %d payload faults.\n",
         FaultEnd - 1, Different - Missing);
  return 0;
}
