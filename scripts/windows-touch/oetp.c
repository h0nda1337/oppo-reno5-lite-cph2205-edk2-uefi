// SPDX-License-Identifier: BSD-2-Clause
// Windows on CPH2205, lab profile only. No user IOCTLs, GPIO, power, firmware,
// DMA, interrupt controller or access to the SD interface from this driver.
#include <ntddk.h>
#include <wdf.h>
#include <vhf.h>
#include <OppoFtFifo.h>
#ifdef OETP_POINTER
#include "TouchPointer.h"
#else
#include "TouchDescriptor.h"
#endif

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD TouchAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE TouchPrepare;
static EVT_WDF_DEVICE_RELEASE_HARDWARE TouchRelease;
static EVT_WDF_DEVICE_D0_ENTRY TouchStart;
static EVT_WDF_DEVICE_D0_EXIT TouchStop;
static EVT_WDF_TIMER TouchPoll;
#ifndef OETP_POINTER
static EVT_VHF_ASYNC_OPERATION TouchFeature;
#endif

typedef struct {
  PUCHAR base;
  OPPO_FT_BUS bus;
  WDFTIMER poll;
  WDFSPINLOCK gate;
  VHFHANDLE hid;
  FT_CONTACTS prior;
  BOOLEAN running;
  FT_WAIT wait;
  ULONG bad;
  ULONG submitsFailed;
  unsigned idle;
#ifdef OETP_POINTER
  FT_POINTER pointer;
#endif
} TOUCH;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(TOUCH, TouchOf)

// VM observer only. Aggregates, never coordinates or addresses. No control path.
struct TOUCH_COUNTERS {
  UCHAR name[32];
  ULONG version, stage, status, polls, active, reports, features, waits;
  ULONG invalid, errors, ups, starts, exits, featureFail, idChecks, lastScan;
#ifdef OETP_POINTER
  ULONG pointVersion, wheelDown, wheelUp, presses, releases;
#endif
};
static volatile struct TOUCH_COUNTERS Counters = {"OETP48-WINDOWS-TOUCH-COUNTERS",48};

static NTSTATUS fault(NTSTATUS status)
{
  Counters.status = (ULONG)status;
  ++Counters.errors;
  return status;
}

static unsigned readPort(void *ctx, unsigned reg)
{
  PUCHAR p = (PUCHAR)ctx;
  if (reg == 0)
    return READ_REGISTER_UCHAR(p);
  return READ_REGISTER_USHORT((PUSHORT)(p + reg));
}

static void writePort(void *ctx, unsigned reg, unsigned value)
{
  PUCHAR p = (PUCHAR)ctx;
  if (reg == 0)
    WRITE_REGISTER_UCHAR(p, (UCHAR)value);
  else
    WRITE_REGISTER_USHORT((PUSHORT)(p + reg), (USHORT)value);
}

static void stall(void *ctx, unsigned us)
{
  UNREFERENCED_PARAMETER(ctx);
  KeStallExecutionProcessor(us);
}

#ifdef OETP_POINTER
static int pointSend(void *context, FT_BYTE *data, unsigned length)
{
  TOUCH *t = (TOUCH *)context;
  HID_XFER_PACKET packet;
  NTSTATUS status;
  if (length != FT_POINT_BYTES || data[0] != FT_HID_INPUT)
    return 0;
  packet.reportBuffer = data;
  packet.reportBufferLen = length;
  packet.reportId = FT_HID_INPUT;
  status = VhfReadReportSubmit(t->hid, &packet);
  if (!NT_SUCCESS(status)) {
    fault(status);
    return 0;
  }
  if (data[1])
    ++Counters.presses;
  else if (t->pointer.held)
    ++Counters.releases;
  if (data[6] == 1) ++Counters.wheelUp;
  if (data[6] == 255) ++Counters.wheelDown;
  ++Counters.reports;
  return 1;
}

