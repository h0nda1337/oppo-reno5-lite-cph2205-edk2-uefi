/* SPDX-License-Identifier: BSD-2-Clause */
/* SD-only filesystem discovery and hostile PE prefixes, without real media. */
#include <PiDxe.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
STATIC BOOLEAN mBootEnabled, mLinuxRam, mLinuxTail;
#define _PCD_GET_MODE_BOOL_PcdNativeLinuxRamLab mLinuxRam
#define _PCD_GET_MODE_BOOL_PcdNativeLinuxTailLab mLinuxTail
#define _PCD_GET_MODE_BOOL_PcdNativeSdBootLab mBootEnabled
#define _PCD_GET_MODE_BOOL_PcdNativeSdFastReadLab FALSE
#include "../OppoReno5LitePkg/Drivers/OppoBdsDxe/SdRead.c"
STATIC EFI_LOADED_IMAGE_PROTOCOL mLoaded;
EFI_GUID gEfiLoadedImageProtocolGuid;
EFI_GUID gOppoSdStatusProtocolGuid, gOppoSdDeviceGuid;
EFI_GUID gEfiSimpleFileSystemProtocolGuid, gEfiDevicePathProtocolGuid;
EFI_GUID gEfiEndOfDxeEventGroupGuid, gEfiEventReadyToBootGuid;
STATIC EFI_BOOT_SERVICES mBoot;
EFI_BOOT_SERVICES *gBS=&mBoot;
STATIC OPPO_SD_STATUS mSd;
STATIC EFI_SIMPLE_FILE_SYSTEM_PROTOCOL mFs;
STATIC EFI_FILE_PROTOCOL mRoot, mFile;
STATIC VENDOR_DEVICE_PATH mSdPath, mOtherPath;
STATIC UINTN mScenario, mAllocations, mCloses, mOpens, mReads, mVerified;
STATIC UINTN mPaths, mLoads, mStarts, mUnloads;
STATIC BOOLEAN mAlive, mFailAfterLoad;
STATIC UINTN mPhaseCreates, mPhaseSignals, mPhaseCloses;
STATIC EFI_GUID *mPhaseGroup;
STATIC EFI_EVENT_NOTIFY mPhaseNotify;
STATIC BOOLEAN mEndOfDxe, mReadyToBoot;
STATIC OPPO_BOOT_FLOW mFlow;
STATIC UINTN mFlowRecords, mMapCalls, mTailRejections;

// The loader sees padded descriptors in arbitrary order. The 31 disjoint
// ranges are intentionally built independently of the planner's helper.
typedef struct {EFI_MEMORY_DESCRIPTOR Desc; UINT64 Padding;} MAP_ENTRY;
enum { SSPM_ROW=32, TAIL_ROWS=33, FIRST_LIVE_FAILURE=33,
#if defined(OPPO_LINUX_SLOT_LAB)
       BOOT_ROWS=39, BAD_QUERY=69, MODES=5, RELEASED_KIB=730900
#elif defined(OPPO_LINUX_EDGE_LAB)
       BOOT_ROWS=38, BAD_QUERY=61, MODES=5, RELEASED_KIB=694036
#elif defined(OPPO_LINUX_PREFIX_LAB)
       BOOT_ROWS=65, BAD_QUERY=59, MODES=5, RELEASED_KIB=860288
#elif defined(OPPO_LINUX_RANK_LAB)
       BOOT_ROWS=35, BAD_QUERY=53, MODES=5, RELEASED_KIB=677888
#elif defined(OPPO_LINUX_HIGH_LAB)
       BOOT_ROWS=34, BAD_QUERY=48, MODES=5, RELEASED_KIB=415744
#else
       BOOT_ROWS=33, BAD_QUERY=43, MODES=4, RELEASED_KIB=317440
#endif
};
STATIC BOOLEAN mFailRelease;
STATIC UINTN mAuditFailure;
STATIC UINTN mReleaseCalls;
#ifdef OPPO_LINUX_HIGH_LAB
STATIC EFI_SYSTEM_TABLE mSystem;
EFI_SYSTEM_TABLE *gST=&mSystem;
#ifdef OPPO_LINUX_AUDIT_LAB
#define AUDIT_ARGS L"initrd=\\EFI\\OPPO\\AUDIT\\INITRD.GZ acpi=force efi=debug maxcpus=1 " \
                   L"rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-audit"
#define TEST_RECEIPT AUDIT_ARGS L" test-receipt"
STATIC UINTN mAuditStage;
CONST CHAR8 *OppoAuditStage(EFI_SYSTEM_TABLE *St, UINT32 Stage, UINT64 *At)
{
  assert(St==gST && At && mLinuxTail && !mStarts && !mTailRejections);
  assert(Stage==++mAuditStage && Stage<=5);
  if(Stage==4)assert(!mLoads && !mAlive && mMapCalls==2 && !mReleaseCalls && mFlow.Stage==OPPO_BOOT_BEFORE_LOAD);
  else assert(mAlive && mMapCalls==4 && mReleaseCalls==1 && !mFailRelease && mFlow.Stage==OPPO_BOOT_LOAD_RETURNED);
  return mAuditFailure==Stage ? "audit rejected" : NULL;
}
BOOLEAN OppoAuditReceipt(CHAR16 *Buffer, UINTN Bytes, CONST CHAR16 *Options)
{
  assert(Buffer && Bytes>=sizeof(TEST_RECEIPT) && Options==mLoaded.LoadOptions);
  assert(mLoaded.LoadOptionsSize==sizeof(AUDIT_ARGS) && !memcmp(Options,AUDIT_ARGS,sizeof(AUDIT_ARGS)));
  assert(mAuditStage==5 && mAuditFailure!=5 && !mStarts);
  ++mAuditStage;
  if(mAuditFailure==6)return FALSE;
  memcpy(Buffer,TEST_RECEIPT,sizeof(TEST_RECEIPT));
  return TRUE;
}
#endif
CONST CHAR8 *OppoReleaseRamHigh(EFI_SYSTEM_TABLE *St,UINT64 *Conventional)
{
  assert(St==gST && mLinuxTail && mAlive && mFlow.Stage==OPPO_BOOT_LOAD_RETURNED);
  assert(mMapCalls==4 && mReleaseCalls==0 && !mStarts && !mTailRejections);
  assert(*Conventional==310ULL*SIZE_1MB && mLoaded.LoadOptionsSize && mLoaded.LoadOptions);
  mReleaseCalls++;
  *Conventional=mFailRelease ? 0 : (UINT64)RELEASED_KIB*1024;
  return mFailRelease ? "injected release failure" : NULL;
}
#endif

STATIC VOID TailMap(MAP_ENTRY *Map)
{
  Map[0]=(MAP_ENTRY){.Desc={.Type=EfiReservedMemoryType, .PhysicalStart=0x1a6000000ULL,
                           .NumberOfPages=400*SIZE_1MB/EFI_PAGE_SIZE}};
  for(UINTN i=1;i<SSPM_ROW;i++) {
    Map[i]=(MAP_ENTRY){.Desc={.Type=EfiConventionalMemory, .Attribute=EFI_MEMORY_WB,
      .PhysicalStart=0xa0600000ULL+(31-i)*SIZE_16MB, .NumberOfPages=10*SIZE_1MB/EFI_PAGE_SIZE}};
  }
  Map[SSPM_ROW]=(MAP_ENTRY){.Desc={.Type=EfiReservedMemoryType, .PhysicalStart=0x7fac0000,
                                  .NumberOfPages=SIZE_1MB/EFI_PAGE_SIZE}};
}

STATIC EFI_STATUS CheckMap(CONST MAP_ENTRY *Map,UINTN Count)
{
  return OppoCheckLinuxTailMap(&Map[0].Desc,Count*sizeof(*Map),sizeof(*Map),EFI_MEMORY_DESCRIPTOR_VERSION);
}

STATIC EFI_STATUS HighMap(CONST MAP_ENTRY *Map,UINTN Count,BOOLEAN Pinned)
{
  return OppoCheckLinuxHighMap(&Map[0].Desc,Count*sizeof(*Map),sizeof(*Map),EFI_MEMORY_DESCRIPTOR_VERSION,Pinned);
}

STATIC EFI_STATUS RankMap(CONST MAP_ENTRY *Map,UINTN Count,BOOLEAN Pinned)
{
  return OppoCheckLinuxRankMap(&Map[0].Desc,Count*sizeof(*Map),sizeof(*Map),EFI_MEMORY_DESCRIPTOR_VERSION,Pinned);
}

