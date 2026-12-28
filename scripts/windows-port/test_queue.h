// SPDX-License-Identifier: BSD-2-Clause
// Deterministic scheduling at lock boundaries, including a reset during a read.
// This scaffold exercises ownership transitions, not the WDK or a real interrupt.
#define STOR_STATUS_BUSY 9
#define SRB_STATUS_BUS_RESET 14
#define SRB_STATUS_PENDING 0
#define SRB_STATUS_BUSY 5
#define SRB_STATUS_NO_DEVICE 8
#define SRB_STATUS_INVALID_REQUEST 6
enum {
  SRB_FUNCTION_EXECUTE_SCSI,
  SRB_FUNCTION_SHUTDOWN,
  SRB_FUNCTION_FLUSH,
  SRB_FUNCTION_POWER,
  SRB_FUNCTION_RESET_LOGICAL_UNIT,
  SRB_FUNCTION_RESET_DEVICE,
  SRB_FUNCTION_RESET_BUS,
  SRB_FUNCTION_PNP,
  StorQueryCapabilities,
  StartIoLock,
  RequestComplete
};
typedef SCSI_REQUEST_BLOCK *PSCSI_PNP_REQUEST_BLOCK;
typedef enum {
  ScsiQuerySupportedControlTypes,
  ScsiStopAdapter,
  ScsiRestartAdapter
} SCSI_ADAPTER_CONTROL_TYPE;
typedef enum { ScsiAdapterControlSuccess, ScsiAdapterControlUnsuccessful } SCSI_ADAPTER_CONTROL_STATUS;
typedef struct {
  ULONG MaxControlType;
  UCHAR SupportedTypeList[3];
} CONTROL_TYPES, *PSCSI_SUPPORTED_CONTROL_TYPE_LIST;
typedef int STOR_LOCK_HANDLE, *PSTOR_LOCK_HANDLE;
static int held, interruptRead, workerFail, queueFail, busyOnFree, delayCalls;
static unsigned completed;
typedef void (*WORK_ITEM)(PVOID, PVOID, PVOID);
static WORK_ITEM task;
static PVOID taskWorker;
static BOOLEAN BusReset(PVOID, ULONG);
static LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG expected)
{
  LONG old = *p;
  if (old == expected)
    *p = v;
  return old;
}
static ULONG StorPortInitializeWorker(PVOID extension, PVOID *w)
{
  assert(extension && w && !*w);
  if (workerFail && !--workerFail)
    return 3;
  *w = w;
  return STOR_STATUS_SUCCESS;
}
static BOOLEAN StorPortEnablePassiveInitialization(PVOID extension, BOOLEAN (*f)(PVOID))
{
  assert(!held);
  return f(extension);
}
static void StorPortAcquireSpinLock(PVOID c, ULONG kind, PVOID context, PSTOR_LOCK_HANDLE lock)
{
  assert(!held && c && kind == StartIoLock && !context);
  held = 1;
  *lock = 1;
}
static void StorPortReleaseSpinLock(CONTROLLER *c, PSTOR_LOCK_HANDLE lock)
{
  assert(held && *lock);
  held = 0;
  *lock = 0;
  if (interruptRead && c->Current) {
    PSCSI_REQUEST_BLOCK old = c->Current;
    interruptRead = 0;
    held = 1;
    assert(BusReset(c, 0));
    assert(!c->Current && old->Completed && old->SrbStatus == SRB_STATUS_BUS_RESET);
    held = 0;
  }
}
static ULONG StorPortQueueWorkItem(CONTROLLER *c, WORK_ITEM fn, PVOID w, PVOID context)
{
  assert(held && !task && !context && w && (w == c->Worker[0] || w == c->Worker[1]));
  if (queueFail)
    return STOR_STATUS_BUSY;
  task = fn;
  taskWorker = w;
  return STOR_STATUS_SUCCESS;
}
static ULONG StorPortGetSystemAddress(PVOID c, PSCSI_REQUEST_BLOCK r, PVOID *buf)
{
  assert(held && c && !r->Completed);
  *buf = r->Buffer;
  return *buf ? STOR_STATUS_SUCCESS : 3;
}
static void StorPortNotification(ULONG which, PVOID c, PSCSI_REQUEST_BLOCK r)
{
  assert(c && which == RequestComplete && !r->Completed && r->SrbStatus != SRB_STATUS_PENDING);
  r->Completed = ++completed;
}
static ULONG StorPortFreeWorker(PVOID c, PVOID w)
{
  assert(!held && c && w && !task);
  if (busyOnFree) {
    busyOnFree--;
    return STOR_STATUS_BUSY;
  }
  return STOR_STATUS_SUCCESS;
}
static void StorPortFreeDeviceBase(PVOID c, PVOID regs) { assert(!held && c && regs && !task); }
static void drain(CONTROLLER *c)
{
  WORK_ITEM pending = task;
  assert(pending && c->Active && !held);
  task = NULL;
  pending(c, NULL, taskWorker);
  assert(!held && !task && !c->Active && !c->Count && !c->Current);
}
static void StorPortDelayExecution(CONTROLLER *c, ULONG time)
{
  assert(!held && time == 1000 && delayCalls < 10);
  ++delayCalls;
  if (task)
    drain(c);
}
#include "Queue.h"
static SCSI_REQUEST_BLOCK request(UCHAR *buf)
{
  SCSI_REQUEST_BLOCK s = {0};
  s.Length = sizeof s;
  s.Function = SRB_FUNCTION_EXECUTE_SCSI;
  s.CdbLength = 10;
  s.SrbFlags = SRB_FLAGS_DATA_IN;
  s.DataTransferLength = 512;
  s.Cdb[0] = 0x28;
  s.Cdb[8] = 1;
  s.Buffer = buf;
  return s;
}
static void queueTest(void)
{
  CONTROLLER state = {0}, *c = &state;
  workerFail = 2;
  assert(!HwInit(c) && c->Worker[0] && !c->Worker[1]);
  Cleanup(c);
  memset(c, 0, sizeof *c);
  c->Regs = &DIAG.Status;
  assert(HwInit(c));
  CONTROL_TYPES caps = {.MaxControlType = 3};
  assert(Control(c, ScsiQuerySupportedControlTypes, &caps) == ScsiAdapterControlSuccess);
  assert(!caps.SupportedTypeList[0] && caps.SupportedTypeList[1] && caps.SupportedTypeList[2]);
  UCHAR scratch[512] = {0};
  SCSI_REQUEST_BLOCK r[129];
  queueFail = 1;
  r[0] = request(scratch);
  assert(Submit(c, r) && r[0].SrbStatus == SRB_STATUS_BUSY && r[0].DataTransferLength == 512 && !task);
  queueFail = 0;
  assert(Control(c, ScsiStopAdapter, NULL) == ScsiAdapterControlSuccess);
  r[0] = request(scratch);
  assert(Submit(c, r) && r[0].SrbStatus == SRB_STATUS_NO_DEVICE && !task);
  assert(Control(c, ScsiRestartAdapter, NULL) == ScsiAdapterControlSuccess && c->Recheck);
  r[0] = request(NULL);
  assert(Submit(c, r) && task);
  drain(c);
  assert(r[0].SrbStatus == SRB_STATUS_ERROR && r[0].DataTransferLength == 0);
  for (int pass = 0; pass < 3; pass++) {
    for (int i = 0; i <= 128; i++) {
      r[i] = request(scratch);
      assert(Submit(c, r + i));
      assert((i == 128) == (r[i].Completed != 0));
    }
    assert(r[128].SrbStatus == SRB_STATUS_BUSY && r[128].DataTransferLength == 512);
    assert(c->Count == 128 && task && !held);
    if (pass == 1) {
      held = 1;
      assert(!BusReset(c, 1) && c->Count == 128);
      assert(BusReset(c, 0xff) && !c->Count && !c->Halt);
      held = 0;
    }
    if (pass == 2) {
      memset(scratch, 0xc5, 512);
      interruptRead = 1;
    }
    drain(c);
    for (int i = 0; i < 128; i++) {
      assert(r[i].Completed == r[128].Completed + i + 1);
      assert(r[i].SrbStatus == (pass ? SRB_STATUS_BUS_RESET : SRB_STATUS_SUCCESS));
      assert(r[i].DataTransferLength == (pass ? 0 : 512));
    }
    if (!pass)
      assert(Word(scratch + 510) == 0xaa55);
  }
  assert(!interruptRead && c->Halt);
  for (int i = 0; i < 512; i++)
    assert(scratch[i] == 0xc5);
  Cleanup(c);
  memset(c, 0, sizeof *c);
  c->Regs = &DIAG.Status;
  assert(HwInit(c));
  r[0] = request(scratch);
  r[0].Function = SRB_FUNCTION_SHUTDOWN;
  assert(Submit(c, r));
  drain(c);
  assert(r[0].SrbStatus == SRB_STATUS_SUCCESS && !r[0].DataTransferLength);
  r[0] = request(scratch);
  assert(Submit(c, r));
  busyOnFree = 2;
  Cleanup(c);
  assert(!task && !held && r[0].SrbStatus == SRB_STATUS_NO_DEVICE && delayCalls == 3);
  puts("Queue ownership, saturation, cancellation, mapping errors, shutdown, worker cleanup passed");
}