static BOOLEAN emit(TOUCH *t, const FT_CONTACTS *contacts, FT_RESULT r)
{
  if (!FtPointScan(&t->pointer, pointSend, t, contacts, r, KeQueryInterruptTime()))
    return FALSE;
  if (t->prior.mask && !contacts->mask)
    ++Counters.ups;
  t->prior = *contacts;
  return TRUE;
}
#else
static VOID TouchFeature(PVOID client, VHFOPERATIONHANDLE handle, PVOID context,
                         PHID_XFER_PACKET packet)
{
  NTSTATUS status = STATUS_INVALID_PARAMETER;
  UNREFERENCED_PARAMETER(client);
  UNREFERENCED_PARAMETER(context);
  if (packet && FtMaximum(packet->reportId, packet->reportBuffer, packet->reportBufferLen)) {
    status = STATUS_SUCCESS;
    ++Counters.features;
  } else {
    ++Counters.featureFail;
  }
  (void)VhfAsyncOperationComplete(handle, status);
}

// Buffer ownership remains local under VHF's default buffering policy.
static BOOLEAN emit(TOUCH *t, const FT_CONTACTS *contacts, FT_RESULT r)
{
  UCHAR buffer[FT_HID_BYTES];
  HID_XFER_PACKET packet;
  NTSTATUS status;
  UNREFERENCED_PARAMETER(r);
  if (!FtReport(&t->prior, contacts, (USHORT)(KeQueryInterruptTime() / 1000), buffer))
    return TRUE;
  packet.reportBuffer = buffer;
  packet.reportBufferLen = sizeof buffer;
  packet.reportId = FT_HID_INPUT;
  status = VhfReadReportSubmit(t->hid, &packet);
  if (!NT_SUCCESS(status)) {
    fault(status);
    return FALSE;
  }
  ++Counters.reports;
  if (t->prior.mask & ~contacts->mask)
    ++Counters.ups;
  t->prior = *contacts;
  return TRUE;
}

#endif

static void arm(TOUCH *t, ULONG ms)
{
  WdfSpinLockAcquire(t->gate);
  if (t->running)
    WdfTimerStart(t->poll, WDF_REL_TIMEOUT_IN_MS(ms));
  WdfSpinLockRelease(t->gate);
}

static VOID TouchPoll(WDFTIMER timer)
{
  TOUCH *t = TouchOf((WDFDEVICE)WdfTimerGetParentObject(timer));
  BOOLEAN enabled;
  FT_CONTACTS next;
  ULONG delay = 16;
  WdfSpinLockAcquire(t->gate);
  enabled = t->running;
  WdfSpinLockRelease(t->gate);
  if (!enabled)
    return;
  ++Counters.polls;
  FT_RESULT result = FtSample(OppoFtRead, &t->bus, &next,
                              KeQueryInterruptTime(), &t->wait);
  if (t->wait.waiting) {
    ++Counters.waits;
    if (t->wait.checked)
      ++Counters.idChecks;
    if (!t->prior.mask)
      delay = 32;
  }
  Counters.lastScan = (ULONG)result;
  if (result == FtTransportError || result == FtWrongId) {
    (void)emit(t, &next, result); // FtScan cleared it. Release outstanding tips once.
    fault(STATUS_DEVICE_HARDWARE_ERROR);
    return; // No retry after a bus fault. No resets from Windows.
  }
#ifdef OETP_POINTER
  if (result == FtBadFrame || t->wait.waiting)
    t->pointer.candidate = 0;
#endif
  if (FtDelayIdle(result, t->prior.mask, &t->idle)) {
    if (!t->wait.waiting) t->bad = 0;
    arm(t, delay);
    return;
  }
  if (result == FtBadFrame) {
    ++Counters.invalid;
    // Suppress single torn scans, release after a second invalid sample.
    if (++t->bad == 1) {
      arm(t, 16);
      return;
    }
  } else if (!t->wait.waiting) {
    t->bad = 0;
  }
  if (next.mask)
    ++Counters.active;
  if (!emit(t, &next, t->wait.waiting ? FtWaiting : result)) {
    if (++t->submitsFailed >= 4)
      return;
    delay = 100;
  } else {
    t->submitsFailed = 0;
  }
  if (t->bad >= 4) {
    fault(STATUS_DEVICE_DATA_ERROR);
    return;
  }
  arm(t, delay);
}