STATIC EFI_STATUS EdgeMap(CONST MAP_ENTRY *Map,UINTN Count,BOOLEAN Pinned)
{
  return OppoCheckLinuxEdgeMap(&Map[0].Desc,Count*sizeof(*Map),sizeof(*Map),EFI_MEMORY_DESCRIPTOR_VERSION,Pinned);
}

STATIC VOID EdgeRows(MAP_ENTRY *Rows)
{
  Rows[TAIL_ROWS+2]=(MAP_ENTRY){.Desc={.Type=EfiLoaderData,.Attribute=EFI_MEMORY_WB,
                                       .PhysicalStart=0xffff6000,.NumberOfPages=10}};
  Rows[TAIL_ROWS+3]=(MAP_ENTRY){.Desc={.Type=EfiLoaderData,.Attribute=EFI_MEMORY_WB,
                                       .PhysicalStart=0x1bf044000ULL,.NumberOfPages=4027}};
  Rows[TAIL_ROWS+4]=(MAP_ENTRY){.Desc={.Type=EfiReservedMemoryType,
                                       .PhysicalStart=0x1bffff000ULL,.NumberOfPages=1}};
}

STATIC EFI_STATUS SlotMap(CONST MAP_ENTRY *Map,UINTN Count,BOOLEAN Pinned)
{
  return OppoCheckLinuxSlotMap(&Map[0].Desc,Count*sizeof(*Map),sizeof(*Map),EFI_MEMORY_DESCRIPTOR_VERSION,Pinned);
}

STATIC VOID SlotRow(MAP_ENTRY *Rows)
{
  Rows[TAIL_ROWS+5]=(MAP_ENTRY){.Desc={.Type=EfiLoaderData,.Attribute=EFI_MEMORY_WB,
                                      .PhysicalStart=0x40880000,.NumberOfPages=9216}};
}

STATIC VOID CheckSlotMaps(VOID)
{
  enum { slot=TAIL_ROWS+5, count=slot+1 };
  MAP_ENTRY map[count+1];
  TailMap(map);
  map[TAIL_ROWS]=(MAP_ENTRY){.Desc={.Type=EfiLoaderData,.Attribute=EFI_MEMORY_WB,
                                    .PhysicalStart=0x1a0000000ULL,.NumberOfPages=24576}};
  map[TAIL_ROWS+1]=(MAP_ENTRY){.Desc={.Type=EfiLoaderData,.Attribute=EFI_MEMORY_WB,
                                      .PhysicalStart=0xc0000000,.NumberOfPages=65536}};
  EdgeRows(map);
  SlotRow(map);
  CONST UINT64 flags[]={EFI_MEMORY_RUNTIME,EFI_MEMORY_SP,EFI_MEMORY_NV,EFI_MEMORY_RP,EFI_MEMORY_WP,EFI_MEMORY_RO};
  for(UINTN phase=0;phase<2;++phase){
    BOOLEAN pinned=phase==0;
    for(UINTN i=TAIL_ROWS;i<count;++i)
      if(i!=slot-1)map[i].Desc.Type=pinned?EfiLoaderData:EfiConventionalMemory;
    assert(SlotMap(map,count,pinned)==EFI_SUCCESS);
    assert(SlotMap(map,count,!pinned)==EFI_ACCESS_DENIED);
    assert(SlotMap(map,count-1,pinned)==EFI_ACCESS_DENIED);
    EFI_MEMORY_DESCRIPTOR original=map[slot].Desc;
    for(UINTN f=0;f<ARRAY_SIZE(flags);++f){
      map[slot].Desc.Attribute=original.Attribute|flags[f];
      assert(SlotMap(map,count,pinned)==EFI_ACCESS_DENIED);
    }
    map[slot].Desc.Attribute=EFI_MEMORY_UC;
    assert(SlotMap(map,count,pinned)==EFI_ACCESS_DENIED);
    map[slot].Desc=original;
    for(UINT32 t=0;t<=EfiPersistentMemory;++t){
      if(t==original.Type)continue;
      map[slot].Desc.Type=t;
      assert(SlotMap(map,count,pinned)==EFI_ACCESS_DENIED);
    }
    map[slot].Desc=original;
    map[count]=map[slot];
    assert(SlotMap(map,count+1,pinned)==EFI_COMPROMISED_DATA);
    map[slot].Desc.NumberOfPages=6144;
    map[count].Desc.PhysicalStart=0x42080000;
    map[count].Desc.NumberOfPages=3072;
    assert(SlotMap(map,count+1,pinned)==EFI_SUCCESS);
    map[slot].Desc.NumberOfPages--;
    assert(SlotMap(map,count+1,pinned)==EFI_ACCESS_DENIED);
    map[slot].Desc=original;
    map[count].Desc.NumberOfPages=1;
    CONST UINT64 guards[]={0x42c80000,0x42fff000,0x47000000,0x47c7f000};
    for(UINTN i=0;i<ARRAY_SIZE(guards);++i){
      map[count].Desc.PhysicalStart=guards[i];
      for(UINT32 t=0;t<=EfiPersistentMemory;++t){
        map[count].Desc.Type=t;
        assert(SlotMap(map,count+1,pinned)==EFI_ACCESS_DENIED);
      }
    }
  }
}

STATIC VOID CheckEdgeMaps(VOID)
{
  enum { first=TAIL_ROWS+2, count=first+3 };
  MAP_ENTRY map[count+1];
  TailMap(map);
  map[TAIL_ROWS]=(MAP_ENTRY){.Desc={.Type=EfiLoaderData,.Attribute=EFI_MEMORY_WB,
                                    .PhysicalStart=0x1a0000000ULL,.NumberOfPages=24576}};
  map[TAIL_ROWS+1]=(MAP_ENTRY){.Desc={.Type=EfiLoaderData,.Attribute=EFI_MEMORY_WB,
                                      .PhysicalStart=0xc0000000,.NumberOfPages=65536}};
  EdgeRows(map);
  CONST UINT64 flags[]={EFI_MEMORY_RUNTIME,EFI_MEMORY_SP,EFI_MEMORY_NV,EFI_MEMORY_RP,EFI_MEMORY_WP,EFI_MEMORY_RO};
  for(UINTN phase=0;phase<2;++phase){
    BOOLEAN pinned=phase==0;
    for(UINTN i=TAIL_ROWS;i<count-1;++i)map[i].Desc.Type=pinned?EfiLoaderData:EfiConventionalMemory;
    assert(EdgeMap(map,count,pinned)==EFI_SUCCESS);
    assert(EdgeMap(map,count,!pinned)==EFI_ACCESS_DENIED);
    assert(EdgeMap(map,count-1,pinned)==EFI_ACCESS_DENIED);
    for(UINTN i=first;i<count;++i){
      EFI_MEMORY_DESCRIPTOR original=map[i].Desc;
      for(UINTN f=0;f<(i==count-1?3:ARRAY_SIZE(flags));++f){
        map[i].Desc.Attribute=original.Attribute|flags[f];
        assert(EdgeMap(map,count,pinned)==EFI_ACCESS_DENIED);
      }
      map[i].Desc=original;
      for(UINT32 type=0;type<=EfiPersistentMemory;++type){
        if(type==original.Type)continue;
        map[i].Desc.Type=type;
        assert(EdgeMap(map,count,pinned)==EFI_ACCESS_DENIED);
      }
      map[i].Desc=original;
      map[count]=map[i];
      assert(EdgeMap(map,count+1,pinned)==EFI_COMPROMISED_DATA);
      if(i+1==count)continue;
      map[i].Desc.Attribute=EFI_MEMORY_UC;
      assert(EdgeMap(map,count,pinned)==EFI_ACCESS_DENIED);
      map[i].Desc=original;
      --map[i].Desc.NumberOfPages;
      assert(EdgeMap(map,count,pinned)==EFI_ACCESS_DENIED);
      map[count].Desc.NumberOfPages=1;
      map[count].Desc.PhysicalStart+=EFI_PAGES_TO_SIZE(map[i].Desc.NumberOfPages);
      assert(EdgeMap(map,count+1,pinned)==EFI_SUCCESS);
      map[count].Desc.Type=EfiACPIReclaimMemory;
      assert(EdgeMap(map,count+1,pinned)==EFI_ACCESS_DENIED);
      map[i].Desc=original;
    }
  }
}

STATIC EFI_STATUS PrefixMap(CONST MAP_ENTRY *Map,UINTN Count,BOOLEAN Pinned)
{
  return OppoCheckLinuxPrefixMap(&Map[0].Desc,Count*sizeof(*Map),sizeof(*Map),EFI_MEMORY_DESCRIPTOR_VERSION,Pinned);
}

