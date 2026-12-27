/* SPDX-License-Identifier: BSD-2-Clause */
/* Independent synthetic SD/controller model; does not initialize real hardware. */
#include <Uefi.h>
#include <Library/OppoMsdcLib.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
  UINT32 Cfg, Iocon, Ps, Config, Interrupt, Argument, Response[4];
  UINT32 Opcode, Previous, Position, Attempts, Commands, Reads, Writes;
  UINT64 Sector, Delay;
  BOOLEAN Legacy, EarlyDone, NoClock, StuckReset, StuckFifo;
  BOOLEAN CommandCrc, DataCrc, DataTimeout, NoDone, OcrBusy, R1Error;
  BOOLEAN Cmd8NeedsFalling, Cmd8AlwaysCrc, Cmd8AlternateTimeout;
  UINT32 Length, CardWidth, Count, Batches, Stops, Status, Fault;
  BOOLEAN AllowStream, DelayedReady, EmptyFirst, CardBusy;
  BOOLEAN NoApp, ScrCrc, ScrMalformed, ScrOneBit, Cmd6Error, Cmd6Crc;
  BOOLEAN HostWidthIgnored, FastClockIgnored, FastClockStuck, FastDataCrc, Mismatch, FinalCrc;
  BOOLEAN CustomSpeed, Query, BadQuery, QueryCrc;
  UINT8 SpeedCode;
  UINT32 Pace;
  BOOLEAN Switched, AllowLong;
  UINT32 Granule;
} MODEL;
STATIC MODEL M;
STATIC UINT8 Pattern(UINT64 Sector, UINT32 Offset)
{ return (UINT8)((Sector * 13 + Offset) ^ 0x5a); }
STATIC UINT32 Read(VOID *Context, UINT32 Offset)
{
  assert(Context==&M);M.Reads++;
  switch(Offset) {
    case 0x00:return M.Cfg;
    case 0x04:return M.Iocon;
    case 0x08:return (M.Opcode==12 && M.Fault==7) || (M.Switched && M.Pace==11) ? 0 : M.Ps|(1U<<16);
    case 0x0c:
      if(M.Opcode==6 && M.Query && M.Position==64)M.Interrupt|=M.QueryCrc ? 1U<<15 : 1U<<12;
      if(M.Opcode==18) {
        if(M.Position>=576 && (M.Fault==3 || M.Fault==15)) M.Interrupt|=1U<<15;
        if(M.Fault==4) M.Interrupt|=1U<<14;
        if(M.Position==M.Length && M.Fault==9) M.Interrupt|=1U<<15;
        if(M.Fault!=5 && (M.EarlyDone || M.Position==M.Length)) M.Interrupt|=1U<<12;
      }
      if((M.Opcode==17 && M.Position>=64 && (M.DataCrc || (M.FastDataCrc && M.CardWidth==4))) ||
         (M.Opcode==51 && M.ScrCrc) || (M.Opcode==17 && M.FinalCrc && M.Position==M.Length))M.Interrupt|=1U<<15;
      if(M.Opcode==17 && M.DataTimeout)M.Interrupt|=1U<<14;
      if((M.Opcode==17 || M.Opcode==51) && !M.NoDone && (M.EarlyDone || M.Position==M.Length))M.Interrupt|=1U<<12;
      return M.Interrupt;
    case 0x14:
      if(M.StuckFifo)return 1U<<31;
      if(M.Opcode==6 && M.Query)return 64-M.Position;
      if(M.Opcode==18) {
        if(M.EmptyFirst){M.EmptyFirst=FALSE;return 0;}
        if(M.Fault==12)return 129;
        if(M.Fault==13 && M.Position>=128)return 0;
        if(M.Granule) return MIN(M.Granule,M.Length-M.Position);
        return M.Position>=M.Length ? 0 : M.Length-M.Position<64 ? M.Length-M.Position : 64;
      }
      return (M.Opcode==17 || M.Opcode==51) && M.Position<M.Length ? (M.Length-M.Position<64 ? M.Length-M.Position : 64) : 0;
    case 0x1c: {
      assert((M.Opcode==17 || M.Opcode==18 || M.Opcode==51 || (M.Opcode==6 && M.Query)) && M.Position<M.Length);
      assert(M.CardWidth==(((M.Config>>16)&3)==1 ? 4U : 1U));
      UINT32 Value=0;
      for(UINT32 I=0;I<4;I++) {
        UINT32 P=M.Position+I;
        UINT8 V=M.Opcode==18 ? Pattern(M.Sector+P/512,P%512) :
          M.Opcode==17 ? Pattern(M.Sector,P) : P==0 ? (M.ScrMalformed ? 0x12 : 0x02) : P==1 ? (M.ScrOneBit ? 1 : 5) : 0;
        if(M.Opcode==6) {
          if(P==13) V=M.BadQuery ? 0 : M.Pace==3 || (M.Switched && M.Pace==6) ? 1 : 3;
          if(P==16) V=M.Switched ? (M.Pace==7 ? 15 : 1) : 0;
          if(P==17) V=M.Pace && M.Pace!=19 && !(M.Pace==5 && M.Switched);
          if(P==29) V=(M.Pace==4 || M.Pace==19 || (M.Switched && M.Pace==8)) ? 2 : 0;
        }
        if(M.Opcode==18 && M.Fault==14 && P==2047)V^=1;
        if(M.Opcode==17 && M.Mismatch && M.CardWidth==4)V^=1;
        Value|=(UINT32)V<<(I*8);
      }
      M.Position+=4;return Value;
    }
    case 0x30:return M.Config;
    case 0x3c:return M.Opcode==12 ? 1 : 0; // CMD13 ignores data-busy.
    case 0x40:case 0x44:case 0x48:case 0x4c:return M.Response[(Offset-0x40)/4];
    default:assert(!"unexpected controller read");return 0;
  }
}
STATIC VOID Write(VOID *Context, UINT32 Offset, UINT32 Value)
{
  assert(Context==&M);M.Writes++;
  switch(Offset) {
    case 0x00:
      if(M.Switched) {
        assert(((Value>>8)&0x7fff)==1 && M.Position==64 && !M.CardBusy && M.Opcode==6);
        if(M.Pace==12)return;
        if(M.Pace==13)M.Fault=14;
        if(M.Pace==14)M.Fault=3;
        if(M.Pace==17)M.NoClock=TRUE;
      }
      if(M.FastClockIgnored && M.CardWidth==4 && !(Value&(0x7fffU<<8)))return;
      M.Cfg=Value & ~(1U<<7);
      if(!M.StuckReset)M.Cfg&=~(1U<<2);
      if(!M.NoClock && !(M.FastClockStuck && M.CardWidth==4))M.Cfg|=1U<<7;
      return;
    case 0x08:M.Ps=Value;return;
    case 0x04:M.Iocon=Value;return;
    case 0x0c:M.Interrupt&=~Value;return;
    case 0x10:assert(Value==0);return;
    case 0x14:assert(Value==(1U<<31));return;
    case 0x30:
      assert((Value&(3U<<16))==0 || (Value&(3U<<16))==(1U<<16));
      if(!(M.HostWidthIgnored && (Value&(1U<<16))))M.Config=Value;
      return;
    case 0x38:M.Argument=Value;return;
    case 0x50:assert(Value==1 || (M.AllowStream && Value>1 && Value<=(M.AllowLong?1024U:128U)));M.Count=Value;return;
    case 0x34:break;
    default:assert(!"unexpected write, including DMA or TXDATA");return;
  }
  // No data writes or automatic commands. Only an explicit stream test can batch.
  assert((Value&(3U<<28))==0);
  if(M.CardBusy)assert((Value&63)==12 || (Value&63)==0);
  assert((Value&(1U<<13))==0);
  M.Previous=M.Opcode;M.Opcode=Value&63;M.Commands++;
  memset(M.Response,0,sizeof(M.Response));M.Interrupt|=1U<<8;
  if(M.CommandCrc) {M.Interrupt|=1U<<10;return;}
  switch(M.Opcode) {
    case 0:assert(M.Argument==0 && ((Value>>7)&7)==0);M.CardWidth=1;M.CardBusy=FALSE;return;
    case 8:
      assert(M.Argument==0x1aa && ((Value>>7)&7)==1);
      assert((M.Iocon & 0x00ff003dU)==0);
      if(M.Cmd8AlwaysCrc || (M.Cmd8NeedsFalling && !(M.Iocon & 2))) {
        M.Interrupt|=1U<<10;return;
      }
      if(M.Cmd8AlternateTimeout && (M.Iocon & 2)) {
        M.Interrupt=1U<<9;return;
      }
      if(M.Legacy) {M.Interrupt&=~(1U<<8);M.Interrupt|=1U<<9;}
      else M.Response[0]=0x1aa;
      return;
    case 55:assert(M.Argument==0 || M.Argument==0x12340000);M.Response[0]=M.NoApp ? 0 : 1U<<5;return;
    case 41:
      assert(M.Previous==55 && ((Value>>7)&7)==3);
      assert(M.Argument==(M.Legacy?0x00ff8000U:0x40ff8000U));
      M.Attempts++;M.Response[0]=0x00ff8000U;
      if(!M.OcrBusy && M.Attempts>=2)M.Response[0]|=0x80000000U|(M.Legacy?0:0x40000000U);
      return;
    case 2:
      assert(((Value>>7)&7)==2);
      for(UINT32 I=0;I<4;I++)M.Response[I]=0x10203040U+I;
      return;
    case 3:M.Response[0]=0x12340000;return;
    case 9:
      assert(M.Argument==0x12340000 && ((Value>>7)&7)==2);
      if(M.Legacy) {M.Response[2]=(9U<<16)|255;M.Response[1]=(3U<<30)|(3U<<15);}
      else {M.Response[3]=1U<<30;M.Response[2]=(1U<<30)|1U;M.Response[1]=0xffff0000U;}
      M.Response[3]|=M.CustomSpeed ? M.SpeedCode : 0x32;
      return;
    case 7:assert(M.Argument==0x12340000 && ((Value>>7)&7)==7);return;
    case 16:assert(M.Legacy && M.Argument==512);return;
    case 18:
      assert(M.AllowStream && M.CardWidth==4 && M.Count>1 && M.Count<=(M.AllowLong?1024U:128U));
      assert(Value==(18U|(1U<<7)|(2U<<11)|(512U<<16)));
      if(M.Legacy)assert(M.Argument%512==0);
      M.Sector=M.Legacy?M.Argument/512:M.Argument;
      M.Position=0;M.Length=M.Count*512;M.Batches++;M.CardBusy=TRUE;
      if(M.Fault==1)M.Interrupt|=1U<<10;
      if(M.Fault==2)M.Response[0]=1U<<22;
      return;
    case 12:
      assert(M.AllowStream && M.Previous==18 && M.CardBusy && M.Argument==0);
      assert(Value==(12U|(7U<<7)|(1U<<14)));
      M.Stops++;M.CardBusy=FALSE;
      if(M.Fault==6)M.Interrupt|=1U<<10;
      if(M.Fault==8)M.Response[0]=1U<<22;
      if(M.Fault==15)M.Interrupt|=1U<<9;
      return;
    case 13:
      assert(M.AllowStream && (M.Previous==12 || M.Previous==13));
      assert(Value==(13U|(1U<<7)) && M.Argument==0x12340000);
      M.Status++;
      M.Response[0]=M.Fault==10 ? 1U<<22 : M.Fault==11 ||
        (M.DelayedReady && M.Previous==12) ? 0xe00 : 0x900;
      if(M.Fault==16)M.Interrupt|=1U<<9;
      return;
    case 17:
      assert(M.Count==1);
      assert(((Value>>11)&3)==1 && (Value>>16)==512);
      if(M.Legacy)assert(M.Argument%512==0);
      M.Sector=M.Legacy?M.Argument/512:M.Argument;M.Position=0;M.Length=512;
      if(M.R1Error)M.Response[0]=1U<<30;
      return;
    case 51:
      assert(M.Previous==55 && M.Argument==0 && ((Value>>7)&7)==1);
      assert(((Value>>11)&3)==1 && (Value>>16)==8);
      M.Length=8;M.Position=0;return;
    case 6:
      if(M.Previous!=55) {
        assert(M.AllowStream && M.CardWidth==4 && M.Count==1);
        if(M.Query) {
#ifdef OPPO_SD_PACE_LAB
          assert(!M.Switched && M.Argument==0x80fffff1U && M.Previous==13 && !M.CardBusy);
          assert((M.Cfg&0x7fff8fU)==0x28bU && M.Pace!=3 && M.Pace!=4);
          M.Switched=TRUE;
          if(M.Pace==9) M.Interrupt|=1U<<10;
          if(M.Pace==10) M.QueryCrc=TRUE;
          if(M.Pace==18) M.Response[0]=1U<<22;
#else
          assert(!"unexpected switch");
#endif
        } else assert(M.Argument==0x00fffff0U);
        assert(Value==(6U|(1U<<7)|(1U<<11)|(64U<<16)));
        M.Query=TRUE;M.Length=64;M.Position=0;return;
      }
      assert(M.Previous==55 && M.Argument==2 && ((Value>>7)&7)==1 && ((Value>>11)&3)==0);
      if(M.Cmd6Error)M.Response[0]=1U<<30;
      else M.CardWidth=4;
      if(M.Cmd6Crc)M.Interrupt|=1U<<10;
      return;
    default:assert(!"unexpected SD command; media must never be written");
  }
}
STATIC VOID Delay(VOID *Context, UINT32 Us)
{ assert(Context==&M && Us>0 && Us<=10000);M.Delay+=Us; }
STATIC OPPO_MSDC_IO Io={&M,Read,Write,Delay};
STATIC EFI_STATUS Init(OPPO_MSDC *C, BOOLEAN Legacy)
{ memset(&M,0,sizeof(M));M.Legacy=Legacy;return OppoMsdcInitialize(C,&Io); }

