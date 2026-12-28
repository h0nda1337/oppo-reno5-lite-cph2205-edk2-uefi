// SPDX-License-Identifier: BSD-2-Clause
// The desktop lab exposes only a virtual disk stored in the SD lab directory.
// Keep the physical medium read-only. Each consumer builds its own verified map.
#ifndef OPPO_WINDOWS_DISK_H
#define OPPO_WINDOWS_DISK_H
#ifndef OPPO_WDK_STORAGE
#include <Uefi.h>
#include <Protocol/BlockIo.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#endif

#define W11_PAGE           65536U
#define W11_SECTORS        (W11_PAGE / 512U)
#define W11_PAGES          (66U * 16384U)
#define W11_PART           16384U
#define W11_MAX_PARTS      28U
#define W11_FIRST_NTFS     559104U
#ifdef OPPO_WINDOWS_TOUCH_LAB
#define W11_UPDATE_FAT     "W11LAB48   "
#else
#define W11_UPDATE_FAT     "W11LAB47   "
#endif

#if defined (OPPO_WINDOWS_TOUCH_LAB) && defined (OPPO_WDK_STORAGE)
#define W11_SLICED_READS   1
#define W11_UNIT           4096U
#else
#define W11_UNIT           W11_PAGE
#endif
#define W11_UNITS          (W11_PAGE / W11_UNIT)
#define W11_SLOTS          (128U * W11_UNITS)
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
#ifdef W11_SLICED_READS
  UINT32                  *Checks;
  UINT32                  Advance[4][256];
#endif
  W11_CRC                 Crc;
  UINT64                  Reads;
  UINT64                  Misses;
  UINT64                  Ntfs;
  UINT64                  Writes;
  BOOLEAN                 Busy;
  BOOLEAN                 Fault;
  BOOLEAN                 Closed;
} W11_DISK;

#ifdef OPPO_WINDOWS_PORT_LAB
// Base may be released on return. On success Index becomes the private
// in-memory map and must be kept alive until W11Free.
EFI_STATUS W11PreparePair (W11_DISK *Disk, EFI_BLOCK_IO_PROTOCOL *Card, W11_INDEX *Base,
                           W11_INDEX *Index, W11_CRC Crc);
#else
EFI_STATUS W11Prepare (W11_DISK *Disk, EFI_BLOCK_IO_PROTOCOL *Card, W11_INDEX *Index, W11_CRC Crc);
#endif
EFI_STATUS W11Read (W11_DISK *Disk, EFI_LBA Lba, UINTN Bytes, VOID *Buffer);
VOID W11Free (W11_DISK *Disk);
#endif