// The first 64 KiB of every extended block and all 6 MiB of the two
// historical owners must stay absent, even as reserved EFI descriptors.
STATIC VOID PrefixRows(MAP_ENTRY *Rows)
{
  for(UINTN i=0;i<30;i++)Rows[TAIL_ROWS+2+i]=(MAP_ENTRY){.Desc={.Type=EfiLoaderData,
    .PhysicalStart=0xa0010000ULL+SIZE_16MB*i,.NumberOfPages=1520,.Attribute=EFI_MEMORY_WB}};
}

STATIC VOID CheckPrefixMaps(VOID)
{
  enum { first=TAIL_ROWS+2, count=first+30 };
  MAP_ENTRY map[count+1];
  TailMap(map);
  map[TAIL_ROWS]=(MAP_ENTRY){.Desc={.Type=EfiLoaderData,.Attribute=EFI_MEMORY_WB,
                                    .PhysicalStart=0x1a0000000ULL,.NumberOfPages=24576}};
  map[TAIL_ROWS+1]=(MAP_ENTRY){.Desc={.Type=EfiLoaderData,.Attribute=EFI_MEMORY_WB,
                                      .PhysicalStart=0xc0000000,.NumberOfPages=65536}};
  PrefixRows(map);
  assert(PrefixMap(map,count,TRUE)==EFI_SUCCESS);
  assert(PrefixMap(map,count,FALSE)==EFI_ACCESS_DENIED);
  assert(RankMap(map,count,TRUE)==EFI_ACCESS_DENIED);
  CONST UINT64 flags[]={EFI_MEMORY_RUNTIME,EFI_MEMORY_RP,EFI_MEMORY_WP,EFI_MEMORY_RO,EFI_MEMORY_NV,EFI_MEMORY_SP};
  for(UINTN i=0;i<32;i++){
    UINT64 base=0xa0000000ULL+SIZE_16MB*i;
    UINT64 limit=base+(i>=30?6*SIZE_1MB:SIZE_64KB);
    for(UINT64 addr=base;addr<limit;addr+=limit-base-EFI_PAGE_SIZE){
      map[count]=(MAP_ENTRY){.Desc={.Type=EfiReservedMemoryType,.PhysicalStart=addr,.NumberOfPages=1}};
      assert(PrefixMap(map,count+1,TRUE)==EFI_ACCESS_DENIED);
      map[count].Desc.Type=EfiConventionalMemory;
      map[count].Desc.Attribute=EFI_MEMORY_WB;
      assert(PrefixMap(map,count+1,TRUE)==EFI_ACCESS_DENIED);
    }
    if(i>=30)continue;
    EFI_MEMORY_DESCRIPTOR *d=&map[first+i].Desc;
    d->NumberOfPages--;
    assert(PrefixMap(map,count,TRUE)==EFI_ACCESS_DENIED);
    map[count].Desc=*d;
    map[count].Desc.PhysicalStart=limit+d->NumberOfPages*EFI_PAGE_SIZE;
    map[count].Desc.NumberOfPages=1;
    assert(PrefixMap(map,count+1,TRUE)==EFI_SUCCESS);
    for(UINTN j=0;j<ARRAY_SIZE(flags);j++){
      map[count].Desc.Attribute=EFI_MEMORY_WB|flags[j];
      assert(PrefixMap(map,count+1,TRUE)==EFI_ACCESS_DENIED);
    }
    map[count].Desc.Attribute=EFI_MEMORY_WB;
    map[count].Desc.Type=EfiACPIReclaimMemory;
    assert(PrefixMap(map,count+1,TRUE)==EFI_ACCESS_DENIED);
    d->NumberOfPages++;
    assert(PrefixMap(map,count+1,TRUE)==EFI_COMPROMISED_DATA);
  }
  for(UINTN i=TAIL_ROWS;i<count;i++)map[i].Desc.Type=EfiConventionalMemory;
  assert(PrefixMap(map,count,FALSE)==EFI_SUCCESS);
  // Merge each released prefix with its adjacent 10 MiB tail. The 31st
  // tail is still separate. Terminal physical addresses stay unchanged.
  for(UINTN i=0;i<30;i++) {
    map[first+i].Desc.NumberOfPages+=map[31-i].Desc.NumberOfPages;
    map[31-i]=map[first+i];
  }
  assert(PrefixMap(map,first,FALSE)==EFI_SUCCESS);
  map[31].Desc.PhysicalStart-=EFI_PAGE_SIZE;
  map[31].Desc.NumberOfPages++;
  assert(PrefixMap(map,first,FALSE)==EFI_ACCESS_DENIED);
}

STATIC VOID CheckRankMaps(VOID)
{
  MAP_ENTRY Map[TAIL_ROWS+3];
  TailMap(Map);
  EFI_MEMORY_DESCRIPTOR *High=&Map[TAIL_ROWS].Desc,*Rank=&Map[TAIL_ROWS+1].Desc,*End=&Map[TAIL_ROWS+2].Desc;
  *High=(EFI_MEMORY_DESCRIPTOR){.Type=EfiLoaderData,.Attribute=EFI_MEMORY_WB,
                               .PhysicalStart=0x1a0000000ULL,.NumberOfPages=24576};
  assert(RankMap(Map,TAIL_ROWS+1,TRUE)==EFI_ACCESS_DENIED);
  *Rank=(EFI_MEMORY_DESCRIPTOR){.Type=EfiLoaderData,.Attribute=EFI_MEMORY_WB,
                               .PhysicalStart=0xc0000000,.NumberOfPages=65536};
  assert(HighMap(Map,TAIL_ROWS+2,TRUE)==EFI_ACCESS_DENIED);
  assert(RankMap(Map,TAIL_ROWS+2,TRUE)==EFI_SUCCESS);
  assert(RankMap(Map,TAIL_ROWS+2,FALSE)==EFI_ACCESS_DENIED);
  Rank->NumberOfPages--;
  assert(RankMap(Map,TAIL_ROWS+2,TRUE)==EFI_ACCESS_DENIED);
  *End=*Rank;
  End->PhysicalStart=0xcffff000;
  End->NumberOfPages=1;
  assert(RankMap(Map,TAIL_ROWS+3,TRUE)==EFI_SUCCESS);
  CONST UINT64 flags[]={EFI_MEMORY_RUNTIME,EFI_MEMORY_RP,EFI_MEMORY_WP,EFI_MEMORY_RO,EFI_MEMORY_NV,EFI_MEMORY_SP};
  for(UINTN i=0;i<ARRAY_SIZE(flags);i++){
    End->Attribute=EFI_MEMORY_WB|flags[i];
    assert(RankMap(Map,TAIL_ROWS+3,TRUE)==EFI_ACCESS_DENIED);
  }
  End->Attribute=EFI_MEMORY_WB;
  End->Type=EfiACPIReclaimMemory;
  assert(RankMap(Map,TAIL_ROWS+3,TRUE)==EFI_ACCESS_DENIED);
  High->Type=Rank->Type=End->Type=EfiConventionalMemory;
  assert(RankMap(Map,TAIL_ROWS+3,TRUE)==EFI_ACCESS_DENIED);
  assert(RankMap(Map,TAIL_ROWS+3,FALSE)==EFI_SUCCESS);
  End->NumberOfPages+=4096; // Merged with the adjacent conventional control range.
  assert(RankMap(Map,TAIL_ROWS+3,FALSE)==EFI_SUCCESS);
  End->PhysicalStart-=EFI_PAGE_SIZE;
  assert(RankMap(Map,TAIL_ROWS+3,FALSE)==EFI_COMPROMISED_DATA);
}