#ifdef OPPO_SD_STREAM_LAB
STATIC VOID StreamScenarios (VOID)
{
  OPPO_MSDC C;
  STATIC UINT8 Data[257 * 512 + 2];
  assert(OppoMsdcEnableStream(NULL)==EFI_NOT_READY);
  for (UINT32 Legacy=0; Legacy<2; Legacy++) {
    assert(Init(&C,Legacy)==EFI_SUCCESS);
    assert(OppoMsdcEnableStream(&C)==EFI_UNSUPPORTED && C.Ready);
    assert(OppoMsdcEnableFastRead(&C)==EFI_SUCCESS);
    M.AllowStream=TRUE;
    assert(!C.Stream && OppoMsdcEnableStream(&C)==EFI_SUCCESS && C.Stream);
    assert(OppoMsdcEnableStream(&C)==EFI_ALREADY_STARTED);
    assert(M.Batches==1 && M.Stops==1 && M.Status==1 && M.Count==4);
    UINT32 Commands=M.Commands;
    assert(OppoMsdcRead(&C,C.Blocks-127,128,Data)==EFI_INVALID_PARAMETER);
    assert(OppoMsdcRead(&C,0,MAX_UINTN,Data)==EFI_INVALID_PARAMETER);
    assert(OppoMsdcRead(&C,0,128,NULL)==EFI_INVALID_PARAMETER && M.Commands==Commands);
    M.EarlyDone=TRUE;M.DelayedReady=TRUE;M.EmptyFirst=TRUE;
    memset(Data,0x38,sizeof(Data));
    UINT64 Start=C.Blocks-257;
    assert(OppoMsdcRead(&C,Start,257,Data+1)==EFI_SUCCESS);
    assert(M.Batches==3 && M.Stops==3 && M.Status==5 && M.Count==1 && M.Opcode==17);
    assert(C.Counts.Multiple==3 && C.Counts.Stops==3 && C.Counts.StatusChecks==5);
    assert(C.Counts.Single==13 && C.Counts.FifoDrains>2000 && C.Counts.FifoEmpty==1);
    assert(Data[0]==0x38 && Data[sizeof(Data)-1]==0x38);
    for(UINTN I=0;I<257*512;I++)assert(Data[1+I]==Pattern(Start+I/512,I%512));
    assert(M.Sector==C.Blocks-1 && M.Delay<20000);
    assert(Init(&C,Legacy)==EFI_SUCCESS && !C.Stream && C.Counts.Multiple==0);
  }
  STATIC CONST EFI_STATUS Errors[]={
    EFI_CRC_ERROR, EFI_DEVICE_ERROR, EFI_CRC_ERROR, EFI_TIMEOUT,
    EFI_TIMEOUT, EFI_CRC_ERROR, EFI_TIMEOUT, EFI_DEVICE_ERROR,
    EFI_CRC_ERROR, EFI_DEVICE_ERROR, EFI_TIMEOUT, EFI_DEVICE_ERROR,
    EFI_TIMEOUT, EFI_COMPROMISED_DATA, EFI_CRC_ERROR, EFI_TIMEOUT
  };
  for(UINT32 Test=0;Test<ARRAY_SIZE(Errors);Test++) {
    assert(Init(&C,FALSE)==EFI_SUCCESS && OppoMsdcEnableFastRead(&C)==EFI_SUCCESS);
    M.AllowStream=TRUE;M.Fault=Test+1;
    assert(OppoMsdcEnableStream(&C)==Errors[Test]);
    assert(!C.Ready && !C.Stream && M.Batches==1 && M.Stops==1);
    assert(C.Counts.Stops==1 && M.Delay<2000000 && M.Status<=8);
    if(M.Fault==15)assert(C.Counts.FailedCommand==18 && C.Counts.StopStatus==EFI_TIMEOUT);
    UINT32 Commands=M.Commands;
    assert(OppoMsdcRead(&C,0,1,Data)==EFI_NOT_READY && Commands==M.Commands);
    assert(OppoMsdcInitialize(&C,&Io)==EFI_SUCCESS && !C.Stream && C.Ready);
    assert(OppoMsdcRead(&C,0,2,Data)==EFI_SUCCESS && M.Batches==1);
  }
  puts("CMD18: SDHC/SDSC, 128+128+1, early completion, status retry, 16 faults and reinitialization passed.");
}
#endif

