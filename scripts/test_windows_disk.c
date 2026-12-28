/* SPDX-License-Identifier: BSD-2-Clause */
/* Host tests. The three inputs are regular files opened read-only. */
#define _XOPEN_SOURCE 700
#define _FILE_OFFSET_BITS 64
#include "WindowsDisk.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

STATIC INTN Limit = -1;
VOID *EFIAPI AllocatePool (UINTN Bytes)
{
  if (Limit == 0) return NULL;
  if (Limit > 0) --Limit;
  return malloc (Bytes);
}
VOID EFIAPI FreePool (VOID *Buffer) { free (Buffer); }
VOID *EFIAPI ZeroMem (VOID *Out, UINTN Size) { return memset (Out, 0, Size); }
VOID *EFIAPI CopyMem (VOID *Out, CONST VOID *In, UINTN Size) { return memmove (Out, In, Size); }
INTN EFIAPI CompareMem (CONST VOID *A, CONST VOID *B, UINTN Size) { return memcmp (A, B, Size); }

STATIC EFI_STATUS EFIAPI Check (VOID *Buffer, UINTN Size, UINT32 *Crc)
{
  *Crc = crc32 (0, Buffer, Size);
  return EFI_SUCCESS;
}

STATIC int CardFd, RawFd;
STATIC UINT32 FatPos, BadCluster, BadValue, ReadCount;
STATIC BOOLEAN Flip, IoFail, InvalidBoot;
STATIC EFI_BLOCK_IO_MEDIA Media;
STATIC W11_DISK Disk;
STATIC W11_INDEX Index;
#ifdef OPPO_WINDOWS_PORT_LAB
STATIC W11_INDEX Base, Original;
STATIC EFI_STATUS Prepare (W11_DISK *D, EFI_BLOCK_IO_PROTOCOL *Io, W11_INDEX *M, W11_CRC Crc)
{
  return W11PreparePair (D, Io, &Base, M, Crc);
}
#else
#define Prepare W11Prepare
#endif
STATIC CONST UINT64 Blocks = W11_PAGES * W11_SECTORS;

STATIC EFI_STATUS EFIAPI Read (EFI_BLOCK_IO_PROTOCOL *Io, UINT32 Id, EFI_LBA Lba, UINTN Size, VOID *Out)
{
  assert (Io->Media == &Media && Id == Media.MediaId && Size && Size % 512 == 0);
  assert (Lba <= Media.LastBlock && Size <= (1 + Media.LastBlock - Lba) * 512);
  ++ReadCount;
  if (IoFail) return EFI_DEVICE_ERROR;
  assert (pread (CardFd, Out, Size, (Lba + 2048) * 512) == (ssize_t)Size);
  if (Flip) ((UINT8 *)Out)[Size / 2] ^= 128;
  if (!Lba) {
    if (InvalidBoot) ((UINT8 *)Out)[13] = 7;
    FatPos = ((UINT8 *)Out)[14] + ((UINT8 *)Out)[15] * 256U;
  }
  if (BadCluster && Lba >= FatPos) {
    UINTN At = (Lba - FatPos) * 128;
    if (At <= BadCluster && BadCluster - At < Size / 4)
      ((UINT32 *)Out)[BadCluster - At] = BadValue;
  }
  return EFI_SUCCESS;
}

STATIC int Open (CONST char *Path, UINT64 Expected)
{
  struct stat St;
  int Fd = open (Path, O_RDONLY | O_NOFOLLOW);
  assert (Fd >= 0 && fstat (Fd, &St) == 0 && S_ISREG (St.st_mode) && (UINT64)St.st_size == Expected);
  return Fd;
}

STATIC UINT8 Out[9 * W11_PAGE + 2], Reference[9 * W11_PAGE];

STATIC VOID Compare (UINT64 Lba, UINTN Size)
{
  assert (Size && Size <= sizeof (Reference));
  Out[0] = 91;
  Out[Size + 1] = 73;
  assert (W11Read (&Disk, Lba, Size, Out + 1) == EFI_SUCCESS);
  assert (Out[0] == 91 && Out[Size + 1] == 73);
  assert (pread (RawFd, Reference, Size, Lba * 512) == (ssize_t)Size);
  assert (!memcmp (Out + 1, Reference, Size));
}

