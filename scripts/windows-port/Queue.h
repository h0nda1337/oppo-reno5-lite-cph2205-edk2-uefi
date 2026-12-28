// SPDX-License-Identifier: BSD-2-Clause
// Serialize SRBs at PASSIVE_LEVEL and synchronize retirement with Storport.
static BOOLEAN StartDisk(PVOID extension)
{
  CONTROLLER *c = extension;
  DIAG.Stage = 7;
  crcInit();
  c->Transfer = allocMem(c, MAX_TRANSFER);
  if (!c->Transfer)
    return FALSE;
  for (ULONG i = 0; i < 2; i++) {
    ULONG rc = StorPortInitializeWorker(c, &c->Worker[i]);
    if (rc != STOR_STATUS_SUCCESS || !c->Worker[i]) {
      DIAG.Status = rc;
      return FALSE;
    }
  }
  EFI_STATUS status = openVolume(c);
  DIAG.Status = status;
  return status == EFI_SUCCESS;
}
static BOOLEAN HwInit(PVOID extension)
{
  DIAG.Stage = 6;
  return StorPortEnablePassiveInitialization(extension, StartDisk);
}
// Storport holds StartIoLock here. The worker never owns an SRB or
// its data pointers outside that lock. It can finish a private operation
// after cancellation, but must neither touch nor complete the old SRB.
static void resetOne(CONTROLLER *c, PSCSI_REQUEST_BLOCK s)
{
  s->SrbStatus = SRB_STATUS_BUS_RESET;
  s->DataTransferLength = 0;
  StorPortNotification(RequestComplete, c, s);
}
static BOOLEAN BusReset(PVOID extension, ULONG path)
{
  CONTROLLER *c = extension;
  if (path != 0 && path != 0xff)
    return FALSE;
  ++DIAG.Extras[5];
  if (c->Current) {
    PSCSI_REQUEST_BLOCK s = c->Current;
    c->Current = NULL;
    // The state of a cancelled write is indeterminate. Do not publish
    // a partly updated disk or attempt another card command.
    InterlockedExchange(&c->Halt, 1);
    resetOne(c, s);
  }
  while (c->Count) {
    PSCSI_REQUEST_BLOCK s = c->Pending[c->Head];
    c->Pending[c->Head] = NULL;
    c->Head = (c->Head + 1) & 127;
    --c->Count;
    resetOne(c, s);
  }
  return TRUE;
}
static SCSI_ADAPTER_CONTROL_STATUS Control(PVOID extension, SCSI_ADAPTER_CONTROL_TYPE action, PVOID arg)
{
  CONTROLLER *c = extension;
  ++DIAG.Extras[0];
  DIAG.Extras[1] = action;
  if (action == ScsiQuerySupportedControlTypes) {
    PSCSI_SUPPORTED_CONTROL_TYPE_LIST types = arg;
    if (types->MaxControlType > ScsiStopAdapter)
      types->SupportedTypeList[ScsiStopAdapter] = TRUE;
    if (types->MaxControlType > ScsiRestartAdapter)
      types->SupportedTypeList[ScsiRestartAdapter] = TRUE;
    return ScsiAdapterControlSuccess;
  }
  if (action == ScsiStopAdapter) {
    InterlockedExchange(&c->Stopped, 1);
    return ScsiAdapterControlSuccess;
  }
  if (action == ScsiRestartAdapter) {
    InterlockedExchange(&c->Recheck, 1);
    InterlockedExchange(&c->Stopped, 0);
    return ScsiAdapterControlSuccess;
  }
  return ScsiAdapterControlUnsuccessful;
}
// The StartIo lock protects ownership, not the slow PIO transfers.
// Use a single private buffer. A reset can retire both queued requests
// and the in-flight SRB while card access is in progress.
static void executeOne(CONTROLLER *c, PSCSI_REQUEST_BLOCK s, PSTOR_LOCK_HANDLE lock)
{
  if (c->Halt || !c->Ready || c->Stopped) {
    s->SrbStatus = SRB_STATUS_NO_DEVICE;
    s->DataTransferLength = 0;
    return;
  }
  if (s->Function == SRB_FUNCTION_SHUTDOWN || s->Function == SRB_FUNCTION_FLUSH) {
    DIAG.Extras[25]++;
    if (s->Function == SRB_FUNCTION_SHUTDOWN)
      DIAG.Extras[26]++;
    success(s, 0);
    return;
  }
  ULONG size = s->DataTransferLength;
  if (s->Length < sizeof(*s) || size > MAX_TRANSFER) {
    failScsi(s, 5, 0x24);
    return;
  }
  PVOID buf = NULL;
  if (size) {
    ULONG status = StorPortGetSystemAddress(c, s, &buf);
    if (status != STOR_STATUS_SUCCESS || !buf) {
      DIAG.Extras[34] = status;
      failScsi(s, 4, 0x44);
      return;
    }
  }
  SCSI_REQUEST_BLOCK local = {0};
  UCHAR sense[18] = {0};
  local.CdbLength = s->CdbLength;
  CopyMem(local.Cdb, s->Cdb, sizeof local.Cdb);
  local.SrbFlags = s->SrbFlags;
  local.DataTransferLength = size;
  local.SenseInfoBuffer = s->SenseInfoBuffer ? sense : NULL;
  local.SenseInfoBufferLength = (UCHAR)min((ULONG)s->SenseInfoBufferLength, 18U);
  if (size && (s->SrbFlags & SRB_FLAGS_DATA_OUT))
    CopyMem(c->Transfer, buf, size);
  StorPortReleaseSpinLock(c, lock);
  operate(c, &local, size ? c->Transfer : NULL);
  StorPortAcquireSpinLock(c, StartIoLock, NULL, lock);
  if (!c->Current)
    return;
  if (local.DataTransferLength > size) {
    failScsi(s, 4, 0x44);
    return;
  }
  if ((local.SrbFlags & SRB_FLAGS_DATA_IN) && local.DataTransferLength)
    CopyMem(buf, c->Transfer, local.DataTransferLength);
  if (local.SrbStatus & SRB_STATUS_AUTOSENSE_VALID) {
    CopyMem(s->SenseInfoBuffer, sense, local.SenseInfoBufferLength);
    s->SenseInfoBufferLength = local.SenseInfoBufferLength;
  }
  s->SrbStatus = local.SrbStatus;
  s->ScsiStatus = local.ScsiStatus;
  s->DataTransferLength = local.DataTransferLength;
  if (s->SrbStatus == SRB_STATUS_SUCCESS)
    ++DIAG.Extras[35];
}
static void QueueRun(PVOID extension, PVOID context, PVOID worker)
{
  CONTROLLER *c = extension;
  STOR_LOCK_HANDLE lock;
  UNREFERENCED_PARAMETER(context);
  UNREFERENCED_PARAMETER(worker);
  for (;;) {
    StorPortAcquireSpinLock(c, StartIoLock, NULL, &lock);
    if (!c->Count) {
      c->Active = 0;
      StorPortReleaseSpinLock(c, &lock);
      return;
    }
    PSCSI_REQUEST_BLOCK s = c->Pending[c->Head];
    c->Pending[c->Head] = NULL;
    c->Head = (c->Head + 1) & 127;
    --c->Count;
    c->Current = s;
    executeOne(c, s, &lock);
    if (c->Current) {
      c->Current = NULL;
      StorPortNotification(RequestComplete, c, s);
    }
    StorPortReleaseSpinLock(c, &lock);
  }
}
static BOOLEAN enqueue(CONTROLLER *c, PSCSI_REQUEST_BLOCK s)
{
  BOOLEAN accepted = FALSE;
  STOR_LOCK_HANDLE lock;
  StorPortAcquireSpinLock(c, StartIoLock, NULL, &lock);
  if (c->Count < 128 && !c->Halt && !c->Stopped) {
    if (!c->Active) {
      ULONG status = StorPortQueueWorkItem(c, QueueRun, c->Worker[c->Turn++ & 1U], NULL);
      if (status == STOR_STATUS_SUCCESS)
        c->Active = 1;
      else
        DIAG.Extras[4] = status;
    }
    if (c->Active) {
      s->SrbStatus = SRB_STATUS_PENDING;
      c->Pending[(c->Head + c->Count) & 127] = s;
      ++c->Count;
      ++DIAG.Queued;
      if (c->Count > DIAG.Extras[27])
        DIAG.Extras[27] = c->Count;
      accepted = TRUE;
    }
  }
  StorPortReleaseSpinLock(c, &lock);
  return accepted;
}
static BOOLEAN Submit(PVOID extension, PSCSI_REQUEST_BLOCK s)
{
  CONTROLLER *c = extension;
  ++DIAG.IO;
  DIAG.LastSrb = s->Function;
  switch (s->Function) {
  case SRB_FUNCTION_EXECUTE_SCSI:
    if (s->Length < sizeof(*s)) {
      s->SrbStatus = SRB_STATUS_INVALID_REQUEST;
      break;
    }
    DIAG.LastOp = s->Cdb[0];
    if (!c->Ready || c->Halt || c->Stopped || s->PathId || s->TargetId || s->Lun) {
      s->SrbStatus = SRB_STATUS_NO_DEVICE;
    } else if (enqueue(c, s))
      return TRUE;
    else {
      ++DIAG.Extras[3];
      s->SrbStatus = SRB_STATUS_BUSY;
    }
    break;
  case SRB_FUNCTION_SHUTDOWN:
  case SRB_FUNCTION_FLUSH:
    if (!c->Ready || c->Halt || c->Stopped) {
      s->SrbStatus = SRB_STATUS_NO_DEVICE;
      break;
    }
    if (enqueue(c, s))
      return TRUE;
    ++DIAG.Extras[3];
    s->SrbStatus = SRB_STATUS_BUSY;
    break;
  case SRB_FUNCTION_POWER:
  case SRB_FUNCTION_RESET_LOGICAL_UNIT:
  case SRB_FUNCTION_RESET_DEVICE:
  case SRB_FUNCTION_RESET_BUS:
    s->SrbStatus = c->Active ? SRB_STATUS_BUSY : SRB_STATUS_SUCCESS;
    break;
  case SRB_FUNCTION_PNP:
    s->SrbStatus = ((PSCSI_PNP_REQUEST_BLOCK)s)->PnPAction == StorQueryCapabilities
                       ? SRB_STATUS_INVALID_REQUEST
                       : SRB_STATUS_SUCCESS;
    break;
  default:
    s->SrbStatus = SRB_STATUS_INVALID_REQUEST;
    break;
  }
  if (s->SrbStatus != SRB_STATUS_BUSY)
    s->DataTransferLength = 0;
  StorPortNotification(RequestComplete, c, s);
  return TRUE;
}
static void Cleanup(PVOID extension)
{
  CONTROLLER *c = extension;
  ++DIAG.Extras[2];
  InterlockedExchange(&c->Halt, 1);
  // Last callback, PASSIVE_LEVEL. Drain any work item before releasing
  // its private storage. StorPortFreeWorker can report a queued worker.
  while (InterlockedCompareExchange(&c->Active, 0, 0))
    StorPortDelayExecution(c, 1000);
  for (ULONG i = 0; i < 2; i++)
    if (c->Worker[i]) {
      while (StorPortFreeWorker(c, c->Worker[i]) == STOR_STATUS_BUSY)
        StorPortDelayExecution(c, 1000);
      c->Worker[i] = NULL;
    }
  closeVolume(c);
  release(c, c->Transfer);
  c->Transfer = NULL;
  if (c->Regs) {
    StorPortFreeDeviceBase(c, (PVOID)c->Regs);
    c->Regs = NULL;
  }
}
