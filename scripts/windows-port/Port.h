// SPDX-License-Identifier: BSD-2-Clause
// Storage format compatibility with the project's own EFI reader.
// No UEFI code or services are called after ExitBootServices.
#ifndef OPPO_PORT_ABI_H
#define OPPO_PORT_ABI_H
#define OPPO_WINDOWS_LAB 1
#define OPPO_WINDOWS_PORT_LAB 1
#define STATIC static
#define STATIC_ASSERT _Static_assert
#define EFIAPI
#define MAX_UINT32 0xffffffffU
typedef SIZE_T UINTN;
typedef char CHAR8;
typedef UINT64 EFI_LBA;
typedef ULONG EFI_STATUS;
enum {
  EFI_SUCCESS = 0,
  EFI_INVALID_PARAMETER = 1,
  EFI_DEVICE_ERROR = 2,
  EFI_NOT_READY = 3,
  EFI_MEDIA_CHANGED = 4,
  EFI_BAD_BUFFER_SIZE = 5,
  EFI_COMPROMISED_DATA = 6,
  EFI_UNSUPPORTED = 7,
  EFI_NOT_FOUND = 8,
  EFI_CRC_ERROR = 9,
  EFI_OUT_OF_RESOURCES = 10
};
typedef struct {
  UINT32 MediaId, BlockSize, IoAlign;
  BOOLEAN MediaPresent, ReadOnly;
  EFI_LBA LastBlock;
} EFI_BLOCK_IO_MEDIA;
typedef struct _EFI_BLOCK_IO_PROTOCOL EFI_BLOCK_IO_PROTOCOL;
struct _EFI_BLOCK_IO_PROTOCOL {
  EFI_BLOCK_IO_MEDIA *Media;
  EFI_STATUS (*ReadBlocks)(EFI_BLOCK_IO_PROTOCOL *, UINT32, EFI_LBA, UINTN, VOID *);
  PVOID Context;
};
#define CompareMem(x, y, n) (RtlCompareMemory((x), (y), (n)) != (n))
#define CopyMem RtlCopyMemory
#define ZeroMem RtlZeroMemory
#define OPPO_WDK_STORAGE 1
#include "WindowsDisk.h"
#define MAX_TRANSFER (128U * 1024U)
#define SECTORS_TOTAL (W11_PAGES * W11_SECTORS)
#define MAXSD 60456960U
#define RAM_LIMIT_MIB 1024U
#ifdef OPPO_OFFLINE_PREP
#define SECTORS_PER_FRAME 7U
// An isolated PC preparation run can retain its new disk sectors across
// Windows Setup's reboot. The release configuration does not emit records.
typedef struct {
  char Signature[32];
  UINT32 First, Present, Number, Format, Hash[7], Writes;
  UINT8 Reserved[432];
} RECORD;
STATIC_ASSERT(sizeof(RECORD) == 512, "PC preparation sector log");
#else
#define SECTORS_PER_FRAME 8U
#endif
#define FRAME_BYTES 4096U
#define SECTORS_PER_BUCKET (256U * SECTORS_PER_FRAME)
#define REGIONS ((SECTORS_TOTAL + SECTORS_PER_BUCKET - 1U) / SECTORS_PER_BUCKET)
#define OELAB_TAG 0x374c454fU

// Each entry holds 256 frames. Dirty data is allocated in 4 KiB units.
// Each bit denotes a whole 512-byte sector. Clean sectors always read the base.
typedef struct {
  UCHAR *Pages[256];
  UCHAR Present[256];
} BUCKET;
typedef struct {
  volatile ULONG *Regs;
  EFI_BLOCK_IO_MEDIA Media;
  EFI_BLOCK_IO_PROTOCOL Card;
  W11_DISK Disk;
  W11_INDEX *Index;
  ULONG Start;
  BUCKET **Overlay;
  ULONG Pages;
  PVOID Worker[2];
  UCHAR *Transfer;
  PSCSI_REQUEST_BLOCK Current, Pending[128];
  ULONG Head, Count;
  ULONG Turn;
  volatile LONG Active;
  volatile LONG Halt, Stopped, Recheck;
  BOOLEAN Ready;
} CONTROLLER;

static PVOID allocMem(CONTROLLER *c, SIZE_T bytes)
{
  PVOID p = NULL;
  if (bytes && bytes <= (32U << 20) &&
      StorPortAllocatePool(c, (ULONG)bytes, OELAB_TAG, &p) == STOR_STATUS_SUCCESS)
    return p;
  return NULL;
}
static void release(CONTROLLER *c, PVOID p)
{
  if (p)
    StorPortFreePool(c, p);
}
#define AllocatePool(bytes) allocMem(D->Card->Context, (bytes))
#define FreePool(p) release(D->Card->Context, (p))
#include "WindowsDisk.c"
#undef AllocatePool
#undef FreePool

static UINT32 polynomial[256];
static void crcInit(void)
{
  for (UINT32 i = 0; i < 256; i++) {
    UINT32 u = i;
    for (UINT32 j = 0; j < 8; j++)
      u = (u >> 1) ^ ((0U - (u & 1U)) & 0xedb88320U);
    polynomial[i] = u;
  }
}
static EFI_STATUS crc(VOID *data, UINTN length, UINT32 *out)
{
  UCHAR *bytes = data;
  UINT32 v = ~0U;
  for (UINTN i = 0; i < length; i++)
    v = polynomial[(v ^ bytes[i]) & 255] ^ (v >> 8);
  *out = ~v;
  return EFI_SUCCESS;
}
#endif
