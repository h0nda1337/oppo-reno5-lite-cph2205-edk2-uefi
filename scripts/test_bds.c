/* SPDX-License-Identifier: BSD-2-Clause */
/* Original BDS with synthetic services; no hardware, timer IRQ or real Shell. */
#include <PiDxe.h>
#include <assert.h>
#include <stdarg.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
STATIC BOOLEAN mHandoff;
#define _PCD_GET_MODE_BOOL_PcdNativeRamHandoffLab mHandoff
STATIC BOOLEAN mRamPage,mRamSweep,mRamGap,mRamTail;
#define _PCD_GET_MODE_BOOL_PcdNativeRamPageLab mRamPage
#define _PCD_GET_MODE_BOOL_PcdNativeRamSweepLab mRamSweep
#define _PCD_GET_MODE_BOOL_PcdNativeRamGapLab mRamGap
#define _PCD_GET_MODE_BOOL_PcdNativeRamTailLab mRamTail
STATIC BOOLEAN mLinuxRam,mLinuxTail;
#define _PCD_GET_MODE_BOOL_PcdNativeLinuxRamLab mLinuxRam
#define _PCD_GET_MODE_BOOL_PcdNativeLinuxTailLab mLinuxTail
STATIC BOOLEAN mSdRead,mSdBoot,mSdFast,mSdAcpi;
#define _PCD_GET_MODE_BOOL_PcdNativeSdReadLab mSdRead
#define _PCD_GET_MODE_BOOL_PcdNativeSdBootLab mSdBoot
#define _PCD_GET_MODE_BOOL_PcdNativeSdFastReadLab mSdFast
#define _PCD_GET_MODE_BOOL_PcdNativeSdAcpiBootLab mSdAcpi
STATIC BOOLEAN mAcpiLab;
STATIC BOOLEAN mAcpiInstall;
STATIC BOOLEAN mCpuLab;
#define _PCD_GET_MODE_BOOL_PcdNativeAcpiProfileLab mAcpiLab
#define _PCD_GET_MODE_BOOL_PcdNativeAcpiInstallLab mAcpiInstall
STATIC BOOLEAN mCpuStart;
#define _PCD_GET_MODE_BOOL_PcdNativeCpuStartLab mCpuStart
#define _PCD_GET_MODE_BOOL_PcdNativeCpuProfileLab mCpuLab
STATIC UINTN mAcpiCalls;
VOID OppoAcpiProbeLab(VOID) { assert(mAcpiLab);mAcpiCalls++; }
STATIC BOOLEAN mExtraMemory;
STATIC UINTN mMemoryCase;
STATIC UINTN mPlatformCalls,mSdCalls;
enum {
  TailOk=8, TailMissingHob, TailShortHob, TailDuplicateHob, TailVerifyError,
  TailShortPlan, TailPartial, TailHigh, TailOccupied, TailExcluded, TailEnd
};
STATIC UINTN mAuditFailure;
STATIC BOOLEAN SweepSucceeded(VOID) {
  return mMemoryCase==TailOk && mAuditFailure!=1 && mAuditFailure!=2;
}
STATIC UINTN mTailStalls,mHobCalls,mVerifyCalls,mExclusionCalls;
#ifdef OPPO_LINUX_HIGH_LAB
STATIC UINTN mReturnStalls;
#endif
EFI_STATUS OppoAcpiPrepareForOs(VOID) {assert(mSdAcpi && mSdCalls==0);mPlatformCalls++;return mMemoryCase==6?EFI_COMPROMISED_DATA:EFI_SUCCESS;}
VOID OppoSdReadLab(EFI_HANDLE Parent)
{
  assert(Parent==(EFI_HANDLE)(UINTN)0x100 && mPlatformCalls==1);
  if(mLinuxTail)assert(mMemoryCase==TailOk && mVerifyCalls==1 && mTailStalls==50);
  mSdCalls++;
}
#define _PCD_GET_MODE_BOOL_PcdNativeExtraMemoryLab mExtraMemory
STATIC CONST CHAR16 mVendorName[] = L"CPH2205 EDK2 Project";
STATIC CONST CHAR16 *mNameSource = mVendorName;
STATIC UINTN mNameBytes = sizeof(mVendorName);
STATIC UINT32 mRevision = 1;
STATIC BOOLEAN mNoRuntime, mCrcError;
STATIC UINTN mCrcCalls, mRuntimeCopies, mCopyFrees;
STATIC CHAR16 mRuntimeName[100];
#define _PCD_GET_MODE_PTR_PcdFirmwareVendor mNameSource
#define _PCD_GET_MODE_SIZE_PcdFirmwareVendor mNameBytes
#define _PCD_GET_MODE_32_PcdFirmwareRevision mRevision
#include "../OppoReno5LitePkg/Drivers/OppoBdsDxe/OppoBdsDxe.c"