STATIC VOID CheckHighMaps(VOID)
{
  MAP_ENTRY Map[TAIL_ROWS+2];
  TailMap(Map);
  EFI_MEMORY_DESCRIPTOR *High=&Map[TAIL_ROWS].Desc,*End=&Map[TAIL_ROWS+1].Desc;
  *High=(EFI_MEMORY_DESCRIPTOR){.Type=EfiLoaderData,.Attribute=EFI_MEMORY_WB,
                               .PhysicalStart=0x1a0000000ULL,.NumberOfPages=24576};
  assert(HighMap(Map,TAIL_ROWS,FALSE)==EFI_ACCESS_DENIED);
  assert(CheckMap(Map,TAIL_ROWS+1)==EFI_ACCESS_DENIED);
  assert(HighMap(Map,TAIL_ROWS+1,TRUE)==EFI_SUCCESS);
  assert(HighMap(Map,TAIL_ROWS+1,FALSE)==EFI_SUCCESS);
  High->NumberOfPages--;
  assert(HighMap(Map,TAIL_ROWS+1,FALSE)==EFI_ACCESS_DENIED);
  *End=*High;
  End->PhysicalStart=0x1a5fff000ULL;
  End->NumberOfPages=1;
  assert(HighMap(Map,TAIL_ROWS+2,TRUE)==EFI_SUCCESS);
  End->Type=EfiConventionalMemory;
  assert(HighMap(Map,TAIL_ROWS+2,TRUE)==EFI_ACCESS_DENIED);
  assert(HighMap(Map,TAIL_ROWS+2,FALSE)==EFI_SUCCESS);
  CONST UINT64 flags[]={EFI_MEMORY_RUNTIME,EFI_MEMORY_RP,EFI_MEMORY_WP,EFI_MEMORY_RO,EFI_MEMORY_NV,EFI_MEMORY_SP};
  for(UINTN i=0;i<ARRAY_SIZE(flags);i++){
    End->Attribute=EFI_MEMORY_WB|flags[i];
    assert(HighMap(Map,TAIL_ROWS+2,FALSE)==EFI_ACCESS_DENIED);
  }
  End->Attribute=EFI_MEMORY_UC;
  assert(HighMap(Map,TAIL_ROWS+2,FALSE)==EFI_ACCESS_DENIED);
  End->Attribute=EFI_MEMORY_WB;
  // A single ACPI allocation in the verified window stops the handoff.
  End->Type=EfiACPIReclaimMemory;
  assert(HighMap(Map,TAIL_ROWS+2,FALSE)==EFI_ACCESS_DENIED);
  assert(HighMap(Map,TAIL_ROWS+2,TRUE)==EFI_ACCESS_DENIED);
  End->Type=EfiReservedMemoryType;
  assert(HighMap(Map,TAIL_ROWS+2,FALSE)==EFI_ACCESS_DENIED);
  End->Type=EfiBootServicesData;
  assert(HighMap(Map,TAIL_ROWS+2,FALSE)==EFI_SUCCESS);
  End->PhysicalStart+=EFI_PAGE_SIZE;
  assert(HighMap(Map,TAIL_ROWS+2,FALSE)==EFI_COMPROMISED_DATA);
}

STATIC VOID CheckSspmMaps(VOID)
{
  MAP_ENTRY Map[TAIL_ROWS+1];
  TailMap(Map);
  EFI_MEMORY_DESCRIPTOR *Fixed=&Map[SSPM_ROW].Desc, *Extra=&Map[TAIL_ROWS].Desc;
  Fixed->Attribute=EFI_MEMORY_RUNTIME;
  assert(CheckMap(Map,TAIL_ROWS)==EFI_ACCESS_DENIED);
  TailMap(Map);
  Map[0].Desc.Attribute=EFI_MEMORY_RUNTIME;
  assert(CheckMap(Map,TAIL_ROWS)==EFI_ACCESS_DENIED);
  TailMap(Map);
  // The fixed SSPM reservation can be contained in a larger descriptor.
  Fixed->PhysicalStart-=EFI_PAGE_SIZE;
  Fixed->NumberOfPages+=2;
  assert(CheckMap(Map,TAIL_ROWS)==EFI_SUCCESS);
  // Split off a page at each end and in the middle, in arbitrary order.
  const UINTN Pages=SIZE_1MB/EFI_PAGE_SIZE;
  const UINTN Cuts[]={1,Pages/2,Pages-1};
  for(UINTN i=0;i<ARRAY_SIZE(Cuts);i++) {
    TailMap(Map);
    *Extra=*Fixed;
    Extra->NumberOfPages=Cuts[i];
    Fixed->PhysicalStart+=Cuts[i]*EFI_PAGE_SIZE;
    Fixed->NumberOfPages-=Cuts[i];
    assert(CheckMap(Map,TAIL_ROWS+1)==EFI_SUCCESS);
    Extra->NumberOfPages--;
    assert(CheckMap(Map,TAIL_ROWS+(Extra->NumberOfPages!=0))==EFI_ACCESS_DENIED);
    Extra->NumberOfPages++;
    EFI_MEMORY_DESCRIPTOR *Leak=i==2 ? Fixed : Extra;
    Leak->Type=EfiConventionalMemory;
    Leak->Attribute=EFI_MEMORY_WB;
    assert(CheckMap(Map,TAIL_ROWS+1)==EFI_ACCESS_DENIED);
  }

  TailMap(Map);
  // The current Linux profile withholds the whole low band, including
  // candidate pages, guard pages and the historical shared SSPM region.
  const UINT64 Addresses[]={0x80000000,0x80600000,0x91600000,0x91b00000,0x9faf0000,0x9ffff000};
  const UINT32 Types[]={EfiReservedMemoryType,EfiUnusableMemory,EfiConventionalMemory,
                        EfiBootServicesData,EfiRuntimeServicesData,EfiMemoryMappedIO};
  for(UINTN i=0;i<ARRAY_SIZE(Addresses);i++) {
    for(UINTN j=0;j<ARRAY_SIZE(Types);j++) {
      *Extra=(EFI_MEMORY_DESCRIPTOR){.Type=Types[j],.PhysicalStart=Addresses[i],
                                     .NumberOfPages=1,.Attribute=EFI_MEMORY_WB};
      assert(CheckMap(Map,TAIL_ROWS+1)==EFI_ACCESS_DENIED);
    }
  }
  *Extra=(EFI_MEMORY_DESCRIPTOR){.Type=EfiReservedMemoryType,.PhysicalStart=0x7ffff000,.NumberOfPages=1};
  assert(CheckMap(Map,TAIL_ROWS+1)==EFI_SUCCESS);
  Extra->NumberOfPages++;
  assert(CheckMap(Map,TAIL_ROWS+1)==EFI_ACCESS_DENIED);
  Extra->PhysicalStart=0x9ffff000;
  assert(CheckMap(Map,TAIL_ROWS+1)==EFI_ACCESS_DENIED);
  Extra->PhysicalStart=0xa0000000;
  assert(CheckMap(Map,TAIL_ROWS+1)==EFI_SUCCESS);
}