#ifdef OPPO_SD_RATE_LAB
STATIC struct {
  UINT32 Mux, Pending, Writes, Scenario, Samples;
} T;

STATIC UINT32 TopRead(VOID *Ctx, UINT32 Reg)
{
  assert(Ctx==&M);
  switch (Reg) {
    case 0x80: return T.Mux;
    case 0xc260:
      if(T.Scenario==17)return (M.Pace==15 && M.Switched) ? 0 : 0x181;
      return T.Scenario==1 || T.Scenario==2 ? 0 : 1;
    case 0xc264:
      T.Samples++;
      if(T.Scenario==17)return 0x031d89d8U;
      return T.Scenario==3 ? 0x020f6100U : T.Scenario==4 && T.Samples>=2 ? 0 : 0x020f6276U;
    case 0xc26c: return T.Scenario==17 ? 0x80000001U : T.Scenario==5 ? 3U : 1U;
    case 0xc230: return T.Scenario==1 || T.Scenario==2 ? 0x01000001U : 0;
    case 0xc234: return T.Scenario==2 ? 0x01151000U : 0x01150000U;
    case 0xc23c: return 1;
    default: assert(!"invalid PLL read"); return 0;
  }
}

STATIC VOID TopWrite(VOID *Ctx, UINT32 Reg, UINT32 V)
{
  assert(Ctx==&M && !M.CardBusy);
  T.Writes++;
  switch (Reg) {
    case 0x84:
      assert((V==2 || V==4) && !(T.Mux&0x87) && ((M.Cfg>>8)&0x7fff)==2);
      T.Pending=T.Mux|V; return;
    case 0x88:
      assert(V==2 || V==4); T.Pending=T.Mux&~V; return;
    case 4:
      assert(V==(1U<<24));
      if (T.Scenario==6 && (T.Pending&7)) return;
      if (T.Scenario==7 && !(T.Pending&7)) return;
      T.Mux=T.Pending;
      if (T.Scenario==8) M.Cfg&=~0x80U;
      if (T.Scenario==9) M.Cfg^=1U<<8;
      if (T.Scenario==10) M.Fault=14;
      if (T.Scenario==11) M.Fault=3;
      return;
    default: assert(!"disallowed shared PLL or clock write");
  }
}

