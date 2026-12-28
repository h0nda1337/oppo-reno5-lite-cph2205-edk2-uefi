// SPDX-License-Identifier: BSD-2-Clause
// The desktop lab exposes only a virtual disk stored in the SD lab directory.
// Keep the physical medium read-only. All indexes die with Boot Services.
#ifndef OPPO_WINDOWS_DISK_H
#define OPPO_WINDOWS_DISK_H
#include <Uefi.h>
#include <Protocol/BlockIo.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>

#define W11_PAGE           65536U
#define W11_SECTORS        (W11_PAGE / 512U)
#define W11_PAGES          (66U * 16384U)
#define W11_PART           16384U
#define W11_MAX_PARTS      28U
#define W11_FIRST_NTFS     559104U
#define W11_SLOTS          128U
#define W11_TABLE_BYTES    (W11_PAGES * 8U)
#define W11_INDEX_BYTES    (64U + W11_TABLE_BYTES)

typedef struct {
  UINT32 Ordinal;
  UINT32 Crc;
} W11_ROW;

typedef struct {
  UINT8   Magic[8];
  UINT32  Version;
  UINT32  Sector;
  UINT32  Page;
  UINT32  Pages;
  UINT32  PerPart;
  UINT32  Stored;
  UINT32  Check;
  UINT8   Padding[28];
  W11_ROW Rows[W11_PAGES];
} W11_INDEX;

STATIC_ASSERT (sizeof (W11_INDEX) == W11_INDEX_BYTES, "Unexpected W11 index layout");

typedef EFI_STATUS (EFIAPI *W11_CRC) (VOID *Data, UINTN Size, UINT32 *Crc);

typedef struct {
  EFI_BLOCK_IO_PROTOCOL   *Card;
  EFI_BLOCK_IO_MEDIA      *Source;
  UINT32                  MediaId;
  UINT32                  Spc;
  UINT32                  DataLba;
  UINT32                  Clusters;
  UINT32                  *Fat;
  UINT8                   *Directory;
  W11_INDEX               *Index;
  UINT32                  *Lbas;
  UINT8                   *Cache;
  UINT32                  Tags[W11_SLOTS];
  W11_CRC                 Crc;
  UINT64                  Reads;
  UINT64                  Misses;
  UINT64                  Ntfs;
  UINT64                  Writes;
  BOOLEAN                 Busy;
  BOOLEAN                 Fault;
  BOOLEAN                 Closed;
} W11_DISK;

EFI_STATUS W11Prepare (W11_DISK *Disk, EFI_BLOCK_IO_PROTOCOL *Card, W11_INDEX *Index, W11_CRC Crc);
EFI_STATUS W11Read (W11_DISK *Disk, EFI_LBA Lba, UINTN Bytes, VOID *Buffer);
VOID W11Free (W11_DISK *Disk);
#endif