static NTSTATUS TouchPrepare(WDFDEVICE dev, WDFCMRESLIST raw, WDFCMRESLIST translated)
{
  TOUCH *t = TouchOf(dev);
  ULONG matched = 0;
  PHYSICAL_ADDRESS base = {0};
  UNREFERENCED_PARAMETER(raw);
  Counters.stage = 3;
  for (ULONG i = 0; i < WdfCmResourceListGetCount(translated); ++i) {
    PCM_PARTIAL_RESOURCE_DESCRIPTOR r = WdfCmResourceListGetDescriptor(translated,i);
    if (!r)
      return fault(STATUS_DEVICE_CONFIGURATION_ERROR);
    if (r->Type == CmResourceTypeMemory) {
      if (++matched != 1 || r->u.Memory.Start.QuadPart != OPPO_TP_BASE ||
          r->u.Memory.Length != OPPO_TP_LENGTH)
        return fault(STATUS_DEVICE_CONFIGURATION_ERROR);
      base = r->u.Memory.Start;
    } else if (r->Type != CmResourceTypeDevicePrivate && r->Type != CmResourceTypeNull) {
      return fault(STATUS_DEVICE_CONFIGURATION_ERROR);
    }
  }
  if (!matched || t->base)
    return fault(STATUS_DEVICE_CONFIGURATION_ERROR);
  t->base = (PUCHAR)MmMapIoSpaceEx(base, OPPO_TP_LENGTH, PAGE_NOCACHE | PAGE_READWRITE);
  if (!t->base)
    return fault(STATUS_INSUFFICIENT_RESOURCES);
  t->bus.context = t->base;
  t->bus.read = readPort;
  t->bus.write = writePort;
  t->bus.delay = stall;
  Counters.stage = 4;
  return STATUS_SUCCESS;
}

static NTSTATUS TouchStart(WDFDEVICE dev, WDF_POWER_DEVICE_STATE prior)
{
  TOUCH *t = TouchOf(dev);
  NTSTATUS status;
  UNREFERENCED_PARAMETER(prior);
  ++Counters.starts;
  Counters.stage = 5;
  ++Counters.idChecks;
  if (!t->base || FtIdentify(OppoFtRead, &t->bus) != FtGood)
    return fault(STATUS_NO_SUCH_DEVICE);
  Counters.stage = 6;
  if (!t->hid) {
    VHF_CONFIG cfg;
    VHF_CONFIG_INIT(&cfg, WdfDeviceWdmGetDeviceObject(dev),
                    (USHORT)sizeof FtDescriptor, (PUCHAR)FtDescriptor);
    cfg.ProductID = 0x0048;
    cfg.VersionNumber = 1;
#ifndef OETP_POINTER
    cfg.EvtVhfAsyncOperationGetFeature = TouchFeature;
#endif
    status = VhfCreate(&cfg, &t->hid);
    if (!NT_SUCCESS(status)) {
      t->hid = NULL;
      return fault(status);
    }
    Counters.stage = 7;
    status = VhfStart(t->hid);
    if (!NT_SUCCESS(status)) {
      VhfDelete(t->hid, TRUE);
      t->hid = NULL;
      return fault(status);
    }
  }
#ifdef OETP_POINTER
  if (t->pointer.held && !FtPointCancel(&t->pointer, pointSend, t))
    return STATUS_DEVICE_HARDWARE_ERROR;
  RtlZeroMemory(&t->pointer, sizeof t->pointer);
  Counters.pointVersion = 0x504f0001;
#endif
  Counters.stage = 8;
  t->idle = 0;
  RtlZeroMemory(&t->wait, sizeof t->wait);
  t->bad = t->submitsFailed = 0;
  WdfSpinLockAcquire(t->gate);
  t->running = TRUE;
  WdfSpinLockRelease(t->gate);
  arm(t, 50);
  return STATUS_SUCCESS;
}

