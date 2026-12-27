/* SPDX-License-Identifier: BSD-2-Clause */
#include "DisplayProbe.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  UINT32 Reads, FailAt, Writes, SourceReads;
  BOOLEAN AllGated, Captured, Changed, Race, BadReadback, WriteError;
  UINT64 BadAddress;
  BOOLEAN Waited, Recovery, Reassert, Stalled, DropBlend;
  UINT32 Pitch, OnlyAfter, Flip;
} MODEL;
static EFI_STATUS EFIAPI read32(VOID *context, UINT64 address, UINT32 *value)
{
  MODEL *m = context;
  m->Reads++;
  if (m->FailAt && m->Reads == m->FailAt) return EFI_DEVICE_ERROR;
  if (m->Captured) {
    /* Only gate bits20..22 model the photo; unrelated clock bits are synthetic. */
    if (address == 0x14000100) *value = 0x334fffe0U;
    else {
      assert(address >= 0x14008000 && address < 0x1400a000 && !(address & 3));
      UINT32 bank=(UINT32)((address-0x14008000)/0x1000), offset=(UINT32)(address&0xfff);
      switch(offset) {
        case 0x00c: *value=1; break;
        case 0x02c:
          *value=bank==0 ? (m->Changed ? 0x10U : 0x12U) : 1U;
          if (bank==0) {
            m->SourceReads++;
            if (m->Race && m->SourceReads==3) *value^=1;
            if (m->BadReadback && m->Changed) *value^=1;
          }
          break;
        case 0x324: *value=0; break;
        case 0x024: *value=0x07000001; break;
        case 0x020: *value=0x09600438; break;
        default:
          if (bank==0) {
            assert(!m->Changed);
            switch(offset) {
              case 0x050: *value=0x21ff; break;
              case 0xf60: *value=0x76f16000; break;
              case 0x058: *value=0x09600438; break;
              case 0x05c: *value=0; break;
              case 0x064: *value=0x21ff10e0; break;
              default: *value=0; break; /* Unrecognized enabled slot in a rejected profile. */
            }
          } else {
            switch(offset) {
              case 0x030: *value=m->Recovery?0x21ff:0x31ff; break;
              case 0xf40: *value=0x76520000; break;
              case 0x038: *value=0x09600438; break;
              case 0x03c: *value=0; break;
              case 0x044: *value=m->Pitch?m->Pitch:0x21ff1100; break;
              default: *value=0; break;
            }
          }
      }
    }
    if (address==m->BadAddress && m->Reads>m->OnlyAfter)
      *value^=m->Flip?m->Flip:(address==0x14000100 ? (1U<<20) : 1U);
    return EFI_SUCCESS;
  }
  if (address == 0x14000100) { *value = m->AllGated ? 0x700000U : 0x400000U; return EFI_SUCCESS; }
  /* Any access to the gated third bank fails the test. */
  assert(address >= 0x14008000 && address < 0x1400a000 && !(address & 3));
  UINT32 bank = (UINT32)((address - 0x14008000) / 0x1000);
  UINT32 offset = (UINT32)(address & 0xfff);
  switch (offset) {
    case 0x00c: *value = 1; break;
    case 0x02c: *value = bank == 0 ? 9 : 1; break;
    case 0x324: *value = bank == 0 ? 2 : 0; break;
    case 0x024: *value = 0x123; break;
    case 0x020: *value = (2400U << 16) | 1080U; break;
    default: {
      /* Only the enabled L0/L3/E1 of bank0 and L0 of bank1 may be sampled. */
      UINT32 allowed[] = {0x030,0x038,0x03c,0x044,0xf40,
                          0x090,0x098,0x09c,0x0a4,0xfa0,
                          0x350,0x358,0x35c,0x364,0xfb4};
      BOOLEAN found = FALSE;
      for (UINTN i=0; i<sizeof(allowed)/sizeof(allowed[0]); i++)
        if (offset == allowed[i] && (bank == 0 || i < 5)) found=TRUE;
      assert(found);
      *value = offset == 0xf40 ? 0x76520000U : 0xabcdef00U | offset;
    }
  }
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI write32(VOID *context, UINT64 address, UINT32 value)
{
  MODEL *m=context;
  assert(m->Captured && address==0x1400802c && value==0x10 && !m->Changed);
  assert(m->SourceReads==3 && m->Writes==0);
  m->Writes++;
  if (m->WriteError) return EFI_WRITE_PROTECTED;
  m->Changed=TRUE;
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI settle(VOID *context, UINT32 ms)
{
  MODEL *m=context;
  assert(ms==40 && m->Changed && m->SourceReads==4 && !m->Waited);
  m->Waited=TRUE;
  if(m->Reassert) m->Changed=FALSE;
  return m->Stalled ? EFI_TIMEOUT : EFI_SUCCESS;
}

static OPPO_BOOT_HANDOFF reserved(void)
{
  OPPO_BOOT_HANDOFF h={0};
  h.NativePanelFound=h.NativeFramebufferPresent=h.NativeFramebufferCoveredByReservation=TRUE;
  h.NativeFramebuffer.Base=0x76520000;
  h.NativeFramebuffer.Length=(4352U+4320U)*2400U;
  return h;
}

static EFI_STATUS take(OPPO_FDT_VIEW *view, MODEL *m, OPPO_DISPLAY_CLEAN_RESULT *result)
{
  OPPO_BOOT_HANDOFF h=reserved();
  return OppoDisplayHideInherited(view,&h,read32,write32,settle,m,result);
}

static void cleanup_checks(OPPO_FDT_VIEW *view)
{
  OPPO_DISPLAY_CLEAN_RESULT result;
  MODEL m={.Captured=TRUE};
  assert(take(view,&m,&result)==EFI_SUCCESS);
  assert(m.Reads==60 && m.Writes==1 && result.Attempted && result.Before==0x12 && result.After==0x10);
  assert(result.Stable && result.Control==0x31ff && result.Pitch==0x21ff1100 && m.Waited);
  OPPO_DISPLAY_SNAPSHOT after;
  assert(OppoDisplayReadSnapshot(view,read32,&m,&after)==EFI_SUCCESS);
  assert(after.Banks[0].Sources==0x10 && after.Banks[1].Sources==1);
  assert(after.Banks[1].Layers[0].Address==0x76520000 && after.Banks[1].Layers[0].Pitch==0x21ff1100);
  for(UINT32 fmt=0;fmt<2;fmt++) for(UINT32 flags=0;flags<4;flags++) {
    UINT32 pitch=(flags*0x55550000U)|4352U;
    m=(MODEL){.Captured=TRUE,.Recovery=fmt,.Pitch=pitch};
    assert(take(view,&m,&result)==EFI_SUCCESS && m.Writes==1 && result.Stable && m.Waited);
    assert(result.Control==(fmt ? 0x21ffU : 0x31ffU) && result.Pitch==pitch);
  }
  m=(MODEL){.Captured=TRUE,.Changed=TRUE};
  assert(take(view,&m,&result)==EFI_SUCCESS && result.Stable && !result.Attempted);
  assert(result.Before==0x10 && result.After==0x10 && m.Writes==0 && m.Reads==50 && m.Waited);
  for(UINT32 i=0;i<6;i++) {
    OPPO_BOOT_HANDOFF h=reserved();
    if (i==0) h.NativeFramebuffer.Length--;
    if (i==1) h.NativeFramebuffer.Base++;
    if (i==2) h.NativeFramebuffer.Length=MAX_UINT64;
    if (i==3) h.NativeFramebufferCoveredByReservation=FALSE;
    if (i==4) h.NativeFramebufferPresent=FALSE;
    if (i==5) h.NativePanelFound=FALSE;
    m=(MODEL){.Captured=TRUE};
    assert(OppoDisplayHideInherited(view,&h,read32,write32,settle,&m,&result)==EFI_UNSUPPORTED);
    assert(!result.Attempted && !result.Stable && !m.Reads && !m.Writes);
  }
  OPPO_BOOT_HANDOFF h=reserved();
  assert(OppoDisplayHideInherited(view,&h,read32,write32,NULL,&m,&result)==EFI_INVALID_PARAMETER);
  assert(OppoDisplayHideInherited(view,NULL,read32,write32,settle,&m,&result)==EFI_INVALID_PARAMETER);
  assert(take(view,&m,NULL)==EFI_INVALID_PARAMETER && !m.Reads && !m.Writes);
  UINT64 critical[]={0x14000100,0x1400800c,0x1400802c,0x14008324,0x14008024,0x14008020,
                     0x14008050,0x14008f60,0x14008058,0x1400805c,0x14008064,
                     0x1400900c,0x1400902c,0x14009324,0x14009024,0x14009020,
                     0x14009030,0x14009f40,0x14009038,0x1400903c,0x14009044};
  for (UINTN i=0;i<sizeof(critical)/sizeof(critical[0]);i++) {
    m=(MODEL){.Captured=TRUE,.BadAddress=critical[i]};
    assert(take(view,&m,&result)==EFI_UNSUPPORTED);
    assert(m.Writes==0 && !result.Attempted && !result.Stable);
    m=(MODEL){.Captured=TRUE,.BadAddress=critical[i],.OnlyAfter=21};
    assert(EFI_ERROR(take(view,&m,&result)) && m.Writes==0 && !result.Attempted && !result.Stable);
    if (i>=6 && i<=10) continue; // Retired layer must not be sampled again.
    m=(MODEL){.Captured=TRUE,.BadAddress=critical[i],.OnlyAfter=44};
    assert(EFI_ERROR(take(view,&m,&result)) && m.Writes==1 && !result.Stable && m.Waited);
  }
  for (UINT32 i=1;i<=60;i++) {
    m=(MODEL){.Captured=TRUE,.FailAt=i};
    assert(take(view,&m,&result)==EFI_DEVICE_ERROR && !result.Stable);
    assert(m.Writes==(i>=44 ? 1U : 0U) && m.Reads==i);
  }
  for (UINT32 i=0;i<2;i++) {
    // Each value individually fits a measured profile, but the pair changed.
    m=(MODEL){.Captured=TRUE,.BadAddress=i?0x14009030:0x14009044,.OnlyAfter=21,.Flip=i?0x1000:0x10000};
    assert(take(view,&m,&result)==EFI_ABORTED && !m.Writes);
    m.OnlyAfter=44; m.Reads=m.SourceReads=0;
    assert(take(view,&m,&result)==EFI_DEVICE_ERROR && m.Writes==1 && !result.Stable);
  }
  m=(MODEL){.Captured=TRUE,.Race=TRUE};
  assert(take(view,&m,&result)==EFI_ABORTED && m.Writes==0);
  m=(MODEL){.Captured=TRUE,.WriteError=TRUE};
  assert(take(view,&m,&result)==EFI_WRITE_PROTECTED && m.Writes==1 && !m.Changed);
  m=(MODEL){.Captured=TRUE,.BadReadback=TRUE};
  assert(take(view,&m,&result)==EFI_DEVICE_ERROR && m.Writes==1 && !m.Waited);
  m=(MODEL){.Captured=TRUE,.Reassert=TRUE};
  assert(take(view,&m,&result)==EFI_DEVICE_ERROR && m.Writes==1 && m.Waited && !result.Stable);
  m=(MODEL){.Captured=TRUE,.Stalled=TRUE};
  assert(take(view,&m,&result)==EFI_TIMEOUT && m.Writes==1 && m.Waited && !result.Stable);
  m=(MODEL){0};
  assert(take(view,&m,&result)==EFI_UNSUPPORTED && m.Writes==0);
}

#ifdef OPPO_WINPE_OPAQUE
static EFI_STATUS EFIAPI blend_write(VOID *context, UINT64 address, UINT32 value)
{
  MODEL *m=context;
  assert(m->Captured && m->Changed && !m->Writes && m->Reads==33 && m->SourceReads==2);
  assert(address==0x14009044 && value==0x31ff1100 && (value^0x21ff1100)==(1U<<28));
  m->Writes++;
  if(m->WriteError) return EFI_WRITE_PROTECTED;
  if(!m->DropBlend) m->Pitch=value;
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI blend_wait(VOID *context, UINT32 ms)
{
  MODEL *m=context;
  assert(ms==40 && m->Reads==34 && m->Writes==1 && !m->Waited && m->Pitch==0x31ff1100);
  m->Waited=TRUE;
  if(m->Reassert) m->Pitch=0x21ff1100;
  return m->Stalled ? EFI_TIMEOUT : EFI_SUCCESS;
}

static EFI_STATUS blend(OPPO_FDT_VIEW *view, MODEL *m, OPPO_DISPLAY_CLEAN_RESULT *clean,
                        OPPO_DISPLAY_BLEND_RESULT *result)
{
  OPPO_BOOT_HANDOFF h=reserved();
  return OppoDisplayOpaque(view,&h,clean,read32,blend_write,blend_wait,m,result);
}

static void blend_checks(OPPO_FDT_VIEW *view)
{
  OPPO_DISPLAY_BLEND_RESULT result;
  OPPO_DISPLAY_CLEAN_RESULT clean;
  MODEL ready={.Captured=TRUE,.Changed=TRUE},m;
  for(UINT32 fmt=0;fmt<2;fmt++) for(UINT32 hidden=0;hidden<2;hidden++) {
    m=(MODEL){.Captured=TRUE,.Recovery=fmt,.Changed=hidden};
    assert(take(view,&m,&clean)==EFI_SUCCESS);
    m=ready; m.Recovery=fmt;
    assert(blend(view,&m,&clean,&result)==EFI_SUCCESS);
    assert(result.Stable && result.Attempted && result.Readback==0x31ff1100);
    assert(m.Reads==50 && m.Writes==1 && m.Waited && clean.Pitch==0x21ff1100);
    m.Writes=0;
    assert(blend(view,&m,&clean,&result)==EFI_ABORTED && !result.Attempted && !m.Writes);
  }
  m=ready;
  assert(take(view,&m,&clean)==EFI_SUCCESS);
  for(UINT32 i=1;i<=50;i++) {
    m=ready; m.FailAt=i;
    assert(blend(view,&m,&clean,&result)==EFI_DEVICE_ERROR && !result.Stable);
    assert(m.Reads==i && m.Writes==(i>33) && result.Attempted==(i>33));
  }
  UINT32 critical[]={0x14000100,0x1400800c,0x1400802c,0x14008324,0x14008024,0x14008020,
                     0x1400900c,0x1400902c,0x14009324,0x14009024,0x14009020,
                     0x14009030,0x14009f40,0x14009038,0x1400903c,0x14009044};
  for(UINT32 i=0;i<ARRAY_SIZE(critical);i++) {
    for(UINT32 j=0;j<3;j++) {
      m=ready; m.BadAddress=critical[i]; m.OnlyAfter=j==2?34:j*16;
      if(i==11) m.Flip=0x1000;  // Even the other supported control is a change.
      if(i==15) m.Flip=1U<<29;
      assert(EFI_ERROR(blend(view,&m,&clean,&result)) && !result.Stable);
      assert(m.Writes==(j==2) && result.Attempted==(j==2));
    }
  }
  for(UINT32 i=0;i<32;i++) {
    m=ready; m.BadAddress=0x14009044; m.OnlyAfter=32; m.Flip=1U<<i;
    assert(blend(view,&m,&clean,&result)==EFI_ABORTED && !m.Writes);
    OPPO_DISPLAY_CLEAN_RESULT bad=clean;
    bad.Pitch^=m.Flip; m=ready;
    assert(blend(view,&m,&bad,&result)==EFI_UNSUPPORTED && !m.Reads && !m.Writes);
  }
  for(UINT32 i=0;i<4;i++) {
    OPPO_DISPLAY_CLEAN_RESULT bad=clean; m=ready;
    if(i==0) bad.Stable=FALSE;
    if(i==1) bad.Before=0x12;
    if(i==2) bad.After=0x12;
    if(i==3) bad.Attempted=TRUE;
    assert(blend(view,&m,&bad,&result)==EFI_UNSUPPORTED && !m.Reads && !m.Writes);
  }
  m=ready;
  OPPO_BOOT_HANDOFF h=reserved(); h.NativeFramebuffer.Length--;
  assert(OppoDisplayOpaque(view,&h,&clean,read32,blend_write,blend_wait,&m,&result)==EFI_UNSUPPORTED);
  assert(blend(view,&m,NULL,&result)==EFI_INVALID_PARAMETER && !result.Stable);
  assert(blend(view,&m,&clean,NULL)==EFI_INVALID_PARAMETER && !m.Reads && !m.Writes);
  m=ready; m.Changed=FALSE;
  assert(blend(view,&m,&clean,&result)==EFI_ABORTED && !m.Writes);
  m=ready; m.WriteError=TRUE;
  assert(blend(view,&m,&clean,&result)==EFI_WRITE_PROTECTED && m.Writes==1 && !m.Waited);
  m=ready; m.DropBlend=TRUE;
  assert(blend(view,&m,&clean,&result)==EFI_DEVICE_ERROR && m.Writes==1 && !m.Waited);
  m=ready; m.Stalled=TRUE;
  assert(blend(view,&m,&clean,&result)==EFI_TIMEOUT && m.Writes==1 && m.Waited && !result.Stable);
  m=ready; m.Reassert=TRUE;
  assert(blend(view,&m,&clean,&result)==EFI_DEVICE_ERROR && m.Writes==1 && m.Waited && !result.Stable);
}
#endif

static void checks(const char *file)
{
  FILE *f=fopen(file,"rb"); assert(f && fseek(f,0,SEEK_END)==0);
  long size=ftell(f); assert(size>40 && size<=2*1024*1024 && fseek(f,0,SEEK_SET)==0);
  UINT8 *data=malloc((size_t)size), *changed=malloc((size_t)size); assert(data && changed);
  assert(fread(data,1,(size_t)size,f)==(size_t)size); fclose(f);
  OPPO_FDT_VIEW view;
  OPPO_DISPLAY_SNAPSHOT snapshot, zero={0};
  MODEL model={0};
  assert(OppoFdtOpen(data,(UINTN)size,&view));
  cleanup_checks(&view);
#ifdef OPPO_WINPE_OPAQUE
  blend_checks(&view);
#endif
  assert(OppoDisplayReadSnapshot(&view,read32,&model,&snapshot)==EFI_SUCCESS);
  assert(model.Reads==31 && snapshot.Banks[2].ClockOff==1);
  assert(snapshot.Banks[0].Layers[0].Address==0x76520000 && snapshot.Banks[0].Layers[5].Enabled==1);
  assert(snapshot.Banks[0].Layers[1].Enabled==0 && snapshot.Banks[1].Layers[3].Enabled==0);
  for (UINT32 i=1;i<=31;i++) {
    model=(MODEL){.FailAt=i}; memset(&snapshot,0xff,sizeof(snapshot));
    assert(OppoDisplayReadSnapshot(&view,read32,&model,&snapshot)==EFI_DEVICE_ERROR);
    assert(model.Reads==i && memcmp(&snapshot,&zero,sizeof(zero))==0);
  }
  model=(MODEL){.AllGated=TRUE};
  assert(OppoDisplayReadSnapshot(&view,read32,&model,&snapshot)==EFI_SUCCESS && model.Reads==1);
  const char *paths[]={"/","/soc","/soc/clock-controller@14000000","/soc/disp_ovl0@14008000",
                       "/soc/disp_ovl0_2l@14009000","/soc/disp_ovl1_2l@1400a000"};
  const char *properties[]={"compatible","#address-cells","compatible","reg","compatible","reg"};
  for (UINTN i=0;i<6;i++) {
    CONST VOID *value; UINT32 bytes;
    assert(OppoFdtProperty(&view,paths[i],properties[i],&value,&bytes)==EFI_SUCCESS && bytes>0);
    memcpy(changed,data,(size_t)size);
    changed[(const UINT8 *)value-data+bytes-1]^=1;
    OPPO_FDT_VIEW altered; assert(OppoFdtOpen(changed,(UINTN)size,&altered));
    model=(MODEL){0}; memset(&snapshot,0xff,sizeof(snapshot));
    assert(OppoDisplayReadSnapshot(&altered,read32,&model,&snapshot)==EFI_UNSUPPORTED);
    assert(model.Reads==0 && memcmp(&snapshot,&zero,sizeof(zero))==0);
    OPPO_DISPLAY_CLEAN_RESULT result;
    assert(take(&altered,&model,&result)==EFI_UNSUPPORTED && !model.Reads && !model.Writes);
#ifdef OPPO_WINPE_OPAQUE
    OPPO_DISPLAY_BLEND_RESULT opaque;
    result=(OPPO_DISPLAY_CLEAN_RESULT){FALSE,TRUE,0x10,0x10,0x31ff,0x21ff1100};
    assert(blend(&altered,&model,&result,&opaque)==EFI_UNSUPPORTED && !model.Reads && !model.Writes);
#endif
  }
  model=(MODEL){0};
  assert(OppoDisplayReadSnapshot(NULL,read32,&model,&snapshot)==EFI_INVALID_PARAMETER && model.Reads==0);
  assert(OppoDisplayReadSnapshot(&view,NULL,&model,&snapshot)==EFI_INVALID_PARAMETER);
  assert(OppoDisplayReadSnapshot(&view,read32,&model,NULL)==EFI_INVALID_PARAMETER);
  free(data); free(changed);
}
int main(int argc,char **argv)
{
  assert(argc==2 || argc==3);
  checks(argv[1]); if(argc==3) checks(argv[2]);
#ifdef OPPO_WINPE_OPAQUE
  puts("GOP blend: both controls, 50 read faults, pitch changes, missing or lost writes and delayed rollback checked.");
#endif
  puts("Display observer: invalid bindings perform no reads; gated banks/disabled layers skipped; two accepted primary formats, all 60 handoff faults, races and delayed readback validated. Host model only.");
}
