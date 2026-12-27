/* SPDX-License-Identifier: BSD-2-Clause */
/* Independent FAT-like QD1 file model with a deterministic wrapping clock. */
#include <Uefi.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define OPPO_SD_STREAM_LAB 1
#include "../OppoReno5LitePkg/Drivers/OppoBdsDxe/SdStream.c"

STATIC OPPO_SD_STATUS Sd;
STATIC EFI_FILE_PROTOCOL Root, File;
STATIC UINT32 Case, Opens, Closes, Seeks, Allocs;
STATIC UINT64 Tick, Position;
STATIC BOOLEAN Used[512];

VOID *EFIAPI AllocatePool (UINTN Bytes)
{
  assert(Bytes == sizeof(SD_WORK));
  if (Case == 2) return NULL;
  Allocs++;
  return malloc(Bytes);
}
VOID EFIAPI FreePool (VOID *Ptr)
{ assert(Ptr && Allocs); Allocs--; free(Ptr); }
UINT64 EFIAPI GetPerformanceCounterProperties (UINT64 *First, UINT64 *Last)
{ *First=0; *Last=MAX_UINT64; return Case==1 ? 0 : 13000000; }
UINT64 EFIAPI GetPerformanceCounter (VOID)
{ return Tick; }

STATIC EFI_STATUS EFIAPI Select (BOOLEAN Enable)
{
#ifdef OPPO_SD_RATE_LAB
  assert(!Opens && !Closes && Enable && !Sd.Streaming);
#else
  assert(Opens == 2 && Closes == 2 && Enable && !Sd.Streaming);
#endif
  if (Case == 9) return EFI_CRC_ERROR;
  Sd.Streaming = Case != 10;
  return EFI_SUCCESS;
}

#ifdef OPPO_SD_RATE_LAB
STATIC EFI_STATUS EFIAPI Rate (VOID)
{
  assert(Opens == 2 && Closes == 2 && Sd.Streaming && Sd.ClockHz == 13000000);
  if (Case == 17) return EFI_UNSUPPORTED;
  Sd.Rate.Pending = Case != 18;
  Sd.Rate.Verified = Case != 19;
  Sd.Rate.ActiveHz = Case == 20 ? 52000000 : 25000000;
  Sd.ClockHz = Case == 21 ? 13000000 : Sd.Rate.ActiveHz;
  return EFI_SUCCESS;
}
#endif

#ifdef OPPO_SD_PACE_LAB
STATIC EFI_STATUS EFIAPI High (VOID)
{
  assert(Opens == 4 && Closes == 4 && Sd.Streaming && Sd.ClockHz == 25000000);
  if (Case == 22) return EFI_UNSUPPORTED;
  Sd.Rate.HighVerified = Case != 23;
  Sd.Rate.Selected = Case != 24;
  Sd.Rate.HighHz = Case == 25 ? 52000000 : 50000000;
  Sd.ClockHz = Case == 26 ? 25000000 : Sd.Rate.HighHz;
  if (Case == 27) Sd.Rate.Pending = FALSE;
  if (Case == 28) Sd.Rate.Switch = EFI_DEVICE_ERROR;
  if (Case == 29) Sd.Streaming = FALSE;
  return EFI_SUCCESS;
}
#endif

