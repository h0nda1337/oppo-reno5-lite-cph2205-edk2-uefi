/* SPDX-License-Identifier: BSD-2-Clause */
#include <Library/OppoUfsReadLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <IndustryStandard/UfsHci.h>
#include <IndustryStandard/Scsi.h>

#define COMMAND_OFFSET 4096U
#define RESPONSE_OFFSET 128U
#define PRD_OFFSET 256U
#define DATA_OFFSET 8192U
#define DMA_BYTES (DATA_OFFSET + 4096U)
#define DME_LINK_STARTUP 0x16U

static EFI_STATUS WaitBits (OPPO_UFS_HOST *H, UINT32 Reg, UINT32 Mask, UINT32 Expected)
{
  for (UINTN I = 0; I < 1000; I++) {
    UINT32 Value;
    EFI_STATUS S = H->Read32 (H->Context, Reg, &Value);
    if (EFI_ERROR (S)) return S;
    if ((Value & Mask) == Expected) return EFI_SUCCESS;
    H->DelayUs (1000);
  }
  return EFI_TIMEOUT;
}

EFI_STATUS OppoUfsStart (OPPO_UFS_HOST *H)
{
  UINT32 Enabled, Cap;
  if (!H || !H->Common || !H->Read32 || !H->Write32 || !H->DelayUs ||
      ((UINTN)H->Common & 4095) || (H->Bus & 4095) ||
      H->Bus > MAX_UINT64 - (DMA_BYTES - 1)) return EFI_INVALID_PARAMETER;
  if (H->Owned) return EFI_ALREADY_STARTED;
  EFI_STATUS S = H->Read32 (H->Context, UFS_HC_ENABLE_OFFSET, &Enabled);
  if (EFI_ERROR (S)) return S;
  if (Enabled != 0) return EFI_ACCESS_DENIED;
  S = H->Read32 (H->Context, UFS_HC_CAP_OFFSET, &Cap);
  if (EFI_ERROR (S)) return S;
  if (!(Cap & UFS_HC_CAP_64ADDR) && H->Bus + DMA_BYTES - 1 > MAX_UINT32) return EFI_UNSUPPORTED;
  ZeroMem (H->Common, DMA_BYTES);
  H->Owned = TRUE;
  H->Ready = FALSE;
  H->Tag = 0;
#define WRITE_REG(Reg, Value) do { S = H->Write32 (H->Context, (Reg), (Value)); if (EFI_ERROR (S)) return S; } while (0)
  WRITE_REG (UFS_HC_ENABLE_OFFSET, 1);
  S = WaitBits (H, UFS_HC_STATUS_OFFSET, UFS_HC_HCS_UCRDY, UFS_HC_HCS_UCRDY);
  if (EFI_ERROR (S)) return S;
  WRITE_REG (UFS_HC_IS_OFFSET, UFS_HC_IS_UCCS);
  WRITE_REG (UFS_HC_UCMD_ARG1_OFFSET, 0);
  WRITE_REG (UFS_HC_UCMD_ARG2_OFFSET, 0);
  WRITE_REG (UFS_HC_UCMD_ARG3_OFFSET, 0);
  WRITE_REG (UFS_HC_UIC_CMD_OFFSET, DME_LINK_STARTUP);
  S = WaitBits (H, UFS_HC_IS_OFFSET, UFS_HC_IS_UCCS, UFS_HC_IS_UCCS);
  if (EFI_ERROR (S)) return S;
  S = WaitBits (H, UFS_HC_UCMD_ARG2_OFFSET, 0xff, 0);
  if (EFI_ERROR (S)) return S;
  S = WaitBits (H, UFS_HC_STATUS_OFFSET, BIT0 | BIT1, BIT0 | BIT1);
  if (EFI_ERROR (S)) return S;
  WRITE_REG (UFS_HC_UTRLBA_OFFSET, (UINT32)H->Bus);
  WRITE_REG (UFS_HC_UTRLBAU_OFFSET, (UINT32)(H->Bus >> 32));
  WRITE_REG (UFS_HC_UTRLRSR_OFFSET, 1);
#undef WRITE_REG
  H->Ready = TRUE;
  return EFI_SUCCESS;
}

EFI_STATUS OppoUfsStop (OPPO_UFS_HOST *H)
{
  if (!H || !H->Owned) return EFI_NOT_STARTED;
  H->Ready = FALSE;
  EFI_STATUS S = H->Write32 (H->Context, UFS_HC_ENABLE_OFFSET, 0);
  if (!EFI_ERROR (S)) S = WaitBits (H, UFS_HC_ENABLE_OFFSET, 1, 0);
  if (!EFI_ERROR (S)) H->Owned = FALSE;
  return S;
}

static VOID PutBe (UINT8 *Dst, UINT64 Value, UINTN Width)
{
  while (Width) { Dst[--Width] = (UINT8)Value; Value >>= 8; }
}