int main (int Argc, char **Argv)
{
#ifdef OPPO_WINDOWS_PORT_LAB
  assert (Argc == 5 || Argc == 6);
  int Parent = Open (Argv[3], W11_INDEX_BYTES);
  assert (pread (Parent, &Base, sizeof (Base), 0) == sizeof (Base));
  close (Parent);
  Argv[3] = Argv[4];
  Argv[4] = Argv[5];
  --Argc;
#endif
  assert (Argc == 4 || (Argc == 5 && !strcmp (Argv[4], "--all")));
  CardFd = Open (Argv[1], 60456960ULL * 512);
  RawFd = Open (Argv[2], Blocks * 512);
  int Fd = Open (Argv[3], W11_INDEX_BYTES);
  assert (pread (Fd, &Index, sizeof (Index), 0) == sizeof (Index));
  close (Fd);
  Media.MediaPresent = Media.ReadOnly = Media.LogicalPartition = TRUE;
  Media.LastBlock = 60456960 - 2048 - 1;
  Media.BlockSize = 512;
  Media.MediaId = 46;
  EFI_BLOCK_IO_PROTOCOL Io = { .Media = &Media, .ReadBlocks = Read };
#ifdef OPPO_WINDOWS_PORT_LAB
  Original = Index;
  assert (W11PreparePair (&Disk, &Io, NULL, &Index, Check) == EFI_INVALID_PARAMETER);
  assert (W11PreparePair (&Disk, &Io, &Base, &Base, Check) == EFI_INVALID_PARAMETER);
  Base.Rows[1].Crc ^= 1;
  assert (Prepare (&Disk, &Io, &Index, Check) == EFI_CRC_ERROR);
  Base.Rows[1].Crc ^= 1;
  for (UINTN I = 0; I < sizeof (Index.Padding); ++I) {
    Index.Padding[I] ^= 1;
    assert (Prepare (&Disk, &Io, &Index, Check) == (I >= 8 && I < 12 ? EFI_CRC_ERROR : EFI_COMPROMISED_DATA));
    Index.Padding[I] ^= 1;
  }
  Index.Stored = W11_PART * W11_MAX_PARTS;
  UINT32 Repair;
  assert (!Check (&Index, 44, &Repair));
  memcpy (Index.Padding + 8, &Repair, 4);
  assert (Prepare (&Disk, &Io, &Index, Check) == EFI_COMPROMISED_DATA);
  Index = Original;
#endif
  assert (Prepare (&Disk, &Io, &Index, Check) == EFI_SUCCESS);
#ifdef OPPO_WINDOWS_PORT_LAB
  assert (Index.Stored == Base.Stored + Original.Stored);
  for (UINTN I = 0; I < W11_PAGES; ++I) {
    W11_ROW Expected = Original.Rows[I];
    if (Expected.Ordinal) Expected.Ordinal += Base.Stored;
    else Expected = Base.Rows[I];
    assert (!memcmp (&Expected, &Index.Rows[I], sizeof (Expected)));
  }
#endif
  assert (Disk.Lbas && !Disk.Fat && !Disk.Directory && !Disk.Closed && !Disk.Fault);
  UINT32 First = (Disk.Lbas[0] - Disk.DataLba) / Disk.Spc + 2;
  Compare (0, 512);
  UINT32 Before = ReadCount;
  Compare (1, 512);
  assert (ReadCount == Before);
  Compare (W11_FIRST_NTFS - 1, 4096);
  Compare (W11_FIRST_NTFS + 127, 393 * 512);
  Compare (134217728 + 127, 393 * 512);
  Compare (Blocks - 128, W11_PAGE);
  Compare (Blocks - 1, 512);
  for (UINTN I = 1; I < 66; ++I) Compare ((I << 21) - 16, 17 * 512);
  for (UINTN I = 0; I < W11_PAGES; ++I) {
    UINT32 Position = Index.Rows[I].Ordinal;
    if (Position && (Argc == 5 || !(Position % W11_PART) || Position % W11_PART == 1))
      Compare (I * W11_SECTORS, W11_PAGE);
  }
  UINT32 Seed = 46;
  for (UINTN I = 0; I < 600; ++I) {
    Seed = Seed * 1664525U + 1013904223U;
    Compare (Seed % (Blocks - 1024), ((Seed >> 17) % 1024 + 1) * 512);
  }
  printf ("Verified %u packed pages, %llu requests, %llu cache misses\n", Index.Stored,
          (unsigned long long)Disk.Reads, (unsigned long long)Disk.Misses);
  assert (W11Read (&Disk, 0, 1, Out) == EFI_BAD_BUFFER_SIZE);
  assert (W11Read (&Disk, 0, 0, NULL) == EFI_SUCCESS);
  assert (W11Read (&Disk, 0, 512, NULL) == EFI_INVALID_PARAMETER);
  assert (W11Read (&Disk, MAX_UINT64, 512, Out) == EFI_INVALID_PARAMETER);
  assert (W11Read (&Disk, Blocks - 1, 1024, Out) == EFI_INVALID_PARAMETER);
  Disk.Closed = TRUE;
  assert (W11Read (&Disk, 0, 512, Out) == EFI_DEVICE_ERROR);
  Disk.Closed = FALSE;
  Disk.Busy = TRUE;
  assert (W11Read (&Disk, 0, 512, Out) == EFI_NOT_READY);
  Disk.Busy = FALSE;
  Media.MediaId++;
  assert (W11Read (&Disk, 0, 512, Out) == EFI_MEDIA_CHANGED);
  Media.MediaId--;
  Media.ReadOnly = FALSE;
  assert (W11Read (&Disk, 0, 512, Out) == EFI_MEDIA_CHANGED);
  Media.ReadOnly = TRUE;
  memset (Disk.Tags, 0, sizeof (Disk.Tags));
  Flip = TRUE;
  assert (W11Read (&Disk, 0, 512, Out) == EFI_CRC_ERROR);
  Flip = FALSE;
  assert (Disk.Fault && W11Read (&Disk, 1, 512, Out) == EFI_DEVICE_ERROR);
  W11Free (&Disk);

#ifdef OPPO_WINDOWS_PORT_LAB
  Index = Original;
#endif
  InvalidBoot = TRUE;
  assert (Prepare (&Disk, &Io, &Index, Check) == EFI_UNSUPPORTED);
  InvalidBoot = FALSE;
  IoFail = TRUE;
  assert (Prepare (&Disk, &Io, &Index, Check) == EFI_DEVICE_ERROR);
  IoFail = FALSE;
  for (INTN I = 0; I < 4; ++I) {
    Limit = I;
    assert (Prepare (&Disk, &Io, &Index, Check) == EFI_OUT_OF_RESOURCES);
  }
  Limit = -1;
  BadCluster = First;
  UINT32 Bad[] = {0, 1, First, 0x0ffffff7, 0x0fffffff};
  for (UINTN I = 0; I < sizeof (Bad) / sizeof (Bad[0]); ++I) {
    BadValue = Bad[I];
    assert (Prepare (&Disk, &Io, &Index, Check) == EFI_COMPROMISED_DATA);
  }
  BadCluster = 0;
  Index.Check ^= 1;
  assert (Prepare (&Disk, &Io, &Index, Check) == EFI_CRC_ERROR);
  Index.Rows[0].Ordinal = 2;
  assert (!Check (Index.Rows, W11_TABLE_BYTES, &Index.Check));
#ifdef OPPO_WINDOWS_PORT_LAB
  assert (!Check (&Index, 44, &Repair));
  memcpy (Index.Padding + 8, &Repair, 4);
#endif
  assert (Prepare (&Disk, &Io, &Index, Check) == EFI_COMPROMISED_DATA);
  assert (!Disk.Card && !Disk.Fat && !Disk.Cache && !Disk.Lbas);
  close (RawFd);
  close (CardFd);
  puts ("Read limits, media state, allocation, FAT chains and corrupted pages rejected");
  return 0;
}