EFI_GUID gEfiBdsArchProtocolGuid, gEfiGraphicsOutputProtocolGuid;
EFI_GUID gEfiSimpleTextOutProtocolGuid, gEfiFirmwareVolume2ProtocolGuid;
EFI_GUID gEfiHiiDatabaseProtocolGuid, gEfiHiiFontProtocolGuid, gEfiHiiStringProtocolGuid;
STATIC EFI_BOOT_SERVICES mBoot;
STATIC EFI_RUNTIME_SERVICES mRuntime;
STATIC EFI_SYSTEM_TABLE mSystem;
EFI_BOOT_SERVICES *gBS=&mBoot;
EFI_RUNTIME_SERVICES *gRT=&mRuntime;
EFI_SYSTEM_TABLE *gST=&mSystem;
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL mGop;
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE mMode;
STATIC EFI_GRAPHICS_OUTPUT_MODE_INFORMATION mInfo;
STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL mOut;
STATIC EFI_SIMPLE_TEXT_OUTPUT_MODE mTextMode;
STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL mIn;
STATIC EFI_FIRMWARE_VOLUME2_PROTOCOL mVolume;
STATIC EFI_DEVICE_PATH_PROTOCOL mPath;
STATIC jmp_buf mReturn;
STATIC EFI_EVENT_NOTIFY mNotify;
STATIC UINT64 mCounter;
STATIC UINTN mScenario, mAllocated, mFreed, mStarts, mUnloads, mClosed;
STATIC BOOLEAN mTimerAttempted, mSetTimer, mApplicationAlive, mEventFired;
STATIC UINTN mModeSets, mClears;
STATIC BOOLEAN ExpectConsole(VOID) { return mScenario<5 || mScenario==12; }
STATIC BOOLEAN ExpectShellStart(VOID) { return !mAcpiLab && !mSdRead && (ExpectConsole() || mHandoff); }