STATIC VOID RateScenarios(VOID)
{
  OPPO_MSDC_IO Top={&M,TopRead,TopWrite,Delay};
  OPPO_MSDC C;
  STATIC CONST EFI_STATUS Results[]={
    EFI_SUCCESS,EFI_SUCCESS,EFI_UNSUPPORTED,EFI_UNSUPPORTED,EFI_UNSUPPORTED,EFI_UNSUPPORTED,
    EFI_DEVICE_ERROR,EFI_SUCCESS,EFI_TIMEOUT,EFI_DEVICE_ERROR,EFI_COMPROMISED_DATA,EFI_CRC_ERROR,
    EFI_UNSUPPORTED,EFI_COMPROMISED_DATA,EFI_CRC_ERROR,EFI_SUCCESS,EFI_UNSUPPORTED
  };
  for (UINT32 S=0;S<ARRAY_SIZE(Results);S++) {
    OPPO_SD_RATE R={0};
    memset(&T,0,sizeof(T)); T.Scenario=S; T.Mux=0x03020100U;
    assert(Init(&C,FALSE)==EFI_SUCCESS && OppoMsdcEnableFastRead(&C)==EFI_SUCCESS);
    M.AllowStream=TRUE;
    assert(OppoMsdcEnableStream(&C)==EFI_SUCCESS && C.CanQuery);
    if (S==12) T.Mux|=0x80U;
    if (S==13) M.BadQuery=TRUE;
    if (S==14) M.QueryCrc=TRUE;
    if (S==15) C.CanQuery=FALSE;
    if (S==16) C.MaximumClockHz=13000000;
    assert(OppoMsdcDefaultSpeed(&C,&Top,&R)==Results[S]);
    if (S!=16 && S!=15) assert(M.Query);
    else assert(!M.Query);
    if (!EFI_ERROR(Results[S])) {
      assert(C.Ready && R.Pending && R.Verified && T.Writes==2);
      assert(C.ClockHz==(S==1?22750000U:25000000U));
      assert(S==15 || (R.Query==EFI_SUCCESS && R.Functions==3 && R.Selection==0));
      assert(OppoMsdcDefaultSpeed(&C,&Top,&R)==EFI_INVALID_PARAMETER && T.Writes==2);
    } else {
      assert(!R.Verified && (!C.Ready || S==16));
      assert(T.Writes==((S==6 || (S>=8 && S<=11))?2U:0U));
    }
    assert(OppoSdRestoreParent(&Top,&R)==(S==7?EFI_DEVICE_ERROR:EFI_SUCCESS));
    if (S==7) {
      assert(R.Pending);
      T.Scenario=0;
      assert(OppoSdRestoreParent(&Top,&R)==EFI_SUCCESS);
    }
    assert(!R.Pending && T.Mux==(S==12?0x03020180U:0x03020100U));
  }
  puts("MSDC1 clock tests passed: 17 scenarios including alternate parent, status, transfer and rollback failures.");
}
#endif