STATIC VOID CheckTailMaps(VOID)
{
  MAP_ENTRY Map[TAIL_ROWS+2];
  TailMap(Map);
  assert(CheckMap(Map,TAIL_ROWS)==EFI_SUCCESS);
  assert(CheckMap(Map,TAIL_ROWS-1)==EFI_ACCESS_DENIED);
  assert(CheckMap(Map+1,TAIL_ROWS-1)==EFI_ACCESS_DENIED);
  assert(CheckMap(Map,0)==EFI_INVALID_PARAMETER);
  assert(OppoCheckLinuxTailMap(NULL,sizeof(Map),sizeof(*Map),EFI_MEMORY_DESCRIPTOR_VERSION)==EFI_INVALID_PARAMETER);
  assert(OppoCheckLinuxTailMap(&Map->Desc,sizeof(Map),sizeof(*Map)-1,EFI_MEMORY_DESCRIPTOR_VERSION)==EFI_INVALID_PARAMETER);
  assert(OppoCheckLinuxTailMap(&Map->Desc,sizeof(Map),sizeof(*Map),99)==EFI_UNSUPPORTED);
  Map[TAIL_ROWS]=Map[1];
  assert(CheckMap(Map,TAIL_ROWS+1)==EFI_COMPROMISED_DATA);
  Map[1].Desc.PhysicalStart++;
  assert(CheckMap(Map,TAIL_ROWS)==EFI_COMPROMISED_DATA);
  TailMap(Map);
  Map[0].Desc.NumberOfPages--;
  assert(CheckMap(Map,TAIL_ROWS)==EFI_ACCESS_DENIED);
  // Split SSMR and a low tail at a page boundary. Even a single page with
  // the wrong ownership must block the guarded handoff.
  Map[TAIL_ROWS]=Map[0];
  Map[TAIL_ROWS].Desc.PhysicalStart+=Map[0].Desc.NumberOfPages*EFI_PAGE_SIZE;
  Map[TAIL_ROWS].Desc.NumberOfPages=1;
  assert(CheckMap(Map,TAIL_ROWS+1)==EFI_SUCCESS);
  Map[TAIL_ROWS].Desc.Type=EfiBootServicesData;
  assert(CheckMap(Map,TAIL_ROWS+1)==EFI_ACCESS_DENIED);
  Map[TAIL_ROWS].Desc.Type=EfiReservedMemoryType;
  Map[12].Desc.NumberOfPages--;
  assert(CheckMap(Map,TAIL_ROWS+1)==EFI_ACCESS_DENIED);
  Map[TAIL_ROWS+1]=Map[12];
  EFI_MEMORY_DESCRIPTOR *Last=&Map[TAIL_ROWS+1].Desc;
  Last->PhysicalStart+=Map[12].Desc.NumberOfPages*EFI_PAGE_SIZE;
  Last->NumberOfPages=1;
  const UINT32 Allowed[]={EfiLoaderCode,EfiLoaderData,EfiBootServicesCode,EfiBootServicesData,EfiConventionalMemory};
  for(UINTN i=0;i<ARRAY_SIZE(Allowed);i++) {
    Last->Type=Allowed[i];
    assert(CheckMap(Map,ARRAY_SIZE(Map))==EFI_SUCCESS);
  }
  const UINT64 BadAttributes[]={0,EFI_MEMORY_WB|EFI_MEMORY_RUNTIME,EFI_MEMORY_WB|EFI_MEMORY_NV,
                               EFI_MEMORY_WB|EFI_MEMORY_SP};
  for(UINTN i=0;i<ARRAY_SIZE(BadAttributes);i++) {
    Last->Attribute=BadAttributes[i];
    assert(CheckMap(Map,ARRAY_SIZE(Map))==EFI_ACCESS_DENIED);
  }
  Last->Attribute=EFI_MEMORY_WB;
  Last->Type=EfiReservedMemoryType;
  assert(CheckMap(Map,ARRAY_SIZE(Map))==EFI_ACCESS_DENIED);
  Last->Type=EfiRuntimeServicesData;
  assert(CheckMap(Map,ARRAY_SIZE(Map))==EFI_ACCESS_DENIED);

  TailMap(Map);
  EFI_MEMORY_DESCRIPTOR *Prefix=&Map[TAIL_ROWS].Desc;
  for(UINTN i=1;i<SSPM_ROW;i++) {
    *Prefix=(EFI_MEMORY_DESCRIPTOR){.Type=EfiReservedMemoryType,
      .PhysicalStart=Map[i].Desc.PhysicalStart-EFI_PAGE_SIZE,.NumberOfPages=1};
    assert(CheckMap(Map,TAIL_ROWS+1)==EFI_SUCCESS);
    Prefix->Attribute=EFI_MEMORY_RUNTIME;
    assert(CheckMap(Map,TAIL_ROWS+1)==EFI_ACCESS_DENIED);
    Prefix->Attribute=0;
    Prefix->Type=EfiRuntimeServicesCode;
    assert(CheckMap(Map,TAIL_ROWS+1)==EFI_ACCESS_DENIED);
  }
}

