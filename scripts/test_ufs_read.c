/* SPDX-License-Identifier: BSD-2-Clause */
#include <Library/OppoUfsReadLib.h>
#include <Library/BaseMemoryLib.h>
#include <IndustryStandard/UfsHci.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static _Alignas(4096) UINT8 Common[12288];
static UINT32 Hce, Doorbell, Writes;
static BOOLEAN Timeout, CorruptTag, BadList, ShortList;
static UINT8 LastOp;

VOID *EFIAPI ZeroMem (VOID *P, UINTN N) { return memset (P, 0, N); }
VOID *EFIAPI CopyMem (VOID *Dst, CONST VOID *Src, UINTN N) { return memcpy (Dst, Src, N); }
VOID EFIAPI MemoryFence (VOID) { }
static VOID Delay (UINTN Us) { assert (Us == 1000); }

static EFI_STATUS ReadReg (VOID *Context, UINT32 Reg, UINT32 *Value)
{
  (void)Context;
  switch (Reg) {
  case UFS_HC_ENABLE_OFFSET: *Value = Hce; break;
  case UFS_HC_STATUS_OFFSET: *Value = UFS_HC_HCS_UCRDY | BIT0 | BIT1; break;
  case UFS_HC_IS_OFFSET: *Value = UFS_HC_IS_UCCS; break;
  case UFS_HC_UTRLDBR_OFFSET: *Value = Doorbell; break;
  default: *Value = 0; break;
  }
  return EFI_SUCCESS;
}

static EFI_STATUS WriteReg (VOID *Context, UINT32 Reg, UINT32 Value)
{
  (void)Context;
  Writes++;
  if (Reg == UFS_HC_ENABLE_OFFSET) Hce = Value;
  if (Reg != UFS_HC_UTRLDBR_OFFSET) return EFI_SUCCESS;
  Doorbell = Timeout ? Value : 0;
  UINT8 *Cmd = Common + 4096, *Rsp = Cmd + 128, *Data = Common + 8192;
  ((UTP_TRD *)Common)->Ocs = 0;
  Rsp[0] = 0x21;
  Rsp[3] = CorruptTag ? (UINT8)(Cmd[3]+1) : Cmd[3];
  LastOp = Cmd[16];
  switch (LastOp) {
  case 0xa0: // Ordinary LUs 0 and 3. Reply has a legitimate underflow.
    assert (Cmd[2] == 0x81 && Cmd[18] == 0);
    Rsp[1] = BIT5;
    Rsp[15] = ShortList ? 64 : 48;
    Data[3] = 16;
    Data[17] = BadList ? 0 : 3;
    break;
  case 0x9e: // READ CAPACITY(16), 4 blocks of 512 bytes.
    assert (Cmd[2] == 3 && Cmd[17] == 0x10);
    Data[7] = 3;
    Data[10] = 2;
    break;
  case 0x88:
    assert (Cmd[2] == 3 && Cmd[29] == 1);
    memset (Data, Cmd[25], 512);
    break;
  default: assert (0 && "unexpected CDB");
  }
  return EFI_SUCCESS;
}

int main (void)
{
  OPPO_UFS_HOST Host = {.Read32=ReadReg, .Write32=WriteReg, .DelayUs=Delay, .Common=Common};
  OPPO_UFS_LU Lu;
  UINT8 Mask = 0xee, Buffer[1024] = {0};
  Hce = 1;
  assert (OppoUfsStart (&Host) == EFI_ACCESS_DENIED && Writes == 0);
  Hce = 0;
  Host.Bus = 0x100000000ULL;
  assert (OppoUfsStart (&Host) == EFI_UNSUPPORTED && Writes == 0);
  Host.Bus = MAX_UINT64 - 4095;
  assert (OppoUfsStart (&Host) == EFI_INVALID_PARAMETER && Writes == 0);
  Host.Bus = 0x200000;
  assert (OppoUfsStart (&Host) == EFI_SUCCESS);
  assert (OppoUfsStart (&Host) == EFI_ALREADY_STARTED);
  assert (OppoUfsListLus (&Host, &Mask) == EFI_SUCCESS && Mask == 9);
  BadList = TRUE;
  assert (OppoUfsListLus (&Host, &Mask) == EFI_COMPROMISED_DATA && Mask == 9);
  BadList = FALSE;
  ShortList = TRUE;
  assert (OppoUfsListLus (&Host, &Mask) == EFI_DEVICE_ERROR && Mask == 9);
  ShortList = FALSE;
  CorruptTag = TRUE;
  assert (OppoUfsOpenLu (&Host, 3, &Lu) == EFI_DEVICE_ERROR);
  CorruptTag = FALSE;
  assert (OppoUfsOpenLu (&Host, 3, &Lu) == EFI_SUCCESS && Lu.Media.LastBlock == 3);
  EFI_BLOCK_IO_PROTOCOL *B = &Lu.Block;
  assert (B->ReadBlocks (B, 1, 2, sizeof Buffer, Buffer) == EFI_SUCCESS);
  assert (Buffer[0] == 2 && Buffer[511] == 2 && Buffer[512] == 3 && LastOp == 0x88);
  UINT32 Before = Writes;
  assert (B->ReadBlocks (B, 1, 0, 0, NULL) == EFI_SUCCESS);
  assert (B->ReadBlocks (B, 2, 0, 512, Buffer) == EFI_MEDIA_CHANGED);
  assert (B->ReadBlocks (B, 1, 3, sizeof Buffer, Buffer) == EFI_INVALID_PARAMETER);
  assert (B->ReadBlocks (B, 1, 4, 512, Buffer) == EFI_INVALID_PARAMETER);
  assert (B->ReadBlocks (B, 1, 0, 513, Buffer) == EFI_BAD_BUFFER_SIZE);
  assert (B->WriteBlocks (B, 1, 0, sizeof Buffer, Buffer) == EFI_WRITE_PROTECTED);
  assert (OppoUfsOpenLu (&Host, 0xc4, &Lu) == EFI_INVALID_PARAMETER && Writes == Before);
  Timeout = TRUE;
  assert (B->ReadBlocks (B, 1, 0, 512, Buffer) == EFI_TIMEOUT && !Host.Ready && Host.Owned);
  Before = Writes;
  assert (B->ReadBlocks (B, 1, 0, 512, Buffer) == EFI_NOT_READY && Writes == Before);
  assert (OppoUfsStop (&Host) == EFI_SUCCESS && !Host.Owned && Hce == 0);
  puts ("UFS mock: exclusive queue, DMA width, LU discovery, bounds, write protection and timeout passed.");
  return 0;
}
