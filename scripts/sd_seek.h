/* SPDX-License-Identifier: BSD-2-Clause */
/* Sparse checkpoints for the SD read-only FAT32 build. An open file owns
 * its index. Only store links reached by the normal walk under FatFsLock.
 * Never infer a physical cluster from a neighbouring cluster number. */
#ifndef OPPO_RO_SEEK_H
#define OPPO_RO_SEEK_H

STATIC BOOLEAN SdValidCluster (CONST FAT_VOLUME *Volume, UINTN Cluster)
{
  return Cluster >= FAT_MIN_CLUSTER && Cluster < 0x0ffffff0U &&
         Cluster - FAT_MIN_CLUSTER < Volume->MaxCluster;
}

STATIC UINTN SdResume (FAT_OFILE *File, UINTN Position, UINTN *Start, UINTN *Cluster)
{
  STATIC CONST volatile CHAR8 Profile[] = "OPPO_RO_FAT_SEEK_V1";
  FAT_VOLUME *V = File->Volume;
  if (Profile[0] != 'O' || !V->Valid || V->DiskError || !V->ReadOnly ||
      V->FatType != Fat32 || !V->BlockIo || !V->BlockIo->Media ||
      !V->BlockIo->Media->MediaPresent || !V->BlockIo->Media->ReadOnly ||
      V->BlockIo->Media->BlockSize != 512 || V->BlockIo->Media->MediaId != V->MediaId ||
      V->ClusterAlignment < 9 || V->ClusterAlignment > 16 ||
      V->ClusterSize != (1U << V->ClusterAlignment) || File->ODir || File->Dirty ||
      File->IsFixedRootDir || File->Error || !SdValidCluster (V, File->FileCluster) ||
      File->FileSize > MAX_UINT32 || Position >= File->FileSize) {
    File->SdLast = 0;
    return 0;
  }
  // Index one entry every power-of-two number of clusters. The shift is
  // between 9 and 24 inclusive, even for a 4 GiB - 1 byte file.
  UINTN Shift = V->ClusterAlignment;
  while (((File->FileSize - 1) >> Shift) >= ARRAY_SIZE (File->SdIndex)) Shift++;
  if (File->SdFirst != File->FileCluster || File->SdBytes != File->FileSize ||
      File->SdMedia != V->MediaId || File->SdLast >= ARRAY_SIZE (File->SdIndex)) {
    File->SdFirst = (UINT32)File->FileCluster;
    File->SdBytes = (UINT32)File->FileSize;
    File->SdMedia = V->MediaId;
    File->SdLast = 0;
  }
  UINTN Slot = MIN (Position >> Shift, File->SdLast);
  if (Slot && (Slot << Shift) > *Start) {
    if (!SdValidCluster (V, File->SdIndex[Slot])) {
      File->SdLast = 0;
      return 0;
    }
    *Start = Slot << Shift;
    *Cluster = File->SdIndex[Slot];
  }
  return Shift;
}

STATIC VOID SdRemember (FAT_OFILE *File, UINTN Shift, UINTN Start, UINTN Cluster)
{
  if (!Shift || Start != ((UINTN)(File->SdLast + 1) << Shift)) return;
  UINTN Slot = Start >> Shift;
  if (Slot < ARRAY_SIZE (File->SdIndex) && !File->Volume->DiskError &&
      SdValidCluster (File->Volume, Cluster)) {
    File->SdIndex[Slot] = (UINT32)Cluster;
    File->SdLast = (UINT32)Slot;
  }
}
#endif