BOOLEAN EFIAPI DebugPrintEnabled(VOID) {return TRUE;}
BOOLEAN EFIAPI DebugPrintLevelEnabled(UINTN Level) {(VOID)Level;return TRUE;}
VOID EFIAPI DebugPrint(UINTN Level, CONST CHAR8 *Format, ...)
{
  (VOID)Level;
  if(strstr(Format,"ARM64 UEFI header verified"))mVerified++;
  if(strstr(Format,"LINUX TAIL EFI MAP REJECTED")) {
    assert(mLinuxTail && mAlive==mFailAfterLoad);
    assert((strstr(Format,"BEFORE LOADIMAGE")!=NULL)==!mAlive);
    mTailRejections++;
  }
}
VOID *EFIAPI AllocatePool(UINTN Bytes)
{if(mScenario==26 && Bytes==480)return NULL;mAllocations++;return malloc(Bytes);}
VOID EFIAPI FreePool(VOID *P) {assert(P && mAllocations);mAllocations--;free(P);}
VOID *EFIAPI CopyMem(VOID *To, CONST VOID *From, UINTN Bytes) {return memcpy(To,From,Bytes);}
VOID *EFIAPI ZeroMem(VOID *To, UINTN Bytes) {return memset(To,0,Bytes);}
STATIC EFI_STATUS ExpectedMap(VOID)
{
  // A post-load rejection leaves the pre-load snapshot in the boot record.
  if(mFailAfterLoad || (mLinuxTail && mScenario==32))return EFI_SUCCESS;
  if(mScenario==BAD_QUERY)return EFI_BAD_BUFFER_SIZE;
  if(mScenario==37)return EFI_COMPROMISED_DATA;
  if(mScenario==38)return EFI_DEVICE_ERROR;
  if(mScenario>=FIRST_LIVE_FAILURE)return EFI_ACCESS_DENIED;
  if(mScenario==23)return EFI_DEVICE_ERROR;
  if(mScenario==26)return EFI_OUT_OF_RESOURCES;
  if(mScenario==27)return EFI_BUFFER_TOO_SMALL;
  return mScenario>=24 ? EFI_BAD_BUFFER_SIZE : EFI_SUCCESS;
}
VOID EFIAPI OppoDebugRecordBootFlow(CONST OPPO_BOOT_FLOW *Flow)
{
  assert(Flow && Flow->Stage==mFlow.Stage+1 && Flow->MapStatus==ExpectedMap());
  UINT64 KiB=mLinuxTail ? (mReleaseCalls ? (UINT64)RELEASED_KIB : 317440ULL) : 32768ULL;
  assert(Flow->ConventionalBytes==(EFI_ERROR(ExpectedMap()) ? 0ULL : KiB*1024));
  mFlow=*Flow;mFlowRecords++;
}
STATIC EFI_STATUS EFIAPI MemoryMap(UINTN *Bytes,EFI_MEMORY_DESCRIPTOR *Map,UINTN *Key,
  UINTN *Step,UINT32 *Version)
{
  assert(Bytes && Key && Step && Version);mMapCalls++;*Step=48;*Version=EFI_MEMORY_DESCRIPTOR_VERSION;*Key=1;
  // Inject the same failure in either snapshot, never both. Keep a valid
  // snapshot for the independent wrong-medium test (scenario 32).
  UINTN Fault=mScenario;
  if(mLinuxTail && (mAlive!=mFailAfterLoad || mScenario==32))Fault=0;
  if(mLinuxTail && (Fault<23 || (Fault>=FIRST_LIVE_FAILURE && Fault<BAD_QUERY))) {
    *Step=sizeof(MAP_ENTRY);
    UINTN Required=BOOT_ROWS*sizeof(MAP_ENTRY);
    if(!Map) {
      assert(*Bytes==0);
      *Bytes=Required;
      return EFI_BUFFER_TOO_SMALL;
    }
    assert(*Bytes==Required+8*sizeof(MAP_ENTRY));
    *Bytes=Required;
    MAP_ENTRY *Rows=(VOID *)Map;
    TailMap(Rows);
#ifdef OPPO_LINUX_HIGH_LAB
    Rows[TAIL_ROWS]=(MAP_ENTRY){.Desc={.Type=EfiLoaderData,.PhysicalStart=OPPO_HIGH_GAP_BASE,
      .NumberOfPages=24576,.Attribute=EFI_MEMORY_WB}};
#endif
#ifdef OPPO_LINUX_RANK_LAB
    Rows[TAIL_ROWS+1]=(MAP_ENTRY){.Desc={.Type=EfiLoaderData,.PhysicalStart=0xc0000000,
      .NumberOfPages=65536,.Attribute=EFI_MEMORY_WB}};
#endif
#if defined(OPPO_LINUX_EDGE_LAB)
    EdgeRows(Rows);
#ifdef OPPO_LINUX_SLOT_LAB
    SlotRow(Rows);
#endif
#elif defined(OPPO_LINUX_PREFIX_LAB)
    PrefixRows(Rows);
#endif
    assert(mAlive ? mFlow.Stage==OPPO_BOOT_LOAD_RETURNED && mMapCalls==4 : mMapCalls==2);
    switch(Fault) {
#ifdef OPPO_LINUX_HIGH_LAB
#ifdef OPPO_LINUX_RANK_LAB
#if defined(OPPO_LINUX_EDGE_LAB)
      case 53: Rows[TAIL_ROWS+2].Desc.NumberOfPages--; break;
      case 54: Rows[TAIL_ROWS+3].Desc.NumberOfPages--; break;
      case 55: Rows[TAIL_ROWS+3].Desc.Attribute|=EFI_MEMORY_RUNTIME; break;
      case 56: Rows[TAIL_ROWS+2].Desc.Type=EfiConventionalMemory; break;
      case 57: Rows[TAIL_ROWS+3].Desc.Type=EfiACPIReclaimMemory; break;
      case 58: Rows[TAIL_ROWS+4].Desc.Type=EfiConventionalMemory; break;
      case 59: Rows[TAIL_ROWS+4].Desc.Attribute|=EFI_MEMORY_RUNTIME; break;
      case 60: Rows[TAIL_ROWS+4].Desc.PhysicalStart+=EFI_PAGE_SIZE; break;
#ifdef OPPO_LINUX_SLOT_LAB
      case 61: Rows[TAIL_ROWS+5].Desc.NumberOfPages--; break;
      case 62: Rows[TAIL_ROWS+5].Desc.PhysicalStart-=EFI_PAGE_SIZE; break;
      case 63: Rows[TAIL_ROWS+5].Desc.Attribute|=EFI_MEMORY_RUNTIME; break;
      case 64: Rows[TAIL_ROWS+5].Desc.Type=EfiConventionalMemory; break;
      case 65: Rows[TAIL_ROWS+5].Desc.Type=EfiACPIReclaimMemory; break;
      case 66: Rows[TAIL_ROWS+5].Desc.NumberOfPages++; break;
      case 67:
      case 68:
        Rows[BOOT_ROWS]=(MAP_ENTRY){.Desc={.Type=EfiReservedMemoryType,.NumberOfPages=1,
          .PhysicalStart=Fault==67 ? 0x42fff000 : 0x47000000}};
        *Bytes+=sizeof(MAP_ENTRY);
        break;
#endif
#elif defined(OPPO_LINUX_PREFIX_LAB)
      case 53: Rows[TAIL_ROWS+2].Desc.NumberOfPages--; break;
      case 54: Rows[TAIL_ROWS+31].Desc.Type=EfiReservedMemoryType; break;
      case 55: Rows[TAIL_ROWS+17].Desc.Attribute|=EFI_MEMORY_RUNTIME; break;
      case 56: Rows[TAIL_ROWS+3].Desc.Type=EfiConventionalMemory; break;
      case 57:
      case 58:
        Rows[BOOT_ROWS]=(MAP_ENTRY){.Desc={.Type=EfiReservedMemoryType,.NumberOfPages=1,
          .PhysicalStart=Fault==57 ? 0xa0000000 : 0xbf5ff000}};
        *Bytes+=sizeof(MAP_ENTRY);
        break;
#endif
      case 48: Rows[TAIL_ROWS+1].Desc.NumberOfPages--; break;
      case 49: Rows[TAIL_ROWS+1].Desc.Type=EfiReservedMemoryType; break;
      case 50: Rows[TAIL_ROWS+1].Desc.Attribute|=EFI_MEMORY_RUNTIME; break;
      case 51: Rows[TAIL_ROWS+1].Desc.Type=EfiConventionalMemory; break;
      case 52: Rows[TAIL_ROWS+1].Desc.PhysicalStart+=EFI_PAGE_SIZE; break;
#endif
      case 43: Rows[TAIL_ROWS].Desc.NumberOfPages--; break;
      case 44: Rows[TAIL_ROWS].Desc.Type=EfiReservedMemoryType; break;
      case 45: Rows[TAIL_ROWS].Desc.Attribute|=EFI_MEMORY_RUNTIME; break;
      case 46: Rows[TAIL_ROWS].Desc.Type=EfiConventionalMemory; break;
      case 47:
        Rows[TAIL_ROWS].Desc.NumberOfPages--;
        Rows[BOOT_ROWS]=(MAP_ENTRY){.Desc={.Type=EfiACPIReclaimMemory,.PhysicalStart=0x1a5fff000ULL,
          .NumberOfPages=1,.Attribute=EFI_MEMORY_WB}};
        *Bytes+=sizeof(MAP_ENTRY);
        break;
#endif
      case 33: Rows[0].Desc.NumberOfPages--; break;
      case 34: Rows[31].Desc.NumberOfPages--; break;
      case 35: Rows[9].Desc.Attribute|=EFI_MEMORY_RUNTIME; break;
      case 36: Rows[1].Desc.PhysicalStart-=EFI_PAGE_SIZE; Rows[1].Desc.NumberOfPages++; break;
      case 37: Rows[10]=Rows[11]; break;
      case 38: return EFI_DEVICE_ERROR;
      case 39: Rows[SSPM_ROW].Desc.NumberOfPages--; break;
      case 40:
        Rows[SSPM_ROW].Desc.NumberOfPages--;
        Rows[BOOT_ROWS]=(MAP_ENTRY){.Desc={.Type=EfiConventionalMemory,.PhysicalStart=0x7fbbf000,
          .NumberOfPages=1,.Attribute=EFI_MEMORY_WB}};
        *Bytes+=sizeof(MAP_ENTRY);
        break;
      case 41:
      case 42:
        Rows[BOOT_ROWS]=(MAP_ENTRY){.Desc={.Type=Fault==41 ? EfiConventionalMemory : EfiReservedMemoryType,
          .PhysicalStart=Fault==41 ? 0x91600000 : 0x9faf0000,.NumberOfPages=1,.Attribute=EFI_MEMORY_WB}};
        *Bytes+=sizeof(MAP_ENTRY);
        break;
    }
    return EFI_SUCCESS;
  }
  if(!Map) {
    assert(*Bytes==0);*Bytes=96;
    if(mScenario==23)return EFI_DEVICE_ERROR;
    if(mScenario==24)*Step=1;
    if(mScenario==25)*Bytes=65536;
    return (mScenario==32 || mScenario==BAD_QUERY) ? EFI_SUCCESS : EFI_BUFFER_TOO_SMALL;
  }
  assert(*Bytes==480);memset(Map,0,*Bytes);*Bytes=96;
  if(mScenario==27) {*Bytes=600;return EFI_BUFFER_TOO_SMALL;}
  if(mScenario==28)*Version=99;
  if(mScenario==29)*Bytes=95;
  EFI_MEMORY_DESCRIPTOR Item={0};Item.Type=EfiConventionalMemory;Item.NumberOfPages=8192;
  if(mScenario==30)Item.NumberOfPages=MAX_UINT64;
  if(mScenario==31)Item.NumberOfPages=MAX_UINT64/EFI_PAGE_SIZE-1024;
  memcpy(Map,&Item,sizeof(Item));
  Item.Type=mScenario==31 ? EfiConventionalMemory : EfiLoaderData;Item.NumberOfPages=2048;
  memcpy((UINT8 *)Map+48,&Item,sizeof(Item));return EFI_SUCCESS;
}
BOOLEAN EFIAPI CompareGuid(CONST GUID *A, CONST GUID *B) {return !memcmp(A,B,sizeof(*A));}
UINTN EFIAPI DevicePathNodeLength(CONST VOID *Node)
{CONST EFI_DEVICE_PATH_PROTOCOL *P=Node;return P->Length[0]|((UINT16)P->Length[1]<<8);}
STATIC VOID CheckBootName(CONST CHAR16 *Name)
{
#if defined(OPPO_LINUX_AUDIT_LAB)
  CONST CHAR16 *Expected=mLinuxTail ? L"\\EFI\\OPPO\\AUDIT\\LINUX.EFI" :
#elif defined(OPPO_LINUX_SLOT_LAB)
  CONST CHAR16 *Expected=mLinuxTail ? L"\\EFI\\OPPO\\SLOT\\LINUX.EFI" :
#elif defined(OPPO_LINUX_EDGE_LAB)
  CONST CHAR16 *Expected=mLinuxTail ? L"\\EFI\\OPPO\\EDGE\\LINUX.EFI" :
#elif defined(OPPO_LINUX_PREFIX_LAB)
  CONST CHAR16 *Expected=mLinuxTail ? L"\\EFI\\OPPO\\PREFIX\\LINUX.EFI" :
#elif defined(OPPO_LINUX_RANK_LAB)
  CONST CHAR16 *Expected=mLinuxTail ? L"\\EFI\\OPPO\\RANK\\LINUX.EFI" :
#elif defined(OPPO_LINUX_HIGH_LAB)
  CONST CHAR16 *Expected=mLinuxTail ? L"\\EFI\\OPPO\\HIGH\\LINUX.EFI" :
#else
  CONST CHAR16 *Expected=mLinuxTail ? L"\\EFI\\OPPO\\TAILS\\LINUX.EFI" :
#endif
    mLinuxRam ? OPPO_LINUX_RAM_PATH : L"\\EFI\\BOOT\\BOOTAA64.EFI";
  assert(Name);
  while(*Expected) {
    assert(*Name==*Expected);
    Name++;Expected++;
  }
  assert(!*Name);
}
EFI_DEVICE_PATH_PROTOCOL *EFIAPI FileDevicePath(EFI_HANDLE Medium, CONST CHAR16 *Name)
{
  assert(Medium==(VOID *)2 && mCloses==2);
  CheckBootName(Name);
  mPaths++;return mScenario==10 ? NULL : AllocatePool(sizeof(EFI_DEVICE_PATH_PROTOCOL));
}
STATIC EFI_STATUS EFIAPI CreatePhase(UINT32 Type, EFI_TPL Tpl, EFI_EVENT_NOTIFY Notify,
  CONST VOID *Context, CONST EFI_GUID *Group, EFI_EVENT *Event)
{
  assert(Type==EVT_NOTIFY_SIGNAL && Tpl==TPL_CALLBACK && Notify && !Context);
  assert(Group==(mPhaseCreates==0 ? &gEfiEndOfDxeEventGroupGuid : &gEfiEventReadyToBootGuid));
  assert(mPhaseCreates==0 || (mPhaseCreates==1 && mEndOfDxe && mPhaseCloses==1));
  mPhaseCreates++;
  if(mScenario==17 || (mScenario==20 && mPhaseCreates==2))return EFI_OUT_OF_RESOURCES;
  mPhaseGroup=(EFI_GUID *)Group;mPhaseNotify=Notify;*Event=(EFI_EVENT)(UINTN)6;return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI SignalPhase(EFI_EVENT Event)
{
  assert(Event==(EFI_EVENT)(UINTN)6 && mPhaseGroup);mPhaseSignals++;
  if(mScenario==18 || (mScenario==21 && mPhaseGroup==&gEfiEventReadyToBootGuid))return EFI_DEVICE_ERROR;
  if(mPhaseGroup==&gEfiEndOfDxeEventGroupGuid)mEndOfDxe=TRUE;
  else {assert(mEndOfDxe);mReadyToBoot=TRUE;}
  mPhaseNotify(Event,NULL);return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI ClosePhase(EFI_EVENT Event)
{
  assert(Event==(EFI_EVENT)(UINTN)6 && mPhaseGroup);mPhaseCloses++;
  mPhaseGroup=NULL;
  return mScenario==19 || (mScenario==22 && mPhaseCloses==2) ? EFI_DEVICE_ERROR : EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Load(BOOLEAN Policy, EFI_HANDLE Parent,
  EFI_DEVICE_PATH_PROTOCOL *Path, VOID *Source, UINTN Bytes, EFI_HANDLE *Child)
{
  assert(!Policy && Parent==(VOID *)3 && Path && !Source && !Bytes);
  assert(mCloses==2 && mVerified==1 && mAllocations==2);mLoads++;
  assert(mFlow.Stage==OPPO_BOOT_BEFORE_LOAD && mFlow.LoadStatus==EFI_NOT_STARTED);
  assert(mEndOfDxe && mReadyToBoot && mPhaseCloses==2 && !mPhaseGroup);
  if(mScenario==16) {*Child=NULL;return EFI_ACCESS_DENIED;}
  if(mScenario==8) {*Child=NULL;return EFI_LOAD_ERROR;}
  if(mScenario==12) {*Child=NULL;return EFI_SECURITY_VIOLATION;}
  if(mScenario==11) {*Child=NULL;return EFI_SUCCESS;}
  *Child=(VOID *)4;mAlive=TRUE;
  return mScenario==9 ? EFI_SECURITY_VIOLATION : EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Start(EFI_HANDLE Child, UINTN *Bytes, CHAR16 **Data)
{
  assert(Child==(VOID *)4 && mAlive && !Bytes && !Data && mCloses==2 && mAllocations==1);
  assert(mFlow.Stage==OPPO_BOOT_START_ACTIVE && mFlow.LoadStatus==EFI_SUCCESS && mFlow.StartStatus==EFI_NOT_STARTED);
  if(mLinuxTail) {
#if defined(OPPO_LINUX_AUDIT_LAB)
    assert(mAuditStage==6 && mReleaseCalls==1 && !mFailRelease && !mAuditFailure);
    STATIC CONST CHAR16 Options[]=TEST_RECEIPT;
#elif defined(OPPO_LINUX_SLOT_LAB)
    assert(mReleaseCalls==1 && !mFailRelease);
    STATIC CONST CHAR16 Options[]=L"initrd=\\EFI\\OPPO\\SLOT\\INITRD.GZ acpi=force efi=debug maxcpus=1 "
                                  L"rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-slot";
#elif defined(OPPO_LINUX_EDGE_LAB)
    assert(mReleaseCalls==1 && !mFailRelease);
    STATIC CONST CHAR16 Options[]=L"initrd=\\EFI\\OPPO\\EDGE\\INITRD.GZ acpi=force efi=debug maxcpus=1 "
                                  L"rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-edge";
#elif defined(OPPO_LINUX_PREFIX_LAB)
    assert(mReleaseCalls==1 && !mFailRelease);
    STATIC CONST CHAR16 Options[]=L"initrd=\\EFI\\OPPO\\PREFIX\\INITRD.GZ acpi=force efi=debug maxcpus=1 "
                                  L"rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-prefix";
#elif defined(OPPO_LINUX_RANK_LAB)
    assert(mReleaseCalls==1 && !mFailRelease);
    STATIC CONST CHAR16 Options[]=L"initrd=\\EFI\\OPPO\\RANK\\INITRD.GZ acpi=force efi=debug maxcpus=1 "
                                  L"rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-rank";
#elif defined(OPPO_LINUX_HIGH_LAB)
    assert(mReleaseCalls==1 && !mFailRelease);
    STATIC CONST CHAR16 Options[]=L"initrd=\\EFI\\OPPO\\HIGH\\INITRD.GZ acpi=force efi=debug maxcpus=1 "
                                  L"rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-high";
#else
    STATIC CONST CHAR16 Options[]=L"initrd=\\EFI\\OPPO\\TAILS\\INITRD.GZ acpi=force efi=debug maxcpus=1 "
                                  L"rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-tails";
#endif
    assert(mMapCalls==4 && mFlow.MapStatus==EFI_SUCCESS && !mTailRejections);
    assert(mLoaded.LoadOptionsSize==sizeof(Options) && !memcmp(mLoaded.LoadOptions,Options,sizeof(Options)));
  } else if(mLinuxRam) {
    assert(mLoaded.LoadOptionsSize==sizeof(OPPO_LINUX_RAM_OPTIONS));
    assert(!memcmp(mLoaded.LoadOptions,OPPO_LINUX_RAM_OPTIONS,sizeof(OPPO_LINUX_RAM_OPTIONS)));
  }
  mStarts++;mAlive=FALSE;return mScenario==13 ? EFI_SUCCESS : EFI_UNSUPPORTED;
}
STATIC EFI_STATUS EFIAPI Unload(EFI_HANDLE Child)
{
  assert(Child==(VOID *)4 && mAlive && !mStarts && !mUnloads);
  assert(mScenario==9 || (mLinuxRam && mScenario==32) || (mLinuxTail && mTailRejections==1) || mFailRelease || mAuditFailure>=5);
  mAlive=FALSE;mUnloads++;return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Locate(EFI_GUID *Guid, VOID *Registration, VOID **Out)
{assert(Guid==&gOppoSdStatusProtocolGuid && !Registration);*Out=&mSd;return EFI_SUCCESS;}
STATIC EFI_STATUS EFIAPI Handles(EFI_LOCATE_SEARCH_TYPE Type, EFI_GUID *Guid, VOID *Key,
                                UINTN *Count, EFI_HANDLE **Out)
{
  assert(Type==ByProtocol && Guid==&gEfiSimpleFileSystemProtocolGuid && !Key);
  *Count=2;*Out=AllocatePool(2*sizeof(EFI_HANDLE));
  (*Out)[0]=(VOID *)1;(*Out)[1]=(VOID *)2;return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Protocol(EFI_HANDLE Handle, EFI_GUID *Guid, VOID **Out)
{
  if(Guid==&gEfiLoadedImageProtocolGuid) {
    assert(Handle==(VOID *)4 && mLinuxRam && mAlive);
    mLoaded=(EFI_LOADED_IMAGE_PROTOCOL){.DeviceHandle=mScenario==32 ? (VOID *)1 : (VOID *)2};
    *Out=&mLoaded;
    return EFI_SUCCESS;
  }
  if(Guid==&gEfiDevicePathProtocolGuid) {*Out=Handle==(VOID *)1 ? &mOtherPath : &mSdPath;return EFI_SUCCESS;}
  // Internal/other storage must never be opened, even though it has a filesystem.
  assert(Handle==(VOID *)2 && Guid==&gEfiSimpleFileSystemProtocolGuid);
  *Out=&mFs;return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Volume(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *This, EFI_FILE_PROTOCOL **Root)
{assert(This==&mFs);*Root=&mRoot;return EFI_SUCCESS;}
STATIC EFI_STATUS EFIAPI Open(EFI_FILE_PROTOCOL *This, EFI_FILE_PROTOCOL **File,
                              CHAR16 *Name, UINT64 Mode, UINT64 Attributes)
{
  assert(This==&mRoot && Mode==EFI_FILE_MODE_READ && !Attributes && Name[0]=='\\');
  CheckBootName(Name);
  mOpens++;*File=&mFile;return mScenario==4 ? EFI_NOT_FOUND : EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Close(EFI_FILE_PROTOCOL *This)
{assert(This==&mFile || This==&mRoot);mCloses++;return EFI_SUCCESS;}
STATIC EFI_STATUS EFIAPI Read(EFI_FILE_PROTOCOL *This, UINTN *Bytes, VOID *Buffer)
{
  UINT8 *P=Buffer;assert(This==&mFile && *Bytes==4096);mReads++;
  memset(P,0,4096);P[0]='M';P[1]='Z';P[0x3c]=0x80;
  P[0x80]='P';P[0x81]='E';P[0x84]=0x64;P[0x85]=0xaa;
  P[0x98]=0x0b;P[0x99]=0x02;P[0xdc]=10;
  if(mScenario==1)memset(P+0x3c,0xff,4);
  if(mScenario==2)*Bytes=10;
  if(mScenario==3 || mScenario==15)P[0x84]=0x4c;
  if(mScenario==5)return EFI_CRC_ERROR;
  return EFI_SUCCESS;
}
int main(void)
{
  CheckTailMaps();
  CheckHighMaps();
  CheckRankMaps();
  CheckEdgeMaps();
  CheckSlotMaps();
  CheckPrefixMaps();
  CheckSspmMaps();
  gOppoSdDeviceGuid.Data1=1;
  mSdPath.Header.Type=HARDWARE_DEVICE_PATH;mSdPath.Header.SubType=HW_VENDOR_DP;
  mSdPath.Header.Length[0]=sizeof(mSdPath);mSdPath.Guid=gOppoSdDeviceGuid;
  mOtherPath=mSdPath;mOtherPath.Guid.Data1=2;
  mBoot.LocateProtocol=Locate;mBoot.LocateHandleBuffer=Handles;mBoot.HandleProtocol=Protocol;
  mBoot.LoadImage=Load;mBoot.StartImage=Start;mBoot.UnloadImage=Unload;
  mBoot.CreateEventEx=CreatePhase;mBoot.SignalEvent=SignalPhase;mBoot.CloseEvent=ClosePhase;
  mBoot.GetMemoryMap=MemoryMap;
  mFs.OpenVolume=Volume;mRoot.Open=Open;mRoot.Close=Close;mFile.Close=Close;mFile.Read=Read;
  UINTN cases=0;
#ifdef OPPO_LINUX_AUDIT_LAB
  for(mAuditFailure=0;mAuditFailure<=6;mAuditFailure++)
#endif
  for(UINTN mode=0;mode<MODES;mode++) for(mScenario=mode==3 ? 23 : 0;mScenario<=(mode>=2 ? BAD_QUERY : 32);mScenario++) {
    if((mode==3 && mScenario==32) || (mode==4 && mScenario!=7))continue;
#ifdef OPPO_LINUX_AUDIT_LAB
    if(mode<2 || (mAuditFailure && (mAuditFailure<4 || mode!=2 || mScenario!=7)))continue;
    mAuditStage=3;
#endif
    mFailRelease=mode==4;
    mReleaseCalls=0;
    mLinuxRam=mode!=0;
    mLinuxTail=mode>=2;
    mFailAfterLoad=mode==3;
    mTailRejections=0;
    cases++;
    mAllocations=mCloses=mOpens=mReads=mVerified=0;
    mPaths=mLoads=mStarts=mUnloads=0;mAlive=FALSE;mBootEnabled=mScenario>=7;
    mPhaseCreates=mPhaseSignals=mPhaseCloses=0;mPhaseGroup=NULL;mPhaseNotify=NULL;
    mEndOfDxe=mReadyToBoot=FALSE;
    memset(&mFlow,0,sizeof(mFlow));mFlowRecords=mMapCalls=0;
    mSd.Publish=mScenario==6 ? EFI_NOT_STARTED : EFI_SUCCESS;
    OppoSdReadLab(mScenario==14 ? NULL : (VOID *)3);
    assert(mAllocations==0 && !mAlive && mVerified==(mScenario==0 || (mScenario>=7 && mScenario!=15) ? 1U : 0U));
    assert(mCloses==(mScenario==6 ? 0U : mScenario==4 ? 1U : 2U));
    assert(mOpens==(mScenario==6 ? 0U : 1U));
    assert(mReads==((mScenario==4 || mScenario==6) ? 0U : 1U));
    assert(mPaths==((mScenario>=7 && mScenario<14) || mScenario>=16 ? 1U : 0U));
    BOOLEAN ReachedMap=(mScenario>=7 && mScenario<14 && mScenario!=10) || mScenario==16 || mScenario>=23;
    BOOLEAN WrongMedium=mLinuxRam && mScenario==32;
    BOOLEAN MapRejected=mLinuxTail && mScenario>=23 && !WrongMedium;
    BOOLEAN BeforeLoad=MapRejected && !mFailAfterLoad;
    if(mAuditFailure==4)BeforeLoad=TRUE;
    assert(mLoads==(ReachedMap && !BeforeLoad ? 1U : 0U));
    assert(mStarts==((mScenario==7 && !mFailRelease && !mAuditFailure) || mScenario==13 ||
                     (mScenario>=23 && !WrongMedium && !MapRejected) ? 1U : 0U));
    assert(mUnloads==(mScenario==9 || WrongMedium || mFailAfterLoad || mFailRelease || mAuditFailure>=5 ? 1U : 0U));
#ifdef OPPO_LINUX_HIGH_LAB
    assert(mReleaseCalls==(mLinuxTail && (mStarts || mFailRelease || mAuditFailure>=5) ? 1U : 0U));
#endif
#ifdef OPPO_LINUX_AUDIT_LAB
    assert(mAuditStage==(!ReachedMap || (MapRejected && !mFailAfterLoad) ? 3U :
                         !mReleaseCalls || mFailRelease ? 4U : mAuditFailure==5 ? 5U : 6U));
#endif
    assert(mTailRejections==(MapRejected ? 1U : 0U));
    if(MapRejected) {
      UINTN Calls=(mScenario<=26 || mScenario==BAD_QUERY) ? 1U : 2U;
      assert(mMapCalls==Calls+(BeforeLoad ? 0U : 2U));
      assert(mFlow.Stage==(BeforeLoad ? OPPO_BOOT_BEFORE_LOAD : OPPO_BOOT_LOAD_RETURNED));
      assert(mFlow.LoadStatus==(BeforeLoad ? EFI_NOT_STARTED : EFI_SUCCESS) && mFlow.StartStatus==EFI_NOT_STARTED);
    }
    if(ReachedMap)assert(mPhaseCreates==2 && mPhaseSignals==2 && mPhaseCloses==2);
    else if(mScenario<17)assert(mPhaseCreates==0 && mPhaseSignals==0 && mPhaseCloses==0);
    else {
      assert(mPhaseCreates==(mScenario<20 ? 1U : 2U));
      assert(mPhaseSignals==(mScenario==17 ? 0U : mScenario<=20 ? 1U : 2U));
      assert(mPhaseCloses==mPhaseSignals && !mLoads && !mStarts);
    }
    assert(mFlowRecords==(mStarts ? 4U : mLoads ? 2U : BeforeLoad ? 1U : 0U));
    if(mStarts)assert(mFlow.Stage==OPPO_BOOT_START_RETURNED && mFlow.StartStatus==(mScenario==13 ? EFI_SUCCESS : EFI_UNSUPPORTED));
    if(!ReachedMap)assert(!mMapCalls);
  }
  printf("SD EFI: %zu host scenarios. Standard and RAMLAB keep diagnostic snapshots. "
         "TAILS checks 31 tails, prefix exclusions, high SSMR, fixed SSPM and an absent low band. "
         "Bad maps prevent LoadImage or unload the child before StartImage.\n",(size_t)cases);
  return 0;
}