STATIC EFI_STATUS EFIAPI Open (EFI_FILE_PROTOCOL *This, EFI_FILE_PROTOCOL **New,
                               CHAR16 *Name, UINT64 Mode, UINT64 Attributes)
{
  assert(This == &Root && Mode == EFI_FILE_MODE_READ && Attributes == 0);
  assert(!memcmp(Name, L"\\sources\\boot.wim", sizeof(L"\\sources\\boot.wim")));
  if (Case == 3) return EFI_NOT_FOUND;
  Position=0; Opens++; *New=&File;
  memset(Used,0,sizeof(Used));
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Close (EFI_FILE_PROTOCOL *This)
{
  assert(This == &File);
  Closes++;
  return Case == 6 ? EFI_DEVICE_ERROR : EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI Seek (EFI_FILE_PROTOCOL *This, UINT64 Pos)
{
#ifdef OPPO_SD_BURST_LAB
  if(Sd.Burst && Opens%3==0) {
    assert(This==&File && Pos==(208U<<20) && Opens<=15);
    Position=Pos;
    return Case==40 ? EFI_DEVICE_ERROR : EFI_SUCCESS;
  }
  if(Sd.Burst) assert(Opens%3==2 && Opens<=15);
  else
#endif
  assert(This == &File && !(Opens & 1) && Pos >= (80U<<20) && Pos < (208U<<20) && !(Pos%4096));
  UINTN Slot = (Pos - (80U<<20)) >> 18;
  assert(!Used[Slot]);
  Used[Slot] = TRUE;
  if (!(Seeks++ % 512)) assert(Pos == 25992U * 4096);
  Position=Pos; Tick += 1300;
  return Case == 7 ? EFI_DEVICE_ERROR : EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI Read (EFI_FILE_PROTOCOL *This, UINTN *Bytes, VOID *Buffer)
{
#ifdef OPPO_SD_BURST_LAB
  if(Sd.Burst) {
    assert(This==&File && *Bytes==(Opens>15||Opens%3==0 ? 1048576U : Opens%3==1 ? 65536U : 4096U));
    assert(Position+*Bytes <= (272U<<20));
    if(*Bytes==1048576U) {
      Sd.Counts.LongReads+=2;
      Sd.Counts.Largest=1024;
    }
    Sd.Counts.GroupedWords+=*Bytes/4-(Case==36);
    Sd.Counts.ToFirst+=6000;
    Sd.Counts.Payload+=5000;
    Sd.Counts.Finish+=Case==42 ? 701 : 700;
    if(Case==38) Tick+=13000000ULL*60;
    if(Case==39) Sd.Burst=FALSE;
    if(Case==43) Sd.Counts.FailedInterrupt=1;
    if(Case==44) Sd.Counts.Largest=1025;
  } else
#endif
  assert(This == &File && *Bytes == (Opens & 1 ? 65536 : 4096));
  if (Case == 4) { (*Bytes)--; return EFI_SUCCESS; }
  if (Case == 5) return EFI_CRC_ERROR;
  if (Case != 8) Sd.Counts.Sectors += *Bytes/512;
  if (Sd.Streaming && Case != 12) {
    Sd.Counts.Multiple++;
    if (Case != 13) Sd.Counts.Stops++;
    if (Case != 16) Sd.Counts.StatusChecks += (Case == 0 && !Sd.Counts.StatusChecks) ? 2 : 1;
    Sd.Counts.StopStatus = EFI_SUCCESS;
  }
  for(UINTN I=0; I<*Bytes; I+=8) {
    UINT64 Page=(Position+I)/4096;
    memcpy((UINT8*)Buffer+I,&Page,8);
  }
#ifdef OPPO_SD_BURST_LAB
  if (Case==37 || (Case==41 && Opens==6)) ((UINT8*)Buffer)[10]^=16;
#endif
  if ((Case == 11 && Opens == 4) || (Case == 30 && Opens == 6)) ((UINT8*)Buffer)[0] ^= 1;
#ifdef OPPO_SD_PACE_LAB
  if (Case != 31) Sd.Counts.IoTicks += Case == 32 ? 26000 : 11700;
#endif
  if (Case == 14 && Opens == 3) Sd.Streaming=FALSE;
  if (Case != 15) Tick += 13000;
  Position += *Bytes;
  return EFI_SUCCESS;
}

#ifdef OPPO_SD_BURST_LAB
STATIC UINT32 Milestones;
BOOLEAN EFIAPI DebugPrintEnabled(VOID) { return TRUE; }
BOOLEAN EFIAPI DebugPrintLevelEnabled(CONST UINTN Level) { return Level==DEBUG_INFO; }
VOID EFIAPI DebugPrint(UINTN Level,CONST CHAR8 *Format,...)
{
  assert(Level==DEBUG_INFO && !strncmp(Format,"BURST ",6));
  Milestones++;
}
STATIC EFI_STATUS EFIAPI Burst(VOID)
{
  if(Case==34)return EFI_CRC_ERROR;
  Sd.Burst=Case!=35;
  Sd.Counts.GroupedWords=512;
  return EFI_SUCCESS;
}

STATIC VOID BurstTests(VOID)
{
  STATIC CONST UINT64 Hash[]={0x9F1978A135F02325ULL,0x9ED97BA42F0DFB25ULL,
                              0x984C070BD3E82325ULL,0x610176E2396A2325ULL};
  STATIC CONST EFI_STATUS Expected[]={EFI_SUCCESS,EFI_CRC_ERROR,EFI_DEVICE_ERROR,
    EFI_COMPROMISED_DATA,EFI_COMPROMISED_DATA,EFI_TIMEOUT,EFI_DEVICE_ERROR,EFI_DEVICE_ERROR,
    EFI_COMPROMISED_DATA,EFI_COMPROMISED_DATA,EFI_COMPROMISED_DATA,EFI_COMPROMISED_DATA};
  for(Case=33; Case<33+ARRAY_SIZE(Expected); Case++) {
    SD_MEASURE Control[SD_TEST_RUNS]={{.Hash=Hash[0]},{.Hash=Hash[1]}};
    SD_SERIES Series[SD_KINDS]={0};
    UINT32 Stage=0;
    Tick=MAX_UINT64-5000;
    Opens=Closes=Seeks=0;
    Sd=(OPPO_SD_STATUS){.BusWidth=4,.ClockHz=48000000,.SelectBurst=Burst,.Streaming=TRUE,
                        .Rate={.HighVerified=TRUE,.Pending=TRUE,.HighHz=48000000}};
    EFI_STATUS Result=BurstRun(&Root,&Sd,Control,Series,13000000,Tick,&Stage);
    if (Result!=Expected[Case-33])
      fprintf(stderr,"burst case %u stage %u result %llx expected %llx\n",Case,Stage,Result,Expected[Case-33]);
    assert(Closes==Opens && !Allocs && Result==Expected[Case-33]);
    if(Case==33) {
      assert(Stage==30 && Opens==20 && Seeks==2560 && Milestones==10);
      assert(Sd.Counts.GroupedWords==512+1690*262144 && Sd.Counts.LongReads==3200);
      for(UINT32 I=0;I<SD_KINDS;I++){
        SD_SERIES *S=&Series[I];
        assert(S->Passes==5 && S->Hash==Hash[I]);
        assert(S->Requests==(I==1?2560U:I==2?320U:1280U));
        assert(S->P50==(I==1?1100000U:1000000U) && S->Max==S->P50);
        assert(S->Median==(I==1?3636364ULL:I==0?64000000ULL:1024000000ULL));
        assert(S->MedianWall==S->Median);
      }
    } else {
      assert(Stage<30 && Opens<=6);
    }
  }
  UINT64 Rates[]={70111,8009,9001,10000,2400};
  assert(MiddleRate(Rates)==9001 && Rates[0]==70111);
  UINT64 Raw[2560];
  for(UINT32 I=0;I<2560;I++)Raw[I]=2560-I;
  SD_SERIES P={.Requests=2560};
  Summarize(&P,Raw,13000000);
  assert(P.P50==98462 && P.P95==187077 && P.P99==195000 && P.Max==196923);
  puts("BURST: simulated 1690 MiB, 20 pass digests, pooled quantiles, deadline and I/O failures passed.");
}
#endif

int main (void)
{
  STATIC CONST EFI_STATUS Expected[] = {EFI_SUCCESS, EFI_UNSUPPORTED, EFI_OUT_OF_RESOURCES,
    EFI_NOT_FOUND, EFI_BAD_BUFFER_SIZE, EFI_CRC_ERROR, EFI_DEVICE_ERROR, EFI_DEVICE_ERROR,
    EFI_NOT_READY, EFI_CRC_ERROR, EFI_DEVICE_ERROR, EFI_COMPROMISED_DATA, EFI_COMPROMISED_DATA,
    EFI_COMPROMISED_DATA, EFI_DEVICE_ERROR, EFI_DEVICE_ERROR, EFI_COMPROMISED_DATA,
#ifdef OPPO_SD_RATE_LAB
    EFI_UNSUPPORTED, EFI_DEVICE_ERROR, EFI_DEVICE_ERROR, EFI_DEVICE_ERROR, EFI_DEVICE_ERROR,
#ifdef OPPO_SD_PACE_LAB
    EFI_UNSUPPORTED, EFI_DEVICE_ERROR, EFI_DEVICE_ERROR, EFI_DEVICE_ERROR, EFI_DEVICE_ERROR,
    EFI_DEVICE_ERROR, EFI_DEVICE_ERROR, EFI_DEVICE_ERROR, EFI_COMPROMISED_DATA,
    EFI_DEVICE_ERROR, EFI_DEVICE_ERROR,
#endif
#endif
  };
  Root.Open=Open; File.Read=Read; File.Close=Close; File.SetPosition=Seek;
  for(Case=0;Case<ARRAY_SIZE(Expected);Case++) {
    SD_MEASURE R[SD_TEST_RUNS]={0};
    UINT32 Stage;
    UINT64 Hz;
    OPPO_SD_COUNTS Stats={0};
    Opens=Closes=Seeks=0; Tick=MAX_UINT64-10000;
    Sd=(OPPO_SD_STATUS){.BusWidth=4,.ClockHz=13000000,.SelectStream=Select,.FastSamplesVerified=TRUE};
#ifdef OPPO_SD_RATE_LAB
    Sd.SelectRate=Rate;
#ifdef OPPO_SD_PACE_LAB
    Sd.SelectHigh=High;
#endif
    UINT32 Batches=SD_TEST_RUNS*384;
#else
    UINT32 Batches=768;
#endif
    assert(StreamRun(&Root,&Sd,R,&Stats,&Hz,&Stage)==Expected[Case]);
    assert(!Allocs && Opens==Closes);
#ifdef OPPO_SD_RATE_LAB
    if (Case >= 17 && Case <= 21) assert(Stage == 3 && Opens == 2 && Stats.Multiple == 768);
#ifdef OPPO_SD_PACE_LAB
    if (Case >= 22 && Case <= 29) assert(Stage == 6 && Opens == 4 && Stats.Multiple == 1536);
    if (Case == 30) assert(Stage == 8 && Opens == 6 && Stats.Multiple == 2304);
    if (Case == 31 || Case == 32) assert(Stage == 1 && Closes == 1);
#endif
#endif
    if(!Case) {
      assert(Opens==SD_TEST_RUNS && Seeks==256*SD_TEST_RUNS && Stats.Multiple==Batches && Stats.Stops==Batches);
#ifdef OPPO_SD_PACE_LAB
      assert(Stage==8 && R[5].Hash==R[1].Hash && R[4].Hash==R[0].Hash);
      for (UINT32 I=0; I<SD_TEST_RUNS; I++) assert(R[I].FileUs==((I&1)?200U:100U));
#else
      assert(Stage==5);
#endif
      assert(Stats.StatusChecks==Batches+1);
      assert(R[0].Hash==0x9F1978A135F02325ULL && R[2].Hash==R[0].Hash);
      assert(R[1].Hash==0x9ED97BA42F0DFB25ULL && R[3].Hash==R[1].Hash);
      assert(R[0].P50==1000 && R[0].P95==1000 && R[0].KiBps==64000);
      assert(R[3].P50==1100 && R[3].P99==1100 && R[3].KiBps==3636);
    }
  }
#ifdef OPPO_SD_BURST_LAB
  BurstTests();
#endif
  STATIC SD_WORK W;
  for(UINT32 I=0; I<512; I++) W.Sample[I]=13*(I+1);
  assert(StreamLatency(&W,512,95,13000000)==487 && StreamLatency(&W,512,99,13000000)==507);
  puts("SD stream: QD1 seek/read timings, FNV, 512 distinct slots, bounds, fault and cache checks passed.");
  return 0;
}
