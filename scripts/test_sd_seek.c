/* SPDX-License-Identifier: BSD-2-Clause */
/* Compare EDK2's real cluster walk with a mathematical FAT chain.
 * Counts only. Timings here would not describe the physical board. */
#include "Fat.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SLOTS (1U << 18)
#define FILE_BYTES 333251549U
STATIC UINT32 Table[SLOTS + 2];
STATIC UINTN Visits, Fault, Step;

UINT64 EFIAPI LShiftU64 (UINT64 Value, UINTN Count) { return Value << Count; }

EFI_STATUS FatDiskIo (FAT_VOLUME *Volume, IO_MODE Mode, UINT64 Offset,
                      UINTN Size, VOID *Buffer, FAT_TASK *Task)
{
  assert(Mode == ReadFat && !Task && Offset >= Volume->FatPos && Size == 4);
  UINTN Entry = (Offset - Volume->FatPos) / Size;
  assert(Entry >= 2 && Entry < ARRAY_SIZE(Table));
  Visits++;
  if (Entry == Fault) {
    Volume->DiskError = TRUE;
    return EFI_DEVICE_ERROR;
  }
  memcpy(Buffer, &Table[Entry], Size);
  return EFI_SUCCESS;
}

STATIC UINTN Link (UINTN N)
{
  return 2U + ((N * Step) % SLOTS);
}

STATIC UINT32 Next (UINT32 *X)
{
  *X ^= *X << 13; *X ^= *X >> 17; *X ^= *X << 5;
  return *X;
}

STATIC VOID Check (FAT_OFILE *F, UINTN Position, UINTN Bytes)
{
  UINTN Size = F->Volume->ClusterSize;
  assert(Position + Bytes <= F->FileSize);
  while (Bytes) {
    UINTN Head = Position / Size;
    UINTN Offset = Position % Size;
    assert(FatOFilePosition(F,Position,Bytes)==EFI_SUCCESS);
    assert(F->FileCurrentCluster == Link(Head) && F->Position == Head * Size);
    assert(F->PosDisk == F->Volume->FirstClusterPos + (Link(Head)-2)*Size + Offset);
    UINTN Got = MIN(F->PosRem,Bytes);
    assert(Got == (Step==1 ? Bytes : MIN(Size-Offset,Bytes)));
    Position += Got;
    Bytes -= Got;
  }
}

STATIC UINTN Exercise (UINTN Exp, UINTN Stride)
{
  EFI_BLOCK_IO_MEDIA Media = {.MediaId=8, .MediaPresent=TRUE, .ReadOnly=TRUE, .BlockSize=512};
  EFI_BLOCK_IO_PROTOCOL IO = {.Media=&Media};
  FAT_VOLUME V = {.Valid=TRUE, .BlockIo=&IO, .ReadOnly=TRUE, .MediaId=8, .FatType=Fat32,
    .MaxCluster=SLOTS, .ClusterSize=1U<<Exp, .ClusterAlignment=(UINT8)Exp,
    .FatEntrySize=4, .FirstClusterPos=32U<<20, .FatPos=4096};
  FAT_OFILE F = {.Volume=&V, .FileSize=FILE_BYTES, .FileCluster=2, .FileCurrentCluster=2};
  Step=Stride;
  UINTN Clusters = (F.FileSize + V.ClusterSize - 1) / V.ClusterSize;
  assert(Clusters <= SLOTS && (Step&1));
  for(UINTN I=0; I<Clusters; I++) Table[Link(I)]=I+1==Clusters ? 0x0fffffff : Link(I+1);

  UINT32 State=0x22056779U, Offset[512];
  for(UINT32 I=0; I<512; I++) Offset[I]=(80U<<20)+I*(256U<<10)+(Next(&State)%64U)*4096;
  for(UINT32 I=511; I; I--) {
    UINTN J=Next(&State)%(I+1);
    UINT32 Hold=Offset[I]; Offset[I]=Offset[J]; Offset[J]=Hold;
  }
  Visits=0;
  for(UINTN I=0; I<512; I++) Check(&F,Offset[I],4096);
  UINTN Random = Visits;
  printf("cluster=%zu step=%zu: %zu FAT entries\n",(size_t)V.ClusterSize,(size_t)Step,(size_t)Random);
  Check(&F,FILE_BYTES-1,1);
  Check(&F,0,65536);
  Check(&F,V.ClusterSize-1,65536);
  Check(&F,FILE_BYTES-1048576,1048576);
  Check(&F,12345,131073);

#ifdef INDEX_TEST
  static const UINTN Counts[] = {366548, 183274, 91763, 45998, 23125, 11691};
  assert(F.SdLast && Random == Counts[Exp-11] + (Exp==11 && Step!=1 ? 507 : 0));
  assert(sizeof(F.SdIndex)==1024);
  Media.MediaId++;
  Check(&F,0,4096);
  assert(!F.SdLast);
  Media.MediaId--;
  Check(&F,64U<<20,4096);
  assert(F.SdLast && F.SdMedia==8);
  F.Dirty=TRUE;
  Check(&F,0,4096);
  assert(!F.SdLast);
  F.Dirty=FALSE;
  V.ReadOnly=FALSE;
  Check(&F,64U<<20,4096);
  assert(!F.SdLast);
  V.ReadOnly=TRUE;
  F.ODir=(FAT_ODIR *)(VOID*)&V;
  Check(&F,32U<<20,4096);
  assert(!F.SdLast);
  F.ODir=NULL;
  // Cover stale indices, disallowed volumes and invalid checkpoints.
  Check(&F,0,4096);
  Check(&F,208U<<20,4096);
  assert(F.SdLast>1);
  F.SdIndex[1]=1;
  Check(&F,2U<<20,4096);
  assert(F.SdLast==0);
  Check(&F,0,4096);
  Check(&F,200U<<20,4096);
  assert(F.SdLast>1);
  Media.ReadOnly=FALSE;
  Check(&F,0,4096);
  assert(!F.SdLast);
  Media.ReadOnly=TRUE;
  F.FileSize=MAX_UINT32;
  Check(&F,100U<<20,4096);
  assert(F.SdLast==6);
  F.FileSize=FILE_BYTES;
  Check(&F,4U<<20,4096);
  assert(F.SdLast==2);
#else
  static const UINTN Counts[] = {21888110, 10944055, 5472214, 2736290, 1368334, 684355};
  assert(Random == Counts[Exp-11] + (Exp==11 && Step!=1 ? 260 : 0));
#endif
  // Restart each damaged-chain check with a new file instance.
  F=(FAT_OFILE){.Volume=&V,.FileSize=FILE_BYTES,.FileCluster=2,.FileCurrentCluster=2};
  Fault=Link(37);
  assert(FatOFilePosition(&F,V.ClusterSize*39,4096)==EFI_VOLUME_CORRUPTED);
  assert(V.DiskError);
  Fault=0;
  V.DiskError=FALSE;
  for(UINTN I=0; I<3; I++) {
    Table[Link(37)]=((UINT32[]){0,0x0ffffff7,0x0fffffff})[I];
    F=(FAT_OFILE){.Volume=&V,.FileSize=FILE_BYTES,.FileCluster=2,.FileCurrentCluster=2};
    assert(FatOFilePosition(&F,V.ClusterSize*39,4096)==EFI_VOLUME_CORRUPTED);
  }
  return Random;
}

int main (void)
{
  for(UINTN E=11; E<=16; E+=1) {
    UINTN Contiguous=Exercise(E,1);
    UINTN Fragmented=Exercise(E,97);
    assert(Contiguous && Fragmented);
  }
  return 0;
}
