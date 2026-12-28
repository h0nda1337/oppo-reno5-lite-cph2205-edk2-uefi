// SPDX-License-Identifier: BSD-2-Clause
// A single function issues SD commands. Its only command is CMD17.
// Inputs are storage LBAs, never register offsets or DMA addresses.
static ULONG regRead(CONTROLLER *c, ULONG offset)
{
  return StorPortReadRegisterUlong(c, (PULONG)(c->Regs + offset / 4));
}
static void regWrite(CONTROLLER *c, ULONG offset, ULONG value)
{
  StorPortWriteRegisterUlong(c, (PULONG)(c->Regs + offset / 4), value);
}
static BOOLEAN checkHandoff(CONTROLLER *c)
{
  DIAG.Cfg = regRead(c, 0);
  DIAG.Sdc = regRead(c, 0x30);
  return (DIAG.Cfg & 0x7fff8f) == 0x18b && ((DIAG.Sdc >> 16) & 3) == 1 && !regRead(c, 0x10) &&
         !(regRead(c, 0x98) & 7) && !(regRead(c, 0x9c) & 1) && !(regRead(c, 0x3c) & 3) &&
         !(regRead(c, 0x14) & 255);
}
static BOOLEAN readSector(CONTROLLER *c, ULONG sector, UCHAR *data)
{
  ULONG event = 0, offset = 0, ready = 0;
  if (sector >= MAXSD || c->Halt || c->Stopped || !data)
    return FALSE;
  if (InterlockedExchange(&c->Recheck, 0) && !checkHandoff(c))
    goto fault;
  // The boot disk never reprograms clocks, pins or DMA. Refuse to issue
  // the next command if the controller has left the checked PIO mode.
  if ((regRead(c, 0) & 0x7fff8f) != 0x18b || regRead(c, 0x10))
    goto fault;
  DIAG.LastSector = sector;
  ++DIAG.CardReads;
  for (ULONG n = 0; n < 100000; ++n) {
    if (!(regRead(c, 0x3c) & 3)) {
      ready = 1;
      break;
    }
    StorPortStallExecution(1);
  }
  if (!ready)
    goto fault;
  regWrite(c, 0x14, 0x80000000UL);
  ready = 0;
  for (ULONG n = 0; n < 10000; ++n) {
    if (!(regRead(c, 0x14) & 0x80000000UL)) {
      ready = 1;
      break;
    }
    StorPortStallExecution(1);
  }
  if (!ready)
    goto fault;
  regWrite(c, 0x0c, 0xd000);
  regWrite(c, 0x50, 1);
  regWrite(c, 0x0c, 0x700);
  regWrite(c, 0x38, sector);
  regWrite(c, 0x34, 17U | (1U << 7) | (1U << 11) | (512U << 16));
  for (ULONG n = 0; n < 100000; ++n) {
    event = regRead(c, 0x0c) & 0x700;
    if (event)
      break;
    StorPortStallExecution(1);
  }
  regWrite(c, 0x0c, event);
  if (event != 0x100)
    goto fault;
  DIAG.Response = regRead(c, 0x40);
  if (DIAG.Response & 0xfff98008U)
    goto fault;
  for (ULONG poll = 0; poll < 100000; ++poll) {
    event = regRead(c, 0x0c) & 0xd000;
    if (event & 0xc000)
      goto fault;
    ULONG avail = regRead(c, 0x14) & 0xff;
    if (avail > 128 || avail > 512 - offset)
      goto fault;
    for (ULONG i = 0; i < avail / 4; i++) {
      ULONG word = regRead(c, 0x1c);
      CopyMem(data + offset, &word, 4);
      offset += 4;
    }
    if (offset == 512 && (event & 0x1000)) {
      event = regRead(c, 0x0c) & 0xd000;
      regWrite(c, 0x0c, 0xd000);
      if (event != 0x1000)
        goto fault;
      return TRUE;
    }
    if (avail < 4)
      StorPortStallExecution(1);
  }
fault:
  DIAG.Interrupt = event;
  ++DIAG.Errors;
  c->Halt = 1;
  return FALSE;
}
