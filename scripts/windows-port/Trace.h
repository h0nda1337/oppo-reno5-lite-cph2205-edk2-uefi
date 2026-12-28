// SPDX-License-Identifier: BSD-2-Clause
// Volatile diagnostics for the isolated emulator. No logging to disk or network.
typedef struct {
  ULONG Version;
  volatile ULONG Stage, EntryStatus, AccessCount, InternalBus;
  volatile ULONG Low, High, Size, Mapped, Cfg, Sdc, Status;
  volatile ULONG CardReads, LastSector, Errors, Interrupt, Response;
  volatile ULONG IO, Unhandled, LastSrb, LastOp, LastError;
  volatile ULONG Written, CowUsed, LastLba, LastSize, ReadPages, Queued;
  volatile ULONG Extras[36];
} TELEMETRY;
static volatile struct {
  char Signature[32];
  TELEMETRY Counters;
} gJournal = {"OELB47-PORT-STATS-READONLY-V1", {.Version = 47}};
#define DIAG gJournal.Counters