static UINT64 GetBe (CONST UINT8 *Src, UINTN Width)
{
  UINT64 Value = 0;
  for (UINTN I = 0; I < Width; I++) Value = (Value << 8) | Src[I];
  return Value;
}

typedef enum { ReadBlock, ReadCapacity, ReportLuns } UFS_READ_COMMAND;

#define REPORT_LUN 0x81U
#define REPORT_BYTES (8U + 8U * 8U)

// The command surface is closed. No arbitrary CDB, data-out, query writes,
// provisioning or well-known LU passthrough is exposed.
static EFI_STATUS Receive (OPPO_UFS_HOST *H, UINT8 Lun, UFS_READ_COMMAND Operation,
                           EFI_LBA Lba, UINT32 Bytes)
{
  if (!H->Ready) return EFI_NOT_READY;
  if ((Operation == ReportLuns ? Lun != REPORT_LUN : Lun > 7) ||
      Bytes == 0 || Bytes > 4096) return EFI_INVALID_PARAMETER;
  UTP_TRD *Trd = (VOID *)H->Common;
  UINT8 *Command = H->Common + COMMAND_OFFSET;
  UINT8 *Response = Command + RESPONSE_OFFSET;
  UTP_TR_PRD *Prd = (VOID *)(Command + PRD_OFFSET);
  UINT64 CmdBus = H->Bus + COMMAND_OFFSET, DataBus = H->Bus + DATA_OFFSET;
  ZeroMem (Trd, sizeof (*Trd));
  ZeroMem (Command, PRD_OFFSET + sizeof (*Prd));
  ZeroMem (H->Common + DATA_OFFSET, Bytes);
  Trd->Ct = UFS_STORAGE_COMMAND_TYPE;
  Trd->Dd = UfsDataIn;
  Trd->Int = 1;
  Trd->Ocs = UFS_HC_TRD_OCS_INIT_VALUE;
  Trd->UcdBa = (UINT32)CmdBus >> 7;
  Trd->UcdBaU = (UINT32)(CmdBus >> 32);
  Trd->RuO = RESPONSE_OFFSET / 4;
  Trd->RuL = sizeof (UTP_RESPONSE_UPIU) / 4;
  Trd->PrdtO = PRD_OFFSET / 4;
  Trd->PrdtL = 1;
  Prd->DbAddr = (UINT32)DataBus >> 2;
  Prd->DbAddrU = (UINT32)(DataBus >> 32);
  Prd->DbCount = Bytes - 1;
  Command[0] = 1; // COMMAND UPIU
  Command[1] = BIT6;
  Command[2] = Lun;
  Command[3] = ++H->Tag;
  PutBe (Command + 12, Bytes, 4);
  UINT8 *Cdb = Command + 16;
  if (Operation == ReportLuns) {
    Cdb[0] = 0xa0; // REPORT LUNS, SELECT REPORT 0 (ordinary LUs only).
    PutBe (Cdb + 6, Bytes, 4);
  } else if (Operation == ReadCapacity) {
    Cdb[0] = EFI_SCSI_OP_READ_CAPACITY16;
    Cdb[1] = 0x10; // READ CAPACITY(16) service action
    PutBe (Cdb + 10, Bytes, 4);
  } else {
    Cdb[0] = EFI_SCSI_OP_READ16;
    PutBe (Cdb + 2, Lba, 8);
    PutBe (Cdb + 10, 1, 4);
  }
  MemoryFence ();
  EFI_STATUS S = H->Write32 (H->Context, UFS_HC_UTRLDBR_OFFSET, 1);
  if (!EFI_ERROR (S)) S = WaitBits (H, UFS_HC_UTRLDBR_OFFSET, 1, 0);
  if (EFI_ERROR (S)) {
    H->Ready = FALSE; // Queue may still own the common buffer.
    return S;
  }
  MemoryFence ();
  if (Trd->Ocs != 0 || Response[0] != 0x21 || Response[3] != H->Tag)
    return EFI_DEVICE_ERROR;
  if (Response[7] == 2 && Response[6] <= 1 && GetBe (Response + 10, 2) >= 16 && GetBe (Response + 32, 2) >= 14 &&
      (Response[34] & 0x7f) == 0x70) {
    if ((Response[36] & 15) == 6) return EFI_MEDIA_CHANGED;
    if ((Response[36] & 15) == 5 && Response[46] == 0x25) return EFI_NOT_FOUND;
  }
  UINT64 Residual = GetBe (Response + 12, 4);
  if (Response[6] || Response[7] || (Response[1] & BIT6)) return EFI_DEVICE_ERROR;
  if (Operation == ReportLuns) {
    if (Bytes < 8 || Residual > Bytes - 8 || (!!(Response[1] & BIT5) != (Residual != 0)) ||
        GetBe (H->Common + DATA_OFFSET, 4) > Bytes - 8 - Residual) return EFI_DEVICE_ERROR;
  } else if (Residual || (Response[1] & BIT5)) return EFI_DEVICE_ERROR;
  return EFI_SUCCESS;
}