#ifdef OPPO_SD_PACE_LAB
STATIC VOID PaceScenarios(VOID)
{
  OPPO_MSDC_IO Top={&M,TopRead,TopWrite,Delay};
  OPPO_MSDC C;
  STATIC CONST EFI_STATUS Results[]={
    EFI_SUCCESS,EFI_SUCCESS,EFI_SUCCESS,EFI_UNSUPPORTED,EFI_UNSUPPORTED,
    EFI_COMPROMISED_DATA,EFI_COMPROMISED_DATA,EFI_UNSUPPORTED,EFI_UNSUPPORTED,
    EFI_CRC_ERROR,EFI_CRC_ERROR,EFI_TIMEOUT,EFI_DEVICE_ERROR,EFI_COMPROMISED_DATA,
    EFI_CRC_ERROR,EFI_DEVICE_ERROR,EFI_DEVICE_ERROR,EFI_TIMEOUT,EFI_DEVICE_ERROR,
    EFI_SUCCESS,EFI_UNSUPPORTED,EFI_DEVICE_ERROR
  };
  for (UINT32 S=0;S<ARRAY_SIZE(Results);S++) {
    OPPO_SD_RATE R={0};
    memset(&T,0,sizeof(T)); T.Scenario=S==1 ? 1 : S==2 ? 0 : 17; T.Mux=0x03020100U;
    assert(Init(&C,FALSE)==EFI_SUCCESS && OppoMsdcEnableFastRead(&C)==EFI_SUCCESS);
    M.AllowStream=TRUE; M.Pace=S;
    assert(OppoMsdcEnableStream(&C)==EFI_SUCCESS);
    assert(OppoMsdcHighSpeed(NULL,&Top,&R)==EFI_INVALID_PARAMETER);
    assert(OppoMsdcDefaultSpeed(&C,&Top,&R)==EFI_SUCCESS && R.Verified && R.Pending);
    assert(R.ActiveHz==(S==1 ? 22750000U : S==2 ? 25000000U : 24000000U));
    assert(OppoSdStableParent(&Top,&R) && R.Switch==EFI_NOT_STARTED);
    if (S==16) R.Msdc.Rate^=1;
    if (S==20) R.Verified=FALSE;
    if (S==21) M.Cfg^=1U<<9;
    UINT32 Before=M.Batches;
    assert(OppoMsdcHighSpeed(&C,&Top,&R)==Results[S]);
    assert(M.Switched==(S!=3 && S!=4 && S!=16 && S!=20 && S!=21));
    if (!EFI_ERROR(Results[S])) {
      assert(C.Ready && C.Stream && R.HighVerified && R.Selected==1 && R.Switch==EFI_SUCCESS);
      assert(C.ClockHz==R.HighHz && R.HighHz==R.ActiveHz*2 && M.Batches==Before+2);
      assert(OppoMsdcHighSpeed(&C,&Top,&R)==EFI_ALREADY_STARTED);
    } else {
      assert(!R.HighVerified && (C.Ready==(S==3 || S==4 || S==20)));
      assert(M.Batches==Before+M.Switched+(S==13 || S==14));
      assert(!R.HighHz || S==13 || S==14);
      if (!C.Ready) assert(OppoMsdcRead(&C,0,1,NULL)==EFI_NOT_READY);
    }
    assert(T.Writes==2 && OppoSdRestoreParent(&Top,&R)==EFI_SUCCESS);
    assert(!R.Pending && T.Mux==0x03020100U && T.Writes==4 && !OppoSdStableParent(&Top,&R));
  }
  puts("High Speed: 22 cases with 3 clocks, CMD6 response, idle, PLL, CFG and payload guards.");
}
#endif

#ifdef OPPO_SD_BURST_LAB
STATIC UINT32 Fences, Synthetic, Words;
STATIC BOOLEAN BadSample;
STATIC UINT64 EFIAPI Tick(VOID) { return M.Reads+M.Writes+M.Delay; }
STATIC VOID MemoryFence(VOID) { Fences++; }
STATIC UINT32 ReceiveRegister(UINT32 Offset)
{
  assert(Fences&1);
  assert(Offset==0x0c || Offset==0x14 || Offset==0x1c);
  if (Offset!=0x1c) return Read(&M,Offset);
  if (Synthetic) return 0x76543210U + Words++;
  UINT32 Value=Read(&M,0x1c);
  return BadSample && M.Position==M.Length ? Value^1 : Value;
}
#define SD_FIFO_REG(Offset) ReceiveRegister(Offset)
#include "../OppoReno5LitePkg/Drivers/OppoSdDxe/SdFifo.h"

