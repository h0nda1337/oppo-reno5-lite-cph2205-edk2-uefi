// SPDX-License-Identifier: BSD-2-Clause
#ifdef OPPO_WINDOWS_LAB
#include "WindowsDisk.h"

// Resolve file clusters just once. A BlockIo callback must not enter the
// same FAT driver again while it is reading the nested system partition.
STATIC UINT32 Word (CONST UINT8 *B)
{
  return B[0] | ((UINT32)B[1] << 8);
}

STATIC UINT32 Dword (CONST UINT8 *B)
{
  return Word (B) | (Word (B + 2) << 16);
}

STATIC EFI_STATUS SourceState (W11_DISK *D)
{
  if (D->Closed || D->Fault) return EFI_DEVICE_ERROR;
  if (D->Card->Media != D->Source || !D->Source->MediaPresent ||
      D->Source->MediaId != D->MediaId || !D->Source->ReadOnly ||
      D->Source->BlockSize != 512 || D->Source->IoAlign > 1 ||
      D->Source->LastBlock > MAX_UINT32) return EFI_MEDIA_CHANGED;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS CardRead (W11_DISK *D, UINT32 Sector, UINT32 Count, VOID *Buffer)
{
  EFI_STATUS Status = SourceState (D);
  if (Status != EFI_SUCCESS) return Status;
  if (!Count || Sector > D->Source->LastBlock ||
      Count - 1U > D->Source->LastBlock - Sector) return EFI_COMPROMISED_DATA;
  return D->Card->ReadBlocks (D->Card, D->MediaId, Sector, (UINTN)Count * 512U, Buffer);
}

STATIC EFI_STATUS VerifyIndex (W11_INDEX *M, W11_CRC Crc, W11_INDEX *Base)
{
  UINT32 Actual, Used = 0;
  UINTN Skip = 0;
  if (Base) {
    if (CompareMem (M->Magic, "W11SD047", 8) || M->Version != 2 ||
        Dword (M->Padding) != Base->Stored || Dword (M->Padding + 4) != Base->Check)
      return EFI_COMPROMISED_DATA;
    if (Crc (M, 44, &Actual) != EFI_SUCCESS || Actual != Dword (M->Padding + 8))
      return EFI_CRC_ERROR;
    Skip = 12;
  } else if (CompareMem (M->Magic, "W11SD046", 8) || M->Version != 1) {
    return EFI_COMPROMISED_DATA;
  }
  if (M->Sector != 512 ||
      M->Page != W11_PAGE || M->Pages != W11_PAGES || M->PerPart != W11_PART ||
      M->Stored < 256 || M->Stored > W11_PART * W11_MAX_PARTS - (Base ? Base->Stored : 0))
    return EFI_COMPROMISED_DATA;
  for (UINTN I = Skip; I < sizeof (M->Padding); ++I)
    if (M->Padding[I]) return EFI_COMPROMISED_DATA;
  if (Crc (M->Rows, W11_TABLE_BYTES, &Actual) != EFI_SUCCESS || Actual != M->Check)
    return EFI_CRC_ERROR;
  for (UINTN I = 0; I < W11_PAGES; ++I) {
    if (!M->Rows[I].Ordinal) {
      if (I < 256 || M->Rows[I].Crc) return EFI_COMPROMISED_DATA;
    } else if (M->Rows[I].Ordinal != ++Used || Used > M->Stored) {
      return EFI_COMPROMISED_DATA;
    }
  }
  return Used == M->Stored ? EFI_SUCCESS : EFI_COMPROMISED_DATA;
}

STATIC BOOLEAN ValidCluster (W11_DISK *D, UINT32 Cluster)
{
  return Cluster >= 2 && Cluster - 2 < D->Clusters;
}

STATIC UINT32 StartLba (W11_DISK *D, UINT32 Cluster)
{
  return D->DataLba + (Cluster - 2) * D->Spc;
}

STATIC EFI_STATUS ReadFat (W11_DISK *D, UINT32 *First)
{
  UINT8 B[512];
  EFI_STATUS Status = CardRead (D, 0, 1, B);
  if (Status != EFI_SUCCESS) return Status;
  D->Spc = B[13];
  UINT32 Reserved = Word (B + 14), Fats = B[16], Size = Dword (B + 36);
  UINT32 Total = Dword (B + 32);
  // Require FAT32 with mirroring, a bounded in-memory table and 4..64 KiB clusters.
  if (Word (B + 510) != 0xaa55 || Word (B + 11) != 512 ||
      D->Spc < 8 || D->Spc > W11_SECTORS || (D->Spc & (D->Spc - 1)) ||
      !Reserved || !Fats || Fats > 2 || !Size || Size > 65536 ||
      Word (B + 17) || Word (B + 19) || Word (B + 22) ||
      (Word (B + 40) & 0x80) || Word (B + 42) ||
      !Total || Total - 1U > D->Source->LastBlock)
    return EFI_UNSUPPORTED;
  D->DataLba = Reserved + Fats * Size;
  if (D->DataLba >= Total) return EFI_COMPROMISED_DATA;
  D->Clusters = (Total - D->DataLba) / D->Spc;
  *First = Dword (B + 44);
  if (D->Clusters < 65525 || D->Clusters + 2 > Size * 128 || !ValidCluster (D, *First))
    return EFI_COMPROMISED_DATA;
  D->Fat = AllocatePool (Size * 512);
  D->Directory = AllocatePool (W11_PAGE);
  if (!D->Fat || !D->Directory) return EFI_OUT_OF_RESOURCES;
  for (UINT32 I = 0; I < Size; I += 1024) {
    UINT32 N = Size - I < 1024 ? Size - I : 1024;
    Status = CardRead (D, Reserved + I, N, D->Fat + I * 128);
    if (Status != EFI_SUCCESS) return Status;
  }
  for (UINTN I = 2; I < D->Clusters + 2; ++I) D->Fat[I] &= 0x0fffffffU;
  return EFI_SUCCESS;
}

// A directory scan is bounded even when a corrupt chain contains a cycle.
// Match short names only, including the exact size of each packed file.
STATIC EFI_STATUS FindEntry (W11_DISK *D, UINT32 Parent, CONST CHAR8 *Name, UINT32 FileBytes, UINT32 *Start)
{
  for (UINTN I = 0; I < 256; ++I) {
    if (!ValidCluster (D, Parent)) return EFI_COMPROMISED_DATA;
    EFI_STATUS Status = CardRead (D, StartLba (D, Parent), D->Spc, D->Directory);
    if (Status != EFI_SUCCESS) return Status;
    for (UINT32 J = 0; J < D->Spc * 512; J += 32) {
      UINT8 *E = D->Directory + J;
      if (!E[0]) return EFI_NOT_FOUND;
      if (E[0] == 0xe5 || (E[11] & 8) || CompareMem (E, Name, 11)) continue;
      *Start = Word (E + 26) | (Word (E + 20) << 16);
      if (!ValidCluster (D, *Start) || ((E[11] & 16) != (FileBytes ? 0 : 16)) ||
          Dword (E + 28) != FileBytes) return EFI_COMPROMISED_DATA;
      return EFI_SUCCESS;
    }
    Parent = D->Fat[Parent];
    if (Parent >= 0x0ffffff8U && Parent <= 0x0fffffffU) return EFI_NOT_FOUND;
  }
  return EFI_COMPROMISED_DATA;
}

// FAT chains map only the packed files. Never accept a shared cluster, an
// early terminator or a chain that extends beyond the declared file size.
STATIC EFI_STATUS MapFiles (W11_DISK *D, UINT32 Parent, CONST CHAR8 *Path, UINT32 Total, UINT32 Offset)
{
  UINT32 Directory;
  EFI_STATUS Status = FindEntry (D, Parent, Path, 0, &Directory);
  if (Status != EFI_SUCCESS) return Status;
  UINT32 PerPage = W11_SECTORS / D->Spc;
  Offset *= PerPage;
  UINT32 End = Offset + Total * PerPage;
  for (UINT32 Part = 0; Total; ++Part) {
    CHAR8 Name[] = "PART00  BIN";
    Name[4] += (CHAR8)(Part / 10);
    Name[5] += (CHAR8)(Part % 10);
    UINT32 Pages = Total > W11_PART ? W11_PART : Total;
    UINT32 Cluster;
    Status = FindEntry (D, Directory, Name, Pages * W11_PAGE, &Cluster);
    if (Status != EFI_SUCCESS) return Status;
    for (UINT32 I = 0; I < Pages * PerPage; ++I) {
      if (!ValidCluster (D, Cluster)) return EFI_COMPROMISED_DATA;
      UINT32 Next = D->Fat[Cluster];
      if (Next & 0x80000000U) return EFI_COMPROMISED_DATA;
      D->Lbas[Offset++] = StartLba (D, Cluster);
      D->Fat[Cluster] = Next | 0x80000000U;
      Cluster = Next;
    }
    if (Cluster < 0x0ffffff8U || Cluster > 0x0fffffffU) return EFI_COMPROMISED_DATA;
    Total -= Pages;
  }
  return Offset == End ? EFI_SUCCESS : EFI_COMPROMISED_DATA;
}

#ifdef W11_SLICED_READS
#include "WindowsBlocks.h"
#endif

// Map both sets against a single FAT, including the shared-cluster check.
// A missing patch must never silently start the unmodified installation.
STATIC EFI_STATUS MapParts (W11_DISK *D, W11_INDEX *Base)
{
  UINT32 Directory;
  EFI_STATUS Status = ReadFat (D, &Directory);
  if (Status == EFI_SUCCESS) Status = FindEntry (D, Directory, "EFI        ", 0, &Directory);
  if (Status == EFI_SUCCESS) Status = FindEntry (D, Directory, "OPPO       ", 0, &Directory);
  if (Status != EFI_SUCCESS) return Status;
  UINT32 Offset = Base ? Base->Stored : 0;
  UINT32 Total = Offset + D->Index->Stored;
  D->Lbas = AllocatePool ((UINTN)Total * (W11_SECTORS / D->Spc) * sizeof (UINT32));
  if (!D->Lbas) return EFI_OUT_OF_RESOURCES;
  if (Base) {
    Status = MapFiles (D, Directory, "W11LAB46   ", Offset, 0);
    if (Status != EFI_SUCCESS) return Status;
  }
  Status = MapFiles (D, Directory, Base ? W11_UPDATE_FAT : "W11LAB46   ", D->Index->Stored, Offset);
#ifdef W11_SLICED_READS
  if (Status == EFI_SUCCESS) Status = ReadChecks (D, Directory, Total);
#endif
  return Status;
}

VOID W11Free (W11_DISK *D)
{
  if (D->Fat) FreePool (D->Fat);
  if (D->Directory) FreePool (D->Directory);
  if (D->Lbas) FreePool (D->Lbas);
  if (D->Cache) FreePool (D->Cache);
#ifdef W11_SLICED_READS
  if (D->Checks) FreePool (D->Checks);
#endif
  ZeroMem (D, sizeof (*D));
}

// Index belongs to the caller and must outlive the disk.
#ifdef OPPO_WINDOWS_PORT_LAB
EFI_STATUS W11PreparePair (W11_DISK *D, EFI_BLOCK_IO_PROTOCOL *Card, W11_INDEX *Base,
                           W11_INDEX *Index, W11_CRC Crc)
{
  if (!Base || Base == Index) return EFI_INVALID_PARAMETER;
#else
EFI_STATUS W11Prepare (W11_DISK *D, EFI_BLOCK_IO_PROTOCOL *Card, W11_INDEX *Index, W11_CRC Crc)
{
  W11_INDEX *Base = NULL;
#endif
  if (!D || !Card || !Card->Media || !Card->ReadBlocks || !Index || !Crc)
    return EFI_INVALID_PARAMETER;
  ZeroMem (D, sizeof (*D));
  EFI_STATUS Status = Base ? VerifyIndex (Base, Crc, NULL) : EFI_SUCCESS;
  if (Status == EFI_SUCCESS) Status = VerifyIndex (Index, Crc, Base);
  if (Status != EFI_SUCCESS) return Status;
  D->Card = Card;
  D->Source = Card->Media;
  D->MediaId = D->Source->MediaId;
  D->Index = Index;
  D->Crc = Crc;
  Status = MapParts (D, Base);
  if (Status == EFI_SUCCESS) {
    FreePool (D->Fat);
    D->Fat = NULL;
    FreePool (D->Directory);
    D->Directory = NULL;
    D->Cache = AllocatePool (W11_UNIT * W11_SLOTS);
    if (!D->Cache) Status = EFI_OUT_OF_RESOURCES;
  }
  if (Status == EFI_SUCCESS && Base) {
    // Reuse the caller's private patch buffer only after all checks pass.
    // A stored page (even an all-zero page) overrides its parent. An
    // absent entry inherits either a real page or the parent's hole.
    for (UINTN I = 0; I < W11_PAGES; ++I) {
      if (Index->Rows[I].Ordinal) Index->Rows[I].Ordinal += Base->Stored;
      else Index->Rows[I] = Base->Rows[I];
    }
    Index->Stored += Base->Stored;
  }
  if (Status != EFI_SUCCESS) W11Free (D);
  return Status;
}

// Read only into a private slot. Never cache a partial page or pass on
// incorrectly addressed data. CRC checks guard against media errors.
#ifndef W11_SLICED_READS
STATIC EFI_STATUS LoadPage (W11_DISK *D, W11_ROW Row, UINT32 Slot)
{
  UINT32 PerPage = W11_SECTORS / D->Spc;
  UINT32 *Lba = D->Lbas + (Row.Ordinal - 1) * PerPage;
  UINT8 *Data = D->Cache + W11_PAGE * Slot;
  D->Tags[Slot] = 0;
  ++D->Misses;
  for (UINT32 I = 0; I < PerPage;) {
    UINT32 J = I + 1;
    while (J < PerPage && Lba[J] == Lba[J - 1] + D->Spc) ++J;
    EFI_STATUS Status = CardRead (D, Lba[I], (J - I) * D->Spc, Data + I * D->Spc * 512);
    if (Status != EFI_SUCCESS) return Status;
    I = J;
  }
  UINT32 Crc;
  if (D->Crc (Data, W11_PAGE, &Crc) != EFI_SUCCESS || Crc != Row.Crc) return EFI_CRC_ERROR;
  D->Tags[Slot] = Row.Ordinal;
  return EFI_SUCCESS;
}
#endif

EFI_STATUS W11Read (W11_DISK *D, EFI_LBA Lba, UINTN Bytes, VOID *Buffer)
{
  CONST UINT64 Blocks = W11_PAGES * W11_SECTORS;
  if (!D || !D->Card || !D->Cache || (!Buffer && Bytes)) return EFI_INVALID_PARAMETER;
  if (D->Busy) return EFI_NOT_READY;
  if (Bytes & 511) return EFI_BAD_BUFFER_SIZE;
  if (Bytes && (Lba >= Blocks || Bytes / 512 > Blocks - Lba)) return EFI_INVALID_PARAMETER;
  EFI_STATUS Status = SourceState (D);
  if (Status != EFI_SUCCESS || !Bytes) return Status;
  D->Busy = TRUE;
  ++D->Reads;
  if (Lba >= W11_FIRST_NTFS && Lba < Blocks - 2048) ++D->Ntfs;
  UINT8 *Out = Buffer;
  while (Bytes) {
    UINT32 Page = (UINT32)(Lba / W11_SECTORS);
    UINT32 Offset = (UINT32)(Lba % W11_SECTORS) * 512;
#ifdef W11_SLICED_READS
    UINT32 Part = Offset / W11_UNIT;
    Offset %= W11_UNIT;
#endif
    UINTN Size = W11_UNIT - Offset;
    if (Size > Bytes) Size = Bytes;
    W11_ROW Row = D->Index->Rows[Page];
    if (!Row.Ordinal) {
      ZeroMem (Out, Size);
    } else {
      if (Row.Ordinal > D->Index->Stored) { Status = EFI_COMPROMISED_DATA; break; }
#ifdef W11_SLICED_READS
      UINT32 Tag = (Row.Ordinal - 1U) * W11_UNITS + Part + 1U;
      UINT32 Slot = Tag % W11_SLOTS;
      if (D->Tags[Slot] != Tag) {
        Status = LoadSlice (D, Row, Part, Slot, Tag);
#else
      UINT32 Slot = Row.Ordinal % W11_SLOTS;
      if (D->Tags[Slot] != Row.Ordinal) {
        Status = LoadPage (D, Row, Slot);
#endif
        if (Status != EFI_SUCCESS) break;
      }
      CopyMem (Out, D->Cache + W11_UNIT * Slot + Offset, Size);
    }
    Out += Size;
    Bytes -= Size;
    Lba += Size / 512;
  }
  D->Busy = FALSE;
  if (Status != EFI_SUCCESS) D->Fault = TRUE;
  return Status;
}
#endif