EFI_STATUS OppoUfsListLus (OPPO_UFS_HOST *H, UINT8 *Mask)
{
  if (!H || !Mask) return EFI_INVALID_PARAMETER;
  EFI_STATUS S = Receive (H, REPORT_LUN, ReportLuns, 0, REPORT_BYTES);
  if (S == EFI_MEDIA_CHANGED) S = Receive (H, REPORT_LUN, ReportLuns, 0, REPORT_BYTES);
  if (EFI_ERROR (S)) return S;
  CONST UINT8 *List = H->Common + DATA_OFFSET;
  UINTN Length = (UINTN)GetBe (List, 4);
  if (Length % 8 || Length > REPORT_BYTES - 8) return EFI_COMPROMISED_DATA;
  UINT8 Found = 0;
  for (UINTN I = 8; I < 8 + Length; I += 8) {
    UINT8 Lun = List[I + 1];
    if (List[I] || Lun >= 8 || GetBe (List + I + 2, 6) || (Found & (1U << Lun)))
      return EFI_COMPROMISED_DATA;
    Found |= (UINT8)(1U << Lun);
  }
  *Mask = Found;
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI Read (EFI_BLOCK_IO_PROTOCOL *Block, UINT32 Id, EFI_LBA Lba,
                               UINTN Bytes, VOID *Buffer)
{
  OPPO_UFS_LU *Unit = (VOID *)Block;
  if (!Unit || !Unit->Host) return EFI_INVALID_PARAMETER;
  if (Id != Unit->Media.MediaId) return EFI_MEDIA_CHANGED;
  if (!Bytes) return EFI_SUCCESS;
  UINT32 Size = Unit->Media.BlockSize;
  if (!Buffer || Lba > Unit->Media.LastBlock) return EFI_INVALID_PARAMETER;
  if (Bytes % Size) return EFI_BAD_BUFFER_SIZE;
  if (Bytes / Size - 1 > Unit->Media.LastBlock - Lba) return EFI_INVALID_PARAMETER;
  UINT8 *Out = Buffer;
  while (Bytes) {
    EFI_STATUS S = Receive (Unit->Host, Unit->Lun, ReadBlock, Lba, Size);
    if (EFI_ERROR (S)) return S;
    CopyMem (Out, Unit->Host->Common + DATA_OFFSET, Size);
    Out += Size; Bytes -= Size; Lba++;
  }
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI Write (EFI_BLOCK_IO_PROTOCOL *Block, UINT32 Id, EFI_LBA Lba,
                                UINTN Bytes, VOID *Buffer)
{
  (VOID)Block; (VOID)Id; (VOID)Lba; (VOID)Bytes; (VOID)Buffer;
  return EFI_WRITE_PROTECTED;
}

static EFI_STATUS EFIAPI Reset (EFI_BLOCK_IO_PROTOCOL *Block, BOOLEAN Extended)
{
  (VOID)Block; (VOID)Extended;
  return EFI_UNSUPPORTED;
}

static EFI_STATUS EFIAPI Flush (EFI_BLOCK_IO_PROTOCOL *Block)
{
  (VOID)Block;
  return EFI_SUCCESS;
}

EFI_STATUS OppoUfsOpenLu (OPPO_UFS_HOST *H, UINT8 Lun, OPPO_UFS_LU *Unit)
{
  if (!H || !Unit || Lun > 7) return EFI_INVALID_PARAMETER;
  EFI_STATUS S = Receive (H, Lun, ReadCapacity, 0, 32);
  if (S == EFI_MEDIA_CHANGED) S = Receive (H, Lun, ReadCapacity, 0, 32);
  if (EFI_ERROR (S)) return S;
  UINT8 *Capacity = H->Common + DATA_OFFSET;
  UINT64 Size = GetBe (Capacity + 8, 4);
  if (Size < 512 || Size > 4096 || (Size & (Size - 1))) return EFI_UNSUPPORTED;
  ZeroMem (Unit, sizeof (*Unit));
  Unit->Host = H;
  Unit->Lun = Lun;
  Unit->Media.MediaId = 1;
  Unit->Media.MediaPresent = TRUE;
  Unit->Media.ReadOnly = TRUE;
  Unit->Media.BlockSize = (UINT32)Size;
  Unit->Media.LastBlock = GetBe (Capacity, 8);
  Unit->Block = (EFI_BLOCK_IO_PROTOCOL){EFI_BLOCK_IO_PROTOCOL_REVISION, &Unit->Media,
                                        Reset, Read, Write, Flush};
  return EFI_SUCCESS;
}