#ifdef OPPO_LINUX_AUDIT_LAB
STATIC UINTN mAuditStage;
CONST CHAR8 *OppoAuditStage(EFI_SYSTEM_TABLE *St, UINT32 Stage, UINT64 *At)
{
  assert(St==gST && At && mLinuxTail && !mSdCalls && mExclusionCalls==1);
  assert(Stage==++mAuditStage && Stage<=3);
  assert(mVerifyCalls==(Stage>1) && mPlatformCalls==(Stage==3));
  assert(Stage==1 || mMemoryCase==TailOk);
  return Stage==mAuditFailure ? "injected audit failure" : NULL;
}
#endif
EFI_GUID gOppoRamSweepPlanGuid;
STATIC struct { EFI_HOB_GUID_TYPE Header; OPPO_ADDITIONAL_MEMORY_PLAN Plan; } mTailHob;
VOID *EFIAPI GetFirstGuidHob(CONST EFI_GUID *Guid)
{
  assert(mLinuxTail && Guid==&gOppoRamSweepPlanGuid && mSdCalls==0);
  mHobCalls++;
  if(mMemoryCase==TailMissingHob)return NULL;
  mTailHob.Header.Header.HobLength=sizeof(mTailHob)-(mMemoryCase==TailShortHob?8:0);
  mTailHob.Plan.Count=OPPO_RAM_TAIL_COUNT;
  mTailHob.Plan.TotalBytes=OPPO_RAM_TAIL_COUNT*OPPO_RAM_TAIL_BYTES;
  if(mMemoryCase==TailShortPlan)mTailHob.Plan.TotalBytes-=EFI_PAGE_SIZE;
  for(UINTN i=0;i<OPPO_RAM_TAIL_COUNT;i++)mTailHob.Plan.Free[i]=OppoRamTail(i);
  return &mTailHob;
}
VOID *EFIAPI GetNextGuidHob(CONST EFI_GUID *Guid,CONST VOID *Start)
{
  assert(Guid==&gOppoRamSweepPlanGuid && Start==&mTailHob+1);
  return mMemoryCase==TailDuplicateHob?&mTailHob:NULL;
}
CONST CHAR8 *OppoCheckLinuxRamExclusions(EFI_SYSTEM_TABLE *System,UINT64 *Last)
{
  assert(System==&mSystem && mLinuxTail && !mSdCalls && mHobCalls==1 && !mVerifyCalls && Last);
  mExclusionCalls++;
  if(mMemoryCase!=TailExcluded)return NULL;
  *Last=0x91600000;
  return "excluded MMU";
}
#ifdef OPPO_LINUX_HIGH_LAB
CONST CHAR8 *OppoVerifyRamHigh(EFI_SYSTEM_TABLE *System,CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
#else
CONST CHAR8 *OppoVerifyRamTails(EFI_SYSTEM_TABLE *System,CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
#endif
                               OPPO_RAM_SWEEP_RESULT *Result)
{
  assert(System==&mSystem && mLinuxTail && !mSdCalls && mHobCalls==1 && Result);
  mVerifyCalls++;
  memset(Result,0,sizeof(*Result));
  if(mMemoryCase>=TailMissingHob && mMemoryCase<=TailDuplicateHob) {
    assert(Plan==NULL);
    return "INVALID HOB";
  }
  assert(Plan==&mTailHob.Plan && (mMemoryCase==TailShortPlan || Plan->TotalBytes==310ULL*SIZE_1MB));
  Result->VerifiedLowBytes=Plan->TotalBytes;
  if(mMemoryCase==TailPartial)Result->VerifiedLowBytes-=EFI_PAGE_SIZE;
#ifdef OPPO_LINUX_HIGH_LAB
#ifdef OPPO_LINUX_RANK_LAB
  Result->VerifiedLowBytes+=OPPO_RANK_WINDOW_SIZE;
#ifdef OPPO_LINUX_PREFIX_LAB
  Result->VerifiedLowBytes+=182400ULL*1024;
#endif
#endif
  Result->VerifiedHighBytes=OPPO_HIGH_GAP_SIZE-(mMemoryCase==TailHigh?EFI_PAGE_SIZE:0);
#ifdef OPPO_LINUX_EDGE_LAB
  Result->VerifiedLowBytes+=40*1024;
#ifdef OPPO_LINUX_SLOT_LAB
  Result->VerifiedLowBytes+=36864*1024;
#endif
  Result->VerifiedHighBytes+=16108*1024;
#endif
#else
  if(mMemoryCase==TailHigh)Result->VerifiedHighBytes=EFI_PAGE_SIZE;
#endif
  if(mMemoryCase==TailOccupied)Result->OccupiedBytes=EFI_PAGE_SIZE;
  return mMemoryCase==TailVerifyError?"RELEASE FAILED":NULL;
}
// A Linux tail boot must never dispatch an isolated RAM diagnostic instead.
CONST CHAR8 *OppoVerifyRamPlan(EFI_SYSTEM_TABLE *System,CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
                              OPPO_RAM_SWEEP_RESULT *Result)
{ (VOID)System;(VOID)Plan;(VOID)Result;abort(); }
CONST CHAR8 *OppoVerifyRamGaps(EFI_SYSTEM_TABLE *System,CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan,
                              OPPO_RAM_SWEEP_RESULT *Result)
{ (VOID)System;(VOID)Plan;(VOID)Result;abort(); }
CONST CHAR8 *OppoVerifyRamPages(EFI_SYSTEM_TABLE *System,OPPO_RAM_PAGE_RESULT *Result)
{ (VOID)System;(VOID)Result;abort(); }
UINTN EFIAPI UnicodeSPrint(CHAR16 *Buffer, UINTN Bytes, CONST CHAR16 *Format, ...)
{
  assert(mLinuxTail && Format && Buffer && Bytes>=sizeof(CHAR16));
  Buffer[0]=0;
  return 0;
}

BOOLEAN EFIAPI DebugPrintEnabled(VOID) { return TRUE; }
BOOLEAN EFIAPI DebugPrintLevelEnabled(UINTN Level) { (VOID)Level;return TRUE; }
VOID EFIAPI DebugPrint(UINTN Level, CONST CHAR8 *Format, ...) { (VOID)Level;(VOID)Format; }
BOOLEAN EFIAPI ArmGetInterruptState(VOID) { return TRUE; }
UINT64 EFIAPI GetPerformanceCounter(VOID) { return mCounter; }
UINT64 EFIAPI GetPerformanceCounterProperties(UINT64 *First, UINT64 *Last)
{
  *First=mScenario==4?MAX_UINT64:0;*Last=mScenario==4?0:MAX_UINT64;return 13000000;
}
VOID *EFIAPI CopyMem(VOID *Dest, CONST VOID *Src, UINTN Size)
{ return memcpy(Dest,Src,Size); }
INTN EFIAPI CompareMem(CONST VOID *A, CONST VOID *B, UINTN Size)
{ return memcmp(A,B,Size); }
VOID *EFIAPI AllocateRuntimeCopyPool(UINTN Size, CONST VOID *Src)
{
  if (mNoRuntime) return NULL;
  assert(Size==sizeof mRuntimeName && Src);
  ++mRuntimeCopies;
  return memcpy(mRuntimeName,Src,Size);
}
STATIC VOID *Allocate(UINTN Bytes) { VOID *p=malloc(Bytes);assert(p);mAllocated++;return p; }
VOID EFIAPI FreePool(VOID *p)
{
  if (p==mRuntimeName) { ++mCopyFrees; return; }
  assert(p);mFreed++;free(p);
}
UINT16 EFIAPI SetDevicePathNodeLength(VOID *Node, UINTN Length)
{
  assert(Node && Length<=MAX_UINT16);EFI_DEVICE_PATH_PROTOCOL *Path=Node;
  Path->Length[0]=(UINT8)Length;Path->Length[1]=(UINT8)(Length>>8);return (UINT16)Length;
}
EFI_DEVICE_PATH_PROTOCOL *EFIAPI DevicePathFromHandle(EFI_HANDLE Handle)
{ assert(Handle==(EFI_HANDLE)(UINTN)2);return &mPath; }
EFI_DEVICE_PATH_PROTOCOL *EFIAPI AppendDevicePathNode(CONST EFI_DEVICE_PATH_PROTOCOL *Path,
                                                    CONST EFI_DEVICE_PATH_PROTOCOL *Node)
{
  assert(Path==&mPath && Node->Type==MEDIA_DEVICE_PATH && Node->SubType==MEDIA_PIWG_FW_FILE_DP);
  assert(memcmp(&((CONST MEDIA_FW_VOL_FILEPATH_DEVICE_PATH *)Node)->FvFileName,
                mHandoff ? &mRamFile : &mShellFile, sizeof(EFI_GUID))==0);
  EFI_DEVICE_PATH_PROTOCOL *copy=Allocate(sizeof(MEDIA_FW_VOL_FILEPATH_DEVICE_PATH)+4);
  memcpy(copy,Node,sizeof(MEDIA_FW_VOL_FILEPATH_DEVICE_PATH));return copy;
}
STATIC EFI_STATUS EFIAPI Locate(EFI_GUID *Guid, VOID *Registration, VOID **Interface)
{
  assert(Registration==NULL);
  if(Guid==&gEfiGraphicsOutputProtocolGuid)*Interface=&mGop;
  else if(Guid==&gEfiHiiDatabaseProtocolGuid || Guid==&gEfiHiiFontProtocolGuid || Guid==&gEfiHiiStringProtocolGuid)
    *Interface=(VOID *)(UINTN)4;
  else return EFI_NOT_FOUND;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI LocateHandles(EFI_LOCATE_SEARCH_TYPE Kind, EFI_GUID *Guid,
                                      VOID *Key, UINTN *Count, EFI_HANDLE **Handles)
{
  assert(Key==NULL);*Count=Kind==AllHandles?2:1;*Handles=Allocate(*Count*sizeof(EFI_HANDLE));
  if(Kind==AllHandles) { (*Handles)[0]=(EFI_HANDLE)(UINTN)1;(*Handles)[1]=(EFI_HANDLE)(UINTN)2; }
  else { assert(Guid==&gEfiGraphicsOutputProtocolGuid || Guid==&gEfiFirmwareVolume2ProtocolGuid);
    (*Handles)[0]=(EFI_HANDLE)(UINTN)(Guid==&gEfiGraphicsOutputProtocolGuid?1:2); }
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI HandleProtocol(EFI_HANDLE Handle, EFI_GUID *Guid, VOID **Interface)
{
  if(Handle==(EFI_HANDLE)(UINTN)1 && Guid==&gEfiSimpleTextOutProtocolGuid)*Interface=&mOut;
  else if(Handle==(EFI_HANDLE)(UINTN)2 && Guid==&gEfiFirmwareVolume2ProtocolGuid)*Interface=&mVolume;
  else return EFI_NOT_FOUND;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Connect(EFI_HANDLE Handle, EFI_HANDLE *Drivers,
                                 EFI_DEVICE_PATH_PROTOCOL *Path, BOOLEAN Recursive)
{ assert(mTimerAttempted && Handle && Drivers==NULL && Path==NULL && Recursive);return EFI_SUCCESS; }
STATIC EFI_STATUS EFIAPI Create(UINT32 Type, EFI_TPL Tpl, EFI_EVENT_NOTIFY Notify,
                               VOID *Context, EFI_EVENT *Event)
{
  assert(Type==(EVT_TIMER|EVT_NOTIFY_SIGNAL) && Tpl==TPL_CALLBACK && Context==NULL);
  mTimerAttempted=TRUE;if(mScenario==1 || mScenario==3)return EFI_OUT_OF_RESOURCES;
  *Event=(EFI_EVENT)(UINTN)5;mNotify=Notify;return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI SetTimer(EFI_EVENT Event, EFI_TIMER_DELAY Type, UINT64 Ticks)
{
  assert(Event==(EFI_EVENT)(UINTN)5 && Type==TimerRelative && Ticks==(mExtraMemory ? 1800ULL : 90ULL)*10000000);
  if(mScenario==2)return EFI_DEVICE_ERROR;
  mSetTimer=TRUE;return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Close(EFI_EVENT Event)
{ assert(Event==(EFI_EVENT)(UINTN)5);mClosed++;return EFI_SUCCESS; }
STATIC EFI_STATUS EFIAPI Watchdog(UINTN Seconds, UINT64 Code, UINTN Bytes, CHAR16 *Data)
{ assert(Seconds==0 && Code==0 && Bytes==0 && Data==NULL);return EFI_SUCCESS; }
STATIC EFI_STATUS EFIAPI Clear(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This)
{
  assert(This==&mOut && mModeSets==1 && This->Mode->Mode==2);
  mClears++;return mScenario==6?EFI_DEVICE_ERROR:EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Query(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Mode,
                              UINTN *Columns, UINTN *Rows)
{
  assert(This==&mOut && Mode<5);
  if(mScenario==10 || Mode==3)return EFI_UNSUPPORTED;
  if(mScenario==11) {*Columns=MAX_UINTN;*Rows=MAX_UINTN;return EFI_SUCCESS;}
  *Columns=Mode==2?135:80;*Rows=Mode==2?126:Mode==1?50:25;
  if(Mode==4)*Rows=0;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI SetMode(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Mode)
{
  assert(This==&mOut && Mode==2 && mClears==0);
  assert(This->Mode->Mode==(mScenario==12?2:-1));
  mModeSets++;
  if(mScenario==5)return EFI_DEVICE_ERROR;
  if(mScenario==13)return EFI_SUCCESS; /* Broken producer did not activate it. */
  This->Mode->Mode=(INT32)Mode;return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Output(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, CHAR16 *Text)
{ assert(This==&mOut && Text);return EFI_SUCCESS; }
STATIC EFI_STATUS EFIAPI Blt(EFI_GRAPHICS_OUTPUT_PROTOCOL *This, EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Pixel,
 EFI_GRAPHICS_OUTPUT_BLT_OPERATION Operation, UINTN X, UINTN Y, UINTN Dx, UINTN Dy, UINTN W, UINTN H, UINTN Delta)
{
  assert(This==&mGop && Pixel->Red==255 && Pixel->Green==255 && Pixel->Blue==0);
  assert(Operation==EfiBltVideoFill && X==0 && Y==0 && Dx==0 && Dy==256 && W==1080 && H==24 && Delta==0);
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Crc(VOID *Data, UINTN Bytes, UINT32 *Result)
{
  EFI_SYSTEM_TABLE *table=Data;
  assert(table && Bytes==sizeof(mSystem) && !table->Hdr.CRC32);
  assert(table->FirmwareVendor==mRuntimeName && table->FirmwareRevision==1);
  ++mCrcCalls;
  if(mCrcError) return EFI_DEVICE_ERROR;
  *Result=0x1234;return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI ReadSection(CONST EFI_FIRMWARE_VOLUME2_PROTOCOL *This, CONST EFI_GUID *File,
 EFI_SECTION_TYPE Type, UINTN Instance, VOID **Buffer, UINTN *Bytes, UINT32 *Authentication)
{
  assert(This==&mVolume && memcmp(File,mHandoff ? &mRamFile : &mShellFile,sizeof(*File))==0 && Type==EFI_SECTION_PE32 && Instance==0);
  *Buffer=Allocate(16);*Bytes=16;*Authentication=0;return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Load(BOOLEAN Policy, EFI_HANDLE Parent, EFI_DEVICE_PATH_PROTOCOL *Path,
                              VOID *Source, UINTN Bytes, EFI_HANDLE *Image)
{
  assert(!Policy && Parent==(EFI_HANDLE)(UINTN)0x100 && Path && Source && Bytes==16);
  if (!mHandoff) assert(mModeSets==1 && mClears==1 && gST->ConOut==&mOut && mTextMode.Mode==2);
  *Image=(EFI_HANDLE)(UINTN)3;mApplicationAlive=TRUE;return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Start(EFI_HANDLE Image, UINTN *Bytes, CHAR16 **Data)
{
  assert(Image==(EFI_HANDLE)(UINTN)3 && mApplicationAlive && Bytes==NULL && Data==NULL);
  mStarts++;mApplicationAlive=FALSE; /* Match the generic core's application lifecycle. */
  return EFI_UNSUPPORTED;
}
STATIC EFI_STATUS EFIAPI Unload(EFI_HANDLE Image)
{ (VOID)Image;mUnloads++;assert(mApplicationAlive);return EFI_SUCCESS; }
STATIC VOID EFIAPI Reset(EFI_RESET_TYPE Type, EFI_STATUS Status, UINTN Bytes, VOID *Data)
{
  assert(Type==EfiResetCold && Status==EFI_SUCCESS && Bytes==0 && Data==NULL);
  assert(mStarts==(ExpectShellStart()?1U:0U) && mUnloads==0 && mFreed==mAllocated);
  longjmp(mReturn,1);
}
STATIC EFI_STATUS EFIAPI Stall(UINTN Microseconds)
{
  assert(Microseconds==100000);
  if(mLinuxTail && mTailStalls<(SweepSucceeded()?50U:600U)) {
    assert(!mSdCalls && !mPlatformCalls && mExclusionCalls==1);
    assert(mVerifyCalls==(UINTN)(mMemoryCase!=TailExcluded && mAuditFailure!=1));
    mTailStalls++;
    return EFI_SUCCESS;
  }
#ifdef OPPO_LINUX_HIGH_LAB
  if(SweepSucceeded() && mScenario!=0 && mScenario!=4) {
    assert(++mReturnStalls<=600);
    return EFI_SUCCESS;
  }
#endif
  if(mScenario==0 || mScenario==4) { assert(mSetTimer && mNotify);mEventFired=TRUE;mNotify((EFI_EVENT)(UINTN)5,NULL); }
  mCounter=mCounterStart+mCounterTicks;return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Install(EFI_HANDLE *Handle, ...)
{
  va_list Args;va_start(Args,Handle);assert(va_arg(Args,EFI_GUID *)==&gEfiBdsArchProtocolGuid);
  assert(va_arg(Args,VOID *)==&mBds && va_arg(Args,VOID *)==NULL);va_end(Args);
  *Handle=(EFI_HANDLE)(UINTN)6;return EFI_SUCCESS;
}
STATIC VOID VendorTests(void)
{
  mSystem.Hdr.Signature=EFI_SYSTEM_TABLE_SIGNATURE;
  mSystem.Hdr.HeaderSize=sizeof mSystem;
  mSystem.Hdr.CRC32=0xd5;
  mNoRuntime=TRUE;
  assert(PublishFirmwareIdentity()==EFI_OUT_OF_RESOURCES);
  mNoRuntime=FALSE;
  mSystem.Hdr.HeaderSize--;
  assert(PublishFirmwareIdentity()==EFI_COMPROMISED_DATA);
  mSystem.Hdr.HeaderSize++;
  mSystem.Hdr.Signature^=1;
  assert(PublishFirmwareIdentity()==EFI_COMPROMISED_DATA);
  mSystem.Hdr.Signature^=1;
  mNameSource=NULL;
  assert(PublishFirmwareIdentity()==EFI_COMPROMISED_DATA);
  mNameSource=mVendorName;
  mRevision=0;
  assert(PublishFirmwareIdentity()==EFI_COMPROMISED_DATA);
  mRevision=1;
  CONST UINTN bad_sizes[]={0,2,3,7,sizeof mVendorName-2,202};
  for(UINTN i=0;i<ARRAY_SIZE(bad_sizes);i++) {
    mNameBytes=bad_sizes[i];
    assert(PublishFirmwareIdentity()==EFI_COMPROMISED_DATA);
  }
  mNameBytes=sizeof mVendorName;
  assert(!mRuntimeCopies && !mCopyFrees && !mCrcCalls);
  mCrcError=TRUE;
  assert(PublishFirmwareIdentity()==EFI_DEVICE_ERROR);
  assert(!mSystem.FirmwareVendor && !mSystem.FirmwareRevision && mSystem.Hdr.CRC32==0xd5);
  assert(mRuntimeCopies==1 && mCopyFrees==1 && mCrcCalls==1);
  mCrcError=FALSE;
  assert(PublishFirmwareIdentity()==EFI_SUCCESS);
  assert(PublishFirmwareIdentity()==EFI_COMPROMISED_DATA);
  assert(mRuntimeCopies==2 && mCrcCalls==2 && mSystem.FirmwareVendor==mRuntimeName);
  assert(mSystem.FirmwareRevision==1 && mSystem.Hdr.CRC32==0x1234);
  assert(!memcmp(mRuntimeName,mVendorName,sizeof mVendorName));
  for (UINTN i=ARRAY_SIZE(mVendorName);i<100;i++) assert(!mRuntimeName[i]);
#ifdef OPPO_LINUX_AUDIT_LAB
  OPPO_AUDIT_STATE state={0};
  state.RuntimeCount=1;
  state.Runtime[0].Type=EfiRuntimeServicesData;
  state.Runtime[0].Base=(UINTN)mRuntimeName;
  state.Runtime[0].Size=sizeof mRuntimeName;
  assert(OppoAuditIdentity(gST,&state));
  mSystem.FirmwareVendor=(VOID *)(UINTN)1;
  assert(!OppoAuditIdentity(gST,&state));
  mSystem.FirmwareVendor=mRuntimeName;
  mSystem.FirmwareRevision++;
  assert(!OppoAuditIdentity(gST,&state));
  mSystem.FirmwareRevision--;
  state.Runtime[0].Type=EfiRuntimeServicesCode;
  assert(!OppoAuditIdentity(gST,&state));
  state.Runtime[0].Type=EfiRuntimeServicesData;
  state.Runtime[0].Size--;
  assert(!OppoAuditIdentity(gST,&state));
  state.Runtime[0].Size=MAX_UINT64;
  assert(!OppoAuditIdentity(gST,&state));
  state.Runtime[0].Size=sizeof mRuntimeName;
  state.Runtime[0].Base++;
  assert(!OppoAuditIdentity(gST,&state));
  state.Runtime[0].Base--;
  for (UINTN i=0;i<sizeof mRuntimeName;i++) {
    ((UINT8*)mRuntimeName)[i]^=1;
    assert(!OppoAuditIdentity(gST,&state));
    ((UINT8*)mRuntimeName)[i]^=1;
  }
  mSystem.Hdr.CRC32^=1;
  assert(!OppoAuditIdentity(gST,&state));
  mSystem.Hdr.CRC32^=1;
  mCrcError=TRUE;
  assert(!OppoAuditIdentity(gST,&state));
  mCrcError=FALSE;
  assert(OppoAuditIdentity(gST,&state));
#endif
  memset(&mSystem,0,sizeof mSystem);
}
int main(void)
{
  mBoot.LocateProtocol=Locate;mBoot.LocateHandleBuffer=LocateHandles;mBoot.HandleProtocol=HandleProtocol;
  mBoot.ConnectController=Connect;mBoot.CreateEvent=Create;mBoot.SetTimer=SetTimer;mBoot.CloseEvent=Close;
  mBoot.SetWatchdogTimer=Watchdog;mBoot.CalculateCrc32=Crc;mBoot.LoadImage=Load;mBoot.StartImage=Start;
  mBoot.UnloadImage=Unload;mBoot.Stall=Stall;mBoot.InstallMultipleProtocolInterfaces=Install;
  mRuntime.ResetSystem=Reset;mGop.Mode=&mMode;mGop.Blt=Blt;mMode.Info=&mInfo;
  mInfo.HorizontalResolution=1080;mInfo.VerticalResolution=2400;
  mOut.ClearScreen=Clear;mOut.OutputString=Output;mOut.QueryMode=Query;mOut.SetMode=SetMode;
  mVolume.ReadSection=ReadSection;
  VendorTests();
#ifdef OPPO_LINUX_HIGH_LAB
  const UINTN first=TailOk;
#else
  const UINTN first=0;
#endif
  STATIC UINTN cases;
#ifdef OPPO_LINUX_AUDIT_LAB
  for(mAuditFailure=0;mAuditFailure<=3;mAuditFailure++)
#endif
  for(mMemoryCase=first;mMemoryCase<TailEnd;mMemoryCase++)for(mScenario=0;mScenario<14;mScenario++) {
    if(mAuditFailure && mMemoryCase!=TailOk)continue;
    cases++;
#ifdef OPPO_LINUX_AUDIT_LAB
    mAuditStage=0;
#endif
    mHandoff=(BOOLEAN)(mMemoryCase==7);
    mLinuxRam=mLinuxTail=(BOOLEAN)(mMemoryCase>=TailOk);
    mTailStalls=mHobCalls=mVerifyCalls=mExclusionCalls=0;
#ifdef OPPO_LINUX_HIGH_LAB
    mReturnStalls=0;
#endif
    mSdRead=mSdBoot=mSdFast=mSdAcpi=(BOOLEAN)(mMemoryCase==5 || mMemoryCase==6 || mLinuxTail);
    mExtraMemory=(BOOLEAN)(mMemoryCase==1 || mSdAcpi);
    mAcpiLab=(BOOLEAN)(mMemoryCase>=2 && mMemoryCase<=4);
    mPlatformCalls=mSdCalls=0;
    mAcpiInstall=(BOOLEAN)(mMemoryCase==3);mAcpiCalls=0;
    mCpuLab=(BOOLEAN)(mMemoryCase==4);
    mAllocated=mFreed=mStarts=mUnloads=mClosed=0;
    mModeSets=mClears=0;mOut.Mode=&mTextMode;mTextMode.Mode=-1;mTextMode.MaxMode=5;
    if(mScenario==7)mTextMode.MaxMode=0;
    if(mScenario==8)mOut.Mode=NULL;
    if(mScenario==9)mTextMode.MaxMode=129;
    if(mScenario==12)mTextMode.Mode=2; /* Preferred index, rendering not initialized. */
    mTimerAttempted=mSetTimer=mApplicationAlive=mEventFired=FALSE;mNotify=NULL;
    mCounter=mScenario==3?MAX_UINT64-10:100;mSystem.ConIn=&mIn;mSystem.ConOut=NULL;mSystem.StdErr=NULL;
    mSystem.Hdr.Signature=EFI_SYSTEM_TABLE_SIGNATURE;
    mSystem.FirmwareVendor=NULL;mSystem.FirmwareRevision=0;
    mCrcCalls=mRuntimeCopies=mCopyFrees=0;
    mSystem.Hdr.HeaderSize=sizeof(mSystem);
    assert(OppoBdsEntry((EFI_HANDLE)(UINTN)0x100,&mSystem)==EFI_SUCCESS);
    if(setjmp(mReturn)==0)mBds.Entry(&mBds);
    assert(mRuntimeCopies==1 && !mCopyFrees && mCrcCalls==2);
    assert(mSystem.FirmwareVendor==mRuntimeName && mSystem.FirmwareRevision==1);
    assert(mTimerAttempted && mStarts==(ExpectShellStart()?1U:0U) && mUnloads==0 && mFreed==mAllocated);
    assert((mSystem.ConOut==&mOut)==ExpectConsole());
    assert(mAcpiCalls==((mAcpiLab && ExpectConsole())?1U:0U));
    assert(mHobCalls==(UINTN)mLinuxTail && mExclusionCalls==(UINTN)mLinuxTail);
    assert(mVerifyCalls==(UINTN)(mLinuxTail && mMemoryCase!=TailExcluded && mAuditFailure!=1));
    assert(mTailStalls==(mLinuxTail?(SweepSucceeded()?50U:600U):0U));
    assert(mPlatformCalls==((mSdAcpi && (mMemoryCase<TailOk || SweepSucceeded()) && ExpectConsole())?1U:0U));
    assert(mSdCalls==(((mMemoryCase==5 || SweepSucceeded()) && !mAuditFailure && ExpectConsole())?1U:0U));
    assert(mClears==(ExpectConsole() || mScenario==6?1U:0U));
    assert(mModeSets==(mScenario<=6 || mScenario>=12?1U:0U));
    assert(mEventFired==((mMemoryCase<TailOk || SweepSucceeded()) && (mScenario==0 || mScenario==4)));
#ifdef OPPO_LINUX_HIGH_LAB
    assert(mReturnStalls==((SweepSucceeded() && !mEventFired) ? 600U : 0U));
#endif
#ifdef OPPO_LINUX_AUDIT_LAB
    assert(mAuditStage==(mMemoryCase==TailExcluded ? 0U :
                         mMemoryCase!=TailOk || mAuditFailure==1 ? 1U :
                         mAuditFailure==2 || !ExpectConsole() ? 2U : 3U));
#endif
    assert(mClosed==(mScenario==2?1U:0U));
    assert(mCounterDeadlineReady==(mScenario!=4) && mSystem.Hdr.CRC32==0x1234);
    if(mCounterDeadlineReady)assert(mCounterTicks==13000000ULL*(mExtraMemory ? 1800ULL : 90ULL));
  }
  mHandoff=mLinuxRam=mLinuxTail=FALSE;
#ifdef OPPO_LINUX_HIGH_LAB
  assert(!LabIdentityValid());
  mAcpiLab=mCpuLab=mAcpiInstall=FALSE;
  mSdRead=mSdBoot=mSdFast=mSdAcpi=mExtraMemory=TRUE;
  assert(!LabIdentityValid());
#else
  mSdRead=mSdBoot=mSdFast=mSdAcpi=FALSE;
  mCpuLab=TRUE;
  mAcpiLab=TRUE;mExtraMemory=TRUE;assert(!LabIdentityValid());
  mAcpiLab=FALSE;mExtraMemory=FALSE;assert(!LabIdentityValid());
  mAcpiLab=TRUE;mAcpiInstall=TRUE;assert(!LabIdentityValid());
  mAcpiInstall=FALSE;assert(LabIdentityValid());
  mAcpiLab=mCpuLab=FALSE;mSdRead=mSdBoot=mSdFast=mSdAcpi=mExtraMemory=TRUE;
  assert(LabIdentityValid());
  BOOLEAN *required[]={&mSdRead,&mSdBoot,&mSdFast,&mExtraMemory};
  for(UINTN i=0;i<ARRAY_SIZE(required);i++){*required[i]=FALSE;assert(!LabIdentityValid());*required[i]=TRUE;}
  BOOLEAN *denied[]={&mAcpiLab,&mAcpiInstall,&mCpuLab};
  for(UINTN i=0;i<ARRAY_SIZE(denied);i++){*denied[i]=TRUE;assert(!LabIdentityValid());*denied[i]=FALSE;}
#endif
  mLinuxRam=mLinuxTail=TRUE;
  assert(LabIdentityValid());
  BOOLEAN *tailRequired[]={&mLinuxRam,&mSdAcpi,&mSdRead,&mSdBoot,&mSdFast,&mExtraMemory};
  for(UINTN i=0;i<ARRAY_SIZE(tailRequired);i++) {
    *tailRequired[i]=FALSE;assert(!LabIdentityValid());*tailRequired[i]=TRUE;
  }
  BOOLEAN *tailDenied[]={&mAcpiLab,&mAcpiInstall,&mCpuLab,&mCpuStart,&mHandoff,&mRamPage,&mRamSweep,&mRamGap,&mRamTail};
  for(UINTN i=0;i<ARRAY_SIZE(tailDenied);i++) {
    *tailDenied[i]=TRUE;assert(!LabIdentityValid());*tailDenied[i]=FALSE;
  }
  printf("Original BDS: %u host scenarios including Linux tail verification before SD, embedded EFI app, ACPI, console, deadlines and incompatible modes. No hardware test.\n",(unsigned)cases);
  return 0;
}