STATIC VOID ReceiveScenarios(VOID)
{
  UINT8 Data[520];
  OPPO_MSDC C={.Io={&M,Read,Write,Delay},.Ticks=Tick};
  // Counts need not be multiples of four. Consume only full words.
  for(UINT32 bytes=4;bytes<=128;bytes++) for(UINT32 off=1;off<=4;off++) {
    M=(MODEL){.Opcode=18,.Sector=7,.CardWidth=1,.Length=512,.EmptyFirst=TRUE,
              .Granule=bytes,.EarlyDone=off&1};
    memset(&C.Counts,0,sizeof(C.Counts));
    C.FirstWord=Fences=0;
    memset(Data,0xee,sizeof(Data));
    assert(SdDrain(&C,Data+off,512)==EFI_SUCCESS);
    assert(Fences==2 && M.Writes==0 && C.FirstWord && C.LastInterrupt==(1U<<12));
    assert(M.Position==512 && M.Delay==1 && C.Counts.GroupedWords==128 && C.Counts.FifoEmpty==1);
    assert(C.Counts.FifoDrains==(128+bytes/4-1)/(bytes/4));
    assert(Data[off-1]==0xee && Data[off+512]==0xee);
    for(UINT32 i=0;i<512;i++) assert(Data[off+i]==Pattern(7,i));
  }
  for(UINT32 i=0;i<5;i++) {
    M=(MODEL){.Opcode=18,.Sector=7,.CardWidth=1,.Length=i==2?516:512,
              .Granule=i==0?3:60,.Fault=i==1?5:i==3?9:0,.EarlyDone=i==3};
    if(i==4) M.Interrupt=(1U<<12)|(1U<<14)|(1U<<15);
    memset(&C.Counts,0,sizeof(C.Counts));
    Fences=0;
    memset(Data,0xcc,sizeof(Data));
    EFI_STATUS status=SdDrain(&C,Data+4,512);
    assert(status==(i<2?EFI_TIMEOUT:i==2?EFI_DEVICE_ERROR:EFI_CRC_ERROR));
    assert(Fences==2 && !M.Writes && M.Position<=512 && C.Counts.GroupedWords*4==M.Position);
    assert(Data[3]==0xcc && Data[516]==0xcc);
    if(i<2) assert(M.Delay==100000 && M.Position==(i==0?0:512));
    if(i==3) assert(M.Position==512 && (C.LastInterrupt&(1U<<15)));
    if(i==4) assert(M.Position==0);
  }
  puts("Receive loop: 500 count/alignment cases and 5 short, late, excess or stalled transfers passed.");
}

STATIC VOID BurstScenarios(VOID)
{
  OPPO_MSDC_IO Top={&M,TopRead,TopWrite,Delay};
  OPPO_MSDC C;
  STATIC UINT8 Data[2049*512+8];
  Synthetic=1;
  for(UINT32 Count=1; Count<=32; Count++) for(UINT32 Off=1; Off<=4; Off++) {
    memset(Data,0x68,144);
    Words=Fences=0;
    MemoryFence();
    SdCopyWords(Data+Off, Count);
    MemoryFence();
    assert(Fences==2 && Words==Count && Data[Off-1]==0x68 && Data[Off+4*Count]==0x68);
    for(UINT32 I=0; I<Count; I++) {
      UINT32 V;
      memcpy(&V,Data+Off+4*I,4);
      assert(V==0x76543210U+I);
    }
  }
  Synthetic=0;
  memset(&C,0,sizeof(C));
  assert(SdDrain(&C,Data,0)==EFI_BAD_BUFFER_SIZE);
  assert(SdDrain(&C,Data,5)==EFI_BAD_BUFFER_SIZE);
  assert(SdDrain(&C,Data,1024*512+4)==EFI_BAD_BUFFER_SIZE);
  STATIC CONST UINT32 Faults[]={0,3,4,9,12,13,0,0};
  STATIC CONST EFI_STATUS Results[]={EFI_SUCCESS,EFI_CRC_ERROR,EFI_TIMEOUT,EFI_CRC_ERROR,
                                    EFI_DEVICE_ERROR,EFI_TIMEOUT,EFI_SUCCESS,EFI_COMPROMISED_DATA};
  for(UINT32 S=0; S<ARRAY_SIZE(Faults); S++) {
    OPPO_SD_RATE R={0};
    memset(&T,0,sizeof(T)); T.Scenario=17; T.Mux=0x03020100U;
    assert(Init(&C,FALSE)==EFI_SUCCESS && OppoMsdcEnableFastRead(&C)==EFI_SUCCESS);
    assert(!C.Drain && !C.Ticks);
    M.AllowStream=TRUE;
    assert(OppoMsdcEnableStream(&C)==EFI_SUCCESS);
    assert(OppoMsdcDefaultSpeed(&C,&Top,&R)==EFI_SUCCESS);
    assert(OppoMsdcBurst(&C,&Top,&R,SdDrain)==EFI_UNSUPPORTED);
    assert(OppoMsdcHighSpeed(&C,&Top,&R)==EFI_SUCCESS);
    assert(OppoMsdcBurst(&C,&Top,&R,NULL)==EFI_INVALID_PARAMETER);
    R.Msdc.Rate^=1;
    assert(OppoMsdcBurst(&C,&Top,&R,SdDrain)==EFI_UNSUPPORTED && !C.Drain);
    R.Msdc.Rate^=1;
    BadSample=S==7;
    C.Ticks=Tick;
    Fences=0;
    EFI_STATUS Status=OppoMsdcBurst(&C,&Top,&R,SdDrain);
    assert(Fences==2);
    if (!BadSample) {
      assert(Status==EFI_SUCCESS && C.Drain==SdDrain && C.Counts.GroupedWords==512);
      assert(OppoMsdcBurst(&C,&Top,&R,SdDrain)==EFI_ALREADY_STARTED);
      M.Fault=Faults[S];
      M.Granule=S==6 ? 4 : 124;
      M.AllowLong=TRUE;
      M.EarlyDone=S==6;
      M.EmptyFirst=TRUE;
      UINT32 Old=M.Batches;
      UINT32 Offset=S==6 ? 1 : 4;
      memset(Data,0xa2,sizeof(Data));
      Status=OppoMsdcRead(&C,19,2049,Data+Offset);
      assert(Fences==(Status==EFI_SUCCESS ? 8U : 4U));
      if (Status==EFI_SUCCESS) {
        assert(M.Batches==Old+2 && C.Counts.LongReads==2 && C.Counts.Largest==1024);
        assert(C.Counts.GroupedWords==512+2049*128 && C.Counts.ToFirst && C.Counts.Payload && C.Counts.Finish);
        assert(Data[Offset-1]==0xa2 && Data[Offset+2049*512]==0xa2);
        for(UINT32 I=0;I<2049*512;I++)assert(Data[Offset+I]==Pattern(19+I/512,I%512));
      }
    }
    if(Status!=Results[S] || M.Stops!=M.Batches || M.Status!=M.Stops)
      fprintf(stderr,"case %u status %llx expected %llx stops %u batches %u checks %u\n", S, Status, Results[S], M.Stops,M.Batches,M.Status);
    assert(Status==Results[S] && M.Stops==M.Batches && M.Status==M.Stops);
    if(EFI_ERROR(Status))assert(!C.Stream && !C.Ready);
    assert(OppoSdRestoreParent(&Top,&R)==EFI_SUCCESS);
    assert(Init(&C,FALSE)==EFI_SUCCESS && !C.Drain && !C.Ticks && !C.Counts.GroupedWords);
  }
  puts("Grouped PIO: 128 size/alignment pairs, 1024+1024+1, late CRC, stalls, count and data faults passed.");
}
#endif