static void drain(TOUCH *t)
{
  // The one-shot timer cannot rearm past this point. Never hold the gate
  // across the blocking stop, a transaction, a report or VhfDelete.
  WdfSpinLockAcquire(t->gate);
  t->running = FALSE;
  WdfSpinLockRelease(t->gate);
  WdfTimerStop(t->poll, TRUE);
}

static NTSTATUS TouchStop(WDFDEVICE dev, WDF_POWER_DEVICE_STATE target)
{
  TOUCH *t = TouchOf(dev);
  FT_CONTACTS none = {0};
  UNREFERENCED_PARAMETER(target);
  drain(t);
  if (t->hid)
    (void)emit(t, &none, FtTransportError);
  ++Counters.exits;
  return STATUS_SUCCESS;
}

static NTSTATUS TouchRelease(WDFDEVICE dev, WDFCMRESLIST translated)
{
  TOUCH *t = TouchOf(dev);
  UNREFERENCED_PARAMETER(translated);
  drain(t);
  if (t->hid) {
#ifdef OETP_POINTER
    (void)FtPointCancel(&t->pointer, pointSend, t);
    RtlZeroMemory(&t->pointer, sizeof t->pointer);
#endif
    VhfDelete(t->hid, TRUE);
    t->hid = NULL;
    RtlZeroMemory(&t->prior, sizeof t->prior);
  }
  if (t->base) {
    MmUnmapIoSpace(t->base, OPPO_TP_LENGTH);
    t->base = NULL;
    t->bus.context = NULL;
  }
  Counters.stage = 9;
  return STATUS_SUCCESS;
}

static NTSTATUS TouchAdd(WDFDRIVER driver, PWDFDEVICE_INIT init)
{
  WDF_OBJECT_ATTRIBUTES a;
  WDFDEVICE dev;
  WDF_PNPPOWER_EVENT_CALLBACKS p;
  WDF_TIMER_CONFIG tc;
  NTSTATUS s;
  UNREFERENCED_PARAMETER(driver);
  Counters.stage = 2;
  WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&p);
  p.EvtDevicePrepareHardware = TouchPrepare;
  p.EvtDeviceReleaseHardware = TouchRelease;
  p.EvtDeviceD0Entry = TouchStart;
  p.EvtDeviceD0Exit = TouchStop;
  WdfDeviceInitSetPnpPowerEventCallbacks(init,&p);
  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a,TOUCH);
  a.ExecutionLevel = WdfExecutionLevelPassive;
  a.SynchronizationScope = WdfSynchronizationScopeNone;
  s = WdfDeviceCreate(&init,&a,&dev);
  if (!NT_SUCCESS(s))
    return fault(s);
  TOUCH *t = TouchOf(dev);
  WDF_OBJECT_ATTRIBUTES_INIT(&a);
  a.ParentObject = dev;
  s = WdfSpinLockCreate(&a,&t->gate);
  if (!NT_SUCCESS(s))
    return fault(s);
  WDF_TIMER_CONFIG_INIT(&tc,TouchPoll);
  tc.AutomaticSerialization = FALSE;
  a.ExecutionLevel = WdfExecutionLevelPassive;
  s = WdfTimerCreate(&tc,&a,&t->poll);
  if (!NT_SUCCESS(s))
    return fault(s);
  return STATUS_SUCCESS;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING reg)
{
  WDF_DRIVER_CONFIG cfg;
  Counters.stage = 1;
  WDF_DRIVER_CONFIG_INIT(&cfg,TouchAdd);
  return WdfDriverCreate(driver,reg,WDF_NO_OBJECT_ATTRIBUTES,&cfg,WDF_NO_HANDLE);
}