int main(void)
{
#ifdef OPPO_SD_BURST_LAB
  ReceiveScenarios();
  BurstScenarios();
#endif
#ifdef OPPO_SD_PACE_LAB
  PaceScenarios();
#endif
#ifdef OPPO_SD_RATE_LAB
  RateScenarios();
#endif
#ifdef OPPO_SD_STREAM_LAB
  StreamScenarios();
#endif
  OPPO_MSDC C;
  UINT8 Buffer[1026];
  assert(Init(&C,FALSE)==EFI_SUCCESS && C.Ready && C.BlockAddressed);
  assert(C.BusWidth==1 && C.ClockHz==6500000 && C.MaximumClockHz==25000000);
  for(UINTN I=0;I<4;I++)assert(C.Identity[I]==0x10203040U+(3-I));
  assert(C.Blocks==134217728 && M.Attempts==2); // 64 GiB synthetic SDHC CSD.
  memset(Buffer,0xcc,sizeof(Buffer));M.EarlyDone=TRUE;
  assert(OppoMsdcRead(&C,37,2,Buffer+1)==EFI_SUCCESS);
  assert(Buffer[0]==0xcc && Buffer[1025]==0xcc);
  for(UINT32 I=0;I<1024;I++)assert(Buffer[I+1]==Pattern(37+I/512,I%512));
  UINT32 Commands=M.Commands;
  assert(OppoMsdcRead(&C,C.Blocks,1,Buffer)==EFI_INVALID_PARAMETER);
  assert(OppoMsdcRead(&C,MAX_UINT64,2,Buffer)==EFI_INVALID_PARAMETER);
  assert(OppoMsdcRead(&C,C.Blocks-1,2,Buffer)==EFI_INVALID_PARAMETER);
  assert(OppoMsdcRead(&C,0,MAX_UINTN,Buffer)==EFI_INVALID_PARAMETER);
  assert(OppoMsdcRead(&C,0,1,NULL)==EFI_INVALID_PARAMETER);
  assert(OppoMsdcRead(&C,0,0,NULL)==EFI_SUCCESS && M.Commands==Commands);
  assert(Init(&C,TRUE)==EFI_SUCCESS && !C.BlockAddressed && C.Blocks==32768);
  assert(OppoMsdcRead(&C,3,1,Buffer)==EFI_SUCCESS && M.Argument==1536);
  for(UINT32 I=0;I<512;I++)assert(Buffer[I]==Pattern(3,I));
  for(UINT32 Scenario=0;Scenario<5;Scenario++) {
    assert(Init(&C,FALSE)==EFI_SUCCESS);
    M.DataCrc=Scenario==0;M.DataTimeout=Scenario==1;M.NoDone=Scenario==2;
    M.R1Error=Scenario==3;M.CommandCrc=Scenario==4;
    EFI_STATUS Expected=Scenario==0 || Scenario==4?EFI_CRC_ERROR:Scenario==3?EFI_DEVICE_ERROR:EFI_TIMEOUT;
    assert(OppoMsdcRead(&C,0,1,Buffer)==Expected && !C.Ready);
    Commands=M.Commands;
    assert(OppoMsdcRead(&C,0,1,Buffer)==EFI_NOT_READY && M.Commands==Commands);
    assert(M.Delay<2000000);
  }
  for(UINT32 Scenario=0;Scenario<5;Scenario++) {
    memset(&M,0,sizeof(M));M.NoClock=Scenario==0;M.StuckReset=Scenario==1;
    M.StuckFifo=Scenario==2;M.CommandCrc=Scenario==3;M.OcrBusy=Scenario==4;
    assert(EFI_ERROR(OppoMsdcInitialize(&C,&Io)) && !C.Ready);
    assert(M.Delay<3000000 && M.Attempts<=200);
  }
  assert(OppoMsdcInitialize(NULL,&Io)==EFI_INVALID_PARAMETER);
  // Dirty inherited timing is cleared without changing unrelated write fields.
  memset(&M,0,sizeof(M));M.Iocon=0x00ff033f;
  assert(OppoMsdcInitialize(&C,&Io)==EFI_SUCCESS && C.Cmd8Attempts==1);
  assert(C.InitialIocon==0x00ff033f && M.Iocon==0x300);
  memset(&M,0,sizeof(M));M.Cmd8NeedsFalling=TRUE;
  assert(OppoMsdcInitialize(&C,&Io)==EFI_SUCCESS && C.Cmd8Attempts==2 && M.Iocon==2);
  assert(C.Cmd8FirstStatus==EFI_CRC_ERROR && OppoMsdcRead(&C,0,1,Buffer)==EFI_SUCCESS);
  memset(&M,0,sizeof(M));M.Cmd8AlwaysCrc=TRUE;
  assert(OppoMsdcInitialize(&C,&Io)==EFI_CRC_ERROR && !C.Ready && C.Cmd8Attempts==2);
  assert(M.Opcode==8 && M.Attempts==0 && M.Delay<500000);
  memset(&M,0,sizeof(M));M.Cmd8NeedsFalling=TRUE;M.Cmd8AlternateTimeout=TRUE;
  assert(OppoMsdcInitialize(&C,&Io)==EFI_TIMEOUT && !C.Ready && M.Attempts==0);
  OPPO_MSDC_IO Bad=Io;Bad.Read32=NULL;
  assert(OppoMsdcInitialize(&C,&Bad)==EFI_INVALID_PARAMETER);
  // Four-bit default SDR has no media-write or DMA command in the model.
  for(UINTN legacy=0;legacy<2;legacy++) {
    assert(Init(&C,(BOOLEAN)legacy)==EFI_SUCCESS);
    assert(OppoMsdcEnableFastRead(&C)==EFI_SUCCESS && C.Ready && C.FastSamplesVerified);
    assert(C.BusWidth==4 && C.ClockHz==13000000 && M.CardWidth==4 && ((M.Config>>16)&3)==1);
    assert(OppoMsdcRead(&C,37,2,Buffer)==EFI_SUCCESS);
    Commands=M.Commands;
    assert(OppoMsdcEnableFastRead(&C)==EFI_ALREADY_STARTED && M.Commands==Commands);
  }
  for(UINT32 Scenario=0;Scenario<11;Scenario++) {
    assert(Init(&C,FALSE)==EFI_SUCCESS);
    M.NoApp=Scenario==0;M.ScrCrc=Scenario==1;M.ScrMalformed=Scenario==2;M.ScrOneBit=Scenario==3;
    M.Cmd6Error=Scenario==4;M.Cmd6Crc=Scenario==5;M.HostWidthIgnored=Scenario==6;
    M.FastClockIgnored=Scenario==7;M.FastClockStuck=Scenario==8;M.FastDataCrc=Scenario==9;M.Mismatch=Scenario==10;
    EFI_STATUS Expected=Scenario==1 || Scenario==5 || Scenario==9 ? EFI_CRC_ERROR :
      Scenario==2 || Scenario==3 ? EFI_UNSUPPORTED : Scenario==8 ? EFI_TIMEOUT :
      Scenario==10 ? EFI_COMPROMISED_DATA : EFI_DEVICE_ERROR;
    assert(OppoMsdcEnableFastRead(&C)==Expected && !C.Ready && !C.FastSamplesVerified);
    Commands=M.Commands;
    assert(OppoMsdcRead(&C,0,1,Buffer)==EFI_NOT_READY && M.Commands==Commands && M.Delay<2000000);
  }
  assert(Init(&C,FALSE)==EFI_SUCCESS);C.MaximumClockHz=10000000;Commands=M.Commands;
  assert(OppoMsdcEnableFastRead(&C)==EFI_UNSUPPORTED && C.Ready && M.Commands==Commands);
  assert(Init(&C,FALSE)==EFI_SUCCESS);M.EarlyDone=M.FinalCrc=TRUE;
  assert(OppoMsdcRead(&C,0,1,Buffer)==EFI_CRC_ERROR && !C.Ready);
  assert(OppoMsdcEnableFastRead(NULL)==EFI_NOT_READY);
  STATIC CONST struct {UINT8 Code;UINT32 Hz;} Rates[]={{0x32,25000000},{0x5a,50000000},
    {0x1a,13000000},{0x0a,10000000},{0x7b,800000000},{0x00,0},{0x84,0},{0x34,0}};
  for(UINTN I=0;I<ARRAY_SIZE(Rates);I++) {
    memset(&M,0,sizeof(M));M.CustomSpeed=TRUE;M.SpeedCode=Rates[I].Code;
    assert(OppoMsdcInitialize(&C,&Io)==EFI_SUCCESS && C.MaximumClockHz==Rates[I].Hz);
  }
  puts("Original MSDC: SDHC/SDSC and 4-bit/13MHz sample comparisons, 11 negotiation faults, late CRC, 8 CSD speed encodings and legacy bounds passed sanitizers; no media-write/DMA commands or physical throughput measured.");
  return 0;
}
